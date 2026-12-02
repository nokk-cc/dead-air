#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include "../SilenceEdit.h"

// Plays a file through an EditList, streaming from disk. Used for both
// "original" playback (identity edit list) and the edited preview, so what you
// hear is exactly what Export writes.
class EditedAudioSource final : public juce::PositionableAudioSource
{
public:
    EditedAudioSource (std::unique_ptr<juce::AudioFormatReader> r, deadair::EditList list)
        : reader (std::move (r)), edits (std::move (list))
    {
    }

    const deadair::EditList& getEditList() const noexcept { return edits; }

    void prepareToPlay (int samplesPerBlock, double) override { ensureSize (samplesPerBlock); }
    void releaseResources() override {}

    void getNextAudioBlock (const juce::AudioSourceChannelInfo& info) override
    {
        const int n      = info.numSamples;
        const int outCh  = info.buffer->getNumChannels();
        const int fileCh = (int) reader->numChannels;
        const int numCh  = juce::jlimit (1, juce::jmax (1, fileCh), juce::jmax (1, outCh));
        ensureSize (n);

        deadair::SourceReader read = [this, fileCh] (deadair::SampleIndex start, int count, float* const* dest, int destCh)
        {
            reader->read (dest, juce::jmin (destCh, fileCh), start, count);
        };
        deadair::renderEdited (edits, position, n, rendered.getArrayOfWritePointers(), scratch.getArrayOfWritePointers(), numCh, read);

        for (int c = 0; c < outCh; ++c)
            info.buffer->copyFrom (c, info.startSample, rendered, juce::jmin (c, numCh - 1), 0, n); // mono file -> both speakers
        position += n;
    }

    void setNextReadPosition (juce::int64 p) override { position = p; }
    juce::int64 getNextReadPosition() const override { return position; }
    juce::int64 getTotalLength() const override { return edits.length; }
    bool isLooping() const override { return false; }

private:
    void ensureSize (int n)
    {
        const int ch = juce::jmax (2, (int) reader->numChannels);
        if (rendered.getNumSamples() < n || rendered.getNumChannels() < ch)
        {
            rendered.setSize (ch, n, false, false, true);
            scratch.setSize (ch, n, false, false, true);
        }
    }

    std::unique_ptr<juce::AudioFormatReader> reader;
    deadair::EditList edits;
    juce::int64 position = 0;
    juce::AudioBuffer<float> rendered, scratch;
};
