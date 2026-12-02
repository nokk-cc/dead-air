#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "EditedAudioSource.h"
#include "WaveformView.h"

class MainComponent final : public juce::Component,
                            public juce::FileDragAndDropTarget,
                            private juce::ChangeListener,
                            private juce::Timer
{
public:
    MainComponent();
    ~MainComponent() override;

    void loadFile (const juce::File&);

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    class AnalysisJob;
    class ExportJob;

    struct LabeledSlider
    {
        juce::Slider slider { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        juce::Label label;
    };

    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override; // audio device changed -> save it

    void chooseFile();
    void startAnalysis (bool autoThreshold);
    void analysisFinished (deadair::LevelAnalyzer result, bool autoThreshold);
    void readSettingsFromUi();
    void updateDetection();
    void rebuildPlayback();
    deadair::EditList makeEditList (bool edited) const;
    deadair::SampleIndex currentSourcePosition() const;

    void togglePlay();
    void seekToSource (deadair::SampleIndex srcPos);
    void toggleGapAt (deadair::SampleIndex srcPos);
    void setThreshold (float db);
    void exportFile();
    void showAudioSettings();
    void updateStatus();
    void setupSlider (LabeledSlider&, const juce::String& name, double min, double max, double step, const juce::String& suffix,
                      double value, double skewCentre = 0.0);

    // ---- audio ----
    std::unique_ptr<juce::PropertiesFile> prefs; // remembers the audio device and volume
    juce::AudioFormatManager formats;
    juce::AudioDeviceManager devices;
    juce::AudioSourcePlayer player;
    juce::AudioTransportSource transport;
    juce::TimeSliceThread readAheadThread { "DeadAir read-ahead" };
    std::unique_ptr<EditedAudioSource> source;
    bool sourceIsEdited = false;
    bool playbackDirty = false;
    juce::uint32 lastEditMs = 0;

    // ---- document ----
    juce::File file;
    double sampleRate = 0.0;
    deadair::SampleIndex totalSamples = 0;
    deadair::LevelAnalyzer analysis;
    bool hasAnalysis = false;
    float analysedHpfHz = 0.0f;
    deadair::DetectSettings settings;
    std::vector<deadair::SampleIndex> restorePoints;
    deadair::Detection detection;
    std::unique_ptr<AnalysisJob> analysisJob;
    int analysisGeneration = 0;
    std::unique_ptr<ExportJob> exportJob;
    std::unique_ptr<juce::FileChooser> chooser;

    // ---- UI ----
    juce::TextButton openButton { "Open..." }, playButton { "Play" }, exportButton { "Export..." }, audioButton { "Audio Setup..." };
    juce::TextButton hearOriginal { "Original" }, hearEdited { "Edited" };
    juce::Label fileLabel, statusLabel, hintLabel;
    juce::ComboBox outputMode, pauseMode;
    juce::ToggleButton trimEnds { "Trim start / end" };
    juce::TextButton autoButton { "Auto" };
    WaveformView wave;
    juce::TooltipWindow tooltips { this, 700 };
    LabeledSlider threshold, minGap, pad, keepPause, minSpeech, hpf;
    juce::Label volumeLabel;
    juce::Slider volume { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
