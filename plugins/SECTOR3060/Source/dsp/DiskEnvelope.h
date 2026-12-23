/* v1.4.0: a disk zone's own amp envelope on a 3060 pad.

   E-mu III / E4 and Kurzweil zones carry attack, hold, decay, sustain and
   release (disk::Zone::env*, seconds, envAttack < 0 = none). A disk program
   loaded onto the pads now starts every pad from its zone's envelope instead
   of the pad defaults. The pad's ranges are smaller than the hardware's, so
   values are clamped, and the pad has no hold stage: hold is added to the
   decay time. Floors are the pad defaults (attack 0.8 ms, release 5 ms).
   v1.5.0: Ableton Simpler / Sampler / Drum Sampler envelopes use the same
   mapping (LiveSample::env*, also in seconds).

   Decay: a pad at full sustain plays its whole slice, and DECAY works
   relative to it (sampleDecayShape), so nothing is stored. Below full sustain
   the pad keeps the zone's decay as its own (PadSnapshot::ownDecay), without
   capturing the rest of the rig. */
#pragma once

#include "disk/DiskImage.h"
#include "dsp/SampleStore.h"

namespace mpc
{
struct PadEnvelope
{
    bool  has = false;
    float attackMs = 0.8f, decayMs = 380.0f, sustain = 1.0f, releaseMs = 5.0f;
    bool  ownDecay = false;
};

/* Seconds in (attack < 0: no envelope). v1.5.0: a decay longer than the
   pad's 4 s range keeps full sustain, so the pad plays its whole slice and
   follows DECAY, instead of cutting a long ring at 4 s. */
inline PadEnvelope padEnvelopeFromSeconds (float attack, float hold, float decay, float sustain, float release) noexcept
{
    PadEnvelope e;
    if (attack < 0.0f)
        return e;
    e.has = true;
    e.attackMs  = juce::jlimit (0.8f, 2000.0f, attack * 1000.0f);
    const float fallMs = (juce::jmax (0.0f, hold) + juce::jmax (0.0f, decay)) * 1000.0f;
    e.decayMs   = juce::jlimit (20.0f, 4000.0f, fallMs);
    e.sustain   = juce::jlimit (0.0f, 1.0f, sustain);
    e.releaseMs = juce::jlimit (5.0f, 4000.0f, release * 1000.0f);
    if (fallMs > 4000.0f)
        e.sustain = 1.0f;
    e.ownDecay  = e.sustain < 0.999f;
    return e;
}

inline PadEnvelope padEnvelopeOf (const disk::Zone& z) noexcept
{
    return padEnvelopeFromSeconds (z.envAttack, z.envHold, z.envDecay, z.envSustain, z.envRelease);
}

inline void applyPadEnvelope (const PadEnvelope& e, PadSnapshot& ps) noexcept
{
    if (! e.has)
        return;
    ps.envAttackMs = e.attackMs;
    ps.envSustain = e.sustain;
    ps.envReleaseMs = e.releaseMs;
    ps.ownDecay = e.ownDecay;
    if (e.ownDecay)
    {
        ps.decayMs = e.decayMs;
        ps.refDecayMs = 0.0f;   // the caller stamps the DECAY knob (PadRig.h)
    }
}
} // namespace mpc
