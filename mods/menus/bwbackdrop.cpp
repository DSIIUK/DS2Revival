// Broken World: the wide front end's backdrop (WideMenus, [Display] WideMenusBackdrop).
//
// Broken World's menu picture is ONE flat 1024x1024 texture (b_gui_fe_mn_background-a: the hall with the two braziers in the
// bottom 768 rows) on a 25-vertex, 32-face mesh the front end draws through the normal camera (docs/architecture/widemenus.md). In
// a window wider than 4:3 the camera widens Hor+ and the mesh stays the same size: black beyond it. The picture is only the
// backdrop (no buttons or text in it), so it can be continued from the player's own texture, drawn just before the mesh:
//   hall:   assemble fixed-size side aisles from the original texture
//   painted: load optional local side panels, falling back to hall
//   mirror: the picture mirrored outwards (texture addressing mode mirror): the walls and pillars continue
//   edge:   the outer 12% of the picture stretched outwards, mirrored (continuous at the seam), fading to dark
//   blur:   the picture alone, strongly blurred and darkened, behind the sharp picture
// The braziers are particles drawn by the 3D pass and stay where they are.
//
// Dungeon Siege II (Steam v2.3) has a real 3D scene, but its sky is a flat mesh that ends at about +-35 degrees: in the wide front
// end (up to 16:9) the top corners beside it would be the device's black clear colour. SkyFill() draws a vertical colour
// gradient over the whole window in front of the first 3D draw of the frame; the scene is drawn over it, so only what the scene
// does not cover (the corners) shows it. The gradient is the sky's own: its colours at the sky's edge (dark, black at the top,
// brightening towards the horizon), measured on the scene's screenshots, one set per side.
//
// Where the mesh is on screen is measured, not assumed: its vertices (read from the vertex buffer) go through the device's world,
// view and projection matrices and the picture's u / v are fitted to the screen x / y (the picture is a flat plane; the fit is
// exact for it). The draw is recognised by shape (DrawIndexedPrimitive, 32 triangles, 25 vertices, FVF XYZ|DIFFUSE|TEX1, a
// 1024x1024 texture) - nothing exe-specific, found in this exe's own state at run time.
#include "../common/gamefile.h"
#include "../common/patch.h"
#include "../common/vtable_hook.h"
#include <d3d9.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace widescreen {
void GameArea(IDirect3DDevice9* dev, const D3DSURFACE_DESC& backBuffer, int* w, int* h);   // display.cpp: the part of the back buffer the game draws in
bool WideMenusOn();
bool FrontEndWide(int* uiW, int* uiH, int* winW, int* winH);
}  // namespace widescreen

namespace {

enum class Look { Off, Mirror, Edge, Blur, Hall };
Look g_look = Look::Off;
bool g_skyFill = false;   // Dungeon Siege II: fill the corners beside the scene's sky

using DIP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
HRESULT STDMETHODCALLTYPE HookDIP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT numVerts, UINT start, UINT prims);
ds2::VtableHook g_dipHook(82, reinterpret_cast<void*>(HookDIP));

bool g_doneThisFrame = false;
bool g_inPortrait = false;   // the game draws a hero's head for a portrait
bool g_inside = false;
bool g_logDetail = false;
int g_logged = 0;

IDirect3DStateBlock9* g_state = nullptr;
// blur: the picture drawn small, then halved again and again (linear StretchRect = a 2x2 box each step)
constexpr int kLevels = 4;
IDirect3DTexture9* g_lvTex[kLevels] = {};
IDirect3DSurface9* g_lvSurf[kLevels] = {};
UINT g_lvW[kLevels] = {}, g_lvH[kLevels] = {};
IDirect3DBaseTexture9* g_blurSource = nullptr;   // (pointer compared only: the picture's texture the blur was made from)
float g_blurV0 = -1, g_blurV1 = -1;
UINT g_blurWinW = 0, g_blurWinH = 0;

void ReleaseBlur() {
    for (int i = 0; i < kLevels; ++i) {
        if (g_lvSurf[i]) g_lvSurf[i]->Release();
        if (g_lvTex[i]) g_lvTex[i]->Release();
        g_lvSurf[i] = nullptr;
        g_lvTex[i] = nullptr;
    }
    g_blurSource = nullptr;
}

struct Vtx {
    float x, y, z, rhw;
    DWORD color;
    float u, v;
};

struct Fit {   // screen = a + b * uv
    float ax, bx, ay, by;
};

bool Project(IDirect3DDevice9* d, const D3DMATRIX& w, const D3DMATRIX& v, const D3DMATRIX& p, const D3DVIEWPORT9& vp, const float* pos, float* sx,
             float* sy) {
    const float in[4] = {pos[0], pos[1], pos[2], 1.0f};
    const D3DMATRIX* ms[3] = {&w, &v, &p};
    float cur[4];
    std::memcpy(cur, in, sizeof(cur));
    for (const D3DMATRIX* m : ms) {
        float n[4];
        for (int c = 0; c < 4; ++c) n[c] = cur[0] * m->m[0][c] + cur[1] * m->m[1][c] + cur[2] * m->m[2][c] + cur[3] * m->m[3][c];
        std::memcpy(cur, n, sizeof(cur));
    }
    (void)d;
    if (cur[3] <= 1e-6f) return false;
    *sx = vp.X + (cur[0] / cur[3] * 0.5f + 0.5f) * vp.Width;
    *sy = vp.Y + (0.5f - cur[1] / cur[3] * 0.5f) * vp.Height;
    return true;
}

// The game shows its hall on a flat sheet that stands a little askew to the eye: its left edge leans by some 36 pixels at 3440x1440. Plane is that sheet's
// exact mapping (texture coordinate -> screen, with the perspective), so whatever is laid beside the picture continues on the same sheet.
struct Plane {
    double h[8];
    void At(double u, double v, float* x, float* y, float* rhw) const {
        const double w = h[6] * u + h[7] * v + 1;
        *x = static_cast<float>((h[0] * u + h[1] * v + h[2]) / w);
        *y = static_cast<float>((h[3] * u + h[4] * v + h[5]) / w);
        *rhw = static_cast<float>(1 / w);
    }
};
// The least-squares sheet through the mesh's vertices. False when they do not lie on one (more than two pixels off).
bool FitPlane(const float* us, const float* vs, const float* xs, const float* ys, int n, Plane* out) {
    double a[8][9] = {};
    for (int i = 0; i < n; ++i) {
        const double u = us[i], v = vs[i], x = xs[i], y = ys[i];
        const double rows[2][9] = {{u, v, 1, 0, 0, 0, -u * x, -v * x, x}, {0, 0, 0, u, v, 1, -u * y, -v * y, y}};
        for (const auto& r : rows)
            for (int j = 0; j < 8; ++j)
                for (int k = 0; k < 9; ++k) a[j][k] += r[j] * r[k];
    }
    for (int c = 0; c < 8; ++c) {
        int p = c;
        for (int r = c + 1; r < 8; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
        if (std::fabs(a[p][c]) < 1e-12) return false;
        if (p != c) std::swap(a[p], a[c]);
        for (int r = 0; r < 8; ++r) {
            if (r == c) continue;
            const double f = a[r][c] / a[c][c];
            for (int k = c; k < 9; ++k) a[r][k] -= f * a[c][k];
        }
    }
    for (int i = 0; i < 8; ++i) out->h[i] = a[i][8] / a[i][i];
    for (int i = 0; i < n; ++i) {
        float x, y, w;
        out->At(us[i], vs[i], &x, &y, &w);
        if (std::fabs(x - xs[i]) > 2 || std::fabs(y - ys[i]) > 2) return false;
    }
    return true;
}

bool LinearFit(const float* uv, const float* s, int n, float* a, float* b) {
    double mu = 0, ms = 0;
    for (int i = 0; i < n; ++i) mu += uv[i], ms += s[i];
    mu /= n, ms /= n;
    double cov = 0, var = 0;
    for (int i = 0; i < n; ++i) cov += (uv[i] - mu) * (s[i] - ms), var += (uv[i] - mu) * (uv[i] - mu);
    if (var < 1e-9) return false;
    *b = static_cast<float>(cov / var);
    *a = static_cast<float>(ms - *b * mu);
    return true;
}

void SetCommonStates(IDirect3DDevice9* d, IDirect3DBaseTexture9* tex) {
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_LIGHTING, FALSE);
    d->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
    d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    d->SetVertexShader(nullptr);
    d->SetPixelShader(nullptr);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    d->SetTexture(0, tex);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
}

DWORD Grey(float b) {
    const DWORD g = static_cast<DWORD>(std::min(1.0f, std::max(0.0f, b)) * 255.0f + 0.5f);
    return D3DCOLOR_XRGB(g, g, g);
}

// A quad (x0,y0)-(x1,y1) of the screen, texture coordinates from the fit at its corners; the colour may differ left / right.
void Quad(IDirect3DDevice9* d, const Fit& fu, const Fit& fv, float x0, float x1, float y0, float y1, float u0, float u1, DWORD c0, DWORD c1) {
    (void)fu;
    const float v0 = (y0 - fv.ay) / fv.by, v1 = (y1 - fv.ay) / fv.by;
    const Vtx q[4] = {{x0 - 0.5f, y0 - 0.5f, 0, 1, c0, u0, v0}, {x1 - 0.5f, y0 - 0.5f, 0, 1, c1, u1, v0},
                      {x0 - 0.5f, y1 - 0.5f, 0, 1, c0, u0, v1}, {x1 - 0.5f, y1 - 0.5f, 0, 1, c1, u1, v1}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(Vtx));
}

// blur: the picture into the first level (window size / 4, picture stretched over the whole window), then smaller levels.
// Returns the texture to draw, or null.
IDirect3DTexture9* MakeBlur(IDirect3DDevice9* d, IDirect3DBaseTexture9* pic, const Fit& fu, const Fit& fv, UINT winW, UINT winH) {
    const float v0 = (0 - fv.ay) / fv.by, v1 = (static_cast<float>(winH) - fv.ay) / fv.by;
    if (g_lvTex[kLevels - 1] && g_blurSource == pic && g_blurWinW == winW && g_blurWinH == winH && std::fabs(g_blurV0 - v0) < 1e-4f &&
        std::fabs(g_blurV1 - v1) < 1e-4f)
        return g_lvTex[kLevels - 1];
    ReleaseBlur();
    IDirect3DSurface9* bb = nullptr;
    D3DSURFACE_DESC bd{};
    if (FAILED(d->GetRenderTarget(0, &bb))) return nullptr;
    bb->GetDesc(&bd);
    for (int i = 0; i < kLevels; ++i) {
        g_lvW[i] = std::max<UINT>(4, winW >> (i + 2));
        g_lvH[i] = std::max<UINT>(4, winH >> (i + 2));
        if (FAILED(d->CreateTexture(g_lvW[i], g_lvH[i], 1, D3DUSAGE_RENDERTARGET, bd.Format, D3DPOOL_DEFAULT, &g_lvTex[i], nullptr)) ||
            FAILED(g_lvTex[i]->GetSurfaceLevel(0, &g_lvSurf[i]))) {
            bb->Release();
            ReleaseBlur();
            return nullptr;
        }
    }
    D3DVIEWPORT9 old{};
    d->GetViewport(&old);
    HRESULT hr = d->SetRenderTarget(0, g_lvSurf[0]);
    if (SUCCEEDED(hr)) {
        D3DVIEWPORT9 vp{0, 0, g_lvW[0], g_lvH[0], 0.0f, 1.0f};
        d->SetViewport(&vp);
        SetCommonStates(d, pic);
        d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        const float u0 = fu.ax < 1e9f ? 0.0f : 0.0f;
        (void)u0;
        const float W = static_cast<float>(g_lvW[0]), H = static_cast<float>(g_lvH[0]);
        const Vtx q[4] = {{-0.5f, -0.5f, 0, 1, 0xFFFFFFFF, 0, v0}, {W - 0.5f, -0.5f, 0, 1, 0xFFFFFFFF, 1, v0},
                          {-0.5f, H - 0.5f, 0, 1, 0xFFFFFFFF, 0, v1}, {W - 0.5f, H - 0.5f, 0, 1, 0xFFFFFFFF, 1, v1}};
        d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(Vtx));   // (inside the game's scene already)
        d->SetRenderTarget(0, bb);
        d->SetViewport(&old);
        for (int i = 1; i < kLevels && SUCCEEDED(hr); ++i) hr = d->StretchRect(g_lvSurf[i - 1], nullptr, g_lvSurf[i], nullptr, D3DTEXF_LINEAR);
    }
    bb->Release();
    if (FAILED(hr)) {
        ReleaseBlur();
        return nullptr;
    }
    g_blurSource = pic;
    g_blurWinW = winW;
    g_blurWinH = winH;
    g_blurV0 = v0;
    g_blurV1 = v1;
    return g_lvTex[kLevels - 1];
}

#include "menuwings.h"

void Extend(IDirect3DDevice9* d, INT base, UINT minIdx, UINT numVerts) {
    DWORD fvf = 0;
    if (FAILED(d->GetFVF(&fvf)) || fvf != (D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1)) return;
    IDirect3DBaseTexture9* tex = nullptr;
    d->GetTexture(0, &tex);
    if (!tex) return;
    D3DSURFACE_DESC td{};
    if (tex->GetType() != D3DRTYPE_TEXTURE || FAILED(static_cast<IDirect3DTexture9*>(tex)->GetLevelDesc(0, &td)) || td.Width != 1024 || td.Height != 1024) {
        tex->Release();
        return;
    }
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT off = 0, stride = 0;
    d->GetStreamSource(0, &vb, &off, &stride);
    bool ok = vb && stride == 24;
    float xs[64], ys[64], us[64], vs[64];
    int n = 0;
    if (ok) {
        D3DMATRIX w{}, v{}, p{};
        D3DVIEWPORT9 vp{};
        d->GetTransform(D3DTS_WORLD, &w);
        d->GetTransform(D3DTS_VIEW, &v);
        d->GetTransform(D3DTS_PROJECTION, &p);
        d->GetViewport(&vp);
        void* data = nullptr;
        const UINT first = static_cast<UINT>(base + static_cast<INT>(minIdx));
        if (numVerts <= 64 && SUCCEEDED(vb->Lock(off + first * stride, numVerts * stride, &data, D3DLOCK_READONLY)) && data) {
            for (UINT i = 0; i < numVerts; ++i) {
                const float* f = reinterpret_cast<const float*>(static_cast<const BYTE*>(data) + i * stride);
                if (Project(d, w, v, p, vp, f, &xs[n], &ys[n])) {
                    us[n] = f[4];
                    vs[n] = f[5];
                    ++n;
                }
            }
            vb->Unlock();
        }
    }
    if (vb) vb->Release();
    Fit fu{}, fv{};
    if (n < 4 || !LinearFit(us, xs, n, &fu.ax, &fu.bx) || !LinearFit(vs, ys, n, &fv.ay, &fv.by) || std::fabs(fv.by) < 1.0f) {
        tex->Release();
        return;
    }
    fv.ax = 0, fv.bx = 0, fu.ay = 0, fu.by = 0;
    float umin = us[0], umax = us[0];
    for (int i = 1; i < n; ++i) umin = std::min(umin, us[i]), umax = std::max(umax, us[i]);
    const float xl = fu.ax + fu.bx * umin, xr = fu.ax + fu.bx * umax;   // where the picture's edges are on screen
    int ui = 0, uh = 0, winW = 0, winH = 0;
    if (!widescreen::FrontEndWide(&ui, &uh, &winW, &winH)) {
        tex->Release();
        return;
    }
    if (g_logDetail && g_logged < 6) {
        ++g_logged;
        ds2::log().Write("bwbackdrop: %d vertices, u %.3f..%.3f -> x %.1f..%.1f (fit x = %.1f + %.1f u), v fit y = %.1f + %.1f v; window %dx%d", n, umin, umax, xl, xr,
                         fu.ax, fu.bx, fv.ay, fv.by, winW, winH);
    }
    if (g_logDetail && g_logged < 2)
        for (int i = 0; i < n; ++i) ds2::log().Write("bwbackdrop:   vertex %2d: u %.4f v %.4f -> x %.2f y %.2f (fit x %.2f y %.2f)", i, us[i], vs[i], xs[i], ys[i], fu.ax + fu.bx * us[i], fv.ay + fv.by * vs[i]);
    if (xl <= 1.0f && xr >= winW - 1.0f) {   // already covers the window
        tex->Release();
        return;
    }
    if (!g_state && FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_state))) {
        tex->Release();
        return;
    }
    g_state->Capture();
    IDirect3DTexture9* blur = nullptr;
    if (g_look == Look::Blur) blur = MakeBlur(d, tex, fu, fv, winW, winH);   // (switches the target and back)
    SetCommonStates(d, tex);
    const float W = static_cast<float>(winW), H = static_cast<float>(winH);
    D3DVIEWPORT9 cur{};
    d->GetViewport(&cur);
    D3DVIEWPORT9 vp{0, 0, static_cast<DWORD>(winW), static_cast<DWORD>(winH), 0.0f, 1.0f};
    d->SetViewport(&vp);
    {   // (inside the game's scene already: no BeginScene)
        const float y0 = 0, y1 = H;
        const float span = xr - xl;
        if (g_look == Look::Hall) {
            Plane plane;
            const bool flat = FitPlane(us, vs, xs, ys, n, &plane);
            Hall(d, fu, fv, xl, xr, W, H, flat ? &plane : nullptr, umin * 1024, umax * 1024);
        } else if (g_look == Look::Mirror) {
            d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_MIRROR);
            d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            Quad(d, fu, fv, 0, std::max(0.0f, xl), y0, y1, (0 - fu.ax) / fu.bx, (xl - fu.ax) / fu.bx, 0xFFFFFFFF, 0xFFFFFFFF);
            Quad(d, fu, fv, std::min(W, xr), W, y0, y1, (xr - fu.ax) / fu.bx, (W - fu.ax) / fu.bx, 0xFFFFFFFF, 0xFFFFFFFF);
        } else if (g_look == Look::Edge) {
            d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            const float strip = 0.12f * (umax - umin);   // the outer 12% of the picture, mirrored outwards and stretched over the bar
            Quad(d, fu, fv, 0, std::max(0.0f, xl), y0, y1, umin + strip, umin, Grey(0.30f), 0xFFFFFFFF);
            Quad(d, fu, fv, std::min(W, xr), W, y0, y1, umax, umax - strip, 0xFFFFFFFF, Grey(0.30f));
        } else if (blur) {
            d->SetTexture(0, blur);
            d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            const DWORD c = Grey(0.45f);
            // the whole window; the sharp picture is drawn over the middle by the game
            const Vtx q[4] = {{-0.5f, -0.5f, 0, 1, c, 0, 0}, {W - 0.5f, -0.5f, 0, 1, c, 1, 0}, {-0.5f, H - 0.5f, 0, 1, c, 0, 1}, {W - 0.5f, H - 0.5f, 0, 1, c, 1, 1}};
            d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(Vtx));
        }
        (void)span;
    }
    d->SetViewport(&cur);
    g_state->Apply();
    tex->Release();
}

// The sky's colour at the scene's side edges, down the window: height fraction, red (green and blue follow it: the sky is
// dark red, about 1 : 0.14 : 0.11 of its red).
struct SkyStop {
    float f;
    int r;
};
const SkyStop kSkyLeft[] = {{0.00f, 1}, {0.06f, 3}, {0.11f, 8}, {0.17f, 16}, {0.22f, 19}, {0.25f, 36}, {0.28f, 49}, {0.31f, 57},
                            {0.34f, 60}, {0.39f, 64}, {0.44f, 80}, {0.50f, 75}, {0.54f, 60}, {1.00f, 60}};
const SkyStop kSkyRight[] = {{0.00f, 1}, {0.06f, 3}, {0.11f, 8}, {0.17f, 16}, {0.22f, 20}, {0.25f, 27}, {0.28f, 31}, {0.31f, 34},
                             {0.34f, 42}, {0.39f, 48}, {0.44f, 46}, {0.50f, 39}, {0.54f, 36}, {1.00f, 36}};

DWORD SkyColor(int r) {
    return D3DCOLOR_XRGB(r, (r + 2) / 8, (r + 1) / 10);
}

template <size_t N>
void SkySide(IDirect3DDevice9* d, const SkyStop (&stops)[N], float x0, float x1, float H) {
    Vtx q[2 * N];
    for (size_t i = 0; i < N; ++i) {
        const DWORD c = SkyColor(stops[i].r);
        const float y = stops[i].f * H - 0.5f;
        q[2 * i] = {x0 - 0.5f, y, 0, 1, c, 0, 0};
        q[2 * i + 1] = {x1 - 0.5f, y, 0, 1, c, 0, 0};
    }
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2 * N - 2, q, sizeof(Vtx));
}

// Called on the first indexed draw of a frame in the wide front end (Dungeon Siege II). Only the scene pass: a 3D draw
// (not pre-transformed) into the window-sized viewport.
void SkyFill(IDirect3DDevice9* d) {
    int ui = 0, uh = 0, winW = 0, winH = 0;
    if (!widescreen::FrontEndWide(&ui, &uh, &winW, &winH)) return;
    DWORD fvf = 0;
    if (FAILED(d->GetFVF(&fvf)) || (fvf & D3DFVF_XYZRHW) == D3DFVF_XYZRHW) return;
    D3DVIEWPORT9 cur{};
    if (FAILED(d->GetViewport(&cur)) || static_cast<int>(cur.Width) != winW || static_cast<int>(cur.Height) != winH || cur.X != 0 || cur.Y != 0) return;
    if (!g_state && FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_state))) return;
    g_state->Capture();
    SetCommonStates(d, nullptr);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
    d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    const float W = static_cast<float>(winW), H = static_cast<float>(winH);
    SkySide(d, kSkyLeft, 0, W * 0.5f, H);
    SkySide(d, kSkyRight, W * 0.5f, W, H);
    g_state->Apply();
    static bool logged = false;
    if (!logged) {
        logged = true;
        ds2::log().Write("bwbackdrop: Dungeon Siege II wide menu: sky fill drawn behind the scene (window %dx%d)", winW, winH);
    }
}

// The beach backdrop is a planar 11 by 21 grid. Continue each row with
// the running game's own vertices, tint, depth, UVs and perspective. The
// gradient remains underneath for modified scenes that lack this grid.
struct SkyVertex {
    float x, y, z, nx, ny, nz;
    DWORD color;
    float u, v;
};
struct SkyRim {
    SkyVertex row[2][42];
    bool valid = false;
    bool tried = false;
} g_rim;

bool CacheRim(IDirect3DDevice9* d, INT base, UINT minIdx) {
    DWORD fvf = 0;
    d->GetFVF(&fvf);
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT off = 0, stride = 0;
    d->GetStreamSource(0, &vb, &off, &stride);
    if (!vb) return false;
    const long long first = static_cast<long long>(base) + minIdx;
    void* data = nullptr;
    if (fvf != (D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1) || stride != sizeof(SkyVertex) || first < 0 ||
        off + (first + 231) * stride > 0xffffffffLL ||
        FAILED(vb->Lock(static_cast<UINT>(off + first * stride), 231 * stride, &data, D3DLOCK_READONLY)) || !data) {
        vb->Release();
        return false;
    }
    SkyVertex edge[2][21]{};
    bool seen[2][21]{};
    const SkyVertex* src = static_cast<const SkyVertex*>(data);
    for (int i = 0; i < 231; ++i) {
        const SkyVertex& pt = src[i];
        if (pt.v < -.002f || pt.v > 1.002f || !std::isfinite(pt.v)) continue;
        const int side = pt.u > .5f;
        if (!(std::fabs(pt.u - side) < .002f)) continue;
        const int y = static_cast<int>(pt.v * 20 + .5f);
        edge[side][y] = pt;
        seen[side][y] = true;
    }
    vb->Unlock();
    vb->Release();
    for (int y = 0; y <= 20; ++y) {
        if (!seen[0][y] || !seen[1][y]) return false;
        for (int side = 0; side <= 1; ++side) {
            const SkyVertex& a = edge[side][y];
            const SkyVertex& b = edge[1 - side][y];
            g_rim.row[side][2 * y] = a;
            SkyVertex& out = g_rim.row[side][2 * y + 1];
            out = a;
            out.x += a.x - b.x;
            out.y += a.y - b.y;
            out.z += a.z - b.z;
            out.u += (b.u - a.u) * .66f;
        }
    }
    return true;
}

void ContinueSky(IDirect3DDevice9* d, INT base, UINT minIdx) {
    int ui, uh, w, h;
    if (!widescreen::FrontEndWide(&ui, &uh, &w, &h) || h == uh) return;
    if (!g_rim.tried) {
        IDirect3DBaseTexture9* tex = nullptr;
        if (FAILED(d->GetTexture(0, &tex)) || !tex) return;
        D3DSURFACE_DESC td{};
        bool match = tex->GetType() == D3DRTYPE_TEXTURE &&
                     SUCCEEDED(static_cast<IDirect3DTexture9*>(tex)->GetLevelDesc(0, &td)) &&
                     td.Width == 2 * td.Height && td.Width >= 256;
        tex->Release();
        if (!match) return;
        g_rim.tried = true;
        g_rim.valid = CacheRim(d, base, minIdx);
        ds2::log().Write("sky: %s", g_rim.valid ? "extended beach horizon" : "keeping gradient");
    }
    if (!g_rim.valid) return;
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT off, stride;
    if (FAILED(d->GetStreamSource(0, &vb, &off, &stride)) || !vb) return;
    DWORD cull = 0;
    d->GetRenderState(D3DRS_CULLMODE, &cull);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    for (const auto& side : g_rim.row) d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 40, side, sizeof(SkyVertex));
    d->SetRenderState(D3DRS_CULLMODE, cull);
    d->SetStreamSource(0, vb, off, stride);
    vb->Release();
}

HRESULT STDMETHODCALLTYPE HookDIP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT numVerts, UINT start, UINT prims) {
    if (g_skyFill && !g_doneThisFrame && !g_inside && !g_inPortrait && widescreen::WideMenusOn()) {
        g_inside = true;
        g_doneThisFrame = true;
        SkyFill(d);
        g_inside = false;
    }
    if (g_skyFill && !g_inside && numVerts == 231 && prims == 400 && t == D3DPT_TRIANGLELIST && widescreen::WideMenusOn()) {
        g_inside = true;
        ContinueSky(d, base, minIdx);
        g_inside = false;
    }
    if (g_look != Look::Off && !g_doneThisFrame && !g_inside && t == D3DPT_TRIANGLELIST && prims == 32 && numVerts == 25 && widescreen::WideMenusOn()) {
        g_inside = true;
        g_doneThisFrame = true;
        Extend(d, base, minIdx, numVerts);
        g_inside = false;
    }
    return g_dipHook.Original<DIP_t>(d)(d, t, base, minIdx, numVerts, start, prims);
}

// Dungeon Siege II draws the heroes' portraits (lobby, character screen, HUD while the world loads) into the same back buffer while the
// wide front end is still on, in a scene of their own: the head's first draw is no menu scene and must keep its black background. Both
// portrait functions draw the head with one call.
using DrawHead_t = DWORD(__thiscall*)(void*, DWORD, DWORD, DWORD);
DWORD __fastcall HookDrawHead(void* go, void*, DWORD a, DWORD b, DWORD c) {
    g_inPortrait = true;
    const DWORD result = reinterpret_cast<DrawHead_t>(0x547010)(go, a, b, c);
    g_inPortrait = false;
    return result;
}

void InstallPortraitGuard() {
    static bool done = false;
    if (done) return;
    done = true;
    for (DWORD site : {0x4f2aa8, 0x4415fe})   // the HUD's, the character screens'
        ds2::RedirectCall(site, 0x547010, reinterpret_cast<DWORD>(HookDrawHead), "bwbackdrop: no menu sky behind a portrait");
}

}  // namespace

namespace widescreen::bwbackdrop {

// [Display] WideMenusBackdrop = hall | painted | mirror | edge | blur. Other values keep the original framing.
bool Setup(const char* value) {
    if (ds2::ExeKind() != ds2::Exe::BrokenWorld) return false;
    if (!_stricmp(value, "hall") || !_stricmp(value, "painted")) g_look = Look::Hall;
    else if (!_stricmp(value, "mirror")) g_look = Look::Mirror;
    else if (!_stricmp(value, "edge")) g_look = Look::Edge;
    else if (!_stricmp(value, "blur")) g_look = Look::Blur;
    else g_look = Look::Off;
    char e[4];
    g_logDetail = GetEnvironmentVariableA("DS2_BWBACKDROP_LOG", e, sizeof(e)) > 0;
    if (g_look != Look::Off) ds2::log().Write("bwbackdrop: wide menu backdrop look = %s", value);
    return g_look != Look::Off;
}

// Dungeon Siege II: fill the black beside the scene's sky (WideMenus on; DS2_WM_SKY=0 turns it off for comparison pictures).
bool SetupSky() {
    if (ds2::ExeKind() != ds2::Exe::Steam23) return false;
    char e[4];
    g_skyFill = !(GetEnvironmentVariableA("DS2_WM_SKY", e, sizeof(e)) > 0 && e[0] == '0');
    if (g_skyFill) {
        InstallPortraitGuard();
        ds2::log().Write("bwbackdrop: Dungeon Siege II wide menu sky fill on");
    }
    return g_skyFill;
}

void MenuArt(bool enabled,bool painted) { g_panorama=enabled;g_painted=painted; }
// The HD pack for the running game is installed. (Dungeon Siege II itself has no painted panel: the sides of its loading screen are the game's own wall, loadwall.h.)
bool HavePaintings() {
    wchar_t path[MAX_PATH];
    return ArtPath(ds2::ExeKind() == ds2::Exe::BrokenWorld ? kHallArt : L"Mods\\DS2Revival-HD", path) && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}
// [Display] LoadingDragons / HdFeatures: the pack's dragons beside the loading picture. False = they are wanted, but not installed.
bool LoadingDragons(bool on) {
    wchar_t path[MAX_PATH];
    g_dragonsOn = on && ArtPath(kDragonArt, path) && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
    if (g_dragonsOn && !g_dragons.texture) g_dragons.tried = false;   // (installed while the game runs)
    return g_dragonsOn || !on;
}
bool DragonsOn() { return g_dragonsOn; }
bool Loading(IDirect3DDevice9* d,int sw,int sh,bool cornerPanel) { return g_panorama && MakeLoading(d,sw,sh,cornerPanel); }
// [Display] LoadingFit=wall, or off with the dragons: the same screen in every Mode; the game has drawn its picture in the middle.
bool LoadingWall(IDirect3DDevice9* d) { return MakeLoading(d,800,600,false); }
bool Drawn() { return g_restoreFrame; }
void EndLoading() { if (g_frameTex && !g_restoreFrame) ReleaseFrame(); }
void Restore(IDirect3DDevice9* d) {
    if(!g_restoreFrame)return;
    g_restoreFrame=false;
    IDirect3DSurface9* bb=nullptr;
    if(g_frameSurf&&SUCCEEDED(d->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&bb))){
        d->StretchRect(g_frameSurf,nullptr,bb,nullptr,D3DTEXF_NONE);
        bb->Release();
    }
}
void ReleaseAll() {
    ReleaseFrame();
    g_hall.Release();
    g_wall.Release();
    g_dragons.Release();
    g_rim = {};
    ReleaseBlur();
    if (g_state) g_state->Release();
    g_state = nullptr;
}

void DeviceCreated(IDirect3DDevice9* dev) {
    ReleaseAll();
    if (g_look != Look::Off || g_skyFill) g_dipHook.Install(dev);
}

void Frame(IDirect3DDevice9* dev) {
    g_doneThisFrame = false;
    if ((g_look != Look::Off || g_skyFill) && g_dipHook.Installed()) g_dipHook.Install(dev);
}

}  // namespace widescreen::bwbackdrop
