#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include "disk/DiskImage.h"
#include "dsp/SampleStore.h"

#include <atomic>
#include <map>
#include <memory>
#include <vector>

namespace mpc
{
/* =============================================================================
   LIBRARY (v1.6.0): the import manager.

   Sources the user browses and searches:
     folder   a sample folder the user added
     ableton  Live's libraries found on this computer (Core Library, User
              Library, Factory Packs): racks, presets, clips, sets, samples
     disk     a sampler disk image or CD (Akai, Ensoniq, Roland, E-mu,
              Kurzweil; readers merged from SECTOR-9)
   plus the managed sample library (Documents\MPC3060\Samples) and the import
   history with undo. Settings live in Documents\MPC3060\Library\, not in the
   project: the library is the same in every project.
   ============================================================================= */

enum class LibKind { Dir = 0, Audio, Live, Groove, Disk, Program, Midi, Other };

inline LibKind libKindOf (const juce::File& f)
{
    if (f.isDirectory())
        return LibKind::Dir;

    const auto e = f.getFileExtension().toLowerCase();
    if (e == ".wav" || e == ".aif" || e == ".aiff" || e == ".flac" || e == ".ogg")
        return LibKind::Audio;
    if (e == ".adg" || e == ".adv" || e == ".alc" || e == ".als")
        return LibKind::Live;
    if (e == ".agr")
        return LibKind::Groove;
    if (e == ".iso" || e == ".bin" || e == ".img" || e == ".ima" || e == ".hfe" || e == ".efe" || e == ".ede"
        || e == ".eda" || e == ".gkh" || e == ".out" || e == ".s50" || e == ".s55" || e == ".s33" || e == ".w30"
        || e == ".krz" || e == ".k25" || e == ".k26")
        return LibKind::Disk;
    if (e == ".mpcprog")
        return LibKind::Program;
    if (e == ".mid" || e == ".midi")
        return LibKind::Midi;
    return LibKind::Other;
}

inline const char* libKindName (LibKind k)
{
    switch (k)
    {
        case LibKind::Dir:     return "dir";
        case LibKind::Audio:   return "audio";
        case LibKind::Live:    return "live";
        case LibKind::Groove:  return "groove";
        case LibKind::Disk:    return "disk";
        case LibKind::Program: return "program";
        case LibKind::Midi:    return "midi";
        default:               return "other";
    }
}

struct LibSource
{
    juce::String id;          // "f1", "abl-core", "d3"
    juce::String kind;        // folder | ableton | disk
    juce::String name;
    juce::File   path;
    bool         builtin = false;
};

/* A mounted disk image. Shared so a load running on a worker keeps it alive
   even if the user unmounts it meanwhile. */
struct MountedDisk
{
    std::shared_ptr<disk::Image> image;
    juce::String error;
    bool busy = false;
};

struct IndexEntry
{
    juce::String path, name, lower, sourceId;
    LibKind kind = LibKind::Other;
};

/* What the managed library knows about one of its files (they are stored
   under a content hash, so the name and origin live here). */
struct SampleMeta
{
    juce::String name, file, source;
    juce::int64  added = 0;
};

struct SlotBefore
{
    int               slot = 0;
    PadSnapshot       pad;
    const SampleData* sample = nullptr;   // arena entries live as long as the processor
    bool              missing = false;
};

struct ImportRecord
{
    int          id = 0;
    juce::String what, source;
    juce::int64  when = 0;
    std::vector<SlotBefore> before;
    bool         undone = false;
    bool         notes = false;            // also changed sequences (undo those with the sequencer's UNDO)
};

/* Audition clip: stereo at its own rate, played on top of the output. */
struct PreviewClip
{
    juce::AudioBuffer<float> buffer;
    double rate = 44100.0;
};

class LibraryState
{
public:
    LibraryState();
    ~LibraryState();

    static juce::File folder();               // Documents\MPC3060\Library
    void load();
    void save() const;
    void loadMeta();
    void saveMeta();

    std::vector<LibSource> sources;
    std::map<juce::String, MountedDisk> disks;     // by source id
    int nextId = 1;

    std::map<juce::String, SampleMeta> meta;       // by library file name
    bool metaDirty = false;

    std::vector<ImportRecord> history;
    int nextHistoryId = 1;

    // Search index (built on a worker).
    juce::CriticalSection indexLock;
    std::vector<IndexEntry> index;
    std::atomic<bool> indexing { false };
    std::atomic<int>  indexed { 0 };
    void startIndex();
    void stopIndex();

private:
    class Indexer;
    std::unique_ptr<Indexer> indexer;
};
} // namespace mpc
