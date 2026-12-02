// End-to-end check of the app's file path: write a real recording to disk,
// analyse it, export it with the same code the Export button uses, read the
// result back and compare it sample-by-sample with the expected edit.

#include "App/AudioFileIO.h"

#include <cstdio>
#include <random>

using namespace deadair;

namespace
{
int failures = 0;

void check (bool ok, const juce::String& what, double value)
{
    std::printf ("  [%s] %-64s (%.6g)\n", ok ? "PASS" : "FAIL", what.toRawUTF8(), value);
    if (! ok)
        ++failures;
}

juce::AudioBuffer<float> makeRecording (double fs, int channels, double seconds)
{
    const std::vector<std::pair<double, double>> voice { { 1.0, 2.0 }, { 2.2, 3.0 }, { 5.0, 6.0 } };
    std::mt19937 rng (99);
    std::uniform_real_distribution<float> uni (-1.0f, 1.0f);
    const int n = (int) std::lround (seconds * fs);
    juce::AudioBuffer<float> b (channels, n);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / fs;
        float x = 0.001f * uni (rng) + 0.008f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 60.0 * t);
        for (auto [s, e] : voice)
            if (t >= s && t < e)
                x += 0.125f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 300.0 * (t - s));
        for (int c = 0; c < channels; ++c)
            b.setSample (c, i, x * (c == 0 ? 1.0f : 0.8f));
    }
    return b;
}

bool writeFile (juce::AudioFormat& format, const juce::File& f, const juce::AudioBuffer<float>& b, double fs)
{
    f.deleteFile();
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (f);
    auto w = format.createWriterFor (stream, juce::AudioFormatWriterOptions {}.withSampleRate (fs).withNumChannels (b.getNumChannels()).withBitsPerSample (24));
    return w != nullptr && w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
}

juce::AudioBuffer<float> readFile (juce::AudioFormatManager& fm, const juce::File& f, double& fs)
{
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
    juce::AudioBuffer<float> b ((int) r->numChannels, (int) r->lengthInSamples);
    r->read (b.getArrayOfWritePointers(), b.getNumChannels(), 0, b.getNumSamples());
    fs = r->sampleRate;
    return b;
}

void runCase (juce::AudioFormatManager& fm, juce::AudioFormat& format, const juce::File& dir, double fs, int channels, EditMode mode)
{
    const juce::String name = format.getFormatName() + ", " + juce::String (fs / 1000.0, 1) + " kHz, " + juce::String (channels) + " ch, "
                            + (mode == EditMode::Cut ? "cut" : "mute");
    std::printf ("%s\n", name.toRawUTF8());

    const auto input  = dir.getChildFile ("in" + format.getFileExtensions()[0]);
    const auto output = dir.getChildFile ("out.wav");
    if (! writeFile (format, input, makeRecording (fs, channels, 8.0), fs))
    {
        check (false, "wrote test recording", 0);
        return;
    }

    double inFs = 0;
    const auto source = readFile (fm, input, inFs); // what the app will actually see (24-bit quantised)

    LevelAnalyzer an;
    check (io::analyseFile (fm, input, 120.0f, an).isEmpty(), "analysed", (double) an.detectorDb.size());

    DetectSettings s;
    s.thresholdDb  = suggestThreshold (an.detectorDb);
    const auto det = detectSilence (an.detectorDb, an.frameSize, source.getNumSamples(), inFs, s);
    check (det.cuts.size() == 3, "found the 3 pauses (auto threshold " + juce::String (s.thresholdDb, 1) + " dB)", (double) det.cuts.size());

    const auto el = buildEditList (det.keeps, source.getNumSamples(), (SampleIndex) std::llround (0.010 * inFs), mode);
    check (io::writeEdited (fm, input, output, el).isEmpty(), "exported", 0);

    double outFs = 0;
    const auto result = readFile (fm, output, outFs);
    check (outFs == inFs && result.getNumChannels() == channels, "same sample rate and channel count", outFs);
    check (result.getNumSamples() == el.length, "length is " + juce::String ((double) el.length / inFs, 2) + " s as expected",
           (double) result.getNumSamples() / inFs);

    // Expected output, rendered in memory from the same source.
    juce::AudioBuffer<float> expected (channels, (int) el.length), scratch (channels, (int) el.length);
    SourceReader read = [&] (SampleIndex st, int n, float* const* dest, int numCh)
    {
        for (int c = 0; c < numCh; ++c)
            std::copy (source.getReadPointer (c) + st, source.getReadPointer (c) + st + n, dest[c]);
    };
    renderEdited (el, 0, (int) el.length, expected.getArrayOfWritePointers(), scratch.getArrayOfWritePointers(), channels, read);

    float maxErr = 0.0f;
    for (int c = 0; c < channels; ++c)
        for (int i = 0; i < juce::jmin (result.getNumSamples(), expected.getNumSamples()); ++i)
            maxErr = juce::jmax (maxErr, std::abs (result.getSample (c, i) - expected.getSample (c, i)));
    check (maxErr < 2.0e-7f, "file matches the expected edit to within 24-bit rounding", maxErr);
}
} // namespace

int main()
{
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();

    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("deadair_io_test");
    dir.createDirectory();

    juce::WavAudioFormat wav;
    juce::FlacAudioFormat flac;
    runCase (fm, wav, dir, 48000.0, 2, EditMode::Cut);
    runCase (fm, wav, dir, 44100.0, 1, EditMode::Cut);
    runCase (fm, wav, dir, 48000.0, 2, EditMode::Mute);
    runCase (fm, flac, dir, 48000.0, 2, EditMode::Cut);

    dir.deleteRecursively();
    std::printf ("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
