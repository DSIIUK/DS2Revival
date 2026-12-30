// HUD scale ([Display] HudScale): the in-game interface is laid out 1:1 in screen pixels (anchors are pixel
// offsets from the screen edges), so on a 1440p or 4K monitor it is tiny. With HudScale=S (auto: world height
// / 720, 1 = off; a whole number or a decimal from 1.0 to 4.0, e.g. 1.5 for 1080p) in the borderless world:
//   - UIShell resize (sub_73d500 / BW sub_741e50, thiscall(width, height); stores +0x78/+0x7c and re-anchors every
//     window) is told the screen is W/S x H/S (rounded), so the HUD lays itself out for a smaller screen;
//   - a transparent W/S x H/S "HUD layer" texture becomes render target 0 (cleared on first use in a frame,
//     separate alpha blending: alpha accumulates as coverage, colour as premultiplied colour) for the parts of
//     the interface pass (sub_4783cf / BW sub_480348, after the 3D world) that are laid out by the UI shell:
//     UIShell::Draw (sub_7481c0 / BW sub_74cae0) up to Present, and the Tab overlay map (the radar call, +0x19). The round
//     corner radar is not drawn into the layer: see "the radar at native resolution" below. The names and the health and
//     mana bars at the party are windows of the shell too, placed from the 3D view: see HookLabelProject. Only the players'
//     names in multiplayer (UIGame::DrawMultiplayerLabels, sub_477bf9) are drawn in between, on the back buffer at full size;
//   - our Present (display.cpp) composites that layer over the back buffer S times larger, blended "one, inverse
//     source alpha". Whole-number scales use nearest-neighbour (crisp pixels, no smoothing). Other scales use
//     "sharp bilinear" ([Display] HudFilter=sharp): the layer is first enlarged by ceil(S) with nearest-neighbour
//     (every layer pixel is a hard block), then sampled down to the screen with bilinear filtering, so an edge is
//     at most one screen pixel wide and nothing shimmers. HudFilter=smooth is plain bilinear, point plain nearest;
//   - UIShell mouse moves (sub_745000 / BW sub_749950, thiscall(x, y): position at +0x90/+0x94 and the UI's hit
//     testing) get the position divided by the scale. World picking does not go through the UI shell.
// The 3D view does not depend on the UI shell's size (tested: re-laying the UI out leaves the camera alone). The
// hardware cursor stays at its native size.
#include "../common/d3dhub.h"
#include "../common/hdfeatures.h"
#include "../common/patch.h"
#include "../common/vtable_hook.h"
#include "shaders/radar_shaders.h"
#include <d3d9.h>
#include <cstdlib>
#include <cmath>
#include <initializer_list>
#include <algorithm>
#include <intrin.h>
#include <cstring>

namespace widescreen {
namespace faces {
void Install();
void Device(IDirect3DDevice9*);
extern bool drawing;
using Dip = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
void Replay(IDirect3DDevice9*, Dip, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
bool Swap(IDirect3DDevice9*, IDirect3DBaseTexture9*, bool, bool model = false);
}
void WorldSize(int* w, int* h);
bool Borderless();
void NoteNativeWorld();
int MenuState();
bool MenuDevice(IDirect3DDevice9* dev);
void GameArea(IDirect3DDevice9* dev, const D3DSURFACE_DESC& backBuffer, int* w, int* h);   // display.cpp: the part of the back buffer the game draws in
namespace bwbackdrop {
bool Loading(IDirect3DDevice9*,int,int,bool);
void Restore(IDirect3DDevice9*);
void EndLoading();
}
bool InWorldNow();   // display.cpp
bool FrontEndWide(int* uiW, int* uiH, int* winW, int* winH);   // display.cpp (WideMenus)
namespace loadfit {   // loadfit.cpp: [Display] LoadingFit / LoadingFilter (the loading screen at the screen's size)
bool Setup(const ds2::Ini& ini);
bool Wanted();
int ApplyLive(const char* key, const char* value);
void Release();
bool PanelOnly();
bool BeforePresent(IDirect3DDevice9* d, bool bw, bool corner);
void AfterPresent(IDirect3DDevice9* d);
}
namespace hudtext {   // hudtext.cpp: [Display] HudText=truetype (spike)
bool Wanted(const ds2::Ini& ini);
int Mode(int override_);
bool Install();
void SetSource(const char* value);   // [Display] HudText while the game runs
IDirect3DBaseTexture9* Swap(IDirect3DDevice9* dev, float scale, int mode);
void Release();
}
namespace hudloc {   // hudloc.cpp: [Display] HudTextLocalized (the text of translated games)
bool Wanted(const ds2::Ini& ini);
bool Install();
bool SetSampling(const char* value, bool hooks);   // [Display] HudTextLocalized while the game runs
bool InTtfDraw();
int TakeQuad();
int Sampling(int override_);
IDirect3DBaseTexture9* Swap(IDirect3DDevice9* dev, float sx, float sy, int id, int override_);
void Release();
}
}

namespace {

enum class Filter { Sharp, Smooth, Point };

// [Display] HudRender=layer|native: how the interface is drawn at HudScale > 1 (see "the interface at native resolution" below).
// HudNativeFilter picks the texture sampling of native mode: hd (edge-directed), sharp (sharp bilinear), linear (plain bilinear), point, game (what the
// game asked for). A test harness can change both while the game runs: the control block below (its address is logged at start-up;
// ds2dev `poke` writes it between two frames). -1 = the setting stands.
enum class NFilter { Sharp, Linear, Point, Game, HD };
struct Ctl {
    volatile int render;      // -1 = setting, 0 = layer, 1 = native
    volatile int filter;      // -1 = setting, else NFilter
    volatile int survey;      // 1 = log every draw of the next frame
    volatile int biasX, biasY;   // native: pixel bias in 1/100 of a screen pixel added after scaling (-9999 = default)
    volatile int cmd;         // 1 = write the bias to the log
    volatile int text;        // -1 = setting, else NFilter: sampling of the textures the game filters itself (fonts)
    volatile int ttf;         // -1 = setting, else the HudText atlas source: 0 game, 1 win, 2 ttf, 3 b1, 4 b2, 5 ofl (hudtext.cpp)
    volatile int loc;         // -1 = setting, else the HudTextLocalized mode: 0 hd, 1 sharp, 2 game (hudloc.cpp)
    volatile int face;        // 0 = compare with the original generated portrait
    volatile int fixed;       // 0 = compare with the original companion and pet art
    volatile int model;       // 0 = keep the fixed portrait fallback
};
Ctl g_ctl = {-1, -1, 0, -9999, -9999, 0, -1, -1, -1, -1, -1, -1};
NFilter g_ntextSetting = NFilter::Game;   // HudNativeTextFilter
bool g_inUI = false;                   // UIShell::Draw is running in HudRender=native mode
bool g_surveyFrame = false;            // this frame's draws are logged (Ctl::survey)
bool g_renderSetting = false;          // HudRender=native
bool g_faceSetting = false;            // keep full-resolution generated faces
bool g_fixedSetting = false;           // reconstruct stock companion and pet portraits
bool g_modelSetting = false;           // draw them from the 3D models instead (opt-in)
bool g_portraitSetting = true;         // [Display] HdPortraits: every portrait above; off = the game's own 64-square pictures
ds2::Hd g_hdFeatures = ds2::Hd::Custom;
bool HdPortraitsOn() { return ds2::HdOn(g_hdFeatures, g_portraitSetting); }
NFilter g_nfilterSetting = NFilter::HD;
NFilter ArtFilter() {
    return g_ctl.filter >= 0 ? static_cast<NFilter>(g_ctl.filter) : g_nfilterSetting;
}
bool g_installed = false;  // Install() hooked the interface (ApplyLive needs it)
float g_setting = 0;      // [Display] HudScale: 0 = auto
Filter g_filter = Filter::Sharp;
float g_scale = 1;        // the scale in use while the HUD is scaled (world size / layout size)
float g_sx = 1, g_sy = 1; // the exact horizontal and vertical ratios (composite size / layer size): mouse, labels, loading screen
bool g_whole = true;      // the scale is a whole number: nearest-neighbour blocks
bool g_active = false;    // the UI shell currently has the divided size
bool g_pending = false;   // the world's UI size was seen: divide it on the first world frame (ApplyScale)
int g_shrinkDelay = 0;    // test only (DS2_HUDSCALE_DELAY): world frames to wait before the shrink
int g_layerW = 0, g_layerH = 0;   // the interface's layout size (the layer's size)
int g_fullW = 0, g_fullH = 0;     // the size the shell had before (the world's size)
int g_dstW = 0, g_dstH = 0;       // what the layer is composited into (the world's size; whole scales: layer x N)

IDirect3DDevice9* g_device = nullptr;
IDirect3DTexture9* g_layer = nullptr;
IDirect3DSurface9* g_layerSurface = nullptr;
IDirect3DTexture9* g_mid = nullptr;           // sharp bilinear: the layer enlarged by ceil(scale), nearest-neighbour
IDirect3DSurface9* g_midSurface = nullptr;
bool g_midFailed = false;
IDirect3DStateBlock9* g_state = nullptr;
IDirect3DSurface9* g_loadCopy = nullptr;      // the loading screen's own picture, kept while a scaled one is presented
bool g_loadScaled = false;                    // this frame's back buffer holds the scaled loading screen (restore after Present)
IDirect3DSurface9* g_savedTarget = nullptr;   // non-null while the layer is bound
bool g_used = false;                          // the layer was cleared and drawn into this frame
bool g_failed = false;                        // hooks missing: never scale
bool g_layerFailed = false;                   // the layer could not be made on this device
bool g_relayout = false;                      // ...and the interface still has the divided size: undo at Present
void* g_shell = nullptr;                      // the UI shell last resized
void* g_powerBarSelf = nullptr;               // the power bar layout function's object (see "the power bar's layout")

void ClearDims();   // (WideMenus, below)

void ReleaseLayer() {
    ClearDims();
    widescreen::loadfit::Release();
    if (g_loadCopy) g_loadCopy->Release(), g_loadCopy = nullptr;
    g_loadScaled = false;
    if (g_savedTarget) g_savedTarget->Release(), g_savedTarget = nullptr;
    if (g_layerSurface) g_layerSurface->Release(), g_layerSurface = nullptr;
    if (g_layer) g_layer->Release(), g_layer = nullptr;
    if (g_midSurface) g_midSurface->Release(), g_midSurface = nullptr;
    if (g_mid) g_mid->Release(), g_mid = nullptr;
    if (g_state) g_state->Release(), g_state = nullptr;
    g_used = false;
}

constexpr float kMinScale = 1.0f, kMaxScale = 4.0f;

// The scale for a world of this height. auto = height / 720: the interface gets a 720-line layout whatever the monitor
// (1080p: 1.5, 1200p: 1.67, 1440p: 2, 1600p: 2.22, 2160p: 3). Within 0.05 of a whole number it is snapped to it (so
// 1440p and 2160p stay crisp nearest-neighbour); below 1.2 (768p and the like) it stays off, because a 1.07x resample
// would only blur. No rounding to quarter steps: the layout height stays exactly 720.
float ScaleFor(int worldH) {
    float s = g_setting;
    if (s <= 0) {
        s = static_cast<float>(worldH) / 720.0f;
        if (s < 1.2f) return 1.0f;
        float r = std::floor(s + 0.5f);
        if (std::fabs(s - r) <= 0.05f) s = r;
    }
    if (s > kMaxScale) s = kMaxScale;
    if (s < kMinScale) s = kMinScale;
    float r = std::floor(s + 0.5f);
    return std::fabs(s - r) < 0.001f ? r : s;
}

// Layout size and composite rectangle for a w x h world at scale s.
void Layout(int w, int h, float s) {
    g_scale = s;
    g_fullW = w;
    g_fullH = h;
    g_whole = std::floor(s) == s;
    if (g_whole) {   // exact blocks: the layer is the whole part of w/N, the composite N times that (a strip may stay uncovered)
        int n = static_cast<int>(s);
        g_layerW = w / n;
        g_layerH = h / n;
        g_dstW = g_layerW * n;
        g_dstH = g_layerH * n;
    } else {
        g_layerW = static_cast<int>(std::floor(w / s + 0.5f));
        g_layerH = static_cast<int>(std::floor(h / s + 0.5f));
        g_dstW = w;
        g_dstH = h;
    }
    g_sx = static_cast<float>(g_dstW) / static_cast<float>(g_layerW);
    g_sy = static_cast<float>(g_dstH) / static_cast<float>(g_layerH);
}

// ---- UIShell resize -----------------------------------------------------------------------------
using Resize_t = void(__fastcall*)(void* shell, void* edx, int w, int h);
Resize_t g_resize;
bool g_wideMenus = false;   // WideMenus (below)
bool g_testWindowed = false;   // [Display] HudTestWindowed=1 (test only): HudScale also in Mode=window, so a capture is at the game's own size on any desktop
// Steam 0x7481c0 still draws authored rectangles. Use one mapping for drawing and picking.
bool g_nativeShell = false;
struct MenuLayout {
    int ui = 0, uh = 0, w = 0, h = 0;
    bool Read(void* shell) { return g_wideMenus && shell && widescreen::FrontEndWide(&ui, &uh, &w, &h); }
    int Width() const { return h * 4 / 3; }
    int Left() const { return (w - Width()) / 2; }
    float ScaleX() const { return static_cast<float>(Width()) / ui; }
    float ScaleY() const { return static_cast<float>(h) / uh; }
};

void __fastcall HookResize(void* shell, void* edx, int w, int h) {
    int mw = 0, mh = 0;
    widescreen::WorldSize(&mw, &mh);
    float n = ScaleFor(mh);
    MenuLayout menu;
    bool front = menu.Read(shell) && w == menu.w && h == menu.h;
    if (g_nativeShell && !front && !g_savedTarget) ReleaseLayer();
    g_nativeShell = front && menu.h != menu.uh;
    if (front) g_pending = false;
    bool world = !front && (widescreen::Borderless() || g_testWindowed) && w == mw && h == mh && n > 1.0f && !g_failed && !g_layerFailed;
    // The game lays the interface out for the window size when it enters the world, and then shows its loading screen
    // through drawing code of its own (not the UIShell::Draw hooked below: no layer, no composite). With the divided size
    // that screen would be drawn small in the corner, so the division waits for the first frame of the world (ApplyScale).
    if (world) {
        Layout(w, h, n);
        g_pending = true;
        char d[16] = {};   // test only: DS2_HUDSCALE_DELAY=N world frames before the shrink (forces interfaces created on the first frames to see the full size)
        g_shrinkDelay = GetEnvironmentVariableA("DS2_HUDSCALE_DELAY", d, sizeof(d)) ? std::atoi(d) : 0;
    } else if (g_active || g_pending) {
        ds2::log().Detail("hud: interface at %dx%d (not scaled)", w, h);
    }
    ds2::log().Detail("hud: shell resize %dx%d (world %dx%d, scale %.3f, %s)", w, h, mw, mh, n, world ? "pending" : "not divided");   // owner's first-relayout report: the order of these calls is the evidence
    g_active = false;
    g_shell = shell;
    g_relayout = false;
    if (!world) g_powerBarSelf = nullptr;   // the front end (or an unscaled world): the object may be gone
    // WideMenus: the shell lays the front end out for its 4:3 size (dialogs centre in it, windows keep their rectangles); the
    // window being wider shows in the 3D scene and in the layer that is composited (see below).
    if (front) w = menu.ui, h = menu.uh;
    g_resize(shell, edx, w, h);
}

// ---- the power bar's layout (the orbs in the middle of the bottom bar) ---------------------------------------------------------
// The game centres the power bar's windows in code (a function that places the groups power_N with UIShell::ShiftGroup from the shell's
// width) every time the selected power or spell changes, and once while the world loads, when the shell still has the full size. The
// shrink at the first world frame (ApplyScale) re-anchors every window the .gas files anchor, but not these: the orb stays where the
// full-width layout put it, at the right edge of the 1720-wide layout on 3440x1440 (on the minimap), until the player changes a spell.
// So the function is hooked to learn its object, and called once more right after the shrink.
using PowerBar_t = void*(__fastcall*)(void* self);
PowerBar_t g_powerBar = nullptr;
bool g_inPowerBar = false;

void* __fastcall HookPowerBar(void* self) {
    g_powerBarSelf = self;
    return g_powerBar(self);
}

void RelayoutPowerBar(const char* why) {
    if (!g_powerBar || !g_powerBarSelf || g_inPowerBar) return;
    g_inPowerBar = true;
    __try {
        g_powerBar(g_powerBarSelf);
        ds2::log().Detail("hud: power bar laid out again (%s)", why);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ds2::log().Write("hud: power bar relayout raised an exception (%s), not used again", why);
        g_powerBar = nullptr;
    }
    g_inPowerBar = false;
}

// ---- the region name ("The Town of ...") -----------------------------------------------------------------------------------------------
// The message naming the region the party enters (ui:interfaces:backend:world_location_message, the same gas in Dungeon Siege II and Broken
// World) is placed by its own script, once, when the interface is created: the 800x600 text box (rect 0,0,800,600, fixed_location) is shifted
// to left = (W - 800) / 2, top = H * 0.33 - 300 from UIShell::GetScreenWidth / GetScreenHeight. Entering the world creates it while the
// shell still has the full size, and the shrink at the first world frame (ApplyScale) does not move it (no anchors): at 3440x1440 with
// HudScale 2 the town's name showed centred on the right edge of the screen, two thirds down (owner's report 2026-11-27). The next region's
// message is created on the shrunk shell and is placed right. So right after the shrink, a text box that sits where the full-size layout
// puts it is moved where the script would have put it on the shrunk shell. Found by the exported, decorated names (both exes export them).
using FindWindow_t = void*(__fastcall*)(void* shell, void* edx, const char* windowName, const char* interfaceName);
using WinInt_t = int(__fastcall*)(void* window, void* edx);
using WinSetPos_t = void(__fastcall*)(void* window, void* edx, int x, int y);
FindWindow_t g_findWindow = nullptr;
WinInt_t g_winX = nullptr, g_winY = nullptr;
WinSetPos_t g_winSetPos = nullptr;
int g_locationFixed = 0;   // how often the region name was moved (logged the first times)

// Where world_location_message's script puts the text box on a w x h shell (its arithmetic: Skrit floats, truncated to int).
void LocationMessagePos(int w, int h, int* x, int* y) {
    *x = static_cast<int>((static_cast<float>(w) - 800.0f) / 2.0f);
    *y = static_cast<int>(static_cast<float>(h) * 0.33f - 300.0f);
}

#include "lobbylayout.h"

// main_menu.gas: move the real party_continue windows, including the 3D
// object view, so keyboard focus, help and hit testing use their new positions.
int g_continueDx = 0, g_continueY = 0;   // how far the windows were moved, and where the object view was
const char* const kContinueWindows[] = {"object_view_continue", "text_party_name", "window_continue_bg", "text_continue", "button_continue"};
void PositionContinue(void* shell, const MenuLayout& m) {
    if (m.uh != 600 || m.h == m.uh || !g_findWindow || !g_winX || !g_winY || !g_winSetPos) return;
    const int dx = std::min(246, std::max(0, static_cast<int>(m.Left() / m.ScaleX() * .76f)));
    void* anchor = g_findWindow(shell, nullptr, "button_continue", "main_menu");
    if (!anchor || ds2::ExeKind() != ds2::Exe::Steam23) return;
    if (g_winX(anchor, nullptr) != 550 || !dx) return;   // already positioned or a custom layout
    // Keep the feet on the pedestal as the card moves away from the centre.
    void* items[5]{};
    int xs[5]{};
    for (int i = 0; i < 5; ++i) {
        items[i] = g_findWindow(shell, nullptr, kContinueWindows[i], "main_menu");
        if (!items[i]) return;
        xs[i] = g_winX(items[i], nullptr);
    }
    g_continueDx = dx;
    g_continueY = g_winY(items[0], nullptr);
    for (int i = 0; i < 5; ++i)
        g_winSetPos(items[i], nullptr, xs[i] + dx, i == 0 ? 211 : g_winY(items[i], nullptr));
    ds2::log().Detail("hud: Continue moved by %d to %d", dx, g_winX(anchor, nullptr));
}

// The menu is not drawn at the native size any more (NativeMenus switched off while the game runs): back where the game had them.
void RestoreContinue(void* shell) {
    const int back = g_continueDx;
    g_continueDx = 0;
    void* anchor = g_findWindow(shell, nullptr, "button_continue", "main_menu");
    if (!anchor || g_winX(anchor, nullptr) != 550 + back) return;
    for (int i = 0; i < 5; ++i)
        if (void* w = g_findWindow(shell, nullptr, kContinueWindows[i], "main_menu"))
            g_winSetPos(w, nullptr, g_winX(w, nullptr) - back, i == 0 ? g_continueY : g_winY(w, nullptr));
    ds2::log().Detail("hud: Continue moved back by %d", back);
}

void FixLocationMessage() {
    if (!g_findWindow || !g_winX || !g_winY || !g_winSetPos || !g_shell || g_fullW <= 0 || g_fullH <= 0) return;
    __try {
        void* win = g_findWindow(g_shell, nullptr, "textbox_default", "world_location_message");
        if (!win) return;
        int fx, fy, nx, ny;
        LocationMessagePos(g_fullW, g_fullH, &fx, &fy);
        LocationMessagePos(g_layerW, g_layerH, &nx, &ny);
        const int x = g_winX(win, nullptr), y = g_winY(win, nullptr);
        if (std::abs(x - fx) > 1 || std::abs(y - fy) > 1) return;   // not at the full-size place (not created yet, or already right)
        g_winSetPos(win, nullptr, nx, ny);
        if (++g_locationFixed <= 3)
            ds2::log().Write("hud: region name moved from %d,%d (laid out for %dx%d) to %d,%d (%dx%d) (#%d)", x, y, g_fullW, g_fullH, nx, ny, g_layerW, g_layerH,
                             g_locationFixed);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ds2::log().Write("hud: moving the region name raised an exception, not used again");
        g_findWindow = nullptr;
    }
}

// First frame of the world interface pass (WorldFinished), before the item labels' projection is used by anything else: the
// interface gets the divided size.
void ApplyScale() {
    if (!g_pending || !g_shell) return;
    if (g_shrinkDelay > 0) { --g_shrinkDelay; return; }
    g_pending = false;
    g_active = true;
    ds2::log().Detail("hud: interface laid out for %dx%d, drawn x%.3f (%s)", g_layerW, g_layerH, g_scale,
                     g_filter == Filter::Smooth ? "bilinear" : g_whole || g_filter == Filter::Point ? "nearest" : "sharp bilinear");
    g_resize(g_shell, nullptr, g_layerW, g_layerH);
    RelayoutPowerBar("first world frame");
    FixLocationMessage();
}

// ---- WideMenus (SPIKE, [Display] WideMenus=1; docs/architecture/widemenus.md) ------------------------------------
// The front end's windows are laid out for 800x600 (Broken World 1024x768) at the top-left of whatever the shell's size is.
// With WideMenus display.cpp makes the game's window W x 600 (the monitor's aspect) so the 3D scene widens Hor+; here the
// interface (UIShell::Draw) is drawn into the HUD layer, W x 600 big, at its 4:3 positions, and composited into the middle of the
// picture (x + (W - 800) / 2); the shell's mouse positions are shifted back. (A viewport offset does not do it: the interface is
// pre-transformed 2D, which a viewport only clips.)
int g_wideDx = 0, g_wideUiW = 0;

// ---- UIShell mouse -------------------------------------------------------------------------------
using Mouse_t = void(__fastcall*)(void* shell, void* edx, int x, int y);
Mouse_t g_mouse;

void __fastcall HookMouse(void* shell, void* edx, int x, int y) {
    MenuLayout menu;
    if (menu.Read(shell)) {
        x = static_cast<int>(std::floor((x - menu.Left() + 0.5f) / menu.ScaleX()));
        y = static_cast<int>(std::floor((y + 0.5f) / menu.ScaleY()));
    } else if (g_active) {   // the layer pixel that contains the centre of the screen pixel
        x = static_cast<int>(std::floor((x + 0.5f) / g_sx));
        y = static_cast<int>(std::floor((y + 0.5f) / g_sy));
    }
    g_mouse(shell, edx, x, y);
}

// ---- WideMenus: full-layout dim quads ------------------------------------------------------------------------------------
// The front end's fades and dialog backdrops are windows of the full 800x600 layout (fade_screen, "window_bk_overlay" of the
// multiplayer dialogs, delete_party ...): a tiny flat texture on one quad, alpha from the window. Drawn into the layer they
// darken only the middle 4:3 of the wide picture. So the UI's quads are watched: the interface draws every quad with
// DrawPrimitive from a dynamic vertex buffer it locks 112 bytes at a time (4 vertices of FVF XYZRHW|DIFFUSE|TEX1); the locks'
// contents are copied at Unlock (also used for the native HUD's atlas bounds), the draw looks the quad up,
// and a quad that covers the whole layout with a texture of at most 32x32 is remembered (texture, colour, blend). The composite
// replays it over the two side strips, before the middle (which already holds it).
constexpr int kMaxDims = 8, kMaxVbRecs = 4096;
constexpr UINT kUiFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, kUiVertex = 28, kQuadBytes = 4 * kUiVertex;
struct Dim {
    IDirect3DBaseTexture9* tex;
    DWORD color, src, dst;
    float u, v;
};
Dim g_dims[kMaxDims];
int g_dimCount = 0;
struct UiVertex {
    float x, y, z, rhw;
    DWORD color;
    float u, v;
};
static_assert(sizeof(UiVertex) == kUiVertex);
struct VbRec {
    IDirect3DVertexBuffer9* vb;
    UINT off;
    UiVertex data[4];
};
VbRec* g_vbRecs = nullptr;   // ring of the latest quads' vertices
int g_vbRecCount = 0;
// The native D3D9 driver maps the dynamic vertex buffer for writing.
// Reading it back at Unlock for every quad (including every glyph) stalls.
// Stage the game's four-vertex writes in ordinary memory instead. Only the
// UI thread, the observed UI stream and fresh write ranges qualify.
DWORD g_uiThread = 0;
IDirect3DVertexBuffer9* g_uiStream = nullptr;   // identity only
struct QuadLock {
    IDirect3DVertexBuffer9* vb;
    UINT off;
    void* dst;
    bool staged;
    alignas(16) UiVertex data[4];
};
QuadLock g_lock{};
bool g_wideOn = false;   // this frame's UIShell::Draw goes into the layer, shifted at the composite
int g_uiW = 0, g_uiH = 0;   // the layout size (what a full-layout quad covers)

using VbLock_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DVertexBuffer9*, UINT, UINT, void**, DWORD);
using VbUnlock_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DVertexBuffer9*);
using DP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
HRESULT STDMETHODCALLTYPE HookVbLock(IDirect3DVertexBuffer9* vb, UINT off, UINT size, void** pp, DWORD flags);
HRESULT STDMETHODCALLTYPE HookVbUnlock(IDirect3DVertexBuffer9* vb);
ds2::VtableHook g_vbLockHook(11, reinterpret_cast<void*>(HookVbLock)), g_vbUnlockHook(12, reinterpret_cast<void*>(HookVbUnlock));

void ClearDims() {
    for (int i = 0; i < g_dimCount; ++i)
        if (g_dims[i].tex) g_dims[i].tex->Release();
    g_dimCount = 0;
    g_vbRecCount = 0;
}

bool CopyGuarded(void* dst, const void* src, size_t n) {
    __try {
        std::memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

HRESULT STDMETHODCALLTYPE HookVbLock(IDirect3DVertexBuffer9* vb, UINT off, UINT size, void** pp, DWORD flags) {
    HRESULT hr = g_vbLockHook.Original<VbLock_t>(vb)(vb, off, size, pp, flags);
    if (FAILED(hr) || !pp || !*pp || size != kQuadBytes || g_lock.vb || !g_vbRecs || g_vbRecCount >= kMaxVbRecs) return hr;
    const bool native = g_inUI && ArtFilter() == NFilter::HD && vb == g_uiStream && GetCurrentThreadId() == g_uiThread;
    if (!native && !(g_wideOn && (g_savedTarget || g_nativeShell))) return hr;
    g_lock.vb = vb;
    g_lock.off = off;
    g_lock.dst = *pp;
    g_lock.staged = native && (flags & (D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE)) && !(flags & D3DLOCK_READONLY);
    if (g_lock.staged) *pp = g_lock.data;
    if (g_surveyFrame && g_vbRecCount < 3)
        ds2::log().Write("survey: UI lock flags %lX staged %d", flags, g_lock.staged ? 1 : 0);
    return hr;
}

HRESULT STDMETHODCALLTYPE HookVbUnlock(IDirect3DVertexBuffer9* vb) {
    if (g_lock.vb == vb) {
        VbRec& r = g_vbRecs[g_vbRecCount];
        if (g_lock.staged) {
            std::memcpy(g_lock.dst, g_lock.data, kQuadBytes);
            std::memcpy(r.data, g_lock.data, kQuadBytes);
        }
        if (g_lock.staged || CopyGuarded(r.data, g_lock.dst, kQuadBytes)) {
            r.vb = vb;
            r.off = g_lock.off;
            ++g_vbRecCount;
        }
        g_lock.vb = nullptr;
    }
    return g_vbUnlockHook.Original<VbUnlock_t>(vb)(vb);
}

const UiVertex* FindQuad(IDirect3DDevice9* d, UINT startVertex) {
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT off = 0, stride = 0;
    d->GetStreamSource(0, &vb, &off, &stride);
    if (!vb) return nullptr;
    g_vbLockHook.Install(vb);   // (a VB's table is the class's: hooked once, the first lock or two of a VB are missed)
    g_vbUnlockHook.Install(vb);
    const UiVertex* v = nullptr;
    if (stride == kUiVertex) {
        if (g_inUI) g_uiStream = vb;
        const UINT at = off + startVertex * stride;
        for (int i = g_vbRecCount - 1; i >= 0 && !v; --i)
            if (g_vbRecs[i].vb == vb && g_vbRecs[i].off == at) v = g_vbRecs[i].data;
    }
    vb->Release();
    return v;
}

void NoteQuad(IDirect3DDevice9* d, UINT startVertex) {
    DWORD fvf = 0;
    if (FAILED(d->GetFVF(&fvf)) || fvf != kUiFvf) return;
    const UiVertex* v = FindQuad(d, startVertex);
    if (!v) return;
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f, u = 0, w = 0;
    for (int i = 0; i < 4; ++i) {
        minx = std::min(minx, v[i].x), maxx = std::max(maxx, v[i].x);
        miny = std::min(miny, v[i].y), maxy = std::max(maxy, v[i].y);
        u += v[i].u * 0.25f, w += v[i].v * 0.25f;
    }
    if (minx > 2.0f || miny > 2.0f || maxx < g_uiW - 2.0f || maxy < g_uiH - 2.0f) return;
    IDirect3DBaseTexture9* tex = nullptr;
    d->GetTexture(0, &tex);
    if (tex) {
        D3DSURFACE_DESC sd{};
        if (tex->GetType() != D3DRTYPE_TEXTURE || FAILED(static_cast<IDirect3DTexture9*>(tex)->GetLevelDesc(0, &sd)) || sd.Width > 32 || sd.Height > 32) {
            tex->Release();   // a picture, not a flat dim
            return;
        }
    }
    Dim& m = g_dims[g_dimCount++];
    m.tex = tex;
    m.color = v->color;
    m.u = u, m.v = w;
    d->GetRenderState(D3DRS_SRCBLEND, &m.src);
    d->GetRenderState(D3DRS_DESTBLEND, &m.dst);
    static bool logged = false;
    if (!logged) {
        logged = true;
        ds2::log().Write("hud: wide front end: full-layout dim quad seen (colour %08lX, texture %s), replayed beside the 4:3 middle", m.color,
                         tex ? "yes" : "none");
    }
}

// ---- UIShell::Draw: bind the HUD layer -------------------------------------------------------------
using Draw_t = void(__fastcall*)(void* shell, void* edx);
Draw_t g_draw;

// While the layer is bound, the game's own "back to the back buffer" (SetRenderTarget(0, back buffer) after a
// render-to-texture pass such as the overlay map's 512x512 map texture) must land on the layer too, or what it draws
// next goes straight to the back buffer at interface pixels, unscaled and under the composite.
using SetRenderTarget_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
HRESULT STDMETHODCALLTYPE HookSetRenderTarget(IDirect3DDevice9* dev, DWORD index, IDirect3DSurface9* surface);
ds2::VtableHook g_rtHook(37, reinterpret_cast<void*>(HookSetRenderTarget));
bool g_rtBypass = false;   // our own SetRenderTarget calls

HRESULT STDMETHODCALLTYPE HookSetRenderTarget(IDirect3DDevice9* dev, DWORD index, IDirect3DSurface9* surface) {
    if (!g_rtBypass && index == 0 && g_savedTarget && g_layerSurface && surface == g_savedTarget) surface = g_layerSurface;
    return g_rtHook.Original<SetRenderTarget_t>(dev)(dev, index, surface);
}

// The layer texture and the state block the composite uses.
HRESULT MakeLayer(IDirect3DDevice9* dev) {
    HRESULT hr = S_OK;
    bool created = !g_layer;
    if (!g_layer) hr = dev->CreateTexture(g_layerW, g_layerH, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_layer, nullptr);
    if (SUCCEEDED(hr) && !g_layerSurface) hr = g_layer->GetSurfaceLevel(0, &g_layerSurface);
    if (SUCCEEDED(hr) && !g_state) hr = dev->CreateStateBlock(D3DSBT_ALL, &g_state);
    if (SUCCEEDED(hr) && created) ds2::log().Detail("hud: %dx%d layer, composited x%.3f", g_layerW, g_layerH, g_scale);
    return hr;
}

// What the layer is composited from, and with which filter. Whole scales: the layer, nearest-neighbour. Other scales with
// HudFilter=sharp: the layer enlarged by ceil(scale) with nearest-neighbour (g_mid), sampled bilinear. Smooth: the layer,
// bilinear. If the enlarged copy cannot be made, the plain bilinear stands in.
void Source(IDirect3DDevice9* dev, IDirect3DTexture9** tex, IDirect3DSurface9** surf, D3DTEXTUREFILTERTYPE* filter) {
    *tex = g_layer;
    *surf = g_layerSurface;
    *filter = g_filter == Filter::Smooth ? D3DTEXF_LINEAR : (g_whole || g_filter == Filter::Point) ? D3DTEXF_POINT : D3DTEXF_LINEAR;
    if (g_whole || g_filter != Filter::Sharp || g_midFailed) return;
    int k = static_cast<int>(std::ceil(std::max(g_sx, g_sy) - 0.001f));
    HRESULT hr = S_OK;
    if (!g_mid) hr = dev->CreateTexture(g_layerW * k, g_layerH * k, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_mid, nullptr);
    if (SUCCEEDED(hr) && !g_midSurface) hr = g_mid->GetSurfaceLevel(0, &g_midSurface);
    if (SUCCEEDED(hr)) hr = dev->StretchRect(g_layerSurface, nullptr, g_midSurface, nullptr, D3DTEXF_POINT);
    if (FAILED(hr)) {
        ds2::log().Write("hud: sharp bilinear step x%d failed (0x%08lX), using plain bilinear", k, static_cast<unsigned long>(hr));
        g_midFailed = true;
        if (g_midSurface) g_midSurface->Release(), g_midSurface = nullptr;
        if (g_mid) g_mid->Release(), g_mid = nullptr;
        return;
    }
    *tex = g_mid;
    *surf = g_midSurface;
}

bool BindLayer() {
    IDirect3DDevice9* dev = g_device;
    if (!(g_active || g_wideOn) || g_failed || g_layerFailed || !dev || g_savedTarget) return g_savedTarget != nullptr;
    HRESULT hr = MakeLayer(dev);
    if (SUCCEEDED(hr)) hr = dev->GetRenderTarget(0, &g_savedTarget);
    if (SUCCEEDED(hr)) {   // the layer is single-sampled: it cannot share a multisampled device's depth buffer
        D3DSURFACE_DESC desc{};
        g_savedTarget->GetDesc(&desc);
        if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) hr = D3DERR_INVALIDCALL;
    }
    if (SUCCEEDED(hr)) {
        g_rtBypass = true;
        hr = dev->SetRenderTarget(0, g_layerSurface);
        g_rtBypass = false;
    }
    if (SUCCEEDED(hr) && !g_used) hr = dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0x00000000, 1.0f, 0);
    if (FAILED(hr)) {
        ds2::log().Write("hud: layer failed (0x%08lX), HUD scaling off", static_cast<unsigned long>(hr));
        if (g_savedTarget) {
            g_rtBypass = true;
            dev->SetRenderTarget(0, g_savedTarget);
            g_rtBypass = false;
        }
        ReleaseLayer();
        g_layerFailed = true;
        g_relayout = true;   // the interface goes back to full size at Present (not in the middle of drawing it)
        return false;
    }
    // Colour blends as the game asks; alpha accumulates coverage (one, inverse source alpha), so the layer holds
    // premultiplied colour for the composite. The game never sets these states itself.
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
    dev->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
    g_used = true;
    return true;
}

// Back to the render target the game had (this also resets the viewport to it).
void UnbindLayer() {
    if (!g_savedTarget) return;
    g_rtBypass = true;
    g_device->SetRenderTarget(0, g_savedTarget);
    g_rtBypass = false;
    g_savedTarget->Release();
    g_savedTarget = nullptr;
    g_device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
}

bool NativeUI();

void __fastcall HookDraw(void* shell, void* edx) {
    MenuLayout menu;
    if (menu.Read(shell) && g_device && !g_failed) {
        const int w = menu.w, h = menu.h;
        if (h != menu.uh && !g_nativeShell) {
            // Enter can keep the world-sized client. Restore the menu shell before its first draw.
            HookResize(shell, nullptr, w, h);
        }
        if (g_layer && (g_layerW != w || g_layerH != h)) ReleaseLayer();
        g_layerW = w;
        g_layerH = h;
        g_wideDx = menu.Left();
        g_wideUiW = menu.Width();
        g_uiW = menu.ui;
        g_uiH = menu.uh;
        g_wideOn = true;
        if (h != menu.uh) {
            ArrangeLobby(shell,menu);
            PositionContinue(shell, menu);
            g_fullW = w;
            g_fullH = h;
            g_sx = menu.ScaleX();
            g_sy = g_scale = menu.ScaleY();
            // The world can leave a multisampled target bound after Continue.
            // Draw directly into it, keeping its depth buffer for the hero viewport.
            g_inUI = true;
            g_draw(shell, edx);
            return;
        }
    }
    if (g_continueDx) RestoreContinue(shell);
    if (g_ctl.survey && g_active) {
        g_ctl.survey = 0;
        g_surveyFrame = true;
        ds2::log().Write("survey: frame begin, %s, layout %dx%d, scale %.3f", NativeUI() ? "native" : "layer", g_layerW, g_layerH, g_scale);
    }
    if (NativeUI()) {
        g_uiThread = GetCurrentThreadId();
        g_inUI = true;   // like the bound layer: until Present (the tip boxes, chat and the "game paused" text are drawn after UIShell::Draw)
        if (g_surveyFrame) ds2::log().Write("survey: UIShell::Draw begin");
        g_draw(shell, edx);
        if (g_surveyFrame) ds2::log().Write("survey: UIShell::Draw end");
        return;
    }
    BindLayer();   // stays bound until Present
    g_draw(shell, edx);
    if (g_surveyFrame) ds2::log().Write("survey: UIShell::Draw end (layer)");
}

// Item labels (UIItemOverlay, run from the interface pass before the radar) are UI windows: the game projects each
// item to the screen with the renderer (full screen pixels), then places the window inside the UI shell's screen
// (+0x78/+0x7c), which HudScale has made N times smaller. Unscaled projections land outside it: the labels are hidden or
// pile up at the edge (the game's collision avoidance pushes them into view). The projection call there gets its result
// divided by N, so the label is placed where the item is on the scaled interface.
// Five other callers of the projection place shell windows the same way, so they get the same correction (R51: Klim's health and
// mana bars N times too far from the top left corner): the bars at the party (UIPartyManager::DrawStatusBars), the names of party
// members and followers, UIMenuManager::SetWindowToSiegePos and the text box over things in the world. The seventh caller, the
// players' names in multiplayer (UIGame::DrawMultiplayerLabels), draws its text itself before the shell, at full size: left alone.
using Project_t = float*(__fastcall*)(float* pos, void* edx, float* out);
Project_t g_project;

float* __fastcall HookLabelProject(float* pos, void* edx, float* out) {
    float* r = g_project(pos, edx, out);
    if (g_active && g_scale > 1.0f) {
        out[0] /= g_sx;
        out[1] /= g_sy;
    }
    return r;
}

// ---- the radar at native resolution ----------------------------------------------------------------
// The radar draws the region's map texture rotated with the camera, from pre-transformed (D3DFVF_XYZRHW) vertices in the
// interface's layout pixels. Inside the HUD layer those pixels are enlarged afterwards (1.5x at 1080p), so the map texture is
// sampled on the coarse layout grid and its thin white lines crawl and show a row pattern while the camera turns. While the
// radar call of the interface pass runs (and the radar is a corner radar), the layer is not bound: the radar draws straight on
// the back buffer and every XYZRHW draw of its goes through a small vertex shader that multiplies the pixel coordinates by sx/sy,
// so the map is sampled at the screen's native resolution. The radar's mouse handling and the rest of the interface stay in layout
// pixels (the radar window's rectangle is untouched); the frame, the buttons and the rest are drawn in the layer as before.
// Broken World's radar also draws a mask quad with D3DFVF_XYZ vertices (the game computes its position from the layout pixels and the
// real screen size and transforms it with its own matrices): for those draws the projection matrix gets a clip-space scale about the
// bottom-right corner of the screen, which keeps the game's own texture and render states in charge.
bool g_radarSetting = true;     // [Display] RadarNative
bool g_nativeRadar = false;     // the radar call is running and its draws are scaled
bool g_overlayMap = false;      // ...and it is the Tab overlay map (HudRender=native)
void SurveyDraw(IDirect3DDevice9* dev, const char* api, D3DPRIMITIVETYPE t, UINT prims, const void* up, UINT stride);
IDirect3DVertexShader9* g_radarVS[4] = {};
IDirect3DVertexDeclaration9* g_radarDecl[4] = {};
bool g_radarVSFailed = false;
bool g_radarLoggedFvf = false;
bool g_radarSmooth = true;      // [Display] RadarFilter=smooth: the radar's point-sampled textures are filtered bilinearly (see NativeDraw)

// HudRender=native in force: the interface draws straight on the back buffer (UIShell::Draw, scaled by the draw hooks).
bool NativeUI() {
    int r = g_ctl.render >= 0 ? g_ctl.render : (g_renderSetting ? 1 : 0);
    return r != 0 && g_active && !g_failed && !g_layerFailed && !g_radarVSFailed;
}

const DWORD* RadarShaderCode(int v) {
    switch (v) {
    case 0: return g_radarVS0;
    case 1: return g_radarVS1;
    case 2: return g_radarVS2;
    default: return g_radarVS3;
    }
}

IDirect3DPixelShader9* g_uiPS = nullptr;   // HudRender=native, sharp bilinear (ui_ps.hlsl)
IDirect3DPixelShader9* g_artPS = nullptr;
IDirect3DPixelShader9* g_portraitPS = nullptr;
bool g_artFailed = false;
bool g_uiPSFailed = false;
IDirect3DVertexShader9* g_menuVS = nullptr;
IDirect3DPixelShader9* g_menuPS = nullptr;
bool g_menuPSFailed = false;
// The pixel shift (screen pixels) added to the scaled interface vertices: see the notes at "the interface at native resolution".
// The game's interface quads sit half a pixel up and left of the pixel grid (x = n - 0.5, the Direct3D 9 texel convention), so a layout
// pixel n covers the scaled pixel centres s * n .. s * (n + 1) - 1 when the scaled vertices are moved by 0.5 * (s - 1). (Measured at
// HudScale 2: shifts 0.25 to 0.75 give the layer's picture, 0 and 1 land the quad edges exactly on pixel centres.)
float kUiBiasX() { return 0.5f * (g_sx - 1.0f); }
float kUiBiasY() { return 0.5f * (g_sy - 1.0f); }

void ReleaseRadarShaders() {
    g_uiStream = nullptr;
    if (g_artPS) g_artPS->Release(), g_artPS = nullptr;
    if (g_portraitPS) g_portraitPS->Release(), g_portraitPS = nullptr;
    g_artFailed = false;
    if (g_uiPS) g_uiPS->Release(), g_uiPS = nullptr;
    if (g_menuVS) g_menuVS->Release(), g_menuVS = nullptr;
    if (g_menuPS) g_menuPS->Release(), g_menuPS = nullptr;
    g_menuPSFailed = false;
    g_uiPSFailed = false;
    for (int i = 0; i < 4; ++i) {
        if (g_radarVS[i]) g_radarVS[i]->Release(), g_radarVS[i] = nullptr;
        if (g_radarDecl[i]) g_radarDecl[i]->Release(), g_radarDecl[i] = nullptr;
    }
    g_radarVSFailed = false;
}

// The vertex shader and declaration for a vertex format (bit 0: diffuse colour, bit 1: one texture coordinate pair).
bool EnsureRadarShader(IDirect3DDevice9* dev, int v) {
    if (g_radarVS[v] && g_radarDecl[v]) return true;
    if (g_radarVSFailed) return false;
    D3DVERTEXELEMENT9 el[4];
    int n = 0;
    WORD off = 0;
    el[n++] = {0, off, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0};
    off += 16;
    if (v & 1) {
        el[n++] = {0, off, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0};
        off += 4;
    }
    if (v & 2) {
        el[n++] = {0, off, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0};
        off += 8;
    }
    el[n] = D3DDECL_END();
    HRESULT hr = g_radarVS[v] ? S_OK : dev->CreateVertexShader(RadarShaderCode(v), &g_radarVS[v]);
    if (SUCCEEDED(hr) && !g_radarDecl[v]) hr = dev->CreateVertexDeclaration(el, &g_radarDecl[v]);
    if (FAILED(hr)) {
        ds2::log().Write("hud: radar vertex shader failed (0x%08lX), the radar stays in the HUD layer", static_cast<unsigned long>(hr));
        g_radarVSFailed = true;
        return false;
    }
    return true;
}

D3DMATRIX Mul(const D3DMATRIX& a, const D3DMATRIX& b) {
    D3DMATRIX r{};
    const float* x = &a._11;
    const float* y = &b._11;
    float* z = &r._11;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) z[i * 4 + j] = x[i * 4] * y[j] + x[i * 4 + 1] * y[4 + j] + x[i * 4 + 2] * y[8 + j] + x[i * 4 + 3] * y[12 + j];
    return r;
}

// HudRender=native: a window's own viewport inside the interface. The journal's map and the inventory's character View set a viewport
// on the screen-sized back buffer given in layout pixels (survey, Broken World 3440x1440 at x2: `vp 100,110 500x430`, the map, and
// `vp 205,132 157x154`, the View's model, both untransformed XYZ draws, fvf 0x142). In the layer those were layer pixels and the
// composite enlarged them; drawn straight on the back buffer they landed at 1/scale size in the top-left part of their window
// (1.5.0 report: map and View misplaced in borderless and fullscreen, not with HudScale 1). Such a viewport (inside the layout, not the
// layout or the screen itself, on the screen-sized target) gets the composite's scaling: true and `scaled` filled.
// Render target 0 is the screen-sized target (the back buffer or a plugin's stand-in of the same size).
bool ScreenTarget(IDirect3DDevice9* dev) {
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return false;
    D3DSURFACE_DESC rd{};
    const bool screen = SUCCEEDED(rt->GetDesc(&rd)) && static_cast<int>(rd.Width) == g_fullW && static_cast<int>(rd.Height) == g_fullH;
    rt->Release();
    return screen;
}

bool ScaledSubViewport(IDirect3DDevice9* dev, const D3DVIEWPORT9& vp, D3DVIEWPORT9& scaled) {
    if (!g_inUI || g_nativeRadar || (!g_active && !g_wideOn) || g_layerW <= 0 || g_layerH <= 0 || g_fullW <= 0 || g_fullH <= 0) return false;
    if (!vp.Width || !vp.Height) return false;
    if ((static_cast<int>(vp.Width) == g_fullW && static_cast<int>(vp.Height) == g_fullH) ||
        (static_cast<int>(vp.Width) == g_layerW && static_cast<int>(vp.Height) == g_layerH))
        return false;
    if (vp.X + vp.Width > static_cast<DWORD>(g_layerW) || vp.Y + vp.Height > static_cast<DWORD>(g_layerH)) return false;
    if (!ScreenTarget(dev)) return false;   // an offscreen pass (a map or portrait texture) keeps the game's pixels
    const long left = g_wideOn ? g_wideDx : 0;
    const long l = left + std::lround(vp.X * g_sx), t = std::lround(vp.Y * g_sy);
    const long r = std::min<long>(left + std::lround((vp.X + vp.Width) * g_sx), g_fullW), b = std::min<long>(std::lround((vp.Y + vp.Height) * g_sy), g_fullH);
    if (r <= l || b <= t) return false;
    scaled = {static_cast<DWORD>(l), static_cast<DWORD>(t), static_cast<DWORD>(r - l), static_cast<DWORD>(b - t), vp.MinZ, vp.MaxZ};
    return true;
}

// Around one draw call of the radar: puts the scaling vertex shader in for a pre-transformed draw (or scales the projection of an
// untransformed XYZ draw) and the game's state back after.
struct NativeDraw {
    IDirect3DDevice9* dev;
    DWORD fvf = 0;
    bool on = false;
    bool shader = false;
    bool projChanged = false;
    D3DMATRIX proj;           // the game's, while projChanged
    DWORD minF = 0, magF = 0;
    bool filtered = false;
    bool ui = false;           // an interface draw of HudRender=native (not the radar)
    bool vpChanged = false;
    D3DVIEWPORT9 savedVp;     // the game's, while vpChanged
    bool ps = false;
    bool artBound = false;
    DWORD mip = 0;
    IDirect3DBaseTexture9* swapFrom = nullptr;   // original atlas, string or portrait for this draw
    // Made for every draw call of the game, thousands per frame, and nearly all of them are the world's: those leave here at once.
    explicit NativeDraw(IDirect3DDevice9* d, UINT start = UINT_MAX, bool dim = false) : dev(d) {
        if (g_inUI || g_nativeRadar) Begin(start, dim);
    }
    ~NativeDraw() {
        if (on || vpChanged) End();
    }
    __declspec(noinline) void Begin(UINT start, bool dim) {
        const int quadId = g_inUI ? widescreen::hudloc::TakeQuad() : -1;   // a translated game's string: which texture of its list this draw call samples (hudloc.cpp)
        if (!g_active && !g_wideOn) return;
        ui = !g_nativeRadar;
        bool sub = false;   // a window's own viewport, scaled for this draw whatever its vertex format (ScaledSubViewport)
        if (ui) {
            D3DVIEWPORT9 cur{}, nv{};
            if (SUCCEEDED(dev->GetViewport(&cur)) && ScaledSubViewport(dev, cur, nv) && SUCCEEDED(dev->SetViewport(&nv))) {
                savedVp = cur;
                vpChanged = true;
                sub = true;
            }
        }
        if (FAILED(dev->GetFVF(&fvf))) return;
        const DWORD pos = fvf & D3DFVF_POSITION_MASK;
        if (pos != D3DFVF_XYZRHW && pos != D3DFVF_XYZ) return;
        if (fvf & ~(pos | static_cast<DWORD>(D3DFVF_DIFFUSE | D3DFVF_TEX1))) {
            if (!g_radarLoggedFvf) {
                g_radarLoggedFvf = true;
                ds2::log().Write("hud: radar/interface draw with vertex format 0x%lX is left unscaled", static_cast<unsigned long>(fvf));
            }
            return;
        }
        D3DVIEWPORT9 vp{};
        if (FAILED(dev->GetViewport(&vp))) return;
        const bool full = static_cast<int>(vp.Width) == g_fullW && static_cast<int>(vp.Height) == g_fullH;
        // The interface may set its viewport to the layout size (UIShell's screen): clip to the whole screen instead while it draws.
        const bool layout = ui && static_cast<int>(vp.Width) == g_layerW && static_cast<int>(vp.Height) == g_layerH;
        if (!full && !layout && !sub) return;   // not the screen (an offscreen map texture)
        {   // The overlay map renders into its 512x512 texture with the screen-sized viewport still set (the game's own choice, clipped by
            // the target): a viewport larger than the render target means an offscreen pass, which keeps the game's pixels.
            IDirect3DSurface9* rt = nullptr;
            if (SUCCEEDED(dev->GetRenderTarget(0, &rt)) && rt) {
                D3DSURFACE_DESC rd{};
                rt->GetDesc(&rd);
                rt->Release();
                if (rd.Width < vp.X + vp.Width || rd.Height < vp.Y + vp.Height) return;
            }
        }
        if (layout) {
            savedVp = vp;
            D3DVIEWPORT9 nv{vp.X, vp.Y, static_cast<DWORD>(g_fullW), static_cast<DWORD>(g_fullH), vp.MinZ, vp.MaxZ};
            dev->SetViewport(&nv);
            vpChanged = true;
        }
        if (pos == D3DFVF_XYZRHW) {
            int v = ((fvf & D3DFVF_DIFFUSE) ? 1 : 0) | ((fvf & D3DFVF_TEX1) ? 2 : 0);
            if (!EnsureRadarShader(dev, v)) return;
            const float W = static_cast<float>(g_fullW), H = static_cast<float>(g_fullH);
            float bx = 0, by = 0;   // pixel shift after the scaling (ui only), see kUiBias
            if (ui) {
                bx = (g_ctl.biasX != -9999 ? g_ctl.biasX / 100.0f : kUiBiasX());
                by = (g_ctl.biasY != -9999 ? g_ctl.biasY / 100.0f : kUiBiasY());
            }
            // Clip space is the viewport's: in a window's scaled viewport the scaled pixel position is taken relative to its corner.
            const float VX = sub ? static_cast<float>(vp.X) : 0.0f, VY = sub ? static_cast<float>(vp.Y) : 0.0f;
            const float VW = sub ? static_cast<float>(vp.Width) : W, VH = sub ? static_cast<float>(vp.Height) : H;
            // Full-screen fades must reach the margins in the same draw order as the original UI.
            float sx = g_sx;
            if (ui && g_wideOn) {
                if (dim) sx = W / g_uiW;
                else bx += g_wideDx;
            }
            float c[4] = {2.0f * sx / VW, -2.0f * g_sy / VH, 2.0f * (bx - VX) / VW, -2.0f * (by - VY) / VH};
            dev->SetVertexDeclaration(g_radarDecl[v]);
            dev->SetVertexShader(g_radarVS[v]);
            dev->SetVertexShaderConstantF(0, c, 1);
            shader = true;
        } else {
            // Untransformed draws of the interface itself (HudRender=native; the Tab overlay map's quad is one) are laid out in clip space
            // already and fill the same part of the bigger viewport as they did of the layer: nothing to scale (only the corner radar's
            // Broken World mask needs the correction).
            if (ui || g_overlayMap) return;
            // clip space: x' = sx * (x + w) - w, y' = sy * (y - w) + w (the screen's bottom-right corner stays where it is); a row-vector
            // matrix S applied after the projection
            if (FAILED(dev->GetTransform(D3DTS_PROJECTION, &proj))) return;
            D3DMATRIX s{};
            s._11 = g_sx;
            s._22 = g_sy;
            s._33 = 1.0f;
            s._44 = 1.0f;
            s._41 = g_sx - 1.0f;
            s._42 = 1.0f - g_sy;
            D3DMATRIX np = Mul(proj, s);
            if (FAILED(dev->SetTransform(D3DTS_PROJECTION, &np))) return;
            projChanged = true;
        }
        on = true;
        // The game draws the map's tiles, the dots and the circle's mask with POINT sampling (its own choice, 1 texel per layout
        // pixel): rotated, the thin white lines jump from texel to texel. Enlarged to the screen's resolution a bilinear filter turns
        // that into a soft, steady line (the textures are clamped, the quads' edges blend as before).
        if (ui) {
            if (fvf & D3DFVF_TEX1) {
                if (const int tm = widescreen::hudtext::Mode(g_ctl.ttf)) swapFrom = widescreen::hudtext::Swap(dev, g_scale, tm);
                // HudTextLocalized=hd: the line of a translated game's string drawn again at the screen's resolution (one texel per screen pixel, point sampled)
                if (!swapFrom && quadId >= 0 && (swapFrom = widescreen::hudloc::Swap(dev, g_sx, g_sy, quadId, g_ctl.loc)) != nullptr) {
                    if (SUCCEEDED(dev->GetSamplerState(0, D3DSAMP_MINFILTER, &minF)) && SUCCEEDED(dev->GetSamplerState(0, D3DSAMP_MAGFILTER, &magF))) {
                        dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
                        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
                        filtered = true;
                    }
                } else {
                    UiSampling(sub ? UINT_MAX : start);
                }
            }
            return;
        }
        if ((fvf & D3DFVF_TEX1) && SUCCEEDED(dev->GetSamplerState(0, D3DSAMP_MINFILTER, &minF)) &&
            SUCCEEDED(dev->GetSamplerState(0, D3DSAMP_MAGFILTER, &magF))) {
            static int logged = 0;    // which filters the game itself asks for (the first few draws, for the notes)
            if (logged < 6) {
                DWORD mipF = 0;
                dev->GetSamplerState(0, D3DSAMP_MIPFILTER, &mipF);
                ++logged;
                ds2::log().Write("hud: radar draw #%d: vertex format 0x%lX, game sampler min=%lu mag=%lu mip=%lu (1 = point, 2 = linear)", logged,
                                 static_cast<unsigned long>(fvf), static_cast<unsigned long>(minF), static_cast<unsigned long>(magF), static_cast<unsigned long>(mipF));
            }
            if (g_radarSmooth && (minF == D3DTEXF_POINT || magF == D3DTEXF_POINT)) {
                dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
                dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
                filtered = true;
            }
        }
    }
    // Both art shaders reproduce the game's fixed-function stage (texture * vertex colour, or the texture alone).
    void UiSampling(UINT start) {
        if (FAILED(dev->GetSamplerState(0, D3DSAMP_MINFILTER, &minF)) || FAILED(dev->GetSamplerState(0, D3DSAMP_MAGFILTER, &magF))) return;
        // Art is what the game point-samples (DXT interface textures); text is what it already filters itself (the font atlases).
        const bool art = magF == D3DTEXF_POINT;
        NFilter f = art ? ArtFilter()
                        : (g_ctl.text >= 0 ? static_cast<NFilter>(g_ctl.text) : g_ntextSetting);
        // The texture of a string the game rendered itself (a translated game's TrueType text, hudloc.cpp) is drawn 1:1 at layout size: the layer
        // enlarged it with the sharp composite, and the game's own filter (plain bilinear) makes it soft at 1.5x or 2x (report 1.5.0).
        if (!art && widescreen::hudloc::InTtfDraw() && g_ctl.text < 0) f = widescreen::hudloc::Sampling(g_ctl.loc) == 2 ? NFilter::Game : NFilter::Sharp;
        if (f == NFilter::Point || f == NFilter::Game) return;
        if (f == NFilter::HD && (g_wideOn || !art || swapFrom || widescreen::hudloc::InTtfDraw())) f = NFilter::Sharp;
        if ((f == NFilter::Sharp || f == NFilter::HD) && TrySharp(f == NFilter::HD ? start : UINT_MAX, art && g_wideOn && !swapFrom)) return;
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        filtered = true;
    }
    // Read only the sprite that owns this draw. UVs in the stock atlases are
    // truncated to fixed point. Round the endpoints back to texel boundaries.
    // Tiled strips (e.g. Handbook borders) instead need the sampler's wrap.
    bool ArtAxis(D3DSAMPLERSTATETYPE axis, float u, float v, float dim, float span, float& lo, float& hi) {
        const float first = std::min(u, v) * dim;
        const float last = std::max(u, v) * dim;
        if (!(last - first >= 1.5f && span > last - first)) return false;
        // BW portraits start two texels left of zero with CLAMP. Do not treat
        // them like a repeating border and read past the right of the face.
        if (first < 0 || last > dim) {
            DWORD address = 0;
            if (FAILED(dev->GetSamplerState(0, axis, &address))) return false;
            if (address == D3DTADDRESS_WRAP) {
                lo = first - 2;
                hi = last + 2;
                return true;
            }
            if (address != D3DTADDRESS_CLAMP) return false;
        }
        lo = std::max(0.0f, std::round(first)) + 0.5f;
        hi = std::min(dim, std::round(last)) - 0.5f;
        return hi >= lo;
    }
    bool TryArt(UINT start, const D3DSURFACE_DESC& desc, float only) {
        if (g_artFailed || fvf != kUiFvf || minF != D3DTEXF_POINT || desc.Width < 8 || desc.Height < 8 ||
            g_vbRecCount >= kMaxVbRecs || (desc.Usage & D3DUSAGE_RENDERTARGET)) return false;
        const UiVertex* quad = FindQuad(dev, start);
        if (!quad) return false;
        const UiVertex& a = quad[0];
        const UiVertex& b = quad[3];
        // Only rectangular sprites. Leave rotated, skewed or custom quads alone.
        for (int i = 1; i <= 2; ++i) {
            const UiVertex& q = quad[i];
            if (!(q.x == a.x && q.y == b.y && q.u == a.u && q.v == b.v) &&
                !(q.x == b.x && q.y == a.y && q.u == b.u && q.v == a.v)) return false;
        }
        const float w = static_cast<float>(desc.Width), h = static_cast<float>(desc.Height);
        float params[12] = {w, h, 1/w, 1/h, 0, 0, 0, 0, only};
        if (!ArtAxis(D3DSAMP_ADDRESSU, a.u, b.u, w, std::fabs(a.x - b.x) * g_sx, params[4], params[6]) ||
            !ArtAxis(D3DSAMP_ADDRESSV, a.v, b.v, h, std::fabs(a.y - b.y) * g_sy, params[5], params[7])) return false;
        if (!g_artPS && FAILED(dev->CreatePixelShader(g_uiArtCode, &g_artPS))) {
            g_artFailed = true;
            ds2::log().Write("hud: HD art shader unavailable, using sharp bilinear");
            return false;
        }
        // The snapped taps must stay on level zero even at a texel boundary.
        if (FAILED(dev->GetSamplerState(0, D3DSAMP_MIPFILTER, &mip)) || FAILED(dev->SetPixelShader(g_artPS))) return false;
        if (FAILED(dev->SetPixelShaderConstantF(0, params, 3)) ||
            (mip != D3DTEXF_NONE && FAILED(dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE)))) {
            dev->SetPixelShader(nullptr);
            return false;
        }
        if (g_surveyFrame)
            ds2::log().Write("survey: HD art %.1f,%.1f to %.1f,%.1f on %ux%u, texel centres %.1f,%.1f to %.1f,%.1f",
                             a.x, a.y, b.x, b.y, desc.Width, desc.Height, params[4], params[5], params[6], params[7]);
        artBound = ps = true;
        return true;
    }
    bool TryModel(IDirect3DBaseTexture9* base, const UiVertex* q, float only) {
        if (!g_modelSetting || !g_ctl.model) return false;
        const float w = std::fabs(q[3].u - q[0].u), h = std::fabs(q[3].v - q[0].v);
        if (!(w > .65f && w < .75f && h > .65f && h < .75f)) return false;
        if (!g_portraitPS && FAILED(dev->CreatePixelShader(g_uiPortraitCode, &g_portraitPS))) return false;
        if (!widescreen::faces::Swap(dev, base, true, true)) return false;
        float params[8] = {std::min(q[3].u, q[0].u), std::min(q[3].v, q[0].v), 1/w, 1/h, only};
        if (FAILED(dev->SetPixelShaderConstantF(0, params, 2)) || FAILED(dev->SetPixelShader(g_portraitPS))) {
            dev->SetTexture(0, base);
            return false;
        }
        ps = true;
        swapFrom = base;
        return true;
    }
    bool TrySharp(UINT start, bool menuArt) {
        DWORD cop = 0, ca1 = 0, ca2 = 0, aop = 0, aa1 = 0, aa2 = 0;
        dev->GetTextureStageState(0, D3DTSS_COLOROP, &cop);
        dev->GetTextureStageState(0, D3DTSS_COLORARG1, &ca1);
        dev->GetTextureStageState(0, D3DTSS_COLORARG2, &ca2);
        dev->GetTextureStageState(0, D3DTSS_ALPHAOP, &aop);
        dev->GetTextureStageState(0, D3DTSS_ALPHAARG1, &aa1);
        dev->GetTextureStageState(0, D3DTSS_ALPHAARG2, &aa2);
        float only = -1;   // 0: texture * diffuse, 1: texture alone
        if (cop == D3DTOP_MODULATE && aop == D3DTOP_MODULATE && ca1 == D3DTA_TEXTURE && ca2 == D3DTA_DIFFUSE && aa1 == D3DTA_TEXTURE && aa2 == D3DTA_DIFFUSE) only = 0;
        else if (cop == D3DTOP_SELECTARG1 && aop == D3DTOP_SELECTARG1 && ca1 == D3DTA_TEXTURE && aa1 == D3DTA_TEXTURE) only = 1;
        if (only < 0) return false;
        IDirect3DPixelShader9* cur = nullptr;
        dev->GetPixelShader(&cur);
        if (cur) {
            cur->Release();
            return false;
        }
        IDirect3DBaseTexture9* base = nullptr;
        if (FAILED(dev->GetTexture(0, &base)) || !base) return false;
        D3DSURFACE_DESC desc{};
        bool ok = base->GetType() == D3DRTYPE_TEXTURE && SUCCEEDED(static_cast<IDirect3DTexture9*>(base)->GetLevelDesc(0, &desc));
        if (ok && !swapFrom && desc.Width == 64 && desc.Height == 64 && HdPortraitsOn()) {
            bool fixed = false;
            if (desc.Format == D3DFMT_DXT5 && g_fixedSetting && g_ctl.fixed && start != UINT_MAX && fvf == kUiFvf) {
                // Only the party's 45-square item slot. BW shifts both UVs.
                const UiVertex* q = FindQuad(dev, start);
                fixed = q && std::fabs(q[3].x - q[0].x) == 45 && std::fabs(q[3].y - q[0].y) == 45;
                if (fixed && TryModel(base, q, only)) return false;  // enable linear sampling
            }
            if ((fixed || (desc.Format == D3DFMT_A8R8G8B8 && g_ctl.face)) && widescreen::faces::Swap(dev, base, fixed)) {
                swapFrom = base;
                return false;   // use the linear sampler on the large portrait
            }
        }
        base->Release();
        if (!ok || !desc.Width || !desc.Height) return false;
        if (start != UINT_MAX && TryArt(start, desc, only)) return true;
        if (!g_uiPS && FAILED(dev->CreatePixelShader(g_uiPSCode, &g_uiPS))) {
            if (!g_uiPSFailed) ds2::log().Write("hud: native interface pixel shader failed, plain bilinear instead");
            g_uiPSFailed = true;
            return false;
        }
        const float w = static_cast<float>(desc.Width), h = static_cast<float>(desc.Height);
        const float c0[4] = {w, h, 1.0f / w, 1.0f / h};
        const float c1[4] = {g_sx, g_sy, only, 0.0f};
        // Installed DXT art only. Keep native font atlases and the world HUD on their own filters.
        // Native D3D9 requires a matched shader model 3 pair for this pass.
        bool reconstruct = menuArt && (fvf & D3DFVF_DIFFUSE) && desc.Width >= 32 && desc.Height >= 32 && !g_menuPSFailed;
        if (reconstruct && !g_menuPS) {
            if (FAILED(dev->CreateVertexShader(g_menuVSCode, &g_menuVS)) ||
                FAILED(dev->CreatePixelShader(g_menuPSCode, &g_menuPS))) {
                g_menuPSFailed = true;
                reconstruct = false;
                ds2::log().Write("hud: native menu art using sharp bilinear fallback");
            } else {
                ds2::log().Write("hud: native menu art reconstruction at %dx%d", g_fullW, g_fullH);
            }
        }
        if (reconstruct && FAILED(dev->SetVertexShader(g_menuVS))) reconstruct = false;
        dev->SetPixelShader(reconstruct ? g_menuPS : g_uiPS);
        dev->SetPixelShaderConstantF(0, c0, 1);
        dev->SetPixelShaderConstantF(1, c1, 1);
        const float c2[4] = {std::max(0.0f, 0.5f - 0.5f / g_sx), std::max(0.0f, 0.5f - 0.5f / g_sy), 0.0f, 0.0f};
        dev->SetPixelShaderConstantF(2, c2, 1);
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        filtered = true;
        ps = true;
        return true;
    }
    __declspec(noinline) void End() {
        if (vpChanged) dev->SetViewport(&savedVp);
        if (!on) return;
        if (swapFrom) {
            dev->SetTexture(0, swapFrom);
            swapFrom->Release();
        }
        if (ps) dev->SetPixelShader(nullptr);
        if (artBound && mip != D3DTEXF_NONE) dev->SetSamplerState(0, D3DSAMP_MIPFILTER, mip);
        if (filtered) {
            dev->SetSamplerState(0, D3DSAMP_MINFILTER, minF);
            dev->SetSamplerState(0, D3DSAMP_MAGFILTER, magF);
        }
        if (shader) {
            dev->SetVertexShader(nullptr);
            dev->SetFVF(fvf);
        }
        if (projChanged) dev->SetTransform(D3DTS_PROJECTION, &proj);
    }
};

using DP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
using DIP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
using DPUP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
using DIPUP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
HRESULT STDMETHODCALLTYPE HookDP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT a, UINT b);
HRESULT STDMETHODCALLTYPE HookDIP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT a, UINT b, UINT c, UINT d, UINT e);
HRESULT STDMETHODCALLTYPE HookDPUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT a, const void* b, UINT c);
HRESULT STDMETHODCALLTYPE HookDIPUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT a, UINT b, UINT c, const void* d, D3DFORMAT e, const void* f, UINT g);
ds2::VtableHook g_dpHook(81, reinterpret_cast<void*>(HookDP));
ds2::VtableHook g_dipHook(82, reinterpret_cast<void*>(HookDIP));
ds2::VtableHook g_dpupHook(83, reinterpret_cast<void*>(HookDPUP));
ds2::VtableHook g_dipupHook(84, reinterpret_cast<void*>(HookDIPUP));

int g_draws = 0;   // draw calls since the last Present (EmptyLoadingFrame)
HRESULT STDMETHODCALLTYPE HookDP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT a, UINT b) {
    ++g_draws;
    const int before = g_dimCount;
    if (g_wideOn && (g_savedTarget || g_nativeShell) && g_dimCount < kMaxDims && t == D3DPT_TRIANGLESTRIP && b == 2) NoteQuad(dev, a);   // wide front end: full-layout dims
    if (g_surveyFrame) SurveyDraw(dev, "DP", t, b, nullptr, 0);
    NativeDraw nd(dev, t == D3DPT_TRIANGLESTRIP && b == 2 ? a : UINT_MAX, g_nativeShell && before != g_dimCount);
    return g_dpHook.Original<DP_t>(dev)(dev, t, a, b);
}
HRESULT STDMETHODCALLTYPE HookDIP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT a, UINT b, UINT c, UINT d, UINT e) {
    ++g_draws;
    if (widescreen::faces::drawing) widescreen::faces::Replay(dev, g_dipHook.Original<DIP_t>(dev), t, a, b, c, d, e);
    if (g_surveyFrame) SurveyDraw(dev, "DIP", t, e, nullptr, 0);
    NativeDraw nd(dev);
    return g_dipHook.Original<DIP_t>(dev)(dev, t, a, b, c, d, e);
}
HRESULT STDMETHODCALLTYPE HookDPUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT a, const void* b, UINT c) {
    ++g_draws;
    if (g_surveyFrame) SurveyDraw(dev, "DPUP", t, a, b, c);
    NativeDraw nd(dev);
    return g_dpupHook.Original<DPUP_t>(dev)(dev, t, a, b, c);
}
HRESULT STDMETHODCALLTYPE HookDIPUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT a, UINT b, UINT c, const void* d, D3DFORMAT e, const void* f, UINT g) {
    if (g_surveyFrame) SurveyDraw(dev, "DIPUP", t, c, f, g);
    NativeDraw nd(dev);
    return g_dipupHook.Original<DIPUP_t>(dev)(dev, t, a, b, c, d, e, f, g);
}

// Clears of the native interface pass (HudRender=native) are layout pixels like its draws. The inventory's character View clears the depth
// of its rectangle (one rectangle, z 1, the viewport still the screen's: survey) and then draws the model in its own viewport
// (ScaledSubViewport): unscaled, the clear missed the scaled model's area and the panel's depth hid the model. Clear without rectangles
// clears the viewport: scaled with it when it is a window's own; a whole-screen clear stays as it is.
using Clear_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
HRESULT STDMETHODCALLTYPE HookClear(IDirect3DDevice9* dev, DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil);
ds2::VtableHook g_clearHook(43, reinterpret_cast<void*>(HookClear));
HRESULT STDMETHODCALLTYPE HookClear(IDirect3DDevice9* dev, DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil) {
    const Clear_t orig = g_clearHook.Original<Clear_t>(dev);
    D3DVIEWPORT9 vp{}, nv{};
    if (!g_inUI || g_nativeRadar || (!g_active && !g_wideOn) || count > 16 || (count && !rects) || FAILED(dev->GetViewport(&vp)))
        return orig(dev, count, rects, flags, color, z, stencil);
    if (g_surveyFrame)
        ds2::log().Write("survey: Clear %lu rects (%ld,%ld,%ld,%ld) flags %lX z %.3f | vp %lu,%lu %lux%lu", static_cast<unsigned long>(count), count ? rects[0].x1 : 0L,
                         count ? rects[0].y1 : 0L, count ? rects[0].x2 : 0L, count ? rects[0].y2 : 0L, static_cast<unsigned long>(flags), z, vp.X, vp.Y, vp.Width, vp.Height);
    const bool sub = ScaledSubViewport(dev, vp, nv);
    if (!sub) {
        if (!count || !ScreenTarget(dev)) return orig(dev, count, rects, flags, color, z, stencil);
        for (DWORD i = 0; i < count; ++i)
            if (rects[i].x1 < 0 || rects[i].y1 < 0 || rects[i].x2 > g_layerW || rects[i].y2 > g_layerH) return orig(dev, count, rects, flags, color, z, stencil);
    }
    const long left = g_wideOn ? g_wideDx : 0;
    D3DRECT r[16];
    for (DWORD i = 0; i < count; ++i)
        r[i] = {left + std::lround(rects[i].x1 * g_sx), std::lround(rects[i].y1 * g_sy), std::min<long>(left + std::lround(rects[i].x2 * g_sx), g_fullW),
                std::min<long>(std::lround(rects[i].y2 * g_sy), g_fullH)};
    if (sub) dev->SetViewport(&nv);
    const HRESULT hr = orig(dev, count, count ? r : nullptr, flags, color, z, stencil);
    if (sub) dev->SetViewport(&vp);
    return hr;
}

// ---- survey (diagnostics, driven through the control block; see Ctl) ------------------------------------------------
const char* PrimName(D3DPRIMITIVETYPE t) {
    switch (t) {
    case D3DPT_POINTLIST: return "points";
    case D3DPT_LINELIST: return "lines";
    case D3DPT_LINESTRIP: return "linestrip";
    case D3DPT_TRIANGLELIST: return "tris";
    case D3DPT_TRIANGLESTRIP: return "strip";
    default: return "fan";
    }
}

void SurveyDraw(IDirect3DDevice9* dev, const char* api, D3DPRIMITIVETYPE t, UINT prims, const void* up, UINT stride) {
    DWORD fvf = 0, rs[8] = {}, ts[8] = {}, ss[5] = {};
    dev->GetFVF(&fvf);
    static const D3DRENDERSTATETYPE rsList[] = {D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_ALPHATESTENABLE,
                                                D3DRS_SCISSORTESTENABLE, D3DRS_ZENABLE, D3DRS_STENCILENABLE, D3DRS_CULLMODE};
    for (int i = 0; i < 8; ++i) dev->GetRenderState(rsList[i], &rs[i]);
    static const D3DTEXTURESTAGESTATETYPE tsList[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP,
                                                      D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2, D3DTSS_TEXCOORDINDEX, D3DTSS_TEXTURETRANSFORMFLAGS};
    for (int i = 0; i < 8; ++i) dev->GetTextureStageState(0, tsList[i], &ts[i]);
    static const D3DSAMPLERSTATETYPE ssList[] = {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER, D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV};
    for (int i = 0; i < 5; ++i) dev->GetSamplerState(0, ssList[i], &ss[i]);
    D3DVIEWPORT9 vp{};
    dev->GetViewport(&vp);
    RECT sc{};
    dev->GetScissorRect(&sc);
    UINT tw = 0, th = 0;
    D3DFORMAT tf = D3DFMT_UNKNOWN;
    DWORD tex = 0;
    IDirect3DBaseTexture9* base = nullptr;
    if (SUCCEEDED(dev->GetTexture(0, &base)) && base) {
        tex = 1;
        if (base->GetType() == D3DRTYPE_TEXTURE) {
            D3DSURFACE_DESC d{};
            if (SUCCEEDED(static_cast<IDirect3DTexture9*>(base)->GetLevelDesc(0, &d))) {
                tw = d.Width;
                th = d.Height;
                tf = d.Format;
                tex = (d.Usage & D3DUSAGE_RENDERTARGET) ? 3 : 2;
            }
        }
        base->Release();
    }
    IDirect3DSurface9* rt = nullptr;
    UINT rw = 0, rh = 0;
    if (SUCCEEDED(dev->GetRenderTarget(0, &rt)) && rt) {
        D3DSURFACE_DESC d{};
        rt->GetDesc(&d);
        rw = d.Width;
        rh = d.Height;
        rt->Release();
    }
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    dev->GetVertexShader(&vs);
    dev->GetPixelShader(&ps);
    char v0[128] = "";
    if (up && stride >= 8) {
        const float* f = static_cast<const float*>(up);
        std::snprintf(v0, sizeof(v0), " v0=(%.2f,%.2f)", f[0], f[1]);
    }
    ds2::log().Write("survey: %s %s %u prims fvf=%lX stride=%u%s | rt %ux%u vp %lu,%lu %lux%lu | blend %lu %lu>%lu atest %lu scissor %lu (%ld,%ld,%ld,%ld) z %lu stencil %lu cull %lu | tex %lu %ux%u fmt %u | "
                     "stage0 c %lu(%lu,%lu) a %lu(%lu,%lu) tci %lX ttf %lu | samp min %lu mag %lu mip %lu u %lu v %lu | vs %p ps %p inUI %d",
                     api, PrimName(t), prims, static_cast<unsigned long>(fvf), stride, v0, rw, rh, vp.X, vp.Y, vp.Width, vp.Height, rs[0], rs[1], rs[2], rs[3], rs[4],
                     sc.left, sc.top, sc.right, sc.bottom, rs[5], rs[6], rs[7], tex, tw, th, static_cast<unsigned>(tf), ts[0], ts[1], ts[2], ts[3], ts[4], ts[5],
                     ts[6], ts[7], ss[0], ss[1], ss[2], ss[3], ss[4], static_cast<void*>(vs), static_cast<void*>(ps), g_inUI ? 1 : 0);
    if (vs) vs->Release();
    if (ps) ps->Release();
}

struct LayerVertex {
    float x, y, z, rhw, u, v;
};


// ---- window position trace (diagnostics, [HudDev] TraceRect=1) -----------------------------------------------------------
// Logs the calls scripts and the interface code make to UIWindow::SetRect (the FuBi forwarder) and SetPosition: the window's name, its
// current rectangle and the new one, the caller, and whether the UI shell has the divided size. Evidence for which window the first-
// relayout orb report is about (the bottom bar's attack orb).
bool g_traceRect = false;
int g_traceCount = 0;
using SetRect_t = void(__fastcall*)(void* w, void* edx, int l, int r, int t, int b, int flag);
using SetPos_t = void(__fastcall*)(void* w, void* edx, int x, int y);
SetRect_t g_setRect;
SetPos_t g_setPos;

void TraceRect(const char* what, void* w, int l, int r, int t, int b, void* caller) {
    if (!g_traceRect || g_traceCount >= 4000) return;
    char name[64] = "?";
    __try {
        const char* n = *reinterpret_cast<const char* const*>(static_cast<const char*>(w) + 0x9c);
        if (n) {
            int i = 0;
            for (; i < 63 && n[i] >= 32 && n[i] < 127; ++i) name[i] = n[i];
            name[i] = 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    const int* cur = reinterpret_cast<const int*>(static_cast<const char*>(w) + 0x60);
    ++g_traceCount;
    ds2::log().Write("rect: %s %p '%s' (%d,%d,%d,%d) -> (%d,%d,%d,%d) from %p, active %d, layer %dx%d", what, w, name, cur[0], cur[2], cur[1], cur[3], l, t, r, b, caller,
                     g_active ? 1 : 0, g_layerW, g_layerH);
}

void __fastcall HookSetRect(void* w, void* edx, int l, int r, int t, int b, int flag) {
    TraceRect("SetRect", w, l, r, t, b, _ReturnAddress());
    g_setRect(w, edx, l, r, t, b, flag);
}

void __fastcall HookSetPos(void* w, void* edx, int x, int y) {
    TraceRect("SetPosition", w, x, x, y, y, _ReturnAddress());
    g_setPos(w, edx, x, y);
}

void InstallRectTrace() {
    DWORD a = ds2::FindUnique("55 8B EC 8B 01 5D FF 60 40");
    DWORD b = ds2::FindUnique("55 8B EC 8B 51 6C 2B 51 64 8B 01 03 55 0C 6A 00 52 8B 51 68 2B 51 60 FF 75 0C 03 55 08 52 FF 75 08 FF 50 40 5D C2 08 00");
    if (a) {
        BYTE expect[6];
        std::memcpy(expect, reinterpret_cast<const void*>(a), 6);
        g_setRect = reinterpret_cast<SetRect_t>(ds2::Detour(a, expect, 6, reinterpret_cast<void*>(HookSetRect), "hud: trace UIWindow::SetRect forwarder"));
    }
    if (b) {
        BYTE expect[6];
        std::memcpy(expect, reinterpret_cast<const void*>(b), 6);
        g_setPos = reinterpret_cast<SetPos_t>(ds2::Detour(b, expect, 6, reinterpret_cast<void*>(HookSetPos), "hud: trace UIWindow::SetPosition"));
    }
    if (!a || !b) ds2::log().Write("hud: rect trace: forwarder %p, SetPosition %p", reinterpret_cast<void*>(a), reinterpret_cast<void*>(b));
}
}  // namespace

// The HUD scale for other plugins: DS2HudScale is the whole number nearest to it (1 = none), DS2HudScaleF the exact value,
// DS2HudInfo the horizontal and vertical ratios and the layout size (returns 0 and 1/1/0/0 while the HUD is not scaled).
#pragma comment(linker, "/EXPORT:DS2HudScale=_DS2HudScale@0")
#pragma comment(linker, "/EXPORT:DS2HudScaleF=_DS2HudScaleF@0")
#pragma comment(linker, "/EXPORT:DS2HudInfo=_DS2HudInfo@16")
extern "C" int __stdcall DS2HudScale() { return g_active ? static_cast<int>(std::floor(g_scale + 0.5f)) : 1; }
extern "C" float __stdcall DS2HudScaleF() { return g_active ? g_scale : 1.0f; }
extern "C" int __stdcall DS2HudInfo(float* sx, float* sy, int* layerW, int* layerH) {
    MenuLayout menu;
    if (menu.Read(g_shell) && menu.h != menu.uh) {
        // Controller ToGame scales the widget first, then MoveCursor adds DS2FrontEndShift.
        if (sx) *sx = menu.ScaleX();
        if (sy) *sy = menu.ScaleY();
        if (layerW) *layerW = menu.w;
        if (layerH) *layerH = menu.h;
        return 1;
    }
    if (sx) *sx = g_active ? g_sx : 1.0f;
    if (sy) *sy = g_active ? g_sy : 1.0f;
    if (layerW) *layerW = g_active ? g_layerW : 0;
    if (layerH) *layerH = g_active ? g_layerH : 0;
    return g_active ? 1 : 0;
}

namespace widescreen::hud {

bool InstallBwPortraitShift();   // portrait.cpp

// The scale the interface is drawn at now, or is about to be drawn at (the world has been entered, its first frame not yet: the pointer
// must not flicker small meanwhile) (1 = none: the front end, or HudScale off); the mouse pointer follows it (cursor.cpp).
float InterfaceScale() { return g_active || g_pending ? g_scale : 1.0f; }
// The game's world-to-screen call of the item labels, unscaled (null while HookLabelProject is not installed: the call site still has it).
void* LabelProjection() { return reinterpret_cast<void*>(g_project); }


void InstallDrawHooks(IDirect3DDevice9* dev);

// The lobby's columns are only patched once; they act on the wide front end alone.
void LobbyColumnsOnce() {
    static bool done = false;
    if (!done) done = true, InstallLobbyColumns(GetModuleHandleA(nullptr));
}

void SetWideMenus(bool on) {
    g_wideMenus = on;
    if (on && !g_vbRecs) g_vbRecs = new VbRec[kMaxVbRecs];
    if (on && g_installed) {   // switched on while the game runs
        LobbyColumnsOnce();
        if (g_device) InstallDrawHooks(g_device);
    }
}

bool Wanted(const ds2::Ini& ini) {
    char v[16];
    ini.String("Display", "HudScale", "auto", v, sizeof(v));
    g_setting = _stricmp(v, "auto") == 0 ? 0.0f : static_cast<float>(std::atof(v));   // not a number: auto
    if (!(g_setting > 0.0f)) g_setting = 0.0f;
    ini.String("Display", "HudFilter", "sharp", v, sizeof(v));
    g_filter = _stricmp(v, "smooth") == 0 ? Filter::Smooth : _stricmp(v, "point") == 0 ? Filter::Point : Filter::Sharp;
    g_radarSetting = ini.Bool("Display", "RadarNative", true);
    ini.String("Display", "RadarFilter", "smooth", v, sizeof(v));
    g_radarSmooth = _stricmp(v, "point") != 0;
    ini.String("Display", "HudRender", "native", v, sizeof(v));   // native by default since 1.5.0 (the TrueType text needs it)
    g_renderSetting = _stricmp(v, "native") == 0;
    g_faceSetting = ini.Bool("HudDev", "HdPortraits", true);
    g_fixedSetting = ini.BoolOrAuto("HudDev", "HdFixedPortraits", g_faceSetting);
    g_modelSetting = ini.Bool("Display", "ModelPortraits", false);   // opt-in: the HD fixed portraits are the default
    g_portraitSetting = ini.Bool("Display", "HdPortraits", true);
    g_hdFeatures = ds2::ReadHd(ini);
    widescreen::hudtext::Wanted(ini);
    widescreen::hudloc::Wanted(ini);
    g_testWindowed = ini.Bool("HudDev", "HudTestWindowed", false);
    g_traceRect = ini.Bool("HudDev", "TraceRect", false);
    ini.String("HudDev", "HudNativeFilter", "hd", v, sizeof(v));
    g_nfilterSetting = _stricmp(v, "linear") == 0 ? NFilter::Linear : _stricmp(v, "point") == 0 ? NFilter::Point
                     : _stricmp(v, "game") == 0 ? NFilter::Game : _stricmp(v, "hd") == 0 ? NFilter::HD : NFilter::Sharp;
    if (g_renderSetting && !g_vbRecs) g_vbRecs = new VbRec[kMaxVbRecs];
    ini.String("HudDev", "HudNativeTextFilter", "game", v, sizeof(v));
    g_ntextSetting = _stricmp(v, "sharp") == 0 ? NFilter::Sharp : _stricmp(v, "point") == 0 ? NFilter::Point
                   : _stricmp(v, "linear") == 0 ? NFilter::Linear : NFilter::Game;
    return !(g_setting > 0.0f && g_setting < 1.001f);   // 1 (or less) = off
}

// Every call of the projection in the game's code except the item labels' own and the players' names (kPlayerNames: the bytes before
// that call, the same in both exes). Both exes have five and one; with another count nothing is changed.
int RedirectProjections(DWORD labelSite, DWORD target) {
    const IMAGE_NT_HEADERS32* nt = ds2::ExeHeaders();
    const IMAGE_SECTION_HEADER* text = IMAGE_FIRST_SECTION(nt);
    const DWORD base = nt->OptionalHeader.ImageBase + text->VirtualAddress;
    const BYTE* code = reinterpret_cast<const BYTE*>(base);
    static constexpr BYTE kPlayerNames[10] = {0x8D, 0x85, 0x34, 0xFF, 0xFF, 0xFF, 0x50, 0x8D, 0x4D, 0x84};
    DWORD sites[5];
    int n = 0, players = 0;
    ds2::ForEachCall(code, text->Misc.VirtualSize, target, [&](DWORD site) {
        if (site == labelSite) return;
        if (site - base >= sizeof(kPlayerNames) && !std::memcmp(reinterpret_cast<const BYTE*>(site) - sizeof(kPlayerNames), kPlayerNames, sizeof(kPlayerNames))) {
            ++players;
            return;
        }
        if (n < 5) sites[n] = site;
        ++n;
    });
    if (players != 1) return -1;
    if (n == 5)
        for (DWORD site : sites) ds2::RedirectCall(site, target, reinterpret_cast<DWORD>(&HookLabelProject), "hud: position of a bar or name at the party");
    return n;
}

// The HUD scale hooks. The world-finished point (ApplyScale, the layer around the radar) and the Present composite are the
// shared hub's (display.cpp registers WorldFinished / BindInterface / Present); call this only when the hub has installed
// them. False = not installed (the callbacks do nothing without the shell hooks).
bool Install() {
    InstallBwPortraitShift();   // Broken World only; the UI shell is about to shrink
    ds2::log().Write("hud: control block @%p (render %d, filter %d)", static_cast<void*>(&g_ctl), g_renderSetting ? 1 : 0, static_cast<int>(g_nfilterSetting));
    struct Site {
        const char* pattern;
        const char* what;
        void* hook;
        void** original;
    } sites[] = {
        {"55 8B EC 83 EC 0C 8B 55 0C 53 8B D9 8B 43 78 8B 4B 7C 57 89 45 F8 8B 45 08 52 89 4D FC 50 8B CB E8",
         "hud: UIShell resize", reinterpret_cast<void*>(HookResize), reinterpret_cast<void**>(&g_resize)},
        {"55 8B EC 83 EC 0C ?? ?? ?? ?? ?? 53 56 8B D9 8B 88 4C 02 00 00 8B 81 C0 06 00 00 8B 10 6A 08 6A 17 50",
         "hud: UIShell::Draw", reinterpret_cast<void*>(HookDraw), reinterpret_cast<void**>(&g_draw)},
        {"55 8B EC 56 8B F1 8B 86 D4 00 00 00 85 C0 75 15 8B 86 D8 00 00 00 85 C0 75 0B FF 86 18 01 00 00 5E 5D C2 08 00",
         "hud: UIShell mouse", reinterpret_cast<void*>(HookMouse), reinterpret_cast<void**>(&g_mouse)},
    };
    DWORD found[3] = {};
    for (int i = 0; i < 3; ++i) {
        found[i] = ds2::FindUnique(sites[i].pattern);
        if (!found[i]) {
            ds2::log().Write("SKIP hud: %s not found, HUD not scaled", sites[i].what);
            return false;
        }
    }
    // "...fadd [..]; fld; fadd st(1); fstp; fstp st(0); call <world to screen>; fld [out+4]; push 0; call __ftol2" in the
    // item label update, identical in both exes.
    DWORD proj = ds2::FindUnique("8D 85 38 FF FF FF 50 D8 45 80 D8 05 ?? ?? ?? ?? D9 45 D8 D8 C1 D9 5D D8 DD D8 E8 ?? ?? ?? ?? D9 85 3C FF FF FF 6A 00 E8");
    if (!proj) ds2::log().Write("SKIP hud: item label projection not found, item labels keep full-screen positions");
    if (proj) {
        DWORD psite = proj + 26, ptarget = psite + 5 + *reinterpret_cast<const LONG*>(psite + 1);
        g_project = reinterpret_cast<Project_t>(ptarget);
        ds2::RedirectCall(psite, ptarget, reinterpret_cast<DWORD>(&HookLabelProject), "hud: item label projection (scaled interface)");
        const int others = RedirectProjections(psite, ptarget);
        ds2::log().Write(others == 5 ? "hud: bars and names at the party follow the interface scale (%d calls)"
                                     : "SKIP hud: %d other projection calls found instead of 5, bars and names at the party keep full-screen positions", others);
    }
    for (int i = 0; i < 3; ++i) {
        const BYTE* code = reinterpret_cast<const BYTE*>(found[i]);
        BYTE expect[6];
        std::memcpy(expect, code, 6);
        *sites[i].original = ds2::Detour(found[i], expect, 6, sites[i].hook, sites[i].what);
        if (!*sites[i].original) {
            ds2::log().Write("SKIP hud: could not hook %s", sites[i].what);
            g_failed = true;
            return false;
        }
    }
    {   // the power bar layout (the function that places power_N with ShiftGroup; Steam v2.3 0x4b1119): 9 bytes of prologue, a stack probe differs in Broken World
        DWORD pb = ds2::FindUnique("55 8B EC 81 EC E8 00 00 00 53 56 57 BE ?? ?? ?? ?? 56 33 DB 53 89 4D E4 8B 0D ?? ?? ?? ?? 56 E8");
        if (!pb) pb = ds2::FindUnique("55 8B EC FF 25 ?? ?? ?? ?? 53 56 57 BE ?? ?? ?? ?? 56 33 DB 53 89 4D E4 8B 0D ?? ?? ?? ?? 56 E8");
        if (pb) {
            BYTE expect[9];
            std::memcpy(expect, reinterpret_cast<const void*>(pb), 9);
            g_powerBar = reinterpret_cast<PowerBar_t>(ds2::Detour(pb, expect, 9, reinterpret_cast<void*>(HookPowerBar), "hud: power bar layout"));
        } else {
            ds2::log().Write("SKIP hud: power bar layout not found, the orbs may keep a stale position after the shrink");
        }
    }
    if (!GetEnvironmentVariableA("DS2_NOREGIONFIX", nullptr, 0)) {   // the region name's place after the shrink (FixLocationMessage); the variable = test only, the unfixed game
        const HMODULE exe = GetModuleHandleA(nullptr);
        g_findWindow = reinterpret_cast<FindWindow_t>(GetProcAddress(exe, "?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0@Z"));
        g_winX = reinterpret_cast<WinInt_t>(GetProcAddress(exe, "?GetPositionX@UIWindow@@QBEHXZ"));
        g_winY = reinterpret_cast<WinInt_t>(GetProcAddress(exe, "?GetPositionY@UIWindow@@QBEHXZ"));
        g_winSetPos = reinterpret_cast<WinSetPos_t>(GetProcAddress(exe, "?SetPosition@UIWindow@@QAEXHH@Z"));
        if (!g_findWindow || !g_winX || !g_winY || !g_winSetPos)
            ds2::log().Write("SKIP hud: region name place - the game's UI functions are not exported, the name may show off-centre after a load");
    }
    if (g_wideMenus) LobbyColumnsOnce();
    if (g_traceRect) InstallRectTrace();
    if (g_renderSetting) widescreen::hudloc::Install();
    if (g_renderSetting && g_faceSetting && (g_nfilterSetting == NFilter::HD || g_nfilterSetting == NFilter::Sharp))
        widescreen::faces::Install();
    if (g_renderSetting) widescreen::hudtext::Install();   // HudText=truetype (spike): the hook is harmless, the atlases are made only when asked for
    g_installed = true;
    return true;
}

// Hub stage WorldFinished (priority 0, before the anti-aliasing): the first frame of the world divides the interface's size.
void WorldFinished(IDirect3DDevice9*) {
    if (g_nativeShell && g_shell && widescreen::InWorldNow()) {
        widescreen::NoteNativeWorld();
        int w = 0, h = 0;
        widescreen::WorldSize(&w, &h);
        HookResize(g_shell, nullptr, w, h);
    }
    ApplyScale();
    if (g_ctl.cmd == 2 && g_active && g_shell) {   // test: lay the power bar out for the full size, then shrink the shell again (what the world load does)
        g_ctl.cmd = 0;
        g_resize(g_shell, nullptr, g_fullW, g_fullH);
        if (g_powerBar && g_powerBarSelf) g_powerBar(g_powerBarSelf);
        g_resize(g_shell, nullptr, g_layerW, g_layerH);
        ds2::log().Write("hud: test: power bar laid out at %dx%d, shell shrunk to %dx%d again", g_fullW, g_fullH, g_layerW, g_layerH);
    } else if (g_ctl.cmd == 3) {
        g_ctl.cmd = 0;
        RelayoutPowerBar("test");
    }
}

// Hub stage BindInterface / UnbindInterface: the radar of the interface pass is drawn into the HUD layer.
bool BindInterface(IDirect3DDevice9*) { return BindLayer(); }

// The radar call of the interface pass (`radar` = the UIRadar, its mode at +4: 0 and 2 are the round corner radar, 3 the
// Tab overlay map, 1 hidden). The corner radar is drawn straight on the back buffer at native resolution (see above); the
// overlay map and anything unexpected keep going through the HUD layer.
bool BindRadar(IDirect3DDevice9* dev, void* radar) {
    if (g_ctl.survey && g_active) {   // the survey frame starts with the radar call (which runs before UIShell::Draw)
        g_ctl.survey = 0;
        g_surveyFrame = true;
        ds2::log().Write("survey: frame begin at the radar call (mode %d), %s, layout %dx%d, scale %.3f", radar ? *reinterpret_cast<const int*>(static_cast<const char*>(radar) + 4) : -1,
                         NativeUI() ? "native" : "layer", g_layerW, g_layerH, g_scale);
    }
    if (NativeUI() && radar && !g_savedTarget) {   // HudRender=native: the whole interface goes straight to the back buffer, the overlay map too
        g_nativeRadar = true;
        g_overlayMap = *reinterpret_cast<const int*>(static_cast<const char*>(radar) + 4) == 3;
        return true;
    }
    if (g_radarSetting && g_active && !g_failed && !g_layerFailed && !g_radarVSFailed && radar && !g_savedTarget) {
        int mode = *reinterpret_cast<const int*>(static_cast<const char*>(radar) + 4);
        if (mode == 0 || mode == 2) {
            g_nativeRadar = true;
            return true;
        }
    }
    return BindInterface(dev);
}

void UnbindInterface() {
    g_nativeRadar = false;
    g_overlayMap = false;
    UnbindLayer();
}

void InstallDrawHooks(IDirect3DDevice9* dev) {
    g_dpHook.Install(dev);
    g_dipHook.Install(dev);
    g_dpupHook.Install(dev);
    g_dipupHook.Install(dev);
    g_clearHook.Install(dev);   // a window's own viewport in native mode (ScaledSubViewport; returns at once outside the interface pass)
}

// The game is about to create its next device (front end <-> world): let go of the layer's textures, surfaces and state block now.
// Every child resource keeps its device alive (Direct3D 9 counts them as references of the device), so releasing them only after
// the new device exists made two devices (and all their driver memory) live at once.
void BeforeCreate() {
    widescreen::faces::Device(nullptr);
    widescreen::hudloc::Release();
    ReleaseLayer();
    ReleaseRadarShaders();   // a vertex shader / declaration also keeps its device alive: in exclusive fullscreen the old device then still holds the display (CreateDevice -> D3DERR_DEVICELOST, the game hangs on leaving the world)
}

void DeviceCreated(IDirect3DDevice9* dev) {
    widescreen::faces::Device(dev);
    widescreen::hudtext::Release();
    widescreen::hudloc::Release();
    ReleaseLayer();
    ReleaseRadarShaders();
    g_device = dev;
    g_rtHook.Install(dev);
    if (g_radarSetting || g_renderSetting || g_wideMenus) InstallDrawHooks(dev);
    g_layerFailed = false;   // a new device may well manage it; the game lays its interface out again for it
}

void BeforeReset() {
    widescreen::hudtext::Release();
    widescreen::hudloc::Release();
    ReleaseLayer();
    ReleaseRadarShaders();
}

// Once per frame (hub Frame stage): put the render-target hook (and the radar's draw hooks) back into the device's current table.
void Revalidate(IDirect3DDevice9* dev) {
    if (!dev || dev != g_device) return;
    if (g_rtHook.Installed()) g_rtHook.Install(dev);
    if ((g_radarSetting || g_renderSetting) && g_dpHook.Installed()) InstallDrawHooks(dev);
    else if (g_dpHook.Installed()) g_dpHook.Install(dev);
}

// From our Present: if the layer was bound this frame, put the back buffer back and draw the layer over it.
// The loading screen is drawn by code of its own straight onto the back buffer, laid out (centred) for the full-size shell:
// a small panel in the middle of a huge black screen. The middle W/N x H/N of it is enlarged N times (nearest neighbour),
// like the rest of the interface; the game's own picture is put back after Present (the loading code draws only what changes).
void ScaleLoadingFrame(IDirect3DDevice9* dev) {
    if (!g_pending || dev != g_device || g_savedTarget || g_failed || g_layerFailed || g_scale <= 1.0f) return;
    IDirect3DSurface9* bb = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return;
    D3DSURFACE_DESC desc{};
    bb->GetDesc(&desc);
    HRESULT hr = desc.MultiSampleType == D3DMULTISAMPLE_NONE ? MakeLayer(dev) : D3DERR_INVALIDCALL;
    if (SUCCEEDED(hr) && !g_loadCopy) hr = dev->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &g_loadCopy, nullptr);
    int areaW = 0, areaH = 0;
    widescreen::GameArea(dev, desc, &areaW, &areaH);
    LONG cx = (areaW - g_layerW) / 2, cy = (areaH - g_layerH) / 2;
    RECT mid{cx, cy, cx + g_layerW, cy + g_layerH}, area{0, 0, areaW, areaH};
    if (SUCCEEDED(hr) && cx >= 0 && cy >= 0) {
        hr = dev->StretchRect(bb, nullptr, g_loadCopy, nullptr, D3DTEXF_POINT);
        if (SUCCEEDED(hr)) hr = dev->StretchRect(bb, &mid, g_layerSurface, nullptr, D3DTEXF_POINT);
        if (SUCCEEDED(hr)) {
            IDirect3DTexture9* tex;
            IDirect3DSurface9* src;
            D3DTEXTUREFILTERTYPE filter;
            Source(dev, &tex, &src, &filter);
            hr = dev->StretchRect(src, nullptr, bb, &area, filter);
        }
        g_loadScaled = SUCCEEDED(hr);
    }
    bb->Release();
}

// The game presents two cleared frames between the menu's last one and the first with the loading picture (both games, single and multiplayer):
// a black flash, or the loading screen's sides around a black middle. They are not presented, the menu stays up for those hundredths of a second.
bool EmptyLoadingFrame(IDirect3DDevice9* dev) {
    static int held = 0;
    const bool drawn = g_draws > 0;
    g_draws = 0;
    int now = 0, pending = 0;   // (not MenuState: that one answers only with NativeMenus=1)
    if (drawn || dev != g_device || !g_dpHook.Installed() || !ds2::d3dhub::impl::ReadWorldState(&now, &pending) || !ds2::d3dhub::impl::ShowsLoadingPicture(now)) {
        held = 0;
        return false;
    }
    return ++held <= 4;   // (never more: a loading screen that stands still is presented as before)
}

void AfterPresent(IDirect3DDevice9* dev) {
    g_draws = 0;   // (not what was drawn around the Present)
    bwbackdrop::Restore(dev);
    widescreen::loadfit::AfterPresent(dev);
    if (!g_loadScaled || !g_loadCopy || dev != g_device) return;
    g_loadScaled = false;
    IDirect3DSurface9* bb = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return;
    dev->StretchRect(g_loadCopy, nullptr, bb, nullptr, D3DTEXF_POINT);
    bb->Release();
}

// The full-layout dims the interface drew this frame, over the two strips beside the 4:3 middle (see NoteQuad).
void DrawSideDims(IDirect3DDevice9* dev, const D3DSURFACE_DESC& desc) {
    const float x0 = static_cast<float>(g_wideDx), x1 = static_cast<float>(g_wideDx + g_wideUiW), W = static_cast<float>(g_layerW),
                H = static_cast<float>(g_layerH);
    if (g_dimCount == 0 || (x0 <= 0 && x1 >= W)) {
        ClearDims();
        return;
    }
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(nullptr);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    D3DVIEWPORT9 vp{0, 0, desc.Width, desc.Height, 0.0f, 1.0f};
    dev->SetViewport(&vp);
    if (SUCCEEDED(dev->BeginScene())) {
        for (int i = 0; i < g_dimCount; ++i) {
            const Dim& m = g_dims[i];
            dev->SetRenderState(D3DRS_SRCBLEND, m.src);
            dev->SetRenderState(D3DRS_DESTBLEND, m.dst);
            dev->SetTexture(0, m.tex);
            const DWORD op = m.tex ? D3DTOP_MODULATE : D3DTOP_SELECTARG2;
            dev->SetTextureStageState(0, D3DTSS_COLOROP, op);
            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, op);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
            const float strips[2][2] = {{0.0f, x0}, {x1, W}};
            for (const auto& sx : strips) {
                if (sx[1] - sx[0] < 1.0f) continue;
                UiVertex q[4] = {{sx[0] - 0.5f, -0.5f, 0, 1, m.color, m.u, m.v},
                                  {sx[1] - 0.5f, -0.5f, 0, 1, m.color, m.u, m.v},
                                  {sx[0] - 0.5f, H - 0.5f, 0, 1, m.color, m.u, m.v},
                                  {sx[1] - 0.5f, H - 0.5f, 0, 1, m.color, m.u, m.v}};
                dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(UiVertex));
            }
        }
        dev->EndScene();
    }
    ClearDims();
}

void BeforePresent(IDirect3DDevice9* dev) {
    g_inUI = false;
    if (g_surveyFrame) {
        g_surveyFrame = false;
        ds2::log().Write("survey: frame end");
    }
    const int state = widescreen::MenuState();
    // (the state changes between a menu's last frame and its Present: that frame, drawn by the wide front end, is still the menu)
    const bool loading = ds2::d3dhub::impl::ShowsLoadingPicture(state) && !g_wideOn;
    if (!loading) bwbackdrop::EndLoading();
    const bool bw = ds2::ExeKind() == ds2::Exe::BrokenWorld;
    if (!loading || dev != g_device || (!g_nativeShell && !g_pending) || widescreen::loadfit::PanelOnly() ||
        !bwbackdrop::Loading(dev, bw ? 1024 : 800, bw ? 768 : 600, g_nativeShell)) {
        // [Display] LoadingFit: any HudScale (the panel is the game's 800x600 in the middle either way, in the corner on the wide front end's device)
        if (!(dev == g_device && !g_wideOn && !g_savedTarget && !widescreen::MenuDevice(dev) && widescreen::loadfit::BeforePresent(dev, bw, g_nativeShell))) ScaleLoadingFrame(dev);   // (BeforePresent checks the loading state itself)
    }
    if (g_relayout && g_active && g_shell) {   // the layer failed: full-size interface, unscaled mouse
        ds2::log().Detail("hud: interface back to %dx%d", g_fullW, g_fullH);
        g_active = false;
        g_relayout = false;
        g_resize(g_shell, nullptr, g_fullW, g_fullH);
    }
    if (dev != g_device || !g_used) {
        g_wideOn = false;
        ClearDims();
        return;
    }
    UnbindLayer();        // also resets the viewport to the whole back buffer...
    g_state->Capture();    // ...which is what the restored state keeps
    g_used = false;
    IDirect3DSurface9* target = nullptr;
    if (FAILED(dev->GetRenderTarget(0, &target))) return;
    D3DSURFACE_DESC desc{};
    target->GetDesc(&desc);
    target->Release();
    float w = static_cast<float>(g_dstW), h = static_cast<float>(g_dstH);
    IDirect3DTexture9* tex;
    IDirect3DSurface9* src;
    D3DTEXTUREFILTERTYPE filter;
    LayerVertex quad[4];
    const bool wide = g_wideOn;
    g_wideOn = false;
    if (wide) {   // the wide front end: the layer's left 4:3 part into the middle of the picture, pixel for pixel
        DrawSideDims(dev, desc);
        tex = g_layer;
        filter = D3DTEXF_POINT;
        float x0 = static_cast<float>(g_wideDx), x1 = static_cast<float>(g_wideDx + g_wideUiW), hh = static_cast<float>(g_layerH);
        float u1 = static_cast<float>(g_wideUiW) / static_cast<float>(g_layerW);
        quad[0] = {x0 - 0.5f, -0.5f, 0, 1, 0, 0};
        quad[1] = {x1 - 0.5f, -0.5f, 0, 1, u1, 0};
        quad[2] = {x0 - 0.5f, hh - 0.5f, 0, 1, 0, 1};
        quad[3] = {x1 - 0.5f, hh - 0.5f, 0, 1, u1, 1};
    } else {
        Source(dev, &tex, &src, &filter);   // (a StretchRect: outside the state block, before the scene)
        quad[0] = {-0.5f, -0.5f, 0, 1, 0, 0};
        quad[1] = {w - 0.5f, -0.5f, 0, 1, 1, 0};
        quad[2] = {-0.5f, h - 0.5f, 0, 1, 0, 1};
        quad[3] = {w - 0.5f, h - 0.5f, 0, 1, 1, 1};
    }
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(nullptr);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    dev->SetTexture(0, tex);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, filter);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, filter);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    D3DVIEWPORT9 vp{0, 0, desc.Width, desc.Height, 0.0f, 1.0f};
    dev->SetViewport(&vp);
    if (SUCCEEDED(dev->BeginScene())) {
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(LayerVertex));
        dev->EndScene();
    }
    g_state->Apply();
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
}

// A setting changed while the game runs (DS2ApplyLiveSetting in camera.cpp). HudFilter is read each time the interface is composited
// and RadarFilter at each radar draw, so a new value is just stored. -1 = the interface hooks are not installed (Mode=off / window, or
// HudScale off and the wide menus off at start-up): a restart is needed.
int ApplyLive(const char* key, const char* value) {
    // The next rows only store a value while the interface hooks are not installed: nothing they change is drawn then, and Install() reads them.
    if (!_stricmp(key, "ModelPortraits")) {
        // Read at every portrait draw. The fixed and the 3D picture hang on the game's texture under separate keys, so nothing has to be dropped.
        g_modelSetting = std::atoi(value) != 0;
        ds2::log().Write("hud: ModelPortraits changed live to %d", g_modelSetting ? 1 : 0);
        return 1;
    }
    if (!_stricmp(key, "HdPortraits") || !_stricmp(key, "HdFeatures")) {   // read at every portrait draw too; the hero's 256-square picture is made either way
        if (!_stricmp(key, "HdPortraits")) g_portraitSetting = std::atoi(value) != 0;
        else g_hdFeatures = ds2::ParseHd(value);
        ds2::log().Write("hud: %s changed live to %s: HD portraits %s", key, value, HdPortraitsOn() ? "on" : "off");
        return 1;
    }
    if (!_stricmp(key, "RadarNative")) {
        g_radarSetting = std::atoi(value) != 0;
        if (g_radarSetting && g_installed && g_device) InstallDrawHooks(g_device);
        ds2::log().Write("hud: RadarNative changed live to %d", g_radarSetting ? 1 : 0);
        return 1;
    }
    if (!_stricmp(key, "HudRender")) {
        g_renderSetting = _stricmp(value, "native") == 0;
        if (g_renderSetting && !g_vbRecs) g_vbRecs = new VbRec[kMaxVbRecs];
        if (g_installed && g_renderSetting) {
            widescreen::hudloc::Install();
            if (g_faceSetting && (g_nfilterSetting == NFilter::HD || g_nfilterSetting == NFilter::Sharp)) widescreen::faces::Install();
            widescreen::hudtext::Install();
            if (g_device) InstallDrawHooks(g_device);
        } else if (!g_renderSetting) {   // their pictures are only used by native draws
            widescreen::hudtext::Release();
            widescreen::hudloc::Release();
        }
        ds2::log().Write("hud: HudRender changed live to %s", value);
        return 1;
    }
    if (!_stricmp(key, "HudText")) {
        widescreen::hudtext::SetSource(value);
        ds2::log().Write("hud: HudText changed live to %s", value);
        return 1;
    }
    if (!_stricmp(key, "HudTextLocalized")) {
        const bool ok = widescreen::hudloc::SetSampling(value, g_installed && g_renderSetting);
        ds2::log().Write("hud: HudTextLocalized changed live to %s%s", value, ok ? "" : " (the HD text hooks did not install)");
        return ok ? 1 : -1;
    }
    if (!_stricmp(key, "LoadingFit") || !_stricmp(key, "LoadingFilter")) return widescreen::loadfit::ApplyLive(key, value);
    if (!_stricmp(key, "HudFilter")) {
        if (!g_installed) return -1;
        g_filter = _stricmp(value, "smooth") == 0 ? Filter::Smooth : _stricmp(value, "point") == 0 ? Filter::Point : Filter::Sharp;
        ds2::log().Write("hud: HudFilter changed live to %s", value);
        return 1;
    }
    if (!_stricmp(key, "HudScale")) {
        // Class C (live-settings audit, section 8): the world's interface is laid out at a divided size and drawn into a layer. A new
        // scale puts the shell back at the world's full size, drops the layer and sets the division up again exactly as the world entry
        // does (Layout + pending): ApplyScale shrinks the shell at the next world-finished point, before the interface is drawn.
        if (!g_installed || g_failed) return -1;
        float v = _stricmp(value, "auto") == 0 ? 0.0f : static_cast<float>(std::atof(value));
        if (!(v > 0.0f)) v = 0.0f;
        const bool inWorld = widescreen::InWorldNow() && g_shell;
        if (!inWorld) {   // the front end (or no shell yet): the world's entry reads it
            g_setting = v;
            ds2::log().Write("hud: HudScale changed to %s (the world takes it when it is entered)", value);
            return 1;
        }
        if (!(widescreen::Borderless() || g_testWindowed)) return -1;
        int mw = 0, mh = 0;
        widescreen::WorldSize(&mw, &mh);
        const float old = g_setting;
        g_setting = v;
        const float n = ScaleFor(mh);
        if (n > 1.0f && (g_layerFailed || mw <= 0 || mh <= 0)) { g_setting = old; return -1; }
        if (g_active || g_pending) g_resize(g_shell, nullptr, mw, mh);   // the full size again
        ReleaseLayer();
        g_active = false;
        g_pending = false;
        g_relayout = false;
        if (n > 1.0f) {
            Layout(mw, mh, n);
            g_pending = true;
        } else {
            g_scale = 1.0f;
            g_sx = g_sy = 1.0f;
            g_whole = true;
        }
        ds2::log().Write("hud: HudScale changed live to %s: world %dx%d, scale %.3f", value, mw, mh, n);
        return 1;
    }
    if (!_stricmp(key, "RadarFilter")) {
        if (!g_installed || !(g_radarSetting || g_renderSetting)) return -1;
        g_radarSmooth = _stricmp(value, "point") != 0;
        ds2::log().Write("hud: RadarFilter changed live to %s", value);
        return 1;
    }
    return 0;
}

// The interface laid out again with the setting in force (the live Resolution apply refused its Reset and went back to the old size: the
// game made a new device on the way and the world's interface came back undivided - measured 2026-12-05, docs/handoff/live-settings-audit.md).
int RefreshLive() {
    char v[24];
    if (g_setting > 0.0f) _snprintf_s(v, sizeof(v), _TRUNCATE, "%g", static_cast<double>(g_setting));
    else strcpy_s(v, "auto");
    return ApplyLive("HudScale", v);
}

}  // namespace widescreen::hud
