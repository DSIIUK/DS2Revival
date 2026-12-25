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
#include "../../common/patch.h"
#include "../../common/exclusive_cursor.h"
#include <cstdio>
#include <d3d9.h>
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
bool g_merge = false;    // [Display] SmoothResize: a drag's size messages are merged
bool g_held = false;     // a WM_SIZE is being held back
bool g_passNext = false; // the WM_SIZE we posted ourselves is on its way: it goes straight to the game
DWORD g_postedAt = 0;
WPARAM g_heldType = 0;
unsigned g_merged = 0;   // size messages held back since the last one given to the game

// ---- 3. Wine / Proton: the renderer rebuild must not run inside the window's own size change -----------------------------------------------------
// A size change that does not come from the game (the window manager's resize or maximize, a tool's SetWindowPos) is delivered by
// DefWindowProc inside WM_WINDOWPOSCHANGED as WM_MOVE and WM_SIZE; the game answers the first of them with the renderer rebuild
// (both call sub_5f36cb, which sees that the window rectangle changed and calls vtable +0xcc = sub_42b3ee). Under Wine that rebuild
// creates the new device while the window's position change is still being processed, and the game's texture restore after it
// (sub_536320 -> sub_509190 -> sub_534b30 for every texture) then re-creates nothing: no CreateTexture, no draws, one flat colour
// forever (WineD3D and DXVK alike; reproduced on the unmodified game, 2026-10-30). The same rebuild started from the message loop
// (a posted WM_SIZE) restores everything. So under Wine the nested WM_MOVE / WM_SIZE of an outside size change are swallowed and ONE
// WM_SIZE with the new client size is posted to the window. Size changes the game makes itself (SetWindowPos / MoveWindow called by
// the game, hooked below) and the first seconds after the window appeared are not touched.
bool g_deferNested = false;       // Wine/Proton and [Display] WineResizeDefer
bool g_deferGame = true;          // ...also for the size changes the game makes itself (leaving the world: it sizes the window back to the front end's, and the rebuild nested in that SetWindowPos loses its texture restore like any other)
int g_gameCall = 0;               // inside a SetWindowPos / MoveWindow the game called itself
int g_inPosChanged = 0;           // inside the game procedure's handling of WM_WINDOWPOSCHANGED
bool g_swallow = false;           // the current WM_WINDOWPOSCHANGED is an outside size change: its WM_MOVE / WM_SIZE are held back
WPARAM g_swallowType = SIZE_RESTORED;
int g_lastCx = -1, g_lastCy = -1;
DWORD g_createdAt = 0;
constexpr DWORD kDeferAfterMs = 3000;
// A size change the GAME makes (the window fitted to the front end or the world) is usually followed by the game's own explicit renderer
// rebuild, made at the size the game configured; the WM_SIZE we post afterwards must not rebuild once more at the window's client size,
// which under Wine is a few pixels off the configured one (the frame is smaller than the game computes): the menu would then be drawn
// at that slightly different shape. So the posted WM_SIZE of a game call is dropped when a device was created in between.
volatile LONG g_devCount = 0;     // devices the game has created (NoteDevice)
bool g_gamePost = false;          // the WM_SIZE in the queue comes from a game-made size change
LONG g_devAtPost = 0;

using SetWindowPos_t = BOOL(WINAPI*)(HWND, HWND, int, int, int, int, UINT);
using MoveWindow_t = BOOL(WINAPI*)(HWND, int, int, int, int, BOOL);
SetWindowPos_t g_SetWindowPos = nullptr;
MoveWindow_t g_MoveWindow = nullptr;

BOOL WINAPI HookSetWindowPosGame(HWND h, HWND after, int x, int y, int cx, int cy, UINT flags) {
    static unsigned n = 0;
    if (n++ < 100) ds2::log().Detail("winmsg: game SetWindowPos %d,%d %dx%d flags %04X", x, y, cx, cy, flags);
    ++g_gameCall;
    BOOL r = g_SetWindowPos(h, after, x, y, cx, cy, flags);
    --g_gameCall;
    return r;
}

BOOL WINAPI HookMoveWindowGame(HWND h, int x, int y, int w, int hh, BOOL repaint) {
    static unsigned n = 0;
    if (n++ < 100) ds2::log().Detail("winmsg: game MoveWindow %d,%d %dx%d", x, y, w, hh);
    ++g_gameCall;
    BOOL r = g_MoveWindow(h, x, y, w, hh, repaint);
    --g_gameCall;
    return r;
}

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

LRESULT CALLBACK SizeProcInner(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_deferNested) {
        if (g_gamePost && msg == WM_SIZE && !g_swallow) {   // the WM_SIZE we posted for a size change of the game's own
            g_gamePost = false;
            if (g_devCount != g_devAtPost) {
                ds2::log().Write("window: the game rebuilt the renderer itself after its own size change - the posted WM_SIZE is dropped");
                return 0;
            }
        }
        if (msg == WM_WINDOWPOSCHANGED && !g_swallow) {
            const WINDOWPOS* wpos = reinterpret_cast<const WINDOWPOS*>(lp);
            const bool sized = !(wpos->flags & SWP_NOSIZE) && (wpos->cx != g_lastCx || wpos->cy != g_lastCy);
            g_lastCx = wpos->cx;
            g_lastCy = wpos->cy;
            const bool defer = sized && (g_deferGame || !g_gameCall) && g_createdAt && GetTickCount() - g_createdAt > kDeferAfterMs && !IsIconic(h);
            if (!defer) return CallWindowProcA(g_orig, h, msg, wp, lp);
            g_swallow = true;
            g_swallowType = SIZE_RESTORED;
            LRESULT r = CallWindowProcA(g_orig, h, msg, wp, lp);
            g_swallow = false;
            RECT rc{};
            GetClientRect(h, &rc);
            if (g_swallowType != SIZE_MINIMIZED) {
                g_gamePost = g_gameCall > 0;
                g_devAtPost = g_devCount;
            }
            if (g_swallowType != SIZE_MINIMIZED) PostMessageA(h, WM_SIZE, g_swallowType, MAKELPARAM(rc.right, rc.bottom));
            static unsigned n = 0;
            if (n++ < 20) ds2::log().Write("window: %s size change to %dx%d - the renderer rebuild runs from the message loop (Wine/Proton)", g_gameCall ? "game" : "outside", rc.right, rc.bottom);
            return r;
        }
        if (g_swallow && msg == WM_MOVE) return 0;
        if (g_swallow && msg == WM_SIZE) {
            g_swallowType = wp;
            return 0;
        }
    }
    if (msg == WM_SIZE && g_passNext) {   // the one we posted
        g_passNext = false;
        DWORD t0 = GetTickCount();
        LRESULT r = CallWindowProcA(g_orig, h, msg, wp, lp);
        ds2::log().Write("window: resized to %ux%u - %u size changes became one renderer rebuild (%lu ms)", LOWORD(lp), HIWORD(lp), g_merged,
                         GetTickCount() - t0);
        g_merged = 0;
        return r;
    }
    if (g_merge && msg == WM_SIZE && wp != SIZE_MINIMIZED && (Forced() || InMoveSize())) {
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

// Diagnostics for the "freezes when leaving the world after a resize" report (docs/handoff/proton-window.md): the window messages that
// move or close the window, in order, with their nesting and how long the game took for each (the renderer rebuild runs inside them).
const char* DiagName(UINT msg) {
    switch (msg) {
        case WM_WINDOWPOSCHANGING: return "WM_WINDOWPOSCHANGING";
        case WM_WINDOWPOSCHANGED: return "WM_WINDOWPOSCHANGED";
        case WM_SIZE: return "WM_SIZE";
        case WM_MOVE: return "WM_MOVE";
        case WM_CLOSE: return "WM_CLOSE";
        case WM_ACTIVATEAPP: return "WM_ACTIVATEAPP";
        case WM_DISPLAYCHANGE: return "WM_DISPLAYCHANGE";
        case WM_ENTERSIZEMOVE: return "WM_ENTERSIZEMOVE";
        case WM_EXITSIZEMOVE: return "WM_EXITSIZEMOVE";
        case WM_SYSCOMMAND: return "WM_SYSCOMMAND";
        case WM_DESTROY: return "WM_DESTROY";
        default: return nullptr;
    }
}
int g_diagDepth = 0;
unsigned g_diagLines = 0;

LRESULT CALLBACK SizeProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    const char* name = DiagName(msg);
    if (!name || msg == WM_WINDOWPOSCHANGING) return SizeProcInner(h, msg, wp, lp);
    const bool log = g_diagLines < 400;
    DWORD t0 = GetTickCount();
    char info[96] = "";
    if (msg == WM_WINDOWPOSCHANGED) {
        const WINDOWPOS* w = reinterpret_cast<const WINDOWPOS*>(lp);
        sprintf_s(info, " pos %d,%d size %dx%d flags %04X", w->x, w->y, w->cx, w->cy, w->flags);
    } else if (msg == WM_SIZE) {
        sprintf_s(info, " type %u client %ux%u", static_cast<unsigned>(wp), LOWORD(lp), HIWORD(lp));
    } else if (msg == WM_ACTIVATEAPP) {
        sprintf_s(info, " active %d", static_cast<int>(wp));
    }
    if (log) {
        ++g_diagLines;
        ds2::log().Detail("winmsg: %*s> %s%s (depth %d, game call %d, swallow %d)", g_diagDepth * 2, "", name, info, g_diagDepth, g_gameCall, g_swallow ? 1 : 0);
    }
    ++g_diagDepth;
    LRESULT r = SizeProcInner(h, msg, wp, lp);
    --g_diagDepth;
    if (log) ds2::log().Detail("winmsg: %*s< %s (%lu ms)", g_diagDepth * 2, "", name, GetTickCount() - t0);
    return r;
}

void Subclass(HWND wnd) {
    g_wnd = wnd;
    g_createdAt = GetTickCount();
    g_orig = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(wnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(SizeProc)));
    ds2::log().Write("window: size changes of the dragged window are merged (window %p)", static_cast<void*>(wnd));
}

bool IsGameClass(const char* cls) { return _strnicmp(cls, "gpgwndclass", 11) == 0; }

// The game's window when it already exists (SmoothResize switched on while the game runs).
BOOL CALLBACK FindGameWindow(HWND h, LPARAM) {
    char cls[32] = {};
    if (GetParent(h) || !GetClassNameA(h, cls, sizeof(cls)) || !IsGameClass(cls)) return TRUE;
    Subclass(h);
    return FALSE;
}

HWND WINAPI HookCreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst,
                                LPVOID param) {
    HWND wnd = g_CreateWindowExA(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
    if (wnd && !parent && !g_wnd && reinterpret_cast<ULONG_PTR>(cls) > 0xFFFF && IsGameClass(cls)) Subclass(wnd);
    return wnd;
}

}  // namespace

void NoteDevice(IDirect3DDevice9*, const D3DPRESENT_PARAMETERS*, bool) { InterlockedIncrement(&g_devCount); }

// The limit of the device-lost wait (hook by signature). True when it is in place.
bool InstallWaitLimit() {
    if (g_poll) return true;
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
    }
    return g_poll != nullptr;
}

// SmoothResize and WineResizeDefer (the latter works inside the former's window procedure), at start and while the game runs. Off keeps what
// is hooked and passes every message through.
void SetResize(bool merge, bool deferNested) {
    g_merge = merge;
    if (merge && !g_orig && ds2::live::Running()) EnumThreadWindows(GetCurrentThreadId(), FindGameWindow, 0);
    if (!merge && g_held) Flush(g_wnd);
    const bool defer = merge && deferNested && ds2::excursor::UnderWine();
    if (defer) {
        if (!g_SetWindowPos) g_SetWindowPos = static_cast<SetWindowPos_t>(ds2::HookImport("USER32.dll", "SetWindowPos", reinterpret_cast<void*>(HookSetWindowPosGame), "window: SetWindowPos (the game's own size changes)"));
        if (!g_MoveWindow) g_MoveWindow = static_cast<MoveWindow_t>(ds2::HookImport("USER32.dll", "MoveWindow", reinterpret_cast<void*>(HookMoveWindowGame), "window: MoveWindow (the game's own size changes)"));
    }
    g_deferNested = defer && g_SetWindowPos && g_MoveWindow;
}

// At start-up. `coalesce` = merge the size changes (not in the borderless mode, where the plugin's own window handling answers the
// game's size requests).
void Install(bool coalesce, bool deferNested) {
    if (!coalesce) return;
    SetResize(true, deferNested);
    g_CreateWindowExA = static_cast<CreateWindowExA_t>(ds2::HookImport("USER32.dll", "CreateWindowExA", reinterpret_cast<void*>(HookCreateWindowExA),
                                                                       "window: CreateWindowExA (merge size changes)"));
}

// ---- 4. "You cannot run Dungeon Siege II in a resolution higher than your desktop when in windowed mode" ------------------------------------
// The game's window-fit routine (Steam v2.3 ends at 0x5ec1cb, Broken World at 0x6110a1) builds the window rectangle for the
// configured width and height (config object [0xbcb214]+4) plus the frame, and compares it with the desktop rectangle (sub_68ef36):
// when the rectangle is wider (0x5ec026) or taller (0x5ec036) than the desktop it reports that message (0x5ec08b .. 0x5ec16c, string
// 0xaade58) and the process ends. A window as large as the desktop always fails the test by the frame size, which is what a maximized
// window, or a Resolution equal to the desktop, comes to. After the report the game goes on at 0x5ec16d with the window's current client
// size (this+0xac) instead of the configured one; the patch jumps there directly, so the game does what it does after the box, without
// the box. Found by signature (the two compares and the call that follows them; Broken World has the same code at other addresses).
bool InstallFitBox() {
    DWORD at = ds2::FindUnique("3B C1 7F 63 8B 45 F0 2B 45 E8 8B 4D E0 2B 4D D8 3B C1 7F 53 8D 45 D4 50 8D 4D E4 E8");
    if (!at) {
        ds2::log().Write("SKIP window: desktop-size box (signature not found)");
        return false;
    }
    const DWORD site = at + 0x67;     // the call that starts the report path (jg target)
    const DWORD cont = site + 0xE2;   // the code after the report
    const BYTE* p = reinterpret_cast<const BYTE*>(site);
    static const BYTE kAfter[] = {0x89, 0x45, 0x88, 0x51, 0x89, 0x65, 0x84};          // mov [ebp-78h],eax / push ecx / mov [ebp-7Ch],esp
    static const BYTE kCont[] = {0x8B, 0x85, 0x34, 0xFF, 0xFF, 0xFF, 0x05, 0xAC, 0x00, 0x00, 0x00};   // this + 0xac: the current client rectangle
    const BYTE* q = reinterpret_cast<const BYTE*>(cont);
    // both jg must lead to the site, and the code at the continuation must be the current-size code
    if (reinterpret_cast<const BYTE*>(at)[3] != 0x63 || p[0] != 0xE8 || std::memcmp(p + 5, kAfter, sizeof(kAfter)) != 0 ||
        std::memcmp(q, kCont, sizeof(kCont)) != 0) {
        ds2::log().Write("SKIP window: desktop-size box @%08lX: unexpected code", site);
        return false;
    }
    BYTE expect[5], patch[5] = {0xE9};
    std::memcpy(expect, p, 5);
    const LONG rel = static_cast<LONG>(cont - (site + 5));
    std::memcpy(patch + 1, &rel, 4);
    return ds2::PatchBytes(site, expect, patch, 5, "window: no desktop-size box (the window keeps its current size)");
}

}  // namespace widescreen::winrobust
