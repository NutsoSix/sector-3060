// Native file dialogs and JUCE pop-up menus, made safe to open from a WebView2
// page inside a DAW window.
//
//  * JUCE opens file dialogs without an owner window (the Windows one on its own
//    thread; its own browser, used when files and folders can both be picked, on
//    the message thread), so they can end up behind the DAW: the plugin looks
//    frozen until you leave the DAW.
//    FileDialogKeeper gives the dialog the DAW window as its owner (it then
//    always stays above it) and brings it to the front.
//  * A JUCE menu closes on a click outside it, but clicks on the page go to
//    WebView2's own process and JUCE never hears of them: the menu stays modal
//    until you leave the DAW. MenuKeeper closes it on such a click.
//
// Message thread only.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

namespace nativepopups
{
#if JUCE_WINDOWS
class FileDialogKeeper : private juce::Timer
{
public:
    ~FileDialogKeeper() override { stopTimer(); }

    /** Call right after FileChooser::launchAsync(). */
    void watch (juce::Component& c)
    {
        auto* peer = c.getPeer();
        watch (peer != nullptr ? (HWND) peer->getNativeHandle() : nullptr);
    }

    void watch (HWND h)
    {
        dialog = nullptr;
        owner = h != nullptr ? ::GetAncestor (h, GA_ROOT) : nullptr;
        ticks = 0;
        if (owner != nullptr)
            startTimer (20);
    }

    /** Call first in the chooser's callback. */
    void finished() { stopTimer(); dialog = nullptr; }

    /** True (and the dialog comes to the front) while the watched dialog is open. */
    bool bringToFront()
    {
        if (isTimerRunning()) return true;   // still opening
        if (dialog == nullptr || ! ::IsWindow (dialog)) return false;
        raise();
        return true;
    }

private:
    void timerCallback() override
    {
        if (! ::IsWindow (owner) || ++ticks > 1000) { stopTimer(); return; }   // 20 s at most
        findJuceDialog();
        if (dialog == nullptr)
            ::EnumWindows (find, reinterpret_cast<LPARAM> (this));
        if (dialog == nullptr) return;
        stopTimer();
        ::SetWindowLongPtrW (dialog, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR> (owner));
        raise();
    }

    void raise()
    {
        const bool top = (::GetWindowLongPtrW (owner, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        ::SetWindowPos (dialog, top ? HWND_TOPMOST : HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_ASYNCWINDOWPOS);
        ::SetForegroundWindow (dialog);
    }

    // JUCE's own file browser: the modal component, in a window of its own (with
    // the Windows dialog, the modal component is an empty 0 x 0 window)
    void findJuceDialog()
    {
        auto* modal = juce::Component::getCurrentlyModalComponent();
        auto* peer = modal != nullptr ? modal->getPeer() : nullptr;
        if (peer == nullptr) return;
        auto h = (HWND) peer->getNativeHandle();
        RECT r {};
        if (h != owner && ::GetAncestor (h, GA_ROOT) == h && ::IsWindowVisible (h) && ::GetWindow (h, GW_OWNER) == nullptr
            && ::GetWindowRect (h, &r) && r.right - r.left > 100 && r.bottom - r.top > 100)
            dialog = h;
    }

    // this process's visible, ownerless dialog on another thread than the DAW's
    // window: that is JUCE's file dialog
    static BOOL CALLBACK find (HWND h, LPARAM self)
    {
        auto& k = *reinterpret_cast<FileDialogKeeper*> (self);
        DWORD pid = 0;
        const DWORD tid = ::GetWindowThreadProcessId (h, &pid);
        if (pid != ::GetCurrentProcessId() || tid == ::GetWindowThreadProcessId (k.owner, nullptr)
            || ! ::IsWindowVisible (h) || ::GetWindow (h, GW_OWNER) != nullptr)
            return TRUE;
        wchar_t cls[16] {};
        ::GetClassNameW (h, cls, 15);
        if (::wcscmp (cls, L"#32770") != 0) return TRUE;
        k.dialog = h;
        return FALSE;
    }

    HWND owner = nullptr, dialog = nullptr;
    int ticks = 0;
};

class MenuKeeper : private juce::Timer
{
public:
    ~MenuKeeper() override { stopTimer(); }

    /** Call right after PopupMenu::showMenuAsync(). */
    void watch()
    {
        pressed();   // forget the click that opened the menu
        startTimer (20);
    }

private:
    static bool pressed()
    {
        const auto l = ::GetAsyncKeyState (VK_LBUTTON), r = ::GetAsyncKeyState (VK_RBUTTON);
        return ((l | r) & 1) != 0;   // went down since the last look
    }

    void timerCallback() override
    {
        if (juce::Component::getNumCurrentlyModalComponents() == 0) { stopTimer(); return; }
        if (! pressed()) return;
        POINT p {};
        ::GetCursorPos (&p);
        wchar_t cls[8] {};
        ::GetClassNameW (::WindowFromPoint (p), cls, 7);
        if (::wcsncmp (cls, L"JUCE_", 5) != 0)   // JUCE handles clicks on its own windows
        {
            stopTimer();
            juce::PopupMenu::dismissAllActiveMenus();
        }
    }
};
/** A FileChooser whose dialog belongs to the window it was opened from (the
    active one). A drop-in for juce::FileChooser with launchAsync(). */
class OwnedFileChooser : public juce::FileChooser
{
public:
    using juce::FileChooser::FileChooser;

    void launchAsync (int flags, std::function<void (const juce::FileChooser&)> callback)
    {
        auto h = ::GetActiveWindow();
        if (h == nullptr)
        {
            h = ::GetForegroundWindow();
            DWORD pid = 0;
            ::GetWindowThreadProcessId (h, &pid);
            if (pid != ::GetCurrentProcessId()) h = nullptr;
        }
        keeper.watch (h);
        juce::FileChooser::launchAsync (flags, [this, cb = std::move (callback)] (const juce::FileChooser& fc)
        {
            keeper.finished();   // closed: the next click may open a new one
            if (cb != nullptr) cb (fc);
        });
    }

    /** True (and it comes to the front) while the dialog is open. */
    bool bringToFront() { return keeper.bringToFront(); }

private:
    FileDialogKeeper keeper;
};
#else
struct OwnedFileChooser : juce::FileChooser { using juce::FileChooser::FileChooser; bool bringToFront() { return false; } };
struct FileDialogKeeper { void watch (juce::Component&) {} bool bringToFront() { return false; } };
struct MenuKeeper { void watch() {} };
#endif
} // namespace nativepopups
