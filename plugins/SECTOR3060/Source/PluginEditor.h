#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_extra/juce_gui_extra.h>

#include <optional>

#include "PluginProcessor.h"
#include "NativePopups.h"   // file windows stay above the DAW
#include "PopWindow.h"
#include "MainPages.h"
#include "S9Host.h"
#include "RefSysWindow.h"

#include <map>

/* WebView editor for MPC 3060.

   Member order is load-bearing (validate-webview-member-order.ps1):
   relays first, then the WebBrowserComponent, then the attachments. JUCE tears
   members down in reverse declaration order, so attachments die before the
   web view and the relays outlive both. */
class MPC3060AudioProcessorEditor : public juce::AudioProcessorEditor
{
public:
    explicit MPC3060AudioProcessorEditor (MPC3060AudioProcessor&);
    ~MPC3060AudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    // ---- CLASSIC SEQ pop-out windows (v1.5.0) ------------------------------
    void showS9Page (int s9Page);                    // the open S-9 ENGINE page: this page of it (-1 = as it is), our pad
    void chooseForS9 (const juce::String& what);     // file windows of the main page's S-9 side: "disk", "folder", "wav"
    void openPopWindow (const juce::String& page);   // in the main window, unless it is open as its own
    void openOwnWindow (const juce::String& page);
    void showPads();
    void closePopWindow (const juce::String& page);
    juce::var startDragMidi (int seqIndex, int track, bool baked, juce::Component* source);
    juce::var startDragToDaw (const juce::String& kind, int index);
    void chooseSampleForProgramPad (int program, int pad);
    void chooseProgramFile (int program);

private:
    static constexpr int    kPlateW  = 1280;   // 80 cells × 16 px (v3 "XL" plate)
    static constexpr int    kPlateH  = 704;    // 44 cells × 16 px
    static constexpr double kAspect  = (double) kPlateW / (double) kPlateH;
    static constexpr double kMinUiScale = 0.6;
    static constexpr double kMaxUiScale = 1.75;

    void snapWindowToAspect();
    void setUiScaleAndSize (double scale);
    void chooseSampleForPad (int pad);
    void chooseNamModel();
    void showImportError (const juce::String& message);
    std::optional<juce::WebBrowserComponent::Resource> getResource (const juce::String& url);
    static juce::WebBrowserComponent::Resource makeResource (const char* data, int size,
                                                             const juce::String& mime);

    MPC3060AudioProcessor& audioProcessor;

    // ---- parameter relays (declared before the web view) --------------------
    juce::WebComboBoxRelay engineModeRelay      { "engine_mode" };
    juce::WebSliderRelay   masterClockRelay     { "master_clock" };
    juce::WebSliderRelay   driveRelay           { "drive" };
    juce::WebSliderRelay   compandRelay         { "compand" };
    juce::WebSliderRelay   jitterRelay          { "dac_jitter" };
    juce::WebSliderRelay   cutoffRelay          { "filter_cutoff" };
    juce::WebSliderRelay   resonanceRelay       { "resonance" };
    juce::WebSliderRelay   swingRelay           { "swing" };
    juce::WebSliderRelay   tuningRelay          { "tuning" };
    juce::WebSliderRelay   decayRelay           { "decay" };
    juce::WebSliderRelay   timestretchRelay     { "timestretch" };
    juce::WebSliderRelay   formantRelay         { "formant" };
    juce::WebSliderRelay   punchRelay           { "punch" };
    juce::WebComboBoxRelay matrixDestRelay      { "matrix_dest" };
    juce::WebSliderRelay   matrixAmountRelay    { "matrix_amount" };

    std::unique_ptr<juce::WebBrowserComponent> webView;

    // ---- parameter attachments (declared after the web view) ----------------
    std::unique_ptr<juce::WebComboBoxParameterAttachment> engineModeAttachment;
    std::unique_ptr<juce::WebSliderParameterAttachment>   masterClockAttachment;
    std::unique_ptr<juce::WebSliderParameterAttachment>   driveAttachment;
    std::unique_ptr<juce::WebSliderParameterAttachment>   compandAttachment;
    std::unique_ptr<juce::WebSliderParameterAttachment>   jitterAttachment;
    std::unique_ptr<juce::WebSliderParameterAttachment>   cutoffAttachment;
    std::unique_ptr<juce::WebSliderParameterAttachment>   resonanceAttachment;
    std::unique_ptr<juce::WebSliderParameterAttachment>   swingAttachment;
    std::unique_ptr<juce::WebSliderParameterAttachment>   tuningAttachment;
    std::unique_ptr<juce::WebSliderParameterAttachment>   decayAttachment;
    std::unique_ptr<juce::WebSliderParameterAttachment>   timestretchAttachment;
    std::unique_ptr<juce::WebSliderParameterAttachment>   formantAttachment;
    std::unique_ptr<juce::WebSliderParameterAttachment>   punchAttachment;
    std::unique_ptr<juce::WebComboBoxParameterAttachment> matrixDestAttachment;
    std::unique_ptr<juce::WebSliderParameterAttachment>   matrixAmountAttachment;

    // ---- file choosers ------------------------------------------------------
    std::unique_ptr<nativepopups::OwnedFileChooser> fileChooser;
    juce::File lastSampleDir;
    juce::File lastDiskDir;
    bool fileChooserOpen = false;
    bool dragInProgress = false;

    int gripStartW = 0;
    int gripStartH = 0;

    // Last member: the pop-out windows go first when the editor closes.
    std::map<juce::String, std::unique_ptr<PopWindow>> popWindows;
    std::unique_ptr<S9Window> s9Window;   // SECTOR 3060: the S-9 ENGINE window
    std::unique_ptr<RefSysWindow> refSysWindow;   // 1.6.0: the REF SYS window

    // The pages inside the main window, built on first use and kept until the editor closes.
    std::unique_ptr<juce::DocumentWindow> makeDocked (const juce::String& page);
    juce::DocumentWindow* ownWindowFor (const juce::String& page) const;
    std::map<juce::String, std::unique_ptr<juce::DocumentWindow>> dockedPages;
    std::unique_ptr<MainPages> mainPages;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MPC3060AudioProcessorEditor)
};
