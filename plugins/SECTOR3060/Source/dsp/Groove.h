#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <cmath>

/* =============================================================================
   MPC 60 / 3000 groove for incoming MIDI (v1.4.1).

   Swing as the machines do it: notes on the even grid steps stay put and the
   odd step of every pair moves to SWING % of the pair. At 16ths, 54 % puts the
   off-beat at 0.54 x 0.5 = 0.270 beats. Ableton's "Swing MPC 3000 16ths 54"
   groove, recorded from the hardware, has it at 0.2709; at 71 % the formula
   gives 0.355 and the recording 0.3542. The 8ths files agree the same way.

   A plugin cannot play a note before the host sends it, so without the EARLY
   lookahead every move is a delay. With EARLY on, the plugin reports
   kEarlyMs of latency, the host sends MIDI that much sooner, and every note is
   held back by it, which gives the groove room to move notes earlier too.

   Pure functions here; the processor owns the scheduling queue.
   ============================================================================= */

namespace mpc
{
static constexpr int    kMpcPpq  = 96;     // MPC60 / MPC3000 sequencer resolution
static constexpr double kEarlyMs = 25.0;   // EARLY lookahead (reported latency)

/* Swing settings people reach for most on these machines, for the CLASSIC
   step mode. The machines themselves accept any whole percent 50-75. */
static constexpr std::array<float, 7> kClassicSwings { 50.0f, 54.0f, 58.0f, 62.0f, 66.0f, 71.0f, 75.0f };

enum class SwingSteps { Free = 0, WholePercent = 1, Classic = 2 };
enum class SwingGrid  { Eighths = 0, Sixteenths = 1, ThirtySeconds = 2 };
enum class EarlyMode  { Off = 0, On = 1, Centred = 2 };

struct GrooveSettings
{
    int   grid = (int) SwingGrid::Sixteenths;
    int   steps = (int) SwingSteps::WholePercent;
    bool  ppq96 = false;     // snap note times to the 96 PPQ machine grid
    float accentPct = 0.0f;  // velocity change on swung notes, -30 … +30
    int   early = (int) EarlyMode::Off;
    bool  live = false;      // swing live input while the host is stopped
};

/* Per pad, stored with the pad. */
struct PadGroove
{
    enum { Follow = 0, Off = 1, Own = 2 };

    int   swingMode = Follow;
    float swingPct = 54.0f;   // used when swingMode == Own
    int   nudgeTicks = 0;     // 96 PPQ ticks, -12 … +12 (early needs EARLY)
    int   ppqMode = Follow;   // Follow global / On / Off
};

inline double gridStepBeats (int grid) noexcept
{
    switch (grid)
    {
        case (int) SwingGrid::Eighths:       return 0.5;
        case (int) SwingGrid::ThirtySeconds: return 0.125;
        default:                             return 0.25;
    }
}

inline float quantiseSwing (float pct, int steps) noexcept
{
    pct = juce::jlimit (50.0f, 75.0f, pct);

    if (steps == (int) SwingSteps::WholePercent)
        return std::round (pct);

    if (steps == (int) SwingSteps::Classic)
    {
        float best = kClassicSwings[0];
        for (const float s : kClassicSwings)
            if (std::abs (s - pct) < std::abs (best - pct))
                best = s;
        return best;
    }

    return pct;
}

/* The swing a pad actually plays with. */
inline float padSwing (float globalSwing, const GrooveSettings& g, const PadGroove& p) noexcept
{
    if (p.swingMode == PadGroove::Off)
        return 50.0f;

    return quantiseSwing (p.swingMode == PadGroove::Own ? p.swingPct : globalSwing, g.steps);
}

struct GrooveResult
{
    double offsetBeats = 0.0;  // where the note moves, relative to where it was sent
    bool   swung = false;      // an off-beat that took the swing (for ACCENT)
};

/* `ppq` is the note's position in beats; `earlyBeats` is the lookahead in
   beats (0 when EARLY is off) and is the furthest a note may move earlier. */
inline GrooveResult grooveOffset (double ppq, float globalSwing, const GrooveSettings& g,
                                  const PadGroove& p, double earlyBeats) noexcept
{
    GrooveResult r;

    const double step = gridStepBeats (g.grid);
    const double swingBeats = ((double) padSwing (globalSwing, g, p) - 50.0) / 100.0 * (2.0 * step);

    // Only notes that sit on (or within a quarter step of) the grid swing, so
    // fills and flams between steps keep their own timing.
    const double index = std::round (ppq / step);
    const double distance = ppq - index * step;
    const bool odd = (((long long) index % 2) + 2) % 2 == 1;

    if (swingBeats > 1.0e-9 && std::abs (distance) <= step * 0.25)
    {
        if (g.early == (int) EarlyMode::Centred && earlyBeats > 0.0)
        {
            // Same spacing, centred on the grid: on-beats early, off-beats late.
            r.offsetBeats = odd ? swingBeats * 0.5 : -swingBeats * 0.5;
            r.swung = odd;
        }
        else if (odd)
        {
            r.offsetBeats = swingBeats;
            r.swung = true;
        }
    }

    r.offsetBeats += (double) juce::jlimit (-12, 12, p.nudgeTicks) / (double) kMpcPpq;

    const bool snap = p.ppqMode == PadGroove::Follow ? g.ppq96 : p.ppqMode == 1;

    if (snap)
    {
        const double tick = (ppq + r.offsetBeats) * (double) kMpcPpq;
        // Without lookahead a note can only wait for the next tick.
        const double snapped = earlyBeats > 0.0 ? std::round (tick) : std::ceil (tick - 1.0e-6);
        r.offsetBeats = snapped / (double) kMpcPpq - ppq;
    }

    r.offsetBeats = juce::jmax (-earlyBeats, r.offsetBeats);
    return r;
}

inline float accentVelocity (float velocity, bool swung, float accentPct) noexcept
{
    if (! swung || std::abs (accentPct) < 1.0e-3f)
        return velocity;

    return juce::jlimit (0.01f, 1.0f, velocity * (1.0f + juce::jlimit (-30.0f, 30.0f, accentPct) / 100.0f));
}

/* ---- the three LAYOUT presets ------------------------------------------- */

enum class GrooveLayout { Classic = 0, HatsOnly = 1, LaidBack = 2 };

inline bool nameHas (const juce::String& name, std::initializer_list<const char*> words)
{
    const auto n = name.toLowerCase();
    for (auto* w : words)
        if (n.contains (w))
            return true;
    return false;
}

/* synthType: 0 kick, 1 snare, 2 hat, 3 perc (factory voices). */
inline bool isHatOrPerc (const juce::String& name, int synthType, bool hasSample)
{
    if (nameHas (name, { "hat", "hh", "shaker", "shk", "tamb", "perc", "ride", "cym",
                         "conga", "bongo", "clave", "cowbell", "agogo", "guiro", "cabasa" }))
        return true;

    return ! hasSample && (synthType == 2 || synthType == 3);
}

inline bool isSnare (const juce::String& name, int synthType, bool hasSample)
{
    if (nameHas (name, { "snare", "snr", "clap", "rim", "sd " }) || name.toLowerCase().startsWith ("sd"))
        return true;

    return ! hasSample && synthType == 1;
}

inline PadGroove layoutFor (int layout, const juce::String& name, int synthType, bool hasSample)
{
    PadGroove p;

    switch (layout)
    {
        case (int) GrooveLayout::HatsOnly:
            p.swingMode = isHatOrPerc (name, synthType, hasSample) ? PadGroove::Follow : PadGroove::Off;
            break;

        case (int) GrooveLayout::LaidBack:
            p.swingMode = PadGroove::Follow;
            p.nudgeTicks = isSnare (name, synthType, hasSample) ? 3 : 0;   // ~1/32 of a beat late
            break;

        default:
            break;  // CLASSIC: every pad follows the global swing, no nudge
    }

    return p;
}
} // namespace mpc
