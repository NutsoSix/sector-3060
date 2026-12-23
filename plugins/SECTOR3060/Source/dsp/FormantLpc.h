#pragma once

#include <juce_core/juce_core.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace mpc
{
/* -------- formant shift (v1.7) ----------------------------------------------
   Moves the spectral envelope (the "throat") of a voice up or down and leaves
   its pitch and timing alone.

   Every hop the envelope A1 of the hit is found by linear prediction, the same
   envelope is redrawn stretched along the frequency axis (A2), and the voice
   runs through A1 / A2: the first half takes the old envelope off, the second
   puts the moved one on. The result is level matched, so the knob changes the
   character and not the loudness. The analysis looks ahead in the sample
   itself, so the attack is right and nothing is delayed. No allocation.
   -------------------------------------------------------------------------- */
class FormantLpc
{
public:
    static constexpr int kOrder  = 24;
    static constexpr int kPast   = 512;
    static constexpr int kAhead  = 512;    // including the current sample
    static constexpr int kWindow = kPast + kAhead;
    static constexpr int kHop    = 256;

    void reset() noexcept
    {
        std::fill (std::begin (ring), std::end (ring), 0.0f);
        ringPos = 0;
        counter = 0;
        running = false;
        fresh = true;
        cur = old = Filter();
    }

    void setShift (float semis) noexcept   { shift = juce::jlimit (-12.0f, 12.0f, semis); }

    /* `ahead (float* out, int n)` writes the n samples that follow x. */
    template <typename Ahead>
    float process (float x, double sampleRate, Ahead&& ahead) noexcept
    {
        const bool wanted = std::abs (shift) > 0.02f;

        if (! running && ! wanted)
        {
            push (x);
            fresh = false;
            return x;
        }

        if (! running)
        {
            running = true;
            counter = 0;
            cur = old = Filter();
            for (int k = 0; k < kOrder; ++k)
                cur.y[k] = past (k);
        }

        if (counter == 0)
        {
            old = cur;

            if (wanted)
            {
                float w[kWindow];
                std::memcpy (w, ring + ringPos, sizeof (float) * (size_t) kPast);   // oldest first
                w[kPast] = x;
                ahead (w + kPast + 1, kAhead - 1);
                design (w, sampleRate, std::pow (2.0f, shift / 12.0f), cur);
            }
            else
            {
                cur.identity();
            }

            if (fresh)          // the first samples of a hit: nothing to fade from
                old.copyCoefficients (cur);
            fresh = false;
        }

        const float a = run (old, x);
        const float b = run (cur, x);
        const float w = (float) (counter + 1) / (float) kHop;
        push (x);

        if (++counter >= kHop)
        {
            counter = 0;
            if (! wanted && cur.isIdentity)
                running = false;
        }

        const float out = a + (b - a) * w;
        return std::isfinite (out) ? out : x;
    }

private:
    struct Filter
    {
        float num[kOrder] {};
        float den[kOrder] {};
        float y[kOrder] {};       // newest first
        float gain = 1.0f;
        bool  isIdentity = true;

        void identity() noexcept
        {
            std::fill (std::begin (num), std::end (num), 0.0f);
            std::fill (std::begin (den), std::end (den), 0.0f);
            gain = 1.0f;
            isIdentity = true;
        }

        void copyCoefficients (const Filter& o) noexcept
        {
            std::copy (std::begin (o.num), std::end (o.num), std::begin (num));
            std::copy (std::begin (o.den), std::end (o.den), std::begin (den));
            gain = o.gain;
            isIdentity = o.isIdentity;
        }
    };

    static constexpr int kBins = 256;

    struct Tables
    {
        float cosine[2 * kBins] {};
        float window[kWindow] {};
        Tables()
        {
            for (int i = 0; i < 2 * kBins; ++i)
                cosine[i] = (float) std::cos (juce::MathConstants<double>::pi * i / kBins);
            for (int i = 0; i < kWindow; ++i)
                window[i] = (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * (i + 0.5) / kWindow));
        }
    };
    inline static const Tables tables;

    float past (int k) const noexcept { return ring[ringPos + kPast - 1 - k]; }

    void push (float x) noexcept
    {
        ring[ringPos] = ring[ringPos + kPast] = x;
        ringPos = (ringPos + 1) % kPast;
    }

    float run (Filter& f, float x) const noexcept
    {
        float v = x, fb = 0.0f;
        for (int k = 0; k < kOrder; ++k)
        {
            v  += f.num[k] * past (k);
            fb += f.den[k] * f.y[k];
        }
        v = v * f.gain - fb;

        std::memmove (f.y + 1, f.y, sizeof (float) * (size_t) (kOrder - 1));
        f.y[0] = std::abs (v) > 1.0e-15f ? v : 0.0f;
        return v;
    }

    /* Levinson-Durbin. a[0..kOrder-1] are the coefficients after the leading 1. */
    static bool levinson (const double* r, float* a) noexcept
    {
        double c[kOrder + 1] {}, t[kOrder + 1] {};
        double e = r[0];
        if (! (e > 0.0))
            return false;

        c[0] = 1.0;
        for (int m = 1; m <= kOrder; ++m)
        {
            double s = r[m];
            for (int k = 1; k < m; ++k)
                s += c[k] * r[m - k];

            const double q = -s / e;
            if (! (std::abs (q) < 1.0))
                return false;

            for (int k = 1; k < m; ++k)
                t[k] = c[k] + q * c[m - k];
            for (int k = 1; k < m; ++k)
                c[k] = t[k];
            c[m] = q;
            e *= 1.0 - q * q;
        }

        for (int k = 0; k < kOrder; ++k)
            a[k] = (float) c[k + 1];
        return true;
    }

    static void design (const float* x, double sampleRate, float ratio, Filter& f) noexcept
    {
        // Pre-emphasis keeps the overall tilt (a kick's weight) out of the
        // envelope, so only the resonances move.
        float d[kWindow];
        d[0] = 0.0f;
        for (int i = 1; i < kWindow; ++i)
            d[i] = (x[i] - 0.9f * x[i - 1]) * tables.window[i];

        double r[kOrder + 1];
        for (int k = 0; k <= kOrder; ++k)
        {
            float s = 0.0f;
            for (int i = k; i < kWindow; ++i)
                s += d[i] * d[i - k];
            // 60 Hz lag window: follow the envelope, not the single harmonics
            const double g = juce::MathConstants<double>::twoPi * 60.0 * k / sampleRate;
            r[k] = (double) s * std::exp (-0.5 * g * g);
        }

        if (r[0] < 1.0e-9)       // silence
        {
            f.identity();
            return;
        }
        r[0] *= 1.0001;

        float a1[kOrder], a2[kOrder];
        if (! levinson (r, a1))
        {
            f.identity();
            return;
        }

        // The envelope on a frequency grid, then the same curve stretched.
        double p[kBins + 1];
        for (int b = 0; b <= kBins; ++b)
        {
            float re = 1.0f, im = 0.0f;
            for (int k = 1; k <= kOrder; ++k)
            {
                const int i = (b * k) & (2 * kBins - 1);
                re += a1[k - 1] * tables.cosine[i];
                im += a1[k - 1] * tables.cosine[(i + kBins / 2) & (2 * kBins - 1)];   // -sin
            }
            p[b] = 1.0 / juce::jmax (1.0e-9, (double) (re * re + im * im));
        }

        std::fill (std::begin (r), std::end (r), 0.0);
        for (int b = 0; b <= kBins; ++b)
        {
            const float at = juce::jmin ((float) kBins, (float) b / ratio);
            const int i = juce::jmin (kBins - 1, (int) at);
            const double v = (p[i] + (p[i + 1] - p[i]) * (double) (at - (float) i))
                           * (b == 0 || b == kBins ? 0.5 : 1.0);
            for (int k = 0; k <= kOrder; ++k)
                r[k] += v * (double) tables.cosine[(b * k) & (2 * kBins - 1)];
        }
        r[0] *= 1.0001;

        if (! levinson (r, a2))
        {
            f.identity();
            return;
        }

        // Level match over the same window.
        double in = 0.0, out = 0.0;
        float xs[kOrder] {}, ys[kOrder] {};
        for (int i = 0; i < kWindow; ++i)
        {
            const float s = x[i] * tables.window[i];
            float v = s;
            for (int k = 0; k < kOrder; ++k)
                v += a1[k] * xs[k] - a2[k] * ys[k];
            std::memmove (xs + 1, xs, sizeof (float) * (size_t) (kOrder - 1));
            std::memmove (ys + 1, ys, sizeof (float) * (size_t) (kOrder - 1));
            xs[0] = s;
            ys[0] = v;
            in  += (double) s * s;
            out += (double) v * v;
        }

        if (! (out > 1.0e-12) || ! std::isfinite (out))
        {
            f.identity();
            return;
        }

        std::copy (a1, a1 + kOrder, f.num);
        std::copy (a2, a2 + kOrder, f.den);
        f.gain = (float) juce::jlimit (0.001, 100.0, std::sqrt (in / out));
        f.isIdentity = false;
    }

    float  ring[2 * kPast] {};
    int    ringPos = 0;
    int    counter = 0;
    float  shift = 0.0f;
    bool   running = false;
    bool   fresh = true;
    Filter cur, old;
};
} // namespace mpc
