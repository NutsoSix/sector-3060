/* One sound per pad: the MPC pads and the S-9 pads are the same pads.

   The MPC slot (program x bank x pad) owns the sound and every setting. What the S-9 adds
   (its preamp and DAC, loops, the pad filter, MOD, stereo, its output level) is played by the
   pad's own voices (dsp/Voice.h). The S-9 engine keeps its pages, disks, program and
   auditions; its 16 pads are a view of the bank on screen:
     - a sound put on one (LOAD, CHOP, STRETCH, PRINT, a folder, a disk) lands on the slot;
     - its padN parameters are that bank's settings, so automation and MIDI learn still work.
   KEYS is one instrument across the keyboard: the loaded disk program or a pad's sound. Any pad
   can be one of its keys.

   An older project that used the S-9 pads opens as it was (onePad false) until MERGE is clicked. */

#include "PluginProcessor.h"
#include "S9/S9Processor.h"
#include "S9/Machines.h"
#include "S9/Prefs.h"

#include <juce_cryptography/juce_cryptography.h>

using mpc::PadSnapshot;
using mpc::SampleData;
using S9 = Sector9Processor;

struct S9Source { const S9::Source& source; };       // so the header needs no S-9 class

namespace
{
const S9::Source kNothing;
constexpr int kStrip = 13;
constexpr const char* kStripIds[kStrip] = { "tune", "level", "pan", "out", "choke", "attack", "decay", "sustain", "release", "cutoff", "reso", "velcut", "vellevel" };
enum { sTune, sLevel, sPan, sOut, sChoke, sAttack, sDecay, sSustain, sRelease, sCutoff, sReso, sVelCut, sVelLevel };

float stripValue (const PadSnapshot& s, int k)
{
    switch (k)
    {
        case sTune:     return s.padTuning;
        case sLevel:    return s.padGainDb;
        case sPan:      return s.padPan;
        case sOut:      return s.output > 0 ? (float) (s.output + 1) : 0.0f;     // "Out 3" is the host's OUT 3
        case sChoke:    return (float) juce::jmin ((int) S9::chokeGroups, s.chokeGroup);
        case sAttack:   return s.envAttackMs * 0.001f;
        case sDecay:    return s.decayMs * 0.001f;
        case sSustain:  return s.envSustain;
        case sRelease:  return s.envReleaseMs * 0.001f;
        case sCutoff:   return s.padCutoff;
        case sReso:     return s.padReso;
        case sVelCut:   return s.velCut;
        default:        return s.velLevel;
    }
}

void setStripValue (PadSnapshot& s, int k, float v, const mpc::Params& knobs)
{
    switch (k)
    {
        case sTune:     s.padTuning = juce::jlimit (-24.0f, 24.0f, v); break;
        case sLevel:    s.padGainDb = juce::jlimit (-48.0f, 6.0f, v); break;
        case sPan:      s.padPan = juce::jlimit (-1.0f, 1.0f, v); break;
        case sOut:      s.output = juce::jlimit (0, mpc::kNumAuxOuts, juce::roundToInt (v) - 1); break;
        case sChoke:    s.chokeGroup = juce::jlimit (0, 16, juce::roundToInt (v)); break;
        case sAttack:   s.envAttackMs = juce::jlimit (0.0f, 4000.0f, v * 1000.0f); break;
        case sDecay:    s.decayMs = juce::jlimit (20.0f, 8000.0f, v * 1000.0f); s.ownDecay = true; mpc::stampDecay (s, knobs); break;
        case sSustain:  s.envSustain = juce::jlimit (0.0f, 1.0f, v); break;
        case sRelease:  s.envReleaseMs = v < 0.0005f ? 0.0f : juce::jlimit (1.0f, 8000.0f, v * 1000.0f); break;
        case sCutoff:   s.padCutoff = juce::jlimit (20.0f, 20000.0f, v); break;
        case sReso:     s.padReso = juce::jlimit (0.0f, 1.0f, v); break;
        case sVelCut:   s.velCut = juce::jlimit (0.0f, 1.0f, v); break;
        default:        s.velLevel = juce::jlimit (0.0f, 1.0f, v); break;
    }
}

struct Dac                              // what the S-9's knobs ask for now
{
    int machine = 0, clip = 0;
    float drive = 0.0f;
    bool operator== (const Dac& o) const { return machine == o.machine && clip == o.clip && drive == o.drive; }
    const MachineSpec& spec() const { return machines()[(size_t) juce::jlimit (0, (int) machines().size() - 1, machine)]; }
    bool clean() const { return drive <= 0.0f && spec().bits == 0 && spec().rate <= 0.0; }
};

struct Rendered                         // a sound as that DAC stored it
{
    const SampleData* from = nullptr;
    Dac dac;
    std::unique_ptr<SampleData> sound;
};

std::unique_ptr<SampleData> renderDac (const SampleData& s, const Dac& d)
{
    const auto r = renderForMachine (s.hasSides() ? s.sides : s.buffer, s.sourceRate, s.rootNote, -1, -1, d.spec(), d.drive, (Clip) d.clip);
    auto out = std::make_unique<SampleData>();
    out->renderedFrom = &s;
    out->sourceRate = r.rate;
    out->lengthSeconds = (double) r.length() / juce::jmax (1.0, r.rate);
    out->buffer.setSize (1, r.length());
    if (s.hasSides())
    {
        out->sides = r.data;
        out->buffer.copyFrom (0, 0, r.data, 0, 0, r.length());
        out->buffer.addFrom (0, 0, r.data, 1, 0, r.length());
        out->buffer.applyGain (0.5f);
    }
    else
        out->buffer.copyFrom (0, 0, r.data, 0, 0, r.length());
    return out;
}

bool sameAudio (const SampleData& s, const S9::Source& src)
{
    const bool stereo = src.audio.getNumChannels() > 1;
    if (s.numSamples() != src.audio.getNumSamples() || std::abs (s.sourceRate - src.rate) > 0.01 || s.hasSides() != stereo)
        return false;
    for (int c = 0; c < (stereo ? 2 : 1); ++c)
        if (std::memcmp (stereo ? s.data (c) : s.data(), src.audio.getReadPointer (c), sizeof (float) * (size_t) s.numSamples()) != 0)
            return false;
    return true;
}
}

struct MPC3060AudioProcessor::OneState
{
    // ---- message thread
    std::array<std::array<float, kStrip>, 16> lastParam {}, lastPad {};
    struct Viewed { const SampleData* sound = nullptr; int ls = -2, le = -2, lt = -2; juce::String name; };
    std::array<Viewed, 16> viewed {};
    int viewedBase = -1;
    struct Step { juce::String what; juce::int64 when = 0; int group = 0; std::vector<mpc::SlotBefore> pads; };
    std::vector<Step> undo;
    std::vector<Rendered> rendered;
    struct Retired { std::unique_ptr<SampleData> sound; int64_t blocks, samples; };
    std::vector<Retired> retired;
    bool rendering = false;

    // ---- shared
    std::unique_ptr<S9::PadMod[]> mods { new S9::PadMod[(size_t) mpc::kNumSlots + 1] };      // the last is the disk program's
    std::array<std::atomic<const SampleData*>, mpc::kNumSlots> dac {};                      // null: the slot plays its own sample
    std::atomic<int> viewBase { -1 };                                                      // the slots padN stands for now
    std::array<std::array<std::atomic<float>*, kStrip>, 16> raw {};
    std::atomic<float>* machine = nullptr; std::atomic<float>* drive = nullptr; std::atomic<float>* clip = nullptr;
    std::atomic<float>* output = nullptr; std::atomic<float>* release = nullptr;
    std::array<std::atomic<float>*, 4> macro {};
    std::atomic<int64_t> blocksRun { 0 }, samplesRun { 0 };
    std::atomic<int> uiKey { 0 };

    // ---- audio thread
    double bpm = 120.0, ppq = 0.0, bar = 0.0, ownPpq = 0.0;
    std::array<double, mpc::kNumSlots> lfoPhase {};
    std::array<float, mpc::kNumSlots> lfoHeld {};
    juce::uint32 seed = 987654u;
    struct Target { bool on = false; int slot = -1, key = -1; };       // slot -1: the disk program
    std::array<Target, 128> heldKey {};
    std::array<Target, mpc::kNumSlots> heldPad {};
    int uiSlot = -1;
    int64_t uiAt = 0;

    float random() { seed = seed * 1664525u + 1013904223u; return (float) (seed >> 8) / 8388608.0f - 1.0f; }
    Dac now() const { return { (int) machine->load(), (int) clip->load(), drive->load() }; }

    struct Tone { float tune, level, pan, cutoff, reso, velCut; };
    Tone tone (int slot, const PadSnapshot& ps) const
    {
        const int p = slot - viewBase.load (std::memory_order_acquire);
        if (p >= 0 && p < 16)
        {
            const auto& r = raw[(size_t) p];
            return { r[sTune]->load(), r[sLevel]->load(), r[sPan]->load(), r[sCutoff]->load(), r[sReso]->load(), r[sVelCut]->load() };
        }
        return { ps.padTuning, ps.padGainDb, ps.padPan, ps.padCutoff, ps.padReso, ps.velCut };
    }

    static bool used (const S9::PadMod& m)
    {
        for (const auto& s : m.slots)
            if (s.src.load (std::memory_order_relaxed) != S9::srcOff && s.amount.load (std::memory_order_relaxed) != 0.0f) return true;
        return false;
    }

    struct Mod { double pitch = 0.0, octaves = 0.0; float pan = 0.0f, level = 0.0f, start = 0.0f; };
    /* The S-9's MOD matrix for one voice, `at` samples into the block. */
    Mod mod (int slot, float velocity, float env, double elapsed, double voicePhase, float voiceHeld, float rnd, int at, double sr, const S9& s9) const
    {
        Mod out;
        const auto& m = mods[(size_t) slot];
        const int sync = m.lfoSync.load();
        static constexpr double perBeat[] = { 0.0, 0.5, 1.0, 2.0, 4.0 };
        const double hz = S9::lfoHz (m, bpm), ppqAt = ppq + at * bpm / 60.0 / sr;
        double phase = voicePhase;
        float held = voiceHeld;
        if (m.lfoFree.load() != 0)
        {
            if (sync > 0 && sync < 5)
            {
                const double cycles = ppqAt * perBeat[sync];
                phase = cycles - std::floor (cycles);
                auto h = (juce::uint32) (juce::int64) std::floor (cycles) * 2654435761u ^ (juce::uint32) slot * 40503u;
                h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
                held = (float) (h & 0xFFFFFF) / (float) 0x7FFFFF - 1.0f;
            }
            else
            {
                const double ph = lfoPhase[(size_t) slot] + hz * at / sr;
                phase = ph - std::floor (ph);
                held = lfoHeld[(size_t) slot];
            }
        }
        const int step = m.stepBar.load() != 0 ? ((int) std::floor ((ppqAt - bar) * 4.0) % 16 + 16) % 16
                                               : (int) (elapsed / (sr * 15.0 / bpm)) % 16;
        for (const auto& s : m.slots)
        {
            const int src = s.src.load();
            const float amount = s.amount.load();
            if (src == S9::srcOff || amount == 0.0f) continue;
            const float x = src == S9::srcLfo ? S9::lfoValue (m.lfoShape.load(), phase, held)
                          : src == S9::srcStep ? (float) ((m.steps.load() >> step) & 1)
                          : src == S9::srcVelocity ? velocity
                          : src == S9::srcModWheel ? s9.modWheel.load()
                          : src == S9::srcRandom ? rnd
                          : src == S9::srcEnvelope ? env
                          : src >= S9::srcMacro1 && src <= S9::srcMacro4 ? macro[(size_t) (src - S9::srcMacro1)]->load() : 0.0f;
            const float a = amount * x;
            switch (s.dst.load())
            {
                case S9::dstPitch:  out.pitch += 12.0 * a; break;
                case S9::dstCutoff: out.octaves += 4.0 * a; break;
                case S9::dstPan:    out.pan += a; break;
                case S9::dstLevel:  out.level += 24.0f * a; break;
                case S9::dstStart:  out.start += a; break;
                default: break;
            }
        }
        return out;
    }
};

//==============================================================================
// Set-up and state (message thread)

void MPC3060AudioProcessor::createOnePad()
{
    one = std::make_shared<OneState>();
    auto& o = *one;
    auto& engine = *s9;
    for (int p = 0; p < 16; ++p)
        for (int k = 0; k < kStrip; ++k)
            o.raw[(size_t) p][(size_t) k] = engine.params.getRawParameterValue (S9::padParam (p, kStripIds[k]));
    o.machine = engine.params.getRawParameterValue ("machine");
    o.drive = engine.params.getRawParameterValue ("drive");
    o.clip = engine.params.getRawParameterValue ("clip");
    o.output = engine.params.getRawParameterValue ("output");
    o.release = engine.params.getRawParameterValue ("release");
    for (int m = 0; m < 4; ++m)
        o.macro[(size_t) m] = engine.params.getRawParameterValue ("macro" + juce::String (m + 1));

    engine.onPadSet = [this] (int pad, const S9::Source& src) { padSetFromS9 (pad, { src }); };
    engine.hostUndo = [this] { return undoOnePad(); };
    engine.hostUndoName = [this] { return one->undo.empty() ? juce::String() : one->undo.back().what; };
    engine.hostUndoTime = [this] { return one->undo.empty() ? (juce::int64) 0 : one->undo.back().when; };

    // A new instance starts on the clean machine (the MPC's own DAC follows it), unless PREFS names one.
    if (Prefs::get().startMachine() < 0)
        for (int m = 0; m < (int) machines().size(); ++m)
            if (machines()[(size_t) m].bits == 0 && machines()[(size_t) m].rate <= 0.0)
                if (auto* prm = engine.params.getParameter ("machine"))
                    prm->setValueNotifyingHost (prm->convertTo0to1 ((float) m));
    setOnePad (true);
}

void MPC3060AudioProcessor::setOnePad (bool on)
{
    auto& o = *one;
    o.viewBase.store (-1);
    o.viewedBase = -1;
    onePad.store (on, std::memory_order_release);
    s9->hostOwnsPads.store (on);
    s9->modBase.store (on ? o.mods.get() : nullptr);
    s9->modSlot[S9::numPads].store (mpc::kNumSlots);
    if (on)
    {
        s9->splitKeys.store (false);
        padSource.store (kSrcMpc);
        syncOnePad();
    }
    else
        for (auto& d : o.dac) d.store (nullptr);
}

/* padN parameters <-> the settings of the bank on screen. Called by the timer, and right after
   anything that changes either side. */
void MPC3060AudioProcessor::syncOnePad()
{
    if (one == nullptr || ! onePad.load())
        return;
    auto& o = *one;
    const int base = activeSlotBase();
    const auto knobs = mpc::snapshot (params);

    auto pull = [&] (int from)                       // what a knob, automation or a controller moved
    {
        for (int p = 0; p < 16; ++p)
        {
            bool moved = false;
            for (int k = 0; k < kStrip; ++k)
                moved |= o.raw[(size_t) p][(size_t) k]->load() != o.lastParam[(size_t) p][(size_t) k];
            if (! moved) continue;
            padStore.mutate (from + p, [&] (PadSnapshot& ps)
            {
                for (int k = 0; k < kStrip; ++k)
                    if (const float v = o.raw[(size_t) p][(size_t) k]->load(); v != o.lastParam[(size_t) p][(size_t) k])
                    {
                        setStripValue (ps, k, v, knobs);
                        o.lastParam[(size_t) p][(size_t) k] = v;
                        o.lastPad[(size_t) p][(size_t) k] = stripValue (ps, k);
                    }
            });
        }
    };

    const int shown = o.viewBase.load();
    if (shown >= 0)
        pull (shown);
    if (shown != base)
    {
        o.viewBase.store (-1, std::memory_order_release);
        o.viewedBase = -1;
    }
    for (int p = 0; p < 16; ++p)
    {
        const auto& ps = padStore.read (base + p);
        for (int k = 0; k < kStrip; ++k)
        {
            const float want = stripValue (ps, k);
            auto& last = o.lastPad[(size_t) p][(size_t) k];
            if (shown == base && want == last) continue;
            last = want;
            auto* prm = s9->params.getParameter (S9::padParam (p, kStripIds[k]));
            const float to = prm->convertTo0to1 (prm->getNormalisableRange().snapToLegalValue (want));
            if (std::abs (to - prm->getValue()) > 1.0e-6f)
                prm->setValueNotifyingHost (to);
            o.lastParam[(size_t) p][(size_t) k] = o.raw[(size_t) p][(size_t) k]->load();
        }
        s9->modSlot[(size_t) p].store (base + p);
    }
    o.viewBase.store (base, std::memory_order_release);

    if (s9->onLibraryChanged)                       // an S-9 page is open: it draws all 16
        for (int p = 0; p < 16; ++p) viewOnePad (p);
}

/* The S-9 pages' copy of one pad's sound, for their drawings, CHOP, STRETCH and PRINT. */
void MPC3060AudioProcessor::viewOnePad (int pad)
{
    if (one == nullptr || ! onePad.load())
        return;
    auto& o = *one;
    const int base = activeSlotBase(), slot = base + juce::jlimit (0, 15, pad);
    if (o.viewedBase != base)
    {
        o.viewedBase = base;
        for (auto& v : o.viewed) v = {};
    }
    auto& v = o.viewed[(size_t) (slot - base)];
    const auto* s = samples.get (slot);
    const auto& ps = padStore.read (slot);
    const auto name = s != nullptr ? ps.nameString() : juce::String();
    if (v.sound == s && v.ls == ps.loopStart && v.le == ps.loopEnd && v.lt == ps.loopType && v.name == name)
        return;
    v = { s, ps.loopStart, ps.loopEnd, ps.loopType, name };
    S9::Source src;
    if (s != nullptr)
    {
        src.name = name;
        src.origin = getSampleDirectory().getChildFile (juce::String::fromUTF8 (ps.sampleRef)).getFullPathName();
        src.audio = s->hasSides() ? s->sides : s->buffer;
        src.rate = s->sourceRate;
        src.root = ps.rootNote;
        src.loopStart = ps.loopStart; src.loopEnd = ps.loopEnd; src.loopType = ps.loopType; src.dwellMs = ps.dwellMs;
    }
    s9->viewPad (slot - base, std::move (src));
}

//==============================================================================
// Undo

void MPC3060AudioProcessor::keepForUndo (const juce::String& what, const std::vector<int>& slots, int group)
{
    if (one == nullptr || ! onePad.load())
        return;
    auto& steps = one->undo;
    if (group == 0 || steps.empty() || steps.back().group != group)
    {
        steps.push_back ({ what, juce::Time::getHighResolutionTicks(), group, {} });
        if (steps.size() > 32) steps.erase (steps.begin());
    }
    auto& step = steps.back();
    for (int s : slots)
        if (s >= 0 && s < mpc::kNumSlots && std::none_of (step.pads.begin(), step.pads.end(), [s] (const auto& b) { return b.slot == s; }))
            step.pads.push_back ({ s, padStore.read (s), samples.get (s), missing[(size_t) s].load() });
}

bool MPC3060AudioProcessor::undoOnePad()
{
    if (one->undo.empty())
        return false;
    const auto step = std::move (one->undo.back());
    one->undo.pop_back();
    for (const auto& b : step.pads)
    {
        samples.alias (b.slot, b.sample);
        padStore.mutate (b.slot, [&b] (PadSnapshot& ps) { ps = b.pad; });
        missing[(size_t) b.slot].store (b.missing);
    }
    afterOnePadChange();
    for (const auto& b : step.pads)                  // the S-9 pages see it at once
        if (const int p = b.slot - activeSlotBase(); p >= 0 && p < 16) { one->viewed[(size_t) p] = {}; viewOnePad (p); }
    return true;
}

void MPC3060AudioProcessor::afterOnePadChange()
{
    syncOnePad();
    serviceDac();
}

//==============================================================================
// Sounds

/* A sound's own loop, on a pad that just got it. */
void MPC3060AudioProcessor::adoptLoop (PadSnapshot& ps, int start, int end, int type, int dwell, int root)
{
    const bool looped = start >= 0 && end > start;
    ps.loopStart = looped ? start : -1;
    ps.loopEnd = looped ? end : -1;
    ps.loopType = looped ? juce::jlimit (0, 3, type) : 0;
    ps.dwellMs = looped ? juce::jmax (0, dwell) : 0;
    ps.rootNote = juce::jlimit (0, 127, root);
    if (looped && ps.envReleaseMs == PadSnapshot().envReleaseMs)
        ps.envReleaseMs = 0.0f;                      // a held sound lets go over the global RELEASE
}

/* Puts a sound from the S-9's side (a Source) on a slot; empty clears it. */
bool MPC3060AudioProcessor::installS9Source (int slot, const S9Source& holder, std::function<void (PadSnapshot&)> adjust)
{
    const auto& src = holder.source;
    if (src.audio.getNumSamples() < 2)
    {
        samples.clear (slot);
        missing[(size_t) slot].store (false);
        padStore.mutate (slot, [] (PadSnapshot& ps)
        {
            std::memset (ps.sampleRef, 0, sizeof (ps.sampleRef));
            std::memset (ps.fileName, 0, sizeof (ps.fileName));
            ps.envSustain = 0.0f;
            ps.ownDecay = false;
            adoptLoop (ps, -1, -1, 0, 0, 60);
        });
        return true;
    }

    const auto* had = samples.get (slot);
    const bool same = had != nullptr && sameAudio (*had, src);
    juce::String ref, file;
    if (! same)
    {
        // Kept in the sample library under its own checksum, as every pad's sound is.
        juce::MemoryBlock bytes;
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream> (bytes, false);
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                           .withSampleRate (src.rate)
                                                           .withNumChannels (juce::jmin (2, src.audio.getNumChannels()))
                                                           .withBitsPerSample (32)
                                                           .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
            if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (src.audio, 0, src.audio.getNumSamples()))
                return false;
        }
        ref = juce::MD5 (bytes).toHexString().substring (0, 8) + ".wav";
        const auto owned = getSampleDirectory().getChildFile (ref);
        if (! owned.existsAsFile() && ! owned.replaceWithData (bytes.getData(), bytes.getSize()))
            return false;
        noteSampleMeta (ref, src.name, src.name + ".wav", S9::originFile (src.origin).getFileName());

        auto data = std::make_unique<SampleData>();
        const int n = src.audio.getNumSamples();
        data->sourceRate = src.rate;
        data->lengthSeconds = n / juce::jmax (1.0, src.rate);
        data->name = src.name;
        data->fileName = file = src.name + ".wav";
        data->reference = ref;
        data->buffer.setSize (1, n);
        data->buffer.copyFrom (0, 0, src.audio, 0, 0, n);
        if (src.audio.getNumChannels() > 1)
        {
            data->buffer.addFrom (0, 0, src.audio, 1, 0, n);
            data->buffer.applyGain (0.5f);
            data->sides.setSize (2, n);
            for (int c = 0; c < 2; ++c) data->sides.copyFrom (c, 0, src.audio, c, 0, n);
        }
        mpc::computePeaks (*data);
        if (samples.install (slot, std::move (data)) == nullptr)
            return false;
    }
    missing[(size_t) slot].store (false);
    padStore.mutate (slot, [&] (PadSnapshot& ps)
    {
        if (src.name.isNotEmpty())
            ps.setName (src.name);
        if (! same)
        {
            mpc::PadStateStore::leaveKit (ps, slot);
            PadSnapshot::setText (ps.fileName, sizeof (ps.fileName), file);
            PadSnapshot::setText (ps.sampleRef, sizeof (ps.sampleRef), ref);
            ps.stereo = src.audio.getNumChannels() > 1;
            ps.envSustain = 1.0f;
            ps.ownDecay = false;
            ps.trimStart = 0.0f;
            ps.trimEnd = 1.0f;
            ps.markerCount = 0;
            ps.reverse = false;
        }
        adoptLoop (ps, src.loopStart, src.loopEnd, src.loopType, src.dwellMs, src.root);
        if (adjust) adjust (ps);
    });
    return true;
}

/* CLEAR, CHOP, STRETCH, PRINT, a loop edit, a folder, a file or a disk sample on an S-9 pad. */
void MPC3060AudioProcessor::padSetFromS9 (int pad, const S9Source& holder)
{
    const auto& src = holder.source;
    const int slot = activeSlotBase() + juce::jlimit (0, 15, pad);
    keepForUndo (s9->undoGroupName ((src.empty() ? "clear pad " : "pad ") + juce::String (pad + 1)), { slot }, s9->undoGroupId());
    lastS9SetOk = installS9Source (slot, holder);
    one->viewed[(size_t) (slot - activeSlotBase())] = {};      // the S-9 side holds what it was given
    afterOnePadChange();
}

/* The sounds as the S-9's preamp and DAC store them. One render at a time, off the message thread;
   the pads that share a sample share its render. */
void MPC3060AudioProcessor::serviceDac()
{
    if (one == nullptr || ! onePad.load())
        return;
    auto& o = *one;
    const auto want = o.now();
    const SampleData* todo = nullptr;
    std::vector<const SampleData*> inUse;

    for (int slot = 0; slot < mpc::kNumSlots; ++slot)
    {
        const auto* s = samples.get (slot);
        const SampleData* use = nullptr;
        if (s != nullptr && ! want.clean() && padStore.read (slot).throughDac)
        {
            for (const auto& r : o.rendered)
                if (r.from == s && r.dac == want) { use = r.sound.get(); break; }
            if (use == nullptr)
            {
                if (todo == nullptr) todo = s;
                // Until it is ready the pad plays the last one, if that was the same sample.
                for (const auto& r : o.rendered)
                    if (r.from == s && r.sound.get() == o.dac[(size_t) slot].load()) use = r.sound.get();
            }
        }
        if (o.dac[(size_t) slot].load() != use)
            o.dac[(size_t) slot].store (use, std::memory_order_release);
        if (use != nullptr) inUse.push_back (use);
    }

    // What no pad plays any more is freed once no voice can be reading it.
    const auto blocks = o.blocksRun.load(), run = o.samplesRun.load();
    for (auto it = o.rendered.begin(); it != o.rendered.end();)
    {
        if (std::find (inUse.begin(), inUse.end(), it->sound.get()) != inUse.end() || (it->dac == want && ! want.clean() && o.rendering)) { ++it; continue; }
        o.retired.push_back ({ std::move (it->sound), blocks, run });
        it = o.rendered.erase (it);
    }
    o.retired.erase (std::remove_if (o.retired.begin(), o.retired.end(), [&] (const auto& r)
                     { return blocks >= r.blocks + 3 && run >= r.samples + (int64_t) currentSampleRate; }), o.retired.end());

    if (todo == nullptr || o.rendering)
        return;
    o.rendering = true;
    auto alive = aliveFlag;
    importPool.addJob ([this, alive, todo, want]
    {
        std::shared_ptr<Rendered> r = std::make_shared<Rendered>();
        r->from = todo;                  // the arena keeps samples until the plugin closes
        r->dac = want;
        r->sound = renderDac (*todo, want);
        if (! alive->load (std::memory_order_acquire))
            return;
        juce::MessageManager::callAsync ([this, alive, r]
        {
            if (! alive->load (std::memory_order_acquire))
                return;
            one->rendering = false;
            one->rendered.push_back (std::move (*r));
            serviceDac();
        });
    });
}

bool MPC3060AudioProcessor::dacBusy() const { return one != nullptr && one->rendering; }

//==============================================================================
// Triggers (audio thread; makeTrigger also for the export)

void MPC3060AudioProcessor::addOneToTrigger (int slot, const PadSnapshot& ps, mpc::VoiceTrigger& t, int key) const
{
    const auto& o = *one;
    const auto tone = o.tone (slot, ps);
    t.one = true;
    t.keyNote = key;
    const float keySemis = key >= 0 ? (float) (key - ps.rootNote) : 0.0f;
    const float moved = tone.tune - ps.padTuning + keySemis;      // the knob as it stands this instant
    t.pitchSemis += moved;
    t.padTuning += moved;
    t.tune = tone.tune;
    t.gainDb = tone.level;
    t.pan = tone.pan;
    t.cutoffHz = tone.cutoff;
    t.reso = tone.reso;
    t.velCut = tone.velCut;
    t.velLevel = ps.velLevel;
    t.releaseMs = juce::jlimit (1.0f, 8000.0f, ps.envReleaseMs > 0.0f ? ps.envReleaseMs : o.release->load() * 1000.0f);
    t.attackMs = juce::jlimit (0.0f, 4000.0f, ps.envAttackMs);
    if (! ps.throughBus && ps.output == 0)
        t.output = -1;

    double ratio = 1.0;
    if (ps.throughDac)
    {
        t.trimDb = o.output->load() + 6.0f + s9GainDb.load (std::memory_order_relaxed);    // its -6 dB default is 0 here
        const auto dac = o.now();
        if (! dac.clean())
        {
            t.dacCutoffHz = (float) dac.spec().outCutoffHz;
            t.readMode = dac.spec().interp == Interp::hold ? 0 : dac.spec().interp == Interp::linear ? 1 : 2;
            if (const auto* r = o.dac[(size_t) slot].load (std::memory_order_acquire); r != nullptr && t.sample != nullptr)
            {
                ratio = r->sourceRate / juce::jmax (1.0, t.sample->sourceRate);
                t.sample = r;
            }
        }
    }
    if (t.sample != nullptr && ps.loopStart >= 0 && ps.loopEnd > ps.loopStart)
    {
        const int n = t.sample->numSamples();
        t.loopStart = juce::jlimit (0, juce::jmax (0, n - 2), (int) std::round (ps.loopStart * ratio));
        t.loopEnd = juce::jlimit (t.loopStart + 1, juce::jmax (1, n - 1), (int) std::round (ps.loopEnd * ratio));
        t.loopType = ps.loopType;
        t.dwellMs = ps.dwellMs;
    }
}

float MPC3060AudioProcessor::oneRandom() noexcept { return one->random(); }

void MPC3060AudioProcessor::addModStart (int slot, mpc::VoiceTrigger& t, float rnd, float held) noexcept
{
    auto& o = *one;
    if (! OneState::used (o.mods[(size_t) slot]))
        return;
    t.modStart = juce::jlimit (0.0f, 1.0f, o.mod (slot, t.velocity, 0.0f, 0.0, 0.0, held, rnd, 0, currentSampleRate, *s9).start);
}

/* The machine's voice limit, for the pads that go through its DAC: the oldest gives way. */
void MPC3060AudioProcessor::limitDacVoices (const PadSnapshot& ps) noexcept
{
    const auto dac = one->now();
    if (! ps.throughDac || dac.clean())
        return;
    int sounding = 0;
    mpc::Voice* oldest = nullptr;
    for (auto& v : voices)
        if (v.active && ! v.isFading() && v.sideOf() != 1 && padStore.read (v.slot).throughDac)
        {
            ++sounding;
            if (oldest == nullptr || v.age > oldest->age) oldest = &v;
        }
    if (sounding < dac.spec().voices || oldest == nullptr)
        return;
    const int slot = oldest->slot, key = oldest->keyNote;
    const auto age = oldest->age;
    for (auto& v : voices)
        if (v.active && v.slot == slot && v.keyNote == key && v.age == age)
            v.kill (false);
}

/* Every 32 samples: level, pan, filter and tune as their knobs stand, plus MOD. */
void MPC3060AudioProcessor::controlVoices (int at, int len) noexcept
{
    auto& o = *one;
    const float sr = (float) currentSampleRate;
    const float dacTrim = o.output->load() + 6.0f + s9GainDb.load (std::memory_order_relaxed);
    const auto dac = o.now();

    for (auto& v : voices)
    {
        if (! v.active)
            continue;
        const auto& ps = padStore.read (v.slot);
        const auto* s = samples.get (v.slot);

        // The S-9's DAC or drive changed under the sound: go on with the new copy, or let go.
        if (v.playing() != nullptr && ! v.isFading())
        {
            const auto* r = o.dac[(size_t) v.slot].load (std::memory_order_acquire);
            if (r != nullptr && v.playing() != r && ! dac.clean() && ps.throughDac) { if (! v.swapSample (r)) v.kill (false); }
            else if (r == nullptr && s != nullptr && v.playing() != s) { if (! v.swapSample (s)) v.kill (false); }
            else if (s == nullptr) v.kill (false);
        }

        const auto t = o.tone (v.slot, ps);
        if (t.tune != v.tuneSeen)
        {
            v.movePadTuning (t.tune - v.tuneSeen);
            v.tuneSeen = t.tune;
        }
        OneState::Mod m;
        if (const auto& pm = o.mods[(size_t) v.slot]; OneState::used (pm))
        {
            m = o.mod (v.slot, v.playedVelocity(), v.getEnv(), v.modElapsed, v.modLfoPhase, v.modHeld, v.modRandom, at, currentSampleRate, *s9);
            const double next = v.modLfoPhase + S9::lfoHz (pm, o.bpm) * len / currentSampleRate;
            if (next >= 1.0) v.modHeld = o.random();
            v.modLfoPhase = next - std::floor (next);
        }
        v.modElapsed += len;
        v.setModPitch (m.pitch);
        v.setTone (t.level, t.pan, ps.throughDac ? dacTrim : 0.0f, t.cutoff, t.reso, t.velCut, m.level, m.pan, (float) m.octaves, sr);
        if (v.strip >= 0)
        {
            anvilRack[v.strip].gainL = v.leftAfterStrip();
            anvilRack[v.strip].gainR = v.rightAfterStrip();
        }
    }
}

void MPC3060AudioProcessor::beginOneBlock (double bpm, bool hasPosition, double ppq, double bar) noexcept
{
    auto& o = *one;
    o.bpm = juce::jlimit (20.0, 999.0, bpm);
    o.ppq = hasPosition ? ppq : o.ownPpq;
    o.bar = hasPosition && bar >= -1.0e8 ? bar : std::floor (o.ppq / 4.0) * 4.0;
}

void MPC3060AudioProcessor::endOneBlock (int numSamples) noexcept
{
    auto& o = *one;
    o.ownPpq = o.ppq + numSamples * o.bpm / 60.0 / currentSampleRate;
    for (int slot = 0; slot < mpc::kNumSlots; ++slot)
        if (const auto& m = o.mods[(size_t) slot]; m.lfoFree.load (std::memory_order_relaxed) != 0)
        {
            const double next = o.lfoPhase[(size_t) slot] + S9::lfoHz (m, o.bpm) * numSamples / currentSampleRate;
            if (next >= 1.0) o.lfoHeld[(size_t) slot] = o.random();
            o.lfoPhase[(size_t) slot] = next - std::floor (next);
        }
    o.samplesRun += numSamples;
    ++o.blocksRun;
}

//==============================================================================
// Keys (audio thread)

/* What KEYS plays now: a slot, -1 the disk program, -2 nothing. */
int MPC3060AudioProcessor::keysSlot() const noexcept
{
    const int from = keysFrom.load (std::memory_order_relaxed);
    if (from == kKeysProgram)
        return s9->programZones() > 0 ? -1 : -2;
    return from >= 0 ? activeProgram.load (std::memory_order_relaxed) * mpc::kSlotsPerProgram + juce::jmin (from, mpc::kSlotsPerProgram - 1) : -2;
}

bool MPC3060AudioProcessor::padNeedsRelease (int slot) const noexcept
{
    if (! onePad.load (std::memory_order_relaxed))
        return false;
    const auto& ps = padStore.read (slot);
    return ps.keyOn || (ps.loopStart >= 0 && samples.get (slot) != nullptr);
}

void MPC3060AudioProcessor::playKey (int64_t time, int note, float velocity, bool on, bool fromSeq) noexcept
{
    note = juce::jlimit (0, 127, note);
    auto& held = one->heldKey[(size_t) note];
    if (on)
    {
        const int to = keysSlot();
        held = { to != -2, to, note };
        if (to == -2) return;
        if (to < 0) queueS9Note (time, note, velocity, true);
        else        scheduleNote (time, to, velocity, true, -1, 0.0f, fromSeq, note);
        return;
    }
    // A note-off goes where its note-on went, also when KEYS changed in between.
    if (! held.on) return;
    held.on = false;
    if (held.slot < 0) queueS9Note (time, note, 0.0f, false);
    else               scheduleNote (time, held.slot, 0.0f, false, -1, 0.0f, fromSeq, note);
}

/* True when the message is a key's, or for the S-9 engine. `toPads`: the pads hear it as well. */
bool MPC3060AudioProcessor::routeToKeys (const juce::MidiMessage& msg, int offset, float velocity, bool& toPads) noexcept
{
    const int route = s9Route.load (std::memory_order_relaxed), ch = msg.getChannel();
    const bool keysOnly = (route >= 1 && route <= 16 && ch == route) || route == kS9RouteOnly;
    toPads = ! keysOnly;
    if (! msg.isNoteOnOrOff())
    {
        toPads = true;
        s9Midi.addEvent (msg, offset);              // controllers (MIDI learn, mod wheel), all notes off
        return false;
    }
    const int note = msg.getNoteNumber() & 127;
    const bool padNote = note >= 36 && note <= 99;
    if (! keysOnly && route != kS9RouteAll && padNote)
        return false;
    playKey (sampleClock + offset, note, velocity, msg.isNoteOn(), false);
    return true;
}

/* A pad that is a key: plays its note on KEYS (its own sound, pitched, when KEYS has none).
   False: an ordinary pad. */
bool MPC3060AudioProcessor::padAsKey (int slot, float velocity, bool on, int at, int varType, float varValue) noexcept
{
    if (! onePad.load (std::memory_order_relaxed))
        return false;
    auto& held = one->heldPad[(size_t) slot];
    auto letGo = [&]
    {
        if (! held.on) return;
        held.on = false;
        if (held.slot < 0) { s9Midi.addEvent (juce::MidiMessage::noteOff (1, held.key), at); return; }
        for (auto& v : voices)
            if (v.active && v.slot == held.slot && v.keyNote == held.key) v.noteOff();
    };
    if (! on)
    {
        const bool was = held.on;
        letGo();
        return was;
    }
    const auto& ps = padStore.read (slot);
    letGo();
    if (! ps.keyOn)
        return false;
    int to = keysSlot();
    if (to == -2) to = slot;
    held = { true, to, juce::jlimit (0, 127, ps.keyNote) };
    if (to < 0) s9Midi.addEvent (juce::MidiMessage::noteOn (1, held.key, juce::jlimit (0.0f, 1.0f, velocity)), at);
    else        triggerVoice (to, velocity, varType, varValue, held.key);
    padActivity[(size_t) slot].fetch_add (1, std::memory_order_relaxed);
    padVelocity[(size_t) slot].store (velocity, std::memory_order_relaxed);
    return true;
}

/* A click on the main panel holds a looped or key pad until the mouse is up. */
void MPC3060AudioProcessor::uiPadPressed (int slot, int64_t at) noexcept
{
    uiPadReleased();
    if (padNeedsRelease (slot)) { one->uiSlot = slot; one->uiAt = at; }
}

void MPC3060AudioProcessor::uiPadReleased() noexcept
{
    if (one->uiSlot < 0) return;
    scheduleNote (juce::jmax (sampleClock, one->uiAt + (int64_t) (0.03 * currentSampleRate)), one->uiSlot, 0.0f, false);
    one->uiSlot = -1;
}

/* Pads and keys played on the S-9's pages: heard from the next block on. */
void MPC3060AudioProcessor::takeS9PageNotes (int64_t nextBlock) noexcept
{
    const int base = activeSlotBase();
    for (int i = 0; i < s9->padNoteCount; ++i)
    {
        const auto& n = s9->padNotes[(size_t) i];
        if (n.key >= 0)
            playKey (nextBlock, n.key, n.velocity, n.velocity > 0.0f, false);
        else if (n.velocity > 0.0f || padNeedsRelease (base + n.pad))
            scheduleNote (nextBlock, base + n.pad, n.velocity, n.velocity > 0.0f);
    }
    s9->padNoteCount = 0;
}

void MPC3060AudioProcessor::notePadHit (int slot) noexcept
{
    const int p = slot - one->viewBase.load (std::memory_order_relaxed);
    if (p >= 0 && p < 16)
    {
        ++s9->padHits[(size_t) p];
        s9->lastTriggeredPad = p;
    }
}

//==============================================================================
// State

juce::String MPC3060AudioProcessor::oneModText (int slot) const { return S9::modTextOf (one->mods[(size_t) slot]); }
void MPC3060AudioProcessor::setOneModText (int slot, const juce::String& text) { S9::setModTextOf (one->mods[(size_t) slot], text); }

void MPC3060AudioProcessor::saveOnePad (juce::ValueTree& tree)
{
    syncOnePad();
    tree.setProperty ("onePad", onePad.load(), nullptr);
    if (! onePad.load())
        return;
    tree.setProperty ("keysFrom", keysFrom.load(), nullptr);
    juce::StringArray mods, strip;
    for (int s = 0; s <= mpc::kNumSlots; ++s)
        if (const auto text = oneModText (s); text.isNotEmpty())
            mods.add (juce::String (s) + "=" + text);
    tree.setProperty ("oneMods", mods.joinIntoString ("/"), nullptr);
    for (const auto& v : s9->progStrip) strip.add (juce::String (v.load(), 5));
    tree.setProperty ("programStrip", strip.joinIntoString (","), nullptr);
}

/* Before the S-9's own state is read: whether this project's pads are one. */
void MPC3060AudioProcessor::loadOnePad (const juce::ValueTree& tree)
{
    one->undo.clear();
    for (int s = 0; s <= mpc::kNumSlots; ++s) setOneModText (s, {});
    const bool on = (bool) tree.getProperty ("onePad", false);
    setOnePad (on);
    if (! on)
        return;
    keysFrom.store (juce::jlimit ((int) kKeysOff, mpc::kSlotsPerProgram - 1, (int) tree.getProperty ("keysFrom", (int) kKeysProgram)));
    for (const auto& entry : juce::StringArray::fromTokens (tree.getProperty ("oneMods", {}).toString(), "/", {}))
        if (const int s = entry.upToFirstOccurrenceOf ("=", false, false).getIntValue(); entry.containsChar ('=') && s >= 0 && s <= mpc::kNumSlots)
            setOneModText (s, entry.fromFirstOccurrenceOf ("=", false, false));
    const auto strip = juce::StringArray::fromTokens (tree.getProperty ("programStrip", {}).toString(), ",", {});
    for (int k = 0; k < kStrip && k < strip.size(); ++k)
        s9->progStrip[(size_t) k].store (strip[k].getFloatValue());
}

/* After the S-9's state: a project that never put anything on the S-9 pads is one-pad already. */
void MPC3060AudioProcessor::finishOnePadLoad (const juce::ValueTree& tree)
{
    if (! onePad.load() && ! tree.hasProperty ("onePad"))
    {
        bool usedS9 = s9->missingCount() > 0;
        for (int p = 0; p < 16; ++p) usedS9 |= ! s9->padSource (p).empty();
        const int src = getPadSource();
        const bool program = s9->programZones() > 0;
        if (! usedS9 && (program ? src == kSrcMpcKeys : src == kSrcMpc || src == kSrcSmart || src == kSrcMpcKeys))
            mergeOnePad();
    }
    syncOnePad();
    serviceDac();
}

/* MERGE: an older project's S-9 pads move onto the MPC pads, with their settings, MOD and
   sequencer tracks. Each goes on the same pad of the bank on screen, or of the first bank where
   that pad is free, else on the program's first free pad. */
juce::var MPC3060AudioProcessor::mergeOnePad()
{
    auto* o = new juce::DynamicObject();
    juce::var result (o);
    o->setProperty ("ok", true);
    if (onePad.load())
        return result;

    const int program = activeProgram.load(), first = program * mpc::kSlotsPerProgram, bank = activeBank.load();
    std::array<int, 16> where;
    where.fill (-1);
    std::vector<int> taken;
    auto free = [&] (int slot) { return samples.get (slot) == nullptr && ! missing[(size_t) slot].load()
                                        && padStore.read (slot).sampleRef[0] == 0
                                        && std::find (taken.begin(), taken.end(), slot) == taken.end(); };
    int wanted = 0;
    for (int p = 0; p < 16; ++p)
    {
        if (s9->padSource (p).empty()) continue;
        ++wanted;
        int to = free (first + bank * 16 + p) ? first + bank * 16 + p : -1;
        for (int b = 0; b < mpc::kNumBanks && to < 0; ++b) if (free (first + b * 16 + p)) to = first + b * 16 + p;
        for (int s = 0; s < mpc::kSlotsPerProgram && to < 0; ++s) if (free (first + s)) to = first + s;
        if (to >= 0) { where[(size_t) p] = to; taken.push_back (to); }
    }
    if ((int) taken.size() < wanted)
    {
        o->setProperty ("ok", false);
        o->setProperty ("error", juce::String (wanted) + " S-9 pads need a free pad and this program has only " + juce::String ((int) taken.size())
                                     + ". Choose a program with more room, then MERGE again.");
        return result;
    }

    const auto knobs = mpc::snapshot (params);
    const bool wasKeys = s9->params.getRawParameterValue ("mode")->load() > 0.5f;
    const int keysPad = juce::jlimit (0, 15, (int) s9->params.getRawParameterValue ("keyspad")->load() - 1);
    std::array<std::array<float, kStrip>, 16> strips {};
    std::array<juce::String, 16> mods;
    for (int p = 0; p < 16; ++p)
    {
        for (int k = 0; k < kStrip; ++k) strips[(size_t) p][(size_t) k] = one->raw[(size_t) p][(size_t) k]->load();
        mods[(size_t) p] = S9::modTextOf (s9->padMod (p));
    }

    juce::StringArray labels;
    for (int p = 0; p < 16; ++p)
    {
        const int slot = where[(size_t) p];
        if (slot < 0) continue;
        const bool bus = s9ThroughBus.load();
        const auto& strip = strips[(size_t) p];
        if (! installS9Source (slot, { s9->padSource (p) }, [&] (PadSnapshot& ps)
            {
                /* Its own rig, all neutral: the MPC's PUNCH, STRETCH and matrix never touched it,
                   and it follows those knobs from here on. */
                ps.elasticMemory = true;
                ps.stretchRatio = 1.0f; ps.formantSemis = ps.punch = ps.pitchSemis = 0.0f;
                for (auto& a : ps.matrixAmounts) a = 0.0f;
                ps.matrixAmount = 0.0f;
                ps.matrixDest = juce::jlimit (0, mpc::NamMatrix::kDestinations - 1, knobs.matrixDest);
                for (int k = 0; k < kStrip; ++k) setStripValue (ps, k, strip[(size_t) k], knobs);
                ps.padGainDb = juce::jlimit (-48.0f, 6.0f, strip[sLevel] - 3.0f);   // the MPC's centre is 3 dB down
                ps.chokeGroup = strip[sChoke] > 0.5f ? juce::jmin (16, 8 + (int) strip[sChoke]) : 0;
                ps.velocityCurve = 0.0f;
                ps.throughDac = true;
                ps.throughBus = bus;
                mpc::stampRig (ps, knobs);
            }))
        {
            o->setProperty ("ok", false);
            o->setProperty ("error", "Could not write " + s9->padSource (p).name + " to the sample library");
            for (int q = 0; q < p; ++q)
                if (where[(size_t) q] >= 0) installS9Source (where[(size_t) q], { kNothing });
            return result;
        }
        labels.add (juce::String::charToString ((juce::juce_wchar) ('A' + (slot - first) / 16)) + juce::String ((slot - first) % 16 + 1).paddedLeft ('0', 2));
    }

    // Sequencer tracks that played S-9 pads play the same pads here.
    if (! wasKeys && wanted > 0)
        editModel ([&] (mpc::seq::Model& m)
        {
            for (auto& seq : m.seqs)
                for (auto& track : seq.tracks)
                    if (track.program == mpc::kS9Program && ! track.events.empty())
                    {
                        track.program = program;
                        std::vector<std::remove_reference_t<decltype (track.events[0])>> kept;
                        for (auto e : track.events)
                            if (e.pad < 16 && where[(size_t) e.pad] >= 0) { e.pad = (decltype (e.pad)) (where[(size_t) e.pad] - first); kept.push_back (e); }
                        track.events = std::move (kept);
                    }
        });

    const auto keyMod = mods[(size_t) keysPad];
    for (int k = 0; k < kStrip; ++k) s9->progStrip[(size_t) k].store (strips[(size_t) keysPad][(size_t) k]);
    keysFrom.store (s9->programZones() == 0 && wasKeys && where[(size_t) keysPad] >= 0 ? where[(size_t) keysPad] - first : (int) kKeysProgram);
    setOnePad (true);
    for (int p = 0; p < 16; ++p)
        if (where[(size_t) p] >= 0) setOneModText (where[(size_t) p], mods[(size_t) p]);
    setOneModText (mpc::kNumSlots, keyMod);
    for (auto& v : one->viewed) v = {};
    for (int p = 0; p < 16; ++p) viewOnePad (p);
    serviceDac();
    o->setProperty ("moved", (int) taken.size());
    o->setProperty ("note", taken.empty() ? juce::String ("The pads are one now")
                                          : juce::String ((int) taken.size()) + " S-9 pad" + (taken.size() == 1 ? "" : "s") + " moved to " + labels.joinIntoString (" "));
    return result;
}

//==============================================================================
// The main page

void MPC3060AudioProcessor::addOnePadState (juce::DynamicObject& o, int slot) const
{
    const auto& ps = padStore.read (slot);
    const auto* s = samples.get (slot);
    o.setProperty ("onePad", onePad.load());
    o.setProperty ("frames", s != nullptr ? s->numSamples() : 0);
    o.setProperty ("loopStart", ps.loopStart);
    o.setProperty ("loopEnd", ps.loopEnd);
    o.setProperty ("loopType", ps.loopStart >= 0 ? ps.loopType : -1);
    o.setProperty ("rootNote", ps.rootNote);
    o.setProperty ("keyOn", ps.keyOn);
    o.setProperty ("keyNote", ps.keyNote);
    o.setProperty ("throughDac", ps.throughDac);
    o.setProperty ("throughBus", ps.throughBus);
    o.setProperty ("stereo", ps.stereo);
    o.setProperty ("hasStereo", s != nullptr && s->hasSides());
    o.setProperty ("padCutoff", ps.padCutoff);
    o.setProperty ("padReso", ps.padReso);
    o.setProperty ("velCut", ps.velCut);
    o.setProperty ("velLevel", ps.velLevel);
}

void MPC3060AudioProcessor::readOnePadState (const juce::var& state, PadSnapshot& ps)
{
    auto num = [&state] (const char* id, double fallback) { return state.hasProperty (id) ? (double) state.getProperty (id, fallback) : fallback; };
    ps.padCutoff = juce::jlimit (20.0f, 20000.0f, (float) num ("padCutoff", ps.padCutoff));
    ps.padReso = juce::jlimit (0.0f, 1.0f, (float) num ("padReso", ps.padReso));
    ps.velCut = juce::jlimit (0.0f, 1.0f, (float) num ("velCut", ps.velCut));
    ps.velLevel = juce::jlimit (0.0f, 1.0f, (float) num ("velLevel", ps.velLevel));
    ps.throughDac = (bool) state.getProperty ("throughDac", ps.throughDac);
    ps.throughBus = (bool) state.getProperty ("throughBus", ps.throughBus);
    ps.keyOn = (bool) state.getProperty ("keyOn", ps.keyOn);
    ps.keyNote = juce::jlimit (0, 127, (int) num ("keyNote", ps.keyNote));
    ps.rootNote = juce::jlimit (0, 127, (int) num ("rootNote", ps.rootNote));
    ps.stereo = (bool) state.getProperty ("stereo", ps.stereo);
}

juce::var MPC3060AudioProcessor::onePadCommand (const juce::String& cmd, const juce::var& a)
{
    auto answer = [] (bool ok, const juce::String& text = {})
    {
        auto* r = new juce::DynamicObject();
        r->setProperty ("ok", ok);
        if (text.isNotEmpty()) r->setProperty (ok ? "note" : "error", text);
        return juce::var (r);
    };
    const int pad = juce::jlimit (0, 15, (int) a.getProperty ("pad", getSelectedPad()));
    const int base = activeSlotBase(), slot = base + pad;

    if (cmd == "oneMerge")
        return mergeOnePad();
    if (cmd == "onePadUp")                  // the mouse let go of a main-panel pad
    {
        pushEvent ({ 5 });
        return answer (true);
    }
    if (! onePad.load())
        return answer (false, "This project keeps the MPC and S-9 pads apart. Click MERGE first.");

    if (cmd == "oneKeys")                   // what KEYS plays: "program", "off", or this pad's sound
    {
        const auto from = a.getProperty ("from", "pad").toString();
        if (from == "pad" && samples.get (slot) == nullptr)
            return answer (false, "The pad is empty");
        keysFrom.store (from == "program" ? (int) kKeysProgram : from == "off" ? (int) kKeysOff : slot % mpc::kSlotsPerProgram);
        return answer (true);
    }
    if (cmd == "oneKeyPads")                // the bank's 16 pads as 16 keys from `root`, or pads again
    {
        const bool on = (bool) a.getProperty ("on", true);
        const int root = juce::jlimit (0, 112, (int) a.getProperty ("root", 60));
        std::vector<int> all;
        for (int p = 0; p < 16; ++p) all.push_back (base + p);
        keepForUndo (on ? "16 pads = 16 keys" : "keys off", all);
        for (int p = 0; p < 16; ++p)
            padStore.mutate (base + p, [&] (PadSnapshot& ps) { ps.keyOn = on; if (on) ps.keyNote = root + p; });
        return answer (true);
    }
    if (cmd == "oneProgramParam")           // the disk program's own strip: level, pan, envelope, filter
    {
        const auto id = a.getProperty ("id", "").toString();
        for (int k = 0; k < kStrip; ++k)
            if (id == kStripIds[k])
            {
                auto* prm = s9->params.getParameter (S9::padParam (0, kStripIds[k]));      // for its range
                const float v = (bool) a.getProperty ("def", false) ? prm->getDefaultValue() : juce::jlimit (0.0f, 1.0f, (float) (double) a.getProperty ("v", 0.0));
                s9->progStrip[(size_t) k].store (prm->convertFrom0to1 (v));
                return answer (true);
            }
        return answer (false, "No such control");
    }
    return answer (false, "Unknown command " + cmd);
}

/* A strip value of the disk program, 0..1, for its knobs. */
float MPC3060AudioProcessor::programStripValue (const juce::String& id) const
{
    for (int k = 0; k < kStrip; ++k)
        if (id == kStripIds[k])
            return s9->params.getParameter (S9::padParam (0, kStripIds[k]))->convertTo0to1 (s9->progStrip[(size_t) k].load());
    return 0.0f;
}

void MPC3060AudioProcessor::addOnePadSnapshot (juce::DynamicObject& root) const
{
    root.setProperty ("onePad", onePad.load());
    if (! onePad.load())
    {
        int n = 0;
        for (int p = 0; p < 16; ++p) n += s9->padSource (p).empty() ? 0 : 1;
        root.setProperty ("s9PadsToMerge", n);
        return;
    }
    const int from = keysFrom.load(), base = activeSlotBase();
    root.setProperty ("keysFrom", from);
    root.setProperty ("keysName", from == kKeysProgram ? s9->programName()
                                  : from >= 0 ? padStore.read (activeProgram.load() * mpc::kSlotsPerProgram + from).nameString() : juce::String());
    juce::Array<juce::var> keys, loops;
    for (int p = 0; p < 16; ++p)
    {
        const auto& ps = padStore.read (base + p);
        keys.add (ps.keyOn ? ps.keyNote : -1);
        loops.add (ps.loopStart >= 0 && samples.get (base + p) != nullptr);
    }
    root.setProperty ("padKeys", keys);
    root.setProperty ("padLoops", loops);
}
