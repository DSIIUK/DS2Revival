#include "../common/plugin.h"
#include "../common/exclusive_cursor.h"

void InstallSteadyDeviceCursor(bool (*mouseLookActive)(), void (*setExclusive)(bool));   // firstframe.cpp

namespace {

// --- System-wide keyboard lag ----------------------------------------------------------------
// At start-up the game installs a global low-level keyboard hook (SetWindowsHookExA(WH_KEYBOARD_LL) at
// 0x5ecee5, callback 0x5ed327; it only suppresses the Windows key and shortcuts in fullscreen) on its frame
// thread and never removes it. Windows routes EVERY keystroke of EVERY app through that thread, so whenever
// a frame is slow, typing anywhere stalls (up to LowLevelHooksTimeout per key). The game ignores the result
// (it just stores the handle), so refusing it is safe; in a borderless window the Windows key is harmless.
using SetWindowsHookExA_t = HHOOK(WINAPI*)(int, HOOKPROC, HINSTANCE, DWORD);
SetWindowsHookExA_t g_SetWindowsHookExA;
// The game's one call is remembered, so that the setting can make it or take the hook away later. (The exe imports no
// UnhookWindowsHookEx, so the handle it was given, or the null, is never used again.)
bool g_noKeyHook;
HOOKPROC g_keyProc;
HINSTANCE g_keyMod;
DWORD g_keyThreadArg, g_keyInstaller;   // the call's thread id argument, and the thread that made it (its message loop runs the hook)
HHOOK g_keyHandle;

HHOOK WINAPI HookSetWindowsHookExA(int id, HOOKPROC proc, HINSTANCE mod, DWORD thread) {
    if (id == WH_KEYBOARD_LL) {
        g_keyProc = proc;
        g_keyMod = mod;
        g_keyThreadArg = thread;
        g_keyInstaller = GetCurrentThreadId();
        if (g_noKeyHook) {
            ds2::log().Detail("input: global keyboard hook not installed (stops system-wide typing lag)");
            return nullptr;
        }
        return g_keyHandle = g_SetWindowsHookExA(id, proc, mod, thread);
    }
    return g_SetWindowsHookExA(id, proc, mod, thread);
}

// --- Stutter while the mouse moves -----------------------------------------------------------
// Windows sends WM_SETCURSOR for every mouse movement over the window. The game's window procedure answers each
// one, while its own cursor is active, with SetCursor(NULL) followed by IDirect3DDevice9::ShowCursor(TRUE)
// (Broken World 0x52981b..0x52984f; the Steam game has the same handler) - two real cursor changes per mouse
// event, i.e. thousands of window-manager calls per second with a modern mouse. Each can block on the window
// manager's lock: profiled hitches (25-125 ms frames) spent 27% of their time in NtUserSetCursor from this
// handler, against 6% in normal frames. Pass WM_SETCURSOR (client area) to the game only when the cursor is not
// already the one the game set last time, or at most every 100 ms, so cursor changes still show up.
WNDPROC g_gameWndProc;
HCURSOR g_lastCursor;
DWORD g_lastPass;
bool g_quietOn;   // [Fixes] QuietCursor; the class is always registered with our procedure, which passes everything on while this is off

LRESULT CALLBACK QuietCursorWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_quietOn && msg == WM_SETCURSOR && LOWORD(lp) == HTCLIENT) {
        HCURSOR cur = GetCursor();
        DWORD now = GetTickCount();
        if (cur && cur == g_lastCursor && now - g_lastPass < 100) return TRUE;
        LRESULT r = CallWindowProcA(g_gameWndProc, h, msg, wp, lp);
        g_lastCursor = GetCursor();
        g_lastPass = now;
        return r;
    }
    return CallWindowProcA(g_gameWndProc, h, msg, wp, lp);
}

bool IsGameClass(LPCSTR name) {
    return name && !IS_INTRESOURCE(name) && _strnicmp(name, "gpgwndclass", 11) == 0;
}

using RegisterClassA_t = ATOM(WINAPI*)(const WNDCLASSA*);
using RegisterClassExA_t = ATOM(WINAPI*)(const WNDCLASSEXA*);
RegisterClassA_t g_RegisterClassA;
RegisterClassExA_t g_RegisterClassExA;

ATOM WINAPI HookRegisterClassA(const WNDCLASSA* wc) {
    if (wc && IsGameClass(wc->lpszClassName) && !g_gameWndProc) {
        WNDCLASSA copy = *wc;
        g_gameWndProc = wc->lpfnWndProc;
        copy.lpfnWndProc = QuietCursorWndProc;
        ds2::log().Detail("input: cursor updates of window class %s filtered (stutter while moving the mouse)", wc->lpszClassName);
        return g_RegisterClassA(&copy);
    }
    return g_RegisterClassA(wc);
}

ATOM WINAPI HookRegisterClassExA(const WNDCLASSEXA* wc) {
    if (wc && IsGameClass(wc->lpszClassName) && !g_gameWndProc) {
        WNDCLASSEXA copy = *wc;
        g_gameWndProc = wc->lpfnWndProc;
        copy.lpfnWndProc = QuietCursorWndProc;
        ds2::log().Detail("input: cursor updates of window class %s filtered (stutter while moving the mouse)", wc->lpszClassName);
        return g_RegisterClassExA(&copy);
    }
    return g_RegisterClassExA(wc);
}

// --- Camera spinning wildly with the middle mouse button at high frame rates ------------------------------
// While the middle button is held, every frame the game reads the cursor, turns the camera by its distance from
// the window centre, and puts it back at the centre: SetCursorPos from one call site (Steam 0x5efc84, Broken World
// 0x614b5a, in the function after the "+0x124/+0x128 = centre" stores). Since Windows 10 1709 such a warp is not
// reliably seen by the next read (SDL issue 2695); at hundreds of frames per second the game reads again within
// about a millisecond (DS2Widescreen LogCursor) and counts the same movement again, frame after frame.
// Fix: that one call no longer moves the real cursor. The (hidden) real cursor moves freely and the game is shown
// real position + offset, the offset making its read right after the recentre equal the centre - the same
// deltas, with no warp to wait for. Only when the real cursor nears its monitor's edge is it warped back for
// real; reads that still show the old position then are answered with the centre. Mouse-look ends on any
// other SetCursorPos (the game's restore of the cursor), ShowCursor(TRUE), or 250 ms without a recentre; the
// real cursor is then put where the game believes it is.
//
// Two limits (owner report, 2026-11-14: "middle mouse to look around is bad in windowed and fullscreen"):
//  - The game takes the button release from WM_MBUTTONUP only: its imports have no SetCapture, ClipCursor or button polling
//    (GetAsyncKeyState is imported but has no reference; the window procedure's 0x207 / 0x208 cases feed the drag). The game's own
//    recentre keeps the pointer in the window; with the free-moving pointer of the fix, in a window smaller than the screen
//    the pointer can leave the window during the drag (the monitor's edge is far away), and a release outside is delivered to
//    another window, never to the game: the drag goes on (the camera follows the pointer as if the button were held) and the
//    game's restore of the pointer never runs. So the window holds the mouse capture for the length of the drag (SetCapture
//    at its start, ReleaseCapture where it ends): Windows then sends the release to the window wherever the pointer is.
//    [Mechanism from the code and Windows' documented capture rules; not yet seen with a real pointer.]
//  - In exclusive fullscreen (the game's present parameters say Windowed = FALSE) the pointer is not hidden during the
//    drag, so the fix's free pointer and its warps back to the centre showed. There the game's own recentre runs as it
//    always did (no steady drag). [Hypothesis: the exclusive modes are vsync-bound, so the double count the fix is for does not arise.]
constexpr char kRecentrePattern[] =
    "8B 45 F0 8B 80 AC 00 00 00 8B 4D F0 03 81 24 01 00 00 50 FF 15 ?? ?? ?? ?? 8A 45 FF C9 C2 04 00";
constexpr DWORD kRecentreCallOffset = 19;   // FF 15 [SetCursorPos]

using SetCursorPos_t = BOOL(WINAPI*)(int, int);
using GetCursorPos_t = BOOL(WINAPI*)(LPPOINT);
using ShowCursor_t = int(WINAPI*)(BOOL);
SetCursorPos_t g_SetCursorPos;
GetCursorPos_t g_GetCursorPos;
ShowCursor_t g_ShowCursor;
DWORD g_recentreSlot;         // the IAT slot the call used: called at run time, so later hooks (DS2Widescreen) apply
bool g_inRecentre;            // inside the game's recentre call
bool g_mouseLook;             // the game sees real cursor + g_off
POINT g_off;
DWORD g_lastRecentre;
bool g_warping;               // the real cursor was warped from g_warpFrom to g_warpTo; reads may lag behind
POINT g_warpFrom, g_warpTo;
DWORD g_warpAt;
bool g_exclusive;             // the game runs in exclusive fullscreen: its own recentre, no steady drag
bool g_steadyOn;              // [Fixes] SteadyCameraDrag (off: every call goes through as the game's own)
bool g_steadyInstalled;
HWND g_captureWnd;            // the window holding the mouse capture for the drag (ours), else null
int g_captureLogs;

BOOL WINAPI RecentreThunk(int x, int y) {
    g_inRecentre = true;
    BOOL ok = (*reinterpret_cast<SetCursorPos_t*>(g_recentreSlot))(x, y);
    g_inRecentre = false;
    return ok;
}
void* g_recentreTarget = reinterpret_cast<void*>(&RecentreThunk);   // "call [g_recentreTarget]"

bool AnyMouseButtonDown() {
    for (int vk : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2})
        if (GetAsyncKeyState(vk) & 0x8000) return true;
    return false;
}

// The drag's window takes the mouse capture, so that the button release is delivered to it wherever the pointer is. Called on the
// game's window thread from the recentre call, with the button down: SetCapture needs a button held (or the pointer over the window).
void BeginDragCapture() {
    if (g_captureWnd || !AnyMouseButtonDown()) return;   // no real button (a test harness' virtual drag): nothing to catch
    HWND w = GetActiveWindow();   // the active window of THIS thread: the capture is only valid from the window's own thread
    if (!w || GetCapture() == w || GetWindowThreadProcessId(w, nullptr) != GetCurrentThreadId()) return;
    SetCapture(w);
    bool ok = GetCapture() == w;
    if (ok) g_captureWnd = w;
    if (g_captureLogs < 3) {
        ++g_captureLogs;
        ds2::log().Write("input: steady camera drag: mouse capture %s (window %p)", ok ? "taken" : "refused", static_cast<void*>(w));
    }
}

void EndDragCapture() {
    HWND w = g_captureWnd;
    g_captureWnd = nullptr;
    if (!w) return;
    if (GetWindowThreadProcessId(w, nullptr) == GetCurrentThreadId()) {
        if (GetCapture() == w) ReleaseCapture();
    } else {
        PostMessageA(w, WM_CANCELMODE, 0, 0);   // another thread: the window's default handling releases the capture
    }
}

void EndMouseLook(const POINT* real) {
    EndDragCapture();
    if (!g_mouseLook) return;
    g_mouseLook = false;
    g_warping = false;
    POINT r;
    if (!real && g_GetCursorPos(&r)) real = &r;
    if (real && (g_off.x || g_off.y)) g_SetCursorPos(real->x + g_off.x, real->y + g_off.y);
    g_off = {0, 0};
}

bool NearMonitorEdge(POINT p) {
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfoA(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi)) return true;
    const RECT& m = mi.rcMonitor;
    LONG mx = (m.right - m.left) / 8, my = (m.bottom - m.top) / 8;
    return p.x < m.left + mx || p.x >= m.right - mx || p.y < m.top + my || p.y >= m.bottom - my;
}

BOOL WINAPI SteadySetCursorPos(int x, int y) {
    if (!g_inRecentre || g_exclusive || !g_steadyOn) {   // the game placing the cursor itself (e.g. back where the drag started), or exclusive fullscreen
        g_mouseLook = false;
        g_warping = false;
        g_off = {0, 0};
        EndDragCapture();
        return g_SetCursorPos(x, y);
    }
    POINT real;
    if (!g_GetCursorPos(&real)) return g_SetCursorPos(x, y);
    g_lastRecentre = GetTickCount();
    bool starting = !g_mouseLook;
    g_mouseLook = true;
    if (starting) BeginDragCapture();
    if (g_warping && g_lastRecentre - g_warpAt < 100) {   // the last warp is not visible yet: keep waiting for it
        g_warpTo = {x, y};
        return TRUE;
    }
    g_warping = false;
    if (NearMonitorEdge(real)) {
        g_warping = true;
        g_warpFrom = real;
        g_warpTo = {x, y};
        g_warpAt = g_lastRecentre;
        g_off = {0, 0};
        return g_SetCursorPos(x, y);
    }
    g_off = {x - real.x, y - real.y};
    return TRUE;
}

BOOL WINAPI SteadyGetCursorPos(LPPOINT p) {
    BOOL ok = g_GetCursorPos(p);
    if (!ok || !p || !g_mouseLook) return ok;
    DWORD now = GetTickCount();
    if (now - g_lastRecentre > 250) {   // mouse-look ended without a restore or ShowCursor
        EndMouseLook(p);
        return g_GetCursorPos(p);
    }
    if (g_warping) {
        auto d2 = [](POINT a, POINT b) { return double(a.x - b.x) * (a.x - b.x) + double(a.y - b.y) * (a.y - b.y); };
        if (now - g_warpAt < 100 && d2(*p, g_warpFrom) < d2(*p, g_warpTo)) {   // still the pre-warp position
            *p = g_warpTo;
            return ok;
        }
        g_warping = false;
    }
    p->x += g_off.x;
    p->y += g_off.y;
    return ok;
}

int WINAPI SteadyShowCursor(BOOL show) {
    if (show) EndMouseLook(nullptr);
    return g_ShowCursor(show);
}

bool MouseLookActive() { return g_mouseLook; }

// Called by the d3d hub callbacks (firstframe.cpp) at every device creation / reset: does the game see exclusive fullscreen?
void SetGameExclusive(bool exclusive) {
    static bool first = true;
    if (!first && exclusive == g_exclusive) return;
    first = false;
    g_exclusive = exclusive;
    ds2::log().Write("input: steady camera drag: %s", exclusive ? "off, the game runs in exclusive fullscreen (its own camera drag)" : "on, the game runs windowed");
    if (exclusive) EndMouseLook(nullptr);
}

void InstallSteadyMouseLook(const ds2::Ini& ini) {
    DWORD at = ds2::FindUnique(kRecentrePattern);
    if (!at) {
        ds2::log().Write("SKIP input: steady camera drag (recentre call not found)");
        return;
    }
    DWORD operand = at + kRecentreCallOffset + 2;
    DWORD slot = *reinterpret_cast<const DWORD*>(operand);
    if (slot != ds2::ImportSlot("USER32.dll", "SetCursorPos")) {
        ds2::log().Write("SKIP input: steady camera drag (call at %08lX is not SetCursorPos)", operand - 2);
        return;
    }
    g_SetCursorPos = static_cast<SetCursorPos_t>(
        ds2::HookImport("USER32.dll", "SetCursorPos", reinterpret_cast<void*>(SteadySetCursorPos), "SetCursorPos (steady camera drag)"));
    g_GetCursorPos = static_cast<GetCursorPos_t>(
        ds2::HookImport("USER32.dll", "GetCursorPos", reinterpret_cast<void*>(SteadyGetCursorPos), "GetCursorPos (steady camera drag)"));
    g_ShowCursor = static_cast<ShowCursor_t>(
        ds2::HookImport("USER32.dll", "ShowCursor", reinterpret_cast<void*>(SteadyShowCursor), "ShowCursor (steady camera drag)"));
    if (!g_SetCursorPos || !g_GetCursorPos) return;
    g_recentreSlot = slot;
    DWORD target = reinterpret_cast<DWORD>(&g_recentreTarget);
    g_steadyInstalled = ds2::PatchBytes(operand, &slot, &target, 4, "input: camera drag without a cursor warp every frame");
    char mode[32];
    ini.String("Display", "Mode", "borderless", mode, sizeof(mode));
    g_exclusive = ds2::excursor::ExclusiveMode(mode, GetCommandLineA());   // until the first device says what the game really got
    InstallSteadyDeviceCursor(MouseLookActive, SetGameExclusive);
}

}  // namespace

void InstallInputFixes(const ds2::Ini& ini) {
    // These two hooks go in whatever the setting says: the calls they wrap happen only once, while the game starts.
    g_noKeyHook = ini.Bool("Fixes", "NoGlobalKeyboardHook", true);
    g_SetWindowsHookExA = static_cast<SetWindowsHookExA_t>(ds2::HookImport(
        "USER32.dll", "SetWindowsHookExA", reinterpret_cast<void*>(HookSetWindowsHookExA), "SetWindowsHookExA (no global keyboard hook)"));
    g_quietOn = ini.Bool("Fixes", "QuietCursor", true);
    g_RegisterClassA = static_cast<RegisterClassA_t>(ds2::HookImport(
        "USER32.dll", "RegisterClassA", reinterpret_cast<void*>(HookRegisterClassA), "RegisterClassA (cursor update filter)"));
    g_RegisterClassExA = static_cast<RegisterClassExA_t>(ds2::HookImport(
        "USER32.dll", "RegisterClassExA", reinterpret_cast<void*>(HookRegisterClassExA), "RegisterClassExA (cursor update filter)"));
    g_steadyOn = ini.Bool("Fixes", "SteadyCameraDrag", true);
    if (g_steadyOn) InstallSteadyMouseLook(ini);
}

// DS2ApplyLiveSetting (fixes.cpp), on the game's main thread: 1 = applied, -1 = a restart is needed.
int ApplyNoGlobalKeyboardHook(bool on) {
    if (!g_SetWindowsHookExA) return -1;
    g_noKeyHook = on;
    if (on) {
        if (g_keyHandle && !UnhookWindowsHookEx(g_keyHandle)) return -1;
        g_keyHandle = nullptr;
    } else if (g_keyProc && !g_keyHandle) {
        if (GetCurrentThreadId() != g_keyInstaller) return -1;   // the hook would be called on a thread that may not pump messages
        g_keyHandle = g_SetWindowsHookExA(WH_KEYBOARD_LL, g_keyProc, g_keyMod, g_keyThreadArg);
        if (!g_keyHandle) return -1;
    }
    return 1;
}

int ApplyQuietCursor(bool on) {
    if (!g_gameWndProc) return -1;
    g_lastCursor = nullptr;
    g_quietOn = on;
    return 1;
}

int ApplySteadyCameraDrag(const ds2::Ini& ini, bool on) {
    g_steadyOn = on;
    if (!on) {
        if (g_steadyInstalled) EndMouseLook(nullptr);   // a drag in progress: the pointer goes where the game believes it is
        return 1;
    }
    if (!g_steadyInstalled) InstallSteadyMouseLook(ini);
    return g_steadyInstalled ? 1 : -1;
}
