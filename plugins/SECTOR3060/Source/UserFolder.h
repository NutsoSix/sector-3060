#pragma once
#include <juce_core/juce_core.h>

/* The user's Documents folder. The tests set SECTOR3060_DOCUMENTS to a folder of their own, so they
   never write into the user's sample library. */
inline juce::File userDocuments()
{
    const auto own = juce::SystemStats::getEnvironmentVariable ("SECTOR3060_DOCUMENTS", {});
    return own.isNotEmpty() ? juce::File (own) : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
}
