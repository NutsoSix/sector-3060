/* SECTOR 3060: the SECTOR-9 engine merged into the MPC 3060 processor.
   Every SECTOR-9 feature runs in its own engine (S9/): pads and keymapped disk
   programs, LAYERS, CHOP, STRETCH, machines (DAC / PREAMP), MOD, PRINT,
   LIBRARY, OUTPUTS, MIDI learn. This file joins it to the 3060:
     - audio: mixed into the main out, either straight (its own machines) or
       through the 3060 bus (drive, DAC, NAM, tone, filter); always before the
       limiter, so both share the latency the plugin reports;
     - MIDI: by channel (S9 ROUTE), and from CLASSIC SEQ tracks set to S-9;
     - parameters: forwarded to the host as s9_<id> (S9Host.h);
     - state: saved inside the 3060's own state;
     - LIBRARY: disks, programs, samples and files load into the engine. */

#include "PluginProcessor.h"
#include "S9Host.h"
#include "S9/S9Processor.h"
#include "LiveImage.h"

void MPC3060AudioProcessor::createS9Engine()
{
    s9 = std::make_unique<Sector9Processor>();
    // Ableton Live devices and sets mount in S-9 like a disk: multi-sample instruments keep every zone.
    disk::openAbleton = [] (const juce::File& f, juce::String& e) { return mpc::openAbletonAsDisk (f, e); };

    for (auto* p : s9->getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (p))
        {
            auto fwd = std::make_unique<S9ForwardParam> (*ranged);
            s9Forwards.push_back (fwd.get());
            addParameter (fwd.release());
        }
    createOnePad();
}

void MPC3060AudioProcessor::destroyS9Engine()
{
    for (auto* f : s9Forwards)
        f->detach();
    s9Forwards.clear();
    s9.reset();
}

void MPC3060AudioProcessor::prepareS9 (double sampleRate, int blockSize)
{
    if (s9 == nullptr)
        return;
    s9->setRateAndBufferSizeDetails (sampleRate, blockSize);
    s9->prepareToPlay (sampleRate, blockSize);
    s9Buffer.setSize (juce::jmax (2, s9->getTotalNumOutputChannels()), juce::jmax (1, blockSize), false, true, true);
    s9Midi.ensureSize (4096);
    s9QueueCount = 0;
}

void MPC3060AudioProcessor::queueS9Note (int64_t time, int note, float velocity, bool on)
{
    if (s9QueueCount >= (int) s9Queue.size())
        return;
    s9Queue[(size_t) s9QueueCount++] = { time, juce::jlimit (0, 127, note), velocity, on };
}

bool MPC3060AudioProcessor::routeToS9 (const juce::MidiMessage& msg, int offset, bool& toPads)
{
    const int route = s9Route.load (std::memory_order_relaxed);
    const int ch = msg.getChannel();   // 0 for non-channel messages
    toPads = true;

    bool toS9 = false;
    if (route >= 1 && route <= 16)
    {
        toS9 = ch == route;
        toPads = ! toS9;
    }
    else if (route == kS9RouteAll)
        toS9 = true;
    else if (route == kS9RouteOnly)
    {
        toS9 = true;
        toPads = false;
    }

    if (toS9)
        s9Midi.addEvent (msg, offset);
    return toS9;
}

void MPC3060AudioProcessor::renderS9 (int numSamples, int64_t blockStartClock, float* outL, float* outR, bool throughBus)
{
    if (s9 == nullptr)
        return;

    // Sequencer notes that fall due in this block.
    const int64_t blockEnd = blockStartClock + numSamples;
    int kept = 0;
    for (int q = 0; q < s9QueueCount; ++q)
    {
        const auto& n = s9Queue[(size_t) q];
        if (n.time < blockEnd)
        {
            const int at = (int) juce::jlimit ((int64_t) 0, (int64_t) numSamples - 1, n.time - blockStartClock);
            s9Midi.addEvent (n.on ? juce::MidiMessage::noteOn (1, n.note, juce::jlimit (0.0f, 1.0f, n.velocity))
                                  : juce::MidiMessage::noteOff (1, n.note), at);
        }
        else
            s9Queue[(size_t) kept++] = n;
    }
    s9QueueCount = kept;

    if (s9Buffer.getNumSamples() < numSamples)
        return;   // the host broke its promised block size: skip rather than allocate

    s9->setPlayHead (getPlayHead());
    juce::AudioBuffer<float> view (s9Buffer.getArrayOfWritePointers(), s9Buffer.getNumChannels(), numSamples);
    view.clear();
    s9->processBlock (view, s9Midi);
    s9Midi.clear();

    const float gain = juce::Decibels::decibelsToGain (s9GainDb.load (std::memory_order_relaxed), -60.0f);
    const float* l = view.getReadPointer (0);
    const float* r = view.getNumChannels() > 1 ? view.getReadPointer (1) : l;
    for (int i = 0; i < numSamples; ++i)
    {
        outL[i] += l[i] * gain;
        if (outR != outL)
            outR[i] += r[i] * gain;
    }
    juce::ignoreUnused (throughBus);
}

void MPC3060AudioProcessor::saveS9State (juce::ValueTree& tree)
{
    tree.setProperty ("s9Route", s9Route.load(), nullptr);
    tree.setProperty ("s9GainDb", s9GainDb.load(), nullptr);
    tree.setProperty ("s9Through", s9ThroughBus.load(), nullptr);
    tree.setProperty ("padSource", getPadSource(), nullptr);
    saveOnePad (tree);
    if (s9 != nullptr)
    {
        juce::MemoryBlock mb;
        s9->getStateInformation (mb);
        tree.setProperty ("s9State", mb.toBase64Encoding(), nullptr);
    }
}

void MPC3060AudioProcessor::loadS9State (const juce::ValueTree& tree)
{
    s9Route.store (juce::jlimit (0, kS9RouteOnly, (int) tree.getProperty ("s9Route", 2)));
    s9GainDb.store (juce::jlimit (-60.0f, 12.0f, (float) (double) tree.getProperty ("s9GainDb", 0.0)));
    s9ThroughBus.store ((bool) tree.getProperty ("s9Through", false));
    loadOnePad (tree);                // whether the pads are one, before the engine reads its own state
    const auto text = tree.getProperty ("s9State", {}).toString();
    if (s9 != nullptr && text.isNotEmpty())
    {
        juce::MemoryBlock mb;
        if (mb.fromBase64Encoding (text) && mb.getSize() > 0)
            s9->setStateInformation (mb.getData(), (int) mb.getSize());
    }
    if (onePad.load())
        return;
    // After the engine's own state, so the source's PADS / KEYS mode wins over a stale one.
    setPadSource ((int) tree.getProperty ("padSource", (int) kSrcMpc));
}

//==============================================================================
// LIBRARY -> engine (message thread)
juce::var MPC3060AudioProcessor::s9Load (const juce::var& a)
{
    auto result = [] (bool ok, const juce::String& error = {})
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("ok", ok);
        if (error.isNotEmpty())
            o->setProperty ("error", error);
        return juce::var (o);
    };
    if (s9 == nullptr)
        return result (false, "The S-9 engine is not running");

    const int pad = juce::jlimit (0, Sector9Processor::numPads - 1, (int) a.getProperty ("pad", 0));
    // Smart merge: a sample on an S-9 pad becomes playable from the main pads without losing any
    // MPC pad (SMART plays S-9 only where the MPC pad is empty); with a program on the keys, pads join it.
    auto padLoadedResult = [this, &result]
    {
        if (onePad.load())
            return lastS9SetOk ? result (true) : result (false, "Could not keep the sound: the sample library is full or cannot be written");
        const int src = getPadSource();
        if (src == kSrcMpc)
            setPadSource (kSrcSmart);
        else if (src == kSrcS9Keys && s9->programZones() > 0)
            setPadSource (kSrcS9Split);
        auto r = result (true);
        r.getDynamicObject()->setProperty ("padSource", getPadSource());
        return r;
    };
    const juce::File file (a.getProperty ("path", "").toString());
    const auto diskPath = a.getProperty ("disk", "").toString();

    // A disk image: the engine mounts it itself, so its session finds it again.
    if (diskPath.isNotEmpty())
    {
        juce::String err;
        auto* image = s9->mount (juce::File (diskPath), err);
        if (image == nullptr)
            return result (false, err.isNotEmpty() ? err : juce::String ("Could not mount the disk"));

        auto progId = a.getProperty ("program", "").toString();
        if (progId.isEmpty() && (bool) a.getProperty ("first", false) && ! image->programs.empty())
            progId = image->programs.front().id;     // an Ableton file: its kit / instrument
        if (progId.isNotEmpty())
        {
            const auto* prog = image->findProgram (progId);
            if (prog == nullptr)
                return result (false, "Program not found on the disk");
            if (! s9->loadProgram (*image, *prog, err))
                return result (false, err);
            if (onePad.load())            // one pad: the program is what KEYS plays
            {
                keysFrom.store (kKeysProgram);
                auto r = result (true);
                r.getDynamicObject()->setProperty ("zones", s9->programZones());
                r.getDynamicObject()->setProperty ("name", s9->programName());
                r.getDynamicObject()->setProperty ("programs", (int) image->programs.size());
                return r;
            }
            // A program plays from the keyboard: KEYS mode, as the engine's own LOAD does.
            if (auto* mode = s9->params.getParameter ("mode"))
                mode->setValueNotifyingHost (mode->convertTo0to1 (1.0f));
            // Smart switch: the program goes on the keys; the MPC pads stay where they were.
            const int src = getPadSource();
            setPadSource (src == kSrcS9Pads || src == kSrcS9Keys ? kSrcS9Keys : src == kSrcS9Split ? kSrcS9Split : kSrcMpcKeys);
            auto r = result (true);
            r.getDynamicObject()->setProperty ("padSource", getPadSource());
            r.getDynamicObject()->setProperty ("zones", s9->programZones());
            r.getDynamicObject()->setProperty ("name", s9->programName());
            r.getDynamicObject()->setProperty ("programs", (int) image->programs.size());
            return r;
        }
        if (const auto sampleId = a.getProperty ("sample", "").toString(); sampleId.isNotEmpty())
        {
            const auto* info = image->find (sampleId);
            if (info == nullptr)
                return result (false, "Sample not found on the disk");
            if (! s9->loadFromDisk (pad, *image, *info, err))
                return result (false, err);
            return padLoadedResult();
        }
        if (s9->onLibraryChanged)
            s9->onLibraryChanged();
        return result (true);   // just mounted: it shows in the engine's LIBRARY
    }

    if (file.isDirectory())
    {
        const int n = s9->loadFolder (file);
        return n > 0 ? padLoadedResult() : result (false, "No samples in the folder");
    }
    if (file.existsAsFile())
        {
        const bool ok = s9->loadPad (pad, file);
        return ok ? padLoadedResult() : result (false, "Could not load " + file.getFileName());
    }

    return result (false, "Nothing to load");
}

//==============================================================================
// PAD SOURCE: the main panel's pads (and the MIDI ROUTE gives them) across both engines.
const char* MPC3060AudioProcessor::padSourceName (int source)
{
    static const char* names[] = { "MPC", "S-9 PADS", "S-9 KEYS", "S-9 PADS+KEYS", "MPC + S-9", "SMART", "MPC + KEYS" };
    return names[juce::jlimit (0, (int) kNumPadSources - 1, source)];
}

static bool sourceUsesKeys (int source)
{
    return source == MPC3060AudioProcessor::kSrcS9Keys || source == MPC3060AudioProcessor::kSrcS9Split
        || source == MPC3060AudioProcessor::kSrcMpcKeys;
}

void MPC3060AudioProcessor::setPadSource (int source)
{
    if (onePad.load())
        source = kSrcMpc;             // there is one set of pads
    source = juce::jlimit (0, (int) kNumPadSources - 1, source);
    padSource.store (source, std::memory_order_relaxed);
    if (s9 == nullptr)
        return;
    s9->splitKeys.store (source == kSrcS9Split, std::memory_order_relaxed);
    if (source != kSrcMpc)   // MPC alone leaves the engine as it is: ROUTE may still play it
        if (auto* mode = s9->params.getParameter ("mode"))
        {
            const float want = sourceUsesKeys (source) ? 1.0f : 0.0f;
            if (std::abs (mode->convertFrom0to1 (mode->getValue()) - want) > 0.5f)
                mode->setValueNotifyingHost (mode->convertTo0to1 (want));
        }
    lastEngineKeys = s9->params.getRawParameterValue ("mode")->load() > 0.5f ? 1 : 0;
}

void MPC3060AudioProcessor::syncPadSourceFromEngine()
{
    if (s9 == nullptr)
        return;
    const int keys = s9->params.getRawParameterValue ("mode")->load() > 0.5f ? 1 : 0;
    if (lastEngineKeys < 0 || keys == lastEngineKeys)
    {
        lastEngineKeys = keys;
        return;
    }
    lastEngineKeys = keys;

    // The engine's PADS / KEYS switch moved (S-9 window, a program LOAD, automation): follow it.
    const int src = getPadSource();
    int next = src;
    if (keys == 1)
        next = src == kSrcS9Pads ? kSrcS9Keys : (src == kSrcLayer || src == kSrcSmart) ? kSrcMpcKeys : src;
    else
        next = (src == kSrcS9Keys || src == kSrcS9Split) ? kSrcS9Pads : src == kSrcMpcKeys ? kSrcSmart : src;
    if (next != src)
    {
        padSource.store (next, std::memory_order_relaxed);
        s9->splitKeys.store (next == kSrcS9Split, std::memory_order_relaxed);
        lastPadSourceNote = juce::String ("S-9 ") + (keys ? "KEYS" : "PADS") + " MODE" + juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 ")) + "PADS PLAY " + padSourceName (next);
    }
}

bool MPC3060AudioProcessor::padSourceClick (int programPad, int slot, float velocity)
{
    const int src = getPadSource();
    if (s9 == nullptr || src == kSrcMpc || src == kSrcMpcKeys)
        return true;

    const int s9Pad = programPad & (Sector9Processor::numPads - 1);
    int note = Sector9Processor::firstNote + s9Pad;
    bool mpcToo = false;
    switch (src)
    {
        case kSrcS9Keys:  note = 36 + juce::jlimit (0, 63, programPad); break;   // A01 = C1 … D16 = D#6
        case kSrcLayer:   mpcToo = true; break;
        case kSrcSmart:
            if (samples.get (slot) != nullptr || ! s9->padLoaded (s9Pad))
                return true;   // the MPC pad has a sample (or neither has): the 3060 plays it
            break;
        default: break;        // S-9 PADS, PADS+KEYS: the S-9 pad
    }
    // A click has no key-up: hold it 0.3 s (one-shot pads ignore it, keys release).
    queueS9Note (sampleClock, note, velocity, true);
    queueS9Note (sampleClock + (int64_t) (0.3 * currentSampleRate), note, 0.0f, false);
    return mpcToo;
}

bool MPC3060AudioProcessor::padSourceMidi (const juce::MidiMessage& msg, int offset, bool alreadyToS9)
{
    const int src = getPadSource();
    if (s9 == nullptr || src == kSrcMpc)
        return true;

    if (! msg.isNoteOnOrOff())
    {
        // Controllers, pitch bend, all-notes-off: both engines hear them.
        if (! alreadyToS9 && (msg.isController() || msg.isPitchWheel() || msg.isChannelPressure() || msg.isAftertouch()))
            s9Midi.addEvent (msg, offset);
        return true;
    }

    const int n = msg.getNoteNumber() & 127;
    if (msg.isNoteOff())
    {
        const int r = noteRoute[(size_t) n];
        noteRoute[(size_t) n] = 0;
        if ((r == 0 || (r & 1) != 0) && ! alreadyToS9)
            s9Midi.addEvent (juce::MidiMessage::noteOff (juce::jmax (1, msg.getChannel()), r == 0 ? n : (int) noteS9[(size_t) n]), offset);
        return r == 0 || (r & 2) != 0;
    }

    const bool padRange = n >= 36 && n <= 99;
    const int padNote = Sector9Processor::firstNote + ((n - 36) & (Sector9Processor::numPads - 1));
    bool toS9 = false, toMpc = false;
    int s9Note = n;
    switch (src)
    {
        case kSrcS9Pads:  toS9 = padRange; s9Note = padNote; break;
        case kSrcS9Keys:
        case kSrcS9Split: toS9 = true; break;
        case kSrcLayer:   toMpc = true; toS9 = padRange; s9Note = padNote; break;
        case kSrcMpcKeys: toMpc = padRange; toS9 = ! padRange; break;
        case kSrcSmart:
        {
            toMpc = true;
            if (padRange)
            {
                const int programPad = n <= 51 ? activeBank.load (std::memory_order_relaxed) * mpc::kNumPads + (n - 36) : n - 36;
                const int slot = activeProgram.load (std::memory_order_relaxed) * mpc::kSlotsPerProgram + programPad;
                const int s9Pad = programPad & (Sector9Processor::numPads - 1);
                if (samples.get (slot) == nullptr && s9->padLoaded (s9Pad))
                {
                    toMpc = false;
                    toS9 = true;
                    s9Note = Sector9Processor::firstNote + s9Pad;
                }
            }
            break;
        }
        default: toMpc = true; break;
    }

    noteRoute[(size_t) n] = (uint8_t) ((toS9 ? 1 : 0) | (toMpc ? 2 : 0));
    noteS9[(size_t) n] = (uint8_t) s9Note;
    if (toS9 && ! alreadyToS9)
        s9Midi.addEvent (juce::MidiMessage::noteOn (juce::jmax (1, msg.getChannel()), s9Note, msg.getVelocity()), offset);
    return toMpc;
}

void MPC3060AudioProcessor::addPadSourceSnapshot (juce::DynamicObject& root)
{
    root.setProperty ("padSource", getPadSource());
    if (lastPadSourceNote.isNotEmpty())
    {
        root.setProperty ("padSourceNote", lastPadSourceNote);
        lastPadSourceNote.clear();
    }
    if (s9 == nullptr)
        return;
    auto* names = new juce::Array<juce::var>();
    auto* loaded = new juce::Array<juce::var>();
    for (int p = 0; p < Sector9Processor::numPads; ++p)
    {
        names->add (onePad.load() ? juce::String() : s9->padSource (p).name);     // one pad: the MPC's names are the names
        loaded->add (s9->padLoaded (p));
    }
    root.setProperty ("s9PadNames", juce::var (*names));
    root.setProperty ("s9PadLoaded", juce::var (*loaded));
    root.setProperty ("s9Program", s9->programName());
    root.setProperty ("s9Keys", s9->params.getRawParameterValue ("mode")->load() > 0.5f);
}
