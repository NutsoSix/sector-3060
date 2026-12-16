#pragma once

#include <juce_core/juce_core.h>

#include <vector>

/* =============================================================================
   Ableton Live preset reader (v1.4.1).

   .adg (Drum Rack / Instrument Rack), .adv (Simpler / Sampler) and .alc (clip)
   files are gzip-compressed XML. Each sample sits in a SampleRef/FileRef:
     Live 11/12:  <Path Value="C:/…/Kick.wav"/>, <RelativePath Value="…"/>
     Live 9/10:   <Name Value="Kick.wav"/>, <Data>hex of the UTF-16 path</Data>,
                  <RelativePath><RelativePathElement Dir="…"/>…</RelativePath>
   A Drum Rack pad stores its note inverted: ReceivingNote = 128 - MIDI note, so
   C1 (36), the bottom-left pad, is stored as 92. The pad index is note - 36,
   which is the same note map this plugin uses for its own pads.

   Parsing only: finding the files on disk is the processor's job.
   ============================================================================= */

namespace mpc
{
struct AbletonSampleRef
{
    int          padIndex = -1;    // Drum Rack pad (note - 36), -1 = not a drum pad
    juce::String path;             // absolute path if the preset stored one
    juce::String relativePath;     // relative path (Live 11+ string or Live 10 elements)
    juce::String name;             // file name
};

/* gzip -> text; plain XML passes through untouched. */
inline juce::String decompressAbletonData (const void* data, size_t size)
{
    if (data == nullptr || size < 2)
        return {};

    const auto* bytes = static_cast<const unsigned char*> (data);

    if (bytes[0] == 0x1f && bytes[1] == 0x8b)
    {
        juce::MemoryInputStream raw (data, size, false);
        juce::GZIPDecompressorInputStream gz (&raw, false,
                                              juce::GZIPDecompressorInputStream::gzipFormat);
        juce::MemoryOutputStream out;
        out.writeFromInputStream (gz, 64 * 1024 * 1024);
        return out.toString();
    }

    return juce::String::fromUTF8 (static_cast<const char*> (data), (int) size);
}

namespace detail
{
inline const juce::XmlElement* findFirst (const juce::XmlElement& root, const juce::String& tag)
{
    if (root.hasTagName (tag))
        return &root;

    for (auto* child : root.getChildIterator())
        if (auto* hit = findFirst (*child, tag))
            return hit;

    return nullptr;
}

inline void findAll (const juce::XmlElement& root, const juce::String& tag,
                     std::vector<const juce::XmlElement*>& out)
{
    if (root.hasTagName (tag))
    {
        out.push_back (&root);
        return; // a SampleRef never nests another
    }

    for (auto* child : root.getChildIterator())
        findAll (*child, tag, out);
}

inline juce::String valueOf (const juce::XmlElement* e)
{
    return e != nullptr ? e->getStringAttribute ("Value") : juce::String();
}

/* Live 9/10 on Windows: <Data> holds the absolute path as hex UTF-16LE. */
inline juce::String decodeDataPath (const juce::XmlElement* data)
{
    if (data == nullptr)
        return {};

    const auto hex = data->getAllSubText().removeCharacters (" \t\r\n");

    if (hex.length() < 8 || hex.length() % 4 != 0)
        return {};

    juce::String path;

    for (int i = 0; i + 3 < hex.length(); i += 4)
    {
        const int lo = hex.substring (i, i + 2).getHexValue32();
        const int hi = hex.substring (i + 2, i + 4).getHexValue32();
        const auto c = (juce::juce_wchar) (lo | (hi << 8));

        if (c == 0)
            break;

        path += juce::String::charToString (c);
    }

    // Only trust it if it looks like a Windows path.
    return (path.length() > 3 && path[1] == ':') ? path : juce::String();
}

inline AbletonSampleRef readSampleRef (const juce::XmlElement& sampleRef)
{
    AbletonSampleRef r;
    const auto* fileRef = findFirst (sampleRef, "FileRef");
    const auto& base = fileRef != nullptr ? *fileRef : sampleRef;

    r.path = valueOf (findFirst (base, "Path"));
    r.name = valueOf (findFirst (base, "Name"));

    if (const auto* rel = findFirst (base, "RelativePath"))
    {
        r.relativePath = rel->getStringAttribute ("Value");

        if (r.relativePath.isEmpty())
        {
            juce::StringArray dirs;
            for (auto* child : rel->getChildIterator())
                if (child->hasTagName ("RelativePathElement"))
                    dirs.add (child->getStringAttribute ("Dir"));

            if (! dirs.isEmpty() && r.name.isNotEmpty())
                r.relativePath = dirs.joinIntoString ("/") + "/" + r.name;
        }
    }

    if (r.path.isEmpty())
        r.path = decodeDataPath (findFirst (base, "Data"));

    r.path = r.path.replaceCharacter ('\\', '/');
    r.relativePath = r.relativePath.replaceCharacter ('\\', '/');

    if (r.name.isEmpty())
        r.name = (r.path.isNotEmpty() ? r.path : r.relativePath).fromLastOccurrenceOf ("/", false, false);

    return r;
}
} // namespace detail

/* Every sample the preset references, in document order. Drum Rack pads carry
   their pad index (note - 36, may lie outside 0…63 for odd notes). */
inline std::vector<AbletonSampleRef> parseAbletonPreset (const juce::String& xmlText)
{
    std::vector<AbletonSampleRef> refs;

    const auto xml = juce::XmlDocument::parse (xmlText);
    if (xml == nullptr)
        return refs;

    std::vector<const juce::XmlElement*> branches;
    std::vector<const juce::XmlElement*> branchPresets;
    detail::findAll (*xml, "DrumBranchPreset", branchPresets);

    if (branchPresets.empty())
        detail::findAll (*xml, "DrumBranch", branches);
    else
        branches = branchPresets;

    for (const auto* branch : branches)
    {
        std::vector<const juce::XmlElement*> sampleRefs;
        detail::findAll (*branch, "SampleRef", sampleRefs);

        if (sampleRefs.empty())
            continue;

        auto r = detail::readSampleRef (*sampleRefs.front());

        if (const auto* note = detail::findFirst (*branch, "ReceivingNote"))
        {
            const int stored = note->getIntAttribute ("Value", -1);
            if (stored >= 0 && stored <= 128)
                r.padIndex = (128 - stored) - 36;
        }

        if (r.path.isNotEmpty() || r.relativePath.isNotEmpty() || r.name.isNotEmpty())
            refs.push_back (r);
    }

    if (! refs.empty())
        return refs;

    // Not a Drum Rack: Simpler / Sampler / clip — every sample, in order.
    std::vector<const juce::XmlElement*> sampleRefs;
    detail::findAll (*xml, "SampleRef", sampleRefs);

    for (const auto* s : sampleRefs)
    {
        auto r = detail::readSampleRef (*s);
        if (r.path.isNotEmpty() || r.relativePath.isNotEmpty() || r.name.isNotEmpty())
            refs.push_back (r);
    }

    return refs;
}
} // namespace mpc
