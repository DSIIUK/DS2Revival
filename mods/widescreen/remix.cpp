// RTX Remix support ([Display] Renderer=remix/auto, display.cpp RemixProfile). docs/graphics/rtx-remix.md
//
// Sky ([Display] RemixSky=on, default with the Remix profile): DS2 draws no sky. Remix builds the sky that lights
// the scene (misses of indirect rays) only from draw calls it classifies as sky, and clears that sky to the
// game's last colour clear when such a draw arrives (dxvk-remix RtxContext::clearRenderTarget / sky rasterise).
// With no sky draw the sky stays black, so everything not hit by the single fallback light is black.
// Right after each colour clear of the back buffer, one small untextured triangle in the clear colour is drawn with
// a viewport depth range of [1, 1] and the game's own transforms; Remix classifies draws with viewport MinZ >=
// rtx.skyMinZThreshold (1.0 by default) as sky, and its sky clear uses the colour of the clear just before. (Drawn
// at the end of the frame instead, the sky stayed black: measured.) The game clears to its mood's fog colour, so
// the sky - and the ambient light - follows the mood. Remix rasterises sky draws into its sky only.
#include "../common/patch.h"
#include "../common/vtable_hook.h"
#include <d3d9.h>
#include <cstdio>
#include <cstring>

namespace {

bool g_sky = false;
bool g_skipOffscreen = false;
bool g_wanted = false, g_clearHooked = false, g_offHooked = false;   // Wanted() ran (Remix profile); which hooks were put on the device at start-up
bool g_offscreen = false;   // render target 0 is not the back buffer (render thread only)
unsigned g_skipped = 0;

// Off-screen passes ([Display] RemixSkipOffscreen=on, default with the Remix profile): DS2 starts each world frame
// by drawing character silhouettes (stage 0 = texture factor colour, alpha-tested) into a 512x512 render-target
// texture from the light's point of view - its projected shadows. dxvk-remix takes the first perspective draw of a
// frame as the main camera (CameraManager::processCameraData, camera.update once per frame), so the path-traced
// view was the shadow projector's. Remix computes shadows itself, so these draws are dropped while a render
// target other than the back buffer is bound (measured with ds2dev "drawstates": the first 4-5 draws of a frame).
using SetRenderTarget_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
using DrawPrimitive_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
using DrawIndexedPrimitive_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
using DrawPrimitiveUP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
using DrawIndexedPrimitiveUP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*,
                                                             D3DFORMAT, const void*, UINT);
HRESULT STDMETHODCALLTYPE HookSetRenderTarget(IDirect3DDevice9* dev, DWORD index, IDirect3DSurface9* s);
HRESULT STDMETHODCALLTYPE HookDP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT start, UINT count);
HRESULT STDMETHODCALLTYPE HookDIP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIndex, UINT verts, UINT start,
                                  UINT count);
HRESULT STDMETHODCALLTYPE HookDPUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT count, const void* data, UINT stride);
HRESULT STDMETHODCALLTYPE HookDIPUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT minIndex, UINT verts, UINT count,
                                    const void* idx, D3DFORMAT fmt, const void* data, UINT stride);
ds2::VtableHook g_setRtHook(37, reinterpret_cast<void*>(HookSetRenderTarget));
ds2::VtableHook g_dpHook(81, reinterpret_cast<void*>(HookDP));
ds2::VtableHook g_dipHook(82, reinterpret_cast<void*>(HookDIP));
ds2::VtableHook g_dpupHook(83, reinterpret_cast<void*>(HookDPUP));
ds2::VtableHook g_dipupHook(84, reinterpret_cast<void*>(HookDIPUP));

// Cursor ([Display] RemixCursor=on, default with the Remix profile): DS2 shows its mouse cursor with the D3D9 hardware cursor
// (sub_5199e0: SetCursorProperties(hotspot, 32x32 surface) + ShowCursor(TRUE)). Under Remix the bridge forwards both calls to its
// 64-bit server, where dxvk's D3D9Cursor builds an HCURSOR and calls Win32 SetCursor - in the server process, which does not own the
// game window, so no cursor is shown (measured on the RTX test PC: GetCursorInfo over the game window = not showing, hCursor 0;
// without Remix: showing). cursor.cpp (the pointer's size, [Display] CursorScale, every Mode) builds the cursor in the game process
// instead - from the surface read back on the client, the Windows arrow if that fails - and sets it on WM_SETCURSOR and whenever the
// game shows or hides it. Here: only the on/off switch.
bool g_cursorFix = false;

bool IsBackBuffer(IDirect3DDevice9* dev, IDirect3DSurface9* s) {
    IDirect3DSurface9* bb = nullptr;
    bool same = SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb == s;
    if (bb) bb->Release();
    return same;
}

HRESULT STDMETHODCALLTYPE HookSetRenderTarget(IDirect3DDevice9* dev, DWORD index, IDirect3DSurface9* s) {
    HRESULT hr = g_setRtHook.Original<SetRenderTarget_t>(dev)(dev, index, s);
    if (index == 0 && SUCCEEDED(hr)) g_offscreen = s && !IsBackBuffer(dev, s);
    return hr;
}

bool Skip() {
    if (!g_offscreen) return false;
    if (++g_skipped == 1) ds2::log().Detail("remix: dropping draws into off-screen render targets (RemixSkipOffscreen)");
    return true;
}

HRESULT STDMETHODCALLTYPE HookDP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT start, UINT count) {
    return Skip() ? D3D_OK : g_dpHook.Original<DrawPrimitive_t>(dev)(dev, t, start, count);
}
HRESULT STDMETHODCALLTYPE HookDIP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIndex, UINT verts, UINT start,
                                  UINT count) {
    return Skip() ? D3D_OK : g_dipHook.Original<DrawIndexedPrimitive_t>(dev)(dev, t, base, minIndex, verts, start, count);
}
HRESULT STDMETHODCALLTYPE HookDPUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT count, const void* data, UINT stride) {
    return Skip() ? D3D_OK : g_dpupHook.Original<DrawPrimitiveUP_t>(dev)(dev, t, count, data, stride);
}
HRESULT STDMETHODCALLTYPE HookDIPUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT minIndex, UINT verts, UINT count,
                                    const void* idx, D3DFORMAT fmt, const void* data, UINT stride) {
    return Skip() ? D3D_OK
                  : g_dipupHook.Original<DrawIndexedPrimitiveUP_t>(dev)(dev, t, minIndex, verts, count, idx, fmt, data, stride);
}
using Clear_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
HRESULT STDMETHODCALLTYPE HookClear(IDirect3DDevice9* dev, DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR color,
                                    float z, DWORD stencil);
ds2::VtableHook g_clearHook(43, reinterpret_cast<void*>(HookClear));   // IDirect3DDevice9::Clear
bool g_logged = false;

bool OnBackBuffer(IDirect3DDevice9* dev) {
    IDirect3DSurface9 *rt = nullptr, *bb = nullptr;
    bool same = false;
    if (SUCCEEDED(dev->GetRenderTarget(0, &rt)) && SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)))
        same = rt == bb;
    if (rt) rt->Release();
    if (bb) bb->Release();
    return same;
}

void DrawSkyTrigger(IDirect3DDevice9* dev, D3DCOLOR color) {
    IDirect3DStateBlock9* sb = nullptr;
    if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return;
    D3DVIEWPORT9 vp{};
    dev->GetViewport(&vp);
    D3DVIEWPORT9 sky = vp;
    sky.MinZ = sky.MaxZ = 1.0f;
    dev->SetViewport(&sky);
    // The game's own transforms stay (the triangle is classified as sky, so its camera is the sky camera).
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(nullptr);
    dev->SetTexture(0, nullptr);
    dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    struct V {
        float x, y, z;
        D3DCOLOR c;
    } tri[3] = {{-1.0f, -1.0f, 100.0f, color | 0xFF000000}, {0.0f, 1.0f, 100.0f, color | 0xFF000000},
                {1.0f, -1.0f, 100.0f, color | 0xFF000000}};
    HRESULT hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(V));
    sb->Apply();
    sb->Release();
    if (!g_logged) {
        ds2::log().Detail("remix: sky from the clear colour %08lX (draw 0x%08lX)", static_cast<unsigned long>(color),
                         static_cast<unsigned long>(hr));
        g_logged = true;
    }
}

// Menu light ([Display] RemixMenuLight=r,g,b; "off" disables): DS2 sets no Direct3D lights, so Remix lights every
// scene with its fallback sun (LightManager: fallbackLightMode NoLightsPresent). The front end's 3D background is a
// dark-red, fogged camp whose mood is baked into vertex colours; under the sun it was ~6x brighter than in raster
// (docs/graphics/rtx-remix.md). On the front-end device only (back buffer <= 1024x768: DS2 800x600, Broken World
// 1024x768) a dim directional light is set with every colour clear, so Remix uses it instead of the sun there; the
// world device keeps the sun. Raster output is unchanged: DS2 draws with D3DRS_LIGHTING off.
bool g_menuLight = false;
D3DLIGHT9 g_light{};
IDirect3DDevice9* g_frontEnd = nullptr;
bool g_menuLightLogged = false;

void SetMenuLight(IDirect3DDevice9* dev) {
    dev->SetLight(0, &g_light);   // re-set every clear: marks Remix's light state dirty each frame
    dev->LightEnable(0, TRUE);
    if (!g_menuLightLogged) {
        g_menuLightLogged = true;
        ds2::log().Detail("remix: front-end light %.2f %.2f %.2f (RemixMenuLight)", g_light.Diffuse.r, g_light.Diffuse.g,
                         g_light.Diffuse.b);
    }
}

HRESULT STDMETHODCALLTYPE HookClear(IDirect3DDevice9* dev, DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR color,
                                    float z, DWORD stencil) {
    HRESULT hr = g_clearHook.Original<Clear_t>(dev)(dev, count, rects, flags, color, z, stencil);
    if (g_menuLight && dev == g_frontEnd && SUCCEEDED(hr) && (flags & D3DCLEAR_TARGET)) SetMenuLight(dev);
    if (g_sky && SUCCEEDED(hr) && (flags & D3DCLEAR_TARGET) && OnBackBuffer(dev)) DrawSkyTrigger(dev, color);
    return hr;
}

}  // namespace

namespace widescreen::remix {

// Called with the Remix profile active; true if a device hook is needed.
bool Wanted(const ds2::Ini& ini) {
    g_sky = ini.Bool("Graphics", "RemixSky", true, "Display");
    g_skipOffscreen = ini.Bool("Graphics", "RemixSkipOffscreen", true, "Display");
    g_cursorFix = ini.Bool("Graphics", "RemixCursor", true, "Display");
    char ml[64];
    ini.String("Graphics", "RemixMenuLight", "0.10,0.022,0.013", ml, sizeof(ml), "Display");
    float r = 0, g = 0, b = 0;
    g_menuLight = _stricmp(ml, "off") != 0 && sscanf_s(ml, "%f,%f,%f", &r, &g, &b) == 3;
    if (g_menuLight) {
        g_light.Type = D3DLIGHT_DIRECTIONAL;
        g_light.Diffuse = {r, g, b, 1.0f};
        g_light.Direction = {0.3f, -1.0f, 0.5f};   // from above, slightly from the front
    }
    g_wanted = true;
    g_clearHooked = g_sky || g_menuLight;
    g_offHooked = g_skipOffscreen;
    ds2::log().Write("remix: RemixSky=%d RemixSkipOffscreen=%d RemixCursor=%d RemixMenuLight=%s", g_sky ? 1 : 0,
                     g_skipOffscreen ? 1 : 0, g_cursorFix ? 1 : 0, g_menuLight ? ml : "off");
    return g_sky || g_skipOffscreen || g_menuLight;
}

// [Graphics] RemixSky / RemixSkipOffscreen changed while the game runs (DS2ApplyLiveSetting in camera.cpp): the bools are read by the draw
// hooks. Switching one ON needs its hook, which was put on the device only when it was on at start-up (-1); switching OFF is always live.
// Not tested in game: the Remix profile is not run on the AMD PC.
int ApplyLive(const char* key, const char* value) {
    const bool sky = _stricmp(key, "RemixSky") == 0, off = _stricmp(key, "RemixSkipOffscreen") == 0;
    if (!sky && !off) return 0;
    if (!g_wanted) return -1;   // the Remix profile is not active in this run
    const bool on = std::atoi(value) != 0;
    if (on && (sky ? !g_clearHooked : !g_offHooked)) return -1;
    (sky ? g_sky : g_skipOffscreen) = on;
    ds2::log().Write("remix: %s changed live to %d", key, on ? 1 : 0);
    return 1;
}

// [Display] RemixCursor: the Windows cursor of cursor.cpp is wanted with the Remix profile.
bool CursorFix() { return g_cursorFix; }

void DeviceCreated(IDirect3DDevice9* dev, UINT width, UINT height) {
    if (!dev) return;
    g_offscreen = false;
    g_frontEnd = (width <= 1024 && height <= 768) ? dev : nullptr;
    if (g_sky || g_menuLight) g_clearHook.Install(dev);
    if (g_skipOffscreen) {
        g_setRtHook.Install(dev);
        g_dpHook.Install(dev);
        g_dipHook.Install(dev);
        g_dpupHook.Install(dev);
        g_dipupHook.Install(dev);
    }
}

}  // namespace widescreen::remix
