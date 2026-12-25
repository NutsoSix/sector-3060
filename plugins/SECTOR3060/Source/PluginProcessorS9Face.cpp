/* SECTOR 3060: the S-9 controls of the main page.
   The page is drawn by the web view (Source/ui/app.js, "S-9 ON THE MAIN PAGE"); these are the
   commands behind it. All of them run on the message thread and work on the same
   engine, parameters and undo steps as the S-9 ENGINE pages, so both always agree. */

#include "PluginProcessor.h"
#include "S9/S9Processor.h"
#include "S9/Machines.h"

namespace
{
juce::var answer (bool ok, const juce::String& text = {})
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("ok", ok);
    if (text.isNotEmpty())
        o->setProperty (ok ? "note" : "error", text);
    return juce::var (o);
}

juce::String noteText (int n)
{
    return juce::MidiMessage::getMidiNoteName (juce::jlimit (0, 127, n), true, true, 3);
}

juce::String seconds (double v)
{
    return v < 0.0005 ? juce::String ("0 ms") : v < 1.0 ? juce::String (juce::roundToInt (v * 1000)) + " ms" : juce::String (v, 2) + " s";
}

// A knob's value as the S-9 ENGINE page writes it.
juce::String knobText (const juce::String& id, double v)
{
    const auto percent = juce::String (juce::roundToInt (v * 100)) + "%";
    if (id == "tune")    return (v > 0 ? "+" : "") + juce::String (v, std::abs (v - std::round (v)) < 0.005 ? 0 : 2) + " st";
    if (id == "level")   return v <= -47.95 ? juce::String ("-inf") : juce::String (v, 1) + " dB";
    if (id == "pan")     { const int p = juce::roundToInt (v * 100); return p == 0 ? juce::String ("C") : (p < 0 ? "L" : "R") + juce::String (std::abs (p)); }
    if (id == "attack" || id == "decay") return seconds (v);
    if (id == "release") return v < 0.0005 ? juce::String ("GLOBAL") : seconds (v);
    if (id == "cutoff")  return v >= 19900 ? juce::String ("OPEN") : v >= 1000 ? juce::String (v / 1000, 1) + " kHz" : juce::String (juce::roundToInt (v)) + " Hz";
    if (id == "drive")   return "+" + juce::String (v, 1) + " dB";
    if (id == "output")  return juce::String (v, 1) + " dB";
    return percent;      // sustain, reso
}

constexpr const char* kPadKnobs[]    = { "tune", "level", "pan", "attack", "decay", "sustain", "release", "cutoff", "reso" };
constexpr const char* kEngineKnobs[] = { "drive", "output" };

// "pad:tune" = the selected pad's, "drive" = the engine's.
juce::String paramIdOf (const juce::String& name, int pad)
{
    return name.startsWith ("pad:") ? Sector9Processor::padParam (pad, name.substring (4).toRawUTF8()) : name;
}
}

void MPC3060AudioProcessor::addS9FaceSnapshot (juce::DynamicObject& root)
{
    root.setProperty ("s9Nam", s9ThroughBus.load (std::memory_order_relaxed));
    if (s9 == nullptr)
        return;
    juce::Array<juce::var> hits, missing;
    for (int p = 0; p < Sector9Processor::numPads; ++p)
    {
        hits.add (s9->padHits[(size_t) p].load());
        missing.add (s9->missingOrigin (p).isNotEmpty());
    }
    root.setProperty ("s9PadHits", hits);
    root.setProperty ("s9PadMissing", missing);
}

juce::var MPC3060AudioProcessor::s9FaceCommand (const juce::String& cmd, const juce::var& a)
{
    if (s9 == nullptr)
        return answer (false, "The S-9 engine is not running");

    auto& engine = *s9;
    const int pad = juce::jlimit (0, Sector9Processor::numPads - 1, (int) a.getProperty ("pad", getSelectedPad()));
    // An open S-9 ENGINE page shows the change too.
    auto changed = [&engine] { if (engine.onLibraryChanged) engine.onLibraryChanged(); };

    const bool merged = onePad.load();
    if (merged)
    {
        syncOnePad();
        viewOnePad (pad);
        if (cmd == "s9Nam")            // this pad through the MPC's drive, DAC, NAM and filter, or past them
        {
            auto* state = new juce::DynamicObject();
            state->setProperty ("throughBus", (bool) a.getProperty ("on", false));
            setPadState (pad, juce::var (state));
            return answer (true);
        }
    }

    // The S-9 through the MPC's DAC, drive, NAM and filter, or past them.
    if (cmd == "s9Nam")
    {
        s9ThroughBus.store ((bool) a.getProperty ("on", false), std::memory_order_relaxed);
        return answer (true);
    }

    // ---- everything the page shows for one pad ---------------------------------
    if (cmd == "s9State")
    {
        auto* o = new juce::DynamicObject();
        juce::var result (o);
        const auto& src = engine.padSource (pad);
        o->setProperty ("ok", true);
        o->setProperty ("pad", pad);
        o->setProperty ("name", src.name);
        o->setProperty ("empty", src.empty());
        o->setProperty ("rate", src.rate);
        o->setProperty ("stereo", src.audio.getNumChannels() > 1);
        o->setProperty ("root", noteText (src.root));
        o->setProperty ("frames", src.audio.getNumSamples());
        o->setProperty ("loopStart", src.loopStart);
        o->setProperty ("loopEnd", src.loopEnd);
        o->setProperty ("loopType", src.loopType);
        o->setProperty ("missing", engine.missingOrigin (pad).isEmpty() ? juce::String()
                                       : Sector9Processor::originFile (engine.missingOrigin (pad)).getFileName());
        // Changes when the sound does: the page then asks for its wave again.
        o->setProperty ("rev", juce::String (pad) + "|" + src.name + "|" + src.origin + "|" + juce::String (src.audio.getNumSamples()));

        auto* knobs = new juce::DynamicObject();
        const auto learning = engine.learning();
        auto add = [&] (const juce::String& name)
        {
            const auto id = paramIdOf (name, pad);
            if (auto* p = engine.params.getParameter (id))
            {
                auto* k = new juce::DynamicObject();
                k->setProperty ("v", p->getValue());
                k->setProperty ("t", knobText (name.fromLastOccurrenceOf (":", false, false), p->convertFrom0to1 (p->getValue())));
                k->setProperty ("cc", learning == id ? juce::String ("LEARN") : engine.ccFor (id));
                knobs->setProperty (name, juce::var (k));
            }
        };
        const bool program = merged && (bool) a.getProperty ("program", false);     // the knobs show the disk program's strip
        for (auto* id : kPadKnobs)
        {
            if (! program) { add ("pad:" + juce::String (id)); continue; }
            auto* p = engine.params.getParameter (Sector9Processor::padParam (0, id));
            auto* k = new juce::DynamicObject();
            k->setProperty ("v", programStripValue (id));
            k->setProperty ("t", knobText (id, p->convertFrom0to1 (programStripValue (id))));
            k->setProperty ("cc", "");
            knobs->setProperty ("pad:" + juce::String (id), juce::var (k));
        }
        for (auto* id : kEngineKnobs) add (id);
        o->setProperty ("knobs", juce::var (knobs));

        auto raw = [&] (const juce::String& id) { return engine.params.getRawParameterValue (id)->load(); };
        o->setProperty ("machine", (int) raw ("machine"));
        o->setProperty ("out", (int) raw (Sector9Processor::padParam (pad, "out")));
        o->setProperty ("choke", (int) raw (Sector9Processor::padParam (pad, "choke")));
        o->setProperty ("keyspad", (int) raw ("keyspad"));
        if (merged)
        {
            const auto ps = getPadState (pad);
            for (const char* id : { "keyOn", "keyNote", "throughDac", "throughBus", "output", "chokeGroup", "stereo", "hasStereo" })
                o->setProperty (id, ps[id]);
        }
        o->setProperty ("release", seconds (raw ("release")));
        o->setProperty ("releaseV", engine.params.getParameter ("release")->getValue());
        o->setProperty ("program", engine.programName());
        o->setProperty ("zones", engine.programZones());
        o->setProperty ("undo", engine.undoName());
        o->setProperty ("lost", engine.missingCount());
        o->setProperty ("mounting", engine.mounting());
        o->setProperty ("disks", (int) engine.mounted().size());
        return result;
    }

    if (cmd == "s9Machines")
    {
        juce::Array<juce::var> list;
        for (const auto& m : machines())
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("name", m.name);
            o->setProperty ("spec", (m.bits > 0 ? juce::String (m.bits) + "-BIT " : juce::String ("32F "))
                                        + (m.rate > 0 ? juce::String (m.rate / 1000.0, 1) + "k " : juce::String())
                                        + juce::String (m.voices) + "V");
            o->setProperty ("about", m.status);
            list.add (juce::var (o));
        }
        return list;
    }

    if (cmd == "s9Peaks")
    {
        juce::Array<juce::var> lo, hi;
        const auto& audio = engine.padSource (pad).audio;
        const int n = audio.getNumSamples(), points = juce::jmin (n, juce::jlimit (16, 2048, (int) a.getProperty ("points", 640)));
        for (int i = 0; i < points; ++i)
        {
            const int from = (int) ((juce::int64) n * i / points), to = juce::jmax (from + 1, (int) ((juce::int64) n * (i + 1) / points));
            float mn = 0.0f, mx = 0.0f;
            for (int ch = 0; ch < audio.getNumChannels(); ++ch)
            {
                const auto r = juce::FloatVectorOperations::findMinAndMax (audio.getReadPointer (ch, from), to - from);
                mn = juce::jmin (mn, r.getStart());
                mx = juce::jmax (mx, r.getEnd());
            }
            lo.add (mn);
            hi.add (mx);
        }
        auto* o = new juce::DynamicObject();
        o->setProperty ("min", lo);
        o->setProperty ("max", hi);
        return juce::var (o);
    }

    // ---- knobs, menus, MIDI learn ----------------------------------------------
    if (cmd == "s9Param")
    {
        const auto name = a.getProperty ("id", "").toString();
        if (merged && (bool) a.getProperty ("program", false) && name.startsWith ("pad:"))
        {
            const auto id = name.substring (4);
            auto* o = new juce::DynamicObject();
            const juce::var args (o);
            o->setProperty ("id", id);
            o->setProperty ("v", a["v"]);
            o->setProperty ("def", a.getProperty ("def", false));
            auto r = onePadCommand ("oneProgramParam", args);
            if (auto* p = engine.params.getParameter (Sector9Processor::padParam (0, id.toRawUTF8())))
            {
                r.getDynamicObject()->setProperty ("v", programStripValue (id));
                r.getDynamicObject()->setProperty ("t", knobText (id, p->convertFrom0to1 (programStripValue (id))));
            }
            return r;
        }
        auto* p = engine.params.getParameter (paramIdOf (name, pad));
        if (p == nullptr)
            return answer (false, "No such control");
        const auto phase = a.getProperty ("phase", "tap").toString();   // begin, move, end, or tap = all three
        auto endGesture = [this] { if (faceGesture != nullptr) faceGesture->endChangeGesture(); faceGesture = nullptr; };
        if (phase == "begin" || phase == "tap" || (faceGesture != nullptr && faceGesture != p))
        {
            endGesture();
            p->beginChangeGesture();
            faceGesture = p;
        }
        if ((bool) a.getProperty ("def", false))
            p->setValueNotifyingHost (p->getDefaultValue());
        else if (a.hasProperty ("index"))       // a menu or whole-number control, by its value
            p->setValueNotifyingHost (p->convertTo0to1 ((float) (double) a["index"]));
        else if (a.hasProperty ("v"))
            p->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, (float) (double) a["v"]));
        if (phase == "end" || phase == "tap")
            endGesture();
        syncOnePad();
        auto r = answer (true);
        r.getDynamicObject()->setProperty ("v", p->getValue());
        r.getDynamicObject()->setProperty ("t", knobText (name.fromLastOccurrenceOf (":", false, false), p->convertFrom0to1 (p->getValue())));
        return r;
    }
    if (cmd == "s9Learn")
    {
        const auto id = paramIdOf (a.getProperty ("id", "").toString(), pad);
        if ((bool) a.getProperty ("forget", false)) engine.forget (id);
        else engine.learn ((bool) a.getProperty ("cancel", false) ? juce::String() : id);
        return answer (true);
    }

    // ---- the pad's sound ---------------------------------------------------------
    if (cmd == "s9Hit")
    {
        if (merged && ! a.hasProperty ("note"))
        {
            triggerPad (pad, juce::jlimit (0.05f, 1.0f, (float) (double) a.getProperty ("velocity", 0.9)));
            return answer (true);
        }
        const int note = juce::jlimit (0, 127, (int) a.getProperty ("note", Sector9Processor::firstNote + pad));
        if (faceNote >= 0)
            engine.hitKey (faceNote, 0.0f);
        faceNote = note;
        const float velocity = juce::jlimit (0.05f, 1.0f, (float) (double) a.getProperty ("velocity", 0.9));
        engine.hitKey (note, velocity);
        faceHit.store (note << 8 | juce::jlimit (1, 127, juce::roundToInt (velocity * 127.0f)), std::memory_order_release);
        return answer (true);
    }
    if (cmd == "s9Release")
    {
        if (merged)
            pushEvent ({ 5 });
        if (faceNote >= 0)
            engine.hitKey (faceNote, 0.0f);
        faceNote = -1;
        return answer (true);
    }
    if (cmd == "s9Clear")
    {
        if (engine.padSource (pad).empty() && engine.missingOrigin (pad).isEmpty())
            return answer (false, "The pad is empty");
        engine.clearPad (pad);
        changed();
        return answer (true);
    }
    if (cmd == "s9Undo")
    {
        const auto what = engine.undoName();
        const bool ok = engine.undo();
        changed();
        return answer (ok, ok ? "Undone: " + what : juce::String ("Nothing to undo"));
    }
    if (cmd == "s9Loop")
    {
        const auto& src = engine.padSource (pad);
        const int n = src.audio.getNumSamples();
        if (n < 2)
            return answer (false, "The pad is empty");
        const int type = juce::jlimit (-1, 2, (int) a.getProperty ("type", src.loopStart >= 0 ? juce::jmin (2, src.loopType) : 0));
        int start = src.loopStart, end = src.loopEnd;
        if (start < 0) { start = n / 2; end = n - 1; }                        // from off: over the second half
        if (a.hasProperty ("from")) start = (int) (juce::jlimit (0.0, 1.0, (double) a["from"]) * n);
        if (a.hasProperty ("to"))   end   = (int) (juce::jlimit (0.0, 1.0, (double) a["to"]) * n) - 1;
        end = juce::jlimit (1, n - 1, end);
        start = juce::jlimit (0, end - 1, start);
        if (type < 0) engine.setLoop (pad, -1, -1, 0);
        else engine.setLoop (pad, start, end, type);
        changed();
        return answer (true);
    }
    // A file dropped on a pad arrives as bytes, without its path. It is kept as a file, so the
    // session can find the sound again.
    if (cmd == "s9Drop")
    {
        const auto name = juce::File::createLegalFileName (a.getProperty ("name", "").toString());
        const auto type = name.fromLastOccurrenceOf (".", false, false).toLowerCase();
        juce::MemoryOutputStream bytes;
        if (! juce::StringArray { "wav", "aif", "aiff", "flac", "ogg" }.contains (type) || name.length() < type.length() + 2)
            return answer (false, "Drop .WAV .AIFF .FLAC or .OGG files on a pad");
        if ( ! juce::Base64::convertFromBase64 (bytes, a.getProperty ("base64", "").toString()) || bytes.getDataSize() == 0)
            return answer (false, "Could not read the dropped file");
        const auto folder = s9DropFolder == juce::File() ? Sector9Processor::defaultPrintFolder().getSiblingFile ("Dropped") : s9DropFolder;
        if (! folder.createDirectory())
            return answer (false, "Could not write to " + folder.getFullPathName());
        auto file = folder.getChildFile (name);
        juce::MemoryBlock there;
        const bool same = file.existsAsFile() && file.loadFileAsData (there)
                          && there.matches (bytes.getData(), bytes.getDataSize());
        if (! same)
        {
            file = folder.getNonexistentChildFile (file.getFileNameWithoutExtension(), file.getFileExtension(), true);
            if (! file.replaceWithData (bytes.getData(), bytes.getDataSize()))
                return answer (false, "Could not write to " + folder.getFullPathName());
        }
        auto* load = new juce::DynamicObject();
        load->setProperty ("pad", pad);
        load->setProperty ("path", file.getFullPathName());
        const auto r = s9Load (juce::var (load));
        if (! (bool) r["ok"] && ! same)
            file.deleteFile();                                  // not a sound: nothing is left behind
        changed();
        return r;
    }

    // ---- disks --------------------------------------------------------------------
    if (cmd == "s9Browse")
    {
        const auto path = a.getProperty ("disk", "").toString();
        const auto filter = a.getProperty ("filter", "").toString().trim();
        juce::Array<juce::var> rows;
        auto* o = new juce::DynamicObject();
        juce::var result (o);
        o->setProperty ("ok", true);

        const Sector9Processor::Mounted* disk = nullptr;
        for (const auto& m : engine.mounted())
            if (m.file.getFullPathName() == path)
                disk = &m;

        int total = 0;
        if (disk == nullptr)
        {
            for (const auto& m : engine.mounted())
            {
                if (filter.isNotEmpty() && ! m.file.getFileName().containsIgnoreCase (filter))
                    continue;
                auto* r = new juce::DynamicObject();
                r->setProperty ("kind", "disk");
                r->setProperty ("id", m.file.getFullPathName());
                r->setProperty ("name", m.file.getFileName());
                r->setProperty ("info", juce::String (disk::familyOf (*m.image)) + juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 "))
                                            + juce::String ((int) m.image->programs.size()) + "P "
                                            + juce::String ((int) m.image->samples.size()) + "S");
                rows.add (juce::var (r));
                ++total;
            }
        }
        else
        {
            constexpr int kMostRows = 500;    // the filter finds the rest
            auto add = [&] (const char* kind, const juce::String& id, const juce::String& name, const juce::String& info, const juce::String& folder)
            {
                if (filter.isNotEmpty() && ! name.containsIgnoreCase (filter) && ! folder.containsIgnoreCase (filter))
                    return;
                if (++total > kMostRows)
                    return;
                auto* r = new juce::DynamicObject();
                r->setProperty ("kind", kind);
                r->setProperty ("id", id);
                r->setProperty ("name", name);
                r->setProperty ("info", info);
                r->setProperty ("folder", folder);
                rows.add (juce::var (r));
            };
            const auto show = a.getProperty ("show", "").toString();      // "samples" or "programs" only, else both
            if (show != "samples")
                for (const auto& p : disk->image->programs)
                    add ("program", p.id, p.name, juce::String ((int) p.zones.size()) + "Z", p.folder);
            if (show != "programs")
                for (const auto& s : disk->image->samples)
                    add ("sample", s.id, s.name, noteText (s.root) + (s.loopStart >= 0 ? " LP " : " ") + juce::String (s.rate / 1000.0, 1) + "k", s.folder);
            o->setProperty ("disk", disk->file.getFullPathName());
            o->setProperty ("name", disk->file.getFileName());
            o->setProperty ("programs", (int) disk->image->programs.size());
            o->setProperty ("samples", (int) disk->image->samples.size());
        }
        o->setProperty ("rows", rows);
        o->setProperty ("total", total);
        o->setProperty ("mounting", engine.mounting());
        return result;
    }
    if (cmd == "s9Audition" || cmd == "s9LoadFolder")
    {
        for (const auto& m : engine.mounted())
            if (m.file.getFullPathName() == a.getProperty ("disk", "").toString())
                if (const auto* info = m.image->find (a.getProperty ("sample", "").toString()))
                {
                    if (cmd == "s9Audition") { engine.audition (*m.image, *info); return answer (true); }
                    const int n = engine.loadFolderFromDisk (*m.image, info->folder, 0);
                    if (! merged && n > 0 && getPadSource() == kSrcMpc) setPadSource (kSrcSmart);      // as one loaded sample does
                    changed();
                    return answer (n > 0, juce::String (n) + " sample(s) from " + info->folder + " on the pads");
                }
        return answer (false, "Sample not found on the disk");
    }

    return answer (false, "Unknown command " + cmd);
}
