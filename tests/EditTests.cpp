// Offline checks for the silence detection / editing engine on synthetic
// "podcast" audio: white-noise room tone + 60 Hz mains hum + 300 Hz "voice" bursts.

#include "SilenceEdit.h"

#include <cstdio>
#include <random>

using namespace deadair;

namespace
{
constexpr double fs = 48000.0;
constexpr double pi = 3.14159265358979323846;
int failures = 0;

void check (bool ok, const char* what, double value)
{
    std::printf ("  [%s] %-62s (%.6g)\n", ok ? "PASS" : "FAIL", what, value);
    if (! ok)
        ++failures;
}

SampleIndex sec (double s) { return (SampleIndex) std::llround (s * fs); }
double toSec (SampleIndex n) { return (double) n / fs; }

struct Audio
{
    std::vector<float> l, r;
    SampleIndex size() const { return (SampleIndex) l.size(); }
};

using Spans = std::vector<std::pair<double, double>>;

Audio makeSignal (double lengthSec, const Spans& voice, float humDb = -42.0f, float noiseDb = -60.0f)
{
    std::mt19937 rng (1234);
    std::uniform_real_distribution<float> uni (-1.0f, 1.0f);
    const float noiseAmp = std::pow (10.0f, noiseDb / 20.0f), humAmp = std::pow (10.0f, humDb / 20.0f);
    const float voiceAmp = std::pow (10.0f, -18.0f / 20.0f);

    Audio a;
    const auto n = (size_t) sec (lengthSec);
    a.l.resize (n);
    a.r.resize (n);
    for (size_t i = 0; i < n; ++i)
    {
        const double t = (double) i / fs;
        float x = noiseAmp * uni (rng) + humAmp * (float) std::sin (2.0 * pi * 60.0 * t);
        for (auto [s, e] : voice)
            if (t >= s && t < e)
                x += voiceAmp * (float) std::sin (2.0 * pi * 300.0 * (t - s));
        a.l[i] = x;
        a.r[i] = 0.8f * x;
    }
    return a;
}

LevelAnalyzer analyse (const Audio& a, float hpfHz = 120.0f)
{
    LevelAnalyzer an;
    an.prepare (fs, 2, hpfHz);
    for (SampleIndex i = 0; i < a.size(); i += 1000)
    {
        const float* ch[2] = { a.l.data() + i, a.r.data() + i };
        an.push (ch, 2, (int) std::min<SampleIndex> (1000, a.size() - i));
    }
    an.finish();
    return an;
}

Audio render (const Audio& src, const EditList& el, int block = 4096)
{
    SourceReader read = [&] (SampleIndex s, int n, float* const* dest, int)
    {
        std::copy (src.l.begin() + s, src.l.begin() + s + n, dest[0]);
        std::copy (src.r.begin() + s, src.r.begin() + s + n, dest[1]);
    };
    Audio out;
    out.l.assign ((size_t) el.length, 0.0f);
    out.r.assign ((size_t) el.length, 0.0f);
    std::vector<float> s0 ((size_t) block), s1 ((size_t) block);
    float* scratch[2] = { s0.data(), s1.data() };
    for (SampleIndex d = 0; d < el.length; d += block)
    {
        const int n = (int) std::min<SampleIndex> (block, el.length - d);
        float* o[2] = { out.l.data() + d, out.r.data() + d };
        renderEdited (el, d, n, o, scratch, 2, read);
    }
    return out;
}

// Max |out - src| over the un-faded interior of every piece.
float interiorError (const Audio& src, const Audio& out, const EditList& el)
{
    float m = 0.0f;
    for (const auto& p : el.pieces)
        for (SampleIndex k = p.fadeIn; k < p.len - p.fadeOut; ++k)
            m = std::max (m, std::abs (out.l[(size_t) (p.dst + k)] - src.l[(size_t) (p.src + k)]));
    return m;
}

float maxStep (const std::vector<float>& v)
{
    float m = 0.0f;
    for (size_t i = 1; i < v.size(); ++i)
        m = std::max (m, std::abs (v[i] - v[i - 1]));
    return m;
}

bool covered (const std::vector<Range>& keeps, SampleIndex a, SampleIndex b)
{
    for (const auto& k : keeps)
        if (k.start <= a && b <= k.end)
            return true;
    return false;
}
} // namespace

int main()
{
    // 1 s lead-in, speech 1-2 s, 200 ms breath gap, speech 2.2-3 s, 2 s dead air, speech 5-6 s, 2 s tail.
    const Spans voice { { 1.0, 2.0 }, { 2.2, 3.0 }, { 5.0, 6.0 } };
    const auto src = makeSignal (8.0, voice);
    const auto an  = analyse (src);
    DetectSettings s; // threshold -45, min gap 500, pad 100, shorten to 350, crossfade 10

    std::printf ("Analysis\n");
    {
        check (an.detectorDb.size() == 800, "one level per 10 ms frame", (double) an.detectorDb.size());
        const float thr = suggestThreshold (an.detectorDb);
        check (thr > -60.0f && thr < -25.0f, "auto threshold sits between room tone and voice", thr);
    }

    std::printf ("Detection (pauses shortened to 350 ms)\n");
    const auto det = detectSilence (an.detectorDb, an.frameSize, src.size(), fs, s);
    const auto xf  = sec (s.crossfadeMs * 0.001);
    const auto el  = buildEditList (det.keeps, src.size(), xf, EditMode::Cut);
    const auto out = render (src, el);
    {
        check (det.speechFound, "speech found", det.speechFound);
        check (det.cuts.size() == 3, "3 cuts: lead-in, 2 s dead air, tail (200 ms breath gap kept)", (double) det.cuts.size());
        bool allSpeechKept = true;
        for (auto [a, b] : voice)
            allSpeechKept = allSpeechKept && covered (det.keeps, sec (a), sec (b));
        check (allSpeechKept, "every voice sample is inside a kept piece", allSpeechKept);

        const double pause = toSec (el.srcToDst (sec (5.0)) - el.srcToDst (sec (3.0)));
        check (std::abs (pause - 0.350) < 0.025, "2 s dead air shortened to ~350 ms in the output", pause);
        const double expected = 0.1 + 2.0 + 0.35 + 1.0 + 0.1;
        check (std::abs (toSec (el.length) - expected) < 0.05, "output ~3.55 s (from 8 s)", toSec (el.length));
    }

    std::printf ("Rendering\n");
    {
        check (interiorError (src, out, el) == 0.0f, "audio between splices is bit-identical to the source", interiorError (src, out, el));
        const float srcStep = maxStep (src.l), outStep = maxStep (out.l);
        check (outStep <= srcStep * 1.01f, "no clicks: largest sample-to-sample jump no bigger than source's", outStep / srcStep);
        const auto oddBlocks = render (src, el, 333);
        float diff = 0.0f;
        for (size_t i = 0; i < out.l.size(); ++i)
            diff = std::max (diff, std::abs (out.l[i] - oddBlocks.l[i]));
        check (diff == 0.0f, "render block size doesn't change the result", diff);

        const SampleIndex mid = sec (5.5);
        check (el.dstToSrc (el.srcToDst (mid)) == mid, "source <-> output position mapping round-trips", (double) el.dstToSrc (el.srcToDst (mid)));
    }

    std::printf ("Remove-completely mode\n");
    {
        auto r = s;
        r.shortenPauses = false;
        const auto d2  = detectSilence (an.detectorDb, an.frameSize, src.size(), fs, r);
        const auto el2 = buildEditList (d2.keeps, src.size(), xf, EditMode::Cut);
        const double pause = toSec (el2.srcToDst (sec (5.0)) - el2.srcToDst (sec (3.0)));
        check (std::abs (pause - 0.2) < 0.025, "pause becomes just the padding (2 x 100 ms)", pause);
    }

    std::printf ("Mute-in-place mode\n");
    {
        const auto elM  = buildEditList (det.keeps, src.size(), xf, EditMode::Mute);
        const auto outM = render (src, elM);
        check (elM.length == src.size(), "output length unchanged (stays in sync with other tracks)", toSec (elM.length));
        check (interiorError (src, outM, elM) == 0.0f, "speech untouched", interiorError (src, outM, elM));
        float inCut = 0.0f;
        for (const auto& c : det.cuts)
            for (SampleIndex i = c.start + xf; i < c.end - xf; ++i)
                inCut = std::max (inCut, std::abs (outM.l[(size_t) i]));
        check (inCut == 0.0f, "dead air is digital silence", inCut);
    }

    std::printf ("Restoring a pause by hand\n");
    {
        const auto d3 = detectSilence (an.detectorDb, an.frameSize, src.size(), fs, s, { sec (4.0) });
        check (d3.cuts.size() == 2 && d3.restored.size() == 1, "double-clicking the 3-5 s pause keeps it", (double) d3.cuts.size());
    }

    std::printf ("Heavy hum (-30 dBFS, louder than the threshold)\n");
    {
        const auto hum  = makeSignal (8.0, voice, -30.0f, -55.0f);
        const auto anH  = analyse (hum);
        const auto dH   = detectSilence (anH.detectorDb, anH.frameSize, hum.size(), fs, s);
        check (dH.cuts.size() == 3, "same 3 cuts found: detector filter ignores the hum", (double) dH.cuts.size());
        const auto anRaw = analyse (hum, 20.0f);
        const auto dRaw  = detectSilence (anRaw.detectorDb, anRaw.frameSize, hum.size(), fs, s);
        check (dRaw.cuts.empty(), "...whereas with the filter at 20 Hz the hum looks like speech", (double) dRaw.cuts.size());
    }

    std::printf ("Edge cases\n");
    {
        const auto quiet = makeSignal (3.0, {});
        const auto anQ   = analyse (quiet);
        const auto dQ    = detectSilence (anQ.detectorDb, anQ.frameSize, quiet.size(), fs, s);
        check (! dQ.speechFound && dQ.cuts.empty() && dQ.keeps.size() == 1, "no speech at all: nothing is cut", (double) dQ.cuts.size());

        auto click = makeSignal (4.0, { { 1.0, 1.02 }, { 2.0, 3.0 } }); // 20 ms bump at 1 s
        const auto anC = analyse (click);
        const auto dC  = detectSilence (anC.detectorDb, anC.frameSize, click.size(), fs, s);
        check (! covered (dC.keeps, sec (1.0), sec (1.02)), "20 ms click in the silence is cut, not treated as speech", (double) dC.cuts.size());
    }

    std::printf ("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
