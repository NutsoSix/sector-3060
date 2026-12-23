#pragma once

#include <juce_gui_extra/juce_gui_extra.h>

#include <optional>
#include "NativePopups.h"   // file windows stay above the DAW

class MPC3060AudioProcessor;
class MPC3060AudioProcessorEditor;

/* =============================================================================
   CLASSIC SEQ pop-out windows (v1.5.0): SEQUENCE / MIDI, SWING / TIMING
   CORRECT and PROGRAM. Each is a real desktop window with its own web view on
   Source/ui/public/pop.html (#seq, #swing, #program); all of them talk to the
   one processor through seqCommand(). The editor owns them, so they close
   with the plugin window. Size and place are remembered in the plugin state.
   Docked, the same page is shown inside the main window (MainPages.h).
   ============================================================================= */
class PopWindow : public juce::DocumentWindow
{
public:
    PopWindow (MPC3060AudioProcessorEditor& owner, MPC3060AudioProcessor& processor,
               const juce::String& page, bool docked = false);
    ~PopWindow() override;

    void closeButtonPressed() override;
    void moved() override;
    void resized() override;

    const juce::String& getPage() const noexcept { return page; }

    static juce::String titleFor (const juce::String& page);
    static std::optional<juce::WebBrowserComponent::Resource> resourceFor (const juce::String& url);

private:
    void saveBounds();

    MPC3060AudioProcessorEditor& owner;
    MPC3060AudioProcessor& processor;
    juce::String page;
    std::unique_ptr<juce::WebBrowserComponent> web;
    std::unique_ptr<nativepopups::OwnedFileChooser> chooser;
    bool ready = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PopWindow)
};
