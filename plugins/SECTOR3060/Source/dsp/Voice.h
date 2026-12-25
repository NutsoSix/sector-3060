#pragma once

#include "FormantLpc.h"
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
    float formantSemis = 0.0f;     // ±12 st, moves the spectral envelope (FormantLpc.h)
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

    /* ANVIL (AnvilStrip.h): the strip this hit plays into (-1 = none, the pad as
       it always was), and the hit's pitch drop. */
    int   strip = -1;
    float dropSemis = 0.0f;
    float dropMs = 20.0f;

    /* One sound per pad: what the S-9 adds to a pad. The defaults leave the voice
       exactly as it was. `output` -1 = the main output, past the bus. */
    bool  one = false;             // the pad's level, pan and filter act while it plays
    int   side = -1;               // a stereo sound plays as two voices: 0 left, 1 right
    int   keyNote = -1;            // a key of the KEYS instrument, not a pad
    int   loopStart = -1, loopEnd = -1, loopType = 0;   // frames; 0 forward, 1 alternate, 2 until release, 3 for dwellMs
    int   dwellMs = 0;
    float cutoffHz = 20000.0f, reso = 0.0f, velCut = 0.0f, velLevel = 1.0f;
    float trimDb = 0.0f;           // the S-9 DAC's output level
    int   readMode = -1;           // the S-9 DAC's: 0 hold, 1 linear, 2 cubic; -1 = the engine's own
    float dacCutoffHz = 0.0f;      // its output filter, 0 = open
    float tune = 0.0f;             // where the pad's TUNE stood
    float modStart = 0.0f;         // MOD: START, 0..1 of the sample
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
    int   strip = -1;        // ANVIL strip, -1 = straight to the output
    int   keyNote = -1;      // >= 0: a key of the KEYS instrument
    float tuneSeen = 0.0f;
    // MOD (audio thread, set by the processor)
    double modElapsed = 0.0, modLfoPhase = 0.0;
    float  modHeld = 0.0f, modRandom = 0.0f;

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
        output = juce::jlimit (-1, kNumAuxOuts, t.output);
        keyNote = t.keyNote;
        tuneSeen = t.tune;
        fadingOut = false;
        modElapsed = modLfoPhase = 0.0;
        modHeld = modRandom = 0.0f;
        modRatio = 1.0;
        one = t.one;
        side = t.side;
        readMode = t.readMode;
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

        float velGain = std::pow (velocity, 1.0f + 3.0f * juce::jlimit (0.0f, 1.0f, t.velocityCurve));
        if (t.velLevel < 1.0f)
            velGain = 1.0f - juce::jlimit (0.0f, 1.0f, t.velLevel) * (1.0f - velGain);
        const float ang = (juce::jlimit (-1.0f, 1.0f, t.pan) + 1.0f) * 0.25f * juce::MathConstants<float>::pi;
        panL = std::cos (ang) * gain * velGain;
        panR = std::sin (ang) * gain * velGain;
        hitGain = velGain;
        stripL = std::cos (ang) * gain;
        stripR = std::sin (ang) * gain;

        // ANVIL: the pitch starts DROP semitones away and lands in its time. A
        // struck sample or hat also gives by half a semitone, as Anvil's steel does.
        strip = t.strip;
        dropOn = strip >= 0;
        dropPitch = 1.0f;
        if (dropOn)
        {
            dropRatio = std::pow (2.0f, juce::jlimit (-72.0f, 72.0f, t.dropSemis) / 12.0f);
            dropEnv = 1.0f;
            dropCoef = std::exp (-6.9f / (juce::jmax (0.0005f, t.dropMs * 0.001f) * sr));
            impactEnv = (t.sample != nullptr || t.synthType == 2) ? 1.0f : 0.0f;
            impactCoef = std::exp (-6.9f / (0.018f * sr));
        }
        grainDrift = grainDriftYoung = grainDriftOld = 0.0;
        driftGrain = 0;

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
            setLoop (t);

            double startPos = reverse ? (double) e : (double) s;
            if (t.modStart > 0.0f)
                startPos += (reverse ? -1.0 : 1.0) * juce::jlimit (0.0f, 1.0f, t.modStart) * (double) juce::jmax (0, e - s - 2);
            clock.reset (startPos, sample->data (side)[s]);
            clock.step = 1.0;
            clockReady = true;
            sourceRate = sample->sourceRate > 0.0 ? sample->sourceRate : sampleRate;
            stretch = juce::jlimit (0.25f, 3.0f, t.stretchRatio);
            granular = warpActive || std::abs (stretch - 1.0f) > 0.002f;
            granularT = 0.0;
            grainOutputLength = 1.0;
            if (granular && t.modStart > 0.0f)
                pendingGranularFraction = juce::jlimit (0.0f, 0.99f, t.modStart);
        }
        else
        {
            sample = nullptr;
            clockReady = false;
            granular = false;
            grainOutputLength = 1.0;
            looping = false;
        }

        // The pad's tone: level, pan and filter that follow their knobs while it plays.
        svf1 = svf2 = 0.0f;
        dacZ[0] = dacZ[1] = dacZ[2] = dacZ[3] = 0.0;
        svfOn = dacOn = false;
        if (one)
        {
            setDacFilter (t.dacCutoffHz, sr);
            setTone (t.gainDb, t.pan, t.trimDb, t.cutoffHz, t.reso, t.velCut, 0.0f, 0.0f, 0.0f, sr);
        }

        formant.reset();
        formant.setShift (t.formantSemis);
    }

    /* Block rate, before prepareBlock(): the pad follows the live knobs /
       matrix while it plays (a captured pad: its own values plus the knobs' turn). */
    void setLive (float pitchSemis, float formantSemis, float punch, float stretchRatio) noexcept
    {
        if (! active || ! followLive)
            return;

        basePitchRatio = std::pow (2.0f, juce::jlimit (-36.0f, 36.0f,
                                       juce::jlimit (-36.0f, 36.0f, pitchSemis) + padTuning) / 12.0f);
        punchAmount = juce::jlimit (0.0f, 1.0f, punch / 100.0f);
        formant.setShift (formantSemis);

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

    /* One sound per pad: level (dB), pan, S-9 output (dB) and the pad's filter as they stand
       now, with what MOD adds (dB, pan, octaves). Any number of times while the pad plays. */
    void setTone (float levelDb, float panTo, float trimDb, float cutoffHz, float reso, float velCut,
                  float modDb, float modPan, float modOctaves, float sr) noexcept
    {
        if (! one)
            return;

        const float level = levelDb <= -47.95f ? 0.0f : std::pow (10.0f, juce::jlimit (-90.0f, 36.0f, levelDb + trimDb + modDb) / 20.0f);
        const float at = juce::jlimit (-1.0f, 1.0f, panTo + modPan);

        if (side < 0)
        {
            const float ang = (at + 1.0f) * 0.25f * juce::MathConstants<float>::pi;
            stripL = std::cos (ang) * level;
            stripR = std::sin (ang) * level;
        }
        else                                    // stereo: a balance, as loud in the middle as a mono pad
        {
            constexpr float centre = 0.70710678f;
            stripL = side == 0 ? centre * level * juce::jmin (1.0f, 1.0f - at) : 0.0f;
            stripR = side == 1 ? centre * level * juce::jmin (1.0f, 1.0f + at) : 0.0f;
        }
        panL = stripL * hitGain;
        panR = stripR * hitGain;

        // 12 dB/oct resonant low-pass. A soft hit can close it by up to 4 octaves.
        const double hz = juce::jlimit (20.0, 20000.0, (double) cutoffHz
                              * std::exp2 ((double) velCut * ((double) velocity - 1.0) * 4.0 + (double) modOctaves));
        if (hz < 19900.0 || reso > 0.0f || svfOn)      // once on it stays on: no jump
        {
            svfOn = true;
            const double g = std::tan (juce::MathConstants<double>::pi * juce::jmin (hz, 0.45 * (double) sr) / (double) sr);
            const double k = 1.0 / (0.7071 * std::pow (14.0, (double) reso));
            svfA1 = (float) (1.0 / (1.0 + g * (g + k)));
            svfA2 = (float) g * svfA1;
            svfA3 = (float) g * svfA2;
        }
    }

    void setModPitch (double semis) noexcept
    {
        const double r = semis == 0.0 ? 1.0 : std::exp2 (semis / 12.0);
        if (r == modRatio)
            return;
        modRatio = r;
        clock.step = clockStep * (double) dropPitch * modRatio;
    }

    /* The pad's own tuning, moved while it plays. */
    void movePadTuning (float semis) noexcept { padTuning += semis; }
    float playedVelocity() const noexcept { return velocity; }
    const SampleData* playing() const noexcept { return active ? sample : nullptr; }
    int  sideOf() const noexcept { return side; }
    bool isLooping() const noexcept { return active && looping; }

    /* The same sound through a changed DAC or drive: goes on where it is. False if it cannot. */
    bool swapSample (const SampleData* next) noexcept
    {
        if (next == nullptr || sample == nullptr || next->original() != sample->original() || next->numSamples() != sample->numSamples()
            || next->sourceRate != sample->sourceRate || next->hasSides() != sample->hasSides())
            return false;
        sample = next;
        return true;
    }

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
            fadingOut = true;
            releaseCoef = std::exp (-6.907755f / (0.005f * juce::jmax (8000.0f, hostRate)));
        }
    }

    bool isFading() const noexcept { return fadingOut; }

    /* MIDI note-off: hold pads release; pad clicks never call this, so a short
       mouse click still plays a long sample to its trim end. */
    void noteOff()
    {
        if (! active || stage == Stage::Off || stage == Stage::Release)
            return;

        if (loopType == 2)
            stopLoop();                 // plays on to the end while it fades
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
        store.setTone (ctx.storeBits > 0 && ctx.zohRead ? ctx.compandPct : 55.0f);
        machine = ctx.storeBits > 0;
        interpolateHold = ! ctx.zohRead;
        synthHold = (float) juce::jlimit (0.05, 64.0,
            (ctx.sampleRate / juce::jmax (2000.0, ctx.clockHz)) * (double) ctx.jitterFactor);

        if (sample != nullptr && clockReady)
        {
            const double rate = (sourceRate / ctx.sampleRate) * (double) basePitchRatio * clockRatio;
            clock.step = reverse ? -rate : rate;
            clockStep = clock.step;
            if (modRatio != 1.0)
                clock.step = clockStep * (double) dropPitch * modRatio;
            clock.prepare (ctx.sampleRate, ctx.clockHz, ctx.jitterFactor);
            clock.interpolate = interpolateHold;
            useZoh = ctx.zohRead && std::abs (rate) <= 1.0;
            if (readMode >= 0)
                useZoh = readMode == 0;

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
            if (looping && granular)
                placeGrainLoop();
        }

        synthFreqScale = basePitchRatio * (float) clockRatio;
        hostRate = sr;
        hpCoef = juce::jlimit (0.0005f, 0.5f, 900.0f / sr);

    }

    void render (const RenderContext& ctx, float& outL, float& outR) noexcept
    {
        juce::ignoreUnused (ctx);

        if (! active)
            return;

        const float mono = renderMono();
        outL += mono * panL;
        outR += mono * panR;
    }

    /* The same hit for its ANVIL strip: before level and pan, which come after
       the strip (stripL / stripR), and with its velocity. */
    float renderToStrip() noexcept { return active ? renderMono() * hitGain : 0.0f; }
    float velocityGain() const noexcept { return hitGain; }
    float leftAfterStrip() const noexcept { return stripL; }
    float rightAfterStrip() const noexcept { return stripR; }

private:
    /* One sample of the hit after its envelope and punch. */
    float renderMono() noexcept
    {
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
                    return 0.0f;
                }
                break;
            case Stage::Release:
                env *= releaseCoef;
                if (env < 1.0e-4f) { env = 0.0f; stage = Stage::Off; }
                break;
            case Stage::Off:
            default:
                active = false;
                return 0.0f;
        }

        float mono = formant.process (renderSource(), (double) hostRate, [this] (float* out, int n) noexcept
        {
            // The hit's own next samples, played by a copy of this voice.
            Voice look (*this);
            for (int i = 0; i < n; ++i)
            {
                ++look.sampleAge;
                out[i] = look.active ? look.renderSource() : 0.0f;
            }
        });

        if (lpOn)
        {
            lpState1 += lpCoef * (mono - lpState1);
            lpState2 += lpCoef * (lpState1 - lpState2);
            mono = lpState2;
        }

        if (dacOn)
        {
            const double y = dacB0 * mono + dacB1 * dacZ[0] + dacB0 * dacZ[1] - dacA1 * dacZ[2] - dacA2 * dacZ[3];
            dacZ[1] = dacZ[0]; dacZ[0] = mono; dacZ[3] = dacZ[2]; dacZ[2] = y;
            mono = (float) y;
        }

        if (svfOn)
        {
            const float v3 = mono - svf2, v1 = svfA1 * svf1 + svfA2 * v3, v2 = svf2 + svfA2 * svf1 + svfA3 * v3;
            svf1 = 2.0f * v1 - svf1;
            svf2 = 2.0f * v2 - svf2;
            mono = v2;
        }

        // Transient shaper: boost the leading edge of the hit. A steady tone
        // has fast == slow and stays untouched; a drum attack is lifted.
        const float level = std::abs (mono);
        punchFast = punchFast * punchFastCoef + level * (1.0f - punchFastCoef);
        punchSlow = punchSlow * punchSlowCoef + level * (1.0f - punchSlowCoef);
        const float transient = juce::jlimit (0.0f, 1.5f,
            (punchFast + 1.0e-5f) / (punchSlow + 1.0e-5f) - 1.0f);
        const float punchGain = 1.0f + punchAmount * 1.5f * transient;

        const float amp = env * punchGain;
        return mono * amp;
    }

    /* The dry source of the hit (sample, grains or factory drum) with its 2 ms
       trims; ends the voice when the source has run out. */
    float renderSource() noexcept
    {
        float mono = 0.0f;

        if (dropOn)
            advanceDrop();
        if (modRatio != 1.0)
            grainDrift += granularInc * (double) dropPitch * (modRatio - 1.0);

        if (sample != nullptr && clockReady && granular)
        {
            mono = readGranular();

            const float fadeIn = juce::jmin (1.0f, (float) sampleAge / (float) fadeSamples);
            const float remaining = (float) (grainOutputLength - granularT);
            const float fadeOut = looping ? 1.0f : juce::jlimit (0.0f, 1.0f, remaining / (float) fadeSamples);
            mono *= fadeIn * fadeOut;

            const bool finished = ! looping && granularT >= grainOutputLength - 1.0;
            if (looping && loopType == 3 && granularT > grainLoopFrom && (dwellLeft -= 1.0) <= 0.0)
                stopLoop();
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
                if (looping)
                    pos = inLoop (pos);
                return store (useZohRead ? readZoh (pos) : readHermite (pos));
            };

            const double before = clock.pos;
            mono = clock.tick (reader);
            if (looping)
                keepInLoop();
            const double after = clock.pos;

            const bool finished = looping ? false : reverse ? (after <= (double) startIndex)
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
            const float fadeOut = looping ? 1.0f : juce::jlimit (0.0f, 1.0f, (float) remaining / (float) fadeSamples);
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

        return mono;
    }

    /* ANVIL's pitch drop for this sample, on whichever reader plays the hit. */
    void advanceDrop() noexcept
    {
        dropPitch = (1.0f + (dropRatio - 1.0f) * dropEnv) * (1.0f + 0.028f * impactEnv);
        dropEnv *= dropCoef;
        impactEnv *= impactCoef;

        if (dropEnv < 1.0e-6f && impactEnv < 1.0e-6f)
        {
            dropOn = false;
            dropPitch = 1.0f;
        }

        clock.step = clockStep * (double) dropPitch * modRatio;
        // The grain reader is placed by output time: it keeps the way gained here.
        grainDrift += granularInc * ((double) dropPitch - 1.0);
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
    double granularPosition (int grainIndex, double a, double drift) const noexcept
    {
        const double dir = reverse ? -1.0 : 1.0;
        const double base = reverse ? (double) endIndex : (double) startIndex;
        const double trimLength = (double) juce::jmax (1, endIndex - startIndex);
        double grainOutput = (double) (grainIndex - 1) * (double) hop;
        if (looping && grainOutput > grainLoopFrom)
        {
            if (loopEnd - loopStart < kShortLoop)
            {
                // A single cycle or a short loop: read straight on, or the grains would beat against it.
                const double p = (grainOutput - grainLoopFrom + a) * granularInc + drift;
                return reverse ? inLoop ((double) loopEnd - p) : inLoop ((double) loopStart + p);
            }
            const double span = juce::jmax (1.0, grainLoopTo - grainLoopFrom);
            if (loopType == 1)
            {
                const double w = std::fmod (grainOutput - grainLoopFrom, 2.0 * span);
                grainOutput = grainLoopFrom + (w <= span ? w : 2.0 * span - w);
            }
            else
                grainOutput = grainLoopFrom + std::fmod (grainOutput - grainLoopFrom, span);
        }
        const double outputFraction = grainOutputLength > 0.0
                                    ? grainOutput / grainOutputLength : 0.0;
        const double sourceOffset = (double) warpSourceFraction (outputFraction) * trimLength;
        const double pos = base + dir * (sourceOffset + a * granularInc + drift);
        if (looping)
            return inLoop (juce::jlimit ((double) startIndex - (double) (loopEnd - loopStart), (double) endIndex + (double) (loopEnd - loopStart), pos));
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

        if (grain != driftGrain)
        {
            driftGrain = grain;
            grainDriftOld = grainDriftYoung;
            grainDriftYoung = grainDrift;
        }

        if (grain <= 1)
            return read (granularPosition (1, a0, grainDrift - grainDriftYoung));

        const float young = read (granularPosition (grain, a0, grainDrift - grainDriftYoung));
        const float old   = read (granularPosition (grain - 1, a0 + (double) hop, grainDrift - grainDriftOld));
        return young * w + old * (1.0f - w);
    }

    enum class Stage { Off, Attack, Decay, Sustain, Release };

    // ---- loop (one sound per pad) ---------------------------------------------
    static constexpr int kShortLoop = 4096;

    void setLoop (const VoiceTrigger& t) noexcept
    {
        looping = turned = false;
        loopType = t.loopType;
        if (t.loopStart < 0 || t.loopEnd <= t.loopStart)
            return;
        // A trim that cuts into the loop shortens it; one that cuts it off plays once.
        loopStart = juce::jmax (startIndex, t.loopStart);
        loopEnd = juce::jmin (endIndex, t.loopEnd);
        if (loopEnd - loopStart < 2)
            return;
        looping = true;
        if (reverse && loopType == 1)
            loopType = 0;
        dwellLeft = juce::jmax (0, t.dwellMs) * 0.001 * juce::jmax (8000.0, (double) hostRate);
    }

    void stopLoop() noexcept
    {
        if (! looping)
            return;
        clock.pos = inLoop (clock.pos);
        if (granular)
        {
            // The place in the loop, as a time before the loop's end.
            const double span = juce::jmax (1.0, grainLoopTo - grainLoopFrom);
            if (granularT > grainLoopFrom)
                granularT = grainLoopFrom + std::fmod (granularT - grainLoopFrom, span);
        }
        looping = false;
    }

    /* Where the reader really is: past the loop's end it goes round. */
    double inLoop (double pos) const noexcept
    {
        const double len = (double) (loopEnd + 1 - loopStart);
        if (reverse)
            return pos < (double) loopStart ? (double) (loopEnd + 1) - std::fmod ((double) loopStart - pos, len) - 1.0e-6 : pos;
        if (loopType == 1)
        {
            if (pos <= (double) loopEnd)
                return pos;
            const double span = (double) (loopEnd - loopStart), w = std::fmod (pos - (double) loopEnd, 2.0 * span);
            return w <= span ? (double) loopEnd - w : (double) loopStart + (w - span);
        }
        return pos >= (double) (loopEnd + 1) ? (double) loopStart + std::fmod (pos - (double) loopStart, len) : pos;
    }

    void keepInLoop() noexcept
    {
        if (loopType == 1)
        {
            const double period = 2.0 * (double) (loopEnd - loopStart);
            if (clock.pos > (double) loopEnd) turned = true;
            while (clock.pos > (double) loopEnd + period) clock.pos -= period;
        }
        else
        {
            const double p = inLoop (clock.pos);
            if (p != clock.pos) { clock.pos = p; turned = true; }
        }
        if (loopType == 3 && turned && (dwellLeft -= 1.0) <= 0.0)
            stopLoop();
    }

    /* A sample the interpolator needs near the loop's seam. */
    int seamIndex (int i) const noexcept
    {
        if (! looping)
            return i;
        if (loopType == 1)
        {
            if (i > loopEnd) i = 2 * loopEnd - i;
            if (turned && i < loopStart) i = 2 * loopStart - i;
            return i;
        }
        const int len = loopEnd - loopStart + 1;
        if (i > loopEnd && ! reverse) return loopStart + (i - loopEnd - 1) % len;
        if (turned && i < loopStart)  return loopEnd - (loopStart - i - 1) % len;
        if (turned && i > loopEnd)    return loopStart + (i - loopEnd - 1) % len;
        return i;
    }

    /* The loop in output time, for the stretched reader. */
    void placeGrainLoop() noexcept
    {
        const double n = (double) juce::jmax (1, endIndex - startIndex);
        const double a = reverse ? ((double) endIndex - loopEnd) / n : ((double) loopStart - startIndex) / n;
        const double b = reverse ? ((double) endIndex - loopStart) / n : ((double) loopEnd - startIndex) / n;
        grainLoopFrom = warpOutputFraction (a) * grainOutputLength;
        grainLoopTo = juce::jmax (grainLoopFrom + 1.0, warpOutputFraction (b) * grainOutputLength);
    }

    /* The warp map the other way: when a place in the sample is played. */
    double warpOutputFraction (double sourceFraction) const noexcept
    {
        const float x = (float) juce::jlimit (0.0, 1.0, sourceFraction);
        if (! warpActive)
            return x;
        float u0 = 0.0f, x0 = 0.0f;
        for (int i = 0; i <= warpCount; ++i)
        {
            const float u1 = i < warpCount ? warpTarget[i] : 1.0f, x1 = i < warpCount ? warpSource[i] : 1.0f;
            if (x <= x1)
                return x1 - x0 <= 1.0e-6f ? u1 : u0 + (x - x0) / (x1 - x0) * (u1 - u0);
            u0 = u1; x0 = x1;
        }
        return 1.0;
    }

    void setDacFilter (float hz, float sr) noexcept
    {
        dacOn = hz > 0.0f && hz < sr * 0.49f;
        if (! dacOn)
            return;
        const double w = juce::MathConstants<double>::twoPi * (double) hz / (double) sr, c = std::cos (w), al = std::sin (w) / (2.0 * 0.707), a0 = 1.0 + al;
        dacB0 = (1.0 - c) / 2.0 / a0; dacB1 = (1.0 - c) / a0; dacA1 = -2.0 * c / a0; dacA2 = (1.0 - al) / a0;
    }

    float readZoh (double pos) const noexcept
    {
        if (sample == nullptr)
            return 0.0f;

        int i = (int) std::floor (pos);
        i = juce::jlimit (0, sample->numSamples() - 1, i);
        return sample->data (side)[i];
    }

    float readHermite (double pos) const noexcept
    {
        if (sample == nullptr)
            return 0.0f;

        const int n = sample->numSamples();
        const int i = (int) std::floor (pos);
        const float f = (float) (pos - (double) i);

        const int i0 = juce::jlimit (0, n - 1, seamIndex (i - 1));
        const int i1 = juce::jlimit (0, n - 1, seamIndex (i));
        const int i2 = juce::jlimit (0, n - 1, seamIndex (i + 1));
        const int i3 = juce::jlimit (0, n - 1, seamIndex (i + 2));

        const float* d = sample->data (side);
        if (readMode == 1)
            return d[i1] + (d[i2] - d[i1]) * f;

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
        const float fScale = synthFreqScale * dropPitch * (float) modRatio;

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

    // ANVIL: level and pan after the strip, and the pitch drop
    float hitGain = 1.0f;
    float stripL = 0.7f;
    float stripR = 0.7f;
    bool  dropOn = false;
    float dropPitch = 1.0f;
    float dropRatio = 1.0f;
    float dropEnv = 0.0f;
    float dropCoef = 0.0f;
    float impactEnv = 0.0f;
    float impactCoef = 0.0f;
    double clockStep = 1.0;
    double grainDrift = 0.0;
    double grainDriftYoung = 0.0;
    double grainDriftOld = 0.0;
    int   driftGrain = 0;

    // one sound per pad: loop, tone, MOD pitch
    bool   one = false, fadingOut = false;
    int    side = -1;
    int    readMode = -1;
    bool   looping = false, turned = false;
    int    loopStart = 0, loopEnd = 0, loopType = 0;
    double dwellLeft = 0.0;
    double grainLoopFrom = 0.0, grainLoopTo = 1.0;
    double modRatio = 1.0;
    bool   svfOn = false, dacOn = false;
    float  svfA1 = 0.0f, svfA2 = 0.0f, svfA3 = 0.0f, svf1 = 0.0f, svf2 = 0.0f;
    double dacB0 = 1.0, dacB1 = 0.0, dacA1 = 0.0, dacA2 = 0.0, dacZ[4] {};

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

    FormantLpc formant;
    bool  lpOn = false;
    float lpCoef = 1.0f;
    float lpState1 = 0.0f;
    float lpState2 = 0.0f;
    float phase = 0.0f;
    float phase2 = 0.0f;
    float noiseLp = 0.0f;
    uint32_t rng = 0x9e3779b9u;
};
} // namespace mpc
