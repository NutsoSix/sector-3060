#include "LiveImage.h"
#include "PluginProcessor.h"
#include "dsp/AbletonLive.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <map>

namespace mpc
{
namespace
{
using namespace live;

/* A sample as one zone plays it: a file, the part of it, its loop. */
struct Cut
{
    int    ref = 0;
    double rate = 44100.0;
    juce::int64 start = 0, end = 0, length = 0;   // frames; length = the whole file (Live's DefaultDuration)
    int    loopStart = -1, loopEnd = -1, loopType = 0;
    bool   reverse = false;
    juce::String name, folder;
};

struct PendingZone
{
    Cut cut;
    disk::Zone zone;
};

struct Range { int kLo = 0, kHi = 127, vLo = 1, vHi = 127; float gainDb = 0.0f, pan = 0.0f; };

class AbletonImage final : public disk::Image
{
public:
    std::vector<juce::File> files;      // by Cut::ref
    std::vector<Cut> cuts;              // by SampleInfo::index

    bool load (const disk::SampleInfo& s, juce::AudioBuffer<float>& out, juce::String& error) const override
    {
        if (s.index < 0 || s.index >= (int) cuts.size())
        {
            error = "no such sample";
            return false;
        }
        const auto& c = cuts[(size_t) s.index];
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (files[(size_t) c.ref]));
        if (reader == nullptr)
        {
            error = "could not read " + files[(size_t) c.ref].getFileName();
            return false;
        }
        const auto from = juce::jlimit ((juce::int64) 0, reader->lengthInSamples, c.start);
        const auto to = juce::jlimit (from, reader->lengthInSamples, c.end);
        const int n = (int) juce::jmax ((juce::int64) 1, to - from);
        const int ch = juce::jlimit (1, 2, (int) reader->numChannels);
        out.setSize (ch, n);
        out.clear();
        reader->read (&out, 0, n, from, true, ch > 1);
        return true;
    }

    // Mono 16-bit (checksums, anything that wants words).
    bool pcm (const disk::SampleInfo& s, std::vector<juce::int16>& out, juce::String& error) const override
    {
        juce::AudioBuffer<float> b;
        if (! load (s, b, error))
            return false;
        out.resize ((size_t) b.getNumSamples());
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            float v = 0.0f;
            for (int c = 0; c < b.getNumChannels(); ++c)
                v += b.getSample (c, i);
            v /= (float) b.getNumChannels();
            out[(size_t) i] = (juce::int16) juce::jlimit (-32768, 32767, (int) std::lround (v * 32767.0f));
        }
        return true;
    }
};

juce::String stripExt (juce::String n)
{
    for (auto* ext : { ".wav", ".aif", ".aiff", ".flac", ".ogg", ".mp3" })
        if (n.endsWithIgnoreCase (ext))
            return n.dropLastCharacters ((int) std::strlen (ext));
    return n;
}

float levelOf (float db)
{
    return juce::jlimit (0.0f, disk::maxZoneLevel, juce::Decibels::decibelsToGain (db, -96.0f));
}

class Builder
{
public:
    std::vector<AbletonSampleRef> refs;
    std::map<juce::String, int> refIndex;

    int refFor (const juce::XmlElement& sampleRef)
    {
        auto r = detail::readSampleRef (sampleRef);
        const auto key = r.path + "|" + r.relativePath + "|" + r.name;
        if (auto it = refIndex.find (key); it != refIndex.end())
            return it->second;
        refs.push_back (r);
        return refIndex[key] = (int) refs.size() - 1;
    }

    /* Every zone of one sampler device, inside `range` (rack chain zones). */
    std::vector<PendingZone> zonesOf (const juce::XmlElement& dev, const Range& range, const juce::String& folder)
    {
        std::vector<PendingZone> out;

        if (dev.hasTagName ("DrumCell"))
        {
            const juce::XmlElement* ref = child (&dev, "UserSample/Value/SampleRef");
            if (ref == nullptr)
                ref = detail::findFirst (dev, "SampleRef");
            if (ref == nullptr)
                return out;
            PendingZone z;
            z.cut.ref = refFor (*ref);
            z.cut.rate = num (ref, "DefaultSampleRate", 44100.0);
            z.cut.length = (juce::int64) num (ref, "DefaultDuration", 0.0);
            const double a = juce::jlimit (0.0, 1.0, num (&dev, "Voice_PlaybackStart", 0.0));
            const double b = juce::jlimit (a, 1.0, a + num (&dev, "Voice_PlaybackLength", 1.0));
            z.cut.start = (juce::int64) (a * (double) z.cut.length);
            z.cut.end = z.cut.length > 0 ? (juce::int64) (b * (double) z.cut.length) : -1;
            z.cut.name = stripExt (refs[(size_t) z.cut.ref].name);
            z.cut.folder = folder;
            z.zone.loKey = range.kLo; z.zone.hiKey = range.kHi;
            z.zone.loVel = range.vLo; z.zone.hiVel = range.vHi;
            z.zone.root = 60;
            z.zone.tune = num (&dev, "Voice_Transpose", 0.0) + num (&dev, "Voice_Detune", 0.0) / 100.0;
            z.zone.level = levelOf ((float) num (&dev, "Volume", 0.0) + linearToDb (num (&dev, "Voice_Gain", 1.0)) + range.gainDb);
            z.zone.pan = juce::jlimit (-1.0f, 1.0f, (float) num (&dev, "Pan", 0.0) + range.pan);
            z.zone.playMode = 4;     // a drum hit plays to its end
            out.push_back (z);
            return out;
        }

        const auto parts = partsOf (dev);
        if (parts.empty())
            return out;

        const bool simpler = dev.hasTagName ("OriginalSimpler");
        const int mode = (int) num (&dev, "Globals/PlaybackMode", 0.0);   // Simpler: 0 classic, 1 one-shot, 2 slice
        const int selector = (int) num (&dev, "Player/SampleSelector", 0.0);
        const double devTune = num (&dev, "Pitch/TransposeKey", 0.0) + num (&dev, "Pitch/TransposeFine", 0.0) / 100.0;
        const float devDb = (float) num (&dev, "VolumeAndPan/Volume", 0.0) + range.gainDb;
        const float devPan = (float) num (&dev, "VolumeAndPan/Panorama", 0.0) + range.pan;
        const bool reverse = flag (&dev, "Player/Reverse", false);

        disk::Zone base;
        if (! (simpler && mode == 1))
        {
            base.envAttack = (float) num (&dev, "VolumeAndPan/Envelope/AttackTime", 0.1) / 1000.0f;
            base.envDecay = (float) num (&dev, "VolumeAndPan/Envelope/DecayTime", 600.0) / 1000.0f;
            base.envSustain = (float) juce::jlimit (0.0, 1.0, num (&dev, "VolumeAndPan/Envelope/SustainLevel", 1.0));
            base.envRelease = (float) num (&dev, "VolumeAndPan/Envelope/ReleaseTime", 50.0) / 1000.0f;
        }
        else
            base.playMode = 4;     // Simpler one-shot

        auto partZone = [&] (const juce::XmlElement& p, PendingZone& z) -> bool
        {
            auto* ref = p.getChildByName ("SampleRef");
            if (ref == nullptr)
                return false;
            z.zone = base;
            z.cut.ref = refFor (*ref);
            z.cut.rate = num (ref, "DefaultSampleRate", 44100.0);
            z.cut.length = (juce::int64) num (ref, "DefaultDuration", 0.0);
            z.cut.start = (juce::int64) num (&p, "SampleStart", 0.0);
            z.cut.end = z.cut.length > 0 ? (juce::int64) num (&p, "SampleEnd", (double) z.cut.length - 1.0) + 1 : -1;
            z.cut.reverse = reverse;
            z.cut.name = stripExt (text (&p, "Name"));
            if (z.cut.name.isEmpty())
                z.cut.name = stripExt (refs[(size_t) z.cut.ref].name);
            z.cut.folder = folder;
            z.zone.root = (int) num (&p, "RootKey", 60.0);
            z.zone.tune = devTune + num (&p, "Detune", 0.0) / 100.0;
            z.zone.level = levelOf (devDb + linearToDb (num (&p, "Volume", 1.0)));
            z.zone.pan = juce::jlimit (-1.0f, 1.0f, devPan + (float) num (&p, "Panorama", 0.0));
            return true;
        };

        if (simpler && mode == 2)
        {
            // Slices from C1 up, one key each, played to the end.
            PendingZone whole;
            if (! partZone (*parts.front(), whole) || whole.cut.length <= 0)
                return out;
            const double len = (double) whole.cut.length;
            const auto cuts = slicePoints (*parts.front(), whole.cut.rate, len);
            std::vector<juce::int64> edges;
            for (double c : cuts)
                if (auto f = (juce::int64) (c * len); f >= whole.cut.start && f < whole.cut.end)
                    edges.push_back (f);
            if (edges.empty() || edges.front() > whole.cut.start)
                edges.insert (edges.begin(), whole.cut.start);
            edges.push_back (whole.cut.end);
            for (size_t i = 0; i + 1 < edges.size() && 36 + (int) i <= 127; ++i)
            {
                if (edges[i + 1] - edges[i] < 16)
                    continue;
                auto z = whole;
                z.cut.start = edges[i];
                z.cut.end = edges[i + 1];
                z.cut.name = whole.cut.name.substring (0, 20) + " " + juce::String ((int) i + 1);
                const int key = 36 + (int) i;
                z.zone.loKey = z.zone.hiKey = z.zone.root = key;
                z.zone.tune = devTune;
                z.zone.playMode = 4;
                z.zone.envAttack = -1.0f;
                if (key >= range.kLo && key <= range.kHi)
                    out.push_back (z);
            }
            return out;
        }

        for (auto* p : parts)
        {
            // Only the zones the sample selector reaches play (Live's Selector kits).
            if (child (p, "SelectorRange") != nullptr)
            {
                const int sLo = (int) num (p, "SelectorRange/Min", 0.0), sHi = (int) num (p, "SelectorRange/Max", 127.0);
                if (selector < sLo || selector > sHi)
                    continue;
            }
            if (flag (p, "IsActive", true) == false)
                continue;

            PendingZone z;
            if (! partZone (*p, z))
                continue;

            z.zone.loKey = juce::jmax (range.kLo, (int) num (p, "KeyRange/Min", 0.0));
            z.zone.hiKey = juce::jmin (range.kHi, (int) num (p, "KeyRange/Max", 127.0));
            z.zone.loVel = juce::jmax (range.vLo, (int) num (p, "VelocityRange/Min", 1.0));
            z.zone.hiVel = juce::jmin (range.vHi, (int) num (p, "VelocityRange/Max", 127.0));
            if (z.zone.loKey > z.zone.hiKey || z.zone.loVel > z.zone.hiVel)
                continue;

            if (simpler)
            {
                // Simpler's loop: the last LoopLength of the region, when LOOP is on.
                if (mode == 0 && flag (&dev, "Player/LoopModulators/LoopOn", false))
                {
                    const double frac = juce::jlimit (0.0, 1.0, num (&dev, "Player/LoopModulators/LoopLength", 1.0));
                    const auto span = z.cut.end - z.cut.start;
                    z.cut.loopEnd = (int) span - 1;
                    z.cut.loopStart = (int) juce::jlimit ((juce::int64) 0, span - 2, span - (juce::int64) (frac * (double) span));
                }
            }
            else if (const int loopMode = (int) num (p, "SustainLoop/Mode", 0.0); loopMode == 1 || loopMode == 2)
            {
                const auto ls = (juce::int64) num (p, "SustainLoop/Start", 0.0) - z.cut.start;
                const auto le = (juce::int64) num (p, "SustainLoop/End", 0.0) - z.cut.start;
                if (ls >= 0 && le > ls && z.cut.start + le <= z.cut.end)
                {
                    z.cut.loopStart = (int) ls;
                    z.cut.loopEnd = (int) le - 1;
                    z.cut.loopType = loopMode == 2 ? 1 : 0;
                }
            }
            out.push_back (z);
        }
        return out;
    }

    /* Everything a rack / chain plays. Drum racks are kits of their own (`kits`). */
    void walk (const juce::XmlElement& e, Range range, const juce::String& folder,
               std::vector<PendingZone>& out, std::vector<const juce::XmlElement*>& kits)
    {
        if (e.hasTagName ("FreezeSequencer") || e.hasTagName ("ArrangerAutomation") || e.hasTagName ("ClipSlotList")
            || e.hasTagName ("MainSequencer"))
            return;
        if (isDrumRack (e))
        {
            kits.push_back (&e);
            return;
        }
        if (isSamplerDevice (e))
        {
            auto z = zonesOf (e, range, folder);
            out.insert (out.end(), z.begin(), z.end());
            return;
        }
        if (e.hasTagName ("InstrumentBranchPreset") || e.hasTagName ("InstrumentBranch"))
        {
            const juce::XmlElement* zs = e.getChildByName ("ZoneSettings");
            if (zs == nullptr)
                zs = e.getChildByName ("BranchInfo");
            if (zs != nullptr)
            {
                range.kLo = juce::jmax (range.kLo, (int) num (zs, "KeyRange/Min", 0.0));
                range.kHi = juce::jmin (range.kHi, (int) num (zs, "KeyRange/Max", 127.0));
                range.vLo = juce::jmax (range.vLo, (int) num (zs, "VelocityRange/Min", 1.0));
                range.vHi = juce::jmin (range.vHi, (int) num (zs, "VelocityRange/Max", 127.0));
                if (range.kLo > range.kHi || range.vLo > range.vHi)
                    return;
            }
            mixerOf (e, range);
        }
        for (auto* c : e.getChildIterator())
            walk (*c, range, folder, out, kits);
    }

    // A Drum Rack: the device with its pads (.als), or the preset that holds them (.adg).
    static bool isDrumRack (const juce::XmlElement& e)
    {
        if (e.hasTagName ("DrumGroupDevice"))
            return e.getChildByName ("Branches") != nullptr;
        if (e.hasTagName ("GroupDevicePreset"))
            if (auto* d = e.getChildByName ("Device"))
                return d->getChildByName ("DrumGroupDevice") != nullptr;
        return false;
    }

    static std::vector<const juce::XmlElement*> padsOf (const juce::XmlElement& rack)
    {
        if (rack.hasTagName ("DrumGroupDevice"))
            return drumBranches (rack);
        std::vector<const juce::XmlElement*> out;
        if (auto* bp = rack.getChildByName ("BranchPresets"))
            for (auto* b : bp->getChildWithTagNameIterator ("DrumBranchPreset"))
                out.push_back (b);
        return out;
    }

    static void mixerOf (const juce::XmlElement& branch, Range& range)
    {
        const juce::XmlElement* mixer = nullptr;
        if (auto* mp = branch.getChildByName ("MixerPreset"))
            mixer = detail::findFirst (*mp, "AudioBranchMixerDevice");
        if (mixer == nullptr)
            mixer = branch.getChildByName ("MixerDevice");
        if (mixer != nullptr)
        {
            range.gainDb += linearToDb (num (mixer, "Volume", 1.0));
            range.pan = juce::jlimit (-1.0f, 1.0f, range.pan + (float) num (mixer, "Panorama", 0.0));
        }
    }

    static juce::String branchName (const juce::XmlElement& b)
    {
        for (auto* path : { "Name", "Name/EffectiveName", "Name/UserName" })
            if (auto n = text (&b, path); n.isNotEmpty())
                return n;
        return {};
    }

    struct Prog { juce::String name; std::vector<PendingZone> zones; bool kit = false; };
    std::vector<Prog> progs;

    void addKit (const juce::XmlElement& rack, const juce::String& name)
    {
        Prog kit;
        kit.kit = true;
        kit.name = "KIT " + name;
        std::vector<Prog> multis;

        for (auto* b : padsOf (rack))
        {
            const juce::XmlElement* zs = b->getChildByName ("ZoneSettings");
            if (zs == nullptr)
                zs = b->getChildByName ("BranchInfo");
            const int stored = (int) num (zs, "ReceivingNote", -1.0);
            if (stored < 0 || stored > 128)
                continue;
            const int note = 128 - stored;
            const int sending = (int) num (zs, "SendingNote", 60.0);

            Range r;
            mixerOf (*b, r);
            auto padName = branchName (*b);

            std::vector<const juce::XmlElement*> samplers;
            collectSamplers (*b, samplers);
            std::vector<PendingZone> padZones;
            for (auto* s : samplers)
            {
                auto z = zonesOf (*s, r, padName.isNotEmpty() ? padName : name);
                padZones.insert (padZones.end(), z.begin(), z.end());
            }
            if (padZones.empty())
                continue;
            if (padName.isEmpty())
                padName = padZones.front().cut.name;

            // On the kit: the zones its chain's note reaches, on the pad's own key.
            for (auto z : padZones)
            {
                if (sending < z.zone.loKey || sending > z.zone.hiKey)
                    continue;
                if (z.zone.root >= 0)
                    z.zone.tune += (double) (sending - z.zone.root);
                z.zone.loKey = z.zone.hiKey = z.zone.root = note;
                z.cut.folder = padName;
                kit.zones.push_back (z);
            }

            // A multi-sample pad is also a program of its own, keymapped as Live plays it.
            if (padZones.size() > 1)
                multis.push_back ({ padName, padZones, false });
        }
        if (! kit.zones.empty())
            progs.push_back (kit);
        for (auto& m : multis)
            progs.push_back (m);
    }

    void addInstrument (const juce::XmlElement& root, const juce::String& name)
    {
        std::vector<PendingZone> zones;
        std::vector<const juce::XmlElement*> kits;
        walk (root, {}, name, zones, kits);
        for (auto* k : kits)
            addKit (*k, name);
        if (! zones.empty())
            progs.push_back ({ name, zones, false });
    }
};
} // namespace

bool isAbletonDeviceFile (const juce::File& f)
{
    for (auto* ext : { ".adg", ".adv", ".als", ".alc" })
        if (f.hasFileExtension (ext))
            return true;
    return false;
}

std::unique_ptr<disk::Image> openAbletonText (const juce::String& xmlText, const juce::String& label,
                                              const juce::File& folder, juce::String& error)
{
    const auto xml = juce::XmlDocument::parse (xmlText);
    if (xml == nullptr)
    {
        error = "not an Ableton Live file this version can read";
        return nullptr;
    }

    Builder b;
    if (auto* set = xml->getChildByName ("LiveSet"))
    {
        // One program per MIDI track (a Drum Rack on it: a KIT).
        int n = 0;
        if (auto* tracks = set->getChildByName ("Tracks"))
            for (auto* t : tracks->getChildIterator())
            {
                ++n;
                if (! t->hasTagName ("MidiTrack"))
                    continue;
                auto name = text (t, "Name/EffectiveName");
                if (name.isEmpty())
                    name = text (t, "Name/UserName");
                if (name.isEmpty())
                    name = "TRACK " + juce::String (n);
                if (auto* chain = t->getChildByName ("DeviceChain"))
                    b.addInstrument (*chain, name);
            }
    }
    else
        b.addInstrument (*xml, label);

    if (b.progs.empty())
    {
        error = "no Simpler, Sampler or Drum Sampler with samples in " + label;
        return nullptr;
    }

    // The samples, wherever Live keeps them.
    juce::Array<juce::File> roots;
    if (folder.isDirectory())
    {
        roots.add (folder);
        if (folder.getParentDirectory().isDirectory())
            roots.add (folder.getParentDirectory());
    }
    const auto files = MPC3060AudioProcessor::resolveAbletonRefs (b.refs, roots);

    auto img = std::make_unique<AbletonImage>();
    img->format = "Ableton Live";
    img->label = label;
    img->files = files;

    std::map<juce::String, int> sampleOf;
    int missing = 0;
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::map<int, std::pair<double, juce::int64>> header;   // ref -> rate, length when Live did not say

    auto sampleFor = [&] (Cut c) -> juce::String
    {
        const auto& file = files[(size_t) c.ref];
        if (! file.existsAsFile())
            return {};
        if (c.length <= 0 || c.end <= 0)
        {
            auto it = header.find (c.ref);
            if (it == header.end())
            {
                std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (file));
                it = header.emplace (c.ref, r != nullptr ? std::make_pair (r->sampleRate, r->lengthInSamples)
                                                          : std::make_pair (0.0, (juce::int64) 0)).first;
            }
            if (it->second.second <= 0)
                return {};
            c.rate = it->second.first;
            c.length = it->second.second;
            if (c.end <= 0)
                c.end = c.length;
        }
        c.end = juce::jlimit (c.start + 1, juce::jmax (c.start + 1, c.length), c.end);
        const auto key = juce::String (c.ref) + ":" + juce::String (c.start) + ":" + juce::String (c.end) + ":"
                       + juce::String (c.loopStart) + ":" + juce::String (c.loopEnd) + ":" + juce::String (c.loopType)
                       + (c.reverse ? "r" : "");
        if (auto it = sampleOf.find (key); it != sampleOf.end())
            return img->samples[(size_t) it->second].id;

        disk::SampleInfo s;
        s.index = (int) img->cuts.size();
        s.id = "s" + juce::String (s.index + 1);
        s.folder = c.folder;
        s.name = c.name;
        s.rate = c.rate > 1000.0 ? c.rate : 44100.0;
        s.frames = (int) (c.end - c.start);
        s.loopStart = c.loopStart;
        s.loopEnd = c.loopEnd >= s.frames ? s.frames - 1 : c.loopEnd;
        s.loopType = c.loopType;
        s.reverse = c.reverse;
        img->cuts.push_back (c);
        img->samples.push_back (s);
        sampleOf[key] = (int) img->samples.size() - 1;
        return s.id;
    };

    for (auto& p : b.progs)
    {
        disk::Program prog;
        prog.id = "p" + juce::String ((int) img->programs.size() + 1);
        prog.name = p.name.toUpperCase().substring (0, 40);
        prog.folder = p.kit ? "DRUM RACKS" : "INSTRUMENTS";
        for (auto& z : p.zones)
        {
            const auto id = sampleFor (z.cut);
            if (id.isEmpty())
            {
                ++missing;
                continue;
            }
            auto zone = z.zone;
            zone.sampleId = id;
            zone.loKey = juce::jlimit (0, 127, zone.loKey);
            zone.hiKey = juce::jlimit (zone.loKey, 127, zone.hiKey);
            zone.loVel = juce::jlimit (1, 127, zone.loVel);
            zone.hiVel = juce::jlimit (zone.loVel, 127, zone.hiVel);
            zone.tune = juce::jlimit (-96.0, 96.0, zone.tune);
            prog.zones.push_back (zone);
        }
        if (! prog.zones.empty())
        {
            prog.note = juce::String ((int) prog.zones.size()) + " zones";
            img->programs.push_back (prog);
        }
    }

    if (img->programs.empty())
    {
        error = "the samples of " + label + " were not found (" + juce::String (missing) + " missing)";
        return nullptr;
    }
    if (missing > 0)
        img->notes.add (juce::String (missing) + " zone(s) skipped: sample not found");
    return img;
}

std::unique_ptr<disk::Image> openAbletonAsDisk (const juce::File& file, juce::String& error)
{
    juce::MemoryBlock data;
    if (! file.loadFileAsData (data) || data.getSize() < 4)
    {
        error = "could not read the file";
        return nullptr;
    }
    const auto* b = (const juce::uint8*) data.getData();
    if (b[0] == 0xAB && b[1] == 0x1E)
    {
        error = file.getFileName() + " is in Live 12's new binary format: resave it from Live";
        return nullptr;
    }
    auto img = openAbletonText (decompressAbletonData (data.getData(), data.getSize()),
                                file.getFileNameWithoutExtension(), file.getParentDirectory(), error);
    if (img != nullptr)
        img->source = file;
    return img;
}
} // namespace mpc
