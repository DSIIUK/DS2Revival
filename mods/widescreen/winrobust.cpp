// Windowed games that do not freeze (DS2Widescreen; any [Display] Mode with a game-owned window: off, window).
//
// Two things in the game's own window handling make it unresponsive; both were found in the exe (Steam v2.3 addresses, Broken World has the
// same code, found by signature) and measured on a private copy (docs/architecture/display.md, "Moving and resizing the window"):
//
// 1. WM_DISPLAYCHANGE and WM_ACTIVATEAPP(TRUE) (window procedure, vtable +0xa8 -> sub_50ad60) and the renderer's window-size/mode change
//    (sub_50d8f0) call sub_509550(this, 1): "is the Direct3D device usable? if it is lost, wait". With the argument 1 the wait is
//    `while (TestCooperativeLevel() == D3DERR_DEVICELOST) Sleep(5);` with no limit (with 0, the per-frame call, it gives up after 20 rounds).
//    It runs inside the window procedure, so as long as the device stays lost (the display mode changes under it, another program
//    holds the display, a monitor is switched, a remote session takes over) the message loop does not run: the window is "not
//    responding" and nothing the player does helps ("freezes forever"). The hook below makes that wait last at most 3 seconds; then the
//    call answers "not ready" exactly as the per-frame call does and the game goes on, retrying the device on every frame.
//
// 2. A size change of the window (WM_SIZE -> RapiAppModule vtable +0x88 -> sub_51bc90 -> sub_51ba40) replaces the whole renderer: every
//    Direct3D resource is released, a new device is created and everything is loaded again (about a second with the plugins, three
//    times that under Wine). While the player drags a window edge, the system sends a WM_SIZE for every mouse position and each one
//    does this, so a drag of a few seconds is dozens of renderer rebuilds: the game "hangs" for as long as the drag lasts and then some.
//    The window subclass below holds back the WM_SIZE messages of the system's sizing loop (GUI_INMOVESIZE) and, once the drag is over
//    and 250 ms have passed, gives the game ONE WM_SIZE with the final size, exactly what it would have got from the system. Size
//    changes the game asks for itself (menu <-> world, MoveWindow) and maximise / restore are not touched.
#include "../common/patch.h"
#include <cstdio>
#include <cstring>

namespace widescreen::winrobust {

namespace {

constexpr DWORD kWaitLimitMs = 3000;   // the device-lost wait of WM_DISPLAYCHANGE and friends
constexpr UINT kSettleMs = 250;        // quiet time after the last WM_SIZE before the renderer is rebuilt
constexpr UINT_PTR kTimerId = 0x44533252;

// ---- 1. the unbounded wait ------------------------------------------------------------------------------------------------------------
using Poll_t = char(__fastcall*)(void* self, void* edx, char wait);
Poll_t g_poll = nullptr;

char __fastcall HookPoll(void* self, void*, char wait) {
    if (!wait) return g_poll(self, nullptr, 0);   // the per-frame call: already bounded by the game (20 x 5 ms)
    DWORD start = GetTickCount();
    unsigned rounds = 0;
    for (;;) {
        char r = g_poll(self, nullptr, 0);   // 0 = the device is still lost (or could not be reset yet) after a 100 ms wait
        if (r) {
            if (rounds) ds2::log().Write("window: the Direct3D device was lost for %lu ms and is usable again", GetTickCount() - start);
            return r;
        }
        ++rounds;
        if (GetTickCount() - start >= kWaitLimitMs) {
            static DWORD lastLog = 0;
            if (GetTickCount() - lastLog > 5000)
                ds2::log().Write("window: the Direct3D device is still lost after %lu ms - not waiting longer (the game would never answer its window); it is retried every frame", GetTickCount() - start);
            lastLog = GetTickCount();
            return 0;
        }
    }
}

// ---- 2. a burst of size changes = one renderer rebuild ----------------------------------------------------------------------------------------
using CreateWindowExA_t = HWND(WINAPI*)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
CreateWindowExA_t g_CreateWindowExA = nullptr;
WNDPROC g_orig = nullptr;
HWND g_wnd = nullptr;
bool g_held = false;     // a WM_SIZE is being held back
bool g_passNext = false; // the WM_SIZE we posted ourselves is on its way: it goes straight to the game
DWORD g_postedAt = 0;
WPARAM g_heldType = 0;
unsigned g_merged = 0;   // size messages held back since the last one given to the game

bool InMoveSize() {
    GUITHREADINFO gi{sizeof(gi)};
    return GetGUIThreadInfo(GetCurrentThreadId(), &gi) && (gi.flags & GUI_INMOVESIZE);
}

// Tests only: a file "winrobust_force.txt" in the game folder makes every size change count as part of a drag (the harness has no
// mouse), and the timer then does not wait for a drag to end: it fires 250 ms after the last size message.
bool Forced() { return GetFileAttributesA("winrobust_force.txt") != INVALID_FILE_ATTRIBUTES; }

void Flush(HWND h) {
    if (!g_held) return;
    g_held = false;
    KillTimer(h, kTimerId);
    RECT rc{};
    GetClientRect(h, &rc);
    // A real message through the whole chain, from the game's own message loop (not from inside the timer's callback): the
    // rebuild must run where any system-sent WM_SIZE would have run it.
    g_passNext = true;
    PostMessageA(h, WM_SIZE, g_heldType, MAKELPARAM(rc.right, rc.bottom));
    g_postedAt = GetTickCount();
}

VOID CALLBACK SettleTimer(HWND h, UINT, UINT_PTR, DWORD) {
    if (!Forced() && InMoveSize()) return;   // still dragging: the timer runs again
    Flush(h);
}

LRESULT CALLBACK SizeProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_SIZE && g_passNext) {   // the one we posted
        g_passNext = false;
        DWORD t0 = GetTickCount();
        LRESULT r = CallWindowProcA(g_orig, h, msg, wp, lp);
        ds2::log().Write("window: resized to %ux%u - %u size changes became one renderer rebuild (%lu ms)", LOWORD(lp), HIWORD(lp), g_merged,
                         GetTickCount() - t0);
        g_merged = 0;
        return r;
    }
    if (msg == WM_SIZE && wp != SIZE_MINIMIZED && (Forced() || InMoveSize())) {
        g_held = true;
        g_heldType = wp;
        ++g_merged;
        SetTimer(h, kTimerId, kSettleMs, SettleTimer);   // (the same id again: restarts the timer)
        return 0;
    }
    if (g_held && msg == WM_EXITSIZEMOVE) {   // the drag is over: the game gets the last size now
        LRESULT r = CallWindowProcA(g_orig, h, msg, wp, lp);
        Flush(h);
        return r;
    }
    if (g_held && msg == WM_SIZE) g_held = false, KillTimer(h, kTimerId);   // something else resizes the window: its own size goes through
    return CallWindowProcA(g_orig, h, msg, wp, lp);
}

HWND WINAPI HookCreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst,
                                LPVOID param) {
    HWND wnd = g_CreateWindowExA(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
    if (wnd && !parent && !g_wnd && reinterpret_cast<ULONG_PTR>(cls) > 0xFFFF && _strnicmp(cls, "gpgwndclass", 11) == 0) {
        g_wnd = wnd;
        g_orig = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(wnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(SizeProc)));
        ds2::log().Write("window: size changes of the dragged window are merged (window %p)", static_cast<void*>(wnd));
    }
    return wnd;
}

}  // namespace

// Hooks by signature. `coalesce` = also merge the size changes (not in the borderless mode, where the plugin's own window handling
// answers the game's size requests). True if at least one hook is in place.
bool Install(bool wait, bool coalesce) {
    bool any = false;
    if (wait) {
        // Steam v2.3 (0x509550); Broken World has the same function, with its first "mov eax,[esi+6C0h]" replaced by a jump thunk of the
        // copy protection (0x517820): same body after that.
        DWORD site = ds2::FindUnique("55 8B EC 51 56 8B F1 8B 86 C0 06 00 00 8B 08 50 FF 51 0C 85 C0 0F 84 ?? ?? ?? ?? 8B 86 C0 06 00 00 8B 10 50 C7 45 FC 14 00 00 00 FF 52 0C 3D 68 08 76 88");
        if (!site) site = ds2::FindUnique("55 8B EC 51 56 8B F1 FF 25 ?? ?? ?? ?? 8B 08 50 FF 51 0C 85 C0 0F 84 ?? ?? ?? ?? 8B 86 C0 06 00 00 8B 10 50 C7 45 FC 14 00 00 00 FF 52 0C 3D 68 08 76 88");
        if (!site) {
            ds2::log().Write("SKIP window: device-lost wait limit (signature not found)");
        } else {
            BYTE expect[7];
            std::memcpy(expect, reinterpret_cast<const void*>(site), sizeof(expect));
            g_poll = static_cast<Poll_t>(ds2::Detour(site, expect, sizeof(expect), reinterpret_cast<void*>(HookPoll), "window: device-lost wait limit"));
            any = g_poll != nullptr;
        }
    }
    if (coalesce) {
        g_CreateWindowExA = static_cast<CreateWindowExA_t>(ds2::HookImport("USER32.dll", "CreateWindowExA", reinterpret_cast<void*>(HookCreateWindowExA),
                                                                           "window: CreateWindowExA (merge size changes)"));
        any |= g_CreateWindowExA != nullptr;
    }
    return any;
}

}  // namespace widescreen::winrobust
