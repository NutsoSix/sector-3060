#pragma once

// SECTOR 3060 1.6.0 - the REF SYS window: the master's REFERENCE SYSTEM
// (dsp/ReferenceSystem.h, before the limiter). A native window with the
// ref_on switch and the Room / Stage / Wall Bass / Mix knobs, bound to the
// host parameters, opened by the faceplate's REF SYS chip (openWindow "refsys").

#include <juce_gui_basics/juce_gui_basics.h>

class MPC3060AudioProcessorEditor;
class MPC3060AudioProcessor;

class RefSysWindow final : public juce::DocumentWindow
{
public:
    RefSysWindow (MPC3060AudioProcessorEditor& owner, MPC3060AudioProcessor& processor, bool docked = false);
    ~RefSysWindow() override;
    void closeButtonPressed() override;
    void activeWindowStatusChanged() override;
    void visibilityChanged() override;

private:
    void useSoftwareRenderer();
    class Content;
    MPC3060AudioProcessorEditor& owner;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RefSysWindow)
};
