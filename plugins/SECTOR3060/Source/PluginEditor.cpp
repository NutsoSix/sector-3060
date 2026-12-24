#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "BinaryData.h"
#include "S9/S9Processor.h"

#include <juce_gui_extra/juce_gui_extra.h>

#include <cstring>
#include <vector>

namespace
{
constexpr int kNumPads = mpc::kNumPads;

juce::String uiScaleProperty() { return "uiScale"; }
} // namespace

//==============================================================================
MPC3060AudioProcessorEditor::MPC3060AudioProcessorEditor (MPC3060AudioProcessor& p)
    : AudioProcessorEditor (&p), audioProcessor (p)
{
    auto options = juce::WebBrowserComponent::Options{}
        .withNativeIntegrationEnabled()
        .withKeepPageLoadedWhenBrowserIsHidden()   // back from another page: as it was left, no reload
#if JUCE_WINDOWS
        .withBackend (juce::WebBrowserComponent::Options::Backend::webview2)
        .withWinWebView2Options (
            juce::WebBrowserComponent::Options::WinWebView2{}
                .withUserDataFolder (juce::File::getSpecialLocation (juce::File::SpecialLocationType::tempDirectory))
                .withBackgroundColour (juce::Colour (0xff08090b)))
#endif
        .withOptionsFrom (engineModeRelay)
        .withOptionsFrom (masterClockRelay)
        .withOptionsFrom (driveRelay)
        .withOptionsFrom (compandRelay)
        .withOptionsFrom (jitterRelay)
        .withOptionsFrom (cutoffRelay)
        .withOptionsFrom (resonanceRelay)
        .withOptionsFrom (swingRelay)
        .withOptionsFrom (tuningRelay)
        .withOptionsFrom (decayRelay)
        .withOptionsFrom (timestretchRelay)
        .withOptionsFrom (formantRelay)
        .withOptionsFrom (punchRelay)
        .withOptionsFrom (matrixDestRelay)
        .withOptionsFrom (matrixAmountRelay)
        .withResourceProvider ([this] (const auto& url) { return getResource (url); })

        // ---- state polling --------------------------------------------------
        .withNativeFunction ("getSnapshot",
            [this] (const juce::Array<juce::var>&, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (audioProcessor.getSnapshot());
            })
        .withNativeFunction ("getPadState",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (audioProcessor.getPadState (args.size() >= 1 ? (int) args[0] : 0));
            })
        .withNativeFunction ("setPadState",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                if (args.size() >= 2)
                    complete (audioProcessor.setPadState ((int) args[0], args[1]));
                else
                    complete (juce::var());
            })
        .withNativeFunction ("capturePadMemory",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (audioProcessor.capturePadMemory (args.size() >= 1 ? (int) args[0] : 0));
            })
        .withNativeFunction ("clearPadMemory",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (audioProcessor.clearPadMemory (args.size() >= 1 ? (int) args[0] : 0));
            })
        .withNativeFunction ("getPeaks",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (audioProcessor.getPeaks (args.size() >= 1 ? (int) args[0] : 0,
                                                   args.size() >= 2 ? (int) args[1] : 256));
            })
        .withNativeFunction ("getMeter",
            [this] (const juce::Array<juce::var>&, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (audioProcessor.getMeter());
            })
        .withNativeFunction ("getNamInfo",
            [this] (const juce::Array<juce::var>&, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (audioProcessor.getNamInfo());
            })
        .withNativeFunction ("getMatrixState",
            [this] (const juce::Array<juce::var>&, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (audioProcessor.getMatrixState());
            })
        .withNativeFunction ("selectMatrixDest",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (audioProcessor.selectMatrixDest (args.size() >= 1 ? (int) args[0] : 0));
            })
        .withNativeFunction ("rememberMatrixAmount",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (audioProcessor.rememberMatrixAmount (
                    args.size() >= 1 ? (float) (double) args[0] : 0.0f));
            })

        // ---- transport / pads ------------------------------------------------
        .withNativeFunction ("triggerPad",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                if (args.size() >= 1)
                    audioProcessor.triggerPad ((int) args[0],
                                               args.size() >= 2 ? (float) (double) args[1] : 1.0f);
                complete ({});
            })
        .withNativeFunction ("setPadSource",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                if (args.size() >= 1)
                    audioProcessor.setPadSource ((int) args[0]);
                complete (audioProcessor.getPadSource());
            })
        .withNativeFunction ("setBank",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                if (args.size() >= 1)
                    audioProcessor.setBank ((int) args[0]);
                complete ({});
            })
        .withNativeFunction ("setSelectedPad",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                if (args.size() >= 1)
                    audioProcessor.selectPad ((int) args[0]);
                complete ({});
            })
        .withNativeFunction ("panic",
            [this] (const juce::Array<juce::var>&, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                audioProcessor.panic();
                complete ({});
            })

        // ---- sample library --------------------------------------------------
        .withNativeFunction ("chooseSampleFile",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                if (args.size() >= 1)
                    chooseSampleForPad ((int) args[0]);
                complete ({});
            })
        .withNativeFunction ("importSampleData",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                if (args.size() >= 3)
                    complete (audioProcessor.importSampleFromBase64 ((int) args[0],
                                                                     args[1].toString(),
                                                                     args[2].toString()));
                else
                    complete (juce::var());
            })
        // ---- Ableton / DAW exchange --------------------------------------------
        .withNativeFunction ("dragToDaw",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (startDragToDaw (args.size() >= 1 ? args[0].toString() : juce::String ("pad"),
                                          args.size() >= 2 ? (int) args[1] : 0));
            })
        .withNativeFunction ("importAbletonPreset",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                if (args.size() >= 3)
                    complete (audioProcessor.importAbletonPreset ((int) args[0],
                                                                  args[1].toString(),
                                                                  args[2].toString()));
                else
                    complete (juce::var());
            })
        // ---- CLASSIC SEQ (v1.5.0) ----------------------------------------------
        .withNativeFunction ("openWindow",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                const auto page = args.size() >= 1 ? args[0].toString() : juce::String ("seq");
                const bool own = args.size() >= 2 && (bool) args[1];
                const int s9Page = args.size() >= 3 ? (int) args[2] : -1;    // "s9": which of the engine's pages
                juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MPC3060AudioProcessorEditor> (this), page, own, s9Page]
                {
                    if (safe != nullptr)
                    {
                        if (own) safe->openOwnWindow (page); else safe->openPopWindow (page);
                        if (page == "s9" && s9Page >= 0) safe->showS9Page (s9Page);
                    }
                });
                complete ({});
            })
        .withNativeFunction ("seq",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (audioProcessor.seqCommand (args.size() >= 1 ? args[0].toString() : juce::String(),
                                                     args.size() >= 2 ? args[1] : juce::var()));
            })
        .withNativeFunction ("s9Choose",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                chooseForS9 (args.size() >= 1 ? args[0].toString() : juce::String ("disk"));
                complete ({});
            })
        // ---- MPC groove -------------------------------------------------------
        .withNativeFunction ("getGrooveState",
            [this] (const juce::Array<juce::var>&, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (audioProcessor.getGrooveState());
            })
        .withNativeFunction ("setGrooveState",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (audioProcessor.setGrooveState (args.size() >= 1 ? args[0] : juce::var()));
            })
        .withNativeFunction ("applyGrooveLayout",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                complete (audioProcessor.applyGrooveLayout (args.size() >= 1 ? (int) args[0] : 0));
            })
        .withNativeFunction ("clearPad",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                if (args.size() >= 1)
                    audioProcessor.clearPad ((int) args[0]);
                complete ({});
            })
        .withNativeFunction ("clearAllPads",
            [this] (const juce::Array<juce::var>&, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                audioProcessor.clearAllPads();
                complete ({});
            })

        // ---- NAM matrix -------------------------------------------------------
        .withNativeFunction ("loadNamModel",
            [this] (const juce::Array<juce::var>&, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                chooseNamModel();
                complete ({});
            })
        .withNativeFunction ("loadNamModelData",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                if (args.size() >= 2)
                    audioProcessor.loadNamModelFromData (args[0].toString(), args[1].toString());

                complete (audioProcessor.getNamInfo());
            })
        .withNativeFunction ("clearNamModel",
            [this] (const juce::Array<juce::var>&, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                audioProcessor.setNamModel ({}, 0);
                complete (audioProcessor.getNamInfo());
            })

        // ---- window / scaling --------------------------------------------------
        .withNativeFunction ("setUiScale",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                if (args.size() >= 1)
                    setUiScaleAndSize ((double) args[0]);
                complete ({});
            })
        .withNativeFunction ("resizeGripStart",
            [this] (const juce::Array<juce::var>&, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                gripStartW = getWidth();
                gripStartH = getHeight();
                complete ({});
            })
        .withNativeFunction ("resizeGrip",
            [this] (const juce::Array<juce::var>& args, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                if (args.size() >= 1 && gripStartW > 0)
                {
                    const int lo = juce::roundToInt (kPlateW * kMinUiScale);
                    const int hi = juce::roundToInt (kPlateW * kMaxUiScale);
                    const int newW = juce::jlimit (lo, hi, gripStartW + (int) args[0]);
                    setSize (newW, juce::roundToInt (newW / kAspect));
                }
                complete ({});
            })
        .withNativeFunction ("resizeGripEnd",
            [this] (const juce::Array<juce::var>&, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                if (gripStartW > 0 && getWidth() > 0)
                {
                    const auto scale = juce::jlimit (kMinUiScale, kMaxUiScale,
                                                     (double) getWidth() / kPlateW);
                    audioProcessor.apvts.state.setProperty (uiScaleProperty(), scale, nullptr);
                }

                gripStartW = gripStartH = 0;
                complete ({});
            })
        .withNativeFunction ("getUiPrefs",
            [this] (const juce::Array<juce::var>&, juce::WebBrowserComponent::NativeFunctionCompletion complete)
            {
                auto* prefs = new juce::DynamicObject();
                prefs->setProperty ("uiScale",
                    (double) audioProcessor.apvts.state.getProperty (uiScaleProperty(), 1.0));
                prefs->setProperty ("minScale", kMinUiScale);
                prefs->setProperty ("maxScale", kMaxUiScale);
                complete (juce::var (prefs));
            });

    webView = std::make_unique<juce::WebBrowserComponent> (std::move (options));
    addAndMakeVisible (*webView);

    if (auto* engineParam = audioProcessor.apvts.getParameter ("engine_mode"))
        engineModeAttachment = std::make_unique<juce::WebComboBoxParameterAttachment> (
            *engineParam, engineModeRelay, audioProcessor.apvts.undoManager);

    auto attachSlider = [this] (const char* id, juce::WebSliderRelay& relay,
                                std::unique_ptr<juce::WebSliderParameterAttachment>& target)
    {
        if (auto* param = audioProcessor.apvts.getParameter (id))
            target = std::make_unique<juce::WebSliderParameterAttachment> (
                *param, relay, audioProcessor.apvts.undoManager);
    };

    attachSlider ("master_clock",  masterClockRelay,  masterClockAttachment);
    attachSlider ("drive",         driveRelay,        driveAttachment);
    attachSlider ("compand",       compandRelay,      compandAttachment);
    attachSlider ("dac_jitter",    jitterRelay,       jitterAttachment);
    attachSlider ("filter_cutoff", cutoffRelay,       cutoffAttachment);
    attachSlider ("resonance",     resonanceRelay,    resonanceAttachment);
    attachSlider ("swing",         swingRelay,        swingAttachment);
    attachSlider ("tuning",        tuningRelay,       tuningAttachment);
    attachSlider ("decay",         decayRelay,        decayAttachment);
    attachSlider ("timestretch",   timestretchRelay,  timestretchAttachment);
    attachSlider ("formant",       formantRelay,      formantAttachment);
    attachSlider ("punch",         punchRelay,        punchAttachment);
    attachSlider ("matrix_amount", matrixAmountRelay, matrixAmountAttachment);

    if (auto* matrixParam = audioProcessor.apvts.getParameter ("matrix_dest"))
        matrixDestAttachment = std::make_unique<juce::WebComboBoxParameterAttachment> (
            *matrixParam, matrixDestRelay, audioProcessor.apvts.undoManager);

    setResizable (true, true);
    setResizeLimits (juce::roundToInt (kPlateW * kMinUiScale), juce::roundToInt (kPlateH * kMinUiScale),
                     juce::roundToInt (kPlateW * kMaxUiScale), juce::roundToInt (kPlateH * kMaxUiScale));

    if (auto* bc = getConstrainer())
        bc->setFixedAspectRatio (kAspect);

    const double uiScale = juce::jlimit (kMinUiScale, kMaxUiScale,
        (double) audioProcessor.apvts.state.getProperty (uiScaleProperty(), 1.0));

    setSize (juce::roundToInt (kPlateW * uiScale), juce::roundToInt (kPlateH * uiScale));

    webView->goToURL (juce::WebBrowserComponent::getResourceProviderRoot());

    // Test hook: SECTOR3060_OPEN=<page> opens a window at start (screenshot checks).
    if (const auto testPage = juce::SystemStats::getEnvironmentVariable ("SECTOR3060_OPEN", {}); testPage.isNotEmpty())
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MPC3060AudioProcessorEditor> (this), testPage]
        {
            if (safe != nullptr)
                safe->openOwnWindow (testPage);
        });

    // Pop-out windows that were open when the plugin window last closed.
    for (const auto* page : { "seq", "swing", "program", "anvil", "library", "s9", "refsys" })
        if ((bool) audioProcessor.apvts.state.getProperty (juce::Identifier (juce::String ("open_") + page), false))
        {
            const juce::String name (page);
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MPC3060AudioProcessorEditor> (this), name]
            {
                if (safe != nullptr)
                    safe->openOwnWindow (name);
            });
        }
}

MPC3060AudioProcessorEditor::~MPC3060AudioProcessorEditor()
{
    mainPages.reset();
    dockedPages.clear();
    refSysWindow.reset();
    s9Window.reset();
    popWindows.clear();
}

//==============================================================================
// Pages inside the main window
//==============================================================================

std::unique_ptr<juce::DocumentWindow> MPC3060AudioProcessorEditor::makeDocked (const juce::String& page)
{
    if (page == "s9")     return std::make_unique<S9Window> (*this, audioProcessor, true);
    if (page == "refsys") return std::make_unique<RefSysWindow> (*this, audioProcessor, true);
    return std::make_unique<PopWindow> (*this, audioProcessor, page, true);
}

juce::DocumentWindow* MPC3060AudioProcessorEditor::ownWindowFor (const juce::String& page) const
{
    if (page == "s9")     return s9Window.get();
    if (page == "refsys") return refSysWindow.get();
    if (auto it = popWindows.find (page); it != popWindows.end()) return it->second.get();
    return nullptr;
}

void MPC3060AudioProcessorEditor::openPopWindow (const juce::String& pageIn)
{
    static const std::vector<MainPages::Tab> tabs { { "", "PADS" }, { "seq", "SEQUENCE" }, { "swing", "SWING" }, { "program", "PROGRAM" }, { "anvil", "ANVIL" }, { "library", "LIBRARY" }, { "s9", "S-9 ENGINE" }, { "refsys", "REF SYS" } };
    juce::String page ("seq");
    for (const auto& t : tabs)
        if (t.page == pageIn && pageIn.isNotEmpty()) page = pageIn;

    // Already open as its own window: bring that one to the front.
    if (auto* w = ownWindowFor (page); w != nullptr && w->isVisible())
    {
        w->setMinimised (false);
        w->toFront (true);
        return;
    }

    if (mainPages == nullptr)
    {
        // Later, not inside the button's own click: OWN WINDOW removes the page.
        const auto later = [this] (void (*what) (MPC3060AudioProcessorEditor&, const juce::String&))
        {
            return [safe = juce::Component::SafePointer<MPC3060AudioProcessorEditor> (this), what] (const juce::String& p)
            {
                juce::MessageManager::callAsync ([safe, what, p] { if (safe != nullptr) what (*safe, p); });
            };
        };
        mainPages = std::make_unique<MainPages> (tabs,
            later ([] (MPC3060AudioProcessorEditor& e, const juce::String& p) { if (p.isEmpty()) e.showPads(); else e.openPopWindow (p); }),
            later ([] (MPC3060AudioProcessorEditor& e, const juce::String& p) { e.openOwnWindow (p); }));
        addChildComponent (*mainPages);
        mainPages->setBounds (getLocalBounds());
    }

    auto& docked = dockedPages[page];
    if (docked == nullptr)
        docked = makeDocked (page);
    mainPages->show (page, docked->getContentComponent());
    mainPages->setVisible (true);
    if (webView != nullptr)
        webView->setVisible (false);
    if (page == "s9")
        showS9Page (-1);      // the pad selected on the main page
}

void MPC3060AudioProcessorEditor::showS9Page (int s9Page)
{
    auto* w = s9Window != nullptr && s9Window->isVisible() ? s9Window.get() : nullptr;
    if (w == nullptr)
        if (auto it = dockedPages.find ("s9"); it != dockedPages.end())
            w = dynamic_cast<S9Window*> (it->second.get());
    if (w != nullptr)
        w->showPage (s9Page, audioProcessor.getSelectedPad());    // one selected pad for both
}

/* The S-9 side of the main page: MOUNT, LOAD FOLDER and LOAD. */
void MPC3060AudioProcessorEditor::chooseForS9 (const juce::String& what)
{
    if (fileChooserOpen)
    {
        if (fileChooser != nullptr) fileChooser->bringToFront();
        return;
    }
    fileChooserOpen = true;
    const bool disk = what == "disk", folder = what == "folder";
    if (! lastSampleDir.isDirectory())
        lastSampleDir = audioProcessor.getSampleDirectory();
    fileChooser = std::make_unique<nativepopups::OwnedFileChooser> (disk ? "Mount sampler disk images" : folder ? "Folder of sounds (the first 16 load onto the S-9 pads)" : "Load a sound onto the S-9 pad",
                                                       disk ? lastDiskDir : lastSampleDir,
                                                       disk ? "*.iso;*.bin;*.img;*.efe;*.ede;*.eda;*.out;*.s50;*.s55;*.s33;*.w30;*.hfe;*.adg;*.adv;*.als;*.alc;*"
                                                            : "*.wav;*.aif;*.aiff;*.flac;*.ogg");
    const int flags = juce::FileBrowserComponent::openMode
                    | (folder ? juce::FileBrowserComponent::canSelectDirectories : juce::FileBrowserComponent::canSelectFiles)
                    | (disk ? juce::FileBrowserComponent::canSelectMultipleItems : 0);
    fileChooser->launchAsync (flags, [safe = juce::Component::SafePointer<MPC3060AudioProcessorEditor> (this), disk, folder, pad = audioProcessor.getSelectedPad()] (const juce::FileChooser& chooser)
    {
        if (safe == nullptr)
            return;
        safe->fileChooserOpen = false;
        const auto files = chooser.getResults();
        if (files.isEmpty())
            return;
        if (disk)
        {
            safe->lastDiskDir = files[0].getParentDirectory();
            juce::StringArray paths;
            for (const auto& f : files) paths.add (f.getFullPathName());
            safe->audioProcessor.s9Engine().mountAsync (paths, [safe] (int, juce::StringArray failed)
            {
                if (safe == nullptr) return;
                if (auto& changed = safe->audioProcessor.s9Engine().onLibraryChanged) changed();
                if (! failed.isEmpty()) safe->showImportError (failed.joinIntoString ("\n"));
            });
            return;
        }
        safe->lastSampleDir = folder ? files[0] : files[0].getParentDirectory();
        auto* o = new juce::DynamicObject();
        o->setProperty ("pad", pad);
        o->setProperty ("path", files[0].getFullPathName());
        const auto result = safe->audioProcessor.s9Load (juce::var (o));
        if (auto& changed = safe->audioProcessor.s9Engine().onLibraryChanged) changed();
        if (! (bool) result.getProperty ("ok", false))
            safe->showImportError (result.getProperty ("error", "Could not load the sound").toString());
    });
}

void MPC3060AudioProcessorEditor::showPads()
{
    // Back from the S-9 ENGINE pages: the pad chosen there stays the selected one.
    if (mainPages != nullptr && mainPages->page() == "s9")
        if (auto it = dockedPages.find ("s9"); it != dockedPages.end())
            if (auto* w = dynamic_cast<S9Window*> (it->second.get()); w != nullptr && w->selectedPad() >= 0)
                audioProcessor.selectPad (w->selectedPad());
    if (webView != nullptr)
        webView->setVisible (true);
    if (mainPages != nullptr)
    {
        mainPages->show ({}, nullptr);
        mainPages->setVisible (false);
    }
}

//==============================================================================
// CLASSIC SEQ pop-out windows
//==============================================================================

void MPC3060AudioProcessorEditor::openOwnWindow (const juce::String& pageIn)
{
    // It moves out of the main window: one place at a time.
    if (mainPages != nullptr && mainPages->page() == pageIn)
        showPads();
    dockedPages.erase (pageIn);

    // SECTOR 3060: the S-9 ENGINE window is the SECTOR-9 editor itself (native).
    if (pageIn == "s9")
    {
        if (s9Window == nullptr)
            s9Window = std::make_unique<S9Window> (*this, audioProcessor);
        s9Window->setVisible (true);
        s9Window->toFront (true);
        audioProcessor.apvts.state.setProperty ("open_s9", true, nullptr);
        return;
    }

    // 1.6.0: the REF SYS window (the master's reference system), native too.
    if (pageIn == "refsys")
    {
        if (refSysWindow == nullptr)
            refSysWindow = std::make_unique<RefSysWindow> (*this, audioProcessor);
        refSysWindow->setVisible (true);
        refSysWindow->toFront (true);
        audioProcessor.apvts.state.setProperty ("open_refsys", true, nullptr);
        return;
    }

    const auto page = (pageIn == "swing" || pageIn == "program" || pageIn == "library" || pageIn == "anvil") ? pageIn : juce::String ("seq");

    if (auto it = popWindows.find (page); it != popWindows.end() && it->second != nullptr)
    {
        it->second->setVisible (true);
        it->second->toFront (true);
        return;
    }

    popWindows[page] = std::make_unique<PopWindow> (*this, audioProcessor, page);
    audioProcessor.apvts.state.setProperty ("open_" + page, true, nullptr);
}

void MPC3060AudioProcessorEditor::closePopWindow (const juce::String& page)
{
    if (page == "s9")
    {
        // Deleted after this call returns: the window's own close button calls here.
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MPC3060AudioProcessorEditor> (this)]
        {
            if (safe != nullptr)
                safe->s9Window.reset();
        });
        if (s9Window != nullptr)
            s9Window->setVisible (false);
        audioProcessor.apvts.state.setProperty ("open_s9", false, nullptr);
        return;
    }
    if (page == "refsys")
    {
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MPC3060AudioProcessorEditor> (this)]
        {
            if (safe != nullptr)
                safe->refSysWindow.reset();
        });
        if (refSysWindow != nullptr)
            refSysWindow->setVisible (false);
        audioProcessor.apvts.state.setProperty ("open_refsys", false, nullptr);
        return;
    }
    popWindows.erase (page);
    audioProcessor.apvts.state.setProperty ("open_" + page, false, nullptr);
}

/* A sequence (or one track) as a .mid file, dragged out to the DAW. */
juce::var MPC3060AudioProcessorEditor::startDragMidi (int seqIndex, int track, bool baked,
                                                      juce::Component* source)
{
    auto* o = new juce::DynamicObject();
    juce::var result (o);

    if (dragInProgress)
    {
        o->setProperty ("ok", false);
        o->setProperty ("error", "A drag is already running");
        return result;
    }

    const auto file = audioProcessor.exportSequenceMidi (seqIndex, track, baked);

    if (! file.existsAsFile())
    {
        o->setProperty ("ok", false);
        o->setProperty ("error", "The sequence has no notes");
        return result;
    }

    o->setProperty ("path", file.getFullPathName());
    o->setProperty ("name", file.getFileName());

    dragInProgress = true;
    juce::Component::SafePointer<MPC3060AudioProcessorEditor> safeThis (this);

    const bool started = juce::DragAndDropContainer::performExternalDragDropOfFiles (
        juce::StringArray { file.getFullPathName() }, false, source != nullptr ? source : this,
        [safeThis]
        {
            if (safeThis != nullptr)
                safeThis->dragInProgress = false;
        });

    if (! started)
        dragInProgress = false;

    o->setProperty ("ok", started);
    return result;
}

void MPC3060AudioProcessorEditor::chooseSampleForProgramPad (int program, int pad)
{
    if (fileChooserOpen)
    {
        if (fileChooser != nullptr) fileChooser->bringToFront();
        return;
    }

    fileChooserOpen = true;

    if (! lastSampleDir.isDirectory())
        lastSampleDir = juce::File::getSpecialLocation (juce::File::userMusicDirectory);

    fileChooser = std::make_unique<nativepopups::OwnedFileChooser> ("Assign a sample to the pad", lastSampleDir,
                                                       "*.wav;*.aif;*.aiff;*.flac;*.ogg");

    juce::Component::SafePointer<MPC3060AudioProcessorEditor> safeThis (this);

    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis, program, pad] (const juce::FileChooser& chooser)
        {
            if (safeThis == nullptr)
                return;

            safeThis->fileChooserOpen = false;
            const auto file = chooser.getResult();
            if (! file.existsAsFile())
                return;

            safeThis->lastSampleDir = file.getParentDirectory();
            const auto r = safeThis->audioProcessor.importSampleToProgramPad (program, pad, file);

            if (! (bool) r.getProperty ("ok", false))
                safeThis->showImportError (r.getProperty ("error", "Could not import the sample").toString());
        });
}

void MPC3060AudioProcessorEditor::chooseProgramFile (int program)
{
    if (fileChooserOpen)
    {
        if (fileChooser != nullptr) fileChooser->bringToFront();
        return;
    }

    fileChooserOpen = true;

    auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                   .getChildFile ("SECTOR3060").getChildFile ("Programs");
    if (! dir.isDirectory())
        dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);

    fileChooser = std::make_unique<nativepopups::OwnedFileChooser> ("Load a program", dir, "*.mpcprog");

    juce::Component::SafePointer<MPC3060AudioProcessorEditor> safeThis (this);

    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis, program] (const juce::FileChooser& chooser)
        {
            if (safeThis == nullptr)
                return;

            safeThis->fileChooserOpen = false;
            const auto file = chooser.getResult();
            if (! file.existsAsFile())
                return;

            const auto r = safeThis->audioProcessor.loadProgramFile (program, file);
            if (! (bool) r.getProperty ("ok", false))
                safeThis->showImportError (r.getProperty ("error", "Could not load the program").toString());
        });
}

//==============================================================================
void MPC3060AudioProcessorEditor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff08090b));
}

void MPC3060AudioProcessorEditor::resized()
{
    if (webView != nullptr)
        webView->setBounds (getLocalBounds());
    if (mainPages != nullptr)
        mainPages->setBounds (getLocalBounds());

    snapWindowToAspect();
}

void MPC3060AudioProcessorEditor::snapWindowToAspect()
{
    if (getWidth() <= 0 || getHeight() <= 0)
        return;

    const double current = (double) getWidth() / (double) getHeight();
    if (std::abs (current - kAspect) < 0.001)
        return;

    setSize (getWidth(), juce::roundToInt (getWidth() / kAspect));
}

void MPC3060AudioProcessorEditor::setUiScaleAndSize (double scale)
{
    scale = juce::jlimit (kMinUiScale, kMaxUiScale, scale);
    audioProcessor.apvts.state.setProperty (uiScaleProperty(), scale, nullptr);
    setSize (juce::roundToInt (kPlateW * scale), juce::roundToInt (kPlateH * scale));
}

void MPC3060AudioProcessorEditor::showImportError (const juce::String& message)
{
    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                            "SECTOR 3060", message);
}

//==============================================================================
void MPC3060AudioProcessorEditor::chooseSampleForPad (int pad)
{
    if (fileChooserOpen)
    {
        if (fileChooser != nullptr) fileChooser->bringToFront();
        return;
    }

    fileChooserOpen = true;

    if (! lastSampleDir.isDirectory())
        lastSampleDir = audioProcessor.getSampleDirectory();

    if (! lastSampleDir.isDirectory())
        lastSampleDir = juce::File::getSpecialLocation (juce::File::userMusicDirectory);

    if (! lastSampleDir.isDirectory())
        lastSampleDir = juce::File::getSpecialLocation (juce::File::userHomeDirectory);

    fileChooser = std::make_unique<nativepopups::OwnedFileChooser> ("Import a drum sample",
                                                       lastSampleDir,
                                                       "*.wav;*.aif;*.aiff;*.flac;*.ogg");

    juce::Component::SafePointer<MPC3060AudioProcessorEditor> safeThis (this);

    fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectFiles,
        [safeThis, pad] (const juce::FileChooser& chooser)
        {
            if (safeThis == nullptr)
                return;

            safeThis->fileChooserOpen = false;

            const auto file = chooser.getResult();
            if (! file.existsAsFile())
                return;

            safeThis->lastSampleDir = file.getParentDirectory();

            const auto result = safeThis->audioProcessor.importSampleFile (pad, file);

            if (! (bool) result.getProperty ("ok", false))
                safeThis->showImportError (result.getProperty ("error", "Could not import the sample").toString());
        });
}

/* Renders the pad (or the whole bank) to WAV and starts an OS file drag while
   the mouse button is still down, so the files drop into Ableton (a track, the
   browser, or a Drum Rack, which spreads several files across its pads). JUCE
   runs the Windows DoDragDrop loop on its own thread, so this returns at once. */
juce::var MPC3060AudioProcessorEditor::startDragToDaw (const juce::String& kind, int index)
{
    auto* o = new juce::DynamicObject();
    juce::var result (o);

    juce::Array<int> slots;

    const int programBase = audioProcessor.getActiveProgram() * mpc::kSlotsPerProgram;

    if (kind == "bank")
    {
        const int bank = juce::jlimit (0, mpc::kNumBanks - 1, index);
        for (int pad = 0; pad < kNumPads; ++pad)
            slots.add (programBase + bank * kNumPads + pad);
    }
    else if (kind == "programPad")
    {
        slots.add (programBase + juce::jlimit (0, mpc::kSlotsPerProgram - 1, index));
    }
    else
    {
        slots.add (programBase + audioProcessor.getBank() * kNumPads + juce::jlimit (0, kNumPads - 1, index));
    }

    if (dragInProgress)
    {
        o->setProperty ("ok", false);
        o->setProperty ("error", "A drag is already running");
        return result;
    }

    juce::String folder;
    juce::StringArray files;

    if (kind == "groove")
    {
        // Ableton groove: drop it on Live's Groove Pool, or on a clip.
        const auto groove = audioProcessor.exportGrooveFile();
        if (groove.existsAsFile())
        {
            files.add (groove.getFullPathName());
            folder = groove.getParentDirectory().getFullPathName();
            o->setProperty ("name", groove.getFileNameWithoutExtension());
        }
    }
    else
    {
        files = audioProcessor.exportSlotsForDrag (slots, folder);
    }

    o->setProperty ("count", files.size());
    o->setProperty ("folder", folder);

    if (files.isEmpty())
    {
        o->setProperty ("ok", false);
        o->setProperty ("error", "Nothing to export");
        return result;
    }

    dragInProgress = true;
    juce::Component::SafePointer<MPC3060AudioProcessorEditor> safeThis (this);

    const bool started = juce::DragAndDropContainer::performExternalDragDropOfFiles (
        files, false, this,
        [safeThis]
        {
            if (safeThis != nullptr)
                safeThis->dragInProgress = false;
        });

    if (! started)
        dragInProgress = false;

    o->setProperty ("ok", started);
    return result;
}

void MPC3060AudioProcessorEditor::chooseNamModel()
{
    if (fileChooserOpen)
    {
        if (fileChooser != nullptr) fileChooser->bringToFront();
        return;
    }

    fileChooserOpen = true;

    auto startDir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                        .getChildFile ("SECTOR3060")
                        .getChildFile ("Models");

    if (! startDir.isDirectory())
        startDir = juce::File::getSpecialLocation (juce::File::userHomeDirectory);

    fileChooser = std::make_unique<nativepopups::OwnedFileChooser> ("Load a NAM model", startDir, "*.nam");

    juce::Component::SafePointer<MPC3060AudioProcessorEditor> safeThis (this);

    fileChooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectFiles,
        [safeThis] (const juce::FileChooser& chooser)
        {
            if (safeThis == nullptr)
                return;

            safeThis->fileChooserOpen = false;

            const auto file = chooser.getResult();
            if (! file.existsAsFile())
                return;

            // Real inference: the processor loads the model on a worker thread
            // and publishes the chains when ready. The badge reports LOADING,
            // then LOADED (or ERROR) from the live engine status.
            safeThis->audioProcessor.loadNamModelFromFile (file);
        });
}

//==============================================================================
// Resource provider
//==============================================================================

juce::WebBrowserComponent::Resource
MPC3060AudioProcessorEditor::makeResource (const char* data, int size, const juce::String& mime)
{
    std::vector<std::byte> bytes ((size_t) juce::jmax (0, size));

    if (size > 0 && data != nullptr)
        std::memcpy (bytes.data(), data, (size_t) size);

    return juce::WebBrowserComponent::Resource { std::move (bytes), mime };
}

std::optional<juce::WebBrowserComponent::Resource>
MPC3060AudioProcessorEditor::getResource (const juce::String& url)
{
    auto path = url;

    if (const auto root = juce::WebBrowserComponent::getResourceProviderRoot(); path.startsWith (root))
        path = path.substring (root.length());

    if (const auto query = path.indexOfChar ('?'); query >= 0)
        path = path.substring (0, query);

    if (const auto hash = path.indexOfChar ('#'); hash >= 0)
        path = path.substring (0, hash);

    if (path.isEmpty() || path == "/")
        path = "index.html";
    else if (path.startsWithChar ('/'))
        path = path.substring (1);

    if (path == "index.html")
    {
        int size = 0;
        if (auto* data = BinaryData::getNamedResource ("index_html", size))
            return makeResource (data, size, "text/html");
    }

    return std::nullopt;
}
