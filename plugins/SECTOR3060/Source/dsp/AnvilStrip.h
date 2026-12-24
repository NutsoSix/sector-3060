#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

/* =============================================================================
   ANVIL controls on a 3060 pad.

   The per-pad controls of the Anvil drum synth, without its sound engines,
   sequencer or mixer: pitch drop, blend / noise / click, and its channel strip
   (filter -> steel resonators -> wavefolder -> drive -> transient shaper).

   The strip is Anvil's own (plugins/Anvil/Source/dsp/PadChain.h, Steel.h,
   TptSvf.h): with OVERSAMPLE off it gives the same samples, transient shaper
   and all. Differences:
     - OVERSAMPLE runs the folder and the drive at 2x / 4x. (Anvil shows the
       knob but has nothing behind it, like its velocity to cutoff / drive /
       snap; those work here too.)
     - TUNE, DECAY, LEVEL, PAN, CHOKE and OUTPUT are the 3060 pad's own.

   No allocation, no locks: everything here runs on the audio thread.
   ============================================================================= */

namespace mpc
{
/* ---- settings, one set per pad (POD, part of PadSnapshot) ------------------ */

struct AnvilSettings
{
    bool  on = false;
    float drop = 0.0f;          // st, where the hit's pitch starts
    float dropMs = 20.0f;       // ms, how long it takes to land (-60 dB)
    float blend = 0.0f;         // %, pad sound <-> noise
    float noise = 0.0f;         // %
    float cutoff = 16000.0f;    // Hz, also tunes the steel
    float reso = 0.0f;          // %, also rings the steel
    float mode = 0.0f;          // LP BP HP NOTCH
    float drive = 0.0f;         // dB, also the folder
    float driveMix = 100.0f;    // %
    float oversample = 0.0f;    // OFF 2x 4x
    float attack = 0.0f;        // %
    float sustain = 0.0f;       // %
    float velPitch = 0.0f;      // %, all of them around velocity 64
    float velDecay = 0.0f;
    float velCutoff = 0.0f;
    float velDrive = 0.0f;
    float velSnap = 0.0f;

    bool operator== (const AnvilSettings&) const = default;
};

/* One table for limits, saving, and the ANVIL page. */
struct AnvilSpec
{
    const char* id;
    float AnvilSettings::* value;
    float min, max, def, skew;
    const char* unit;
    const char* choices;        // "A|B|C" for a switch, nullptr for a knob
};

inline constexpr int kAnvilSpecs = 17;

inline const std::array<AnvilSpec, kAnvilSpecs>& anvilSpecs() noexcept
{
    using S = AnvilSettings;
    static constexpr std::array<AnvilSpec, kAnvilSpecs> table
    {{
        { "drop",       &S::drop,       -48.0f,    48.0f,     0.0f, 1.0f,  "st", nullptr },
        { "dropMs",     &S::dropMs,       0.5f,   500.0f,    20.0f, 0.35f, "ms", nullptr },
        { "blend",      &S::blend,        0.0f,   100.0f,     0.0f, 1.0f,  "%",  nullptr },
        { "noise",      &S::noise,        0.0f,   100.0f,     0.0f, 1.0f,  "%",  nullptr },
        { "cutoff",     &S::cutoff,      20.0f, 20000.0f, 16000.0f, 0.25f, "Hz", nullptr },
        { "reso",       &S::reso,         0.0f,   100.0f,     0.0f, 1.0f,  "%",  nullptr },
        { "mode",       &S::mode,         0.0f,     3.0f,     0.0f, 1.0f,  "",   "LP|BP|HP|NOTCH" },
        { "drive",      &S::drive,        0.0f,    36.0f,     0.0f, 1.0f,  "dB", nullptr },
        { "driveMix",   &S::driveMix,     0.0f,   100.0f,   100.0f, 1.0f,  "%",  nullptr },
        { "oversample", &S::oversample,   0.0f,     2.0f,     0.0f, 1.0f,  "",   "OFF|2x|4x" },
        { "attack",     &S::attack,    -100.0f,   100.0f,     0.0f, 1.0f,  "%",  nullptr },
        { "sustain",    &S::sustain,   -100.0f,   100.0f,     0.0f, 1.0f,  "%",  nullptr },
        { "velPitch",   &S::velPitch,  -100.0f,   100.0f,     0.0f, 1.0f,  "%",  nullptr },
        { "velDecay",   &S::velDecay,  -100.0f,   100.0f,     0.0f, 1.0f,  "%",  nullptr },
        { "velCutoff",  &S::velCutoff, -100.0f,   100.0f,     0.0f, 1.0f,  "%",  nullptr },
        { "velDrive",   &S::velDrive,  -100.0f,   100.0f,     0.0f, 1.0f,  "%",  nullptr },
        { "velSnap",    &S::velSnap,   -100.0f,   100.0f,     0.0f, 1.0f,  "%",  nullptr },
    }};
    return table;
}

/* A value from a project file or the page: in range, whole for a switch. */
inline void setAnvilValue (AnvilSettings& s, const AnvilSpec& spec, double v) noexcept
{
    if (! std::isfinite (v))
        return;
    const float x = std::clamp ((float) v, spec.min, spec.max);
    s.*(spec.value) = spec.choices != nullptr ? std::round (x) : x;
}

/* Anvil's own twelve pads as places to start from (Anvil's Params.h). */
struct AnvilStart { const char* name; float drop, dropMs, noise, cutoff, reso, mode, drive, attack; };

inline constexpr int kAnvilStarts = 11;

inline const std::array<AnvilStart, kAnvilStarts>& anvilStarts() noexcept
{
    static constexpr std::array<AnvilStart, kAnvilStarts> table
    {{
        { "KICK",      36.0f, 35.0f,   8.0f, 20000.0f,  5.0f, 0.0f,  6.0f, 25.0f },
        { "SNARE",     12.0f, 20.0f,  55.0f, 12000.0f, 10.0f, 0.0f,  8.0f, 35.0f },
        { "CLAP",       8.0f, 15.0f,  90.0f, 14000.0f, 10.0f, 0.0f, 10.0f, 30.0f },
        { "CLOSED HAT", 0.0f,  5.0f, 100.0f,  9000.0f,  5.0f, 2.0f,  6.0f, 20.0f },
        { "OPEN HAT",   0.0f,  8.0f, 100.0f,  9000.0f,  5.0f, 2.0f,  6.0f, 20.0f },
        { "TOM",       18.0f, 25.0f,  35.0f,  8000.0f, 12.0f, 0.0f,  6.0f, 20.0f },
        { "RIM",       10.0f, 12.0f,  35.0f, 10000.0f, 12.0f, 0.0f,  8.0f, 20.0f },
        { "FM PERC",   24.0f, 30.0f,  30.0f, 12000.0f,  8.0f, 0.0f, 10.0f, 20.0f },
        { "MODAL",     12.0f, 20.0f,  20.0f, 12000.0f,  8.0f, 0.0f,  4.0f, 20.0f },
        // Anvil's drive, steel and snap on a sample, its pitch and level left alone.
        { "SAMPLE",     0.0f, 20.0f,   0.0f, 16000.0f, 10.0f, 0.0f,  8.0f, 25.0f },
        { "NEUTRAL",    0.0f, 20.0f,   0.0f, 16000.0f,  0.0f, 0.0f,  0.0f,  0.0f },
    }};
    return table;
}

/* The start's sound; OVERSAMPLE and the velocity amounts stay as they are. */
inline void applyAnvilStart (AnvilSettings& s, int index) noexcept
{
    const auto& p = anvilStarts()[(size_t) std::clamp (index, 0, kAnvilStarts - 1)];
    s.on = true;
    s.drop = p.drop;      s.dropMs = p.dropMs;
    s.noise = p.noise;    s.blend = p.noise > 0.0f ? 50.0f : 0.0f;   // Anvil's BLEND stands at 50
    s.cutoff = p.cutoff;  s.reso = p.reso;  s.mode = p.mode;
    s.drive = p.drive;    s.driveMix = 100.0f;
    s.attack = p.attack;  s.sustain = 0.0f;
}

/* ---- velocity -------------------------------------------------------------- */

/* Velocity around the middle, as in Anvil: 0.5 changes nothing. */
inline float anvilVelSemis (const AnvilSettings& s, float vel) noexcept { return s.velPitch * 0.01f * (vel - 0.5f) * 24.0f; }
inline float anvilVelDecay (const AnvilSettings& s, float vel) noexcept { return std::max (0.05f, 1.0f + s.velDecay * 0.01f * (vel - 0.5f) * 1.5f); }

/* ---- Anvil's filter and steel ---------------------------------------------- */

class AnvilSvf
{
public:
    void reset() noexcept { ic1 = ic2 = 0.0f; }

    void setCoefficients (float cutoffHz, float resonancePct, int mode, double sampleRate) noexcept
    {
        const float nyquist = (float) (sampleRate * 0.5);
        const float fc = std::clamp (cutoffHz, 20.0f, nyquist * 0.9f);
        const float g  = std::tan (3.14159265358979f * fc / (float) sampleRate);
        const float r  = std::clamp (resonancePct / 100.0f, 0.0f, 0.98f);
        const float k  = 2.0f - 2.0f * r;

        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
        kk = k;
        filterMode = mode;
    }

    float process (float x) noexcept
    {
        const float v3 = x - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;

        switch (filterMode)
        {
            case 1:  return v1;
            case 2:  return x - kk * v1 - v2;
            case 3:  return (x - kk * v1 - v2) + v2;
            default: return v2;
        }
    }

private:
    float ic1 = 0.0f, ic2 = 0.0f;
    float a1 = 1.0f, a2 = 0.0f, a3 = 0.0f, kk = 1.0f;
    int filterMode = 0;
};

/* A tuned resonator bank, a short metallic comb and slow ring modulation, all
   driven by CUTOFF and RESO. */
class AnvilSteel
{
public:
    void reset() noexcept
    {
        for (auto& b : bands) b.reset();
        comb.fill (0.0f);
        write = 0;
        combLp = combDc = ringPhase = 0.0f;
    }

    void beginBlock (float cutoffHz, float resonancePct, double sampleRate) noexcept
    {
        const auto rate = std::max (8000.0, sampleRate);
        amt = std::clamp (resonancePct / 100.0f, 0.0f, 1.0f);

        const float t = std::clamp (std::log (std::max (20.0f, cutoffHz) / 20.0f) / std::log (1000.0f), 0.0f, 1.0f);
        const float centre = 1150.0f + 6900.0f * t;
        const float nyquistGuard = (float) rate * 0.45f;

        static constexpr float ratios[4] = { 0.52f, 0.79f, 1.21f, 1.86f };
        const float resPct = 80.0f + 17.0f * amt;
        for (int i = 0; i < 4; ++i)
            bands[i].setCoefficients (std::clamp (centre * ratios[i], 120.0f, nyquistGuard), resPct, 1, rate);

        const float combHz = std::clamp (centre * 1.47f, 120.0f, nyquistGuard);
        delay = std::clamp ((int) std::round ((float) rate / combHz), 4, kComb - 1);
        fb = 0.42f + 0.46f * amt;
        ringInc = (18.0f + 120.0f * amt) * 6.28318530718f / (float) rate;
        wetGain = 0.16f + 0.54f * std::pow (amt, 1.2f);
    }

    float process (float x) noexcept
    {
        float partials = 0.0f;
        for (auto& b : bands)
            partials += b.process (x);
        partials *= 0.34f;

        const float delayed = comb[(size_t) ((write - delay) & (kComb - 1))];
        combDc += 0.0008f * (delayed - combDc);
        const float c = std::tanh (delayed - combDc);

        combLp += 0.35f * (c - combLp);
        float w = x + combLp * fb;
        w = std::tanh (w * 0.80f) * 1.25f;
        comb[(size_t) write] = w;
        write = (write + 1) & (kComb - 1);

        ringPhase += ringInc;
        if (ringPhase > 6.28318530718f)
            ringPhase -= 6.28318530718f;

        const float ringDepth = 0.12f + 0.38f * amt;
        const float ring = 1.0f - ringDepth + ringDepth * std::sin (ringPhase);
        const float wet = (partials * ring + c * 0.45f) * wetGain;
        return std::tanh (wet * 1.25f) * 0.85f;
    }

private:
    // The comb never gets longer than rate / 1690 Hz: 227 samples at 384 kHz.
    static constexpr int kComb = 256;
    std::array<float, kComb> comb {};
    AnvilSvf bands[4];
    int   write = 0, delay = 16;
    float fb = 0.5f, combLp = 0.0f, combDc = 0.0f;
    float ringPhase = 0.0f, ringInc = 0.001f;
    float wetGain = 0.0f, amt = 0.0f;
};

/* ---- 2x half-band pair (polyphase all-passes, under a sample of delay) ------ */

class AnvilHalfband
{
public:
    void reset() noexcept { up0 = up1 = down0 = down1 = {}; }

    void up (float x, float& a, float& b) noexcept { a = up0.run (kA, x); b = up1.run (kB, x); }
    float down (float a, float b) noexcept { return 0.5f * (down0.run (kA, b) + down1.run (kB, a)); }

private:
    static constexpr int kStages = 4;
    static constexpr float kA[kStages] = { 0.07711507983241622f, 0.4820706250610472f, 0.7968204713315797f, 0.9412514277740471f };
    static constexpr float kB[kStages] = { 0.2659685265210946f, 0.6651041532634957f, 0.8841015085506159f, 0.9820054141886075f };

    struct Path
    {
        float x1[kStages] {}, y1[kStages] {};
        float run (const float (&c)[kStages], float x) noexcept
        {
            for (int i = 0; i < kStages; ++i)
            {
                const float y = c[i] * (x - y1[i]) + x1[i];
                x1[i] = x;
                y1[i] = y;
                x = y;
            }
            return x;
        }
    };
    Path up0, up1, down0, down1;
};

/* ---- one pad's strip ------------------------------------------------------- */

class AnvilStrip
{
public:
    bool active = false;
    int  slot = -1;
    int  chokeGroup = 0;
    int  output = 0;
    bool fed = false;           // a voice of the pad is playing into it
    float in = 0.0f;            // this sample's sum of those voices
    float gainL = 0.0f, gainR = 0.0f;

    void reset() noexcept
    {
        filter.reset();
        steel.reset();
        half[0].reset();
        half[1].reset();
        fastEnv = slowEnv = 0.0f;
        noiseEnv = clickEnv = noiseLp = 0.0f;
        in = 0.0f;
        quiet = 0;
        rng = 0x9e3779b9u;
    }

    /* A new hit: noise and click start again. The filter and steel ring on,
       as in Anvil, where the strip never stops. */
    void hit (const AnvilSettings& s, float vel, float hitGain, float decayMs, double sampleRate) noexcept
    {
        velocity = vel;
        noiseGain = hitGain;
        const float sr = std::max (8000.0f, (float) sampleRate);
        noiseEnv = clickEnv = 1.0f;
        noiseCoef = std::exp (-6.9f / (std::clamp (decayMs * 0.001f, 0.02f, 0.30f) * sr));
        clickCoef = std::exp (-6.9f / (0.0035f * sr));
        hpCoef = std::clamp (700.0f / sr, 0.001f, 0.5f);
        quiet = 0;
        configure (s, sampleRate);
    }

    /* The pad was cut by its mute group. */
    void choke (double sampleRate) noexcept
    {
        const float fast = std::exp (-6.9f / (0.005f * std::max (8000.0f, (float) sampleRate)));
        noiseCoef = std::min (noiseCoef, fast);
        clickCoef = std::min (clickCoef, fast);
    }

    /* Once per block and on every hit: the knobs, moved by the hit's velocity. */
    void configure (const AnvilSettings& s, double sampleRate) noexcept
    {
        const float v = velocity - 0.5f;
        const float cutoff = std::clamp (s.cutoff * std::pow (2.0f, s.velCutoff * 0.01f * v * 8.0f), 20.0f, 20000.0f);
        const float driveDb = std::clamp (s.drive + s.velDrive * 0.01f * v * 36.0f, 0.0f, 36.0f);
        const float snap = std::clamp (s.attack + s.velSnap * v * 2.0f, -100.0f, 100.0f);

        filter.setCoefficients (cutoff, s.reso, (int) s.mode, sampleRate);
        steel.beginBlock (cutoff, s.reso, sampleRate);

        driveGain = std::pow (10.0f, driveDb / 20.0f);
        driveNorm = 1.0f / std::max (0.05f, std::tanh (driveGain));
        wet = std::clamp (s.driveMix * 0.01f, 0.0f, 1.0f);
        const float amount = std::clamp (driveDb / 36.0f, 0.0f, 1.0f);
        foldGain = 1.0f + 4.0f * amount;
        foldMix = 0.05f + 0.42f * amount;
        tAttack = snap / 100.0f;
        tSustain = s.sustain / 100.0f;
        const int os = std::clamp ((int) s.oversample, 0, 2);
        if (os != oversample) { half[0].reset(); half[1].reset(); oversample = os; }

        const float blend = std::clamp (s.blend * 0.01f, 0.0f, 1.0f);
        bodyGain = 1.0f - blend * 0.85f;
        noiseMix = blend * std::clamp (s.noise * 0.01f, 0.0f, 1.0f);
        fastCoef = std::exp (-1.0f / (0.0005f * (float) sampleRate));
        slowCoef = std::exp (-1.0f / (0.0500f * (float) sampleRate));
    }

    /* The pad's sound in `in`, the strip's mono output back. */
    float tick() noexcept
    {
        float x = in * bodyGain;

        if (noiseEnv > 1.0e-5f || clickEnv > 1.0e-5f)
        {
            float n = nextNoise();
            noiseLp += hpCoef * (n - noiseLp);
            n -= noiseLp;
            const float click = nextNoise() * 0.35f;
            x += (n * noiseMix * noiseEnv + click * clickEnv) * noiseGain;
            noiseEnv *= noiseCoef;
            clickEnv *= clickCoef;
        }

        const float y = strip (x);
        in = 0.0f;

        // Free once the pad has stopped and the ring has died away.
        quiet = (fed || std::abs (y) > 1.0e-5f) ? 0 : quiet + 1;
        fed = false;
        if (quiet > kQuiet)
            active = false;
        return y;
    }

    float strip (float x) noexcept
    {
        x = filter.process (x);
        x += steel.process (x);

        if (oversample == 0)
            x = shape (x);
        else if (oversample == 1)
        {
            float a, b;
            half[0].up (x, a, b);
            x = half[0].down (shape (a), shape (b));
        }
        else
        {
            float a, b;
            half[0].up (x, a, b);
            a = twice (a);
            b = twice (b);
            x = half[0].down (a, b);
        }

        const float level = std::abs (x);
        fastEnv = std::max (level, fastEnv * fastCoef);
        slowEnv += slowCoef * (level - slowEnv);
        const float attack = 1.0f + tAttack * std::max (0.0f, fastEnv - slowEnv) * 7.0f;
        const float sustain = 1.0f + tSustain * slowEnv * 1.5f;
        return x * std::clamp (attack * sustain, 0.1f, 4.0f);
    }

private:
    static constexpr int kQuiet = 4096;

    // Sine folder, then the drive, both against the dry signal.
    float shape (float x) const noexcept
    {
        const float folded = std::sin (std::clamp (x * foldGain, -6.28318530718f, 6.28318530718f));
        x += foldMix * (folded - x);
        const float driven = std::tanh (x * driveGain) * driveNorm;
        return (1.0f - wet) * x + wet * driven;
    }

    float twice (float x) noexcept
    {
        float a, b;
        half[1].up (x, a, b);
        return half[1].down (shape (a), shape (b));
    }

    float nextNoise() noexcept
    {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return (float) (int32_t) rng * 4.6566129e-10f;
    }

    AnvilSvf filter;
    AnvilSteel steel;
    AnvilHalfband half[2];
    int   oversample = 0, quiet = 0;
    float velocity = 0.5f, bodyGain = 1.0f, noiseMix = 0.0f, noiseGain = 0.0f;
    float noiseEnv = 0.0f, noiseCoef = 0.0f, clickEnv = 0.0f, clickCoef = 0.0f;
    float noiseLp = 0.0f, hpCoef = 0.01f;
    float driveGain = 1.0f, driveNorm = 1.0f, wet = 1.0f, foldGain = 1.0f, foldMix = 0.05f;
    float tAttack = 0.0f, tSustain = 0.0f;
    float fastEnv = 0.0f, slowEnv = 0.0f, fastCoef = 0.99f, slowCoef = 0.999f;
    uint32_t rng = 0x9e3779b9u;
};

/* ---- the strips that sound ------------------------------------------------- */

/* One strip per pad while the pad sounds. More strips than voices, so there is
   always one that no voice is playing into. */
template <int Voices>
class AnvilRack
{
public:
    static constexpr int kStrips = Voices + 16;

    void reset() noexcept
    {
        for (auto& s : strips) { s.active = false; s.slot = -1; }
        sounding = false;
    }

    template <typename VoiceArray>
    int claim (int slot, const VoiceArray& voices) noexcept
    {
        int pick = -1;
        for (int i = 0; i < kStrips; ++i)
            if (strips[(size_t) i].active && strips[(size_t) i].slot == slot)
                return i;
        for (int i = 0; i < kStrips && pick < 0; ++i)
            if (! strips[(size_t) i].active)
                pick = i;
        for (int i = 0; i < kStrips && pick < 0; ++i)
        {
            bool used = false;
            for (const auto& v : voices)
                used = used || (v.active && v.strip == i);
            if (! used)
                pick = i;
        }
        pick = std::max (0, pick);
        auto& s = strips[(size_t) pick];
        s.reset();
        s.slot = slot;
        s.active = true;
        sounding = true;
        return pick;
    }

    void choke (int group, int slot, int slotsPerProgram, double sampleRate) noexcept
    {
        if (! sounding)
            return;
        for (auto& s : strips)
            if (s.active && s.chokeGroup == group && s.slot != slot
                && s.slot / slotsPerProgram == slot / slotsPerProgram)
                s.choke (sampleRate);
    }

    /* settings (slot) gives the pad's knobs now. */
    template <typename Settings>
    void beginBlock (Settings&& settings, double sampleRate) noexcept
    {
        if (! sounding)
            return;
        sounding = false;
        for (auto& s : strips)
            if (s.active)
            {
                s.configure (settings (s.slot), sampleRate);
                sounding = true;
            }
    }

    void feed (int strip, float x) noexcept
    {
        auto& s = strips[(size_t) strip];
        s.in += x;
        s.fed = true;
    }

    /* out (output, left, right) for every strip that sounds. */
    template <typename Out>
    void render (Out&& out) noexcept
    {
        if (! sounding)
            return;
        for (auto& s : strips)
            if (s.active)
            {
                const float y = s.tick();
                out (s.output, y * s.gainL, y * s.gainR);
            }
    }

    AnvilStrip& operator[] (int i) noexcept { return strips[(size_t) i]; }
    bool isSounding() const noexcept { return sounding; }

private:
    std::array<AnvilStrip, (size_t) kStrips> strips {};
    bool sounding = false;
};
} // namespace mpc
