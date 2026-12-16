#pragma once

#include "SampleStore.h"
#include "Storage.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mpc
{
struct RenderContext
{
    double sampleRate = 48000.0;
    double clockHz = 40000.0;
    float  jitterFactor = 1.0f;   // 1 + depth * slow noise (clock domain only)
    bool   zohRead = true;        // MPC60-style zero-order hold; false = interpolated (MPC3000)

    /* v1.4 machine fields. The clock is tape speed relative to the engine's
       own rate, so the stock clock plays a sample at its original pitch
       (MPC60 40 kHz, MPC3000 44.1 kHz). storeBits <= 0 disables the storage
       stage (bare voice, used by unit tests). */
    double nativeClockHz = 44100.0;
    int    storeBits = 0;
    float  compandPct = 0.0f;
};

/* -------- ClockResampler (§4.3/§4.4) ---------------------------------------
   A fractional read pointer advanced once per DAC clock tick. The output is
   held between ticks, so clock-down artifacts exist even at unity pitch. The
   hold interval (not the step) is jittered: average pitch never moves.
   -------------------------------------------------------------------------- */
struct ClockReader
{
    double pos = 0.0;
    double step = 1.0;
    float  hold = 1.0f;
    float  acc = 0.0f;
    float  held = 0.0f;
    float  prevHeld = 0.0f;
    bool   primed = false;
    bool   interpolate = false;   // first-order hold between ticks (oversampled DAC)

    void prepare (double hostRate, double clockHz, float jitterFactor) noexcept
    {
        const double holdSamples = (hostRate / juce::jmax (2000.0, clockHz)) * (double) jitterFactor;
        hold = (float) juce::jlimit (0.05, 64.0, holdSamples);
    }

    void reset (double startPos, float initialValue) noexcept
    {
        pos = startPos;
        acc = hold;
        held = initialValue;
        prevHeld = initialValue;
        primed = false;
    }

    template <typename Reader>
    float tick (const Reader& read) noexcept
    {
        acc += 1.0f;

        int guard = 0;
        while (acc >= hold && guard++ < 16)
        {
            acc -= hold;
            pos += step * (double) hold;
            prevHeld = held;
            held = read (pos);
            primed = true;
        }

        if (interpolate && hold > 1.0f)
            return prevHeld + (held - prevHeld) * juce::jlimit (0.0f, 1.0f, acc / hold);

        return held;
    }
};

/* -------- sampled-pad decay (v1.4.1) ----------------------------------------
   An imported sample holds at full sustain so the whole file plays. Until
   v1.4.1 that left DECAY (and the matrix ENV DECAY route) with nothing to do
   on such a pad. Now, while the pad's sustain is at full, DECAY is read
   against its 380 ms default: at or above the default the slice plays whole,
   below it the slice fades out (-60 dB) at that fraction of its own length.
   A pad whose sustain was lowered in ENV keeps the absolute decay in ms.
   -------------------------------------------------------------------------- */
struct DecayShape { float decayMs = 380.0f; float sustain = 0.0f; };

inline DecayShape sampleDecayShape (float decayMs, float sustain, double sliceSeconds) noexcept
{
    if (sustain < 0.999f || sliceSeconds <= 0.0)
        return { decayMs, sustain };

    const float ratio = decayMs / kDefaultDecayMs;

    if (ratio >= 0.999f)
        return { decayMs, 1.0f };

    const double ms = sliceSeconds * 1000.0 * (double) juce::jmax (0.01f, ratio);
    return { (float) juce::jlimit (20.0, 600000.0, ms), 0.0f };
}

/* -------- one voice -------------------------------------------------------- */

struct VoiceTrigger
{
    int   slot = 0;
    int   pad = 0;
    float velocity = 1.0f;
    float pitchSemis = 0.0f;
    float decayMs = 380.0f;
    float attackMs = 0.8f;
    float sustain = 0.0f;
    float releaseMs = 5.0f;
    float gainDb = 0.0f;
    float pan = 0.0f;
    float trimStart = 0.0f;
    float trimEnd = 1.0f;
    bool  reverse = false;
    int   synthType = 0;
    int   chokeGroup = 0;
    float punch = 65.0f;
    float velocityCurve = 0.35f;
    float stretchRatio = 1.0f;     // 0.25 … 3, 1 = untouched
    float formantSemis = 0.0f;     // ±12 st, body tilt (approximation, see below)
    const SampleData* sample = nullptr;

    /* v1.5.0: separate output (0 = main, 1 … 8 = OUT 2 … 9) and the 16 LEVELS
       FILTER variation (per-hit low-pass in Hz, 0 = off). */
    int   output = 0;
    float filterHz = 0.0f;

    /* v1.4.1: a pad without captured memory keeps following the global knobs
       (and NAM matrix routes) while it plays, so turning TUNING, FORMANT, PUNCH
       or STRETCH moves a long imported sample instead of waiting for the next
       hit. padTuning is the pad's own offset on top of the global pitch. */
    bool  followLive = false;
    float padTuning = 0.0f;

    /* Elastic warp pins, absolute 0…1 of the full sample. `source` is where the
       pin sits in the sample; `target` is the output time it should reach.
       Both are converted to trim-relative fractions inside Voice::trigger(). */
    struct WarpPoint { float source = 0.0f; float target = 0.0f; };
    int warpCount = 0;
    WarpPoint warp[kMaxMarkers];
};

class Voice
{
public:
    bool  active = false;
    int   slot = 0;
    int   pad = 0;
    int   chokeGroup = 0;
    int   age = 0;
    int   output = 0;

    void trigger (const VoiceTrigger& t, double sampleRate)
    {
        active = true;
        slot = t.slot;
        pad = t.pad;
        chokeGroup = t.chokeGroup;
        age = 0;
        stage = Stage::Attack;
        env = 0.0f;
        velocity = juce::jlimit (0.0f, 1.0f, t.velocity);
        output = juce::jlimit (0, kNumAuxOuts, t.output);
        lpOn = t.filterHz > 0.0f;
        lpState1 = lpState2 = 0.0f;
        if (lpOn)
            lpCoef = 1.0f - std::exp (-juce::MathConstants<float>::twoPi
                                      * juce::jlimit (40.0f, 20000.0f, t.filterHz)
                                      / (float) juce::jmax (8000.0, sampleRate));

        const float sr = (float) juce::jmax (8000.0, sampleRate);
        attackInc = 1.0f / (juce::jmax (0.05f, t.attackMs) * 0.001f * sr);

        /* Factory voices are generated, not sampled. Stretch and warp still
           have to move them, so the synth gets a virtual duration derived from
           its decay and evolves in warped source time. */
        synthStretch = juce::jlimit (0.25f, 3.0f, t.stretchRatio);
        synthSpan = juce::jlimit (0.12f, 12.0f, (t.decayMs / 1000.0f) * 1.35f);

        float decaySec = juce::jmax (0.02f, t.decayMs / 1000.0f);
        if (t.sample == nullptr)
            decaySec *= synthStretch;

        decayCoef = std::exp (-6.907755f / (decaySec * sr));
        releaseCoef = std::exp (-6.907755f / (juce::jmax (1.0f, t.releaseMs) * 0.001f * sr));
        releaseMs = juce::jmax (1.0f, t.releaseMs);
        sustainLevel = juce::jlimit (0.0f, 1.0f, t.sustain);

        gain = std::pow (10.0f, juce::jlimit (-30.0f, 12.0f, t.gainDb) / 20.0f);

        const float velGain = std::pow (velocity, 1.0f + 3.0f * juce::jlimit (0.0f, 1.0f, t.velocityCurve));
        const float ang = (juce::jlimit (-1.0f, 1.0f, t.pan) + 1.0f) * 0.25f * juce::MathConstants<float>::pi;
        panL = std::cos (ang) * gain * velGain;
        panR = std::sin (ang) * gain * velGain;

        // Transient emphasis: the fast envelope outruns the slow body
        // envelope on a hit, so PUNCH lifts the attack instead of applying a
        // fixed 8 ms gain that was inaudible against the sample's own attack.
        punchAmount = juce::jlimit (0.0f, 1.0f, t.punch / 100.0f);
        punchFast = 0.0f;
        punchSlow = 0.0f;
        punchFastCoef = std::exp (-1.0f / (0.0015f * sr));
        punchSlowCoef = std::exp (-1.0f / (0.060f * sr));

        synthType = t.synthType;
        followLive = t.followLive;
        padTuning = t.padTuning;
        pendingGranularFraction = -1.0;
        basePitchRatio = std::pow (2.0f, juce::jlimit (-36.0f, 36.0f, t.pitchSemis) / 12.0f);
        sampleAge = 0;
        phase = 0.0f;
        phase2 = 0.0f;
        noiseLp = 0.0f;
        synthAcc = 1.0e9f;            // sample the very first generated value
        synthHeld = synthPrev = 0.0f;
        rng = 0x9e3779b9u ^ (uint32_t) (slot * 747796405u + 1u);

        sample = t.sample;
        reverse = t.reverse;
        startIndex = 0;
        endIndex = 1;
        fadeSamples = (int) juce::jmax (1.0f, 0.002f * sr);

        // Build the warp map for both sampled and generated voices.
        buildWarp (t);

        if (sample != nullptr && sample->numSamples() > 1)
        {
            const int n = sample->numSamples();
            int s = (int) std::floor (juce::jlimit (0.0f, 1.0f, t.trimStart) * (float) (n - 1));
            int e = (int) std::floor (juce::jlimit (0.0f, 1.0f, t.trimEnd) * (float) (n - 1));

            if (e <= s + 1)
            {
                s = 0;
                e = n - 1;
            }

            startIndex = s;
            endIndex = e;

            const double startPos = reverse ? (double) e : (double) s;
            clock.reset (startPos, sample->data()[s]);
            clock.step = 1.0;
            clockReady = true;
            sourceRate = sample->sourceRate > 0.0 ? sample->sourceRate : sampleRate;
            stretch = juce::jlimit (0.25f, 3.0f, t.stretchRatio);
            granular = warpActive || std::abs (stretch - 1.0f) > 0.002f;
            granularT = 0.0;
            grainOutputLength = 1.0;
        }
        else
        {
            sample = nullptr;
            clockReady = false;
            granular = false;
            grainOutputLength = 1.0;
        }

        /* Formant: a time-domain sampler cannot move a spectral envelope, so
           this is a resonant body tilt around ~900 Hz. Positive semitones lean
           the peak up and emphasise it, negative ones drop and hollow it out.
           It is audible and repeatable, but it is not formant preservation. */
        setFormant (t.formantSemis);
        formantSvf.reset();
    }

    /* Block rate, before prepareBlock(): a pad without captured memory follows
       the live knobs / matrix while it plays. Captured pads own their values. */
    void setLive (float pitchSemis, float formant, float punch, float stretchRatio) noexcept
    {
        if (! active || ! followLive)
            return;

        basePitchRatio = std::pow (2.0f, juce::jlimit (-36.0f, 36.0f,
                                       juce::jlimit (-36.0f, 36.0f, pitchSemis) + padTuning) / 12.0f);
        punchAmount = juce::jlimit (0.0f, 1.0f, punch / 100.0f);
        setFormant (formant);

        if (sample == nullptr || ! clockReady)
            return;

        const float s = juce::jlimit (0.25f, 3.0f, stretchRatio);

        if (std::abs (s - stretch) <= 1.0e-4f)
            return;

        /* A voice reading straight through the clock switches to the grain
           engine at the point it has reached; prepareBlock() places it. */
        if (! granular)
        {
            const double trimLength = (double) juce::jmax (1, endIndex - startIndex);
            const double done = reverse ? ((double) endIndex - clock.pos)
                                        : (clock.pos - (double) startIndex);
            pendingGranularFraction = juce::jlimit (0.0, 1.0, done / trimLength);
        }

        stretch = s;
    }

    bool followsLive() const noexcept { return followLive; }

    void kill (bool fast = false)
    {
        if (! active)
            return;

        if (fast)
        {
            active = false;
            env = 0.0f;
            stage = Stage::Off;
        }
        else
        {
            stage = Stage::Release;
            releaseCoef = std::exp (-6.907755f / (0.005f * juce::jmax (8000.0f, hostRate)));
        }
    }

    /* MIDI note-off: hold pads release; pad clicks never call this, so a short
       mouse click still plays a long sample to its trim end. */
    void noteOff()
    {
        if (! active || stage == Stage::Off || stage == Stage::Release)
            return;

        stage = Stage::Release;
        releaseCoef = std::exp (-6.907755f
                                / (juce::jmax (1.0f, releaseMs) * 0.001f
                                   * juce::jmax (8000.0f, hostRate)));
    }

    /* Pad retrigger: the previous hit fades over 2 ms (§3). */
    void retrigger()
    {
        if (! active)
            return;

        stage = Stage::Release;
        releaseCoef = std::exp (-6.907755f / (0.002f * juce::jmax (8000.0f, hostRate)));
    }

    float getEnv() const noexcept { return env; }

    /* Called once per block: retunes the read step and clock hold. */
    void prepareBlock (const RenderContext& ctx)
    {
        const double clockRatio = juce::jlimit (0.05, 4.0,
            ctx.clockHz / juce::jmax (8000.0, ctx.nativeClockHz));
        const float sr = (float) juce::jmax (8000.0, ctx.sampleRate);

        store.set (ctx.storeBits, ctx.compandPct);
        machine = ctx.storeBits > 0;
        interpolateHold = ! ctx.zohRead;
        synthHold = (float) juce::jlimit (0.05, 64.0,
            (ctx.sampleRate / juce::jmax (2000.0, ctx.clockHz)) * (double) ctx.jitterFactor);

        if (sample != nullptr && clockReady)
        {
            const double rate = (sourceRate / ctx.sampleRate) * (double) basePitchRatio * clockRatio;
            clock.step = reverse ? -rate : rate;
            clock.prepare (ctx.sampleRate, ctx.clockHz, ctx.jitterFactor);
            clock.interpolate = interpolateHold;
            useZoh = ctx.zohRead && std::abs (rate) <= 1.0;

            granularInc = std::abs (rate);
            hop = juce::jlimit (64, 8192, (int) std::lround (0.012 * ctx.sampleRate));

            const double previousLength = grainOutputLength;
            grainOutputLength = juce::jmax (1.0,
                (double) juce::jmax (1, endIndex - startIndex) * (double) stretch
                    / juce::jmax (1.0e-6, granularInc));

            if (pendingGranularFraction >= 0.0)
            {
                // Live stretch engaged mid-voice: continue from where the
                // clock reader got to.
                granular = true;
                granularT = pendingGranularFraction * grainOutputLength;
                pendingGranularFraction = -1.0;
            }
            else if (granular && granularT > 0.0 && previousLength > 1.0
                     && std::abs (grainOutputLength - previousLength) > 0.5)
            {
                // Live pitch / stretch change: keep the progress through the slice.
                granularT *= grainOutputLength / previousLength;
            }
        }

        synthFreqScale = basePitchRatio * (float) clockRatio;
        hostRate = sr;
        hpCoef = juce::jlimit (0.0005f, 0.5f, 900.0f / sr);

        // formant tilt coefficients (block rate — tan() has no business in a
        // per-sample path)
        {
            const float g = std::tan (juce::MathConstants<float>::pi * formantFc / sr);
            const float k = 1.0f / 1.2f;
            formantA1 = 1.0f / (1.0f + g * (g + k));
            formantA2 = g * formantA1;
            formantA3 = g * formantA2;
        }
    }

    void render (const RenderContext& ctx, float& outL, float& outR) noexcept
    {
        juce::ignoreUnused (ctx);

        if (! active)
            return;

        ++age;
        ++sampleAge;

        // ---- envelope -------------------------------------------------------
        switch (stage)
        {
            case Stage::Attack:
                env += attackInc;
                if (env >= 1.0f) { env = 1.0f; stage = Stage::Decay; }
                break;
            case Stage::Decay:
                if (sustainLevel >= 1.0f - 1.0e-5f)
                {
                    env = 1.0f;
                    stage = Stage::Sustain;
                }
                else
                {
                    env = sustainLevel + (env - sustainLevel) * decayCoef;
                    if (env <= sustainLevel + 1.0e-4f)
                    {
                        env = sustainLevel;
                        stage = Stage::Sustain;
                    }
                }
                break;
            case Stage::Sustain:
                env = sustainLevel;
                /* A zero-sustain pad is the classic one-shot drum: once the
                   decay has run out the voice is silent, so free it instead of
                   rendering the rest of a long sample for nothing. */
                if (sustainLevel <= 1.0e-4f)
                {
                    env = 0.0f;
                    stage = Stage::Off;
                    active = false;
                    return;
                }
                break;
            case Stage::Release:
                env *= releaseCoef;
                if (env < 1.0e-4f) { env = 0.0f; stage = Stage::Off; }
                break;
            case Stage::Off:
            default:
                active = false;
                return;
        }

        float mono = 0.0f;

        if (sample != nullptr && clockReady && granular)
        {
            mono = readGranular();

            const float fadeIn = juce::jmin (1.0f, (float) sampleAge / (float) fadeSamples);
            const float remaining = (float) (grainOutputLength - granularT);
            const float fadeOut = juce::jlimit (0.0f, 1.0f, remaining / (float) fadeSamples);
            mono *= fadeIn * fadeOut;

            const bool finished = granularT >= grainOutputLength - 1.0;
            granularT += 1.0;

            if (finished)
            {
                stage = Stage::Off;
                active = false;
            }
        }
        else if (sample != nullptr && clockReady)
        {
            const bool useZohRead = useZoh;

            auto reader = [this, useZohRead] (double pos) noexcept -> float
            {
                return store (useZohRead ? readZoh (pos) : readHermite (pos));
            };

            const double before = clock.pos;
            mono = clock.tick (reader);
            const double after = clock.pos;

            const bool finished = reverse ? (after <= (double) startIndex)
                                          : (after >= (double) endIndex);
            if (finished)
            {
                stage = Stage::Off;
                active = false;
            }

            // 2 ms trims at both ends of the slice (declick, §3).
            const float fadeIn = juce::jmin (1.0f, (float) sampleAge / (float) fadeSamples);
            const int remaining = reverse ? (int) (before - (double) startIndex)
                                          : (int) ((double) endIndex - before);
            const float fadeOut = juce::jlimit (0.0f, 1.0f, (float) remaining / (float) fadeSamples);
            mono *= fadeIn * fadeOut;
        }
        else
        {
            mono = renderSynth();

            /* The factory kit is "sampled" by the machine too: hold the
               generated value at the DAC clock and store it in the machine's
               word, so the default kit carries the MPC60 / MPC3000 sound. */
            if (machine)
            {
                synthAcc += 1.0f;
                if (synthAcc >= synthHold)
                {
                    synthAcc = std::fmod (synthAcc, synthHold);
                    synthPrev = synthHeld;
                    synthHeld = store (mono);
                }

                mono = (interpolateHold && synthHold > 1.0f)
                     ? synthPrev + (synthHeld - synthPrev) * juce::jlimit (0.0f, 1.0f, synthAcc / synthHold)
                     : synthHeld;
            }

            /* The factory voices are one-shot drum generators, not sustaining
               oscillators. Even if a user raises sustain, cap the voice at its
               virtual duration so it cannot run forever. */
            const double outDuration = juce::jmax (0.01f, synthSpan * synthStretch)
                                       * juce::jmax (8000.0, (double) hostRate);
            if ((double) sampleAge >= outDuration)
            {
                stage = Stage::Off;
                active = false;
            }
        }

        if (lpOn)
        {
            lpState1 += lpCoef * (mono - lpState1);
            lpState2 += lpCoef * (lpState1 - lpState2);
            mono = lpState2;
        }

        /* Formant tilt (approximate — see the note in trigger()). */
        if (std::abs (formantGain) > 0.005f)
            mono = applyFormant (mono);

        // Transient shaper: boost the leading edge of the hit. A steady tone
        // has fast == slow and stays untouched; a drum attack is lifted.
        const float level = std::abs (mono);
        punchFast = punchFast * punchFastCoef + level * (1.0f - punchFastCoef);
        punchSlow = punchSlow * punchSlowCoef + level * (1.0f - punchSlowCoef);
        const float transient = juce::jlimit (0.0f, 1.5f,
            (punchFast + 1.0e-5f) / (punchSlow + 1.0e-5f) - 1.0f);
        const float punchGain = 1.0f + punchAmount * 1.5f * transient;

        const float amp = env * punchGain;
        outL += mono * amp * panL;
        outR += mono * amp * panR;
    }

private:
    /* Formant target; coefficients are rebuilt in prepareBlock(). */
    void setFormant (float semis) noexcept
    {
        formantSemis = juce::jlimit (-12.0f, 12.0f, semis);
        formantGain = juce::jlimit (-0.75f, 0.75f, formantSemis / 12.0f);
        formantFc = juce::jlimit (180.0f, 5200.0f,
                                 900.0f * std::pow (2.0f, formantSemis / 12.0f));
    }

    /* Builds a monotonic source->output map from the pad's warp pins. Pins are
       absolute 0…1 of the full sample; everything here is trim-relative so a
       trimmed pad warps inside its audible slice. */
    void buildWarp (const VoiceTrigger& t)
    {
        warpCount = 0;
        warpActive = false;

        const float lo = juce::jlimit (0.0f, 1.0f, t.trimStart);
        const float hi = juce::jlimit (0.0f, 1.0f, t.trimEnd);
        const float span = hi - lo;

        if (span <= 1.0e-4f || t.warpCount <= 0)
            return;

        struct Point { float source = 0.0f; float target = 0.0f; };
        Point points[kMaxMarkers];
        int n = 0;

        for (int i = 0; i < juce::jmin (t.warpCount, (int) kMaxMarkers); ++i)
        {
            const float source = (t.warp[i].source - lo) / span;
            const float target = (t.warp[i].target - lo) / span;

            if (source <= 1.0e-4f || source >= 1.0f - 1.0e-4f)
                continue;

            points[n].source = juce::jlimit (0.0f, 1.0f, source);
            points[n].target = juce::jlimit (0.0f, 1.0f, target);
            ++n;
        }

        // Sort by source position (at most 8 pins, insertion sort is fine).
        for (int i = 1; i < n; ++i)
        {
            const Point p = points[i];
            int j = i - 1;

            while (j >= 0 && points[j].source > p.source)
            {
                points[j + 1] = points[j];
                --j;
            }

            points[j + 1] = p;
        }

        // Keep targets strictly increasing and strictly inside (0, 1) so the
        // map never runs backwards or collapses at the sample edges.
        float previousSource = 0.0f;
        float previousTarget = 0.0f;

        for (int i = 0; i < n; ++i)
        {
            if (points[i].source <= previousSource + 1.0e-4f)
                continue;

            float target = juce::jmax (points[i].target, previousTarget + 1.0e-4f);
            target = juce::jmin (target, 1.0f - (float) (n - i) * 1.0e-4f);

            if (target <= previousTarget + 5.0e-5f)
                continue;

            warpSource[warpCount] = points[i].source;
            warpTarget[warpCount] = target;
            previousSource = points[i].source;
            previousTarget = target;
            ++warpCount;
        }

        warpActive = warpCount > 0;
    }

    float warpSourceFraction (double outputFraction) const noexcept
    {
        const float u = (float) juce::jlimit (0.0, 1.0, outputFraction);

        if (! warpActive)
            return u;

        float previousU = 0.0f;
        float previousX = 0.0f;

        for (int i = 0; i < warpCount; ++i)
        {
            if (u <= warpTarget[i])
            {
                const float du = warpTarget[i] - previousU;
                if (du <= 1.0e-6f)
                    return warpSource[i];

                const float f = (u - previousU) / du;
                return previousX + f * (warpSource[i] - previousX);
            }

            previousU = warpTarget[i];
            previousX = warpSource[i];
        }

        const float du = 1.0f - previousU;
        return du <= 1.0e-6f ? previousX
                             : previousX + (u - previousU) / du * (1.0f - previousX);
    }

    /* Two-grain triangular overlap-add. Grain k starts at output sample
       (k-1)*hop and reads from the warped source position at that output
       fraction, advancing at the pitch-matching rate `inc`. With no pins the
       map is the identity, reproducing the original uniform stretch. */
    double granularPosition (int grainIndex, double a) const noexcept
    {
        const double dir = reverse ? -1.0 : 1.0;
        const double base = reverse ? (double) endIndex : (double) startIndex;
        const double trimLength = (double) juce::jmax (1, endIndex - startIndex);
        const double grainOutput = (double) (grainIndex - 1) * (double) hop;
        const double outputFraction = grainOutputLength > 0.0
                                    ? grainOutput / grainOutputLength : 0.0;
        const double sourceOffset = (double) warpSourceFraction (outputFraction) * trimLength;
        const double pos = base + dir * (sourceOffset + a * granularInc);
        return juce::jlimit ((double) startIndex, (double) endIndex, pos);
    }

    float readGranular() noexcept
    {
        const double g = std::floor (granularT / (double) hop);
        const int grain = (int) g;
        const double a0 = granularT - g * (double) hop;      // [0, hop)
        const float w = (float) (a0 / (double) hop);

        auto read = [this] (double pos) noexcept
        {
            return store (useZoh ? readZoh (pos) : readHermite (pos));
        };

        if (grain <= 1)
            return read (granularPosition (1, a0));

        const float young = read (granularPosition (grain, a0));
        const float old   = read (granularPosition (grain - 1, a0 + (double) hop));
        return young * w + old * (1.0f - w);
    }

    /* TPT state-variable band-pass used as a body/formant tilt. */
    float applyFormant (float x) noexcept
    {
        const float v3 = x - formantSvf.ic2;
        const float v1 = formantA1 * formantSvf.ic1 + formantA2 * v3;
        const float v2 = formantSvf.ic2 + formantA2 * formantSvf.ic1 + formantA3 * v3;

        formantSvf.ic1 = 2.0f * v1 - formantSvf.ic1;
        formantSvf.ic2 = 2.0f * v2 - formantSvf.ic2;

        return x + formantGain * v1 * 1.6f;
    }
    enum class Stage { Off, Attack, Decay, Sustain, Release };

    float readZoh (double pos) const noexcept
    {
        if (sample == nullptr)
            return 0.0f;

        int i = (int) std::floor (pos);
        i = juce::jlimit (0, sample->numSamples() - 1, i);
        return sample->data()[i];
    }

    float readHermite (double pos) const noexcept
    {
        if (sample == nullptr)
            return 0.0f;

        const int n = sample->numSamples();
        const int i = (int) std::floor (pos);
        const float f = (float) (pos - (double) i);

        const int i0 = juce::jlimit (0, n - 1, i - 1);
        const int i1 = juce::jlimit (0, n - 1, i);
        const int i2 = juce::jlimit (0, n - 1, i + 1);
        const int i3 = juce::jlimit (0, n - 1, i + 2);

        const float* d = sample->data();
        const float y0 = d[i0], y1 = d[i1], y2 = d[i2], y3 = d[i3];
        const float a = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
        const float b = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float c = -0.5f * y0 + 0.5f * y2;
        return ((a * f + b) * f + c) * f + y1;
    }

    /* Output time -> virtual source time for generated voices. The map makes
       warp pins and the stretch ratio audible on factory sounds exactly as
       they are on samples. */
    float synthSourceTime() const noexcept
    {
        const float sr = juce::jmax (8000.0f, hostRate);
        const float outSeconds = (float) sampleAge / sr;
        const float outDuration = juce::jmax (0.01f, synthSpan * synthStretch);
        const float u = juce::jlimit (0.0f, 1.0f, outSeconds / outDuration);
        return warpSourceFraction ((double) u) * synthSpan;
    }

    float renderSynth() noexcept
    {
        const float sr = juce::jmax (8000.0f, hostRate);
        const float t = synthSourceTime();
        const float fScale = synthFreqScale;

        float body = 0.0f;

        switch (synthType)
        {
            case 0: // kick
            {
                const float f = (46.0f + 96.0f * std::exp (-t * 38.0f)) * fScale;
                phase += f / sr;
                phase -= std::floor (phase);
                body = std::sin (phase * juce::MathConstants<float>::twoPi);
                body += 0.25f * std::sin (phase * 2.0f * juce::MathConstants<float>::twoPi) * std::exp (-t * 60.0f);
                body += nextNoise() * 0.05f * std::exp (-t * 220.0f);
                break;
            }
            case 1: // snare
            {
                const float f = (168.0f + 60.0f * std::exp (-t * 25.0f)) * fScale;
                phase += f / sr;
                phase -= std::floor (phase);
                const float tone = std::sin (phase * juce::MathConstants<float>::twoPi);
                float n = nextNoise();
                noiseLp += hpCoef * (n - noiseLp);
                n -= noiseLp;
                body = 0.42f * tone + 0.58f * n;
                break;
            }
            case 2: // hat
            {
                static constexpr float ratios[6] = { 1.0f, 1.34f, 1.79f, 2.13f, 2.47f, 2.91f };
                float sum = 0.0f;
                for (int i = 0; i < 6; ++i)
                {
                    phase2 += 320.0f * ratios[i] * fScale / sr;
                    phase2 -= std::floor (phase2);
                    sum += (phase2 < 0.5f ? 1.0f : -1.0f);
                }
                sum *= 0.16f;
                noiseLp += hpCoef * (sum - noiseLp);
                body = sum - noiseLp;
                break;
            }
            case 3: // perc / tom
            default:
            {
                const float f = (210.0f + 40.0f * std::exp (-t * 18.0f)) * fScale;
                phase += f / sr;
                phase -= std::floor (phase);
                body = std::sin (phase * juce::MathConstants<float>::twoPi)
                     + 0.22f * std::sin (phase * 2.63f * juce::MathConstants<float>::twoPi)
                     + 0.12f * nextNoise();
                break;
            }
        }

        return body;
    }

    float nextNoise() noexcept
    {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return (float) (int32_t) rng * 4.6566129e-10f;
    }

    Stage stage = Stage::Off;
    StorageWord store;
    bool  machine = false;
    bool  interpolateHold = false;
    float synthHold = 1.0f;
    float synthAcc = 0.0f;
    float synthHeld = 0.0f;
    float synthPrev = 0.0f;
    float env = 0.0f;
    float attackInc = 0.01f;
    float decayCoef = 0.9999f;
    float releaseCoef = 0.999f;
    float sustainLevel = 0.0f;
    float releaseMs = 5.0f;
    float punchAmount = 0.0f;
    float punchFast = 0.0f;
    float punchSlow = 0.0f;
    float punchFastCoef = 0.999f;
    float punchSlowCoef = 0.999f;
    float velocity = 1.0f;
    float gain = 1.0f;
    float panL = 0.7f;
    float panR = 0.7f;

    const SampleData* sample = nullptr;
    bool  clockReady = false;
    bool  useZoh = true;
    ClockReader clock;
    double sourceRate = 48000.0;
    bool  reverse = false;
    int   startIndex = 0;
    int   endIndex = 1;
    int   sampleAge = 0;
    int   fadeSamples = 96;

    int   synthType = 0;
    float basePitchRatio = 1.0f;
    float synthFreqScale = 1.0f;
    float synthSpan = 1.0f;
    float synthStretch = 1.0f;
    float hostRate = 48000.0f;
    float hpCoef = 0.004f;

    // granular time-stretch (engaged when stretch != 1 or a warp pin exists)
    bool   granular = false;
    bool   warpActive = false;
    float  stretch = 1.0f;
    double granularT = 0.0;
    double granularInc = 1.0;
    double grainOutputLength = 1.0;
    double pendingGranularFraction = -1.0;
    int    hop = 512;

    bool  followLive = false;
    float padTuning = 0.0f;

    // warp map (trim-relative, sorted, strictly increasing)
    int   warpCount = 0;
    float warpSource[kMaxMarkers] {};
    float warpTarget[kMaxMarkers] {};

    // formant tilt
    float formantSemis = 0.0f;
    float formantGain = 0.0f;
    bool  lpOn = false;
    float lpCoef = 1.0f;
    float lpState1 = 0.0f;
    float lpState2 = 0.0f;
    float formantFc = 900.0f;
    float formantA1 = 0.0f, formantA2 = 0.0f, formantA3 = 0.0f;
    struct SvfState { float ic1 = 0.0f, ic2 = 0.0f; void reset() noexcept { ic1 = ic2 = 0.0f; } };
    SvfState formantSvf;
    float phase = 0.0f;
    float phase2 = 0.0f;
    float noiseLp = 0.0f;
    uint32_t rng = 0x9e3779b9u;
};
} // namespace mpc
