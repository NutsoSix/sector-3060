/* CLASSIC SEQ smoke test (v1.5.0): the real processor, a fake DAW transport.
   Checks that sequence notes sound where they should, that the own clock
   plays, that recording lands notes in the track, that mutes silence a track
   and that state survives a save / load. */

#include "PluginProcessor.h"
#include "S9/S9Processor.h"
#include "S9/Machines.h"
#include "LiveImage.h"

#include <cmath>
#include <iostream>
#include <memory>

#include <windows.h>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

// SECTOR-9's synthetic disk fixtures (made by tools/make_fixtures.py in the SECTOR-9 repo,
// https://github.com/NutsoSix/sector9). Set SECTOR9_FIXTURES to that out/fixtures folder;
// without it the fixture checks are skipped.
static juce::File s9FixtureDir()
{
    const auto env = juce::SystemStats::getEnvironmentVariable ("SECTOR9_FIXTURES", {});
    return env.isNotEmpty() ? juce::File (env) : juce::File();
}

namespace
{
int failures = 0, checks = 0;

void check (bool ok, const std::string& what)
{
    ++checks;
    if (! ok) { ++failures; std::cerr << "FAIL: " << what << '\n'; }
}

struct FakeHead : juce::AudioPlayHead
{
    double ppq = 0.0, bpm = 120.0;
    bool playing = true;

    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p;
        p.setBpm (bpm);
        p.setPpqPosition (ppq);
        p.setIsPlaying (playing);
        p.setTimeSignature (TimeSignature { 4, 4 });
        return p;
    }
};

constexpr double kRate = 48000.0;
constexpr int kBlock = 256;

/* Renders `seconds`, returns the mono signal. */
std::vector<float> render (juce::AudioProcessor& p, FakeHead& head, double seconds,
                           juce::MidiBuffer* firstMidi = nullptr)
{
    std::vector<float> out;
    juce::AudioBuffer<float> buf (p.getTotalNumOutputChannels(), kBlock);
    const int blocks = (int) std::ceil (seconds * kRate / kBlock);

    for (int b = 0; b < blocks; ++b)
    {
        juce::MidiBuffer midi;
        if (b == 0 && firstMidi != nullptr)
            midi = *firstMidi;

        buf.clear();
        p.processBlock (buf, midi);

        for (int i = 0; i < kBlock; ++i)
            out.push_back (buf.getSample (0, i));

        if (head.playing)
            head.ppq += kBlock / (kRate * 60.0 / head.bpm);
    }
    return out;
}

double energy (const std::vector<float>& s, double from, double to)
{
    double e = 0.0;
    for (int i = (int) (from * kRate); i < (int) (to * kRate) && i < (int) s.size(); ++i)
        e += (double) s[(size_t) i] * s[(size_t) i];
    return e;
}

juce::var obj (std::initializer_list<std::pair<const char*, juce::var>> props)
{
    auto* o = new juce::DynamicObject();
    for (const auto& p : props)
        o->setProperty (p.first, p.second);
    return juce::var (o);
}

/* Let the processor's 30 Hz timer run (it drains recorded notes). */
void pump (int ms)
{
    const auto end = GetTickCount64() + (ULONGLONG) ms;
    MSG msg;
    while (GetTickCount64() < end)
    {
        while (PeekMessageW (&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage (&msg);
            DispatchMessageW (&msg);
        }
        Sleep (5);
    }
}
} // namespace

#include "AnvilSmoke.h"

#include "OnePadSmoke.h"

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;

    if (juce::SystemStats::getEnvironmentVariable ("ONEPAD_ONLY", {}).isNotEmpty())      // that part alone, with its values
    {
        onePadSmoke();
        std::cout << checks - failures << "/" << checks << " one pad checks\n";
        return failures == 0 ? 0 : 1;
    }

    std::unique_ptr<juce::AudioProcessor> base (createPluginFilter());
    auto* p = dynamic_cast<MPC3060AudioProcessor*> (base.get());
    check (p != nullptr, "processor type");
    if (p == nullptr)
        return 1;

    FakeHead head;
    p->setPlayHead (&head);
    p->setPlayConfigDetails (0, 2, kRate, kBlock);
    p->prepareToPlay (kRate, kBlock);
    const double latency = p->getLatencySamples() / kRate;

    // SEQ 01, track 1: kick on beat 1, snare on beat 3 (tick 192).
    p->seqCommand ("seqProps", obj ({ { "seq", 0 }, { "bars", 1 } }));
    p->seqCommand ("toggleStep", obj ({ { "seq", 0 }, { "track", 0 }, { "tick", 0 }, { "pad", 0 }, { "vel", 127 } }));
    p->seqCommand ("toggleStep", obj ({ { "seq", 0 }, { "track", 0 }, { "tick", 192 }, { "pad", 4 }, { "vel", 127 } }));
    auto st = p->seqCommand ("state", obj ({ { "full", true } }));
    check ((int) st["current"]["tracks"][0]["count"] == 2, "two notes entered");

    // ---- follows the DAW: hits at 0 s and 1 s (120 BPM), quiet at 0.5 s.
    head.ppq = 0.0;
    head.playing = true;
    auto a = render (*p, head, 1.6);
    const double hit0 = energy (a, latency, latency + 0.05);
    const double gap = energy (a, latency + 0.55, latency + 0.6);
    const double hit2 = energy (a, latency + 1.0, latency + 1.05);
    check (hit0 > 1.0e-3, "kick plays on beat 1 (" + std::to_string (hit0) + ")");
    check (hit2 > 1.0e-3, "snare plays on beat 3 (" + std::to_string (hit2) + ")");
    check (gap < hit0 * 0.25, "nothing new on beat 2");
    double pre = energy (a, latency + 0.9, latency + 0.99);
    check (pre < hit2 * 0.25, "snare does not come early");

    // ---- mute track 1: silence after the tails die.
    p->seqCommand ("mute", obj ({ { "track", 0 }, { "on", true } }));
    pump (20);
    head.ppq = 0.0;
    p->releaseResources();
    p->prepareToPlay (kRate, kBlock);
    head.playing = false;
    render (*p, head, 0.5);
    head.playing = true;
    auto m = render (*p, head, 1.2);
    check (energy (m, latency + 0.9, latency + 1.1) < 1.0e-6, "muted track is silent");
    p->seqCommand ("mute", obj ({ { "track", 0 }, { "on", false } }));
    pump (20);

    // ---- own clock (DAW stopped, PLAY in the window) at the sequence tempo.
    p->seqCommand ("seqProps", obj ({ { "seq", 0 }, { "tempo", 120.0 } }));
    head.playing = false;
    render (*p, head, 1.0);                    // let the stop settle, tails die
    p->seqCommand ("transport", obj ({ { "action", "play" } }));
    auto f = render (*p, head, 1.3);
    check (energy (f, latency, latency + 0.05) > 1.0e-3, "own clock plays beat 1");
    check (energy (f, latency + 1.0, latency + 1.05) > 1.0e-3, "own clock plays beat 3");
    p->seqCommand ("transport", obj ({ { "action", "stop" } }));
    render (*p, head, 0.3);

    // ---- record: OVERDUB, hit pad 9 (closed hat) while the DAW plays.
    p->seqCommand ("transport", obj ({ { "action", "overdub" } }));
    head.ppq = 1.0;                             // beat 2
    head.playing = true;
    render (*p, head, 0.02);
    p->seqCommand ("padHit", obj ({ { "pad", 8 }, { "vel", 0.9 } }));
    render (*p, head, 0.1);
    pump (150);                                 // timer drains the recorded notes
    st = p->seqCommand ("state", obj ({ { "full", true } }));
    const auto* ev = st["current"]["tracks"][0]["events"].getArray();
    bool recorded = false;
    if (ev != nullptr)
        for (const auto& e : *ev)
            if ((int) e[1] == 8 && std::abs ((int) e[0] - 98) < 8)
                recorded = true;
    check (recorded, "OVERDUB recorded the hat near beat 2 (tick ~98)");
    check ((bool) st["transport"]["canUndo"], "recording is undoable");
    p->seqCommand ("transport", obj ({ { "action", "stop" } }));
    head.playing = false;
    render (*p, head, 0.05);

    p->seqCommand ("undo", {});
    st = p->seqCommand ("state", obj ({ { "full", true } }));
    check ((int) st["current"]["tracks"][0]["count"] == 2, "undo removes the recorded note");

    // ---- NEXT SEQ via the automatable parameter.
    p->seqCommand ("toggleStep", obj ({ { "seq", 1 }, { "track", 0 }, { "tick", 96 }, { "pad", 2 }, { "vel", 127 } }));
    p->seqCommand ("seqProps", obj ({ { "seq", 1 }, { "bars", 1 } }));
    head.ppq = 0.0;
    head.playing = true;
    render (*p, head, 0.2);
    p->seqCommand ("selectSeq", obj ({ { "seq", 1 } }));
    pump (20);
    render (*p, head, 1.0);
    st = p->seqCommand ("state", {});
    check ((int) st["transport"]["requested"] == 1 && (int) st["transport"]["seq"] == 0,
           "SEQ 02 waits for the end of the bar");
    render (*p, head, 1.0);
    st = p->seqCommand ("state", {});
    check ((int) st["transport"]["seq"] == 1, "SEQ 02 plays after the bar line");

    // ---- programs: copy P1 to P2, rename, state round trip.
    p->seqCommand ("copyProgram", obj ({ { "from", 0 }, { "to", 1 } }));
    p->seqCommand ("programName", obj ({ { "program", 1 }, { "name", "DUSTY" } }));
    p->seqCommand ("trackProps", obj ({ { "seq", 0 }, { "track", 3 }, { "program", 1 }, { "name", "PERC" } }));
    p->seqCommand ("song", obj ({ { "steps", juce::Array<juce::var> { juce::Array<juce::var> { 0, 2 }, juce::Array<juce::var> { 1, 1 } } } }));

    juce::MemoryBlock saved;
    p->getStateInformation (saved);

    std::unique_ptr<juce::AudioProcessor> base2 (createPluginFilter());
    auto* q = dynamic_cast<MPC3060AudioProcessor*> (base2.get());
    q->setStateInformation (saved.getData(), (int) saved.getSize());
    auto s2 = q->seqCommand ("state", obj ({ { "full", true }, { "seq", 0 } }));
    check (s2["programNames"][1].toString() == "DUSTY", "program name restored");
    check ((int) s2["current"]["tracks"][3]["program"] == 1 && s2["current"]["tracks"][3]["name"].toString() == "PERC",
           "track program restored");
    check ((int) s2["current"]["tracks"][0]["count"] == 2, "notes restored");
    check (s2["songSteps"].size() == 2, "song restored");
    check ((int) s2["transport"]["requested"] == 1, "sequence parameter restored");

    // ---- MIDI export (grid) lands in Documents/MPC3060/Export/MIDI.
    const auto mid = p->exportSequenceMidi (0, -1, false);
    check (mid.existsAsFile() && mid.getSize() > 30, "sequence exports a .mid");
    if (mid.existsAsFile())
        mid.deleteFile();

    // ---- v1.6.0 LIBRARY: SECTOR-9 disk + Ableton kit into one program, joined name, undo.
    {
        const juce::File fixture = s9FixtureDir().getChildFile ("akai_hd.iso");
        const juce::File kit808 ("C:/ProgramData/Ableton/Live 12 Suite/Resources/Core Library/Racks/Drum Racks/Drum Machines/808 Core Kit.adg");
        if (! fixture.existsAsFile() || ! kit808.existsAsFile())
            std::cout << "  (library smoke skipped: fixture or Live library missing)\n";
        else
        {
            auto added = p->seqCommand ("libAddDisk", obj ({ { "path", fixture.getFullPathName() } }));
            const auto src = added["id"].toString();
            check ((bool) added["ok"] && src.isNotEmpty(), "libAddDisk adds the image");

            juce::var listed;
            for (int i = 0; i < 100; ++i)
            {
                listed = p->seqCommand ("libList", obj ({ { "source", src } }));
                if (listed["programs"].isArray()) break;
                pump (50);
            }
            check (listed["programs"].size() > 0 && listed["samples"].size() > 0, "mounted disk lists programs and samples");

            // A disk sample onto P3 pad 64, then the 808 kit, then a disk program.
            const auto sampleId = listed["samples"][0]["id"].toString();
            auto r1 = p->seqCommand ("libLoad", obj ({ { "source", src }, { "sample", sampleId }, { "program", 2 }, { "pad", 63 } }));
            check ((bool) r1["ok"], "disk sample loads to a pad");
            pump (800);

            juce::MemoryBlock data;
            kit808.loadFileAsData (data);
            auto r2 = p->seqCommand ("importLive", obj ({ { "name", kit808.getFileName() }, { "base64", juce::Base64::toBase64 (data.getData(), data.getSize()) },
                                                         { "target", "kit" }, { "program", 2 }, { "pad", 0 },
                                                         { "docPath", kit808.getFullPathName() } }));
            check ((bool) r2["ok"] && (int) r2["loaded"] == 16, "808 Core Kit loads 16 pads into P3");
            if (! (bool) r2["ok"] || (int) r2["loaded"] != 16)
                std::cout << "    importLive: " << juce::JSON::toString (r2, true) << "\n";
            pump (1500);
            auto st = p->seqCommand ("state", {});
            const auto name1 = st["programNames"][2].toString();
            check (name1 == "808 CORE KIT", "default program name becomes the kit name (" + name1.toStdString() + ")");

            const auto progId = listed["programs"][0]["id"].toString();
            const auto progName = listed["programs"][0]["name"].toString().toUpperCase();
            auto r3 = p->seqCommand ("libLoad", obj ({ { "source", src }, { "diskProgram", progId }, { "program", 2 }, { "pad", 32 }, { "as", "kit" } }));
            check ((bool) r3["ok"], "disk program loads as a kit");
            pump (1500);
            st = p->seqCommand ("state", {});
            const auto name2 = st["programNames"][2].toString();
            check (name2.startsWith ("808 CORE KIT + ") && name2.contains (progName.substring (0, 8)),
                   "program name joins each import (" + name2.toStdString() + ")");

            auto hist = p->seqCommand ("libHistory", {});
            check (hist["items"].size() >= 3, "import history records the three imports");
            const auto lastId = hist["items"][0]["id"];
            auto u = p->seqCommand ("libUndo", obj ({ { "id", lastId } }));
            check ((bool) u["ok"] && (int) u["pads"] > 0, "undo the disk program restores its pads");

            auto search = p->seqCommand ("libSearch", obj ({ { "q", progName.substring (0, 4) } }));
            check (search["items"].size() > 0, "search finds the mounted disk's program");

            p->seqCommand ("libRemoveSource", obj ({ { "id", src } }));
        }
    }

    onePadSmoke();

    // ---- SECTOR 3060: the S-9 engine beside the pads, as an older project keeps it ----
    {
        p->setOnePad (false);
        // Its parameters reach the host as s9_<id>.
        int forwarded = 0;
        juce::AudioProcessorParameter* s9Machine = nullptr;
        for (auto* prm : p->getParameters())
            if (auto* wid = dynamic_cast<juce::AudioProcessorParameterWithID*> (prm); wid != nullptr && wid->paramID.startsWith ("s9_"))
            {
                ++forwarded;
                if (wid->paramID == "s9_machine") s9Machine = prm;
            }
        check (forwarded > 200 && s9Machine != nullptr, "S-9 engine parameters forwarded to the host (" + std::to_string (forwarded) + ")");

        // A host change reaches the engine.
        if (s9Machine != nullptr)
        {
            s9Machine->setValueNotifyingHost (0.0f);
            const float engineValue = p->s9Engine().params.getParameter ("machine")->getValue();
            check (engineValue < 1.0e-4f, "host automation moves the engine's own parameter");
        }

        // A test sample: a 0.3 s decaying noise burst.
        const auto wav = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sector3060-smoke.wav");
        {
            juce::AudioBuffer<float> b (1, 14400);
            juce::Random rnd (7);
            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (0, i, (rnd.nextFloat() * 2.0f - 1.0f) * 0.5f * std::exp (-i / 4000.0f));
            wav.deleteFile();
            juce::WavAudioFormat fmt;
            std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream> (wav);
            auto w = fmt.createWriterFor (os, juce::AudioFormatWriterOptions{}.withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (16));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }
        auto r = p->seqCommand ("s9Load", obj ({ { "path", wav.getFullPathName() }, { "pad", 0 } }));
        check ((bool) r["ok"] && ! p->s9Engine().padSource (0).empty(), "LIBRARY loads a file onto S-9 pad 1");

        // MIDI channel 2 (the default route) plays the engine, not the pads.
        head.playing = false;
        p->seqCommand ("transport", obj ({ { "action", "stop" } }));
        render (*p, head, 1.0);
        auto playCh2 = [&]
        {
            juce::MidiBuffer m2;
            m2.addEvent (juce::MidiMessage::noteOn (2, 36, (juce::uint8) 120), 0);
            auto out = render (*p, head, 0.5, &m2);
            juce::MidiBuffer off;
            off.addEvent (juce::MidiMessage::noteOff (2, 36), 0);
            render (*p, head, 0.5, &off);
            return energy (out, 0.0, 0.5);
        };
        p->s9GainDb.store (0.0f);
        const double loud = playCh2();
        p->s9GainDb.store (-60.0f);
        const double quiet = playCh2();
        check (loud > 1.0e-2, "MIDI channel 2 plays the S-9 engine (" + std::to_string (loud) + ")");
        check (quiet < loud * 1.0e-3, "channel 2 reaches only the S-9 engine (S-9 LEVEL -60 dB: " + std::to_string (quiet) + ")");
        p->s9GainDb.store (0.0f);

        // PAD SOURCE: the main pads and the pads' MIDI switch and merge between the engines.
        {
            using P = MPC3060AudioProcessor;
            auto& eng = p->s9Engine();
            auto engineKeys = [&] { return eng.params.getRawParameterValue ("mode")->load() > 0.5f; };
            // Channel 1 (the pads' MIDI under ROUTE 2): S-9 note-ons counted, and the output with S-9 at -60 dB.
            auto hitCh1 = [&] (int note, double& mpcOnly)
            {
                const int before = eng.midiActivity.load();
                p->s9GainDb.store (-60.0f);
                juce::MidiBuffer on1, off1;
                on1.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 120), 0);
                off1.addEvent (juce::MidiMessage::noteOff (1, note), 0);
                auto out = render (*p, head, 0.4, &on1);
                render (*p, head, 0.4, &off1);
                p->s9GainDb.store (0.0f);
                mpcOnly = energy (out, 0.0, 0.4);
                return eng.midiActivity.load() - before;
            };
            double mpcE = 0.0, e = 0.0;
            p->setPadSource (P::kSrcMpc);
            check (hitCh1 (36, mpcE) == 0, "PAD SOURCE MPC: channel 1 stays on the 3060 pads");

            p->setPadSource (P::kSrcS9Pads);
            check (! engineKeys(), "PAD SOURCE S-9 PADS sets the engine to PADS");
            check (hitCh1 (52, e) == 1, "S-9 PADS: a pad note (bank B too) plays an S-9 pad");
            check (mpcE < 1.0e-6 || e < mpcE * 1.0e-3, "S-9 PADS: the 3060 pad stays silent");
            {
                const int before = eng.midiActivity.load();
                p->triggerPad (0, 0.9f);
                render (*p, head, 0.5);
                check (eng.midiActivity.load() - before == 1, "S-9 PADS: a click on pad 1 plays S-9 pad 1");
            }

            p->setPadSource (P::kSrcS9Keys);
            check (engineKeys() && ! eng.splitKeys.load(), "PAD SOURCE S-9 KEYS sets the engine to KEYS");
            check (hitCh1 (20, e) == 1, "S-9 KEYS: any note plays the keys");

            p->setPadSource (P::kSrcS9Split);
            check (engineKeys() && eng.splitKeys.load(), "PAD SOURCE S-9 PADS+KEYS: KEYS with the pad split");

            p->setPadSource (P::kSrcLayer);
            check (! engineKeys() && ! eng.splitKeys.load(), "PAD SOURCE MPC + S-9 sets PADS, no split");
            check (hitCh1 (36, e) == 1, "MPC + S-9: S-9 hears the pad note");
            check (mpcE < 1.0e-6 || e > mpcE * 0.5, "MPC + S-9: the 3060 pad plays as well");

            p->setPadSource (P::kSrcMpcKeys);
            check (hitCh1 (36, e) == 0 && hitCh1 (100, e) == 1, "MPC + KEYS: 36-99 on the pads, other notes to S-9 keys");

            p->setPadSource (P::kSrcSmart);
            const bool mpcPad1 = (bool) p->getSnapshot()["padLoaded"][0];
            check (hitCh1 (36, e) == (mpcPad1 ? 0 : 1), std::string ("SMART: pad 1 plays ") + (mpcPad1 ? "the loaded MPC pad" : "S-9 (MPC pad empty)"));
            check ((int) p->getSnapshot()["padSource"] == P::kSrcSmart && p->getSnapshot()["s9PadLoaded"][0], "snapshot carries PAD SOURCE and the S-9 pads");

            // The S-9 window's PADS / KEYS switch moves the source with it.
            p->setPadSource (P::kSrcS9Pads);
            if (auto* mode = eng.params.getParameter ("mode")) mode->setValueNotifyingHost (1.0f);
            p->syncPadSourceFromEngine();
            check (p->getPadSource() == P::kSrcS9Keys, "engine set to KEYS: PAD SOURCE follows to S-9 KEYS");
            if (auto* mode = eng.params.getParameter ("mode")) mode->setValueNotifyingHost (0.0f);
            p->syncPadSourceFromEngine();
            check (p->getPadSource() == P::kSrcS9Pads, "engine back to PADS: PAD SOURCE follows to S-9 PADS");

            // Smart merge: a sample loaded onto an S-9 pad from MPC makes SMART (nothing of the 3060 lost).
            p->setPadSource (P::kSrcMpc);
            auto rs = p->seqCommand ("s9Load", obj ({ { "path", wav.getFullPathName() }, { "pad", 1 } }));
            check ((bool) rs["ok"] && p->getPadSource() == P::kSrcSmart, "S-9 pad load from MPC switches to SMART");
            p->setPadSource (P::kSrcMpc);
        }

        // A CLASSIC SEQ track set to S-9 plays the engine.
        p->seqCommand ("seqProps", obj ({ { "seq", 3 }, { "bars", 1 }, { "tempo", 120.0 } }));
        p->seqCommand ("toggleStep", obj ({ { "seq", 3 }, { "track", 0 }, { "tick", 0 }, { "pad", 0 }, { "vel", 127 } }));
        p->seqCommand ("trackProps", obj ({ { "seq", 3 }, { "track", 0 }, { "program", 4 } }));
        p->seqCommand ("selectSeq", obj ({ { "seq", 3 } }));
        auto stS = p->seqCommand ("state", obj ({ { "full", true }, { "seq", 3 } }));
        check ((int) stS["current"]["tracks"][0]["program"] == 4, "a track can be set to the S-9 engine");
        pump (20);
        auto runSeq = [&]
        {
            p->seqCommand ("transport", obj ({ { "action", "play" } }));
            auto out = render (*p, head, 0.4);
            p->seqCommand ("transport", obj ({ { "action", "stop" } }));
            render (*p, head, 0.6);
            return energy (out, 0.0, 0.4);
        };
        const double seqLoud = runSeq();
        p->s9GainDb.store (-60.0f);
        const double seqQuiet = runSeq();
        p->s9GainDb.store (0.0f);
        check (seqLoud > 1.0e-2 && seqQuiet < seqLoud * 1.0e-3,
               "the S-9 track plays the engine (" + std::to_string (seqLoud) + " vs " + std::to_string (seqQuiet) + ")");

        // A keymapped disk program, whole, into the engine.
        const juce::File akai = s9FixtureDir().getChildFile ("akai_hd.iso");
        if (akai.existsAsFile())
        {
            juce::String err;
            disk::Image* img = p->s9Engine().mount (akai, err);
            if (img != nullptr && ! img->programs.empty())
            {
                p->setPadSource (MPC3060AudioProcessor::kSrcMpc);
                auto rp = p->seqCommand ("s9Load", obj ({ { "disk", akai.getFullPathName() }, { "program", img->programs[0].id } }));
                check (p->getPadSource() == MPC3060AudioProcessor::kSrcMpcKeys, "S-9 program load from MPC: smart switch to MPC + KEYS");
                check ((bool) rp["ok"] && (int) rp["zones"] > 0, "a disk program loads keymapped into S-9 (" + juce::JSON::toString (rp, true).toStdString() + ")");
            }
            else
                check (false, "S-9 mounts the Akai fixture: " + err.toStdString());
        }

        // Ableton: a Drum Rack pad holding a Sampler with two velocity layers.
        {
            const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory);
            auto writeNoise = [] (const juce::File& f, float amp)
            {
                juce::AudioBuffer<float> b (2, 24000);
                juce::Random rnd (3);
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < b.getNumSamples(); ++i)
                        b.setSample (c, i, (rnd.nextFloat() * 2.0f - 1.0f) * amp);
                f.deleteFile();
                juce::WavAudioFormat fmt;
                std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream> (f);
                auto w = fmt.createWriterFor (os, juce::AudioFormatWriterOptions{}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (24));
                if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            };
            const auto soft = tmp.getChildFile ("sector3060-soft.wav"), hard = tmp.getChildFile ("sector3060-hard.wav");
            writeNoise (soft, 0.0005f);
            writeNoise (hard, 0.5f);
            auto part = [] (const juce::File& f, int vLo, int vHi, int id)
            {
                return juce::String ("<MultiSamplePart Id=\"") + juce::String (id) + "\"><Name Value=\"" + f.getFileNameWithoutExtension() + "\"/>"
                     "<KeyRange><Min Value=\"0\"/><Max Value=\"127\"/></KeyRange>"
                     "<VelocityRange><Min Value=\"" + juce::String (vLo) + "\"/><Max Value=\"" + juce::String (vHi) + "\"/></VelocityRange>"
                     "<SelectorRange><Min Value=\"0\"/><Max Value=\"127\"/></SelectorRange>"
                     "<RootKey Value=\"60\"/><Detune Value=\"0\"/><Panorama Value=\"0\"/><Volume Value=\"1\"/>"
                     "<SampleStart Value=\"0\"/><SampleEnd Value=\"23999\"/>"
                     "<SustainLoop><Start Value=\"0\"/><End Value=\"23999\"/><Mode Value=\"0\"/></SustainLoop>"
                     "<SampleRef><FileRef><RelativePath Value=\"\"/><Path Value=\"" + f.getFullPathName().replaceCharacter ('\\', '/') + "\"/></FileRef>"
                     "<DefaultDuration Value=\"24000\"/><DefaultSampleRate Value=\"48000\"/></SampleRef></MultiSamplePart>";
            };
            const auto xml = juce::String ("<?xml version=\"1.0\" encoding=\"UTF-8\"?><Ableton MajorVersion=\"5\"><GroupDevicePreset>"
                "<Device><DrumGroupDevice Id=\"0\"/></Device><BranchPresets>"
                "<DrumBranchPreset Id=\"0\"><Name Value=\"LAYERED KICK\"/>"
                "<DevicePresets><AbletonDevicePreset><Device><MultiSampler Id=\"0\">"
                "<Player><MultiSampleMap><SampleParts>") + part (soft, 1, 64, 0) + part (hard, 65, 127, 1) +
                "</SampleParts></MultiSampleMap><SampleSelector><Manual Value=\"0\"/></SampleSelector></Player>"
                "<VolumeAndPan><Volume><Manual Value=\"0\"/></Volume></VolumeAndPan>"
                "</MultiSampler></Device></AbletonDevicePreset></DevicePresets>"
                "<ZoneSettings><ReceivingNote Value=\"92\"/><SendingNote Value=\"60\"/><ChokeGroup Value=\"0\"/></ZoneSettings>"
                "</DrumBranchPreset></BranchPresets></GroupDevicePreset></Ableton>";
            const auto adg = tmp.getChildFile ("sector3060-layers.adg");
            adg.replaceWithText (xml);

            juce::String err;
            auto img = mpc::openAbletonAsDisk (adg, err);
            check (img != nullptr && img->programs.size() == 2, "Ableton Drum Rack opens as an S-9 disk: a KIT and the multi-sample pad (" + err.toStdString() + ")");
            if (img != nullptr && ! img->programs.empty())
            {
                const auto& kit = img->programs[0];
                check (kit.name.startsWith ("KIT") && kit.zones.size() == 2 && kit.zones[0].loKey == 36 && kit.zones[0].hiKey == 36,
                       "the KIT keeps both velocity layers on the pad's note 36");
                check (kit.zones[0].hiVel == 64 && kit.zones[1].loVel == 65, "velocity split 1-64 / 65-127 kept");
            }

            auto rl = p->seqCommand ("s9Load", obj ({ { "disk", adg.getFullPathName() }, { "first", true } }));
            check ((bool) rl["ok"] && (int) rl["zones"] == 2, "LIBRARY TO S-9 (MULTISAMPLE) loads the kit (" + juce::JSON::toString (rl, true).toStdString() + ")");
            auto hitCh2 = [&] (int vel)
            {
                juce::MidiBuffer m2;
                m2.addEvent (juce::MidiMessage::noteOn (2, 36, (juce::uint8) vel), 0);
                auto out = render (*p, head, 0.3, &m2);
                juce::MidiBuffer off;
                off.addEvent (juce::MidiMessage::noteOff (2, 36), 0);
                render (*p, head, 0.7, &off);
                return energy (out, 0.0, 0.3);
            };
            const double hardHit = hitCh2 (120), softHit = hitCh2 (30);
            check (hardHit > 1.0e-2 && softHit < hardHit * 1.0e-3,
                   "S-9 plays the hard layer at velocity 120 and the soft one at 30 (" + std::to_string (hardHit) + " / " + std::to_string (softHit) + ")");

            // On the pads: the zone the pad's note plays at full velocity, and the toast's count.
            juce::MemoryBlock bytes;
            adg.loadFileAsData (bytes);
            auto info = p->importAbletonPreset (0, "layers.adg", juce::Base64::toBase64 (bytes.getData(), bytes.getSize()));
            check ((bool) info["ok"] && (int) info["multi"] == 1, "pad import counts the multi-sample pad (" + juce::JSON::toString (info, true).toStdString() + ")");

            // Live's own library, when it is installed here.
            const juce::File core ("C:/ProgramData/Ableton/Live 12 Suite/Resources/Core Library");
            if (core.isDirectory())
            {
                struct { const char* path; int minZones, maxZones; } cases[] = {
                    { "Devices/Instruments/Sampler/Synth Pad/Galactica Pad.adv", 10, 40 },
                    { "Racks/Instrument Racks/Piano & Keys/Childhood Home Piano.adg", 20, 400 },
                    { "Racks/Drum Racks/Selector Kits/Selector Kit Clean.adg", 8, 200 },   // 1067 parts, one selector position
                };
                for (auto& c : cases)
                {
                    juce::String e;
                    auto li = mpc::openAbletonAsDisk (core.getChildFile (c.path), e);
                    const int z = li != nullptr && ! li->programs.empty() ? (int) li->programs[0].zones.size() : 0;
                    check (z >= c.minZones && z <= c.maxZones, std::string ("Live library: ") + c.path + " -> " + std::to_string (z) + " zones " + e.toStdString());
                }
            }
        }

        // Saved with the project, restored in a new instance.
        p->s9Route.store (5);
        p->setPadSource (MPC3060AudioProcessor::kSrcS9Split);
        juce::MemoryBlock blob;
        p->getStateInformation (blob);
        std::unique_ptr<juce::AudioProcessor> base3 (createPluginFilter());
        auto* q3 = dynamic_cast<MPC3060AudioProcessor*> (base3.get());
        q3->setStateInformation (blob.getData(), (int) blob.getSize());
        check (q3->s9Route.load() == 5, "S-9 ROUTE restored");
        check (q3->getPadSource() == MPC3060AudioProcessor::kSrcS9Split && q3->s9Engine().splitKeys.load(), "PAD SOURCE restored with its split");
        p->setPadSource (MPC3060AudioProcessor::kSrcMpc);
        check (! q3->s9Engine().padSource (0).empty(), "S-9 pad 1 restored from the project");
        check (q3->s9Engine().programZones() > 0, "S-9 disk program restored from the project");
        p->s9Route.store (2);
        wav.deleteFile();
        for (auto* name : { "sector3060-soft.wav", "sector3060-hard.wav", "sector3060-layers.adg" })
            juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (name).deleteFile();
    }

    // ---- the main page's S-9 side (MPC / S-9 switch) ------------------------------
    {
        std::unique_ptr<juce::AudioProcessor> baseF (createPluginFilter());
        auto* f = dynamic_cast<MPC3060AudioProcessor*> (baseF.get());
        f->setOnePad (false);
        f->setRateAndBufferSizeDetails (48000.0, 512);
        f->prepareToPlay (48000.0, 512);
        FakeHead headF;
        headF.playing = false;
        auto& eng = f->s9Engine();
        auto cmd = [&] (const char* c, std::initializer_list<std::pair<const char*, juce::var>> a) { return f->seqCommand (c, obj (a)); };
        auto about = [] (double a, double b, double by) { return std::abs (a - b) <= by; };

        const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sector3060-face-test");
        tmp.deleteRecursively();
        tmp.createDirectory();
        const auto wav = tmp.getChildFile ("tone.wav");
        {
            juce::AudioBuffer<float> b (1, 24000);
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (0, i, i < 12000 ? 0.5f * (float) std::sin (i * 0.06) : 0.0f);
            juce::WavAudioFormat fmt;
            std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream> (wav);
            auto w = fmt.createWriterFor (os, juce::AudioFormatWriterOptions{}.withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (16));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }

        // S-9 -> NAM: on in a new instance, a project keeps its own setting (off in every older one).
        check ((bool) f->getSnapshot()["s9Nam"] && f->s9ThroughBus.load(), "a new instance plays the S-9 through the NAM");
        cmd ("s9Nam", { { "on", false } });
        check (! (bool) f->getSnapshot()["s9Nam"] && ! f->s9ThroughBus.load(), "S-9 -> NAM switches off");
        {
            juce::MemoryBlock saved;
            f->getStateInformation (saved);
            std::unique_ptr<juce::AudioProcessor> again (createPluginFilter());
            again->setStateInformation (saved.getData(), (int) saved.getSize());
            check (! dynamic_cast<MPC3060AudioProcessor*> (again.get())->s9ThroughBus.load(), "  and a project remembers it");
        }

        auto s = cmd ("s9State", { { "pad", 2 } });
        check ((bool) s["ok"] && (bool) s["empty"] && (int) s["loopStart"] == -1, "an empty S-9 pad says so");
        check (! (bool) cmd ("s9Loop", { { "pad", 2 }, { "type", 0 } })["ok"] && ! (bool) cmd ("s9Clear", { { "pad", 2 } })["ok"], "no loop or clear on an empty pad");

        cmd ("s9Load", { { "path", wav.getFullPathName() }, { "pad", 2 } });
        s = cmd ("s9State", { { "pad", 2 } });
        check (! (bool) s["empty"] && (int) s["frames"] == 24000 && about (s["rate"], 48000.0, 0.1), "a loaded pad's sound");
        const auto rev = s["rev"].toString();
        const auto pk = cmd ("s9Peaks", { { "pad", 2 }, { "points", 100 } });
        check (pk["max"].size() == 100 && about (pk["max"][10], 0.5, 0.02) && about (pk["min"][10], -0.5, 0.02) && about (pk["max"][80], 0.0, 0.001), "its wave: a tone, then silence");

        // Loop: drawn, type, off, undo.
        cmd ("s9Loop", { { "pad", 2 }, { "from", 0.25 }, { "to", 0.5 } });
        s = cmd ("s9State", { { "pad", 2 } });
        check ((int) s["loopStart"] == 6000 && (int) s["loopEnd"] == 11999 && (int) s["loopType"] == 0 && s["rev"].toString() == rev, "a loop drawn on the wave");
        cmd ("s9Loop", { { "pad", 2 }, { "type", 1 } });
        s = cmd ("s9State", { { "pad", 2 } });
        check ((int) s["loopType"] == 1 && (int) s["loopStart"] == 6000, "ALTERNATE keeps the loop's place");
        cmd ("s9Loop", { { "pad", 2 }, { "from", 0.9 }, { "to", 0.1 } });
        s = cmd ("s9State", { { "pad", 2 } });
        check ((int) s["loopStart"] >= 0 && (int) s["loopStart"] < (int) s["loopEnd"] && (int) s["loopEnd"] < 24000, "a backwards loop stays inside the sound");
        cmd ("s9Undo", {});
        cmd ("s9Loop", { { "pad", 2 }, { "type", -1 } });
        check ((int) cmd ("s9State", { { "pad", 2 } })["loopStart"] == -1, "loop off");
        cmd ("s9Undo", {});
        check ((int) cmd ("s9State", { { "pad", 2 } })["loopStart"] == 6000, "UNDO brings the loop back");
        cmd ("s9Loop", { { "pad", 2 }, { "type", -1 } });

        // Knobs: the engine's own parameters, with the host told.
        auto value = [&] (const char* id) { return eng.params.getRawParameterValue (id)->load(); };
        const float neighbour = value ("pad2tune");
        auto r = cmd ("s9Param", { { "id", "pad:tune" }, { "pad", 2 }, { "v", 0.75 }, { "phase", "tap" } });
        check (about (value ("pad3tune"), 12.0, 0.01) && r["t"].toString() == "+12 st", "TUNE turns pad 3's tune");
        check (about (value ("pad2tune"), neighbour, 0.001), "and no other pad's");
        for (auto* prm : f->getParameters())
            if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*> (prm); withId != nullptr && withId->paramID == "s9_pad3tune")
                check (about (prm->getValue(), 0.75, 0.001), "the host's s9_pad3tune follows");
        cmd ("s9Param", { { "id", "pad:tune" }, { "pad", 2 }, { "v", 0.6 }, { "phase", "begin" } });
        cmd ("s9Param", { { "id", "pad:pan" }, { "pad", 2 }, { "v", 1.0 }, { "phase", "begin" } });      // a lost release: the first gesture is closed
        cmd ("s9Param", { { "id", "pad:pan" }, { "pad", 2 }, { "v", 1.0 }, { "phase", "end" } });
        check (about (value ("pad3pan"), 1.0, 0.001), "PAN");
        for (auto* id : { "pad:tune", "pad:pan" }) cmd ("s9Param", { { "id", id }, { "pad", 2 }, { "def", true } });
        check (about (value ("pad3tune"), 0.0, 0.001) && about (value ("pad3pan"), 0.0, 0.011), "double-click: the defaults");
        cmd ("s9Param", { { "id", "machine" }, { "index", 1 } });
        cmd ("s9Param", { { "id", "pad:out" }, { "pad", 2 }, { "index", 3 } });
        cmd ("s9Param", { { "id", "pad:choke" }, { "pad", 2 }, { "index", 8 } });
        cmd ("s9Param", { { "id", "keyspad" }, { "index", 5 } });
        s = cmd ("s9State", { { "pad", 2 } });
        check ((int) s["machine"] == 1 && (int) s["out"] == 3 && (int) s["choke"] == 8 && (int) s["keyspad"] == 5, "machine, output, choke and keys pad menus");
        check (cmd ("s9Machines", {}).size() == (int) machines().size(), "every machine is listed");
        cmd ("s9Param", { { "id", "machine" }, { "index", 0 } });
        cmd ("s9Param", { { "id", "pad:out" }, { "pad", 2 }, { "index", 0 } });
        cmd ("s9Param", { { "id", "pad:choke" }, { "pad", 2 }, { "index", 0 } });
        check (! (bool) cmd ("s9Param", { { "id", "pad:nothing" }, { "v", 1.0 } })["ok"], "an unknown control is refused");
        cmd ("s9Learn", { { "id", "pad:cutoff" }, { "pad", 2 } });
        check (eng.learning() == "pad3cutoff" && cmd ("s9State", { { "pad", 2 } })["knobs"]["pad:cutoff"]["cc"].toString() == "LEARN", "MIDI learn waits for a control");
        cmd ("s9Learn", { { "id", "pad:cutoff" }, { "pad", 2 }, { "cancel", true } });
        check (eng.learning().isEmpty(), "and can be cancelled");

        // The pads play the S-9 pad whatever PAD SOURCE says, and the note ends.
        f->setPadSource (MPC3060AudioProcessor::kSrcMpc);
        pump (50);
        const double quiet = energy (render (*f, headF, 0.3), 0.0, 0.3);
        cmd ("s9Hit", { { "note", 38 }, { "velocity", 0.9 } });
        const double loud = energy (render (*f, headF, 0.3), 0.0, 0.3);
        check (loud > 1.0e-2 && quiet < loud * 1.0e-3, "a click plays S-9 pad 3 (" + std::to_string (loud) + " vs " + std::to_string (quiet) + ")");
        check ((int) f->getSnapshot()["s9PadHits"][2] == 1, "and lights it");
        cmd ("s9Release", {});
        render (*f, headF, 0.1);
        check (! eng.keyboard.isNoteOnForChannels (0xffff, 38), "the note is let go");

        // Recorded on a track set to S-9, not on a 3060 track, and not without REC.
        auto recorded = [&] (int track, const char* action)
        {
            cmd ("selectTrack", { { "track", track } });
            cmd ("transport", { { "action", action } });
            render (*f, headF, 0.2);
            cmd ("s9Hit", { { "note", 38 }, { "velocity", 1.0 } });
            render (*f, headF, 0.1);
            cmd ("s9Release", {});
            pump (150);
            cmd ("transport", { { "action", "stop" } });
            render (*f, headF, 0.1);
            return (int) cmd ("state", { { "full", true } })["current"]["tracks"][track]["count"];
        };
        cmd ("settings", { { "countIn", false } });
        cmd ("trackProps", { { "track", 2 }, { "program", 4 } });
        pump (50);
        check (recorded (2, "play") == 0, "S-9 clicks are not recorded without REC");
        check (recorded (2, "playRec") == 1, "REC on an S-9 track takes a click on the S-9 side");
        check (recorded (1, "playRec") == 0, "  and a 3060 track does not");

        // Clear and undo. A dropped file is kept, once, and junk leaves nothing behind.
        cmd ("s9Clear", { { "pad", 2 } });
        check (eng.padSource (2).empty(), "CLEAR");
        cmd ("s9Undo", {});
        check (! eng.padSource (2).empty(), "UNDO brings the sound back");
        f->s9DropFolder = tmp.getChildFile ("dropped");
        juce::MemoryBlock bytes;
        wav.loadFileAsData (bytes);
        const auto text = juce::Base64::toBase64 (bytes.getData(), bytes.getSize());
        check ((bool) cmd ("s9Drop", { { "pad", 7 }, { "name", "..\\my tone.wav" }, { "base64", text } })["ok"] && ! eng.padSource (7).empty(), "a dropped file loads");
        cmd ("s9Drop", { { "pad", 8 }, { "name", "..\\my tone.wav" }, { "base64", text } });
        check (f->s9DropFolder.getNumberOfChildFiles (juce::File::findFiles) == 1 && tmp.getNumberOfChildFiles (juce::File::findFiles) == 1, "kept once, inside its folder");
        check (! (bool) cmd ("s9Drop", { { "pad", 9 }, { "name", "junk.wav" }, { "base64", juce::Base64::toBase64 ("not a sound", 11) } })["ok"]
                   && ! (bool) cmd ("s9Drop", { { "pad", 9 }, { "name", "run.exe" }, { "base64", text } })["ok"]
                   && f->s9DropFolder.getNumberOfChildFiles (juce::File::findFiles) == 1 && eng.padSource (9).empty(), "not a sound: refused, nothing left behind");

        // Disks.
        check (cmd ("s9Browse", {})["rows"].size() == 0, "no disks yet");
        const auto akai = s9FixtureDir().getChildFile ("akai_hd.iso");
        if (akai.existsAsFile())
        {
            cmd ("s9Load", { { "disk", akai.getFullPathName() } });
            auto b = cmd ("s9Browse", {});
            check (b["rows"].size() == 1 && b["rows"][0]["kind"].toString() == "disk", "a mounted disk is listed");
            const auto& image = *eng.mounted().front().image;
            const auto disk = b["rows"][0]["id"].toString();
            b = cmd ("s9Browse", { { "disk", disk } });
            check ((int) b["total"] == (int) (image.programs.size() + image.samples.size()) && b["rows"].size() == juce::jmin (500, (int) b["total"]), "its programs and samples");
            const auto& first = image.samples.front();
            b = cmd ("s9Browse", { { "disk", disk }, { "filter", first.name }, { "show", "samples" } });
            check (b["rows"].size() >= 1 && b["rows"][0]["name"].toString().containsIgnoreCase (first.name), "found by name");
            check (cmd ("s9Browse", { { "disk", disk }, { "filter", "zzz no such sound" } })["rows"].size() == 0, "nothing found");
            check ((bool) cmd ("s9Audition", { { "disk", disk }, { "sample", first.id } })["ok"], "a click listens to a sample");
            check (energy (render (*f, headF, 0.3), 0.0, 0.3) > 1.0e-4, "  and it sounds");
            check (! (bool) cmd ("s9Audition", { { "disk", disk }, { "sample", "nothing" } })["ok"], "  an unknown one is refused");
            check ((bool) cmd ("s9LoadFolder", { { "disk", disk }, { "sample", first.id } })["ok"] && ! eng.padSource (0).empty(), "LOAD FOLDER puts the sample's folder on the pads");
        }

        juce::MemoryBlock blobF;
        f->getStateInformation (blobF);
        std::unique_ptr<juce::AudioProcessor> baseG (createPluginFilter());
        auto* g = dynamic_cast<MPC3060AudioProcessor*> (baseG.get());
        g->setStateInformation (blobF.getData(), (int) blobF.getSize());
        check (! (bool) g->getSnapshot()["s9Nam"], "S-9 -> NAM is saved with the project");
        baseG.reset();
        baseF.reset();
        tmp.deleteRecursively();
    }

    // ---- v1.4.0: a disk program's zone envelopes on the 3060 pads ---------------
    {
        const juce::File emuIso = s9FixtureDir().getChildFile ("emu.iso");
        if (! emuIso.existsAsFile())
            std::cout << "  (disk envelope smoke skipped: SECTOR9_FIXTURES not set)\n";
        else
        {
            auto added = p->seqCommand ("libAddDisk", obj ({ { "path", emuIso.getFullPathName() } }));
            const auto src = added["id"].toString();
            juce::var listed;
            for (int i = 0; i < 100; ++i)
            {
                listed = p->seqCommand ("libList", obj ({ { "source", src } }));
                if (listed["programs"].isArray()) break;
                pump (50);
            }
            const int program = p->getActiveProgram();
            const int base = p->getBank() * mpc::kNumPads;   // pad 0 of the bank on screen

            // P:1/1/4: attack 0.65 s, hold 0.09 s, decay 3.62 s, sustain 64/127, release 163.69 s.
            auto r = p->seqCommand ("libLoad", obj ({ { "source", src }, { "diskProgram", "P:1/1/4" }, { "program", program }, { "pad", base }, { "as", "kit" } }));
            // P:1/1/0: every zone at full sustain with zero times.
            auto r0 = p->seqCommand ("libLoad", obj ({ { "source", src }, { "diskProgram", "P:1/1/0" }, { "program", program }, { "pad", base + 4 }, { "as", "kit" } }));
            check ((bool) r["ok"] && (bool) r0["ok"], "E-mu programs load onto the pads");
            pump (1500);

            const auto e = p->getPadState (0);
            check (std::abs ((float) e["envAttackMs"] - 650.0f) < 0.5f && std::abs ((float) e["envSustain"] - 64.0f / 127.0f) < 1.0e-3f
                       && std::abs ((float) e["envReleaseMs"] - 4000.0f) < 0.5f,
                   "E-mu pad takes the zone's attack, sustain and release (release clamped to 4 s): "
                       + juce::JSON::toString (juce::Array<juce::var> { e["envAttackMs"], e["envSustain"], e["envReleaseMs"] }, true).toStdString());
            check ((bool) e["ownDecay"] && std::abs ((float) e["padDecayMs"] - 3710.0f) < 0.5f,
                   "E-mu pad owns its decay, hold + decay = 3.71 s (" + e["padDecayMs"].toString().toStdString() + ")");
            check (! (bool) e["elasticMemory"], "the pad's rig is not captured");

            const auto f = p->getPadState (4);
            check (! (bool) f["ownDecay"] && std::abs ((float) f["envSustain"] - 1.0f) < 1.0e-4f
                       && std::abs ((float) f["envAttackMs"] - 0.8f) < 1.0e-3f && std::abs ((float) f["envReleaseMs"] - 5.0f) < 1.0e-3f,
                   "a full-sustain zone keeps the pad defaults and follows DECAY");

            // Saved with the project.
            juce::MemoryBlock blob;
            p->getStateInformation (blob);
            std::unique_ptr<juce::AudioProcessor> base4 (createPluginFilter());
            auto* q4 = dynamic_cast<MPC3060AudioProcessor*> (base4.get());
            q4->setStateInformation (blob.getData(), (int) blob.getSize());
            const auto g = q4->getPadState (0);
            check ((bool) g["ownDecay"] && std::abs ((float) g["padDecayMs"] - 3710.0f) < 0.5f
                       && std::abs ((float) g["envSustain"] - 64.0f / 127.0f) < 1.0e-3f,
                   "the pad's disk envelope is restored from the project");

            // Another sample on the pad drops the disk decay.
            const auto wav2 = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sector3060-env.wav");
            {
                juce::AudioBuffer<float> b (1, 4800);
                for (int i = 0; i < b.getNumSamples(); ++i)
                    b.setSample (0, i, 0.5f * std::sin ((float) i * 0.05f));
                wav2.deleteFile();
                juce::WavAudioFormat fmt;
                std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream> (wav2);
                auto w = fmt.createWriterFor (os, juce::AudioFormatWriterOptions{}.withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (16));
                if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            }
            auto r2 = p->seqCommand ("libLoad", obj ({ { "path", wav2.getFullPathName() }, { "program", program }, { "pad", base } }));
            pump (500);
            const auto h = p->getPadState (0);
            check ((bool) r2["ok"] && ! (bool) h["ownDecay"] && std::abs ((float) h["envSustain"] - 1.0f) < 1.0e-4f,
                   "a new sample on the pad drops the disk decay");
            wav2.deleteFile();
            p->seqCommand ("libRemoveSource", obj ({ { "id", src } }));
        }
    }

    // ---- v1.5.0: Ableton Simpler / Drum Sampler envelopes on the 3060 pads ----------
    {
        const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory);
        const auto snare = tmp.getChildFile ("sector3060-envsnare.wav");
        const auto hat = tmp.getChildFile ("sector3060-envhat.wav");
        for (const auto& f : { snare, hat })
        {
            juce::AudioBuffer<float> b (1, 24000);
            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (0, i, 0.4f * std::sin ((float) i * 0.07f));
            f.deleteFile();
            juce::WavAudioFormat fmt;
            std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream> (f);
            auto w = fmt.createWriterFor (os, juce::AudioFormatWriterOptions{}.withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (16));
            if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        }
        auto path = [] (const juce::File& f) { return f.getFullPathName().replaceCharacter ('\\', '/'); };
        const auto xml = juce::String ("<?xml version=\"1.0\" encoding=\"UTF-8\"?><Ableton MajorVersion=\"5\"><GroupDevicePreset>"
            "<Device><DrumGroupDevice Id=\"0\"/></Device><BranchPresets>"
            "<DrumBranchPreset Id=\"0\"><Name Value=\"ENV SNARE\"/><DevicePresets><AbletonDevicePreset><Device><OriginalSimpler Id=\"0\">"
            "<Globals><PlaybackMode Value=\"0\"/></Globals>"
            "<Player><MultiSampleMap><SampleParts><MultiSamplePart Id=\"0\"><Name Value=\"Snare\"/><RootKey Value=\"60\"/>"
            "<SampleRef><FileRef><RelativePath Value=\"\"/><Path Value=\"") + path (snare) + "\"/></FileRef>"
            "<DefaultDuration Value=\"24000\"/><DefaultSampleRate Value=\"48000\"/></SampleRef></MultiSamplePart></SampleParts></MultiSampleMap></Player>"
            "<VolumeAndPan><Envelope><AttackTime><Manual Value=\"12\"/></AttackTime><DecayTime><Manual Value=\"587\"/></DecayTime>"
            "<SustainLevel><Manual Value=\"0\"/></SustainLevel><ReleaseTime><Manual Value=\"173\"/></ReleaseTime></Envelope></VolumeAndPan>"
            "</OriginalSimpler></Device></AbletonDevicePreset></DevicePresets>"
            "<ZoneSettings><ReceivingNote Value=\"92\"/><SendingNote Value=\"60\"/><ChokeGroup Value=\"0\"/></ZoneSettings></DrumBranchPreset>"
            "<DrumBranchPreset Id=\"1\"><Name Value=\"ENV HAT\"/><DevicePresets><AbletonDevicePreset><Device><DrumCell Id=\"0\">"
            "<UserSample><Value><SampleRef><FileRef><RelativePath Value=\"\"/><Path Value=\"" + path (hat) + "\"/></FileRef></SampleRef></Value></UserSample>"
            "<Voice_Envelope_Attack><Manual Value=\"0.001\"/></Voice_Envelope_Attack><Voice_Envelope_Hold><Manual Value=\"0.6\"/></Voice_Envelope_Hold>"
            "<Voice_Envelope_Decay><Manual Value=\"0.05\"/></Voice_Envelope_Decay><Voice_Envelope_Mode><Manual Value=\"0\"/></Voice_Envelope_Mode>"
            "</DrumCell></Device></AbletonDevicePreset></DevicePresets>"
            "<ZoneSettings><ReceivingNote Value=\"91\"/><SendingNote Value=\"60\"/><ChokeGroup Value=\"0\"/></ZoneSettings></DrumBranchPreset>"
            "</BranchPresets></GroupDevicePreset></Ableton>";
        const auto adg = tmp.getChildFile ("sector3060-env.adg");
        adg.replaceWithText (xml);

        juce::MemoryBlock data;
        adg.loadFileAsData (data);
        const int program = p->getActiveProgram();
        const int base = p->getBank() * mpc::kNumPads;
        auto r = p->seqCommand ("importLive", obj ({ { "name", adg.getFileName() }, { "base64", juce::Base64::toBase64 (data.getData(), data.getSize()) },
                                                    { "target", "kit" }, { "program", program }, { "pad", base },
                                                    { "docPath", adg.getFullPathName() } }));
        check ((bool) r["ok"] && (int) r["loaded"] == 2, "synthetic Drum Rack with envelopes loads 2 pads (" + juce::JSON::toString (r, true).toStdString() + ")");
        pump (1500);

        const auto s = p->getPadState (0);     // note 36 = A01
        check (std::abs ((float) s["envAttackMs"] - 12.0f) < 0.01f && std::abs ((float) s["padDecayMs"] - 587.0f) < 0.5f
                   && (float) s["envSustain"] < 1.0e-4f && std::abs ((float) s["envReleaseMs"] - 173.0f) < 0.5f && (bool) s["ownDecay"],
               "Simpler pad: 12 / 587 / 0 / 173 ms, own decay (" + juce::JSON::toString (s["padDecayMs"]).toStdString() + ")");
        const auto h = p->getPadState (1);     // receiving note 91 = note 37 = A02
        check (std::abs ((float) h["padDecayMs"] - 650.0f) < 0.5f && (float) h["envSustain"] < 1.0e-4f && (bool) h["ownDecay"]
                   && ! (bool) h["elasticMemory"],
               "Drum Sampler pad: hold + decay = 650 ms, own decay, no capture");

        // The pad sounds shorter than its 0.5 s sample: almost silent by 0.45 s.
        juce::MidiBuffer m;
        m.addEvent (juce::MidiMessage::noteOn (1, 37, (juce::uint8) 120), 0);
        const auto out = render (*p, head, 0.6, &m);
        const double early = energy (out, 0.0, 0.1), late = energy (out, 0.45, 0.5);
        check (early > 0.0 && late < early * 0.01, "Drum Sampler pad fades by its envelope (" + std::to_string (early) + " -> " + std::to_string (late) + ")");

        for (const auto& f : { snare, hat, adg })
            f.deleteFile();
    }

    // ---- v1.6.0 REFERENCE SYSTEM on the master, before the limiter.
    {
        auto setP = [p] (const char* id, float real)
        {
            if (auto* prm = p->apvts.getParameter (id))
                prm->setValueNotifyingHost (prm->convertTo0to1 (real));
        };
        auto hit = [&]
        {
            head.playing = false;
            render (*p, head, 1.5);                         // tails die
            juce::MidiBuffer mb;
            mb.addEvent (juce::MidiMessage::noteOn (1, 36, (juce::uint8) 120), 0);
            return render (*p, head, 0.6, &mb);
        };
        auto maxDiff = [] (const std::vector<float>& x, const std::vector<float>& y)
        {
            double d = 0.0;
            for (size_t i = 0; i < x.size() && i < y.size(); ++i) d = std::max (d, (double) std::abs (x[i] - y[i]));
            return d;
        };
        setP ("ref_on", 0.0f);
        const auto off = hit(), off2 = hit();
        const double base = maxDiff (off, off2);
        setP ("ref_on", 1.0f);
        const auto on = hit();
        bool finite = true;
        for (float v : on) finite = finite && std::isfinite (v);
        const double eOff = energy (off, 0.0, 0.6), eOn = energy (on, 0.0, 0.6);
        const double dB = 10.0 * std::log10 (std::max (1.0e-12, eOn) / std::max (1.0e-12, eOff));
        check (eOff > 1.0e-3, "pad hit for the reference system (" + std::to_string (eOff) + ")");
        check (finite && std::abs (dB) < 6.0, "REF SYS on: plays, level close (" + std::to_string (dB) + " dB)");
        check (maxDiff (on, off) > 3.0 * base + 1.0e-4, "REF SYS on changes the sound (" + std::to_string (maxDiff (on, off))
                                                          + " vs instance noise " + std::to_string (base) + ")");
        check (p->getLatencySamples() / kRate == latency, "REF SYS adds no latency");
        setP ("ref_mix", 0.0f);
        const auto dry = hit();
        check (maxDiff (dry, off) <= 1.5 * base + 1.0e-4, "REF SYS Mix 0 % = the dry mix (" + std::to_string (maxDiff (dry, off)) + ")");
        setP ("ref_mix", 100.0f);
        setP ("ref_room", 80.0f);

        juce::MemoryBlock st;
        p->getStateInformation (st);
        std::unique_ptr<juce::AudioProcessor> base2 (createPluginFilter());
        auto* q = dynamic_cast<MPC3060AudioProcessor*> (base2.get());
        if (q != nullptr)
        {
            q->setStateInformation (st.getData(), (int) st.getSize());
            auto* on2 = q->apvts.getRawParameterValue ("ref_on");
            auto* room2 = q->apvts.getRawParameterValue ("ref_room");
            check (on2 != nullptr && room2 != nullptr && on2->load() > 0.5f && std::abs (room2->load() - 80.0f) < 0.2f,
                   "REF SYS settings saved with the session");
        }
        setP ("ref_on", 0.0f);
        setP ("ref_room", 30.0f);
    }

    anvilSmoke (p, head);

    p->releaseResources();
    std::cout << (failures == 0 ? "SECTOR3060 seq smoke passed: " : "SECTOR3060 seq smoke FAILED: ")
              << checks - failures << "/" << checks << " checks\n";
    return failures == 0 ? 0 : 1;
}
