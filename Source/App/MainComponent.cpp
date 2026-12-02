#include "MainComponent.h"
#include "AudioFileIO.h"

#include <juce_audio_utils/juce_audio_utils.h>

using deadair::SampleIndex;

namespace
{
const juce::Colour bgCol     { 0xff1b1e23 };
const juce::Colour accentCol { 0xff4fd18b };
const juce::Colour dimText   { 0xff9aa0ab };

juce::String formatDuration (double secs)
{
    const bool neg = secs < 0.0;
    secs = std::abs (secs);
    const int whole = (int) secs;
    const int h = whole / 3600, m = (whole / 60) % 60;
    const double s = secs - whole + whole % 60;
    juce::String out = juce::String (s, 1).paddedLeft ('0', 4);
    out = h > 0 ? juce::String (h) + ":" + juce::String (m).paddedLeft ('0', 2) + ":" + out : juce::String (m) + ":" + out;
    return neg ? "-" + out : out;
}

enum OutputModeIds { cutOut = 1, muteInPlace = 2 };
enum PauseModeIds { shorten = 1, removeAll = 2 };
} // namespace

// ============================================================================
// Background analysis: one streaming pass over the file.

class MainComponent::AnalysisJob final : public juce::Thread
{
public:
    using Done = std::function<void (deadair::LevelAnalyzer)>;

    AnalysisJob (juce::AudioFormatManager& f, juce::File in, float hpfHz, Done d)
        : Thread ("DeadAir analysis"), formats (f), input (std::move (in)), hpf (hpfHz), done (std::move (d))
    {
    }

    ~AnalysisJob() override { stopThread (5000); }

    std::atomic<float> progress { 0.0f };

    void run() override
    {
        deadair::LevelAnalyzer an;
        const auto error = deadair::io::analyseFile (formats, input, hpf, an, [this] (float p)
        {
            progress = p;
            return ! threadShouldExit();
        });
        if (error.isNotEmpty())
            return;
        progress = 1.0f;
        juce::MessageManager::callAsync ([d = done, result = std::move (an)]() mutable { d (std::move (result)); });
    }

private:
    juce::AudioFormatManager& formats;
    juce::File input;
    float hpf;
    Done done;
};

// ============================================================================
// Export with a progress window.

class MainComponent::ExportJob final : public juce::ThreadWithProgressWindow
{
public:
    ExportJob (juce::AudioFormatManager& f, juce::File in, juce::File out, deadair::EditList list, double sr, juce::Component* centre)
        : ThreadWithProgressWindow ("Exporting " + out.getFileName(), true, true, 10000, "Cancel", centre),
          formats (f), input (std::move (in)), output (std::move (out)), edits (std::move (list)), sampleRate (sr)
    {
    }

    void run() override
    {
        error = deadair::io::writeEdited (formats, input, output, edits, [this] (double p)
        {
            setProgress (p);
            return ! threadShouldExit();
        });
    }

    void threadComplete (bool userPressedCancel) override
    {
        if (userPressedCancel || error == "cancelled")
            return;
        if (error.isNotEmpty())
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Export failed", error);
        else
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Exported",
                                                    output.getFullPathName() + "\n\nLength " + formatDuration ((double) edits.length / sampleRate));
    }

private:
    juce::AudioFormatManager& formats;
    juce::File input, output;
    deadair::EditList edits;
    double sampleRate;
    juce::String error;
};

// ============================================================================

MainComponent::MainComponent()
{
    formats.registerBasicFormats();

    // Restore the last audio device (ASIO interface, buffer size, output pair...) or fall back to the default.
    juce::PropertiesFile::Options po;
    po.applicationName     = "DeadAir";
    po.folderName          = "DeadAir";
    po.filenameSuffix      = ".settings";
    po.osxLibrarySubFolder = "Application Support";
    prefs = std::make_unique<juce::PropertiesFile> (po);
    {
        const auto saved = prefs->getXmlValue ("audioDevice");
        const auto err   = devices.initialise (0, 2, saved.get(), true);
        if (err.isNotEmpty())
            devices.initialiseWithDefaultDevices (0, 2);
    }
    devices.addChangeListener (this);
    devices.addAudioCallback (&player);
    player.setSource (&transport);
    readAheadThread.startThread();

    for (auto* b : { &openButton, &playButton, &exportButton, &audioButton, &hearOriginal, &hearEdited, &autoButton })
    {
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (b);
    }
    openButton.onClick   = [this] { chooseFile(); };
    playButton.onClick   = [this] { togglePlay(); };
    exportButton.onClick = [this] { exportFile(); };
    audioButton.onClick  = [this] { showAudioSettings(); };
    autoButton.onClick   = [this] { if (hasAnalysis) setThreshold (deadair::suggestThreshold (analysis.detectorDb)); };
    autoButton.setTooltip ("Pick a threshold from this file's noise floor and speech level");

    for (auto* b : { &hearOriginal, &hearEdited })
    {
        b->setClickingTogglesState (true);
        b->setRadioGroupId (1);
        b->setColour (juce::TextButton::buttonOnColourId, accentCol.darker (0.4f));
        b->onClick = [this] { if (sourceIsEdited != hearEdited.getToggleState()) rebuildPlayback(); };
    }
    hearOriginal.setConnectedEdges (juce::Button::ConnectedOnRight);
    hearEdited.setConnectedEdges (juce::Button::ConnectedOnLeft);
    hearEdited.setToggleState (true, juce::dontSendNotification);

    fileLabel.setColour (juce::Label::textColourId, dimText);
    addAndMakeVisible (fileLabel);

    // Playback volume (monitoring only; the export is never changed by it)
    volumeLabel.setText ("Volume", juce::dontSendNotification);
    volumeLabel.setColour (juce::Label::textColourId, dimText);
    volumeLabel.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (volumeLabel);
    volume.setRange (-60.0, 12.0, 0.5);
    volume.setSkewFactorFromMidPoint (-12.0);
    volume.setDoubleClickReturnValue (true, 0.0);
    volume.textFromValueFunction = [] (double db) { return db <= -60.0 ? juce::String ("off") : juce::String (db, 1) + " dB"; };
    volume.valueFromTextFunction = [] (const juce::String& t) { return t.trim().equalsIgnoreCase ("off") ? -60.0 : t.getDoubleValue(); };
    volume.setTextBoxStyle (juce::Slider::TextBoxRight, false, 62, 22);
    volume.setWantsKeyboardFocus (false);
    volume.setTooltip ("Playback volume. Only affects what you hear, not the exported file. Double-click to reset to 0 dB.");
    volume.onValueChange = [this]
    {
        const double db = volume.getValue();
        transport.setGain (db <= -60.0 ? 0.0f : juce::Decibels::decibelsToGain ((float) db));
        prefs->setValue ("volumeDb", db);
    };
    volume.setValue (prefs->getDoubleValue ("volumeDb", 0.0), juce::sendNotificationSync);
    volume.updateText(); // value may be unchanged (0 dB), so refresh the box with the dB formatting
    addAndMakeVisible (volume);

    outputMode.addItem ("Output: cut pauses out (shorter)", cutOut);
    outputMode.addItem ("Output: mute pauses (same length)", muteInPlace);
    outputMode.setSelectedId (cutOut, juce::dontSendNotification);
    outputMode.setTooltip ("Mute keeps the length the same, so multitrack sessions stay in sync");
    outputMode.onChange = [this] { updateDetection(); };
    addAndMakeVisible (outputMode);

    // Controls
    setupSlider (threshold, "Threshold", -80.0, -6.0, 0.5, " dB", settings.thresholdDb);
    setupSlider (minGap, "Cut pauses longer than", 100.0, 3000.0, 10.0, " ms", settings.minGapMs, 600.0);
    setupSlider (pad, "Keep padding", 0.0, 500.0, 5.0, " ms", settings.padMs, 120.0);
    setupSlider (keepPause, "", 100.0, 2000.0, 10.0, " ms", settings.keepPauseMs, 500.0);
    setupSlider (minSpeech, "Ignore blips under", 0.0, 300.0, 5.0, " ms", settings.minSpeechMs, 60.0);
    setupSlider (hpf, "Hum filter", 20.0, 400.0, 1.0, " Hz", 120.0, 120.0);

    threshold.slider.setTooltip ("Anything quieter than this is a pause. Set it between the room noise and your quietest breath.");
    minGap.slider.setTooltip ("Pauses shorter than this (between words, breaths) are never touched.");
    pad.slider.setTooltip ("Audio kept before and after speech so breaths and word endings aren't clipped.");
    keepPause.slider.setTooltip ("Each long pause is shortened to this, so the edit still sounds natural.");
    minSpeech.slider.setTooltip ("Clicks, bumps and mouth noises shorter than this don't count as speech.");
    hpf.slider.setTooltip ("Ignore rumble and mains hum below this frequency when deciding what's speech. The exported audio is not filtered.");

    pauseMode.addItem ("Shorten pauses to", shorten);
    pauseMode.addItem ("Remove pauses completely", removeAll);
    pauseMode.setSelectedId (shorten, juce::dontSendNotification);
    pauseMode.onChange = [this] { readSettingsFromUi(); updateDetection(); };
    addAndMakeVisible (pauseMode);

    trimEnds.setToggleState (settings.trimEnds, juce::dontSendNotification);
    trimEnds.onClick = [this] { readSettingsFromUi(); updateDetection(); };
    addAndMakeVisible (trimEnds);

    statusLabel.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    addAndMakeVisible (statusLabel);
    hintLabel.setText ("Click: move playhead   |   Double-click a red area: keep that pause   |   Drag orange line: threshold   |   "
                       "Wheel: zoom, Shift+wheel: scroll   |   Space: play/stop",
                       juce::dontSendNotification);
    hintLabel.setColour (juce::Label::textColourId, dimText);
    hintLabel.setFont (juce::FontOptions (12.0f));
    addAndMakeVisible (hintLabel);

    wave.onSeek               = [this] (SampleIndex s) { seekToSource (s); };
    wave.onToggleGap          = [this] (SampleIndex s) { toggleGapAt (s); };
    wave.onThresholdDragged   = [this] (float db) { setThreshold (db); };
    wave.onThresholdDragEnded = [] {};
    addAndMakeVisible (wave);

    setWantsKeyboardFocus (true);
    setSize (1280, 720);
    updateStatus();
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    stopTimer();
    analysisJob.reset();
    transport.setSource (nullptr);
    player.setSource (nullptr);
    devices.removeAudioCallback (&player);
    devices.removeChangeListener (this);
    prefs->saveIfNeeded();
}

void MainComponent::changeListenerCallback (juce::ChangeBroadcaster*)
{
    if (const auto state = devices.createStateXml())
        prefs->setValue ("audioDevice", state.get());
    prefs->saveIfNeeded();
}

void MainComponent::setupSlider (LabeledSlider& s, const juce::String& name, double min, double max, double step, const juce::String& suffix,
                                 double value, double skewCentre)
{
    s.slider.setRange (min, max, step);
    if (skewCentre > 0.0)
        s.slider.setSkewFactorFromMidPoint (skewCentre);
    s.slider.setTextValueSuffix (suffix);
    s.slider.setNumDecimalPlacesToDisplay (step < 1.0 ? 1 : 0);
    s.slider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 66, 22);
    s.slider.setValue (value, juce::dontSendNotification);
    s.slider.setWantsKeyboardFocus (false);
    s.slider.onValueChange = [this, &s]
    {
        readSettingsFromUi();
        if (&s == &hpf)
            lastEditMs = juce::Time::getMillisecondCounter(); // re-analysis is debounced in the timer
        else
            updateDetection();
    };
    addAndMakeVisible (s.slider);

    s.label.setText (name, juce::dontSendNotification);
    s.label.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (s.label);
}

// ---- File handling ---------------------------------------------------------

void MainComponent::chooseFile()
{
    chooser = std::make_unique<juce::FileChooser> ("Open a voice / podcast recording", file.existsAsFile() ? file : juce::File(),
                                                   formats.getWildcardForAllFormats());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (fc.getResult().existsAsFile())
                                  loadFile (fc.getResult());
                          });
}

bool MainComponent::isInterestedInFileDrag (const juce::StringArray& files)
{
    return files.size() == 1 && formats.findFormatForFileExtension (juce::File (files[0]).getFileExtension()) != nullptr;
}

void MainComponent::filesDropped (const juce::StringArray& files, int, int)
{
    if (! files.isEmpty())
        loadFile (juce::File (files[0]));
}

void MainComponent::loadFile (const juce::File& f)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (f));
    if (reader == nullptr || reader->lengthInSamples <= 0)
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Can't open file",
                                                f.getFileName() + " isn't an audio file this app can read.");
        return;
    }

    transport.stop();
    transport.setSource (nullptr);
    source.reset();

    file         = f;
    sampleRate   = reader->sampleRate;
    totalSamples = reader->lengthInSamples;
    hasAnalysis  = false;
    analysis     = {};
    detection    = {};
    restorePoints.clear();

    fileLabel.setText (f.getFileName() + "    " + formatDuration ((double) totalSamples / sampleRate) + "  |  "
                           + juce::String (sampleRate / 1000.0, 1) + " kHz  |  " + juce::String ((int) reader->numChannels) + " ch",
                       juce::dontSendNotification);

    WaveformView::Model m;
    m.total      = totalSamples;
    m.sampleRate = sampleRate;
    wave.setModel (m);

    rebuildPlayback();
    startAnalysis (true);
    updateStatus();
}

void MainComponent::startAnalysis (bool autoThreshold)
{
    if (! file.existsAsFile())
        return;

    ++analysisGeneration;
    analysisJob.reset();

    analysedHpfHz = (float) hpf.slider.getValue();
    analysisJob = std::make_unique<AnalysisJob> (formats, file, analysedHpfHz,
                                                 [safe = juce::Component::SafePointer<MainComponent> (this), gen = analysisGeneration,
                                                  autoThreshold] (deadair::LevelAnalyzer result)
                                                 {
                                                     if (safe != nullptr && safe->analysisGeneration == gen)
                                                         safe->analysisFinished (std::move (result), autoThreshold);
                                                 });
    analysisJob->startThread();
    wave.setMessage ("Analysing...");
}

void MainComponent::analysisFinished (deadair::LevelAnalyzer result, bool autoThreshold)
{
    analysis    = std::move (result);
    hasAnalysis = true;
    wave.setMessage ({});

    if (autoThreshold)
        setThreshold (deadair::suggestThreshold (analysis.detectorDb)); // triggers updateDetection
    updateDetection();
    rebuildPlayback();
}

// ---- Editing ---------------------------------------------------------------

void MainComponent::readSettingsFromUi()
{
    settings.thresholdDb   = (float) threshold.slider.getValue();
    settings.minGapMs      = (float) minGap.slider.getValue();
    settings.padMs         = (float) pad.slider.getValue();
    settings.keepPauseMs   = (float) keepPause.slider.getValue();
    settings.minSpeechMs   = (float) minSpeech.slider.getValue();
    settings.shortenPauses = pauseMode.getSelectedId() == shorten;
    settings.trimEnds      = trimEnds.getToggleState();
    keepPause.slider.setEnabled (settings.shortenPauses);
}

void MainComponent::updateDetection()
{
    if (hasAnalysis)
    {
        detection = deadair::detectSilence (analysis.detectorDb, analysis.frameSize, totalSamples, sampleRate, settings, restorePoints);

        WaveformView::Model m;
        m.peakDb      = &analysis.peakDb;
        m.detectorDb  = &analysis.detectorDb;
        m.detection   = &detection;
        m.frameSize   = analysis.frameSize;
        m.sampleRate  = sampleRate;
        m.total       = totalSamples;
        m.thresholdDb = settings.thresholdDb;
        wave.setModel (m);

        if (sourceIsEdited)
        {
            playbackDirty = true; // rebuilt in the timer once the slider stops moving
            lastEditMs    = juce::Time::getMillisecondCounter();
        }
    }
    updateStatus();
}

deadair::EditList MainComponent::makeEditList (bool edited) const
{
    if (! edited || ! hasAnalysis)
        return deadair::buildEditList ({ { 0, totalSamples } }, totalSamples, 0, deadair::EditMode::Cut);

    const auto xf   = (SampleIndex) std::llround (settings.crossfadeMs * 0.001 * sampleRate);
    const auto mode = outputMode.getSelectedId() == muteInPlace ? deadair::EditMode::Mute : deadair::EditMode::Cut;
    return deadair::buildEditList (detection.keeps, totalSamples, xf, mode);
}

void MainComponent::toggleGapAt (SampleIndex srcPos)
{
    for (const auto& r : detection.restored)
    {
        if (r.contains (srcPos))
        {
            restorePoints.erase (std::remove_if (restorePoints.begin(), restorePoints.end(), [&] (SampleIndex p) { return r.contains (p); }),
                                 restorePoints.end());
            updateDetection();
            return;
        }
    }
    for (const auto& c : detection.cuts)
    {
        if (c.contains (srcPos))
        {
            restorePoints.push_back (srcPos);
            updateDetection();
            return;
        }
    }
}

void MainComponent::setThreshold (float db)
{
    threshold.slider.setValue (db, juce::sendNotificationSync);
}

// ---- Playback --------------------------------------------------------------

SampleIndex MainComponent::currentSourcePosition() const
{
    if (source == nullptr)
        return 0;
    const auto dst = (SampleIndex) std::llround (transport.getCurrentPosition() * sampleRate);
    return source->getEditList().dstToSrc (dst);
}

void MainComponent::rebuildPlayback()
{
    playbackDirty = false;
    if (! file.existsAsFile())
        return;

    const bool wantEdited = hearEdited.getToggleState();
    const auto srcPos     = currentSourcePosition();
    const bool wasPlaying = transport.isPlaying();

    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
        return;

    transport.stop();
    transport.setSource (nullptr);
    source         = std::make_unique<EditedAudioSource> (std::move (reader), makeEditList (wantEdited));
    sourceIsEdited = wantEdited;
    transport.setSource (source.get(), 32768, &readAheadThread, sampleRate, 2);
    transport.setPosition ((double) source->getEditList().srcToDst (srcPos) / sampleRate);
    if (wasPlaying)
        transport.start();
}

void MainComponent::togglePlay()
{
    if (source == nullptr)
        return;
    if (transport.isPlaying())
    {
        transport.stop();
        return;
    }
    if (transport.hasStreamFinished())
        transport.setPosition (0.0);
    transport.start();
}

void MainComponent::seekToSource (SampleIndex srcPos)
{
    if (source != nullptr)
        transport.setPosition ((double) source->getEditList().srcToDst (srcPos) / sampleRate);
    wave.setPlayhead (srcPos, false);
}

bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::spaceKey)
    {
        togglePlay();
        return true;
    }
    if (key == juce::KeyPress::homeKey)
    {
        seekToSource (0);
        return true;
    }
    return false;
}

void MainComponent::timerCallback()
{
    const auto now = juce::Time::getMillisecondCounter();

    if (analysisJob != nullptr && analysisJob->isThreadRunning())
        wave.setMessage ("Analysing... " + juce::String (juce::roundToInt (analysisJob->progress.load() * 100.0f)) + "%");

    if (playbackDirty && now - lastEditMs > 200)
        rebuildPlayback();

    // Hum filter changes need a fresh analysis pass; wait until the slider settles.
    if (hasAnalysis && std::abs ((float) hpf.slider.getValue() - analysedHpfHz) > 0.5f && now - lastEditMs > 400)
        startAnalysis (false);

    wave.setPlayhead (currentSourcePosition(), transport.isPlaying());
    playButton.setButtonText (transport.isPlaying() ? "Stop" : "Play");
}

// ---- Export / settings -----------------------------------------------------

void MainComponent::exportFile()
{
    if (! hasAnalysis)
        return;

    const bool mute = outputMode.getSelectedId() == muteInPlace;
    const auto suggestion = file.getSiblingFile (file.getFileNameWithoutExtension() + (mute ? "_muted" : "_edited") + ".wav");
    chooser = std::make_unique<juce::FileChooser> ("Export edited audio", suggestion, "*.wav");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this] (const juce::FileChooser& fc)
                          {
                              auto dest = fc.getResult();
                              if (dest == juce::File())
                                  return;
                              dest = dest.withFileExtension ("wav");
                              if (dest == file)
                              {
                                  juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Pick another name",
                                                                          "Exporting over the original recording isn't allowed.");
                                  return;
                              }
                              exportJob = std::make_unique<ExportJob> (formats, file, dest, makeEditList (true), sampleRate, this);
                              exportJob->launchThread();
                          });
}

void MainComponent::showAudioSettings()
{
    // Driver type (ASIO / Windows Audio / DirectSound on Windows, CoreAudio on Mac), device,
    // output pair, sample rate and buffer size. ASIO drivers also get a "Control Panel" button.
    auto* selector = new juce::AudioDeviceSelectorComponent (devices, 0, 0, 1, 2, false, false, true, false);
    selector->setSize (560, 420);
    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (selector);
    o.dialogTitle                  = "Audio output (driver / interface)";
    o.dialogBackgroundColour       = bgCol;
    o.useNativeTitleBar            = true;
    o.resizable                    = true;
    o.componentToCentreAround      = this;
    o.launchAsync();
}

void MainComponent::updateStatus()
{
    exportButton.setEnabled (hasAnalysis);
    autoButton.setEnabled (hasAnalysis);

    if (! file.existsAsFile())
    {
        statusLabel.setText ("Open a recording to begin.", juce::dontSendNotification);
        return;
    }
    if (! hasAnalysis)
    {
        statusLabel.setText ("Analysing...", juce::dontSendNotification);
        return;
    }
    if (! detection.speechFound)
    {
        statusLabel.setText ("Nothing is louder than the threshold. Lower it (or click Auto).", juce::dontSendNotification);
        return;
    }

    SampleIndex cutTotal = 0;
    for (const auto& c : detection.cuts)
        cutTotal += c.length();

    const double before = (double) totalSamples / sampleRate;
    const auto el       = makeEditList (true);
    const double after  = (double) el.length / sampleRate;
    const int n         = (int) detection.cuts.size();

    juce::String text;
    if (outputMode.getSelectedId() == muteInPlace)
        text = "Muting " + formatDuration ((double) cutTotal / sampleRate) + " across " + juce::String (n) + " pauses   (length stays "
             + formatDuration (before) + ")";
    else
        text = formatDuration (before) + "  ->  " + formatDuration (after) + "     (" + formatDuration (before - after) + " removed across "
             + juce::String (n) + " pauses)";

    if (! detection.restored.empty())
        text << "     " << (int) detection.restored.size() << " kept by hand";
    statusLabel.setText (text, juce::dontSendNotification);
}

// ---- Layout ----------------------------------------------------------------

void MainComponent::paint (juce::Graphics& g) { g.fillAll (bgCol); }

void MainComponent::resized()
{
    auto r = getLocalBounds().reduced (10);

    auto top = r.removeFromTop (30);
    openButton.setBounds (top.removeFromLeft (80));
    top.removeFromLeft (8);
    playButton.setBounds (top.removeFromLeft (70));
    top.removeFromLeft (8);
    hearOriginal.setBounds (top.removeFromLeft (75));
    hearEdited.setBounds (top.removeFromLeft (75));
    top.removeFromLeft (12);
    audioButton.setBounds (top.removeFromRight (110));
    top.removeFromRight (8);
    exportButton.setBounds (top.removeFromRight (90));
    top.removeFromRight (8);
    outputMode.setBounds (top.removeFromRight (260));
    top.removeFromRight (12);
    volume.setBounds (top.removeFromRight (210));
    volumeLabel.setBounds (top.removeFromRight (56));
    top.removeFromRight (8);
    fileLabel.setBounds (top);

    r.removeFromTop (8);
    hintLabel.setBounds (r.removeFromBottom (20));
    {
        auto statusRow = r.removeFromBottom (28);
        trimEnds.setBounds (statusRow.removeFromRight (150));
        statusLabel.setBounds (statusRow);
    }
    r.removeFromBottom (4);

    auto controls = r.removeFromBottom (72);
    r.removeFromBottom (8);
    wave.setBounds (r);

    const int colW = controls.getWidth() / 3;
    auto row1 = controls.removeFromTop (34).reduced (0, 4);
    auto row2 = controls.removeFromTop (34).reduced (0, 4);

    auto place = [] (juce::Rectangle<int> cell, juce::Component& label, juce::Slider& slider)
    {
        label.setBounds (cell.removeFromLeft (150));
        cell.removeFromLeft (6);
        slider.setBounds (cell.withTrimmedRight (12));
    };

    {
        auto cell = row1.removeFromLeft (colW);
        autoButton.setBounds (cell.removeFromRight (56).withTrimmedRight (12));
        place (cell, threshold.label, threshold.slider);
    }
    place (row1.removeFromLeft (colW), minGap.label, minGap.slider);
    place (row1, pad.label, pad.slider);

    place (row2.removeFromLeft (colW), pauseMode, keepPause.slider);
    place (row2.removeFromLeft (colW), minSpeech.label, minSpeech.slider);
    place (row2, hpf.label, hpf.slider);
}
