/* =============================================================================
   MPC 3060 v1.6.0 - LIBRARY: the import manager (see Library.h).

   Everything runs on the message thread except the search index walk, disk
   mounting and disk sample extraction (worker threads), and the audition
   player (audio thread, lock-free through an atomic pointer).
   ============================================================================= */

#include "PluginProcessor.h"
#include "UserFolder.h"
#include "dsp/DiskEnvelope.h"

#include <juce_cryptography/juce_cryptography.h>

#include <algorithm>
#include <cmath>
#include <set>

using namespace mpc;

namespace
{
juce::var libOk (bool ok = true, const juce::String& error = {})
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("ok", ok);
    if (error.isNotEmpty())
        o->setProperty ("error", error);
    return juce::var (o);
}

int lInt (const juce::var& a, const char* key, int fallback)
{
    const auto v = a.getProperty (key, {});
    return v.isVoid() ? fallback : (int) v;
}

juce::String lStr (const juce::var& a, const char* key)
{
    return a.getProperty (key, "").toString();
}

juce::String slotLabel (int slot)
{
    const int p = slot / kSlotsPerProgram, pad = slot % kSlotsPerProgram;
    return "P" + juce::String (p + 1) + " " + juce::String::charToString ((juce::juce_wchar) ('A' + pad / 16))
         + juce::String (pad % 16 + 1).paddedLeft ('0', 2);
}

juce::var fileVar (const juce::File& f, LibKind kind)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("name", f.getFileName());
    o->setProperty ("path", f.getFullPathName());
    o->setProperty ("kind", libKindName (kind));
    if (kind != LibKind::Dir)
        o->setProperty ("size", (juce::int64) f.getSize());
    return juce::var (o);
}
} // namespace

//==============================================================================
// LibraryState
//==============================================================================

class LibraryState::Indexer : public juce::Thread
{
public:
    Indexer (LibraryState& s, std::vector<std::pair<juce::String, juce::File>> r)
        : juce::Thread ("SECTOR3060 library index"), state (s), roots (std::move (r)) {}

    void run() override
    {
        std::vector<IndexEntry> out;
        state.indexed.store (0);

        for (const auto& [id, root] : roots)
        {
            if (threadShouldExit() || ! root.isDirectory())
                continue;

            for (const auto& entry : juce::RangedDirectoryIterator (root, true, "*", juce::File::findFiles))
            {
                if (threadShouldExit() || out.size() >= 400000)
                    break;

                const auto f = entry.getFile();
                const auto kind = libKindOf (f);
                if (kind == LibKind::Other)
                    continue;

                IndexEntry e;
                e.path = f.getFullPathName();
                e.name = f.getFileName();
                e.lower = e.name.toLowerCase();
                e.sourceId = id;
                e.kind = kind;
                out.push_back (std::move (e));

                if ((out.size() & 1023) == 0)
                    state.indexed.store ((int) out.size());
            }
        }

        if (threadShouldExit())
            return;

        {
            const juce::ScopedLock sl (state.indexLock);
            state.index = std::move (out);
            state.indexed.store ((int) state.index.size());
        }
        state.indexing.store (false);
    }

private:
    LibraryState& state;
    std::vector<std::pair<juce::String, juce::File>> roots;
};

LibraryState::LibraryState() = default;

LibraryState::~LibraryState()
{
    stopIndex();
}

juce::File LibraryState::folder()
{
    auto f = userDocuments()
                 .getChildFile ("SECTOR3060").getChildFile ("Library");
    f.createDirectory();
    return f;
}

void LibraryState::load()
{
    sources.clear();

    // Live's libraries on this computer.
    for (const auto& live : juce::File::getSpecialLocation (juce::File::commonApplicationDataDirectory)
                                .getChildFile ("Ableton").findChildFiles (juce::File::findDirectories, false))
    {
        const auto core = live.getChildFile ("Resources").getChildFile ("Core Library");
        if (core.isDirectory())
            sources.push_back ({ "abl-core-" + juce::String (sources.size()), "ableton",
                                 "ABLETON CORE" + juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 ")) + live.getFileName().toUpperCase(), core, true });
    }

    const auto docs = userDocuments();
    const auto music = juce::File::getSpecialLocation (juce::File::userMusicDirectory);
    for (const auto& [id, name, dir] : { std::tuple<const char*, const char*, juce::File>
             { "abl-user", "ABLETON USER LIBRARY", docs.getChildFile ("Ableton").getChildFile ("User Library") },
             { "abl-packs", "ABLETON PACKS", docs.getChildFile ("Ableton").getChildFile ("Factory Packs") },
             { "abl-user-music", "ABLETON USER LIBRARY (MUSIC)", music.getChildFile ("Ableton").getChildFile ("User Library") },
             { "mpc-programs", "SECTOR 3060 PROGRAMS", docs.getChildFile ("SECTOR3060").getChildFile ("Programs") },
             // Your MPC 3060 files stay where they are and show here.
             { "mpc3060-samples", "MPC 3060 SAMPLES", docs.getChildFile ("MPC3060").getChildFile ("Samples") },
             { "mpc3060-programs", "MPC 3060 PROGRAMS", docs.getChildFile ("MPC3060").getChildFile ("Programs") } })
        if (dir.isDirectory())
            sources.push_back ({ id, juce::String (id).startsWith ("abl") ? "ableton" : "folder", name, dir, true });

    // The user's folders and disks.
    if (auto xml = juce::XmlDocument::parse (folder().getChildFile ("library.xml")))
    {
        nextId = juce::jmax (1, xml->getIntAttribute ("nextId", 1));
        for (auto* s : xml->getChildWithTagNameIterator ("SOURCE"))
        {
            LibSource src;
            src.id = s->getStringAttribute ("id");
            src.kind = s->getStringAttribute ("kind");
            src.name = s->getStringAttribute ("name");
            src.path = juce::File (s->getStringAttribute ("path"));
            if (src.id.isNotEmpty() && (src.kind == "folder" || src.kind == "disk"))
                sources.push_back (src);
        }
    }
}

void LibraryState::save() const
{
    juce::XmlElement xml ("MPC3060LIBRARY");
    xml.setAttribute ("version", 1);
    xml.setAttribute ("nextId", nextId);
    for (const auto& s : sources)
    {
        if (s.builtin)
            continue;
        auto* e = xml.createNewChildElement ("SOURCE");
        e->setAttribute ("id", s.id);
        e->setAttribute ("kind", s.kind);
        e->setAttribute ("name", s.name);
        e->setAttribute ("path", s.path.getFullPathName());
    }
    xml.writeTo (folder().getChildFile ("library.xml"));
}

void LibraryState::loadMeta()
{
    meta.clear();
    if (auto xml = juce::XmlDocument::parse (folder().getChildFile ("samples.xml")))
        for (auto* s : xml->getChildWithTagNameIterator ("SAMPLE"))
            meta[s->getStringAttribute ("ref")] = { s->getStringAttribute ("name"), s->getStringAttribute ("file"),
                                                    s->getStringAttribute ("source"),
                                                    (juce::int64) s->getStringAttribute ("added").getLargeIntValue() };
}

void LibraryState::saveMeta()
{
    if (! metaDirty)
        return;
    juce::XmlElement xml ("MPC3060SAMPLES");
    for (const auto& [ref, m] : meta)
    {
        auto* e = xml.createNewChildElement ("SAMPLE");
        e->setAttribute ("ref", ref);
        e->setAttribute ("name", m.name);
        e->setAttribute ("file", m.file);
        e->setAttribute ("source", m.source);
        e->setAttribute ("added", juce::String (m.added));
    }
    xml.writeTo (folder().getChildFile ("samples.xml"));
    metaDirty = false;
}

void LibraryState::startIndex()
{
    stopIndex();
    std::vector<std::pair<juce::String, juce::File>> roots;
    for (const auto& s : sources)
        if (s.kind != "disk")
            roots.push_back ({ s.id, s.path });
    indexing.store (true);
    indexer = std::make_unique<Indexer> (*this, std::move (roots));
    indexer->startThread (juce::Thread::Priority::low);
}

void LibraryState::stopIndex()
{
    if (indexer != nullptr)
    {
        indexer->stopThread (4000);
        indexer.reset();
    }
    indexing.store (false);
}

//==============================================================================
// Processor: plumbing
//==============================================================================

LibraryState& MPC3060AudioProcessor::library()
{
    if (lib == nullptr)
    {
        lib = std::make_unique<LibraryState>();
        lib->load();
        lib->loadMeta();
        lib->startIndex();
    }
    return *lib;
}

void MPC3060AudioProcessor::noteSampleMeta (const juce::String& ref, const juce::String& name,
                                            const juce::String& file, const juce::String& source)
{
    auto& l = library();
    auto& m = l.meta[ref];
    if (m.added == 0)
        m.added = juce::Time::currentTimeMillis();
    if (name.isNotEmpty())   m.name = name;
    if (file.isNotEmpty())   m.file = file;
    if (source.isNotEmpty()) m.source = source;
    l.metaDirty = true;
}

juce::String MPC3060AudioProcessor::joinedProgramName (int program, const juce::String& add,
                                                       const std::vector<int>& replacedSlots) const
{
    program = juce::jlimit (0, kNumPrograms - 1, program);
    const auto part = add.trim().toUpperCase();
    const auto current = model.programNames[(size_t) program].trim();
    if (part.isEmpty())
        return current;

    // Does anything stay from before? (a pad with a sample that this import does not replace)
    std::set<int> replaced (replacedSlots.begin(), replacedSlots.end());
    bool keepsOthers = false;
    for (int pad = 0; pad < kSlotsPerProgram && ! keepsOthers; ++pad)
    {
        const int slot = program * kSlotsPerProgram + pad;
        keepsOthers = replaced.count (slot) == 0 && samples.get (slot) != nullptr;
    }

    const bool defaultName = current.isEmpty() || current == "PROGRAM " + juce::String (program + 1);
    if (! keepsOthers || defaultName)
        return part.substring (0, kProgramNameMax);

    juce::StringArray parts;
    parts.addTokens (current, "+", "");
    parts.trim();
    if (parts.contains (part))
        return current;

    return (current + " + " + part).substring (0, kProgramNameMax);
}

int MPC3060AudioProcessor::beginImport (const juce::String& what, const juce::String& source,
                                        const std::vector<int>& slots, bool notes)
{
    auto& l = library();
    ImportRecord r;
    r.id = l.nextHistoryId++;
    r.what = what;
    r.source = source;
    r.when = juce::Time::currentTimeMillis();
    r.notes = notes;

    const auto all = padStore.copyAll();
    std::set<int> seen;
    for (int s : slots)
        if (s >= 0 && s < kNumSlots && seen.insert (s).second)
            r.before.push_back ({ s, all[(size_t) s], samples.get (s), missing[(size_t) s].load() });

    keepForUndo ("load " + what, slots);
    l.history.push_back (std::move (r));
    if (l.history.size() > 100)
        l.history.erase (l.history.begin());
    return l.history.back().id;
}

juce::var MPC3060AudioProcessor::installFileToSlot (int slot, const juce::File& src,
                                                    std::function<void (PadSnapshot&)> adjust,
                                                    const juce::String& source)
{
    const auto ext = src.getFileExtension().toLowerCase();
    if (! src.existsAsFile())
        return libOk (false, src.getFileName() + " no longer exists");
    if (! (ext == ".wav" || ext == ".aif" || ext == ".aiff" || ext == ".flac" || ext == ".ogg"))
        return libOk (false, "Use WAV, AIFF, FLAC or OGG");

    const auto ref = juce::MD5 (src).toHexString().substring (0, 8) + ext;
    const auto owned = getSampleDirectory().getChildFile (ref);
    if (! owned.existsAsFile() && ! src.copyFileTo (owned))
        return libOk (false, "Could not copy " + src.getFileName() + " into the library");

    noteSampleMeta (ref, src.getFileNameWithoutExtension(), src.getFileName(), source);
    installSampleAsync (juce::jlimit (0, kNumSlots - 1, slot), owned, src.getFileNameWithoutExtension(), ref,
                        std::move (adjust));
    return libOk();
}

void MPC3060AudioProcessor::setPreview (std::unique_ptr<PreviewClip> clip)
{
    auto* fresh = clip.get();
    auto* old = previewClip.exchange (fresh, std::memory_order_acq_rel);
    juce::ignoreUnused (old);
    if (previewOwned != nullptr)
        retiredPreviews.push_back ({ std::move (previewOwned), juce::Time::getMillisecondCounter() });
    previewOwned = std::move (clip);
}

void MPC3060AudioProcessor::renderPreview (float* l, float* r, int n) noexcept
{
    auto* clip = previewClip.load (std::memory_order_acquire);
    if (clip != previewPlaying)
    {
        previewPlaying = clip;
        previewPos = 0.0;
    }
    if (clip == nullptr || l == nullptr)
        return;

    const auto& b = clip->buffer;
    const int len = b.getNumSamples();
    const double step = clip->rate / juce::jmax (1.0, getSampleRate());
    const float* cl = b.getReadPointer (0);
    const float* cr = b.getReadPointer (b.getNumChannels() > 1 ? 1 : 0);
    const float gain = 0.8f;

    for (int i = 0; i < n; ++i)
    {
        const int k = (int) previewPos;
        if (k + 1 >= len)
            break;
        const float f = (float) (previewPos - k);
        l[i] += gain * (cl[k] + (cl[k + 1] - cl[k]) * f);
        if (r != nullptr)
            r[i] += gain * (cr[k] + (cr[k + 1] - cr[k]) * f);
        previewPos += step;
    }
}

void MPC3060AudioProcessor::freeRetiredPreviews()
{
    const auto now = juce::Time::getMillisecondCounter();
    retiredPreviews.erase (std::remove_if (retiredPreviews.begin(), retiredPreviews.end(),
                                           [now] (const RetiredPreview& p) { return now - p.time > 1000; }),
                           retiredPreviews.end());
    if (lib != nullptr && lib->metaDirty)
        lib->saveMeta();
}

//==============================================================================
// Processor: disk images
//==============================================================================

namespace
{
/* Disk samples become WAV files in a cache, then load like any file. */
juce::File extractDiskSample (const disk::Image& image, const disk::SampleInfo& info, juce::String& error)
{
    const auto dir = LibraryState::folder().getChildFile ("DiskCache")
                         .getChildFile (juce::File::createLegalFileName (image.label.isNotEmpty() ? image.label : image.format));
    dir.createDirectory();
    const auto hash = juce::String::toHexString (juce::String (image.source.getFullPathName() + "|" + info.id).hashCode64());
    auto name = juce::File::createLegalFileName (info.name.trim());
    if (name.isEmpty())
        name = "SAMPLE";
    const auto out = dir.getChildFile (name + " " + hash.substring (0, 6) + ".wav");
    if (out.existsAsFile())
        return out;

    juce::AudioBuffer<float> buf;
    if (! image.load (info, buf, error) || buf.getNumSamples() == 0)
    {
        if (error.isEmpty())
            error = "Could not read " + info.name;
        return {};
    }

    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (out);
    if (! static_cast<juce::FileOutputStream*> (stream.get())->openedOk())
    {
        error = "Could not write " + out.getFullPathName();
        return {};
    }
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                   .withSampleRate (info.rate)
                                                   .withNumChannels (buf.getNumChannels())
                                                   .withBitsPerSample (16));
    if (writer == nullptr)
    {
        error = "Could not write a WAV for " + info.name;
        out.deleteFile();
        return {};
    }
    writer->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples());
    writer.reset();
    return out;
}

/* Programs to pads: one pad per key (the loudest velocity layer), a drum map
   when every key sits on its own and inside notes 36-99. */
struct DiskPad
{
    juce::String sampleId, name;
    int   pad = 0;
    float semis = 0.0f, gainDb = 0.0f, pan = 0.0f;
    bool  reverse = false;

    // v1.4.0: the zone's own amp envelope (E-mu III / E4, Kurzweil), in the pad's units.
    mpc::PadEnvelope env;
};

std::vector<DiskPad> programToPads (const disk::Image& image, const disk::Program& prog, int startPad)
{
    std::map<int, const disk::Zone*> byKey;   // lowest key of the zone -> top velocity layer
    for (const auto& z : prog.zones)
    {
        if (z.onRelease || z.sampleId.isEmpty())
            continue;
        auto it = byKey.find (z.loKey);
        if (it == byKey.end() || z.hiVel > it->second->hiVel || (z.hiVel == it->second->hiVel && z.level > it->second->level))
            byKey[z.loKey] = &z;
    }

    bool drumMap = ! byKey.empty();
    for (const auto& [key, z] : byKey)
        drumMap = drumMap && z->loKey == z->hiKey && key >= 36 && key <= 99;

    std::vector<DiskPad> out;
    int next = startPad;
    for (const auto& [key, z] : byKey)
    {
        const auto* info = image.find (z->sampleId);
        if (info == nullptr)
            continue;

        DiskPad p;
        p.sampleId = z->sampleId;
        p.name = info->name;
        p.pad = drumMap ? key - 36 : next++;
        if (p.pad < 0 || p.pad >= kSlotsPerProgram)
            continue;

        // A one-key zone plays its key's pitch; a range plays at the root.
        const int root = z->root >= 0 ? z->root : info->root;
        double semis = z->tune;
        if (z->loKey == z->hiKey && ! z->fixedPitch)
            semis += (z->loKey - root) * z->keyTrack;
        p.semis = (float) juce::jlimit (-24.0, 24.0, semis);
        p.gainDb = juce::jlimit (-24.0f, 6.0f, juce::Decibels::gainToDecibels (z->level, -60.0f));
        p.pan = juce::jlimit (-1.0f, 1.0f, z->pan);
        p.reverse = info->reverse;
        p.env = mpc::padEnvelopeOf (*z);
        out.push_back (p);
        if (out.size() >= (size_t) kSlotsPerProgram)
            break;
    }
    return out;
}
} // namespace

juce::var MPC3060AudioProcessor::diskState (const LibSource& s)
{
    auto& l = library();
    auto* o = new juce::DynamicObject();
    const auto it = l.disks.find (s.id);
    const bool mounted = it != l.disks.end() && it->second.image != nullptr;
    o->setProperty ("mounted", mounted);
    o->setProperty ("busy", it != l.disks.end() && it->second.busy);
    if (it != l.disks.end() && it->second.error.isNotEmpty())
        o->setProperty ("error", it->second.error);
    if (mounted)
    {
        o->setProperty ("format", it->second.image->format);
        o->setProperty ("label", it->second.image->label);
        o->setProperty ("programs", (int) it->second.image->programs.size());
        o->setProperty ("samples", (int) it->second.image->samples.size());
    }
    return juce::var (o);
}

void MPC3060AudioProcessor::mountDisk (const juce::String& id)
{
    auto& l = library();
    const auto src = std::find_if (l.sources.begin(), l.sources.end(), [&] (auto& s) { return s.id == id; });
    if (src == l.sources.end())
        return;
    auto& d = l.disks[id];
    if (d.busy || d.image != nullptr)
        return;
    d.busy = true;
    d.error.clear();

    const auto file = src->path;
    auto alive = aliveFlag;
    importPool.addJob ([this, alive, id, file]
    {
        juce::String error;
        std::shared_ptr<disk::Image> image (disk::open (file, error).release());
        juce::MessageManager::callAsync ([this, alive, id, image, error]
        {
            if (! alive->load())
                return;
            auto& dd = library().disks[id];
            dd.busy = false;
            dd.image = image;
            dd.error = image == nullptr ? (error.isNotEmpty() ? error : juce::String ("Not a disk this library can read")) : juce::String();
        });
    });
}

std::shared_ptr<disk::Image> MPC3060AudioProcessor::diskImage (const juce::String& id)
{
    auto& l = library();
    const auto it = l.disks.find (id);
    return it != l.disks.end() ? it->second.image : nullptr;
}

//==============================================================================
// Processor: the command
//==============================================================================

juce::var MPC3060AudioProcessor::libraryCommand (const juce::String& cmd, const juce::var& a)
{
    auto& l = library();

    // ---- overview ---------------------------------------------------------------
    if (cmd == "libState")
    {
        auto r = libOk();
        auto* o = r.getDynamicObject();
        juce::Array<juce::var> srcs;
        for (const auto& s : l.sources)
        {
            auto* so = new juce::DynamicObject();
            so->setProperty ("id", s.id);
            so->setProperty ("kind", s.kind);
            so->setProperty ("name", s.name);
            so->setProperty ("path", s.path.getFullPathName());
            so->setProperty ("builtin", s.builtin);
            so->setProperty ("exists", s.kind == "disk" ? s.path.existsAsFile() : s.path.isDirectory());
            if (s.kind == "disk")
                so->setProperty ("disk", diskState (s));
            srcs.add (juce::var (so));
        }
        o->setProperty ("sources", srcs);
        o->setProperty ("indexing", l.indexing.load());
        o->setProperty ("indexed", l.indexed.load());
        o->setProperty ("pending", pendingInstalls.load());
        o->setProperty ("previewing", previewClip.load() != nullptr);

        int missingPads = 0;
        const auto all = padStore.copyAll();
        for (int s = 0; s < kNumSlots; ++s)
            if (missing[(size_t) s].load() && all[(size_t) s].sampleRef[0] != 0)
                ++missingPads;
        o->setProperty ("missingPads", missingPads);
        o->setProperty ("historyCount", (int) l.history.size());
        o->setProperty ("program", activeProgram.load());
        o->setProperty ("bank", activeBank.load());
        return r;
    }

    // ---- sources ----------------------------------------------------------------
    if (cmd == "libAddFolder" || cmd == "libAddDisk")
    {
        const juce::File f (lStr (a, "path"));
        const bool isDisk = cmd == "libAddDisk";
        if (isDisk ? ! f.existsAsFile() : ! f.isDirectory())
            return libOk (false, (isDisk ? "No disk image at " : "No folder at ") + f.getFullPathName());

        for (const auto& s : l.sources)
            if (s.path == f)
            {
                auto r = libOk();
                r.getDynamicObject()->setProperty ("id", s.id);
                return r;
            }

        LibSource s;
        s.id = (isDisk ? "d" : "f") + juce::String (l.nextId++);
        s.kind = isDisk ? "disk" : "folder";
        s.name = (isDisk ? f.getFileNameWithoutExtension() : f.getFileName()).toUpperCase();
        s.path = f;
        l.sources.push_back (s);
        l.save();
        if (isDisk)
            mountDisk (s.id);
        else
            l.startIndex();

        auto r = libOk();
        r.getDynamicObject()->setProperty ("id", s.id);
        return r;
    }

    if (cmd == "libRemoveSource")
    {
        const auto id = lStr (a, "id");
        const auto it = std::find_if (l.sources.begin(), l.sources.end(), [&] (auto& s) { return s.id == id; });
        if (it == l.sources.end() || it->builtin)
            return libOk (false, "Built-in sources stay; they come from Live's own folders");
        const bool wasFolder = it->kind != "disk";
        l.sources.erase (it);
        l.disks.erase (id);
        l.save();
        if (wasFolder)
            l.startIndex();
        return libOk();
    }

    if (cmd == "libReindex")
    {
        l.startIndex();
        return libOk();
    }

    if (cmd == "libMount")
    {
        mountDisk (lStr (a, "id"));
        return libOk();
    }

    // ---- browsing ---------------------------------------------------------------
    if (cmd == "libList")
    {
        const auto id = lStr (a, "source");
        const auto it = std::find_if (l.sources.begin(), l.sources.end(), [&] (auto& s) { return s.id == id; });
        if (it == l.sources.end())
            return libOk (false, "Unknown source");

        auto r = libOk();
        auto* o = r.getDynamicObject();

        if (it->kind == "disk")
        {
            auto image = diskImage (id);
            if (image == nullptr)
            {
                mountDisk (id);
                o->setProperty ("mounting", true);
                o->setProperty ("disk", diskState (*it));
                return r;
            }
            juce::Array<juce::var> progs, smps;
            for (const auto& p : image->programs)
            {
                auto* po = new juce::DynamicObject();
                po->setProperty ("id", p.id);
                po->setProperty ("name", p.name);
                po->setProperty ("folder", p.folder);
                po->setProperty ("zones", (int) p.zones.size());
                if (p.note.isNotEmpty()) po->setProperty ("note", p.note);
                progs.add (juce::var (po));
            }
            for (const auto& s : image->samples)
            {
                auto* so = new juce::DynamicObject();
                so->setProperty ("id", s.id);
                so->setProperty ("name", s.name);
                so->setProperty ("folder", s.folder);
                so->setProperty ("rate", s.rate);
                so->setProperty ("seconds", s.rate > 0 ? s.frames / s.rate : 0.0);
                so->setProperty ("stereo", s.rightId.isNotEmpty());
                smps.add (juce::var (so));
            }
            o->setProperty ("programs", progs);
            o->setProperty ("samples", smps);
            o->setProperty ("disk", diskState (*it));
            juce::Array<juce::var> notes;
            for (const auto& n : image->notes)
                notes.add (n);
            o->setProperty ("notes", notes);
            return r;
        }

        juce::File dir (lStr (a, "path"));
        if (! dir.isDirectory() || ! dir.isAChildOf (it->path))
            dir = it->path;

        juce::Array<juce::var> items;
        auto kids = dir.findChildFiles (juce::File::findFilesAndDirectories | juce::File::ignoreHiddenFiles, false);
        std::sort (kids.begin(), kids.end(), [] (const juce::File& x, const juce::File& y)
        {
            if (x.isDirectory() != y.isDirectory())
                return x.isDirectory();
            return x.getFileName().compareNatural (y.getFileName()) < 0;
        });
        for (const auto& k : kids)
        {
            const auto kind = libKindOf (k);
            if (kind == LibKind::Other)
                continue;
            items.add (fileVar (k, kind));
            if (items.size() >= 4000)
                break;
        }
        o->setProperty ("items", items);
        o->setProperty ("path", dir.getFullPathName());
        o->setProperty ("root", it->path.getFullPathName());
        o->setProperty ("parent", dir == it->path ? juce::String() : dir.getParentDirectory().getFullPathName());
        return r;
    }

    if (cmd == "libSearch")
    {
        const auto words = juce::StringArray::fromTokens (lStr (a, "q").toLowerCase(), " ", "\"");
        const auto kindFilter = lStr (a, "kind");
        auto r = libOk();
        juce::Array<juce::var> items;

        if (! words.isEmpty())
        {
            const juce::ScopedLock sl (l.indexLock);
            for (const auto& e : l.index)
            {
                if (kindFilter.isNotEmpty() && kindFilter != libKindName (e.kind))
                    continue;
                bool all = true;
                for (const auto& w : words)
                    all = all && (w.isEmpty() || e.lower.contains (w));
                if (! all)
                    continue;
                auto* o = new juce::DynamicObject();
                o->setProperty ("name", e.name);
                o->setProperty ("path", e.path);
                o->setProperty ("kind", libKindName (e.kind));
                o->setProperty ("source", e.sourceId);
                items.add (juce::var (o));
                if (items.size() >= 400)
                    break;
            }

            // Mounted disks: their programs and samples by name.
            for (const auto& [id, d] : l.disks)
            {
                if (d.image == nullptr || items.size() >= 400)
                    continue;
                auto match = [&] (const juce::String& n)
                {
                    const auto low = n.toLowerCase();
                    for (const auto& w : words)
                        if (w.isNotEmpty() && ! low.contains (w))
                            return false;
                    return true;
                };
                if (kindFilter.isEmpty() || kindFilter == "diskprogram")
                    for (const auto& p : d.image->programs)
                        if (match (p.name) && items.size() < 400)
                        {
                            auto* o = new juce::DynamicObject();
                            o->setProperty ("name", p.name);
                            o->setProperty ("kind", "diskprogram");
                            o->setProperty ("source", id);
                            o->setProperty ("id", p.id);
                            items.add (juce::var (o));
                        }
                if (kindFilter.isEmpty() || kindFilter == "disksample")
                    for (const auto& s : d.image->samples)
                        if (match (s.name) && items.size() < 400)
                        {
                            auto* o = new juce::DynamicObject();
                            o->setProperty ("name", s.name);
                            o->setProperty ("kind", "disksample");
                            o->setProperty ("source", id);
                            o->setProperty ("id", s.id);
                            items.add (juce::var (o));
                        }
            }
        }
        r.getDynamicObject()->setProperty ("items", items);
        r.getDynamicObject()->setProperty ("indexing", l.indexing.load());
        return r;
    }

    // ---- details ------------------------------------------------------------------
    if (cmd == "libInfo")
    {
        auto r = libOk();
        auto* o = r.getDynamicObject();

        if (a.hasProperty ("program"))
        {
            auto image = diskImage (lStr (a, "source"));
            const auto* prog = image != nullptr ? image->findProgram (lStr (a, "program")) : nullptr;
            if (prog == nullptr)
                return libOk (false, "Program not found");
            juce::Array<juce::var> pads;
            for (const auto& p : programToPads (*image, *prog, 0))
            {
                auto* po = new juce::DynamicObject();
                po->setProperty ("pad", p.pad);
                po->setProperty ("name", p.name);
                po->setProperty ("tune", p.semis);
                po->setProperty ("level", p.gainDb);
                pads.add (juce::var (po));
            }
            o->setProperty ("name", prog->name);
            o->setProperty ("zones", (int) prog->zones.size());
            o->setProperty ("pads", pads);
            if (prog->note.isNotEmpty())
                o->setProperty ("note", prog->note);
            return r;
        }

        const juce::File f (lStr (a, "path"));
        const auto kind = libKindOf (f);
        o->setProperty ("kind", libKindName (kind));
        o->setProperty ("name", f.getFileName());

        if (kind == LibKind::Live || kind == LibKind::Groove)
        {
            juce::MemoryBlock data;
            if (! f.loadFileAsData (data))
                return libOk (false, "Could not read " + f.getFileName());
            if (data.getSize() >= 4 && (juce::uint8) data[0] == 0xAB && (juce::uint8) data[1] == 0x1E)
                return libOk (false, f.getFileName() + " is in Live 12's new binary format, which is not readable yet. Resave it from Live or use the gzip XML version.");
            const auto doc = parseLiveDocument (decompressAbletonData (data.getData(), data.getSize()));
            juce::Array<juce::var> kits, clips;
            for (const auto& k : doc.kits)
            {
                auto* ko = new juce::DynamicObject();
                ko->setProperty ("name", k.name);
                ko->setProperty ("drumRack", k.drumRack);
                ko->setProperty ("pads", (int) k.pads.size());
                juce::Array<juce::var> names;
                for (const auto& p : k.pads)
                    names.add ((p.note >= 0 ? juce::String (p.note) + " " : juce::String()) + p.name
                               + (p.zones > 1 ? " (" + juce::String (p.zones) + " ZONES)" : juce::String()));
                ko->setProperty ("padNames", names);
                kits.add (juce::var (ko));
            }
            for (const auto& c : doc.clips)
            {
                auto* co = new juce::DynamicObject();
                co->setProperty ("name", c.name);
                co->setProperty ("track", c.trackName);
                co->setProperty ("notes", (int) c.notes.size());
                co->setProperty ("beats", c.lengthBeats);
                clips.add (juce::var (co));
            }
            o->setProperty ("kits", kits);
            o->setProperty ("clips", clips);
            o->setProperty ("tempo", doc.tempo);
            if (doc.kind == LiveDocument::Groove)
            {
                o->setProperty ("swing", doc.swing);
                o->setProperty ("grid", doc.swingGrid);
            }
        }
        else if (kind == LibKind::Audio)
        {
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            if (std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f)); rd != nullptr)
            {
                o->setProperty ("rate", rd->sampleRate);
                o->setProperty ("seconds", rd->sampleRate > 0 ? (double) rd->lengthInSamples / rd->sampleRate : 0.0);
                o->setProperty ("channels", (int) rd->numChannels);
                o->setProperty ("bits", (int) rd->bitsPerSample);
            }
        }
        return r;
    }

    // ---- audition -----------------------------------------------------------------
    if (cmd == "libPreview")
    {
        if ((bool) a.getProperty ("stop", false))
        {
            setPreview (nullptr);
            return libOk();
        }

        auto clip = std::make_unique<PreviewClip>();
        juce::String error;

        if (a.hasProperty ("sample"))
        {
            auto image = diskImage (lStr (a, "source"));
            const auto* info = image != nullptr ? image->find (lStr (a, "sample")) : nullptr;
            if (info == nullptr || ! image->load (*info, clip->buffer, error))
                return libOk (false, error.isNotEmpty() ? error : juce::String ("Sample not found"));
            clip->rate = info->rate;
        }
        else
        {
            const juce::File f (lStr (a, "path"));
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
            if (rd == nullptr)
                return libOk (false, "Cannot play " + f.getFileName());
            const int len = (int) juce::jmin<juce::int64> (rd->lengthInSamples, (juce::int64) (rd->sampleRate * 30.0));
            clip->buffer.setSize ((int) juce::jlimit (1u, 2u, rd->numChannels), len);
            rd->read (&clip->buffer, 0, len, 0, true, clip->buffer.getNumChannels() > 1);
            clip->rate = rd->sampleRate;
        }

        if (clip->buffer.getNumSamples() < 2)
            return libOk (false, "Empty sample");
        setPreview (std::move (clip));
        return libOk();
    }

    // ---- load -----------------------------------------------------------------------
    if (cmd == "libLoad")
    {
        const int program = juce::jlimit (0, kNumPrograms - 1, lInt (a, "program", activeProgram.load()));
        const int pad = juce::jlimit (0, kSlotsPerProgram - 1, lInt (a, "pad", activeBank.load() * mpc::kNumPads));
        const auto as = a.getProperty ("as", "pad").toString();
        const int slot = program * kSlotsPerProgram + pad;

        // A disk sample onto one pad.
        if (a.hasProperty ("sample"))
        {
            auto image = diskImage (lStr (a, "source"));
            const auto* info = image != nullptr ? image->find (lStr (a, "sample")) : nullptr;
            if (info == nullptr)
                return libOk (false, "Sample not found (is the disk mounted?)");
            juce::String error;
            const auto wav = extractDiskSample (*image, *info, error);
            if (! wav.existsAsFile())
                return libOk (false, error);
            beginImport (info->name, image->label + " (" + image->format + ")", { slot });
            const auto name = info->name;
            const bool reverse = info->reverse;
            const auto loop = onePad.load() ? *info : disk::SampleInfo();
            return installFileToSlot (slot, wav, [name, reverse, loop] (PadSnapshot& ps)
            {
                if (loop.loopStart >= 0)
                    adoptLoop (ps, loop.loopStart, loop.loopEnd, loop.loopType, loop.dwellMs, loop.root);
                ps.setName (name.toUpperCase().substring (0, 31));
                ps.reverse = reverse;
                ps.markerCount = 0;
            }, image->label + " (" + image->format + ")");
        }

        // A disk program as a kit.
        if (a.hasProperty ("diskProgram"))
        {
            auto image = diskImage (lStr (a, "source"));
            const auto* prog = image != nullptr ? image->findProgram (lStr (a, "diskProgram")) : nullptr;
            if (prog == nullptr)
                return libOk (false, "Program not found (is the disk mounted?)");
            const auto pads = programToPads (*image, *prog, pad);
            if (pads.empty())
                return libOk (false, "The program has no samples to play");

            std::vector<int> slots;
            for (const auto& p : pads)
                slots.push_back (program * kSlotsPerProgram + p.pad);
            const auto sourceName = image->label + " (" + image->format + ")";
            const auto progName = joinedProgramName (program, prog->name, slots);
            beginImport (prog->name, sourceName, slots);
            pendingInstalls.fetch_add (1);

            auto alive = aliveFlag;
            importPool.addJob ([this, alive, image, pads, program, sourceName, progName]
            {
                std::vector<std::pair<DiskPad, juce::File>> files;
                for (const auto& p : pads)
                {
                    juce::String error;
                    if (const auto* info = image->find (p.sampleId))
                        files.push_back ({ p, extractDiskSample (*image, *info, error) });
                }
                juce::MessageManager::callAsync ([this, alive, image, files, program, sourceName, progName]
                {
                    if (! alive->load())
                        return;
                    pendingInstalls.fetch_sub (1);
                    for (const auto& [p, wav] : files)
                    {
                        if (! wav.existsAsFile())
                            continue;
                        const auto pp = p;
                        const auto* info = onePad.load() ? image->find (p.sampleId) : nullptr;
                        const auto loop = info != nullptr ? *info : disk::SampleInfo();
                        installFileToSlot (program * kSlotsPerProgram + p.pad, wav, [pp, loop, knobs = mpc::snapshot (params)] (PadSnapshot& ps)
                        {
                            if (loop.loopStart >= 0)
                                adoptLoop (ps, loop.loopStart, loop.loopEnd, loop.loopType, loop.dwellMs, loop.root);
                            ps.setName (pp.name.toUpperCase().substring (0, 31));
                            ps.padTuning = pp.semis;
                            ps.padGainDb = pp.gainDb;
                            ps.padPan = pp.pan;
                            ps.reverse = pp.reverse;
                            ps.trimStart = 0.0f;
                            ps.trimEnd = 1.0f;
                            ps.markerCount = 0;
                            mpc::applyPadEnvelope (pp.env, ps);
                            mpc::stampDecay (ps, knobs);
                        }, sourceName);
                    }
                    model.programNames[(size_t) program] = progName;
                    publishModel();
                });
            });

            auto r = libOk();
            r.getDynamicObject()->setProperty ("loaded", (int) pads.size());
            return r;
        }

        const juce::File f (lStr (a, "path"));
        const auto kind = libKindOf (f);

        if (kind == LibKind::Audio)
        {
            beginImport (f.getFileNameWithoutExtension(), f.getParentDirectory().getFullPathName(), { slot });
            return installFileToSlot (slot, f, [] (PadSnapshot& ps)
            {
                ps.trimStart = 0.0f;
                ps.trimEnd = 1.0f;
                ps.markerCount = 0;
            }, f.getParentDirectory().getFullPathName());
        }

        if (kind == LibKind::Live || kind == LibKind::Groove)
        {
            juce::MemoryBlock data;
            if (! f.loadFileAsData (data))
                return libOk (false, "Could not read " + f.getFileName());
            auto* o = new juce::DynamicObject();
            o->setProperty ("name", f.getFileName());
            o->setProperty ("base64", data.toBase64Encoding());
            o->setProperty ("docPath", f.getFullPathName());
            o->setProperty ("target", as == "pad" ? juce::String ("kit") : as);
            o->setProperty ("program", program);
            o->setProperty ("pad", pad);
            for (auto* key : { "seq", "track" })
                if (a.hasProperty (key))
                    o->setProperty (key, a.getProperty (key, {}));
            return importLive (juce::var (o));
        }

        if (kind == LibKind::Program)
        {
            std::vector<int> slots;
            for (int p = 0; p < kSlotsPerProgram; ++p)
                slots.push_back (program * kSlotsPerProgram + p);
            beginImport (f.getFileNameWithoutExtension(), f.getFullPathName(), slots);
            return loadProgramFile (program, f);
        }

        if (kind == LibKind::Midi)
        {
            juce::MemoryBlock data;
            if (! f.loadFileAsData (data))
                return libOk (false, "Could not read " + f.getFileName());
            auto* o = new juce::DynamicObject();
            o->setProperty ("name", f.getFileName());
            o->setProperty ("base64", data.toBase64Encoding());
            for (auto* key : { "seq", "track" })
                if (a.hasProperty (key))
                    o->setProperty (key, a.getProperty (key, {}));
            return seqCommand ("importMidi", juce::var (o));
        }

        if (kind == LibKind::Disk)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("path", f.getFullPathName());
            return libraryCommand ("libAddDisk", juce::var (o));
        }

        return libOk (false, "SECTOR 3060 cannot load " + f.getFileName());
    }

    // ---- managed samples ------------------------------------------------------------
    if (cmd == "libSamples")
    {
        const auto filter = lStr (a, "filter");
        const auto q = lStr (a, "q").toLowerCase();
        const auto all = padStore.copyAll();
        std::map<juce::String, juce::StringArray> usedBy;
        for (int s = 0; s < kNumSlots; ++s)
            if (all[(size_t) s].sampleRef[0] != 0)
                usedBy[juce::String (all[(size_t) s].sampleRef)].add (slotLabel (s));

        auto r = libOk();
        juce::Array<juce::var> items;
        juce::int64 total = 0;

        if (filter == "missing")
        {
            for (int s = 0; s < kNumSlots; ++s)
            {
                const auto& ps = all[(size_t) s];
                if (! missing[(size_t) s].load() || ps.sampleRef[0] == 0)
                    continue;
                auto* o = new juce::DynamicObject();
                const juce::String ref (ps.sampleRef);
                o->setProperty ("slot", s);
                o->setProperty ("pad", slotLabel (s));
                o->setProperty ("name", juce::String (ps.name));
                o->setProperty ("ref", ref);
                o->setProperty ("file", l.meta.count (ref) ? l.meta[ref].file : juce::String());
                items.add (juce::var (o));
            }
        }
        else
        {
            for (const auto& f : getSampleDirectory().findChildFiles (juce::File::findFiles, false))
            {
                if (libKindOf (f) != LibKind::Audio)
                    continue;
                const auto ref = f.getFileName();
                const auto m = l.meta.count (ref) ? l.meta[ref] : SampleMeta {};
                const auto used = usedBy.count (ref) ? usedBy[ref] : juce::StringArray();
                if (filter == "unused" && ! used.isEmpty())
                    continue;
                if (filter == "used" && used.isEmpty())
                    continue;
                if (q.isNotEmpty() && ! (m.name.toLowerCase().contains (q) || m.file.toLowerCase().contains (q)
                                         || m.source.toLowerCase().contains (q) || ref.contains (q)))
                    continue;
                total += f.getSize();
                auto* o = new juce::DynamicObject();
                o->setProperty ("ref", ref);
                o->setProperty ("path", f.getFullPathName());
                o->setProperty ("name", m.name.isNotEmpty() ? m.name : ref);
                o->setProperty ("file", m.file);
                o->setProperty ("source", m.source);
                o->setProperty ("added", m.added);
                o->setProperty ("size", (juce::int64) f.getSize());
                o->setProperty ("usedBy", used.joinIntoString (", "));
                items.add (juce::var (o));
            }
        }
        r.getDynamicObject()->setProperty ("items", items);
        r.getDynamicObject()->setProperty ("bytes", total);
        r.getDynamicObject()->setProperty ("folder", getSampleDirectory().getFullPathName());
        return r;
    }

    if (cmd == "libTrash")
    {
        /* Only files no pad of this project uses; to the Recycle Bin, so a
           file another project still needs can be put back. */
        const auto all = padStore.copyAll();
        std::set<juce::String> used;
        for (const auto& ps : all)
            if (ps.sampleRef[0] != 0)
                used.insert (juce::String (ps.sampleRef));

        int moved = 0, kept = 0;
        if (const auto* list = a.getProperty ("refs", {}).getArray())
            for (const auto& v : *list)
            {
                const auto ref = v.toString();
                const auto f = getSampleDirectory().getChildFile (juce::File::createLegalFileName (ref));
                if (used.count (ref) || ! f.existsAsFile() || ! f.isAChildOf (getSampleDirectory()))
                {
                    ++kept;
                    continue;
                }
                if (f.moveToTrash())
                {
                    ++moved;
                    l.meta.erase (ref);
                    l.metaDirty = true;
                }
            }
        auto r = libOk();
        r.getDynamicObject()->setProperty ("moved", moved);
        r.getDynamicObject()->setProperty ("kept", kept);
        return r;
    }

    if (cmd == "libRelink")
    {
        /* Missing pads: find their file by its original name in the library
           sources (or a folder given) and load it back with the pad's settings. */
        const juce::File extra (lStr (a, "folder"));
        const auto all = padStore.copyAll();
        int fixed = 0, notFound = 0;
        std::vector<int> slots;
        std::vector<std::pair<int, juce::File>> plan;

        std::map<juce::String, juce::File> byName;
        {
            const juce::ScopedLock sl (l.indexLock);
            for (const auto& e : l.index)
                if (e.kind == LibKind::Audio)
                    byName.emplace (e.lower, juce::File (e.path));
        }
        if (extra.isDirectory())
            for (const auto& entry : juce::RangedDirectoryIterator (extra, true, "*", juce::File::findFiles))
                byName.emplace (entry.getFile().getFileName().toLowerCase(), entry.getFile());

        for (int s = 0; s < kNumSlots; ++s)
        {
            const auto& ps = all[(size_t) s];
            if (! missing[(size_t) s].load() || ps.sampleRef[0] == 0)
                continue;
            const juce::String ref (ps.sampleRef);
            juce::String want = l.meta.count (ref) ? l.meta[ref].file : juce::String();
            juce::File found;
            if (want.isNotEmpty())
                if (auto it = byName.find (want.toLowerCase()); it != byName.end())
                    found = it->second;
            if (! found.existsAsFile())
                for (auto* ext : { ".wav", ".aif", ".aiff", ".flac" })
                    if (auto it = byName.find ((juce::String (ps.name) + ext).toLowerCase()); it != byName.end())
                    {
                        found = it->second;
                        break;
                    }
            if (found.existsAsFile())
            {
                plan.push_back ({ s, found });
                slots.push_back (s);
            }
            else
                ++notFound;
        }

        if (! plan.empty())
            beginImport ("RELINK " + juce::String (plan.size()) + " PADS", "library", slots);
        for (const auto& [s, f] : plan)
        {
            const auto keep = all[(size_t) s];
            const auto res = installFileToSlot (s, f, [keep] (PadSnapshot& ps)
            {
                // Everything the pad had except the file.
                const auto fileName = juce::String (ps.fileName);
                const auto ref = juce::String (ps.sampleRef);
                ps = keep;
                PadSnapshot::setText (ps.fileName, sizeof (ps.fileName), fileName);
                PadSnapshot::setText (ps.sampleRef, sizeof (ps.sampleRef), ref);
                ps.missing = false;
            }, f.getParentDirectory().getFullPathName());
            if ((bool) res.getProperty ("ok", false))
                ++fixed;
        }

        auto r = libOk();
        r.getDynamicObject()->setProperty ("fixed", fixed);
        r.getDynamicObject()->setProperty ("notFound", notFound);
        return r;
    }

    // ---- history ----------------------------------------------------------------------
    if (cmd == "libHistory")
    {
        auto r = libOk();
        juce::Array<juce::var> items;
        for (auto it = l.history.rbegin(); it != l.history.rend(); ++it)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", it->id);
            o->setProperty ("what", it->what);
            o->setProperty ("source", it->source);
            o->setProperty ("when", it->when);
            o->setProperty ("pads", (int) it->before.size());
            o->setProperty ("undone", it->undone);
            o->setProperty ("notes", it->notes);
            juce::StringArray labels;
            for (const auto& b : it->before)
                labels.add (slotLabel (b.slot));
            o->setProperty ("slots", labels.joinIntoString (" "));
            items.add (juce::var (o));
        }
        r.getDynamicObject()->setProperty ("items", items);
        return r;
    }

    if (cmd == "libUndo")
    {
        if (pendingInstalls.load() > 0)
            return libOk (false, "Still loading: try again in a moment");
        const int id = lInt (a, "id", -1);
        auto it = std::find_if (l.history.begin(), l.history.end(), [id] (auto& h) { return h.id == id; });
        if (it == l.history.end() || it->undone)
            return libOk (false, "Nothing to undo");

        auto all = padStore.copyAll();
        for (const auto& b : it->before)
        {
            all[(size_t) b.slot] = b.pad;
            if (b.sample != nullptr)
                samples.alias (b.slot, b.sample);
            else
                samples.clear (b.slot);
            missing[(size_t) b.slot].store (b.missing);
        }
        padStore.publishAll (all);
        it->undone = true;
        afterOnePadChange();
        auto r = libOk();
        r.getDynamicObject()->setProperty ("pads", (int) it->before.size());
        r.getDynamicObject()->setProperty ("notes", it->notes);
        return r;
    }

    if (cmd == "libReveal")
    {
        juce::File (lStr (a, "path")).revealToUser();
        return libOk();
    }

    return libOk (false, "Unknown library command " + cmd);
}
