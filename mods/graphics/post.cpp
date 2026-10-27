// Post-processing of the 3D world ([Graphics] AntiAliasing=smaa (default) | off, Sharpen, SSAO), DS2Graphics.
// Runs once per frame at the start of the interface pass (the shared hub's world-finished point, the radar call, sub_4783cf+0x19 /
// BW sub_480348+0x19): the back buffer then holds the finished 3D world (terrain, objects, effects, selection
// rings) and nothing of the interface yet - the names/health bars above heads, the HUD and all text come later,
// so they stay sharp. SMAA 1x (mods/graphics/smaa, MIT): the back buffer is copied to a texture, then edge
// detection -> blending weights -> neighbourhood blending back into the back buffer, all with our own shaders and
// a state block around them.
#include "../common/patch.h"
#include <d3d9.h>
#include <cstring>
#include "smaa/AreaTex.h"
#include "smaa/SearchTex.h"
#include "smaa/smaa_shaders.h"
#include "ssao/ssao_shaders.h"
#include "cas/cas_shaders.h"
#include <cstdlib>

namespace gfx::tweaks {
void BypassFiltering(bool on);
}

namespace {

bool g_enabled = true;
bool g_failed = false;
IDirect3DDevice9* g_device = nullptr;
UINT g_w = 0, g_h = 0;
IDirect3DTexture9 *g_color = nullptr, *g_edges = nullptr, *g_blend = nullptr, *g_area = nullptr, *g_search = nullptr;
IDirect3DSurface9 *g_colorS = nullptr, *g_edgesS = nullptr, *g_blendS = nullptr;
IDirect3DVertexShader9 *g_edgeVS = nullptr, *g_blendVS = nullptr, *g_neighborVS = nullptr;
IDirect3DPixelShader9 *g_edgePS = nullptr, *g_blendPS = nullptr, *g_neighborPS = nullptr;
IDirect3DStateBlock9* g_state = nullptr;

// Sharpening ([Graphics] Sharpen=0..1, 0 = off): contrast-adaptive (cas/), after SMAA.
float g_sharpen = 0.0f;
IDirect3DVertexShader9* g_casVS = nullptr;
IDirect3DPixelShader9* g_casPS = nullptr;

// SSAO ([Graphics] SSAO=off|on|debug-depth|debug-ao, SSAORadius, SSAOIntensity): prototype, off by default.
enum class Ssao { Off, On, DebugDepth, DebugAo };
Ssao g_ssao = Ssao::Off;
float g_ssaoRadius = 1.5f, g_ssaoIntensity = 3.0f, g_ssaoFade = 150.0f;   // the camera sits 30-50 m away
IDirect3DTexture9* g_depth = nullptr;          // INTZ: the device's depth buffer, readable as a texture
IDirect3DSurface9* g_depthS = nullptr;
IDirect3DTexture9 *g_ao = nullptr, *g_ao2 = nullptr;
IDirect3DSurface9 *g_aoS = nullptr, *g_ao2S = nullptr;
IDirect3DVertexShader9* g_fullVS = nullptr;
IDirect3DPixelShader9 *g_aoPS = nullptr, *g_blurPS = nullptr, *g_applyPS = nullptr, *g_debugPS = nullptr;
bool g_ssaoFailed = false;
const D3DFORMAT kIntz = static_cast<D3DFORMAT>(MAKEFOURCC('I', 'N', 'T', 'Z'));

template <class T>
void Release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

// Size-dependent (default pool) resources: before a reset and when the back buffer size changes.
void ReleaseTargets() {
    Release(g_colorS), Release(g_edgesS), Release(g_blendS);
    Release(g_color), Release(g_edges), Release(g_blend);
    Release(g_aoS), Release(g_ao2S), Release(g_ao), Release(g_ao2);
    Release(g_state);
    g_w = g_h = 0;
}

// The INTZ depth lives as long as the device's depth buffer: until a reset or a new device.
void ReleaseDepth() { Release(g_depthS), Release(g_depth); }

void ReleaseAll() {
    ReleaseTargets();
    ReleaseDepth();
    Release(g_area), Release(g_search);
    Release(g_edgeVS), Release(g_blendVS), Release(g_neighborVS);
    Release(g_edgePS), Release(g_blendPS), Release(g_neighborPS);
    Release(g_fullVS), Release(g_aoPS), Release(g_blurPS), Release(g_applyPS), Release(g_debugPS);
    Release(g_casVS), Release(g_casPS);
}

// Replace the device's depth buffer with a same-sized INTZ texture (readable later). Done right after the
// device is created or reset, before the game can see the original surface, so whatever it saves and restores
// with Get/SetDepthStencilSurface is ours.
void SwapInReadableDepth(IDirect3DDevice9* dev) {
    if (g_ssao == Ssao::Off || g_ssaoFailed || !dev) return;
    IDirect3DSurface9* orig = nullptr;
    if (FAILED(dev->GetDepthStencilSurface(&orig)) || !orig) return;
    D3DSURFACE_DESC d{};
    orig->GetDesc(&d);
    orig->Release();
    if (d.MultiSampleType != D3DMULTISAMPLE_NONE) {   // an INTZ texture is single-sampled: no match for the targets
        ds2::log().Write("post: multisampled device, SSAO off");
        g_ssaoFailed = true;
        return;
    }
    HRESULT hr = dev->CreateTexture(d.Width, d.Height, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &g_depth, nullptr);
    if (SUCCEEDED(hr)) hr = g_depth->GetSurfaceLevel(0, &g_depthS);
    if (SUCCEEDED(hr)) hr = dev->SetDepthStencilSurface(g_depthS);
    if (FAILED(hr)) {
        ds2::log().Write("post: no readable depth (INTZ, 0x%08lX), SSAO off", static_cast<unsigned long>(hr));
        Release(g_depthS), Release(g_depth);
        g_ssaoFailed = true;
        return;
    }
    ds2::log().Write("post: depth buffer %ux%u replaced by a readable INTZ texture", d.Width, d.Height);
}

bool SsaoFail(const char* what, HRESULT hr) {
    ds2::log().Write("post: SSAO %s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
    g_ssaoFailed = true;
    return false;
}

bool CreateSsao(IDirect3DDevice9* dev, UINT w, UINT h) {
    HRESULT hr = S_OK;
    if (!g_fullVS && (FAILED(hr = dev->CreateVertexShader(g_ssaoFullscreenVS, &g_fullVS)) ||
                      FAILED(hr = dev->CreatePixelShader(g_ssaoAoPS, &g_aoPS)) ||
                      FAILED(hr = dev->CreatePixelShader(g_ssaoBlurPS, &g_blurPS)) ||
                      FAILED(hr = dev->CreatePixelShader(g_ssaoApplyPS, &g_applyPS)) ||
                      FAILED(hr = dev->CreatePixelShader(g_ssaoDebugPS, &g_debugPS))))
        return SsaoFail("shaders", hr);
    if (!g_ao && (FAILED(hr = dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_ao, nullptr)) ||
                  FAILED(hr = dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_ao2, nullptr)) ||
                  FAILED(hr = g_ao->GetSurfaceLevel(0, &g_aoS)) || FAILED(hr = g_ao2->GetSurfaceLevel(0, &g_ao2S))))
        return SsaoFail("targets", hr);
    return true;
}

void Fail(const char* what, HRESULT hr) {
    ds2::log().Write("post: %s failed (0x%08lX), anti-aliasing off", what, static_cast<unsigned long>(hr));
    g_failed = true;
    ReleaseAll();
}

// A managed texture filled row by row from tightly packed data.
HRESULT LookupTexture(IDirect3DDevice9* dev, UINT w, UINT h, D3DFORMAT fmt, const unsigned char* data, UINT pitch,
                      IDirect3DTexture9** out) {
    HRESULT hr = dev->CreateTexture(w, h, 1, 0, fmt, D3DPOOL_MANAGED, out, nullptr);
    if (FAILED(hr)) return hr;
    D3DLOCKED_RECT lr;
    hr = (*out)->LockRect(0, &lr, nullptr, 0);
    if (FAILED(hr)) return hr;
    for (UINT y = 0; y < h; ++y) std::memcpy(static_cast<BYTE*>(lr.pBits) + y * lr.Pitch, data + y * pitch, pitch);
    return (*out)->UnlockRect(0);
}

bool CreateShared(IDirect3DDevice9* dev) {
    if (g_neighborPS) return true;
    HRESULT hr;
    // AreaTex is RG8; Direct3D 9 has no RG8 texture format: A8L8 holds R in L and G in A (SMAA_HLSL_3 reads .ra).
    if (FAILED(hr = LookupTexture(dev, AREATEX_WIDTH, AREATEX_HEIGHT, D3DFMT_A8L8, areaTexBytes, AREATEX_PITCH, &g_area)))
        return Fail("area texture", hr), false;
    if (FAILED(hr = LookupTexture(dev, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, D3DFMT_L8, searchTexBytes, SEARCHTEX_PITCH, &g_search)))
        return Fail("search texture", hr), false;
    if (FAILED(hr = dev->CreateVertexShader(g_smaaEdgeVS, &g_edgeVS)) ||
        FAILED(hr = dev->CreateVertexShader(g_smaaBlendVS, &g_blendVS)) ||
        FAILED(hr = dev->CreateVertexShader(g_smaaNeighborVS, &g_neighborVS)) ||
        FAILED(hr = dev->CreatePixelShader(g_smaaEdgePS, &g_edgePS)) ||
        FAILED(hr = dev->CreatePixelShader(g_smaaBlendPS, &g_blendPS)) ||
        FAILED(hr = dev->CreatePixelShader(g_smaaNeighborPS, &g_neighborPS)) ||
        FAILED(hr = dev->CreateVertexShader(g_casFullscreenVS, &g_casVS)) ||
        FAILED(hr = dev->CreatePixelShader(g_casSharpenPS, &g_casPS)))
        return Fail("shaders", hr), false;
    return true;
}

bool CreateTargets(IDirect3DDevice9* dev, UINT w, UINT h, D3DFORMAT colorFormat) {
    if (g_state && g_w == w && g_h == h) return true;
    ReleaseTargets();
    HRESULT hr;
    if (FAILED(hr = dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, colorFormat, D3DPOOL_DEFAULT, &g_color, nullptr)) ||
        FAILED(hr = dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_edges, nullptr)) ||
        FAILED(hr = dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_blend, nullptr)) ||
        FAILED(hr = g_color->GetSurfaceLevel(0, &g_colorS)) || FAILED(hr = g_edges->GetSurfaceLevel(0, &g_edgesS)) ||
        FAILED(hr = g_blend->GetSurfaceLevel(0, &g_blendS)) || FAILED(hr = dev->CreateStateBlock(D3DSBT_ALL, &g_state)))
        return Fail("render targets", hr), false;
    g_w = w, g_h = h;
    ds2::log().Write("post: %s at %ux%u", g_enabled ? "SMAA 1x" : "no anti-aliasing", w, h);
    if (g_sharpen > 0) ds2::log().Write("post: sharpening %.2f", g_sharpen);
    return true;
}

struct QuadVertex {
    float x, y, z, w, u, v;
};

void Sampler(IDirect3DDevice9* dev, DWORD s, IDirect3DBaseTexture9* tex, D3DTEXTUREFILTERTYPE filter) {
    dev->SetTexture(s, tex);
    dev->SetSamplerState(s, D3DSAMP_MINFILTER, filter);
    dev->SetSamplerState(s, D3DSAMP_MAGFILTER, filter);
    dev->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, FALSE);
}

void Pass(IDirect3DDevice9* dev, IDirect3DSurface9* target, bool clear, IDirect3DVertexShader9* vs, IDirect3DPixelShader9* ps) {
    static const QuadVertex quad[4] = {{-1, 1, 0, 1, 0, 0}, {1, 1, 0, 1, 1, 0}, {-1, -1, 0, 1, 0, 1}, {1, -1, 0, 1, 1, 1}};
    dev->SetRenderTarget(0, target);
    if (clear) dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    dev->SetVertexShader(vs);
    dev->SetPixelShader(ps);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(QuadVertex));
}

}  // namespace

namespace gfx::post {

bool Wanted(const ds2::Ini& ini) {
    char v[16];
    ini.String("Graphics", "AntiAliasing", "smaa", v, sizeof(v), "Display");
    g_enabled = _stricmp(v, "smaa") == 0;
    ini.String("Graphics", "SSAO", "off", v, sizeof(v), "Display");
    g_ssao = _stricmp(v, "on") == 0 ? Ssao::On : _stricmp(v, "debug-depth") == 0 ? Ssao::DebugDepth
           : _stricmp(v, "debug-ao") == 0 ? Ssao::DebugAo : Ssao::Off;
    char f[16];
    ini.String("Graphics", "SSAORadius", "1.5", f, sizeof(f), "Display");
    g_ssaoRadius = static_cast<float>(std::atof(f));
    ini.String("Graphics", "SSAOIntensity", "3.0", f, sizeof(f), "Display");
    g_ssaoIntensity = static_cast<float>(std::atof(f));
    ini.String("Graphics", "Sharpen", "0.2", f, sizeof(f), "Display");
    g_sharpen = static_cast<float>(std::atof(f));
    if (g_sharpen > 1.0f) g_sharpen = 1.0f;
    return g_enabled || g_sharpen > 0 || g_ssao != Ssao::Off;
}

void DeviceCreated(IDirect3DDevice9* dev) {
    ReleaseAll();
    g_device = dev;
    SwapInReadableDepth(dev);
}

void BeforeReset() {
    ReleaseTargets();
    ReleaseDepth();
}

void AfterReset(IDirect3DDevice9* dev) {
    if (dev == g_device) SwapInReadableDepth(dev);
}

// The 3D world is finished and the interface not drawn yet: anti-alias the back buffer.
void RunSsao(IDirect3DDevice9* dev, IDirect3DSurface9* bb, const D3DSURFACE_DESC& desc);

void WorldDone(IDirect3DDevice9* dev) {
    if (!dev || dev != g_device) return;
    if (g_ssao != Ssao::Off && g_depth && !g_ssaoFailed) {
        IDirect3DSurface9* target = nullptr;
        if (SUCCEEDED(dev->GetRenderTarget(0, &target))) {
            D3DSURFACE_DESC d{};
            target->GetDesc(&d);
            if (CreateShared(dev) && CreateTargets(dev, d.Width, d.Height, d.Format) && CreateSsao(dev, d.Width, d.Height))
                RunSsao(dev, target, d);
            target->Release();
        }
    }
    bool sharpen = g_sharpen > 0;
    if ((!g_enabled && !sharpen) || g_failed) return;
    IDirect3DSurface9* bb = nullptr;
    if (FAILED(dev->GetRenderTarget(0, &bb))) return;
    D3DSURFACE_DESC desc{};
    bb->GetDesc(&desc);
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE || !CreateShared(dev) || !CreateTargets(dev, desc.Width, desc.Height, desc.Format)) {
        bb->Release();
        return;
    }
    g_state->Capture();
    gfx::tweaks::BypassFiltering(true);
    dev->StretchRect(bb, nullptr, g_colorS, nullptr, D3DTEXF_NONE);
    const float metrics[4] = {1.0f / desc.Width, 1.0f / desc.Height, static_cast<float>(desc.Width), static_cast<float>(desc.Height)};
    dev->SetVertexShaderConstantF(0, metrics, 1);
    dev->SetPixelShaderConstantF(0, metrics, 1);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetFVF(D3DFVF_XYZW | D3DFVF_TEX1);
    IDirect3DTexture9* sharpenFrom = g_color;
    if (g_enabled) {
        Sampler(dev, 0, g_color, D3DTEXF_LINEAR);
        Pass(dev, g_edgesS, true, g_edgeVS, g_edgePS);
        Sampler(dev, 0, nullptr, D3DTEXF_LINEAR);
        Sampler(dev, 1, g_edges, D3DTEXF_LINEAR);
        Sampler(dev, 2, g_area, D3DTEXF_LINEAR);
        Sampler(dev, 3, g_search, D3DTEXF_POINT);
        Pass(dev, g_blendS, true, g_blendVS, g_blendPS);
        Sampler(dev, 1, nullptr, D3DTEXF_LINEAR);
        Sampler(dev, 0, g_color, D3DTEXF_LINEAR);
        Sampler(dev, 4, g_blend, D3DTEXF_LINEAR);
        // with sharpening, the anti-aliased image goes to the edges texture (done with by now), then sharpened back
        Pass(dev, sharpen ? g_edgesS : bb, false, g_neighborVS, g_neighborPS);
        Sampler(dev, 4, nullptr, D3DTEXF_LINEAR);
        sharpenFrom = g_edges;
    }
    if (sharpen) {
        const float peak[4] = {-1.0f / (8.0f - 3.0f * g_sharpen), 0, 0, 0};   // -1 / lerp(8, 5, sharpness)
        dev->SetPixelShaderConstantF(1, peak, 1);
        Sampler(dev, 0, sharpenFrom, D3DTEXF_POINT);
        Pass(dev, bb, false, g_casVS, g_casPS);
    }
    for (DWORD s = 0; s < 5; ++s) dev->SetTexture(s, nullptr);
    gfx::tweaks::BypassFiltering(false);
    g_state->Apply();   // render target 0 is the back buffer again (last pass); the viewport is the game's
    bb->Release();
}

}  // namespace gfx::post

namespace gfx::post {

// SSAO on the finished world: occlusion from the INTZ depth, two depth-aware blur passes, then multiplied into
// the back buffer (blend zero, source colour). The depth texture is unbound as depth while it is sampled.
void RunSsao(IDirect3DDevice9* dev, IDirect3DSurface9* bb, const D3DSURFACE_DESC& desc) {
    D3DMATRIX p{};
    if (FAILED(dev->GetTransform(D3DTS_PROJECTION, &p)) || p._34 == 0.0f) return;   // not a perspective view
    g_state->Capture();
    gfx::tweaks::BypassFiltering(true);
    IDirect3DSurface9* depth = nullptr;
    dev->GetDepthStencilSurface(&depth);
    dev->SetDepthStencilSurface(nullptr);
    const float metrics[4] = {1.0f / desc.Width, 1.0f / desc.Height, static_cast<float>(desc.Width), static_cast<float>(desc.Height)};
    const float projTerms[4] = {p._11, p._22, p._33, p._43};
    const float params[4] = {g_ssaoRadius, g_ssaoIntensity, 0.05f, g_ssaoFade};
    const float dbg[4] = {g_ssao == Ssao::DebugDepth ? 1.0f : 0.0f, 0, 0, 0};
    dev->SetVertexShaderConstantF(0, metrics, 1);
    dev->SetPixelShaderConstantF(0, metrics, 1);
    dev->SetPixelShaderConstantF(1, projTerms, 1);
    dev->SetPixelShaderConstantF(2, params, 1);
    dev->SetPixelShaderConstantF(4, dbg, 1);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetFVF(D3DFVF_XYZW | D3DFVF_TEX1);
    Sampler(dev, 0, g_depth, D3DTEXF_POINT);
    if (g_ssao != Ssao::DebugDepth) {
        Pass(dev, g_aoS, false, g_fullVS, g_aoPS);
        Sampler(dev, 1, g_ao, D3DTEXF_POINT);
        const float h[4] = {1.0f / desc.Width, 0, 0, 0}, v[4] = {0, 1.0f / desc.Height, 0, 0};
        dev->SetPixelShaderConstantF(3, h, 1);
        Pass(dev, g_ao2S, false, g_fullVS, g_blurPS);
        Sampler(dev, 1, g_ao2, D3DTEXF_POINT);
        dev->SetPixelShaderConstantF(3, v, 1);
        Pass(dev, g_aoS, false, g_fullVS, g_blurPS);
        Sampler(dev, 1, g_ao, D3DTEXF_POINT);
    }
    if (g_ssao == Ssao::On) {
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
        dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        Pass(dev, bb, false, g_fullVS, g_applyPS);
    } else {
        Pass(dev, bb, false, g_fullVS, g_debugPS);
    }
    for (DWORD s = 0; s < 2; ++s) dev->SetTexture(s, nullptr);
    dev->SetDepthStencilSurface(depth);
    if (depth) depth->Release();
    gfx::tweaks::BypassFiltering(false);
    g_state->Apply();
}

}  // namespace gfx::post
