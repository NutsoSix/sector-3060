#pragma once
#include <juce_core/juce_core.h>
#include <memory>
#include "disk/DiskImage.h"

/* =============================================================================
   Ableton Live devices and sets as an S-9 "disk" (SECTOR 3060).

   .adg / .adv / .als / .alc open in the S-9 engine like a disk image. Every
   Simpler / Sampler / Drum Sampler keeps all of its zones: key splits,
   velocity layers, the active sample selector, root keys, tuning, start /
   end, sustain loops, level, pan and the volume envelope.

   Programs on the "disk":
     KIT <name>   a Drum Rack: each pad answers its own note with every zone
                  of its instrument (velocity layers stay layers)
     <pad name>   a pad that holds a multi-sample instrument, keymapped
     <name>       an instrument or Instrument Rack (chain key / velocity
                  zones included); in a Live Set, one per MIDI track
   ============================================================================= */

namespace mpc
{
bool isAbletonDeviceFile (const juce::File&);
std::unique_ptr<disk::Image> openAbletonAsDisk (const juce::File&, juce::String& error);
std::unique_ptr<disk::Image> openAbletonText (const juce::String& xml, const juce::String& label,
                                              const juce::File& folder, juce::String& error);   // tests
}
