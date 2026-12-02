#pragma once

// Detector filters. Used only to decide what counts as speech; the audio you
// export is never filtered.

#include <algorithm>
#include <cmath>

namespace deadair
{

// 2nd-order high-pass section (RBJ cookbook), transposed direct form II.
class HighPass
{
public:
    void setCutoff (double sampleRate, double hz, double q) noexcept
    {
        hz = std::clamp (hz, 1.0, 0.45 * sampleRate);
        const double w0    = 2.0 * 3.14159265358979323846 * hz / sampleRate;
        const double cosw  = std::cos (w0);
        const double alpha = std::sin (w0) / (2.0 * q);
        const double a0    = 1.0 + alpha;
        b0 = (float) (((1.0 + cosw) * 0.5) / a0);
        b1 = (float) (-(1.0 + cosw) / a0);
        b2 = b0;
        a1 = (float) ((-2.0 * cosw) / a0);
        a2 = (float) ((1.0 - alpha) / a0);
    }

    void reset() noexcept { z1 = z2 = 0.0f; }

    float process (float x) noexcept
    {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }

private:
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float z1 = 0, z2 = 0;
};

// 4th-order Butterworth high-pass (24 dB/oct): two cascaded sections.
// At the default 120 Hz it takes 60 Hz hum down ~24 dB and 50 Hz ~30 dB.
class HighPass4
{
public:
    void setCutoff (double sampleRate, double hz) noexcept
    {
        a.setCutoff (sampleRate, hz, 0.54119610014619698);
        b.setCutoff (sampleRate, hz, 1.30656296487637652);
    }
    void reset() noexcept { a.reset(); b.reset(); }
    float process (float x) noexcept { return b.process (a.process (x)); }

private:
    HighPass a, b;
};

} // namespace deadair
