#pragma once

#include <juce_core/juce_core.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include "Params.h"
#include "Groove.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

/* =============================================================================
   CLASSIC SEQ (v1.5.0): the old MPC architecture, programs apart from
   sequences.

   Program   a 64-pad kit (4 banks x 16). Four programs live in the plugin.
   Sequence  1-99 bars, its own time signature, tempo and loop, 16 tracks.
   Track     notes plus a program. Swap the program, keep the notes.
   Song      a chain of sequences, each with a repeat count.

   Notes are stored where they were played or entered (96 PPQ, the MPC60 /
   MPC3000 resolution). TIMING CORRECT and swing are applied while playing, so
   they can be changed or undone at any time. APPLY bakes them into the notes.

   This header is pure (no processor state) so the tests can drive it.
   ============================================================================= */

namespace mpc::seq
{
static constexpr int kPpq          = kMpcPpq;   // 96
static constexpr int kMaxSequences = 64;
static constexpr int kTracks       = 16;
static constexpr int kMaxBars      = 99;
static constexpr int kMaxSongSteps = 99;
static constexpr int kMaxEvents    = 8192;      // per track
static constexpr int kPadsPerProgram = kNumPads * kNumBanks;   // 64
static constexpr double kLookBeats = 0.5;       // scan-ahead, room for early moves

enum NoteValue { NvOff = 0, Nv8 = 1, Nv8T = 2, Nv16 = 3, Nv16T = 4, Nv32 = 5, Nv32T = 6 };

inline int noteValueTicks (int nv) noexcept
{
    switch (nv)
    {
        case Nv8:   return 48;
        case Nv8T:  return 32;
        case Nv16:  return 24;
        case Nv16T: return 16;
        case Nv32:  return 12;
        case Nv32T: return 8;
        default:    return 1;
    }
}

/* The machines only swing straight 8ths and 16ths. */
inline bool noteValueSwings (int nv) noexcept { return nv == Nv8 || nv == Nv16; }

inline const char* noteValueName (int nv) noexcept
{
    static const char* const names[] = { "OFF", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T" };
    return names[juce::jlimit (0, 6, nv)];
}

/* 16 LEVELS variation stored on a note. */
enum VarType { VarNone = -1, VarTune = 0, VarDecay = 1, VarFilter = 2 };

struct Event
{
    int   tick = 0;          // where it was played / entered, 0 … length-1
    int   pad = 0;           // 0 … 63 inside the track's program
    int   vel = 100;         // 1 … 127
    float velFine = 0.0f;    // the same velocity unrounded (0 … 127); counts only while it still rounds to vel
    int   dur = 0;           // ticks; 0 = one-shot (no note-off)
    int   prob = 100;        // % chance to play
    int   nudge = 0;         // ticks, -48 … +48
    int   roll = 0;          // 0 off, else 2 … 8 hits across the note
    int   flam = 0;          // 0 off, else grace hit this many ticks earlier
    bool  accent = false;
    int   varType = VarNone;
    float varValue = 0.0f;   // semitones / decay x / filter Hz

    float velocity127() const
    {
        const int v = juce::jlimit (1, 127, vel);
        return velFine > 0.0f && (int) std::lround (velFine) == v ? velFine : (float) v;
    }
};

struct TimingCorrect
{
    bool  follow = true;      // use the global GROOVE (grid, SWING knob, pad groove)
    int   noteValue = Nv16;
    float swing = 50.0f;      // 50 … 75
    int   shift = 0;          // ticks, -24 … +24 (SHIFT TIMING)
    int   strength = 100;     // %
    int   window = 100;       // % of half a step that gets caught
};

struct Track
{
    juce::String name;
    int  program = 0;         // 0 … kNumPrograms-1
    int  level = 100;         // velocity %, 0 … 200
    TimingCorrect tc;
    int  humanTime = 0;       // ± ticks
    int  humanVel = 0;        // ± %
    int  accentAmt = 25;      // % added on accented notes
    std::vector<Event> events;

    void sortEvents()
    {
        std::stable_sort (events.begin(), events.end(),
                          [] (const Event& a, const Event& b) { return a.tick < b.tick; });
    }
};

struct Sequence
{
    juce::String name;
    int    bars = 2;
    int    num = 4;
    int    den = 4;
    double tempo = 90.0;
    bool   loop = true;
    std::array<Track, kTracks> tracks;

    int    barTicks() const noexcept    { return juce::jmax (1, num) * (kPpq * 4 / juce::jmax (1, den)); }
    int    lengthTicks() const noexcept { return juce::jlimit (1, kMaxBars, bars) * barTicks(); }
    double lengthBeats() const noexcept { return (double) lengthTicks() / (double) kPpq; }

    int eventCount() const noexcept
    {
        int n = 0;
        for (const auto& t : tracks)
            n += (int) t.events.size();
        return n;
    }
};

struct SongStep { int seq = 0; int reps = 1; };

struct Model
{
    std::array<Sequence, kMaxSequences> seqs;
    std::vector<SongStep> song;
    bool songLoop = true;
    std::array<juce::String, kNumPrograms> programNames;

    Model()
    {
        for (int i = 0; i < kMaxSequences; ++i)
            initSequence (seqs[(size_t) i], i);

        for (int p = 0; p < kNumPrograms; ++p)
            programNames[(size_t) p] = "PROGRAM " + juce::String (p + 1);
    }

    static void initSequence (Sequence& s, int index)
    {
        s = Sequence {};
        s.name = "SEQUENCE " + juce::String (index + 1).paddedLeft ('0', 2);

        for (int t = 0; t < kTracks; ++t)
            s.tracks[(size_t) t].name = "TRACK " + juce::String (t + 1).paddedLeft ('0', 2);
    }
};

/* ---- deterministic randomness (probability, humanize) --------------------- */

inline uint32_t hash32 (uint32_t a, uint32_t b, uint32_t c, uint32_t d) noexcept
{
    uint32_t h = 0x9e3779b9u ^ a;
    for (const uint32_t v : { b, c, d })
    {
        h ^= v + 0x7f4a7c15u + (h << 6) + (h >> 2);
        h *= 0x85ebca6bu;
        h ^= h >> 13;
    }
    h *= 0xc2b2ae35u;
    h ^= h >> 16;
    return h;
}

inline float rand01 (uint32_t h) noexcept       { return (float) (h & 0xffffff) / (float) 0x1000000; }
inline float randBipolar (uint32_t h) noexcept  { return rand01 (h) * 2.0f - 1.0f; }

/* ---- TIMING CORRECT + swing ------------------------------------------------ */

struct PlayContext
{
    float          globalSwing = 50.0f;   // the SWING knob
    GrooveSettings groove;                // the GROOVE page
};

/* Where a note plays, in ticks from the start of its sequence. `swung` says
   it took a swing (for the GROOVE accent). One swing system: FOLLOW uses the
   exact maths the DAW-MIDI groove uses, OWN is the MPC TIMING CORRECT page. */
inline double correctedTick (const Event& e, const TimingCorrect& tc, const PlayContext& ctx,
                             const PadGroove& pg, bool& swung) noexcept
{
    swung = false;
    double t = (double) e.tick;

    if (tc.follow)
    {
        const auto r = grooveOffset (t / kPpq, ctx.globalSwing, ctx.groove, pg, kLookBeats);
        t += r.offsetBeats * kPpq;
        swung = r.swung;
    }
    else
    {
        if (tc.noteValue != NvOff)
        {
            const int step = noteValueTicks (tc.noteValue);
            const double index = std::round (t / step);
            const double grid = index * step;
            const double catchTicks = step * 0.5 * juce::jlimit (0, 100, tc.window) / 100.0;

            if (std::abs (grid - t) <= catchTicks + 1.0e-9)
            {
                double target = grid;
                const bool odd = (((long long) index % 2) + 2) % 2 == 1;

                if (odd && noteValueSwings (tc.noteValue) && tc.swing > 50.0f)
                {
                    target += (juce::jlimit (50.0f, 75.0f, tc.swing) - 50.0f) / 100.0 * (2.0 * step);
                    swung = true;
                }

                t += (target - t) * juce::jlimit (0, 100, tc.strength) / 100.0;
            }
        }

        t += juce::jlimit (-24, 24, tc.shift);
        t += juce::jlimit (-12, 12, pg.nudgeTicks);
    }

    t += juce::jlimit (-48, 48, e.nudge);
    return t;
}

/* ---- hits -------------------------------------------------------------------
   One playable hit after TIMING CORRECT, swing, humanize, probability, rolls
   and flams. `tick` is relative to the start of the pass it belongs to. */
struct Hit
{
    double tick = 0.0;
    int    track = 0;
    int    program = 0;
    int    pad = 0;          // 0 … 63 inside the program
    float  velocity = 1.0f;  // 0 … 1
    double durTicks = 0.0;   // 0 = one-shot
    int    varType = VarNone;
    float  varValue = 0.0f;
};

struct AudibleTracks
{
    uint32_t muteMask = 0;
    uint32_t soloMask = 0;

    bool audible (int t) const noexcept
    {
        const uint32_t bit = 1u << (uint32_t) t;
        return soloMask != 0 ? (soloMask & bit) != 0 : (muteMask & bit) == 0;
    }
};

/* Hits for one note. `pass` seeds the per-pass randomness. */
template <typename Emit>
void expandEvent (const Event& e, int eventIndex, int trackIndex, const Track& tr, uint32_t seed,
                  const PlayContext& ctx, const PadGroove& pg, bool randomise, Emit&& emit)
{
    if (randomise && e.prob < 100)
        if (rand01 (hash32 (seed, (uint32_t) trackIndex, (uint32_t) eventIndex, 1u)) * 100.0f >= (float) e.prob)
            return;

    bool swung = false;
    double t = correctedTick (e, tr.tc, ctx, pg, swung);

    float vel = e.velocity127() / 127.0f;
    vel *= (float) juce::jlimit (0, 200, tr.level) / 100.0f;

    if (e.accent)
        vel *= 1.0f + (float) juce::jlimit (0, 100, tr.accentAmt) / 100.0f;

    if (tr.tc.follow)
        vel = accentVelocity (vel, swung, ctx.groove.accentPct);

    if (randomise)
    {
        if (tr.humanTime > 0)
            t += randBipolar (hash32 (seed, (uint32_t) trackIndex, (uint32_t) eventIndex, 2u))
                 * (float) juce::jlimit (0, 24, tr.humanTime);

        if (tr.humanVel > 0)
            vel *= 1.0f + randBipolar (hash32 (seed, (uint32_t) trackIndex, (uint32_t) eventIndex, 3u))
                          * (float) juce::jlimit (0, 50, tr.humanVel) / 100.0f;
    }

    vel = juce::jlimit (0.01f, 1.0f, vel);

    Hit h;
    h.track = trackIndex;
    h.program = tr.program;
    h.pad = juce::jlimit (0, kPadsPerProgram - 1, e.pad);
    h.varType = e.varType;
    h.varValue = e.varValue;

    if (e.flam > 0)
    {
        Hit grace = h;
        grace.tick = t - juce::jlimit (1, 24, e.flam);
        grace.velocity = vel * 0.6f;
        grace.durTicks = 0.0;
        emit (grace);
    }

    const int roll = e.roll >= 2 ? juce::jmin (8, e.roll) : 1;

    if (roll > 1)
    {
        const double span = e.dur > 0 ? (double) e.dur : 24.0;
        const double each = span / roll;

        for (int k = 0; k < roll; ++k)
        {
            Hit r = h;
            r.tick = t + k * each;
            // Rolls build: 70 % up to the full hit.
            r.velocity = vel * (0.7f + 0.3f * (float) (k + 1) / (float) roll);
            r.durTicks = 0.0;
            emit (r);
        }
        return;
    }

    h.tick = t;
    h.velocity = vel;
    h.durTicks = (double) juce::jmax (0, e.dur);
    emit (h);
}

/* Every hit of `s` whose stored tick lies in [fromTick, toTick). */
template <typename PadGrooveFn, typename Emit>
void collectHits (const Sequence& s, double fromTick, double toTick, uint32_t seed,
                  const PlayContext& ctx, const AudibleTracks& audible,
                  PadGrooveFn&& padGroove, Emit&& emit)
{
    for (int ti = 0; ti < kTracks; ++ti)
    {
        if (! audible.audible (ti))
            continue;

        const auto& tr = s.tracks[(size_t) ti];
        const auto& ev = tr.events;

        auto it = std::lower_bound (ev.begin(), ev.end(), fromTick,
                                    [] (const Event& e, double v) { return (double) e.tick < v; });

        for (; it != ev.end() && (double) it->tick < toTick; ++it)
            expandEvent (*it, (int) (it - ev.begin()), ti, tr, seed, ctx,
                         padGroove (tr.program, it->pad), true, emit);
    }
}

/* ---- song / sequence position -------------------------------------------- */

struct Locate
{
    bool   valid = false;
    int    seq = 0;
    double passStart = 0.0;   // host beats where this pass of `seq` began
    double passEnd = 0.0;
    int    songStep = -1;
    int    rep = 0;
};

inline double songLengthBeats (const Model& m)
{
    double total = 0.0;
    for (const auto& st : m.song)
        total += m.seqs[(size_t) juce::jlimit (0, kMaxSequences - 1, st.seq)].lengthBeats()
                 * juce::jlimit (1, 99, st.reps);
    return total;
}

inline Locate locateSong (const Model& m, double ppq)
{
    Locate l;
    const double total = songLengthBeats (m);

    if (m.song.empty() || total <= 0.0 || ppq < 0.0)
        return l;

    double base = 0.0;

    if (ppq >= total)
    {
        if (! m.songLoop)
            return l;

        base = std::floor (ppq / total) * total;
    }

    double at = base;

    for (int i = 0; i < (int) m.song.size(); ++i)
    {
        const auto& st = m.song[(size_t) i];
        const int seq = juce::jlimit (0, kMaxSequences - 1, st.seq);
        const double len = m.seqs[(size_t) seq].lengthBeats();

        for (int r = 0; r < juce::jlimit (1, 99, st.reps); ++r)
        {
            if (ppq < at + len - 1.0e-9)
            {
                l.valid = true;
                l.seq = seq;
                l.passStart = at;
                l.passEnd = at + len;
                l.songStep = i;
                l.rep = r;
                return l;
            }
            at += len;
        }
    }

    return l;
}

/* ---- the audio-thread player ----------------------------------------------
   Follows a host position in beats. Sequence mode keeps the current sequence
   and the beat its pass grid started on; a new sequence request waits for the
   end of the pass (NEXT SEQ). Song mode is a pure function of the position. */
class Player
{
public:
    void start (const Model& m, double ppq, int requestedSeq, bool songMode)
    {
        juce::ignoreUnused (m);
        curSeq = juce::jlimit (0, kMaxSequences - 1, requestedSeq);
        juce::ignoreUnused (songMode);
        segStart = 0.0;
        prevSeq = -1;
        switchAt = -1.0;
        scanned = ppq;
    }

    /* Host jumped: keep the sequence, re-align its pass grid to bar 1. */
    void relocate (double ppq)
    {
        if (ppq < segStart)
            segStart = 0.0;

        prevSeq = -1;
        switchAt = -1.0;
        scanned = ppq;
    }

    void setStopped (int requestedSeq)
    {
        curSeq = juce::jlimit (0, kMaxSequences - 1, requestedSeq);
        segStart = 0.0;
        prevSeq = -1;
        switchAt = -1.0;
    }

    Locate locate (const Model& m, double ppq, bool songMode) const
    {
        if (songMode)
            return locateSong (m, ppq);

        int seq = curSeq;
        double start = segStart;

        if (prevSeq >= 0 && ppq < switchAt)
        {
            seq = prevSeq;
            start = prevSegStart;
        }

        Locate l;
        const auto& s = m.seqs[(size_t) seq];
        const double len = s.lengthBeats();
        const double rel = ppq - start;

        if (rel < 0.0)
            return l;

        const double passIndex = std::floor (rel / len);

        if (! s.loop && passIndex >= 1.0)
            return l;

        l.valid = true;
        l.seq = seq;
        l.passStart = start + passIndex * len;
        l.passEnd = l.passStart + len;
        return l;
    }

    /* Emit every hit stored in [scanned, to). Hits carry host-beat times. */
    template <typename PadGrooveFn, typename Emit>
    void advance (const Model& m, double to, int requestedSeq, bool songMode,
                  const PlayContext& ctx, const AudibleTracks& audible,
                  PadGrooveFn&& padGroove, Emit&& emit)
    {
        double a = scanned;
        int guard = 0;

        while (a < to - 1.0e-9 && ++guard < 512)
        {
            Locate l;

            if (songMode)
            {
                l = locateSong (m, a);
            }
            else
            {
                const auto& s = m.seqs[(size_t) curSeq];
                const double len = s.lengthBeats();
                const double passIndex = std::floor ((a - segStart) / len + 1.0e-9);
                l.valid = s.loop || passIndex < 1.0;
                l.seq = curSeq;
                l.passStart = segStart + passIndex * len;
                l.passEnd = l.passStart + len;

                // Stopped at the end of a one-shot sequence: wait for the next request.
                if (! l.valid)
                {
                    if (requestedSeq != curSeq)
                    {
                        prevSeq = curSeq; prevSegStart = segStart;
                        switchAt = a;
                        curSeq = juce::jlimit (0, kMaxSequences - 1, requestedSeq);
                        segStart = a;
                        continue;
                    }
                    break;
                }
            }

            if (! l.valid)
                break;

            const double end = juce::jmin (to, l.passEnd);
            const auto& s = m.seqs[(size_t) l.seq];
            const uint32_t seed = (uint32_t) l.seq * 7919u
                                + (uint32_t) (int64_t) std::llround (l.passStart * 16.0);

            collectHits (s, (a - l.passStart) * kPpq, (end - l.passStart) * kPpq, seed, ctx, audible,
                         padGroove,
                         [&] (const Hit& h)
                         {
                             Hit out = h;
                             out.tick = l.passStart * kPpq + h.tick;   // absolute host ticks
                             emit (out);
                         });

            a = end;

            if (! songMode && end >= l.passEnd - 1.0e-9 && requestedSeq != curSeq)
            {
                prevSeq = curSeq;
                prevSegStart = segStart;
                switchAt = l.passEnd;
                curSeq = juce::jlimit (0, kMaxSequences - 1, requestedSeq);
                segStart = l.passEnd;
            }
        }

        scanned = juce::jmax (scanned, to);
    }

    int  currentSeq() const noexcept { return curSeq; }
    double scannedTo() const noexcept { return scanned; }

private:
    int    curSeq = 0;
    double segStart = 0.0;
    int    prevSeq = -1;
    double prevSegStart = 0.0;
    double switchAt = -1.0;
    double scanned = 0.0;
};

/* ---- editing helpers -------------------------------------------------------- */

inline int findEvent (const Track& tr, int tick, int pad)
{
    for (int i = 0; i < (int) tr.events.size(); ++i)
        if (tr.events[(size_t) i].tick == tick && tr.events[(size_t) i].pad == pad)
            return i;
    return -1;
}

/* Keep notes inside a new length (shorter bars drop the tail). */
inline void clampToLength (Sequence& s)
{
    const int len = s.lengthTicks();
    for (auto& t : s.tracks)
        t.events.erase (std::remove_if (t.events.begin(), t.events.end(),
                                        [len] (const Event& e) { return e.tick < 0 || e.tick >= len; }),
                        t.events.end());
}

/* Bake TIMING CORRECT / swing into the stored ticks (APPLY). Probability and
   humanize stay live. The track's own TC is switched off afterwards so the
   notes do not move twice. */
template <typename PadGrooveFn>
void bakeTiming (Sequence& s, int trackIndex, const PlayContext& ctx, PadGrooveFn&& padGroove)
{
    auto& tr = s.tracks[(size_t) juce::jlimit (0, kTracks - 1, trackIndex)];
    const int len = s.lengthTicks();

    for (auto& e : tr.events)
    {
        bool swung = false;
        auto copy = e;
        copy.nudge = 0;
        const double t = correctedTick (copy, tr.tc, ctx, padGroove (tr.program, e.pad), swung);
        int nt = (int) std::lround (t);
        nt = ((nt % len) + len) % len;
        e.tick = nt;
    }

    tr.tc.follow = false;
    tr.tc.noteValue = NvOff;
    tr.tc.shift = 0;
    tr.sortEvents();
}

/* Bars: copy [from, from+count) to `to` (insert = shift the rest right). */
inline void copyBars (Sequence& s, int fromBar, int count, int toBar, bool insert, int copies = 1)
{
    const int bt = s.barTicks();
    fromBar = juce::jlimit (0, s.bars - 1, fromBar);
    count = juce::jlimit (1, s.bars - fromBar, count);
    copies = juce::jlimit (1, kMaxBars, copies);

    std::array<std::vector<Event>, kTracks> chunk;
    for (int t = 0; t < kTracks; ++t)
        for (const auto& e : s.tracks[(size_t) t].events)
            if (e.tick >= fromBar * bt && e.tick < (fromBar + count) * bt)
                chunk[(size_t) t].push_back (e);

    const int span = count * copies;

    if (insert)
    {
        s.bars = juce::jmin (kMaxBars, s.bars + span);
        for (auto& t : s.tracks)
            for (auto& e : t.events)
                if (e.tick >= toBar * bt)
                    e.tick += span * bt;
    }
    else
    {
        s.bars = juce::jmin (kMaxBars, juce::jmax (s.bars, toBar + span));
        for (auto& t : s.tracks)
            t.events.erase (std::remove_if (t.events.begin(), t.events.end(),
                                            [&] (const Event& e)
                                            { return e.tick >= toBar * bt && e.tick < (toBar + span) * bt; }),
                            t.events.end());
    }

    for (int c = 0; c < copies; ++c)
        for (int t = 0; t < kTracks; ++t)
            for (auto e : chunk[(size_t) t])
            {
                e.tick = e.tick - fromBar * bt + (toBar + c * count) * bt;
                s.tracks[(size_t) t].events.push_back (e);
            }

    clampToLength (s);
    for (auto& t : s.tracks)
        t.sortEvents();
}

inline void deleteBars (Sequence& s, int fromBar, int count)
{
    const int bt = s.barTicks();
    fromBar = juce::jlimit (0, s.bars - 1, fromBar);
    count = juce::jlimit (1, s.bars - fromBar, count);

    if (count >= s.bars)
    {
        for (auto& t : s.tracks)
            t.events.clear();
        return;
    }

    for (auto& t : s.tracks)
    {
        t.events.erase (std::remove_if (t.events.begin(), t.events.end(),
                                        [&] (const Event& e)
                                        { return e.tick >= fromBar * bt && e.tick < (fromBar + count) * bt; }),
                        t.events.end());
        for (auto& e : t.events)
            if (e.tick >= (fromBar + count) * bt)
                e.tick -= count * bt;
    }

    s.bars -= count;
}

inline void doubleSequence (Sequence& s)
{
    if (s.bars * 2 > kMaxBars)
        return;
    copyBars (s, 0, s.bars, s.bars, false);
}

inline void halveSequence (Sequence& s)
{
    if (s.bars < 2)
        return;
    s.bars /= 2;
    clampToLength (s);
}

/* ---- JSON ------------------------------------------------------------------ */

inline juce::var eventToVar (const Event& e)
{
    juce::Array<juce::var> a { e.tick, e.pad, e.vel, e.dur, e.prob, e.nudge, e.roll, e.flam,
                               e.accent ? 1 : 0, e.varType, (double) e.varValue };
    if (e.velocity127() != (float) e.vel)
        a.add ((double) e.velFine);      // 12th value, only when there is something to keep
    return a;
}

inline Event eventFromVar (const juce::var& v)
{
    Event e;
    if (const auto* a = v.getArray())
    {
        auto at = [a] (int i, double d) { return i < a->size() ? (double) a->getReference (i) : d; };
        e.tick = (int) at (0, 0);
        e.pad = juce::jlimit (0, kPadsPerProgram - 1, (int) at (1, 0));
        e.vel = juce::jlimit (1, 127, (int) at (2, 100));
        e.dur = juce::jlimit (0, kPpq * 4 * kMaxBars, (int) at (3, 0));
        e.prob = juce::jlimit (0, 100, (int) at (4, 100));
        e.nudge = juce::jlimit (-48, 48, (int) at (5, 0));
        e.roll = juce::jlimit (0, 8, (int) at (6, 0));
        e.flam = juce::jlimit (0, 24, (int) at (7, 0));
        e.accent = at (8, 0) != 0.0;
        e.varType = juce::jlimit (-1, 2, (int) at (9, -1));
        e.varValue = (float) at (10, 0.0);
        e.velFine = (float) juce::jlimit (0.0, 127.0, at (11, 0.0));
    }
    return e;
}

inline juce::var tcToVar (const TimingCorrect& tc)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("follow", tc.follow);
    o->setProperty ("noteValue", tc.noteValue);
    o->setProperty ("swing", tc.swing);
    o->setProperty ("shift", tc.shift);
    o->setProperty ("strength", tc.strength);
    o->setProperty ("window", tc.window);
    return juce::var (o);
}

inline void tcFromVar (const juce::var& v, TimingCorrect& tc)
{
    if (! v.isObject())
        return;
    tc.follow = (bool) v.getProperty ("follow", tc.follow);
    tc.noteValue = juce::jlimit (0, 6, (int) v.getProperty ("noteValue", tc.noteValue));
    tc.swing = juce::jlimit (50.0f, 75.0f, (float) (double) v.getProperty ("swing", (double) tc.swing));
    tc.shift = juce::jlimit (-24, 24, (int) v.getProperty ("shift", tc.shift));
    tc.strength = juce::jlimit (0, 100, (int) v.getProperty ("strength", tc.strength));
    tc.window = juce::jlimit (0, 100, (int) v.getProperty ("window", tc.window));
}

inline juce::var trackToVar (const Track& t, bool withEvents)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("name", t.name);
    o->setProperty ("program", t.program);
    o->setProperty ("level", t.level);
    o->setProperty ("tc", tcToVar (t.tc));
    o->setProperty ("humanTime", t.humanTime);
    o->setProperty ("humanVel", t.humanVel);
    o->setProperty ("accentAmt", t.accentAmt);
    o->setProperty ("count", (int) t.events.size());

    if (withEvents)
    {
        juce::Array<juce::var> ev;
        ev.ensureStorageAllocated ((int) t.events.size());
        for (const auto& e : t.events)
            ev.add (eventToVar (e));
        o->setProperty ("events", ev);
    }
    return juce::var (o);
}

inline void trackFromVar (const juce::var& v, Track& t, bool withEvents)
{
    if (! v.isObject())
        return;
    t.name = v.getProperty ("name", t.name).toString().substring (0, 24);
    t.program = juce::jlimit (0, kS9Program, (int) v.getProperty ("program", t.program));   // kS9Program: the S-9 engine
    t.level = juce::jlimit (0, 200, (int) v.getProperty ("level", t.level));
    tcFromVar (v.getProperty ("tc", {}), t.tc);
    t.humanTime = juce::jlimit (0, 24, (int) v.getProperty ("humanTime", t.humanTime));
    t.humanVel = juce::jlimit (0, 50, (int) v.getProperty ("humanVel", t.humanVel));
    t.accentAmt = juce::jlimit (0, 100, (int) v.getProperty ("accentAmt", t.accentAmt));

    if (withEvents)
    {
        t.events.clear();
        if (const auto* a = v.getProperty ("events", {}).getArray())
            for (const auto& e : *a)
                if ((int) t.events.size() < kMaxEvents)
                    t.events.push_back (eventFromVar (e));
        t.sortEvents();
    }
}

inline juce::var sequenceToVar (const Sequence& s, bool withEvents)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("name", s.name);
    o->setProperty ("bars", s.bars);
    o->setProperty ("num", s.num);
    o->setProperty ("den", s.den);
    o->setProperty ("tempo", s.tempo);
    o->setProperty ("loop", s.loop);
    o->setProperty ("length", s.lengthTicks());
    o->setProperty ("barTicks", s.barTicks());

    juce::Array<juce::var> tr;
    for (const auto& t : s.tracks)
        tr.add (trackToVar (t, withEvents));
    o->setProperty ("tracks", tr);
    return juce::var (o);
}

inline void sequenceFromVar (const juce::var& v, Sequence& s)
{
    if (! v.isObject())
        return;
    s.name = v.getProperty ("name", s.name).toString().substring (0, 24);
    s.bars = juce::jlimit (1, kMaxBars, (int) v.getProperty ("bars", s.bars));
    s.num = juce::jlimit (1, 16, (int) v.getProperty ("num", s.num));
    const int den = (int) v.getProperty ("den", s.den);
    s.den = (den == 2 || den == 8 || den == 16) ? den : 4;
    s.tempo = juce::jlimit (30.0, 300.0, (double) v.getProperty ("tempo", s.tempo));
    s.loop = (bool) v.getProperty ("loop", s.loop);

    if (const auto* a = v.getProperty ("tracks", {}).getArray())
        for (int t = 0; t < kTracks && t < a->size(); ++t)
            trackFromVar (a->getReference (t), s.tracks[(size_t) t], true);

    clampToLength (s);
}

inline juce::var modelToVar (const Model& m)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("format", 1);

    juce::Array<juce::var> seqs;
    for (int i = 0; i < kMaxSequences; ++i)
    {
        const auto& s = m.seqs[(size_t) i];
        Sequence fresh;
        Model::initSequence (fresh, i);

        // Only store sequences that differ from a blank one.
        const bool blank = s.eventCount() == 0 && s.bars == fresh.bars && s.num == fresh.num
                        && s.den == fresh.den && std::abs (s.tempo - fresh.tempo) < 1.0e-6
                        && s.loop == fresh.loop && s.name == fresh.name;
        bool tracksDefault = true;
        for (int t = 0; t < kTracks && tracksDefault; ++t)
        {
            const auto& a = s.tracks[(size_t) t];
            const auto& b = fresh.tracks[(size_t) t];
            tracksDefault = a.name == b.name && a.program == b.program && a.level == b.level
                         && a.tc.follow == b.tc.follow && a.tc.noteValue == b.tc.noteValue
                         && a.humanTime == 0 && a.humanVel == 0 && a.accentAmt == b.accentAmt;
        }

        if (blank && tracksDefault)
            continue;

        auto v = sequenceToVar (s, true);
        v.getDynamicObject()->setProperty ("index", i);
        seqs.add (v);
    }
    o->setProperty ("seqs", seqs);

    juce::Array<juce::var> song;
    for (const auto& st : m.song)
        song.add (juce::Array<juce::var> { st.seq, st.reps });
    o->setProperty ("song", song);
    o->setProperty ("songLoop", m.songLoop);

    juce::Array<juce::var> names;
    for (const auto& n : m.programNames)
        names.add (n);
    o->setProperty ("programNames", names);
    return juce::var (o);
}

inline void modelFromVar (const juce::var& v, Model& m)
{
    m = Model {};
    if (! v.isObject())
        return;

    if (const auto* a = v.getProperty ("seqs", {}).getArray())
        for (const auto& sv : *a)
        {
            const int i = (int) sv.getProperty ("index", -1);
            if (i >= 0 && i < kMaxSequences)
                sequenceFromVar (sv, m.seqs[(size_t) i]);
        }

    if (const auto* a = v.getProperty ("song", {}).getArray())
        for (const auto& st : *a)
            if (const auto* p = st.getArray(); p != nullptr && p->size() >= 2
                                                 && (int) m.song.size() < kMaxSongSteps)
                m.song.push_back ({ juce::jlimit (0, kMaxSequences - 1, (int) p->getReference (0)),
                                    juce::jlimit (1, 99, (int) p->getReference (1)) });

    m.songLoop = (bool) v.getProperty ("songLoop", true);

    if (const auto* a = v.getProperty ("programNames", {}).getArray())
        for (int p = 0; p < kNumPrograms && p < a->size(); ++p)
            m.programNames[(size_t) p] = a->getReference (p).toString().substring (0, kProgramNameMax);
}

/* ---- MIDI files --------------------------------------------------------------
   Pads go out as notes 36 + pad (A01 = C1 = 36 … D16 = 99), the same layout a
   Live Drum Rack uses for the dragged WAVs. One MIDI track per sequence track
   that has notes. `baked` writes the swing / TIMING CORRECT into the notes;
   otherwise the notes keep their stored (grid) positions. */
template <typename PadGrooveFn>
juce::MidiFile sequenceToMidi (const Sequence& s, int onlyTrack, bool baked, const PlayContext& ctx,
                               PadGrooveFn&& padGroove)
{
    juce::MidiFile file;
    file.setTicksPerQuarterNote (kPpq);

    juce::MidiMessageSequence meta;
    meta.addEvent (juce::MidiMessage::tempoMetaEvent ((int) std::lround (60000000.0 / juce::jmax (1.0, s.tempo))), 0.0);
    meta.addEvent (juce::MidiMessage::timeSignatureMetaEvent (s.num, s.den), 0.0);
    meta.addEvent (juce::MidiMessage::textMetaEvent (3, s.name), 0.0);
    file.addTrack (meta);

    const int len = s.lengthTicks();

    for (int ti = 0; ti < kTracks; ++ti)
    {
        if (onlyTrack >= 0 && ti != onlyTrack)
            continue;

        const auto& tr = s.tracks[(size_t) ti];
        if (tr.events.empty())
            continue;

        juce::MidiMessageSequence out;
        out.addEvent (juce::MidiMessage::textMetaEvent (3, tr.name), 0.0);

        struct Note { double on; double off; int note; float vel; };
        std::vector<Note> notes;

        // Grid: the stored notes without TIMING CORRECT, but with rolls and flams.
        Track raw;
        raw.level = tr.level;
        raw.accentAmt = tr.accentAmt;
        raw.tc.follow = false;
        raw.tc.noteValue = NvOff;

        for (int i = 0; i < (int) tr.events.size(); ++i)
        {
            const auto& e = tr.events[(size_t) i];
            Event plain = e;

            if (! baked)
            {
                expandEvent (plain, i, ti, raw, 0u, ctx, PadGroove { PadGroove::Off, 50.0f, 0, 2 }, false,
                             [&] (const Hit& h) { notes.push_back ({ h.tick, h.durTicks, 36 + h.pad, h.velocity }); });
            }
            else
            {
                expandEvent (plain, i, ti, tr, 0u, ctx, padGroove (tr.program, e.pad), false,
                             [&] (const Hit& h) { notes.push_back ({ h.tick, h.durTicks, 36 + h.pad, h.velocity }); });
            }
        }

        // One-shot notes still need a length: up to the next hit of the pad, max one beat.
        for (auto& n : notes)
        {
            n.on = juce::jlimit (0.0, (double) len - 1.0, n.on);

            if (n.off <= 0.0)
            {
                double next = n.on + kPpq;
                for (const auto& o : notes)
                    if (o.note == n.note && o.on > n.on + 0.5 && o.on < next)
                        next = o.on;
                n.off = juce::jmax (1.0, next - n.on - 1.0);
            }

            const int velocity = juce::jlimit (1, 127, (int) std::lround (n.vel * 127.0f));
            out.addEvent (juce::MidiMessage::noteOn (10, juce::jlimit (0, 127, n.note), (juce::uint8) velocity), n.on);
            out.addEvent (juce::MidiMessage::noteOff (10, juce::jlimit (0, 127, n.note)),
                          juce::jmin ((double) len, n.on + n.off));
        }

        out.addEvent (juce::MidiMessage::endOfTrack(), (double) len);
        out.sort();
        out.updateMatchedPairs();
        file.addTrack (out);
    }

    return file;
}

/* A .mid onto a sequence: MIDI tracks fill sequence tracks from `firstTrack`
   (a single-track file goes to the current track). Notes 36-99 become pads
   A01-D16; others are skipped. Bars grow to fit (max 99). Returns notes read. */
inline int midiToSequence (const juce::MidiFile& fileIn, Sequence& s, int firstTrack, juce::String& error)
{
    juce::MidiFile file (fileIn);
    const short tf = file.getTimeFormat();

    if (tf <= 0)
    {
        error = "SMPTE-timed MIDI files are not supported";
        return 0;
    }

    const double scale = (double) kPpq / (double) tf;
    int target = juce::jlimit (0, kTracks - 1, firstTrack);
    int notesRead = 0;
    double lastTick = 0.0;

    // Time signature + tempo from the first meta events found.
    {
        juce::MidiMessageSequence metas;
        file.findAllTimeSigEvents (metas);
        if (metas.getNumEvents() > 0)
        {
            int n = 4, d = 4;
            metas.getEventPointer (0)->message.getTimeSignatureInfo (n, d);
            s.num = juce::jlimit (1, 16, n);
            s.den = (d == 2 || d == 8 || d == 16) ? d : 4;
        }

        juce::MidiMessageSequence tempos;
        file.findAllTempoEvents (tempos);
        if (tempos.getNumEvents() > 0)
        {
            const double spq = tempos.getEventPointer (0)->message.getTempoSecondsPerQuarterNote();
            if (spq > 0.0)
                s.tempo = juce::jlimit (30.0, 300.0, 60.0 / spq);
        }
    }

    for (int ft = 0; ft < file.getNumTracks() && target < kTracks; ++ft)
    {
        auto seqCopy = *file.getTrack (ft);
        seqCopy.updateMatchedPairs();

        std::vector<Event> found;

        for (int i = 0; i < seqCopy.getNumEvents(); ++i)
        {
            const auto* ev = seqCopy.getEventPointer (i);
            const auto& msg = ev->message;

            if (! msg.isNoteOn())
                continue;

            const int pad = msg.getNoteNumber() - 36;
            if (pad < 0 || pad >= kPadsPerProgram)
                continue;

            Event e;
            const double on = ev->message.getTimeStamp() * scale;
            e.tick = (int) std::lround (on);
            e.pad = pad;
            e.vel = juce::jlimit (1, 127, (int) msg.getVelocity());

            if (ev->noteOffObject != nullptr)
                e.dur = juce::jmax (1, (int) std::lround (ev->noteOffObject->message.getTimeStamp() * scale - on));

            lastTick = juce::jmax (lastTick, on + 1.0);
            found.push_back (e);
        }

        if (found.empty())
            continue;

        auto& tr = s.tracks[(size_t) target++];
        tr.events = std::move (found);
        if ((int) tr.events.size() > kMaxEvents)
            tr.events.resize ((size_t) kMaxEvents);
        notesRead += (int) tr.events.size();
    }

    if (notesRead == 0)
    {
        error = "The MIDI file has no notes between C1 (36) and D#6 (99)";
        return 0;
    }

    s.bars = juce::jlimit (1, kMaxBars, (int) std::ceil (lastTick / s.barTicks()));
    clampToLength (s);
    for (auto& t : s.tracks)
        t.sortEvents();
    return notesRead;
}

/* ---- 16 LEVELS --------------------------------------------------------------- */

enum LevelsType { LevelsVelocity = 0, LevelsTune = 1, LevelsDecay = 2, LevelsFilter = 3 };

/* Pad 0 (bottom left) is the lowest level, pad 15 the highest. */
inline void levelFor (int levelsType, int level, int& velocity, int& varType, float& varValue)
{
    level = juce::jlimit (0, 15, level);
    varType = VarNone;
    varValue = 0.0f;

    switch (levelsType)
    {
        case LevelsVelocity:
            velocity = juce::jlimit (1, 127, (int) std::lround ((level + 1) * 127.0 / 16.0));
            break;
        case LevelsTune:
            varType = VarTune;
            varValue = (float) (level - 8) * 1.5f;            // -12 … +10.5 st
            break;
        case LevelsDecay:
            varType = VarDecay;
            varValue = 0.1f * std::pow (25.0f, (float) level / 15.0f);   // 0.1 … 2.5 x
            break;
        case LevelsFilter:
            varType = VarFilter;
            varValue = 250.0f * std::pow (72.0f, (float) level / 15.0f); // 250 Hz … 18 kHz
            break;
        default: break;
    }
}
} // namespace mpc::seq
