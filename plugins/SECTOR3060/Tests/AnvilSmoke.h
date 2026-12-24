/* The ANVIL page's commands on the real plugin: every control is heard, OFF is
   untouched, settings are saved, exports go through the strip. Included by the
   seq smoke test, after its helpers. */
#pragma once

void anvilSmoke (MPC3060AudioProcessor* p, FakeHead& head)
{
    auto set = [p] (std::initializer_list<std::pair<const char*, juce::var>> props) { return p->seqCommand ("anvilSet", obj (props)); };
    auto hit = [&] (int note = 36, int velocity = 120)
    {
        head.playing = false;
        render (*p, head, 1.0);
        juce::MidiBuffer mb;
        mb.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) velocity), 0);
        return render (*p, head, 0.5, &mb);
    };
    auto maxDiff = [] (const std::vector<float>& x, const std::vector<float>& y)
    {
        double d = 0.0;
        for (size_t i = 0; i < x.size() && i < y.size(); ++i) d = std::max (d, (double) std::abs (x[i] - y[i]));
        return d;
    };

    p->seqCommand ("setProgram", obj ({ { "program", 3 } }));
    p->seqCommand ("clearProgram", obj ({ { "program", 3 } }));
    p->seqCommand ("setBank", obj ({ { "bank", 0 } }));
    for (auto* prm : { "compand", "dac_jitter" })          // no random clock: hits can be compared
        if (auto* q = p->apvts.getParameter (prm); q != nullptr && juce::String (prm) == "dac_jitter")
            q->setValueNotifyingHost (0.0f);

    auto st = p->seqCommand ("anvil", obj ({ { "pad", 0 } }));
    check (! (bool) st["on"] && st["specs"].size() == mpc::kAnvilSpecs && st["starts"].size() == mpc::kAnvilStarts, "ANVIL starts off, with its controls");

    // JITTER's depth is smoothed once per block: at 0 the clock still wanders for half a minute.
    head.playing = false;
    render (*p, head, 60.0);
    const auto off = hit(), off2 = hit();
    const double base = maxDiff (off, off2);
    check (base <= 0.002, "two plain hits agree (" + std::to_string (base) + ")");
    check (energy (off, 0.0, 0.3) > 1.0e-3, "the pad plays");

    st = set ({ { "pad", 0 }, { "on", true } });
    check ((bool) st["on"] && (int) st["pad"] == 0, "ANVIL on");
    const auto neutral = hit();
    check (maxDiff (neutral, off) > 3.0 * base + 1.0e-3, "ANVIL on is heard (" + std::to_string (maxDiff (neutral, off)) + " vs " + std::to_string (base) + ")");

    // Every control, from a sound in which it has something to do.
    struct Try { const char* id; double value; };
    const Try tries[] = { { "drop", 24 }, { "dropMs", 200 }, { "blend", 100 }, { "noise", 0 }, { "cutoff", 400 }, { "reso", 90 }, { "mode", 2 },
                          { "drive", 30 }, { "driveMix", 0 }, { "oversample", 2 }, { "attack", -100 }, { "sustain", 100 },
                          { "velPitch", 100 }, { "velDecay", -100 }, { "velCutoff", -100 }, { "velDrive", 100 }, { "velSnap", -100 } };
    for (int pad : { 0, 4 })
        for (const auto& t : tries)
        {
            set ({ { "pad", pad }, { "start", 1 }, { "drop", 6 }, { "dropMs", 60 }, { "velPitch", 0 }, { "velDecay", 0 }, { "velCutoff", 0 },
                   { "velDrive", 0 }, { "velSnap", 0 }, { "oversample", 0 } });
            const auto a = hit (36 + pad), a2 = hit (36 + pad);
            const auto r = p->seqCommand ("anvilSet", obj ({ { "pad", pad }, { t.id, t.value } }));
            const auto b = hit (36 + pad);
            const double noise = maxDiff (a, a2), d = maxDiff (a, b);
            check (std::abs ((double) r["values"][t.id] - t.value) < 0.01, std::string ("ANVIL ") + t.id + " set");
            check (d > 3.0 * noise + 0.003, std::string ("ANVIL ") + t.id + " is heard on pad " + std::to_string (pad + 1)
                                                + " (" + std::to_string (d) + " vs " + std::to_string (noise) + ")");
            bool finite = true;
            for (float v : b) finite = finite && std::isfinite (v) && std::abs (v) < 1.5f;
            check (finite, std::string ("ANVIL ") + t.id + " stays in range");
        }

    // A pad dragged out as a WAV carries its ANVIL sound.
    {
        auto wav = [&] (bool on)
        {
            set ({ { "pad", 0 }, { "start", 1 }, { "blend", 100 }, { "on", on } });
            juce::String folder;
            const auto files = p->exportSlotsForDrag ({ 3 * mpc::kSlotsPerProgram }, folder);
            juce::AudioBuffer<float> b;
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            if (files.size() == 1)
                if (std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (juce::File (files[0]))); r != nullptr)
                {
                    b.setSize (1, (int) r->lengthInSamples);
                    r->read (&b, 0, (int) r->lengthInSamples, 0, true, false);
                }
            if (files.size() == 1 && juce::File (files[0]).getParentDirectory() == juce::File (folder))
                juce::File (folder).deleteRecursively();      // the new folder this export made
            return b;
        };
        auto rough = [] (const juce::AudioBuffer<float>& b)      // how noisy: steps against size
        {
            double d = 0.0, e = 1.0e-12;
            for (int i = 1; i < b.getNumSamples(); ++i)
            {
                const double x = b.getSample (0, i), y = x - b.getSample (0, i - 1);
                d += y * y;
                e += x * x;
            }
            return d / e;
        };
        const auto plain = wav (false), anvil = wav (true);
        check (plain.getNumSamples() > 1000 && anvil.getNumSamples() > 1000, "both exports have sound");
        check (anvil.getMagnitude (0, anvil.getNumSamples()) > 0.01f && rough (anvil) > 3.0 * rough (plain),
               "the exported WAV goes through ANVIL (" + std::to_string (rough (plain)) + " -> " + std::to_string (rough (anvil)) + ")");
    }

    // OFF again: the untouched pad, sample for sample as far as two hits agree.
    set ({ { "pad", 0 }, { "on", false } });
    const auto back = hit();
    check (maxDiff (back, off) <= 1.5 * base + 1.0e-4, "ANVIL off = the pad as before (" + std::to_string (maxDiff (back, off)) + ")");

    // Fast rolls over many pads: more pads than voices, all with ANVIL on.
    {
        juce::Array<juce::var> all;
        for (int i = 0; i < 64; ++i) all.add (i);
        set ({ { "pads", all }, { "start", 0 } });
        const auto prog = p->seqCommand ("program", obj ({ { "program", 3 } }));
        int on = 0;
        for (int i = 0; i < 64; ++i) on += (bool) prog["pads"][i]["anvil"] ? 1 : 0;
        check (on == 64, "TO WHOLE BANK / several pads at once");
        juce::MidiBuffer mb;
        for (int i = 0; i < 64; ++i) mb.addEvent (juce::MidiMessage::noteOn (1, 36 + i, (juce::uint8) 110), i * 3);
        const auto roll = render (*p, head, 2.0, &mb);
        bool finite = true;
        for (float v : roll) finite = finite && std::isfinite (v) && std::abs (v) < 1.5f;
        check (finite && energy (roll, 0.0, 0.3) > 1.0e-3, "64 ANVIL pads at once");
        check (energy (roll, 1.9, 2.0) < 1.0e-4, "and they all end (" + std::to_string (energy (roll, 1.9, 2.0)) + ")");
    }

    // Session, copied program and old sessions.
    {
        set ({ { "pad", 5 }, { "on", true }, { "drive", 17.5 }, { "mode", 1 }, { "velSnap", -33 } });
        set ({ { "pad", 6 }, { "on", false } });
        juce::MemoryBlock state;
        p->getStateInformation (state);
        std::unique_ptr<juce::AudioProcessor> other (createPluginFilter());
        auto* q = dynamic_cast<MPC3060AudioProcessor*> (other.get());
        q->setPlayConfigDetails (0, 2, kRate, kBlock);
        q->setStateInformation (state.getData(), (int) state.getSize());
        const auto a = q->seqCommand ("anvil", obj ({ { "program", 3 }, { "pad", 5 } })), b = q->seqCommand ("anvil", obj ({ { "program", 3 }, { "pad", 6 } }));
        check ((bool) a["on"] && std::abs ((double) a["values"]["drive"] - 17.5) < 0.01 && (int) a["values"]["mode"] == 1
                   && std::abs ((double) a["values"]["velSnap"] + 33.0) < 0.01, "ANVIL saved with the session");
        check (! (bool) b["on"] && std::abs ((double) b["values"]["drive"] - 6.0) < 0.01, "a pad switched off keeps its ANVIL settings");
        check (! (bool) q->seqCommand ("anvil", obj ({ { "program", 0 }, { "pad", 5 } }))["on"], "other programs stay untouched");

        p->seqCommand ("copyProgram", obj ({ { "from", 3 }, { "to", 2 } }));
        check (std::abs ((double) p->seqCommand ("anvil", obj ({ { "program", 2 }, { "pad", 5 } }))["values"]["drive"] - 17.5) < 0.01, "ANVIL goes along with a copied program");
        p->seqCommand ("clearProgram", obj ({ { "program", 2 } }));
        check (! (bool) p->seqCommand ("anvil", obj ({ { "program", 2 }, { "pad", 5 } }))["on"], "a cleared program has none");
    }

    p->seqCommand ("clearProgram", obj ({ { "program", 3 } }));
    p->seqCommand ("setProgram", obj ({ { "program", 0 } }));
}
