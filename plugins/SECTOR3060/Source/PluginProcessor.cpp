#include "PluginProcessor.h"
#include "UserFolder.h"
#include "PluginEditor.h"
#include "S9Host.h"
#include "S9/S9Processor.h"

#include <juce_cryptography/juce_cryptography.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace
{
constexpr int kNumPads = mpc::kNumPads;


juce::String statusToString (int status)
{
    switch (status)
    {
        case 1: return "loaded";
        case 2: return "approx";
        case 3: return "bypassed";
        case 4: return "loading";
        case 5: return "error";
        default: return "none";
    }
}

bool isSupportedSampleExtension (const juce::String& extension)
{
    const auto ext = extension.toLowerCase();
    return ext == ".wav" || ext == ".aif" || ext == ".aiff"
        || ext == ".flac" || ext == ".ogg";
}

juce::var sampleResult (bool ok, int pad, const juce::String& name,
                        double seconds, const juce::String& error = {})
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("ok", ok);
    o->setProperty ("pad", pad);
    o->setProperty ("name", name);
    o->setProperty ("seconds", seconds);
    o->setProperty ("error", error);
    return juce::var (o);
}
} // namespace

/* Main stereo out plus OUT 2 … 9 (v1.5.0 separate outputs, off until the
   host enables them). */
juce::AudioProcessor::BusesProperties MPC3060AudioProcessor::makeBuses()
{
    auto buses = BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true);

    for (int i = 0; i < mpc::kNumAuxOuts; ++i)
        buses = buses.withOutput ("Out " + juce::String (i + 2), juce::AudioChannelSet::stereo(), false);

    return buses;
}

//==============================================================================
MPC3060AudioProcessor::MPC3060AudioProcessor()
    : AudioProcessor (makeBuses()),
      apvts (*this, nullptr, "MPC3060", mpc::makeLayout())
{
    params.cache (apvts);
    formatManager.registerBasicFormats();

    for (auto& m : missing)
        m.store (false, std::memory_order_relaxed);

    for (auto& a : padActivity)
        a.store (0, std::memory_order_relaxed);

    for (auto& v : padVelocity)
        v.store (0.0f, std::memory_order_relaxed);

    aliveFlag = std::make_shared<std::atomic<bool>> (true);

    apvts.state.setProperty ("mpcVersion", 3, nullptr);
    apvts.state.setProperty ("activeBank", 0, nullptr);
    apvts.state.setProperty ("selectedPad", 0, nullptr);
    apvts.state.setProperty ("mpcMatrixAmounts", matrixMemory.encode(), nullptr);

    seqParam = apvts.getRawParameterValue ("seq_number");
    pRefOn    = apvts.getRawParameterValue ("ref_on");
    pRefRoom  = apvts.getRawParameterValue ("ref_room");
    pRefStage = apvts.getRawParameterValue ("ref_stage");
    pRefWall  = apvts.getRawParameterValue ("ref_wall");
    pRefMix   = apvts.getRawParameterValue ("ref_mix");
    for (int t = 0; t < mpc::seq::kTracks; ++t)
        muteParams[(size_t) t] = apvts.getRawParameterValue ("track_mute_" + juce::String (t + 1));

    publishModel();
    createS9Engine();   // SECTOR 3060: the SECTOR-9 engine and its s9_ parameters
    startTimerHz (30);
}

MPC3060AudioProcessor::~MPC3060AudioProcessor()
{
    stopTimer();

    if (aliveFlag != nullptr)
        aliveFlag->store (false, std::memory_order_release);

    namPool.removeAllJobs (true, 5000);
    activeNamLPtr.store (nullptr, std::memory_order_release);
    activeNamRPtr.store (nullptr, std::memory_order_release);

    importPool.removeAllJobs (true, 2000);
    destroyS9Engine();
}

//==============================================================================
void MPC3060AudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    currentBlockSize = juce::jmax (1, samplesPerBlock);

    for (auto& v : voices)
    {
        v.kill (true);
        v.active = false;
    }
    anvilRack.reset();

    jitter.prepare (currentSampleRate);
    drive.prepare (currentSampleRate);
    converter.prepare (currentSampleRate);
    engineTone.prepare (currentSampleRate);
    filter.prepare (currentSampleRate);
    limiter.prepare (currentSampleRate);
    refSys.prepare (currentSampleRate);
    refDryL.assign ((size_t) juce::jmax (64, currentBlockSize), 0.0f);
    refDryR.assign ((size_t) juce::jmax (64, currentBlockSize), 0.0f);
    refWasOn = false;

    if (activeNamL != nullptr)
        activeNamL->reconfigure (currentSampleRate, currentBlockSize);

    if (activeNamR != nullptr)
        activeNamR->reconfigure (currentSampleRate, currentBlockSize);

    earlySamples.store ((int) std::lround (mpc::kEarlyMs * 0.001 * currentSampleRate),
                        std::memory_order_relaxed);
    noteQueueCount = 0;
    uiTriggerCount = 0;
    sampleClock = 0;
    pastL.assign ((size_t) currentBlockSize, 0.0f);
    pastR.assign ((size_t) currentBlockSize, 0.0f);
    wasPlaying = false;
    liveAnchor = lastLiveNote = -1;
    noteDelay.fill (0);
    noteOnAt.fill (0);

    auxDelay.assign ((size_t) mpc::kNumAuxOuts * 2 * kAuxDelaySize, 0.0f);
    auxDelayPos = 0;
    seqWasRunning = false;
    freeWasPlaying = false;
    lastRepeatMask = 0;
    clickRemaining = 0;
    clickAt = -1;

    updateLatency();

    if (namPath.isNotEmpty() && activeNamL == nullptr
        && ! namLoading.load (std::memory_order_relaxed))
    {
        const auto path = namPath;
        auto alive = aliveFlag;

        juce::MessageManager::callAsync ([this, path, alive]
        {
            if (alive == nullptr || ! alive->load())
                return;

            if (activeNamL == nullptr && ! namLoading.load (std::memory_order_relaxed))
                loadNamModelFromFile (juce::File (path));
        });
    }

    prepareS9 (currentSampleRate, currentBlockSize);

    voiceCount.store (0);
    meterL.store (0.0f);
    meterR.store (0.0f);
    gainReduction.store (0.0f);
}

void MPC3060AudioProcessor::releaseResources()
{
    importPool.removeAllJobs (false, 1000);
}

bool MPC3060AudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    if (layouts.getMainInputChannelSet() != juce::AudioChannelSet::disabled())
        return false;

    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    for (int i = 1; i < layouts.outputBuses.size(); ++i)
    {
        const auto& set = layouts.outputBuses.getReference (i);
        if (set != juce::AudioChannelSet::disabled() && set != juce::AudioChannelSet::stereo())
            return false;
    }

    return true;
}

//==============================================================================
void MPC3060AudioProcessor::pushEvent (const UiEvent& e)
{
    const int w = uiWrite.load (std::memory_order_relaxed);
    const int r = uiRead.load (std::memory_order_acquire);

    if (w - r >= kEventCapacity)
        return;

    uiEvents[(size_t) (w % kEventCapacity)] = e;
    uiWrite.store (w + 1, std::memory_order_release);
}

void MPC3060AudioProcessor::drainEvents()
{
    int r = uiRead.load (std::memory_order_acquire);
    const int w = uiWrite.load (std::memory_order_acquire);

    while (r != w)
    {
        const auto e = uiEvents[(size_t) (r % kEventCapacity)];
        ++r;

        switch (e.type)
        {
            case 0:
            case 4:
            {
                /* Played by processBlock(), which may groove them (LIVE),
                   record them and map them through 16 LEVELS. Type 0 is a
                   main-panel pad of the active bank, type 4 a program pad. */
                const int programPad = e.type == 0
                    ? activeBank.load (std::memory_order_relaxed) * kNumPads + juce::jlimit (0, kNumPads - 1, e.pad)
                    : juce::jlimit (0, mpc::kSlotsPerProgram - 1, e.pad);
                const int slot = activeProgram.load (std::memory_order_relaxed) * mpc::kSlotsPerProgram + programPad;

                if (uiTriggerCount < (int) uiTriggers.size())
                    uiTriggers[(size_t) uiTriggerCount++] = { slot, e.velocity, programPad, e.varType, e.varValue, e.type == 0 };
                else
                    triggerVoice (slot, e.velocity, e.varType, e.varValue);
                break;
            }
            case 1: selectedPad.store (juce::jlimit (0, kNumPads - 1, e.pad)); break;
            case 2: activeBank.store (juce::jlimit (0, mpc::kNumBanks - 1, e.pad)); break;
            case 5: uiUpAfter = uiTriggerCount; break;
            case 3:
                noteQueueCount = 0;
                for (auto& v : voices)
                    v.kill (true);
                anvilRack.reset();
                break;
            default: break;
        }
    }

    uiRead.store (r, std::memory_order_release);
}

//==============================================================================
/* A hit on a pad with ANVIL on: its strip takes over level, pan and output. */
static void setUpAnvilStrip (mpc::AnvilStrip& s, const mpc::Voice& v, const mpc::VoiceTrigger& t,
                             const mpc::AnvilSettings& settings, double sampleRate) noexcept
{
    s.chokeGroup = t.chokeGroup;
    s.output = t.output;
    s.gainL = v.leftAfterStrip();
    s.gainR = v.rightAfterStrip();
    s.hit (settings, t.velocity, v.velocityGain(), t.decayMs, sampleRate);
}

void MPC3060AudioProcessor::triggerVoice (int slot, float velocity, int varType, float varValue, int key)
{
    if (slot < 0 || slot >= mpc::kNumSlots)
        return;

    const int pad = slot % kNumPads;
    const auto ps = padStore.read (slot);

    // Mute / choke groups act inside one program.
    if (ps.chokeGroup > 0)
    {
        for (auto& v : voices)
            if (v.active && v.chokeGroup == ps.chokeGroup && v.slot != slot
                && v.slot / mpc::kSlotsPerProgram == slot / mpc::kSlotsPerProgram)
                v.kill (false);
        anvilRack.choke (ps.chokeGroup, slot, mpc::kSlotsPerProgram, currentSampleRate);
    }

    for (auto& v : voices)
        if (v.active && v.slot == slot && v.keyNote == key)
            v.retrigger();

    const bool merged = onePad.load (std::memory_order_relaxed);
    if (merged)
        limitDacVoices (ps);

    auto freeVoice = [this]() -> int
    {
    int index = -1;

    for (int i = 0; i < (int) voices.size(); ++i)
        if (! voices[(size_t) i].active) { index = i; break; }

    if (index < 0)
    {
        /* Prefer the quietest voice; on a tie prefer the oldest so a held
           long sample is not stolen over and over. */
        int quietest = 0;
        for (int i = 1; i < (int) voices.size(); ++i)
        {
            const float candidate = voices[(size_t) i].getEnv();
            const float best = voices[(size_t) quietest].getEnv();

            if (candidate < best - 1.0e-5f
                || (std::abs (candidate - best) <= 1.0e-5f
                    && voices[(size_t) i].age > voices[(size_t) quietest].age))
                quietest = i;
        }
        index = quietest;
    }
    return index;
    };

    mpc::VoiceTrigger t;
    makeTrigger (slot, pad, velocity, t, varType, varValue, key);

    if (ps.anvil.on)
        t.strip = anvilRack.claim (slot, voices);

    const float rnd = merged ? oneRandom() : 0.0f, held = merged ? oneRandom() : 0.0f;
    if (merged)
        addModStart (slot, t, rnd, held);

    // A stereo sound is two voices, left and right; ANVIL's strip is mono.
    const bool stereo = merged && ps.stereo && t.strip < 0 && t.sample != nullptr && t.sample->hasSides();
    for (int side = stereo ? 0 : -1; side < (stereo ? 2 : 0); ++side)
    {
        auto& v = voices[(size_t) freeVoice()];
        t.side = side;
        v.trigger (t, currentSampleRate);
        v.modRandom = rnd;
        v.modHeld = held;
        v.prepareBlock (activeRenderContext);

        if (t.strip >= 0)
            setUpAnvilStrip (anvilRack[t.strip], v, t, ps.anvil, currentSampleRate);
    }

    if (key >= 0)
        return;                          // the pad that is the key lights up, not the sound's own
    if (merged)
        notePadHit (slot);
    padActivity[(size_t) slot].fetch_add (1, std::memory_order_relaxed);
    padVelocity[(size_t) slot].store (t.velocity, std::memory_order_relaxed);
}

/* One trigger recipe for the audio thread and the offline (drag-to-DAW)
   renderer, so an exported pad sounds like the pad. Allocation-free. */
void MPC3060AudioProcessor::makeTrigger (int slot, int pad, float velocity,
                                         mpc::VoiceTrigger& t, int varType, float varValue, int key) const
{
    const auto ps = padStore.read (slot);

    const auto global = mpc::snapshot (params);

    /* A captured pad plays its stored values plus the turn of the main knobs
       since then, through its own matrix target (PadRig.h). */
    const auto p = mpc::padParams (ps, global);

    t = mpc::VoiceTrigger();
    t.slot = slot;
    t.pad = pad;
    t.velocity = juce::jlimit (0.0f, 1.0f, velocity);
    t.pitchSemis = juce::jlimit (-36.0f, 36.0f, p.pitchSemis) + ps.padTuning;
    /* Pad ADSR decay. A captured pad owns its absolute decay (ENV D handle or
       PAD EDIT). Until capture, a sampled pad follows the live DECAY knob and a
       factory voice keeps the per-pad kit multiplier. The old code only used
       the multiplier, so the ENV decay handle never reached the voice. */
    const bool hasSample = samples.get (slot) != nullptr;
    float decaySource = juce::jlimit (20.0f, 4000.0f, p.decayEffectiveMs);

    if (ps.elasticMemory || ps.ownDecay)
    {
        /* Keep the captured (or disk-set) pad decay, but let the matrix's ENV DECAY route
           still scale it. Without the ratio a captured pad would silently
           ignore that destination. */
        const float base = juce::jmax (20.0f, p.decayMs);
        const float matrixRatio = juce::jlimit (0.05f, 20.0f,
                                                p.decayEffectiveMs / base);
        decaySource = juce::jlimit (20.0f, 4000.0f, mpc::padDecayNow (ps, global) * matrixRatio);
    }
    else if (! hasSample)
        decaySource *= juce::jmax (0.1f, ps.padDecay);

    // 16 LEVELS: DECAY scales the pad's decay for this hit.
    if (varType == mpc::seq::VarDecay)
        decaySource = juce::jlimit (20.0f, 8000.0f, decaySource * juce::jlimit (0.05f, 4.0f, varValue));

    // ANVIL: a harder hit can ring longer (or shorter).
    if (ps.anvil.on)
        decaySource = juce::jlimit (20.0f, 8000.0f, decaySource * mpc::anvilVelDecay (ps.anvil, t.velocity));

    t.decayMs = juce::jlimit (20.0f, 8000.0f, decaySource);
    t.sustain = juce::jlimit (0.0f, 1.0f, ps.envSustain);
    t.stretchRatio = juce::jlimit (0.25f, 3.0f, p.stretchRatio);

    /* v1.4.1: an imported sample at full sustain still answers DECAY and the
       matrix ENV DECAY route, relative to the length of its slice. */
    if (const auto* s = samples.get (slot); s != nullptr && s->lengthSeconds > 0.0
                                            && ! (onePad.load (std::memory_order_relaxed) && ps.loopStart >= 0))   // a loop has no length
    {
        double span = (double) juce::jlimit (0.0f, 1.0f, ps.trimEnd)
                    - (double) juce::jlimit (0.0f, 1.0f, ps.trimStart);
        if (span <= 0.0)
            span = 1.0;

        const double speed = std::pow (2.0, juce::jlimit (-36.0, 36.0,
                                 (double) p.pitchSemis + (double) ps.padTuning) / 12.0)
                           * (double) p.clockRatio();
        const double sliceSeconds = s->lengthSeconds * span * (double) t.stretchRatio
                                  / juce::jmax (1.0e-3, speed);

        const auto shape = mpc::sampleDecayShape (decaySource, t.sustain, sliceSeconds);
        t.decayMs = shape.decayMs;
        t.sustain = shape.sustain;
    }

    t.followLive = true;
    t.padTuning = ps.padTuning;

    // 16 LEVELS: TUNE adds semitones, FILTER sets a per-hit low-pass.
    if (varType == mpc::seq::VarTune)
    {
        const float semis = juce::jlimit (-24.0f, 24.0f, varValue);
        t.pitchSemis += semis;
        t.padTuning += semis;
    }
    else if (varType == mpc::seq::VarFilter)
    {
        t.filterHz = juce::jlimit (40.0f, 20000.0f, varValue);
    }

    if (ps.anvil.on)
    {
        const float semis = mpc::anvilVelSemis (ps.anvil, t.velocity);
        t.pitchSemis += semis;
        t.padTuning += semis;
        t.dropSemis = ps.anvil.drop + semis;
        t.dropMs = ps.anvil.dropMs;
    }

    t.output = juce::jlimit (0, mpc::kNumAuxOuts, ps.output);
    t.gainDb = ps.padGainDb;
    t.pan = ps.padPan;
    t.trimStart = ps.trimStart;
    t.trimEnd = ps.trimEnd;
    t.reverse = ps.reverse;
    t.synthType = ps.synthType;
    t.chokeGroup = ps.chokeGroup;
    t.punch = juce::jlimit (0.0f, 100.0f, p.punchEffective);
    t.velocityCurve = ps.velocityCurve;
    t.formantSemis = juce::jlimit (-12.0f, 12.0f, p.formantEffective);
    t.attackMs = juce::jlimit (0.0f, 2000.0f, ps.envAttackMs);
    t.releaseMs = juce::jlimit (1.0f, 4000.0f, ps.envReleaseMs);
    t.sample = samples.get (slot);

    t.warpCount = juce::jlimit (0, (int) mpc::kMaxMarkers, ps.markerCount);

    for (int i = 0; i < t.warpCount; ++i)
    {
        t.warp[i].source = juce::jlimit (0.0f, 1.0f, ps.markers[i].position);
        t.warp[i].target = juce::jlimit (0.0f, 1.0f, ps.markers[i].targetTime);
    }

    if (onePad.load (std::memory_order_relaxed))
        addOneToTrigger (slot, ps, t, key);
}

//==============================================================================
/* v1.6.0 REFERENCE SYSTEM: the master on an ultra-high-end hi-fi rig in a
   listening room (dsp/ReferenceSystem.h), with a dry / wet Mix. Off costs
   nothing; switching it on starts from a clean state. Blocks longer than
   prepared are done in pieces (no allocation on the audio thread). */
void MPC3060AudioProcessor::processReferenceSystem (float* l, float* r, int n) noexcept
{
    if (pRefOn == nullptr || pRefRoom == nullptr || pRefStage == nullptr || pRefWall == nullptr || pRefMix == nullptr)
        return;
    const bool on = pRefOn->load (std::memory_order_relaxed) > 0.5f;
    if (! on || refDryL.empty()) { refWasOn = false; return; }
    if (! refWasOn) { refSys.reset(); refWasOn = true; }

    const mpc::ReferenceSystem::Params rp { pRefRoom->load (std::memory_order_relaxed) * 0.01f,
                                            pRefStage->load (std::memory_order_relaxed) * 0.01f,
                                            pRefWall->load (std::memory_order_relaxed) * 0.01f };
    const float wet = juce::jlimit (0.0f, 1.0f, pRefMix->load (std::memory_order_relaxed) * 0.01f);
    const int cap = (int) refDryL.size();
    for (int done = 0; done < n;)
    {
        const int m = juce::jmin (cap, n - done);
        float* L = l + done; float* R = r + done;
        if (wet < 1.0f)
        {
            std::copy (L, L + m, refDryL.data());
            std::copy (R, R + m, refDryR.data());
        }
        refSys.process (L, R, m, rp);
        if (wet < 1.0f)
            for (int i = 0; i < m; ++i)
            {
                L[i] = refDryL[(size_t) i] + wet * (L[i] - refDryL[(size_t) i]);
                R[i] = refDryR[(size_t) i] + wet * (R[i] - refDryR[(size_t) i]);
            }
        done += m;
    }
}

void MPC3060AudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;

    const auto blockStart = juce::Time::getHighResolutionTicks();

    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0)
        return;

    buffer.clear();

    mpc::RenderContext ctx;
    ctx.sampleRate = currentSampleRate;
    ctx.clockHz = 40000.0;
    ctx.zohRead = true;
    activeRenderContext = ctx;

    drainEvents();

    const auto p = mpc::snapshot (params);

    ctx.clockHz = p.masterClock;
    ctx.jitterFactor = jitter.next (p.jitterPct);
    ctx.zohRead = p.engineMode == 0;
    // v1.4: clock is tape speed against the engine's own rate, and each stored
    // sample is held in the machine's word (12-bit non-linear / 16-bit).
    ctx.nativeClockHz = p.engineMode == 0 ? 40000.0 : 44100.0;
    ctx.storeBits = p.engineMode == 0 ? p.bitsEffective : 16;
    ctx.compandPct = p.engineMode == 0 ? p.compand : 0.0f;
    activeRenderContext = ctx;
    engineTone.setClock (p.masterClock);

    for (auto& v : voices)
    {
        if (! v.active)
            continue;

        // Every pad follows the knobs while it sounds; a captured pad adds
        // their turn to its own values.
        if (padStore.read (v.slot).elasticMemory)
        {
            const auto own = mpc::padParams (mpc::PadSnapshot (padStore.read (v.slot)), p);
            v.setLive (own.pitchSemis, own.formantEffective, own.punchEffective, own.stretchRatio);
        }
        else
        {
            v.setLive (p.pitchSemis, p.formantEffective, p.punchEffective, p.stretchRatio);
        }
        v.prepareBlock (ctx);
    }
    anvilRack.beginBlock ([this] (int slot) { return padStore.read (slot).anvil; }, currentSampleRate);

    // ---- transport ----------------------------------------------------------
    double bpm = 120.0;
    double ppqStart = 0.0, barStart = -1.0e9;
    bool hasPpq = false;
    bool playing = false;

    if (auto* head = getPlayHead())
    {
        if (const auto pos = head->getPosition())
        {
            if (const auto b = pos->getBpm(); b.hasValue() && *b > 1.0)
                bpm = *b;

            if (const auto q = pos->getPpqPosition(); q.hasValue())
            {
                ppqStart = *q;
                hasPpq = true;
            }

            playing = pos->getIsPlaying();
            if (const auto b = pos->getPpqPositionOfLastBarStart(); b.hasValue())
                barStart = *b;
        }
    }
    const bool merged = onePad.load (std::memory_order_acquire);
    if (merged)
        beginOneBlock (bpm, playing && hasPpq, ppqStart, barStart);

    const double samplesPerBeat = currentSampleRate * 60.0 / juce::jlimit (20.0, 999.0, bpm);
    const auto groove = grooveSettings();
    const int early = groove.early != (int) mpc::EarlyMode::Off
                          ? earlySamples.load (std::memory_order_relaxed) : 0;

    // Transport stopped: drop note-ons still waiting for their groove delay.
    if (wasPlaying && ! playing)
    {
        int kept = 0;
        for (int q = 0; q < noteQueueCount; ++q)
            if (! noteQueue[(size_t) q].on)
                noteQueue[(size_t) kept++] = noteQueue[(size_t) q];
        noteQueueCount = kept;
    }
    wasPlaying = playing;

    /* Where a note sits in beats, for the groove. While the host plays that is
       the host's position; stopped, LIVE runs its own clock anchored on the
       first note after two bars of silence. */
    auto notePpq = [&] (int offset, double& ppq) -> bool
    {
        const int64_t now = sampleClock + offset;

        if (playing && hasPpq)
        {
            ppq = ppqStart + (double) offset / samplesPerBeat;
            return true;
        }

        if (! groove.live)
            return false;

        if (liveAnchor < 0 || lastLiveNote < 0
            || (double) (now - lastLiveNote) > samplesPerBeat * 8.0)
            liveAnchor = now;

        lastLiveNote = now;
        ppq = (double) (now - liveAnchor) / samplesPerBeat;
        return true;
    };

    // Delay (samples) for one note-on, and its velocity after ACCENT.
    auto grooveNote = [&] (int slot, int offset, float& velocity, int baseDelay) -> int64_t
    {
        double ppq = 0.0;

        if (! notePpq (offset, ppq))
            return baseDelay;

        const auto r = mpc::grooveOffset (ppq, p.swing, groove, padGrooveOf (padStore.read (slot)),
                                          (double) baseDelay / samplesPerBeat);
        velocity = mpc::accentVelocity (velocity, r.swung, groove.accentPct);
        return juce::jmax ((int64_t) 0, (int64_t) baseDelay
                                        + (int64_t) std::llround (r.offsetBeats * samplesPerBeat));
    };

    // ---- CLASSIC SEQ clock: the host while it plays, else the own clock -----
    const int program = activeProgram.load (std::memory_order_relaxed);
    const bool followDaw = seqSync.load (std::memory_order_relaxed) == 0;
    const bool hostRuns = followDaw && playing && hasPpq;
    if (hostRuns && freePlay.load (std::memory_order_relaxed))
        freePlay.store (false, std::memory_order_relaxed);   // the DAW took over

    const bool freeRuns = ! hostRuns && freePlay.load (std::memory_order_relaxed);
    double seqPpq = ppqStart;
    double seqSpb = samplesPerBeat;

    if (freeRuns)
    {
        const auto* m = liveModel.load (std::memory_order_acquire);
        const int req = requestedSequence();
        // The own clock runs at the tempo of the sequence that is playing.
        const int tempoSeq = freeWasPlaying ? juce::jlimit (0, mpc::seq::kMaxSequences - 1,
                                                            dispSeq.load (std::memory_order_relaxed))
                                            : req;
        const double tempo = m != nullptr ? m->seqs[(size_t) tempoSeq].tempo : 120.0;
        seqSpb = currentSampleRate * 60.0 / juce::jlimit (30.0, 300.0, tempo);

        if (! freeWasPlaying)
        {
            // COUNT IN: one bar of clicks before REC starts recording.
            double startAt = 0.0;
            if (countIn.load (std::memory_order_relaxed) && recMode.load (std::memory_order_relaxed) > 0 && m != nullptr)
            {
                const auto& sq = m->seqs[(size_t) req];
                startAt = -(double) sq.barTicks() / mpc::seq::kPpq;
            }
            freePpq = startAt;
        }
        seqPpq = freePpq;
    }
    freeWasPlaying = freeRuns;

    const bool seqRuns = hostRuns || freeRuns;
    const double blockBeats = (double) numSamples / seqSpb;

    // Where a sample of this block sits on the sequencer clock (beats).
    auto seqPpqAt = [&] (int offset) { return seqPpq + (double) offset / seqSpb; };

    // ---- pad clicks from the UI ---------------------------------------------
    for (int u = 0; u < uiTriggerCount; ++u)
    {
        auto trig = uiTriggers[(size_t) u];
        int programPad = trig.programPad;
        mapLevels (programPad, trig.velocity, trig.varType, trig.varValue);
        const int slot = program * mpc::kSlotsPerProgram + programPad;

        if (seqRuns)
            recordHit (seqPpqAt (0), programPad, trig.velocity, trig.varType, trig.varValue, true);

        // SECTOR 3060 PAD SOURCE: a main-panel pad may play S-9 instead of (or with) the 3060 pad.
        // It is recorded either way: a track set to S-9 plays it back on the engine.
        if (! merged && trig.mainPanel && ! padSourceClick (programPad, slot, trig.velocity))
            continue;

        // Clicks never wait for EARLY; LIVE grooves them like live MIDI.
        const int64_t delay = groove.live ? grooveNote (slot, 0, trig.velocity, 0) : 0;
        scheduleNote (sampleClock + delay, slot, trig.velocity, true, trig.varType, trig.varValue);
        if (merged && trig.mainPanel)
            uiPadPressed (slot, sampleClock + delay);
        else if (merged && padNeedsRelease (slot))      // a click elsewhere has no mouse-up
            scheduleNote (sampleClock + delay + (int64_t) (0.3 * currentSampleRate), slot, 0.0f, false);
    }
    if (uiUpAfter >= 0 && uiUpAfter == uiTriggerCount)  // a later click already let the first one go
        uiPadReleased();
    uiUpAfter = -1;
    uiTriggerCount = 0;

    // A click on the main page's S-9 side: recorded when the record track plays S-9, as its MIDI is.
    if (const int hit = faceHit.exchange (0, std::memory_order_acquire); hit != 0 && seqRuns)
    {
        const auto* lm = liveModel.load (std::memory_order_acquire);
        const int note = hit >> 8;
        if (lm != nullptr && note >= 36 && note <= 99
            && lm->seqs[(size_t) juce::jlimit (0, mpc::seq::kMaxSequences - 1, requestedSequence())]
                   .tracks[(size_t) recTrack.load (std::memory_order_relaxed)].program == mpc::kS9Program)
            recordHit (seqPpqAt (0), note - 36, (float) (hit & 0xff) / 127.0f, -1, 0.0f, true);
    }

    // ---- MIDI ---------------------------------------------------------------
    for (const auto meta : midi)
    {
        juce::Optional<notedetail::Expression> unusedExpression;
        if (noteDetail.read (meta.data, meta.numBytes, unusedExpression))
            continue;

        const auto msg = meta.getMessage();
        if (msg.isController() && msg.getControllerNumber() == 88)
            noteDetail.velocityPrefix (msg.getChannel(), msg.getControllerValue());
        const float noteVelocity = msg.isNoteOn() ? noteDetail.take (msg).velocity : 0.0f;
        const int offset = juce::jlimit (0, juce::jmax (0, numSamples - 1), meta.samplePosition);
        const int note = msg.getNoteNumber() & 127;

        // SECTOR 3060: S-9 ROUTE decides which engine (or both) hears it.
        bool toPads = true;
        const int route = s9Route.load (std::memory_order_relaxed);
        if ((merged ? routeToKeys (msg, offset, noteVelocity, toPads) : routeToS9 (msg, offset, toPads)) && seqRuns && msg.isNoteOnOrOff())
        {
            // Recording on a track set to S-9: its notes go in as pads 1-64 (note 36 = A01).
            const auto* lm = liveModel.load (std::memory_order_acquire);
            const int rt = recTrack.load (std::memory_order_relaxed);
            if (lm != nullptr && note >= 36 && note <= 99
                && lm->seqs[(size_t) juce::jlimit (0, mpc::seq::kMaxSequences - 1, requestedSequence())]
                       .tracks[(size_t) rt].program == mpc::kS9Program)
                recordHit (seqPpqAt (offset), note - 36, noteVelocity, -1, 0.0f, msg.isNoteOn());
        }
        if (! toPads)
            continue;
        // PAD SOURCE: the notes the pads hear may play S-9 pads / keys instead, or as well.
        if (! merged && ! padSourceMidi (msg, offset, route == kS9RouteAll))
            continue;

        /* Notes 36-51 play the active bank (as before); 52-99 always reach
           banks B-D of the active program (A01 = 36 … D16 = 99). */
        auto programPadOf = [this] (int n) -> int
        {
            if (n >= 36 && n <= 51)
                return activeBank.load (std::memory_order_relaxed) * kNumPads + (n - 36);
            if (n >= 52 && n <= 99)
                return n - 36;
            return -1;
        };

        if (msg.isNoteOn())
        {
            int programPad = programPadOf (note);
            if (programPad < 0)
                continue;

            float velocity = noteVelocity;
            int varType = -1;
            float varValue = 0.0f;
            mapLevels (programPad, velocity, varType, varValue);
            const int slot = program * mpc::kSlotsPerProgram + programPad;

            if (seqRuns)
                recordHit (seqPpqAt (offset), programPad, velocity, varType, varValue, true);

            const int64_t delay = grooveNote (slot, offset, velocity, early);

            noteDelay[(size_t) note] = delay;
            noteOnAt[(size_t) note] = sampleClock + offset + delay;
            noteSlot[(size_t) note] = slot;
            scheduleNote (sampleClock + offset + delay, slot, velocity, true, varType, varValue);
        }
        else if (msg.isNoteOff())
        {
            int programPad = programPadOf (note);
            if (programPad < 0)
                continue;

            if (seqRuns)
            {
                float v = 0.0f; int vt = -1; float vv = 0.0f;
                mapLevels (programPad, v, vt, vv);
                recordHit (seqPpqAt (offset), programPad, 0.0f, vt, vv, false);
            }

            // The note-off travels with its note-on, so held pads keep their length.
            const int64_t at = juce::jmax (sampleClock + offset + noteDelay[(size_t) note],
                                           noteOnAt[(size_t) note] + 1);
            scheduleNote (at, noteSlot[(size_t) note], 0.0f, false);
        }
        else if (msg.isAllNotesOff() || msg.isAllSoundOff())
        {
            noteQueueCount = 0;

            for (auto& v : voices)
                v.kill (true);
            anvilRack.reset();
        }
    }

    // ---- CLASSIC SEQ: sequence hits, note repeat, metronome -----------------
    renderSeqBlock (seqPpq, blockBeats, seqSpb, seqRuns, early, numSamples);

    if (freeRuns)
        freePpq += blockBeats;

    // ---- what falls due in this block --------------------------------------
    struct Pending { int offset; int slot; float velocity; bool on; int varType; float varValue; int key; };
    std::array<Pending, kQueueCapacity> pending {};
    int pendingCount = 0;

    {
        const int64_t blockEnd = sampleClock + numSamples;
        int kept = 0;

        for (int q = 0; q < noteQueueCount; ++q)
        {
            const auto& n = noteQueue[(size_t) q];

            if (n.time < blockEnd)
                pending[(size_t) pendingCount++] = {
                    (int) juce::jlimit ((int64_t) 0, (int64_t) numSamples - 1, n.time - sampleClock),
                    n.slot, n.velocity, n.on, n.varType, n.varValue, n.key };
            else
                noteQueue[(size_t) kept++] = n;
        }

        noteQueueCount = kept;
    }

    // Offs before ons at the same sample, so a repeated pad is not released.
    std::stable_sort (pending.begin(), pending.begin() + pendingCount,
                      [] (const Pending& a, const Pending& b)
                      {
                          return a.offset != b.offset ? a.offset < b.offset : (! a.on && b.on);
                      });

    // ---- render voices sample-accurately ------------------------------------
    float* outL = buffer.getWritePointer (0);
    float* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : outL;

    /* Separate outputs: a pad set to OUT n plays there when the host has
       enabled that bus, else it stays on the main output. */
    std::array<float*, mpc::kNumAuxOuts * 2> aux {};
    bool anyAux = false;

    for (int a = 0; a < mpc::kNumAuxOuts; ++a)
    {
        const int busIndex = a + 1;
        if (busIndex < getBusCount (false))
            if (auto* bus = getBus (false, busIndex); bus != nullptr && bus->isEnabled()
                                                      && bus->getNumberOfChannels() >= 2)
            {
                const int ch = getChannelIndexInProcessBlockBuffer (false, busIndex, 0);
                if (ch + 1 < buffer.getNumChannels())
                {
                    aux[(size_t) (a * 2)] = buffer.getWritePointer (ch);
                    aux[(size_t) (a * 2 + 1)] = buffer.getWritePointer (ch + 1);
                    anyAux = true;
                }
            }
    }

    int pendingIndex = 0;
    const bool past = merged && numSamples <= (int) pastL.size();
    bool pastUsed = false;
    if (past)
    {
        std::fill (pastL.begin(), pastL.begin() + numSamples, 0.0f);
        std::fill (pastR.begin(), pastR.begin() + numSamples, 0.0f);
    }

    for (int i = 0; i < numSamples; ++i)
    {
        if (merged && (i & 31) == 0)
            controlVoices (i, juce::jmin (32, numSamples - i));

        while (pendingIndex < pendingCount && pending[(size_t) pendingIndex].offset <= i)
        {
            const auto& e = pending[(size_t) pendingIndex];

            if (merged && e.key < 0 && padAsKey (e.slot, e.velocity, e.on, e.offset, e.varType, e.varValue))
            {
                // a pad that is a key: KEYS plays it
            }
            else if (e.on)
            {
                triggerVoice (e.slot, e.velocity, e.varType, e.varValue, e.key);
            }
            else
            {
                for (auto& v : voices)
                    if (v.active && v.slot == e.slot && v.keyNote == e.key)
                        v.noteOff();
            }

            ++pendingIndex;
        }

        float l = 0.0f, r = 0.0f;

        for (auto& v : voices)
        {
            if (! v.active)
                continue;

            if (v.strip >= 0)
            {
                anvilRack.feed (v.strip, v.renderToStrip());
                continue;
            }

            if (anyAux && v.output > 0 && aux[(size_t) ((v.output - 1) * 2)] != nullptr)
            {
                float al = 0.0f, ar = 0.0f;
                v.render (ctx, al, ar);
                aux[(size_t) ((v.output - 1) * 2)][i] += al;
                aux[(size_t) ((v.output - 1) * 2 + 1)][i] += ar;
            }
            else if (v.output < 0 && past)
            {
                v.render (ctx, pastL[(size_t) i], pastR[(size_t) i]);
                pastUsed = true;
            }
            else
            {
                v.render (ctx, l, r);
            }
        }

        anvilRack.render ([&] (int output, float sl, float sr) noexcept
        {
            if (anyAux && output > 0 && aux[(size_t) ((output - 1) * 2)] != nullptr)
            {
                aux[(size_t) ((output - 1) * 2)][i] += sl;
                aux[(size_t) ((output - 1) * 2 + 1)][i] += sr;
            }
            else if (output < 0 && past)
            {
                pastL[(size_t) i] += sl;
                pastR[(size_t) i] += sr;
                pastUsed = true;
            }
            else
            {
                l += sl;
                r += sr;
            }
        });

        outL[i] = l;
        outR[i] = r;
    }

    /* The main bus carries the limiter / NAM latency the plugin reports, so
       the separate outputs are delayed by the same amount to stay in time. */
    if (anyAux && ! auxDelay.empty())
    {
        const int latency = juce::jlimit (0, kAuxDelaySize - 1, getLatencySamples());

        for (int ch = 0; ch < mpc::kNumAuxOuts * 2; ++ch)
        {
            float* data = aux[(size_t) ch];
            if (data == nullptr)
                continue;

            float* line = auxDelay.data() + (size_t) ch * kAuxDelaySize;
            int pos = auxDelayPos;

            for (int i = 0; i < numSamples; ++i)
            {
                line[pos] = data[i];
                data[i] = line[(pos - latency + kAuxDelaySize) & (kAuxDelaySize - 1)];
                pos = (pos + 1) & (kAuxDelaySize - 1);
            }
        }
    }
    auxDelayPos = (auxDelayPos + numSamples) & (kAuxDelaySize - 1);

    // SECTOR 3060: the S-9 engine, here when it goes through the 3060 bus.
    const bool s9Through = s9ThroughBus.load (std::memory_order_relaxed);
    if (s9Through)
        renderS9 (numSamples, sampleClock, outL, outR, true);

    // ---- bus: drive -> 16-bit DAC -> NAM (or native fallback) -> engine tone
    //      -> LPF -> limiter
    drive.setDriveDb (p.driveEffectiveDb);
    filter.setTargets (p.cutoffEffective, p.resonance);
    filter.update();

    for (int i = 0; i < numSamples; ++i)
    {
        float l = outL[i];
        float r = outR[i];

        drive.process (l, r);
        converter.processDac (l, r);

        outL[i] = l;
        outR[i] = r;
    }

    NamChain* namL = activeNamLPtr.load (std::memory_order_acquire);
    NamChain* namR = activeNamRPtr.load (std::memory_order_acquire);

    if (namL != nullptr)
    {
        namL->process (outL, numSamples);
        (namR != nullptr ? namR : namL)->process (outR, numSamples);

        const float gain = namOutputGain.load (std::memory_order_relaxed);

        if (std::abs (gain - 1.0f) > 1.0e-4f)
        {
            for (int i = 0; i < numSamples; ++i)
            {
                outL[i] *= gain;
                outR[i] *= gain;
            }
        }
    }
    else
    {
        // Native fallback: a gentle asymmetric saturator. The UI reports
        // "NO MODEL - NATIVE DSP", never a fake neural badge (§6.1).
        const float namGain = 1.0f / std::tanh (1.05f);

        for (int i = 0; i < numSamples; ++i)
        {
            outL[i] = std::tanh (outL[i] * 1.05f) * namGain;
            outR[i] = std::tanh (outR[i] * 1.05f) * namGain;
        }
    }

    for (int i = 0; i < numSamples; ++i)
    {
        float l = outL[i];
        float r = outR[i];

        if ((i & 31) == 0)
            filter.update();

        engineTone.process (l, r, p.engineMode);
        filter.process (l, r);

        outL[i] = l;
        outR[i] = r;
    }

    // SECTOR 3060: the S-9 engine with its own machines, before the shared limiter.
    if (! s9Through)
        renderS9 (numSamples, sampleClock, outL, outR, false);

    // The pads that go past the bus, where the S-9 does.
    if (pastUsed)
        for (int i = 0; i < numSamples; ++i)
        {
            outL[i] += pastL[(size_t) i];
            if (outR != outL)
                outR[i] += pastR[(size_t) i];
        }
    if (merged)
    {
        takeS9PageNotes (sampleClock + numSamples);
        endOneBlock (numSamples);
    }

    // v1.6.0: the whole mix on the REFERENCE SYSTEM, then the limiter.
    processReferenceSystem (outL, outR, numSamples);

    float peakL = 0.0f, peakR = 0.0f;

    for (int i = 0; i < numSamples; ++i)
    {
        float l = outL[i];
        float r = outR[i];
        limiter.process (l, r);
        outL[i] = l;
        outR[i] = r;

        peakL = juce::jmax (peakL, std::abs (l));
        peakR = juce::jmax (peakR, std::abs (r));
    }

    renderClick (outL, outR, numSamples);
    renderPreview (outL, outR, numSamples);   // LIBRARY audition, after the limiter

    meterL.store (peakL, std::memory_order_relaxed);
    meterR.store (peakR, std::memory_order_relaxed);
    gainReduction.store (limiter.getGainReduction(), std::memory_order_relaxed);

    int activeVoices = 0;
    for (const auto& v : voices)
        if (v.active)
            ++activeVoices;
    voiceCount.store (activeVoices, std::memory_order_relaxed);

    sampleClock += numSamples;

    const double elapsed = juce::Time::highResolutionTicksToSeconds (
        juce::Time::getHighResolutionTicks() - blockStart);
    const double blockSeconds = (double) numSamples / currentSampleRate;
    const int load = blockSeconds > 0.0 ? (int) std::lround (100.0 * elapsed / blockSeconds) : 0;
    cpuLoad.store ((uint32_t) juce::jlimit (0, 999, load), std::memory_order_relaxed);
}

//==============================================================================
void MPC3060AudioProcessor::triggerPad (int pad, float velocity)
{
    pushEvent ({ 0, juce::jlimit (0, kNumPads - 1, pad), 0,
                 juce::jlimit (0.0f, 1.0f, velocity), false });
}

void MPC3060AudioProcessor::selectPad (int pad)
{
    selectedPad.store (juce::jlimit (0, kNumPads - 1, pad), std::memory_order_relaxed);
}

void MPC3060AudioProcessor::setBank (int bank)
{
    pushEvent ({ 2, juce::jlimit (0, mpc::kNumBanks - 1, bank), 0, 0.0f, false });
    apvts.state.setProperty ("activeBank", juce::jlimit (0, mpc::kNumBanks - 1, bank), nullptr);
}

void MPC3060AudioProcessor::panic()
{
    pushEvent ({ 3, 0, 0, 0.0f, false });
}

void MPC3060AudioProcessor::setNamModel (const juce::String& modelName, int status)
{
    if (modelName.isEmpty() || status == 0 || status == 3)
    {
        clearNamModel();
        return;
    }

    namModelName = modelName;
    namStatus.store (juce::jlimit (0, 5, status), std::memory_order_relaxed);
    apvts.state.setProperty ("namModel", namModelName, nullptr);
}

void MPC3060AudioProcessor::retireNamChains()
{
    const auto now = juce::Time::getMillisecondCounter();

    if (activeNamL != nullptr)
        retiredNam.push_back ({ activeNamL, now });

    if (activeNamR != nullptr && activeNamR != activeNamL)
        retiredNam.push_back ({ activeNamR, now });

    activeNamLPtr.store (nullptr, std::memory_order_release);
    activeNamRPtr.store (nullptr, std::memory_order_release);
    activeNamL.reset();
    activeNamR.reset();

    // Keep retired chains for 10 s: an audio block may already be holding a
    // raw pointer that it loaded just before the swap.
    retiredNam.erase (std::remove_if (retiredNam.begin(), retiredNam.end(),
                                      [now] (const RetiredNam& r)
                                      { return now - r.time > 10000u; }),
                      retiredNam.end());
}

void MPC3060AudioProcessor::loadNamModelFromData (const juce::String& fileName,
                                                  const juce::String& base64)
{
    const juce::File displayFile (fileName);

    if (displayFile.getFileExtension().toLowerCase() != ".nam")
    {
        namError = "Drop a standard .nam model file";
        namStatus.store (5, std::memory_order_relaxed);
        return;
    }

    juce::MemoryOutputStream decoded;

    if (! juce::Base64::convertFromBase64 (decoded, base64) || decoded.getDataSize() == 0)
    {
        namError = "Could not decode the dropped model";
        namStatus.store (5, std::memory_order_relaxed);
        return;
    }

    if (decoded.getDataSize() > (size_t) 64 * 1024 * 1024)
    {
        namError = "The dropped model is too large";
        namStatus.store (5, std::memory_order_relaxed);
        return;
    }

    auto modelsDir = userDocuments()
                         .getChildFile ("SECTOR3060")
                         .getChildFile ("Models");

    if (! modelsDir.isDirectory())
        modelsDir.createDirectory();

    auto safeName = displayFile.getFileNameWithoutExtension()
                        .retainCharacters ("abcdefghijklmnopqrstuvwxyz"
                                           "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                           "0123456789 -_")
                        .trim();

    if (safeName.isEmpty())
        safeName = "model";

    const auto target = modelsDir.getChildFile (safeName + ".nam");

    if (! target.replaceWithData (decoded.getData(), decoded.getDataSize()))
    {
        namError = "Could not write the dropped model to disk";
        namStatus.store (5, std::memory_order_relaxed);
        return;
    }

    loadNamModelFromFile (target);
}

void MPC3060AudioProcessor::clearNamModel()
{
    namRequest.fetch_add (1, std::memory_order_relaxed);
    namLoading.store (false, std::memory_order_relaxed);

    namPath.clear();
    namModelName.clear();
    namError.clear();
    namOutputGain.store (1.0f, std::memory_order_relaxed);
    namStatus.store (3, std::memory_order_relaxed);

    retireNamChains();
    updateLatency();

    apvts.state.setProperty ("namModel", juce::String(), nullptr);
    apvts.state.setProperty ("namPath", juce::String(), nullptr);
}

void MPC3060AudioProcessor::loadNamModelFromFile (const juce::File& file)
{
    if (! file.existsAsFile())
    {
        namError = "File not found";
        namStatus.store (5, std::memory_order_relaxed);
        return;
    }

    if (namLoading.exchange (true))
        return;

    const int request = namRequest.fetch_add (1, std::memory_order_relaxed) + 1;

    namModelName = file.getFileNameWithoutExtension();
    namPath = file.getFullPathName();
    namError.clear();
    namStatus.store (4, std::memory_order_relaxed);

    apvts.state.setProperty ("namModel", namModelName, nullptr);
    apvts.state.setProperty ("namPath", namPath, nullptr);

    const double hostRate = currentSampleRate;
    const int blockSize = currentBlockSize;
    auto alive = aliveFlag;

    namPool.addJob ([this, file, hostRate, blockSize, alive, request]
    {
        auto result = std::make_shared<NamLoadResult> (
            loadNamModel (file, hostRate, blockSize, true));

        juce::MessageManager::callAsync ([this, alive, result, request]
        {
            if (alive == nullptr || ! alive->load())
                return;

            // A newer load or a BYPASS overtook this one.
            if (namRequest.load (std::memory_order_relaxed) != request)
                return;

            namLoading.store (false, std::memory_order_relaxed);

            if (! result->ok())
            {
                namError = result->error;

                if (namError.isEmpty())
                    namError = "The model could not be loaded";

                retireNamChains();
                updateLatency();
                namOutputGain.store (1.0f, std::memory_order_relaxed);
                namStatus.store (5, std::memory_order_relaxed);
                return;
            }

            auto left = std::shared_ptr<NamChain> (std::move (result->chain));
            auto right = std::shared_ptr<NamChain> (std::move (result->chainRight));

            left->reconfigure (currentSampleRate, currentBlockSize);

            if (right != nullptr)
                right->reconfigure (currentSampleRate, currentBlockSize);

            retireNamChains();

            activeNamL = left;
            activeNamR = right;
            activeNamLPtr.store (activeNamL.get(), std::memory_order_release);
            activeNamRPtr.store (activeNamR.get(), std::memory_order_release);

            namModelName = juce::File (result->path).getFileNameWithoutExtension();
            namError.clear();
            namOutputGain.store (result->outputGain, std::memory_order_relaxed);
            namStatus.store (1, std::memory_order_relaxed);

            updateLatency();

            apvts.state.setProperty ("namModel", namModelName, nullptr);
            apvts.state.setProperty ("namPath", namPath, nullptr);
        });
    });
}

//==============================================================================
juce::File MPC3060AudioProcessor::getSampleDirectory() const
{
    auto dir = userDocuments()
                   .getChildFile ("SECTOR3060")
                   .getChildFile ("Samples");

    if (! dir.isDirectory())
        dir.createDirectory();

    return dir;
}

juce::String MPC3060AudioProcessor::getPadSampleName (int pad) const
{
    const int slot = activeSlotBase() + juce::jlimit (0, kNumPads - 1, pad);

    if (const auto* sample = samples.get (slot))
        return sample->name;

    return {};
}

bool MPC3060AudioProcessor::isPadMissing (int pad) const noexcept
{
    const int slot = activeSlotBase() + juce::jlimit (0, kNumPads - 1, pad);
    return missing[(size_t) slot].load (std::memory_order_relaxed);
}

std::unique_ptr<mpc::SampleData> MPC3060AudioProcessor::loadSampleFile (const juce::File& file,
                                                                      juce::String& error, bool stereo)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (file));

    if (reader == nullptr)
    {
        error = "Unsupported or unreadable audio file";
        return nullptr;
    }

    const auto length = reader->lengthInSamples;
    const double rate = reader->sampleRate > 0.0 ? reader->sampleRate : 48000.0;
    const double seconds = rate > 0.0 ? (double) length / rate : 0.0;

    if (length <= 1)
    {
        error = "The audio file is empty";
        return nullptr;
    }

    if (seconds > 900.0)
    {
        error = "Samples longer than 15 minutes are not supported";
        return nullptr;
    }

    auto data = std::make_unique<mpc::SampleData>();
    data->sourceRate = rate;
    data->lengthSeconds = seconds;
    data->name = file.getFileNameWithoutExtension();
    data->fileName = file.getFileName();
    data->buffer.setSize (1, (int) length);
    data->buffer.clear();
    if (stereo && reader->numChannels > 1)
        data->sides.setSize (2, (int) length);
    {
        // Its root and loop, from the WAV's smpl chunk.
        const auto& md = reader->metadataValues;
        auto value = [&md] (const char* key, int fallback) { return md.containsKey (key) ? md[key].getIntValue() : fallback; };
        data->rootNote = juce::jlimit (0, 127, value ("MidiUnityNote", 60));
        if (value ("NumSampleLoops", 0) > 0)
        {
            data->loopStart = juce::jlimit (0, (int) length - 1, value ("Loop0Start", 0));
            data->loopEnd = juce::jlimit (0, (int) length - 1, value ("Loop0End", 0));
            data->loopType = value ("Loop0Type", 0) == 1 ? 1 : 0;
        }
    }

    constexpr int readBlockSize = 8192;
    juce::AudioBuffer<float> temp (2, readBlockSize);
    auto* dest = data->buffer.getWritePointer (0);

    int64_t position = 0;
    int output = 0;

    while (position < length && output < data->buffer.getNumSamples())
    {
        const int n = (int) juce::jmin ((int64_t) readBlockSize, length - position);
        temp.clear();
        reader->read (&temp, 0, n, position, true, reader->numChannels > 1);

        const auto* left = temp.getReadPointer (0);
        const auto* right = reader->numChannels > 1 ? temp.getReadPointer (1) : nullptr;

        for (int i = 0; i < n; ++i)
        {
            float v = left[i];
            if (right != nullptr)
                v = 0.5f * (v + right[i]);
            dest[output + i] = v;
        }
        if (data->hasSides())
            for (int c = 0; c < 2; ++c)
                data->sides.copyFrom (c, output, temp, c, 0, n);

        output += n;
        position += n;
    }

    mpc::computePeaks (*data);
    return data;
}

void MPC3060AudioProcessor::installSampleAsync (int slot, const juce::File& file,
                                                const juce::String& displayName,
                                                const juce::String& libraryRef,
                                                std::function<void (mpc::PadSnapshot&)> adjust,
                                                std::function<void (const mpc::SampleData*)> installedFn,
                                                bool restoring)
{
    // A new sound plays in stereo when it is; a saved pad as it was saved.
    const bool merged = onePad.load();
    const bool stereo = merged && (! restoring || padStore.read (slot).stereo);
    auto alive = aliveFlag;
    pendingInstalls.fetch_add (1);

    importPool.addJob ([this, alive, slot, file, displayName, libraryRef, adjust, installedFn, restoring, merged, stereo]
    {
        juce::String error;
        auto data = loadSampleFile (file, error, stereo);

        if (! alive->load (std::memory_order_acquire))
            return;

        juce::MessageManager::callAsync ([this, alive, slot, data = std::move (data),
                                          displayName, libraryRef, file, error, adjust, installedFn, restoring, merged]() mutable
        {
            if (! alive->load (std::memory_order_acquire))
                return;

            pendingInstalls.fetch_sub (1);

            if (data == nullptr)
            {
                if (slot >= 0 && slot < mpc::kNumSlots)
                    missing[(size_t) slot].store (true, std::memory_order_relaxed);
                return;
            }

            data->name = displayName;
            data->fileName = file.getFileName();
            data->reference = libraryRef;

            const auto* raw = samples.install (slot, std::move (data));
            const bool installed = raw != nullptr;
            missing[(size_t) slot].store (! installed, std::memory_order_relaxed);

            if (installed && restoring)
            {
                // The pad's envelope, loop and the rest came with the project.
                if (installedFn)
                    installedFn (raw);
                afterOnePadChange();
            }
            else if (installed)
            {
                padStore.mutate (slot, [&] (mpc::PadSnapshot& ps)
                {
                    if (merged)
                        mpc::PadStateStore::leaveKit (ps, slot);
                    ps.setName (displayName);
                    mpc::PadSnapshot::setText (ps.fileName, sizeof (ps.fileName), file.getFileName());
                    mpc::PadSnapshot::setText (ps.sampleRef, sizeof (ps.sampleRef), libraryRef);
                    /* A sampled pad holds at full sustain by default so the
                       whole file is audible; the user can lower it in ENV. */
                    ps.envSustain = 1.0f;
                    ps.ownDecay = false;
                    if (merged)
                    {
                        ps.stereo = raw->hasSides();
                        adoptLoop (ps, raw->loopStart, raw->loopEnd, raw->loopType, 0, raw->rootNote);
                    }
                    if (adjust)
                        adjust (ps);
                });

                if (installedFn)
                    installedFn (raw);
                afterOnePadChange();
            }
        });
    });
}

juce::var MPC3060AudioProcessor::importSampleFile (int pad, const juce::File& file)
{
    pad = juce::jlimit (0, kNumPads - 1, pad);
    beginImport (file.getFileNameWithoutExtension(), file.getParentDirectory().getFullPathName(), { activeSlotBase() + pad });
    return importSampleToSlot (activeSlotBase() + pad, file);
}

juce::var MPC3060AudioProcessor::importSampleToSlot (int slot, const juce::File& file)
{
    slot = juce::jlimit (0, mpc::kNumSlots - 1, slot);
    const int pad = slot % kNumPads;

    if (! file.existsAsFile())
        return sampleResult (false, pad, {}, 0.0, "The file no longer exists");

    const auto extension = file.getFileExtension();

    if (! isSupportedSampleExtension (extension))
        return sampleResult (false, pad, {}, 0.0,
                             "Use WAV, AIFF, FLAC or OGG. MP3 is not enabled in v1.");

    const auto libraryRef = juce::MD5 (file).toHexString().substring (0, 8)
                          + extension.toLowerCase();
    const auto owned = getSampleDirectory().getChildFile (libraryRef);

    if (! owned.existsAsFile())
    {
        if (! file.copyFileTo (owned))
            return sampleResult (false, pad, {}, 0.0, "Could not copy the sample into the library");
    }

    noteSampleMeta (libraryRef, file.getFileNameWithoutExtension(), file.getFileName(),
                    file.isAChildOf (juce::File::getSpecialLocation (juce::File::tempDirectory))
                        ? juce::String ("dropped file") : file.getParentDirectory().getFullPathName());
    installSampleAsync (slot, owned, file.getFileNameWithoutExtension(), libraryRef);

    return sampleResult (true, pad, file.getFileNameWithoutExtension(), 0.0);
}

juce::var MPC3060AudioProcessor::importSampleFromBase64 (int pad, const juce::String& filename,
                                                         const juce::String& base64)
{
    pad = juce::jlimit (0, kNumPads - 1, pad);

    const juce::File displayFile (filename);
    const auto extension = displayFile.getFileExtension();

    if (! isSupportedSampleExtension (extension))
        return sampleResult (false, pad, {}, 0.0,
                             "Use WAV, AIFF, FLAC or OGG. MP3 is not enabled in v1.");

    juce::MemoryOutputStream decoded;

    if (! juce::Base64::convertFromBase64 (decoded, base64) || decoded.getDataSize() == 0)
        return sampleResult (false, pad, {}, 0.0, "Could not decode the dropped file");

    if (decoded.getDataSize() > (size_t) 384 * 1024 * 1024)
        return sampleResult (false, pad, {}, 0.0, "The dropped file is too large");

    const auto libraryRef = juce::MD5 (decoded.getData(), decoded.getDataSize()).toHexString()
                          .substring (0, 8) + extension.toLowerCase();
    const auto owned = getSampleDirectory().getChildFile (libraryRef);

    if (! owned.existsAsFile())
    {
        if (! owned.replaceWithData (decoded.getData(), decoded.getDataSize()))
            return sampleResult (false, pad, {}, 0.0, "Could not write the dropped sample to disk");
    }

    noteSampleMeta (libraryRef, displayFile.getFileNameWithoutExtension(), displayFile.getFileName(), "dropped file");
    beginImport (displayFile.getFileNameWithoutExtension(), "dropped file", { activeSlotBase() + pad });
    installSampleAsync (activeSlotBase() + pad,
                        owned, displayFile.getFileNameWithoutExtension(), libraryRef);

    return sampleResult (true, pad, displayFile.getFileNameWithoutExtension(), 0.0);
}

//==============================================================================
// Ableton / DAW exchange
//==============================================================================

juce::File MPC3060AudioProcessor::renderSlotToWav (int slot, const juce::File& dir) const
{
    const double sr = currentSampleRate > 0.0 ? currentSampleRate : 48000.0;
    const auto p = mpc::snapshot (params);

    mpc::RenderContext ctx;
    ctx.sampleRate = sr;
    ctx.clockHz = p.masterClock;
    ctx.zohRead = p.engineMode == 0;
    ctx.nativeClockHz = p.engineMode == 0 ? 40000.0 : 44100.0;
    ctx.storeBits = p.engineMode == 0 ? p.bitsEffective : 16;
    ctx.compandPct = p.engineMode == 0 ? p.compand : 0.0f;

    mpc::VoiceTrigger t;
    makeTrigger (slot, slot % kNumPads, 1.0f, t);
    t.followLive = false;
    t.loopStart = t.loopEnd = -1;                       // once through, as PRINT does
    const bool past = t.output < 0;                     // a pad that goes past the MPC's bus

    // A pad with ANVIL on is exported through its strip, with the ring after it.
    const auto anvil = padStore.read (slot).anvil;
    auto strip = std::make_unique<mpc::AnvilStrip>();
    if (anvil.on)
        t.strip = 0;

    const bool sides = t.one && ! anvil.on && padStore.read (slot).stereo && t.sample != nullptr && t.sample->hasSides();
    auto voice = std::make_unique<mpc::Voice>(), right2 = std::make_unique<mpc::Voice>();
    t.side = sides ? 0 : -1;
    voice->trigger (t, sr);
    if (sides)
    {
        t.side = 1;
        right2->trigger (t, sr);
    }
    if (anvil.on)
    {
        strip->reset();
        strip->active = true;
        setUpAnvilStrip (*strip, *voice, t, anvil, sr);
    }

    mpc::JitterSource jitterSource;
    jitterSource.prepare (sr);

    constexpr int kBlock = 256;
    const int maxFrames = (int) (sr * 60.0);
    const int tailFrames = (int) (sr * 0.3);

    std::vector<float> left, right;
    left.reserve ((size_t) (sr * 2.0));
    right.reserve ((size_t) (sr * 2.0));

    while ((voice->active || right2->active || strip->active) && (int) left.size() < maxFrames)
    {
        ctx.jitterFactor = jitterSource.next (p.jitterPct);
        voice->prepareBlock (ctx);
        if (right2->active)
            right2->prepareBlock (ctx);

        for (int i = 0; i < kBlock && (voice->active || right2->active || strip->active); ++i)
        {
            float l = 0.0f, r = 0.0f;
            if (strip->active)
            {
                strip->fed = voice->active;
                strip->in = voice->renderToStrip();
                const float y = strip->tick();
                l = y * strip->gainL;
                r = y * strip->gainR;
            }
            else
            {
                if (voice->active)  voice->render (ctx, l, r);
                if (right2->active) right2->render (ctx, l, r);
            }
            left.push_back (l);
            right.push_back (r);
        }
    }

    if (left.empty())
        return {};

    // ---- the MPC bus, as processBlock runs it (the NAM model is live-only) --
    mpc::DriveStage driveStage;
    mpc::ConverterStage dac;
    mpc::EngineTone tone;
    mpc::OutputFilter lowpass;
    mpc::MasterLimiter ceilingLimiter;

    driveStage.prepare (sr);
    dac.prepare (sr);
    tone.prepare (sr);
    lowpass.prepare (sr);
    ceilingLimiter.prepare (sr);

    driveStage.setDriveDb (p.driveEffectiveDb);
    tone.setClock (p.masterClock);
    lowpass.setTargets (p.cutoffEffective, p.resonance);

    for (int i = 0; i < 4000; ++i)   // settle the cutoff smoother on its target
        lowpass.update();

    const int lookahead = ceilingLimiter.getLatencySamples();
    const int total = (int) left.size() + tailFrames + lookahead;
    left.resize ((size_t) total, 0.0f);
    right.resize ((size_t) total, 0.0f);

    const float fallbackGain = 1.0f / std::tanh (1.05f);
    const bool useFallback = activeNamL == nullptr;

    for (int i = 0; i < total; ++i)
    {
        float l = left[(size_t) i];
        float r = right[(size_t) i];

        if (! past)
        {
        driveStage.process (l, r);
        dac.processDac (l, r);

        if (useFallback)
        {
            l = std::tanh (l * 1.05f) * fallbackGain;
            r = std::tanh (r * 1.05f) * fallbackGain;
        }

        tone.process (l, r, p.engineMode);
        lowpass.process (l, r);
        }
        ceilingLimiter.process (l, r);

        left[(size_t) i] = l;
        right[(size_t) i] = r;
    }

    // Drop the limiter's lookahead so the hit starts on frame 0.
    left.erase (left.begin(), left.begin() + lookahead);
    right.erase (right.begin(), right.begin() + lookahead);

    // Trim trailing silence (below -100 dBFS), keep a 5 ms tail.
    int last = (int) left.size() - 1;
    while (last > 0 && std::abs (left[(size_t) last]) < 1.0e-5f
                    && std::abs (right[(size_t) last]) < 1.0e-5f)
        --last;

    const int frames = juce::jmin ((int) left.size(), last + 1 + (int) (sr * 0.005));

    // ---- file name: "A01 Kick.wav" -----------------------------------------
    const auto ps = padStore.read (slot);
    auto label = ps.nameString().trim();
    if (label.isEmpty())
        label = "Pad";

    const auto stem = juce::String::charToString ((juce::juce_wchar) ('A' + (slot % mpc::kSlotsPerProgram) / kNumPads))
                    + juce::String (slot % kNumPads + 1).paddedLeft ('0', 2)
                    + " " + label;

    const auto file = dir.getChildFile (juce::File::createLegalFileName (stem) + ".wav")
                         .getNonexistentSibling (false);

    juce::AudioBuffer<float> buffer (2, frames);
    std::copy (left.begin(), left.begin() + frames, buffer.getWritePointer (0));
    std::copy (right.begin(), right.begin() + frames, buffer.getWritePointer (1));

    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);

    if (! static_cast<juce::FileOutputStream*> (stream.get())->openedOk())
        return {};

    auto writer = wav.createWriterFor (stream,
                                       juce::AudioFormatWriterOptions{}
                                           .withSampleRate (sr)
                                           .withNumChannels (2)
                                           .withBitsPerSample (24));

    if (writer == nullptr)
        return {};

    writer->writeFromAudioSampleBuffer (buffer, 0, frames);
    writer.reset();
    return file;
}

juce::StringArray MPC3060AudioProcessor::exportSlotsForDrag (const juce::Array<int>& slots,
                                                              juce::String& folder)
{
    juce::StringArray files;

    auto root = userDocuments()
                    .getChildFile ("SECTOR3060")
                    .getChildFile ("Export");

    auto dir = root.getChildFile (juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H%M%S"))
                   .getNonexistentSibling (false);

    if (! dir.createDirectory())
        return files;

    folder = dir.getFullPathName();

    for (const int slot : slots)
    {
        if (slot < 0 || slot >= mpc::kNumSlots)
            continue;

        const auto file = renderSlotToWav (slot, dir);

        if (file.existsAsFile())
            files.add (file.getFullPathName());
    }

    if (files.isEmpty())
        dir.deleteRecursively();

    return files;
}

juce::var MPC3060AudioProcessor::importAbletonPreset (int pad, const juce::String& fileName,
                                                     const juce::String& base64)
{
    /* v1.6.0: the full Live reader (kits with pad settings, sets, clips,
       grooves). From the main panel a drop loads sounds into the active
       program, from the pad it landed on. */
    auto* o = new juce::DynamicObject();
    o->setProperty ("name", fileName);
    o->setProperty ("base64", base64);
    o->setProperty ("target", "kit");
    o->setProperty ("program", activeProgram.load (std::memory_order_relaxed));
    o->setProperty ("pad", activeBank.load (std::memory_order_relaxed) * kNumPads
                               + juce::jlimit (0, kNumPads - 1, pad));
    return importLive (juce::var (o));
}

/* Finds the files an Ableton document names: absolute path, then relative to
   every Ableton library on this computer, then one bounded search by name. */
std::vector<juce::File> MPC3060AudioProcessor::resolveAbletonRefs (const std::vector<mpc::AbletonSampleRef>& refs,
                                                                   const juce::Array<juce::File>& extraRoots)
{
    /* Where Live keeps samples on Windows: the user's Ableton folder (User
       Library, Factory Packs) and ProgramData (Core Library). */
    juce::Array<juce::File> roots;
    roots.add (userDocuments().getChildFile ("Ableton"));
    roots.add (userDocuments()
                   .getChildFile ("Ableton").getChildFile ("User Library"));
    roots.add (juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Ableton"));
    roots.add (juce::File::getSpecialLocation (juce::File::commonApplicationDataDirectory).getChildFile ("Ableton"));

    /* A Live Set / clip from a project folder names its samples relative to
       that project ("Samples/Imported/..."). */
    for (int i = extraRoots.size(); --i >= 0;)
        if (extraRoots[i].isDirectory())
            roots.insert (0, extraRoots[i]);

    /* Live's own kits store Mac-style paths relative to the Core Library
       (e.g. "Defaults/…"), so each installed Live's Core Library is a root. */
    for (const auto& live : juce::File::getSpecialLocation (juce::File::commonApplicationDataDirectory)
                                .getChildFile ("Ableton")
                                .findChildFiles (juce::File::findDirectories, false))
    {
        const auto core = live.getChildFile ("Resources").getChildFile ("Core Library");
        if (core.isDirectory())
            roots.insert (0, core);
    }

    auto resolve = [&roots] (const mpc::AbletonSampleRef& r) -> juce::File
    {
        if (r.path.isNotEmpty() && juce::File::isAbsolutePath (r.path))
            if (juce::File f (r.path); f.existsAsFile())
                return f;

        if (r.relativePath.isNotEmpty())
            for (const auto& root : roots)
                if (auto f = root.getChildFile (r.relativePath); f.existsAsFile())
                    return f;

        return {};
    };

    std::vector<juce::File> found (refs.size());
    juce::StringArray wanted;

    for (size_t i = 0; i < refs.size(); ++i)
    {
        found[i] = resolve (refs[i]);
        if (! found[i].existsAsFile() && refs[i].name.isNotEmpty())
            wanted.addIfNotAlreadyThere (refs[i].name.toLowerCase());
    }

    // One bounded pass over the Ableton folders for files that moved.
    if (! wanted.isEmpty())
    {
        std::map<juce::String, juce::File> byName;
        int scanned = 0;

        for (const auto& root : roots)
        {
            if (! root.isDirectory() || (int) byName.size() >= wanted.size())
                continue;

            for (const auto& entry : juce::RangedDirectoryIterator (root, true, "*",
                                                                    juce::File::findFiles))
            {
                if (++scanned > 250000)
                    break;

                const auto name = entry.getFile().getFileName().toLowerCase();
                if (wanted.contains (name) && byName.find (name) == byName.end())
                    byName[name] = entry.getFile();

                if ((int) byName.size() >= wanted.size())
                    break;
            }
        }

        for (size_t i = 0; i < refs.size(); ++i)
            if (! found[i].existsAsFile())
                if (auto it = byName.find (refs[i].name.toLowerCase()); it != byName.end())
                    found[i] = it->second;
    }

    return found;
}

//==============================================================================
// MPC groove
//==============================================================================

void MPC3060AudioProcessor::scheduleNote (int64_t time, int slot, float velocity, bool on,
                                          int varType, float varValue, bool fromSeq, int key)
{
    if (noteQueueCount >= kQueueCapacity)
    {
        // Queue full (pathological MIDI flood): play now rather than drop.
        if (on)
            triggerVoice (slot, velocity, varType, varValue, key);
        return;
    }

    noteQueue[(size_t) noteQueueCount++] = { time, slot, velocity, on, varType, varValue, fromSeq, key };
}

mpc::GrooveSettings MPC3060AudioProcessor::grooveSettings() const noexcept
{
    mpc::GrooveSettings g;
    g.grid      = grooveGrid.load (std::memory_order_relaxed);
    g.steps     = grooveSteps.load (std::memory_order_relaxed);
    g.early     = grooveEarly.load (std::memory_order_relaxed);
    g.ppq96     = groovePpq96.load (std::memory_order_relaxed);
    g.live      = grooveLive.load (std::memory_order_relaxed);
    g.accentPct = grooveAccent.load (std::memory_order_relaxed);
    return g;
}

mpc::PadGroove MPC3060AudioProcessor::padGrooveOf (const mpc::PadSnapshot& ps) const noexcept
{
    mpc::PadGroove g;
    g.swingMode  = juce::jlimit (0, 2, ps.swingMode);
    g.swingPct   = juce::jlimit (50.0f, 75.0f, ps.swingPct);
    g.nudgeTicks = juce::jlimit (-12, 12, ps.nudgeTicks);
    g.ppqMode    = juce::jlimit (0, 2, ps.ppqMode);
    return g;
}

void MPC3060AudioProcessor::updateLatency()
{
    int latency = limiter.getLatencySamples();

    if (activeNamL != nullptr)
        latency += activeNamL->getLatencySamples();

    if (grooveEarly.load (std::memory_order_relaxed) != (int) mpc::EarlyMode::Off)
        latency += earlySamples.load (std::memory_order_relaxed);

    setLatencySamples (latency);
}

juce::var MPC3060AudioProcessor::getGrooveState() const
{
    const auto g = grooveSettings();
    const auto p = mpc::snapshot (params);

    auto* o = new juce::DynamicObject();
    o->setProperty ("grid", g.grid);
    o->setProperty ("steps", g.steps);
    o->setProperty ("ppq96", g.ppq96);
    o->setProperty ("accent", g.accentPct);
    o->setProperty ("early", g.early);
    o->setProperty ("live", g.live);
    o->setProperty ("swing", p.swing);
    o->setProperty ("swingPlayed", mpc::quantiseSwing (p.swing, g.steps));
    o->setProperty ("earlyMs", mpc::kEarlyMs);
    return juce::var (o);
}

juce::var MPC3060AudioProcessor::setGrooveState (const juce::var& state)
{
    if (state.isObject())
    {
        const int previousEarly = grooveEarly.load (std::memory_order_relaxed);

        if (state.hasProperty ("grid"))   grooveGrid.store (juce::jlimit (0, 2, (int) state["grid"]));
        if (state.hasProperty ("steps"))  grooveSteps.store (juce::jlimit (0, 2, (int) state["steps"]));
        if (state.hasProperty ("early"))  grooveEarly.store (juce::jlimit (0, 2, (int) state["early"]));
        if (state.hasProperty ("ppq96"))  groovePpq96.store ((bool) state["ppq96"]);
        if (state.hasProperty ("live"))   grooveLive.store ((bool) state["live"]);
        if (state.hasProperty ("accent")) grooveAccent.store (juce::jlimit (-30.0f, 30.0f, (float) (double) state["accent"]));

        if ((previousEarly != 0) != (grooveEarly.load() != 0))
            updateLatency();
    }

    return getGrooveState();
}

juce::var MPC3060AudioProcessor::applyGrooveLayout (int layout)
{
    const int bank = activeBank.load (std::memory_order_relaxed);
    layout = juce::jlimit (0, 2, layout);

    for (int pad = 0; pad < kNumPads; ++pad)
    {
        const int slot = activeProgram.load (std::memory_order_relaxed) * mpc::kSlotsPerProgram
                       + bank * kNumPads + pad;
        const bool hasSample = samples.get (slot) != nullptr;

        padStore.mutate (slot, [layout, hasSample] (mpc::PadSnapshot& ps)
        {
            const auto g = mpc::layoutFor (layout, ps.nameString(), ps.synthType, hasSample);
            ps.swingMode = g.swingMode;
            ps.nudgeTicks = g.nudgeTicks;
            ps.ppqMode = g.ppqMode;
        });
    }

    auto* o = new juce::DynamicObject();
    o->setProperty ("ok", true);
    o->setProperty ("layout", layout);
    return juce::var (o);
}

/* An Ableton groove (.agr) carrying the current global swing: two bars of the
   swing grid, timed by the same grooveOffset() the engine plays. The layout
   follows the "Swing MPC 3000" grooves that ship with Live. */
juce::File MPC3060AudioProcessor::exportGrooveFile()
{
    const auto p = mpc::snapshot (params);
    auto g = grooveSettings();
    g.early = (int) mpc::EarlyMode::Off;   // a groove file has no lookahead

    const float swing = mpc::quantiseSwing (p.swing, g.steps);
    const double step = mpc::gridStepBeats (g.grid);
    const char* gridName = g.grid == 0 ? "8ths" : (g.grid == 2 ? "32nds" : "16ths");
    const int gridValue = g.grid == 0 ? 1 : (g.grid == 2 ? 5 : 3);   // Live: 1 = 1/8, 3 = 1/16

    const juce::String name = juce::String ("SECTOR3060 ") + gridName + " "
                            + juce::String (swing, swing == std::round (swing) ? 0 : 1) + "%";

    juce::String notes;
    const int count = (int) std::lround (8.0 / step);

    for (int k = 0; k < count; ++k)
    {
        const double ppq = k * step;
        const auto r = mpc::grooveOffset (ppq, swing, g, mpc::PadGroove(), 0.0);
        const int velocity = juce::jlimit (1, 127, (int) std::lround (
            127.0f * mpc::accentVelocity (1.0f, r.swung, g.accentPct)));

        notes << "\t\t\t\t\t\t\t\t\t<MidiNoteEvent Time=\"" << juce::String (ppq + r.offsetBeats, 9)
              << "\" Duration=\"" << juce::String (step * 0.5, 6)
              << "\" Velocity=\"" << velocity
              << "\" VelocityDeviation=\"0\" OffVelocity=\"64\" Probability=\"1\" IsEnabled=\"true\" NoteId=\""
              << (k + 1) << "\" />\n";
    }

    juce::String xml;
    xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        << "<Ableton MajorVersion=\"5\" MinorVersion=\"11.0_432\" Creator=\"SECTOR 3060\">\n"
        << "\t<Groove>\n"
        << "\t\t<LomId Value=\"0\" />\n"
        << "\t\t<Name Value=\"" << name << "\" />\n"
        << "\t\t<Clip>\n\t\t\t<Value>\n"
        << "\t\t\t\t<MidiClip Id=\"0\" Time=\"0\">\n"
        << "\t\t\t\t\t<LomId Value=\"0\" />\n\t\t\t\t\t<LomIdView Value=\"0\" />\n"
        << "\t\t\t\t\t<CurrentStart Value=\"0\" />\n\t\t\t\t\t<CurrentEnd Value=\"8\" />\n"
        << "\t\t\t\t\t<Loop>\n"
        << "\t\t\t\t\t\t<LoopStart Value=\"0\" />\n\t\t\t\t\t\t<LoopEnd Value=\"8\" />\n"
        << "\t\t\t\t\t\t<StartRelative Value=\"0\" />\n\t\t\t\t\t\t<LoopOn Value=\"false\" />\n"
        << "\t\t\t\t\t\t<OutMarker Value=\"8\" />\n\t\t\t\t\t\t<HiddenLoopStart Value=\"0\" />\n"
        << "\t\t\t\t\t\t<HiddenLoopEnd Value=\"8\" />\n"
        << "\t\t\t\t\t</Loop>\n"
        << "\t\t\t\t\t<Name Value=\"" << name << "\" />\n"
        << "\t\t\t\t\t<Annotation Value=\"\" />\n\t\t\t\t\t<Color Value=\"24\" />\n"
        << "\t\t\t\t\t<LaunchMode Value=\"0\" />\n\t\t\t\t\t<LaunchQuantisation Value=\"0\" />\n"
        << "\t\t\t\t\t<TimeSignature>\n\t\t\t\t\t\t<TimeSignatures>\n"
        << "\t\t\t\t\t\t\t<RemoteableTimeSignature Id=\"0\">\n"
        << "\t\t\t\t\t\t\t\t<Numerator Value=\"4\" />\n\t\t\t\t\t\t\t\t<Denominator Value=\"4\" />\n"
        << "\t\t\t\t\t\t\t\t<Time Value=\"0\" />\n"
        << "\t\t\t\t\t\t\t</RemoteableTimeSignature>\n"
        << "\t\t\t\t\t\t</TimeSignatures>\n\t\t\t\t\t</TimeSignature>\n"
        << "\t\t\t\t\t<Envelopes>\n\t\t\t\t\t\t<Envelopes />\n\t\t\t\t\t</Envelopes>\n"
        << "\t\t\t\t\t<ScrollerTimePreserver>\n\t\t\t\t\t\t<LeftTime Value=\"0\" />\n"
        << "\t\t\t\t\t\t<RightTime Value=\"8\" />\n\t\t\t\t\t</ScrollerTimePreserver>\n"
        << "\t\t\t\t\t<TimeSelection>\n\t\t\t\t\t\t<AnchorTime Value=\"0\" />\n"
        << "\t\t\t\t\t\t<OtherTime Value=\"8\" />\n\t\t\t\t\t</TimeSelection>\n"
        << "\t\t\t\t\t<Legato Value=\"false\" />\n\t\t\t\t\t<Ram Value=\"false\" />\n"
        << "\t\t\t\t\t<GrooveSettings>\n\t\t\t\t\t\t<GrooveId Value=\"-1\" />\n\t\t\t\t\t</GrooveSettings>\n"
        << "\t\t\t\t\t<Disabled Value=\"false\" />\n\t\t\t\t\t<VelocityAmount Value=\"0\" />\n"
        << "\t\t\t\t\t<Grid>\n"
        << "\t\t\t\t\t\t<FixedNumerator Value=\"1\" />\n"
        << "\t\t\t\t\t\t<FixedDenominator Value=\"" << (int) std::lround (4.0 / step) << "\" />\n"
        << "\t\t\t\t\t\t<GridIntervalPixel Value=\"20\" />\n\t\t\t\t\t\t<Ntoles Value=\"2\" />\n"
        << "\t\t\t\t\t\t<SnapToGrid Value=\"true\" />\n\t\t\t\t\t\t<Fixed Value=\"true\" />\n"
        << "\t\t\t\t\t</Grid>\n"
        << "\t\t\t\t\t<FreezeStart Value=\"0\" />\n\t\t\t\t\t<FreezeEnd Value=\"0\" />\n"
        << "\t\t\t\t\t<IsWarped Value=\"true\" />\n"
        << "\t\t\t\t\t<Notes>\n\t\t\t\t\t\t<KeyTracks>\n"
        << "\t\t\t\t\t\t\t<KeyTrack Id=\"0\">\n\t\t\t\t\t\t\t\t<Notes>\n"
        << notes
        << "\t\t\t\t\t\t\t\t</Notes>\n\t\t\t\t\t\t\t\t<MidiKey Value=\"36\" />\n"
        << "\t\t\t\t\t\t\t</KeyTrack>\n"
        << "\t\t\t\t\t\t</KeyTracks>\n"
        << "\t\t\t\t\t\t<NoteIdGenerator>\n\t\t\t\t\t\t\t<NextId Value=\"" << (count + 1) << "\" />\n"
        << "\t\t\t\t\t\t</NoteIdGenerator>\n"
        << "\t\t\t\t\t</Notes>\n"
        << "\t\t\t\t</MidiClip>\n"
        << "\t\t\t</Value>\n\t\t</Clip>\n"
        << "\t\t<Grid Value=\"" << gridValue << "\" />\n"
        << "\t\t<QuantizationAmount Value=\"0\" />\n"
        << "\t\t<TimingAmount Value=\"100\" />\n"
        << "\t\t<RandomAmount Value=\"0\" />\n"
        << "\t\t<VelocityAmount Value=\"" << (std::abs (g.accentPct) > 0.01f ? 100 : 0) << "\" />\n"
        << "\t\t<Annotation Value=\"\" />\n"
        << "\t\t<SourceContext />\n"
        << "\t</Groove>\n"
        << "</Ableton>\n";

    auto dir = userDocuments()
                   .getChildFile ("SECTOR3060").getChildFile ("Grooves");
    dir.createDirectory();

    const auto file = dir.getChildFile (juce::File::createLegalFileName (name.replace ("%", "")) + ".agr");

    if (! file.replaceWithText (xml, false, false, "\n"))
        return {};

    return file;
}

void MPC3060AudioProcessor::clearPad (int pad)
{
    pad = juce::jlimit (0, kNumPads - 1, pad);
    const int slot = activeSlotBase() + pad;

    keepForUndo ("clear pad " + juce::String (pad + 1), { slot });
    samples.clear (slot);
    missing[(size_t) slot].store (false, std::memory_order_relaxed);

    padStore.mutate (slot, [] (mpc::PadSnapshot& ps)
    {
        std::memset (ps.sampleRef, 0, sizeof (ps.sampleRef));
        std::memset (ps.fileName, 0, sizeof (ps.fileName));
        ps.envSustain = 0.0f;
        ps.ownDecay = false;
        adoptLoop (ps, -1, -1, 0, 0, 60);
    });
    afterOnePadChange();
}

void MPC3060AudioProcessor::clearAllPads()
{
    {
        std::vector<int> all;
        for (int slot = 0; slot < mpc::kNumSlots; ++slot) all.push_back (slot);
        keepForUndo ("clear all pads", all);
    }
    samples.clearAll();

    for (auto& m : missing)
        m.store (false, std::memory_order_relaxed);

    for (int slot = 0; slot < mpc::kNumSlots; ++slot)
        padStore.mutate (slot, [] (mpc::PadSnapshot& ps)
        {
            std::memset (ps.sampleRef, 0, sizeof (ps.sampleRef));
            std::memset (ps.fileName, 0, sizeof (ps.fileName));
            ps.envSustain = 0.0f;
            ps.ownDecay = false;
            adoptLoop (ps, -1, -1, 0, 0, 60);
        });
    afterOnePadChange();
}

//==============================================================================
juce::var MPC3060AudioProcessor::getSnapshot()
{
    auto* root = new juce::DynamicObject();

    const int bank = activeBank.load (std::memory_order_relaxed);
    const int selected = selectedPad.load (std::memory_order_relaxed);
    const auto p = mpc::snapshot (params);

    root->setProperty ("bank", bank);
    root->setProperty ("bankLabel", juce::String::charToString ((juce::juce_wchar) ('A' + bank)));
    root->setProperty ("selectedPad", selected);
    root->setProperty ("voices", voiceCount.load (std::memory_order_relaxed));
    root->setProperty ("cpu", (int) cpuLoad.load (std::memory_order_relaxed));
    root->setProperty ("meterL", meterL.load (std::memory_order_relaxed));
    root->setProperty ("meterR", meterR.load (std::memory_order_relaxed));
    root->setProperty ("limiter", gainReduction.load (std::memory_order_relaxed));
    root->setProperty ("latency", getLatencySamples());
    root->setProperty ("sampleRate", currentSampleRate);
    root->setProperty ("engineMode", p.engineMode);
    root->setProperty ("clockHz", p.masterClock);
    root->setProperty ("compand", p.compand);
    root->setProperty ("bits", p.bitsEffective);
    root->setProperty ("namStatus", statusToString (namStatus.load (std::memory_order_relaxed)));
    root->setProperty ("namModel", namModelName);
    root->setProperty ("namError", namError);
    root->setProperty ("matrixDest", p.matrixDest);
    root->setProperty ("matrixAmount", p.matrixAmount);

    auto* matrixAmounts = new juce::Array<juce::var>();
    for (int i = 0; i < mpc::NamMatrix::kDestinations; ++i)
        matrixAmounts->add (matrixMemory.amount (i));
    root->setProperty ("matrixAmounts", juce::var (*matrixAmounts));

    auto* padNames = new juce::Array<juce::var>();
    auto* padLoaded = new juce::Array<juce::var>();
    auto* padMissing = new juce::Array<juce::var>();
    auto* padActivityArr = new juce::Array<juce::var>();
    auto* padVelocityArr = new juce::Array<juce::var>();
    auto* padMemoryArr = new juce::Array<juce::var>();

    int loadedCount = 0;

    const int base = activeSlotBase();

    for (int pad = 0; pad < kNumPads; ++pad)
    {
        const int slot = base + pad;
        const auto& ps = padStore.read (slot);
        const bool loaded = samples.get (slot) != nullptr;

        if (loaded)
            ++loadedCount;

        padNames->add (ps.nameString());
        padLoaded->add (loaded);
        padMissing->add (missing[(size_t) slot].load (std::memory_order_relaxed));
        padActivityArr->add ((int) padActivity[(size_t) slot].load (std::memory_order_relaxed));
        padVelocityArr->add (padVelocity[(size_t) slot].load (std::memory_order_relaxed));
        padMemoryArr->add (ps.elasticMemory);
    }

    root->setProperty ("padNames", juce::var (*padNames));
    root->setProperty ("padLoaded", juce::var (*padLoaded));
    root->setProperty ("padMissing", juce::var (*padMissing));
    root->setProperty ("padActivity", juce::var (*padActivityArr));
    root->setProperty ("padVelocity", juce::var (*padVelocityArr));
    root->setProperty ("padMemory", juce::var (*padMemoryArr));
    addPadSourceSnapshot (*root);
    addS9FaceSnapshot (*root);
    addOnePadSnapshot (*root);
    root->setProperty ("loadedCount", loadedCount);
    root->setProperty ("totalLoaded", samples.installedCount());
    root->setProperty ("padState", makePadStateJson (base + selected));
    {
        const int prog = activeProgram.load (std::memory_order_relaxed);
        root->setProperty ("program", prog);
        root->setProperty ("programName", model.programNames[(size_t) prog]);
        root->setProperty ("seqRunning", dispRunning.load (std::memory_order_relaxed));
        root->setProperty ("seqNumber", dispSeq.load (std::memory_order_relaxed) + 1);
        root->setProperty ("recMode", recMode.load (std::memory_order_relaxed));
    }

    return juce::var (root);
}

juce::var MPC3060AudioProcessor::makePadStateJson (int slot) const
{
    const auto& ps = padStore.read (slot);
    const auto* sample = samples.get (slot);
    const auto p = mpc::snapshot (params);

    auto* o = new juce::DynamicObject();
    o->setProperty ("ok", true);
    o->setProperty ("slot", slot);
    o->setProperty ("bank", (slot % mpc::kSlotsPerProgram) / kNumPads);
    o->setProperty ("pad", slot % kNumPads);
    o->setProperty ("program", slot / mpc::kSlotsPerProgram);
    o->setProperty ("output", ps.output);
    o->setProperty ("name", ps.nameString());
    o->setProperty ("loaded", sample != nullptr);
    o->setProperty ("missing", missing[(size_t) slot].load (std::memory_order_relaxed));
    o->setProperty ("fileName", juce::String::fromUTF8 (ps.fileName));
    o->setProperty ("sampleRef", juce::String::fromUTF8 (ps.sampleRef));
    o->setProperty ("seconds", sample != nullptr ? sample->lengthSeconds : 0.0);
    o->setProperty ("sourceRate", sample != nullptr ? sample->sourceRate : 0.0);
    o->setProperty ("trimStart", ps.trimStart);
    o->setProperty ("trimEnd", ps.trimEnd);
    o->setProperty ("reverse", ps.reverse);
    o->setProperty ("padTuning", ps.padTuning);
    o->setProperty ("padDecay", ps.padDecay);
    o->setProperty ("padGainDb", ps.padGainDb);
    o->setProperty ("padPan", ps.padPan);
    o->setProperty ("chokeGroup", ps.chokeGroup);
    o->setProperty ("velocityCurve", ps.velocityCurve);
    o->setProperty ("warpBpm", ps.warpBpm);
    o->setProperty ("synthType", ps.synthType);
    o->setProperty ("elasticMemory", ps.elasticMemory);
    // A captured pad shows what it plays: its own values plus the knobs' turn.
    const auto own = mpc::padParams (ps, p);
    const bool mem = ps.elasticMemory;
    o->setProperty ("stretchRatio", mem ? own.timestretch / 100.0f : ps.stretchRatio);
    o->setProperty ("formantSemis", mem ? own.formant : ps.formantSemis);
    o->setProperty ("padPunch", mem ? own.punch : ps.punch);
    o->setProperty ("padMatrixDest", mem ? own.matrixDest : ps.matrixDest);
    o->setProperty ("padMatrixAmount", mem ? own.matrixAmount : ps.matrixAmount);
    o->setProperty ("padPitchSemis", mem ? own.tuning : ps.pitchSemis);
    const float liveDecay = (sample == nullptr)
        ? p.decayMs * juce::jmax (0.1f, ps.padDecay)
        : p.decayMs;
    o->setProperty ("ownDecay", ps.ownDecay);
    o->setProperty ("padDecayMs", (ps.elasticMemory || ps.ownDecay)
                                     ? mpc::padDecayNow (ps, p)
                                     : juce::jlimit (20.0f, 4000.0f, liveDecay));
    addOnePadState (*o, slot);
    o->setProperty ("envAttackMs", ps.envAttackMs);
    o->setProperty ("envSustain", ps.envSustain);
    o->setProperty ("envReleaseMs", ps.envReleaseMs);
    o->setProperty ("swingMode", ps.swingMode);
    o->setProperty ("padSwingPct", ps.swingPct);
    o->setProperty ("nudgeTicks", ps.nudgeTicks);
    o->setProperty ("ppqMode", ps.ppqMode);
    o->setProperty ("swingPlayed", mpc::padSwing (p.swing, grooveSettings(), padGrooveOf (ps)));

    auto* padAmounts = new juce::Array<juce::var>();
    for (int i = 0; i < mpc::NamMatrix::kDestinations; ++i)
        padAmounts->add (mem && i == own.matrixDest ? own.matrixAmount : ps.matrixAmountForDest (i));
    o->setProperty ("padMatrixAmounts", juce::var (*padAmounts));

    auto* markers = new juce::Array<juce::var>();
    for (int i = 0; i < ps.markerCount; ++i)
    {
        auto* m = new juce::DynamicObject();
        m->setProperty ("position", ps.markers[i].position);
        m->setProperty ("targetTime", ps.markers[i].targetTime);
        markers->add (juce::var (m));
    }
    o->setProperty ("markers", juce::var (*markers));

    return juce::var (o);
}

juce::var MPC3060AudioProcessor::getPadState (int pad) const
{
    const int slot = activeSlotBase() + juce::jlimit (0, kNumPads - 1, pad);
    return makePadStateJson (slot);
}

juce::var MPC3060AudioProcessor::setPadState (int pad, const juce::var& state)
{
    const int slot = activeSlotBase() + juce::jlimit (0, kNumPads - 1, pad);

    if (! state.isObject())
        return sampleResult (false, pad, {}, 0.0, "Pad state must be an object");

    const auto global = mpc::snapshot (params);

    padStore.mutate (slot, [&state, &global] (mpc::PadSnapshot& ps)
    {
        /* A value set on the pad is the value it plays: from here on the pad
           follows the main knob from where that knob stands now. */
        if (! ps.elasticMemory && (bool) state.getProperty ("elasticMemory", false))
            mpc::stampRig (ps, global);
        if (state.hasProperty ("padPitchSemis")) ps.refTuning = global.tuning;
        if (state.hasProperty ("stretchRatio"))  ps.refStretch = juce::jlimit (0.25f, 3.0f, global.timestretch / 100.0f);
        if (state.hasProperty ("formantSemis"))  ps.refFormant = global.formant;
        if (state.hasProperty ("padPunch"))      ps.refPunch = global.punch;
        if (state.hasProperty ("padDecayMs"))    mpc::stampDecay (ps, global);
        if (state.hasProperty ("padMatrixDest") || state.hasProperty ("padMatrixAmount") || state.hasProperty ("padMatrixAmounts"))
            mpc::stampMatrix (ps, global);

        auto readFloat = [] (const juce::var& v, float fallback)
        {
            return v.isVoid() ? fallback : (float) (double) v;
        };

        if (state.hasProperty ("name"))
            ps.setName (state.getProperty ("name", {}).toString());

        ps.trimStart = juce::jlimit (0.0f, 1.0f, readFloat (state.getProperty ("trimStart", {}), ps.trimStart));
        ps.trimEnd = juce::jlimit (0.0f, 1.0f, readFloat (state.getProperty ("trimEnd", {}), ps.trimEnd));

        if (ps.trimEnd < ps.trimStart + 0.002f)
            ps.trimEnd = juce::jmin (1.0f, ps.trimStart + 0.002f);

        ps.reverse = state.hasProperty ("reverse") ? (bool) state.getProperty ("reverse", false) : ps.reverse;
        ps.padTuning = juce::jlimit (-24.0f, 24.0f, readFloat (state.getProperty ("padTuning", {}), ps.padTuning));
        ps.padDecay = juce::jlimit (0.25f, 4.0f, readFloat (state.getProperty ("padDecay", {}), ps.padDecay));
        ps.padGainDb = juce::jlimit (-48.0f, 6.0f, readFloat (state.getProperty ("padGainDb", {}), ps.padGainDb));
        ps.padPan = juce::jlimit (-1.0f, 1.0f, readFloat (state.getProperty ("padPan", {}), ps.padPan));
        ps.chokeGroup = juce::jlimit (0, 16, (int) readFloat (state.getProperty ("chokeGroup", {}), (float) ps.chokeGroup));
        ps.output = juce::jlimit (0, mpc::kNumAuxOuts, (int) readFloat (state.getProperty ("output", {}), (float) ps.output));
        ps.velocityCurve = juce::jlimit (0.0f, 1.0f, readFloat (state.getProperty ("velocityCurve", {}), ps.velocityCurve));
        ps.warpBpm = juce::jmax (0.0f, readFloat (state.getProperty ("warpBpm", {}), ps.warpBpm));

        if (state.hasProperty ("elasticMemory"))
            ps.elasticMemory = (bool) state.getProperty ("elasticMemory", ps.elasticMemory);

        ps.stretchRatio = juce::jlimit (0.25f, 3.0f, readFloat (state.getProperty ("stretchRatio", {}), ps.stretchRatio));
        ps.formantSemis = juce::jlimit (-12.0f, 12.0f, readFloat (state.getProperty ("formantSemis", {}), ps.formantSemis));
        ps.punch = juce::jlimit (0.0f, 100.0f, readFloat (state.getProperty ("padPunch", {}), ps.punch));

        if (const auto* arr = state.getProperty ("padMatrixAmounts", {}).getArray())
        {
            for (int i = 0; i < mpc::NamMatrix::kDestinations && i < arr->size(); ++i)
                ps.matrixAmounts[i] = mpc::NamMatrix::clampAmount ((float) (double) arr->getReference (i));
        }

        ps.matrixDest = juce::jlimit (0, mpc::NamMatrix::kDestinations - 1,
                                      (int) readFloat (state.getProperty ("padMatrixDest", {}),
                                                       (float) ps.matrixDest));

        if (state.hasProperty ("padMatrixAmount"))
        {
            ps.matrixAmount = mpc::NamMatrix::clampAmount (
                readFloat (state.getProperty ("padMatrixAmount", {}), ps.matrixAmount));
            ps.matrixAmounts[(size_t) ps.matrixDest] = ps.matrixAmount;
        }
        else
        {
            ps.matrixAmount = ps.matrixAmountForDest (ps.matrixDest);
        }

        ps.pitchSemis = juce::jlimit (-36.0f, 36.0f, readFloat (state.getProperty ("padPitchSemis", {}), ps.pitchSemis));
        ps.decayMs = juce::jlimit (20.0f, 8000.0f, readFloat (state.getProperty ("padDecayMs", {}), ps.decayMs));
        ps.envAttackMs = juce::jlimit (0.0f, 4000.0f, readFloat (state.getProperty ("envAttackMs", {}), ps.envAttackMs));
        ps.envSustain = juce::jlimit (0.0f, 1.0f, readFloat (state.getProperty ("envSustain", {}), ps.envSustain));
        ps.envReleaseMs = juce::jlimit (0.0f, 8000.0f, readFloat (state.getProperty ("envReleaseMs", {}), ps.envReleaseMs));
        ps.swingMode = juce::jlimit (0, 2, (int) readFloat (state.getProperty ("swingMode", {}), (float) ps.swingMode));
        ps.swingPct = juce::jlimit (50.0f, 75.0f, readFloat (state.getProperty ("padSwingPct", {}), ps.swingPct));
        ps.nudgeTicks = juce::jlimit (-12, 12, (int) std::lround (readFloat (state.getProperty ("nudgeTicks", {}), (float) ps.nudgeTicks)));
        ps.ppqMode = juce::jlimit (0, 2, (int) readFloat (state.getProperty ("ppqMode", {}), (float) ps.ppqMode));

        if (const auto* arr = state.getProperty ("markers", {}).getArray())
        {
            const int count = juce::jmin (mpc::kMaxMarkers, arr->size());
            float last = -1.0f;

            for (int i = 0; i < count; ++i)
            {
                const auto& m = arr->getReference (i);
                float pos = juce::jlimit (0.0f, 1.0f, (float) (double) m.getProperty ("position", 0.0));
                pos = juce::jmax (pos, last + 0.001f);
                last = pos;

                ps.markers[i].position = pos;
                ps.markers[i].targetTime = juce::jlimit (0.0f, 1.0f,
                    (float) (double) m.getProperty ("targetTime", (double) pos));
            }

            ps.markerCount = count;
        }
        readOnePadState (state, ps);
    });
    afterOnePadChange();

    return getPadState (pad);
}

juce::var MPC3060AudioProcessor::capturePadMemory (int pad)
{
    pad = juce::jlimit (0, kNumPads - 1, pad);
    const int slot = activeSlotBase() + pad;
    const auto p = mpc::snapshot (params);

    padStore.mutate (slot, [this, &p, slot] (mpc::PadSnapshot& ps)
    {
        ps.elasticMemory = true;
        /* The knobs' own values, not the ones after the matrix: the pad's
           matrix is applied to them again on every hit. */
        ps.stretchRatio = juce::jlimit (0.25f, 3.0f, p.timestretch / 100.0f);
        ps.formantSemis = juce::jlimit (-12.0f, 12.0f, p.formant);
        ps.punch = juce::jlimit (0.0f, 100.0f, p.punch);
        mpc::stampRig (ps, p);
        ps.matrixDest = juce::jlimit (0, mpc::NamMatrix::kDestinations - 1, p.matrixDest);

        for (int i = 0; i < mpc::NamMatrix::kDestinations; ++i)
            ps.matrixAmounts[(size_t) i] = matrixMemory.amount (i);

        ps.matrixAmount = ps.matrixAmountForDest (ps.matrixDest);
        ps.pitchSemis = juce::jlimit (-36.0f, 36.0f, p.tuning);

        /* Freeze the decay the pad is currently playing at. A sampled pad
           already uses the absolute DECAY value; a factory voice keeps the
           per-pad kit multiplier until the user edits its ENV. */
        const bool hasSample = samples.get (slot) != nullptr;
        const float capturedDecay = hasSample
            ? p.decayMs
            : p.decayMs * juce::jmax (0.1f, ps.padDecay);
        ps.decayMs = juce::jlimit (20.0f, 4000.0f, capturedDecay);
    });

    return getPadState (pad);
}

juce::var MPC3060AudioProcessor::clearPadMemory (int pad)
{
    pad = juce::jlimit (0, kNumPads - 1, pad);
    const int slot = activeSlotBase() + pad;

    padStore.mutate (slot, [] (mpc::PadSnapshot& ps) { ps.elasticMemory = false; });

    return getPadState (pad);
}

juce::var MPC3060AudioProcessor::getPeaks (int pad, int buckets) const
{
    const int slot = activeSlotBase() + juce::jlimit (0, kNumPads - 1, pad);
    const auto* sample = samples.get (slot);

    auto* o = new juce::DynamicObject();
    o->setProperty ("pad", pad);
    o->setProperty ("loaded", sample != nullptr);

    if (sample == nullptr)
    {
        o->setProperty ("min", juce::var (juce::Array<juce::var>()));
        o->setProperty ("max", juce::var (juce::Array<juce::var>()));
        return juce::var (o);
    }

    const int n = juce::jlimit (16, mpc::SampleData::kPeakBuckets, buckets);
    auto* mins = new juce::Array<juce::var>();
    auto* maxs = new juce::Array<juce::var>();

    for (int i = 0; i < n; ++i)
    {
        const int a = (int) ((int64_t) i * mpc::SampleData::kPeakBuckets / n);
        const int b = juce::jmax (a + 1, (int) ((int64_t) (i + 1) * mpc::SampleData::kPeakBuckets / n));

        float lo = 0.0f, hi = 0.0f;
        for (int k = a; k < b && k < mpc::SampleData::kPeakBuckets; ++k)
        {
            lo = juce::jmin (lo, sample->peakMin[(size_t) k]);
            hi = juce::jmax (hi, sample->peakMax[(size_t) k]);
        }

        mins->add (lo);
        maxs->add (hi);
    }

    o->setProperty ("min", juce::var (*mins));
    o->setProperty ("max", juce::var (*maxs));
    o->setProperty ("seconds", sample->lengthSeconds);
    o->setProperty ("sourceRate", sample->sourceRate);
    o->setProperty ("name", sample->name);
    return juce::var (o);
}

juce::var MPC3060AudioProcessor::getMeter() const
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("l", meterL.load (std::memory_order_relaxed));
    o->setProperty ("r", meterR.load (std::memory_order_relaxed));
    o->setProperty ("gr", gainReduction.load (std::memory_order_relaxed));
    o->setProperty ("voices", voiceCount.load (std::memory_order_relaxed));
    o->setProperty ("cpu", (int) cpuLoad.load (std::memory_order_relaxed));
    return juce::var (o);
}

juce::var MPC3060AudioProcessor::getNamInfo() const
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("status", statusToString (namStatus.load (std::memory_order_relaxed)));
    o->setProperty ("model", namModelName);
    o->setProperty ("path", namPath);
    o->setProperty ("error", namError);

    if (activeNamL != nullptr)
    {
        o->setProperty ("architecture", activeNamL->getInfo().architecture);
        o->setProperty ("modelRate", activeNamL->getModelSampleRate());
        o->setProperty ("latencySamples", activeNamL->getLatencySamples());
    }

    return juce::var (o);
}

juce::var MPC3060AudioProcessor::getMatrixState() const
{
    auto* o = new juce::DynamicObject();

    const int dest = juce::jlimit (0, mpc::NamMatrix::kDestinations - 1,
        (int) (params.matrixDest != nullptr
                   ? params.matrixDest->load (std::memory_order_relaxed) : 0.0f));
    const float amount = params.matrixAmount != nullptr
                             ? params.matrixAmount->load (std::memory_order_relaxed)
                             : mpc::NamMatrix::kDefaultAmount;

    o->setProperty ("dest", dest);
    o->setProperty ("amount", amount);

    auto* amounts = new juce::Array<juce::var>();
    for (int i = 0; i < mpc::NamMatrix::kDestinations; ++i)
        amounts->add (matrixMemory.amount (i));
    o->setProperty ("amounts", juce::var (*amounts));

    return juce::var (o);
}

juce::var MPC3060AudioProcessor::selectMatrixDest (int dest)
{
    dest = juce::jlimit (0, mpc::NamMatrix::kDestinations - 1, dest);

    /* Remember where the current destination was left before moving away. */
    if (params.matrixDest != nullptr && params.matrixAmount != nullptr)
    {
        const int previous = juce::jlimit (0, mpc::NamMatrix::kDestinations - 1,
            (int) params.matrixDest->load (std::memory_order_relaxed));
        matrixMemory.setAmount (previous,
            params.matrixAmount->load (std::memory_order_relaxed));
    }

    if (auto* p = apvts.getParameter ("matrix_dest"))
        p->setValueNotifyingHost (p->convertTo0to1 ((float) dest));

    const float amount = matrixMemory.amount (dest);

    if (auto* p = apvts.getParameter ("matrix_amount"))
        p->setValueNotifyingHost (p->convertTo0to1 (amount));

    return getMatrixState();
}

juce::var MPC3060AudioProcessor::rememberMatrixAmount (float amount)
{
    const int dest = juce::jlimit (0, mpc::NamMatrix::kDestinations - 1,
        (int) (params.matrixDest != nullptr
                   ? params.matrixDest->load (std::memory_order_relaxed) : 0.0f));

    matrixMemory.setAmount (dest, amount);
    return getMatrixState();
}

//==============================================================================
void MPC3060AudioProcessor::writePadState (const mpc::PadSnapshot& s, juce::ValueTree& target) const
{
    target.setProperty ("name", s.nameString(), nullptr);
    target.setProperty ("fileName", juce::String::fromUTF8 (s.fileName), nullptr);
    target.setProperty ("sampleRef", juce::String::fromUTF8 (s.sampleRef), nullptr);
    target.setProperty ("synthType", s.synthType, nullptr);
    target.setProperty ("trimStart", s.trimStart, nullptr);
    target.setProperty ("trimEnd", s.trimEnd, nullptr);
    target.setProperty ("reverse", s.reverse, nullptr);
    target.setProperty ("padTuning", s.padTuning, nullptr);
    target.setProperty ("padDecay", s.padDecay, nullptr);
    target.setProperty ("padGainDb", s.padGainDb, nullptr);
    target.setProperty ("padPan", s.padPan, nullptr);
    target.setProperty ("chokeGroup", s.chokeGroup, nullptr);
    target.setProperty ("velocityCurve", s.velocityCurve, nullptr);
    target.setProperty ("warpBpm", s.warpBpm, nullptr);
    target.setProperty ("elasticMemory", s.elasticMemory, nullptr);
    target.setProperty ("stretchRatio", s.stretchRatio, nullptr);
    target.setProperty ("formantSemis", s.formantSemis, nullptr);
    target.setProperty ("padPunch", s.punch, nullptr);
    target.setProperty ("padMatrixDest", s.matrixDest, nullptr);
    target.setProperty ("padMatrixAmount", s.matrixAmount, nullptr);

    juce::StringArray matrixAmounts;
    for (int i = 0; i < mpc::NamMatrix::kDestinations; ++i)
        matrixAmounts.add (juce::String (s.matrixAmountForDest (i), 2));
    target.setProperty ("padMatrixAmounts", matrixAmounts.joinIntoString (","), nullptr);

    target.setProperty ("padPitchSemis", s.pitchSemis, nullptr);
    target.setProperty ("padDecayMs", s.decayMs, nullptr);
    target.setProperty ("ownDecay", s.ownDecay, nullptr);
    target.setProperty ("refTuning", s.refTuning, nullptr);
    target.setProperty ("refStretch", s.refStretch, nullptr);
    target.setProperty ("refFormant", s.refFormant, nullptr);
    target.setProperty ("refPunch", s.refPunch, nullptr);
    target.setProperty ("refDecayMs", s.refDecayMs, nullptr);
    target.setProperty ("refMatrixDest", s.refMatrixDest, nullptr);
    target.setProperty ("refMatrixAmount", s.refMatrixAmount, nullptr);
    target.setProperty ("envAttackMs", s.envAttackMs, nullptr);
    target.setProperty ("envSustain", s.envSustain, nullptr);
    target.setProperty ("envReleaseMs", s.envReleaseMs, nullptr);
    target.setProperty ("swingMode", s.swingMode, nullptr);
    target.setProperty ("padSwingPct", s.swingPct, nullptr);
    target.setProperty ("nudgeTicks", s.nudgeTicks, nullptr);
    target.setProperty ("ppqMode", s.ppqMode, nullptr);
    target.setProperty ("output", s.output, nullptr);
    if (! (s.anvil == mpc::AnvilSettings {}))
    {
        target.setProperty ("anvilOn", s.anvil.on, nullptr);
        for (const auto& spec : mpc::anvilSpecs())
            target.setProperty ("anvil_" + juce::String (spec.id), s.anvil.*(spec.value), nullptr);
    }
    if (onePad.load())
    {
        target.setProperty ("throughDac", s.throughDac, nullptr);
        target.setProperty ("throughBus", s.throughBus, nullptr);
        target.setProperty ("stereo", s.stereo, nullptr);
        target.setProperty ("padCutoff", s.padCutoff, nullptr);
        target.setProperty ("padReso", s.padReso, nullptr);
        target.setProperty ("velCut", s.velCut, nullptr);
        target.setProperty ("velLevel", s.velLevel, nullptr);
        target.setProperty ("rootNote", s.rootNote, nullptr);
        target.setProperty ("loopStart", s.loopStart, nullptr);
        target.setProperty ("loopEnd", s.loopEnd, nullptr);
        target.setProperty ("loopType", s.loopType, nullptr);
        target.setProperty ("dwellMs", s.dwellMs, nullptr);
        target.setProperty ("keyOn", s.keyOn, nullptr);
        target.setProperty ("keyNote", s.keyNote, nullptr);
    }
    target.setProperty ("markerCount", s.markerCount, nullptr);

    for (int i = 0; i < s.markerCount; ++i)
    {
        target.setProperty ("marker" + juce::String (i) + "pos", s.markers[i].position, nullptr);
        target.setProperty ("marker" + juce::String (i) + "target", s.markers[i].targetTime, nullptr);
    }
}

void MPC3060AudioProcessor::readPadState (const juce::ValueTree& source, mpc::PadSnapshot& s) const
{
    auto get = [&source] (const char* id, double fallback)
    {
        return (float) (double) source.getProperty (juce::Identifier (id), fallback);
    };

    s.setName (source.getProperty ("name", s.nameString()).toString());
    mpc::PadSnapshot::setText (s.fileName, sizeof (s.fileName),
                               source.getProperty ("fileName", {}).toString());
    mpc::PadSnapshot::setText (s.sampleRef, sizeof (s.sampleRef),
                               source.getProperty ("sampleRef", {}).toString());

    s.synthType = juce::jlimit (0, 3, (int) get ("synthType", s.synthType));
    s.trimStart = juce::jlimit (0.0f, 1.0f, get ("trimStart", s.trimStart));
    s.trimEnd = juce::jlimit (0.0f, 1.0f, get ("trimEnd", s.trimEnd));
    if (s.trimEnd < s.trimStart + 0.002f)
        s.trimEnd = juce::jmin (1.0f, s.trimStart + 0.002f);

    s.reverse = (bool) source.getProperty ("reverse", s.reverse);
    s.padTuning = juce::jlimit (-24.0f, 24.0f, get ("padTuning", s.padTuning));
    s.padDecay = juce::jlimit (0.25f, 4.0f, get ("padDecay", s.padDecay));
    s.padGainDb = juce::jlimit (-48.0f, 6.0f, get ("padGainDb", s.padGainDb));
    s.padPan = juce::jlimit (-1.0f, 1.0f, get ("padPan", s.padPan));
    s.chokeGroup = juce::jlimit (0, 16, (int) get ("chokeGroup", (float) s.chokeGroup));
    s.output = juce::jlimit (0, mpc::kNumAuxOuts, (int) get ("output", (float) s.output));
    s.velocityCurve = juce::jlimit (0.0f, 1.0f, get ("velocityCurve", s.velocityCurve));
    s.warpBpm = juce::jmax (0.0f, get ("warpBpm", s.warpBpm));
    s.elasticMemory = (bool) source.getProperty ("elasticMemory", s.elasticMemory);
    s.stretchRatio = juce::jlimit (0.25f, 3.0f, get ("stretchRatio", s.stretchRatio));
    s.formantSemis = juce::jlimit (-12.0f, 12.0f, get ("formantSemis", s.formantSemis));
    s.punch = juce::jlimit (0.0f, 100.0f, get ("padPunch", s.punch));
    s.matrixDest = juce::jlimit (0, mpc::NamMatrix::kDestinations - 1, (int) get ("padMatrixDest", (float) s.matrixDest));
    s.matrixAmount = juce::jlimit (-100.0f, 100.0f, get ("padMatrixAmount", s.matrixAmount));

    {
        const auto stored = source.getProperty ("padMatrixAmounts", {}).toString();

        if (stored.isNotEmpty())
        {
            auto tokens = juce::StringArray::fromTokens (stored, ",", "");
            for (int i = 0; i < mpc::NamMatrix::kDestinations && i < tokens.size(); ++i)
                s.matrixAmounts[(size_t) i] = mpc::NamMatrix::clampAmount (tokens[i].getFloatValue());
        }
    }

    s.pitchSemis = juce::jlimit (-36.0f, 36.0f, get ("padPitchSemis", s.pitchSemis));
    s.decayMs = juce::jlimit (20.0f, 8000.0f, get ("padDecayMs", s.decayMs));
    s.ownDecay = (bool) source.getProperty ("ownDecay", false);

    /* Sessions before 1.7 have no knob positions: take the ones they load
       with, so every pad opens sounding exactly as it was saved. */
    mpc::stampRig (s, mpc::snapshot (params));
    s.refTuning = get ("refTuning", s.refTuning);
    s.refStretch = get ("refStretch", s.refStretch);
    s.refFormant = get ("refFormant", s.refFormant);
    s.refPunch = get ("refPunch", s.refPunch);
    s.refDecayMs = get ("refDecayMs", s.refDecayMs);
    s.refMatrixDest = (int) source.getProperty ("refMatrixDest", s.refMatrixDest);
    s.refMatrixAmount = get ("refMatrixAmount", s.refMatrixAmount);
    s.envAttackMs = juce::jlimit (0.0f, 4000.0f, get ("envAttackMs", s.envAttackMs));
    s.envReleaseMs = juce::jlimit (0.0f, 8000.0f, get ("envReleaseMs", s.envReleaseMs));
    s.swingMode = juce::jlimit (0, 2, (int) get ("swingMode", (float) s.swingMode));
    s.swingPct = juce::jlimit (50.0f, 75.0f, get ("padSwingPct", s.swingPct));
    s.nudgeTicks = juce::jlimit (-12, 12, (int) std::lround (get ("nudgeTicks", (float) s.nudgeTicks)));
    s.ppqMode = juce::jlimit (0, 2, (int) get ("ppqMode", (float) s.ppqMode));

    /* v1.2 projects have no envSustain. A pad that already points at a sample
       must migrate to full sustain or its long tail would still be cut by the
       old fixed decay. Synth pads keep the one-shot default. */
    if (source.hasProperty ("envSustain"))
        s.envSustain = juce::jlimit (0.0f, 1.0f, get ("envSustain", s.envSustain));
    else if (s.sampleRef[0] != 0 || s.fileName[0] != 0)
        s.envSustain = 1.0f;

    // A pad saved before the ANVIL page, or never touched on it, has none of these.
    s.anvil = {};
    s.anvil.on = (bool) source.getProperty ("anvilOn", false);
    for (const auto& spec : mpc::anvilSpecs())
        mpc::setAnvilValue (s.anvil, spec, (double) source.getProperty ("anvil_" + juce::String (spec.id), spec.def));

    // One sound per pad: a pad saved before has none of these and stays as it was.
    s.throughDac = (bool) source.getProperty ("throughDac", false);
    s.throughBus = (bool) source.getProperty ("throughBus", true);
    s.stereo = (bool) source.getProperty ("stereo", false);
    s.padCutoff = juce::jlimit (20.0f, 20000.0f, get ("padCutoff", 20000.0));
    s.padReso = juce::jlimit (0.0f, 1.0f, get ("padReso", 0.0));
    s.velCut = juce::jlimit (0.0f, 1.0f, get ("velCut", 0.0));
    s.velLevel = juce::jlimit (0.0f, 1.0f, get ("velLevel", 1.0));
    s.rootNote = juce::jlimit (0, 127, (int) source.getProperty ("rootNote", 60));
    s.loopStart = juce::jmax (-1, (int) source.getProperty ("loopStart", -1));
    s.loopEnd = juce::jmax (-1, (int) source.getProperty ("loopEnd", -1));
    s.loopType = juce::jlimit (0, 3, (int) source.getProperty ("loopType", 0));
    s.dwellMs = juce::jmax (0, (int) source.getProperty ("dwellMs", 0));
    s.keyOn = (bool) source.getProperty ("keyOn", false);
    s.keyNote = juce::jlimit (0, 127, (int) source.getProperty ("keyNote", 60));

    s.markerCount = juce::jlimit (0, mpc::kMaxMarkers, (int) get ("markerCount", 0.0f));

    for (int i = 0; i < s.markerCount; ++i)
    {
        const auto pos = "marker" + juce::String (i) + "pos";
        const auto target = "marker" + juce::String (i) + "target";
        s.markers[i].position = juce::jlimit (0.0f, 1.0f, get (pos.toRawUTF8(), 0.0));
        s.markers[i].targetTime = juce::jlimit (0.0f, 1.0f, get (target.toRawUTF8(), 0.0));
    }
}

void MPC3060AudioProcessor::restoreSamplesFromState()
{
    for (auto& m : missing)
        m.store (false, std::memory_order_relaxed);

    const auto all = padStore.copyAll();

    for (int slot = 0; slot < mpc::kNumSlots; ++slot)
    {
        samples.clear (slot);

        const auto& ps = all[(size_t) slot];
        const juce::String ref = juce::String::fromUTF8 (ps.sampleRef);

        if (ref.isEmpty())
            continue;

        const auto file = getSampleDirectory().getChildFile (ref);

        if (! file.existsAsFile())
        {
            missing[(size_t) slot].store (true, std::memory_order_relaxed);
            continue;
        }

        installSampleAsync (slot, file, ps.nameString(), ref, nullptr, nullptr, true);
    }
}

//==============================================================================
void MPC3060AudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto tree = apvts.copyState();

    tree.setProperty ("mpcVersion", 3, nullptr);
    tree.setProperty ("activeBank", activeBank.load (std::memory_order_relaxed), nullptr);
    tree.setProperty ("selectedPad", selectedPad.load (std::memory_order_relaxed), nullptr);
    tree.setProperty ("mpcMatrixAmounts", matrixMemory.encode(), nullptr);
    tree.setProperty ("namModel", namModelName, nullptr);
    tree.setProperty ("namPath", namPath, nullptr);

    tree.setProperty ("grooveGrid", grooveGrid.load(), nullptr);
    tree.setProperty ("grooveSteps", grooveSteps.load(), nullptr);
    tree.setProperty ("grooveEarly", grooveEarly.load(), nullptr);
    tree.setProperty ("groovePpq96", groovePpq96.load(), nullptr);
    tree.setProperty ("grooveLive", grooveLive.load(), nullptr);
    tree.setProperty ("grooveAccent", grooveAccent.load(), nullptr);

    tree.setProperty ("activeProgram", activeProgram.load(), nullptr);
    tree.setProperty ("seqModel", juce::JSON::toString (mpc::seq::modelToVar (model), true), nullptr);
    tree.setProperty ("seqSync", seqSync.load(), nullptr);
    tree.setProperty ("seqEnabled", seqEnabled.load(), nullptr);
    tree.setProperty ("songMode", songMode.load(), nullptr);
    tree.setProperty ("recTrack", recTrack.load(), nullptr);
    tree.setProperty ("metroMode", metroMode.load(), nullptr);
    tree.setProperty ("metroLevel", metroLevel.load(), nullptr);
    tree.setProperty ("countIn", countIn.load(), nullptr);
    tree.setProperty ("repeatValue", repeatValue.load(), nullptr);
    tree.setProperty ("levelsOn", levelsOn.load(), nullptr);
    tree.setProperty ("levelsType", levelsType.load(), nullptr);
    tree.setProperty ("levelsSource", levelsSource.load(), nullptr);
    tree.setProperty ("soloMask", (int) soloMask.load(), nullptr);
    saveS9State (tree);

    tree.removeChild (tree.getChildWithName ("PADS"), nullptr);

    juce::ValueTree pads ("PADS");
    const auto all = padStore.copyAll();

    for (int slot = 0; slot < mpc::kNumSlots; ++slot)
    {
        juce::ValueTree pad ("PAD");
        pad.setProperty ("slot", slot, nullptr);
        pad.setProperty ("bank", slot / kNumPads, nullptr);
        pad.setProperty ("index", slot % kNumPads, nullptr);
        writePadState (all[(size_t) slot], pad);
        pads.appendChild (pad, nullptr);
    }

    tree.appendChild (pads, nullptr);

    if (auto xml = tree.createXml())
        copyXmlToBinary (*xml, destData);
}

void MPC3060AudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);

    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return;

    apvts.replaceState (juce::ValueTree::fromXml (*xml));

    auto all = padStore.copyAll();

    if (const auto pads = apvts.state.getChildWithName ("PADS").createCopy(); pads.isValid())
    {
        for (int i = 0; i < pads.getNumChildren(); ++i)
        {
            const auto child = pads.getChild (i);
            const int slot = juce::jlimit (0, mpc::kNumSlots - 1, (int) child.getProperty ("slot", 0));
            readPadState (child, all[(size_t) slot]);
        }
    }

    padStore.publishAll (all);

    activeBank.store (juce::jlimit (0, mpc::kNumBanks - 1,
                         (int) apvts.state.getProperty ("activeBank", 0)), std::memory_order_relaxed);
    selectedPad.store (juce::jlimit (0, kNumPads - 1,
                          (int) apvts.state.getProperty ("selectedPad", 0)), std::memory_order_relaxed);
    namModelName = apvts.state.getProperty ("namModel", {}).toString();
    namPath = apvts.state.getProperty ("namPath", {}).toString();
    namError.clear();

    {
        const auto& s = apvts.state;
        grooveGrid.store (juce::jlimit (0, 2, (int) s.getProperty ("grooveGrid", (int) mpc::SwingGrid::Sixteenths)));
        grooveSteps.store (juce::jlimit (0, 2, (int) s.getProperty ("grooveSteps", (int) mpc::SwingSteps::WholePercent)));
        grooveEarly.store (juce::jlimit (0, 2, (int) s.getProperty ("grooveEarly", 0)));
        groovePpq96.store ((bool) s.getProperty ("groovePpq96", false));
        grooveLive.store ((bool) s.getProperty ("grooveLive", false));
        grooveAccent.store (juce::jlimit (-30.0f, 30.0f, (float) (double) s.getProperty ("grooveAccent", 0.0)));
        updateLatency();

        // ---- CLASSIC SEQ (v1.5.0); a v1.4 project has none of these.
        activeProgram.store (juce::jlimit (0, mpc::kNumPrograms - 1, (int) s.getProperty ("activeProgram", 0)));
        mpc::seq::modelFromVar (juce::JSON::parse (s.getProperty ("seqModel", {}).toString()), model);
        undoStack.clear();
        redoStack.clear();
        publishModel();
        seqSync.store (juce::jlimit (0, 1, (int) s.getProperty ("seqSync", 0)));
        seqEnabled.store ((bool) s.getProperty ("seqEnabled", true));
        songMode.store ((bool) s.getProperty ("songMode", false));
        recTrack.store (juce::jlimit (0, mpc::seq::kTracks - 1, (int) s.getProperty ("recTrack", 0)));
        metroMode.store (juce::jlimit (0, 2, (int) s.getProperty ("metroMode", 1)));
        metroLevel.store (juce::jlimit (0.0f, 1.0f, (float) (double) s.getProperty ("metroLevel", 0.5)));
        countIn.store ((bool) s.getProperty ("countIn", true));
        repeatValue.store (juce::jlimit (1, 6, (int) s.getProperty ("repeatValue", (int) mpc::seq::Nv16)));
        levelsOn.store ((bool) s.getProperty ("levelsOn", false));
        levelsType.store (juce::jlimit (0, 3, (int) s.getProperty ("levelsType", 0)));
        levelsSource.store (juce::jlimit (0, mpc::kSlotsPerProgram - 1, (int) s.getProperty ("levelsSource", 0)));
        soloMask.store ((uint32_t) (int) s.getProperty ("soloMask", 0) & 0xffffu);
        loadS9State (s);
        recMode.store (0);
        freePlay.store (false);
    }

    if (namPath.isNotEmpty() && juce::File (namPath).existsAsFile())
    {
        namStatus.store (4, std::memory_order_relaxed);
        loadNamModelFromFile (juce::File (namPath));
    }
    else
    {
        namStatus.store (namModelName.isNotEmpty() ? 3 : 0, std::memory_order_relaxed);
    }

    matrixMemory.decode (apvts.state.getProperty ("mpcMatrixAmounts", {}).toString());

    /* The live parameter pair is authoritative for the destination that is
       selected on load; the stored table supplies the other six. */
    if (params.matrixDest != nullptr && params.matrixAmount != nullptr)
        matrixMemory.setAmount ((int) params.matrixDest->load (std::memory_order_relaxed),
                                params.matrixAmount->load (std::memory_order_relaxed));

    restoreSamplesFromState();
    finishOnePadLoad (apvts.state);
}

//==============================================================================
juce::AudioProcessorEditor* MPC3060AudioProcessor::createEditor()
{
    return new MPC3060AudioProcessorEditor (*this);
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new MPC3060AudioProcessor();
}
