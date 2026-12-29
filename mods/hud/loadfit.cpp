// [Display] LoadingFit (prototype, off by default): the loading screen at the screen's size.
//
// The game draws its loading picture with code of its own, straight onto the back buffer: a fixed 800x600 panel (Dungeon Siege II) in the
// middle of whatever the window is, black around it. HudScale already enlarges it by a whole number (hud.cpp ScaleLoadingFrame), which at 1440p
// and 2160p leaves 83% of the screen's height. This module draws that same panel as large as the screen's height allows, in the middle:
//   LoadingFit=black   the picture on black (the panel's own edges fade to dark already)
//   LoadingFit=blur    the picture on a dark, strongly blurred, mirrored copy of itself (added over the picture's edge band, fading inwards, so the panel's dark
//                      edges let the background through and no seam shows)
//   LoadingFit=wall    the picture with the wall behind it continued to both sides of the screen (mods/menus/loadwall.h); black where that cannot be drawn
//   LoadingFit=off     the game's own panel, or the wall when the HD pack's dragons are on ([Display] LoadingDragons)
//   LoadingFilter      lanczos (default: windowed sinc, 6x6 taps, a ps_3_0 shader), bilinear, point (hard pixels)
// Everything is made at run time from the picture the game has just drawn in the player's own session: no game art is stored or shipped, and an
// enlargement adds no detail, it only avoids blocks and blur (docs/handoff/sprint2-loading-screen.md compares this with re-drawing the
// picture at 4K, outpainting it, and plain centring).
#include "../common/patch.h"
#include "../common/d3dhub.h"
#include "shaders/radar_shaders.h"
#include <d3d9.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace widescreen {
void GameArea(IDirect3DDevice9* dev, const D3DSURFACE_DESC& backBuffer, int* w, int* h);   // display.cpp: the part of the back buffer the game draws in
}
namespace widescreen::bwbackdrop {
bool LoadingWall(IDirect3DDevice9* d);   // bwbackdrop.cpp
bool DragonsOn();                        // the HD pack's dragons belong on that wall
}

namespace widescreen::loadfit {

namespace {

enum class Fit { Off, Black, Blur, Wall };
Fit ParseFit(const char* v) { return !_stricmp(v, "black") ? Fit::Black : !_stricmp(v, "blur") ? Fit::Blur : !_stricmp(v, "wall") ? Fit::Wall : Fit::Off; }
enum class Filt { Lanczos, Bilinear, Point };
Fit g_fit = Fit::Off;
Filt g_filt = Filt::Lanczos;

struct Vtx {
    float x, y, z, rhw;
    DWORD color;
    float u, v;
};
constexpr DWORD kFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

IDirect3DDevice9* g_dev = nullptr;
IDirect3DStateBlock9* g_state = nullptr;
IDirect3DTexture9* g_src = nullptr;       // the game's panel, copied out of the back buffer
IDirect3DSurface9* g_srcSurf = nullptr;
UINT g_srcW = 0, g_srcH = 0;
D3DFORMAT g_srcFmt = D3DFMT_UNKNOWN;
IDirect3DTexture9* g_blur[3] = {};        // 1/16, 1/32 and 1/64 of the screen
IDirect3DSurface9* g_blurSurf[3] = {};
UINT g_blurW = 0, g_blurH = 0;
IDirect3DVertexShader9* g_vs = nullptr;
IDirect3DPixelShader9* g_ps = nullptr;
IDirect3DVertexDeclaration9* g_decl = nullptr;
bool g_shaderFailed = false;
int g_logged = 0;
IDirect3DSurface9* g_copy = nullptr;      // the game's whole back buffer, kept while the fitted picture is presented
bool g_restore = false;
UINT g_copyW = 0, g_copyH = 0;
D3DFORMAT g_copyFmt = D3DFMT_UNKNOWN;
bool g_noteSkip = false;
bool g_ready = false;   // the Present stage is there: a switch on the settings page works at once

void ReleaseTargets() {
    if (g_copy) g_copy->Release(), g_copy = nullptr;
    g_restore = false;
    if (g_srcSurf) g_srcSurf->Release(), g_srcSurf = nullptr;
    if (g_src) g_src->Release(), g_src = nullptr;
    for (int i = 0; i < 3; ++i) {
        if (g_blurSurf[i]) g_blurSurf[i]->Release(), g_blurSurf[i] = nullptr;
        if (g_blur[i]) g_blur[i]->Release(), g_blur[i] = nullptr;
    }
    g_srcW = g_srcH = g_blurW = g_blurH = 0;
}

bool MakeTarget(IDirect3DDevice9* d, UINT w, UINT h, D3DFORMAT fmt, IDirect3DTexture9** tex, IDirect3DSurface9** surf) {
    if (FAILED(d->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, fmt, D3DPOOL_DEFAULT, tex, nullptr))) return false;
    if (FAILED((*tex)->GetSurfaceLevel(0, surf))) {
        (*tex)->Release();
        *tex = nullptr;
        return false;
    }
    return true;
}

void Quad(IDirect3DDevice9* d, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, DWORD color) {
    // (x, y) are pixel EDGES: the pre-transformed convention of Direct3D 9 puts an edge half a pixel up and left of the pixel centre
    const Vtx q[4] = {{x0 - .5f, y0 - .5f, 0, 1, color, u0, v0}, {x1 - .5f, y0 - .5f, 0, 1, color, u1, v0},
                      {x0 - .5f, y1 - .5f, 0, 1, color, u0, v1}, {x1 - .5f, y1 - .5f, 0, 1, color, u1, v1}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(Vtx));
}

void Common(IDirect3DDevice9* d) {
    d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_LIGHTING, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    d->SetVertexShader(nullptr);
    d->SetPixelShader(nullptr);
    d->SetFVF(kFvf);
    d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
}

void Sampler(IDirect3DDevice9* d, D3DTEXTUREFILTERTYPE f, D3DTEXTUREADDRESS a) {
    d->SetSamplerState(0, D3DSAMP_MINFILTER, f);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, f);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, a);
    d->SetSamplerState(0, D3DSAMP_ADDRESSV, a);
}

bool Shaders(IDirect3DDevice9* d) {
    if (g_ps && g_vs && g_decl) return true;
    if (g_shaderFailed) return false;
    const D3DVERTEXELEMENT9 el[] = {{0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
                                    {0, 16, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0},
                                    {0, 20, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
                                    D3DDECL_END()};
    if (FAILED(d->CreateVertexDeclaration(el, &g_decl)) || FAILED(d->CreateVertexShader(g_menuVSCode, &g_vs)) ||
        FAILED(d->CreatePixelShader(g_loadPSCode, &g_ps))) {
        g_shaderFailed = true;
        if (g_ps) g_ps->Release(), g_ps = nullptr;
        if (g_vs) g_vs->Release(), g_vs = nullptr;
        if (g_decl) g_decl->Release(), g_decl = nullptr;
        ds2::log().Write("loadfit: Lanczos shader not available, bilinear instead");
        return false;
    }
    return true;
}

}  // namespace

Fit Chosen() { return g_fit == Fit::Off && bwbackdrop::DragonsOn() ? Fit::Wall : g_fit; }

bool Setup(const ds2::Ini& ini) {
    char v[16];
    ini.String("Display", "LoadingFit", "off", v, sizeof(v));
    g_fit = ParseFit(v);
    ini.String("Display", "LoadingFilter", "lanczos", v, sizeof(v));
    g_filt = !_stricmp(v, "bilinear") ? Filt::Bilinear : !_stricmp(v, "point") ? Filt::Point : Filt::Lanczos;
    char e[16];   // (tests)
    if (GetEnvironmentVariableA("DS2_LOADINGFIT", e, sizeof(e)) > 0) g_fit = ParseFit(e);
    if (GetEnvironmentVariableA("DS2_LOADINGFILTER", e, sizeof(e)) > 0) g_filt = !_stricmp(e, "bilinear") ? Filt::Bilinear : !_stricmp(e, "point") ? Filt::Point : Filt::Lanczos;
    if (g_fit != Fit::Off) ds2::log().Write("loadfit: LoadingFit=%s LoadingFilter=%s", g_fit == Fit::Black ? "black" : g_fit == Fit::Blur ? "blur" : "wall",
                                              g_filt == Filt::Lanczos ? "lanczos" : g_filt == Filt::Bilinear ? "bilinear" : "point");
    return Chosen() != Fit::Off;
}

bool Wanted() { return Chosen() != Fit::Off; }
bool PanelOnly() { return g_fit == Fit::Black || g_fit == Fit::Blur; }   // the player's own choice: before the wide menus' loading screen

// display.cpp: the Present stage this is drawn from is registered (always in Mode=borderless and with an enlarged interface; else only when it was on at start).
void SetReady(bool ready) { g_ready = ready; }
bool Ready() { return g_ready; }

// A setting changed while the game runs: both are read at each loading frame.
int ApplyLive(const char* key, const char* value) {
    if (!_stricmp(key, "LoadingFit")) {
        g_fit = ParseFit(value);
        return g_fit == Fit::Off || g_ready ? 1 : -1;
    }
    if (!_stricmp(key, "LoadingFilter")) {
        g_filt = !_stricmp(value, "bilinear") ? Filt::Bilinear : !_stricmp(value, "point") ? Filt::Point : Filt::Lanczos;
        return 1;
    }
    return 0;
}

void Release() {
    ReleaseTargets();
    if (g_state) g_state->Release(), g_state = nullptr;
    if (g_ps) g_ps->Release(), g_ps = nullptr;
    if (g_vs) g_vs->Release(), g_vs = nullptr;
    if (g_decl) g_decl->Release(), g_decl = nullptr;
    g_shaderFailed = false;
    g_dev = nullptr;
}

// Draw the panel (panelW x panelH, centred by the game's own code in the areaW x areaH at the back buffer's top left it draws in) as large as the buffer allows, in the middle.
// Outside BeginScene, right before Present. The caller has kept a copy of the game's picture and puts it back after Present.
bool Draw(IDirect3DDevice9* d, IDirect3DSurface9* bb, const D3DSURFACE_DESC& bd, int panelW, int panelH, int areaW, int areaH) {
    if (!d || bd.MultiSampleType != D3DMULTISAMPLE_NONE) return false;
    if (g_dev != d) {
        Release();
        g_dev = d;
    }
    const LONG sx = (areaW - panelW) / 2, sy = (areaH - panelH) / 2;
    if (sx < 0 || sy < 0 || panelW < 64 || panelH < 64) return false;
    if (g_src && (g_srcW != static_cast<UINT>(panelW) || g_srcH != static_cast<UINT>(panelH) || g_srcFmt != bd.Format)) ReleaseTargets();
    if (!g_src) {
        if (!MakeTarget(d, panelW, panelH, bd.Format, &g_src, &g_srcSurf)) return false;
        g_srcW = panelW, g_srcH = panelH, g_srcFmt = bd.Format;
    }
    const UINT bw = std::max<UINT>(8, bd.Width / 16), bh = std::max<UINT>(8, bd.Height / 16);
    if (g_fit == Fit::Blur && (!g_blur[0] || g_blurW != bw || g_blurH != bh)) {
        for (int i = 0; i < 3; ++i) {
            if (g_blurSurf[i]) g_blurSurf[i]->Release(), g_blurSurf[i] = nullptr;
            if (g_blur[i]) g_blur[i]->Release(), g_blur[i] = nullptr;
        }
        if (!MakeTarget(d, bw, bh, bd.Format, &g_blur[0], &g_blurSurf[0]) ||
            !MakeTarget(d, std::max<UINT>(4, bw / 2), std::max<UINT>(4, bh / 2), bd.Format, &g_blur[1], &g_blurSurf[1]) ||
            !MakeTarget(d, std::max<UINT>(4, bw / 4), std::max<UINT>(4, bh / 4), bd.Format, &g_blur[2], &g_blurSurf[2])) {
            ds2::log().Write("loadfit: blur targets failed, black sides");
            g_fit = Fit::Black;
        }
        g_blurW = bw, g_blurH = bh;
    }
    if (!g_state && FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_state))) return false;
    const RECT from{sx, sy, sx + panelW, sy + panelH};
    if (FAILED(d->StretchRect(bb, &from, g_srcSurf, nullptr, D3DTEXF_POINT))) return false;

    // where the panel goes: as high as the buffer, or as wide when the buffer is narrower than 4:3
    float dh = static_cast<float>(bd.Height), dw = dh * panelW / panelH;
    if (dw > bd.Width) dw = static_cast<float>(bd.Width), dh = dw * panelH / panelW;
    dw = std::floor(dw + .5f), dh = std::floor(dh + .5f);
    const float dx = std::floor((bd.Width - dw) / 2), dy = std::floor((bd.Height - dh) / 2);
    const float W = static_cast<float>(bd.Width), H = static_cast<float>(bd.Height);

    IDirect3DSurface9* prev = nullptr;
    D3DVIEWPORT9 oldVp{};
    if (FAILED(d->GetRenderTarget(0, &prev)) || FAILED(g_state->Capture())) {
        if (prev) prev->Release();
        return false;
    }
    d->GetViewport(&oldVp);
    bool ok = false;
    if (SUCCEEDED(d->SetRenderTarget(0, bb)) && SUCCEEDED(d->BeginScene())) {
        Common(d);
        D3DVIEWPORT9 vp{0, 0, bd.Width, bd.Height, 0.0f, 1.0f};
        d->SetViewport(&vp);
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff000000, 1.0f, 0);
        if (g_fit == Fit::Blur && g_blur[0]) {
            // The picture's outer 30%, mirrored and stretched outwards beside the picture (continuous at the seam and free of the
            // bar and skull), the picture itself in the middle; then halved twice: a soft, dark glow.
            D3DVIEWPORT9 bvp{0, 0, g_blurW, g_blurH, 0.0f, 1.0f};
            d->SetRenderTarget(0, g_blurSurf[0]);
            d->SetViewport(&bvp);
            d->SetTexture(0, g_src);
            Sampler(d, D3DTEXF_LINEAR, D3DTADDRESS_MIRROR);
            const float k = static_cast<float>(g_blurW) / W, px0 = dx * k, px1 = (dx + dw) * k, bh1 = static_cast<float>(g_blurH);
            Quad(d, px0, 0, px1, bh1, 0, 0, 1, 1, 0xffffffff);
            if (px0 > 0) Quad(d, 0, 0, px0, bh1, .30f, 0, 0, 1, 0xffffffff);
            if (px1 < g_blurW) Quad(d, px1, 0, static_cast<float>(g_blurW), bh1, 1, 0, .70f, 1, 0xffffffff);
            d->EndScene();
            d->StretchRect(g_blurSurf[0], nullptr, g_blurSurf[1], nullptr, D3DTEXF_LINEAR);
            d->StretchRect(g_blurSurf[1], nullptr, g_blurSurf[2], nullptr, D3DTEXF_LINEAR);
            d->SetRenderTarget(0, bb);
            d->BeginScene();
            d->SetViewport(&vp);
            d->SetTexture(0, g_blur[2]);
            Sampler(d, D3DTEXF_LINEAR, D3DTADDRESS_CLAMP);
            Quad(d, 0, 0, W, H, 0, 0, 1, 1, 0xffd8d8d8);   // dark: the glow is a backdrop, not the picture
        }
        d->SetTexture(0, g_src);
        const bool shader = g_filt == Filt::Lanczos && Shaders(d);
        const bool lanczos = shader;
        if (shader) {
            d->SetVertexDeclaration(g_decl);
            d->SetVertexShader(g_vs);
            d->SetPixelShader(g_ps);
            const float vc[4] = {2.0f / W, -2.0f / H, -1.0f / W, 1.0f / H};   // pixel edges -> clip space (the half pixel of Direct3D 9)
            d->SetVertexShaderConstantF(0, vc, 1);
            const float c0[4] = {static_cast<float>(panelW), static_cast<float>(panelH), 1.0f / panelW, 1.0f / panelH};
            const float c1[4] = {0, 0, 0, 0};
            d->SetPixelShaderConstantF(0, c0, 1);
            d->SetPixelShaderConstantF(1, c1, 1);
            Sampler(d, D3DTEXF_POINT, D3DTADDRESS_CLAMP);
            const Vtx q[4] = {{dx, dy, 0, 1, 0xffffffff, 0, 0}, {dx + dw, dy, 0, 1, 0xffffffff, 1, 0},
                              {dx, dy + dh, 0, 1, 0xffffffff, 0, 1}, {dx + dw, dy + dh, 0, 1, 0xffffffff, 1, 1}};
            d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(Vtx));
        } else {
            Sampler(d, g_filt == Filt::Point ? D3DTEXF_POINT : D3DTEXF_LINEAR, D3DTADDRESS_CLAMP);
            Quad(d, dx, dy, dx + dw, dy + dh, 0, 0, 1, 1, 0xffffffff);
        }
        if (g_fit == Fit::Blur && g_blur[2]) {
            // The glow is added again over the picture's own edge band, fading inwards: the picture's dark vignette meets the glow
            // without a seam, and the dark parts inside the picture (eye sockets, the bar) stay dark.
            d->SetVertexShader(nullptr);
            d->SetPixelShader(nullptr);
            d->SetFVF(kFvf);
            d->SetTexture(0, g_blur[2]);
            Sampler(d, D3DTEXF_LINEAR, D3DTADDRESS_CLAMP);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
            d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
            d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
            const float band = dw * 0.14f;
            const DWORD hi = 0xffd8d8d8, lo = 0xff000000;
            const Vtx l[4] = {{dx - .5f, dy - .5f, 0, 1, hi, dx / W, dy / H}, {dx + band - .5f, dy - .5f, 0, 1, lo, (dx + band) / W, dy / H},
                              {dx - .5f, dy + dh - .5f, 0, 1, hi, dx / W, (dy + dh) / H}, {dx + band - .5f, dy + dh - .5f, 0, 1, lo, (dx + band) / W, (dy + dh) / H}};
            const float rx = dx + dw;
            const Vtx r[4] = {{rx - band - .5f, dy - .5f, 0, 1, lo, (rx - band) / W, dy / H}, {rx - .5f, dy - .5f, 0, 1, hi, rx / W, dy / H},
                              {rx - band - .5f, dy + dh - .5f, 0, 1, lo, (rx - band) / W, (dy + dh) / H}, {rx - .5f, dy + dh - .5f, 0, 1, hi, rx / W, (dy + dh) / H}};
            if (dx > 0) {
                d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, l, sizeof(Vtx));
                d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, r, sizeof(Vtx));
            }
        }
        d->EndScene();
        ok = true;
        if (g_logged++ < 6)
            ds2::log().Write("loadfit: %ux%u panel -> %.0fx%.0f at %.0f,%.0f in %ux%u (%s, %s)", panelW, panelH, dw, dh, dx, dy, bd.Width, bd.Height,
                             g_fit == Fit::Blur ? "blur" : "black", lanczos ? "lanczos" : g_filt == Filt::Point ? "point" : "bilinear");
    }
    d->SetRenderTarget(0, prev);
    d->SetViewport(&oldVp);
    g_state->Apply();
    prev->Release();
    return ok;
}

// Right before Present, on the device that draws the world's loading screen (all modes: borderless, fullscreen, window, off; with or without
// HudScale). True when the fitted picture is in the back buffer; AfterPresent then puts the game's own picture back (the loading code only
// redraws what changes). Does nothing on a front-end device (the back buffer is the panel's size) or outside the loading states.
bool BeforePresent(IDirect3DDevice9* d, bool bw, bool corner) {
    // corner: the wide front end's device, where the panel would stay small at the top left. There this runs with LoadingFit=off too, for what the
    // wide menus' own loading screen leaves (a 4:3 monitor, which has no sides to fill: R71).
    if ((Chosen() == Fit::Off && !corner) || !d || g_restore) return false;
    int st = 0, pend = 0;
    if (!ds2::d3dhub::impl::ReadWorldState(&st, &pend)) return false;
    if (!ds2::d3dhub::impl::ShowsLoadingPicture(st)) return false;
    const int pw = 800, ph = 600;   // (Broken World's picture too, in the middle of its 1024x768 panel)
    IDirect3DSurface9* bb = nullptr;
    if (FAILED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return false;
    D3DSURFACE_DESC desc{};
    bb->GetDesc(&desc);
    bool ok = false;
    static int traced = 0;
    if (traced++ < 4) ds2::log().Detail("loadfit: loading frame (state %d) on a %ux%u back buffer, panel %dx%d", st, desc.Width, desc.Height, pw, ph);
    if (desc.MultiSampleType == D3DMULTISAMPLE_NONE && desc.Width >= static_cast<UINT>(pw) && desc.Height >= static_cast<UINT>(ph) &&
        (desc.Width > static_cast<UINT>(pw) || desc.Height > static_cast<UINT>(ph))) {
        if (Chosen() == Fit::Wall && bwbackdrop::LoadingWall(d)) {   // (it keeps and puts back the game's picture itself)
            bb->Release();
            return true;
        }
        if (g_dev != d) {
            Release();
            g_dev = d;
        }
        if (g_copy && (g_copyW != desc.Width || g_copyH != desc.Height || g_copyFmt != desc.Format)) g_copy->Release(), g_copy = nullptr;
        if (!g_copy && SUCCEEDED(d->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &g_copy, nullptr)))
            g_copyW = desc.Width, g_copyH = desc.Height, g_copyFmt = desc.Format;
        if (g_copy && SUCCEEDED(d->StretchRect(bb, nullptr, g_copy, nullptr, D3DTEXF_POINT))) {
            int areaW = bw ? 1024 : 800, areaH = bw ? 768 : 600;
            if (!corner) widescreen::GameArea(d, desc, &areaW, &areaH);
            ok = Draw(d, bb, desc, pw, ph, areaW, areaH);
            g_restore = ok;
        }
    } else if (!g_noteSkip) {
        g_noteSkip = true;
        ds2::log().Write("loadfit: loading frame on a %ux%u back buffer, nothing to fit (the panel is %dx%d)", desc.Width, desc.Height, pw, ph);
    }
    bb->Release();
    return ok;
}

bool Drawn() { return g_restore; }

void AfterPresent(IDirect3DDevice9* d) {
    if (!g_restore || !g_copy || d != g_dev) return;
    g_restore = false;
    IDirect3DSurface9* bb = nullptr;
    if (FAILED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return;
    d->StretchRect(g_copy, nullptr, bb, nullptr, D3DTEXF_POINT);
    bb->Release();
}

}  // namespace widescreen::loadfit
