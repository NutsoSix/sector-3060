/* One sound per pad (3.0), on the real processor. Included by the seq smoke test. */

namespace
{
juce::File writeWav (const juce::File& f, int channels, double seconds, std::function<float (int, int)> sample)
{
    juce::AudioBuffer<float> b (channels, (int) (seconds * 48000.0));
    for (int c = 0; c < channels; ++c)
        for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (c, i, sample (c, i));
    f.deleteFile();
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream> (f);
    auto w = fmt.createWriterFor (os, juce::AudioFormatWriterOptions{}.withSampleRate (48000.0).withNumChannels (channels).withBitsPerSample (24));
    if (w != nullptr) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    return f;
}

// The strongest frequency between two times, by its rising zero crossings.
double pitchOf (const std::vector<float>& s, double from, double to)
{
    int first = -1, last = -1, n = 0;
    for (int i = juce::jmax (1, (int) (from * kRate)); i < (int) (to * kRate) && i < (int) s.size(); ++i)
        if (s[(size_t) i - 1] < 0.0f && s[(size_t) i] >= 0.0f) { if (first < 0) first = i; else ++n; last = i; }
    return n > 0 ? n * kRate / (double) (last - first) : 0.0;
}

void onePadSmoke()
{
    using Pr = MPC3060AudioProcessor;
    const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sector3060-onepad-test");
    tmp.deleteRecursively();
    tmp.createDirectory();
    const auto tone = writeWav (tmp.getChildFile ("tone.wav"), 1, 1.0, [] (int, int i) { return 0.4f * (float) std::sin (i * juce::MathConstants<double>::twoPi * 200.0 / 48000.0); });
    const auto rightOnly = writeWav (tmp.getChildFile ("right.wav"), 2, 1.0, [] (int c, int i) { return c == 0 ? 0.0f : 0.4f * (float) std::sin (i * 0.05); });

    std::unique_ptr<juce::AudioProcessor> base (createPluginFilter());
    auto* a = dynamic_cast<Pr*> (base.get());
    a->setRateAndBufferSizeDetails (kRate, kBlock);
    if (auto* src = a->apvts.getParameter ("stems_src")) src->setValueNotifyingHost (0.0f);     // the plain bus, without Aether NAM
    // and without the knobs that colour a plain tone: NAM MATRIX's STRETCH route, jitter, PUNCH
    for (const char* id : { "matrix_amount", "dac_jitter", "punch" })
        if (auto* k = a->apvts.getParameter (id)) k->setValueNotifyingHost (k->convertTo0to1 (0.0f));
    a->prepareToPlay (kRate, kBlock);
    FakeHead head;
    head.playing = false;
    auto& eng = a->s9Engine();
    auto cmd = [&] (const char* c, std::initializer_list<std::pair<const char*, juce::var>> args) { return a->seqCommand (c, obj (args)); };
    auto value = [&] (const char* id) { return eng.params.getRawParameterValue (id)->load(); };
    auto about = [] (double x, double y, double by) { return std::abs (x - y) <= by; };
    auto note = [&] (int ch, int n, bool on, double seconds)
    {
        juce::MidiBuffer m;
        m.addEvent (on ? juce::MidiMessage::noteOn (ch, n, (juce::uint8) 120) : juce::MidiMessage::noteOff (ch, n), 0);
        return render (*a, head, seconds, &m);
    };
    auto show = [&] (const char* where)
    {
        const auto q = a->getPadState (2);
        std::cout << "  one pad, " << where << ": frames " << (int) q["frames"] << " loop " << (int) q["loopStart"] << ".." << (int) q["loopEnd"] << " type " << (int) q["loopType"]
                  << " root " << (int) q["rootNote"] << " sustain " << (double) q["envSustain"] << " tune " << (double) q["padTuning"] << " view " << eng.padSource (2).audio.getNumSamples() << "\n";
        std::cout << "    clean note, 0.1 s steps:";
        const auto out = note (1, 38, true, 2.0);
        for (int i = 0; i < 20; i += 2) std::cout << ' ' << energy (out, i * 0.1, i * 0.1 + 0.1);
        std::cout << " | " << pitchOf (out, 0.1, 0.5) << " Hz | then";
        const auto off = note (1, 38, false, 1.0);
        for (int i = 0; i < 10; i += 3) std::cout << ' ' << energy (off, i * 0.1, i * 0.1 + 0.1);
        std::cout << std::endl;
    };
    const bool probe = juce::SystemStats::getEnvironmentVariable ("ONEPAD_ONLY", {}).isNotEmpty();
    auto click = [&] (int pad, double seconds) { a->triggerPad (pad, 0.9f); auto out = render (*a, head, seconds); cmd ("onePadUp", {}); render (*a, head, 0.4); return out; };

    check (a->onePad.load() && (bool) a->getSnapshot()["onePad"], "one pad: a new instance has one set of pads");

    // A sound loaded from the S-9's side is the pad's sound.
    check ((bool) cmd ("s9Load", { { "path", tone.getFullPathName() }, { "pad", 2 } })["ok"], "one pad: LOAD");
    auto ps = a->getPadState (2);
    check ((int) ps["frames"] == 48000 && (bool) a->getSnapshot()["padLoaded"][2], "  it is on the MPC pad");
    auto s = cmd ("s9State", { { "pad", 2 } });
    check (! (bool) s["empty"] && (int) s["frames"] == 48000 && ! eng.padSource (2).empty(), "  and the S-9 pages see it");
    if (probe) show ("loaded");
    const double hit = energy (click (2, 0.4), 0.0, 0.4), midi = energy (note (1, 38, true, 0.4), 0.0, 0.4);
    note (1, 38, false, 0.8);
    check (hit > 0.01 && midi > 0.01, "  a click and channel 1 play it");
    check (about (ps["padTuning"], 0.0, 0.001) && about (pitchOf (click (2, 0.6), 0.1, 0.5), 200.0, 4.0), "  at its own pitch, not the built-in drum's (" + std::to_string (pitchOf (click (2, 0.6), 0.1, 0.5)) + " Hz)");
    check (! (bool) a->getSnapshot()["padLoaded"][3], "  and no other pad got it");

    cmd ("s9Clear", { { "pad", 2 } });
    check (! (bool) a->getSnapshot()["padLoaded"][2] && eng.padSource (2).empty(), "one pad: CLEAR empties both sides");
    cmd ("s9Undo", {});
    check ((bool) a->getSnapshot()["padLoaded"][2] && ! eng.padSource (2).empty(), "  and UNDO brings both back");

    if (probe) show ("cleared and undone");

    // Loop: the pad holds while the note does.
    render (*a, head, 1.0);
    check (energy (note (1, 38, true, 3.0), 2.5, 3.0) < 1.0e-6, "one pad: a one-shot ends by itself");
    note (1, 38, false, 0.2);
    cmd ("s9Loop", { { "pad", 2 }, { "from", 0.25 }, { "to", 0.75 } });
    ps = a->getPadState (2);
    check ((int) ps["loopStart"] == 12000 && (int) ps["loopEnd"] == 35999 && (bool) a->getSnapshot()["padLoops"][2], "one pad: a loop is the pad's");
    check (energy (note (1, 38, true, 3.0), 2.5, 3.0) > 0.01, "  it holds");
    check (energy (note (1, 38, false, 1.0), 0.8, 1.0) < 1.0e-6, "  and lets go");
    a->triggerPad (2, 0.9f);
    check (energy (render (*a, head, 2.5), 2.0, 2.5) > 0.01, "  a held click holds it");
    cmd ("onePadUp", {});
    check (energy (render (*a, head, 1.0), 0.8, 1.0) < 1.0e-6, "  the mouse up lets go");
    cmd ("s9Loop", { { "pad", 2 }, { "type", -1 } });
    check ((int) a->getPadState (2)["loopStart"] == -1, "  LOOP off");

    if (probe) show ("loop off");

    // Knobs: the S-9's parameters and the pad's settings are one.
    cmd ("s9Param", { { "id", "pad:level" }, { "pad", 2 }, { "v", eng.params.getParameter ("pad3level")->convertTo0to1 (-12.0f) } });
    a->syncOnePad();
    check (about (a->getPadState (2)["padGainDb"], -12.0, 0.2), "one pad: LEVEL turns the pad");
    const double quieter = energy (click (2, 0.4), 0.0, 0.4);
    check (quieter < hit * 0.2 && quieter > hit * 0.01, "  and is heard");
    a->setPadState (2, obj ({ { "padGainDb", 0.0 }, { "padPan", 0.5 } }));
    a->syncOnePad();
    check (about (value ("pad3level"), 0.0, 0.01) && about (value ("pad3pan"), 0.5, 0.02), "  a change on the MPC's side turns the S-9's parameters");
    a->setBank (1);
    render (*a, head, 0.02);                         // the audio thread switches
    a->syncOnePad();
    check (about (value ("pad3pan"), 0.0, 0.02) && (bool) cmd ("s9State", { { "pad", 2 } })["empty"], "  bank B has its own");
    a->setBank (0);
    render (*a, head, 0.02);                         // the audio thread switches
    a->syncOnePad();
    check (about (value ("pad3pan"), 0.5, 0.02) && about (a->getPadState (2)["padPan"], 0.5, 0.02), "  bank A kept its own");
    a->setPadState (2, obj ({ { "padPan", 0.0 } }));

    // Keys: this pad's sound across the keyboard; a pad can be a key; the pads stay pads.
    check ((int) a->getSnapshot()["keysFrom"] == -1, "one pad: KEYS play the disk program");
    render (*a, head, 2.0);
    check (energy (note (1, 20, true, 0.3), 0.0, 0.3) < 1.0e-6, "  nothing without one");
    note (1, 20, false, 0.1);
    check (! (bool) cmd ("oneKeys", { { "from", "pad" }, { "pad", 9 } })["ok"], "  not from an empty pad");
    check ((bool) cmd ("oneKeys", { { "from", "pad" }, { "pad", 2 } })["ok"], "  KEYS from this pad");
    const double low = pitchOf (note (2, 48, true, 0.6), 0.1, 0.5);
    note (2, 48, false, 0.8);
    const double high = pitchOf (note (2, 72, true, 0.4), 0.1, 0.3);
    note (2, 72, false, 0.8);
    check (about (low, 100.0, 4.0) && about (high, 400.0, 12.0), "  an octave down and up (" + std::to_string (low) + " / " + std::to_string (high) + " Hz)");
    a->setPadState (5, obj ({ { "keyOn", true }, { "keyNote", 72 } }));
    const double keyPad = pitchOf (click (5, 0.4), 0.1, 0.3);
    check (about (keyPad, 400.0, 12.0) && (int) a->getSnapshot()["padKeys"][5] == 72, "  a pad set to KEY plays its note (" + std::to_string (keyPad) + " Hz)");
    check (about (pitchOf (click (2, 0.6), 0.1, 0.5), 200.0, 6.0), "  the others stay pads");
    cmd ("oneKeyPads", { { "on", true }, { "root", 48 } });
    check ((int) a->getSnapshot()["padKeys"][0] == 48 && (int) a->getSnapshot()["padKeys"][15] == 63, "  16 pads = 16 keys");
    cmd ("s9Undo", {});
    check ((int) a->getSnapshot()["padKeys"][0] == -1 && (int) a->getSnapshot()["padKeys"][5] == 72, "  UNDO");
    a->setPadState (5, obj ({ { "keyOn", false } }));

    if (probe) show ("after keys");

    // Stereo, and mono on request.
    cmd ("s9Load", { { "path", rightOnly.getFullPathName() }, { "pad", 6 } });
    const double left = energy (click (6, 0.4), 0.0, 0.4);
    a->setPadState (6, obj ({ { "stereo", false } }));
    const double mono = energy (click (6, 0.4), 0.0, 0.4);
    check (left < mono * 0.01 && mono > 0.01, "one pad: a stereo sound keeps its sides, STEREO off mixes them (" + std::to_string (left) + " / " + std::to_string (mono) + ")");

    // The S-9's DAC per pad.
    auto peakDiff = [] (const std::vector<float>& x, const std::vector<float>& y) { double d = 0.0; for (size_t i = 0; i < juce::jmin (x.size(), y.size()); ++i) d = juce::jmax (d, (double) std::abs (x[i] - y[i])); return d; };
    a->setPadState (2, obj ({ { "throughDac", false }, { "throughBus", false } }));
    render (*a, head, 2.0);
    const auto dryPad = click (2, 0.4);
    cmd ("s9Param", { { "id", "machine" }, { "index", 1 } });
    a->syncOnePad();
    for (int i = 0; i < 100; ++i) { pump (50); if (i > 3 && ! a->dacBusy()) break; }
    render (*a, head, 0.2);
    const auto dryPad2 = click (2, 0.4);
    a->setPadState (2, obj ({ { "throughDac", true } }));
    for (int i = 0; i < 100; ++i) { pump (50); if (i > 3 && ! a->dacBusy()) break; }
    const auto wetPad = click (2, 0.4);
    check (peakDiff (dryPad, dryPad2) < 1.0e-5, "one pad: a pad past the DAC does not change with the machine (" + std::to_string (peakDiff (dryPad, dryPad2)) + ")");
    check (peakDiff (dryPad, wetPad) > 1.0e-3 && energy (wetPad, 0.0, 0.4) > 0.01, "  a pad through it does (" + std::to_string (peakDiff (dryPad, wetPad)) + ")");

    // Saved and reloaded: every setting is there, also after the samples finished loading.
    cmd ("s9Loop", { { "pad", 2 }, { "from", 0.25 }, { "to", 0.5 } });
    a->setPadState (2, obj ({ { "envSustain", 0.4 }, { "padDecayMs", 700.0 }, { "keyOn", true }, { "keyNote", 55 }, { "padCutoff", 3000.0 } }));
    cmd ("oneKeys", { { "from", "pad" }, { "pad", 6 } });
    juce::MemoryBlock blob;
    a->getStateInformation (blob);
    const auto before = a->getPadState (2);
    {
        std::unique_ptr<juce::AudioProcessor> base2 (createPluginFilter());
        auto* b = dynamic_cast<Pr*> (base2.get());
        b->setRateAndBufferSizeDetails (kRate, kBlock);
        b->prepareToPlay (kRate, kBlock);
        b->setStateInformation (blob.getData(), (int) blob.getSize());
        pump (1500);
        const auto after = b->getPadState (2);
        for (const char* id : { "frames", "envSustain", "padDecayMs", "loopStart", "loopEnd", "loopType", "keyOn", "keyNote", "padCutoff", "throughDac", "throughBus", "stereo", "padGainDb" })
            check (after[id].toString() == before[id].toString(), std::string ("one pad: a reloaded project keeps ") + id + " (" + before[id].toString().toStdString() + " / " + after[id].toString().toStdString() + ")");
        b->seqCommand ("s9State", obj ({ { "pad", 2 } }));
        check (b->onePad.load() && b->keysFrom.load() == 6 && ! b->s9Engine().padSource (2).empty(), "  its KEYS, and the S-9 pages see the pads");
        b->releaseResources();
    }

    // An older project with S-9 pads stays apart until MERGE; one without is one-pad already.
    {
        auto older = [&] (bool withPad)
        {
            std::unique_ptr<juce::AudioProcessor> from (createPluginFilter());
            auto* o = dynamic_cast<Pr*> (from.get());
            o->setOnePad (false);
            if (withPad)
            {
                o->seqCommand ("s9Load", obj ({ { "path", tone.getFullPathName() }, { "pad", 2 } }));
                o->seqCommand ("s9Loop", obj ({ { "pad", 2 }, { "from", 0.25 }, { "to", 0.75 } }));
                o->seqCommand ("s9Param", obj ({ { "id", "pad:cutoff" }, { "pad", 2 }, { "v", 0.5 } }));
                o->seqCommand ("trackProps", obj ({ { "track", 1 }, { "program", 4 } }));
                o->seqCommand ("toggleStep", obj ({ { "track", 1 }, { "tick", 0 }, { "pad", 2 }, { "vel", 127 } }));
            }
            juce::MemoryBlock saved, out;
            o->getStateInformation (saved);
            auto xml = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize());
            xml->removeAttribute ("onePad");             // as every version before 3.0 saved it
            juce::AudioProcessor::copyXmlToBinary (*xml, out);
            return out;
        };
        const auto plain = older (false), used = older (true);
        std::unique_ptr<juce::AudioProcessor> b1 (createPluginFilter()), b2 (createPluginFilter());
        auto* q1 = dynamic_cast<Pr*> (b1.get());
        auto* q2 = dynamic_cast<Pr*> (b2.get());
        q1->setStateInformation (plain.getData(), (int) plain.getSize());
        check (q1->onePad.load(), "older project: without S-9 pads it opens with one set of pads");
        q2->setRateAndBufferSizeDetails (kRate, kBlock);
        q2->prepareToPlay (kRate, kBlock);
        q2->setStateInformation (used.getData(), (int) used.getSize());
        pump (500);
        check (! q2->onePad.load() && ! q2->s9Engine().padSource (2).empty() && (int) q2->getSnapshot()["s9PadsToMerge"] == 1, "older project: with S-9 pads it opens as it was");
        const float cutoff = q2->s9Engine().params.getRawParameterValue ("pad3cutoff")->load();
        const auto r = q2->seqCommand ("oneMerge", {});
        const auto pad = q2->getPadState (2);
        check ((bool) r["ok"] && (int) r["moved"] == 1 && q2->onePad.load() && (int) pad["frames"] == 48000, "  MERGE moves the pad over (" + r["note"].toString().toStdString() + ")");
        check ((int) pad["loopStart"] == 12000 && about (pad["padCutoff"], cutoff, 1.0), "  with its loop and knobs");
        const auto track = q2->seqCommand ("state", obj ({ { "full", true } }))["current"]["tracks"][1];
        check ((int) track["program"] != 4 && (int) track["count"] == 1, "  and its sequencer track");
        FakeHead h2;
        h2.playing = false;
        q2->triggerPad (2, 0.9f);
        check (energy (render (*q2, h2, 0.4), 0.0, 0.4) > 1.0e-3, "  and it sounds");
        q2->releaseResources();
    }

    // A disk program is the KEYS instrument, and its knobs are its own.
    if (const auto akai = s9FixtureDir().getChildFile ("akai_hd.iso"); akai.existsAsFile())
    {
        juce::String err;
        auto* img = eng.mount (akai, err);
        if (img != nullptr && ! img->programs.empty())
        {
            const int lo = img->programs[0].zones.empty() ? 60 : (img->programs[0].zones[0].loKey + img->programs[0].zones[0].hiKey) / 2;
            cmd ("s9Load", { { "disk", akai.getFullPathName() }, { "program", img->programs[0].id } });
            cmd ("oneKeys", { { "from", "program" } });
            pump (100);
            render (*a, head, 2.0);
            const double loud = energy (note (2, lo, true, 0.4), 0.0, 0.4);
            note (2, lo, false, 2.0);
            cmd ("s9Param", { { "id", "pad:level" }, { "program", true }, { "pad", 2 }, { "v", 0.0 } });
            const double quiet = energy (note (2, lo, true, 0.4), 0.0, 0.4);
            note (2, lo, false, 0.6);
            check (loud > 1.0e-4 && quiet < loud * 0.05, "one pad: KEYS play the disk program, LEVEL turns it (" + std::to_string (loud) + " / " + std::to_string (quiet) + ")");
            check (about (a->getPadState (2)["padGainDb"], 0.0, 0.01), "  and no pad's level moved");
        }
    }
    a->releaseResources();
    tmp.deleteRecursively();
}
}
