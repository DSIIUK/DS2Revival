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
// Mode=window only forces windowed rendering at the chosen resolution; Mode=off leaves video alone (except the pointer:
// [Display] ExclusiveCursor, see common/exclusive_cursor.h).
//
// Menu scaling ([Display] MenuScale): the driver's Present stretch filters linearly, which at 2.4x (800x600 on
// a 1440p monitor) blurs the menu art. With MenuScale=sharp (default) or integer, a device the game creates
// smaller than the monitor gets a monitor-sized back buffer instead; the game still draws its 800x600 in the
// top-left corner (it takes its size from the window, not the back buffer), and our Present scales that corner
// itself: sharp = nearest-neighbour up to the next whole multiple, then linear down to the fitted rectangle
// (hard pixel edges, even pixel sizes); integer = the largest whole multiple that fits, nearest-neighbour only
// (smaller, pixel-exact). MenuScale=smooth is the driver's stretch.
#include "../common/d3dhub.h"
#include "../common/exclusive_cursor.h"
#include "../common/gfxcfg.h"
#include "../common/patch.h"
#include "../common/vtable_hook.h"
#include <d3d9.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace widescreen::hud {
bool Wanted(const ds2::Ini& ini);
void SetWideMenus(bool on);
bool Install();
void BeforeCreate();
void DeviceCreated(IDirect3DDevice9* dev);
void BeforeReset();
void BeforePresent(IDirect3DDevice9* dev);
int RefreshLive();   // the interface laid out again with the setting in force (a refused live Resolution apply)
void Revalidate(IDirect3DDevice9* dev);
void AfterPresent(IDirect3DDevice9* dev);
void WorldFinished(IDirect3DDevice9* dev);
bool BindInterface(IDirect3DDevice9* dev);
bool BindRadar(IDirect3DDevice9* dev, void* radar);
void UnbindInterface();
float InterfaceScale();
}  // namespace widescreen::hud

namespace widescreen::winrobust {
void NoteDevice(IDirect3DDevice9*, const D3DPRESENT_PARAMETERS*, bool);
}  // namespace widescreen::winrobust

namespace widescreen::radarfilter {
bool Wanted(const ds2::Ini& ini);
bool Register(const ds2::d3dhub::Api* hub);
}  // namespace widescreen::radarfilter

namespace widescreen::bwbackdrop {
bool Setup(const char* value);
bool SetupSky();
void ReleaseAll();
void DeviceCreated(IDirect3DDevice9* dev);
void Frame(IDirect3DDevice9* dev);
}  // namespace widescreen::bwbackdrop

namespace widescreen::photo {
bool Wanted();   // photo.cpp: needs the hub's world-finished point (the picture point)
void WorldDone(IDirect3DDevice9* dev);
}  // namespace widescreen::photo

namespace widescreen::winrobust {
bool Install(bool wait, bool coalesce, bool deferNested);
bool InstallFitBox();
}  // namespace widescreen::winrobust

namespace widescreen::shellsync {
bool Install();
void WorldFinished(IDirect3DDevice9* dev);
}  // namespace widescreen::shellsync

namespace widescreen::dimfix {
bool Install();
}  // namespace widescreen::dimfix

namespace widescreen::remix {
bool Wanted(const ds2::Ini& ini);
bool CursorFix();
void DeviceCreated(IDirect3DDevice9* dev, UINT width, UINT height);
}  // namespace widescreen::remix

namespace widescreen::cursor {   // cursor.cpp: the pointer at the interface's size ([Display] CursorScale)
bool Wanted(const ds2::Ini& ini, bool remix);
void DeviceCreated(IDirect3DDevice9* dev, bool windowed);
void Frame(IDirect3DDevice9* dev);
bool OnSetCursor();
}  // namespace widescreen::cursor

namespace {


enum class Mode { Off, Window, Borderless, Fullscreen };
Mode g_mode = Mode::Borderless;
enum class MenuScale { Smooth, Sharp, Integer };
// [Display] MenuBars: what fills the side bars around the menus (prototype). black = nothing; blur = the menu picture covering the
// whole screen, strongly blurred and dark; blurlight = lighter blur, less dark; mirror = the picture mirrored outwards, dark.
enum class MenuBars { Black, Blur, BlurLight, Mirror };
MenuBars g_bars = MenuBars::Blur;
bool g_barsFailed = false;
bool g_remix = false;   // RTX Remix profile (RemixProfile)
bool g_flip = false;    // FlipModel is on: a game window smaller than the monitor is scaled by us (the flip swap effect has no Present rectangle)
MenuScale g_menuScale = MenuScale::Sharp;
int g_width = 0, g_height = 0;   // requested resolution (0 = desktop)
int g_stickyW = 0, g_stickyH = 0;   // a live Resolution apply is in this OK: the stock Video page asks for the old size right after (HookSetWindowSize); cleared at the next Present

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

// Mode=window: the front end (a fixed 4:3 layout, 800x600 / Broken World 1024x768) is a "virtual window" like the borderless mode's: the game sees a
// client of its layout size, the real window is whatever size the player gives it, and the front end's frame is fitted and centred into the real client
// area at Present (bars around it), with the mouse mapped back (DestRect, RealToVirtual). In the world the game sees the real window as before.
bool g_inFrontEnd = true;   // the window starts as the front end's; the game's menu enter / leave set it (InstallFrontEndHooks)
bool g_winMenus = false;    // [Display] WindowMenus=scale, Mode=window, and the front end hooks were found
bool g_swallowSize = false;   // Mode=window: inside the game's own "set the window size": the real window is not touched
bool g_leavePending = false; // Mode=window: the front end was just left; the next size request is the world's
int g_baseW = 0, g_baseH = 0; // Mode=window: the real client size when the front end was entered (is it the player's resize since?)
// Is the front end what the game is showing? The game's own world state (main menu, credits, options, single / multiplayer set-up screens,
// lobbies and staging areas; tools/ds2state.py's table): the front end's enter / leave functions are not called on every way into the world
// (Continue never calls the leave), so they only decide when the state cannot be read.
bool FrontEndNow() {
    int cur = 0, pend = 0;
    if (!ds2::d3dhub::impl::ReadWorldState(&cur, &pend)) return g_inFrontEnd;
    return cur == 5 || cur == 13 || cur == 14 || cur == 21 || (cur >= 23 && cur <= 28) || (cur >= 33 && cur <= 40);
}
bool WinVirt() { return g_winMenus && g_mode == Mode::Window && g_wnd && FrontEndNow(); }
bool Virtualized(HWND h) { return (g_mode == Mode::Borderless || WinVirt()) && h && h == g_wnd; }

}   // namespace
namespace widescreen { bool InWorldNow() {   // the game shows the world (not the front end); false when the state cannot be read
    int cur = 0, pend = 0;
    return ds2::d3dhub::impl::ReadWorldState(&cur, &pend) && (cur == 29 || cur == 42 || cur == 43);
} }
namespace {
int MonW() { return g_mon.right - g_mon.left; }
int MonH() { return g_mon.bottom - g_mon.top; }

// Where the game's virtual client area is shown inside the real client area.
RECT DestRect() {
    LONG vw = g_vw, vh = g_vh;
    int mw = MonW(), mh = MonH();
    RECT r{0, 0, mw, mh};
    if (vw <= 0 || vh <= 0 || (vw == mw && vh == mh)) return r;
    if (g_menuScale == MenuScale::Integer && vw <= mw && vh <= mh) {   // largest whole multiple, centred
        LONG k = (mw / vw < mh / vh) ? mw / vw : mh / vh;
        r.left = (mw - vw * k) / 2;
        r.top = (mh - vh * k) / 2;
        r.right = r.left + vw * k;
        r.bottom = r.top + vh * k;
        return r;
    }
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

// Mode=window: the "monitor" the front end is fitted into is the real client area of the game window (screen coordinates).
void UpdateWindowRect(HWND h) {
    if (!h || !g_GetClientRect || !g_ClientToScreen || IsIconic(h)) return;
    RECT rc{};
    POINT o{0, 0};
    if (!g_GetClientRect(h, &rc) || !g_ClientToScreen(h, &o) || rc.right < 64 || rc.bottom < 64) return;
    g_mon = {o.x, o.y, o.x + rc.right, o.y + rc.bottom};
}

void UpdateMonitor(HWND h) {
    MONITORINFO mi{sizeof(mi)};
    HMONITOR m = h ? MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (GetMonitorInfoA(m, &mi)) g_mon = mi.rcMonitor;
    // DS2_MONITOR_SIZE=2560x1440 (tests only): the game sees a monitor of that size at the real one's top-left corner.
    char sim[24];
    int sw = 0, sh = 0;
    if (GetEnvironmentVariableA("DS2_MONITOR_SIZE", sim, sizeof(sim)) > 0 && sscanf_s(sim, "%dx%d", &sw, &sh) == 2 && sw >= 640 && sh >= 480 &&
        sw <= g_mon.right - g_mon.left && sh <= g_mon.bottom - g_mon.top) {
        g_mon.right = g_mon.left + sw;
        g_mon.bottom = g_mon.top + sh;
    }
}

// ---- menu scaling: a monitor-sized back buffer for small devices, scaled by us at Present ----------------
IDirect3DDevice9* g_bigDevice = nullptr;   // the device whose back buffer we enlarged (null: none)
UINT g_gameW = 0, g_gameH = 0;              // the back-buffer size that device's game asked for
IDirect3DSurface9* g_upscaled = nullptr;    // nearest-neighbour upscale of the game's corner
IDirect3DTexture9* g_upscaledTex = nullptr; // the same surface as a texture (only with MenuBars: the mirror look samples it)
UINT g_upW = 0, g_upH = 0;
bool g_scaleFailed = false;
// The game's own picture, kept across our scaling: the scaled frame is written over the back buffer's corner, and the
// game does not redraw every frame (the intro movies draw only when Bink has a new frame; the other Presents carry no
// draw call at all and rely on the buffer still holding the last picture). RestoreCorner puts it back after Present.
IDirect3DSurface9* g_corner = nullptr;
bool g_cornerValid = false;

// MenuBars resources (default pool: released before every Reset and new device with the rest).
constexpr int kMaxBlurLevels = 4;
struct BlurLevel {
    IDirect3DTexture9* tex = nullptr;
    IDirect3DSurface9* surf = nullptr;
    UINT w = 0, h = 0;
};
BlurLevel g_level[kMaxBlurLevels];   // the picture halved again and again (linear StretchRect = a 2x2 box each step)
int g_levelCount = 0;
UINT g_levelCropW = 0, g_levelCropH = 0;
IDirect3DStateBlock9* g_barState = nullptr;
IDirect3DQuery9 *g_qDisjoint = nullptr, *g_qStart = nullptr, *g_qEnd = nullptr, *g_qFreq = nullptr;   // DS2_MENUBARS_STATS only

void ReleaseBars() {
    for (BlurLevel& l : g_level) {
        if (l.surf) l.surf->Release();
        if (l.tex) l.tex->Release();
        l = BlurLevel();
    }
    g_levelCount = 0;
    g_levelCropW = g_levelCropH = 0;
    if (g_barState) g_barState->Release();
    g_barState = nullptr;
}

void ReleaseUpscaled() {
    ReleaseBars();
    for (IDirect3DQuery9** q : {&g_qDisjoint, &g_qStart, &g_qEnd, &g_qFreq}) {   // (not in ReleaseBars: DrawBars calls that mid-measurement)
        if (*q) (*q)->Release();
        *q = nullptr;
    }
    if (g_upscaled) g_upscaled->Release();
    g_upscaled = nullptr;
    if (g_upscaledTex) g_upscaledTex->Release();
    g_upscaledTex = nullptr;
    if (g_corner) g_corner->Release();
    g_corner = nullptr;
    g_cornerValid = false;
    g_upW = g_upH = 0;
}

// Enlarge this back buffer? Only for the windowed, single-sampled devices the game makes smaller than the monitor
// (the 800x600 front end) and that fit inside it; the world's device already has the monitor's size.
bool WantBigBackBuffer(const D3DPRESENT_PARAMETERS* pp) {
    return g_mode == Mode::Borderless && (g_menuScale != MenuScale::Smooth || g_bars != MenuBars::Black || g_flip) && !g_scaleFailed && pp &&
           pp->Windowed && pp->MultiSampleType == D3DMULTISAMPLE_NONE && pp->BackBufferWidth > 0 && pp->BackBufferHeight > 0 &&
           MonW() > 0 && pp->BackBufferWidth <= static_cast<UINT>(MonW()) && pp->BackBufferHeight <= static_cast<UINT>(MonH()) &&
           (pp->BackBufferWidth < static_cast<UINT>(MonW()) || pp->BackBufferHeight < static_cast<UINT>(MonH()));
}

const char* MenuScaleName() {
    return g_menuScale == MenuScale::Integer ? "integer" : g_menuScale == MenuScale::Smooth ? "smooth" : "sharp";
}

// A render target that is also a texture (default pool): the texture keeps one reference, the level-0 surface another.
bool CreateRenderTexture(IDirect3DDevice9* dev, UINT w, UINT h, D3DFORMAT fmt, IDirect3DTexture9** tex, IDirect3DSurface9** surf) {
    if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, fmt, D3DPOOL_DEFAULT, tex, nullptr))) return false;
    if (FAILED((*tex)->GetSurfaceLevel(0, surf))) {
        (*tex)->Release();
        *tex = nullptr;
        return false;
    }
    return true;
}

// ---- MenuBars: the side bars filled with the menu picture ---------------------------------------------------------------
struct BarVertex {
    float x, y, z, rhw;
    DWORD color;
    float u, v;
};

struct BarLook {
    float brightness;   // modulates the picture
    int levels;         // 0 = no blur (mirror); else the number of halvings (blur radius ~ 2^levels source pixels)
};
BarLook LookOf(MenuBars b) {
    switch (b) {
        case MenuBars::Blur: return {0.40f, 4};
        case MenuBars::BlurLight: return {0.62f, 2};
        default: return {0.45f, 0};
    }
}

// The four rectangles around the fitted menu rectangle, covered by one textured draw. Blur: the cropped picture (aspect-fill:
// the monitor's aspect, centred, top/bottom cropped on a wide screen) in its smallest level over the whole back buffer.
// Mirror: the upscaled menu picture, mirrored (address mode) beyond its own edges.
bool DrawBars(IDirect3DDevice9* dev, IDirect3DSurface9* bb, const D3DSURFACE_DESC& desc, const RECT& d) {
    const BarLook look = LookOf(g_bars);
    const float mw = static_cast<float>(desc.Width), mh = static_cast<float>(desc.Height);
    const float dw = static_cast<float>(d.right - d.left), dh = static_cast<float>(d.bottom - d.top);
    IDirect3DTexture9* tex = nullptr;
    if (look.levels > 0) {
        if (!g_cornerValid || !g_corner) return false;
        // aspect-fill crop in the game's picture
        LONG cw = static_cast<LONG>(g_gameW), ch = static_cast<LONG>(g_gameH);
        if (static_cast<LONGLONG>(desc.Width) * g_gameH > static_cast<LONGLONG>(desc.Height) * g_gameW) {
            ch = static_cast<LONG>(static_cast<LONGLONG>(g_gameW) * desc.Height / desc.Width);
        } else {
            cw = static_cast<LONG>(static_cast<LONGLONG>(g_gameH) * desc.Width / desc.Height);
        }
        if (ch < 2) ch = 2;
        if (cw < 2) cw = 2;
        RECT crop{(static_cast<LONG>(g_gameW) - cw) / 2, (static_cast<LONG>(g_gameH) - ch) / 2, 0, 0};
        crop.right = crop.left + cw;
        crop.bottom = crop.top + ch;
        if (g_levelCount != look.levels || g_levelCropW != static_cast<UINT>(cw) || g_levelCropH != static_cast<UINT>(ch)) {
            ReleaseBars();
            for (int i = 0; i < look.levels; ++i) {
                BlurLevel& l = g_level[i];
                l.w = static_cast<UINT>(cw) >> (i + 1);
                l.h = static_cast<UINT>(ch) >> (i + 1);
                if (l.w < 2) l.w = 2;
                if (l.h < 2) l.h = 2;
                if (!CreateRenderTexture(dev, l.w, l.h, desc.Format, &l.tex, &l.surf)) return false;
                g_levelCount = i + 1;
            }
            g_levelCropW = cw;
            g_levelCropH = ch;
        }
        if (FAILED(dev->StretchRect(g_corner, &crop, g_level[0].surf, nullptr, D3DTEXF_LINEAR))) return false;
        for (int i = 1; i < look.levels; ++i)
            if (FAILED(dev->StretchRect(g_level[i - 1].surf, nullptr, g_level[i].surf, nullptr, D3DTEXF_LINEAR))) return false;
        tex = g_level[look.levels - 1].tex;
    } else {
        tex = g_upscaledTex;
        if (!tex) return false;
    }
    if (!g_barState && FAILED(dev->CreateStateBlock(D3DSBT_ALL, &g_barState))) return false;

    // (x, y) in back-buffer pixels -> texture coordinates
    auto vertex = [&](float x, float y) {
        BarVertex v{x - 0.5f, y - 0.5f, 0.0f, 1.0f, 0, 0, 0};
        const DWORD g = static_cast<DWORD>(look.brightness * 255.0f + 0.5f);
        v.color = D3DCOLOR_XRGB(g, g, g);
        if (look.levels > 0) {
            v.u = x / mw;
            v.v = y / mh;
        } else {
            v.u = (x - d.left) / dw;
            v.v = (y - d.top) / dh;
        }
        return v;
    };
    const RECT parts[4] = {{0, 0, static_cast<LONG>(desc.Width), d.top},
                           {0, d.bottom, static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height)},
                           {0, d.top, d.left, d.bottom},
                           {d.right, d.top, static_cast<LONG>(desc.Width), d.bottom}};
    BarVertex verts[24];
    int n = 0;
    for (const RECT& r : parts) {
        if (r.right <= r.left || r.bottom <= r.top) continue;
        const float x0 = static_cast<float>(r.left), y0 = static_cast<float>(r.top), x1 = static_cast<float>(r.right),
                    y1 = static_cast<float>(r.bottom);
        verts[n++] = vertex(x0, y0);
        verts[n++] = vertex(x1, y0);
        verts[n++] = vertex(x0, y1);
        verts[n++] = vertex(x1, y0);
        verts[n++] = vertex(x1, y1);
        verts[n++] = vertex(x0, y1);
    }
    if (n == 0) return true;

    IDirect3DSurface9* target = nullptr;
    dev->GetRenderTarget(0, &target);
    D3DVIEWPORT9 oldVp{};
    dev->GetViewport(&oldVp);
    g_barState->Capture();
    if (target != bb) dev->SetRenderTarget(0, bb);
    const D3DTEXTUREADDRESS address = look.levels > 0 ? D3DTADDRESS_CLAMP : D3DTADDRESS_MIRROR;
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(nullptr);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    dev->SetTexture(0, tex);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, address);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, address);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    D3DVIEWPORT9 vp{0, 0, desc.Width, desc.Height, 0.0f, 1.0f};
    dev->SetViewport(&vp);
    bool ok = false;
    if (SUCCEEDED(dev->BeginScene())) {
        ok = SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, n / 3, verts, sizeof(BarVertex)));
        dev->EndScene();
    }
    g_barState->Apply();
    dev->SetViewport(&oldVp);
    if (target) {
        if (target != bb) dev->SetRenderTarget(0, target);
        target->Release();
    }
    return ok;
}

// Cost of the bars, logged once after 300 frames when the environment variable DS2_MENUBARS_STATS is set: CPU time of the calls and
// GPU time between two timestamp queries around them (the queries are polled right away, which stalls the CPU - measurement only).
struct BarStats {
    int frames = 0;
    double cpuMs = 0, gpuMs = 0;
    int gpuSamples = 0;
    bool done = false;
    int enabled = -1;
};
BarStats g_stats;

bool MakeQuery(IDirect3DDevice9* dev, D3DQUERYTYPE type, IDirect3DQuery9** q) { return *q || SUCCEEDED(dev->CreateQuery(type, q)); }

template <typename T>
bool PollQuery(IDirect3DQuery9* q, T* out) {
    for (int i = 0; i < 2000000; ++i) {
        HRESULT hr = q->GetData(out, sizeof(T), D3DGETDATA_FLUSH);
        if (hr == S_OK) return true;
        if (FAILED(hr)) return false;
    }
    return false;
}

bool DrawBarsMeasured(IDirect3DDevice9* dev, IDirect3DSurface9* bb, const D3DSURFACE_DESC& desc, const RECT& d) {
    if (g_stats.enabled < 0) {
        char v[8] = "";
        g_stats.enabled = GetEnvironmentVariableA("DS2_MENUBARS_STATS", v, sizeof(v)) > 0 ? (v[0] == 'c' ? 2 : 1) : 0;   // "cpu": no GPU queries
    }
    if (!g_stats.enabled || g_stats.done) return DrawBars(dev, bb, desc, d);
    bool gpu = g_stats.enabled == 1 && MakeQuery(dev, D3DQUERYTYPE_TIMESTAMPDISJOINT, &g_qDisjoint) && MakeQuery(dev, D3DQUERYTYPE_TIMESTAMP, &g_qStart) &&
               MakeQuery(dev, D3DQUERYTYPE_TIMESTAMP, &g_qEnd) && MakeQuery(dev, D3DQUERYTYPE_TIMESTAMPFREQ, &g_qFreq);
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    if (gpu) {
        g_qDisjoint->Issue(D3DISSUE_BEGIN);
        g_qFreq->Issue(D3DISSUE_END);
        g_qStart->Issue(D3DISSUE_END);
    }
    QueryPerformanceCounter(&t0);
    bool ok = DrawBars(dev, bb, desc, d);
    QueryPerformanceCounter(&t1);
    g_stats.cpuMs += (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart;
    if (gpu) {
        g_qEnd->Issue(D3DISSUE_END);
        g_qDisjoint->Issue(D3DISSUE_END);
        BOOL disjoint = TRUE;
        UINT64 a = 0, b = 0, freq = 0;
        if (PollQuery(g_qDisjoint, &disjoint) && !disjoint && PollQuery(g_qStart, &a) && PollQuery(g_qEnd, &b) && PollQuery(g_qFreq, &freq) &&
            freq) {
            g_stats.gpuMs += static_cast<double>(b - a) * 1000.0 / static_cast<double>(freq);
            ++g_stats.gpuSamples;
        }
    }
    if (++g_stats.frames >= 300) {
        g_stats.done = true;
        ds2::log().Detail("display: MenuBars stats over %d frames: CPU %.3f ms/frame, GPU %.3f ms/frame (%d timestamp samples)", g_stats.frames,
                         g_stats.cpuMs / g_stats.frames, g_stats.gpuSamples ? g_stats.gpuMs / g_stats.gpuSamples : -1.0, g_stats.gpuSamples);
    }
    return ok;
}

// The game's corner -> (nearest-neighbour, whole multiple) g_upscaled -> the fitted rectangle of the back buffer
// (linear for sharp: a downscale by less than one step; a 1:1 copy for integer), the bars around it.
// smooth (with MenuBars only): one step, a plain linear enlargement like the driver's stretch.
bool ScaleMenuFrame(IDirect3DDevice9* dev) {
    RECT d = DestRect();
    UINT dw = d.right - d.left, dh = d.bottom - d.top;
    if (!g_gameW || !g_gameH || !dw || !dh) return false;
    IDirect3DSurface9* bb = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return false;
    D3DSURFACE_DESC desc{};
    bb->GetDesc(&desc);
    UINT k = (dw + g_gameW - 1) / g_gameW, kh = (dh + g_gameH - 1) / g_gameH;
    if (kh > k) k = kh;
    if (k < 1 || g_menuScale == MenuScale::Smooth) k = 1;
    UINT uw = g_gameW * k, uh = g_gameH * k;
    HRESULT hr = S_OK;
    const bool barsWanted = g_bars != MenuBars::Black && !g_barsFailed;
    if (!g_upscaled || g_upW != uw || g_upH != uh || (barsWanted && !g_upscaledTex)) {
        ReleaseUpscaled();
        if (barsWanted) {
            hr = CreateRenderTexture(dev, uw, uh, desc.Format, &g_upscaledTex, &g_upscaled) ? S_OK : E_FAIL;
        } else {
            hr = dev->CreateRenderTarget(uw, uh, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &g_upscaled, nullptr);
        }
        if (SUCCEEDED(hr)) {
            g_upW = uw, g_upH = uh;
            ds2::log().Detail("display: menus %ux%u -> %ux%u (nearest) -> %ux%u (%s%s)", g_gameW, g_gameH, uw, uh, dw, dh, MenuScaleName(),
                             barsWanted ? ", MenuBars" : "");
        }
    }
    RECT src{0, 0, static_cast<LONG>(g_gameW), static_cast<LONG>(g_gameH)};
    g_cornerValid = false;
    if (SUCCEEDED(hr) && !g_corner) hr = dev->CreateRenderTarget(g_gameW, g_gameH, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &g_corner, nullptr);
    if (SUCCEEDED(hr)) hr = dev->StretchRect(bb, &src, g_corner, nullptr, D3DTEXF_POINT);
    if (SUCCEEDED(hr)) g_cornerValid = true;
    if (SUCCEEDED(hr)) hr = dev->StretchRect(bb, &src, g_upscaled, nullptr, D3DTEXF_POINT);
    if (SUCCEEDED(hr)) hr = dev->StretchRect(g_upscaled, nullptr, bb, &d, (uw == dw && uh == dh) ? D3DTEXF_POINT : D3DTEXF_LINEAR);
    // Around the fitted rectangle (the game's corner may reach outside it): the picture-filled bars, else black. After the copy: if
    // that fails, the corner is still intact for the fallback.
    LONG bw = static_cast<LONG>(desc.Width), bh = static_cast<LONG>(desc.Height);
    bool filled = false;
    if (SUCCEEDED(hr) && barsWanted && (d.left > 0 || d.top > 0 || d.right < bw || d.bottom < bh)) {
        filled = DrawBarsMeasured(dev, bb, desc, d);
        if (!filled) {
            ds2::log().Write("display: MenuBars failed, bars stay black");
            g_barsFailed = true;
            ReleaseBars();
        }
    }
    const RECT around[4] = {{0, 0, bw, d.top}, {0, d.bottom, bw, bh}, {0, d.top, d.left, d.bottom}, {d.right, d.top, bw, d.bottom}};
    for (const RECT& r : around)
        if (SUCCEEDED(hr) && !filled && r.right > r.left && r.bottom > r.top) hr = dev->ColorFill(bb, &r, D3DCOLOR_XRGB(0, 0, 0));
    bb->Release();
    if (FAILED(hr)) {
        ds2::log().Write("display: menu scaling failed (0x%08lX), using the driver's stretch", static_cast<unsigned long>(hr));
        g_scaleFailed = true;
        ReleaseUpscaled();
        return false;
    }
    return true;
}

// After Present: the game's picture goes back into the corner of the back buffer (see g_corner).
void RestoreCorner(IDirect3DDevice9* dev) {
    if (!g_cornerValid || !g_corner) return;
    IDirect3DSurface9* bb = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return;
    RECT dst{0, 0, static_cast<LONG>(g_gameW), static_cast<LONG>(g_gameH)};
    dev->StretchRect(g_corner, nullptr, bb, &dst, D3DTEXF_POINT);
    bb->Release();
}

// DS2_WS_PERF=1: CPU time of our per-frame work, logged every 1000 frames (microseconds per frame): the HUD layer composite before Present,
// the device's Present itself (the driver's / DWM's share, not ours), our per-frame callback (OnFrame). Measurement aid (docs/architecture/display.md
// "Performance"); costs two QueryPerformanceCounter reads per stage.
struct PerfStats {
    int enabled = -1;
    LONGLONG freq = 0;
    double hudUs = 0, presentUs = 0, frameUs = 0;
    int frames = 0;
} g_perf;
LONGLONG PerfNow() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
bool PerfOn() {
    if (g_perf.enabled < 0) {
        char v[8];
        g_perf.enabled = GetEnvironmentVariableA("DS2_WS_PERF", v, sizeof(v)) > 0 ? 1 : 0;
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        g_perf.freq = f.QuadPart;
    }
    return g_perf.enabled == 1;
}
void PerfFrame() {
    if (++g_perf.frames < 1000) return;
    ds2::log().Write("perf: per frame over %d frames: HUD composite before Present %.1f us, device Present %.1f us, per-frame callback %.1f us", g_perf.frames,
                     g_perf.hudUs / g_perf.frames, g_perf.presentUs / g_perf.frames, g_perf.frameUs / g_perf.frames);
    g_perf.hudUs = g_perf.presentUs = g_perf.frameUs = 0;
    g_perf.frames = 0;
}

// Present into the destination rectangle (the hub's Present stage: it has patched the renderer's three Present calls).
HRESULT DisplayPresent(IDirect3DDevice9* dev, ds2::d3dhub::PresentFn present) {
    g_stickyW = g_stickyH = 0;
    void* device = dev;
    if (g_mode == Mode::Fullscreen) {   // the game's own exclusive fullscreen: only the HUD layer's composite (hud.cpp), no fitted rectangle
        widescreen::hud::BeforePresent(dev);
        HRESULT hr = present(device, nullptr, nullptr, nullptr, nullptr);
        widescreen::hud::AfterPresent(dev);
        return hr;
    }
    if (g_mode == Mode::Window) {   // the front end of a resizable window: fitted into the real client area, bars around it (WinVirt)
        if (!WinVirt()) return present(device, nullptr, nullptr, nullptr, nullptr);
        UpdateWindowRect(g_wnd);
        RECT d = DestRect();
        const bool full = d.left == 0 && d.top == 0 && d.right == MonW() && d.bottom == MonH();
        HRESULT hr = present(device, nullptr, full ? nullptr : &d, nullptr, nullptr);
        static RECT last{};
        static int n = 0;
        if ((std::memcmp(&last, &d, sizeof(RECT)) != 0 || FAILED(hr)) && n++ < 40) {
            last = d;
            ds2::log().Detail("display: window mode front end: virtual %ldx%ld in client %dx%d -> %ld,%ld..%ld,%ld (Present 0x%08lX)", static_cast<long>(g_vw.load()),
                              static_cast<long>(g_vh.load()), MonW(), MonH(), d.left, d.top, d.right, d.bottom, static_cast<unsigned long>(hr));
        }
        return hr;
    }
    if (g_mode != Mode::Borderless || !g_wnd) return present(device, nullptr, nullptr, nullptr, nullptr);
    const bool perf = PerfOn();
    const LONGLONG t0 = perf ? PerfNow() : 0;
    widescreen::hud::BeforePresent(static_cast<IDirect3DDevice9*>(device));
    const LONGLONG t1 = perf ? PerfNow() : 0;
    RECT d = DestRect();
    if (device == g_bigDevice) {   // the game drew g_gameW x g_gameH in the corner of a monitor-sized back buffer
        if (!g_scaleFailed && ScaleMenuFrame(static_cast<IDirect3DDevice9*>(device))) {
            HRESULT hr = present(device, nullptr, nullptr, nullptr, nullptr);
            RestoreCorner(static_cast<IDirect3DDevice9*>(device));
            return hr;
        }
        RECT src{0, 0, static_cast<LONG>(g_gameW), static_cast<LONG>(g_gameH)};
        return present(device, &src, &d, nullptr, nullptr);
    }
    bool full = d.left == 0 && d.top == 0 && d.right == MonW() && d.bottom == MonH();
    HRESULT hr = present(device, nullptr, full ? nullptr : &d, nullptr, nullptr);
    if (hr != D3D_OK) {   // (D3DERR_DEVICELOST while the device is lost; with FlipModel a rectangle is refused, an occluded window answers S_PRESENT_OCCLUDED)
        static int shown = 0;
        if (++shown <= 5) ds2::log().Write("display: Present answered 0x%08lX (%s)", static_cast<unsigned long>(hr), full ? "whole window" : "fitted rectangle");
    }
    if (perf) {
        const LONGLONG t2 = PerfNow();
        g_perf.hudUs += (t1 - t0) * 1e6 / g_perf.freq;
        g_perf.presentUs += (t2 - t1) * 1e6 / g_perf.freq;
        PerfFrame();
    }
    widescreen::hud::AfterPresent(static_cast<IDirect3DDevice9*>(device));
    return hr;
}

// ---- the hub's device events (mods/common/d3dhub.h installs the Direct3D hooks once for all plugins) ------------------
bool g_hudOn = false;   // the HUD scale hooks are installed (hud::DeviceCreated etc. only then)

// A monitor-sized back buffer when wanted; the game's own parameter block keeps the size it asked for (it reads it back).
// The hub falls back to the game's parameters if the bigger buffer is refused.
bool OnAdjustParams(D3DPRESENT_PARAMETERS* mine, const D3DPRESENT_PARAMETERS* game) {
    if (g_winMenus && g_mode == Mode::Window && game) {
        static int seen = 0;
        if (seen++ < 6) ds2::log().Detail("display: window mode: device parameters %ux%u %s swap effect %d, buffers %u, msaa %d, interval 0x%lX, front end %d", game->BackBufferWidth, game->BackBufferHeight,
                                         game->Windowed ? "windowed" : "fullscreen", static_cast<int>(game->SwapEffect), game->BackBufferCount, static_cast<int>(game->MultiSampleType),
                                         static_cast<unsigned long>(game->PresentationInterval), FrontEndNow() ? 1 : 0);
    }
    if (g_winMenus && g_mode == Mode::Window && FrontEndNow() && game && game->Windowed && game->MultiSampleType == D3DMULTISAMPLE_NONE) {
        // the front end is presented into a fitted rectangle (DestRect): Direct3D 9 honours the destination rectangle only with the COPY swap effect
        if (game->SwapEffect == D3DSWAPEFFECT_COPY) return false;
        mine->SwapEffect = D3DSWAPEFFECT_COPY;
        mine->BackBufferCount = 1;
        static int n = 0;
        if (n++ < 4) ds2::log().Detail("display: window mode front end: swap effect %d -> COPY (Present into the fitted rectangle)", static_cast<int>(game->SwapEffect));
        return true;
    }
    if (!WantBigBackBuffer(game)) return false;
    mine->BackBufferWidth = MonW();
    mine->BackBufferHeight = MonH();
    return true;
}

// WideMenus: the front end window is wider than its 4:3 layout (800x600 / 1024x768): the layout size and the window's size.
// False in the world and when the option is off or the game is not in the front end.
bool g_wideMenus = false;   // [Display] WideMenus (on after the checks in InstallDisplay)
// Keep the authored shell grid separate from the physical D3D viewport.
bool g_nativeMenus = false;
int g_menuLayoutH = 0;

// Continue bypasses 0x49a176. At matching monitor and world dimensions there
// is no WM_SIZE either. Stop treating the HUD as a menu on the first world pass.
bool g_nativeWorld = false;
bool NativeMenuActive() {
    return g_nativeMenus && g_inFrontEnd && g_menuLayoutH && !g_nativeWorld;
}
bool FrontEndWideSizes(int* uiW, int* uiH, int* winW, int* winH) {
    if (!g_wideMenus || !g_inFrontEnd) return false;
    int w = g_vw, h = g_vh;
    if (g_nativeMenus && g_menuLayoutH && w == MonW() && h == MonH()) {
        if (!NativeMenuActive()) return false;
        *uiW = g_menuLayoutH * 4 / 3;
        *uiH = g_menuLayoutH;
        *winW = w;
        *winH = h;
        return true;
    }
    if (h != 600 && h != 768) return false;
    int ui = h * 4 / 3;
    if (w <= ui) return false;
    *uiW = ui, *uiH = h, *winW = w, *winH = h;
    return true;
}

void NoteBackBuffer(IDirect3DDevice9* dev, const D3DPRESENT_PARAMETERS* pp, bool big) {
    if (g_mode == Mode::Window) return;   // (Mode=window only changes the swap effect: no enlarged back buffer)
    g_bigDevice = big ? dev : (dev == g_bigDevice ? nullptr : g_bigDevice);
    if (big) {
        g_gameW = pp->BackBufferWidth;
        g_gameH = pp->BackBufferHeight;
        ds2::log().Write("display: %ux%u device gets a %dx%d back buffer (MenuScale=%s)", g_gameW, g_gameH, MonW(), MonH(),
                         MenuScaleName());
    }
}

void OnBeforeCreate() {
    ReleaseUpscaled();   // the game replaces its device (front end <-> world)
    if (g_hudOn) widescreen::hud::BeforeCreate();
    widescreen::bwbackdrop::ReleaseAll();
    g_bigDevice = nullptr;
}

void OnBeforeReset(IDirect3DDevice9* dev) {
    if (dev == g_bigDevice) ReleaseUpscaled();   // default-pool resources must go before a reset
    if (g_hudOn) widescreen::hud::BeforeReset();
    widescreen::bwbackdrop::ReleaseAll();
}

bool g_cursorOn = false;   // cursor.cpp has its hooks ([Display] CursorScale is not 1)

volatile LONG g_deviceEvents = 0, g_resetFailures = 0;   // successful Reset / device creations, refused Resets (the live apply watches them)
void OnResetFailed(IDirect3DDevice9*, HRESULT) { InterlockedIncrement(&g_resetFailures); }

void OnCreated(IDirect3DDevice9* dev, const D3DPRESENT_PARAMETERS* pp, bool big) {
    InterlockedIncrement(&g_deviceEvents);
    NoteBackBuffer(dev, pp, big);
    if (g_cursorOn) widescreen::cursor::DeviceCreated(dev, pp->Windowed != FALSE);
    if (g_remix) {   // Remix profile: only the remix.cpp hooks (sky, off-screen passes)
        widescreen::remix::DeviceCreated(dev, pp->BackBufferWidth, pp->BackBufferHeight);
    } else if (g_hudOn) {
        widescreen::hud::DeviceCreated(dev);
        widescreen::bwbackdrop::DeviceCreated(dev);
    }
}

void OnAfterReset(IDirect3DDevice9* dev, const D3DPRESENT_PARAMETERS* pp, bool big) {
    InterlockedIncrement(&g_deviceEvents);
    NoteBackBuffer(dev, pp, big);
    if (g_cursorOn) widescreen::cursor::DeviceCreated(dev, pp->Windowed != FALSE);
}

bool g_frameHud = false;   // the Frame stage also serves the HUD layer (the cursor follows the interface scale in any case)

void OnFrame(IDirect3DDevice9* dev) {
    const LONGLONG t0 = PerfOn() ? PerfNow() : 0;
    if (g_frameHud) {
        widescreen::hud::Revalidate(dev);
        widescreen::bwbackdrop::Frame(dev);
    }
    if (g_cursorOn) widescreen::cursor::Frame(dev);
    if (t0) g_perf.frameUs += (PerfNow() - t0) * 1e6 / g_perf.freq;
}

bool g_revalidate = true;   // [Display] RevalidateHooks=0 turns the per-frame check off (diagnostics; all plugins)

// The d3d9.dll in the process is DXVK's: its data names its "dxvk.conf" (Microsoft's has no such string; DXVK's exports are the same
// names as Microsoft's).
bool DxvkD3d9() {
    auto* base = reinterpret_cast<const BYTE*>(GetModuleHandleA("d3d9.dll"));
    if (!base) return false;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    static const char kMark[] = "dxvk.conf";
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        if (!(s->Characteristics & IMAGE_SCN_MEM_READ) || (s->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        const BYTE* p = base + s->VirtualAddress;
        for (DWORD k = 0; k + sizeof(kMark) - 1 <= s->Misc.VirtualSize; ++k)
            if (p[k] == 'd' && std::memcmp(p + k, kMark, sizeof(kMark) - 1) == 0) return true;
    }
    return false;
}

// The d3d9.dll in the process is not the one in System32 / SysWOW64 (a wrapper such as dgVoodoo or ReShade, or DXVK, copied into the game
// folder): its path is returned in `path`. Such a wrapper may not support a Direct3D 9Ex flip device, so FlipModel stands down.
bool ThirdPartyD3d9(char* path, DWORD size) {
    HMODULE m = GetModuleHandleA("d3d9.dll");
    if (!m || !GetModuleFileNameA(m, path, size)) return false;
    char sys[MAX_PATH], wow[MAX_PATH];
    const UINT a = GetSystemDirectoryA(sys, sizeof(sys));
    const UINT b = GetSystemWow64DirectoryA(wow, sizeof(wow));
    auto under = [&](const char* dir, UINT n) { return n && n < MAX_PATH && _strnicmp(path, dir, n) == 0 && (path[n] == '\\' || path[n] == '/'); };
    return !(under(sys, a) || under(wow, b));
}

void LogWheel(UINT msg, WPARAM wp);

// Stuck modifiers. The game keeps Shift / Ctrl / Alt as flag bits of its own (Steam: the application object's word at +0xfc, bits 1 / 2 / 4;
// window procedure sub_5edfd3), set by WM_KEYDOWN / WM_SYSKEYDOWN and cleared by the matching key-up message. The mouse wheel is looked up as
// a key binding "wheel_up" / "wheel_down" together with that word and the lookup (sub_672255) needs the modifier bits to equal the
// binding's, so with one bit left set the camera ignores the wheel (measured: a poked 1, 2, 4 or 8 stops the zoom). Nothing clears the word
// on deactivation (WM_ACTIVATEAPP / WM_KILLFOCUS only touch the cursor and the renderer), and a key-up that goes to another window (Alt+Tab,
// a Win-key shortcut) is never seen. Fix: when the application is activated or deactivated, give the game the key-up for every modifier the
// system says is not held, through its own window procedure (no addresses, so the same for the Steam and the Broken World exe).
void ReleaseStaleModifiers(HWND h) {
    static const struct { int vk; UINT up; DWORD lp; } kMods[] = {
        {VK_SHIFT, WM_KEYUP, 0xC0000001 | (0x2A << 16)},
        {VK_CONTROL, WM_KEYUP, 0xC0000001 | (0x1D << 16)},
        {VK_MENU, WM_SYSKEYUP, 0xC0000001 | (0x38 << 16)},
    };
    for (const auto& m : kMods)
        if (!(GetAsyncKeyState(m.vk) & 0x8000)) CallWindowProcA(g_origProc, h, m.up, m.vk, static_cast<LPARAM>(m.lp));
}

LRESULT CALLBACK DisplayWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MOUSEWHEEL) LogWheel(msg, wp);
    if (msg == WM_ACTIVATEAPP && (g_mode == Mode::Window || g_mode == Mode::Borderless)) {   // lost or regained: no modifier stays held in the game
        LRESULT r = CallWindowProcA(g_origProc, h, msg, wp, lp);
        ReleaseStaleModifiers(h);
        return r;
    }
    // The Windows cursor of cursor.cpp (the Remix profile, or Direct3D refused the enlarged device cursor)
    if (msg == WM_SETCURSOR && LOWORD(lp) == HTCLIENT && widescreen::cursor::OnSetCursor()) return TRUE;
    if (g_mode == Mode::Window) {
        if (!WinVirt()) return CallWindowProcA(g_origProc, h, msg, wp, lp);
        if (msg == WM_SIZE || msg == WM_MOVE || msg == WM_WINDOWPOSCHANGED || msg == WM_EXITSIZEMOVE) {
            UpdateWindowRect(h);   // the real client area changed: the fitted rectangle follows
            if (msg == WM_SIZE) PaintBars();
        }
        if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST && msg != WM_MOUSEWHEEL && msg != WM_MOUSEHWHEEL) {
            POINT v = RealToVirtual(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)));
            lp = MAKELPARAM(static_cast<WORD>(v.x), static_cast<WORD>(v.y));
        } else if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) {
            POINT v = RealScreenToVirtual({static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))});
            lp = MAKELPARAM(static_cast<WORD>(v.x), static_cast<WORD>(v.y));
        } else if (msg == WM_SIZE && wp != SIZE_MINIMIZED) {
            lp = MAKELPARAM(static_cast<WORD>(g_vw.load()), static_cast<WORD>(g_vh.load()));   // the game's client is its layout size
        } else if (msg == WM_ERASEBKGND) {
            PaintBars();
            return 1;
        }
        return CallWindowProcA(g_origProc, h, msg, wp, lp);
    }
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

// [Display] WideMenus=1: the front end is laid out for 800x600 (Broken World 1024x768 art): the game creates its window at that size
// and asks for it again whenever it enters the menus (Steam sub_49a129: 0x320 x 0x258; sub_49a176 gives the world's size back: the
// two are found by signature in both exes). While the game is in the front end the window it is told about is as wide as the monitor's
// aspect needs at the same height (1433x600 on 3440x1440): its own 3D camera widens Hor+ (camera.cpp) and the interface is drawn into
// the middle (hud.cpp). Capped by WideMenusMaxAspect: the rest is bars (MenuBars).
double g_wideMaxAspect = 0;   // [Display] WideMenusMaxAspect (default 1.78): the front end never gets wider than this, the rest is bars
// (g_wideMenus and g_inFrontEnd, the latter set by the game's menu enter / leave: above)

using FrontEnd_t = DWORD(__fastcall*)(void*);
FrontEnd_t g_enterFrontEnd, g_leaveFrontEnd;

DWORD __fastcall HookEnterFrontEnd(void* self) {
    g_nativeWorld = false;
    g_inFrontEnd = true;   // (before: the resize it asks for is widened)
    if (g_winMenus && g_mode == Mode::Window && g_wnd && g_GetClientRect) {   // the real window keeps its size: remember it
        RECT rc{};
        if (g_GetClientRect(g_wnd, &rc)) g_baseW = rc.right, g_baseH = rc.bottom;
        UpdateWindowRect(g_wnd);
    }
    return g_enterFrontEnd(self);
}

DWORD __fastcall HookLeaveFrontEnd(void* self) {
    g_inFrontEnd = false;
    g_leavePending = g_winMenus && g_mode == Mode::Window;
    return g_leaveFrontEnd(self);
}

// Steam 0x49a129: "push ebp; mov ebp,esp; push ecx; push ecx; mov eax,[app]; mov edx,[eax+0xb4]; add eax,0xac; sub edx,[eax];
// mov [ebp-8],<w>; mov [ecx+0x48],edx" (remember the window size, ask for the menu layout size). Steam 0x49a176: "...; mov
// eax,[ecx+0x48]; mov [ebp-8],eax; mov eax,[ecx+0x4c]; mov ecx,[app]; ...; call <resize>" (ask for the remembered size back).
void WidenFrontEnd(int& w, int& h);

// AppModule's "set the window size" (Steam 0x5ebeba, thiscall(this, int* {w, h})): MoveWindow / SetWindowPos with the size (our hooks
// widen that and tell the game its window size), but then it stores the REQUESTED size as the app's window rectangle and resets the
// renderer from that: asked for 800x600 the renderer would be 800x600 although the window is 1068x600 (coming back from the world the
// 3D scene was cut off at 800 pixels). So the request itself is widened.
using SetWindowSize_t = DWORD(__fastcall*)(void* self, void* edx, int* wh);
SetWindowSize_t g_setWindowSize;
// A [Display] Resolution applied from the settings page while the front end was showing (ApplyLiveResolution): the world's size the
// game asks for when it leaves the menus is replaced by it (0 = none waiting).
int g_liveWorldW = 0, g_liveWorldH = 0;
// The size a live apply has just put in place: the stock Video page, handled right after in the same OK, asks for the size its own list shows
// (the old one). Kept until the next frame is presented.

void SetVirtualSize(int w, int h);

DWORD __fastcall HookSetWindowSize(void* self, void* edx, int* wh) {
    if (g_stickyW > 0 && wh && !IsBadReadPtr(wh, 8) && (wh[0] != g_stickyW || wh[1] != g_stickyH)) {   // the stock Video page's OK, right after the Revival page's
        ds2::log().Write("display: the stock Video page asked for %dx%d in the same OK: the Revival page's %dx%d is kept", wh[0], wh[1], g_stickyW, g_stickyH);
        int req[2] = {g_stickyW, g_stickyH};
        return g_setWindowSize(self, edx, req);
    }
    if (g_liveWorldW > 0 && wh && !IsBadReadPtr(wh, 8) && !FrontEndNow()) {   // the world's size the player chose on the settings page
        ds2::log().Write("display: leaving the menus: the world is %dx%d (the settings page), the game asked for %dx%d", g_liveWorldW, g_liveWorldH, wh[0], wh[1]);
        int req[2] = {g_liveWorldW, g_liveWorldH};
        g_liveWorldW = g_liveWorldH = 0;
        return g_setWindowSize(self, edx, req);
    }
    // Any OK of the Options dialog makes the stock Video page ask for its own size, 0x0 = the desktop (measured 2026-12-05: every request in the
    // world is 0x0 from the same caller as the world entry's). With a fixed Resolution in force (set at the start or applied live) that would
    // put the world back to the desktop size, so the size in force is asked for instead.
    if (wh && !IsBadReadPtr(wh, 8) && wh[0] == 0 && wh[1] == 0 && g_mode == Mode::Borderless && g_width > 0 && g_height > 0 && !FrontEndNow() && g_liveWorldW <= 0) {
        int req[2] = {g_width, g_height};
        ds2::log().Write("display: the game asked for the desktop size in the world: Resolution %dx%d is kept", g_width, g_height);
        return g_setWindowSize(self, edx, req);
    }
    if (g_winMenus && g_mode == Mode::Window && wh && !IsBadReadPtr(wh, 8)) {
        int req[2] = {wh[0], wh[1]};
        if (FrontEndNow()) {   // the front end's layout size: only the game's virtual client changes, the real window stays as the player has it
            SetVirtualSize(req[0], req[1]);
            g_swallowSize = true;
            DWORD r = g_setWindowSize(self, edx, req);
            g_swallowSize = false;
            return r;
        }
        if (g_leavePending) {   // the world's size: the game's own (Resolution, or the size it remembered) unless the player resized the window in the menu
            g_leavePending = false;
            RECT rc{};
            if (g_wnd && g_GetClientRect && g_GetClientRect(g_wnd, &rc) && rc.right >= 200 && rc.bottom >= 200 &&
                (rc.right != g_baseW || rc.bottom != g_baseH)) {
                req[0] = rc.right;
                req[1] = rc.bottom;
                ds2::log().Write("display: window mode - leaving the menus: the world uses the window's size %dx%d (the game asked for %dx%d)", req[0], req[1], wh[0], wh[1]);
                g_swallowSize = true;
                DWORD r = g_setWindowSize(self, edx, req);
                g_swallowSize = false;
                return r;
            }
        }
        return g_setWindowSize(self, edx, wh);
    }
    int req[2];
    if (wh && g_wideMenus && g_inFrontEnd && !IsBadReadPtr(wh, 8)) {
        req[0] = wh[0];
        req[1] = wh[1];
        WidenFrontEnd(req[0], req[1]);
        if (req[0] != wh[0]) wh = req;
    }
    return g_setWindowSize(self, edx, wh);
}

// The game's "set the window size" (see HookSetWindowSize), hooked once, found by signature in both exes.
bool InstallSetSizeHook() {
    if (g_setWindowSize) return true;
    DWORD setSize = ds2::FindUnique("55 8B EC 81 EC D8 00 00 00 89 8D 34 FF FF FF 8B 45 08 8B 08 8B 40 04 89 4D F8 89 45 FC 8B 45 F8 3B 05 ?? ?? ?? ?? 75 17 8B 45 FC 3B 05 ?? ?? ?? ?? 75 0C");
    if (!setSize) return false;
    const BYTE sizeHead[9] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0xD8, 0x00, 0x00, 0x00};
    g_setWindowSize = static_cast<SetWindowSize_t>(ds2::Detour(setSize, sizeHead, 9, reinterpret_cast<void*>(HookSetWindowSize), "display: window size request"));
    return g_setWindowSize != nullptr;
}

bool InstallFrontEndHooks() {
    DWORD enter = ds2::FindUnique("55 8B EC 51 51 A1 ?? ?? ?? ?? 8B 90 ?? ?? 00 00 05 ?? 00 00 00 2B 10 C7 45 F8 ?? ?? ?? ?? 89 51 ??");
    DWORD leave = ds2::FindUnique("55 8B EC 51 51 8B 41 ?? 89 45 F8 8B 41 ?? 8B 0D ?? ?? ?? ?? 89 45 FC 8D 45 F8 50 E8");
    DWORD setSize = ds2::FindUnique("55 8B EC 81 EC D8 00 00 00 89 8D 34 FF FF FF 8B 45 08 8B 08 8B 40 04 89 4D F8 89 45 FC 8B 45 F8 3B 05 ?? ?? ?? ?? 75 17 8B 45 FC 3B 05 ?? ?? ?? ?? 75 0C");
    if (!enter || !leave || !setSize) {
        ds2::log().Write("SKIP display: WideMenus - the front end's enter/leave/set-size code was not found (%08lX, %08lX, %08lX)", enter, leave, setSize);
        return false;
    }
    if (!InstallSetSizeHook()) return false;
    const BYTE head[5] = {0x55, 0x8B, 0xEC, 0x51, 0x51};
    g_enterFrontEnd = static_cast<FrontEnd_t>(ds2::Detour(enter, head, 5, reinterpret_cast<void*>(HookEnterFrontEnd), "display: front end enter"));
    g_leaveFrontEnd = static_cast<FrontEnd_t>(ds2::Detour(leave, head, 5, reinterpret_cast<void*>(HookLeaveFrontEnd), "display: front end leave"));
    return g_enterFrontEnd && g_leaveFrontEnd;
}

void WidenFrontEnd(int& w, int& h) {
    if (!g_wideMenus || !g_inFrontEnd || !((w == 800 && h == 600) || (w == 1024 && h == 768))) return;
    if (MonW() <= 0 || MonH() <= 0) return;
    double aspect = static_cast<double>(MonW()) / MonH();
    if (g_nativeMenus && aspect >= 4.0 / 3.0 && MonH() >= h) {
        g_nativeWorld = false;
        g_menuLayoutH = h;
        ds2::log().Write("display: native front end %dx%d, shell %dx%d", MonW(), MonH(), w, h);
        w = MonW();
        h = MonH();
        return;
    }
    if (g_wideMaxAspect > 1.0 && aspect > g_wideMaxAspect) aspect = g_wideMaxAspect;   // wider monitors: bars (MenuBars) beyond it
    int nw = static_cast<int>(static_cast<double>(h) * aspect + 0.5);
    if (nw > w) {
        ds2::log().Write("display: WideMenus: front end %dx%d -> %dx%d", w, h, nw, h);
        w = nw;
    }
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
            int vw = w, vh = h;
            if (g_wideMenus) {
                UpdateMonitor(nullptr);
                WidenFrontEnd(vw, vh);
            }
            g_vw = vw;
            g_vh = vh;
        }
    }
    HWND wnd = g_CreateWindowExA(ex, cls, title, style, x, y, w, h, parent, menu, inst, param);
    if (main && wnd && g_mode == Mode::Window) {
        // The front end's virtual client: the layout size the client is close to (a window frame that is a few pixels off, as under Wine, is
        // fitted into the real client area like any other size), else the real client as it is.
        RECT rc{};
        if (g_GetClientRect(wnd, &rc)) {
            g_baseW = rc.right, g_baseH = rc.bottom;
            int vw = rc.right, vh = rc.bottom;
            if (std::abs(vw - 800) <= 40 && std::abs(vh - 600) <= 40) vw = 800, vh = 600;
            else if (std::abs(vw - 1024) <= 40 && std::abs(vh - 768) <= 40) vw = 1024, vh = 768;
            g_vw = vw;
            g_vh = vh;
        }
        g_wnd = wnd;
        g_origProc = reinterpret_cast<WNDPROC>(g_SetWindowLongA(wnd, GWL_WNDPROC, reinterpret_cast<LONG>(DisplayWndProc)));
        UpdateWindowRect(wnd);
        ds2::log().Write("display: window mode - the front end is a %ldx%ld virtual window fitted into the window's client area (WindowMenus=scale)",
                         static_cast<long>(g_vw.load()), static_cast<long>(g_vh.load()));
        return wnd;
    }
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
    if (g_vw != w || g_vh != h) ds2::log().Detail("display: game size %dx%d", w, h);
    g_vw = w;
    g_vh = h;
}

// The game's resize requests change only its virtual size; the real window keeps covering the monitor. A
// synthetic WM_SIZE goes to the game only when that size really changed (a restored WM_SIZE also marks the
// game active again, sub_5ebc6f), and never while minimized; a re-entry guard stops feedback loops.
bool g_resizing = false;

void NotifyGameSize(HWND h, int w, int hh) {
    LONG ow = g_vw, oh = g_vh;
    if (ds2::log().detail() && (w != ow || hh != oh)) {   // who asks the game's window to change size (docs/handoff/live-settings-audit.md section 8)
        DWORD code[12];
        const int n = ds2::d3dhub::impl::StackCode(static_cast<const DWORD*>(_AddressOfReturnAddress()), code, 12);
        char line[200] = "";
        for (int i = 0; i < n; ++i) sprintf_s(line + std::strlen(line), sizeof(line) - std::strlen(line), " %06lX", static_cast<unsigned long>(code[i]));
        ds2::log().Detail("display: window size request %dx%d -> %dx%d from:%s", static_cast<int>(ow), static_cast<int>(oh), w, hh, line);
    }
    SetVirtualSize(w, hh);
    if ((ow == g_vw && oh == g_vh) || IsIconic(h) || g_resizing) return;
    g_resizing = true;
    SendMessageA(h, WM_SIZE, SIZE_RESTORED, MAKELPARAM(static_cast<WORD>(w), static_cast<WORD>(hh)));
    g_resizing = false;
    PaintBars();
}

BOOL WINAPI HookMoveWindow(HWND h, int x, int y, int w, int hh, BOOL repaint) {
    if (g_mode == Mode::Window && h == g_wnd && (g_swallowSize || WinVirt())) {   // the front end's size request: position yes, size no
        RECT r{};
        if (!g_GetWindowRect(h, &r)) return g_MoveWindow(h, x, y, w, hh, repaint);
        return g_MoveWindow(h, x, y, r.right - r.left, r.bottom - r.top, repaint);
    }
    if (!Virtualized(h)) return g_MoveWindow(h, x, y, w, hh, repaint);
    UpdateMonitor(h);
    BOOL ok = g_MoveWindow(h, g_mon.left, g_mon.top, MonW(), MonH(), repaint);
    WidenFrontEnd(w, hh);
    if (ok) NotifyGameSize(h, w, hh);
    return ok;
}

BOOL WINAPI HookSetWindowPos(HWND h, HWND after, int x, int y, int w, int hh, UINT flags) {
    if (g_mode == Mode::Window && h == g_wnd && (g_swallowSize || WinVirt())) return g_SetWindowPos(h, after, x, y, w, hh, flags | SWP_NOSIZE);
    if (!Virtualized(h)) return g_SetWindowPos(h, after, x, y, w, hh, flags);
    bool sized = !(flags & SWP_NOSIZE);
    UpdateMonitor(h);
    // Only a size request needs our full-monitor geometry; z-order/show-only calls pass their flags through.
    BOOL ok = sized ? g_SetWindowPos(h, after, g_mon.left, g_mon.top, MonW(), MonH(), flags & ~SWP_NOMOVE)
                    : g_SetWindowPos(h, after, 0, 0, 0, 0, flags | SWP_NOMOVE | SWP_NOSIZE);
    if (sized) WidenFrontEnd(w, hh);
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
        ds2::log().Detail("cursor: %u recentres, %u reads in %.1f s; read after a recentre: %u exact, %u still the old "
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
    if (g_cs.on) ds2::log().Detail("cursor: wheel %d", static_cast<int>(static_cast<short>(HIWORD(wp))));
}

BOOL WINAPI HookGetCursorPos(LPPOINT p) {
    BOOL ok = g_GetCursorPos(p);
    if (ok && p && g_cs.on) CursorStatsRead(*p);
    if (ok && p && g_wnd && Virtualized(g_wnd)) *p = RealScreenToVirtual(*p);
    return ok;
}

BOOL WINAPI HookSetCursorPos(int x, int y) {
    if (g_wnd && Virtualized(g_wnd)) {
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
    if (g_mode == Mode::Window && h == g_wnd && index == GWL_WNDPROC) {   // keep our translation in front of a new game procedure
        LONG prev = reinterpret_cast<LONG>(g_origProc);
        g_origProc = reinterpret_cast<WNDPROC>(value);
        return prev;
    }
    if (Virtualized(h) && g_mode == Mode::Borderless) {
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
int g_startFps = -1;   // the cap given to the game on the command line (-1 = none: the game's own or an explicit maxfps=)

// The monitor's refresh rate, or -1 when it cannot be read.
int MonitorRate() {
    DEVMODEA dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) return static_cast<int>(dm.dmDisplayFrequency);
    return -1;
}

// "refresh" = the monitor's rate, "refresh-N" (N 1..20) = the rate minus N (116 at 120 Hz: the usual cap under a G-Sync / FreeSync
// monitor's range), a number = that many frames per second, 0 = no limit. -1 = unknown (the game's own default stays).
int MaxFpsOf(const char* text) {
    if (_strnicmp(text, "refresh", 7) != 0) return std::atoi(text);
    int minus = 0;
    if (text[7] == '-') {
        minus = std::atoi(text + 8);
        if (minus < 1 || minus > 20) minus = 0;   // not 1..20: plain "refresh"
    }
    const int rate = MonitorRate();
    if (rate < 0) return -1;
    return rate - minus > 1 ? rate - minus : rate;
}

int MaxFpsValue() { return MaxFpsOf(g_maxFps); }

// The command line without the arguments whose "key=" prefixes are listed (comma separated); never the program name.
void StripArgs(const char* cmd, const char* keys, char* out, size_t cap) {
    size_t n = 0;
    const char* p = cmd;
    out[0] = 0;
    while (*p) {
        const char* end = p;
        bool quote = false;
        while (*end && (quote || *end != ' ')) {
            if (*end == '"') quote = !quote;
            ++end;
        }
        bool drop = false;
        for (const char* k = keys; *k && !drop;) {
            const char* comma = std::strchr(k, ',');
            size_t kl = comma ? static_cast<size_t>(comma - k) : std::strlen(k);
            drop = p != cmd && static_cast<size_t>(end - p) >= kl && _strnicmp(p, k, kl) == 0;
            k += kl + (comma ? 1 : 0);
        }
        size_t len = static_cast<size_t>(end - p);
        if (!drop && n + len + 2 < cap) {
            if (n) out[n++] = ' ';
            std::memcpy(out + n, p, len);
            n += len;
            out[n] = 0;
        }
        p = end;
        while (*p == ' ') ++p;
    }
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
    // Mode=off leaves the game's own (exclusive) fullscreen alone: no fullscreen=false and no frame cap, only an explicit
    // Resolution=WxH becomes the game's width/height (it used to be ignored there: the game then used its own ini's size).
    const bool off = g_mode == Mode::Off;
    if (g_mode == Mode::Fullscreen) {
        // Mode=fullscreen: the game's own exclusive fullscreen at Resolution (default: the monitor's size), whatever the launch option
        // says. Steam's "For modern setups" is "fullscreen=false": that argument is replaced, and so is an explicit size unless
        // Resolution=desktop leaves the size to the command line. No frame cap: the game does not limit exclusive fullscreen frames.
        const bool keepSize = g_width <= 0 && HasArg(orig, "width=") && HasArg(orig, "height=");
        char kept[1536];
        StripArgs(orig, keepSize ? "fullscreen=" : "fullscreen=,width=,height=", kept, sizeof(kept));
        strcat_s(extra, " fullscreen=true");
        // The game's ini can say bpp = 16 (the default of old installs), and current drivers offer no 16-bit fullscreen mode: every
        // device reset then fails with 0x8876086C on a black screen (owner's Steam copy; D3D9 lists 0 modes for R5G6B5 there).
        if (!HasArg(orig, "bpp=")) strcat_s(extra, " bpp=32");
        if (!keepSize) {
            char res[48];
            sprintf_s(res, " width=%d height=%d", w, h);
            strcat_s(extra, res);
        }
        // MaxFps=0 means no limit, and here the limit is vsync (on unless the game's settings say otherwise: the owner got 165 fps at 165 Hz).
        if (MaxFpsValue() == 0 && !HasArg(orig, "vsync=")) strcat_s(extra, " vsync=false");
        sprintf_s(g_cmdline, "%s%s", kept, extra);
        ds2::log().Detail("display: command line: %s (Mode=fullscreen%s)", g_cmdline, keepSize ? ", size from the command line" : "");
        return;
    }
    if (!off && !HasArg(orig, "fullscreen=")) strcat_s(extra, " fullscreen=false");
    // A desktop-sized window with a title bar does not fit the desktop (the game would switch to fullscreen),
    // so Mode=window only sets a resolution when one is configured.
    bool setRes = g_mode == Mode::Borderless || g_width > 0;
    if (setRes && !HasArg(orig, "width=") && !HasArg(orig, "height=")) {
        char res[48];
        sprintf_s(res, " width=%d height=%d", w, h);
        strcat_s(extra, res);
    }
    int fps = off ? -1 : MaxFpsValue();
    if (fps >= 0 && !HasArg(orig, "maxfps=")) {
        char cap[24];
        sprintf_s(cap, " maxfps=%d", fps);
        strcat_s(extra, cap);
        g_startFps = fps;
        ds2::log().Write("display: MaxFps=%s -> frame cap %d fps", g_maxFps, fps);
    }
    sprintf_s(g_cmdline, "%s%s", orig, extra);
    ds2::log().Detail("display: command line +%s", extra[0] ? extra : " (nothing: set on the command line)");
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

// The marker file that makes the next start use Mode=borderless instead of Mode=fullscreen (see InstallDisplay).
void MarkerPath(char* out, size_t cap) {
    GetModuleFileNameA(nullptr, out, static_cast<DWORD>(cap));
    char* slash = std::strrchr(out, '\\');
    if (slash) *slash = 0;
    strcat_s(out, cap, "\\DS2Revival.fullscreen-failed.txt");
}

BOOL __stdcall ReportBackBufferFailure(HRESULT hr) {
    DWORD now = GetTickCount();
    // A streak = failures with no success between them. The frame retries can be ~11 s apart (owner's PC, exclusive fullscreen: a
    // gap > 2 s used to start a new streak every time, so the 10 s limit was never reached and the game hung on a black screen for
    // ever); a gap of 30 s or more is a new streak.
    if (now - g_failLast > 30000) {
        g_failFirst = now;
        g_failCount = 0;
    }
    g_failLast = now;
    if (++g_failCount <= 3 || g_failCount % 100 == 0)
        ds2::log().Write("display: device reset failed (GetBackBuffer 0x%08lX), retrying (%lu)", static_cast<unsigned long>(hr),
                         g_failCount);
    const bool giveUp = now - g_failFirst > 10000;
    if (giveUp) {
        ds2::log().Write("display: device reset still failing after %lu s (%lu attempts): giving up (the game reports the error and ends)%s",
                         (now - g_failFirst) / 1000, g_failCount,
                         g_mode == Mode::Fullscreen ? "; the next start uses Mode=borderless (delete DS2Revival.fullscreen-failed.txt next to the exe to try Mode=fullscreen again)" : "");
        if (g_mode == Mode::Fullscreen) {
            char m[MAX_PATH];
            MarkerPath(m, sizeof(m));
            HANDLE f = CreateFileA(m, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f != INVALID_HANDLE_VALUE) {
                const char txt[] = "DS2 Revival: Mode=fullscreen could not reset the Direct3D device (GetBackBuffer failed for more than 10 s)."
                                   " Until this file is deleted, [Display] Mode=fullscreen is run as Mode=borderless. See scripts\\logs\\DS2Revival.log.";
                DWORD w;
                WriteFile(f, txt, sizeof(txt) - 1, &w, nullptr);
                CloseHandle(f);
            }
        }
    }
    return giveUp;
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
    if (g_mode == Mode::Borderless || WinVirt()) {
        if (g_mode == Mode::Window) UpdateWindowRect(g_wnd);
        *p = VirtualToReal(p->x, p->y);
        if (screen) {
            p->x += g_mon.left;
            p->y += g_mon.top;
        }
        return TRUE;
    }
    return screen ? g_ClientToScreen ? g_ClientToScreen(g_wnd, p) : ClientToScreen(g_wnd, p) : TRUE;
}

// For DS2Controller: how far the 4:3 front-end layout is moved to the right inside the wide front-end window (0 = not the wide front
// end). A widget rectangle of the interface (layout coordinates) is at x + this in the game's client coordinates; the interface
// layer itself is composited with the same shift, so things drawn into it need none.
#pragma comment(linker, "/EXPORT:DS2FrontEndShift=_DS2FrontEndShift@0")
extern "C" int __stdcall DS2FrontEndShift() {
    int ui = 0, uh = 0, ww = 0, wh = 0;
    return FrontEndWideSizes(&ui, &uh, &ww, &wh) ? (ww - wh * 4 / 3) / 2 : 0;
}

namespace widescreen {

void MonitorSize(int* w, int* h) {
    *w = MonW();
    *h = MonH();
}

// The size the game's world is (or will be) created at: [Display] Resolution=WxH, else the monitor. The HUD scale
// recognises the world by this size (the front end runs at 800x600 / 1024x768).
void WorldSize(int* w, int* h) {
    *w = g_width > 0 && g_height > 0 ? g_width : MonW();
    *h = g_width > 0 && g_height > 0 ? g_height : MonH();
}

// The world is drawn at the monitor's size / Resolution and the HUD scale applies: our borderless window, or the exclusive fullscreen of Mode=fullscreen.
bool Borderless() { return (g_mode == Mode::Borderless && g_wnd) || g_mode == Mode::Fullscreen; }

// The scale of the interface on screen now, for the mouse pointer (cursor.cpp): the front end's enlargement (the game's picture is
// fitted into the real client area at Present: DestRect, Mode=borderless and the scaled front end of Mode=window) or the HUD scale
// of the world, whichever is larger. 1 = the interface is drawn at the game's own size.
float CursorInterfaceScale() {
    float menu = 1.0f;
    if (NativeMenuActive()) return static_cast<float>(g_vh) / g_menuLayoutH;
    if (Virtualized(g_wnd) && g_vh > 0) {
        const RECT d = DestRect();
        menu = static_cast<float>(d.bottom - d.top) / static_cast<float>(g_vh);   // (the fit keeps the aspect: height = width ratio)
    }
    const float hud = widescreen::hud::InterfaceScale();
    return menu > hud ? (menu < 1.0f ? 1.0f : menu) : hud;
}

void NoteNativeWorld() { g_nativeWorld = g_nativeMenus; }
bool WideMenusOn() { return g_wideMenus && g_inFrontEnd && !g_nativeWorld; }   // the wide front end is what the game is showing

// WideMenus: the front end window is wider than its 4:3 layout (800x600 / 1024x768): the layout size and the window's size.
// False in the world and when the option is off.
bool FrontEndWide(int* uiW, int* uiH, int* winW, int* winH) { return FrontEndWideSizes(uiW, uiH, winW, winH); }

// [Graphics] Renderer=auto (default) | remix | d3d9 (ds2::RemixProfile, shared with DS2Graphics). NVIDIA RTX Remix replaces
// d3d9.dll and keeps its 64-bit renderer in a ".trex" folder beside the game exe; auto = remix when ".trex\NvRemixBridge.exe"
// is there. The remix profile leaves the Direct3D device alone except for remix.cpp (RemixSky, RemixSkipOffscreen): driver
// menu stretch, no HUD layer, no INTZ depth, no sampler changes. DS2Graphics does nothing in it (no SMAA, sharpening, SSAO,
// anisotropy; the game's own Shaders handling, fixed-function).

// A setting changed while the game runs (camera.cpp's DS2ApplyLiveSetting asks): [Display] MaxFps. The game's frame limiter reads the
// cap from the AppModule object (+0x7c, see the comment at MaxFpsValue); the member is only written when it still holds exactly the
// cap this plugin gave the game on the command line (an int or a float of that value), so a wrong offset or an explicit maxfps= on
// the command line is never written over. 1 = applied, -1 = a restart is needed.
int ApplyLiveMaxFps(const char* value) {
    if (g_startFps < 0) return -1;   // the cap was not ours (command line, Mode=off / fullscreen)
    const int fps = MaxFpsOf(value);
    if (fps < 0 || (fps == 0) != (g_startFps == 0)) return -1;   // "no limit" also switches vsync off on the command line: start-up only
    auto singleton = reinterpret_cast<void*(__cdecl*)()>(GetProcAddress(GetModuleHandleA(nullptr), "?FUBI_GetClassSingleton@AppModule@@CAPAV1@XZ"));
    BYTE* app = singleton ? static_cast<BYTE*>(singleton()) : nullptr;
    if (!app || IsBadWritePtr(app + 0x7c, 4)) return -1;
    DWORD raw;
    std::memcpy(&raw, app + 0x7c, 4);
    float asFloat;
    std::memcpy(&asFloat, &raw, 4);
    static int member = 0;   // 1 = int, 2 = float: learnt when the value matched the cap given at start
    if (!member) member = raw == static_cast<DWORD>(g_startFps) ? 1 : asFloat == static_cast<float>(g_startFps) ? 2 : 0;
    if (!member) {
        ds2::log().Write("display: MaxFps live: AppModule+0x7c holds 0x%08lX, not the cap %d given at start - restart needed", raw, g_startFps);
        return -1;
    }
    if (member == 1) {
        const DWORD now = static_cast<DWORD>(fps);
        std::memcpy(app + 0x7c, &now, 4);
    } else {
        const float now = static_cast<float>(fps);
        std::memcpy(app + 0x7c, &now, 4);
    }
    ds2::log().Write("display: MaxFps changed live to %s = %d fps (AppModule+0x7c, %s)", value, fps, member == 1 ? "int" : "float");
    return 1;
}

// ---- class C live settings: [Display] Resolution (docs/handoff/live-settings-audit.md sections 5 and 7) --------------------------------
// The game's own "set the window size" (AppModule, thiscall(this, int* {w, h})) is what the game itself calls when its window changes: it
// moves the window (our MoveWindow / SetWindowPos hooks keep the real window on the monitor and tell the game its new client size with a
// WM_SIZE), stores the size as the application's window rectangle and has the renderer reset from it (the hub's Reset hook, then the game's
// own rebuild of its resources). The stock Options > Video page does NOT do this in a windowed game: it only writes width / height into
// the game's ini (measured, section 8). So the live apply calls the game's function itself, in the world; in the front end the size is
// kept and put in place when the game asks for the world's size on leaving the menus (HookSetWindowSize).
char g_resText[32] = "desktop";   // the [Display] Resolution value in force this run (the log line of a failed live apply)

void* AppObject() {
    auto singleton = reinterpret_cast<void*(__cdecl*)()>(GetProcAddress(GetModuleHandleA(nullptr), "?FUBI_GetClassSingleton@AppModule@@CAPAV1@XZ"));
    return singleton ? singleton() : nullptr;
}

SetWindowSize_t SetSizeFunction() {
    if (g_setWindowSize) return g_setWindowSize;
    static DWORD found = ds2::FindUnique("55 8B EC 81 EC D8 00 00 00 89 8D 34 FF FF FF 8B 45 08 8B 08 8B 40 04 89 4D F8 89 45 FC 8B 45 F8 3B 05 ?? ?? ?? ?? 75 17 8B 45 FC 3B 05 ?? ?? ?? ?? 75 0C");
    return reinterpret_cast<SetWindowSize_t>(found);
}

int LogEscaping(EXCEPTION_POINTERS* e) {
    static int n = 0;   // (the engine's lazy resource views fault on purpose, thousands of times: not an error)
    if (++n <= 2) ds2::log().Detail("display: exception %08lX at %p passed through the game's window size call to the game's own handler", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    return EXCEPTION_CONTINUE_SEARCH;
}

// 1 = applied (or kept for the world), -1 = a restart is needed (the old value is back in the ini).
int ApplyLiveResolution(const char* value) {
    if (g_mode != Mode::Borderless || !g_wnd) return -1;
    int w = 0, h = 0;
    const bool desktop = _stricmp(value, "desktop") == 0;
    if (!desktop && (sscanf_s(value, "%dx%d", &w, &h) != 2 || w < 640 || h < 480 || w > 16384 || h > 16384)) return -1;
    const int oldW = g_width, oldH = g_height;
    if (desktop) {
        UpdateMonitor(g_wnd);
        w = MonW();
        h = MonH();
    }
    const LONG curW = g_vw, curH = g_vh;
    // The settings page has already written the new value to the ini (revivalui Apply: PutSettings, then the plugins): it stays there and
    // takes effect at the next start, as the page then says. Only this run's size goes back.
    auto restore = [&](const char* why) {
        g_width = oldW;
        g_height = oldH;
        if (!FrontEndNow()) widescreen::hud::RefreshLive();   // a refused Reset made the game build a new device: the interface is laid out again
        ds2::log().Write("display: Resolution %s could not be applied live (%s): this run stays at %s; the new value applies at the next start", value, why, g_resText);
        return -1;
    };
    if (FrontEndNow()) {   // the menus run at their own size; the world gets the new one when the game leaves them
        if (!g_setWindowSize) return restore("the front end hooks are not installed");
        g_width = desktop ? 0 : w;
        g_height = desktop ? 0 : h;
        g_liveWorldW = w;
        g_liveWorldH = h;
        strcpy_s(g_resText, value);
        ds2::log().Write("display: Resolution changed to %s: the world will be %dx%d (put in place when the game leaves the menus)", value, w, h);
        return 1;
    }
    SetWindowSize_t fn = SetSizeFunction();
    void* app = AppObject();
    if (!fn || !app) return restore("the game's window size call was not found");
    g_width = desktop ? 0 : w;
    g_height = desktop ? 0 : h;
    const LONG events0 = g_deviceEvents, fails0 = g_resetFailures;
    int req[2] = {w, h};
    __try {
        fn(app, nullptr, req);
    } __except (LogEscaping(GetExceptionInformation())) {   // (only logs: the engine fills resource views from its own access-violation handler)
    }
    ds2::log().Write("display: Resolution %s live: game size %ldx%ld -> %ldx%ld, %ld device events, %ld refused Resets", value, static_cast<long>(curW),
                     static_cast<long>(curH), static_cast<long>(g_vw.load()), static_cast<long>(g_vh.load()), g_deviceEvents - events0, g_resetFailures - fails0);
    if (g_resetFailures != fails0 || g_vw != w || g_vh != h) {   // the new size did not take: the previous one goes back the same way
        int back[2] = {static_cast<int>(curW), static_cast<int>(curH)};
        fn(app, nullptr, back);
        return restore("the Direct3D reset was refused");
    }
    strcpy_s(g_resText, value);
    g_stickyW = w;
    g_stickyH = h;
    return 1;
}

int ApplyLiveDisplay(const char* key, const char* value) {
    if (_stricmp(key, "Resolution") == 0) return ApplyLiveResolution(value);
    return 0;
}

void InstallDisplay(const ds2::Ini& ini) {
    char mode[32], res[32];
    ini.String("Display", "Mode", "borderless", mode, sizeof(mode));
    ini.String("Display", "Resolution", "desktop", res, sizeof(res));
    lstrcpynA(g_resText, res, sizeof(g_resText));
    ini.String("Display", "MaxFps", "refresh", g_maxFps, sizeof(g_maxFps));
    g_cs.on = ini.Bool("Display", "LogCursor", false);
    QueryPerformanceFrequency(&g_cs.freq);
    g_mode = _stricmp(mode, "off") == 0          ? Mode::Off
             : _stricmp(mode, "window") == 0     ? Mode::Window
             : _stricmp(mode, "fullscreen") == 0 ? Mode::Fullscreen
                                                 : Mode::Borderless;
    if (g_mode == Mode::Fullscreen) {
        char m[MAX_PATH];
        MarkerPath(m, sizeof(m));
        if (GetFileAttributesA(m) != INVALID_FILE_ATTRIBUTES) {
            g_mode = Mode::Borderless; strcpy_s(mode, "borderless");
            ds2::log().Write("display: Mode=fullscreen failed on the last start (device reset): running Mode=borderless this time. Delete %s to try Mode=fullscreen again", m);
        }
    }
    if (g_mode == Mode::Fullscreen) UpdateMonitor(nullptr);   // Resolution=desktop = the primary monitor's size
    // The game's own exclusive fullscreen (Mode=off, or fullscreen=true on the command line) has no mouse pointer on Windows 10
    // 1703+: the game hides the Win32 pointer and draws its own through the Direct3D device cursor, which then never shows.
    // Skipping the two ShowCursor(FALSE) sites brings it back (common/exclusive_cursor.h). Borderless / window never need it.
    if (ini.Bool("Display", "ExclusiveCursor", true)) {
        if (ds2::excursor::Applies(true, mode, GetCommandLineA())) {
            ds2::log().Write("display: exclusive fullscreen pointer: %d of 2 sites skipped", ds2::excursor::Apply());
            ds2::excursor::ApplyFreePointer();
        }
        else if (ds2::excursor::UnderWine())
            ds2::log().Write("display: exclusive fullscreen pointer: not applied under Wine/Proton (the game's own pointer handling works there)");
        else
            ds2::log().Detail("display: exclusive fullscreen pointer: not needed (Mode=%s, the game runs windowed)", mode);
    }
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
    // The game's window never answers: an unbounded device-lost wait inside WM_DISPLAYCHANGE, and a renderer rebuild for every
    // WM_SIZE of a window drag (winrobust.cpp). Any Mode; the size-change merging only where the game owns the window.
    {
        const bool waitLimit = ini.Bool("Display", "RetryDeviceReset", true);
        const bool mergeSizes = (g_mode == Mode::Off || g_mode == Mode::Window) && ini.Bool("Display", "SmoothResize", true);
        if (waitLimit || mergeSizes) widescreen::winrobust::Install(waitLimit, mergeSizes, ini.Bool("Display", "WineResizeDefer", true));
        if (g_mode == Mode::Off || g_mode == Mode::Window) widescreen::winrobust::InstallFitBox();   // no "resolution higher than your desktop" box
    }
    // Direct3D: menu scaling, the HUD layer, the Present into the fitted rectangle and the Remix hooks (borderless only, checked
    // when they act), photo mode's picture point (any mode). The hooks themselves are the shared hub's (d3dhub.h); picture
    // quality is DS2Graphics'.
    char menuScale[16];
    g_revalidate = ini.Bool("Display", "RevalidateHooks", true);
    bool reuseDevice = ini.Bool("Display", "ReuseDevice", false);   // the hub resets one device instead of replacing it (d3dhub.h)
    // Mode=fullscreen always does: going back to the menu, CreateDevice failed for ever with D3DERR_DEVICELOST while the world's device
    // lived on, the game never got out and the whole PC crawled (owner, both games).
    if (g_mode == Mode::Fullscreen) reuseDevice = true;
    ini.String("Display", "MenuScale", "sharp", menuScale, sizeof(menuScale));
    g_menuScale = _stricmp(menuScale, "smooth") == 0    ? MenuScale::Smooth
                  : _stricmp(menuScale, "integer") == 0 ? MenuScale::Integer
                                                        : MenuScale::Sharp;
    char menuBars[16];
    ini.String("Display", "MenuBars", "blur", menuBars, sizeof(menuBars));
    g_bars = _stricmp(menuBars, "blur") == 0        ? MenuBars::Blur
             : _stricmp(menuBars, "blurlight") == 0 ? MenuBars::BlurLight
             : _stricmp(menuBars, "mirror") == 0    ? MenuBars::Mirror
                                                    : MenuBars::Black;
    g_wideMenus = ini.Bool("Display", "WideMenus", true);
    g_nativeMenus = ini.Bool("Display", "NativeMenus", false);
    char env[16];
    if (GetEnvironmentVariableA("DS2_WIDEMENUS", env, sizeof(env)) > 0) g_wideMenus = std::atoi(env) != 0;   // (tests)
    char maxAspect[16];
    ini.String("Display", "WideMenusMaxAspect", "1.78", maxAspect, sizeof(maxAspect));
    g_wideMaxAspect = std::atof(maxAspect);
    if (GetEnvironmentVariableA("DS2_WIDEMENUS_MAXASPECT", maxAspect, sizeof(maxAspect)) > 0) g_wideMaxAspect = std::atof(maxAspect);   // (tests)
    char renderer[16];
    ini.String("Graphics", "Renderer", "auto", renderer, sizeof(renderer), "Display");
    bool remix = g_remix = ds2::RemixProfile(renderer);
    if (remix) {
        g_menuScale = MenuScale::Smooth;
        g_bars = MenuBars::Black;
        ds2::log().Write("display: RTX Remix profile (Renderer): MenuScale=smooth, HudScale=1; Direct3D hooks only for RemixSky/RemixSkipOffscreen");
    }
    // DXVK in exclusive fullscreen: DXVK puts its window procedure in front of the game window for a fullscreen device and takes it
    // out when the device goes, but only if nothing came after it; then it forgets the window. Something always comes after it (NVIDIA's
    // driver; photo mode in 1.4.0), so when the game replaces its fullscreen device (Broken World after the new game's opening cutscene,
    // leaving the world) DXVK's new procedure and the one after the old one call each other for every message: the game crashes with a
    // stack overflow. Reproduced without DS2Widescreen (Broken World, DXVK, the game's own fullscreen, an NVIDIA test PC). One device that is
    // only Reset (ReuseDevice) never gets there: on by itself in that case.
    if (!reuseDevice && !remix && (g_mode == Mode::Fullscreen || g_mode == Mode::Off) && DxvkD3d9()) {
        reuseDevice = true;
        ds2::log().Write("display: ReuseDevice on - DXVK's d3d9.dll in exclusive fullscreen (DXVK loses the game window when the game replaces a fullscreen device)");
    }
    // FlipModel: the game's windowed device becomes a Direct3D 9Ex device with the flip swap effect (d3dflip.h): the DWM can then give a
    // monitor-sized window "Independent Flip" like an exclusive-fullscreen game. Not for DXVK (its own Vulkan swap chain) or Remix.
    bool flipModel = ini.Bool("Display", "FlipModel", true);
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    const bool wine = ntdll && GetProcAddress(ntdll, "wine_get_version");   // (Wine/Proton: no DWM, no independent flip to gain, whichever d3d9 is in use)
    char d3d9Path[MAX_PATH] = "";
    const bool otherD3d9 = flipModel && !wine && ThirdPartyD3d9(d3d9Path, sizeof(d3d9Path));
    if (flipModel && (remix || wine || (g_mode != Mode::Borderless && g_mode != Mode::Window) || DxvkD3d9() || otherD3d9)) {
        ds2::log().Write("display: FlipModel not used (%s)", remix ? "RTX Remix profile" : wine ? "Wine / Proton" : DxvkD3d9() ? "DXVK's d3d9.dll" : otherD3d9 ? "a d3d9.dll from outside the system folder" : "Mode is not borderless or window");
        if (otherD3d9) ds2::log().Write("display: FlipModel: d3d9.dll is %s", d3d9Path);
        flipModel = false;
    }
    g_flip = flipModel;
    bool borderless = g_mode == Mode::Borderless;
    const bool fullscreen = g_mode == Mode::Fullscreen;
    const bool hudMode = borderless || fullscreen;   // the modes where the world is the monitor's size and the HUD layer applies
    if (g_wideMenus && (remix || !borderless)) {   // the wide front end needs our window and the HUD layer: not in Remix / window / off
        ds2::log().Write("display: WideMenus not used (%s)", remix ? "RTX Remix profile" : "Mode is not borderless");
        g_wideMenus = false;
    }
    if (g_wideMenus && ds2::ExeKind() == ds2::Exe::BrokenWorld) {   // Broken World: the backdrop has to be continued (bwbackdrop.cpp), or the menu stays 4:3
        char look[16];
        ini.String("Display", "WideMenusBackdrop", "bars", look, sizeof(look));
        char envLook[16];
        if (GetEnvironmentVariableA("DS2_WM_BACKDROP", envLook, sizeof(envLook)) > 0) strcpy_s(look, envLook);   // (tests)
        if (!widescreen::bwbackdrop::Setup(look)) {
            ds2::log().Write("display: WideMenus not used in Broken World (WideMenusBackdrop=%s: the menu stays 4:3 with MenuBars)", look);
            g_wideMenus = false;
        }
    }
    if (g_wideMenus && ds2::ExeKind() == ds2::Exe::Steam23) widescreen::bwbackdrop::SetupSky();   // Dungeon Siege II: the black beside the scene's sky
    if (g_wideMenus && !InstallFrontEndHooks()) g_wideMenus = false;
    g_nativeMenus = g_nativeMenus && g_wideMenus;
    // Mode=window: the front end as a virtual window fitted into the real, resizable client area (needs the same enter / leave / set-size hooks)
    {
        char wm[16];
        ini.String("Display", "WindowMenus", "game", wm, sizeof(wm));
        if (g_mode == Mode::Window && !remix && _stricmp(wm, "scale") == 0) {
            g_winMenus = InstallFrontEndHooks();
            if (!g_winMenus) ds2::log().Write("display: WindowMenus=scale is not available (the front end's enter/leave code was not found): the game's own window handling");
        }
    }
    if (g_wideMenus) ds2::log().Write("display: WideMenus on (front end up to aspect %.2f, MenuBars beyond)", g_wideMaxAspect > 1.0 ? g_wideMaxAspect : 99.0);
    widescreen::hud::SetWideMenus(g_wideMenus);
    bool menus = borderless && (g_menuScale != MenuScale::Smooth || g_bars != MenuBars::Black || g_flip);
    bool remixHooks = remix && widescreen::remix::Wanted(ini);
    bool hud = !remix && (hudMode || ini.Bool("HudDev", "HudTestWindowed", false)) && (widescreen::hud::Wanted(ini) || g_wideMenus);   // (Wanted reads HudScale; the wide front end needs the layer too)
    bool photo = !remix && widescreen::photo::Wanted();
    // The mouse pointer at the interface's size (cursor.cpp). The hooks are needed where the interface can be larger than the game's own
    // size: an explicit CursorScale of 2 or more in any Mode, and auto where the menus or the HUD are enlarged (borderless, fullscreen, the
    // scaled front end of Mode=window, the Remix profile); Mode=off and a plain window keep the game's own pointer under auto.
    const bool cursorWanted = widescreen::cursor::Wanted(ini, remix);
    char cursorScale[16];
    ini.String("Display", "CursorScale", "auto", cursorScale, sizeof(cursorScale));
    const bool cursorAuto = _stricmp(cursorScale, "auto") == 0;
    const bool cursorOn = cursorWanted && (!remix || widescreen::remix::CursorFix()) &&
                          (cursorAuto ? (remix || borderless || fullscreen || g_winMenus || hud) : std::atoi(cursorScale) >= 2);
    g_cursorOn = cursorOn;
    g_frameHud = hud;
    // The dim behind the pause / defeat menus covers the whole interface in every Mode and at every HudScale (dimfix.cpp: an event hook
    // on the game's interface activation, no per-frame work)
    widescreen::dimfix::Install();
    // Mode=window: the game's windowed world must have an interface the size of its screen (shellsync.cpp; the Wine/Proton case)
    const bool shellSync = !remix && g_mode == Mode::Window && !ini.Bool("HudDev", "HudTestWindowed", false) && widescreen::shellsync::Install();
    // Mode=window has no HUD layer, so the radar's point-sampled map would crawl while the camera turns: only the filter is applied (radarfilter.cpp)
    const bool radarFilter = !remix && !hud && g_mode == Mode::Window && widescreen::radarfilter::Wanted(ini);
    // A window can hold one flip swap chain: replacing the device needs the old one gone, and something (the owner's PC, 86 threads) keeps it
    // alive, so CreateDeviceEx is refused with 0x80070005 at the first world and the fallback device shows a black world.
    if (flipModel) reuseDevice = true;
    if (menus || hud || photo || remixHooks || borderless || reuseDevice || shellSync || radarFilter || g_winMenus || flipModel || cursorOn) {
        const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Widescreen");
        if (hub) {
            if (!g_revalidate) hub->SetRevalidate(false);
            if (flipModel) {
                if (ds2::d3dhub::HasFlip(hub)) {
                    hub->SetFlipModel(true);
                    ds2::log().Write("display: FlipModel=1 - Direct3D 9Ex device with the flip swap effect ");
                } else {
                    ds2::log().Write("SKIP display: FlipModel (the Direct3D hub of %s is older and has no flip model)", hub->owner ? hub->owner : "another plugin");
                }
            }
            if (reuseDevice) {
                if (ds2::d3dhub::HasReuse(hub)) {
                    hub->SetReuseDevice(true);
                    ds2::log().Write("display: ReuseDevice=1 - the game's device is reset and handed out again instead of being replaced");
                } else {
                    ds2::log().Write("SKIP display: ReuseDevice (the Direct3D hub of %s is older and has no device reuse)", hub->owner ? hub->owner : "another plugin");
                }
            }
            ds2::d3dhub::Callbacks cb;
            cb.name = "DS2Widescreen display";
            cb.priority = ds2::d3dhub::kPrioHud;
            if (menus || g_winMenus) cb.AdjustParams = OnAdjustParams;
            if (menus || hud || remixHooks || reuseDevice || g_winMenus || cursorOn) {
                cb.BeforeCreate = OnBeforeCreate;
                cb.BeforeReset = OnBeforeReset;
                cb.Created = OnCreated;
                cb.AfterReset = OnAfterReset;
                cb.ResetFailed = OnResetFailed;
            }
            if (hud || cursorOn) cb.Frame = OnFrame;
            if (borderless || hud || g_winMenus) cb.Present = DisplayPresent;   // Present into the fitted rectangle, the HUD layer composite
            DWORD haveMain = (menus || hud || remixHooks || borderless || reuseDevice || g_winMenus || cursorOn) ? hub->Register(&cb) : 0;   // photo mode registers its own below
            if (hud) {
                ds2::d3dhub::Callbacks h;
                h.name = "DS2Widescreen HUD scale";
                h.priority = ds2::d3dhub::kPrioHud;
                h.WorldFinished = widescreen::hud::WorldFinished;
                h.BindInterface = widescreen::hud::BindInterface;
                h.BindRadar = widescreen::hud::BindRadar;
                h.UnbindInterface = widescreen::hud::UnbindInterface;
                DWORD have = hub->Register(&h) | (haveMain & ds2::d3dhub::kHavePresent);   // (the composite is the display callback's Present)
                const DWORD need = ds2::d3dhub::kHaveDevice | ds2::d3dhub::kHavePresent | ds2::d3dhub::kHaveWorld;
                if ((have & need) != need) {
                    ds2::log().Write("SKIP hud: the Direct3D hooks it needs are not all available (0x%lX of 0x%lX), HUD not scaled", have, need);
                } else {
                    g_hudOn = widescreen::hud::Install();
                }
            }
            if (radarFilter) widescreen::radarfilter::Register(hub);
            if (shellSync) {
                ds2::d3dhub::Callbacks ss;
                ss.name = "DS2Widescreen window-mode UI shell sync";
                ss.priority = ds2::d3dhub::kPrioHud;
                ss.WorldFinished = widescreen::shellsync::WorldFinished;
                ss.Created = widescreen::winrobust::NoteDevice;   // (the deferred size change of the game's own, winrobust.cpp)
                if (!(hub->Register(&ss) & ds2::d3dhub::kHaveWorld))
                    ds2::log().Write("SKIP display: window-mode UI shell sync - the world-finished point is not available");
            }
            if (photo) {
                ds2::d3dhub::Callbacks ph;
                ph.name = "DS2Widescreen photo mode";
                ph.priority = ds2::d3dhub::kPrioPhoto;   // after the anti-aliasing (DS2Graphics, 100): the picture has it
                ph.WorldFinished = widescreen::photo::WorldDone;
                if (!(hub->Register(&ph) & ds2::d3dhub::kHaveWorld))
                    ds2::log().Write("SKIP photo: the world-finished point is not available - photo mode takes no picture");
            }
        }
    }
    if (sscanf_s(res, "%dx%d", &g_width, &g_height) != 2) g_width = g_height = 0;
    if (g_mode == Mode::Off && g_width <= 0) return;   // the game's own video settings, untouched
    if (g_mode != Mode::Off) SetProcessDPIAware();   // real pixels: no DPI bitmap scaling of the game window
    g_GetCommandLineA = static_cast<GetCommandLineA_t>(
        ds2::HookImport("KERNEL32.dll", "GetCommandLineA", reinterpret_cast<void*>(HookGetCommandLineA), "GetCommandLineA (display)"));
    if (!g_GetCommandLineA) return;
    BuildCommandLine();
    if (g_mode == Mode::Borderless) InstallSetSizeHook();   // (the live Resolution keeps the stock Video page from undoing it)
    if (g_mode != Mode::Borderless && !g_winMenus) return;
    g_SetWindowLongA = static_cast<SetWindowLongA_t>(
        ds2::HookImport("USER32.dll", "SetWindowLongA", reinterpret_cast<void*>(HookSetWindowLongA), "SetWindowLongA (display)"));
    if (g_mode == Mode::Borderless)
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
}

}  // namespace widescreen
