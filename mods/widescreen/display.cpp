// Display: borderless window at the desktop resolution (ultrawide included), menus scaled to fit.
//
// DS2 renders any resolution in windowed mode (the 3D view widens; the HUD is laid out per corner), but:
//   - exclusive fullscreen offers few modes, falls back to 640x480 and breaks with overlays (a failed
//     IDirect3DDevice9::Reset is fatal: Rapi.cpp "GetBackBuffer" error);
//   - the front end (menus) is an 800x600 layout: in a bigger window it stays 800x600 in the top-left.
// So, for [Display] Mode=borderless:
//   - the command line gets "fullscreen=false width=W height=H" (desktop size unless Resolution=WxH);
//   - the game window becomes a borderless popup covering its monitor;
//   - the game is shown a "virtual" client size: whatever it asked for when creating/sizing its window
//     (800x600 in the menus, W x H in the world), placed UNSCALED at the top-left corner of the area it is
//     shown in. The game measures itself in screen coordinates (sub_5f36cb: GetClientRect + ClientToScreen ->
//     renderer size), so its whole "screen" is virtual: ClientToScreen/ScreenToClient/GetWindowRect are plain
//     offsets, and only the boundary to the real world scales: GetCursorPos/SetCursorPos, mouse messages;
//   - the game's three IDirect3DDevice9::Present calls are patched to present into a centered,
//     aspect-correct rectangle of the real window (black bars around it). In the world the virtual size
//     equals the window, so nothing is scaled.
// Mode=window only forces windowed rendering at the chosen resolution; Mode=off leaves video alone.
#include "../common/patch.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {


// "push 0 x4; push eax; call [ecx+0x44]" = device->Present(NULL, NULL, NULL, NULL) in the renderer
// (end of frame and two loading-screen paths).
// Located by signature (same code in Steam v2.3 at 0x50702e/0x509e1d/0x509e8a and Broken World at
// 0x5152fe/0x5180ed/0x51815a); each pattern starts 16 bytes before the "push 0" sequence.
const char* const kPresentPatterns[] = {
    "84 C0 75 29 8B 86 C0 06 00 00 85 C0 74 1F 8B 08 6A 00 6A 00 6A 00 6A 00 50 FF 51 44 8A 86 F8 06 00 00",
    "C3 07 00 00 84 C0 74 31 8B 86 C0 06 00 00 8B 08 6A 00 6A 00 6A 00 6A 00 50 FF 51 44 8A 86 F8 06 00 00",
    "E8 ?? ?? ?? ?? 02 B3 01 8B 86 C0 06 00 00 8B 08 6A 00 6A 00 6A 00 6A 00 50 FF 51 44 84 DB 5B 74 14",
};
constexpr DWORD kPresentPatternOffset = 16;
constexpr BYTE kPresentOrig[12] = {0x6A, 0x00, 0x6A, 0x00, 0x6A, 0x00, 0x6A, 0x00, 0x50, 0xFF, 0x51, 0x44};

enum class Mode { Off, Window, Borderless };
Mode g_mode = Mode::Borderless;
int g_width = 0, g_height = 0;   // requested resolution (0 = desktop)

HWND g_wnd = nullptr;
WNDPROC g_origProc = nullptr;
std::atomic<LONG> g_vw{800}, g_vh{600};   // the game's idea of its client size
RECT g_mon{};                            // monitor rect (screen coordinates) = real client area

using GetCommandLineA_t = LPSTR(WINAPI*)();
using CreateWindowExA_t = HWND(WINAPI*)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
using MoveWindow_t = BOOL(WINAPI*)(HWND, int, int, int, int, BOOL);
using SetWindowPos_t = BOOL(WINAPI*)(HWND, HWND, int, int, int, int, UINT);
using GetClientRect_t = BOOL(WINAPI*)(HWND, LPRECT);
using PointConv_t = BOOL(WINAPI*)(HWND, LPPOINT);
using SetWindowLongA_t = LONG(WINAPI*)(HWND, int, LONG);
using AdjustWindowRect_t = BOOL(WINAPI*)(LPRECT, DWORD, BOOL);
using GetCursorPos_t = BOOL(WINAPI*)(LPPOINT);
using SetCursorPos_t = BOOL(WINAPI*)(int, int);
GetCommandLineA_t g_GetCommandLineA;
CreateWindowExA_t g_CreateWindowExA;
MoveWindow_t g_MoveWindow;
SetWindowPos_t g_SetWindowPos;
GetClientRect_t g_GetClientRect;
PointConv_t g_ScreenToClient, g_ClientToScreen;
SetWindowLongA_t g_SetWindowLongA;
AdjustWindowRect_t g_AdjustWindowRect;
GetClientRect_t g_GetWindowRect;
GetCursorPos_t g_GetCursorPos;
SetCursorPos_t g_SetCursorPos;

constexpr DWORD kPopupStyle = WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_SYSMENU | WS_MINIMIZEBOX;

bool Virtualized(HWND h) { return g_mode == Mode::Borderless && h && h == g_wnd; }

int MonW() { return g_mon.right - g_mon.left; }
int MonH() { return g_mon.bottom - g_mon.top; }

// Where the game's virtual client area is shown inside the real client area.
RECT DestRect() {
    LONG vw = g_vw, vh = g_vh;
    int mw = MonW(), mh = MonH();
    RECT r{0, 0, mw, mh};
    if (vw <= 0 || vh <= 0 || (vw == mw && vh == mh)) return r;
    if (static_cast<LONGLONG>(mw) * vh > static_cast<LONGLONG>(mh) * vw) {   // wider than the content: bars left/right
        int w = static_cast<int>(static_cast<LONGLONG>(mh) * vw / vh);
        r.left = (mw - w) / 2;
        r.right = r.left + w;
    } else {
        int h = static_cast<int>(static_cast<LONGLONG>(mw) * vh / vw);
        r.top = (mh - h) / 2;
        r.bottom = r.top + h;
    }
    return r;
}

POINT RealToVirtual(LONG x, LONG y) {
    RECT d = DestRect();
    LONG dw = d.right - d.left, dh = d.bottom - d.top;
    if (dw <= 0 || dh <= 0) return {x, y};
    return {static_cast<LONG>((static_cast<LONGLONG>(x) - d.left) * g_vw / dw),
            static_cast<LONG>((static_cast<LONGLONG>(y) - d.top) * g_vh / dh)};
}

POINT VirtualToReal(LONG x, LONG y) {
    RECT d = DestRect();
    LONG vw = g_vw, vh = g_vh;
    if (vw <= 0 || vh <= 0) return {x, y};
    return {static_cast<LONG>(d.left + static_cast<LONGLONG>(x) * (d.right - d.left) / vw),
            static_cast<LONG>(d.top + static_cast<LONGLONG>(y) * (d.bottom - d.top) / vh)};
}

// Virtual screen position of the game's client (0,0): the top-left of the area it is shown in.
POINT VirtualOrigin() {
    RECT d = DestRect();
    return {g_mon.left + d.left, g_mon.top + d.top};
}

POINT RealScreenToVirtual(POINT p) {
    POINT v = RealToVirtual(p.x - g_mon.left, p.y - g_mon.top), o = VirtualOrigin();
    return {v.x + o.x, v.y + o.y};
}

POINT VirtualScreenToReal(POINT p) {
    POINT o = VirtualOrigin(), r = VirtualToReal(p.x - o.x, p.y - o.y);
    return {r.x + g_mon.left, r.y + g_mon.top};
}

void PaintBars() {
    if (!g_wnd) return;
    RECT d = DestRect();
    HDC dc = GetDC(g_wnd);
    if (!dc) return;
    auto black = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RECT parts[4] = {{0, 0, MonW(), d.top}, {0, d.bottom, MonW(), MonH()}, {0, d.top, d.left, d.bottom},
                     {d.right, d.top, MonW(), d.bottom}};
    for (auto& p : parts)
        if (p.right > p.left && p.bottom > p.top) FillRect(dc, &p, black);
    ReleaseDC(g_wnd, dc);
}

void UpdateMonitor(HWND h) {
    MONITORINFO mi{sizeof(mi)};
    HMONITOR m = h ? MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (GetMonitorInfoA(m, &mi)) g_mon = mi.rcMonitor;
}

// Present into the destination rectangle (patched call sites; stdcall, one argument = the device).
HRESULT __stdcall DisplayPresent(void* device) {
    using Present_t = HRESULT(__stdcall*)(void*, const RECT*, const RECT*, HWND, const void*);
    auto present = reinterpret_cast<Present_t>((*static_cast<void***>(device))[17]);
    if (g_mode != Mode::Borderless || !g_wnd) return present(device, nullptr, nullptr, nullptr, nullptr);
    RECT d = DestRect();
    bool full = d.left == 0 && d.top == 0 && d.right == MonW() && d.bottom == MonH();
    return present(device, nullptr, full ? nullptr : &d, nullptr, nullptr);
}

void LogWheel(UINT msg, WPARAM wp);

LRESULT CALLBACK DisplayWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MOUSEWHEEL) LogWheel(msg, wp);
    if (g_mode == Mode::Borderless) {
        if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST && msg != WM_MOUSEWHEEL && msg != WM_MOUSEHWHEEL) {
            POINT v = RealToVirtual(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)));
            lp = MAKELPARAM(static_cast<WORD>(v.x), static_cast<WORD>(v.y));
        } else if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) {   // screen coordinates
            POINT v = RealScreenToVirtual({static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))});
            lp = MAKELPARAM(static_cast<WORD>(v.x), static_cast<WORD>(v.y));
        } else if (msg == WM_SIZE && wp != SIZE_MINIMIZED) {
            lp = MAKELPARAM(static_cast<WORD>(g_vw.load()), static_cast<WORD>(g_vh.load()));
        } else if (msg == WM_ERASEBKGND) {
            PaintBars();
            return 1;
        } else if (msg == WM_GETMINMAXINFO) {
            LRESULT r = CallWindowProcA(g_origProc, h, msg, wp, lp);
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMaxSize = {MonW(), MonH()};
            mmi->ptMaxTrackSize = {MonW(), MonH()};
            return r;
        } else if (msg == WM_DISPLAYCHANGE) {
            UpdateMonitor(h);
        }
    }
    return CallWindowProcA(g_origProc, h, msg, wp, lp);
}

// ---- API hooks ----------------------------------------------------------------------------------
char g_cmdline[2048];

LPSTR WINAPI HookGetCommandLineA() {
    return g_cmdline[0] ? g_cmdline : g_GetCommandLineA();
}

HWND WINAPI HookCreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR title, DWORD style, int x, int y, int w, int h, HWND parent,
                                HMENU menu, HINSTANCE inst, LPVOID param) {
    bool main = !g_wnd && cls && reinterpret_cast<UINT_PTR>(cls) > 0xffff && _strnicmp(cls, "gpgwndclass_", 12) == 0;
    // Create at the size the game asks for (it sizes itself from the first WM_SIZE), without a frame and
    // hidden; then put our translation in front of the game's window procedure and only then cover the monitor.
    DWORD shown = style & WS_VISIBLE;
    if (main && g_mode == Mode::Borderless) {
        style = kPopupStyle;
        ex &= ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME);
        if (w > 0 && h > 0 && w != CW_USEDEFAULT && h != CW_USEDEFAULT) {
            g_vw = w;
            g_vh = h;
        }
    }
    HWND wnd = g_CreateWindowExA(ex, cls, title, style, x, y, w, h, parent, menu, inst, param);
    if (main && wnd) {
        g_wnd = wnd;
        if (g_mode == Mode::Borderless) {
            g_origProc = reinterpret_cast<WNDPROC>(
                g_SetWindowLongA(wnd, GWL_WNDPROC, reinterpret_cast<LONG>(DisplayWndProc)));
            UpdateMonitor(wnd);
            g_SetWindowPos(wnd, nullptr, g_mon.left, g_mon.top, MonW(), MonH(),
                           SWP_NOZORDER | SWP_NOACTIVATE | (shown ? SWP_SHOWWINDOW : 0));
            ds2::log().Write("display: borderless game window %p on monitor %ldx%ld, game size %ldx%ld",
                             static_cast<void*>(wnd), static_cast<long>(MonW()), static_cast<long>(MonH()),
                             static_cast<long>(g_vw.load()), static_cast<long>(g_vh.load()));
        }
    }
    return wnd;
}

void SetVirtualSize(int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (g_vw != w || g_vh != h) ds2::log().Write("display: game size %dx%d", w, h);
    g_vw = w;
    g_vh = h;
}

// The game's resize requests change only its virtual size; the real window keeps covering the monitor. A
// synthetic WM_SIZE goes to the game only when that size really changed (a restored WM_SIZE also marks the
// game active again, sub_5ebc6f), and never while minimized; a re-entry guard stops feedback loops.
bool g_resizing = false;

void NotifyGameSize(HWND h, int w, int hh) {
    LONG ow = g_vw, oh = g_vh;
    SetVirtualSize(w, hh);
    if ((ow == g_vw && oh == g_vh) || IsIconic(h) || g_resizing) return;
    g_resizing = true;
    SendMessageA(h, WM_SIZE, SIZE_RESTORED, MAKELPARAM(static_cast<WORD>(w), static_cast<WORD>(hh)));
    g_resizing = false;
    PaintBars();
}

BOOL WINAPI HookMoveWindow(HWND h, int x, int y, int w, int hh, BOOL repaint) {
    if (!Virtualized(h)) return g_MoveWindow(h, x, y, w, hh, repaint);
    UpdateMonitor(h);
    BOOL ok = g_MoveWindow(h, g_mon.left, g_mon.top, MonW(), MonH(), repaint);
    if (ok) NotifyGameSize(h, w, hh);
    return ok;
}

BOOL WINAPI HookSetWindowPos(HWND h, HWND after, int x, int y, int w, int hh, UINT flags) {
    if (!Virtualized(h)) return g_SetWindowPos(h, after, x, y, w, hh, flags);
    bool sized = !(flags & SWP_NOSIZE);
    UpdateMonitor(h);
    // Only a size request needs our full-monitor geometry; z-order/show-only calls pass their flags through.
    BOOL ok = sized ? g_SetWindowPos(h, after, g_mon.left, g_mon.top, MonW(), MonH(), flags & ~SWP_NOMOVE)
                    : g_SetWindowPos(h, after, 0, 0, 0, 0, flags | SWP_NOMOVE | SWP_NOSIZE);
    if (ok && sized) NotifyGameSize(h, w, hh);
    return ok;
}

BOOL WINAPI HookGetClientRect(HWND h, LPRECT r) {
    if (!Virtualized(h) || !r || IsIconic(h)) return g_GetClientRect(h, r);
    *r = {0, 0, g_vw, g_vh};
    return TRUE;
}

BOOL WINAPI HookScreenToClient(HWND h, LPPOINT p) {
    if (!p || !Virtualized(h)) return g_ScreenToClient(h, p);
    POINT o = VirtualOrigin();
    p->x -= o.x;
    p->y -= o.y;
    return TRUE;
}

BOOL WINAPI HookClientToScreen(HWND h, LPPOINT p) {
    if (!p || !Virtualized(h)) return g_ClientToScreen(h, p);
    POINT o = VirtualOrigin();
    p->x += o.x;
    p->y += o.y;
    return TRUE;
}

BOOL WINAPI HookGetWindowRect(HWND h, LPRECT r) {
    if (!r || !Virtualized(h) || IsIconic(h)) return g_GetWindowRect(h, r);
    POINT o = VirtualOrigin();
    *r = {o.x, o.y, o.x + g_vw, o.y + g_vh};
    return TRUE;
}

// [Display] LogCursor=1 (diagnostic, off by default): the camera's mouse rotation recentres the cursor with
// SetCursorPos every frame and measures the next GetCursorPos against the centre. Logs once a second how that
// next read relates to the position just set: exact, still the old position (the warp not applied yet), or moved.
struct CursorStats {
    bool on = false, awaiting = false;
    POINT set{}, pre{};
    LARGE_INTEGER setAt{}, windowStart{}, freq{};
    unsigned sets = 0, gets = 0, exact = 0, stale = 0, moved = 0;
    double offSum = 0, offMax = 0, gapSum = 0;
} g_cs;

void CursorStatsRead(POINT raw) {
    CursorStats& c = g_cs;
    ++c.gets;
    if (!c.awaiting) return;
    c.awaiting = false;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    c.gapSum += static_cast<double>(now.QuadPart - c.setAt.QuadPart) * 1e6 / static_cast<double>(c.freq.QuadPart);
    double dx = raw.x - c.set.x, dy = raw.y - c.set.y, off = dx * dx + dy * dy;
    if (off == 0) {
        ++c.exact;
    } else if (raw.x == c.pre.x && raw.y == c.pre.y) {
        ++c.stale;
    } else {
        ++c.moved;
        off = std::sqrt(off);
        c.offSum += off;
        if (off > c.offMax) c.offMax = off;
    }
}

void CursorStatsSet(POINT set) {
    CursorStats& c = g_cs;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (c.sets && (now.QuadPart - c.windowStart.QuadPart) > c.freq.QuadPart) {
        unsigned n = c.exact + c.stale + c.moved;
        ds2::log().Write("cursor: %u recentres, %u reads in %.1f s; read after a recentre: %u exact, %u still the old "
                         "position, %u elsewhere (avg %.1f px, max %.0f px off); avg %.0f us after the recentre",
                         c.sets, c.gets,
                         static_cast<double>(now.QuadPart - c.windowStart.QuadPart) / static_cast<double>(c.freq.QuadPart),
                         c.exact, c.stale, c.moved, c.moved ? c.offSum / c.moved : 0.0, c.offMax, n ? c.gapSum / n : 0.0);
        c.sets = c.gets = c.exact = c.stale = c.moved = 0;
        c.offSum = c.offMax = c.gapSum = 0;
    }
    if (!c.sets) c.windowStart = now;
    ++c.sets;
    c.set = set;
    c.setAt = now;
    c.awaiting = true;
}

// With LogCursor: every wheel message the window receives (a notch is 120; smooth-scrolling wheels send less).
void LogWheel(UINT, WPARAM wp) {
    if (g_cs.on) ds2::log().Write("cursor: wheel %d", static_cast<int>(static_cast<short>(HIWORD(wp))));
}

BOOL WINAPI HookGetCursorPos(LPPOINT p) {
    BOOL ok = g_GetCursorPos(p);
    if (ok && p && g_cs.on) CursorStatsRead(*p);
    if (ok && p && g_wnd && g_mode == Mode::Borderless) *p = RealScreenToVirtual(*p);
    return ok;
}

BOOL WINAPI HookSetCursorPos(int x, int y) {
    if (g_wnd && g_mode == Mode::Borderless) {
        POINT r = VirtualScreenToReal({x, y});
        x = r.x;
        y = r.y;
    }
    if (g_cs.on) {
        g_GetCursorPos(&g_cs.pre);
        BOOL ok = g_SetCursorPos(x, y);
        CursorStatsSet({x, y});
        return ok;
    }
    return g_SetCursorPos(x, y);
}

// The game sizes its window with AdjustWindowRect(style it intends: caption + border) and compares the result
// with the screen (sub_5f109a, sub_5ebeba). A full-screen client plus borders never fits, so the game falls
// back to its fullscreen path. The borderless window has no border: say so.
BOOL WINAPI HookAdjustWindowRect(LPRECT r, DWORD style, BOOL menu) {
    if (g_mode == Mode::Borderless) return r != nullptr;
    return g_AdjustWindowRect(r, style, menu);
}

LONG WINAPI HookSetWindowLongA(HWND h, int index, LONG value) {
    if (Virtualized(h)) {
        if (index == GWL_STYLE) value = kPopupStyle | (value & (WS_VISIBLE | WS_MINIMIZE));
        if (index == GWL_EXSTYLE) value &= ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME);
        if (index == GWL_WNDPROC) {   // keep our translation in front of a new game procedure
            LONG prev = reinterpret_cast<LONG>(g_origProc);
            g_origProc = reinterpret_cast<WNDPROC>(value);
            return prev;
        }
    }
    return g_SetWindowLongA(h, index, value);
}

bool HasArg(const char* cmd, const char* key) {
    size_t n = std::strlen(key);
    for (const char* p = cmd; *p; ++p)
        if ((p == cmd || p[-1] == ' ' || p[-1] == '"') && _strnicmp(p, key, n) == 0) return true;
    return false;
}

// Frame cap: the frame function (sub_5efd3e) waits out each frame to "maxfps" (default 75, AppModule+0x7c) when
// the game runs windowed (flag 0x400000 set by default; 0x200000 is the fullscreen equivalent, set only with an
// explicit maxfps). Our borderless window is windowed, so every player was held at 75 fps. Pass maxfps on the
// command line instead: the monitor's refresh rate by default ([Display] MaxFps=refresh), 0 = no cap, or a number.
// An explicit maxfps on the command line wins.
char g_maxFps[16] = "refresh";

int MaxFpsValue() {
    if (_stricmp(g_maxFps, "refresh") != 0) return std::atoi(g_maxFps);
    DEVMODEA dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) return static_cast<int>(dm.dmDisplayFrequency);
    return -1;   // unknown: leave the game's default
}

void BuildCommandLine() {
    const char* orig = g_GetCommandLineA();
    int w = g_width, h = g_height;
    if (w <= 0 || h <= 0) {
        UpdateMonitor(nullptr);
        w = MonW();
        h = MonH();
    }
    char extra[128] = "";
    if (!HasArg(orig, "fullscreen=")) strcat_s(extra, " fullscreen=false");
    // A desktop-sized window with a title bar does not fit the desktop (the game would switch to fullscreen),
    // so Mode=window only sets a resolution when one is configured.
    bool setRes = g_mode == Mode::Borderless || g_width > 0;
    if (setRes && !HasArg(orig, "width=") && !HasArg(orig, "height=")) {
        char res[48];
        sprintf_s(res, " width=%d height=%d", w, h);
        strcat_s(extra, res);
    }
    int fps = MaxFpsValue();
    if (fps >= 0 && !HasArg(orig, "maxfps=")) {
        char cap[24];
        sprintf_s(cap, " maxfps=%d", fps);
        strcat_s(extra, cap);
    }
    sprintf_s(g_cmdline, "%s%s", orig, extra);
    ds2::log().Write("display: command line +%s", extra[0] ? extra : " (nothing: set on the command line)");
}

// ---- device reset: retry instead of dying ----------------------------------------------------------
// Rapi's re-create path (sub_508260, after IDirect3DDevice9::Reset) treats a failed GetBackBuffer as fatal
// ("Video initialization failure! ... GetBackBuffer ... 0x8876086C"): seen with the Steam overlay. Returning
// false there instead is safe - the caller (sub_509550 <- Rapi::Begin) skips the frame and tries the reset
// again on the next one. Only a failure that lasts 10 s goes on to the game's original error.
// Site = "push ecx; mov esi,esp; call <report helper>" right after the failed GetBackBuffer (Steam 0x50844b,
// Broken World 0x51671b); found by signature, the jump targets are read from the code around it:
// +8 continues the error report, the "je" at +0x14 leads to "xor al,al; ...; ret" (return false).
constexpr char kBackBufferFailPattern[] =
    "53 53 50 FF 52 48 8B F8 3B FB ?? ?? ?? ?? ?? ?? 51 8B F4 E8 ?? ?? ?? ?? 89 06 E8 ?? ?? ?? ?? 83 C4 04";
constexpr DWORD kBackBufferFailPatternOffset = 16;
DWORD g_bbReturnFalse = 0, g_bbContinue = 0, g_bbReportHelper = 0;
DWORD g_failFirst = 0, g_failLast = 0, g_failCount = 0;

BOOL __stdcall ReportBackBufferFailure(HRESULT hr) {
    DWORD now = GetTickCount();
    if (now - g_failLast > 2000) {   // a new streak
        g_failFirst = now;
        g_failCount = 0;
    }
    g_failLast = now;
    if (++g_failCount <= 3 || g_failCount % 100 == 0)
        ds2::log().Write("display: device reset failed (GetBackBuffer 0x%08lX), retrying (%lu)", static_cast<unsigned long>(hr),
                         g_failCount);
    return now - g_failFirst > 10000;
}

__declspec(naked) void BackBufferFailStub() {
    __asm {
        push ecx                     // preserve, the original path starts with push ecx
        push edi                     // HRESULT of GetBackBuffer
        call ReportBackBufferFailure
        pop ecx
        test eax, eax
        jnz report
        push g_bbReturnFalse         // xor al,al; restore registers; return false
        ret
    report:
        push ecx                     // the replaced instructions...
        mov esi, esp
        mov eax, g_bbReportHelper
        call eax
        push g_bbContinue            // ...and on with the game's error report
        ret
    }
}

}  // namespace

// For the dev harness (ds2dev): a point in the GAME's client coordinates -> real client (screen=FALSE) or
// real screen (screen=TRUE) coordinates, so injected mouse input lands where the game expects it.
#pragma comment(linker, "/EXPORT:DS2GameToReal=_DS2GameToReal@8")
extern "C" BOOL __stdcall DS2GameToReal(POINT* p, BOOL screen) {
    if (!p || !g_wnd) return FALSE;
    if (g_mode == Mode::Borderless) {
        *p = VirtualToReal(p->x, p->y);
        if (screen) {
            p->x += g_mon.left;
            p->y += g_mon.top;
        }
        return TRUE;
    }
    return screen ? g_ClientToScreen ? g_ClientToScreen(g_wnd, p) : ClientToScreen(g_wnd, p) : TRUE;
}

namespace widescreen {

void InstallDisplay(const ds2::Ini& ini) {
    char mode[32], res[32];
    ini.String("Display", "Mode", "borderless", mode, sizeof(mode));
    ini.String("Display", "Resolution", "desktop", res, sizeof(res));
    ini.String("Display", "MaxFps", "refresh", g_maxFps, sizeof(g_maxFps));
    g_cs.on = ini.Bool("Display", "LogCursor", false);
    QueryPerformanceFrequency(&g_cs.freq);
    g_mode = _stricmp(mode, "off") == 0 ? Mode::Off : _stricmp(mode, "window") == 0 ? Mode::Window : Mode::Borderless;
    DWORD bb = ds2::FindUnique(kBackBufferFailPattern);
    if (ini.Bool("Display", "RetryDeviceReset", true) && bb) {
        DWORD site = bb + kBackBufferFailPatternOffset;
        auto at = [](DWORD a) { return *reinterpret_cast<const BYTE*>(a); };
        auto rel32 = [](DWORD a) { return a + 4 + *reinterpret_cast<const LONG*>(a); };
        g_bbReportHelper = rel32(site + 4);                        // call target
        g_bbContinue = site + 8;
        DWORD je = site + 0x14;                                    // 0F 84 rel32
        if (at(je) == 0x0F && at(je + 1) == 0x84) g_bbReturnFalse = rel32(je + 2);
        if (g_bbReturnFalse && at(g_bbReturnFalse) == 0x32 && at(g_bbReturnFalse + 1) == 0xC0) {   // xor al,al
            BYTE orig[8], patch[8] = {0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90};
            std::memcpy(orig, reinterpret_cast<const void*>(site), sizeof(orig));
            LONG rel = static_cast<LONG>(reinterpret_cast<DWORD>(&BackBufferFailStub) - (site + 5));
            std::memcpy(patch + 1, &rel, 4);
            ds2::PatchBytes(site, orig, patch, sizeof(patch), "display: retry a failed device reset instead of a fatal error");
        } else {
            ds2::log().Write("SKIP display: device-reset retry (unexpected code near %08lX)", site);
        }
    } else if (!bb) {
        ds2::log().Write("SKIP display: device-reset retry (signature not found)");
    }
    if (g_mode == Mode::Off) return;
    if (sscanf_s(res, "%dx%d", &g_width, &g_height) != 2) g_width = g_height = 0;
    SetProcessDPIAware();   // real pixels: no DPI bitmap scaling of the game window
    g_GetCommandLineA = static_cast<GetCommandLineA_t>(
        ds2::HookImport("KERNEL32.dll", "GetCommandLineA", reinterpret_cast<void*>(HookGetCommandLineA), "GetCommandLineA (display)"));
    if (!g_GetCommandLineA) return;
    BuildCommandLine();
    if (g_mode != Mode::Borderless) return;
    g_SetWindowLongA = static_cast<SetWindowLongA_t>(
        ds2::HookImport("USER32.dll", "SetWindowLongA", reinterpret_cast<void*>(HookSetWindowLongA), "SetWindowLongA (display)"));
    g_AdjustWindowRect = static_cast<AdjustWindowRect_t>(
        ds2::HookImport("USER32.dll", "AdjustWindowRect", reinterpret_cast<void*>(HookAdjustWindowRect), "AdjustWindowRect (display)"));
    g_CreateWindowExA = static_cast<CreateWindowExA_t>(
        ds2::HookImport("USER32.dll", "CreateWindowExA", reinterpret_cast<void*>(HookCreateWindowExA), "CreateWindowExA (display)"));
    g_MoveWindow = static_cast<MoveWindow_t>(
        ds2::HookImport("USER32.dll", "MoveWindow", reinterpret_cast<void*>(HookMoveWindow), "MoveWindow (display)"));
    g_SetWindowPos = static_cast<SetWindowPos_t>(
        ds2::HookImport("USER32.dll", "SetWindowPos", reinterpret_cast<void*>(HookSetWindowPos), "SetWindowPos (display)"));
    g_GetClientRect = static_cast<GetClientRect_t>(
        ds2::HookImport("USER32.dll", "GetClientRect", reinterpret_cast<void*>(HookGetClientRect), "GetClientRect (display)"));
    g_ScreenToClient = static_cast<PointConv_t>(
        ds2::HookImport("USER32.dll", "ScreenToClient", reinterpret_cast<void*>(HookScreenToClient), "ScreenToClient (display)"));
    g_GetWindowRect = static_cast<GetClientRect_t>(
        ds2::HookImport("USER32.dll", "GetWindowRect", reinterpret_cast<void*>(HookGetWindowRect), "GetWindowRect (display)"));
    g_GetCursorPos = static_cast<GetCursorPos_t>(
        ds2::HookImport("USER32.dll", "GetCursorPos", reinterpret_cast<void*>(HookGetCursorPos), "GetCursorPos (display)"));
    g_SetCursorPos = static_cast<SetCursorPos_t>(
        ds2::HookImport("USER32.dll", "SetCursorPos", reinterpret_cast<void*>(HookSetCursorPos), "SetCursorPos (display)"));
    g_ClientToScreen = static_cast<PointConv_t>(
        ds2::HookImport("USER32.dll", "ClientToScreen", reinterpret_cast<void*>(HookClientToScreen), "ClientToScreen (display)"));
    for (const char* pattern : kPresentPatterns) {
        DWORD found = ds2::FindUnique(pattern);
        if (!found) {
            ds2::log().Write("SKIP display: a Present call was not found (menus may not be scaled)");
            continue;
        }
        DWORD site = found + kPresentPatternOffset;
        BYTE patch[12] = {0x50, 0xE8, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
        LONG rel = static_cast<LONG>(reinterpret_cast<DWORD>(&DisplayPresent) - (site + 1 + 5));
        std::memcpy(patch + 2, &rel, 4);
        ds2::PatchBytes(site, kPresentOrig, patch, sizeof(patch), "display: Present into the scaled rectangle");
    }
}

}  // namespace widescreen
