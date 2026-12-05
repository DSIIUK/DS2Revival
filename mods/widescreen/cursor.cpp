// The mouse pointer at the interface's size ([Display] CursorScale). docs/architecture/display.md "Mouse pointer"
//
// DS2 shows its mouse pointer as a Direct3D 9 device cursor: sub_5199e0 calls IDirect3DDevice9::SetCursorProperties(hotspot, a
// 32x32 A8R8G8B8 surface) and ShowCursor(TRUE), and the window procedure repeats ShowCursor(TRUE) after every WM_SETCURSOR. Nothing
// scales it, so it is 32 physical pixels whatever the interface is: 4.4% of a 720-line screen, and 1.5% of a 2160-line one, where
// the interface (HudScale in the world, the menu enlargement in the front end) is drawn 3x as big.
//
// Here the cursor keeps its size relative to the interface it points at: the game's 32x32 bitmap is kept (read when the game sets
// it), enlarged by a WHOLE number k with nearest-neighbour (crisp texels, like the interface) and the hotspot multiplied by k, so
// the tip stays where the mouse is. k comes from [Display] CursorScale: 1 = the game's own cursor, untouched; 2..4 = that factor;
// auto = the whole number nearest to the interface scale (Factor, widescreen::CursorInterfaceScale in display.cpp).
//
// How the enlarged bitmap reaches the screen (measured, docs/architecture/display.md):
//   Windows cursor (all modes) - an HCURSOR built from the bitmap (CreateIconIndirect, any size) set with SetCursor whenever the game
//             shows or hides its cursor, and on WM_SETCURSOR. This is what is on screen in a window: the device cursor of Direct3D 9
//             is NOT a way to a larger pointer there. Passing a 64x64 / 128x128 surface to the ORIGINAL SetCursorProperties returns
//             S_OK, but the native Direct3D 9 runtime and DXVK both hand Windows a 32x32 cursor (the runtime shrinks the picture and its
//             hotspot by the same ratio, DXVK crops it and keeps the large hotspot, which then lies outside the bitmap).
//   Device cursor (exclusive fullscreen only) - there the pointer is the display's hardware cursor, which the windowed measurement says
//             nothing about, so the enlarged bitmap (power-of-two surface; 96 is padded into 128) is ALSO given to the original
//             SetCursorProperties; if Direct3D refuses the size the game's own surface is set. Untested on hardware so far (the
//             exclusive-fullscreen test machine was off line): it can only add a larger pointer, the Windows cursor stays in any case.
// The RTX Remix profile uses the Windows cursor alone (its bridge forwards the device cursor to a process that does not own the game
// window, so the Remix pointer never showed: RemixCursor); the Windows arrow stands in when the surface cannot be read there.
#include "../common/patch.h"
#include "../common/vtable_hook.h"
#include <d3d9.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace widescreen {
float CursorInterfaceScale();   // display.cpp: the scale of the interface on screen now (menu enlargement or HUD scale), >= 1
}

namespace {

constexpr UINT kMaxSrc = 64;   // the game's cursor is 32x32; anything up to this is accepted
constexpr int kMaxFactor = 4;

using SetCursorProperties_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, IDirect3DSurface9*);
using ShowCursor_t = BOOL(STDMETHODCALLTYPE*)(IDirect3DDevice9*, BOOL);
HRESULT STDMETHODCALLTYPE HookSetCursorProperties(IDirect3DDevice9* dev, UINT x, UINT y, IDirect3DSurface9* s);
BOOL STDMETHODCALLTYPE HookShowCursor(IDirect3DDevice9* dev, BOOL show);
ds2::VtableHook g_setHook(10, reinterpret_cast<void*>(HookSetCursorProperties));
ds2::VtableHook g_showHook(12, reinterpret_cast<void*>(HookShowCursor));

int g_setting = 0;        // [Display] CursorScale: 0 = auto, else 1..4
bool g_remix = false;     // the RTX Remix profile: Windows cursor only, and a size never smaller than the old screen-height rule gave
int g_deviceMode = -1;    // enlarged surface to Direct3D too: -1 = in exclusive fullscreen only, 0 = never, 1 = always (DS2_CURSOR_DEVICE, tests)
bool g_active = false;    // hooks installed
bool g_exclusive = false; // the device the game last created is an exclusive-fullscreen one

// The game's cursor, as the game set it.
struct Source {
    bool valid = false;
    UINT w = 0, h = 0, hotX = 0, hotY = 0;
    DWORD px[kMaxSrc * kMaxSrc];
} g_src;
IDirect3DDevice9* g_dev = nullptr;   // the device the game last set the cursor on
bool g_shown = false;                // the game's last ShowCursor
int g_factor = 0;                    // the factor in use (0 = nothing applied yet)
UINT g_outW = 0, g_outH = 0, g_outHotX = 0, g_outHotY = 0;   // the Windows cursor's size and hotspot
UINT g_devW = 0, g_devH = 0;         // the surface given to Direct3D (0 = the game's own)
HRESULT g_devHr = S_OK;              // Direct3D's answer to it
float g_lastScale = 1.0f;
HCURSOR g_cursor = nullptr;          // the Windows cursor (null: none of ours, the game's own shows)
bool g_cursorOwned = false;          // g_cursor was created here (DestroyCursor), not loaded
unsigned g_logs = 0;

// The whole number nearest to the interface scale, in ratio terms: the step from n to n+1 is at sqrt(n*(n+1)) (1.414, 2.449,
// 3.464), where the cursor is as many times too big as it would be too small. So 1.5 (1080p) gets 2 (64 px against an ideal 48),
// and 2.4 (the 800x600 menus on a 1440p screen) gets 2.
int RoundScale(float s) {
    int k = 1;
    while (k < kMaxFactor && static_cast<double>(s) * s >= static_cast<double>(k) * (k + 1)) ++k;
    return k;
}

int Factor() {
    float s = widescreen::CursorInterfaceScale();
    g_lastScale = s;
    if (g_setting > 0) return g_setting;
    int k = RoundScale(s);
    if (g_remix) {   // the Remix profile's first rule (screen height / 1080) stays as a floor: its world has no HUD scale
        int old = GetSystemMetrics(SM_CYSCREEN) / 1080;
        if (old > kMaxFactor) old = kMaxFactor;
        if (k < old) k = old;
    }
    return k;
}

UINT PowerOfTwo(UINT n) {
    UINT p = 1;
    while (p < n) p <<= 1;
    return p;
}

// Read the game's surface into g_src. False if it cannot be read (the Remix bridge may return nothing).
bool ReadSource(IDirect3DSurface9* s, UINT hotX, UINT hotY) {
    g_src.valid = false;
    D3DSURFACE_DESC d{};
    if (!s || FAILED(s->GetDesc(&d)) || d.Width == 0 || d.Width > kMaxSrc || d.Height == 0 || d.Height > kMaxSrc ||
        (d.Format != D3DFMT_A8R8G8B8 && d.Format != D3DFMT_X8R8G8B8))
        return false;
    D3DLOCKED_RECT lr{};
    if (FAILED(s->LockRect(&lr, nullptr, D3DLOCK_READONLY)) || !lr.pBits) return false;
    DWORD any = 0;
    for (UINT row = 0; row < d.Height; ++row) {
        const DWORD* src = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(lr.pBits) + row * lr.Pitch);
        for (UINT col = 0; col < d.Width; ++col) {
            DWORD p = src[col];
            if (d.Format == D3DFMT_X8R8G8B8) p |= 0xFF000000;
            g_src.px[row * d.Width + col] = p;
            any |= p;
        }
    }
    s->UnlockRect();
    if (!(any & 0xFF000000)) return false;   // no visible pixel: the bridge returned no real data
    g_src.w = d.Width;
    g_src.h = d.Height;
    g_src.hotX = hotX;
    g_src.hotY = hotY;
    g_src.valid = true;
    return true;
}

// Pixel (row, col) of the source enlarged by k; transparent outside it.
inline DWORD Enlarged(UINT row, UINT col, int k) {
    const UINT sy = row / k, sx = col / k;
    return (sy < g_src.h && sx < g_src.w) ? g_src.px[sy * g_src.w + sx] : 0;
}

// HCURSOR of the source enlarged by k (as dxvk's D3D9Cursor builds one); null on failure.
HCURSOR BuildCursor(int k) {
    const UINT w = g_src.w * k, h = g_src.h * k;
    DWORD* bits = new DWORD[w * h];
    for (UINT row = 0; row < h; ++row)
        for (UINT col = 0; col < w; ++col) bits[row * w + col] = Enlarged(row, col, k);
    ICONINFO info{};
    info.fIcon = FALSE;
    info.xHotspot = g_src.hotX * k;
    info.yHotspot = g_src.hotY * k;
    BYTE* mask = new BYTE[((w + 15) / 16) * 2 * h];
    std::memset(mask, 0xFF, ((w + 15) / 16) * 2 * h);   // the colour bitmap's alpha decides
    info.hbmMask = CreateBitmap(w, h, 1, 1, mask);
    info.hbmColor = CreateBitmap(w, h, 1, 32, bits);
    HCURSOR c = CreateIconIndirect(&info);
    DeleteObject(info.hbmMask);
    DeleteObject(info.hbmColor);
    delete[] mask;
    delete[] bits;
    return c;
}

// What Windows holds for a cursor (the read-back for the log): bitmap size and hotspot.
bool ReadBack(HCURSOR c, int* w, int* h, int* hx, int* hy) {
    ICONINFO ii{};
    if (!c || !GetIconInfo(c, &ii)) return false;
    BITMAP bm{};
    bool ok = GetObjectA(ii.hbmColor ? ii.hbmColor : ii.hbmMask, sizeof(bm), &bm) != 0;
    *w = bm.bmWidth;
    *h = ii.hbmColor ? bm.bmHeight : bm.bmHeight / 2;   // (a monochrome cursor stacks its AND and XOR masks)
    *hx = static_cast<int>(ii.xHotspot);
    *hy = static_cast<int>(ii.yHotspot);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return ok;
}

void ApplyWin32() { SetCursor(g_shown ? g_cursor : nullptr); }

// The enlarged cursor as a system-memory surface of power-of-two size (null on failure, *hr = why).
IDirect3DSurface9* MakeSurface(IDirect3DDevice9* dev, int k, UINT* outW, UINT* outH, HRESULT* hr) {
    const UINT w = PowerOfTwo(g_src.w * k), h = PowerOfTwo(g_src.h * k);
    *outW = w, *outH = h;
    IDirect3DSurface9* surf = nullptr;
    *hr = dev->CreateOffscreenPlainSurface(w, h, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &surf, nullptr);
    if (FAILED(*hr) || !surf) return nullptr;
    D3DLOCKED_RECT lr{};
    *hr = surf->LockRect(&lr, nullptr, 0);
    if (FAILED(*hr) || !lr.pBits) {
        surf->Release();
        return nullptr;
    }
    for (UINT row = 0; row < h; ++row) {
        DWORD* line = reinterpret_cast<DWORD*>(static_cast<BYTE*>(lr.pBits) + row * lr.Pitch);
        for (UINT col = 0; col < w; ++col) line[col] = Enlarged(row, col, k);
    }
    surf->UnlockRect();
    return surf;
}

bool DeviceCursorWanted() { return !g_remix && (g_deviceMode == 1 || (g_deviceMode < 0 && g_exclusive)); }

void LogApplied(const char* why, int k) {
    if (g_logs++ >= 16) return;
    char read[96] = "", dev[96] = "";
    int w = 0, h = 0, hx = 0, hy = 0;
    if (g_cursor && ReadBack(g_cursor, &w, &h, &hx, &hy)) sprintf_s(read, "; Windows holds %dx%d, hotspot %d,%d", w, h, hx, hy);
    if (DeviceCursorWanted() && k > 1) sprintf_s(dev, "; device cursor %ux%u: Direct3D 0x%08lX", g_devW, g_devH, static_cast<unsigned long>(g_devHr));
    ds2::log().Detail("cursor: %s: game cursor %ux%u hotspot %u,%u, interface x%.2f, CursorScale=%s -> factor %d, %s %ux%u hotspot %u,%u%s%s", why,
                      g_src.w, g_src.h, g_src.hotX, g_src.hotY, g_lastScale, g_setting ? "set" : "auto", k,
                      g_cursor ? "Windows cursor" : "the game's own cursor", g_outW, g_outH, g_outHotX, g_outHotY, read, dev);
}

// Put the cursor of factor k on screen. `game` = the game's own surface when this runs inside its SetCursorProperties call (null when
// the factor changed later: the Direct3D cursor, if it is to follow, is set again from the kept bitmap).
void Set(IDirect3DDevice9* dev, int k, IDirect3DSurface9* game, const char* why) {
    SetCursorProperties_t setProps = g_setHook.Original<SetCursorProperties_t>(dev);
    // The device cursor: the game's own surface, or (exclusive fullscreen) the enlarged one if Direct3D accepts it.
    g_devW = g_devH = 0;
    g_devHr = S_OK;
    if (DeviceCursorWanted() && k > 1) {
        IDirect3DSurface9* surf = MakeSurface(dev, k, &g_devW, &g_devH, &g_devHr);
        if (surf) {
            g_devHr = setProps(dev, g_src.hotX * k, g_src.hotY * k, surf);
            surf->Release();
        }
        if (FAILED(g_devHr)) {   // refused (driver limit): the game's own cursor stays on the device
            ds2::log().Write("cursor: Direct3D refused a %ux%u device cursor (0x%08lX): the game's own device cursor stays", g_devW, g_devH,
                             static_cast<unsigned long>(g_devHr));
            if (game) setProps(dev, g_src.hotX, g_src.hotY, game);
            g_devW = g_devH = 0;
        }
    } else if (game) {
        setProps(dev, g_src.hotX, g_src.hotY, game);
    } else if (g_deviceMode != 0 && !g_remix && g_exclusive) {   // back to factor 1 without the game's surface: from the kept bitmap
        UINT w = 0, h = 0;
        HRESULT hr = S_OK;
        if (IDirect3DSurface9* surf = MakeSurface(dev, 1, &w, &h, &hr)) {
            setProps(dev, g_src.hotX, g_src.hotY, surf);
            surf->Release();
        }
    }
    // The Windows cursor.
    if (k == 1 && !g_remix) {   // the game's own size: none of ours, the game's device cursor shows
        const bool had = g_cursor != nullptr;
        if (g_cursorOwned && g_cursor) DestroyCursor(g_cursor);
        g_cursor = nullptr;
        g_cursorOwned = false;
        g_outW = g_src.w, g_outH = g_src.h, g_outHotX = g_src.hotX, g_outHotY = g_src.hotY;
        if (had) g_showHook.Original<ShowCursor_t>(dev)(dev, g_shown);   // Direct3D puts its own cursor back on screen
    } else {
        HCURSOR arrow = LoadCursorA(nullptr, MAKEINTRESOURCEA(32512));   // IDC_ARROW
        HCURSOR c = BuildCursor(k);
        if (g_cursorOwned && g_cursor) DestroyCursor(g_cursor);
        g_cursor = c ? c : arrow;
        g_cursorOwned = c != nullptr;
        g_outW = g_src.w * k, g_outH = g_src.h * k, g_outHotX = g_src.hotX * k, g_outHotY = g_src.hotY * k;
        ApplyWin32();
    }
    g_factor = k;
    LogApplied(why, k);
}

HRESULT STDMETHODCALLTYPE HookSetCursorProperties(IDirect3DDevice9* dev, UINT x, UINT y, IDirect3DSurface9* s) {
    if (!ReadSource(s, x, y)) {   // not readable: the game's cursor as it is (Remix: the Windows arrow)
        HRESULT hr = g_setHook.Original<SetCursorProperties_t>(dev)(dev, x, y, s);
        if (g_remix) {
            if (g_cursorOwned && g_cursor) DestroyCursor(g_cursor);
            g_cursor = LoadCursorA(nullptr, MAKEINTRESOURCEA(32512));
            g_cursorOwned = false;
            g_factor = 0;
            ApplyWin32();
            if (g_logs++ < 16) ds2::log().Detail("cursor: the game's cursor surface cannot be read -> Windows arrow");
        }
        return hr;
    }
    g_dev = dev;
    Set(dev, Factor(), s, "game set its cursor");
    return D3D_OK;
}

// What Windows shows for this thread after the game's ShowCursor (the read-back for the log): this thread's cursor, and the system's
// (GetCursorInfo: the whole desktop's; it is this process's only while the pointer is over its window). Logged for the first calls and
// whenever the factor changed since the last one.
void ProbeSystemCursor() {
    static unsigned probes = 0;
    static int lastFactor = 0;
    if (probes >= 12 || lastFactor == g_factor) return;
    lastFactor = g_factor;
    ++probes;
    int w = 0, h = 0, hx = 0, hy = 0;
    HCURSOR c = GetCursor();
    const bool ok = ReadBack(c, &w, &h, &hx, &hy);
    CURSORINFO ci{sizeof(ci)};
    const bool have = GetCursorInfo(&ci) != FALSE;
    ds2::log().Detail("cursor: after the game's ShowCursor(TRUE) (factor %d): this thread's cursor %s %dx%d, hotspot %d,%d; system cursor %s%s, %s ours",
                      g_factor, c ? (ok ? "read back" : "unreadable") : "none", w, h, hx, hy, have ? "known" : "unknown",
                      have && (ci.flags & CURSOR_SHOWING) ? " (showing)" : "", have && g_cursor && ci.hCursor == g_cursor ? "is" : "is not");
}

BOOL STDMETHODCALLTYPE HookShowCursor(IDirect3DDevice9* dev, BOOL show) {
    BOOL prev = g_showHook.Original<ShowCursor_t>(dev)(dev, show);
    g_shown = show != FALSE;
    if (g_src.valid && dev == g_dev) {
        const int k = Factor();
        if (k != g_factor) Set(dev, k, nullptr, "interface scale changed");
    }
    if (g_cursor) ApplyWin32();
    if (show) ProbeSystemCursor();
    return prev;
}

}  // namespace

namespace widescreen::cursor {

// [Display] CursorScale: auto | 1 | 2 | 3 | 4. true = the hooks are wanted.
bool Wanted(const ds2::Ini& ini, bool remix) {
    char v[16];
    ini.String("Display", "CursorScale", "auto", v, sizeof(v));
    g_setting = _stricmp(v, "auto") == 0 ? 0 : std::atoi(v);
    if (g_setting < 0) g_setting = 0;
    if (g_setting > kMaxFactor) g_setting = kMaxFactor;
    g_remix = remix;
    char env[16];
    if (GetEnvironmentVariableA("DS2_CURSOR_DEVICE", env, sizeof(env)) > 0) g_deviceMode = std::atoi(env) != 0 ? 1 : 0;   // tests
    ds2::log().Write("cursor: CursorScale=%s%s%s", g_setting ? v : "auto", remix ? " (RTX Remix profile: Windows cursor only)" : "",
                     g_deviceMode == 1 ? " (test: enlarged device cursor in every Mode)" : g_deviceMode == 0 ? " (test: no device cursor)" : "");
    return !(g_setting == 1 && !remix);   // 1 = the game's own cursor: nothing to hook
}

// [Display] CursorScale changed while the game runs (DS2ApplyLiveSetting in camera.cpp): Factor() reads g_setting at every frame and every
// ShowCursor, and the cursor is rebuilt when the factor differs. -1 when the cursor hooks were not put on a device (the setting was 1 at
// start-up: nothing was hooked).
int ApplyLive(const char* v) {
    if (!g_active) return -1;
    int s = _stricmp(v, "auto") == 0 ? 0 : std::atoi(v);
    if (s < 0) s = 0;
    if (s > kMaxFactor) s = kMaxFactor;
    g_setting = s;
    ds2::log().Write("cursor: CursorScale changed live to %s", s ? v : "auto");
    return 1;
}

// A device was created or reset: hook it; windowed = its presentation parameters say Windowed.
void DeviceCreated(IDirect3DDevice9* dev, bool windowed) {
    if (!dev) return;
    g_setHook.Install(dev);
    g_showHook.Install(dev);
    g_exclusive = !windowed;
    g_active = true;
    ds2::log().Detail("cursor: hooks on device %p (%s)", static_cast<void*>(dev), windowed ? "windowed" : "exclusive fullscreen");
}

// Once per frame (the hub's Frame stage): follow the interface scale.
void Frame(IDirect3DDevice9* dev) {
    if (!g_active) return;
    // The native Direct3D 9 driver on some cards rewrites a new device's method table for its first frames: put the hooks back
    // (a check of two slots when they are intact; the same the HUD's hooks get every frame).
    if (dev) {
        g_setHook.Install(dev);
        g_showHook.Install(dev);
    }
    if (!g_src.valid || dev != g_dev) return;
    const int k = Factor();
    if (k != g_factor) Set(dev, k, nullptr, "interface scale changed");
}

// WM_SETCURSOR over the client area: true if the Windows cursor was set here.
bool OnSetCursor() {
    if (!g_active || !g_cursor) return false;
    ApplyWin32();
    return true;
}

}  // namespace widescreen::cursor

// For the harness (ds2dev `cursor`) and other plugins: what the pointer is now. Returns 0 until the game has set a readable cursor.
struct DS2CursorInfoOut {
    int size;                    // sizeof (in)
    int factor, route;           // route: 0 = the game's own cursor shows, 1 = our Windows cursor
    int srcW, srcH, srcHotX, srcHotY;
    int outW, outH, outHotX, outHotY;   // the Windows cursor (or the game's size when route 0)
    float interfaceScale;
    int setting;                 // CursorScale: 0 = auto
    HCURSOR cursor;              // our Windows cursor, else null
    int devW, devH, devHr;       // the surface given to Direct3D (0 = the game's own) and its answer
};
#pragma comment(linker, "/EXPORT:DS2CursorInfo=_DS2CursorInfo@4")
extern "C" int __stdcall DS2CursorInfo(DS2CursorInfoOut* o) {
    if (!o || o->size < static_cast<int>(sizeof(DS2CursorInfoOut)) || !g_src.valid || !g_factor) return 0;
    o->factor = g_factor;
    o->route = g_cursor ? 1 : 0;
    o->srcW = g_src.w, o->srcH = g_src.h, o->srcHotX = g_src.hotX, o->srcHotY = g_src.hotY;
    o->outW = g_outW, o->outH = g_outH, o->outHotX = g_outHotX, o->outHotY = g_outHotY;
    o->interfaceScale = g_lastScale;
    o->setting = g_setting;
    o->cursor = g_cursor;
    o->devW = g_devW, o->devH = g_devH, o->devHr = g_devHr;
    return 1;
}

// The pixels of the Windows cursor (outW x outH, row by row, A8R8G8B8); returns the count, 0 if none or `cap` is too small.
#pragma comment(linker, "/EXPORT:DS2CursorPixels=_DS2CursorPixels@8")
extern "C" unsigned __stdcall DS2CursorPixels(DWORD* out, unsigned cap) {
    if (!g_src.valid || !g_factor || !out || cap < g_outW * g_outH) return 0;
    const int k = g_outW / g_src.w;
    for (UINT row = 0; row < g_outH; ++row)
        for (UINT col = 0; col < g_outW; ++col) out[row * g_outW + col] = Enlarged(row, col, k);
    return g_outW * g_outH;
}
