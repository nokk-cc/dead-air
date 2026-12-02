#pragma once

// Silence detection and editing engine. Framework-free so it can be unit tested.
//
//   1. LevelAnalyzer   one streaming pass over the file -> a level per 10 ms frame
//   2. detectSilence   frame levels + settings          -> which pauses to cut
//   3. buildEditList   pieces to keep                   -> where each piece lands in the output
//   4. renderEdited    any output range                 -> spliced audio, crossfaded at every cut
//
// Steps 2-4 are cheap, so changing a setting in the UI re-runs them instantly
// without re-reading the file.

#include "Filters.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

namespace deadair
{

using SampleIndex = std::int64_t;

constexpr float kSilentDb = -100.0f;

inline float levelToDb (float x) noexcept { return x > 1.0e-5f ? 20.0f * std::log10 (x) : kSilentDb; }

struct Range
{
    SampleIndex start = 0, end = 0;
    SampleIndex length() const noexcept { return end - start; }
    bool contains (SampleIndex p) const noexcept { return p >= start && p < end; }
};

// ---------------------------------------------------------------------------
// 1. Analysis

class LevelAnalyzer
{
public:
    static int frameSizeFor (double sampleRate) { return std::max (1, (int) std::lround (sampleRate * 0.010)); }

    void prepare (double sampleRate, int numChannels, float detectorHpfHz)
    {
        frameSize = frameSizeFor (sampleRate);
        hpf.assign ((size_t) std::max (1, numChannels), HighPass4 {});
        for (auto& f : hpf)
            f.setCutoff (sampleRate, detectorHpfHz);
        detectorDb.clear();
        peakDb.clear();
        inFrame = 0;
        framePeak = frameDet = 0.0f;
    }

    void push (const float* const* channels, int numChannels, int numSamples)
    {
        const int numCh = std::min (numChannels, (int) hpf.size());
        for (int i = 0; i < numSamples; ++i)
        {
            for (int c = 0; c < numCh; ++c)
            {
                const float x = channels[c][i];
                framePeak = std::max (framePeak, std::abs (x));
                frameDet  = std::max (frameDet, std::abs (hpf[(size_t) c].process (x)));
            }
            if (++inFrame == frameSize)
                endFrame();
        }
    }

    void finish()
    {
        if (inFrame > 0)
            endFrame();
    }

    int frameSize = 480;
    std::vector<float> detectorDb; // hum-filtered level: this is what decides speech vs silence
    std::vector<float> peakDb;     // raw level, for drawing the waveform

private:
    void endFrame()
    {
        detectorDb.push_back (levelToDb (frameDet));
        peakDb.push_back (levelToDb (framePeak));
        inFrame = 0;
        framePeak = frameDet = 0.0f;
    }

    std::vector<HighPass4> hpf;
    int inFrame = 0;
    float framePeak = 0.0f, frameDet = 0.0f;
};

// Picks a threshold from the file's own level distribution: a little way up
// from the noise floor towards the speech level.
inline float suggestThreshold (const std::vector<float>& detectorDb)
{
    std::vector<float> v;
    v.reserve (detectorDb.size());
    for (float d : detectorDb)
        if (d > kSilentDb + 1.0f) // ignore digital silence
            v.push_back (d);
    if (v.size() < 10)
        return -45.0f;

    auto percentile = [&v] (double p)
    {
        auto k = (size_t) std::clamp<double> (p * (double) (v.size() - 1), 0.0, (double) (v.size() - 1));
        std::nth_element (v.begin(), v.begin() + (std::ptrdiff_t) k, v.end());
        return v[k];
    };
    const float noise  = percentile (0.10);
    const float speech = percentile (0.95);
    const float thr    = noise + std::max (6.0f, 0.25f * (speech - noise));
    return std::clamp (thr, -80.0f, -6.0f);
}

// ---------------------------------------------------------------------------
// 2. Detection

struct DetectSettings
{
    float thresholdDb   = -45.0f; // frames at or above this are speech
    float minSpeechMs   = 40.0f;  // louder blips shorter than this (clicks, bumps) don't count as speech
    float minGapMs      = 500.0f; // pauses shorter than this are never touched
    float padMs         = 100.0f; // audio kept either side of speech so breaths / word tails survive
    bool  shortenPauses = true;   // true: leave keepPauseMs of each pause. false: only the padding is left
    float keepPauseMs   = 350.0f;
    bool  trimEnds      = true;   // also cut silence at the very start and end
    float crossfadeMs   = 10.0f;
};

struct Detection
{
    std::vector<Range> cuts;     // source ranges that will be removed
    std::vector<Range> restored; // pauses that would be cut but the user chose to keep
    std::vector<Range> keeps;    // source ranges that stay (complement of cuts)
    bool speechFound = false;
};

// restorePoints: source positions the user double-clicked; any pause containing one is kept.
inline Detection detectSilence (const std::vector<float>& detectorDb, int frameSize, SampleIndex total, double sampleRate,
                                const DetectSettings& s, const std::vector<SampleIndex>& restorePoints = {})
{
    auto msToSamples = [&] (float ms) { return (SampleIndex) std::llround (std::max (0.0f, ms) * 0.001 * sampleRate); };
    auto msToFrames  = [&] (float ms) { return (SampleIndex) std::llround (std::max (0.0f, ms) * 0.001 * sampleRate / frameSize); };
    auto frameToSample = [&] (SampleIndex f) { return std::min (f * frameSize, total); };

    // Speech runs, in frames.
    std::vector<Range> runs;
    const auto nF = (SampleIndex) detectorDb.size();
    for (SampleIndex f = 0; f < nF;)
    {
        if (detectorDb[(size_t) f] >= s.thresholdDb)
        {
            const SampleIndex a = f;
            while (f < nF && detectorDb[(size_t) f] >= s.thresholdDb)
                ++f;
            runs.push_back ({ a, f });
        }
        else
            ++f;
    }

    // Drop blips first, then bridge gaps that are too short to be a pause.
    const SampleIndex minSpeechF = std::max<SampleIndex> (1, msToFrames (s.minSpeechMs));
    runs.erase (std::remove_if (runs.begin(), runs.end(), [&] (const Range& r) { return r.length() < minSpeechF; }), runs.end());

    const SampleIndex minGapF = msToFrames (s.minGapMs);
    std::vector<Range> speech;
    for (const auto& r : runs)
    {
        if (! speech.empty() && r.start - speech.back().end < minGapF)
            speech.back().end = r.end;
        else
            speech.push_back (r);
    }

    Detection d;
    d.speechFound = ! speech.empty();
    if (! d.speechFound)
    {
        d.keeps.push_back ({ 0, total }); // nothing above threshold: cut nothing rather than everything
        return d;
    }
    for (auto& r : speech)
        r = { frameToSample (r.start), frameToSample (r.end) };

    const SampleIndex pad      = msToSamples (s.padMs);
    const SampleIndex xf       = msToSamples (s.crossfadeMs);
    const SampleIndex keep     = s.shortenPauses ? std::max (msToSamples (s.keepPauseMs), 2 * pad) : 2 * pad;
    const SampleIndex minCut   = std::max<SampleIndex> (2 * xf, msToSamples (20.0f));

    auto isRestored = [&] (const Range& gap)
    {
        return std::any_of (restorePoints.begin(), restorePoints.end(), [&] (SampleIndex p) { return gap.contains (p); });
    };
    auto addCut = [&] (const Range& gap, const Range& cut)
    {
        if (cut.length() < minCut)
            return;
        (isRestored (gap) ? d.restored : d.cuts).push_back (cut);
    };

    if (s.trimEnds)
        addCut ({ 0, speech.front().start }, { 0, speech.front().start - pad });

    for (size_t i = 0; i + 1 < speech.size(); ++i)
    {
        const Range gap { speech[i].end, speech[i + 1].start };
        // The crossfade overlaps the two sides by xf, so leave keep + xf for the pause to come out at `keep`.
        const SampleIndex leave = keep + xf;
        addCut (gap, { gap.start + leave / 2, gap.end - (leave - leave / 2) });
    }

    if (s.trimEnds)
        addCut ({ speech.back().end, total }, { speech.back().end + pad, total });

    SampleIndex pos = 0;
    for (const auto& c : d.cuts)
    {
        if (c.start > pos)
            d.keeps.push_back ({ pos, c.start });
        pos = c.end;
    }
    if (pos < total)
        d.keeps.push_back ({ pos, total });
    return d;
}

// ---------------------------------------------------------------------------
// 3. Edit list

enum class EditMode
{
    Cut, // remove the pauses: output is shorter
    Mute // silence the pauses in place: output is the same length (keeps multitrack sessions in sync)
};

struct Piece
{
    SampleIndex src = 0, dst = 0, len = 0;
    SampleIndex fadeIn = 0, fadeOut = 0;
};

struct EditList
{
    std::vector<Piece> pieces;
    SampleIndex length = 0;       // output length
    SampleIndex sourceLength = 0;

    // Output position -> source position (for drawing the playhead).
    SampleIndex dstToSrc (SampleIndex d) const
    {
        if (pieces.empty())
            return d;
        auto it = std::upper_bound (pieces.begin(), pieces.end(), d, [] (SampleIndex v, const Piece& p) { return v < p.dst; });
        const Piece& p = it == pieces.begin() ? pieces.front() : *(it - 1);
        return p.src + std::clamp<SampleIndex> (d - p.dst, 0, p.len);
    }

    // Source position -> output position. Inside a cut, lands on the splice.
    SampleIndex srcToDst (SampleIndex s) const
    {
        for (const auto& p : pieces)
        {
            if (s < p.src)
                return p.dst;
            if (s < p.src + p.len)
                return p.dst + (s - p.src);
        }
        return length;
    }
};

inline EditList buildEditList (const std::vector<Range>& keeps, SampleIndex total, SampleIndex crossfade, EditMode mode)
{
    EditList el;
    el.sourceLength = total;
    for (const auto& k : keeps)
        if (k.length() > 0)
            el.pieces.push_back ({ k.start, k.start, k.length(), 0, 0 });

    if (el.pieces.empty())
        return el;

    auto edgeFade = [&] (const Piece& p) { return std::min (crossfade, p.len / 2); };

    if (mode == EditMode::Mute)
    {
        for (auto& p : el.pieces)
        {
            p.fadeIn  = p.src > 0 ? edgeFade (p) : 0;
            p.fadeOut = p.src + p.len < total ? edgeFade (p) : 0;
        }
        el.length = total;
        return el;
    }

    auto& first = el.pieces.front();
    first.dst    = 0;
    first.fadeIn = first.src > 0 ? edgeFade (first) : 0;
    for (size_t i = 1; i < el.pieces.size(); ++i)
    {
        auto& prev = el.pieces[i - 1];
        auto& cur  = el.pieces[i];
        const SampleIndex x = std::min ({ crossfade, prev.len / 2, cur.len / 2 });
        prev.fadeOut = x;
        cur.fadeIn   = x;
        cur.dst      = prev.dst + prev.len - x; // overlap = equal-power crossfade
    }
    auto& last  = el.pieces.back();
    last.fadeOut = last.src + last.len < total ? edgeFade (last) : 0;
    el.length    = last.dst + last.len;
    return el;
}

// ---------------------------------------------------------------------------
// 4. Rendering

// Reads numSamples of source audio starting at srcStart into dest[0..numChannels).
using SourceReader = std::function<void (SampleIndex srcStart, int numSamples, float* const* dest, int numChannels)>;

// Renders output samples [dstStart, dstStart + numSamples). `scratch` must hold numSamples per channel.
inline void renderEdited (const EditList& el, SampleIndex dstStart, int numSamples, float* const* out, float* const* scratch,
                          int numChannels, const SourceReader& read)
{
    for (int c = 0; c < numChannels; ++c)
        std::fill (out[c], out[c] + numSamples, 0.0f);

    const SampleIndex dstEnd = dstStart + numSamples;
    auto it = std::upper_bound (el.pieces.begin(), el.pieces.end(), dstStart, [] (SampleIndex v, const Piece& p) { return v < p.dst; });
    size_t i = (size_t) std::max<std::ptrdiff_t> (0, (it - el.pieces.begin()) - 2); // previous piece may overlap

    constexpr double halfPi = 1.57079632679489661923;
    for (; i < el.pieces.size() && el.pieces[i].dst < dstEnd; ++i)
    {
        const Piece& p = el.pieces[i];
        const SampleIndex a = std::max (dstStart, p.dst);
        const SampleIndex b = std::min (dstEnd, p.dst + p.len);
        if (a >= b)
            continue;

        const int n = (int) (b - a);
        read (p.src + (a - p.dst), n, scratch, numChannels);

        for (int k = 0; k < n; ++k)
        {
            const SampleIndex pos = a - p.dst + k;
            float g = 1.0f;
            if (pos < p.fadeIn)
                g *= (float) std::sin (((double) pos + 0.5) / (double) p.fadeIn * halfPi);
            if (pos >= p.len - p.fadeOut)
                g *= (float) std::sin (((double) (p.len - pos) - 0.5) / (double) p.fadeOut * halfPi);

            const int o = (int) (a - dstStart) + k;
            for (int c = 0; c < numChannels; ++c)
                out[c][o] += scratch[c][k] * g;
        }
    }
}

} // namespace deadair
