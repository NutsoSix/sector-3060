#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <cmath>
#include <vector>

/* =============================================================================
   MPC3060 — parameter contract.

   Exactly the 15 automatable parameters in .ideas/parameter-spec.md. IDs are the
   VST3 parameter strings and are frozen at first ship. One table drives the
   APVTS layout, the per-block snapshot, and the UI cross-check.

   The four "proposed" parameters from the spec are NOT shipped as parameters
   because they were never approved. Their behavior is fixed here as internal
   constants (see kAliasedPitchDrop etc.) and documented in status.json.
   ============================================================================= */

namespace mpc
{
static constexpr int kNumPads      = 16;
static constexpr int kNumBanks     = 4;
static constexpr int kNumPrograms  = 4;                         // v1.5.0 CLASSIC SEQ
static constexpr int kS9Program    = kNumPrograms;              // SECTOR 3060: a track that plays the S-9 engine
static constexpr int kSlotsPerProgram = kNumPads * kNumBanks;     // 64 pads per program
static constexpr int kProgramNameMax = 48;                         // room for joined kit names (v1.6.0)
static constexpr int kNumSlots     = kSlotsPerProgram * kNumPrograms;
static constexpr int kNumAuxOuts   = 8;                           // separate outs 2 … 9
static constexpr int kMaxVoices    = 32;
static constexpr int kMaxMarkers   = 8;
static constexpr float kDefaultDecayMs = 380.0f;   // `decay` parameter default

/* Internal constants standing in for the unapproved proposed parameters. */
static constexpr bool  kAliasedPitchDrop    = true;   // MPC60 aliased pitch-down
static constexpr bool  kMultiBandPitchLock  = true;   // reserved for elastic engine
static constexpr float kMasterGainDb        = 0.0f;   // master trim stays neutral
static constexpr float kNamMix              = 1.0f;   // NAM always fully wet

enum class ParamType { Float, Choice };

struct ParamDescriptor
{
    juce::String id;
    juce::String name;
    ParamType    type = ParamType::Float;
    float        min = 0.0f;
    float        max = 1.0f;
    float        def = 0.0f;
    float        step = 0.0f;
    float        skew = 1.0f;
    juce::String unit;
    juce::StringArray choices;
};

inline juce::StringArray makeChoices (std::initializer_list<const char*> list)
{
    juce::StringArray a;
    for (auto* s : list)
        a.add (s);
    return a;
}

inline const std::vector<ParamDescriptor>& descriptors()
{
    static const std::vector<ParamDescriptor> table =
    {
        { "engine_mode",   "Engine Mode",        ParamType::Choice, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, {},
          makeChoices ({ "MPC 60 (12b/40k)", "MPC 3000 (16b/44k)" }) },
        { "master_clock",  "DAC Sample Rate",    ParamType::Float, 8000.0f, 48000.0f, 40000.0f, 250.0f, 1.0f, "Hz", {} },
        { "drive",         "Analog Input Drive", ParamType::Float,    0.0f,    20.0f,     6.0f,   0.1f, 1.0f, "dB", {} },
        { "compand",       "AD7548 Companding",  ParamType::Float,    0.0f,   100.0f,    55.0f,   0.1f, 1.0f, "%",  {} },
        { "dac_jitter",    "DAC Clock Jitter",   ParamType::Float,    0.0f,   100.0f,    12.0f,   0.1f, 1.0f, "%",  {} },
        { "filter_cutoff", "Lowpass Cutoff",     ParamType::Float, 1000.0f, 20000.0f, 14000.0f,   1.0f, 0.25f, "Hz", {} },
        { "resonance",     "Filter Resonance",   ParamType::Float,    0.5f,    10.0f,     2.5f,   0.01f, 1.0f, "Q", {} },
        { "swing",         "960 PPQ Swing",      ParamType::Float,   50.0f,    75.0f,    54.0f,   0.1f, 1.0f, "%",  {} },
        { "tuning",        "Pad Pitch Tuning",   ParamType::Float,  -24.0f,    24.0f,     0.0f,   1.0f, 1.0f, "st", {} },
        { "decay",         "Envelope Decay",     ParamType::Float,   50.0f,  2000.0f, kDefaultDecayMs, 1.0f, 1.0f, "ms", {} },
        { "timestretch",   "Elastic Stretch",    ParamType::Float,   25.0f,   300.0f,   100.0f,   1.0f, 1.0f, "%",  {} },
        { "formant",       "Formant Shift",      ParamType::Float,  -12.0f,    12.0f,     0.0f,   1.0f, 1.0f, "st", {} },
        { "punch",         "Transient Punch",    ParamType::Float,    0.0f,   100.0f,    65.0f,   1.0f, 1.0f, "%",  {} },
        { "matrix_dest",   "NAM Matrix Target",  ParamType::Choice,   0.0f,     6.0f,     0.0f,   1.0f, 1.0f, {},
          makeChoices ({ "NEURAL TIMESTRETCH RATIO", "FORMANT SHIFT", "TRANSIENT PUNCH",
                         "PITCH TUNING", "FILTER CUTOFF", "DRIVE SATURATION", "ENV DECAY TIME" }) },
        { "matrix_amount", "NAM Matrix Amount",  ParamType::Float, -100.0f,   100.0f,    35.0f,   0.1f, 1.0f, "%",  {} }
    };

    return table;
}

inline juce::AudioProcessorValueTreeState::ParameterLayout makeLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    for (const auto& d : descriptors())
    {
        const juce::ParameterID pid { d.id, 1 };

        if (d.type == ParamType::Choice)
        {
            layout.add (std::make_unique<juce::AudioParameterChoice> (
                pid, d.name, d.choices, (int) juce::jlimit (0.0f, (float) d.choices.size() - 1.0f, d.def)));
        }
        else
        {
            juce::NormalisableRange<float> range (d.min, d.max, d.step, d.skew);
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                pid, d.name, range, d.def,
                juce::AudioParameterFloatAttributes().withLabel (d.unit)));
        }
    }

    /* v1.5.0 CLASSIC SEQ automation. Appended after the frozen 15, so the
       original IDs and their order are untouched. */
    layout.add (std::make_unique<juce::AudioParameterInt> (
        juce::ParameterID { "seq_number", 1 }, "Sequence", 1, 64, 1));

    for (int t = 1; t <= 16; ++t)
        layout.add (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID { "track_mute_" + juce::String (t), 1 },
            "Track " + juce::String (t) + " Mute", false));

    /* v1.6.0 REFERENCE SYSTEM on the master (before the limiter). Appended
       after the sequencer parameters: every earlier ID keeps its place. */
    layout.add (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "ref_on", 1 }, "Reference System", false));
    auto pct = [&layout] (const char* id, const char* name, float def)
    {
        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { id, 1 }, name, juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), def,
            juce::AudioParameterFloatAttributes().withLabel ("%")));
    };
    pct ("ref_room",  "Ref Room",      30.0f);
    pct ("ref_stage", "Ref Stage",     50.0f);
    pct ("ref_wall",  "Ref Wall Bass", 50.0f);
    pct ("ref_mix",   "Ref Mix",       100.0f);

    return layout;
}

static constexpr int kNumSeqParams = 17;   // seq_number + 16 track mutes
static constexpr int kNumRefParams = 5;    // ref_on, ref_room, ref_stage, ref_wall, ref_mix

/* ---- cached atomics -------------------------------------------------------- */

struct ParamPointers
{
    std::atomic<float>* engineMode = nullptr;
    std::atomic<float>* masterClock = nullptr;
    std::atomic<float>* drive = nullptr;
    std::atomic<float>* compand = nullptr;
    std::atomic<float>* jitter = nullptr;
    std::atomic<float>* cutoff = nullptr;
    std::atomic<float>* resonance = nullptr;
    std::atomic<float>* swing = nullptr;
    std::atomic<float>* tuning = nullptr;
    std::atomic<float>* decay = nullptr;
    std::atomic<float>* timestretch = nullptr;
    std::atomic<float>* formant = nullptr;
    std::atomic<float>* punch = nullptr;
    std::atomic<float>* matrixDest = nullptr;
    std::atomic<float>* matrixAmount = nullptr;

    void cache (juce::AudioProcessorValueTreeState& state)
    {
        engineMode   = state.getRawParameterValue ("engine_mode");
        masterClock  = state.getRawParameterValue ("master_clock");
        drive        = state.getRawParameterValue ("drive");
        compand      = state.getRawParameterValue ("compand");
        jitter       = state.getRawParameterValue ("dac_jitter");
        cutoff       = state.getRawParameterValue ("filter_cutoff");
        resonance    = state.getRawParameterValue ("resonance");
        swing        = state.getRawParameterValue ("swing");
        tuning       = state.getRawParameterValue ("tuning");
        decay        = state.getRawParameterValue ("decay");
        timestretch  = state.getRawParameterValue ("timestretch");
        formant      = state.getRawParameterValue ("formant");
        punch        = state.getRawParameterValue ("punch");
        matrixDest   = state.getRawParameterValue ("matrix_dest");
        matrixAmount = state.getRawParameterValue ("matrix_amount");
    }
};

/* ---- one POD snapshot per block ------------------------------------------- */

struct Params
{
    int   engineMode = 0;
    float masterClock = 40000.0f;
    float driveDb = 6.0f;
    float compand = 55.0f;
    float jitterPct = 12.0f;
    float cutoff = 14000.0f;
    float resonance = 2.5f;
    float swing = 54.0f;
    float tuning = 0.0f;
    float decayMs = 380.0f;
    float timestretch = 100.0f;
    float formant = 0.0f;
    float punch = 65.0f;
    int   matrixDest = 0;
    float matrixAmount = 35.0f;

    /* ---- derived by routing matrix_amount into exactly one destination ---- */
    float pitchSemis = 0.0f;
    float driveEffectiveDb = 6.0f;
    float cutoffEffective = 14000.0f;
    float decayEffectiveMs = 380.0f;
    float punchEffective = 65.0f;
    float stretchRatio = 1.0f;
    float formantEffective = 0.0f;
    int   bitsEffective = 12;

    // Tape speed against the engine's own rate (v1.4): MPC60 40 kHz, MPC3000 44.1 kHz.
    float nativeClock() const noexcept { return engineMode == 0 ? 40000.0f : 44100.0f; }
    float clockRatio() const noexcept { return juce::jlimit (0.05f, 4.0f, masterClock / nativeClock()); }
};

/* Routes one destination/amount pair over the base values already stored in
   `s` and fills the derived effective fields. Kept separate so a pad with its
   own NAM settings can re-route the same base snapshot without touching the
   global parameters. */
inline void applyMatrixRouting (Params& s, int dest, float amount) noexcept
{
    s.matrixDest   = juce::jlimit (0, 6, dest);
    s.matrixAmount = juce::jlimit (-100.0f, 100.0f, amount);

    const float amt = s.matrixAmount / 100.0f; // -1 … +1

    s.pitchSemis       = s.tuning;
    s.driveEffectiveDb = s.driveDb;
    s.cutoffEffective  = s.cutoff;
    s.decayEffectiveMs = s.decayMs;
    s.punchEffective   = s.punch;
    s.stretchRatio     = juce::jlimit (0.25f, 3.0f, s.timestretch / 100.0f);
    s.formantEffective = s.formant;

    /* Matrix routing moves from the current value to the destination's own
       limit, not by a fixed delta that can hit the ceiling early. The previous
       fixed-delta mapping left the top of the knob inert (cutoff clamped at
       ~+13 % from 14 kHz, punch at ~+35 %, stretch at +50 %), which read as
       "the effect stops working". At ±100 % each route lands on its limit. */
    auto linearTo = [amt] (float base, float lo, float hi) noexcept
    {
        return amt >= 0.0f ? base + amt * (hi - base)
                           : base + amt * (base - lo);
    };

    auto logTo = [amt] (float base, float lo, float hi) noexcept
    {
        base = juce::jlimit (lo, hi, base);
        const float target = amt >= 0.0f ? hi : lo;
        return base * std::pow (target / base, std::abs (amt));
    };

    switch (s.matrixDest)
    {
        case 0: s.stretchRatio     = logTo (s.timestretch / 100.0f, 0.25f, 3.0f); break;
        case 1: s.formantEffective = linearTo (s.formant, -12.0f, 12.0f); break;
        case 2: s.punchEffective   = linearTo (s.punch, 0.0f, 100.0f); break;
        case 3: s.pitchSemis       = juce::jlimit (-36.0f, 36.0f, s.tuning + amt * 12.0f); break;
        case 4: s.cutoffEffective  = logTo (s.cutoff, 100.0f, 20000.0f); break;
        case 5: s.driveEffectiveDb = linearTo (s.driveDb, 0.0f, 24.0f); break;
        case 6: s.decayEffectiveMs = logTo (s.decayMs, 20.0f, 4000.0f); break;
        default: break;
    }
}

inline Params snapshot (const ParamPointers& p) noexcept
{
    Params s;

    auto load = [] (std::atomic<float>* v, float fallback) noexcept
    {
        return v != nullptr ? v->load (std::memory_order_relaxed) : fallback;
    };

    s.engineMode   = (int) load (p.engineMode, 0.0f);
    s.masterClock  = load (p.masterClock, 40000.0f);
    s.driveDb      = load (p.drive, 6.0f);
    s.compand      = load (p.compand, 55.0f);
    s.jitterPct    = load (p.jitter, 12.0f);
    s.cutoff       = load (p.cutoff, 14000.0f);
    s.resonance    = load (p.resonance, 2.5f);
    s.swing        = load (p.swing, 54.0f);
    s.tuning       = load (p.tuning, 0.0f);
    s.decayMs      = load (p.decay, 380.0f);
    s.timestretch  = load (p.timestretch, 100.0f);
    s.formant      = load (p.formant, 0.0f);
    s.punch        = load (p.punch, 65.0f);
    s.matrixDest   = juce::jlimit (0, 6, (int) load (p.matrixDest, 0.0f));
    s.matrixAmount = load (p.matrixAmount, 35.0f);

    applyMatrixRouting (s, s.matrixDest, s.matrixAmount);

    /* §4.1: aliased pitch drop reduces effective bit depth below 0 st. */
    int bits = s.engineMode == 0 ? 12 : 16;
    if (kAliasedPitchDrop && s.engineMode == 0 && s.pitchSemis < 0.0f)
    {
        const float dropped = (float) bits * (1.0f + (s.pitchSemis / 24.0f) * 0.5f);
        bits = juce::jlimit (4, bits, (int) std::lround (dropped));
    }
    s.bitsEffective = bits;

    return s;
}
} // namespace mpc
