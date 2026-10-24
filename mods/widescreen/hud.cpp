// HUD scale ([Display] HudScale): the in-game interface is laid out 1:1 in screen pixels (anchors are pixel
// offsets from the screen edges), so on a 1440p or 4K monitor it is tiny. With HudScale=N (auto: monitor height
// / 720, rounded down; 1 = off) in the borderless world:
//   - UIShell resize (sub_73d500 / BW sub_741e50, thiscall(width, height); stores +0x78/+0x7c and re-anchors every
//     window) is told the screen is W/N x H/N, so the HUD lays itself out for a smaller screen;
//   - a transparent W/N x H/N "HUD layer" texture becomes render target 0 (cleared on first use in a frame,
//     separate alpha blending: alpha accumulates as coverage, colour as premultiplied colour) for the parts of
//     the interface pass (sub_4783cf / BW sub_480348, after the 3D world) that are laid out by the UI shell: the
//     radar (its first call, +0x19) and UIShell::Draw (sub_7481c0 / BW sub_74cae0) up to Present. The names
//     and health bars above heads, drawn in between from the 3D view, stay on the back buffer at full size;
//   - our Present (display.cpp) composites that layer over the back buffer N times larger, nearest-neighbour
//     (crisp pixels, no smoothing), blended "one, inverse source alpha";
//   - UIShell mouse moves (sub_745000 / BW sub_749950, thiscall(x, y): position at +0x90/+0x94 and the UI's hit
//     testing) get the position divided by N. World picking does not go through the UI shell.
// The 3D view does not depend on the UI shell's size (tested: re-laying the UI out leaves the camera alone). The
// hardware cursor and the names/health bars above heads stay at their native size.
#include "../common/patch.h"
#include <d3d9.h>
#include <cstdlib>
#include <cstring>

namespace widescreen {
void MonitorSize(int* w, int* h);
bool Borderless();
}
namespace widescreen::post {
void WorldDone(IDirect3DDevice9* dev);
}

namespace {

int g_setting = 0;        // 0 = auto
int g_scale = 1;          // N in use while the HUD is scaled
bool g_active = false;    // the UI shell currently has the divided size
int g_layerW = 0, g_layerH = 0;

IDirect3DDevice9* g_device = nullptr;
IDirect3DTexture9* g_layer = nullptr;
IDirect3DSurface9* g_layerSurface = nullptr;
IDirect3DStateBlock9* g_state = nullptr;
IDirect3DSurface9* g_savedTarget = nullptr;   // non-null while the layer is bound
bool g_used = false;                          // the layer was cleared and drawn into this frame
bool g_failed = false;                        // hooks missing: never scale
bool g_layerFailed = false;                   // the layer could not be made on this device
bool g_relayout = false;                      // ...and the interface still has the divided size: undo at Present
void* g_shell = nullptr;                      // the UI shell last resized

void ReleaseLayer() {
    if (g_savedTarget) g_savedTarget->Release(), g_savedTarget = nullptr;
    if (g_layerSurface) g_layerSurface->Release(), g_layerSurface = nullptr;
    if (g_layer) g_layer->Release(), g_layer = nullptr;
    if (g_state) g_state->Release(), g_state = nullptr;
    g_used = false;
}

int ScaleFor(int monH) {
    if (g_setting >= 1) return g_setting;
    int n = monH / 720;
    return n < 1 ? 1 : n;
}

// ---- UIShell resize -----------------------------------------------------------------------------
using Resize_t = void(__fastcall*)(void* shell, void* edx, int w, int h);
Resize_t g_resize;

void __fastcall HookResize(void* shell, void* edx, int w, int h) {
    int mw = 0, mh = 0;
    widescreen::MonitorSize(&mw, &mh);
    int n = ScaleFor(mh);
    bool world = widescreen::Borderless() && w == mw && h == mh && n > 1 && !g_failed && !g_layerFailed;
    if (world != g_active || (world && n != g_scale))
        ds2::log().Write(world ? "hud: interface laid out for %dx%d, drawn x%d" : "hud: interface at %dx%d (not scaled)",
                         world ? w / n : w, world ? h / n : h, n);
    g_active = world;
    g_shell = shell;
    g_relayout = false;
    if (world) {
        g_scale = n;
        g_layerW = w / n;
        g_layerH = h / n;
        w = g_layerW;
        h = g_layerH;
    }
    g_resize(shell, edx, w, h);
}

// ---- UIShell mouse -------------------------------------------------------------------------------
using Mouse_t = void(__fastcall*)(void* shell, void* edx, int x, int y);
Mouse_t g_mouse;

void __fastcall HookMouse(void* shell, void* edx, int x, int y) {
    if (g_active) {
        x /= g_scale;
        y /= g_scale;
    }
    g_mouse(shell, edx, x, y);
}

// ---- UIShell::Draw: bind the HUD layer -------------------------------------------------------------
using Draw_t = void(__fastcall*)(void* shell, void* edx);
Draw_t g_draw;

bool BindLayer() {
    IDirect3DDevice9* dev = g_device;
    if (!g_active || g_failed || g_layerFailed || !dev || g_savedTarget) return g_savedTarget != nullptr;
    HRESULT hr = S_OK;
    if (!g_layer) {
        hr = dev->CreateTexture(g_layerW, g_layerH, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_layer, nullptr);
        if (SUCCEEDED(hr)) hr = g_layer->GetSurfaceLevel(0, &g_layerSurface);
        if (SUCCEEDED(hr)) hr = dev->CreateStateBlock(D3DSBT_ALL, &g_state);
        if (SUCCEEDED(hr)) ds2::log().Write("hud: %dx%d layer, composited x%d", g_layerW, g_layerH, g_scale);
    }
    if (SUCCEEDED(hr)) hr = dev->GetRenderTarget(0, &g_savedTarget);
    if (SUCCEEDED(hr)) {   // the layer is single-sampled: it cannot share a multisampled device's depth buffer
        D3DSURFACE_DESC desc{};
        g_savedTarget->GetDesc(&desc);
        if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) hr = D3DERR_INVALIDCALL;
    }
    if (SUCCEEDED(hr)) hr = dev->SetRenderTarget(0, g_layerSurface);
    if (SUCCEEDED(hr) && !g_used) hr = dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0x00000000, 1.0f, 0);
    if (FAILED(hr)) {
        ds2::log().Write("hud: layer failed (0x%08lX), HUD scaling off", static_cast<unsigned long>(hr));
        if (g_savedTarget) dev->SetRenderTarget(0, g_savedTarget);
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
    g_device->SetRenderTarget(0, g_savedTarget);
    g_savedTarget->Release();
    g_savedTarget = nullptr;
    g_device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
}

void __fastcall HookDraw(void* shell, void* edx) {
    BindLayer();   // stays bound until Present
    g_draw(shell, edx);
}

// The interface pass draws the radar first (positioned by its UI window), then the names and health bars above
// heads (from the 3D view), then UIShell::Draw.
Draw_t g_radar;

void __fastcall HookRadar(void* self, void* edx) {
    widescreen::post::WorldDone(g_device);   // the 3D world is finished here: anti-aliasing (post.cpp)
    bool bound = BindLayer();
    g_radar(self, edx);
    if (bound) UnbindLayer();
}

struct LayerVertex {
    float x, y, z, rhw, u, v;
};

}  // namespace

namespace widescreen::hud {

bool Wanted(const ds2::Ini& ini) {
    char v[16];
    ini.String("Display", "HudScale", "auto", v, sizeof(v));
    g_setting = _stricmp(v, "auto") == 0 ? 0 : std::atoi(v);
    return g_setting != 1;
}

// hud: the HUD scale hooks; post: only the "3D world finished" point for post-processing.
void Install(bool hud, bool post) {
    if (!hud && !post) return;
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
    for (int i = 0; hud && i < 3; ++i) {
        found[i] = ds2::FindUnique(sites[i].pattern);
        if (!found[i]) {
            ds2::log().Write("SKIP hud: %s not found, HUD not scaled", sites[i].what);
            return;
        }
    }
    // "mov ecx,[esi+0x4c]; call <radar>" at +0x19 of the interface pass.
    DWORD pass = ds2::FindUnique("A1 ?? ?? ?? ?? 83 78 1C 2C 56 8B F1 74 ?? 8B 4E 3C E8 ?? ?? ?? ?? 8B 4E 4C E8 ?? ?? ?? ?? A1");
    if (!pass) {
        ds2::log().Write("SKIP hud: interface pass not found, HUD not scaled");
        return;
    }
    DWORD site = pass + 0x19, target = site + 5 + *reinterpret_cast<const LONG*>(site + 1);
    g_radar = reinterpret_cast<Draw_t>(target);
    if (!ds2::RedirectCall(site, target, reinterpret_cast<DWORD>(&HookRadar), "hud: interface pass (radar layer, post-processing point)")) return;
    for (int i = 0; hud && i < 3; ++i) {
        const BYTE* code = reinterpret_cast<const BYTE*>(found[i]);
        BYTE expect[6];
        std::memcpy(expect, code, 6);
        *sites[i].original = ds2::Detour(found[i], expect, 6, sites[i].hook, sites[i].what);
        if (!*sites[i].original) {
            ds2::log().Write("SKIP hud: could not hook %s", sites[i].what);
            g_failed = true;
            return;
        }
    }
}

void DeviceCreated(IDirect3DDevice9* dev) {
    ReleaseLayer();
    g_device = dev;
    g_layerFailed = false;   // a new device may well manage it; the game lays its interface out again for it
}

void BeforeReset() { ReleaseLayer(); }

// From our Present: if the layer was bound this frame, put the back buffer back and draw the layer over it.
void BeforePresent(IDirect3DDevice9* dev) {
    if (g_relayout && g_active && g_shell) {   // the layer failed: full-size interface, unscaled mouse
        ds2::log().Write("hud: interface back to %dx%d", g_layerW * g_scale, g_layerH * g_scale);
        g_active = false;
        g_relayout = false;
        g_resize(g_shell, nullptr, g_layerW * g_scale, g_layerH * g_scale);
    }
    if (dev != g_device || !g_used) return;
    UnbindLayer();         // also resets the viewport to the whole back buffer...
    g_state->Capture();    // ...which is what the restored state keeps
    g_used = false;
    IDirect3DSurface9* target = nullptr;
    if (FAILED(dev->GetRenderTarget(0, &target))) return;
    D3DSURFACE_DESC desc{};
    target->GetDesc(&desc);
    target->Release();
    float w = static_cast<float>(g_layerW * g_scale), h = static_cast<float>(g_layerH * g_scale);
    LayerVertex quad[4] = {{-0.5f, -0.5f, 0, 1, 0, 0}, {w - 0.5f, -0.5f, 0, 1, 1, 0}, {-0.5f, h - 0.5f, 0, 1, 0, 1},
                           {w - 0.5f, h - 0.5f, 0, 1, 1, 1}};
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
    dev->SetTexture(0, g_layer);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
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

}  // namespace widescreen::hud
