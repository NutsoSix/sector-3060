#pragma once

#include "Params.h"
#include "SampleStore.h"

namespace mpc
{
/* -------- a captured pad and the main knobs (v1.7) --------------------------
   A captured pad keeps its own TUNE / DECAY / STRETCH / FORMANT / PUNCH and
   NAM matrix setting. Before 1.7 it also ignored the main knobs completely, so
   they looked dead on it. Now it remembers where the knobs stood (ref*) and
   follows how far they have moved since: untouched knobs = exactly the
   captured sound, a turned knob = the same turn on top of it.
   -------------------------------------------------------------------------- */
inline void stampDecay (PadSnapshot& ps, const Params& g) noexcept    { ps.refDecayMs = g.decayMs; }

inline void stampMatrix (PadSnapshot& ps, const Params& g) noexcept
{
    ps.refMatrixDest = g.matrixDest;
    ps.refMatrixAmount = g.matrixAmount;
}

inline void stampRig (PadSnapshot& ps, const Params& g) noexcept
{
    ps.refTuning = g.tuning;
    ps.refStretch = juce::jlimit (0.25f, 3.0f, g.timestretch / 100.0f);
    ps.refFormant = g.formant;
    ps.refPunch = g.punch;
    stampDecay (ps, g);
    stampMatrix (ps, g);
}

/* The pad's own decay (captured or from a disk) with the DECAY knob's turn. */
inline float padDecayNow (const PadSnapshot& ps, const Params& g) noexcept
{
    const float ref = ps.refDecayMs > 0.0f ? ps.refDecayMs : g.decayMs;
    return juce::jlimit (20.0f, 4000.0f, ps.decayMs * g.decayMs / juce::jmax (1.0f, ref));
}

/* What the pad plays with right now: `g` for a pad that was never captured. */
inline Params padParams (const PadSnapshot& ps, const Params& g) noexcept
{
    if (! ps.elasticMemory)
        return g;

    Params p = g;
    p.tuning      = juce::jlimit (-24.0f, 24.0f, ps.pitchSemis + g.tuning - ps.refTuning);
    p.timestretch = 100.0f * juce::jlimit (0.25f, 3.0f, ps.stretchRatio * (g.timestretch / 100.0f)
                                                        / juce::jmax (0.01f, ps.refStretch));
    p.formant     = juce::jlimit (-12.0f, 12.0f, ps.formantSemis + g.formant - ps.refFormant);
    p.punch       = juce::jlimit (0.0f, 100.0f, ps.punch + g.punch - ps.refPunch);
    p.decayMs     = padDecayNow (ps, g);

    int dest = ps.matrixDest;
    float amount = ps.matrixAmountForDest (dest);
    if (g.matrixDest != ps.refMatrixDest)
    {
        dest = g.matrixDest;             // another target picked since: play that one
        amount = g.matrixAmount;
    }
    else if (std::abs (g.matrixAmount - ps.refMatrixAmount) > 0.001f)
    {
        amount = dest == g.matrixDest ? amount + g.matrixAmount - ps.refMatrixAmount : g.matrixAmount;
        dest = g.matrixDest;
    }
    applyMatrixRouting (p, dest, amount);
    return p;
}
} // namespace mpc
