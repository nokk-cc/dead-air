#pragma once

// File-level operations shared by the app and the I/O test.

#include <juce_audio_formats/juce_audio_formats.h>
#include "../SilenceEdit.h"

namespace deadair::io
{

// Streams the whole file through the analyzer. progress (0..1) returns false to cancel.
// Returns an error message, or an empty string on success.
inline juce::String analyseFile (juce::AudioFormatManager& formats, const juce::File& file, float hpfHz, LevelAnalyzer& out,
                                 const std::function<bool (float)>& progress = {})
{
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
        return "Couldn't read " + file.getFullPathName();

    const int ch     = (int) reader->numChannels;
    const auto total = reader->lengthInSamples;
    out.prepare (reader->sampleRate, ch, hpfHz);

    juce::AudioBuffer<float> buf (ch, 1 << 16);
    for (juce::int64 pos = 0; pos < total; pos += buf.getNumSamples())
    {
        if (progress && ! progress ((float) ((double) pos / (double) total)))
            return "cancelled";
        const int n = (int) juce::jmin<juce::int64> (buf.getNumSamples(), total - pos);
        reader->read (buf.getArrayOfWritePointers(), ch, pos, n);
        out.push (buf.getArrayOfReadPointers(), ch, n);
    }
    out.finish();
    return {};
}

// Renders `edits` from `input` into a 24-bit WAV. Deletes the partial file on failure / cancel.
inline juce::String writeEdited (juce::AudioFormatManager& formats, const juce::File& input, const juce::File& output,
                                 const EditList& edits, const std::function<bool (double)>& progress = {})
{
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (input));
    if (reader == nullptr)
        return "Couldn't read " + input.getFullPathName();

    output.deleteFile(); // FileOutputStream appends to existing files
    auto fileStream = std::make_unique<juce::FileOutputStream> (output);
    if (! fileStream->openedOk())
        return "Couldn't write to " + output.getFullPathName();
    std::unique_ptr<juce::OutputStream> stream = std::move (fileStream);

    const int ch = (int) reader->numChannels;
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}
                                                   .withSampleRate (reader->sampleRate)
                                                   .withNumChannels (ch)
                                                   .withBitsPerSample (24));
    if (writer == nullptr)
        return "Couldn't create a WAV file with this sample rate / channel count.";

    constexpr int block = 1 << 16;
    juce::AudioBuffer<float> out (ch, block), scratch (ch, block);
    SourceReader read = [&reader] (SampleIndex s, int n, float* const* dest, int numCh) { reader->read (dest, numCh, s, n); };

    juce::String error;
    for (SampleIndex pos = 0; pos < edits.length; pos += block)
    {
        if (progress && ! progress ((double) pos / (double) edits.length))
        {
            error = "cancelled";
            break;
        }
        const int n = (int) std::min<SampleIndex> (block, edits.length - pos);
        renderEdited (edits, pos, n, out.getArrayOfWritePointers(), scratch.getArrayOfWritePointers(), ch, read);
        if (! writer->writeFromFloatArrays (out.getArrayOfReadPointers(), ch, n))
        {
            error = "Writing failed (is the disk full?)";
            break;
        }
    }

    writer.reset(); // finalises the WAV header
    if (error.isNotEmpty())
        output.deleteFile();
    return error;
}

} // namespace deadair::io
