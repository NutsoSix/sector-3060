#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <cmath>

namespace mpc
{
/* -------- sample storage word (v1.4) ----------------------------------------
   What a stored sample value looks like inside the machine.

   MPC60: "12 bit non-linear" at 40 kHz (Roger Linn Design FAQ), documented as
   quieter than 12-bit linear. The exact curve is not published, so a µ-law
   compander stands in for it: compress, quantise in the companded domain,
   expand. `compandPct` blends from plain linear (0 %) to the full curve.

   MPC3000: 16-bit linear.

   bits <= 0 means "no storage stage" (used by unit tests that drive a voice
   without a machine attached).
   -------------------------------------------------------------------------- */
inline float quantiseLinear (float x, float steps) noexcept
{
    return std::round (juce::jlimit (-1.0f, 1.0f, x) * steps) / steps;
}

inline float storeWord (float x, int bits, float compandPct) noexcept
{
    if (bits <= 0)
        return x;

    const float n = std::pow (2.0f, (float) juce::jlimit (4, 16, bits) - 1.0f);
    const float w = juce::jlimit (0.0f, 1.0f, compandPct / 100.0f);

    if (w < 1.0e-4f)
        return quantiseLinear (x, n);

    const float mu = 512.0f * w;
    const float logMu = std::log (1.0f + mu);

    const float lin = quantiseLinear (x, n);
    const float ax = std::abs (x);
    const float c = (x < 0.0f ? -1.0f : 1.0f) * std::log (1.0f + mu * juce::jmin (1.0f, ax)) / logMu;
    const float cq = quantiseLinear (c, n);
    const float expanded = (cq < 0.0f ? -1.0f : 1.0f)
                         * (std::pow (1.0f + mu, std::abs (cq)) - 1.0f) / mu;
    return (1.0f - w) * lin + w * expanded;
}

/* Precomputed form for the per-voice read path: pow/log of the constants are
   done once per block instead of per stored sample. */
struct StorageWord
{
    int   bits = 0;
    float steps = 32768.0f;
    float w = 0.0f;
    float mu = 0.0f;
    float invLogMu = 0.0f;
    float onePlusMu = 1.0f;
    float invMu = 0.0f;

    void set (int newBits, float compandPct) noexcept
    {
        bits = newBits;
        if (bits <= 0)
            return;

        steps = std::pow (2.0f, (float) juce::jlimit (4, 16, bits) - 1.0f);
        w = juce::jlimit (0.0f, 1.0f, compandPct / 100.0f);
        mu = 512.0f * w;
        onePlusMu = 1.0f + mu;
        invLogMu = mu > 0.0f ? 1.0f / std::log (onePlusMu) : 0.0f;
        invMu = mu > 0.0f ? 1.0f / mu : 0.0f;
    }

    bool active() const noexcept { return bits > 0; }

    float operator() (float x) const noexcept
    {
        if (bits <= 0)
            return x;

        const float lin = quantiseLinear (x, steps);
        if (w < 1.0e-4f)
            return lin;

        const float sign = x < 0.0f ? -1.0f : 1.0f;
        const float c = sign * std::log (1.0f + mu * juce::jmin (1.0f, std::abs (x))) * invLogMu;
        const float cq = quantiseLinear (c, steps);
        const float expanded = (cq < 0.0f ? -1.0f : 1.0f)
                             * (std::pow (onePlusMu, std::abs (cq)) - 1.0f) * invMu;
        return (1.0f - w) * lin + w * expanded;
    }
};
} // namespace mpc
