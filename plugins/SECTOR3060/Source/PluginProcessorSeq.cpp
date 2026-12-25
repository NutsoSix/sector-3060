/* =============================================================================
   MPC 3060 — CLASSIC SEQ (v1.5.0): programs, sequences, songs.

   Threading
     model            message thread only; every change is copied and published
     liveModel        the audio thread's read-only copy (retired after 1 s)
     recFifo          notes the audio thread recorded, drained by the timer
   ============================================================================= */

#include "PluginProcessor.h"
#include "UserFolder.h"
#include "dsp/DiskEnvelope.h"

#include <juce_cryptography/juce_cryptography.h>

#include <algorithm>
#include <cmath>

using namespace mpc;

namespace
{
juce::var okResult (bool ok = true, const juce::String& error = {})
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("ok", ok);
    if (error.isNotEmpty())
        o->setProperty ("error", error);
    return juce::var (o);
}

int argInt (const juce::var& a, const char* key, int fallback)
{
    const auto v = a.getProperty (key, {});
    return v.isVoid() ? fallback : (int) v;
}

double argDouble (const juce::var& a, const char* key, double fallback)
{
    const auto v = a.getProperty (key, {});
    return v.isVoid() ? fallback : (double) v;
}

bool argBool (const juce::var& a, const char* key, bool fallback)
{
    const auto v = a.getProperty (key, {});
    return v.isVoid() ? fallback : (bool) v;
}

juce::File userFolder (const char* name)
{
    return userDocuments()
               .getChildFile ("SECTOR3060").getChildFile (name);
}

juce::String safeFileName (const juce::String& s)
{
    auto out = juce::File::createLegalFileName (s.trim());
    return out.isEmpty() ? juce::String ("Untitled") : out;
}
} // namespace

//==============================================================================
// Model publishing, undo
//==============================================================================

void MPC3060AudioProcessor::publishModel()
{
    const juce::ScopedLock sl (modelLock);

    auto fresh = std::make_unique<seq::Model> (model);
    liveModel.store (fresh.get(), std::memory_order_release);

    if (liveOwner != nullptr)
        retiredModels.push_back ({ std::move (liveOwner), juce::Time::getMillisecondCounter() });

    liveOwner = std::move (fresh);
    modelVersion.fetch_add (1, std::memory_order_relaxed);
}

void MPC3060AudioProcessor::pushUndo()
{
    undoStack.push_back (model);
    if (undoStack.size() > 64)
        undoStack.erase (undoStack.begin());
    redoStack.clear();
}

//==============================================================================
// Parameters
//==============================================================================

int MPC3060AudioProcessor::requestedSequence() const noexcept
{
    const float v = seqParam != nullptr ? seqParam->load (std::memory_order_relaxed) : 1.0f;
    return juce::jlimit (0, seq::kMaxSequences - 1, (int) std::lround (v) - 1);
}

uint32_t MPC3060AudioProcessor::muteMaskFromParams() const noexcept
{
    uint32_t mask = 0;
    for (int t = 0; t < seq::kTracks; ++t)
        if (auto* p = muteParams[(size_t) t]; p != nullptr && p->load (std::memory_order_relaxed) > 0.5f)
            mask |= 1u << (uint32_t) t;
    return mask;
}

void MPC3060AudioProcessor::setSequenceParam (int seqIndex)
{
    seqIndex = juce::jlimit (0, seq::kMaxSequences - 1, seqIndex);
    editSeq.store (seqIndex);

    if (auto* p = apvts.getParameter ("seq_number"))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost (p->convertTo0to1 ((float) (seqIndex + 1)));
        p->endChangeGesture();
    }
}

void MPC3060AudioProcessor::setMuteParam (int track, bool muted)
{
    if (auto* p = apvts.getParameter ("track_mute_" + juce::String (juce::jlimit (0, 15, track) + 1)))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost (muted ? 1.0f : 0.0f);
        p->endChangeGesture();
    }
}

seq::PlayContext MPC3060AudioProcessor::playContext() const noexcept
{
    seq::PlayContext ctx;
    ctx.globalSwing = params.swing != nullptr ? params.swing->load (std::memory_order_relaxed) : 50.0f;
    ctx.groove = grooveSettings();
    return ctx;
}

PadGroove MPC3060AudioProcessor::padGrooveFor (int program, int pad) const noexcept
{
    if (program >= kNumPrograms)
        return {};   // an S-9 track: the global groove only
    const int slot = juce::jlimit (0, kNumPrograms - 1, program) * kSlotsPerProgram
                   + juce::jlimit (0, kSlotsPerProgram - 1, pad);
    return padGrooveOf (padStore.read (slot));
}

//==============================================================================
// Audio thread
//==============================================================================

void MPC3060AudioProcessor::mapLevels (int& programPad, float& velocity, int& varType,
                                       float& varValue) const noexcept
{
    if (! levelsOn.load (std::memory_order_relaxed))
        return;

    const int level = programPad % kNumPads;
    int vel127 = juce::jlimit (1, 127, (int) std::lround (velocity * 127.0f));
    seq::levelFor (levelsType.load (std::memory_order_relaxed), level, vel127, varType, varValue);
    velocity = (float) vel127 / 127.0f;
    programPad = juce::jlimit (0, kSlotsPerProgram - 1, levelsSource.load (std::memory_order_relaxed));
}

void MPC3060AudioProcessor::recordHit (double ppq, int programPad, float velocity, int varType,
                                       float varValue, bool on)
{
    if (recMode.load (std::memory_order_relaxed) == 0 || ppq < 0.0)
        return;

    const auto* m = liveModel.load (std::memory_order_acquire);
    if (m == nullptr)
        return;

    const auto loc = player.locate (*m, ppq, songMode.load (std::memory_order_relaxed));
    if (! loc.valid)
        return;

    const int len = m->seqs[(size_t) loc.seq].lengthTicks();
    int tick = (int) std::lround ((ppq - loc.passStart) * seq::kPpq);
    tick = ((tick % len) + len) % len;

    const int w = recWrite.load (std::memory_order_relaxed);
    if (w - recRead.load (std::memory_order_acquire) >= kRecCapacity)
        return;

    auto& r = recFifo[(size_t) (w % kRecCapacity)];
    r.seq = loc.seq;
    r.track = recTrack.load (std::memory_order_relaxed);
    r.tick = tick;
    r.pad = programPad;
    r.vel = juce::jlimit (1, 127, (int) std::lround (velocity * 127.0f));
    r.velFine = notedetail::isSevenBit (velocity) ? 0.0f : velocity * 127.0f;
    r.on = on;
    r.varType = varType;
    r.varValue = varValue;
    recWrite.store (w + 1, std::memory_order_release);
}

void MPC3060AudioProcessor::renderSeqBlock (double ppq, double blockBeats, double spb,
                                            bool running, int early, int numSamples)
{
    const auto* m = liveModel.load (std::memory_order_acquire);
    const int req = requestedSequence();
    const bool song = songMode.load (std::memory_order_relaxed);
    const int program = activeProgram.load (std::memory_order_relaxed);
    const auto ctx = playContext();

    auto dropQueuedSeqNotes = [this]
    {
        int kept = 0;
        for (int q = 0; q < noteQueueCount; ++q)
            if (! noteQueue[(size_t) q].fromSeq || ! noteQueue[(size_t) q].on)
                noteQueue[(size_t) kept++] = noteQueue[(size_t) q];
        noteQueueCount = kept;
    };

    auto scheduleAt = [&] (double beats, double clockPpq, double clockSpb) -> int64_t
    {
        const int64_t t = sampleClock + early + (int64_t) std::llround ((beats - clockPpq) * clockSpb);
        return juce::jmax (sampleClock, t);
    };

    // ---- note repeat ---------------------------------------------------------
    const uint64_t mask = repeatMask.load (std::memory_order_relaxed);
    const int repeatTicks = seq::noteValueTicks (juce::jlimit (1, 6, repeatValue.load (std::memory_order_relaxed)));
    const double repeatStep = (double) repeatTicks / seq::kPpq;
    const float repeatVelocity = repeatVel.load (std::memory_order_relaxed);

    float repeatSwing = 50.0f;
    if (m != nullptr && seq::noteValueSwings (repeatValue.load (std::memory_order_relaxed)))
    {
        const auto& tr = m->seqs[(size_t) req].tracks[(size_t) recTrack.load (std::memory_order_relaxed)];
        repeatSwing = tr.tc.follow ? quantiseSwing (ctx.globalSwing, ctx.groove.steps) : tr.tc.swing;
    }

    auto fireRepeats = [&] (double from, double to, double clockPpq, double clockSpb, bool record)
    {
        if (mask == 0)
            return;

        const double first = std::ceil (from / repeatStep - 1.0e-9);
        for (double k = first; k * repeatStep < to - 1.0e-9; k += 1.0)
        {
            const double grid = k * repeatStep;
            double at = grid;
            const bool odd = (((long long) k % 2) + 2) % 2 == 1;
            if (odd && repeatSwing > 50.0f)
                at += (repeatSwing - 50.0) / 100.0 * 2.0 * repeatStep;

            for (int pp = 0; pp < kSlotsPerProgram; ++pp)
            {
                if ((mask >> (uint64_t) pp & 1u) == 0)
                    continue;

                int programPad = pp;
                float velocity = repeatVelocity;
                int varType = -1;
                float varValue = 0.0f;
                mapLevels (programPad, velocity, varType, varValue);

                if (record)
                    recordHit (grid, programPad, velocity, varType, varValue, true);

                scheduleNote (scheduleAt (at, clockPpq, clockSpb), program * kSlotsPerProgram + programPad,
                              velocity, true, varType, varValue, false);
            }
        }
    };

    if (! running)
    {
        if (seqWasRunning)
            dropQueuedSeqNotes();

        seqWasRunning = false;
        player.setStopped (req);

        int shown = req;
        if (song && m != nullptr)
            if (const auto l = seq::locateSong (*m, 0.0); l.valid)
                shown = l.seq;

        dispRunning.store (false, std::memory_order_relaxed);
        dispSeq.store (shown, std::memory_order_relaxed);
        dispTick.store (0.0, std::memory_order_relaxed);
        dispSongStep.store (song ? 0 : -1, std::memory_order_relaxed);
        dispCountIn.store (0, std::memory_order_relaxed);

        // Note repeat with the transport stopped: its own clock at the sequence tempo.
        if (mask != 0)
        {
            const double tempo = m != nullptr ? m->seqs[(size_t) req].tempo : 120.0;
            const double freeSpb = currentSampleRate * 60.0 / juce::jlimit (30.0, 300.0, tempo);
            const double freeBeats = (double) numSamples / freeSpb;

            if (lastRepeatMask == 0)
                repeatFreePpq = repeatScanned = 0.0;

            fireRepeats (juce::jmax (repeatScanned, repeatFreePpq), repeatFreePpq + freeBeats,
                         repeatFreePpq, freeSpb, false);
            repeatScanned = repeatFreePpq + freeBeats;
            repeatFreePpq += freeBeats;
        }

        lastRepeatMask = mask;
        return;
    }

    // ---- the sequence ---------------------------------------------------------
    if (m != nullptr)
    {
        if (! seqWasRunning)
        {
            player.start (*m, juce::jmax (0.0, ppq), req, song);
            dropQueuedSeqNotes();
        }
        else if (std::abs (ppq - seqExpectedPpq) > 0.05)
        {
            /* A real jump (DAW loop / locate). Small differences come from
               tempo ramps inside a block and must not rescan, or notes that
               are already queued would play twice. */
            player.relocate (juce::jmax (0.0, ppq));
            dropQueuedSeqNotes();
        }
        else if (player.scannedTo() < ppq - 1.0e-6)
        {
            player.relocate (ppq);   // fell behind (sequencer was off): catch up, no burst
        }

        const double to = ppq + blockBeats + seq::kLookBeats;

        if (seqEnabled.load (std::memory_order_relaxed))
        {
            if (to > 0.0)
            {
                seq::AudibleTracks audible;
                audible.muteMask = muteMaskFromParams();
                audible.soloMask = soloMask.load (std::memory_order_relaxed);

                player.advance (*m, to, req, song, ctx, audible,
                    [this] (int prog, int pad) { return padGrooveFor (prog, pad); },
                    [&] (const seq::Hit& h)
                    {
                        const double beats = h.tick / seq::kPpq;
                        const int64_t at = scheduleAt (beats, ppq, spb);

                        if (h.program == kS9Program)
                        {
                            // SECTOR 3060: pads 1-64 play the S-9 engine on notes 36-99;
                            // a one-shot gets a 16th-note length.
                            const double len = h.durTicks > 0.0 ? h.durTicks / seq::kPpq : 0.25;
                            const int64_t off = at + juce::jmax ((int64_t) 1, (int64_t) std::llround (len * spb));
                            if (onePad.load (std::memory_order_relaxed))        // one pad: the track plays KEYS
                            {
                                playKey (at, 36 + h.pad, h.velocity, true, true);
                                playKey (off, 36 + h.pad, 0.0f, false, true);
                                return;
                            }
                            queueS9Note (at, 36 + h.pad, h.velocity, true);
                            queueS9Note (off, 36 + h.pad, 0.0f, false);
                            return;
                        }

                        const int slot = juce::jlimit (0, kNumPrograms - 1, h.program) * kSlotsPerProgram + h.pad;
                        scheduleNote (at, slot, h.velocity, true, h.varType, h.varValue, true);

                        if (h.durTicks > 0.0)
                            scheduleNote (at + (int64_t) std::llround (h.durTicks / seq::kPpq * spb),
                                          slot, 0.0f, false, -1, 0.0f, true);
                        else if (padNeedsRelease (slot))        // a loop or a key: a 16th note
                            scheduleNote (at + (int64_t) std::llround (0.25 * spb), slot, 0.0f, false, -1, 0.0f, true);
                    });
            }
        }
        else
        {
            player.relocate (juce::jmax (0.0, to));
        }

        const auto loc = player.locate (*m, juce::jmax (0.0, ppq), song);
        dispSeq.store (loc.valid ? loc.seq : player.currentSeq(), std::memory_order_relaxed);
        dispTick.store (loc.valid ? (juce::jmax (0.0, ppq) - loc.passStart) * seq::kPpq : 0.0,
                        std::memory_order_relaxed);
        dispSongStep.store (loc.songStep, std::memory_order_relaxed);
    }

    seqWasRunning = true;
    seqExpectedPpq = ppq + blockBeats;
    dispRunning.store (true, std::memory_order_relaxed);
    dispPpq.store (ppq, std::memory_order_relaxed);
    dispCountIn.store (ppq < 0.0 ? (int) std::ceil (-ppq - 1.0e-9) : 0, std::memory_order_relaxed);

    // ---- note repeat on the running clock ---------------------------------------
    if (mask != 0)
    {
        if (lastRepeatMask == 0)
            repeatScanned = ppq;

        fireRepeats (juce::jmax (repeatScanned, ppq), ppq + blockBeats, ppq, spb, true);
        repeatScanned = ppq + blockBeats;
    }
    lastRepeatMask = mask;

    // ---- metronome / count-in -------------------------------------------------
    const int metro = metroMode.load (std::memory_order_relaxed);
    const bool clickOn = ppq < 0.0 || metro == 2 || (metro == 1 && recMode.load (std::memory_order_relaxed) > 0);

    if (clickOn && m != nullptr)
    {
        const auto& s = m->seqs[(size_t) juce::jlimit (0, seq::kMaxSequences - 1, dispSeq.load())];
        const double beatLen = 4.0 / juce::jmax (1, s.den);
        const double first = std::ceil (ppq / beatLen - 1.0e-9) * beatLen;

        if (first < ppq + blockBeats)
        {
            const auto loc = player.locate (*m, juce::jmax (0.0, first), song);
            const double rel = first - (loc.valid && first >= 0.0 ? loc.passStart : 0.0);
            const long long beatIndex = (long long) std::llround (rel / beatLen);
            const bool downbeat = ((beatIndex % s.num) + s.num) % s.num == 0;

            clickAt = scheduleAt (first, ppq, spb);
            clickNextFreq = downbeat ? 1650.0 : 1100.0;
            clickNextAmp = metroLevel.load (std::memory_order_relaxed) * (downbeat ? 0.5f : 0.32f);
        }
    }
}

void MPC3060AudioProcessor::renderClick (float* outL, float* outR, int numSamples)
{
    for (int i = 0; i < numSamples; ++i)
    {
        if (clickAt >= 0 && sampleClock + i >= clickAt)
        {
            clickRemaining = (int) (0.035 * currentSampleRate);
            clickPhase = 0.0;
            clickFreq = clickNextFreq;
            clickAmp = clickNextAmp;
            clickAt = -1;
        }

        if (clickRemaining <= 0)
            continue;

        const double total = 0.035 * currentSampleRate;
        const float env = (float) std::pow ((double) clickRemaining / total, 3.0);
        const float v = (float) std::sin (clickPhase) * clickAmp * env;
        clickPhase += juce::MathConstants<double>::twoPi * clickFreq / currentSampleRate;
        --clickRemaining;

        outL[i] += v;
        outR[i] += v;
    }
}

//==============================================================================
// Message thread: recording, erase, retiring
//==============================================================================

void MPC3060AudioProcessor::timerCallback()
{
    drainRecorded();
    if (onePad.load()) { syncOnePad(); serviceDac(); }
    else syncPadSourceFromEngine();   // SECTOR 3060: PAD SOURCE follows the S-9 PADS / KEYS switch

    const juce::ScopedLock sl (modelLock);
    const auto now = juce::Time::getMillisecondCounter();
    retiredModels.erase (std::remove_if (retiredModels.begin(), retiredModels.end(),
                                         [now] (const RetiredModel& r) { return now - r.time > 1000; }),
                         retiredModels.end());
    freeRetiredPreviews();
}

void MPC3060AudioProcessor::drainRecorded()
{
    const bool running = dispRunning.load (std::memory_order_relaxed);
    const int mode = recMode.load (std::memory_order_relaxed);
    const int track = recTrack.load (std::memory_order_relaxed);
    const int curSeq = dispSeq.load (std::memory_order_relaxed);
    const int curTick = (int) dispTick.load (std::memory_order_relaxed);
    const bool counting = dispCountIn.load (std::memory_order_relaxed) > 0;

    bool changed = false;

    if ((mode == 0 && eraseMask == 0 && ! eraseAll) || ! running)
    {
        recLastTick = -1;
        recLastSeq = -1;
        if (mode == 0)
        {
            recUndoPushed = false;
            openRecorded.clear();
        }
    }

    auto ensureUndo = [this]
    {
        if (! recUndoPushed)
        {
            pushUndo();
            recUndoPushed = true;
        }
    };

    /* REC replaces what the playhead passes on the record track; ERASE does the
       same for the pads held. After one pass REC turns into OVERDUB, the way
       the machines do it. */
    const bool erasing = eraseMask != 0 || eraseAll;

    if (running && ! counting && (mode > 0 || erasing) && curSeq >= 0)
    {
        if (recLastSeq == curSeq && recLastTick >= 0)
        {
            if (curTick < recLastTick)
            {
                if (mode == 1)
                    recMode.store (2);
            }
            else if (curTick > recLastTick)
            {
                const bool replace = mode == 1;
                const uint64_t erase = eraseMask;
                const bool all = eraseAll;

                if (replace || erase != 0 || all)
                {
                    auto& events = model.seqs[(size_t) curSeq].tracks[(size_t) track].events;
                    const auto before = events.size();
                    const int from = recLastTick, to = curTick;

                    auto doomed = [&] (const seq::Event& e)
                    {
                        if (e.tick < from || e.tick >= to)
                            return false;
                        return replace || all || ((erase >> (uint64_t) e.pad) & 1u) != 0;
                    };

                    if (std::any_of (events.begin(), events.end(), doomed))
                    {
                        ensureUndo();
                        events.erase (std::remove_if (events.begin(), events.end(), doomed), events.end());
                        changed = changed || events.size() != before;
                    }
                }
            }
        }

        recLastSeq = curSeq;
        recLastTick = curTick;
    }

    // ---- recorded notes ------------------------------------------------------
    int r = recRead.load (std::memory_order_acquire);
    const int w = recWrite.load (std::memory_order_acquire);

    while (r != w)
    {
        const auto n = recFifo[(size_t) (r % kRecCapacity)];
        ++r;

        if (n.seq < 0 || n.seq >= seq::kMaxSequences || n.track < 0 || n.track >= seq::kTracks)
            continue;

        auto& s = model.seqs[(size_t) n.seq];
        auto& tr = s.tracks[(size_t) n.track];

        if (n.on)
        {
            if ((int) tr.events.size() >= seq::kMaxEvents)
                continue;

            ensureUndo();

            // A note on a note of the same pad replaces it.
            tr.events.erase (std::remove_if (tr.events.begin(), tr.events.end(),
                                             [&] (const seq::Event& e) { return e.tick == n.tick && e.pad == n.pad; }),
                             tr.events.end());

            seq::Event e;
            e.tick = n.tick;
            e.pad = n.pad;
            e.vel = n.vel;
            e.velFine = n.velFine;
            e.varType = n.varType;
            e.varValue = n.varValue;
            tr.events.push_back (e);
            tr.sortEvents();
            openRecorded[n.pad] = { n.seq, n.track, n.tick };
            changed = true;
        }
        else if (const auto it = openRecorded.find (n.pad); it != openRecorded.end())
        {
            const auto open = it->second;
            openRecorded.erase (it);

            if (open.seq == n.seq && open.track == n.track)
            {
                const int len = s.lengthTicks();
                const int dur = ((n.tick - open.tick) % len + len) % len;

                for (auto& e : tr.events)
                    if (e.tick == open.tick && e.pad == n.pad)
                    {
                        e.dur = juce::jmax (1, dur);
                        changed = true;
                    }
            }
        }
    }

    recRead.store (r, std::memory_order_release);

    if (changed)
        publishModel();
}

//==============================================================================
// Programs
//==============================================================================

void MPC3060AudioProcessor::copyProgram (int from, int to)
{
    from = juce::jlimit (0, kNumPrograms - 1, from);
    to = juce::jlimit (0, kNumPrograms - 1, to);
    if (from == to)
        return;

    auto all = padStore.copyAll();

    for (int p = 0; p < kSlotsPerProgram; ++p)
    {
        const int a = from * kSlotsPerProgram + p;
        const int b = to * kSlotsPerProgram + p;
        all[(size_t) b] = all[(size_t) a];
        samples.alias (b, samples.get (a));
        missing[(size_t) b].store (missing[(size_t) a].load());
        setOneModText (b, oneModText (a));
    }

    padStore.publishAll (all);
    model.programNames[(size_t) to] = model.programNames[(size_t) from] + " COPY";
    afterOnePadChange();
    publishModel();
}

void MPC3060AudioProcessor::clearProgram (int program)
{
    program = juce::jlimit (0, kNumPrograms - 1, program);

    std::array<PadSnapshot, kNumSlots> fresh;
    {
        PadStateStore defaults;
        fresh = defaults.copyAll();
    }

    auto all = padStore.copyAll();

    for (int p = 0; p < kSlotsPerProgram; ++p)
    {
        const int slot = program * kSlotsPerProgram + p;
        all[(size_t) slot] = fresh[(size_t) slot];
        samples.clear (slot);
        missing[(size_t) slot].store (false);
        setOneModText (slot, {});
    }

    padStore.publishAll (all);
    afterOnePadChange();
}

juce::var MPC3060AudioProcessor::saveProgramFile (int program)
{
    program = juce::jlimit (0, kNumPrograms - 1, program);
    auto dir = userFolder ("Programs");
    dir.createDirectory();

    const auto file = dir.getChildFile (safeFileName (model.programNames[(size_t) program]) + ".mpcprog")
                          .getNonexistentSibling (false);

    juce::ValueTree root ("MPC3060PROGRAM");
    root.setProperty ("format", 1, nullptr);
    root.setProperty ("name", model.programNames[(size_t) program], nullptr);

    const auto all = padStore.copyAll();

    for (int p = 0; p < kSlotsPerProgram; ++p)
    {
        juce::ValueTree pad ("PAD");
        pad.setProperty ("index", p, nullptr);
        writePadState (all[(size_t) (program * kSlotsPerProgram + p)], pad);
        if (const auto mod = oneModText (program * kSlotsPerProgram + p); mod.isNotEmpty())
            pad.setProperty ("mod", mod, nullptr);

        // A path to the library copy, so the file can be moved between projects.
        const auto ref = juce::String::fromUTF8 (all[(size_t) (program * kSlotsPerProgram + p)].sampleRef);
        if (ref.isNotEmpty())
            pad.setProperty ("samplePath", getSampleDirectory().getChildFile (ref).getFullPathName(), nullptr);

        root.appendChild (pad, nullptr);
    }

    auto result = okResult (false);

    if (auto xml = root.createXml(); xml != nullptr && xml->writeTo (file))
    {
        result = okResult (true);
        result.getDynamicObject()->setProperty ("path", file.getFullPathName());
    }
    else
    {
        result.getDynamicObject()->setProperty ("error", "Could not write " + file.getFullPathName());
    }

    return result;
}

juce::var MPC3060AudioProcessor::loadProgramFile (int program, const juce::File& file)
{
    program = juce::jlimit (0, kNumPrograms - 1, program);

    const auto xml = juce::XmlDocument::parse (file);
    if (xml == nullptr || ! xml->hasTagName ("MPC3060PROGRAM"))
        return okResult (false, "Not an MPC 3060 / SECTOR 3060 program file");

    const auto root = juce::ValueTree::fromXml (*xml);
    clearProgram (program);

    auto all = padStore.copyAll();
    struct Pending { int slot; juce::File file; juce::String name; juce::String ref; };
    std::vector<Pending> loads;

    for (int i = 0; i < root.getNumChildren(); ++i)
    {
        const auto pad = root.getChild (i);
        const int index = (int) pad.getProperty ("index", -1);
        if (index < 0 || index >= kSlotsPerProgram)
            continue;

        const int slot = program * kSlotsPerProgram + index;
        readPadState (pad, all[(size_t) slot]);
        setOneModText (slot, pad.getProperty ("mod", {}).toString());

        const auto ref = pad.getProperty ("sampleRef", {}).toString();
        if (ref.isEmpty())
            continue;

        auto source = getSampleDirectory().getChildFile (ref);
        if (! source.existsAsFile())
        {
            // Another machine: copy the sample in from where the file says it was.
            const juce::File elsewhere (pad.getProperty ("samplePath", {}).toString());
            if (elsewhere.existsAsFile())
                elsewhere.copyFileTo (source);
        }

        if (source.existsAsFile())
            loads.push_back ({ slot, source, all[(size_t) slot].nameString(), ref });
        else
            missing[(size_t) slot].store (true);
    }

    padStore.publishAll (all);

    for (const auto& l : loads)
        installSampleAsync (l.slot, l.file, l.name, l.ref, nullptr, nullptr, true);
    afterOnePadChange();

    model.programNames[(size_t) program] = root.getProperty ("name", file.getFileNameWithoutExtension())
                                               .toString().substring (0, kProgramNameMax);
    publishModel();

    return okResult (true);
}

juce::var MPC3060AudioProcessor::importSampleToProgramPad (int program, int programPad, const juce::File& file)
{
    const int slot = juce::jlimit (0, kNumPrograms - 1, program) * kSlotsPerProgram
                   + juce::jlimit (0, kSlotsPerProgram - 1, programPad);
    beginImport (file.getFileNameWithoutExtension(), file.getParentDirectory().getFullPathName(), { slot });
    return importSampleToSlot (slot, file);
}

//==============================================================================
// The ANVIL page (dsp/AnvilStrip.h)
//==============================================================================

juce::var MPC3060AudioProcessor::anvilStateJson (int program, int pad) const
{
    program = juce::jlimit (0, kNumPrograms - 1, program);
    pad = juce::jlimit (0, kSlotsPerProgram - 1, pad);
    const auto s = padStore.read (program * kSlotsPerProgram + pad).anvil;

    auto* o = new juce::DynamicObject();
    o->setProperty ("ok", true);
    o->setProperty ("program", program);
    o->setProperty ("pad", pad);
    o->setProperty ("on", s.on);

    auto* values = new juce::DynamicObject();
    juce::Array<juce::var> specs, starts;
    for (const auto& spec : anvilSpecs())
    {
        values->setProperty (spec.id, s.*(spec.value));

        auto* d = new juce::DynamicObject();
        d->setProperty ("id", spec.id);
        d->setProperty ("min", spec.min);
        d->setProperty ("max", spec.max);
        d->setProperty ("def", spec.def);
        d->setProperty ("skew", spec.skew);
        d->setProperty ("unit", spec.unit);
        if (spec.choices != nullptr)
            d->setProperty ("choices", spec.choices);
        specs.add (juce::var (d));
    }
    for (const auto& start : anvilStarts())
        starts.add (start.name);

    o->setProperty ("values", juce::var (values));
    o->setProperty ("specs", specs);
    o->setProperty ("starts", starts);
    return juce::var (o);
}

/* anvil: the state of one pad. anvilSet: "on", "start" (a starting point) and
   any values, for "pad" or a list of "pads". */
juce::var MPC3060AudioProcessor::anvilCommand (const juce::String& cmd, const juce::var& a)
{
    const int program = juce::jlimit (0, kNumPrograms - 1, argInt (a, "program", activeProgram.load()));
    const int pad = juce::jlimit (0, kSlotsPerProgram - 1, argInt (a, "pad", 0));

    if (cmd == "anvilSet")
    {
        auto change = [&a] (PadSnapshot& ps)
        {
            if (a.hasProperty ("start"))
                applyAnvilStart (ps.anvil, argInt (a, "start", 0));
            if (a.hasProperty ("on"))
                ps.anvil.on = (bool) a.getProperty ("on", false);
            for (const auto& spec : anvilSpecs())
                if (a.hasProperty (spec.id))
                    setAnvilValue (ps.anvil, spec, argDouble (a, spec.id, spec.def));
        };

        if (const auto* pads = a.getProperty ("pads", {}).getArray())
        {
            auto all = padStore.copyAll();
            for (const auto& p : *pads)
                if ((int) p >= 0 && (int) p < kSlotsPerProgram)
                    change (all[(size_t) (program * kSlotsPerProgram + (int) p)]);
            padStore.publishAll (all);
        }
        else
            padStore.mutate (program * kSlotsPerProgram + pad, change);
    }

    return anvilStateJson (program, pad);
}

juce::var MPC3060AudioProcessor::programStateJson (int program) const
{
    program = juce::jlimit (0, kNumPrograms - 1, program);

    auto* o = new juce::DynamicObject();
    o->setProperty ("program", program);
    o->setProperty ("active", activeProgram.load());
    o->setProperty ("name", model.programNames[(size_t) program]);

    juce::Array<juce::var> names;
    for (const auto& n : model.programNames)
        names.add (n);
    o->setProperty ("names", names);

    juce::Array<juce::var> pads;
    for (int p = 0; p < kSlotsPerProgram; ++p)
    {
        const int slot = program * kSlotsPerProgram + p;
        const auto& ps = padStore.read (slot);
        auto* pad = new juce::DynamicObject();
        pad->setProperty ("name", ps.nameString());
        pad->setProperty ("loaded", samples.get (slot) != nullptr);
        pad->setProperty ("missing", missing[(size_t) slot].load());
        pad->setProperty ("choke", ps.chokeGroup);
        pad->setProperty ("output", ps.output);
        pad->setProperty ("tune", ps.padTuning);
        pad->setProperty ("gain", ps.padGainDb);
        pad->setProperty ("anvil", ps.anvil.on);
        pad->setProperty ("hits", (int) padActivity[(size_t) slot].load (std::memory_order_relaxed));
        pads.add (juce::var (pad));
    }
    o->setProperty ("pads", pads);

    juce::Array<juce::var> outs;
    for (int a = 0; a < kNumAuxOuts; ++a)
    {
        const auto* bus = getBus (false, a + 1);
        outs.add (bus != nullptr && bus->isEnabled());
    }
    o->setProperty ("outsEnabled", outs);
    return juce::var (o);
}

//==============================================================================
// MIDI files
//==============================================================================

juce::File MPC3060AudioProcessor::exportSequenceMidi (int seqIndex, int track, bool baked)
{
    seqIndex = juce::jlimit (0, seq::kMaxSequences - 1, seqIndex);
    const auto& s = model.seqs[(size_t) seqIndex];

    if (s.eventCount() == 0)
        return {};

    const auto ctx = playContext();
    auto file = seq::sequenceToMidi (s, track, baked, ctx,
                                     [this] (int prog, int pad) { return padGrooveFor (prog, pad); });

    auto dir = userFolder ("Export").getChildFile ("MIDI");
    dir.createDirectory();

    juce::String name = s.name;
    if (track >= 0 && track < seq::kTracks)
        name << " " << s.tracks[(size_t) track].name;
    name << (baked ? " (swing)" : " (grid)");

    const auto out = dir.getChildFile (safeFileName (name) + ".mid").getNonexistentSibling (false);
    juce::FileOutputStream stream (out);

    if (! stream.openedOk() || ! file.writeTo (stream, 1))
        return {};

    stream.flush();
    return out;
}

//==============================================================================
// UI state
//==============================================================================

juce::var MPC3060AudioProcessor::seqStateJson (bool full) const
{
    auto* o = new juce::DynamicObject();
    const int req = requestedSequence();

    auto* tp = new juce::DynamicObject();
    tp->setProperty ("running", dispRunning.load());
    tp->setProperty ("seq", dispSeq.load());
    tp->setProperty ("requested", req);
    tp->setProperty ("tick", dispTick.load());
    tp->setProperty ("songStep", dispSongStep.load());
    tp->setProperty ("countIn", dispCountIn.load());
    tp->setProperty ("freePlay", freePlay.load());
    tp->setProperty ("recMode", recMode.load());
    tp->setProperty ("sync", seqSync.load());
    tp->setProperty ("enabled", seqEnabled.load());
    tp->setProperty ("song", songMode.load());
    tp->setProperty ("metro", metroMode.load());
    tp->setProperty ("metroLevel", metroLevel.load());
    tp->setProperty ("countInOn", countIn.load());
    tp->setProperty ("repeatValue", repeatValue.load());
    tp->setProperty ("levelsOn", levelsOn.load());
    tp->setProperty ("levelsType", levelsType.load());
    tp->setProperty ("levelsSource", levelsSource.load());
    tp->setProperty ("recTrack", recTrack.load());
    tp->setProperty ("program", activeProgram.load());
    tp->setProperty ("bank", activeBank.load());
    tp->setProperty ("soloMask", (int) soloMask.load());
    tp->setProperty ("muteMask", (int) muteMaskFromParams());
    tp->setProperty ("canUndo", ! undoStack.empty());
    tp->setProperty ("canRedo", ! redoStack.empty());
    tp->setProperty ("version", (int) modelVersion.load());
    tp->setProperty ("swing", params.swing != nullptr ? (double) params.swing->load() : 54.0);
    tp->setProperty ("grooveGrid", grooveGrid.load());
    o->setProperty ("transport", juce::var (tp));

    juce::Array<juce::var> seqs;
    for (int i = 0; i < seq::kMaxSequences; ++i)
    {
        const auto& s = model.seqs[(size_t) i];
        auto* e = new juce::DynamicObject();
        e->setProperty ("name", s.name);
        e->setProperty ("bars", s.bars);
        e->setProperty ("count", s.eventCount());
        seqs.add (juce::var (e));
    }
    o->setProperty ("seqs", seqs);

    juce::Array<juce::var> song;
    for (const auto& st : model.song)
        song.add (juce::Array<juce::var> { st.seq, st.reps });
    o->setProperty ("songSteps", song);
    o->setProperty ("songLoop", model.songLoop);

    juce::Array<juce::var> names;
    for (const auto& n : model.programNames)
        names.add (n);
    o->setProperty ("programNames", names);

    if (full)
    {
        const int shown = req;
        o->setProperty ("current", seq::sequenceToVar (model.seqs[(size_t) shown], true));
        o->setProperty ("currentIndex", shown);
    }

    return juce::var (o);
}

//==============================================================================
// Command entry point for the pop-out windows
//==============================================================================

juce::var MPC3060AudioProcessor::seqCommand (const juce::String& cmd, const juce::var& a)
{
    const int req = requestedSequence();
    auto seqArg = [&] { return juce::jlimit (0, seq::kMaxSequences - 1, argInt (a, "seq", req)); };
    auto trackArg = [&] { return juce::jlimit (0, seq::kTracks - 1, argInt (a, "track", recTrack.load())); };

    // ---- state ---------------------------------------------------------------
    if (cmd == "state")
    {
        auto v = seqStateJson (false);
        if (argBool (a, "full", false))
        {
            const int s = seqArg();
            v.getDynamicObject()->setProperty ("current", seq::sequenceToVar (model.seqs[(size_t) s], true));
            v.getDynamicObject()->setProperty ("currentIndex", s);
        }
        return v;
    }

    if (cmd == "program")
        return programStateJson (argInt (a, "program", activeProgram.load()));

    // ---- transport -------------------------------------------------------------
    if (cmd == "transport")
    {
        const auto action = a.getProperty ("action", "").toString();

        if (action == "play")       freePlay.store (true);
        else if (action == "stop")  { freePlay.store (false); recMode.store (0); repeatMask.store (0); }
        else if (action == "rec")   recMode.store (recMode.load() == 1 ? 0 : 1);
        else if (action == "overdub") recMode.store (recMode.load() == 2 ? 0 : 2);
        else if (action == "playRec") { recMode.store (1); freePlay.store (true); }
        else if (action == "recOff") recMode.store (0);

        return okResult();
    }

    if (cmd == "settings")
    {
        if (a.hasProperty ("sync"))        seqSync.store (juce::jlimit (0, 1, argInt (a, "sync", 0)));
        if (a.hasProperty ("enabled"))     seqEnabled.store (argBool (a, "enabled", true));
        if (a.hasProperty ("song"))        songMode.store (argBool (a, "song", false));
        if (a.hasProperty ("metro"))       metroMode.store (juce::jlimit (0, 2, argInt (a, "metro", 1)));
        if (a.hasProperty ("metroLevel"))  metroLevel.store ((float) juce::jlimit (0.0, 1.0, argDouble (a, "metroLevel", 0.5)));
        if (a.hasProperty ("countIn"))     countIn.store (argBool (a, "countIn", true));
        if (a.hasProperty ("repeatValue")) repeatValue.store (juce::jlimit (1, 6, argInt (a, "repeatValue", 3)));
        if (a.hasProperty ("levelsOn"))    levelsOn.store (argBool (a, "levelsOn", false));
        if (a.hasProperty ("levelsType"))  levelsType.store (juce::jlimit (0, 3, argInt (a, "levelsType", 0)));
        if (a.hasProperty ("levelsSource")) levelsSource.store (juce::jlimit (0, kSlotsPerProgram - 1, argInt (a, "levelsSource", 0)));
        if (a.hasProperty ("swing"))
            if (auto* p = apvts.getParameter ("swing"))
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (p->convertTo0to1 ((float) juce::jlimit (50.0, 75.0, argDouble (a, "swing", 54.0))));
                p->endChangeGesture();
            }
        return okResult();
    }

    if (cmd == "selectSeq")
    {
        setSequenceParam (seqArg());
        return okResult();
    }

    if (cmd == "selectTrack")
    {
        const int t = trackArg();
        recTrack.store (t);
        // The pads play the program of the track you are on, as on the machines.
        if (const int tp = model.seqs[(size_t) seqArg()].tracks[(size_t) t].program; tp < kNumPrograms)
            activeProgram.store (tp);   // an S-9 track leaves the pads on their program
        return okResult();
    }

    if (cmd == "mute")
    {
        setMuteParam (trackArg(), argBool (a, "on", true));
        return okResult();
    }

    if (cmd == "solo")
    {
        const uint32_t bit = 1u << (uint32_t) trackArg();
        auto mask = soloMask.load();
        mask = argBool (a, "on", true) ? (mask | bit) : (mask & ~bit);
        soloMask.store (mask);
        return okResult();
    }

    // ---- pads --------------------------------------------------------------------
    if (cmd == "padHit")
    {
        UiEvent e;
        e.type = 4;
        e.pad = juce::jlimit (0, kSlotsPerProgram - 1, argInt (a, "pad", 0));
        e.velocity = (float) juce::jlimit (0.0, 1.0, argDouble (a, "vel", 0.8));
        pushEvent (e);
        return okResult();
    }

    if (cmd == "repeat")
    {
        uint64_t mask = 0;
        if (const auto* pads = a.getProperty ("pads", {}).getArray())
            for (const auto& p : *pads)
                mask |= (uint64_t) 1 << (uint64_t) juce::jlimit (0, 63, (int) p);
        repeatVel.store ((float) juce::jlimit (0.05, 1.0, argDouble (a, "vel", 0.8)));
        repeatMask.store (mask);
        return okResult();
    }

    if (cmd == "erase")
    {
        eraseMask = 0;
        if (const auto* pads = a.getProperty ("pads", {}).getArray())
            for (const auto& p : *pads)
                eraseMask |= (uint64_t) 1 << (uint64_t) juce::jlimit (0, 63, (int) p);
        eraseAll = argBool (a, "all", false);
        return okResult();
    }

    if (cmd == "setBank")
    {
        setBank (argInt (a, "bank", 0));
        return okResult();
    }

    // ---- undo ----------------------------------------------------------------------
    if (cmd == "undo" || cmd == "redo")
    {
        auto& from = cmd == "undo" ? undoStack : redoStack;
        auto& to = cmd == "undo" ? redoStack : undoStack;

        if (from.empty())
            return okResult (false, "Nothing to " + cmd);

        to.push_back (model);
        model = std::move (from.back());
        from.pop_back();
        publishModel();
        return okResult();
    }

    // ---- sequence edits ---------------------------------------------------------------
    if (cmd == "seqProps")
    {
        const int si = seqArg();
        editModel ([&] (seq::Model& m)
        {
            auto& s = m.seqs[(size_t) si];
            if (a.hasProperty ("name"))  s.name = a.getProperty ("name", s.name).toString().substring (0, 24);
            if (a.hasProperty ("bars"))  s.bars = juce::jlimit (1, seq::kMaxBars, argInt (a, "bars", s.bars));
            if (a.hasProperty ("num"))   s.num = juce::jlimit (1, 16, argInt (a, "num", s.num));
            if (a.hasProperty ("den"))
            {
                const int d = argInt (a, "den", s.den);
                s.den = (d == 2 || d == 8 || d == 16) ? d : 4;
            }
            if (a.hasProperty ("tempo")) s.tempo = juce::jlimit (30.0, 300.0, argDouble (a, "tempo", s.tempo));
            if (a.hasProperty ("loop"))  s.loop = argBool (a, "loop", s.loop);
            seq::clampToLength (s);
        });
        return okResult();
    }

    if (cmd == "trackProps")
    {
        const int si = seqArg(), ti = trackArg();
        editModel ([&] (seq::Model& m)
        {
            auto& t = m.seqs[(size_t) si].tracks[(size_t) ti];
            auto events = std::move (t.events);
            seq::trackFromVar (a, t, false);
            t.events = std::move (events);
        });

        if (a.hasProperty ("program") && ti == recTrack.load()
            && model.seqs[(size_t) si].tracks[(size_t) ti].program < kNumPrograms)
            activeProgram.store (model.seqs[(size_t) si].tracks[(size_t) ti].program);
        return okResult();
    }

    if (cmd == "toggleStep")
    {
        const int si = seqArg(), ti = trackArg();
        const int tick = argInt (a, "tick", 0);
        const int pad = juce::jlimit (0, kSlotsPerProgram - 1, argInt (a, "pad", 0));
        bool added = false;

        editModel ([&] (seq::Model& m)
        {
            auto& s = m.seqs[(size_t) si];
            auto& tr = s.tracks[(size_t) ti];
            if (tick < 0 || tick >= s.lengthTicks())
                return;

            const int found = seq::findEvent (tr, tick, pad);
            if (found >= 0 && ! argBool (a, "forceOn", false))
            {
                tr.events.erase (tr.events.begin() + found);
            }
            else if (found < 0 && (int) tr.events.size() < seq::kMaxEvents)
            {
                seq::Event e;
                e.tick = tick;
                e.pad = pad;
                e.vel = juce::jlimit (1, 127, argInt (a, "vel", 100));
                e.varType = juce::jlimit (-1, 2, argInt (a, "varType", -1));
                e.varValue = (float) argDouble (a, "varValue", 0.0);
                tr.events.push_back (e);
                tr.sortEvents();
                added = true;
            }
        });

        auto r = okResult();
        r.getDynamicObject()->setProperty ("added", added);
        return r;
    }

    if (cmd == "setEvents")
    {
        const int si = seqArg(), ti = trackArg();
        editModel ([&] (seq::Model& m)
        {
            auto& s = m.seqs[(size_t) si];
            auto& tr = s.tracks[(size_t) ti];
            tr.events.clear();
            if (const auto* ev = a.getProperty ("events", {}).getArray())
                for (const auto& e : *ev)
                    if ((int) tr.events.size() < seq::kMaxEvents)
                        tr.events.push_back (seq::eventFromVar (e));
            tr.sortEvents();
            seq::clampToLength (s);
        }, argBool (a, "undo", true));
        return okResult();
    }

    if (cmd == "clearTrack" || cmd == "clearSeq")
    {
        const int si = seqArg(), ti = trackArg();
        editModel ([&] (seq::Model& m)
        {
            if (cmd == "clearTrack")
                m.seqs[(size_t) si].tracks[(size_t) ti].events.clear();
            else
                seq::Model::initSequence (m.seqs[(size_t) si], si);
        });
        return okResult();
    }

    if (cmd == "copySeq")
    {
        const int from = juce::jlimit (0, seq::kMaxSequences - 1, argInt (a, "from", req));
        const int to = juce::jlimit (0, seq::kMaxSequences - 1, argInt (a, "to", req));
        if (from == to)
            return okResult (false, "Pick another sequence to copy to");

        editModel ([&] (seq::Model& m)
        {
            m.seqs[(size_t) to] = m.seqs[(size_t) from];
            m.seqs[(size_t) to].name = m.seqs[(size_t) from].name.substring (0, 19) + " COPY";
        });
        return okResult();
    }

    if (cmd == "copyTrack")
    {
        const int si = seqArg();
        const int from = juce::jlimit (0, seq::kTracks - 1, argInt (a, "from", 0));
        const int to = juce::jlimit (0, seq::kTracks - 1, argInt (a, "to", 0));
        if (from == to)
            return okResult (false, "Pick another track to copy to");

        editModel ([&] (seq::Model& m)
        {
            auto& s = m.seqs[(size_t) si];
            const auto name = s.tracks[(size_t) to].name;
            s.tracks[(size_t) to] = s.tracks[(size_t) from];
            s.tracks[(size_t) to].name = name;
        });
        return okResult();
    }

    if (cmd == "bars")
    {
        const int si = seqArg();
        const auto op = a.getProperty ("op", "").toString();
        editModel ([&] (seq::Model& m)
        {
            auto& s = m.seqs[(size_t) si];
            const int from = argInt (a, "from", 0);
            const int count = argInt (a, "count", 1);
            const int to = argInt (a, "to", s.bars);

            if (op == "copy")        seq::copyBars (s, from, count, to, false, argInt (a, "copies", 1));
            else if (op == "insert") seq::copyBars (s, from, count, to, true, argInt (a, "copies", 1));
            else if (op == "blank")
            {
                // Insert empty bars at `to`.
                const int add = juce::jlimit (1, seq::kMaxBars - s.bars, count);
                if (s.bars + add <= seq::kMaxBars)
                {
                    for (auto& t : s.tracks)
                        for (auto& e : t.events)
                            if (e.tick >= to * s.barTicks())
                                e.tick += add * s.barTicks();
                    s.bars += add;
                }
            }
            else if (op == "delete") seq::deleteBars (s, from, count);
            else if (op == "double") seq::doubleSequence (s);
            else if (op == "halve")  seq::halveSequence (s);
        });
        return okResult();
    }

    if (cmd == "applyTiming")
    {
        const int si = seqArg();
        const auto ctx = playContext();
        const bool all = argBool (a, "allTracks", false);
        const int ti = trackArg();

        editModel ([&] (seq::Model& m)
        {
            for (int t = 0; t < seq::kTracks; ++t)
                if (all ? ! m.seqs[(size_t) si].tracks[(size_t) t].events.empty() : t == ti)
                    seq::bakeTiming (m.seqs[(size_t) si], t, ctx,
                                     [this] (int prog, int pad) { return padGrooveFor (prog, pad); });
        });
        return okResult();
    }

    if (cmd == "song")
    {
        editModel ([&] (seq::Model& m)
        {
            if (a.hasProperty ("steps"))
            {
                m.song.clear();
                if (const auto* st = a.getProperty ("steps", {}).getArray())
                    for (const auto& step : *st)
                        if (const auto* p = step.getArray(); p != nullptr && p->size() >= 2
                                                              && (int) m.song.size() < seq::kMaxSongSteps)
                            m.song.push_back ({ juce::jlimit (0, seq::kMaxSequences - 1, (int) p->getReference (0)),
                                                juce::jlimit (1, 99, (int) p->getReference (1)) });
            }
            if (a.hasProperty ("loop"))
                m.songLoop = argBool (a, "loop", true);
        });
        return okResult();
    }

    if (cmd == "importLive")
        return importLive (a);

    if (cmd.startsWith ("lib"))
        return libraryCommand (cmd, a);

    if (cmd.startsWith ("one"))
        return onePadCommand (cmd, a);   // one sound per pad: KEYS, MERGE, the disk program's strip

    if (cmd == "s9Load")
        return s9Load (a);   // SECTOR 3060: LIBRARY -> the S-9 engine

    if (cmd.startsWith ("s9"))
        return s9FaceCommand (cmd, a);   // the main page's S-9 side

    if (cmd == "importMidi")
    {
        juce::MemoryOutputStream decoded;
        if (! juce::Base64::convertFromBase64 (decoded, a.getProperty ("base64", "").toString())
            || decoded.getDataSize() == 0)
            return okResult (false, "Could not read the dropped MIDI file");

        juce::MemoryInputStream in (decoded.getData(), decoded.getDataSize(), false);
        juce::MidiFile file;
        if (! file.readFrom (in))
            return okResult (false, "Not a standard MIDI file");

        const int si = seqArg();
        int read = 0;
        juce::String error;
        seq::Sequence copy = model.seqs[(size_t) si];
        read = seq::midiToSequence (file, copy, file.getNumTracks() <= 2 ? trackArg() : 0, error);

        if (read == 0)
            return okResult (false, error);

        const auto name = juce::File (a.getProperty ("name", "").toString()).getFileNameWithoutExtension();
        editModel ([&] (seq::Model& m)
        {
            m.seqs[(size_t) si] = copy;
            if (name.isNotEmpty() && copy.eventCount() == read)
                m.seqs[(size_t) si].name = name.substring (0, 24);
        });

        auto r = okResult();
        r.getDynamicObject()->setProperty ("notes", read);
        return r;
    }

    // ---- programs --------------------------------------------------------------------
    if (cmd == "setProgram")
    {
        const int p = juce::jlimit (0, kNumPrograms - 1, argInt (a, "program", 0));
        activeProgram.store (p);
        if (argBool (a, "assignTrack", false))
        {
            const int si = seqArg(), ti = trackArg();
            editModel ([&] (seq::Model& m) { m.seqs[(size_t) si].tracks[(size_t) ti].program = p; });
        }
        return okResult();
    }

    if (cmd == "programName")
    {
        const int p = juce::jlimit (0, kNumPrograms - 1, argInt (a, "program", 0));
        editModel ([&] (seq::Model& m)
        {
            m.programNames[(size_t) p] = a.getProperty ("name", m.programNames[(size_t) p]).toString().substring (0, kProgramNameMax);
        }, false);
        return okResult();
    }

    if (cmd == "copyProgram")
    {
        copyProgram (argInt (a, "from", 0), argInt (a, "to", 1));
        return okResult();
    }

    if (cmd == "clearProgram")
    {
        clearProgram (argInt (a, "program", activeProgram.load()));
        return okResult();
    }

    if (cmd == "saveProgram")
        return saveProgramFile (argInt (a, "program", activeProgram.load()));

    if (cmd == "revealFolder")
    {
        auto dir = userFolder (a.getProperty ("folder", "Programs").toString() == "MIDI" ? "Export" : "Programs");
        dir.createDirectory();
        dir.revealToUser();
        return okResult();
    }

    if (cmd == "anvil" || cmd == "anvilSet")
        return anvilCommand (cmd, a);

    if (cmd == "padProps")
    {
        const int p = juce::jlimit (0, kNumPrograms - 1, argInt (a, "program", activeProgram.load()));
        const int pad = juce::jlimit (0, kSlotsPerProgram - 1, argInt (a, "pad", 0));
        padStore.mutate (p * kSlotsPerProgram + pad, [&] (PadSnapshot& ps)
        {
            if (a.hasProperty ("choke"))  ps.chokeGroup = juce::jlimit (0, 16, argInt (a, "choke", 0));
            if (a.hasProperty ("output")) ps.output = juce::jlimit (0, kNumAuxOuts, argInt (a, "output", 0));
            if (a.hasProperty ("name"))   ps.setName (a.getProperty ("name", "").toString());
            if (a.hasProperty ("tune"))   ps.padTuning = (float) juce::jlimit (-24.0, 24.0, argDouble (a, "tune", 0.0));
            if (a.hasProperty ("gain"))   ps.padGainDb = (float) juce::jlimit (-24.0, 6.0, argDouble (a, "gain", 0.0));
        });
        return okResult();
    }

    if (cmd == "dropSample")
    {
        // A file dropped on a program pad (base64 from the window).
        juce::MemoryOutputStream decoded;
        if (! juce::Base64::convertFromBase64 (decoded, a.getProperty ("base64", "").toString())
            || decoded.getDataSize() == 0)
            return okResult (false, "Could not read the dropped file");

        const juce::File display (a.getProperty ("name", "sample.wav").toString());
        auto temp = juce::File::getSpecialLocation (juce::File::tempDirectory)
                        .getChildFile ("SECTOR3060Drop")
                        .getChildFile (safeFileName (display.getFileName()));
        temp.getParentDirectory().createDirectory();

        if (! temp.replaceWithData (decoded.getData(), decoded.getDataSize()))
            return okResult (false, "Could not write the dropped file");

        const int p = juce::jlimit (0, kNumPrograms - 1, argInt (a, "program", activeProgram.load()));
        const int pad = juce::jlimit (0, kSlotsPerProgram - 1, argInt (a, "pad", 0));
        beginImport (display.getFileNameWithoutExtension(), "dropped file", { p * kSlotsPerProgram + pad });
        auto r = importSampleToSlot (p * kSlotsPerProgram + pad, temp);
        return r;
    }

    return okResult (false, "Unknown command " + cmd);
}

//==============================================================================
// v1.6.0 "Live Exchange": Ableton Live documents
//==============================================================================

juce::var MPC3060AudioProcessor::loadLiveKit (LiveKit kit, int program, int startPad,
                                              const juce::File& docFolder, const juce::String& source)
{
    program = juce::jlimit (0, kNumPrograms - 1, program);
    startPad = juce::jlimit (0, kSlotsPerProgram - 1, startPad);
    normaliseKitLevels (kit);

    std::vector<AbletonSampleRef> refs;
    for (const auto& p : kit.pads)
        refs.push_back (p.ref);
    juce::Array<juce::File> extra;
    if (docFolder.isDirectory())
    {
        // The document's folder and the Live project around it.
        for (auto d = docFolder; d.isDirectory() && d != d.getParentDirectory(); d = d.getParentDirectory())
        {
            extra.add (d);
            if (d.getChildFile ("Ableton Project Info").isDirectory() || extra.size() >= 4)
                break;
        }
    }
    const auto files = resolveAbletonRefs (refs, extra);

    // Where each pad goes: a Drum Rack by its note (36 = A01 … 99 = D16),
    // anything else in order from the pad it was dropped on.
    std::vector<int> target (kit.pads.size(), -1);
    std::array<bool, kSlotsPerProgram> used {};
    int outside = 0;

    if (kit.drumRack)
        for (size_t i = 0; i < kit.pads.size(); ++i)
        {
            const int pad = kit.pads[i].note - 36;
            if (pad >= 0 && pad < kSlotsPerProgram && ! used[(size_t) pad])
            {
                target[i] = pad;
                used[(size_t) pad] = true;
            }
            else
                ++outside;
        }
    else
    {
        int next = startPad;
        for (size_t i = 0; i < kit.pads.size(); ++i)
        {
            while (next < kSlotsPerProgram && used[(size_t) next])
                ++next;
            if (next >= kSlotsPerProgram)
            {
                ++outside;
                continue;
            }
            target[i] = next;
            used[(size_t) next++] = true;
        }
    }

    // One load per file; slices and repeats share it.
    struct Use { int slot; LiveSample pad; };
    std::map<juce::String, std::vector<Use>> byFile;
    std::map<juce::String, juce::File> fileOf;
    int missingCount = 0;
    juce::StringArray missingNames;

    for (size_t i = 0; i < kit.pads.size(); ++i)
    {
        if (target[i] < 0)
            continue;

        const auto& f = files[i];
        const auto ext = f.getFileExtension().toLowerCase();
        const bool supported = ext == ".wav" || ext == ".aif" || ext == ".aiff" || ext == ".flac" || ext == ".ogg";

        if (! f.existsAsFile() || ! supported)
        {
            ++missingCount;
            missingNames.addIfNotAlreadyThere (kit.pads[i].ref.name);
            continue;
        }

        const auto key = f.getFullPathName();
        byFile[key].push_back ({ program * kSlotsPerProgram + target[i], kit.pads[i] });
        fileOf[key] = f;
    }

    const auto knobs = mpc::snapshot (params);

    auto adjustFor = [knobs] (const LiveSample& p)
    {
        return [p, knobs] (PadSnapshot& ps)
        {
            if (p.name.isNotEmpty())
                ps.setName (p.name.toUpperCase().substring (0, 31));
            ps.trimStart = (float) juce::jlimit (0.0, 1.0, p.start);
            ps.trimEnd = (float) juce::jlimit ((double) ps.trimStart, 1.0, p.end);
            ps.padTuning = juce::jlimit (-24.0f, 24.0f, p.semis);
            ps.padGainDb = juce::jlimit (-24.0f, 6.0f, p.gainDb);
            ps.padPan = juce::jlimit (-1.0f, 1.0f, p.pan);
            ps.reverse = p.reverse;
            ps.chokeGroup = juce::jlimit (0, 16, p.choke);
            ps.markerCount = 0;   // the old pad's warp pins do not fit this sample
            // v1.5.0: the device's amp envelope, as a disk zone's (dsp/DiskEnvelope.h).
            mpc::applyPadEnvelope (mpc::padEnvelopeFromSeconds (p.envAttack, p.envHold, p.envDecay,
                                                                p.envSustain, p.envRelease), ps);
            mpc::stampDecay (ps, knobs);
        };
    };

    std::vector<int> touched;
    for (const auto& [key, uses] : byFile)
        for (const auto& u : uses)
            touched.push_back (u.slot);
    const auto newProgramName = joinedProgramName (program, kit.name, touched);
    if (! touched.empty())
        beginImport (kit.name.isNotEmpty() ? kit.name : juce::String ("ABLETON KIT"), source, touched);

    int loaded = 0;

    for (auto& [key, uses] : byFile)
    {
        const auto& src = fileOf[key];
        const auto libraryRef = juce::MD5 (src).toHexString().substring (0, 8) + src.getFileExtension().toLowerCase();
        const auto owned = getSampleDirectory().getChildFile (libraryRef);

        if (! owned.existsAsFile() && ! src.copyFileTo (owned))
        {
            missingCount += (int) uses.size();
            missingNames.addIfNotAlreadyThere (src.getFileName());
            continue;
        }

        const auto displayName = src.getFileNameWithoutExtension();
        noteSampleMeta (libraryRef, displayName, src.getFileName(), source.isNotEmpty() ? source : src.getParentDirectory().getFullPathName());
        const auto first = uses.front();
        std::vector<Use> rest (uses.begin() + 1, uses.end());
        auto alive = aliveFlag;

        installSampleAsync (first.slot, owned, displayName, libraryRef, adjustFor (first.pad),
            [this, alive, rest, owned, displayName, libraryRef, adjustFor] (const SampleData* raw)
            {
                if (! alive->load (std::memory_order_acquire))
                    return;

                for (const auto& u : rest)
                {
                    samples.alias (u.slot, raw);
                    missing[(size_t) u.slot].store (false, std::memory_order_relaxed);
                    auto adjust = adjustFor (u.pad);
                    padStore.mutate (u.slot, [&] (PadSnapshot& ps)
                    {
                        ps.setName (displayName);
                        PadSnapshot::setText (ps.fileName, sizeof (ps.fileName), owned.getFileName());
                        PadSnapshot::setText (ps.sampleRef, sizeof (ps.sampleRef), libraryRef);
                        ps.envSustain = 1.0f;
                        if (onePad.load())
                        {
                            ps.stereo = raw->hasSides();
                            adoptLoop (ps, raw->loopStart, raw->loopEnd, raw->loopType, 0, raw->rootNote);
                        }
                        adjust (ps);
                    });
                }
            });

        loaded += (int) uses.size();
    }

    if (kit.name.isNotEmpty() && loaded > 0)
        editModel ([&] (seq::Model& m)
        {
            m.programNames[(size_t) program] = newProgramName;
        }, false);

    auto r = okResult (loaded > 0, loaded > 0 ? juce::String()
                                              : juce::String ("None of the samples were found on this computer"));
    auto* o = r.getDynamicObject();
    o->setProperty ("loaded", loaded);
    o->setProperty ("missing", missingCount);
    o->setProperty ("missingNames", missingNames.joinIntoString (", "));
    o->setProperty ("outside", outside);
    o->setProperty ("drumRack", kit.drumRack);
    o->setProperty ("program", program);
    return r;
}

juce::var MPC3060AudioProcessor::importLive (const juce::var& a)
{
    const auto name = a.getProperty ("name", "").toString();
    const auto target = a.getProperty ("target", "kit").toString();
    const int program = juce::jlimit (0, kNumPrograms - 1, argInt (a, "program", activeProgram.load()));
    const int startPad = juce::jlimit (0, kSlotsPerProgram - 1,
                                       argInt (a, "pad", activeBank.load() * mpc::kNumPads));

    juce::MemoryOutputStream decoded;
    if (! juce::Base64::convertFromBase64 (decoded, a.getProperty ("base64", "").toString())
        || decoded.getDataSize() == 0)
        return okResult (false, "Could not read " + name);

    if (decoded.getDataSize() >= 4 && ((const juce::uint8*) decoded.getData())[0] == 0xAB
        && ((const juce::uint8*) decoded.getData())[1] == 0x1E)
        return okResult (false, name + " is in Live 12's new binary format, which SECTOR 3060 cannot read yet."
                                       " Resave it from Live, or use the gzip XML version");

    const juce::File docPath (a.getProperty ("docPath", "").toString());
    auto doc = parseLiveDocument (decompressAbletonData (decoded.getData(), decoded.getDataSize()));

    auto result = okResult();
    auto* o = result.getDynamicObject();
    o->setProperty ("kind", doc.kind == LiveDocument::Groove ? "groove"
                          : doc.kind == LiveDocument::Set ? "set"
                          : doc.kind == LiveDocument::Preset ? "preset" : "unknown");
    o->setProperty ("kits", (int) doc.kits.size());
    o->setProperty ("clips", (int) doc.clips.size());

    // ---- groove: the swing it describes -----------------------------------------
    if (doc.kind == LiveDocument::Groove)
    {
        if (doc.swing <= 0.0f)
            return okResult (false, "No swing found in " + name);

        if (auto* p = apvts.getParameter ("swing"))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 (doc.swing));
            p->endChangeGesture();
        }
        grooveGrid.store (doc.swingGrid);

        // A track on its own timing takes it too.
        if (a.hasProperty ("track"))
        {
            const int si = juce::jlimit (0, seq::kMaxSequences - 1, argInt (a, "seq", requestedSequence()));
            const int ti = juce::jlimit (0, seq::kTracks - 1, argInt (a, "track", 0));
            if (! model.seqs[(size_t) si].tracks[(size_t) ti].tc.follow)
                editModel ([&] (seq::Model& m)
                {
                    auto& tc = m.seqs[(size_t) si].tracks[(size_t) ti].tc;
                    tc.swing = doc.swing;
                    tc.noteValue = doc.swingGrid == 0 ? seq::Nv8 : seq::Nv16;
                });
        }

        o->setProperty ("swing", doc.swing);
        o->setProperty ("grid", doc.swingGrid);
        o->setProperty ("grooveName", doc.grooveName);
        return result;
    }

    const bool wantKit = target == "kit" || target == "both";
    const bool wantNotes = (target == "notes" || target == "both") && ! doc.clips.empty();

    if (doc.kits.empty() && doc.clips.empty())
        return okResult (false, "No samples or notes found in " + name);

    // ---- sounds --------------------------------------------------------------------
    if (wantKit)
    {
        int kitIndex = 0;
        if (target == "both" && ! doc.clips.empty() && doc.clips.front().kitIndex >= 0)
            kitIndex = doc.clips.front().kitIndex;

        if (kitIndex < (int) doc.kits.size())
        {
            auto kit = doc.kits[(size_t) kitIndex];
            if (kit.name.isEmpty())
                kit.name = juce::File (name).getFileNameWithoutExtension();

            const auto k = loadLiveKit (kit, program, startPad,
                                        docPath.existsAsFile() ? docPath.getParentDirectory() : juce::File(),
                                        docPath.existsAsFile() ? docPath.getFullPathName() : name);
            for (auto* key : { "loaded", "missing", "missingNames", "outside", "drumRack", "program" })
                o->setProperty (key, k.getProperty (key, {}));
            o->setProperty ("kitName", kit.name);
            int multi = 0;
            for (const auto& p : kit.pads)
                multi += p.zones > 1 ? 1 : 0;
            o->setProperty ("multi", multi);
        }
        else if (target == "kit")
        {
            o->setProperty ("ok", false);
            o->setProperty ("error", juce::String ("No samples in ") + name + (doc.clips.empty() ? "" : " (it has notes: drop it on the SEQUENCE window)"));
        }
    }

    // ---- notes ---------------------------------------------------------------------
    if (wantNotes)
    {
        const int firstSeq = juce::jlimit (0, seq::kMaxSequences - 1, argInt (a, "seq", requestedSequence()));
        const int track = juce::jlimit (0, seq::kTracks - 1, argInt (a, "track", recTrack.load()));

        std::vector<int> seqs;
        int notes = 0, skipped = 0;

        editModel ([&] (seq::Model& m)
        {
            int nextFree = firstSeq;

            for (size_t c = 0; c < doc.clips.size(); ++c)
            {
                int si = firstSeq;
                if (c > 0)
                {
                    while (nextFree < seq::kMaxSequences
                           && (nextFree == firstSeq || m.seqs[(size_t) nextFree].eventCount() > 0))
                        ++nextFree;
                    if (nextFree >= seq::kMaxSequences)
                        break;
                    si = nextFree;
                }

                const auto& clip = doc.clips[c];
                const bool drum = clip.kitIndex >= 0 && clip.kitIndex < (int) doc.kits.size()
                                  && doc.kits[(size_t) clip.kitIndex].drumRack;
                auto& s = m.seqs[(size_t) si];

                if (s.eventCount() == 0 || c == 0)
                {
                    s.num = clip.num;
                    s.den = (clip.den == 2 || clip.den == 4 || clip.den == 8 || clip.den == 16) ? clip.den : 4;
                    const double beatsPerBar = s.num * 4.0 / s.den;
                    s.bars = juce::jlimit (1, seq::kMaxBars, (int) std::ceil (clip.lengthBeats / beatsPerBar - 1.0e-6));
                    if (doc.tempo > 0.0)
                        s.tempo = juce::jlimit (30.0, 300.0, doc.tempo);
                    if (clip.name.isNotEmpty())
                        s.name = clip.name.toUpperCase().substring (0, 24);
                }

                auto& tr = s.tracks[(size_t) track];
                tr.events.clear();
                tr.program = program;
                if (clip.trackName.isNotEmpty())
                    tr.name = clip.trackName.toUpperCase().substring (0, 16);
                // Live's timing is already in the notes: play them as they are.
                tr.tc.follow = false;
                tr.tc.noteValue = seq::NvOff;

                const int length = s.lengthTicks();
                for (const auto& n : clip.notes)
                {
                    const int pad = n.key - 36;
                    const int tick = (int) std::lround (n.beat * seq::kPpq);
                    if (pad < 0 || pad >= seq::kPadsPerProgram || tick >= length
                        || (int) tr.events.size() >= seq::kMaxEvents)
                    {
                        ++skipped;
                        continue;
                    }

                    seq::Event e;
                    e.tick = juce::jlimit (0, length - 1, tick);
                    e.pad = pad;
                    e.vel = n.velocity;
                    e.prob = juce::jlimit (0, 100, (int) std::lround (n.probability * 100.0f));
                    // Drum pads ring out like the MPC; other clips keep their length.
                    e.dur = drum ? 0 : juce::jmax (1, (int) std::lround (n.length * seq::kPpq));
                    tr.events.push_back (e);
                    ++notes;
                }

                std::sort (tr.events.begin(), tr.events.end(),
                           [] (const seq::Event& x, const seq::Event& y) { return x.tick < y.tick; });
                seqs.push_back (si);
            }
        });

        juce::Array<juce::var> list;
        for (int si : seqs)
            list.add (si);
        if (! seqs.empty())
            beginImport (juce::String (seqs.size()) + " CLIP" + (seqs.size() == 1 ? "" : "S") + " -> SEQ "
                             + juce::String (seqs.front() + 1), name, {}, true);
        o->setProperty ("sequences", list);
        o->setProperty ("notes", notes);
        o->setProperty ("skipped", skipped);
        o->setProperty ("track", track);
        o->setProperty ("ok", true);
        o->removeProperty ("error");
    }
    else if (target == "notes")
    {
        return okResult (false, doc.clips.empty() ? "No MIDI clips in " + name
                                                  : "Could not read the notes in " + name);
    }

    o->setProperty ("tempo", doc.tempo);
    return result;
}
