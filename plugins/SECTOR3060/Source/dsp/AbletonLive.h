#pragma once

#include "AbletonPreset.h"

#include <algorithm>
#include <cstring>
#include <cmath>
#include <map>
#include <vector>

namespace mpc
{
/* =============================================================================
   Ableton Live documents (v1.6.0 "Live Exchange")

   Reads every Live file a drum producer drops on the plugin. All of them are
   gzip-compressed XML with an <Ableton> root:

     .adg  rack preset      Drum Rack (pads by receiving note, names, choke
                            groups, levels), Instrument Rack
     .adv  device preset    Simpler (one sample, or its slices), Sampler
                            (every zone), Drum Sampler
     .alc  clip             a one-track Live Set: the MIDI notes (and the
                            track's instrument) or an audio clip
     .als  Live Set         every track: drum racks, samplers, MIDI clips,
                            audio clips, tempo
     .agr  groove           note timings, read back as an MPC swing %

   Checked against the files Live 12 ships (Core Library): Drum Racks with
   Simpler and Drum Sampler pads, nested racks, MIDI clips, demo sets.

   What a pad takes from Live: sample, start / end, transpose + fine + the
   chain's note offset, level (device + chain), pan, reverse, choke group,
   name. Effects, filters, envelopes and velocity layers are not taken: the
   MPC 3060 voice and bus do that part.
   ============================================================================= */

struct LiveSample
{
    AbletonSampleRef ref;
    juce::String     name;
    int     note = -1;            // MIDI note the pad answers (Drum Rack), -1 = none
    double  start = 0.0;          // 0 … 1 of the file
    double  end = 1.0;
    float   semis = 0.0f;
    float   gainDb = 0.0f;        // absolute Live level; normalised per kit later
    float   pan = 0.0f;           // -1 … 1
    bool    reverse = false;
    int     choke = 0;            // 0 none, 1 … 16
    bool    slice = false;        // one of several slices of the same file
    int     zones = 1;            // zones of the pad's instrument (> 1: a multi-sample; S-9 plays them all)

    // v1.5.0: the device's amp envelope in seconds (envAttack < 0: none, e.g. Simpler one-shot).
    float   envAttack = -1.0f, envHold = 0.0f, envDecay = 0.0f, envSustain = 1.0f, envRelease = 0.0f;
};

struct LiveKit
{
    juce::String            name;
    bool                    drumRack = false;
    std::vector<LiveSample> pads;
};

struct LiveNote
{
    double beat = 0.0;            // quarter notes from the clip start
    double length = 0.25;
    int    key = 36;
    int    velocity = 100;
    float  probability = 1.0f;
};

struct LiveClip
{
    juce::String          name;
    juce::String          trackName;
    int                   kitIndex = -1;   // the kit on the clip's track, -1 none
    double                lengthBeats = 4.0;
    double                position = 0.0;  // arrangement time (sorting)
    int                   num = 4, den = 4;
    std::vector<LiveNote> notes;
};

struct LiveDocument
{
    enum Kind { Unknown, Preset, Set, Groove };

    Kind                  kind = Unknown;
    double                tempo = 0.0;      // 0 = not stored
    std::vector<LiveKit>  kits;             // drum racks first
    std::vector<LiveClip> clips;            // MIDI clips (drum tracks first)

    // Groove (.agr)
    float                 swing = 0.0f;     // 50 … 75, 0 = not a swing groove
    int                   swingGrid = 1;    // 0 eighths, 1 sixteenths
    float                 timingAmount = 100.0f;
    juce::String          grooveName;

    int samplePadCount() const
    {
        int n = 0;
        for (const auto& k : kits)
            n += (int) k.pads.size();
        return n;
    }
};

namespace live
{
using detail::findFirst;
using detail::findAll;

inline const juce::XmlElement* child (const juce::XmlElement* e, const char* path)
{
    /* "A/B/C": direct children only. */
    auto parts = juce::StringArray::fromTokens (path, "/", {});
    for (const auto& p : parts)
    {
        if (e == nullptr)
            return nullptr;
        e = e->getChildByName (p);
    }
    return e;
}

inline double num (const juce::XmlElement* e, double fallback)
{
    if (e == nullptr)
        return fallback;

    // <X Value=".."/> or <X><Manual Value=".."/></X>
    if (e->hasAttribute ("Value"))
        return e->getDoubleAttribute ("Value", fallback);

    if (auto* m = e->getChildByName ("Manual"))
        return m->getDoubleAttribute ("Value", fallback);

    return fallback;
}

inline double num (const juce::XmlElement* root, const char* path, double fallback)
{
    return num (child (root, path), fallback);
}

inline bool flag (const juce::XmlElement* root, const char* path, bool fallback)
{
    auto* e = child (root, path);
    if (e == nullptr)
        return fallback;
    if (! e->hasAttribute ("Value"))
        if (auto* m = e->getChildByName ("Manual"))
            e = m;
    return e->getStringAttribute ("Value", fallback ? "true" : "false").equalsIgnoreCase ("true");
}

inline juce::String text (const juce::XmlElement* root, const char* path)
{
    auto* e = child (root, path);
    return e != nullptr ? e->getStringAttribute ("Value") : juce::String();
}

inline float linearToDb (double g)
{
    return g > 1.0e-6 ? (float) (20.0 * std::log10 (g)) : -60.0f;
}

inline bool isSamplerDevice (const juce::XmlElement& e)
{
    return e.hasTagName ("OriginalSimpler") || e.hasTagName ("MultiSampler")
        || e.hasTagName ("DrumCell");
}

/* First sampler device inside `root` in document order (depth first). */
inline const juce::XmlElement* firstSampler (const juce::XmlElement& root)
{
    if (isSamplerDevice (root))
        return &root;

    for (auto* c : root.getChildIterator())
        if (auto* s = firstSampler (*c))
            return s;

    return nullptr;
}

inline bool refUsable (const AbletonSampleRef& r)
{
    return r.path.isNotEmpty() || r.relativePath.isNotEmpty() || r.name.isNotEmpty();
}

/* One MultiSamplePart of a Simpler / Sampler. */
inline LiveSample readPart (const juce::XmlElement& device, const juce::XmlElement& part)
{
    LiveSample s;

    if (auto* ref = part.getChildByName ("SampleRef"))
    {
        s.ref = detail::readSampleRef (*ref);

        const double frames = num (ref, "DefaultDuration", 0.0);
        if (frames > 1.0)
        {
            const double a = num (&part, "SampleStart", 0.0);
            const double b = num (&part, "SampleEnd", frames - 1.0);
            s.start = juce::jlimit (0.0, 1.0, a / frames);
            s.end = juce::jlimit (s.start, 1.0, (b + 1.0) / frames);
        }
    }

    s.name = text (&part, "Name");
    for (auto* ext : { ".wav", ".aif", ".aiff", ".flac", ".ogg", ".mp3" })
        if (s.name.endsWithIgnoreCase (ext))
            s.name = s.name.dropLastCharacters ((int) std::strlen (ext));
    s.semis = (float) (num (&device, "Pitch/TransposeKey", 0.0)
                       + num (&device, "Pitch/TransposeFine", 0.0) / 100.0
                       + num (&part, "Detune", 0.0) / 100.0);
    s.gainDb = (float) num (&device, "VolumeAndPan/Volume", 0.0) + linearToDb (num (&part, "Volume", 1.0));
    s.pan = (float) juce::jlimit (-1.0, 1.0, num (&device, "VolumeAndPan/Panorama", 0.0) + num (&part, "Panorama", 0.0));
    s.reverse = flag (&device, "Player/Reverse", false);

    // Amp envelope (ms in the file), as SECTOR 3060's S-9 side reads it. A Simpler in one-shot mode has
    // none: its sound plays to the end whatever the envelope says.
    if (! (device.hasTagName ("OriginalSimpler") && (int) num (&device, "Globals/PlaybackMode", 0.0) == 1))
    {
        s.envAttack = (float) num (&device, "VolumeAndPan/Envelope/AttackTime", 0.1) / 1000.0f;
        s.envDecay = (float) num (&device, "VolumeAndPan/Envelope/DecayTime", 600.0) / 1000.0f;
        s.envSustain = (float) juce::jlimit (0.0, 1.0, num (&device, "VolumeAndPan/Envelope/SustainLevel", 1.0));
        s.envRelease = (float) num (&device, "VolumeAndPan/Envelope/ReleaseTime", 50.0) / 1000.0f;
    }
    return s;
}

inline std::vector<const juce::XmlElement*> partsOf (const juce::XmlElement& device)
{
    std::vector<const juce::XmlElement*> parts;
    if (auto* list = child (&device, "Player/MultiSampleMap/SampleParts"))
        for (auto* p : list->getChildWithTagNameIterator ("MultiSamplePart"))
            parts.push_back (p);
    return parts;
}

/* Simpler in SLICE mode: the slice points of its current slicing style. */
inline std::vector<double> slicePoints (const juce::XmlElement& part, double sampleRate, double frames)
{
    std::vector<double> times;
    const int style = (int) num (&part, "SlicingStyle", 0.0);
    const char* list = style == 1 ? "BeatSlicePoints" : style == 2 ? "RegionSlicePoints"
                     : style == 3 ? "ManualSlicePoints" : "SlicePoints";

    std::vector<std::pair<double, double>> pts;   // time, energy
    if (auto* l = part.getChildByName (list))
        for (auto* p : l->getChildIterator())
            pts.push_back ({ p->getDoubleAttribute ("TimeInSeconds", -1.0),
                             p->getDoubleAttribute ("NormalizedEnergy", 1.0) });

    // More than 64: keep the strongest onsets (Live hides weak ones too).
    if (pts.size() > 64)
    {
        std::sort (pts.begin(), pts.end(), [] (auto& a, auto& b) { return a.second > b.second; });
        pts.resize (64);
    }

    for (const auto& p : pts)
        if (p.first >= 0.0 && sampleRate > 0.0 && frames > 1.0)
            times.push_back (juce::jlimit (0.0, 1.0, p.first * sampleRate / frames));

    std::sort (times.begin(), times.end());
    times.erase (std::unique (times.begin(), times.end(),
                              [] (double a, double b) { return std::abs (a - b) < 1.0e-6; }), times.end());
    return times;
}

/* Every pad a sampler device gives. A Simpler in slice mode gives one pad
   per slice; a Sampler one pad per zone. */
inline std::vector<LiveSample> readSampler (const juce::XmlElement& device)
{
    std::vector<LiveSample> out;

    if (device.hasTagName ("DrumCell"))
    {
        LiveSample s;
        if (auto* ref = child (&device, "UserSample/Value/SampleRef"))
            s.ref = detail::readSampleRef (*ref);
        else if (auto* any = findFirst (device, "SampleRef"))
            s.ref = detail::readSampleRef (*any);

        s.start = juce::jlimit (0.0, 1.0, num (&device, "Voice_PlaybackStart", 0.0));
        s.end = juce::jlimit (s.start, 1.0, s.start + num (&device, "Voice_PlaybackLength", 1.0));
        s.semis = (float) (num (&device, "Voice_Transpose", 0.0) + num (&device, "Voice_Detune", 0.0) / 100.0);
        s.gainDb = (float) num (&device, "Volume", 0.0) + linearToDb (num (&device, "Voice_Gain", 1.0));
        s.pan = (float) juce::jlimit (-1.0, 1.0, num (&device, "Pan", 0.0));
        s.name = s.ref.name.upToLastOccurrenceOf (".", false, false);

        // Drum Sampler's attack / hold / decay (seconds in the file). Mode 0 is taken as a triggered AHD
        // that falls to silence; mode 1 is not read (its meaning is not known from the files).
        if ((int) num (&device, "Voice_Envelope_Mode", 0.0) == 0)
        {
            s.envAttack = (float) juce::jmax (0.0, num (&device, "Voice_Envelope_Attack", 0.0001));
            s.envHold = (float) juce::jmax (0.0, num (&device, "Voice_Envelope_Hold", 0.0));
            s.envDecay = (float) juce::jmax (0.0, num (&device, "Voice_Envelope_Decay", 60.0));
            s.envSustain = 0.0f;
            s.envRelease = 0.005f;
        }
        if (refUsable (s.ref))
            out.push_back (s);
        return out;
    }

    const auto parts = partsOf (device);
    if (parts.empty())
        return out;

    const bool slicing = device.hasTagName ("OriginalSimpler")
                      && (int) num (&device, "Globals/PlaybackMode", 0.0) == 2;

    if (slicing)
    {
        const auto base = readPart (device, *parts.front());
        auto* ref = parts.front()->getChildByName ("SampleRef");
        const auto cuts = slicePoints (*parts.front(), num (ref, "DefaultSampleRate", 44100.0),
                                       num (ref, "DefaultDuration", 0.0));

        std::vector<double> edges;
        for (double c : cuts)
            if (c >= base.start && c < base.end)
                edges.push_back (c);
        if (edges.empty() || edges.front() > base.start + 1.0e-6)
            edges.insert (edges.begin(), base.start);
        edges.push_back (base.end);

        for (size_t i = 0; i + 1 < edges.size() && out.size() < 64; ++i)
        {
            if (edges[i + 1] - edges[i] < 1.0e-5)
                continue;
            auto s = base;
            s.start = edges[i];
            s.end = edges[i + 1];
            s.slice = true;
            s.name = (base.name.isNotEmpty() ? base.name : base.ref.name.upToLastOccurrenceOf (".", false, false))
                         .substring (0, 20) + " " + juce::String ((int) out.size() + 1);
            out.push_back (s);
        }
        return out;
    }

    // Sampler zones low to high; Simpler has one part.
    std::vector<std::pair<int, const juce::XmlElement*>> ordered;
    for (auto* p : parts)
        ordered.push_back ({ (int) num (p, "KeyRange/Min", 0.0), p });
    std::stable_sort (ordered.begin(), ordered.end(), [] (auto& a, auto& b) { return a.first < b.first; });

    for (const auto& [key, p] : ordered)
    {
        auto s = readPart (device, *p);
        if (s.name.isEmpty())
            s.name = s.ref.name.upToLastOccurrenceOf (".", false, false);
        if (refUsable (s.ref))
            out.push_back (s);
        if (out.size() >= 64)
            break;
    }
    return out;
}

/* A Drum Rack's pads. `branches` are DrumBranchPreset (.adg) or DrumBranch
   (.als / .alc) elements. Live stores the receiving note as 128 - note. */
inline LiveKit readDrumRack (const std::vector<const juce::XmlElement*>& branches, const juce::String& name)
{
    LiveKit kit;
    kit.name = name;
    kit.drumRack = true;

    for (const auto* b : branches)
    {
        const juce::XmlElement* zone = b->getChildByName ("ZoneSettings");
        if (zone == nullptr)
            zone = b->getChildByName ("BranchInfo");

        const int stored = (int) num (zone, "ReceivingNote", -1.0);
        const int sending = (int) num (zone, "SendingNote", 60.0);
        const int choke = (int) num (zone, "ChokeGroup", 0.0);

        // The pad's own devices, not the chain mixer.
        const juce::XmlElement* devices = b->getChildByName ("DevicePresets");
        if (devices == nullptr)
            devices = child (b, "DeviceChain");
        if (devices == nullptr)
            continue;

        const auto* sampler = firstSampler (*devices);
        if (sampler == nullptr)
            continue;

        auto pads = readSampler (*sampler);
        if (pads.empty())
            continue;

        auto s = pads.front();     // a sliced Simpler on a pad plays its first slice
        s.slice = false;
        s.zones = (int) pads.size();

        // A Simpler / Sampler follows the note its chain sends (C3 = 60 = no shift). A multi-sample
        // instrument: the zone that note reaches at full velocity, with the active sample selector.
        if (! sampler->hasTagName ("DrumCell"))
        {
            const auto parts = partsOf (*sampler);
            const juce::XmlElement* best = parts.empty() ? nullptr : parts.front();
            const bool slicing = sampler->hasTagName ("OriginalSimpler")
                              && (int) num (sampler, "Globals/PlaybackMode", 0.0) == 2;
            if (! slicing && parts.size() > 1)
            {
                const int selector = (int) num (sampler, "Player/SampleSelector", 0.0);
                int bestVel = -1;
                for (auto* p : parts)
                {
                    if (sending < (int) num (p, "KeyRange/Min", 0.0) || sending > (int) num (p, "KeyRange/Max", 127.0))
                        continue;
                    if (child (p, "SelectorRange") != nullptr
                        && (selector < (int) num (p, "SelectorRange/Min", 0.0) || selector > (int) num (p, "SelectorRange/Max", 127.0)))
                        continue;
                    const int vel = (int) num (p, "VelocityRange/Max", 127.0);
                    if (vel > bestVel)
                    {
                        auto candidate = readPart (*sampler, *p);
                        if (! refUsable (candidate.ref))
                            continue;
                        bestVel = vel;
                        best = p;
                        candidate.slice = false;
                        candidate.zones = s.zones;
                        if (candidate.name.isEmpty())
                            candidate.name = candidate.ref.name.upToLastOccurrenceOf (".", false, false);
                        s = candidate;
                    }
                }
            }
            if (best != nullptr)
                s.semis += (float) (sending - (int) num (best, "RootKey", 60.0));
        }

        s.note = stored >= 0 && stored <= 128 ? 128 - stored : -1;
        s.choke = juce::jlimit (0, 16, choke);

        // Chain mixer level / pan.
        const juce::XmlElement* mixer = nullptr;
        if (auto* mp = b->getChildByName ("MixerPreset"))
            mixer = findFirst (*mp, "AudioBranchMixerDevice");
        if (mixer == nullptr)
            mixer = b->getChildByName ("MixerDevice");
        if (mixer != nullptr)
        {
            s.gainDb += linearToDb (num (mixer, "Volume", 1.0));
            s.pan = juce::jlimit (-1.0f, 1.0f, s.pan + (float) num (mixer, "Panorama", 0.0));
        }

        auto branchName = text (b, "Name");
        if (branchName.isEmpty())
            branchName = text (b, "Name/EffectiveName");
        if (branchName.isEmpty())
            branchName = text (b, "Name/UserName");
        if (branchName.isNotEmpty())
            s.name = branchName;
        if (s.name.isEmpty())
            s.name = s.ref.name.upToLastOccurrenceOf (".", false, false);

        kit.pads.push_back (s);
    }

    std::stable_sort (kit.pads.begin(), kit.pads.end(), [] (auto& a, auto& b) { return a.note < b.note; });
    return kit;
}

/* Direct branches of a drum rack device (a DrumGroupDevice in a set). */
inline std::vector<const juce::XmlElement*> drumBranches (const juce::XmlElement& drumGroup)
{
    std::vector<const juce::XmlElement*> out;
    if (auto* list = drumGroup.getChildByName ("Branches"))
        for (auto* b : list->getChildWithTagNameIterator ("DrumBranch"))
            out.push_back (b);
    return out;
}

/* Every sampler device under `root` that is not inside a drum rack. */
inline void collectSamplers (const juce::XmlElement& root, std::vector<const juce::XmlElement*>& out)
{
    if (root.hasTagName ("DrumGroupDevice") || root.hasTagName ("FreezeSequencer"))
        return;
    if (isSamplerDevice (root))
    {
        out.push_back (&root);
        return;
    }
    for (auto* c : root.getChildIterator())
        collectSamplers (*c, out);
}

/* Clip region: looped = the loop, else start marker … end marker. */
inline void clipRegion (const juce::XmlElement& clip, double& from, double& to)
{
    auto* loop = clip.getChildByName ("Loop");
    const double loopStart = num (loop, "LoopStart", 0.0);
    const double loopEnd = num (loop, "LoopEnd", 4.0);

    if (flag (loop, "LoopOn", true))
    {
        from = loopStart;
        to = loopEnd;
    }
    else
    {
        from = loopStart + num (loop, "StartRelative", 0.0);
        to = num (loop, "OutMarker", loopEnd);
    }

    if (to <= from + 1.0e-6)
        to = from + 4.0;
}

inline LiveClip readMidiClip (const juce::XmlElement& clip)
{
    LiveClip c;
    c.name = text (&clip, "Name");
    c.position = clip.getDoubleAttribute ("Time", num (&clip, "CurrentStart", 0.0));

    if (auto* ts = findFirst (clip, "RemoteableTimeSignature"))
    {
        c.num = juce::jlimit (1, 32, (int) num (ts, "Numerator", 4.0));
        c.den = juce::jlimit (1, 32, (int) num (ts, "Denominator", 4.0));
    }

    double from = 0.0, to = 4.0;
    clipRegion (clip, from, to);
    c.lengthBeats = to - from;

    if (auto* keys = child (&clip, "Notes/KeyTracks"))
        for (auto* kt : keys->getChildWithTagNameIterator ("KeyTrack"))
        {
            const int key = (int) num (kt, "MidiKey", -1.0);
            if (key < 0 || key > 127)
                continue;

            if (auto* notes = kt->getChildByName ("Notes"))
                for (auto* n : notes->getChildWithTagNameIterator ("MidiNoteEvent"))
                {
                    if (! n->getStringAttribute ("IsEnabled", "true").equalsIgnoreCase ("true"))
                        continue;

                    const double t = n->getDoubleAttribute ("Time", 0.0);
                    if (t < from - 1.0e-6 || t >= to - 1.0e-6)
                        continue;

                    LiveNote note;
                    note.beat = juce::jmax (0.0, t - from);
                    note.length = juce::jmax (0.0, n->getDoubleAttribute ("Duration", 0.25));
                    note.key = key;
                    note.velocity = juce::jlimit (1, 127, (int) std::lround (n->getDoubleAttribute ("Velocity", 100.0)));
                    note.probability = (float) juce::jlimit (0.0, 1.0, n->getDoubleAttribute ("Probability", 1.0));
                    c.notes.push_back (note);
                }
        }

    std::sort (c.notes.begin(), c.notes.end(), [] (auto& a, auto& b)
    {
        return a.beat < b.beat || (a.beat == b.beat && a.key < b.key);
    });
    return c;
}

/* Beats -> seconds through an audio clip's warp markers. */
inline double beatsToSeconds (const juce::XmlElement& clip, double beat)
{
    std::vector<std::pair<double, double>> m;   // beat, sec
    if (auto* list = clip.getChildByName ("WarpMarkers"))
        for (auto* w : list->getChildWithTagNameIterator ("WarpMarker"))
            m.push_back ({ w->getDoubleAttribute ("BeatTime"), w->getDoubleAttribute ("SecTime") });

    if (! flag (&clip, "IsWarped", false) || m.size() < 2)
        return beat;   // unwarped clips count in seconds

    std::sort (m.begin(), m.end());
    size_t i = 0;
    while (i + 2 < m.size() && beat > m[i + 1].first)
        ++i;
    const auto& a = m[i];
    const auto& b = m[i + 1];
    const double span = b.first - a.first;
    return span > 1.0e-9 ? a.second + (beat - a.first) * (b.second - a.second) / span : a.second;
}

inline LiveSample readAudioClip (const juce::XmlElement& clip)
{
    LiveSample s;
    if (auto* ref = clip.getChildByName ("SampleRef"))
    {
        s.ref = detail::readSampleRef (*ref);
        const double frames = num (ref, "DefaultDuration", 0.0);
        const double rate = num (ref, "DefaultSampleRate", 44100.0);
        const double seconds = rate > 0.0 ? frames / rate : 0.0;

        if (seconds > 0.0)
        {
            double from = 0.0, to = 4.0;
            clipRegion (clip, from, to);
            s.start = juce::jlimit (0.0, 1.0, beatsToSeconds (clip, from) / seconds);
            s.end = juce::jlimit (s.start, 1.0, beatsToSeconds (clip, to) / seconds);
            if (s.end - s.start < 1.0e-4)
            {
                s.start = 0.0;
                s.end = 1.0;
            }
        }
    }
    s.name = text (&clip, "Name");
    if (s.name.isEmpty())
        s.name = s.ref.name.upToLastOccurrenceOf (".", false, false);
    s.semis = (float) (num (&clip, "PitchCoarse", 0.0) + num (&clip, "PitchFine", 0.0) / 100.0);
    s.gainDb = linearToDb (num (&clip, "SampleVolume", 1.0));
    return s;
}

/* Clips of a track, skipping frozen copies. */
inline void collectClips (const juce::XmlElement& root, const char* tag, std::vector<const juce::XmlElement*>& out)
{
    if (root.hasTagName ("FreezeSequencer"))
        return;
    if (root.hasTagName (tag))
    {
        out.push_back (&root);
        return;
    }
    for (auto* c : root.getChildIterator())
        collectClips (*c, tag, out);
}

/* .agr: the swing the groove's notes describe. */
inline void readGroove (const juce::XmlElement& groove, LiveDocument& doc)
{
    doc.kind = LiveDocument::Groove;
    doc.grooveName = text (&groove, "Name");
    doc.timingAmount = (float) num (&groove, "TimingAmount", 100.0);

    std::vector<double> times;
    std::vector<const juce::XmlElement*> notes;
    findAll (groove, "MidiNoteEvent", notes);
    for (auto* n : notes)
        times.push_back (n->getDoubleAttribute ("Time", 0.0));

    // Odd 16ths sit in (0.2, 0.45) of a half beat pair; odd 8ths in (0.45, 0.9) of a beat.
    double sum16 = 0.0, sum8 = 0.0;
    int n16 = 0, n8 = 0;
    for (double t : times)
    {
        const double inPair = std::fmod (t, 0.5);
        const double inBeat = std::fmod (t, 1.0);
        if (inPair > 0.2 && inPair < 0.45) { sum16 += inPair; ++n16; }
        if (inBeat > 0.45 && inBeat < 0.9 && ! (inPair > 0.2 && inPair < 0.45)) { sum8 += inBeat; ++n8; }
    }

    if (n16 > 0)
    {
        doc.swingGrid = 1;
        doc.swing = (float) (sum16 / n16 / 0.5 * 100.0);
    }
    else if (n8 > 0)
    {
        doc.swingGrid = 0;
        doc.swing = (float) (sum8 / n8 * 100.0);
    }

    if (doc.swing > 0.0f)
        doc.swing = juce::jlimit (50.0f, 75.0f, std::round (doc.swing * 10.0f) / 10.0f);
}

inline void readSet (const juce::XmlElement& liveSet, LiveDocument& doc)
{
    doc.kind = LiveDocument::Set;

    for (auto* path : { "MainTrack/DeviceChain/Mixer/Tempo", "MasterTrack/DeviceChain/Mixer/Tempo" })
        if (auto* tempo = child (&liveSet, path))
        {
            doc.tempo = num (tempo, 0.0);
            break;
        }

    auto* tracks = liveSet.getChildByName ("Tracks");
    if (tracks == nullptr)
        return;

    struct TrackInfo { const juce::XmlElement* track; juce::String name; int kit; bool drum; };
    std::vector<TrackInfo> infos;
    std::vector<LiveKit> drumKits, samplerKits, audioKits;

    for (auto* t : tracks->getChildIterator())
    {
        TrackInfo info { t, text (t, "Name/EffectiveName"), -1, false };
        if (info.name.isEmpty())
            info.name = text (t, "Name/UserName");

        auto* chain = child (t, "DeviceChain/DeviceChain");
        if (chain == nullptr)
            chain = t->getChildByName ("DeviceChain");

        if (t->hasTagName ("MidiTrack") && chain != nullptr)
        {
            if (auto* dg = findFirst (*chain, "DrumGroupDevice"))
            {
                auto kit = readDrumRack (drumBranches (*dg), info.name);
                if (! kit.pads.empty())
                {
                    info.drum = true;
                    info.kit = (int) drumKits.size();
                    drumKits.push_back (kit);
                }
            }
            else
            {
                std::vector<const juce::XmlElement*> samplers;
                collectSamplers (*chain, samplers);
                LiveKit kit;
                kit.name = info.name;
                for (auto* s : samplers)
                    for (auto& p : readSampler (*s))
                        kit.pads.push_back (p);
                if (! kit.pads.empty())
                {
                    info.kit = 1000 + (int) samplerKits.size();
                    samplerKits.push_back (kit);
                }
            }
        }
        else if (t->hasTagName ("AudioTrack"))
        {
            std::vector<const juce::XmlElement*> clips;
            collectClips (*t, "AudioClip", clips);
            LiveKit kit;
            kit.name = info.name;
            for (auto* c : clips)
            {
                auto s = readAudioClip (*c);
                if (refUsable (s.ref))
                    kit.pads.push_back (s);
            }
            if (! kit.pads.empty())
                audioKits.push_back (kit);
        }

        infos.push_back (info);
    }

    // Kits: drum racks, then samplers, then audio clips.
    const int samplerBase = (int) drumKits.size();
    for (auto& k : drumKits) doc.kits.push_back (k);
    for (auto& k : samplerKits) doc.kits.push_back (k);
    for (auto& k : audioKits) doc.kits.push_back (k);

    // Notes: tracks with a drum rack; if the set has none, every MIDI track.
    const bool anyDrum = std::any_of (infos.begin(), infos.end(), [] (auto& i) { return i.drum; });

    for (const auto& info : infos)
    {
        if (! info.track->hasTagName ("MidiTrack") || (anyDrum && ! info.drum))
            continue;

        std::vector<const juce::XmlElement*> clips;
        collectClips (*info.track, "MidiClip", clips);

        std::vector<LiveClip> mine;
        for (auto* c : clips)
        {
            auto clip = readMidiClip (*c);
            clip.trackName = info.name;
            clip.kitIndex = info.kit >= 1000 ? samplerBase + (info.kit - 1000) : info.kit;
            if (clip.name.isEmpty())
                clip.name = info.name;
            if (! clip.notes.empty())
                mine.push_back (clip);
        }
        std::stable_sort (mine.begin(), mine.end(), [] (auto& a, auto& b) { return a.position < b.position; });
        for (auto& c : mine)
            doc.clips.push_back (c);
    }
}

inline void readPreset (const juce::XmlElement& root, LiveDocument& doc)
{
    doc.kind = LiveDocument::Preset;

    // Drum Rack preset: the top rack's branches.
    std::vector<const juce::XmlElement*> top;
    if (auto* gp = root.getChildByName ("GroupDevicePreset"))
        if (auto* bp = gp->getChildByName ("BranchPresets"))
            for (auto* b : bp->getChildWithTagNameIterator ("DrumBranchPreset"))
                top.push_back (b);

    if (! top.empty())
    {
        auto kit = readDrumRack (top, {});
        if (! kit.pads.empty())
        {
            doc.kits.push_back (kit);
            return;
        }
    }

    // A drum rack inside an instrument rack / device chain.
    if (auto* dg = findFirst (root, "DrumGroupDevice"))
    {
        auto kit = readDrumRack (drumBranches (*dg), {});
        if (! kit.pads.empty())
        {
            doc.kits.push_back (kit);
            return;
        }
    }

    // Simpler / Sampler / Drum Sampler presets, instrument racks of them.
    std::vector<const juce::XmlElement*> samplers;
    collectSamplers (root, samplers);
    LiveKit kit;
    for (auto* s : samplers)
        for (auto& p : readSampler (*s))
            kit.pads.push_back (p);

    // Anything else that names samples (Impulse, older devices).
    if (kit.pads.empty())
        for (const auto& r : parseAbletonPreset (root.toString()))
        {
            LiveSample s;
            s.ref = r;
            s.name = r.name.upToLastOccurrenceOf (".", false, false);
            if (r.padIndex >= 0)
                s.note = r.padIndex + 36;
            kit.pads.push_back (s);
        }

    if (! kit.pads.empty())
        doc.kits.push_back (kit);
}
} // namespace live

inline LiveDocument parseLiveDocument (const juce::String& xmlText)
{
    LiveDocument doc;
    const auto xml = juce::XmlDocument::parse (xmlText);
    if (xml == nullptr)
        return doc;

    if (auto* groove = xml->getChildByName ("Groove"))
        live::readGroove (*groove, doc);
    else if (auto* set = xml->getChildByName ("LiveSet"))
        live::readSet (*set, doc);
    else
        live::readPreset (*xml, doc);

    return doc;
}

/* The kit's loudest pad plays at 0 dB, the rest keep their distance. Live
   kits sit around -10 … -12 dB in Simpler, which would make the MPC quiet. */
inline void normaliseKitLevels (LiveKit& kit)
{
    float top = -1000.0f;
    for (const auto& p : kit.pads)
        top = std::max (top, p.gainDb);
    if (top < -999.0f)
        return;
    for (auto& p : kit.pads)
        p.gainDb = juce::jlimit (-24.0f, 6.0f, p.gainDb - top);
}
} // namespace mpc
