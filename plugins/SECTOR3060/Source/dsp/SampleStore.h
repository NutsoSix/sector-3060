#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include "AnvilStrip.h"
#include "Params.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

/* =============================================================================
   Sample storage + per-pad immutable state.

   SampleArena is append-only and message-thread-owned (same lifetime model as
   the shipped Anvil reference): audio voices hold a raw pointer, so entries are
   never freed while the plugin is alive. That removes shared_ptr traffic, locks
   and retirement lists from the render path.
   ============================================================================= */

namespace mpc
{
struct SampleData
{
    static constexpr int kPeakBuckets = 2048;

    juce::AudioBuffer<float> buffer;   // mono, source rate
    juce::AudioBuffer<float> sides;    // left and right, only for a pad that plays in stereo
    int rootNote = 60, loopStart = -1, loopEnd = -1, loopType = 0, dwellMs = 0;   // as its file or disk says
    double sourceRate = 48000.0;
    double lengthSeconds = 0.0;
    const SampleData* renderedFrom = nullptr;   // a copy as the S-9's DAC stores it: of this sample
    const SampleData* original() const noexcept { return renderedFrom != nullptr ? renderedFrom : this; }
    juce::String name;                 // display name (no extension)
    juce::String fileName;             // original file name for display
    juce::String reference;            // copy-managed file name inside the library

    std::vector<float> peakMin;
    std::vector<float> peakMax;

    const float* data() const noexcept { return buffer.getReadPointer (0); }
    bool hasSides() const noexcept { return sides.getNumChannels() == 2; }
    const float* data (int side) const noexcept { return side >= 0 && hasSides() ? sides.getReadPointer (side) : buffer.getReadPointer (0); }
    int numSamples() const noexcept { return buffer.getNumSamples(); }
};

inline void computePeaks (SampleData& sample)
{
    const int n = sample.numSamples();
    sample.peakMin.assign ((size_t) SampleData::kPeakBuckets, 0.0f);
    sample.peakMax.assign ((size_t) SampleData::kPeakBuckets, 0.0f);

    if (n <= 0)
        return;

    const float* d = sample.data();
    float globalMax = 0.0f;

    for (int p = 0; p < SampleData::kPeakBuckets; ++p)
    {
        const int start = (int) ((int64_t) p * n / SampleData::kPeakBuckets);
        const int end   = (int) ((int64_t) (p + 1) * n / SampleData::kPeakBuckets);

        float lo = 0.0f, hi = 0.0f;

        for (int i = start; i < end && i < n; ++i)
        {
            lo = juce::jmin (lo, d[i]);
            hi = juce::jmax (hi, d[i]);
        }

        sample.peakMin[(size_t) p] = lo;
        sample.peakMax[(size_t) p] = hi;
        globalMax = juce::jmax (globalMax, juce::jmax (std::abs (lo), std::abs (hi)));
    }

    if (globalMax > 1.0e-6f)
    {
        for (int p = 0; p < SampleData::kPeakBuckets; ++p)
        {
            sample.peakMin[(size_t) p] = juce::jlimit (-1.0f, 1.0f, sample.peakMin[(size_t) p] / globalMax);
            sample.peakMax[(size_t) p] = juce::jlimit (-1.0f, 1.0f, sample.peakMax[(size_t) p] / globalMax);
        }
    }
}

/* ---- per-pad immutable snapshot (POD, double-buffered) --------------------- */

struct PadSnapshot
{
    char  name[32] = "PAD";
    char  fileName[128] = {};
    char  sampleRef[128] = {};
    int   synthType = 0;            // 0 kick, 1 snare, 2 hat, 3 perc
    float trimStart = 0.0f;
    float trimEnd = 1.0f;
    float padTuning = 0.0f;         // semitones
    float padDecay = 1.0f;          // 0.25 … 4 multiplier
    float padGainDb = 0.0f;
    float padPan = 0.0f;
    int   chokeGroup = 0;
    bool  reverse = false;
    float velocityCurve = 0.35f;    // 0 linear … 1 exponential
    float warpBpm = 0.0f;

    /* Per-pad elastic / NAM memory. When `elasticMemory` is set the pad plays
       with the stored values instead of the live global knobs: this is the
       "each pad remembers its own timestretch and NAM matrix mods" contract.
       Capture is explicit (Alt-click a pad) so pads that were never captured
       keep following the global rig. */
    bool  elasticMemory = false;
    float stretchRatio = 1.0f;      // 0.25 … 3.0 (base, before matrix)
    float formantSemis = 0.0f;      // -12 … +12 (base, before matrix)
    float punch = 65.0f;            // 0 … 100 (base, before matrix)
    int   matrixDest = 0;           // this pad's active NAM destination
    float matrixAmount = 35.0f;     // amount for the active destination
    float matrixAmounts[7] = { 35.0f, 35.0f, 35.0f, 35.0f, 35.0f, 35.0f, 35.0f };
    float pitchSemis = 0.0f;        // base tuning before matrix (pad tuning added live)
    float decayMs = 380.0f;         // ADSR decay before matrix (pad decay scales live)

    /* v1.7: where the main knobs stood when the pad got its own values. The pad
       follows how far they moved since (PadRig.h). refDecayMs 0 = not known. */
    float refTuning = 0.0f;
    float refStretch = 1.0f;
    float refFormant = 0.0f;
    float refPunch = 65.0f;
    float refDecayMs = 0.0f;
    int   refMatrixDest = 0;
    float refMatrixAmount = 35.0f;

    /* Per-pad ADSR (v1.3). These live in pad state rather than the host
       parameter tree so the frozen 15-parameter contract is preserved. A
       sampled pad defaults to full sustain so long samples play to their trim
       end; the generated factory voices keep sustain 0 (one-shot decay). */
    float envAttackMs = 0.8f;       // 0 … 2000
    float envSustain = 0.0f;        // 0 … 1 (set to 1 when a sample is loaded)
    float envReleaseMs = 5.0f;      // 1 … 4000

    /* v1.4.0: the pad owns its decay (decayMs) without capturing the rig.
       Set when a disk program's zone brings its own envelope with a sustain
       below full; cleared when another sample is loaded or the pad is cleared. */
    bool  ownDecay = false;

    /* Per-pad groove (v1.4.1, see Groove.h). Independent of elasticMemory:
       a pad can swing on its own without capturing its sound settings. */
    int   swingMode = 0;            // 0 follow global, 1 off (straight), 2 own
    float swingPct = 54.0f;         // 50 … 75, used when swingMode == 2
    int   nudgeTicks = 0;           // -12 … +12 ticks at 96 PPQ
    int   ppqMode = 0;              // 0 follow global, 1 on, 2 off

    /* v1.5.0: separate output, 0 = MAIN, 1 … 8 = OUT 2 … 9. */
    int   output = 0;

    /* One sound per pad: what the S-9 adds. An older project or program file has none of
       these; its pads stay past the S-9's DAC and mono, as they were. */
    bool  throughDac = false;       // the S-9's preamp, DAC and output level
    bool  throughBus = true;        // the MPC's drive, DAC, NAM and filter
    bool  stereo = false;
    float padCutoff = 20000.0f;
    float padReso = 0.0f;
    float velCut = 0.0f;
    float velLevel = 1.0f;
    int   rootNote = 60;
    int   loopStart = -1, loopEnd = -1, loopType = 0, dwellMs = 0;   // frames of the sample
    bool  keyOn = false;            // the pad plays one key of the KEYS instrument
    int   keyNote = 60;

    /* The ANVIL page: Anvil's sound controls on this pad (AnvilStrip.h). Off = untouched. */
    AnvilSettings anvil;

    float matrixAmountForDest (int dest) const noexcept
    {
        return matrixAmounts[(size_t) juce::jlimit (0, 6, dest)];
    }


    int   markerCount = 0;
    struct Marker { float position = 0.0f; float targetTime = 0.0f; };
    Marker markers[kMaxMarkers];

    bool  missing = false;

    juce::String nameString() const { return juce::String::fromUTF8 (name); }

    void setName (const juce::String& s)
    {
        const auto utf8 = s.substring (0, 31).toUTF8();
        std::memset (name, 0, sizeof (name));
        std::memcpy (name, utf8.getAddress(),
                     (size_t) juce::jmin (31, (int) utf8.sizeInBytes()));
    }

    static void setText (char* target, size_t capacity, const juce::String& value)
    {
        const auto utf8 = value.substring (0, (int) capacity - 1).toUTF8();
        std::memset (target, 0, capacity);
        std::memcpy (target, utf8.getAddress(),
                     (size_t) juce::jmin ((int) capacity - 1, (int) utf8.sizeInBytes()));
    }
};

/* Double-buffered so the audio thread never takes a lock: mutate() copies the
   active buffer, edits the copy, then publishes it with one atomic store. */
class PadStateStore
{
public:
    PadStateStore() { initDefaults(); }

    const PadSnapshot& read (int slot) const noexcept
    {
        return buffers[(size_t) index.load (std::memory_order_acquire)][(size_t) juce::jlimit (0, kNumSlots - 1, slot)];
    }

    template <typename Fn>
    void mutate (int slot, Fn&& fn)
    {
        slot = juce::jlimit (0, kNumSlots - 1, slot);
        const int current = index.load (std::memory_order_relaxed);
        const int next = 1 - current;

        buffers[(size_t) next] = buffers[(size_t) current];
        fn (buffers[(size_t) next][(size_t) slot]);
        index.store (next, std::memory_order_release);
    }

    void publishAll (const std::array<PadSnapshot, kNumSlots>& source)
    {
        const int current = index.load (std::memory_order_relaxed);
        const int next = 1 - current;
        buffers[(size_t) next] = source;
        index.store (next, std::memory_order_release);
    }

    std::array<PadSnapshot, kNumSlots> copyAll() const
    {
        const int current = index.load (std::memory_order_acquire);
        return buffers[(size_t) current];
    }

    void resetToDefaults()
    {
        std::array<PadSnapshot, kNumSlots> fresh;
        initDefaults (fresh);
        publishAll (fresh);
    }

    static const char* defaultName (int pad)
    {
        static const char* const names[kNumPads] =
        {
            "KICK 1", "KICK 2", "SUB BASS", "808 LOW",
            "FAT SNARE", "RIMSHOT", "CLAP 60", "CRACK",
            "CLOSED HH", "OPEN HH", "PEDAL HAT", "SHAKER",
            "LOW TOM", "MID TOM", "HI TOM", "CRASH"
        };
        return names[juce::jlimit (0, kNumPads - 1, pad)];
    }

    static int defaultSynthType (int pad)
    {
        if (pad < 4)  return 0; // kick family
        if (pad < 8)  return 1; // snare family
        if (pad < 12) return 2; // hat family
        return 3;               // toms / crash
    }

    static int defaultChokeGroup (int pad)
    {
        return (pad == 8 || pad == 9 || pad == 10) ? 1 : 0;
    }

private:
    void initDefaults()
    {
        for (int i = 0; i < 2; ++i)
        {
            buffers[(size_t) i] = {};
            initDefaults (buffers[(size_t) i]);
        }
    }

public:
    static float kitTune (int pad)
    {
        static const float tune[kNumPads] = { 0.0f, 2.0f, -12.0f, -5.0f, 0.0f, 5.0f, 0.0f, 3.0f,
                                              0.0f, 0.0f, -2.0f, 4.0f, -3.0f, 0.0f, 3.0f, 7.0f };
        return tune[pad % kNumPads];
    }

    static float kitPan (int pad)
    {
        static const float pan[kNumPads] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -0.2f, 0.1f, -0.1f,
                                             0.25f, -0.25f, 0.15f, -0.3f, -0.35f, 0.0f, 0.35f, 0.25f };
        return pan[pad % kNumPads];
    }

    /* The first sound on a pad of the built-in kit: that drum's tuning and pan are not the sound's.
       Settings the user turned stay. Call before the pad gets its sampleRef. */
    static void leaveKit (PadSnapshot& p, int slot)
    {
        if (p.sampleRef[0] != 0)
            return;
        if (p.padTuning == kitTune (slot)) p.padTuning = 0.0f;
        if (p.padPan == kitPan (slot)) p.padPan = 0.0f;
    }

private:
    static void initDefaults (std::array<PadSnapshot, kNumSlots>& target)
    {
        for (int slot = 0; slot < kNumSlots; ++slot)
        {
            auto& p = target[(size_t) slot];
            p = PadSnapshot {};
            const int pad = slot % kNumPads;
            p.setName (defaultName (pad));
            p.synthType = defaultSynthType (pad);
            p.chokeGroup = defaultChokeGroup (pad);

            // A touch of per-pad character, matching the prototype's kit balance.
            static const float decayMul[kNumPads] =
                { 1.0f, 0.9f, 1.6f, 1.9f, 1.0f, 0.55f, 0.75f, 0.6f,
                  0.35f, 0.8f, 0.3f, 0.45f, 0.9f, 0.8f, 0.7f, 1.4f };

            p.padDecay = decayMul[pad];
            p.padTuning = kitTune (pad);
            p.padPan = kitPan (pad);
            p.trimEnd = 1.0f;
            p.throughDac = true;
            p.keyNote = 60 + pad;
        }
    }

    std::array<std::array<PadSnapshot, kNumSlots>, 2> buffers {};
    std::atomic<int> index { 0 };
};

/* ---- append-only sample arena --------------------------------------------- */

class SampleArena
{
public:
    static constexpr size_t kMaxEntries = 1024;
    static constexpr size_t kMaxTotalBytes = (size_t) 1024 * 1024 * 1024; // 1 GB

    SampleArena()
    {
        for (auto& slot : slots)
            slot.store (nullptr, std::memory_order_relaxed);
    }

    const SampleData* get (int slot) const noexcept
    {
        if (slot < 0 || slot >= (int) slots.size())
            return nullptr;
        return slots[(size_t) slot].load (std::memory_order_acquire);
    }

    /* Message thread only. Entries are never freed until the processor dies. */
    const SampleData* install (int slot, std::unique_ptr<SampleData> sample)
    {
        if (slot < 0 || slot >= (int) slots.size() || sample == nullptr)
            return nullptr;

        const size_t bytes = (size_t) juce::jmax (1, sample->numSamples()) * sizeof (float) * (sample->hasSides() ? 3 : 1);

        if (arena.size() >= kMaxEntries || totalBytes + bytes > kMaxTotalBytes)
            return nullptr;

        auto* raw = sample.get();
        arena.push_back (std::move (sample));
        totalBytes += bytes;
        slots[(size_t) slot].store (raw, std::memory_order_release);
        return raw;
    }

    /* Share an installed sample with another slot (COPY PROGRAM). */
    void alias (int slot, const SampleData* sample)
    {
        if (slot >= 0 && slot < (int) slots.size())
            slots[(size_t) slot].store (sample, std::memory_order_release);
    }

    void clear (int slot)
    {
        if (slot >= 0 && slot < (int) slots.size())
            slots[(size_t) slot].store (nullptr, std::memory_order_release);
    }

    void clearAll()
    {
        for (auto& slot : slots)
            slot.store (nullptr, std::memory_order_release);
    }

    int installedCount() const noexcept
    {
        int n = 0;
        for (const auto& slot : slots)
            if (slot.load (std::memory_order_relaxed) != nullptr)
                ++n;
        return n;
    }

private:
    std::array<std::atomic<const SampleData*>, kNumSlots> slots {};
    std::vector<std::unique_ptr<SampleData>> arena; // message thread only
    size_t totalBytes = 0;
};
} // namespace mpc
