/* Headless contract tests for MPC 3060.
   Run by `node bin/apc.js build MPC3060` after the plugin target links.
   These cover the parts of the spec that pluginval cannot see: parameter
   ranges, converter maths, matrix routing, the limiter ceiling, jitter bounds,
   granular stretch and the lock-free pad/sample stores. */

#include "dsp/BusStages.h"
#include "dsp/Params.h"
#include "dsp/PadRig.h"
#include "dsp/SampleStore.h"
#include "dsp/NamMatrix.h"
#include "dsp/Voice.h"
#include "dsp/AbletonPreset.h"
#include "dsp/AbletonLive.h"
#include "disk/DiskImage.h"
#include "dsp/DiskEnvelope.h"
#include "dsp/Groove.h"
#include "dsp/Seq.h"

#include <atomic>
#include <cmath>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace
{
int failures = 0;
int checks = 0;

void check (bool condition, const std::string& what)
{
    ++checks;
    if (! condition)
    {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}

bool closeTo (float a, float b, float tol) noexcept
{
    return std::abs (a - b) <= tol;
}

constexpr double kTestRate = 48000.0;

/* ------------------------------------------------------------------ params */

struct Bag
{
    std::atomic<float> engineMode { 0.0f };
    std::atomic<float> masterClock { 40000.0f };
    std::atomic<float> drive { 6.0f };
    std::atomic<float> compand { 55.0f };
    std::atomic<float> jitter { 12.0f };
    std::atomic<float> cutoff { 14000.0f };
    std::atomic<float> resonance { 2.5f };
    std::atomic<float> swing { 54.0f };
    std::atomic<float> tuning { 0.0f };
    std::atomic<float> decay { 380.0f };
    std::atomic<float> timestretch { 100.0f };
    std::atomic<float> formant { 0.0f };
    std::atomic<float> punch { 65.0f };
    std::atomic<float> matrixDest { 0.0f };
    std::atomic<float> matrixAmount { 35.0f };

    mpc::ParamPointers p;

    Bag()
    {
        p.engineMode   = &engineMode;
        p.masterClock  = &masterClock;
        p.drive        = &drive;
        p.compand      = &compand;
        p.jitter       = &jitter;
        p.cutoff       = &cutoff;
        p.resonance    = &resonance;
        p.swing        = &swing;
        p.tuning       = &tuning;
        p.decay        = &decay;
        p.timestretch  = &timestretch;
        p.formant      = &formant;
        p.punch        = &punch;
        p.matrixDest   = &matrixDest;
        p.matrixAmount = &matrixAmount;
    }

    mpc::Params snap() const { return mpc::snapshot (p); }
};

struct ExpectedParam
{
    const char* id;
    float min;
    float max;
    float def;
    bool choice;
};

/* Transcribed from .ideas/parameter-spec.md. Kept literal on purpose: if the
   spec table and the shipped table drift, this test must fail. */
const ExpectedParam kExpected[] =
{
    { "engine_mode",   0.0f,     1.0f,     0.0f,   true  },
    { "master_clock",  8000.0f,  48000.0f, 40000.0f, false },
    { "drive",         0.0f,     20.0f,    6.0f,   false },
    { "compand",       0.0f,     100.0f,   55.0f,  false },
    { "dac_jitter",    0.0f,     100.0f,   12.0f,  false },
    { "filter_cutoff", 1000.0f,  20000.0f, 14000.0f, false },
    { "resonance",     0.5f,     10.0f,    2.5f,   false },
    { "swing",         50.0f,    75.0f,    54.0f,  false },
    { "tuning",        -24.0f,   24.0f,    0.0f,   false },
    { "decay",         50.0f,    2000.0f,  380.0f, false },
    { "timestretch",   25.0f,    300.0f,   100.0f, false },
    { "formant",       -12.0f,   12.0f,    0.0f,   false },
    { "punch",         0.0f,     100.0f,   65.0f,  false },
    { "matrix_dest",   0.0f,     6.0f,     0.0f,   true  },
    { "matrix_amount", -100.0f,  100.0f,   35.0f,  false },
};

void testParameterContract()
{
    const auto& table = mpc::descriptors();

    check (table.size() == sizeof (kExpected) / sizeof (kExpected[0]),
           "descriptor count is 15 (got " + std::to_string (table.size()) + ")");

    std::set<juce::String> ids;

    for (size_t i = 0; i < table.size() && i < sizeof (kExpected) / sizeof (kExpected[0]); ++i)
    {
        const auto& d = table[i];
        const auto& e = kExpected[i];

        check (d.id == e.id, std::string ("param ") + std::to_string (i) + " id is " + e.id);
        check (ids.insert (d.id).second, "unique id " + d.id.toStdString());
        check (closeTo (d.min, e.min, 1.0e-4f), d.id.toStdString() + " min");
        check (closeTo (d.max, e.max, 1.0e-4f), d.id.toStdString() + " max");
        check (closeTo (d.def, e.def, 1.0e-4f), d.id.toStdString() + " default");
        check ((d.type == mpc::ParamType::Choice) == e.choice, d.id.toStdString() + " type");

        if (e.choice)
            check (! d.choices.isEmpty(), d.id.toStdString() + " has choices");
    }

    // matrix_dest uses spec enum order, not the prototype's.
    const auto& matrix = table[13];
    check (matrix.choices.size() == 7, "matrix_dest has 7 choices");
    check (matrix.choices[0].containsIgnoreCase ("timestretch"), "matrix 0 = timestretch");
    check (matrix.choices[1].containsIgnoreCase ("formant"),      "matrix 1 = formant");
    check (matrix.choices[2].containsIgnoreCase ("punch"),        "matrix 2 = punch");
    check (matrix.choices[3].containsIgnoreCase ("pitch"),        "matrix 3 = pitch");
    check (matrix.choices[4].containsIgnoreCase ("cutoff"),       "matrix 4 = cutoff");
    check (matrix.choices[5].containsIgnoreCase ("drive"),        "matrix 5 = drive");
    check (matrix.choices[6].containsIgnoreCase ("decay"),        "matrix 6 = decay");
}

void testBitsEffective()
{
    Bag b;

    b.engineMode = 0.0f;
    b.tuning = -24.0f;
    check (b.snap().bitsEffective == 6, "MPC60 at -24 st drops to 6 bits");

    b.tuning = -12.0f;
    check (b.snap().bitsEffective == 9, "MPC60 at -12 st drops to 9 bits");

    b.tuning = 0.0f;
    check (b.snap().bitsEffective == 12, "MPC60 at 0 st is 12 bits");

    b.tuning = 12.0f;
    check (b.snap().bitsEffective == 12, "MPC60 above 0 st stays 12 bits");

    b.engineMode = 1.0f;
    b.tuning = -24.0f;
    check (b.snap().bitsEffective == 16, "MPC3000 ignores the pitch drop");

    // Routing the matrix into pitch must feed the same rule.
    b.engineMode = 0.0f;
    b.tuning = 0.0f;
    b.matrixDest = 3.0f;
    b.matrixAmount = -100.0f;
    const auto s = b.snap();
    check (closeTo (s.pitchSemis, -12.0f, 1.0e-4f), "matrix -100% on pitch gives -12 st");
    check (s.bitsEffective == 9, "matrix-driven pitch drop reaches the converter");
}

void testMatrixRouting()
{
    // neutral values with the Bag defaults
    const float nStretch = 1.0f, nFormant = 0.0f, nPunch = 65.0f, nPitch = 0.0f,
                nCutoff = 14000.0f, nDrive = 6.0f, nDecay = 380.0f;

    struct Result { float stretch, formant, punch, pitch, cutoff, drive, decay; };

    auto derived = [] (const mpc::Params& s)
    {
        return Result { s.stretchRatio, s.formantEffective, s.punchEffective,
                        s.pitchSemis, s.cutoffEffective, s.driveEffectiveDb,
                        s.decayEffectiveMs };
    };

    const float expectedTarget[7] =
    {
        1.7320508f, // 0 timestretch: 100% -> 300% halfway in log space
        6.0f,       // 1 formant: 0 -> 12 halfway
        82.5f,      // 2 punch: 65 -> 100 halfway
        6.0f,       // 3 pitch: 0 + 0.5*12
        16733.20f,  // 4 cutoff: sqrt(14000 * 20000)
        15.0f,      // 5 drive: 6 -> 24 halfway
        1232.882f   // 6 decay: sqrt(380 * 4000)
    };

    for (int dest = 0; dest < 7; ++dest)
    {
        Bag b;
        b.matrixAmount = 50.0f;
        b.matrixDest = (float) dest;

        const Result r = derived (b.snap());
        const float values[7] = { r.stretch, r.formant, r.punch, r.pitch,
                                  r.cutoff, r.drive, r.decay };
        const float neutral[7] = { nStretch, nFormant, nPunch, nPitch,
                                   nCutoff, nDrive, nDecay };

        const std::string tag = "matrix dest " + std::to_string (dest);

        check (closeTo (values[dest], expectedTarget[dest], 1.0e-3f), tag + " target value");

        for (int other = 0; other < 7; ++other)
            if (other != dest)
                check (closeTo (values[other], neutral[other], 1.0e-3f),
                       tag + " leaves derived field " + std::to_string (other) + " alone");
    }

    // Never routes into more than one destination at once, even when clamped.
    Bag b;
    b.matrixDest = 6.0f;
    b.matrixAmount = -100.0f;
    const auto s = b.snap();
    check (closeTo (s.decayEffectiveMs, 20.0f, 1.0e-3f), "decay -100% reaches the 20 ms floor");
    check (closeTo (s.stretchRatio, 1.0f, 1.0e-6f), "decay route leaves stretch at 100%");
    check (closeTo (s.pitchSemis, 0.0f, 1.0e-6f), "decay route leaves pitch at 0");
}

/* Regression: the fixed-delta routing used to clamp before the knob reached
   100 %, so the top of the amount range did nothing. Cutoff was the worst case
   (14 kHz hits 20 kHz near +13 %), punch at +35 %, stretch at +50 %.
   Every route must still be moving between 13/50/100 % and on the negative
   side between -50/-100 %. */
void testMatrixKeepsMoving()
{
    auto routed = [] (int dest, float amount)
    {
        Bag b;
        b.matrixDest = (float) dest;
        b.matrixAmount = amount;
        const auto s = b.snap();

        switch (dest)
        {
            case 0: return s.stretchRatio;
            case 1: return s.formantEffective;
            case 2: return s.punchEffective;
            case 3: return s.pitchSemis;
            case 4: return s.cutoffEffective;
            case 5: return s.driveEffectiveDb;
            default: return s.decayEffectiveMs;
        }
    };

    for (int dest = 0; dest < 7; ++dest)
    {
        const std::string tag = "matrix dest " + std::to_string (dest);

        const float v13 = routed (dest, 13.0f);
        const float v50 = routed (dest, 50.0f);
        const float v100 = routed (dest, 100.0f);

        check (std::abs (v50 - v13) > 0.005f * std::abs (v13),
               tag + " moves between 13 % and 50 %");
        check (std::abs (v100 - v50) > 0.005f * std::abs (v50),
               tag + " moves between 50 % and 100 %");

        const float vNeg50 = routed (dest, -50.0f);
        const float vNeg100 = routed (dest, -100.0f);
        check (std::abs (vNeg100 - vNeg50) > 0.005f * std::abs (vNeg50),
               tag + " moves between -50 % and -100 %");
    }
}

/* -------------------------------------------------------------- converters */

void testConverterMpc60()
{
    mpc::ConverterStage conv;
    conv.prepare (kTestRate);

    // compand = 0 is pure linear quantization, not a bypass.
    for (int bits : { 12, 16 })
    {
        const float n = std::pow (2.0f, (float) bits - 1.0f);

        for (float x : { 0.3f, -0.3f, 0.1234f, -0.9f, 0.001f })
        {
            float l = x, r = x;
            conv.process (l, r, 0, 0.0f, bits);

            const float want = std::round (x * n) / n;
            check (closeTo (l, want, 1.0e-6f),
                   "MPC60 linear " + std::to_string (bits) + "-bit grid at " + std::to_string (x));
            check (closeTo (l, r, 1.0e-7f), "converter is symmetric");
        }
    }

    // Companded quantisation buys resolution near zero and spends it near full scale.
    auto error = [&] (float x, float compand)
    {
        float l = x, r = x;
        conv.process (l, r, 0, compand, 12);
        return std::abs (l - x);
    };

    const float quietLin = error (0.001f, 0.0f);
    const float quietMu  = error (0.001f, 100.0f);
    const float loudLin  = error (0.95f, 0.0f);
    const float loudMu   = error (0.95f, 100.0f);

    check (quietMu < quietLin, "u-law is finer than linear 12-bit near zero");
    check (quietMu < 1.0e-4f, "u-law error near zero is below 0.01% FS");
    check (loudMu > loudLin, "u-law is coarser than linear 12-bit near full scale");

    // Resolution must follow bit depth: 4 bits is visibly coarse.
    float four = 0.3f, dummy = 0.3f;
    conv.process (four, dummy, 0, 0.0f, 4);
    check (std::abs (four * 8.0f - std::round (four * 8.0f)) < 1.0e-3f,
           "4-bit mode quantises on the 1/8 grid");

    // Values are always bounded after the converter.
    for (float x : { 4.0f, -4.0f, 0.999f, -0.999f })
    {
        float l = x, r = x;
        conv.process (l, r, 0, 55.0f, 12);
        check (std::abs (l) <= 1.0f + 1.0e-5f, "MPC60 output stays inside +/-1");
    }
}

void testConverterMpc3000()
{
    mpc::ConverterStage a, b;
    a.prepare (kTestRate);
    b.prepare (kTestRate);

    double energy = 0.0;
    bool offGrid = false;
    bool finite = true;
    bool inRange = true;
    bool differs = false;

    for (int i = 0; i < 4800; ++i)
    {
        const float x = 0.7f * std::sin (2.0f * juce::MathConstants<float>::pi * 997.0f
                                         * (float) i / (float) kTestRate);
        float l = x, r = x;
        a.process (l, r, 1, 0.0f, 16);

        if (! std::isfinite (l) || ! std::isfinite (r))
            finite = false;

        if (std::abs (l) > 1.0f || std::abs (r) > 1.0f)
            inRange = false;

        energy += (double) l * (double) l;

        const float scaled = l * 32768.0f;
        if (std::abs (scaled - std::round (scaled)) > 1.0e-3f)
            offGrid = true;

        float l2 = x, r2 = x;
        b.process (l2, r2, 1, 0.0f, 16);

        if (i > 64 && std::abs (l - l2) > 1.0e-9f)
            differs = true;
    }

    check (finite, "MPC3000 output is finite");
    check (inRange, "MPC3000 output stays inside +/-1");
    check (energy > 1.0, "MPC3000 does not silence the signal");
    check (offGrid, "MPC3000 dither keeps output off the raw 16-bit grid");
    check (! differs, "MPC3000 dither is deterministic for identical input");
}

/* ----------------------------------------------------------------- limiter */

void testLimiter()
{
    for (double sr : { 44100.0, 48000.0, 96000.0 })
    {
        mpc::MasterLimiter lim;
        lim.prepare (sr);

        const int wantLatency = (int) std::lround (0.001 * sr);
        check (lim.getLatencySamples() == wantLatency,
               "limiter latency is 1 ms at " + std::to_string ((int) sr));
        check (closeTo (lim.getCeiling(), std::pow (10.0f, -0.3f / 20.0f), 1.0e-6f),
               "limiter ceiling is -0.3 dBFS");

        float peak = 0.0f;

        for (int i = 0; i < (int) sr; ++i)
        {
            float l = 1.0f, r = -1.0f;
            lim.process (l, r);
            peak = juce::jmax (peak, std::abs (l), std::abs (r));
        }

        check (peak <= lim.getCeiling() + 1.0e-5f,
               "limiter never exceeds the ceiling at " + std::to_string ((int) sr));
        check (lim.getGainReduction() > 0.02f, "limiter reports gain reduction on a hot signal");

        // A quiet signal must pass through untouched after the lookahead.
        mpc::MasterLimiter quiet;
        quiet.prepare (sr);

        float last = 0.0f;
        for (int i = 0; i < (int) (0.01 * sr) + quiet.getLatencySamples() + 8; ++i)
        {
            float l = 0.1f, r = 0.1f;
            quiet.process (l, r);
            last = l;
        }

        check (closeTo (last, 0.1f, 1.0e-4f), "limiter leaves quiet signals alone");
    }
}

/* ------------------------------------------------------------------ jitter */

void testJitter()
{
    mpc::JitterSource src;
    src.prepare (kTestRate);

    float lo = 2.0f, hi = 0.0f;

    for (int i = 0; i < (int) (kTestRate * 2.0); ++i)
    {
        const float f = src.next (100.0f);
        lo = juce::jmin (lo, f);
        hi = juce::jmax (hi, f);

        if (! std::isfinite (f))
        {
            check (false, "jitter factor is finite");
            return;
        }
    }

    check (hi <= 1.0101f && lo >= 0.9899f, "jitter stays within +/-1% at 100% depth");
    check (hi - 1.0f > 0.002f && 1.0f - lo > 0.002f, "jitter actually modulates at 100% depth");

    mpc::JitterSource off;
    off.prepare (kTestRate);

    float worst = 0.0f;
    for (int i = 0; i < 4800; ++i)
        worst = juce::jmax (worst, std::abs (off.next (0.0f) - 1.0f));

    check (worst == 0.0f, "jitter is bit-exact at 0% depth");
}

/* ------------------------------------------------------------------- voice */

std::unique_ptr<mpc::SampleData> makeSine (double freq, double seconds, double sr)
{
    auto s = std::make_unique<mpc::SampleData>();
    s->sourceRate = sr;
    s->lengthSeconds = seconds;
    s->name = "TEST";

    const int n = (int) (seconds * sr);
    s->buffer.setSize (1, n);

    auto* d = s->buffer.getWritePointer (0);
    for (int i = 0; i < n; ++i)
        d[i] = 0.5f * std::sin (2.0f * juce::MathConstants<float>::pi * (float) freq
                                * (float) i / (float) sr);

    mpc::computePeaks (*s);
    return s;
}

struct RenderResult
{
    int   samples = 0;
    float peak = 0.0f;
    bool  finite = true;
    double crossings = 0.0;   // rising crossings with hysteresis
    double crossingSpan = 0.0;
    float  sumAbs = 0.0f;
    std::vector<float> signal;
};

/* Goertzel power at one bin. Used instead of zero-crossing counting for the
   overlap-added output: grain phase jumps add a handful of crossings, and a
   crossing counter then reads ~7% high. The DFT bin is not fooled by that. */
double goertzelPower (const std::vector<float>& x, double freq, double sr)
{
    const double w = 2.0 * juce::MathConstants<double>::pi * freq / sr;
    const double c = 2.0 * std::cos (w);
    double s1 = 0.0, s2 = 0.0;

    for (float v : x)
    {
        const double s0 = (double) v + c * s1 - s2;
        s2 = s1;
        s1 = s0;
    }

    return s1 * s1 + s2 * s2 - c * s1 * s2;
}

/* ------------------------------------------------------------ engine tone */

void testEngineTone()
{
    const double sr = kTestRate;
    const int n = (int) sr;

    std::vector<float> src ((size_t) n);

    for (int i = 0; i < n; ++i)
    {
        const double t = (double) i / sr;
        src[(size_t) i] = 0.18f * (float) (std::sin (2.0 * juce::MathConstants<double>::pi * 100.0 * t)
                                         + std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * t)
                                         + std::sin (2.0 * juce::MathConstants<double>::pi * 19000.0 * t));
    }

    auto render = [&] (int mode)
    {
        mpc::EngineTone tone;
        tone.prepare (sr);

        std::vector<float> out ((size_t) n);
        bool finite = true;

        for (int i = 0; i < n; ++i)
        {
            float l = src[(size_t) i], r = src[(size_t) i];
            tone.process (l, r, mode);

            if (! std::isfinite (l) || ! std::isfinite (r))
                finite = false;

            if (std::abs (l) > 2.0f || std::abs (r) > 2.0f)
                finite = false;

            out[(size_t) i] = l;
        }

        return std::make_pair (out, finite);
    };

    const auto mpc60 = render (0);
    const auto mpc3000 = render (1);

    const double low60 = goertzelPower (mpc60.first, 100.0, sr);
    const double mid60 = goertzelPower (mpc60.first, 1000.0, sr);
    const double top60 = goertzelPower (mpc60.first, 19000.0, sr);

    const double low30 = goertzelPower (mpc3000.first, 100.0, sr);
    const double mid30 = goertzelPower (mpc3000.first, 1000.0, sr);
    const double top30 = goertzelPower (mpc3000.first, 19000.0, sr);

    check (mpc60.second, "MPC60 engine tone stays finite and bounded");
    check (mpc3000.second, "MPC3000 engine tone stays finite and bounded");

    check (top60 / juce::jmax (1.0e-12, mid60) < 0.80 * top30 / juce::jmax (1.0e-12, mid30),
           "MPC60 engine tone is measurably darker than MPC3000");

    check (low30 / juce::jmax (1.0e-12, mid30) > 1.04 * low60 / juce::jmax (1.0e-12, mid60),
           "MPC3000 engine tone carries more low-end weight than MPC60");

    bool differs = false;
    for (int i = 256; i < n; ++i)
    {
        if (std::abs (mpc60.first[(size_t) i] - mpc3000.first[(size_t) i]) > 1.0e-6f)
        {
            differs = true;
            break;
        }
    }

    check (differs, "MPC60 and MPC3000 engine tones are distinct");
}

RenderResult renderVoice (const mpc::SampleData* sample, float stretch, float semis,
                          float formantSemis, double seconds = 10.0,
                          float decayMs = 8000.0f, int synthType = 0)
{
    RenderResult r;

    mpc::Voice v;
    mpc::VoiceTrigger t;
    t.slot = 0;
    t.pad = 0;
    t.velocity = 1.0f;
    t.pitchSemis = semis;
    t.decayMs = decayMs;
    t.punch = 0.0f;
    t.gainDb = 0.0f;
    t.stretchRatio = stretch;
    t.formantSemis = formantSemis;
    t.synthType = synthType;
    t.sample = sample;

    v.trigger (t, kTestRate);

    mpc::RenderContext ctx;
    ctx.sampleRate = kTestRate;
    ctx.clockHz = 44100.0;
    ctx.jitterFactor = 1.0f;
    ctx.zohRead = false;

    v.prepareBlock (ctx);

    const int limit = (int) (seconds * kTestRate);
    bool armed = false;
    int firstCrossing = -1, lastCrossing = -1;

    while (v.active && r.samples < limit)
    {
        float l = 0.0f, rr = 0.0f;
        v.render (ctx, l, rr);

        if (! std::isfinite (l) || ! std::isfinite (rr))
        {
            r.finite = false;
            break;
        }

        r.peak = juce::jmax (r.peak, std::abs (l), std::abs (rr));
        r.sumAbs += std::abs (l);
        r.signal.push_back (l);

        /* Hysteresis state machine: arm below -0.01, count the next time we
           exceed +0.01. Two adjacent samples never straddle both thresholds at
           these frequencies, so the naive version missed every crossing. */
        if (l < -0.01f)
            armed = true;
        else if (armed && l > 0.01f)
        {
            if (firstCrossing < 0)
                firstCrossing = r.samples;
            lastCrossing = r.samples;
            r.crossings += 1.0;
            armed = false;
        }

        ++r.samples;
    }
    if (firstCrossing >= 0 && lastCrossing > firstCrossing)
        r.crossingSpan = (double) (lastCrossing - firstCrossing);

    return r;
}

std::unique_ptr<mpc::SampleData> makeImpulse (double seconds, double position, double sr)
{
    auto s = std::make_unique<mpc::SampleData>();
    s->sourceRate = sr;
    s->lengthSeconds = seconds;
    s->name = "IMPULSE";

    const int n = (int) (seconds * sr);
    s->buffer.setSize (1, n);
    s->buffer.clear();

    const int index = juce::jlimit (0, n - 1, (int) std::lround (position * (double) (n - 1)));
    s->buffer.getWritePointer (0)[index] = 1.0f;

    mpc::computePeaks (*s);
    return s;
}

struct WarpPin
{
    float source = 0.0f;
    float target = 0.0f;
};

RenderResult renderWarp (const mpc::SampleData* sample,
                         float trimStart, float trimEnd,
                         const std::vector<WarpPin>& pins,
                         float stretch = 1.0f)
{
    RenderResult r;

    mpc::Voice v;
    mpc::VoiceTrigger t;
    t.slot = 0;
    t.pad = 0;
    t.velocity = 1.0f;
    t.pitchSemis = 0.0f;
    t.decayMs = 8000.0f;
    t.punch = 0.0f;
    t.gainDb = 0.0f;
    t.stretchRatio = stretch;
    t.trimStart = trimStart;
    t.trimEnd = trimEnd;
    t.sample = sample;
    t.warpCount = (int) juce::jmin ((size_t) mpc::kMaxMarkers, pins.size());

    for (int i = 0; i < t.warpCount; ++i)
    {
        t.warp[i].source = pins[(size_t) i].source;
        t.warp[i].target = pins[(size_t) i].target;
    }

    v.trigger (t, kTestRate);

    mpc::RenderContext ctx;
    ctx.sampleRate = kTestRate;
    ctx.clockHz = 44100.0;
    ctx.jitterFactor = 1.0f;
    ctx.zohRead = false;

    v.prepareBlock (ctx);

    const int limit = (int) (5.0 * kTestRate);

    while (v.active && r.samples < limit)
    {
        float l = 0.0f, rr = 0.0f;
        v.render (ctx, l, rr);

        if (! std::isfinite (l) || ! std::isfinite (rr))
        {
            r.finite = false;
            break;
        }

        r.peak = juce::jmax (r.peak, std::abs (l), std::abs (rr));
        r.sumAbs += std::abs (l);
        r.signal.push_back (l);
        ++r.samples;
    }

    return r;
}

int peakIndex (const RenderResult& r)
{
    int best = -1;
    float bestValue = -1.0f;

    for (int i = 0; i < (int) r.signal.size(); ++i)
    {
        const float value = std::abs (r.signal[(size_t) i]);

        if (value > bestValue)
        {
            bestValue = value;
            best = i;
        }
    }

    return best;
}

void testElasticWarp()
{
    auto impulse = makeImpulse (1.0, 0.5, kTestRate);

    const auto flat = renderWarp (impulse.get(), 0.0f, 1.0f, {});
    check (flat.finite, "warp: unwarped render is finite");
    check (flat.samples > 46000 && flat.samples < 49000,
           "warp: no pins keeps the original duration ("
               + std::to_string (flat.samples) + " frames)");

    const int flatPeak = peakIndex (flat);
    check (std::abs ((double) flatPeak / (double) flat.samples - 0.5) < 0.02,
           "warp: no pins leaves the impulse at 50 % ("
               + std::to_string (flatPeak) + " / " + std::to_string (flat.samples) + ")");

    // Pin at source 50 %, dragged to output 75 %.
    const auto late = renderWarp (impulse.get(), 0.0f, 1.0f, { { 0.5f, 0.75f } });
    check (late.finite, "warp: delayed pin render is finite");

    const int latePeak = peakIndex (late);
    const double latePosition = late.samples > 0
        ? (double) latePeak / (double) late.samples : -1.0;

    check (std::abs (latePosition - 0.75) < 0.05,
           "warp: pin (0.50 -> 0.75) moves the impulse to 75 % ("
               + std::to_string (latePosition) + ")");

    // The opposite drag must pull the same impulse forward.
    const auto early = renderWarp (impulse.get(), 0.0f, 1.0f, { { 0.5f, 0.25f } });
    const int earlyPeak = peakIndex (early);
    const double earlyPosition = early.samples > 0
        ? (double) earlyPeak / (double) early.samples : -1.0;

    check (std::abs (earlyPosition - 0.25) < 0.05,
           "warp: pin (0.50 -> 0.25) moves the impulse to 25 % ("
               + std::to_string (earlyPosition) + ")");

    // Warp targets are absolute sample positions; a trimmed pad maps them to
    // its own output timeline. Trim 25–75 %, pin target 62.5 % absolute is
    // 75 % of that slice, so the impulse from the source midpoint lands there.
    const auto trimmed = renderWarp (impulse.get(), 0.25f, 0.75f, { { 0.5f, 0.625f } });
    const int trimmedPeak = peakIndex (trimmed);
    const double trimmedPosition = trimmed.samples > 0
        ? (double) trimmedPeak / (double) trimmed.samples : -1.0;

    check (std::abs (trimmedPosition - 0.75) < 0.06,
           "warp: trim-relative pins land at 75 % of the trimmed output ("
               + std::to_string (trimmedPosition) + ")");

    // Warp is pitch-preserving: a 440 Hz tone stays 440 Hz when the map moves.
    auto sine = makeSine (440.0, 0.5, kTestRate);
    const auto warpedTone = renderWarp (sine.get(), 0.0f, 1.0f, { { 0.25f, 0.6f } });

    check (goertzelPower (warpedTone.signal, 440.0, kTestRate)
             > 4.0 * goertzelPower (warpedTone.signal, 220.0, kTestRate),
           "warp: pin mapping keeps 440 Hz above 220 Hz");
    check (goertzelPower (warpedTone.signal, 440.0, kTestRate)
             > 4.0 * goertzelPower (warpedTone.signal, 880.0, kTestRate),
           "warp: pin mapping keeps 440 Hz above 880 Hz");

    // Warp and the global stretch control compose.
    const auto warpedStretch = renderWarp (impulse.get(), 0.0f, 1.0f,
                                           { { 0.5f, 0.75f } }, 2.0f);
    const int stretchPeak = peakIndex (warpedStretch);
    const double stretchPosition = warpedStretch.samples > 0
        ? (double) stretchPeak / (double) warpedStretch.samples : -1.0;

    check (warpedStretch.samples > 90000,
           "warp: 200 % stretch doubles the warped duration ("
               + std::to_string (warpedStretch.samples) + " frames)");
    check (std::abs (stretchPosition - 0.75) < 0.06,
           "warp: the pin still lands at 75 % of a 200 % stretched output ("
               + std::to_string (stretchPosition) + ")");
}

void testVoicePitchAndStretch()
{
    auto sine = makeSine (440.0, 0.5, kTestRate);

    // Baseline: unity, zero-order-hold path (stretch exactly 100%).
    const auto unity = renderVoice (sine.get(), 1.0f, 0.0f, 0.0f);
    check (unity.finite, "unity render is finite");
    check (unity.samples > 22000 && unity.samples < 26000,
           "unity plays the sample once (" + std::to_string (unity.samples) + " frames)");

    const double unityHz = unity.crossingSpan > 0.0
                         ? unity.crossings * kTestRate / unity.crossingSpan : 0.0;
    check (std::abs (unityHz - 440.0) < 440.0 * 0.03,
           "unity pitch is 440 Hz (measured " + std::to_string ((int) unityHz) + ")");

    // +12 st without stretching must double the pitch (440 -> 880).
    const auto octave = renderVoice (sine.get(), 1.0f, 12.0f, 0.0f);
    check (octave.finite, "+12 st render is finite");
    const double octaveHz = octave.crossingSpan > 0.0
                          ? octave.crossings * kTestRate / octave.crossingSpan : 0.0;
    check (std::abs (octaveHz - 880.0) < 880.0 * 0.05,
           "pitch tuning doubles the rate (measured " + std::to_string ((int) octaveHz) + ")");
    check (octave.samples < unity.samples * 0.65,
           "pitch tuning halves the playback duration");

    // 200% stretch: twice as long, same pitch.
    const auto stretched = renderVoice (sine.get(), 2.0f, 0.0f, 0.0f);
    check (stretched.finite, "stretched render is finite");
    check (stretched.peak < 4.0f, "stretched render stays bounded");

    const double durationRatio = (double) stretched.samples / (double) unity.samples;
    check (std::abs (durationRatio - 2.0) < 0.08,
           "200% stretch doubles the duration (ratio "
           + std::to_string (durationRatio) + ")");

    /* Pitch invariance is measured in the frequency domain. Crossing counts on
       overlap-added output read ~7% high because each grain boundary can add a
       crossing; the spectrum does not care about phase jumps. The signal is
       phase-modulated, so absolute bin power is not comparable to a clean sine
       — what matters is that the original partial is still the strongest. */
    auto keepsFundamental = [&] (const std::vector<float>& sig, double base)
    {
        const double ref = goertzelPower (sig, base, kTestRate);

        for (double mult : { 0.25, 0.5, 0.75, 1.5, 2.0, 3.0 })
            if (goertzelPower (sig, base * mult, kTestRate) >= ref)
                return false;

        return true;
    };

    check (keepsFundamental (stretched.signal, 440.0),
           "200% stretch keeps 440 Hz as the strongest partial");

    check (goertzelPower (stretched.signal, 440.0, kTestRate)
             > 4.0 * goertzelPower (stretched.signal, 220.0, kTestRate),
           "200% stretch does not halve the pitch");

    check (goertzelPower (stretched.signal, 440.0, kTestRate)
             > 4.0 * goertzelPower (stretched.signal, 880.0, kTestRate),
           "200% stretch does not double the pitch");

    // 50% stretch: half as long.
    const auto squeezed = renderVoice (sine.get(), 0.5f, 0.0f, 0.0f);
    check (squeezed.finite, "50% stretch is finite");
    const double squeezeRatio = (double) squeezed.samples / (double) unity.samples;
    check (std::abs (squeezeRatio - 0.5) < 0.08,
           "50% stretch halves the duration (ratio " + std::to_string (squeezeRatio) + ")");
    check (keepsFundamental (squeezed.signal, 440.0),
           "50% stretch keeps 440 Hz as the strongest partial");

    // A silent/no-sample voice falls back to the synth and stays healthy.
    const auto synth = renderVoice (nullptr, 1.0f, 0.0f, 0.0f, 1.0);
    check (synth.finite, "synth fallback is finite");
    check (synth.peak > 0.001f, "synth fallback makes sound");

    /* Factory voices are warpable: stretch has to lengthen a synth hit just as
       it lengthens a sample. */
    const auto synthUnity = renderVoice (nullptr, 1.0f, 0.0f, 0.0f, 2.0, 220.0f, 0);
    const auto synthStretched = renderVoice (nullptr, 3.0f, 0.0f, 0.0f, 2.0, 220.0f, 0);
    check (synthUnity.finite && synthStretched.finite, "stretched synth stays finite");
    check (synthUnity.peak > 0.001f && synthStretched.peak > 0.001f,
           "stretched synth still makes sound");
    check (synthStretched.samples > synthUnity.samples * 2,
           "300% stretch lengthens a factory synth voice");
}

void testFormantStability()
{
    auto sine = makeSine (440.0, 0.25, kTestRate);

    for (float semis : { -12.0f, 0.0f, 12.0f })
    {
        const auto r = renderVoice (sine.get(), 1.0f, 0.0f, semis);
        const std::string tag = "formant " + std::to_string ((int) semis) + " st";

        check (r.finite, tag + " stays finite");
        check (r.peak < 3.0f, tag + " stays bounded");
        check (r.peak > 0.01f, tag + " still passes audio");
    }

    // The tilt must actually change the signal, or the parameter is inert.
    auto a = makeSine (440.0, 0.1, kTestRate);
    const auto flat = renderVoice (a.get(), 1.0f, 0.0f, 0.0f);
    const auto tilted = renderVoice (a.get(), 1.0f, 0.0f, 12.0f);
    check (std::abs (flat.sumAbs - tilted.sumAbs) > 1.0f,
           "formant changes the rendered signal");
}

/* v1.7: the envelope moves, the pitch does not. A 110 Hz buzz through one
   resonance at 1 kHz: the strongest harmonic must follow the knob. */
void testFormantShift()
{
    mpc::SampleData s;
    s.sourceRate = kTestRate;
    s.lengthSeconds = 1.0;
    const int n = (int) kTestRate;
    s.buffer.setSize (1, n);
    for (int i = 0; i < n; ++i)
    {
        double v = 0.0;
        for (int h = 1; h * 110 < 8000; ++h)
            v += (0.03 + std::exp (-std::pow ((h * 110.0 - 1000.0) / 200.0, 2.0)))
                 * std::sin (juce::MathConstants<double>::twoPi * 110.0 * h * i / kTestRate);
        s.buffer.setSample (0, i, (float) (0.1 * v));
    }
    mpc::computePeaks (s);

    auto peakHz = [] (const RenderResult& r)     // strongest harmonic of 110 Hz, 330 Hz up
    {
        double best = 0.0, at = 0.0;
        const int from = (int) (0.3 * kTestRate), len = (int) (0.4 * kTestRate);
        for (int h = 3; h * 110 < 6000; ++h)
        {
            double re = 0.0, im = 0.0;
            for (int i = 0; i < len; ++i)
            {
                const double a = juce::MathConstants<double>::twoPi * 110.0 * h * i / kTestRate;
                re += r.signal[(size_t) (from + i)] * std::cos (a);
                im += r.signal[(size_t) (from + i)] * std::sin (a);
            }
            if (re * re + im * im > best) { best = re * re + im * im; at = h * 110.0; }
        }
        return at;
    };
    auto rms = [] (const RenderResult& r) { double e = 0.0; for (float v : r.signal) e += (double) v * v; return std::sqrt (e / (double) juce::jmax ((size_t) 1, r.signal.size())); };
    auto db = [] (double a, double b) { return 20.0 * std::log10 (juce::jmax (1.0e-9, a) / juce::jmax (1.0e-9, b)); };

    const auto flat = renderVoice (&s, 1.0f, 0.0f, 0.0f);
    const auto up = renderVoice (&s, 1.0f, 0.0f, 7.0f);
    const auto down = renderVoice (&s, 1.0f, 0.0f, -7.0f);
    const double f0 = peakHz (flat), f1 = peakHz (up), f2 = peakHz (down);
    std::cout << "  formant peak: flat " << f0 << " Hz, +7 st " << f1 << " Hz, -7 st " << f2 << " Hz; level "
              << db (rms (up), rms (flat)) << " / " << db (rms (down), rms (flat)) << " dB\n";
    check (std::abs (f0 - 990.0) < 120.0, "formant 0 st leaves the resonance where it is");
    check (f1 > 1250.0 && f1 < 1800.0, "formant +7 st moves the resonance up by about a fifth");
    check (f2 > 500.0 && f2 < 800.0, "formant -7 st moves the resonance down by about a fifth");
    check (std::abs (db (rms (up), rms (flat))) < 2.0 && std::abs (db (rms (down), rms (flat))) < 2.0,
           "formant keeps the level");
    check (up.samples == flat.samples && down.samples == flat.samples, "formant keeps the length");

    // Factory drums answer it too, from the first sample, and stay clean.
    for (int type = 0; type < 4; ++type)
        for (float st : { -12.0f, 12.0f })
        {
            const auto a = renderVoice (nullptr, 1.0f, 0.0f, 0.0f, 2.0, 380.0f, type);
            const auto b = renderVoice (nullptr, 1.0f, 0.0f, st, 2.0, 380.0f, type);
            double d = 0.0, e = 1.0e-9;
            for (size_t i = 0; i < a.signal.size() && i < b.signal.size(); ++i)
            { d += std::pow (a.signal[i] - b.signal[i], 2.0); e += (double) a.signal[i] * a.signal[i]; }
            const auto tag = "factory voice " + std::to_string (type) + " formant " + std::to_string ((int) st);
            std::cout << "  " << tag << ": change " << std::sqrt (d / e) << ", level " << db (rms (b), rms (a)) << " dB, peak " << a.peak << " -> " << b.peak << "\n";
            check (b.finite && b.peak < 3.0f, tag + " stays clean");
            check (std::sqrt (d / e) > 0.15, tag + " is audible");
            check (std::abs (db (rms (b), rms (a))) < 4.0, tag + " keeps the level");
        }

    // Turned while the pad sounds, and back to 0: no click, no NaN.
    {
        mpc::Voice v;
        mpc::VoiceTrigger t;
        t.decayMs = 8000.0f; t.sustain = 1.0f; t.punch = 0.0f; t.sample = &s; t.followLive = true;
        v.trigger (t, kTestRate);
        mpc::RenderContext ctx;
        ctx.sampleRate = kTestRate; ctx.clockHz = 44100.0; ctx.zohRead = false;
        float last = 0.0f, step = 0.0f, flatStep = 0.0f;
        bool finite = true;
        for (int i = 0; i < 40000 && v.active; ++i)
        {
            if (i % 256 == 0)
            {
                v.setLive (0.0f, i < 8000 ? 0.0f : i < 24000 ? (float) (i - 8000) / 1600.0f : 0.0f, 0.0f, 1.0f);
                v.prepareBlock (ctx);
            }
            float l = 0.0f, r = 0.0f;
            v.render (ctx, l, r);
            finite = finite && std::isfinite (l);
            if (i > 100) (i < 8000 ? flatStep : step) = juce::jmax (i < 8000 ? flatStep : step, std::abs (l - last));
            last = l;
        }
        check (finite && step < flatStep * 3.0f, "formant can be turned while a pad sounds without a click");
    }
}

/* v1.7: a captured pad adds the turn of the main knobs to its own values. */
void testPadRig()
{
    mpc::Params g;
    g.tuning = 2.0f; g.formant = 1.0f; g.punch = 50.0f; g.decayMs = 400.0f; g.timestretch = 100.0f;
    mpc::applyMatrixRouting (g, 1, 0.0f);

    mpc::PadSnapshot ps;
    ps.elasticMemory = true;
    ps.pitchSemis = -3.0f; ps.formantSemis = 4.0f; ps.punch = 80.0f; ps.decayMs = 200.0f; ps.stretchRatio = 1.5f;
    ps.matrixDest = 1;
    for (auto& a : ps.matrixAmounts) a = 0.0f;
    mpc::stampRig (ps, g);

    auto p = mpc::padParams (ps, g);
    check (closeTo (p.tuning, -3.0f, 1.0e-4f) && closeTo (p.formant, 4.0f, 1.0e-4f) && closeTo (p.punch, 80.0f, 1.0e-4f)
           && closeTo (p.decayMs, 200.0f, 1.0e-2f) && closeTo (p.stretchRatio, 1.5f, 1.0e-4f),
           "captured pad: untouched knobs play the captured values");

    g.tuning = 5.0f; g.formant = -2.0f; g.punch = 40.0f; g.decayMs = 800.0f; g.timestretch = 200.0f;
    mpc::applyMatrixRouting (g, 1, 0.0f);
    p = mpc::padParams (ps, g);
    check (closeTo (p.tuning, 0.0f, 1.0e-4f) && closeTo (p.formant, 1.0f, 1.0e-4f) && closeTo (p.punch, 70.0f, 1.0e-4f)
           && closeTo (p.decayMs, 400.0f, 1.0e-2f) && closeTo (p.stretchRatio, 3.0f, 1.0e-4f),
           "captured pad: a turned knob turns the pad by as much");

    mpc::applyMatrixRouting (g, 1, 50.0f);
    check (mpc::padParams (ps, g).formantEffective > 5.0f, "captured pad: the matrix amount knob reaches it");
    mpc::applyMatrixRouting (g, 3, 100.0f);
    check (mpc::padParams (ps, g).pitchSemis > 11.0f, "captured pad: a newly picked matrix target plays");

    ps.elasticMemory = false;
    check (closeTo (mpc::padParams (ps, g).tuning, 5.0f, 1.0e-6f), "a pad without capture plays the main knobs");
}

/* v1.7: COMPANDING is audible, 55 % is the old sound. */
void testCompandTone()
{
    mpc::StorageWord a, b;
    a.set (12, 55.0f);
    b.set (12, 55.0f); b.setTone (55.0f);
    bool same = true;
    for (int i = -100; i <= 100; ++i) same = same && a ((float) i / 100.0f) == b ((float) i / 100.0f);
    check (same, "companding 55 % is unchanged");

    auto gain = [] (float pct, float x) { mpc::StorageWord w; w.set (12, pct); w.setTone (pct); return 20.0f * std::log10 (std::abs (w (x)) / std::abs (x)); };
    std::cout << "  companding at -40 dB: 0 % " << gain (0.0f, 0.01f) << " dB, 100 % " << gain (100.0f, -0.01f) << " dB\n";
    check (gain (100.0f, -0.01f) > 6.0f && gain (0.0f, 0.01f) < -4.0f, "companding lifts or drops the quiet part of a hit");
    check (std::abs (gain (100.0f, 1.0f)) < 0.1f && std::abs (gain (0.0f, -1.0f)) < 0.1f, "companding keeps full level");
}

/* ------------------------------------------------------------- punch shaper */

void testPunch()
{
    auto sample = std::make_unique<mpc::SampleData>();
    sample->sourceRate = kTestRate;
    sample->lengthSeconds = 0.30;
    sample->name = "DECAY CLICK";

    const int n = (int) (0.30 * kTestRate);
    sample->buffer.setSize (1, n);
    auto* data = sample->buffer.getWritePointer (0);

    for (int i = 0; i < n; ++i)
    {
        const double t = (double) i / kTestRate;
        data[i] = (float) (std::exp (-t / 0.045)
                           * std::sin (2.0 * juce::MathConstants<double>::pi * 180.0 * t));
    }

    mpc::computePeaks (*sample);

    auto render = [&sample] (float punch)
    {
        mpc::Voice v;
        mpc::VoiceTrigger t;
        t.slot = 0;
        t.pad = 0;
        t.velocity = 1.0f;
        t.pitchSemis = 0.0f;
        t.decayMs = 8000.0f;
        t.punch = punch;
        t.gainDb = 0.0f;
        t.stretchRatio = 1.0f;
        t.formantSemis = 0.0f;
        t.sample = sample.get();

        v.trigger (t, kTestRate);

        mpc::RenderContext ctx;
        ctx.sampleRate = kTestRate;
        ctx.clockHz = 44100.0;
        ctx.jitterFactor = 1.0f;
        ctx.zohRead = false;

        v.prepareBlock (ctx);

        double early = 0.0, late = 0.0;
        const int limit = (int) (0.2 * kTestRate);

        for (int i = 0; i < limit && v.active; ++i)
        {
            float l = 0.0f, r = 0.0f;
            v.render (ctx, l, r);

            if (i < 480) early += std::abs (l);
            if (i >= limit - 2400) late += std::abs (l);
        }

        return std::pair<double, double> (early, late);
    };

    const auto dry = render (0.0f);
    const auto punched = render (100.0f);

    check (punched.first > dry.first * 1.2,
           "punch lifts the leading transient instead of applying a flat gain");
    check (punched.second <= dry.second * 1.35 && punched.second >= dry.second * 0.65,
           "punch leaves the sustain close to the dry level");
}

/* ------------------------------------------------------------- pad stores */

void testPadStateStore()
{
    mpc::PadStateStore store;

    const auto defaults = store.copyAll();
    check (defaults[(size_t) 0].nameString() == "KICK 1", "default pad 1 name");
    check (defaults[(size_t) 15].nameString() == "CRASH", "default pad 16 name");
    check (defaults[(size_t) 8].chokeGroup == 1, "closed hat is in the hat choke group");
    check (defaults[(size_t) 0].chokeGroup == 0, "kick is not choked");

    store.mutate (5, [] (mpc::PadSnapshot& p)
    {
        p.setName ("MY SNARE");
        p.padTuning = 7.0f;
        p.missing = true;
    });

    const auto& after = store.read (5);
    check (after.nameString() == "MY SNARE", "mutate publishes the new name");
    check (closeTo (after.padTuning, 7.0f, 1.0e-6f), "mutate publishes the new tuning");
    check (after.missing, "mutate publishes the missing flag");
    check (store.read (4).nameString() == "FAT SNARE", "mutate leaves neighbours alone");

    // Out-of-range slot must clamp, not corrupt memory.
    const auto& clamped = store.read (100000);
    check (clamped.nameString() == "CRASH", "out-of-range read clamps to the last slot");

    // publishAll replaces the whole set.
    auto next = store.copyAll();
    next[(size_t) 2].setName ("BANK B KICK");
    store.publishAll (next);
    check (store.read (2).nameString() == "BANK B KICK", "publishAll replaces the set");
    check (store.read (5).nameString() == "MY SNARE", "publishAll keeps the copied contents");

    // Long names are truncated, never overflowed.
    store.mutate (0, [] (mpc::PadSnapshot& p)
    {
        p.setName ("THIS NAME IS MUCH LONGER THAN THIRTY-ONE CHARACTERS");
    });
    check (store.read (0).nameString().length() <= 31, "pad name is truncated to 31 chars");

    // Per-pad elastic / NAM memory.
    check (!defaults[(size_t) 0].elasticMemory, "pads follow the global rig by default");
    check (closeTo (defaults[(size_t) 0].stretchRatio, 1.0f, 1.0e-6f),
           "default per-pad stretch is unity");

    // v1.3 per-pad ADSR defaults: synth voices keep the one-shot shape.
    check (closeTo (defaults[(size_t) 0].envAttackMs, 0.8f, 1.0e-6f),
           "default envelope attack is 0.8 ms");
    check (closeTo (defaults[(size_t) 0].envSustain, 0.0f, 1.0e-6f),
           "factory synth voices default to zero sustain");
    check (closeTo (defaults[(size_t) 0].envReleaseMs, 5.0f, 1.0e-6f),
           "default envelope release is 5 ms");

    store.mutate (6, [] (mpc::PadSnapshot& p)
    {
        p.envAttackMs = 120.0f;
        p.envSustain = 0.65f;
        p.envReleaseMs = 850.0f;
        p.decayMs = 1200.0f;
    });

    const auto envPad = store.read (6);
    check (closeTo (envPad.envAttackMs, 120.0f, 1.0e-6f), "pad attack round-trips");
    check (closeTo (envPad.envSustain, 0.65f, 1.0e-6f), "pad sustain round-trips");
    check (closeTo (envPad.envReleaseMs, 850.0f, 1.0e-6f), "pad release round-trips");
    check (closeTo (envPad.decayMs, 1200.0f, 1.0e-6f), "pad ADSR decay round-trips");
    check (closeTo (store.read (7).envSustain, 0.0f, 1.0e-6f),
           "pad ADSR does not leak to neighbours");

    store.mutate (5, [] (mpc::PadSnapshot& p)
    {
        p.elasticMemory = true;
        p.stretchRatio = 1.75f;
        p.formantSemis = -3.0f;
        p.punch = 88.0f;
        p.matrixDest = 4;
        p.matrixAmount = -40.0f;
        p.pitchSemis = 5.0f;
        p.decayMs = 620.0f;
    });

    const auto memoryPad = store.read (5);
    check (memoryPad.elasticMemory, "pad memory flag is stored per slot");
    check (closeTo (memoryPad.stretchRatio, 1.75f, 1.0e-6f), "pad stretch memory");
    check (closeTo (memoryPad.formantSemis, -3.0f, 1.0e-6f), "pad formant memory");
    check (closeTo (memoryPad.punch, 88.0f, 1.0e-6f), "pad punch memory");
    check (memoryPad.matrixDest == 4, "pad matrix destination memory");
    check (closeTo (memoryPad.matrixAmount, -40.0f, 1.0e-6f), "pad matrix amount memory");
    check (closeTo (memoryPad.pitchSemis, 5.0f, 1.0e-6f), "pad pitch memory");
    check (closeTo (memoryPad.decayMs, 620.0f, 1.0e-6f), "pad decay memory");
    check (! store.read (4).elasticMemory, "pad memory does not leak to neighbours");

    store.resetToDefaults();
    check (store.read (5).nameString() == "RIMSHOT", "resetToDefaults restores the kit");
}

void testSampleArena()
{
    mpc::SampleArena arena;

    check (arena.get (0) == nullptr, "empty arena returns null");
    check (arena.get (-1) == nullptr, "negative slot returns null");
    check (arena.get (mpc::kNumSlots) == nullptr, "out-of-range slot returns null");
    check (arena.installedCount() == 0, "empty arena count is 0");

    auto sample = makeSine (220.0, 0.01, kTestRate);
    auto* raw = arena.install (3, std::move (sample));

    check (raw != nullptr, "install returns the stored pointer");
    check (arena.get (3) == raw, "install publishes to the slot");
    check (arena.get (2) == nullptr, "install does not touch other slots");
    check (arena.installedCount() == 1, "installed count tracks entries");
    check (raw->numSamples() > 0 && raw->sourceRate == kTestRate, "installed sample is intact");

    check (arena.install (mpc::kNumSlots, makeSine (220.0, 0.01, kTestRate)) == nullptr,
           "out-of-range install is rejected");
    check (arena.install (4, nullptr) == nullptr, "null install is rejected");

    arena.clear (3);
    check (arena.get (3) == nullptr, "clear removes the slot");
    check (arena.installedCount() == 0, "clear updates the count");

    // Re-installing after clear is allowed and the old entry stays alive.
    check (arena.install (3, makeSine (330.0, 0.01, kTestRate)) != nullptr,
           "slot can be reused after clear");
    check (arena.get (3) != nullptr, "reused slot reads back");
}

/* ------------------------------------------------------------- nam matrix */

void testNamMatrixMemory()
{
    mpc::NamMatrix matrix;

    check (matrix.amount (0) == mpc::NamMatrix::kDefaultAmount,
           "matrix starts with the default amount on every destination");

    matrix.setAmount (2, 80.0f);
    check (matrix.amount (2) == 80.0f, "setAmount stores per destination");
    check (matrix.amount (1) == mpc::NamMatrix::kDefaultAmount,
           "setting one destination leaves the others alone");

    matrix.setAmount (2, -140.0f);
    check (matrix.amount (2) == -100.0f, "amount clamps below -100");
    matrix.setAmount (2, 400.0f);
    check (matrix.amount (2) == 100.0f, "amount clamps above +100");

    matrix.setAmount (-3, 12.0f);
    matrix.setAmount (99, 24.0f);
    check (matrix.amount (-3) == 12.0f, "destination below 0 clamps to TIMESTRETCH");
    check (matrix.amount (99) == 24.0f, "destination above 6 clamps to DECAY");

    // Round-trip through the persisted CSV form.
    const auto encoded = matrix.encode();
    mpc::NamMatrix restored;
    restored.decode (encoded);
    check (restored.encode() == encoded, "matrix encode/decode round-trips");

    restored.decode ({});
    check (restored.amount (0) == mpc::NamMatrix::kDefaultAmount,
           "empty state resets the matrix table");

    restored.decode ("10,20,30");
    check (restored.amount (0) == 10.0f && restored.amount (2) == 30.0f,
           "decode reads the stored values");
    check (restored.amount (6) == mpc::NamMatrix::kDefaultAmount,
           "missing trailing values fall back to the default");

    restored.reset();
    check (restored.amount (6) == mpc::NamMatrix::kDefaultAmount,
           "reset restores every destination");
}

void testPerPadMatrixRouting()
{
    mpc::Params base;
    base.tuning = 0.0f;
    base.timestretch = 100.0f;
    base.formant = 0.0f;
    base.punch = 65.0f;
    base.cutoff = 14000.0f;
    base.driveDb = 6.0f;
    base.decayMs = 380.0f;

    auto routed = base;
    mpc::applyMatrixRouting (routed, 4, 100.0f);
    check (routed.cutoffEffective > base.cutoff,
           "per-pad routing pushes the destination to its limit");
    check (routed.stretchRatio == base.timestretch / 100.0f,
           "routing a non-stretch destination leaves stretch alone");

    // Switching destination must re-route from the untouched base values.
    mpc::applyMatrixRouting (routed, 0, 100.0f);
    check (routed.cutoffEffective == base.cutoff,
           "re-routing from the base restores the old destination");
    check (routed.stretchRatio > base.timestretch / 100.0f,
           "re-routing applies the new destination");

    // A second pass from an already routed snapshot must not compound.
    auto twice = base;
    mpc::applyMatrixRouting (twice, 2, 100.0f);
    mpc::applyMatrixRouting (twice, 2, 100.0f);
    check (twice.punchEffective == 100.0f,
           "routing twice lands on the same limit, not past it");

    mpc::PadSnapshot pad;
    pad.matrixAmounts[0] = 11.0f;
    pad.matrixAmounts[5] = 66.0f;
    check (pad.matrixAmountForDest (0) == 11.0f,
           "pad stores an amount for its stretch destination");
    check (pad.matrixAmountForDest (5) == 66.0f,
           "pad stores a separate amount for drive");
    check (pad.matrixAmountForDest (99) == pad.matrixAmounts[6],
           "out-of-range pad destination clamps to the last slot");
}
} // namespace

/* ------------------------------------------------------- v1.3 envelope */

std::unique_ptr<mpc::SampleData> makeLongTone (double seconds, double hz = 220.0)
{
    auto s = std::make_unique<mpc::SampleData>();
    s->sourceRate = kTestRate;
    s->lengthSeconds = seconds;
    s->name = "LONG TONE";

    const int n = (int) (seconds * kTestRate);
    s->buffer.setSize (1, n);
    auto* d = s->buffer.getWritePointer (0);

    for (int i = 0; i < n; ++i)
        d[i] = 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi
                                        * hz * (double) i / kTestRate);

    mpc::computePeaks (*s);
    return s;
}

mpc::VoiceTrigger longToneTrigger (const mpc::SampleData* sample)
{
    mpc::VoiceTrigger t;
    t.slot = 0;
    t.pad = 0;
    t.velocity = 1.0f;
    t.decayMs = 380.0f;
    t.attackMs = 0.8f;
    t.sustain = 1.0f;
    t.releaseMs = 20.0f;
    t.punch = 0.0f;
    t.gainDb = 0.0f;
    t.stretchRatio = 1.0f;
    t.sample = sample;
    return t;
}

#include "AnvilChecks.h"
#include "OnePadChecks.h"

void testLongSamplePlaysToTrimEnd()
{
    auto sample = makeLongTone (10.0);

    mpc::Voice v;
    v.trigger (longToneTrigger (sample.get()), kTestRate);

    mpc::RenderContext ctx;
    ctx.sampleRate = kTestRate;
    ctx.clockHz = 44100.0;
    ctx.jitterFactor = 1.0f;
    ctx.zohRead = false;
    v.prepareBlock (ctx);

    double early = 0.0, late = 0.0;
    int earlyN = 0, lateN = 0;

    const int total = (int) (9.0 * kTestRate);

    for (int i = 0; i < total; ++i)
    {
        float l = 0.0f, r = 0.0f;
        v.render (ctx, l, r);

        const double t = (double) i / kTestRate;

        if (t > 1.0 && t < 1.5) { early += (double) l * l; ++earlyN; }
        if (t > 6.0 && t < 6.5) { late += (double) l * l; ++lateN; }
    }

    const double earlyRms = std::sqrt (early / juce::jmax (1, earlyN));
    const double lateRms = std::sqrt (late / juce::jmax (1, lateN));

    check (v.active, "10 s sample sustains past its 380 ms decay");
    check (earlyRms > 0.1, "long sample is audible in the first second");
    check (lateRms > 0.1, "long sample is still audible at 6 s (old bug cut here)");
    check (lateRms > earlyRms * 0.6, "sustained tail keeps its level");
}

void testNoteOffRelease()
{
    auto sample = makeLongTone (10.0);

    auto trigger = longToneTrigger (sample.get());
    trigger.releaseMs = 100.0f;

    mpc::Voice v;
    v.trigger (trigger, kTestRate);

    mpc::RenderContext ctx;
    ctx.sampleRate = kTestRate;
    ctx.clockHz = 44100.0;
    ctx.jitterFactor = 1.0f;
    ctx.zohRead = false;
    v.prepareBlock (ctx);

    for (int i = 0; i < (int) (1.0 * kTestRate); ++i)
    {
        float l = 0.0f, r = 0.0f;
        v.render (ctx, l, r);
    }

    check (v.active, "held sample is active before note-off");

    const float before = v.getEnv();
    v.noteOff();

    check (v.getEnv() == before, "note-off does not jump the envelope");

    float previous = 0.0f;
    bool first = true;
    double peak = 0.0;
    double maxStep = 0.0;
    int samples = 0;

    while (v.active && samples < (int) (1.0 * kTestRate))
    {
        float l = 0.0f, r = 0.0f;
        v.render (ctx, l, r);

        peak = juce::jmax (peak, (double) std::abs (l));
        if (! first)
            maxStep = juce::jmax (maxStep, (double) std::abs (l - previous));
        previous = l;
        first = false;
        ++samples;
    }

    check (! v.active, "note-off ends the voice after the release ramp");
    check (samples < (int) (0.5 * kTestRate), "release ramp is shorter than half a second");
    check (peak < 0.5, "release does not produce a tail above the source peak");
    check (maxStep < 0.05, "release ramp has no click");
}

void testEnvelopeStages()
{
    auto sample = makeLongTone (10.0);

    mpc::RenderContext ctx;
    ctx.sampleRate = kTestRate;
    ctx.clockHz = 44100.0;
    ctx.jitterFactor = 1.0f;
    ctx.zohRead = false;

    auto renderFor = [] (mpc::Voice& v, mpc::RenderContext& c, int samples)
    {
        for (int i = 0; i < samples; ++i)
        {
            float l = 0.0f, r = 0.0f;
            v.render (c, l, r);
        }
    };

    // Attack shape: hold the decay long so the attack peak is visible.
    {
        auto trigger = longToneTrigger (sample.get());
        trigger.attackMs = 50.0f;
        trigger.decayMs = 4000.0f;
        trigger.sustain = 0.5f;

        mpc::Voice v;
        v.trigger (trigger, kTestRate);
        v.prepareBlock (ctx);

        renderFor (v, ctx, (int) (0.025 * kTestRate));
        const float halfAttack = v.getEnv();
        check (halfAttack > 0.25f && halfAttack < 0.75f, "attack reaches half after half its time");

        renderFor (v, ctx, (int) (0.035 * kTestRate)); // 60 ms total, attack done
        check (v.getEnv() > 0.95f, "attack reaches full level");
    }

    // Decay and sustain: a short decay settles on the sustain level.
    {
        auto trigger = longToneTrigger (sample.get());
        trigger.attackMs = 0.8f;
        trigger.decayMs = 100.0f;
        trigger.sustain = 0.5f;
        trigger.releaseMs = 20.0f;

        mpc::Voice v;
        v.trigger (trigger, kTestRate);
        v.prepareBlock (ctx);

        renderFor (v, ctx, (int) (0.6 * kTestRate));
        check (std::abs (v.getEnv() - 0.5f) < 0.02f, "decay settles on the sustain level");
        check (v.active, "partial sustain keeps the voice alive");

        v.noteOff();
        renderFor (v, ctx, (int) (0.5 * kTestRate));
        check (! v.active, "partial sustain still releases on note-off");
    }
}

void testSynthVoiceStaysOneShot()
{
    mpc::Voice v;
    mpc::VoiceTrigger t;
    t.slot = 0;
    t.pad = 0;
    t.velocity = 1.0f;
    t.decayMs = 200.0f;
    t.attackMs = 0.8f;
    t.sustain = 0.0f;       // factory voices keep the one-shot drum shape
    t.releaseMs = 5.0f;
    t.punch = 0.0f;
    t.gainDb = 0.0f;
    t.synthType = 0;
    t.sample = nullptr;

    v.trigger (t, kTestRate);

    mpc::RenderContext ctx;
    ctx.sampleRate = kTestRate;
    ctx.clockHz = 44100.0;
    ctx.jitterFactor = 1.0f;
    ctx.zohRead = false;
    v.prepareBlock (ctx);

    bool reachedFull = false;

    for (int i = 0; i < (int) (2.0 * kTestRate) && v.active; ++i)
    {
        float l = 0.0f, r = 0.0f;
        v.render (ctx, l, r);
        if (v.getEnv() > 0.95f)
            reachedFull = true;
    }

    check (reachedFull, "synth voice still reaches its attack peak");
    check (! v.active, "zero-sustain synth voice still frees itself after decay");

    // A raised sustain must not turn a drum generator into an endless tone.
    mpc::Voice held;
    auto heldTrigger = t;
    heldTrigger.sustain = 1.0f;
    heldTrigger.decayMs = 200.0f;
    held.trigger (heldTrigger, kTestRate);
    held.prepareBlock (ctx);

    int heldSamples = 0;
    while (held.active && heldSamples < (int) (3.0 * kTestRate))
    {
        float l = 0.0f, r = 0.0f;
        held.render (ctx, l, r);
        ++heldSamples;
    }

    check (! held.active, "synth voice is capped at its virtual duration");
    check (heldSamples < (int) (1.0 * kTestRate), "synth cap is tighter than one second");
}


/* ------------------------------------------------------- v1.4 machine stage */

double machineVoiceFrequency (int engine, double clockHz, double sourceRate)
{
    // One second of a 1 kHz sine recorded at sourceRate.
    auto smp = std::make_unique<mpc::SampleData>();
    smp->sourceRate = sourceRate;
    smp->lengthSeconds = 1.0;
    smp->name = "SINE";
    const int n = (int) sourceRate;
    smp->buffer.setSize (1, n);
    for (int i = 0; i < n; ++i)
        smp->buffer.getWritePointer (0)[i] = 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * i / sourceRate);
    mpc::computePeaks (*smp);

    mpc::Voice v;
    mpc::VoiceTrigger t;
    t.sample = smp.get();
    t.decayMs = 8000.0f;
    t.sustain = 1.0f;
    t.punch = 0.0f;
    v.trigger (t, kTestRate);

    mpc::RenderContext ctx;
    ctx.sampleRate = kTestRate;
    ctx.clockHz = clockHz;
    ctx.zohRead = engine == 0;
    ctx.nativeClockHz = engine == 0 ? 40000.0 : 44100.0;
    ctx.storeBits = engine == 0 ? 12 : 16;
    ctx.compandPct = engine == 0 ? 100.0f : 0.0f;
    v.prepareBlock (ctx);

    // Count rising zero crossings over the middle half second.
    int crossings = 0;
    float prev = 0.0f;
    const int from = (int) (0.2 * kTestRate), to = (int) (0.7 * kTestRate);
    for (int i = 0; i < to && v.active; ++i)
    {
        float l = 0.0f, r = 0.0f;
        v.render (ctx, l, r);
        if (i > from && prev <= 0.0f && l > 0.0f)
            ++crossings;
        prev = l;
    }
    return crossings / 0.5;
}

double toneGainDb (int engine, double clockHz, double freq)
{
    mpc::EngineTone tone;
    tone.prepare (kTestRate);
    tone.setClock (clockHz);

    const int n = (int) kTestRate / 2;
    double inPow = 0.0, outPow = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const float x = 0.02f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * freq * i / kTestRate);
        float l = x, r = x;
        tone.process (l, r, engine);
        if (i > n / 4)
        {
            inPow += (double) x * x;
            outPow += (double) l * l;
        }
    }
    return 10.0 * std::log10 (outPow / juce::jmax (1.0e-20, inPow));
}

void testMachineStage()
{
    // Stock clock = original pitch (v1.3 played the MPC60 1.7 st flat).
    const double f60 = machineVoiceFrequency (0, 40000.0, 44100.0);
    const double f30 = machineVoiceFrequency (1, 44100.0, 44100.0);
    check (std::abs (f60 - 1000.0) < 10.0, "MPC60 at 40 kHz plays a 1 kHz sample at 1 kHz (" + std::to_string (f60) + ")");
    check (std::abs (f30 - 1000.0) < 10.0, "MPC3000 at 44.1 kHz plays a 1 kHz sample at 1 kHz (" + std::to_string (f30) + ")");

    // Clock is still tape speed: half the clock, an octave down.
    const double half = machineVoiceFrequency (0, 20000.0, 44100.0);
    check (std::abs (half - 500.0) < 8.0, "MPC60 at 20 kHz plays an octave down (" + std::to_string (half) + ")");

    // Documented 18 kHz response: flat at 10 kHz, well down at 20 kHz.
    const double g10 = toneGainDb (0, 40000.0, 10000.0);
    const double g20 = toneGainDb (0, 40000.0, 20000.0);
    check (g10 > -0.5, "MPC60 output stage <= 0.5 dB down at 10 kHz (" + std::to_string (g10) + " dB)");
    check (g20 < -3.0, "MPC60 output stage >= 3 dB down at 20 kHz (" + std::to_string (g20) + " dB)");

    // Reconstruction corner follows the clock down.
    const double g5slow = toneGainDb (0, 16000.0, 9000.0);
    check (g5slow < -3.0, "MPC60 reconstruction closes with a 16 kHz clock (" + std::to_string (g5slow) + " dB at 9 kHz)");

    // MPC3000 stays open through the audio band.
    const double g30 = toneGainDb (1, 44100.0, 18000.0);
    check (g30 > -0.5, "MPC3000 output stage is flat at 18 kHz (" + std::to_string (g30) + " dB)");

    // 12-bit non-linear is quieter than 12-bit linear on quiet material.
    double errLin = 0.0, errNl = 0.0, sig = 0.0;
    mpc::StorageWord nl, lin;
    nl.set (12, 100.0f);
    lin.set (12, 0.0f);
    for (int i = 0; i < 4800; ++i)
    {
        const float x = 0.004f * (float) std::sin (0.0137 * i);
        sig += (double) x * x;
        errLin += std::pow ((double) lin (x) - x, 2.0);
        errNl += std::pow ((double) nl (x) - x, 2.0);
    }
    check (errNl * 4.0 < errLin, "12-bit non-linear store is >= 6 dB quieter than linear on quiet signals");

    // Precomputed word matches the converter's reference curve.
    bool same = true;
    for (int i = -200; i <= 200; ++i)
    {
        const float x = (float) i / 173.0f;
        if (std::abs (nl (x) - mpc::storeWord (x, 12, 100.0f)) > 2.0e-6f)
            same = false;
    }
    check (same, "StorageWord equals storeWord over the full range");

    // Factory voices go through the machine: finite, bounded, and different
    // from a bare (no storage) voice at a low clock.
    auto renderKick = [] (int bits)
    {
        mpc::Voice v;
        mpc::VoiceTrigger t;
        t.decayMs = 300.0f;
        t.punch = 0.0f;
        v.trigger (t, kTestRate);
        mpc::RenderContext ctx;
        ctx.sampleRate = kTestRate;
        ctx.clockHz = 12000.0;
        ctx.nativeClockHz = 40000.0;
        ctx.storeBits = bits;
        ctx.compandPct = 100.0f;
        v.prepareBlock (ctx);
        std::vector<float> out;
        while (v.active && out.size() < 48000)
        {
            float l = 0.0f, r = 0.0f;
            v.render (ctx, l, r);
            out.push_back (l);
        }
        return out;
    };

    const auto bare = renderKick (0);
    const auto held = renderKick (12);
    bool finite = true, differs = false;
    for (size_t i = 0; i < held.size(); ++i)
    {
        if (! std::isfinite (held[i]) || std::abs (held[i]) > 2.0f) finite = false;
        if (i < bare.size() && std::abs (held[i] - bare[i]) > 1.0e-4f) differs = true;
    }
    check (finite && ! held.empty(), "machine-sampled factory voice stays finite and bounded");
    check (differs, "factory voice is sampled by the machine clock");
}

/* ---- v1.4.1: imported samples follow the controls ------------------------- */

void testSampleDecayShape()
{
    // Full sustain at the default DECAY: the whole slice plays.
    auto s = mpc::sampleDecayShape (mpc::kDefaultDecayMs, 1.0f, 4.0);
    check (closeTo (s.sustain, 1.0f, 1.0e-6f), "default DECAY keeps an imported sample whole");

    s = mpc::sampleDecayShape (1500.0f, 1.0f, 4.0);
    check (closeTo (s.sustain, 1.0f, 1.0e-6f), "DECAY above default never cuts a sample");

    // Half the default: fades out at half the slice length.
    s = mpc::sampleDecayShape (mpc::kDefaultDecayMs * 0.5f, 1.0f, 4.0);
    check (closeTo (s.sustain, 0.0f, 1.0e-6f), "lowered DECAY turns the sample into a decaying one-shot");
    check (closeTo (s.decayMs, 2000.0f, 1.0f), "lowered DECAY is relative to the slice length");

    // A pad whose sustain was edited keeps the absolute ms.
    s = mpc::sampleDecayShape (120.0f, 0.4f, 4.0);
    check (closeTo (s.decayMs, 120.0f, 1.0e-3f) && closeTo (s.sustain, 0.4f, 1.0e-6f),
           "edited sustain keeps the absolute decay");

    // The voice actually goes quiet earlier.
    auto sample = makeLongTone (4.0);
    auto t = longToneTrigger (sample.get());
    const auto shape = mpc::sampleDecayShape (mpc::kDefaultDecayMs * 0.25f, 1.0f, 4.0);
    t.decayMs = shape.decayMs;
    t.sustain = shape.sustain;

    mpc::Voice v;
    v.trigger (t, kTestRate);
    mpc::RenderContext ctx;
    ctx.sampleRate = kTestRate;
    ctx.clockHz = 44100.0;
    ctx.zohRead = false;
    v.prepareBlock (ctx);

    for (int i = 0; i < (int) (2.0 * kTestRate) && v.active; ++i)
    {
        float l = 0.0f, r = 0.0f;
        v.render (ctx, l, r);
    }

    check (! v.active, "a quarter DECAY ends a 4 s sample well before 2 s");
}

void testLiveControlsOnPlayingSample()
{
    auto sample = makeLongTone (3.0, 200.0);

    mpc::RenderContext ctx;
    ctx.sampleRate = kTestRate;
    ctx.clockHz = 44100.0;
    ctx.zohRead = false;

    auto crossings = [] (const std::vector<float>& x)
    {
        int n = 0;
        for (size_t i = 1; i < x.size(); ++i)
            if ((x[i - 1] < 0.0f) != (x[i] < 0.0f))
                ++n;
        return n;
    };

    // Pitch: a following voice moves an octave when TUNING moves mid-note.
    {
        auto t = longToneTrigger (sample.get());
        t.followLive = true;

        mpc::Voice v;
        v.trigger (t, kTestRate);
        v.prepareBlock (ctx);

        std::vector<float> before, after;
        const int block = 256;

        for (int b = 0; b < (int) (1.0 * kTestRate) / block; ++b)
        {
            if (b == (int) (0.5 * kTestRate) / block)
                v.setLive (12.0f, 0.0f, 0.0f, 1.0f);

            v.prepareBlock (ctx);

            for (int i = 0; i < block; ++i)
            {
                float l = 0.0f, r = 0.0f;
                v.render (ctx, l, r);
                const double tSec = (double) (b * block + i) / kTestRate;
                if (tSec > 0.1 && tSec < 0.4) before.push_back (l);
                if (tSec > 0.6 && tSec < 0.9) after.push_back (l);
            }
        }

        const float ratio = (float) crossings (after) / (float) juce::jmax (1, crossings (before));
        check (ratio > 1.8f && ratio < 2.2f, "live TUNING moves a playing sample by an octave");
    }

    // A captured (non-following) voice ignores the live knobs.
    {
        auto t = longToneTrigger (sample.get());
        t.followLive = false;

        mpc::Voice v;
        v.trigger (t, kTestRate);
        v.setLive (12.0f, 0.0f, 0.0f, 1.0f);
        v.prepareBlock (ctx);

        std::vector<float> out;
        for (int i = 0; i < (int) (0.3 * kTestRate); ++i)
        {
            float l = 0.0f, r = 0.0f;
            v.render (ctx, l, r);
            if (i > (int) (0.05 * kTestRate)) out.push_back (l);
        }

        const float hz = (float) crossings (out) * 0.5f / 0.25f;
        check (std::abs (hz - 200.0f) < 15.0f, "captured pad keeps its own pitch");
    }

    // Stretch: turning STRETCH up mid-note lengthens what is left.
    {
        auto t = longToneTrigger (sample.get());
        t.followLive = true;

        mpc::Voice v;
        v.trigger (t, kTestRate);
        v.prepareBlock (ctx);

        int frames = 0;
        bool finite = true;
        const int block = 256;

        while (v.active && frames < (int) (10.0 * kTestRate))
        {
            if (frames == block * ((int) (1.0 * kTestRate) / block))
                v.setLive (0.0f, 0.0f, 0.0f, 2.0f);

            v.prepareBlock (ctx);

            for (int i = 0; i < block && v.active; ++i, ++frames)
            {
                float l = 0.0f, r = 0.0f;
                v.render (ctx, l, r);
                finite = finite && std::isfinite (l);
            }
        }

        check (finite, "live stretch output stays finite");
        const double seconds = (double) frames / kTestRate;
        // 1 s at 1x, then the remaining ~1.9 s of source at 2x ≈ 4.8 s.
        check (seconds > 4.2 && seconds < 5.4, "live STRETCH lengthens the rest of a playing sample");
    }
}

/* ---- v1.4.1: Ableton presets ---------------------------------------------- */

void testAbletonPresetParse()
{
    const juce::String drumRack =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<Ableton><GroupDevicePreset><BranchPresets>"
        "<DrumBranchPreset Id=\"0\"><DevicePresets><AbletonDevicePreset><Device><OriginalSimpler>"
        "<SampleRef><FileRef><RelativePath Value=\"Samples/Kick.wav\"/>"
        "<Path Value=\"C:/Kits/Kick 01.wav\"/></FileRef></SampleRef>"
        "</OriginalSimpler></Device></AbletonDevicePreset></DevicePresets>"
        "<ZoneSettings><ReceivingNote Value=\"92\"/></ZoneSettings></DrumBranchPreset>"
        "<DrumBranchPreset Id=\"1\"><DevicePresets><AbletonDevicePreset><Device><OriginalSimpler>"
        "<SampleRef><FileRef><Path Value=\"C:/Kits/Snare.wav\"/></FileRef></SampleRef>"
        "</OriginalSimpler></Device></AbletonDevicePreset></DevicePresets>"
        "<ZoneSettings><ReceivingNote Value=\"90\"/></ZoneSettings></DrumBranchPreset>"
        "</BranchPresets></GroupDevicePreset></Ableton>";

    // Live stores .adg gzip-compressed.
    juce::MemoryOutputStream packed;
    {
        juce::GZIPCompressorOutputStream gz (packed, 6, juce::GZIPCompressorOutputStream::windowBitsGZIP);
        gz << drumRack;
    }

    const auto text = mpc::decompressAbletonData (packed.getData(), packed.getDataSize());
    check (text.contains ("DrumBranchPreset"), "gzip .adg data decompresses");

    const auto refs = mpc::parseAbletonPreset (text);
    check (refs.size() == 2, "both Drum Rack pads are found");

    if (refs.size() == 2)
    {
        check (refs[0].padIndex == 0, "ReceivingNote 92 (C1) is the first pad");
        check (refs[1].padIndex == 2, "ReceivingNote 90 (D1) is the third pad");
        check (refs[0].path == "C:/Kits/Kick 01.wav", "Live 11 absolute path is read");
        check (refs[0].relativePath == "Samples/Kick.wav", "Live 11 relative path is read");
        check (refs[1].name == "Snare.wav", "file name falls back to the path");
    }

    // Live 10 style: hex UTF-16 path in <Data>, no drum rack -> sequential.
    juce::String hex;
    for (auto c : juce::String ("C:\\S\\Hat.wav"))
        hex << juce::String::toHexString ((int) (c & 0xff)).paddedLeft ('0', 2)
            << juce::String::toHexString ((int) ((c >> 8) & 0xff)).paddedLeft ('0', 2);

    const auto simpler = "<Ableton><OriginalSimpler><SampleRef><FileRef><Name Value=\"Hat.wav\"/><Data>"
                       + hex + "</Data></FileRef></SampleRef></OriginalSimpler></Ableton>";
    const auto plain = mpc::parseAbletonPreset (mpc::decompressAbletonData (
        simpler.toRawUTF8(), simpler.getNumBytesAsUTF8()));

    check (plain.size() == 1 && plain[0].padIndex == -1, "a Simpler preset is one sequential sample");
    if (plain.size() == 1)
        check (plain[0].path == "C:/S/Hat.wav", "Live 10 hex path decodes");
}

/* ---- v1.4.1: MPC groove ---------------------------------------------------- */

void testGrooveSwing()
{
    mpc::GrooveSettings g;          // 16ths, whole-percent steps, no EARLY
    mpc::PadGroove follow;

    auto at = [&] (double ppq, float swing)
    {
        return ppq + mpc::grooveOffset (ppq, swing, g, follow, 0.0).offsetBeats;
    };

    // Measured MPC 3000 positions (Ableton "Swing MPC 3000 16ths" grooves).
    check (std::abs (at (0.25, 54.0f) - 0.2709) < 0.002, "16ths 54 % matches the MPC 3000 (0.2709)");
    check (std::abs (at (0.25, 71.0f) - 0.3542) < 0.002, "16ths 71 % matches the MPC 3000 (0.3542)");
    check (std::abs (at (0.0, 71.0f)) < 1.0e-9 && std::abs (at (0.5, 71.0f) - 0.5) < 1.0e-9,
           "on-beats never move");
    check (std::abs (at (0.25, 50.0f) - 0.25) < 1.0e-9, "50 % is straight");

    g.grid = (int) mpc::SwingGrid::Eighths;
    check (std::abs (at (0.5, 54.0f) - 0.5417) < 0.002, "8ths 54 % matches the MPC 3000 (0.5417)");
    g.grid = (int) mpc::SwingGrid::Sixteenths;

    // A note between grid steps keeps its own timing.
    check (std::abs (at (0.125, 66.0f) - 0.125) < 1.0e-9, "off-grid notes are not swung");

    // Steps.
    check (closeTo (mpc::quantiseSwing (57.4f, (int) mpc::SwingSteps::WholePercent), 57.0f, 1.0e-6f),
           "whole-percent steps round like the machines");
    check (closeTo (mpc::quantiseSwing (60.5f, (int) mpc::SwingSteps::Classic), 62.0f, 1.0e-6f),
           "CLASSIC snaps to the nearest favourite");
    check (closeTo (mpc::quantiseSwing (90.0f, (int) mpc::SwingSteps::Free), 75.0f, 1.0e-6f),
           "swing never passes 75 %");

    // Per pad.
    mpc::PadGroove off;   off.swingMode = mpc::PadGroove::Off;
    mpc::PadGroove own;   own.swingMode = mpc::PadGroove::Own; own.swingPct = 66.0f;
    check (std::abs (mpc::grooveOffset (0.25, 62.0f, g, off, 0.0).offsetBeats) < 1.0e-9,
           "a pad with swing OFF stays straight");
    check (std::abs (mpc::grooveOffset (0.25, 54.0f, g, own, 0.0).offsetBeats - 0.08) < 1.0e-6,
           "a pad's own swing overrides the global one");

    // Nudge: late always works, early only with EARLY lookahead.
    mpc::PadGroove late;  late.nudgeTicks = 3;
    mpc::PadGroove early; early.nudgeTicks = -4;
    check (std::abs (mpc::grooveOffset (0.0, 50.0f, g, late, 0.0).offsetBeats - 3.0 / 96.0) < 1.0e-9,
           "nudge moves a pad late in 96 PPQ ticks");
    check (mpc::grooveOffset (0.0, 50.0f, g, early, 0.0).offsetBeats >= 0.0,
           "without EARLY a pad can never play before it is sent");
    check (std::abs (mpc::grooveOffset (0.0, 50.0f, g, early, 0.1).offsetBeats + 4.0 / 96.0) < 1.0e-9,
           "with EARLY a pad can move early");

    // 96 PPQ grid.
    g.ppq96 = true;
    const double t = 0.3 + mpc::grooveOffset (0.3, 50.0f, g, follow, 0.0).offsetBeats;
    check (std::abs (t * 96.0 - std::round (t * 96.0)) < 1.0e-6 && t >= 0.3,
           "96 PPQ snaps a note forward to the machine's tick");
    g.ppq96 = false;

    // Centred swing keeps the spacing but splits it around the grid.
    g.early = (int) mpc::EarlyMode::Centred;
    const double on  = mpc::grooveOffset (0.0,  66.0f, g, follow, 0.2).offsetBeats;
    const double odd = mpc::grooveOffset (0.25, 66.0f, g, follow, 0.2).offsetBeats;
    check (on < 0.0 && odd > 0.0 && std::abs ((odd - on) - 0.08) < 1.0e-9,
           "CENTRE splits the swing: same gap, on-beats early");
    g.early = 0;

    // Accent.
    check (closeTo (mpc::accentVelocity (0.8f, true, 25.0f), 1.0f, 1.0e-6f), "accent lifts swung notes");
    check (closeTo (mpc::accentVelocity (0.8f, false, 25.0f), 0.8f, 1.0e-6f), "accent leaves on-beats");

    // Layouts.
    check (mpc::layoutFor (1, "Kick 1", 0, false).swingMode == mpc::PadGroove::Off,
           "HATS ONLY keeps the kick straight");
    check (mpc::layoutFor (1, "Closed Hat", 0, true).swingMode == mpc::PadGroove::Follow,
           "HATS ONLY swings a hat sample by name");
    check (mpc::layoutFor (2, "Snare 2", 1, false).nudgeTicks > 0,
           "LAID BACK drags the snare");
    check (mpc::layoutFor (2, "Kick", 0, false).nudgeTicks == 0, "LAID BACK leaves the kick on time");
}


/* ---- v1.5.0 CLASSIC SEQ ------------------------------------------------------ */

struct LayoutProbe : juce::AudioProcessor
{
    LayoutProbe() : apvts (*this, nullptr, "P", mpc::makeLayout()) {}
    const juce::String getName() const override { return "probe"; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}
    juce::AudioProcessorValueTreeState apvts;
};

void testSequencerParameters()
{
    LayoutProbe probe;
    const auto& all = probe.getParameters();
    check (all.size() == (int) mpc::descriptors().size() + mpc::kNumSeqParams + mpc::kNumRefParams,
           "15 frozen + 17 sequencer + 5 reference system parameters (got " + std::to_string (all.size()) + ")");
    for (auto* id : { "ref_on", "ref_room", "ref_stage", "ref_wall", "ref_mix" })
        check (probe.apvts.getParameter (id) != nullptr, std::string ("reference system parameter ") + id);
    if (auto* last = dynamic_cast<juce::RangedAudioParameter*> (all.getLast()))
        check (last->getParameterID() == "ref_mix", "reference system parameters come last");

    // The frozen 15 keep their place at the front.
    for (size_t i = 0; i < mpc::descriptors().size() && (int) i < all.size(); ++i)
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (all[(int) i]))
            check (p->getParameterID() == mpc::descriptors()[i].id, "frozen param order " + std::to_string (i));

    auto* seqP = probe.apvts.getParameter ("seq_number");
    check (seqP != nullptr, "seq_number exists");
    if (seqP != nullptr)
    {
        check (closeTo (seqP->convertFrom0to1 (0.0f), 1.0f, 1.0e-4f), "seq_number min 1");
        check (closeTo (seqP->convertFrom0to1 (1.0f), 64.0f, 1.0e-4f), "seq_number max 64");
    }

    for (int t = 1; t <= 16; ++t)
        check (probe.apvts.getParameter ("track_mute_" + juce::String (t)) != nullptr,
               "track_mute_" + std::to_string (t) + " exists");

    check (mpc::kNumSlots == 256 && mpc::kSlotsPerProgram == 64, "4 programs x 64 pads");
}

mpc::seq::Event ev (int tick, int pad, int vel = 100)
{
    mpc::seq::Event e;
    e.tick = tick;
    e.pad = pad;
    e.vel = vel;
    return e;
}

void testTimingCorrect()
{
    using namespace mpc::seq;
    PlayContext ctx;
    ctx.globalSwing = 54.0f;
    ctx.groove.grid = (int) mpc::SwingGrid::Sixteenths;
    mpc::PadGroove pg;
    bool swung = false;

    TimingCorrect own;
    own.follow = false;
    own.noteValue = Nv16;
    own.swing = 54.0f;

    // The odd 16th moves to 54 % of the pair: 24 + 0.04 * 48 = 25.92 ticks.
    check (std::abs (correctedTick (ev (24, 0), own, ctx, pg, swung) - 25.92) < 1.0e-6 && swung,
           "TC 1/16 54 % moves the off-beat 1.92 ticks");
    check (std::abs (correctedTick (ev (0, 0), own, ctx, pg, swung) - 0.0) < 1.0e-9 && ! swung,
           "TC leaves the on-beat");
    check (std::abs (correctedTick (ev (48, 0), own, ctx, pg, swung) - 48.0) < 1.0e-9, "TC even step stays");

    // A late-played note is pulled to its grid step.
    check (std::abs (correctedTick (ev (5, 0), own, ctx, pg, swung) - 0.0) < 1.0e-9, "TC quantises 5 -> 0");

    // Strength 50 %: half way from 20 to the swung 25.92.
    own.strength = 50;
    check (std::abs (correctedTick (ev (20, 0), own, ctx, pg, swung) - 22.96) < 1.0e-6, "TC strength 50 %");
    own.strength = 100;

    // Window 50 %: catch within 6 ticks of the grid only.
    own.window = 50;
    check (std::abs (correctedTick (ev (18, 0), own, ctx, pg, swung) - 25.92) < 1.0e-6, "TC window catches 6 ticks away");
    check (std::abs (correctedTick (ev (17, 0), own, ctx, pg, swung) - 17.0) < 1.0e-9, "TC window leaves 7 ticks away");
    own.window = 100;

    // Triplets never swing; shift moves everything.
    own.noteValue = Nv16T;
    own.swing = 66.0f;
    check (std::abs (correctedTick (ev (16, 0), own, ctx, pg, swung) - 16.0) < 1.0e-9, "TC triplets do not swing");
    own.shift = -3;
    check (std::abs (correctedTick (ev (16, 0), own, ctx, pg, swung) - 13.0) < 1.0e-9, "SHIFT TIMING -3 ticks");

    // FOLLOW: the same maths as the DAW-MIDI groove.
    TimingCorrect follow;
    const auto r = mpc::grooveOffset (24.0 / 96.0, 54.0f, ctx.groove, pg, kLookBeats);
    check (std::abs (correctedTick (ev (24, 0), follow, ctx, pg, swung) - (24.0 + r.offsetBeats * 96.0)) < 1.0e-9,
           "FOLLOW equals grooveOffset");
    check (std::abs (correctedTick (ev (24, 0), follow, ctx, pg, swung) - 25.92) < 1.0e-6, "FOLLOW 54 % = 25.92");

    // Per-note nudge always applies.
    auto n = ev (0, 0);
    n.nudge = 7;
    check (std::abs (correctedTick (n, follow, ctx, pg, swung) - 7.0) < 1.0e-9, "note nudge +7");
}

struct Collected { double tick; int pad; float vel; int track; };

template <typename Fn>
std::vector<Collected> run (mpc::seq::Player& pl, const mpc::seq::Model& m, double to, int req, bool song,
                            Fn&& tweak)
{
    std::vector<Collected> out;
    mpc::seq::PlayContext ctx;
    mpc::seq::AudibleTracks aud;
    tweak (ctx, aud);
    pl.advance (m, to, req, song, ctx, aud,
                [] (int, int) { return mpc::PadGroove {}; },
                [&] (const mpc::seq::Hit& h) { out.push_back ({ h.tick, h.pad, h.velocity, h.track }); });
    return out;
}

std::vector<Collected> run (mpc::seq::Player& pl, const mpc::seq::Model& m, double to, int req, bool song)
{
    return run (pl, m, to, req, song, [] (mpc::seq::PlayContext&, mpc::seq::AudibleTracks&) {});
}

bool hasHit (const std::vector<Collected>& v, double tick, int pad)
{
    for (const auto& c : v)
        if (std::abs (c.tick - tick) < 1.0e-6 && c.pad == pad)
            return true;
    return false;
}

void testPlayerSequenceAndSong()
{
    using namespace mpc::seq;
    auto m = std::make_unique<Model>();
    m->seqs[0].bars = 1;
    m->seqs[0].tracks[0].events = { ev (0, 0), ev (192, 1) };
    m->seqs[1].bars = 1;
    m->seqs[1].tracks[0].events = { ev (96, 2) };
    for (auto* s : { &m->seqs[0], &m->seqs[1] })
        s->tracks[0].tc.follow = false, s->tracks[0].tc.noteValue = NvOff;

    Player pl;
    pl.start (*m, 0.0, 0, false);
    auto a = run (pl, *m, 2.0, 0, false);
    check (a.size() == 1 && hasHit (a, 0.0, 0), "first two beats: one kick");

    // NEXT SEQ: requested mid-pass, takes over at the end of the bar.
    auto b = run (pl, *m, 6.0, 1, false);
    check (hasHit (b, 192.0, 1), "rest of SEQ 01 still plays");
    check (! hasHit (b, 384.0, 0), "SEQ 01 does not loop once SEQ 02 is queued");
    check (hasHit (b, 480.0, 2), "SEQ 02 starts at the bar line (beat 5)");
    check (pl.locate (*m, 3.0, false).seq == 0 && pl.locate (*m, 4.5, false).seq == 1, "locate around the switch");

    // Loop off: one pass only.
    m->seqs[0].loop = false;
    Player once;
    once.start (*m, 0.0, 0, false);
    auto c = run (once, *m, 12.0, 0, false);
    check (c.size() == 2, "loop off plays the sequence once (" + std::to_string (c.size()) + " hits)");
    m->seqs[0].loop = true;

    // Looping sequence wraps.
    Player loop;
    loop.start (*m, 0.0, 0, false);
    auto d = run (loop, *m, 8.0, 0, false);
    check (hasHit (d, 384.0, 0) && hasHit (d, 576.0, 1), "loop plays pass 2");

    // SONG: SEQ 01 x2, SEQ 02 x1, then loop.
    m->song = { { 0, 2 }, { 1, 1 } };
    Player song;
    song.start (*m, 0.0, 0, true);
    auto e = run (song, *m, 12.0, 0, true);
    check (hasHit (e, 0.0, 0) && hasHit (e, 384.0, 0) && hasHit (e, 864.0, 2), "song chain 1-1-2");
    check (! hasHit (e, 768.0, 0), "song step 2 is SEQ 02, not SEQ 01");
    auto f = run (song, *m, 16.0, 0, true);
    check (hasHit (f, 1152.0, 0), "song loops back to step 1");
    check (std::abs (songLengthBeats (*m) - 12.0) < 1.0e-9, "song length 12 beats");
    m->songLoop = false;
    check (! locateSong (*m, 13.0).valid, "song without loop ends");

    // Starting mid-sequence (DAW at bar 3).
    Player mid;
    mid.start (*m, 9.0, 0, false);
    auto g = run (mid, *m, 13.0, 0, false);
    check (! hasHit (g, 768.0, 0) && hasHit (g, 960.0, 1) && hasHit (g, 1152.0, 0), "start mid-bar plays from there");
}

void testMuteSoloProbability()
{
    using namespace mpc::seq;
    auto m = std::make_unique<Model>();
    m->seqs[0].bars = 1;
    m->seqs[0].tracks[0].events = { ev (0, 0) };
    m->seqs[0].tracks[1].events = { ev (0, 1) };

    auto withMasks = [&] (uint32_t mute, uint32_t solo)
    {
        Player pl;
        pl.start (*m, 0.0, 0, false);
        return run (pl, *m, 1.0, 0, false,
                    [mute, solo] (PlayContext&, AudibleTracks& a) { a.muteMask = mute; a.soloMask = solo; });
    };

    check (withMasks (0, 0).size() == 2, "both tracks play");
    check (withMasks (1, 0).size() == 1 && withMasks (1, 0)[0].pad == 1, "mute track 1");
    check (withMasks (0, 2).size() == 1 && withMasks (0, 2)[0].pad == 1, "solo track 2");

    // Probability 0 never, 50 about half, over many passes.
    m->seqs[0].tracks[1].events.clear();
    m->seqs[0].tracks[0].events[0].prob = 0;
    {
        Player pl;
        pl.start (*m, 0.0, 0, false);
        check (run (pl, *m, 400.0, 0, false).empty(), "probability 0 never plays");
    }
    m->seqs[0].tracks[0].events[0].prob = 50;
    {
        Player pl;
        pl.start (*m, 0.0, 0, false);
        const auto n = run (pl, *m, 400.0, 0, false).size();   // 100 passes
        check (n > 30 && n < 70, "probability 50 plays about half (" + std::to_string (n) + "/100)");
    }
}

void testRollFlamAccentHumanize()
{
    using namespace mpc::seq;
    Track tr;
    tr.tc.follow = false;
    tr.tc.noteValue = NvOff;
    PlayContext ctx;
    std::vector<Hit> hits;
    auto emit = [&] (const Hit& h) { hits.push_back (h); };

    auto e = ev (96, 3, 127);
    e.roll = 4;
    e.dur = 24;
    expandEvent (e, 0, 0, tr, 0u, ctx, mpc::PadGroove {}, true, emit);
    check (hits.size() == 4, "roll 4 = 4 hits");
    check (hits.size() == 4 && std::abs (hits[1].tick - 102.0) < 1.0e-9 && std::abs (hits[3].tick - 114.0) < 1.0e-9,
           "roll spaced across the note");
    check (hits.size() == 4 && hits[0].velocity < hits[3].velocity, "roll builds up");

    hits.clear();
    e = ev (96, 3, 100);
    e.flam = 6;
    expandEvent (e, 0, 0, tr, 0u, ctx, mpc::PadGroove {}, true, emit);
    check (hits.size() == 2 && std::abs (hits[0].tick - 90.0) < 1.0e-9 && hits[0].velocity < hits[1].velocity,
           "flam: quieter grace 6 ticks early");

    hits.clear();
    e = ev (0, 0, 80);
    e.accent = true;
    tr.accentAmt = 25;
    expandEvent (e, 0, 0, tr, 0u, ctx, mpc::PadGroove {}, true, emit);
    check (hits.size() == 1 && closeTo (hits[0].velocity, 80.0f / 127.0f * 1.25f, 1.0e-4f), "accent +25 %");

    // Humanize stays inside its range and changes from pass to pass.
    tr.humanTime = 6;
    std::set<long long> seen;
    bool inside = true;
    for (uint32_t pass = 0; pass < 50; ++pass)
    {
        hits.clear();
        expandEvent (ev (48, 0), 0, 0, tr, pass, ctx, mpc::PadGroove {}, true, emit);
        inside = inside && std::abs (hits[0].tick - 48.0) <= 6.0 + 1.0e-9;
        seen.insert (std::llround (hits[0].tick * 10.0));
    }
    check (inside && seen.size() > 10, "humanize time within ±6 ticks and varies");
}

void testBarEdits()
{
    using namespace mpc::seq;
    Sequence s;
    s.bars = 2;
    s.tracks[0].events = { ev (0, 0), ev (384 + 96, 1) };

    auto c = s;
    copyBars (c, 0, 1, 1, false);
    check (c.bars == 2 && c.tracks[0].events.size() == 2 && c.tracks[0].events[1].tick == 384,
           "copy bar 1 over bar 2");

    auto i = s;
    copyBars (i, 0, 1, 1, true, 2);
    check (i.bars == 4 && i.tracks[0].events.size() == 4 && i.tracks[0].events.back().tick == 3 * 384 + 96,
           "insert 2 copies of bar 1 before bar 2");

    auto d = s;
    deleteBars (d, 0, 1);
    check (d.bars == 1 && d.tracks[0].events.size() == 1 && d.tracks[0].events[0].tick == 96, "delete bar 1");

    auto dbl = s;
    doubleSequence (dbl);
    check (dbl.bars == 4 && dbl.tracks[0].events.size() == 4, "double");

    auto h = s;
    halveSequence (h);
    check (h.bars == 1 && h.tracks[0].events.size() == 1, "halve");

    Sequence t;
    t.num = 3;
    t.den = 4;
    check (t.barTicks() == 288 && t.lengthTicks() == 576, "3/4 bar = 288 ticks");
    t.num = 7;
    t.den = 8;
    check (t.barTicks() == 336, "7/8 bar = 336 ticks");
}

void testFineVelocity()
{
    using namespace mpc::seq;
    Event e; e.vel = 64; e.velFine = 64.4f;
    const auto back = eventFromVar (eventToVar (e));
    check (std::abs (back.velocity127() - 64.4f) < 1.0e-5f, "a recorded velocity keeps its fraction in the session");
    auto edited = back; edited.vel = 90;
    check (edited.velocity127() == 90.0f, "a velocity set by hand plays exactly as set");
    Event plain; plain.vel = 64;
    check (eventToVar (plain).size() == 11 && plain.velocity127() == 64.0f, "MIDI 1.0 notes are stored as before");
    auto old = eventToVar (plain);
    check (eventFromVar (old).velocity127() == 64.0f, "older sessions load unchanged");
}

void testModelJsonAndMidi()
{
    using namespace mpc::seq;
    auto m = std::make_unique<Model>();
    auto& s = m->seqs[5];
    s.name = "BOOM BAP";
    s.bars = 2;
    s.tempo = 92.5;
    s.tracks[2].program = 3;
    s.tracks[2].tc.follow = false;
    s.tracks[2].tc.noteValue = Nv8;
    s.tracks[2].tc.swing = 62.0f;
    auto e = ev (24, 17, 90);
    e.prob = 70; e.roll = 3; e.flam = 2; e.accent = true; e.dur = 30; e.nudge = -4;
    e.varType = VarTune; e.varValue = 3.0f;
    s.tracks[2].events = { ev (0, 0, 127), e };
    m->song = { { 5, 4 }, { 0, 1 } };
    m->songLoop = false;
    m->programNames[1] = "DUSTY";

    const auto text = juce::JSON::toString (modelToVar (*m), true);
    auto back = std::make_unique<Model>();
    modelFromVar (juce::JSON::parse (text), *back);
    const auto& b = back->seqs[5];
    check (b.name == "BOOM BAP" && b.bars == 2 && std::abs (b.tempo - 92.5) < 1.0e-9, "seq props round trip");
    check (b.tracks[2].program == 3 && ! b.tracks[2].tc.follow && b.tracks[2].tc.noteValue == Nv8
           && closeTo (b.tracks[2].tc.swing, 62.0f, 1.0e-4f), "track props round trip");
    check (b.tracks[2].events.size() == 2, "events round trip");
    if (b.tracks[2].events.size() == 2)
    {
        const auto& x = b.tracks[2].events[1];
        check (x.tick == 24 && x.pad == 17 && x.vel == 90 && x.prob == 70 && x.roll == 3 && x.flam == 2
               && x.accent && x.dur == 30 && x.nudge == -4 && x.varType == VarTune && closeTo (x.varValue, 3.0f, 1.0e-4f),
               "every note field round trips");
    }
    check (back->song.size() == 2 && back->song[0].seq == 5 && back->song[0].reps == 4 && ! back->songLoop, "song round trip");
    check (back->programNames[1] == "DUSTY", "program names round trip");
    check (back->seqs[0].eventCount() == 0 && back->seqs[0].name == "SEQUENCE 01", "blank sequences stay default");

    // MIDI: grid export, then import into a blank sequence.
    Sequence plain;
    plain.bars = 1;
    plain.tempo = 88.0;
    plain.tracks[0].events = { ev (0, 0, 120), ev (96, 4, 100), ev (288, 63, 64) };
    plain.tracks[1].events = { ev (48, 8, 80) };
    PlayContext ctx;
    const auto file = sequenceToMidi (plain, -1, false, ctx, [] (int, int) { return mpc::PadGroove {}; });
    check (file.getNumTracks() == 3, "MIDI: tempo track + 2 note tracks");
    juce::MemoryOutputStream mos;
    file.writeTo (mos, 1);
    juce::MemoryInputStream mis (mos.getData(), mos.getDataSize(), false);
    juce::MidiFile readBack;
    check (readBack.readFrom (mis), "MIDI file reads back");
    Sequence in;
    juce::String err;
    const int notes = midiToSequence (readBack, in, 0, err);
    check (notes == 4, "MIDI import reads 4 notes (" + std::to_string (notes) + ")");
    check (in.tracks[0].events.size() == 3 && in.tracks[1].events.size() == 1, "MIDI tracks map to sequence tracks");
    if (in.tracks[0].events.size() == 3)
        check (in.tracks[0].events[1].tick == 96 && in.tracks[0].events[1].pad == 4 && in.tracks[0].events[1].vel == 100
               && in.tracks[0].events[2].pad == 63, "MIDI notes keep tick, pad (36 + pad) and velocity");
    check (std::abs (in.tempo - 88.0) < 0.01 && in.bars == 1, "MIDI tempo and length");

    // Swing written in: the off-beat 16th moves.
    Sequence sw;
    sw.bars = 1;
    sw.tracks[0].tc.follow = false;
    sw.tracks[0].tc.noteValue = Nv16;
    sw.tracks[0].tc.swing = 66.0f;
    sw.tracks[0].events = { ev (24, 0) };
    const auto swFile = sequenceToMidi (sw, -1, true, ctx, [] (int, int) { return mpc::PadGroove {}; });
    double at = -1.0;
    if (swFile.getNumTracks() > 1)
        for (int i = 0; i < swFile.getTrack (1)->getNumEvents(); ++i)
            if (swFile.getTrack (1)->getEventPointer (i)->message.isNoteOn())
                at = swFile.getTrack (1)->getEventPointer (i)->message.getTimeStamp();
    check (std::abs (at - (24.0 + 0.16 * 48.0)) < 0.01, "MIDI with swing: 66 % off-beat at 31.68 ticks");
}

void testBakeAndLevels()
{
    using namespace mpc::seq;
    Sequence s;
    s.bars = 1;
    s.tracks[0].tc.follow = false;
    s.tracks[0].tc.noteValue = Nv8;
    s.tracks[0].tc.swing = 75.0f;
    s.tracks[0].events = { ev (3, 0), ev (50, 1) };
    PlayContext ctx;
    bakeTiming (s, 0, ctx, [] (int, int) { return mpc::PadGroove {}; });
    check (s.tracks[0].events[0].tick == 0 && s.tracks[0].events[1].tick == 72, "APPLY bakes 1/8 75 % (0, 72)");
    check (s.tracks[0].tc.noteValue == NvOff && ! s.tracks[0].tc.follow, "APPLY turns the track's TC off");

    int vel = 0, vt = 0;
    float vv = 0.0f;
    levelFor (LevelsVelocity, 15, vel, vt, vv);
    check (vel == 127 && vt == VarNone, "16 LEVELS velocity: pad 16 = 127");
    levelFor (LevelsVelocity, 0, vel, vt, vv);
    check (vel == 8, "16 LEVELS velocity: pad 1 = 8");
    levelFor (LevelsTune, 8, vel, vt, vv);
    check (vt == VarTune && closeTo (vv, 0.0f, 1.0e-6f), "16 LEVELS tune: pad 9 = 0 st");
    levelFor (LevelsTune, 0, vel, vt, vv);
    check (closeTo (vv, -12.0f, 1.0e-6f), "16 LEVELS tune: pad 1 = -12 st");
    levelFor (LevelsFilter, 15, vel, vt, vv);
    check (vt == VarFilter && closeTo (vv, 18000.0f, 1.0f), "16 LEVELS filter: pad 16 = 18 kHz");
    levelFor (LevelsDecay, 15, vel, vt, vv);
    check (vt == VarDecay && closeTo (vv, 2.5f, 1.0e-4f), "16 LEVELS decay: pad 16 = 2.5x");
}

void testVoiceFilterAndOutput()
{
    auto renderHf = [] (float filterHz, int output, int& outIndex)
    {
        mpc::Voice v;
        mpc::VoiceTrigger t;
        t.velocity = 1.0f;
        t.decayMs = 300.0f;
        t.synthType = 2;   // hat: lots of top end
        t.filterHz = filterHz;
        t.output = output;
        v.trigger (t, kTestRate);
        outIndex = v.output;
        mpc::RenderContext ctx;
        ctx.sampleRate = kTestRate;
        ctx.clockHz = 44100.0;
        ctx.zohRead = false;
        v.prepareBlock (ctx);
        double hf = 0.0;
        float prev = 0.0f;
        bool finite = true;
        for (int i = 0; i < 4000 && v.active; ++i)
        {
            float l = 0.0f, r = 0.0f;
            v.render (ctx, l, r);
            finite = finite && std::isfinite (l);
            hf += (double) (l - prev) * (l - prev);
            prev = l;
        }
        return finite ? hf : -1.0;
    };

    int o1 = -1, o2 = -1;
    const double open = renderHf (0.0f, 0, o1);
    const double shut = renderHf (400.0f, 3, o2);
    check (open > 0.0 && shut >= 0.0, "voice renders with and without the 16 LEVELS filter");
    check (shut < open * 0.2, "16 LEVELS filter 400 Hz removes the top end");
    check (o1 == 0 && o2 == 3, "voice keeps its separate output");
}


/* ---- v1.6.0: Ableton Live documents ------------------------------------------ */

mpc::LiveDocument parseLiveFile (const juce::File& f)
{
    juce::MemoryBlock data;
    if (! f.loadFileAsData (data))
        return {};
    return mpc::parseLiveDocument (mpc::decompressAbletonData (data.getData(), data.getSize()));
}

// v1.5.0: Simpler / Sampler / Drum Sampler amp envelopes reach the pads.
static void testLiveEnvelopes()
{
    const juce::String adg =
        "<Ableton><GroupDevicePreset><BranchPresets>"
        // A classic-mode Simpler with a decaying envelope (ms in the file).
        "<DrumBranchPreset><Name Value=\"SNARE\"/><DevicePresets><AbletonDevicePreset><Device><OriginalSimpler>"
          "<Globals><PlaybackMode Value=\"0\"/></Globals>"
          "<Player><MultiSampleMap><SampleParts><MultiSamplePart><Name Value=\"Snare.wav\"/><RootKey Value=\"60\"/>"
          "<SampleRef><FileRef><RelativePath Value=\"Samples/Snare.wav\"/><Path Value=\"\"/></FileRef><DefaultDuration Value=\"1000\"/></SampleRef>"
          "</MultiSamplePart></SampleParts></MultiSampleMap></Player>"
          "<VolumeAndPan><Envelope><AttackTime><Manual Value=\"12\"/></AttackTime><DecayTime><Manual Value=\"587\"/></DecayTime>"
          "<SustainLevel><Manual Value=\"0\"/></SustainLevel><ReleaseTime><Manual Value=\"173\"/></ReleaseTime></Envelope></VolumeAndPan>"
        "</OriginalSimpler></Device></AbletonDevicePreset></DevicePresets>"
        "<ZoneSettings><ReceivingNote Value=\"92\"/></ZoneSettings></DrumBranchPreset>"
        // A one-shot Simpler: no envelope, whatever the file holds.
        "<DrumBranchPreset><Name Value=\"SHOT\"/><DevicePresets><AbletonDevicePreset><Device><OriginalSimpler>"
          "<Globals><PlaybackMode Value=\"1\"/></Globals>"
          "<Player><MultiSampleMap><SampleParts><MultiSamplePart><Name Value=\"Shot.wav\"/>"
          "<SampleRef><FileRef><RelativePath Value=\"Samples/Shot.wav\"/><Path Value=\"\"/></FileRef><DefaultDuration Value=\"1000\"/></SampleRef>"
          "</MultiSamplePart></SampleParts></MultiSampleMap></Player>"
          "<VolumeAndPan><Envelope><DecayTime><Manual Value=\"50\"/></DecayTime><SustainLevel><Manual Value=\"0\"/></SustainLevel></Envelope></VolumeAndPan>"
        "</OriginalSimpler></Device></AbletonDevicePreset></DevicePresets>"
        "<ZoneSettings><ReceivingNote Value=\"91\"/></ZoneSettings></DrumBranchPreset>"
        // Drum Sampler, mode 0: attack / hold / decay in seconds.
        "<DrumBranchPreset><Name Value=\"HAT\"/><DevicePresets><AbletonDevicePreset><Device><DrumCell>"
          "<UserSample><Value><SampleRef><FileRef><RelativePath Value=\"Samples/Hat.wav\"/><Path Value=\"\"/></FileRef></SampleRef></Value></UserSample>"
          "<Voice_Envelope_Attack><Manual Value=\"0.001\"/></Voice_Envelope_Attack><Voice_Envelope_Hold><Manual Value=\"0.6\"/></Voice_Envelope_Hold>"
          "<Voice_Envelope_Decay><Manual Value=\"0.05\"/></Voice_Envelope_Decay><Voice_Envelope_Mode><Manual Value=\"0\"/></Voice_Envelope_Mode>"
        "</DrumCell></Device></AbletonDevicePreset></DevicePresets>"
        "<ZoneSettings><ReceivingNote Value=\"90\"/></ZoneSettings></DrumBranchPreset>"
        // Drum Sampler, mode 1: not read.
        "<DrumBranchPreset><Name Value=\"GATE\"/><DevicePresets><AbletonDevicePreset><Device><DrumCell>"
          "<UserSample><Value><SampleRef><FileRef><RelativePath Value=\"Samples/Gate.wav\"/><Path Value=\"\"/></FileRef></SampleRef></Value></UserSample>"
          "<Voice_Envelope_Decay><Manual Value=\"0.05\"/></Voice_Envelope_Decay><Voice_Envelope_Mode><Manual Value=\"1\"/></Voice_Envelope_Mode>"
        "</DrumCell></Device></AbletonDevicePreset></DevicePresets>"
        "<ZoneSettings><ReceivingNote Value=\"89\"/></ZoneSettings></DrumBranchPreset>"
        "</BranchPresets></GroupDevicePreset></Ableton>";

    auto doc = mpc::parseLiveDocument (adg);
    if (doc.kits.size() != 1 || doc.kits[0].pads.size() != 4)
    {
        check (false, "Live envelopes: the synthetic rack gives 4 pads");
        return;
    }
    auto byName = [&] (const char* n) -> const mpc::LiveSample*
    {
        for (const auto& p : doc.kits[0].pads)
            if (p.name == n) return &p;
        return nullptr;
    };
    const auto* sn = byName ("SNARE");
    const auto* sh = byName ("SHOT");
    const auto* ht = byName ("HAT");
    const auto* gt = byName ("GATE");
    check (sn != nullptr && sh != nullptr && ht != nullptr && gt != nullptr, "Live envelopes: every pad found by name");
    if (sn == nullptr || sh == nullptr || ht == nullptr || gt == nullptr)
        return;

    check (closeTo (sn->envAttack, 0.012f, 1.0e-6f) && closeTo (sn->envDecay, 0.587f, 1.0e-6f) && sn->envSustain == 0.0f
               && closeTo (sn->envRelease, 0.173f, 1.0e-6f), "Simpler classic: attack, decay, sustain, release read in seconds");
    check (sh->envAttack < 0.0f, "Simpler one-shot: no envelope");
    check (closeTo (ht->envAttack, 0.001f, 1.0e-6f) && closeTo (ht->envHold, 0.6f, 1.0e-6f) && closeTo (ht->envDecay, 0.05f, 1.0e-6f)
               && ht->envSustain == 0.0f, "Drum Sampler mode 0: attack, hold, decay, falls to silence");
    check (gt->envAttack < 0.0f, "Drum Sampler mode 1: not read");

    mpc::PadSnapshot ps;
    ps.envSustain = 1.0f;
    mpc::applyPadEnvelope (mpc::padEnvelopeFromSeconds (sn->envAttack, sn->envHold, sn->envDecay, sn->envSustain, sn->envRelease), ps);
    check (closeTo (ps.envAttackMs, 12.0f, 1.0e-3f) && closeTo (ps.decayMs, 587.0f, 1.0e-2f) && ps.envSustain == 0.0f
               && closeTo (ps.envReleaseMs, 173.0f, 1.0e-2f) && ps.ownDecay, "Simpler envelope on a pad: 12 / 587 / 0 / 173 ms, own decay");
    mpc::PadSnapshot hs;
    hs.envSustain = 1.0f;
    mpc::applyPadEnvelope (mpc::padEnvelopeFromSeconds (ht->envAttack, ht->envHold, ht->envDecay, ht->envSustain, ht->envRelease), hs);
    check (closeTo (hs.envAttackMs, 1.0f, 1.0e-3f) && closeTo (hs.decayMs, 650.0f, 1.0e-2f) && hs.envSustain == 0.0f && hs.ownDecay,
           "Drum Sampler envelope on a pad: hold + decay = 650 ms");
}

void testLiveSynthetic()
{
    // Drum Rack preset: two pads, a choke group, Simpler start / end / tune / level.
    const juce::String adg =
        "<Ableton><GroupDevicePreset><BranchPresets>"
        "<DrumBranchPreset><Name Value=\"BOOM\"/><DevicePresets><AbletonDevicePreset><Device><OriginalSimpler>"
          "<Player><MultiSampleMap><SampleParts><MultiSamplePart><Name Value=\"Kick.wav\"/><RootKey Value=\"60\"/>"
          "<Detune Value=\"50\"/><Panorama Value=\"0\"/><Volume Value=\"1\"/><SampleStart Value=\"100\"/><SampleEnd Value=\"899\"/>"
          "<SampleRef><FileRef><RelativePath Value=\"Samples/Kick.wav\"/><Path Value=\"\"/></FileRef><DefaultDuration Value=\"1000\"/><DefaultSampleRate Value=\"44100\"/></SampleRef>"
          "</MultiSamplePart></SampleParts></MultiSampleMap><Reverse><Manual Value=\"true\"/></Reverse></Player>"
          "<Pitch><TransposeKey><Manual Value=\"-2\"/></TransposeKey><TransposeFine><Manual Value=\"0\"/></TransposeFine></Pitch>"
          "<VolumeAndPan><Volume><Manual Value=\"-6\"/></Volume><Panorama><Manual Value=\"0.5\"/></Panorama></VolumeAndPan>"
        "</OriginalSimpler></Device></AbletonDevicePreset></DevicePresets>"
        "<ZoneSettings><ReceivingNote Value=\"92\"/><SendingNote Value=\"62\"/><ChokeGroup Value=\"0\"/></ZoneSettings></DrumBranchPreset>"
        "<DrumBranchPreset><Name Value=\"\"/><DevicePresets><AbletonDevicePreset><Device><DrumCell>"
          "<UserSample><Value><SampleRef><FileRef><RelativePath Value=\"Samples/Hat.wav\"/><Path Value=\"\"/></FileRef></SampleRef></Value></UserSample>"
          "<Voice_Gain Value=\"1\"/><Voice_Transpose><Manual Value=\"3\"/></Voice_Transpose><Voice_PlaybackStart><Manual Value=\"0.25\"/></Voice_PlaybackStart>"
          "<Voice_PlaybackLength><Manual Value=\"0.5\"/></Voice_PlaybackLength><Volume><Manual Value=\"-12\"/></Volume><Pan><Manual Value=\"0\"/></Pan>"
        "</DrumCell></Device></AbletonDevicePreset></DevicePresets>"
        "<ZoneSettings><ReceivingNote Value=\"86\"/><SendingNote Value=\"60\"/><ChokeGroup Value=\"1\"/></ZoneSettings></DrumBranchPreset>"
        "</BranchPresets></GroupDevicePreset></Ableton>";

    auto doc = mpc::parseLiveDocument (adg);
    check (doc.kind == mpc::LiveDocument::Preset && doc.kits.size() == 1, "Drum Rack preset gives one kit");
    if (doc.kits.size() == 1 && doc.kits[0].pads.size() == 2)
    {
        auto kit = doc.kits[0];
        check (kit.drumRack, "kit is a Drum Rack");
        const auto& k = kit.pads[0];
        check (k.note == 36 && k.name == "BOOM", "receiving note 92 = note 36, chain name kept");
        check (std::abs (k.start - 0.1) < 1.0e-9 && std::abs (k.end - 0.9) < 1.0e-9, "Simpler start / end");
        check (closeTo (k.semis, -2.0f + 0.5f + 2.0f, 1.0e-4f), "transpose + detune + chain note offset");
        check (k.reverse && closeTo (k.pan, 0.5f, 1.0e-4f) && closeTo (k.gainDb, -6.0f, 1.0e-3f), "reverse, pan, level");
        const auto& h = kit.pads[1];
        check (h.note == 42 && h.choke == 1, "Drum Sampler pad: note 42, choke group 1");
        check (std::abs (h.start - 0.25) < 1.0e-9 && std::abs (h.end - 0.75) < 1.0e-9 && closeTo (h.semis, 3.0f, 1.0e-4f),
               "Drum Sampler start / length / transpose");
        check (h.name == "Hat", "unnamed pad takes the file name");
        mpc::normaliseKitLevels (kit);
        check (closeTo (kit.pads[0].gainDb, 0.0f, 1.0e-3f) && closeTo (kit.pads[1].gainDb, -6.0f, 1.0e-3f),
               "kit levels: loudest pad at 0 dB, the rest keep their distance");
    }
    else
        check (false, "Drum Rack preset gives two pads");

    // Simpler in slice mode: 4 transient slices -> 4 pads.
    const juce::String sliced =
        "<Ableton><OriginalSimpler><Player><MultiSampleMap><SampleParts><MultiSamplePart><Name Value=\"Break\"/>"
        "<SampleStart Value=\"0\"/><SampleEnd Value=\"43999\"/><SlicingStyle Value=\"0\"/><SlicePoints>"
        "<SlicePoint TimeInSeconds=\"0\" Rank=\"0\" NormalizedEnergy=\"1\"/><SlicePoint TimeInSeconds=\"0.25\" Rank=\"0\" NormalizedEnergy=\"1\"/>"
        "<SlicePoint TimeInSeconds=\"0.5\" Rank=\"0\" NormalizedEnergy=\"1\"/><SlicePoint TimeInSeconds=\"0.75\" Rank=\"0\" NormalizedEnergy=\"1\"/>"
        "</SlicePoints><SampleRef><FileRef><Path Value=\"C:/x/Break.wav\"/></FileRef><DefaultDuration Value=\"44000\"/><DefaultSampleRate Value=\"44000\"/></SampleRef>"
        "</MultiSamplePart></SampleParts></MultiSampleMap></Player><Globals><PlaybackMode Value=\"2\"/></Globals></OriginalSimpler></Ableton>";
    doc = mpc::parseLiveDocument (sliced);
    check (doc.kits.size() == 1 && doc.kits[0].pads.size() == 4, "sliced Simpler gives 4 pads");
    if (doc.kits.size() == 1 && doc.kits[0].pads.size() == 4)
        check (std::abs (doc.kits[0].pads[1].start - 0.25) < 1.0e-9 && std::abs (doc.kits[0].pads[1].end - 0.5) < 1.0e-9
               && doc.kits[0].pads[3].slice, "slices cut at their points");

    // A clip: notes inside the loop only, probability, disabled notes skipped.
    const juce::String alc =
        "<Ableton><LiveSet><Tracks><MidiTrack><Name><EffectiveName Value=\"Beat\"/></Name><DeviceChain><DeviceChain><Devices/></DeviceChain>"
        "<MainSequencer><ClipSlotsList><ClipSlot><ClipSlot><Value><MidiClip Time=\"0\"><Name Value=\"Groove A\"/>"
        "<Loop><LoopStart Value=\"4\"/><LoopEnd Value=\"12\"/><StartRelative Value=\"0\"/><LoopOn Value=\"true\"/><OutMarker Value=\"12\"/></Loop>"
        "<TimeSignature><TimeSignatures><RemoteableTimeSignature><Numerator Value=\"4\"/><Denominator Value=\"4\"/></RemoteableTimeSignature></TimeSignatures></TimeSignature>"
        "<Notes><KeyTracks><KeyTrack><MidiKey Value=\"36\"/><Notes>"
        "<MidiNoteEvent Time=\"2\" Duration=\"0.25\" Velocity=\"100\"/>"
        "<MidiNoteEvent Time=\"4\" Duration=\"0.25\" Velocity=\"120\"/>"
        "<MidiNoteEvent Time=\"5.5\" Duration=\"0.25\" Velocity=\"90\" Probability=\"0.5\"/>"
        "<MidiNoteEvent Time=\"6\" Duration=\"0.25\" Velocity=\"90\" IsEnabled=\"false\"/>"
        "</Notes></KeyTrack><KeyTrack><MidiKey Value=\"42\"/><Notes><MidiNoteEvent Time=\"4.5\" Duration=\"0.1\" Velocity=\"60\"/></Notes></KeyTrack>"
        "</KeyTracks></Notes></MidiClip></Value></ClipSlot></ClipSlot></ClipSlotsList></MainSequencer></DeviceChain></MidiTrack></Tracks>"
        "<MainTrack><DeviceChain><Mixer><Tempo><Manual Value=\"93\"/></Tempo></Mixer></DeviceChain></MainTrack></LiveSet></Ableton>";
    doc = mpc::parseLiveDocument (alc);
    check (doc.kind == mpc::LiveDocument::Set && doc.clips.size() == 1, "clip file gives one MIDI clip");
    check (std::abs (doc.tempo - 93.0) < 1.0e-9, "tempo read from the main track");
    if (doc.clips.size() == 1)
    {
        const auto& c = doc.clips[0];
        check (c.name == "Groove A" && std::abs (c.lengthBeats - 8.0) < 1.0e-9, "clip name and loop length");
        check (c.notes.size() == 3, "notes outside the loop and disabled notes are skipped (" + std::to_string (c.notes.size()) + ")");
        if (c.notes.size() == 3)
            check (std::abs (c.notes[0].beat) < 1.0e-9 && c.notes[0].velocity == 120 && c.notes[1].key == 42
                   && std::abs (c.notes[1].beat - 0.5) < 1.0e-9 && closeTo (c.notes[2].probability, 0.5f, 1.0e-6f),
                   "note times from the loop start, keys, probability");
    }

    // A groove: MPC 3000 16ths at 54 % (Live's own timing 0.2709).
    juce::String agr = "<Ableton><Groove><Name Value=\"MPC 54\"/><Clip><Value><MidiClip><Notes><KeyTracks><KeyTrack><MidiKey Value=\"60\"/><Notes>";
    for (int i = 0; i < 8; ++i)
        agr << "<MidiNoteEvent Time=\"" << (i * 0.5) << "\" Duration=\"0.1\" Velocity=\"100\"/>"
            << "<MidiNoteEvent Time=\"" << (i * 0.5 + 0.2709) << "\" Duration=\"0.1\" Velocity=\"100\"/>";
    agr << "</Notes></KeyTrack></KeyTracks></Notes></MidiClip></Value></Clip><TimingAmount><Manual Value=\"100\"/></TimingAmount></Groove></Ableton>";
    doc = mpc::parseLiveDocument (agr);
    check (doc.kind == mpc::LiveDocument::Groove && doc.swingGrid == 1 && closeTo (doc.swing, 54.2f, 0.051f),
           "groove 0.2709 reads as 16ths 54.2 % (got " + std::to_string (doc.swing) + ")");
}

void testLiveRealFiles()
{
    const juce::File core ("C:/ProgramData/Ableton/Live 12 Suite/Resources/Core Library");
    if (! core.isDirectory())
    {
        std::cout << "  (Live 12 Core Library not installed: real-file checks skipped)\n";
        return;
    }

    auto kit808 = parseLiveFile (core.getChildFile ("Racks/Drum Racks/Drum Machines/808 Core Kit.adg"));
    check (kit808.kits.size() == 1 && kit808.kits[0].drumRack && kit808.kits[0].pads.size() == 16, "808 Core Kit: 16 Drum Rack pads");
    if (kit808.kits.size() == 1 && kit808.kits[0].pads.size() == 16)
    {
        const auto& pads = kit808.kits[0].pads;
        check (pads[0].note == 36 && pads[0].ref.name.containsIgnoreCase ("Kick"), "808: kick on note 36 (A01)");
        int hats = 0;
        for (const auto& p : pads)
            if (p.choke == 1) ++hats;
        check (hats == 2, "808: closed and open hat share choke group 1");
        check (pads[15].note == 51, "808: last pad on note 51 (A16)");
    }

    auto cheetah = parseLiveFile (core.getChildFile ("Racks/Drum Racks/Electronic/Cheetah Kit.adg"));
    check (cheetah.kits.size() == 1 && cheetah.kits[0].pads.size() == 16, "Cheetah Kit (Drum Sampler pads): 16 pads");

    auto kit909 = parseLiveFile (core.getChildFile ("Racks/Drum Racks/Drum Machines/909 Core Kit.adg"));
    check (kit909.kits.size() == 1 && kit909.kits[0].pads.size() == 16, "909 Core Kit (layered pads): one sample per pad");

    // v1.5.0: every Core Library Drum Rack's pad envelopes map into the pad's ranges.
    {
        juce::Array<juce::File> racks;
        core.getChildFile ("Racks/Drum Racks").findChildFiles (racks, juce::File::findFiles, true, "*.adg");
        int pads = 0, withEnv = 0, own = 0, bad = 0;
        for (const auto& f : racks)
            for (const auto& k : parseLiveFile (f).kits)
                for (const auto& p : k.pads)
                {
                    ++pads;
                    const auto e = mpc::padEnvelopeFromSeconds (p.envAttack, p.envHold, p.envDecay, p.envSustain, p.envRelease);
                    if (! e.has)
                        continue;
                    ++withEnv;
                    own += e.ownDecay ? 1 : 0;
                    const bool ok = std::isfinite (e.attackMs) && std::isfinite (e.decayMs) && std::isfinite (e.releaseMs)
                                 && e.attackMs >= 0.8f && e.attackMs <= 2000.0f && e.decayMs >= 20.0f && e.decayMs <= 4000.0f
                                 && e.sustain >= 0.0f && e.sustain <= 1.0f && e.releaseMs >= 5.0f && e.releaseMs <= 4000.0f;
                    bad += ok ? 0 : 1;
                }
        std::cout << "  Live Drum Racks: " << pads << " pads, " << withEnv << " with an envelope, " << own << " own their decay\n";
        check (withEnv > 0 && own > 0 && bad == 0, "Live Drum Racks: envelopes read and inside the pad's ranges ("
                   + std::to_string (bad) + " out of range)");
    }

    auto clip = parseLiveFile (core.getChildFile ("MIDI Clips/Drums/Acoustic/Backbeat Swing 110 bpm.alc"));
    check (clip.clips.size() == 1, "Backbeat Swing clip read");
    if (clip.clips.size() == 1)
        check (clip.clips[0].notes.size() == 46 && std::abs (clip.clips[0].lengthBeats - 16.0) < 1.0e-9
               && std::abs (clip.tempo - 110.0) < 1.0e-6,
               "Backbeat Swing: 46 notes, 4 bars, 110 BPM (" + std::to_string (clip.clips[0].notes.size()) + ")");

    juce::Array<juce::File> grooves;
    core.getChildFile ("Grooves").findChildFiles (grooves, juce::File::findFiles, true, "*.agr");
    int mpcChecked = 0;
    for (const auto& g : grooves)
    {
        const auto n = g.getFileNameWithoutExtension();
        if (! n.containsIgnoreCase ("MPC") || ! n.contains ("16"))
            continue;
        const auto pct = n.fromLastOccurrenceOf (" ", false, false).upToFirstOccurrenceOf ("%", false, false).getFloatValue();
        if (pct < 50.0f)
            continue;
        juce::MemoryBlock head;
        g.loadFileAsData (head);
        if (head.getSize() >= 2 && (juce::uint8) head[0] == 0xAB && (juce::uint8) head[1] == 0x1E)
            continue;   // Live 12 binary format: not readable (reported to the user)
        auto d = parseLiveFile (g);
        // The timing sits on the MPC's 96 PPQ grid, so 57 % reads 56.25 % (27/48).
        const float expected = std::round (pct * 0.48f) / 0.48f;
        check (d.kind == mpc::LiveDocument::Groove && d.swingGrid == 1 && std::abs (d.swing - expected) < 0.6f,
               "groove " + n.toStdString() + " reads " + std::to_string (d.swing));
        ++mpcChecked;
    }
    check (mpcChecked > 0, "found Live's MPC grooves");

    auto set = parseLiveFile (core.getChildFile ("Lessons/Demo Songs/Chuck Sutton - Patience (Live 12 Suite Demo).als"));
    check (set.kind == mpc::LiveDocument::Set && ! set.kits.empty() && set.kits[0].drumRack, "demo set: the Drums track's rack is kit 1");
    // Two tracks hold Drum Racks (17 clips between them).
    check (set.clips.size() >= 8 && std::abs (set.tempo - 167.0) < 1.0e-6,
           "demo set: drum clips, 167 BPM (" + std::to_string (set.clips.size()) + ")");
    bool ordered = true;
    for (size_t i = 1; i < set.clips.size(); ++i)
        ordered = ordered && set.clips[i - 1].position <= set.clips[i].position;
    check (ordered, "demo set: clips in arrangement order");
}

// v1.6.0: the SECTOR-9 disk readers merged into the library. The synthetic
// fixtures (made by the SECTOR-9 repo) list every sample each image holds.
// v1.4.0: a disk zone's envelope in the pad's units.
static void testDiskEnvelopeOnPads()
{
    disk::Zone none;                                   // Akai, Roland, Ensoniq: no zone envelope
    mpc::PadSnapshot ps;
    ps.envSustain = 1.0f;
    mpc::applyPadEnvelope (mpc::padEnvelopeOf (none), ps);
    check (! mpc::padEnvelopeOf (none).has && ps.envSustain == 1.0f && ! ps.ownDecay && std::abs (ps.decayMs - 380.0f) < 1.0e-4f,
           "disk envelope: a zone without one leaves the pad as it is");

    disk::Zone pad;                                    // E-mu P:1/1/4's first zone
    pad.envAttack = 0.65f; pad.envHold = 0.09f; pad.envDecay = 3.62f; pad.envSustain = 64.0f / 127.0f; pad.envRelease = 163.69f;
    const auto e = mpc::padEnvelopeOf (pad);
    mpc::applyPadEnvelope (e, ps);
    check (e.has && std::abs (ps.envAttackMs - 650.0f) < 1.0e-3f && std::abs (ps.decayMs - 3710.0f) < 1.0e-2f
               && std::abs (ps.envSustain - 64.0f / 127.0f) < 1.0e-6f && std::abs (ps.envReleaseMs - 4000.0f) < 1.0e-3f && ps.ownDecay,
           "disk envelope: attack, hold + decay, sustain, release (clamped to 4 s), own decay");

    disk::Zone flat;                                   // E-mu zone at full sustain, zero times
    flat.envAttack = 0.0f; flat.envSustain = 1.0f;
    mpc::PadSnapshot qs;
    qs.envSustain = 1.0f;
    mpc::applyPadEnvelope (mpc::padEnvelopeOf (flat), qs);
    check (std::abs (qs.envAttackMs - 0.8f) < 1.0e-6f && std::abs (qs.envReleaseMs - 5.0f) < 1.0e-6f && qs.envSustain == 1.0f
               && ! qs.ownDecay && std::abs (qs.decayMs - 380.0f) < 1.0e-4f,
           "disk envelope: full sustain keeps the pad floors and follows DECAY");

    disk::Zone longAttack;                             // past the pad's ranges
    longAttack.envAttack = 30.0f; longAttack.envDecay = 100.0f; longAttack.envSustain = 0.0f;
    const auto l = mpc::padEnvelopeOf (longAttack);
    check (std::abs (l.attackMs - 2000.0f) < 1.0e-3f && l.sustain == 1.0f && ! l.ownDecay,
           "disk envelope: attack clamped to 2 s; a decay past 4 s keeps full sustain (whole slice)");

    const auto edge = mpc::padEnvelopeFromSeconds (0.0f, 0.5f, 3.4f, 0.0f, 0.2f);   // 3.9 s: still fits
    check (edge.ownDecay && std::abs (edge.decayMs - 3900.0f) < 1.0e-2f && edge.sustain == 0.0f && std::abs (edge.releaseMs - 200.0f) < 1.0e-3f,
           "envelope: a 3.9 s hold + decay stays the pad's own decay");
}

static void testDiskImages()
{
    // Set SECTOR9_FIXTURES to the SECTOR-9 repo's out/fixtures folder (tools/make_fixtures.py).
    const auto env = juce::SystemStats::getEnvironmentVariable ("SECTOR9_FIXTURES", {});
    const juce::File dir = env.isNotEmpty() ? juce::File (env) : juce::File();
    const auto manifestFile = dir.getChildFile ("manifest.json");
    if (! manifestFile.existsAsFile())
    {
        std::cout << "  (SECTOR-9 fixtures not found: disk checks skipped)\n";
        return;
    }
    const auto manifest = juce::JSON::parse (manifestFile);
    auto* files = manifest.getDynamicObject();
    check (files != nullptr, "disk fixtures: manifest parses");
    if (files == nullptr)
        return;

    int images = 0, samplesOk = 0, samplesAll = 0;
    juce::StringArray makers;
    for (const auto& prop : files->getProperties())
    {
        // Keys with '#' are per-image extras; real-disk entries name files kept elsewhere.
        if (prop.name.toString().containsChar ('#'))
            continue;
        const auto f = dir.getChildFile (prop.name.toString());
        if (! f.existsAsFile())
            continue;
        juce::String err;
        auto image = disk::open (f, err);
        check (image != nullptr, "disk " + f.getFileName().toStdString() + " opens " + err.toStdString());
        if (image == nullptr)
            continue;
        ++images;
        const auto fn = f.getFileName();
        const juce::String maker = fn.startsWith ("akai") || fn.startsWith ("s900") ? "AKAI"
                                 : fn.startsWith ("emu") ? "E-MU" : fn.startsWith ("krz") ? "KURZWEIL"
                                 : fn.startsWith ("roland") ? "ROLAND" : "ENSONIQ";
        check (disk::familyOf (*image) == maker, "disk " + fn.toStdString() + " is labelled " + maker.toStdString()
                                                  + " (" + disk::familyOf (*image).toStdString() + ")");
        makers.addIfNotAlreadyThere (disk::familyOf (*image));
        if (const auto* list = prop.value.getArray())
            for (const auto& e : *list)
            {
                ++samplesAll;
                const auto id = e.getProperty ("id", "").toString();
                const auto* info = image->find (id);
                if (info == nullptr)
                {
                    check (false, "disk " + f.getFileName().toStdString() + ": sample " + id.toStdString() + " listed");
                    continue;
                }
                juce::AudioBuffer<float> buf;
                juce::String loadErr;
                const bool ok = image->load (*info, buf, loadErr)
                             && buf.getNumSamples() == (int) e.getProperty ("frames", 0)
                             && std::abs (info->rate - (double) e.getProperty ("rate", 0)) < 1.0
                             && info->root == (int) e.getProperty ("root", 60);
                check (ok, "disk " + f.getFileName().toStdString() + ": " + id.toStdString() + " loads with its rate, root and length");
                samplesOk += ok ? 1 : 0;
            }
    }
    check (makers.size() == 5, "disk fixtures: all five makers labelled (" + makers.joinIntoString (", ").toStdString() + ")");
    struct LiveKit : disk::Image
    {
        LiveKit() { format = "Ableton Live"; }     // as LiveImage.cpp names it
        bool pcm (const disk::SampleInfo&, std::vector<juce::int16>&, juce::String&) const override { return false; }
    };
    check (disk::familyOf (LiveKit()) == "ABLETON", "an Ableton kit is labelled ABLETON");
    check (images >= 15, "disk fixtures: every image format opens (" + std::to_string (images) + ")");
    std::cout << "  disk images: " << images << " opened, " << samplesOk << "/" << samplesAll << " samples\n";

    // A Kurzweil volume inside a DOS partition (hard-disk images put on CD), plain and as a raw CD .bin,
    // reads the same as the volume alone.
    {
        juce::String e1, e2;
        juce::MemoryBlock vol;
        dir.getChildFile ("krz_disc.iso").loadFileAsData (vol);
        const size_t lead = 17 * 512, n = (lead + vol.getSize() + 2047) / 2048;
        juce::MemoryBlock hd (n * 2048, true), cd (n * 2352, true);
        auto* h = (juce::uint8*) hd.getData();
        h[0] = 0xEB; h[1] = 0x2E; std::memcpy (h + 2, "IINSIGNIA Format 2.0", 20);
        h[446 + 4] = 0x06; h[446 + 8] = 17; h[510] = 0x55; h[511] = 0xAA;
        std::memcpy (h + lead, vol.getData(), vol.getSize());
        for (size_t s = 0; s < n; ++s)
        {
            auto* c = (juce::uint8*) cd.getData() + s * 2352;
            std::memset (c + 1, 0xFF, 10); c[15] = 1;
            std::memcpy (c + 16, h + s * 2048, 2048);
        }
        auto plain = disk::open (dir.getChildFile ("krz_disc.iso"), e1);
        for (const auto* m : { &hd, &cd })
        {
            const std::string what = m == &hd ? "partitioned Kurzweil image" : "partitioned Kurzweil CD .bin";
            const juce::TemporaryFile tmp (m == &hd ? ".img" : ".bin");
            tmp.getFile().replaceWithData (m->getData(), m->getSize());
            auto part = disk::open (tmp.getFile(), e2);
            check (part != nullptr, what + " opens " + e2.toStdString());
            if (part == nullptr || plain == nullptr) continue;
            bool same = part->samples.size() == plain->samples.size() && part->programs.size() == plain->programs.size() && ! part->samples.empty();
            for (size_t i = 0; same && i < part->samples.size(); ++i)
            {
                juce::AudioBuffer<float> a, b;
                same = part->load (part->samples[i], a, e2) && plain->load (plain->samples[i], b, e1)
                    && a.getNumSamples() == b.getNumSamples() && a.getNumChannels() == b.getNumChannels();
                for (int c = 0; same && c < a.getNumChannels(); ++c)
                    same = std::memcmp (a.getReadPointer (c), b.getReadPointer (c), sizeof (float) * (size_t) a.getNumSamples()) == 0;
            }
            check (same && disk::familyOf (*part) == "KURZWEIL", what + ": same samples and programs as the volume alone");
        }
        // Banks as files on an ordinary ISO 9660 CD, in a folder, plain and as a raw .bin: as the bare bank.
        {
            juce::MemoryBlock bank;
            dir.getChildFile ("krz_demo.krz").loadFileAsData (bank);
            const size_t sectors = 21 + (bank.getSize() + 2047) / 2048;
            juce::MemoryBlock iso (sectors * 2048, true), bin (sectors * 2352, true);
            auto* d = (juce::uint8*) iso.getData();
            auto record = [&] (size_t at, unsigned sector, size_t size, int flags, const juce::String& name)
            {
                const auto len = (33 + (size_t) name.length() + 1) & ~(size_t) 1;
                d[at] = (juce::uint8) len;
                for (int k = 0; k < 4; ++k) { d[at + 2 + (size_t) k] = (juce::uint8) (sector >> (8 * k)); d[at + 10 + (size_t) k] = (juce::uint8) (size >> (8 * k)); }
                d[at + 25] = (juce::uint8) flags;
                d[at + 32] = (juce::uint8) name.length();
                for (int k = 0; k < name.length(); ++k) d[at + 33 + (size_t) k] = (juce::uint8) name[k];
                return at + len;
            };
            auto* v = d + 16 * 2048;
            v[0] = 1; std::memcpy (v + 1, "CD001", 5); v[129] = 8;
            v[156 + 2] = 18; v[156 + 11] = 8;
            auto at = record (record (18 * 2048, 18, 2048, 2, "A"), 18, 2048, 2, "B");
            d[18 * 2048 + 33] = 0; d[at - 1] = 1;                               // "." and ".."
            at = record (at, 20, 100, 0, "FAKE.KRZ;1");
            record (at, 19, 2048, 2, "BANKS");
            record (19 * 2048, 21, bank.getSize(), 0, "DEMO.KRZ;1");
            std::memcpy (d + 21 * 2048, bank.getData(), bank.getSize());
            for (size_t s = 0; s < sectors; ++s)
            {
                auto* c = (juce::uint8*) bin.getData() + s * 2352;
                std::memset (c + 1, 0xFF, 10); c[15] = 1;
                std::memcpy (c + 16, d + s * 2048, 2048);
            }
            auto bare = disk::open (dir.getChildFile ("krz_demo.krz"), e1);
            for (const auto* m : { &iso, &bin })
            {
                const std::string what = m == &iso ? "Kurzweil banks on an ISO CD" : "Kurzweil banks on a CD .bin";
                const juce::TemporaryFile tmp (m == &iso ? ".iso" : ".bin");
                tmp.getFile().replaceWithData (m->getData(), m->getSize());
                auto cdrom = disk::open (tmp.getFile(), e2);
                check (cdrom != nullptr, what + " opens " + e2.toStdString());
                if (cdrom == nullptr || bare == nullptr) continue;
                bool same = cdrom->samples.size() == bare->samples.size() && cdrom->programs.size() == bare->programs.size() && ! bare->samples.empty();
                for (size_t i = 0; same && i < bare->samples.size(); ++i)
                {
                    juce::AudioBuffer<float> a, b;
                    same = cdrom->load (cdrom->samples[i], a, e2) && bare->load (bare->samples[i], b, e1)
                        && a.getNumSamples() == b.getNumSamples() && a.getNumChannels() == b.getNumChannels();
                    for (int c = 0; same && c < a.getNumChannels(); ++c)
                        same = std::memcmp (a.getReadPointer (c), b.getReadPointer (c), sizeof (float) * (size_t) a.getNumSamples()) == 0;
                }
                check (same && disk::familyOf (*cdrom) == "KURZWEIL" && cdrom->notes.joinIntoString ("|").contains ("FAKE.KRZ: not a PRAM bank"),
                       what + ": same samples and programs as the bank alone");
            }
        }
        // Programs-only banks: a macro (.MAC) says which banks' keymaps their ids stand for.
        {
            using Bytes8 = std::vector<juce::uint8>;
            auto be = [] (Bytes8& v, unsigned x, int n) { for (int k = n; --k >= 0;) v.push_back ((juce::uint8) (x >> (8 * k))); };
            auto object = [&] (unsigned hash, const char* name, const Bytes8& body)
            {
                Bytes8 o, nm (name, name + std::strlen (name) + 1);
                if (nm.size() % 2) nm.push_back (0);
                be (o, (unsigned) -(int) (10 + nm.size() + body.size()), 4); be (o, hash, 2);
                be (o, (unsigned) (10 + nm.size() + body.size()), 2); be (o, (unsigned) (2 + nm.size()), 2);
                o.insert (o.end(), nm.begin(), nm.end()); o.insert (o.end(), body.begin(), body.end());
                return o;
            };
            auto file = [&] (const std::vector<Bytes8>& objects)
            {
                Bytes8 all;
                for (auto& o : objects) all.insert (all.end(), o.begin(), o.end());
                be (all, 0, 4);
                Bytes8 f { 'P', 'R', 'A', 'M' };
                be (f, (unsigned) (32 + all.size()), 4); f.resize (32);
                f.insert (f.end(), all.begin(), all.end());
                return f;
            };
            auto program = [&] (int id, const char* name, int keymap)
            {
                Bytes8 b (1 + 15 + 1 + 31 + 2);
                b[0] = 0x09; b[5] = 127;                                        // LYR: keys 0-127, every velocity
                b[16] = 0x40; b[16 + 12] = (juce::uint8) (keymap >> 8); b[16 + 13] = (juce::uint8) keymap;
                return object (0x8000u | 36u << 10 | (unsigned) id, name, b);
            };
            auto load = [&] (Bytes8& m, const char* dir, const char* name, std::vector<int> maps)
            {
                Bytes8 e; const auto pathLen = (std::strlen (dir) + 2) & ~(size_t) 1;
                be (e, (unsigned) (30 + pathLen + 2 * maps.size()), 2); be (e, 9, 2); be (e, 0, 2); be (e, 200, 2); be (e, 2, 2);
                be (e, (unsigned) maps.size(), 2); be (e, maps.empty() ? 0u : (unsigned) (18 + pathLen), 2);
                Bytes8 nm (name, name + std::strlen (name)); nm.resize (16); e.insert (e.end(), nm.begin(), nm.end());
                Bytes8 pt (dir, dir + std::strlen (dir)); pt.resize (pathLen); e.insert (e.end(), pt.begin(), pt.end());
                for (int k : maps) be (e, 37u << 10 | (unsigned) k, 2);
                m.insert (m.end(), e.begin(), e.end());
            };
            auto macro = [&] (std::vector<int> maps, const char* programs)
            {
                Bytes8 m;
                load (m, "\\", "DEMO.KRZ", maps); load (m, "\\", programs, {}); be (m, 0, 2);
                return file ({ object (0x6423, "Macro", m) });
            };
            juce::MemoryBlock demo;
            dir.getChildFile ("krz_demo.krz").loadFileAsData (demo);
            const auto* dp = (const juce::uint8*) demo.getData();
            // The demo bank holds keymaps 100-103. LISTED: its macro takes 100 and 102, so they are 200 and 201.
            // WHOLE: its macro lists 100 alone, but the programs use 202: every keymap counted, 202 is 102.
            const std::vector<std::pair<juce::String, Bytes8>> files {
                { "DEMO.KRZ;1", Bytes8 (dp, dp + demo.getSize()) },
                { "LISTED.KRZ;1", file ({ program (200, "Uses 100", 200), program (201, "Uses 102", 201), program (202, "Rom", 5) }) },
                { "LISTED.MAC;1", macro ({ 100, 102 }, "LISTED.KRZ") },
                { "WHOLE.KRZ;1", file ({ program (200, "Whole 100", 200), program (201, "Whole 101", 201), program (202, "Whole 102", 202) }) },
                { "WHOLE.MAC;1", macro ({ 100 }, "WHOLE.KRZ") },
                { "ALONE.KRZ;1", file ({ program (200, "Alone", 200) }) } };
            size_t sector = 19;
            std::vector<size_t> at;
            for (auto& f : files) { at.push_back (sector); sector += (f.second.size() + 2047) / 2048; }
            juce::MemoryBlock iso (sector * 2048, true);
            auto* d = (juce::uint8*) iso.getData();
            auto* v = d + 16 * 2048;
            v[0] = 1; std::memcpy (v + 1, "CD001", 5); v[129] = 8; v[156 + 2] = 18; v[156 + 11] = 8;
            auto* r = d + 18 * 2048;
            for (size_t i = 0; i < files.size(); ++i)
            {
                const auto& [name, data] = files[i];
                const auto len = (33 + (size_t) name.length() + 1) & ~(size_t) 1;
                r[0] = (juce::uint8) len; r[32] = (juce::uint8) name.length();
                for (int k = 0; k < 4; ++k) { r[2 + k] = (juce::uint8) (at[i] >> (8 * k)); r[10 + k] = (juce::uint8) (data.size() >> (8 * k)); }
                for (int k = 0; k < name.length(); ++k) r[33 + k] = (juce::uint8) name[k];
                std::memcpy (d + at[i] * 2048, data.data(), data.size());
                r += len;
            }
            const juce::TemporaryFile tmp (".iso");
            tmp.getFile().replaceWithData (iso.getData(), iso.getSize());
            auto cd = disk::open (tmp.getFile(), e2);
            check (cd != nullptr, "Kurzweil macros: the disc opens " + e2.toStdString());
            auto ids = [&] (const char* name)
            {
                juce::StringArray s;
                if (cd != nullptr)
                    for (auto& p : cd->programs)
                        if (p.name == name) for (auto& z : p.zones) if (cd->find (z.sampleId) != nullptr) s.addIfNotAlreadyThere (z.sampleId.upToFirstOccurrenceOf (".", false, false));
                return s.joinIntoString (" ").toStdString();
            };
            check (ids ("Uses 100") == "1/200 1/201L", "Kurzweil macros: the first keymap loaded is 200 (" + ids ("Uses 100") + ")");
            check (ids ("Uses 102") == "1/200", "Kurzweil macros: a keymap the list skips takes no number (" + ids ("Uses 102") + ")");
            check (ids ("Whole 100") == "1/200 1/201L" && ids ("Whole 101") == "1/202" && ids ("Whole 102") == "1/200", "Kurzweil macros: a list that falls short counts the whole bank ("
                   + ids ("Whole 100") + ", " + ids ("Whole 101") + ", " + ids ("Whole 102") + ")");
            check (ids ("Rom").empty() && ids ("Alone").empty(), "Kurzweil macros: ROM sounds, and a bank no macro loads, are not guessed");
        }
        // A partition table pointing past the end is refused, not read.
        h[446 + 11] = 0x7F;
        const juce::TemporaryFile tmp (".img");
        tmp.getFile().replaceWithData (hd.getData(), hd.getSize());
        check (disk::open (tmp.getFile(), e2) == nullptr, "a partition outside the image is refused");
    }

    // Any disk named in SECTOR3060_DISK: opens, and every sample on it loads.
    const auto real = juce::SystemStats::getEnvironmentVariable ("SECTOR3060_DISK", {});
    if (real.isNotEmpty())
    {
        juce::String e;
        auto image = disk::open (juce::File (real), e);
        check (image != nullptr, "SECTOR3060_DISK opens " + e.toStdString());
        if (image != nullptr)
        {
            int good = 0, silent = 0, lost = 0;
            juce::String firstBad;
            for (const auto& s : image->samples)
            {
                juce::AudioBuffer<float> buf;
                if (! image->load (s, buf, e)) { if (firstBad.isEmpty()) firstBad = s.name + ": " + e; continue; }
                ++good;
                if (buf.getMagnitude (0, buf.getNumSamples()) == 0.0f) ++silent;
            }
            for (const auto& p : image->programs)
                for (const auto& z : p.zones) lost += image->find (z.sampleId) == nullptr ? 1 : 0;
            std::cout << "  SECTOR3060_DISK: " << image->format << ", " << image->programs.size() << " programs, " << good << "/"
                      << image->samples.size() << " samples load, " << silent << " silent, " << lost << " zones without a sample\n";
            for (const auto& n : image->notes) std::cout << "    note: " << n << "\n";
            // Banks whose programs play other banks' samples (Kurzweil macros).
            std::map<juce::String, std::pair<int, juce::StringArray>> links;
            for (const auto& p : image->programs)
            {
                juce::StringArray others;
                for (const auto& z : p.zones)
                    if (const auto* s = image->find (z.sampleId); s != nullptr && s->folder != p.folder) others.addIfNotAlreadyThere (s->folder);
                if (others.isEmpty() || ! image->format.startsWith ("Kurzweil")) continue;
                ++links[p.folder].first;
                links[p.folder].second.addArray (others);
                links[p.folder].second.removeDuplicates (false);
            }
            for (const auto& [bank, l] : links) std::cout << "    " << bank << ": " << l.first << " programs from " << l.second.joinIntoString (", ") << "\n";
            check (good == (int) image->samples.size() && good > 0, "SECTOR3060_DISK: every sample loads " + firstBad.toStdString());
        }
    }

    // A program on an Akai hard disk image maps zones onto samples it holds.
    juce::String err;
    if (auto akai = disk::open (dir.getChildFile ("akai_hd.iso"), err))
    {
        bool zonesResolve = ! akai->programs.empty();
        for (const auto& p : akai->programs)
            for (const auto& z : p.zones)
                zonesResolve = zonesResolve && (akai->find (z.sampleId) != nullptr || z.sampleId.isEmpty());
        check (zonesResolve, "akai_hd.iso: programs found and their zones point at samples on the disk");
    }

    // 1.3.0: E-mu III zones carry their own amp envelope again (emu3bm's time table), as in SECTOR-9.
    // The fixture manifest's "em.env" is what SECTOR-9's Python reader gives for each zone.
    if (auto emu = disk::open (dir.getChildFile ("emu.iso"), err))
    {
        const auto zonesVar = files->getProperty ("emu.iso#zones");
        int compared = 0, same = 0, timed = 0;
        if (auto* progs = zonesVar.getDynamicObject())
            for (const auto& entry : progs->getProperties())
            {
                const auto* prog = emu->findProgram (entry.name.toString());
                const auto* want = entry.value.getArray();
                if (prog == nullptr || want == nullptr || (int) prog->zones.size() != want->size())
                    continue;
                for (int i = 0; i < want->size(); ++i)
                {
                    const auto& env = (*want)[i]["em"]["env"];
                    if (! env.isObject())
                        continue;
                    const auto& z = prog->zones[(size_t) i];
                    ++compared;
                    const bool ok = std::abs (z.envAttack - (double) env["a"]) < 1e-4 && std::abs (z.envHold - (double) env["h"]) < 1e-4
                                 && std::abs (z.envDecay - (double) env["d"]) < 1e-4 && std::abs (z.envSustain - (double) env["s"]) < 1e-4
                                 && std::abs (z.envRelease - (double) env["r"]) < 1e-4;
                    same += ok ? 1 : 0;
                    timed += ok && ((double) env["a"] > 0.0 || (double) env["r"] > 0.0) ? 1 : 0;
                }
            }
        check (compared > 0 && same == compared, "emu.iso: every zone envelope matches SECTOR-9 ("
                   + std::to_string (same) + "/" + std::to_string (compared) + ")");
        check (timed > 0, "emu.iso: zones with real envelope times are read (" + std::to_string (timed) + ")");

        // One of them, by value: P:1/1/4 = attack 0.65 s, release 163.69 s (emu3bm's longest time).
        if (const auto* p = emu->findProgram ("P:1/1/4"))
            check (! p->zones.empty() && std::abs (p->zones[0].envAttack - 0.65f) < 1e-4f
                       && std::abs (p->zones[0].envRelease - 163.69f) < 1e-3f,
                   "emu.iso P:1/1/4: attack 0.65 s, release 163.69 s");
        else
            check (false, "emu.iso: program P:1/1/4 found");
    }
}

int main()
{
    testParameterContract();
    testBitsEffective();
    testMatrixRouting();
    testMatrixKeepsMoving();
    testConverterMpc60();
    testConverterMpc3000();
    testEngineTone();
    testMachineStage();
    testLimiter();
    testJitter();
    testVoicePitchAndStretch();
    testElasticWarp();
    testFormantStability();
    testFormantShift();
    testPadRig();
    testCompandTone();
    testPunch();
    testPadStateStore();
    testSampleArena();
    testNamMatrixMemory();
    testPerPadMatrixRouting();
    testLongSamplePlaysToTrimEnd();
    testNoteOffRelease();
    testOnePadLoops();
    testOnePadTone();
    testEnvelopeStages();
    testSynthVoiceStaysOneShot();
    testSampleDecayShape();
    testLiveControlsOnPlayingSample();
    testAbletonPresetParse();
    testGrooveSwing();
    testSequencerParameters();
    testTimingCorrect();
    testPlayerSequenceAndSong();
    testMuteSoloProbability();
    testRollFlamAccentHumanize();
    testBarEdits();
    testFineVelocity();
    testModelJsonAndMidi();
    testBakeAndLevels();
    testVoiceFilterAndOutput();
    testLiveSynthetic();
    testLiveEnvelopes();
    testLiveRealFiles();
    testDiskEnvelopeOnPads();
    testDiskImages();
    testAnvilStrip();
    testAnvilPitchDrop();

    if (failures != 0)
    {
        std::cerr << failures << " of " << checks << " checks failed\n";
        return 1;
    }

    std::cout << "SECTOR3060 tests passed: " << checks << " checks\n";
    return 0;
}
