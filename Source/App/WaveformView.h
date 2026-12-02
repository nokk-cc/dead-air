#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "../SilenceEdit.h"

// Level view of the whole file on a dB scale (so quiet room tone is visible),
// with the cuts shaded red and a draggable threshold line.
//
//   click          move the playhead
//   double-click   keep / cut the pause under the mouse
//   drag the line  change the threshold
//   wheel          zoom    shift+wheel / trackpad sideways: scroll
class WaveformView final : public juce::Component, private juce::ScrollBar::Listener
{
public:
    struct Model
    {
        const std::vector<float>* peakDb     = nullptr;
        const std::vector<float>* detectorDb = nullptr;
        const deadair::Detection* detection  = nullptr;
        int frameSize                        = 480;
        double sampleRate                    = 48000.0;
        deadair::SampleIndex total           = 0;
        float thresholdDb                    = -45.0f;
    };

    WaveformView();

    void setModel (const Model& m);
    void setMessage (const juce::String& text); // shown when there's no file / while analysing
    void setPlayhead (deadair::SampleIndex srcPos, bool follow);

    std::function<void (float)> onThresholdDragged;
    std::function<void()> onThresholdDragEnded;
    std::function<void (deadair::SampleIndex)> onSeek, onToggleGap;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    void scrollBarMoved (juce::ScrollBar*, double newRangeStart) override;

    juce::Rectangle<int> plotArea() const;
    float yForDb (float db) const;
    float dbForY (float y) const;
    float xForSample (double s) const;
    double sampleForX (float x) const;
    double maxSamplesPerPixel() const;
    void clampView();
    bool nearThreshold (int y) const;

    Model model;
    juce::String message { "Drop an audio file here, or click Open" };
    juce::ScrollBar scrollbar { false };
    double viewStart = 0.0, samplesPerPixel = 1.0;
    deadair::SampleIndex playhead = 0;
    bool draggingThreshold = false;

    static constexpr float minDb = -80.0f, maxDb = 0.0f;
    static constexpr int rulerHeight = 18, scrollHeight = 12;
};
