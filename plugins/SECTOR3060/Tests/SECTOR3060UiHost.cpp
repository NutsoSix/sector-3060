// Opens the real SECTOR 3060 editor in a plain window (no audio device)
// and prints, four times a second, whether JUCE is modal and which other
// top-level windows this process shows. Tests/ui_files_test.mjs opens the
// file windows and reads these lines.
//   SECTOR3060UiHost <seconds>      stdin: "close" = cancel open dialogs, "quit" = close the editor,
//   "click <text>" = press that button, "drop <file>" = drop a file on the editor
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <iostream>
#include <string>
#include <thread>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

namespace
{
struct Host : juce::DocumentWindow
{
    Host() : DocumentWindow ("SECTOR 3060 UI test", juce::Colours::black, closeButton)
    { setUsingNativeTitleBar (true); }
    void closeButtonPressed() override {}
};

std::atomic<bool> quit { false };
juce::Component* editor = nullptr;

juce::Button* findButton (juce::Component& c, const juce::String& text)
{
    if (auto* b = dynamic_cast<juce::Button*> (&c))
        if (b->isShowing() && b->getButtonText() == text) return b;
    for (auto* child : c.getChildren())
        if (auto* b = findButton (*child, text)) return b;
    return nullptr;
}

BOOL CALLBACK closeDialogs (HWND h, LPARAM)
{
    DWORD pid = 0; ::GetWindowThreadProcessId (h, &pid);
    char cls[64] {}; ::GetClassNameA (h, cls, 63);
    if (pid == ::GetCurrentProcessId() && std::strcmp (cls, "#32770") == 0) ::PostMessageW (h, WM_CLOSE, 0, 0);
    return TRUE;
}

struct Probe : juce::Timer
{
    HWND host = nullptr;
    int ticksLeft = 0;

    static BOOL CALLBACK each (HWND h, LPARAM self)
    {
        DWORD pid = 0; ::GetWindowThreadProcessId (h, &pid);
        auto* p = reinterpret_cast<Probe*> (self);
        RECT r {}; ::GetWindowRect (h, &r);
        if (pid != ::GetCurrentProcessId() || h == p->host || ! ::IsWindowVisible (h) || r.right - r.left < 20)
            return TRUE;
        char cls[64] {}; ::GetClassNameA (h, cls, 63);
        const bool dialog = std::strcmp (cls, "#32770") == 0 || (std::strncmp (cls, "JUCE_", 5) == 0 && r.right - r.left > 100);
        std::printf (" [%s %ldx%ld%s owner=%s]", dialog ? "dialog" : cls, r.right - r.left, r.bottom - r.top,
                     h == ::GetForegroundWindow() ? " front" : "",
                     ::GetWindow (h, GW_OWNER) == p->host ? "host" : ::GetWindow (h, GW_OWNER) ? "other" : "none");
        return TRUE;
    }

    void timerCallback() override
    {
        std::printf ("modal=%d hostEnabled=%d", juce::Component::getNumCurrentlyModalComponents(), ::IsWindowEnabled (host) ? 1 : 0);
        ::EnumWindows (each, reinterpret_cast<LPARAM> (this));
        std::printf ("\n"); std::fflush (stdout);
        if (--ticksLeft <= 0 || quit) juce::MessageManager::getInstance()->stopDispatchLoop();
    }
};
} // namespace

int main (int argc, char** argv)
{
    std::thread ([]
    {
        for (std::string l; std::getline (std::cin, l);)
        {
            if (l.starts_with ("close"))
            {
                ::EnumWindows (closeDialogs, 0);
                // JUCE's own browser: what its Cancel button does
                juce::MessageManager::callAsync ([]
                {
                    if (auto* m = juce::Component::getCurrentlyModalComponent())
                        if (m->getWidth() > 100) m->exitModalState (0);
                });
            }
            if (l.starts_with ("click ")) juce::MessageManager::callAsync ([t = juce::String (l.substr (6)).trim()]
            {
                if (auto* b = editor != nullptr ? findButton (*editor, t) : nullptr) b->triggerClick();
                else std::printf ("no button %s\n", t.toRawUTF8());
            });
            if (l.starts_with ("drop ")) juce::MessageManager::callAsync ([f = juce::String (l.substr (5)).trim()]
            {
                if (auto* d = dynamic_cast<juce::FileDragAndDropTarget*> (editor)) d->filesDropped ({ f }, 10, 10);
            });
            if (l.starts_with ("quit")) quit = true;
        }
    }).detach();
    juce::ScopedJuceInitialiser_GUI gui;
    std::unique_ptr<juce::AudioProcessor> proc (createPluginFilter());
    proc->prepareToPlay (48000.0, 512);
    {
        Host w;
        std::unique_ptr<juce::AudioProcessorEditor> ed (proc->createEditorAndMakeActive());
        editor = ed.get();
        w.setContentNonOwned (ed.get(), true);
        w.setTopLeftPosition (40, 60);
        w.setVisible (true);
        Probe probe;
        probe.host = (HWND) w.getWindowHandle();
        probe.ticksLeft = 4 * (argc > 1 ? std::atoi (argv[1]) : 10);
        probe.startTimer (250);
        juce::MessageManager::getInstance()->runDispatchLoop();
        probe.stopTimer();
        editor = nullptr;
        w.clearContentComponent();
        ed.reset();
    }
    std::printf ("closed cleanly\n"); std::fflush (stdout);
    return 0;
}
