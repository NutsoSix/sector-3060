#include "PopWindow.h"
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "BinaryData.h"

#include <cstring>
#include <vector>

namespace
{
juce::Identifier boundsKey (const juce::String& page) { return juce::Identifier ("win_" + page); }

juce::Rectangle<int> defaultSize (const juce::String& page)
{
    if (page == "swing")   return { 0, 0, 760, 560 };
    if (page == "program") return { 0, 0, 980, 640 };
    if (page == "library") return { 0, 0, 1180, 720 };
    if (page == "anvil")   return { 0, 0, 1120, 660 };
    return { 0, 0, 1240, 760 };
}
} // namespace

juce::String PopWindow::titleFor (const juce::String& page)
{
    if (page == "swing")   return "SECTOR 3060 - SWING / TIMING CORRECT";
    if (page == "program") return "SECTOR 3060 - PROGRAM";
    if (page == "library") return "SECTOR 3060 - LIBRARY";
    if (page == "anvil")   return "SECTOR 3060 - ANVIL";
    return "SECTOR 3060 - SEQUENCE / MIDI";
}

std::optional<juce::WebBrowserComponent::Resource> PopWindow::resourceFor (const juce::String& url)
{
    auto path = url;

    if (const auto root = juce::WebBrowserComponent::getResourceProviderRoot(); path.startsWith (root))
        path = path.substring (root.length());

    for (const auto c : { '?', '#' })
        if (const auto at = path.indexOfChar (c); at >= 0)
            path = path.substring (0, at);

    if (path.startsWithChar ('/'))
        path = path.substring (1);

    if (path.isEmpty() || path == "pop.html")
    {
        int size = 0;
        if (auto* data = BinaryData::getNamedResource ("pop_html", size))
        {
            std::vector<std::byte> bytes ((size_t) size);
            std::memcpy (bytes.data(), data, (size_t) size);
            return juce::WebBrowserComponent::Resource { std::move (bytes), "text/html" };
        }
    }

    return std::nullopt;
}

PopWindow::PopWindow (MPC3060AudioProcessorEditor& o, MPC3060AudioProcessor& p, const juce::String& pg, bool docked)
    : juce::DocumentWindow (titleFor (pg), juce::Colour (0xff08090b), juce::DocumentWindow::allButtons, ! docked),
      owner (o), processor (p), page (pg)
{
    using Completion = juce::WebBrowserComponent::NativeFunctionCompletion;
    using Args = juce::Array<juce::var>;

    auto options = juce::WebBrowserComponent::Options{}
        .withNativeIntegrationEnabled()
#if JUCE_WINDOWS
        .withBackend (juce::WebBrowserComponent::Options::Backend::webview2)
        .withWinWebView2Options (
            juce::WebBrowserComponent::Options::WinWebView2{}
                .withUserDataFolder (juce::File::getSpecialLocation (juce::File::SpecialLocationType::tempDirectory))
                .withBackgroundColour (juce::Colour (0xff08090b)))
#endif
        .withResourceProvider ([] (const auto& url) { return resourceFor (url); })
        .withNativeFunction ("seq", [this] (const Args& args, Completion complete)
        {
            complete (processor.seqCommand (args.size() >= 1 ? args[0].toString() : juce::String(),
                                            args.size() >= 2 ? args[1] : juce::var()));
        })
        .withNativeFunction ("openWindow", [this] (const Args& args, Completion complete)
        {
            const auto target = args.size() >= 1 ? args[0].toString() : juce::String ("seq");
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MPC3060AudioProcessorEditor> (&owner), target]
            {
                if (safe != nullptr)
                    safe->openPopWindow (target);
            });
            complete ({});
        })
        .withNativeFunction ("dragMidi", [this] (const Args& args, Completion complete)
        {
            complete (owner.startDragMidi (args.size() >= 1 ? (int) args[0] : 0,
                                           args.size() >= 2 ? (int) args[1] : -1,
                                           args.size() >= 3 && (bool) args[2],
                                           web.get()));
        })
        .withNativeFunction ("dragToDaw", [this] (const Args& args, Completion complete)
        {
            complete (owner.startDragToDaw (args.size() >= 1 ? args[0].toString() : juce::String ("pad"),
                                            args.size() >= 2 ? (int) args[1] : 0));
        })
        .withNativeFunction ("chooseSample", [this] (const Args& args, Completion complete)
        {
            owner.chooseSampleForProgramPad (args.size() >= 1 ? (int) args[0] : 0,
                                             args.size() >= 2 ? (int) args[1] : 0);
            complete ({});
        })
        .withNativeFunction ("loadProgram", [this] (const Args& args, Completion complete)
        {
            owner.chooseProgramFile (args.size() >= 1 ? (int) args[0] : 0);
            complete ({});
        })
        .withNativeFunction ("revealFile", [] (const Args& args, Completion complete)
        {
            if (args.size() >= 1)
                juce::File (args[0].toString()).revealToUser();
            complete ({});
        })
        .withNativeFunction ("getGrooveState", [this] (const Args&, Completion complete)
        {
            complete (processor.getGrooveState());
        })
        .withNativeFunction ("setGrooveState", [this] (const Args& args, Completion complete)
        {
            complete (processor.setGrooveState (args.size() >= 1 ? args[0] : juce::var()));
        })
        .withNativeFunction ("applyGrooveLayout", [this] (const Args& args, Completion complete)
        {
            complete (processor.applyGrooveLayout (args.size() >= 1 ? (int) args[0] : 0));
        })
        .withNativeFunction ("getSnapshot", [this] (const Args&, Completion complete)
        {
            complete (processor.getSnapshot());
        })
        .withNativeFunction ("choosePath", [this] (const Args& args, Completion complete)
        {
            // args[0]: "folder" or "disk". Answers the chosen path ("" if cancelled).
            const bool folder = args.size() < 1 || args[0].toString() == "folder";
            if (chooser != nullptr && chooser->bringToFront()) { complete (juce::String()); return; }   // already open
            chooser = std::make_unique<nativepopups::OwnedFileChooser> (folder ? "Add a sample folder" : "Mount a sampler disk image",
                                                          juce::File::getSpecialLocation (juce::File::userHomeDirectory),
                                                          folder ? juce::String()
                                                                 : juce::String ("*.iso;*.bin;*.img;*.ima;*.hfe;*.efe;*.ede;*.eda;*.gkh;*.out;*.s50;*.s55;*.s33;*.w30;*.krz;*"));
            const int flags = juce::FileBrowserComponent::openMode
                            | (folder ? juce::FileBrowserComponent::canSelectDirectories
                                      : juce::FileBrowserComponent::canSelectFiles);
            auto done = std::make_shared<Completion> (std::move (complete));
            chooser->launchAsync (flags, [done] (const juce::FileChooser& fc)
            {
                (*done) (fc.getResult().getFullPathName());
            });
        });

    web = std::make_unique<juce::WebBrowserComponent> (std::move (options));
    setContentNonOwned (web.get(), false);
    if (docked)
    {
        setDropShadowEnabled (false);
        web->goToURL (juce::WebBrowserComponent::getResourceProviderRoot() + "pop.html#" + page);
        return;
    }
    setUsingNativeTitleBar (true);
    setResizable (true, false);
    setResizeLimits (560, 380, 3200, 2000);

    // A floating tool window, like other plugin windows, while inside a host.
    setAlwaysOnTop (processor.wrapperType != juce::AudioProcessor::wrapperType_Standalone);

    auto saved = juce::Rectangle<int>::fromString (
        processor.apvts.state.getProperty (boundsKey (page), {}).toString());
    const auto size = defaultSize (page);

    if (saved.getWidth() >= 400 && saved.getHeight() >= 300
        && juce::Desktop::getInstance().getDisplays().getDisplayForRect (saved) != nullptr)
        setBounds (saved);
    else
        centreWithSize (size.getWidth(), size.getHeight());

    setVisible (true);
    ready = true;

    web->goToURL (juce::WebBrowserComponent::getResourceProviderRoot() + "pop.html#" + page);
}

PopWindow::~PopWindow()
{
    ready = false;
    clearContentComponent();
}

void PopWindow::saveBounds()
{
    if (ready && isVisible() && getWidth() > 0)
        processor.apvts.state.setProperty (boundsKey (page), getBounds().toString(), nullptr);
}

void PopWindow::moved()
{
    juce::DocumentWindow::moved();
    saveBounds();
}

void PopWindow::resized()
{
    juce::DocumentWindow::resized();
    saveBounds();
}

void PopWindow::closeButtonPressed()
{
    const auto name = page;
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MPC3060AudioProcessorEditor> (&owner), name]
    {
        if (safe != nullptr)
            safe->closePopWindow (name);
    });
}
