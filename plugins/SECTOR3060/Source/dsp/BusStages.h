#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include "Storage.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace mpc
{
/* -------- clock jitter (§4.4) ----------------------------------------------
   One source per instance. Two slow LFOs plus lowpassed noise, ±1. Depth is
   smoothed over 20 ms. Bit-exact bypass at 0 %.
   -------------------------------------------------------------------------- */
class JitterSource
{
public:
    void prepare (double sampleRate)
    {
        sr = (float) juce::jmax (8000.0, sampleRate);
        smoothCoef = std::exp (-1.0f / (0.020f * sr));
        noiseCoef = std::exp (-2.0f * juce::MathConstants<float>::pi * 200.0f / sr);
    }

    void reset() { depthSmoothed = 0.0f; noise = 0.0f; }

    float next (float depthPct) noexcept
    {
        const float target = juce::jlimit (0.0f, 1.0f, depthPct / 100.0f) * 0.01f;

        phase1 += 0.13f / sr;
        phase2 += 0.70f / sr;
        phase1 -= std::floor (phase1);
        phase2 -= std::floor (phase2);

        noise = noiseCoef * noise + (1.0f - noiseCoef) * nextNoise();

        const float signal = 0.45f * std::sin (phase1 * juce::MathConstants<float>::twoPi)
                           + 0.35f * std::sin (phase2 * juce::MathConstants<float>::twoPi)
                           + 0.20f * juce::jlimit (-1.0f, 1.0f, noise * 6.0f);

        depthSmoothed = target + smoothCoef * (depthSmoothed - target);
        return 1.0f + depthSmoothed * signal;
    }

private:
    float nextNoise() noexcept
    {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return (float) (int32_t) rng * 4.6566129e-10f;
    }

    float sr = 48000.0f;
    float smoothCoef = 0.999f;
    float noiseCoef = 0.97f;
    float depthSmoothed = 0.0f;
    float noise = 0.0f;
    float phase1 = 0.0f;
    float phase2 = 0.0f;
    uint32_t rng = 0x1f123bb5u;
};

/* -------- DriveStage (§7) ---------------------------------------------------
   Gain into an asymmetric 2x-evaluated tanh with a DC blocker. Delay-free, so
   the reported latency never changes with drive.
   -------------------------------------------------------------------------- */
class DriveStage
{
public:
    void prepare (double sampleRate)
    {
        dcCoef = 1.0f - (2.0f * juce::MathConstants<float>::pi * 18.0f / (float) sampleRate);
        reset();
    }

    void reset() { dcL = dcR = prevL = prevR = 0.0f; }

    float process (float x) noexcept = delete;

    void process (float& l, float& r) noexcept
    {
        const float g = std::pow (10.0f, juce::jlimit (0.0f, 24.0f, driveDb) / 20.0f);
        const float norm = 1.0f / std::pow (juce::jmax (1.0f, g), 0.7f);

        // 2x evaluation at the midpoint (fixed, delay-free).
        const float midL = 0.5f * (prevL + l);
        const float midR = 0.5f * (prevR + r);
        prevL = l;
        prevR = r;

        const float yl = 0.5f * (sat (midL * g) + sat (l * g)) * norm;
        const float yr = 0.5f * (sat (midR * g) + sat (r * g)) * norm;

        const float outL = yl - dcL;
        const float outR = yr - dcR;
        dcL = yl - outL * dcCoef;
        dcR = yr - outR * dcCoef;

        l = outL;
        r = outR;
    }

    void setDriveDb (float db) noexcept { driveDb = db; }
    float getDriveDb() const noexcept { return driveDb; }

private:
    static float sat (float x) noexcept
    {
        const float t = std::tanh (x * 1.15f);
        return t - 0.06f * t * t; // slight asymmetry: even harmonics
    }

    float driveDb = 6.0f;
    float dcCoef = 0.997f;
    float dcL = 0.0f, dcR = 0.0f;
    float prevL = 0.0f, prevR = 0.0f;
};

/* -------- ConverterStage (§4.1/§4.2) ---------------------------------------
   MPC60: µ-law compress -> quantize in the companded domain -> expand, then a
   dry/wet blend with linear 12-bit quantization. compand = 0 is therefore
   bit-exact linear quantization, not a bypass. MPC3000: 16-bit linear with
   TPDF dither and a delay-free 2x quantization kernel + 0.45 fs lowpass.
   -------------------------------------------------------------------------- */
class ConverterStage
{
public:
    void prepare (double sampleRate)
    {
        sr = (float) juce::jmax (8000.0, sampleRate);
        lpCoef = 1.0f - std::exp (-2.0f * juce::MathConstants<float>::pi * 0.45f);
        reset();
    }

    void reset()
    {
        prevL = prevR = 0.0f;
        lpL = lpR = 0.0f;
    }

    /* v1.4 output DAC. The storage word (12-bit non-linear / 16-bit) is
       applied per voice as samples are read; what reaches the bus is the
       digital mix going into a 16-bit DAC (MPC60: Burr-Brown PCM54HP). The
       mix clips at full scale like an integer accumulator. */
    void processDac (float& l, float& r) noexcept
    {
        l = quantiseLinear (l, 32768.0f);
        r = quantiseLinear (r, 32768.0f);
    }

    void process (float& l, float& r, int engineMode, float compandPct, int bits) noexcept
    {
        if (engineMode == 0)
            processMpc60 (l, r, compandPct, bits);
        else
            processMpc3000 (l, r);
    }

private:
    
    void processMpc60 (float& l, float& r, float compandPct, int bits) noexcept
    {
        l = storeWord (l, bits, compandPct);
        r = storeWord (r, bits, compandPct);
    }

    float tpdf() noexcept
    {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        const float a = (float) (int32_t) rng * 4.6566129e-10f;
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        const float b = (float) (int32_t) rng * 4.6566129e-10f;
        return (a - b); // triangular, ±1 LSB at 16-bit scale
    }

    void processMpc3000 (float& l, float& r) noexcept
    {
        auto q = [this] (float x) noexcept
        {
            const float d = tpdf() * (1.0f / 65536.0f);
            return std::round (juce::jlimit (-1.0f, 1.0f, x + d) * 32768.0f) / 32768.0f;
        };

        const float midL = 0.5f * (prevL + l);
        const float midR = 0.5f * (prevR + r);

        const float yl = 0.25f * q (prevL) + 0.5f * q (midL) + 0.25f * q (l);
        const float yr = 0.25f * q (prevR) + 0.5f * q (midR) + 0.25f * q (r);

        prevL = l;
        prevR = r;

        // Gentle 0.45 fs lowpass after quantization.
        lpL += lpCoef * (yl - lpL);
        lpR += lpCoef * (yr - lpR);

        l = lpL;
        r = lpR;
    }

    float sr = 48000.0f;
    float lpCoef = 0.9f;
    float prevL = 0.0f, prevR = 0.0f;
    float lpL = 0.0f, lpR = 0.0f;
    uint32_t rng = 0x2545f491u;
};

/* -------- TPT SVF lowpass (§7) --------------------------------------------- */
class TptLowpass
{
public:
    void reset() { ic1 = ic2 = 0.0f; }

    void setCoefficients (float cutoffHz, float q, double sampleRate) noexcept
    {
        const float nyquist = (float) (sampleRate * 0.5);
        const float fc = juce::jlimit (20.0f, nyquist * 0.92f, cutoffHz);
        const float g = std::tan (juce::MathConstants<float>::pi * fc / (float) sampleRate);
        const float k = 1.0f / juce::jlimit (0.5f, 20.0f, q);

        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    float process (float x) noexcept
    {
        const float v3 = x - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;

        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;

        if (! std::isfinite (ic1) || ! std::isfinite (ic2))
            reset();

        return v2;
    }

private:
    float ic1 = 0.0f, ic2 = 0.0f;
    float a1 = 1.0f, a2 = 0.0f, a3 = 0.0f;
};

/* -------- EngineTone (v1.4) ------------------------------------------------
   The analog output stage of each machine, after the model and before the
   master filter, so the engine choice stays audible whatever NAM is loaded.

   MPC60: non-oversampled 16-bit DAC (PCM54HP) into an analog reconstruction
   low-pass; the documented response is 18 kHz (Music Technology, Apr 1988).
   Modelled as a 4-pole Butterworth at min (18 kHz, 0.45 x clock), so turning
   the clock down closes the filter like re-clocking the box would. The
   stair-step droop comes from the voice's zero-order hold, not from here.
   A light op-amp saturation sits on top.

   MPC3000: 16-bit, 44.1 kHz, 20 Hz-20 kHz; an oversampled converter, so the
   audio band is flat and the analog filter sits above it. Clean output stage
   with a little low-end weight (voicing, not a measured curve).

   The filter order / exact corner of the MPC60 is not published: it is an
   approximation that meets the documented bandwidth.
   -------------------------------------------------------------------------- */
class EngineTone
{
public:
    void prepare (double sampleRate)
    {
        sr = juce::jmax (8000.0, sampleRate);
        lowCoef = 1.0f - std::exp (-2.0f * juce::MathConstants<float>::pi * 110.0f / (float) sr);
        lastCorner = -1.0f;
        setClock (clockHz);
        reset();
    }

    void reset()
    {
        lowL = lowR = 0.0f;
        for (auto* f : { &a1L, &a2L, &a1R, &a2R })
            f->reset();
    }

    /* Block rate: the reconstruction corner follows the DAC clock. */
    void setClock (double newClockHz) noexcept
    {
        clockHz = juce::jlimit (2000.0, 192000.0, newClockHz);
        const float corner = (float) juce::jmin (18000.0, 0.45 * clockHz);

        if (std::abs (corner - lastCorner) < 1.0f)
            return;

        lastCorner = corner;
        // 4-pole Butterworth = two 2-pole sections, Q 0.5412 and 1.3066.
        a1L.setCoefficients (corner, 0.5412f, sr);
        a1R.setCoefficients (corner, 0.5412f, sr);
        a2L.setCoefficients (corner, 1.3066f, sr);
        a2R.setCoefficients (corner, 1.3066f, sr);
    }

    float getReconstructionCorner() const noexcept { return lastCorner; }

    void process (float& l, float& r, int engineMode) noexcept
    {
        if (engineMode == 0)
            processMpc60 (l, r);
        else
            processMpc3000 (l, r);
    }

private:
    static float soft (float x, float drive) noexcept
    {
        return std::tanh (x * drive) / drive;
    }

    void processMpc60 (float& l, float& r) noexcept
    {
        float yl = a2L.process (a1L.process (l));
        float yr = a2R.process (a1R.process (r));

        // Op-amp output stage: unity at low level, rounds the peaks.
        yl = 0.7f * yl + 0.3f * soft (yl, 1.6f);
        yr = 0.7f * yr + 0.3f * soft (yr, 1.6f);

        l = yl;
        r = yr;
    }

    void processMpc3000 (float& l, float& r) noexcept
    {
        lowL += lowCoef * (l - lowL);
        lowR += lowCoef * (r - lowR);

        l = soft (l, 1.06f) + 0.20f * lowL;
        r = soft (r, 1.06f) + 0.20f * lowR;
    }

    double sr = 48000.0;
    double clockHz = 40000.0;
    float lastCorner = -1.0f;
    float lowCoef = 0.014f;
    float lowL = 0.0f, lowR = 0.0f;
    TptLowpass a1L, a2L, a1R, a2R;
};

class OutputFilter
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        cutoffSmoothed = 14000.0f;
        qSmoothed = 2.5f;
        smoothCoef = (float) std::exp (-1.0 / (0.020 * sr));
        left.reset();
        right.reset();
        update();
    }

    void reset()
    {
        left.reset();
        right.reset();
    }

    void setTargets (float cutoff, float q) noexcept
    {
        cutoffTarget = juce::jlimit (100.0f, 20000.0f, cutoff);
        qTarget = juce::jlimit (0.5f, 10.0f, q);
    }

    void update() noexcept
    {
        cutoffSmoothed = cutoffTarget + smoothCoef * (cutoffSmoothed - cutoffTarget);
        qSmoothed = qTarget + smoothCoef * (qSmoothed - qTarget);
        left.setCoefficients (cutoffSmoothed, qSmoothed, sr);
        right.setCoefficients (cutoffSmoothed, qSmoothed, sr);
    }

    void process (float& l, float& r) noexcept
    {
        l = left.process (l);
        r = right.process (r);
    }

private:
    TptLowpass left, right;
    double sr = 48000.0;
    float cutoffSmoothed = 14000.0f, qSmoothed = 2.5f;
    float cutoffTarget = 14000.0f, qTarget = 2.5f;
    float smoothCoef = 0.999f;
};

/* -------- MasterBus limiter (§7) -------------------------------------------
   1 ms lookahead, 0.5 ms attack, 80 ms release, -0.3 dBFS ceiling. The
   lookahead length is fixed at construction, so PDC never changes.
   -------------------------------------------------------------------------- */
class MasterLimiter
{
public:
    void prepare (double sampleRate)
    {
        lookahead = juce::jmax (1, (int) std::lround (0.001 * sampleRate));
        ringL.assign ((size_t) lookahead, 0.0f);
        ringR.assign ((size_t) lookahead, 0.0f);
        index = 0;
        env = 0.0f;
        gainSm = 1.0f;
        releaseCoef = (float) std::exp (-1.0 / (0.080 * sampleRate));
        ceiling = std::pow (10.0f, -0.3f / 20.0f);
        reduction = 1.0f;
    }

    int getLatencySamples() const noexcept { return lookahead; }

    void process (float& l, float& r) noexcept
    {
        if ((int) ringL.size() != lookahead)
            return;

        const float dl = ringL[(size_t) index];
        const float dr = ringR[(size_t) index];
        ringL[(size_t) index] = l;
        ringR[(size_t) index] = r;
        index = (index + 1) % lookahead;

        const float peak = juce::jmax (std::abs (l), std::abs (r));
        env = peak > env ? peak : env * releaseCoef;

        /* Instant attack is safe here *because* of the lookahead: `env` already
           sees the peak that will leave the ring `lookahead` samples from now,
           so applying the gain immediately attenuates the future peak, not the
           present one. A smoothed attack let the peak through ~0.04 dB hot. */
        const float target = env > ceiling ? ceiling / juce::jmax (1.0e-6f, env) : 1.0f;

        if (target < gainSm)
            gainSm = target;
        else
            gainSm = target + releaseCoef * (gainSm - target);

        l = dl * gainSm;
        r = dr * gainSm;

        reduction = gainSm;
    }

    float getGainReduction() const noexcept { return 1.0f - reduction; }
    float getCeiling() const noexcept { return ceiling; }

private:
    std::vector<float> ringL, ringR;
    int lookahead = 48;
    int index = 0;
    float env = 0.0f;
    float gainSm = 1.0f;
    float releaseCoef = 0.9999f;
    float ceiling = 0.966f;
    float reduction = 1.0f;
};
} // namespace mpc
