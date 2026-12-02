#include "WaveformView.h"

namespace
{
const juce::Colour bgCol       { 0xff15171b };
const juce::Colour gridCol     { 0xff2a2e35 };
const juce::Colour rawCol      { 0xff3a404a };
const juce::Colour speechCol   { 0xff4fd18b };
const juce::Colour quietCol    { 0xff5b6b80 };
const juce::Colour cutCol      { 0xffe0505a };
const juce::Colour restoredCol { 0xffe0b050 };
const juce::Colour thrCol      { 0xffff9a3c };
const juce::Colour textCol     { 0xff9aa0ab };

juce::String formatTime (double secs, bool fine)
{
    const int total = (int) secs;
    const int h = total / 3600, m = (total / 60) % 60;
    const double s = secs - total + total % 60;
    const juce::String ss = fine ? juce::String (s, 1).paddedLeft ('0', 4) : juce::String ((int) s).paddedLeft ('0', 2);
    return h > 0 ? juce::String (h) + ":" + juce::String (m).paddedLeft ('0', 2) + ":" + ss
                 : juce::String (m) + ":" + ss;
}
} // namespace

WaveformView::WaveformView()
{
    scrollbar.setAutoHide (false);
    scrollbar.addListener (this);
    addAndMakeVisible (scrollbar);
    setRepaintsOnMouseActivity (false);
}

void WaveformView::setModel (const Model& m)
{
    const bool newFile = m.total != model.total || m.sampleRate != model.sampleRate;
    model = m;
    if (newFile)
    {
        viewStart       = 0.0;
        samplesPerPixel = maxSamplesPerPixel();
    }
    clampView();
    repaint();
}

void WaveformView::setMessage (const juce::String& text)
{
    if (text != message)
    {
        message = text;
        repaint();
    }
}

void WaveformView::setPlayhead (deadair::SampleIndex srcPos, bool follow)
{
    if (srcPos == playhead)
        return;
    playhead = srcPos;

    const double width = samplesPerPixel * plotArea().getWidth();
    if (follow && ((double) playhead < viewStart || (double) playhead > viewStart + width))
    {
        viewStart = (double) playhead - 0.05 * width; // page along with playback
        clampView();
    }
    repaint();
}

juce::Rectangle<int> WaveformView::plotArea() const
{
    return getLocalBounds().withTrimmedBottom (rulerHeight + scrollHeight).withTrimmedRight (34);
}

float WaveformView::yForDb (float db) const
{
    const auto r = plotArea().toFloat();
    return juce::jmap (juce::jlimit (minDb, maxDb, db), minDb, maxDb, r.getBottom(), r.getY() + 4.0f);
}

float WaveformView::dbForY (float y) const
{
    const auto r = plotArea().toFloat();
    return juce::jlimit (minDb, maxDb, juce::jmap (y, r.getBottom(), r.getY() + 4.0f, minDb, maxDb));
}

float WaveformView::xForSample (double s) const { return (float) plotArea().getX() + (float) ((s - viewStart) / samplesPerPixel); }
double WaveformView::sampleForX (float x) const { return viewStart + (x - (float) plotArea().getX()) * samplesPerPixel; }

double WaveformView::maxSamplesPerPixel() const
{
    return juce::jmax (1.0, (double) model.total / juce::jmax (1, plotArea().getWidth()));
}

void WaveformView::clampView()
{
    const double minSpp = juce::jmax (1.0, model.frameSize / 8.0); // at most 8 px per 10 ms frame
    samplesPerPixel = juce::jlimit (minSpp, juce::jmax (minSpp, maxSamplesPerPixel()), samplesPerPixel);
    const double width = samplesPerPixel * plotArea().getWidth();
    viewStart = juce::jlimit (0.0, juce::jmax (0.0, (double) model.total - width), viewStart);

    scrollbar.setRangeLimits (0.0, (double) juce::jmax<deadair::SampleIndex> (1, model.total), juce::dontSendNotification);
    scrollbar.setCurrentRange (viewStart, width, juce::dontSendNotification);
}

void WaveformView::scrollBarMoved (juce::ScrollBar*, double newRangeStart)
{
    viewStart = newRangeStart;
    clampView();
    repaint();
}

void WaveformView::resized()
{
    scrollbar.setBounds (getLocalBounds().removeFromBottom (scrollHeight));
    clampView();
}

void WaveformView::paint (juce::Graphics& g)
{
    const auto area = plotArea();
    g.fillAll (bgCol);

    // dB grid
    g.setFont (juce::FontOptions (10.0f));
    for (int db = -70; db <= -10; db += 10)
    {
        const float y = yForDb ((float) db);
        g.setColour (gridCol);
        g.drawHorizontalLine ((int) y, (float) area.getX(), (float) area.getRight());
        g.setColour (textCol.withAlpha (0.6f));
        g.drawText (juce::String (db), area.getRight() + 2, (int) y - 6, 30, 12, juce::Justification::centredLeft);
    }

    const bool hasData = model.peakDb != nullptr && model.detectorDb != nullptr && ! model.peakDb->empty();
    if (! hasData)
    {
        g.setColour (textCol);
        g.setFont (juce::FontOptions (16.0f));
        g.drawText (message, area, juce::Justification::centred);
        return;
    }

    const double viewEnd = viewStart + samplesPerPixel * area.getWidth();

    // Cut and restored regions behind the levels
    auto shade = [&] (const std::vector<deadair::Range>& ranges, juce::Colour c)
    {
        for (const auto& r : ranges)
        {
            if ((double) r.end < viewStart || (double) r.start > viewEnd)
                continue;
            const float x0 = juce::jmax ((float) area.getX(), xForSample ((double) r.start));
            const float x1 = juce::jmin ((float) area.getRight(), xForSample ((double) r.end));
            g.setColour (c.withAlpha (0.18f));
            g.fillRect (juce::Rectangle<float> (x0, (float) area.getY(), juce::jmax (1.0f, x1 - x0), (float) area.getHeight()));
            g.setColour (c.withAlpha (0.8f));
            g.fillRect (juce::Rectangle<float> (x0, (float) area.getY(), juce::jmax (1.0f, x1 - x0), 3.0f));
        }
    };
    if (model.detection != nullptr)
    {
        shade (model.detection->cuts, cutCol);
        shade (model.detection->restored, restoredCol);
    }

    // Levels: raw peak in grey, detector level (what decides) in colour on top
    const auto& peak = *model.peakDb;
    const auto& det  = *model.detectorDb;
    const auto nF    = (deadair::SampleIndex) peak.size();
    const float bottom = (float) area.getBottom();
    for (int x = 0; x < area.getWidth(); ++x)
    {
        const double s0 = viewStart + x * samplesPerPixel;
        auto f0 = (deadair::SampleIndex) (s0 / model.frameSize);
        auto f1 = (deadair::SampleIndex) ((s0 + samplesPerPixel) / model.frameSize);
        f1 = juce::jmax (f1, f0 + 1);
        if (f0 >= nF)
            break;
        f1 = juce::jmin (f1, nF);

        float p = deadair::kSilentDb, d = deadair::kSilentDb;
        for (auto f = f0; f < f1; ++f)
        {
            p = juce::jmax (p, peak[(size_t) f]);
            d = juce::jmax (d, det[(size_t) f]);
        }
        const float px = (float) (area.getX() + x);
        g.setColour (rawCol);
        g.drawVerticalLine ((int) px, yForDb (p), bottom);
        g.setColour (d >= model.thresholdDb ? speechCol : quietCol);
        g.drawVerticalLine ((int) px, yForDb (d), bottom);
    }

    // Threshold
    const float ty = yForDb (model.thresholdDb);
    g.setColour (thrCol);
    g.fillRect (juce::Rectangle<float> ((float) area.getX(), ty - 1.0f, (float) area.getWidth(), 2.0f));
    {
        const juce::Rectangle<float> tag ((float) area.getX() + 6.0f, ty - 19.0f, 168.0f, 16.0f);
        g.setColour (bgCol.withAlpha (0.85f));
        g.fillRoundedRectangle (tag, 3.0f);
        g.setColour (thrCol);
        g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
        g.drawText ("threshold " + juce::String (model.thresholdDb, 1) + " dB  (drag)", tag.reduced (5.0f, 0.0f), juce::Justification::centredLeft);
    }

    // Time ruler
    const auto ruler = getLocalBounds().withTrimmedBottom (scrollHeight).removeFromBottom (rulerHeight);
    g.setColour (bgCol.brighter (0.05f));
    g.fillRect (ruler);
    const double secsPerPixel = samplesPerPixel / model.sampleRate;
    static constexpr double steps[] = { 0.1, 0.25, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600 };
    double step = steps[std::size (steps) - 1];
    for (double st : steps)
        if (st / secsPerPixel >= 90.0) { step = st; break; }

    g.setFont (juce::FontOptions (10.0f));
    for (double t = std::floor (viewStart / model.sampleRate / step) * step; t * model.sampleRate <= viewEnd; t += step)
    {
        const float x = xForSample (t * model.sampleRate);
        if (x < area.getX())
            continue;
        g.setColour (gridCol);
        g.drawVerticalLine ((int) x, (float) area.getY(), (float) ruler.getBottom());
        g.setColour (textCol);
        g.drawText (formatTime (t, step < 1.0), (int) x + 3, ruler.getY(), 70, ruler.getHeight(), juce::Justification::centredLeft);
    }

    // Playhead
    const float phx = xForSample ((double) playhead);
    if (phx >= area.getX() && phx <= area.getRight())
    {
        g.setColour (juce::Colours::white);
        g.fillRect (juce::Rectangle<float> (phx - 0.5f, (float) area.getY(), 1.5f, (float) area.getHeight()));
    }

    if (message.isNotEmpty() && message.startsWith ("Analys"))
    {
        g.setColour (textCol);
        g.drawText (message, area.reduced (8), juce::Justification::topRight);
    }
}

bool WaveformView::nearThreshold (int y) const { return std::abs ((float) y - yForDb (model.thresholdDb)) < 6.0f; }

void WaveformView::mouseMove (const juce::MouseEvent& e)
{
    setMouseCursor (nearThreshold (e.y) ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
}

void WaveformView::mouseDown (const juce::MouseEvent& e)
{
    if (model.total == 0 || ! plotArea().contains (e.getPosition()))
        return;
    draggingThreshold = nearThreshold (e.y);
    if (! draggingThreshold && onSeek)
        onSeek ((deadair::SampleIndex) juce::jlimit (0.0, (double) model.total, sampleForX ((float) e.x)));
}

void WaveformView::mouseDrag (const juce::MouseEvent& e)
{
    if (draggingThreshold && onThresholdDragged)
        onThresholdDragged (std::round (dbForY ((float) e.y) * 2.0f) / 2.0f); // 0.5 dB steps
}

void WaveformView::mouseUp (const juce::MouseEvent&)
{
    if (draggingThreshold && onThresholdDragEnded)
        onThresholdDragEnded();
    draggingThreshold = false;
}

void WaveformView::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (model.total > 0 && plotArea().contains (e.getPosition()) && ! nearThreshold (e.y) && onToggleGap)
        onToggleGap ((deadair::SampleIndex) sampleForX ((float) e.x));
}

void WaveformView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (model.total == 0)
        return;

    const double width = samplesPerPixel * plotArea().getWidth();
    if (e.mods.isShiftDown() || std::abs (w.deltaX) > std::abs (w.deltaY))
    {
        const float delta = std::abs (w.deltaX) > std::abs (w.deltaY) ? w.deltaX : w.deltaY;
        viewStart -= delta * width * 0.5;
    }
    else
    {
        const double anchor = sampleForX ((float) e.x);
        samplesPerPixel *= std::pow (2.0, -w.deltaY * 4.0);
        clampView();
        viewStart = anchor - (e.x - plotArea().getX()) * samplesPerPixel;
    }
    clampView();
    repaint();
}
