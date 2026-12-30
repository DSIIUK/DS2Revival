// Post-processing of the 3D world ([Graphics] AntiAliasing=smaa | msaa2|msaa4|msaa8 [+smaa] | ssaa4 | off, Sharpen, SSAO), DS2Graphics.
// Runs once per frame at the start of the interface pass (the shared hub's world-finished point, the radar call, sub_4783cf+0x19 /
// BW sub_480348+0x19): the back buffer then holds the finished 3D world (terrain, objects, effects, selection
// rings) and nothing of the interface yet - the names/health bars above heads, the HUD and all text come later,
// so they stay sharp. SMAA 1x (mods/postfx/smaa, MIT): the back buffer is copied to a texture, then edge
// detection -> blending weights -> neighbourhood blending back into the back buffer, all with our own shaders and
// a state block around them.
//
// MSAA (msaa2/4/8): the device itself stays single-sampled (a multisampled swap chain makes the game fail in its own
// GetBackBuffer). Instead, at the first depth clear of a world frame, render target 0 and the depth buffer are swapped for
// multisampled twins of the same size and format; the game draws the whole world into them (explicit SetRenderTarget /
// SetDepthStencilSurface calls that name the back buffer or its depth buffer are redirected while the world is drawn). At the
// world-finished point the target is resolved (StretchRect) into the real back buffer - or into the SMAA/sharpening input - and
// the real back buffer and depth are bound again, so everything after (interface layer, photo mode, Present) sees an ordinary
// single-sampled device. Any failure falls back to SMAA for that frame / device.
//
// SSAO with MSAA: the occlusion needs a single-sampled depth, which a multisampled depth buffer cannot give (Direct3D 9 cannot read it).
// ChooseDepthSource tries RESZ, NVIDIA's own copy (nvdepth.h) and the copy command (depthcopy.h) before repeating depth-writing draws.
// SSAA is single-sampled at twice the width and height. Read its depth directly when the driver allows it.
#include "../common/hdfeatures.h"
#include "../common/patch.h"
#include "../common/vtable_hook.h"
#include <d3d9.h>
#include <cmath>
#include <cstring>
#include "smaa/AreaTex.h"
#include "smaa/SearchTex.h"
#include "smaa/smaa_shaders.h"
#include "ssao/ssao_shaders.h"
#include "cas/cas_shaders.h"
#include "surface.h"
#include "surface_shaders.h"
#include <vector>
#include <cstdlib>
#include <string>
#include <cctype>
#include "depthcopy.h"
#include "nvdepth.h"

namespace gfx::tweaks {
void BypassFiltering(bool on);
}
namespace gfx::post {
void MenuAa(IDirect3DDevice9* dev);
}

namespace {

bool g_enabled = true;    // SMAA wanted (AntiAliasing=smaa or msaaN+smaa)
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

// SSAO ([Graphics] SSAO=on|lit|off|debug-depth|debug-ao|debug-zpack, SSAORadius, SSAOIntensity): on by default since 1.5.3; 1.0 / 6.0 since 1.5.7 (2.5 / 4.5 darkened walls and floor around characters).
// debug-zpack writes the linear view depth as a 24-bit number into RGB (1/65536 m units, white = nothing drawn) for offline tools;
// use it with AntiAliasing=off and Sharpen=0 (those passes would blend the packed values). The projection is logged once.
enum class Ssao { Off, On, Lit, DebugDepth, DebugAo, DebugZPack };
Ssao g_ssao = Ssao::Off;
bool g_merge = true;   // (tests: the shadows through the back buffer, as up to v1.6.3-beta5)
float g_ssaoRadius = 1.0f, g_ssaoIntensity = 6.0f, g_ssaoFade = 150.0f;   // the camera sits 30-50 m away
IDirect3DTexture9* g_depth = nullptr;          // INTZ: the device's depth buffer, readable as a texture
IDirect3DSurface9* g_depthS = nullptr;
IDirect3DTexture9 *g_ao = nullptr, *g_ao2 = nullptr, *g_far = nullptr;
IDirect3DSurface9 *g_aoS = nullptr, *g_ao2S = nullptr, *g_farS = nullptr;
D3DFORMAT g_aoFormat = D3DFMT_UNKNOWN;
IDirect3DVertexShader9* g_fullVS = nullptr;
IDirect3DPixelShader9 *g_aoPS = nullptr, *g_farPS = nullptr, *g_blurSeenPS = nullptr, *g_darkenPS = nullptr, *g_blurPS = nullptr, *g_applyPS = nullptr, *g_debugPS = nullptr;
IDirect3DPixelShader9* g_depthPS = nullptr;
bool g_ssaoFailed = false;
const D3DFORMAT kIntz = static_cast<D3DFORMAT>(MAKEFOURCC('I', 'N', 'T', 'Z'));
const D3DFORMAT kResz = static_cast<D3DFORMAT>(MAKEFOURCC('R', 'E', 'S', 'Z'));
D3DFORMAT g_depthOrigFormat = D3DFMT_UNKNOWN;   // the format of the depth buffer the INTZ texture replaced (the multisampled twin uses it)
// The surface itself, kept only when the swap was made in the middle of a device's life (SSAO switched on from the settings page): the game
// may have taken a reference to it before, so a later SetDepthStencilSurface with it is answered with the INTZ surface.
IDirect3DSurface9* g_depthOrig = nullptr;
// SSAO with MSAA: where the single-sampled depth comes from while the world is drawn into the multisampled targets.
//   Resz: the multisampled depth is resolved into the INTZ texture with the RESZ vendor call (AMD, Intel, DXVK);
//   NvApi: the same with a call of NVIDIA's driver (nvdepth.h);
//   Copy: with the ordinary copy command (depthcopy.h: DXVK on an NVIDIA card);
//   Replay: every world draw that writes depth is drawn a second time into the native INTZ depth;
//   Same / Enlarged: the world is drawn with the INTZ depth itself, at native size or twice that.
enum class DepthSource { None, Resz, NvApi, Copy, Replay, Same, Enlarged };
const char* const kDepthSource[] = {"none", "RESZ", "NVAPI", "copy command", "replay", "the same buffer", "enlarged INTZ"};
DepthSource g_msDepth = DepthSource::None;
IDirect3DSurface9* g_twinRt = nullptr;          // (experiment) a smaller colour target for the repeated draws
const DWORD kReszCode = 0x7FA05000;             // D3DRS_POINTSIZE value that triggers the RESZ resolve
int g_twinDraws = 0, g_twinClears = 0;          // this frame's repeated draws / clears (logged for the first frames)
long long g_twinTicks = 0;                      // this frame's CPU time in the repeats (QueryPerformanceCounter ticks)
struct TwinTimer {
    LARGE_INTEGER t0;
    TwinTimer() { QueryPerformanceCounter(&t0); }
    ~TwinTimer() {
        LARGE_INTEGER t1;
        QueryPerformanceCounter(&t1);
        g_twinTicks += t1.QuadPart - t0.QuadPart;
    }
};

template <class T>
void Release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

// ---- MSAA ([Graphics] AntiAliasing=msaa2|msaa4|msaa8, optionally +smaa) --------------------------------------------------------
int g_msaa = 0;                       // requested sample count, 0 = none
// AntiAliasing=off and smaa with contact shadows: the world goes into a target of ours all the same, without multisampling, for the alpha channel
// that keeps the shadows under smoke (veil.h) and for leaving faded trees out of their depth. The back buffer has no alpha.
bool g_plain = false;
bool OwnTarget() { return g_msaa > 0 || g_plain; }
// Front end (the menu device: hero selection / creation 3D scenes): SMAA on the scene, drawn before its interface. The game draws a
// frame as: clear, background (indexed draws), clear depth (+ the hero's viewport rect), hero (indexed draws), then the interface and
// particles (non-indexed draws). The pass runs at the first non-indexed draw that follows the hero. (MSAA does not work there: with
// a multisampled target the interface draws of this scene vanish, see the handoff.)
bool g_menuAa = false;
bool g_menuArmed = false, g_menuPending = false;
bool g_msFailed = false;              // set up refused on this device: SMAA instead
IDirect3DDevice9* g_worldDev = nullptr;   // the device that has run the world-finished point (menus stay single-sampled)
struct MsTargets {
    IDirect3DSurface9 *rt = nullptr, *ds = nullptr;   // multisampled colour and depth
    IDirect3DSurface9 *bb = nullptr, *depth = nullptr; // the device's real back buffer and depth surface (references held)
    IDirect3DSurface9* second = nullptr;   // (g_plain) the world's depth from the first faded model of a frame on: SplitDepth
    IDirect3DTexture9* enlarged = nullptr; // SSAA: owns level zero (ds)
    IDirect3DVertexShader9* screenVS = nullptr;
    bool readFailed = false;
    bool drewEnlarged = false;
    int loggedFrames = 0;
    int samples = 0;
} g_ms;
enum class Phase { Idle, World, Done };   // Idle: between frames; World: the world is drawn into g_ms; Done: world-finished passed
Phase g_phase = Phase::Idle;
bool g_inPortrait = false;   // the game draws a portrait into the back buffer: its clear does not start the multisampled world
bool g_rtMs = false;                  // render target 0 is g_ms.rt right now
int g_worldDraws = 0;                 // draws of this frame that went into it so far
bool g_dsDefault = false;             // the bound depth surface is the game's default one (g_ms.depth or its twin g_ms.ds)
bool g_internal = false;              // our own device calls: not redirected
bool g_faded = false;                 // the game draws a model that it has faded out in front of the hero (HookWorldModel)
bool g_depthTaken = false;            // this frame's single-sampled depth was made before the first faded model; later draws are repeated into it
bool g_worldPass = false;             // between a Present and the next world-finished point: the 3D world is being drawn
bool g_msLogged = false;
bool g_surfaceLighting = false;
#include "cutout.h"
#include "supersample.h"

using SetRenderTarget_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
using SetDepthStencilSurface_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*);
using Clear_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
HRESULT STDMETHODCALLTYPE HookSetRenderTarget(IDirect3DDevice9* dev, DWORD index, IDirect3DSurface9* surface);
HRESULT STDMETHODCALLTYPE HookSetDepthStencilSurface(IDirect3DDevice9* dev, IDirect3DSurface9* surface);
HRESULT STDMETHODCALLTYPE HookClear(IDirect3DDevice9* dev, DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil);
ds2::VtableHook g_setRtHook(37, reinterpret_cast<void*>(HookSetRenderTarget));
ds2::VtableHook g_setDsHook(39, reinterpret_cast<void*>(HookSetDepthStencilSurface));
ds2::VtableHook g_clearHook(43, reinterpret_cast<void*>(HookClear));
HRESULT STDMETHODCALLTYPE HookDrawPrimitive(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT start, UINT count);
HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitive(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT numVerts, UINT startIdx, UINT count);
HRESULT STDMETHODCALLTYPE HookDrawPrimitiveUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT count, const void* v, UINT stride);
HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitiveUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT minIdx, UINT numVerts, UINT count, const void* idx, D3DFORMAT f, const void* v, UINT stride);
ds2::VtableHook g_dpHook(81, reinterpret_cast<void*>(HookDrawPrimitive));
ds2::VtableHook g_dipHook(82, reinterpret_cast<void*>(HookDrawIndexedPrimitive));
ds2::VtableHook g_dpuHook(83, reinterpret_cast<void*>(HookDrawPrimitiveUP));
ds2::VtableHook g_dipuHook(84, reinterpret_cast<void*>(HookDrawIndexedPrimitiveUP));


// Contact shadows under smoke and spells: veil.h.
bool g_veilWanted = true;      // (tests: the live key [Graphics] SSAOVeil, not in the ini)
bool g_inEffect = false;       // the game draws an effect (the two calls in RenderScene), or everything behind the world pass
struct {
    bool target = false;       // the multisampled target has the alpha channel
    bool on = false;           // an effect was drawn in this frame
    int draws = 0;             // since the first effect
} g_veil;

// Size-dependent (default pool) resources: before a reset and when the back buffer size changes.
namespace radiance { void ReleaseResources(); }
void ReleaseTargets() {
    radiance::ReleaseResources();
    Release(g_colorS), Release(g_edgesS), Release(g_blendS);
    Release(g_color), Release(g_edges), Release(g_blend);
    Release(g_farS), Release(g_far), Release(g_aoS), Release(g_ao2S), Release(g_ao), Release(g_ao2);
    Release(g_state);
    g_w = g_h = 0;
}

// The INTZ depth lives as long as the device's depth buffer: until a reset or a new device.
void ReleaseDepth() { Release(g_depthS), Release(g_depth), Release(g_depthOrig); }

// Gives the device its own render target and depth surface back (if ours are bound) and lets go of the multisampled ones.
void ReleaseMs(bool unbind) {
    if (unbind && g_rtMs && g_worldDev && g_ms.bb) {
        g_internal = true;
        g_worldDev->SetRenderTarget(0, g_ms.bb);
        if (g_ms.depth) g_worldDev->SetDepthStencilSurface(g_ms.depth);
        g_internal = false;
    }
    nvdepth::Release();
    depthcopy::Release();
    Release(g_ms.rt), Release(g_ms.ds), Release(g_ms.bb), Release(g_ms.depth), Release(g_ms.second), Release(g_twinRt);
    Release(g_ms.enlarged), Release(g_ms.screenVS);
    g_ms = {};
    g_depthTaken = false;
    g_msDepth = DepthSource::None;
    g_veil = {};
    g_rtMs = false;
    g_dsDefault = false;
    g_phase = Phase::Idle;
}

void ReleaseSsaoShaders() {
    Release(g_fullVS), Release(g_aoPS), Release(g_farPS), Release(g_blurSeenPS), Release(g_darkenPS), Release(g_blurPS), Release(g_applyPS), Release(g_debugPS), Release(g_depthPS);
}

void ReleaseAll() {
    gfx::surface::ReleaseAll();
    cutout::ReleaseAll();
    ReleaseTargets();
    ReleaseDepth();
    Release(g_area), Release(g_search);
    Release(g_edgeVS), Release(g_blendVS), Release(g_neighborVS);
    Release(g_edgePS), Release(g_blendPS), Release(g_neighborPS);
    ReleaseSsaoShaders();
    Release(g_casVS), Release(g_casPS);
}

// Replace the device's depth buffer with a same-sized INTZ texture (readable later). Done right after the
// device is created or reset, before the game can see the original surface, so whatever it saves and restores
// with Get/SetDepthStencilSurface is ours. midGame: the game has seen it already (SSAO switched on live, between two frames).
void SwapInReadableDepth(IDirect3DDevice9* dev, bool midGame = false) {
    if (g_ssao == Ssao::Off || g_ssaoFailed || !dev || g_depth) return;
    IDirect3DSurface9* orig = nullptr;
    if (FAILED(dev->GetDepthStencilSurface(&orig)) || !orig) return;
    D3DSURFACE_DESC d{};
    orig->GetDesc(&d);
    if (midGame) {   // only the device's own depth buffer is replaced, not whatever pass left its one bound
        IDirect3DSurface9* bb = nullptr;
        D3DSURFACE_DESC b{};
        if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb) bb->GetDesc(&b);
        Release(bb);
        if (b.Width != d.Width || b.Height != d.Height) {
            ds2::log().Write("post: the bound depth buffer is not the screen's: SSAO from the next loading screen");
            orig->Release();
            return;
        }
        g_depthOrig = orig;   // (the reference is kept)
    } else {
        orig->Release();
    }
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
        ReleaseDepth();
        g_ssaoFailed = true;
        return;
    }
    g_depthOrigFormat = d.Format;
    ds2::log().Write("post: depth buffer %ux%u replaced by a readable INTZ texture", d.Width, d.Height);
}

bool SsaoFail(const char* what, HRESULT hr) {
    ds2::log().Write("post: SSAO %s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
    g_ssaoFailed = true;
    return false;
}

bool CanDrawTo(IDirect3DDevice9* dev, D3DFORMAT format) {
    IDirect3D9* d3d = nullptr;
    D3DDEVICE_CREATION_PARAMETERS cp{};
    D3DDISPLAYMODE mode{};
    if (FAILED(dev->GetDirect3D(&d3d)) || !d3d) return false;
    const bool ok = SUCCEEDED(dev->GetCreationParameters(&cp)) && SUCCEEDED(d3d->GetAdapterDisplayMode(cp.AdapterOrdinal, &mode)) &&
                    SUCCEEDED(d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, mode.Format, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, format));
    d3d->Release();
    return ok;
}

// The samples around a pixel read the view distance from a small map with one pixel out of each step x step block. They lie 7 to 200 pixels away from it, so in the
// full depth buffer nearly every one is a cache miss: 1.7 ms of a 3840x2160 frame on an RTX 4070, 0.6 ms with the map, same picture
// (docs/architecture/graphics.md). One pixel in 540 lines: 4 at 2160, 3 at 1440, 2 at 1080, 1 (the full size) at 720.
int g_farStep = 1;
int FarStep(UINT h) {
    static const int fixed = [] {
        char v[8] = "";
        GetEnvironmentVariableA("DS2_SSAO_STEP", v, sizeof(v));   // for comparisons
        return std::atoi(v);
    }();
    const int step = fixed > 0 ? fixed : static_cast<int>((h + 270) / 540);
    return step < 1 ? 1 : step > 4 ? 4 : step;
}
UINT FarSize(UINT size, int step) { return (size + step - 1) / step; }

bool CreateSsao(IDirect3DDevice9* dev, UINT w, UINT h) {
    HRESULT hr = S_OK;
    if (!g_fullVS && (FAILED(hr = dev->CreateVertexShader(g_ssaoFullscreenVS, &g_fullVS)) ||
                      FAILED(hr = dev->CreatePixelShader(g_ssaoAoPS, &g_aoPS)) ||
                      FAILED(hr = dev->CreatePixelShader(g_ssaoFarPS, &g_farPS)) ||
                      FAILED(hr = dev->CreatePixelShader(g_ssaoBlurPS, &g_blurPS)) ||
                      FAILED(hr = dev->CreatePixelShader(g_ssaoBlurSeenPS, &g_blurSeenPS)) ||
                      FAILED(hr = dev->CreatePixelShader(g_ssaoDarkenPS, &g_darkenPS)) ||
                      FAILED(hr = dev->CreatePixelShader(g_ssaoDepthPS, &g_depthPS)) ||
                      FAILED(hr = dev->CreatePixelShader(g_ssaoApplyPS, &g_applyPS)) ||
                      FAILED(hr = dev->CreatePixelShader(g_ssaoDebugPS, &g_debugPS)))) {
        ReleaseSsaoShaders();
        return SsaoFail("shaders", hr);
    }
    // Occlusion, distance and (lit) two light terms. 16-bit floats, because the blur compares distances: 8 bits are steps of half a metre, too coarse
    // to stop it at the outline of a thing. Two channels take no more memory than the 8-bit format.
    D3DFORMAT format = g_ssao == Ssao::Lit ? D3DFMT_A16B16G16R16F : D3DFMT_G16R16F;
    if (!g_far) {
        g_farStep = FarStep(h);
        if (FAILED(hr = dev->CreateTexture(FarSize(w, g_farStep), FarSize(h, g_farStep), 1, D3DUSAGE_RENDERTARGET, D3DFMT_R32F, D3DPOOL_DEFAULT, &g_far, nullptr)) ||
            FAILED(hr = g_far->GetSurfaceLevel(0, &g_farS)))
            return SsaoFail("distance map", hr);
    }
    if (g_ao && g_aoFormat != format && g_aoFormat != D3DFMT_A8R8G8B8) Release(g_aoS), Release(g_ao2S), Release(g_ao), Release(g_ao2);
    if (!g_ao) {
        if (!CanDrawTo(dev, format)) format = D3DFMT_A8R8G8B8;
        if (FAILED(hr = dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, format, D3DPOOL_DEFAULT, &g_ao, nullptr)) ||
            FAILED(hr = dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, format, D3DPOOL_DEFAULT, &g_ao2, nullptr)) ||
            FAILED(hr = g_ao->GetSurfaceLevel(0, &g_aoS)) || FAILED(hr = g_ao2->GetSurfaceLevel(0, &g_ao2S)))
            return SsaoFail("targets", hr);
        g_aoFormat = format;
        ds2::log().Write("post: SSAO targets %ux%u, format %d", w, h, static_cast<int>(format));
    }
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

D3DFORMAT g_colorFormat = D3DFMT_UNKNOWN;

bool CreateTargets(IDirect3DDevice9* dev, UINT w, UINT h, D3DFORMAT colorFormat) {
    // (the working copy keeps the alpha of the world's target: veil.h)
    if (colorFormat == D3DFMT_X8R8G8B8 && g_veil.target) colorFormat = D3DFMT_A8R8G8B8;
    if (g_state && g_w == w && g_h == h && g_colorFormat == colorFormat) return true;
    ReleaseTargets();
    HRESULT hr;
    if (FAILED(hr = dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, colorFormat, D3DPOOL_DEFAULT, &g_color, nullptr)) ||
        FAILED(hr = dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_edges, nullptr)) ||
        FAILED(hr = dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_blend, nullptr)) ||
        FAILED(hr = g_color->GetSurfaceLevel(0, &g_colorS)) || FAILED(hr = g_edges->GetSurfaceLevel(0, &g_edgesS)) ||
        FAILED(hr = g_blend->GetSurfaceLevel(0, &g_blendS)) || FAILED(hr = dev->CreateStateBlock(D3DSBT_ALL, &g_state)))
        return Fail("render targets", hr), false;
    g_w = w, g_h = h, g_colorFormat = colorFormat;
    ds2::log().Write("post: %s at %ux%u", g_enabled ? "SMAA 1x" : ssaa::requested ? "SSAA resolve" :
                      g_msaa ? "MSAA resolve (SMAA until MSAA is active)" : "no anti-aliasing", w, h);
    if (g_sharpen > 0) ds2::log().Write("post: sharpening %.2f", g_sharpen);
    return true;
}

struct QuadVertex {
    float x, y, z, w, u, v;
};

bool Sampler(IDirect3DDevice9* dev, DWORD s, IDirect3DBaseTexture9* tex, D3DTEXTUREFILTERTYPE filter) {
    return SUCCEEDED(dev->SetTexture(s, tex)) &&
           SUCCEEDED(dev->SetSamplerState(s, D3DSAMP_MINFILTER, filter)) &&
           SUCCEEDED(dev->SetSamplerState(s, D3DSAMP_MAGFILTER, filter)) &&
           SUCCEEDED(dev->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_NONE)) &&
           SUCCEEDED(dev->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP)) &&
           SUCCEEDED(dev->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP)) &&
           SUCCEEDED(dev->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, FALSE));
}

// Whatever the game left set: a full-screen pass draws every pixel, unblended.
void PassStates(IDirect3DDevice9* dev) {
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
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetFVF(D3DFVF_XYZW | D3DFVF_TEX1);
}

bool Pass(IDirect3DDevice9* dev, IDirect3DSurface9* target, bool clear, IDirect3DVertexShader9* vs, IDirect3DPixelShader9* ps) {
    static const QuadVertex quad[4] = {{-1, 1, 0, 1, 0, 0}, {1, 1, 0, 1, 1, 0}, {-1, -1, 0, 1, 0, 1}, {1, -1, 0, 1, 1, 1}};
    if (FAILED(dev->SetRenderTarget(0, target))) return false;
    if (clear) dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    return SUCCEEDED(dev->SetVertexShader(vs)) && SUCCEEDED(dev->SetPixelShader(ps)) &&
           SUCCEEDED(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(QuadVertex)));
}

#include "gputime.h"
#include "radiance.h"
#include "veil.h"

// ---- MSAA: the multisampled twins of the back buffer and depth ----------------------------------------------------------------
// Highest supported sample count not above `want` for both formats (0 = none).
int SupportedSamples(IDirect3DDevice9* dev, D3DFORMAT color, D3DFORMAT depth, int want) {
    IDirect3D9* d3d = nullptr;
    D3DDEVICE_CREATION_PARAMETERS cp{};
    if (FAILED(dev->GetDirect3D(&d3d)) || !d3d) return 0;
    BOOL windowed = TRUE;
    IDirect3DSwapChain9* sc = nullptr;
    if (SUCCEEDED(dev->GetSwapChain(0, &sc)) && sc) {
        D3DPRESENT_PARAMETERS pp{};
        if (SUCCEEDED(sc->GetPresentParameters(&pp))) windowed = pp.Windowed;
        sc->Release();
    }
    int found = 0;
    if (SUCCEEDED(dev->GetCreationParameters(&cp))) {
        for (int n = want; n >= 2 && !found; n /= 2) {
            DWORD q1 = 0, q2 = 0;
            auto type = static_cast<D3DMULTISAMPLE_TYPE>(n);
            if (SUCCEEDED(d3d->CheckDeviceMultiSampleType(cp.AdapterOrdinal, cp.DeviceType, color, windowed, type, &q1)) &&
                SUCCEEDED(d3d->CheckDeviceMultiSampleType(cp.AdapterOrdinal, cp.DeviceType, depth, windowed, type, &q2)))
                found = n;
        }
    }
    d3d->Release();
    return found;
}

// Both tests change the targets, which the state block does not save.
bool TestDepthSource(IDirect3DDevice9* dev) {
    IDirect3DSurface9 *rt = nullptr, *ds = nullptr;
    D3DVIEWPORT9 vp{};
    RECT scissor{};
    IDirect3DStateBlock9* keep = nullptr;   // (its own: after a reset or a live change g_state is made only at the end of the first frame)
    if (FAILED(dev->GetRenderTarget(0, &rt))) return false;
    if (FAILED(dev->GetDepthStencilSurface(&ds)) || FAILED(dev->GetViewport(&vp)) || FAILED(dev->GetScissorRect(&scissor)) ||
        FAILED(dev->CreateStateBlock(D3DSBT_ALL, &keep))) {
        Release(rt), Release(ds);
        return false;
    }
    const bool internal = g_internal;
    g_internal = true;
    const bool works = g_ms.enlarged ? ssaa::TestDepth(dev) : depthcopy::Use(dev, g_ms.ds, g_depth);
    dev->SetDepthStencilSurface(nullptr);
    dev->SetRenderTarget(0, rt);
    dev->SetDepthStencilSurface(ds);
    keep->Apply();
    dev->SetViewport(&vp);
    dev->SetScissorRect(&scissor);
    g_internal = internal;
    Release(rt), Release(ds), Release(keep);
    return works;
}

bool EnlargedDepth(IDirect3DDevice9* dev, UINT w, UINT h) {
    if (!ssaa::requested || !g_depth || g_ssao == Ssao::Off || g_ssaoFailed) return false;
    char force[16] = {};
    if (GetEnvironmentVariableA("DS2_SSAO_DEPTH", force, sizeof(force)) && !_stricmp(force, "replay")) return false;
    HRESULT hr = dev->CreateTexture(w, h, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &g_ms.enlarged, nullptr);
    if (SUCCEEDED(hr)) hr = g_ms.enlarged->GetSurfaceLevel(0, &g_ms.ds);
    if (SUCCEEDED(hr)) hr = dev->CreateVertexShader(g_ssaoScreenVS, &g_ms.screenVS);
    if (SUCCEEDED(hr) && TestDepthSource(dev)) return true;
    if (FAILED(hr)) ds2::log().Write("post: SSAA enlarged INTZ setup failed (0x%08lX)", static_cast<unsigned long>(hr));
    Release(g_ms.ds), Release(g_ms.enlarged), Release(g_ms.screenVS);
    return false;
}

// DS2_SSAO_DEPTH=resz|copy|replay forces an MSAA path for testing.
DepthSource ChooseDepthSource(IDirect3DDevice9* dev, D3DFORMAT adapterFormat) {
    if (g_ssao == Ssao::Off || g_ssaoFailed || !g_depth) return DepthSource::None;
    if (ssaa::requested) {
        ds2::log().Write("post: SSAO with SSAA: depth by %s", g_ms.enlarged ? "enlarged INTZ" : "replay");
        return g_ms.enlarged ? DepthSource::Enlarged : DepthSource::Replay;
    }
    char forceBuf[16] = {};
    const char* force = GetEnvironmentVariableA("DS2_SSAO_DEPTH", forceBuf, sizeof(forceBuf)) ? forceBuf : nullptr;
    bool resz = false;
    IDirect3D9* d3d = nullptr;
    D3DDEVICE_CREATION_PARAMETERS cp{};
    D3DADAPTER_IDENTIFIER9 id{};
    if (SUCCEEDED(dev->GetDirect3D(&d3d)) && d3d) {
        if (SUCCEEDED(dev->GetCreationParameters(&cp))) {
            resz = SUCCEEDED(d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, adapterFormat, D3DUSAGE_RENDERTARGET, D3DRTYPE_SURFACE, kResz));
            d3d->GetAdapterIdentifier(cp.AdapterOrdinal, 0, &id);
        }
        d3d->Release();
    }
    if (force && !_stricmp(force, "replay")) resz = false;
    else if (force && !_stricmp(force, "resz")) resz = true;
    const bool nvidia = !resz && !force && id.VendorId == 0x10DE && nvdepth::Use(g_ms.ds, g_depth);
    if (force && !_stricmp(force, "copy")) resz = false;
    const bool copy = !resz && !nvidia && (!force || !_stricmp(force, "copy")) && TestDepthSource(dev);
    ds2::log().Write("post: SSAO with MSAA: depth by %s (RESZ %s; %s%s%s)", resz ? "RESZ resolve" : nvidia ? "NVAPI copy" : copy ? "the copy command" : "replaying the depth-writing draws",
                     resz ? "offered" : "not offered", id.Description, !resz && !nvidia && *nvdepth::g_why ? "; no NVAPI copy: " : "", !resz && !nvidia ? nvdepth::g_why : "");
    return resz ? DepthSource::Resz : nvidia ? DepthSource::NvApi : copy ? DepthSource::Copy : DepthSource::Replay;
}

bool MsFail(const char* what, HRESULT hr) {
    if (g_plain) ds2::log().Write("post: contact shadows under effects: a target of our own %s (0x%08lX), drawn over effects instead", what, static_cast<unsigned long>(hr));
    else ds2::log().Write("post: %s %s (0x%08lX), SMAA instead", ssaa::requested ? "SSAA" : "MSAA", what, static_cast<unsigned long>(hr));
    g_msFailed = true;
    ReleaseMs(false);
    return false;
}

// The multisampled render target and depth for this device (made once per device / reset), twins of the back buffer and the depth surface with it.
// A clear while something else is bound (a texture the game draws into) is not the world's: false, and the next clear is looked at.
bool EnsureMs(IDirect3DDevice9* dev) {
    if (g_ms.rt) return true;
    if (g_msFailed) return false;
    IDirect3DSurface9 *bb = nullptr, *depth = nullptr;
    HRESULT hr = dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    if (SUCCEEDED(hr)) hr = dev->GetDepthStencilSurface(&depth);
    if (FAILED(hr) || !bb || !depth) {
        Release(bb), Release(depth);
        return MsFail("needs the back buffer and the device's depth buffer", hr);
    }
    D3DSURFACE_DESC bd{}, dd{};
    bb->GetDesc(&bd);
    depth->GetDesc(&dd);
    IDirect3DSurface9* bound = nullptr;
    dev->GetRenderTarget(0, &bound);
    const bool screen = bound == bb && dd.Width >= bd.Width && dd.Height >= bd.Height;
    Release(bound);
    if (!screen) {
        Release(bb), Release(depth);
        return false;
    }
    if (bd.MultiSampleType != D3DMULTISAMPLE_NONE || dd.MultiSampleType != D3DMULTISAMPLE_NONE) {
        Release(bb), Release(depth);
        return MsFail("not needed, the device is multisampled already", D3DERR_INVALIDCALL);
    }
    // (the INTZ depth the device runs with for SSAO cannot be multisampled: its twin has the format of the buffer it replaced)
    const D3DFORMAT dsFormat = g_depth ? g_depthOrigFormat : dd.Format;
    const UINT scale = ssaa::requested ? 2 : 1;
    if (g_plain && (!g_depthS || depth != g_depthS)) {
        Release(bb), Release(depth);
        return MsFail("needs the readable depth", D3DERR_INVALIDCALL);
    }
    int n = g_plain ? 1 : ssaa::requested ? 4 : SupportedSamples(dev, bd.Format, dsFormat, g_msaa);
    if (n < 2 && !g_plain) {
        Release(bb), Release(depth);
        return MsFail("is not supported by the graphics card for this format", D3DERR_NOTAVAILABLE);
    }
    auto type = ssaa::requested || g_plain ? D3DMULTISAMPLE_NONE : static_cast<D3DMULTISAMPLE_TYPE>(n);
    g_veil = {};
    if (g_veilWanted && (g_ssao == Ssao::On || g_ssao == Ssao::Lit) && bd.Format == D3DFMT_X8R8G8B8 && VeilFormats(dev) &&
        (ssaa::requested || g_plain || SupportedSamples(dev, D3DFMT_A8R8G8B8, dsFormat, n) == n) &&
        SUCCEEDED(dev->CreateRenderTarget(bd.Width * scale, bd.Height * scale, D3DFMT_A8R8G8B8, type, 0, FALSE, &g_ms.rt, nullptr))) {
        // Some drivers may refuse to resolve into a picture without alpha: tried once here.
        g_veil.target = SUCCEEDED(dev->StretchRect(g_ms.rt, nullptr, bb, nullptr, ssaa::requested ? D3DTEXF_LINEAR : D3DTEXF_NONE));
        if (!g_veil.target) Release(g_ms.rt);
        ds2::log().Write("post: contact shadows under effects: %s", g_veil.target ? "on (the world's target has an alpha channel)" : "not on this graphics card");
    }
    if (g_plain && !g_veil.target && (g_ssao == Ssao::On || g_ssao == Ssao::Lit)) {   // no alpha, no gain
        Release(bb), Release(depth);
        return MsFail("with an alpha channel is not available", D3DERR_NOTAVAILABLE);
    }
    hr = g_ms.rt ? D3D_OK : dev->CreateRenderTarget(bd.Width * scale, bd.Height * scale, bd.Format, type, 0, FALSE, &g_ms.rt, nullptr);
    if (SUCCEEDED(hr) && !EnlargedDepth(dev, bd.Width * scale, bd.Height * scale))
        hr = dev->CreateDepthStencilSurface(dd.Width * scale, dd.Height * scale, dsFormat, type, 0, FALSE, g_plain ? &g_ms.second : &g_ms.ds, nullptr);
    if (SUCCEEDED(hr) && g_plain) g_ms.ds = depth, depth->AddRef();
    if (SUCCEEDED(hr) && ssaa::requested) {
        // Validate the driver's linear downsample path without displaying an uninitialized target.
        hr = dev->StretchRect(bb, nullptr, g_ms.rt, nullptr, D3DTEXF_NONE);
        if (SUCCEEDED(hr)) hr = dev->StretchRect(g_ms.rt, nullptr, bb, nullptr, D3DTEXF_LINEAR);
    }
    if (FAILED(hr)) {
        Release(bb), Release(depth);
        return MsFail("render target, depth or resolve unavailable", hr);
    }
    g_ms.bb = bb;
    g_ms.depth = depth;
    g_ms.samples = n;
    if (g_plain) {
        g_msDepth = DepthSource::Same;
        ds2::log().Write("post: the world is drawn into a target of our own, %ux%u, one sample, with the readable depth", bd.Width, bd.Height);
        return true;
    }
    if (ssaa::requested)
        ds2::log().Write("post: SSAA 4x: %ux%u world -> %ux%u before UI", bd.Width * scale, bd.Height * scale, bd.Width, bd.Height);
    else ds2::log().Write("post: MSAA %dx%s: render target %ux%u (format %d), depth %ux%u (format %d)", n,
                     n != g_msaa ? " (the card's best below the requested count)" : "", bd.Width, bd.Height, static_cast<int>(bd.Format),
                     dd.Width, dd.Height, static_cast<int>(dsFormat));
    g_msDepth = ChooseDepthSource(dev, bd.Format);
    char rtBuf[24] = {};
    unsigned tw = 0, th = 0;
    if (g_msDepth == DepthSource::Replay && GetEnvironmentVariableA("DS2_SSAO_TWIN_RT", rtBuf, sizeof(rtBuf)) && sscanf_s(rtBuf, "%ux%u", &tw, &th) == 2) {
        HRESULT hrt = dev->CreateRenderTarget(tw, th, bd.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &g_twinRt, nullptr);
        ds2::log().Write("post: experiment: replay colour target %ux%u = 0x%08lX", tw, th, static_cast<unsigned long>(hrt));
    }
    return true;
}

// At a world clear the old depth is no longer needed. Free it before allocating its replacement.
HRESULT ReplayInstead(IDirect3DDevice9* dev) {
    D3DSURFACE_DESC desc{};
    HRESULT hr = g_ms.rt->GetDesc(&desc);
    Release(g_ms.ds), Release(g_ms.enlarged), Release(g_ms.screenVS);
    if (SUCCEEDED(hr))
        hr = dev->CreateDepthStencilSurface(desc.Width, desc.Height, g_depthOrigFormat, D3DMULTISAMPLE_NONE, 0, FALSE, &g_ms.ds, nullptr);
    g_ms.readFailed = false;
    g_ms.loggedFrames = 0;
    g_msDepth = DepthSource::Replay;
    return hr;
}

// Render target 0 / depth swap with the game's viewport and scissor rectangle kept (SetRenderTarget resets both).
bool SwapTargets(IDirect3DDevice9* dev, IDirect3DSurface9* color, IDirect3DSurface9* depth) {
    D3DVIEWPORT9 vp{};
    RECT scissor{};
    dev->GetViewport(&vp);
    dev->GetScissorRect(&scissor);
    g_internal = true;
    const bool world = color == g_ms.rt;
    if (g_ms.enlarged) dev->SetDepthStencilSurface(nullptr);
    HRESULT hr = dev->SetRenderTarget(0, color);
    if (SUCCEEDED(hr)) {
        hr = world && g_ms.readFailed ? E_FAIL : dev->SetDepthStencilSurface(depth);
        if (FAILED(hr) && world && g_ms.enlarged) {
            ds2::log().Write("post: SSAA switching to depth replay");
            hr = ReplayInstead(dev);
            if (SUCCEEDED(hr)) hr = dev->SetDepthStencilSurface(g_ms.ds);
        }
    }
    if (FAILED(hr)) {
        dev->SetRenderTarget(0, g_ms.bb);
        dev->SetDepthStencilSurface(g_ms.depth);
    }
    g_rtMs = world && SUCCEEDED(hr);
    g_internal = false;
    dev->SetViewport(&vp);
    dev->SetScissorRect(&scissor);
    if (FAILED(hr)) return MsFail("target swap", hr);
    return true;
}

// Resolve the multisampled target into the real back buffer (optional) and give the game its own surfaces back.
void LeaveMs(IDirect3DDevice9* dev, bool resolveToBackBuffer) {
    if (!g_rtMs || !g_ms.rt || !g_ms.bb) return;
    if (resolveToBackBuffer && FAILED(dev->StretchRect(g_ms.rt, nullptr, g_ms.bb, nullptr,
                                                       ssaa::requested ? D3DTEXF_LINEAR : D3DTEXF_NONE))) {
        g_msFailed = true;
        ds2::log().Write("post: world resolve failed, using SMAA until reset");
    }
    VeilTarget(dev, false);
    SwapTargets(dev, g_ms.bb, g_ms.depth);
    g_rtMs = false;
}

// ---- MSAA and the HUD portraits ------------------------------------------------------------------------------------------------
// The game's two portrait functions open a scene of their own, clear the back buffer, draw the head into it and copy it from there. The
// portrait of a player who joins is made between two frames of the running world: its depth clear looked like the start of the world, so
// the head went to the multisampled target and the copy held what the back buffer still showed. From the scene's start to its end no clear
// starts the multisampled world; the world's own first clear starts it afterwards. This is a flag of its own and not a phase: the scene's
// start presents a finished frame that is still waiting (Rapi +0x7c1, set once the fade-in is over), and that Present puts the phase back
// to Idle.
using BeginScene_t = bool(__thiscall*)(void*, bool);
using EndScene_t = bool(__thiscall*)(void*, bool, bool);
BeginScene_t g_beginScene = nullptr;
EndScene_t g_endScene = nullptr;

bool __fastcall HookPortraitBegin(void* rapi, void*, bool clear) {
    if (g_phase == Phase::World) {   // a frame without an interface pass that is still waiting: resolved now, so its Present shows it
        LeaveMs(g_worldDev, true);
        g_phase = Phase::Done;
    }
    g_inPortrait = true;
    return g_inPortrait = g_beginScene(rapi, clear);   // (a scene that did not start gets no end)
}

bool __fastcall HookPortraitEnd(void* rapi, void*, bool present, bool now) {
    const bool ok = g_endScene(rapi, present, now);
    g_inPortrait = false;
    return ok;
}

// A model that stands between the camera and the hero is faded out to 10% but still writes its depth, and so did its contact shadows: the
// leaves of a tree that is hardly there darkened the ground behind it. The game draws every model of the world through one call of
// nema::Aspect::Render (Steam 0x547010, Broken World 0x555940); the model's opacity is at +0xb8 (0 to 255). Below half of it a model is left
// out of the depth that the contact shadows are made from.
using RenderModel_t = void(__thiscall*)(void*, void*, unsigned long, int);
RenderModel_t g_renderModel = nullptr;

void __fastcall HookWorldModel(void* aspect, void*, void* rapi, unsigned long flags, int pass) {
    g_faded = aspect && *reinterpret_cast<const DWORD*>(static_cast<const char*>(aspect) + 0xb8) < 128;
    g_renderModel(aspect, rapi, flags, pass);
    g_faded = false;
}

void InstallFadeWatch() {
    static bool done = false;
    if (done) return;
    done = true;
    const bool steam = ds2::ExeKind() == ds2::Exe::Steam23;
    if (!steam && ds2::ExeKind() != ds2::Exe::BrokenWorld) return;
    const DWORD render = steam ? 0x547010 : 0x555940;
    g_renderModel = reinterpret_cast<RenderModel_t>(render);
    ds2::RedirectCall(steam ? 0x6d9872 : 0x6ebd62, render, reinterpret_cast<DWORD>(HookWorldModel), "post: faded models leave no contact shadows");
}

void InstallPortraitGuard() {
    static bool done = false;
    if (done) return;
    done = true;
    struct Scene { DWORD begin, end; };
    static constexpr Scene kSteam[] = {{0x4f26a4, 0x4f2abb}, {0x443585, 0x44359f}};    // the HUD's, the character screens'
    static constexpr Scene kBroken[] = {{0x500a43, 0x500a78}, {0x447b14, 0x447b2e}};
    const bool steam = ds2::ExeKind() == ds2::Exe::Steam23;
    if (!steam && ds2::ExeKind() != ds2::Exe::BrokenWorld) return;
    const DWORD begin = steam ? 0x50b330 : 0x519670, end = steam ? 0x513640 : 0x521930;
    g_beginScene = reinterpret_cast<BeginScene_t>(begin);
    g_endScene = reinterpret_cast<EndScene_t>(end);
    for (const Scene& s : steam ? kSteam : kBroken)
        if (ds2::RedirectCall(s.end, end, reinterpret_cast<DWORD>(HookPortraitEnd), "post: portrait scene end (MSAA)"))
            ds2::RedirectCall(s.begin, begin, reinterpret_cast<DWORD>(HookPortraitBegin), "post: portrait scene start (MSAA)");
}

// ---- SSAO with MSAA: the single-sampled depth ----------------------------------------------------------------------------------
// RESZ (AMD, Intel, DXVK): with the multisampled depth bound, a dummy point and the magic POINTSIZE make the driver resolve it into the
// texture on sampler 0. Called at the world-finished point before the multisampled targets are left; the game's state is restored.
void ResolveDepthResz(IDirect3DDevice9* dev) {
    static const float point[3] = {0, 0, 0};
    g_state->Capture();
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(nullptr);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
    dev->SetFVF(D3DFVF_XYZ);
    dev->SetTexture(0, g_depth);
    dev->DrawPrimitiveUP(D3DPT_POINTLIST, 1, point, sizeof(point));
    dev->SetRenderState(D3DRS_POINTSIZE, kReszCode);
    dev->SetTexture(0, nullptr);
    g_state->Apply();
}

// Makes the single-sampled depth out of the multisampled one that is bound. False: not this frame.
bool TakeDepth(IDirect3DDevice9* dev) {
    if (g_msDepth == DepthSource::Resz) ResolveDepthResz(dev);
    if (g_msDepth != DepthSource::NvApi && g_msDepth != DepthSource::Copy) return true;
    const int status = g_msDepth == DepthSource::Copy ? static_cast<int>(depthcopy::Copy(dev)) : nvdepth::Copy(dev);
    if (status == 0) return true;
    ds2::log().Write("post: SSAO: the depth copy (%s) failed (%d), repeating the depth-writing draws from the next frame", kDepthSource[static_cast<int>(g_msDepth)], status);
    nvdepth::Release();
    depthcopy::Release();
    g_msDepth = DepthSource::Replay;
    return false;
}

// At native pixel centres the enlarged texture is exactly between four texels.
// Pick one consistently, without filtering across silhouettes.
bool BindDepth(IDirect3DDevice9* dev, IDirect3DTexture9* tex, const float* metrics) {
    if (!tex) return false;
    const float bias = tex == g_ms.enlarged ? -.25f : 0.f;
    const float offset[] = {bias * metrics[0], bias * metrics[1], 0, 0};
    return SUCCEEDED(dev->SetPixelShaderConstantF(20, offset, 1)) && Sampler(dev, 0, tex, D3DTEXF_POINT);
}

void UseWorldDepth(IDirect3DSurface9* s) {
    if (s == g_ms.ds) return;
    s->AddRef();
    Release(g_ms.ds);
    g_ms.ds = s;
}

// Just before a faded tree, keep the native INTZ for shadows. At one sample move
// the world to a second buffer. With SSAA leave the world and its stencil in place
// and take one native depth sample per pixel, then repeat only the later draws.
bool SplitDepth(IDirect3DDevice9* dev) {
    const bool enlarged = g_ms.enlarged != nullptr;
    auto* rt = enlarged ? g_ms.bb : g_ms.rt;
    auto* ds = enlarged ? g_depthS : g_ms.second;
    D3DSURFACE_DESC d{};
    if (!ds || FAILED(rt->GetDesc(&d))) return false;
    if ((!g_state || !g_depthPS) && (!CreateTargets(dev, d.Width, d.Height, d.Format) || !CreateSsao(dev, d.Width, d.Height))) return false;
    if (FAILED(g_state->Capture())) return false;
    const float metrics[4] = {1.0f / d.Width, 1.0f / d.Height, static_cast<float>(d.Width), static_cast<float>(d.Height)};
    bool ok = SUCCEEDED(dev->SetRenderTarget(0, rt)) && SUCCEEDED(dev->SetDepthStencilSurface(ds)) &&
              SUCCEEDED(dev->SetVertexShaderConstantF(0, metrics, 1));
    PassStates(dev);
    if (ok && enlarged) ok = SUCCEEDED(dev->Clear(0, nullptr, D3DCLEAR_STENCIL, 0, 1.f, 0));
    ok = ok && SUCCEEDED(dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE)) &&
         SUCCEEDED(dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE)) &&
         SUCCEEDED(dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS)) &&
         SUCCEEDED(dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0)) &&
         BindDepth(dev, enlarged ? g_ms.enlarged : g_depth, metrics) && Pass(dev, rt, false, g_fullVS, g_depthPS);
    dev->SetTexture(0, nullptr);
    if (enlarged) {
        dev->SetDepthStencilSurface(nullptr);
        if (FAILED(dev->SetRenderTarget(0, g_ms.rt))) ok = false;
    }
    if ((enlarged || !ok) && FAILED(dev->SetDepthStencilSurface(g_ms.ds))) ok = false;
    g_state->Apply();
    if (ok && !enlarged) UseWorldDepth(g_ms.second);
    return ok;
}

// Replay: a draw that writes depth (and the world's depth clears) is repeated into the INTZ depth - single-sampled, with the back buffer
// as a colour target that is not written - right after the game drew it into the multisampled targets. The game's state is the same for
// both; only the targets (and their viewport / scissor rectangle, which a target change resets) and the colour mask differ.
// A faded model is left out. Where the driver copies the depth, the copy is made just before the first faded model, and only the few draws
// after it are repeated (the game draws from far to near by then).
bool TwinActive(IDirect3DDevice9* dev) {
    return (g_msDepth == DepthSource::Replay || g_depthTaken) && g_phase == Phase::World && g_rtMs && g_dsDefault &&
           dev == g_worldDev && !g_internal && g_depthS && !g_ssaoFailed && !g_ms.readFailed;
}

void BeforeFadedDraw(IDirect3DDevice9* dev) {
    if (!g_faded || g_depthTaken || g_internal || dev != g_worldDev || g_phase != Phase::World || !g_rtMs || !g_dsDefault ||
        (!g_state && !g_ms.enlarged) || g_ssaoFailed || g_ms.readFailed || g_msDepth == DepthSource::None || g_msDepth == DepthSource::Replay)
        return;
    DWORD zWrite = 0, zEnable = 0;
    dev->GetRenderState(D3DRS_ZWRITEENABLE, &zWrite);
    dev->GetRenderState(D3DRS_ZENABLE, &zEnable);
    if (!zWrite || !zEnable) return;
    g_internal = true;
    g_depthTaken = g_msDepth == DepthSource::Same || g_msDepth == DepthSource::Enlarged ? SplitDepth(dev) : TakeDepth(dev);
    if (!g_depthTaken) ssaa::Failed("depth snapshot");
    g_internal = false;
}

void TwinTargets(IDirect3DDevice9* dev, bool twin, const D3DVIEWPORT9& vp, const RECT& scissor) {
    g_internal = true;
    if (twin) {
        dev->SetRenderTarget(0, g_twinRt ? g_twinRt : g_ms.bb);
        if (FAILED(dev->SetDepthStencilSurface(g_depthS))) ssaa::Failed("native depth rebind");
    } else {
        dev->SetRenderTarget(0, g_ms.rt);
        if (FAILED(dev->SetDepthStencilSurface(g_ms.ds))) ssaa::Failed("world depth rebind");
    }
    auto viewport = !twin && ssaa::requested ? ssaa::Double(vp) : vp;
    auto rect = !twin && ssaa::requested ? ssaa::Double(scissor) : scissor;
    dev->SetViewport(&viewport);
    dev->SetScissorRect(&rect);
    g_rtMs = !twin;
    g_internal = false;
}

template <class Draw>
void TwinDraw(IDirect3DDevice9* dev, Draw draw) {
    TwinTimer timer;
    DWORD zEnable = 0, zWrite = 0, colorMask = 0;
    dev->GetRenderState(D3DRS_ZENABLE, &zEnable);
    dev->GetRenderState(D3DRS_ZWRITEENABLE, &zWrite);
    if (!zEnable || !zWrite || g_faded) return;
    dev->GetRenderState(D3DRS_COLORWRITEENABLE, &colorMask);
    D3DVIEWPORT9 vp{};
    RECT scissor{};
    dev->GetViewport(&vp);
    dev->GetScissorRect(&scissor);
    TwinTargets(dev, true, vp, scissor);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
    draw();
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, colorMask);
    TwinTargets(dev, false, vp, scissor);
    ++g_twinDraws;
}

void TwinClear(IDirect3DDevice9* dev, DWORD count, const D3DRECT* rects, DWORD flags, float z, DWORD stencil) {
    TwinTimer timer;
    D3DVIEWPORT9 vp{};
    RECT scissor{};
    dev->GetViewport(&vp);
    dev->GetScissorRect(&scissor);
    TwinTargets(dev, true, vp, scissor);
    g_clearHook.Original<Clear_t>(dev)(dev, count, rects, flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL), 0, z, stencil);
    TwinTargets(dev, false, vp, scissor);
    ++g_twinClears;
}

HRESULT STDMETHODCALLTYPE HookSetRenderTarget(IDirect3DDevice9* dev, DWORD index, IDirect3DSurface9* surface) {
    auto real = g_setRtHook.Original<SetRenderTarget_t>(dev);
    if (index != 0 || g_internal || dev != g_worldDev || !g_ms.rt) return real(dev, index, surface);
    if (g_phase == Phase::World && surface == g_ms.bb) surface = g_ms.rt;          // the game names its back buffer while the world is drawn
    else if (g_phase != Phase::World && surface == g_ms.rt) surface = g_ms.bb;     // ...and a reference taken during the world phase
    HRESULT hr = real(dev, 0, surface);
    if (SUCCEEDED(hr)) {
        if (g_rtMs != (surface == g_ms.rt)) VeilTarget(dev, !g_rtMs);
        g_rtMs = surface == g_ms.rt;
        if (g_dsDefault) {   // the default depth follows the target's sample count
            g_internal = true;
            if (FAILED(dev->SetDepthStencilSurface(g_rtMs ? g_ms.ds : g_ms.depth))) ssaa::Failed("target rebind");
            g_internal = false;
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HookSetDepthStencilSurface(IDirect3DDevice9* dev, IDirect3DSurface9* surface) {
    auto real = g_setDsHook.Original<SetDepthStencilSurface_t>(dev);
    if (!g_internal && g_depthOrig && surface == g_depthOrig) surface = g_depthS;
    if (g_internal || dev != g_worldDev || !g_ms.rt) return real(dev, surface);
    g_dsDefault = surface && (surface == g_ms.depth || surface == g_ms.ds || surface == g_ms.second);
    if (g_dsDefault) surface = g_rtMs ? g_ms.ds : g_ms.depth;
    const HRESULT hr = real(dev, surface);
    if (FAILED(hr) && g_dsDefault && g_rtMs) ssaa::Failed("depth rebind");
    return hr;
}

// SSAO: the game's screen fader must not wipe the depth. The fader (Rapi: TimeMgr::AddRapiFader / AddPreGUIRapiFader; drawn at the end of
// the world frame while the Rapi flag at +0x7fc is set, sub_42b4c4 at 0x42ba8a -> sub_5043c0) is a pre-transformed full-screen rectangle at
// z = 0, drawn by sub_52bb20, which switches ZFUNC to ALWAYS for a z of 0 but leaves the world's depth writes on: every pixel's depth becomes 0.
// A teleport turns the fader on and leaves it on afterwards with alpha 0 (invisible), so from the first teleport on SSAO found an empty depth
// at the world-finished point and did nothing. With SSAO on, a pre-transformed draw with ZFUNC ALWAYS in the world pass is drawn without
// depth writes: its colour is unchanged, and nothing reads that depth before the interface pass clears it (the radar, sub_4b492a, clears it to 0).
// Returns true when it switched the depth writes off; the caller switches them back on after the draw.
bool ScreenDrawKeepsDepth(IDirect3DDevice9* dev, ssaa::Screen& screen) {
    if (!g_worldPass || g_internal || dev != g_worldDev || (g_ssao == Ssao::Off && !ssaa::Enlarged(dev))) return false;
    DWORD fvf = 0, zEnable = 0, zWrite = 0, zFunc = 0;
    if (FAILED(dev->GetFVF(&fvf)) || (fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW) return false;
    dev->GetRenderState(D3DRS_ZENABLE, &zEnable);
    dev->GetRenderState(D3DRS_ZWRITEENABLE, &zWrite);
    dev->GetRenderState(D3DRS_ZFUNC, &zFunc);
    // An ordinary fader can end SSAA early. Keep depth-tested rectangles with the world.
    if (ssaa::Enlarged(dev) && g_phase == Phase::World) {
        DWORD stencil = 0;
        dev->GetRenderState(D3DRS_STENCILENABLE, &stencil);
        const bool testsWorld = g_ms.enlarged && (stencil || (zEnable && zFunc != D3DCMP_ALWAYS));
        if (!testsWorld || !screen.Bind(dev, fvf)) {
            if (testsWorld) ssaa::Failed("screen rectangle");
            g_phase = Phase::Done;
            LeaveMs(dev, true);
            static bool once = false;
            if (!once) ds2::log().Write("post: SSAA resolved before screen-space vertices");
            once = true;
        }
    }
    if (g_ssao == Ssao::Off) return false;
    if (!zEnable || !zWrite || zFunc != D3DCMP_ALWAYS) return false;
    static bool logged = false;
    if (!logged) {
        logged = true;
        ds2::log().Write("post: SSAO: a screen-space draw with ZFUNC ALWAYS in the world pass (the game's fader) is drawn without depth writes");
    }
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    return true;
}

struct KeepDepth {
    IDirect3DDevice9* dev;
    ssaa::Screen screen;
    bool on;
    explicit KeepDepth(IDirect3DDevice9* d) : dev(d), on(ScreenDrawKeepsDepth(d, screen)) {}
    ~KeepDepth() {
        if (on) dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    }
};

// Smooth leaf edges: the world is being drawn into a multisampled target.
bool CutoutPass(IDirect3DDevice9* dev) { return cutout::g_wanted && g_rtMs && !g_internal && dev == g_worldDev && g_phase == Phase::World && g_msaa && !ssaa::requested && !g_plain; }

// What has to be done for a draw. Asked first, because it is asked for every draw of the game and the answer is nearly always "nothing": the helpers of FullDraw
// take longer to set up and to take down than to find out that they are not needed. Every line is the condition of one of them.
enum class Need { Nothing, Leaves, Full };
constexpr DWORD kFvfUnknown = 0xFFFFFFFF;
volatile bool g_allFull = false;   // tests: every draw takes the full way (DS2_DRAWS_FULL=1 writes the address into the log, tools/ds2dev.py "poke" sets it): the picture must be the same
Need NeedOf(IDirect3DDevice9* dev, DWORD& fvf) {
    if (g_menuArmed || g_allFull) return Need::Full;   // (the front end)
    if (g_internal || dev != g_worldDev) return Need::Nothing;
    if (g_faded || (g_veil.target && (g_veil.on || g_inEffect)) || (g_worldPass && gfx::surface::Active()) || TwinActive(dev)) return Need::Full;
    if (g_worldPass && (g_ssao != Ssao::Off || ssaa::Enlarged(dev))) {   // (KeepDepth)
        DWORD f = 0;
        if (SUCCEEDED(dev->GetFVF(&f))) {
            if ((f & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW) return Need::Full;
            fvf = f;
        }
    }
    DWORD test = 0;
    return CutoutPass(dev) && SUCCEEDED(dev->GetRenderState(D3DRS_ALPHATESTENABLE, &test)) && test ? Need::Leaves : Need::Nothing;
}

template <class F> __declspec(noinline) HRESULT LeavesDraw(IDirect3DDevice9* dev, DWORD fvf, const F& draw) {
    cutout::Draw leaves(dev, fvf);
    return draw();
}

template <class F> __declspec(noinline) HRESULT FullDraw(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, bool indexed, const F& draw) {
    KeepDepth keep(dev);
    BeforeFadedDraw(dev);
    VeilDraw(dev);
    // Front end: indexed draws after the hero's clear mark "the scene has been drawn"; the next non-indexed draw (interface, particles) is
    // where the scene is anti-aliased - before any of the interface exists, so text stays sharp.
    if (g_menuArmed && indexed) {
        g_menuPending = true;
    } else if (g_menuArmed && g_menuPending && dev == g_device) {
        g_menuArmed = g_menuPending = false;
        gfx::post::MenuAa(dev);
    }
    HRESULT hr;
    {
        gfx::surface::Material material(g_worldPass && !g_internal && dev == g_worldDev && t == D3DPT_TRIANGLELIST ? dev : nullptr);
        cutout::Draw leaves(CutoutPass(dev) && !material.Bound() ? dev : nullptr);
        hr = draw();
        if (material.Bound() && SUCCEEDED(hr) && g_ssao == Ssao::Lit && g_depth && !g_ssaoFailed) radiance::Record(dev, material.Emitter(), draw);
    }
    if (TwinActive(dev)) TwinDraw(dev, draw);
    return hr;
}

template <class F> HRESULT AnyDraw(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, bool indexed, const F& draw) {
    if (g_rtMs && !g_internal) ++g_worldDraws;   // (every draw, also those that need nothing: WorldDone takes a world without any for an empty one)
    DWORD fvf = kFvfUnknown;
    const Need need = NeedOf(dev, fvf);
    if (need == Need::Full) return FullDraw(dev, t, indexed, draw);
    return need == Need::Leaves ? LeavesDraw(dev, fvf, draw) : draw();
}

HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitive(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT numVerts, UINT startIdx, UINT count) {
    const auto real = g_dipHook.Original<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT)>(dev);
    return AnyDraw(dev, t, true, [&] { return real(dev, t, base, minIdx, numVerts, startIdx, count); });
}
HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitiveUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT minIdx, UINT numVerts, UINT count, const void* idx, D3DFORMAT f, const void* v, UINT stride) {
    const auto real = g_dipuHook.Original<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT)>(dev);
    return AnyDraw(dev, t, true, [&] { return real(dev, t, minIdx, numVerts, count, idx, f, v, stride); });
}
HRESULT STDMETHODCALLTYPE HookDrawPrimitive(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT start, UINT count) {
    const auto real = g_dpHook.Original<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT)>(dev);
    return AnyDraw(dev, t, false, [&] { return real(dev, t, start, count); });
}
HRESULT STDMETHODCALLTYPE HookDrawPrimitiveUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT count, const void* v, UINT stride) {
    const auto real = g_dpuHook.Original<HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT)>(dev);
    return AnyDraw(dev, t, false, [&] { return real(dev, t, count, v, stride); });
}

// The first depth clear of a world frame, while the real back buffer and depth are bound: the world is drawn multisampled
// from here on.
HRESULT STDMETHODCALLTYPE HookClear(IDirect3DDevice9* dev, DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR color, float z,
                                    DWORD stencil) {
    if (g_menuAa && dev == g_device && dev != g_worldDev && !g_internal) {
        if ((flags & D3DCLEAR_TARGET)) {   // a new frame's first clear
            g_menuArmed = g_menuPending = false;
        } else if (flags == (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL) && count == 1) {   // the hero's viewport (depth + stencil in a rectangle)
            g_menuArmed = true;
            g_menuPending = false;
        }
    }
    if (OwnTarget() && dev == g_worldDev && g_phase == Phase::Idle && !g_inPortrait && !g_internal && (flags & D3DCLEAR_ZBUFFER) && !g_msFailed && EnsureMs(dev)) {
        IDirect3DSurface9 *rt = nullptr, *ds = nullptr;
        dev->GetRenderTarget(0, &rt);
        dev->GetDepthStencilSurface(&ds);
        if (rt == g_ms.bb && ds == g_ms.depth) {
            if (g_plain) UseWorldDepth(g_ms.depth);
            if (!SwapTargets(dev, g_ms.rt, g_ms.ds)) {
                Release(rt), Release(ds);
                return g_clearHook.Original<Clear_t>(dev)(dev, count, rects, flags, color, z, stencil);
            }
            g_ms.drewEnlarged = g_ms.enlarged != nullptr;
            g_dsDefault = true;
            g_phase = Phase::World;
            g_worldDraws = 0;
            VeilStart(dev);
            if (!g_msLogged) {
                g_msLogged = true;
                if (ssaa::requested) {
                    D3DVIEWPORT9 actual{};
                    g_internal = true;
                    dev->GetViewport(&actual);
                    g_internal = false;
                    ds2::log().Write("post: SSAA active, physical viewport %ux%u", actual.Width, actual.Height);
                }
                else if (!g_plain) ds2::log().Write("post: MSAA %dx active (world drawn multisampled, resolved at the world-finished point)", g_ms.samples);
            }
        } else {
            static int shown = 0;
            if (shown++ < 3) ds2::log().Write("post: MSAA waits: the depth clear is not on the back buffer and default depth (%p %p)", rt, ds);
        }
        Release(rt), Release(ds);
    }
    std::vector<D3DRECT> scaled;
    if (count && rects && ssaa::Enlarged(dev)) {
        scaled.reserve(count);
        for (DWORD i = 0; i < count; ++i) {
            auto r = rects[i];
            scaled.push_back({r.x1 * 2, r.y1 * 2, r.x2 * 2, r.y2 * 2});
        }
    }
    if (g_veil.target && g_rtMs && dev == g_worldDev) color |= 0xFF000000;   // (veil.h: nothing covers the surfaces yet)
    HRESULT hr = g_clearHook.Original<Clear_t>(dev)(dev, count, scaled.empty() ? rects : scaled.data(), flags, color, z, stencil);
    if (FAILED(hr) && ssaa::Enlarged(dev) && g_dsDefault && (flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL))) ssaa::Failed("clear");
    if ((flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)) && TwinActive(dev)) TwinClear(dev, count, rects, flags, z, stencil);
    return hr;
}

}  // namespace

namespace gfx::post {

// AntiAliasing=off | smaa | ssaa4 | msaa2 | msaa4 | msaa8 | msaa4+smaa. Anything else: smaa.
void ParseAntiAliasing(const char* value) {
    std::string v;
    for (const char* c = value; *c; ++c)
        if (*c != ' ' && *c != '	') v += static_cast<char>(tolower(static_cast<unsigned char>(*c)));
    g_msaa = 0;
    ssaa::requested = false;
    g_enabled = false;
    if (v == "off" || v == "none" || v == "0") return;
    ssaa::requested = v == "ssaa4" || v == "ssaa";
    if (ssaa::requested) { g_msaa = 4; return; }
    size_t at = v.find("msaa");
    if (at != std::string::npos) {
        size_t d = at + 4;
        int n = 0;
        while (d < v.size() && isdigit(static_cast<unsigned char>(v[d]))) n = n * 10 + (v[d++] - '0');
        if (d == at + 4) n = 4;
        if (n == 2 || n == 4 || n == 8) {
            g_msaa = n;
        } else {
            ds2::log().Write("post: AntiAliasing=%s: msaa%d is not 2, 4 or 8 - using SMAA", value, n);
            g_enabled = true;
            return;
        }
        std::string rest = v.substr(0, at) + v.substr(d);
        g_enabled = rest.find("smaa") != std::string::npos;
        return;
    }
    if (v != "smaa") ds2::log().Write("post: AntiAliasing=%s is not off, smaa, ssaa4, msaa2|4|8 or msaa4+smaa - using SMAA", value);
    g_enabled = true;
}

}  // namespace gfx::post

namespace {

// The keys whose change needs other targets, hooks or a readable depth buffer: kept as text, turned into the variables above at start-up
// and, after a change on the settings page, between two frames (Reconfigure).
struct {
    std::string aa, menuAa, ssao;
    bool lighting = true;
    ds2::Hd hd = ds2::Hd::Custom;   // [Display] HdFeatures
} g_text;
bool g_reconfigure = false;

void Configure() {
    gfx::post::ParseAntiAliasing(g_text.aa.c_str());
    g_surfaceLighting = ds2::HdOn(g_text.hd, g_text.lighting);
    // MenuAntiAliasing=auto|smaa|off: the front end's 3D scenes (hero selection / creation). auto = SMAA unless AntiAliasing=off.
    const char* m = g_text.menuAa.c_str();
    g_menuAa = _stricmp(m, "off") != 0 && _stricmp(m, "0") != 0 && (g_enabled || g_msaa || _stricmp(m, "smaa") == 0);
    const char* v = g_text.ssao.c_str();
    g_ssao = _stricmp(v, "on") == 0 ? Ssao::On : _stricmp(v, "lit") == 0 ? Ssao::Lit
           : _stricmp(v, "debug-depth") == 0 ? Ssao::DebugDepth
           : _stricmp(v, "debug-ao") == 0 ? Ssao::DebugAo : _stricmp(v, "debug-zpack") == 0 ? Ssao::DebugZPack : Ssao::Off;
    if (g_ssao != Ssao::Off) InstallFadeWatch(), InstallVeil();
    g_plain = !g_msaa && g_ssao != Ssao::Off && g_veilWanted;
    if (OwnTarget()) InstallPortraitGuard();
}

}  // namespace

namespace gfx::post {

void Read(const ds2::Ini& ini) {
    char v[32];
    ini.String("Graphics", "AntiAliasing", "msaa4+smaa", v, sizeof(v), "Display");
    g_text.aa = v;
    g_text.lighting = ini.Bool("Graphics", "HDLighting", true, "Display");
    g_text.hd = ds2::ReadHd(ini);
    ini.String("Graphics", "MenuAntiAliasing", "auto", v, sizeof(v), "Display");
    g_text.menuAa = v;
    ini.String("Graphics", "SSAO", "on", v, sizeof(v), "Display");
    g_text.ssao = v;
    char f[16];
    ini.String("Graphics", "SSAORadius", "1.0", f, sizeof(f), "Display");
    g_ssaoRadius = static_cast<float>(std::atof(f));
    ini.String("Graphics", "SSAOIntensity", "6.0", f, sizeof(f), "Display");
    g_ssaoIntensity = static_cast<float>(std::atof(f));
    ini.String("Graphics", "Sharpen", "0.2", f, sizeof(f), "Display");
    g_sharpen = static_cast<float>(std::atof(f));
    if (g_sharpen > 1.0f) g_sharpen = 1.0f;
    cutout::g_wanted = ini.Bool("Graphics", "SmoothLeaves", true, "Display");
    Configure();
}

// A setting changed while the game runs (DS2ApplyLiveSetting of DS2Graphics). The sharpening strength and the SSAO radius / intensity are
// read every frame by the world-finished pass (the sharpening shaders are made with the SMAA ones whatever the strength was); the modes are
// noted here and put in place between two frames (Reconfigure).
int ApplyLive(const char* key, const char* value) {
    const bool aa = !_stricmp(key, "AntiAliasing"), menu = !_stricmp(key, "MenuAntiAliasing"), ssao = !_stricmp(key, "SSAO");
    const bool hd = !_stricmp(key, "HdFeatures");
    if (aa || menu || ssao || hd || !_stricmp(key, "HDLighting")) {
        if (aa) g_text.aa = value;
        else if (menu) g_text.menuAa = value;
        else if (ssao) g_text.ssao = value;
        else if (hd) g_text.hd = ds2::ParseHd(value);
        else g_text.lighting = std::atoi(value) != 0;
        g_reconfigure = true;
        ds2::log().Write("post: %s changed live to %s (from the next frame)", key, value);
        return 1;
    }
    if (!_stricmp(key, "SmoothLeaves")) {
        cutout::g_wanted = std::atoi(value) != 0;
        return 1;
    }
    if (!_stricmp(key, "SSAOInCopy")) {   // (tests; not in the ini)
        g_merge = std::atoi(value) != 0;
        return 1;
    }
    if (!_stricmp(key, "SSAOVeil")) {   // (tests; not in the ini)
        g_veilWanted = std::atoi(value) != 0;
        g_reconfigure = true;
        return 1;
    }
    if (!_stricmp(key, "Sharpen")) {
        g_sharpen = static_cast<float>(std::atof(value));
        if (g_sharpen < 0) g_sharpen = 0;
        if (g_sharpen > 1.0f) g_sharpen = 1.0f;
        ds2::log().Write("post: Sharpen changed live to %.2f", g_sharpen);
        return 1;
    }
    if (!_stricmp(key, "SSAORadius") || !_stricmp(key, "SSAOIntensity")) {
        (!_stricmp(key, "SSAORadius") ? g_ssaoRadius : g_ssaoIntensity) = static_cast<float>(std::atof(value));
        ds2::log().Write("post: %s changed live to %.2f (used while SSAO is on)", key, !_stricmp(key, "SSAORadius") ? g_ssaoRadius : g_ssaoIntensity);
        return 1;
    }
    return 0;
}

// The draw / clear / target hooks are wanted (SSAO: the fader guard; a depth buffer swapped mid-game: the redirect of the old one).
bool MsaaWanted() { return g_surfaceLighting || g_msaa > 0 || g_menuAa || g_ssao != Ssao::Off || g_depthOrig; }

void InstallMsHooks(IDirect3DDevice9* dev) {
    if (!dev) return;
    if (OwnTarget()) {
        if (ssaa::requested) ssaa::Install(dev);
        g_setRtHook.Install(dev);
    }
    if (OwnTarget() || g_depthOrig) g_setDsHook.Install(dev);
    if (OwnTarget() || g_menuAa) g_clearHook.Install(dev);
    if (ssaa::requested || gfx::surface::Active() || g_menuAa || g_ssao != Ssao::Off) {   // (SSAO: the fader guard, and with MSAA the draws that may be repeated into the depth twin)
        g_dpHook.Install(dev);
        g_dipHook.Install(dev);
        g_dpuHook.Install(dev);
        g_dipuHook.Install(dev);
        static const bool told = GetEnvironmentVariableA("DS2_DRAWS_FULL", nullptr, 0) != 0 && (ds2::log().Write("post: test: 1 at %p sends every draw the full way", const_cast<bool*>(&g_allFull)), true);
        (void)told;
    }
}

// The game is about to create its next device: let go of every resource of the old one first. Each child resource (the multisampled
// targets, the references to the old back buffer and depth surface, the SMAA / sharpening / SSAO targets) keeps its device alive,
// so releasing them only after the new device was created kept two devices (and all their driver memory) alive at once.
void BeforeCreate() {
    ReleaseMs(false);
    ReleaseAll();
}

void DeviceCreated(IDirect3DDevice9* dev) {
    ReleaseMs(false);   // (the surfaces of the device being replaced: letting go of them is what lets it go)
    ReleaseAll();
    if (g_reconfigure) {   // (a changed mode that no frame has put in place yet: RevalidateHooks=0 has no per-frame call)
        g_reconfigure = false;
        Configure();
    }
    g_failed = g_ssaoFailed = g_msLogged = false;
    if (g_surfaceLighting) gfx::surface::Discover();
    g_device = dev;
    g_worldDev = nullptr;   // is it a world device? the first world-finished point tells
    g_menuArmed = g_menuPending = false;
    g_msFailed = false;
    SwapInReadableDepth(dev);
    InstallMsHooks(dev);
}

void BeforeReset() {
    if (g_ms.rt) ds2::log().Detail("post: device reset: MSAA targets released (made again at the next world frame)");
    ReleaseMs(true);   // a reset needs every default-pool surface of ours released
    ReleaseTargets();
    ReleaseDepth();
    gputime::Release();
}

void AfterReset(IDirect3DDevice9* dev) {
    g_msLogged = g_ssaoFailed = false;
    if (dev == g_device) SwapInReadableDepth(dev);
    g_msFailed = false;   // a new back buffer may be a different size; the multisampled twins are made again at the next world frame
}

// A mode was changed on the settings page. Between two frames nothing is bound or half drawn: our targets go (the passes make them again
// when they next need them) and the new values are read. A readable depth buffer that is in place stays until the device is reset or
// replaced, also with SSAO off (the game may hold a reference to it); switching SSAO on puts one in now.
void Reconfigure(IDirect3DDevice9* dev) {
    g_reconfigure = false;
    ReleaseMs(true);
    ReleaseTargets();
    const bool lighting = g_surfaceLighting;
    Configure();
    if (g_surfaceLighting != lighting) {
        if (g_surfaceLighting) gfx::surface::Discover();
        else gfx::surface::ReleaseAll();
    }
    g_failed = g_ssaoFailed = g_msFailed = g_msLogged = false;
    g_menuArmed = g_menuPending = false;
    SwapInReadableDepth(dev, true);
    InstallMsHooks(dev);
}

// Once per frame at Present, before the Present itself (hub Frame stage): put the hooks back into the device's current table;
// a world that was drawn multisampled but never reached the world-finished point (a frame without the interface pass) is
// resolved into the back buffer now, so Present shows it; the next frame starts again.
void Frame(IDirect3DDevice9* dev) {
    if (dev == g_worldDev) gputime::NextFrame(dev), radiance::BeginFrame();
    g_worldPass = true;   // the next frame's world follows
    g_inEffect = false;
    g_depthTaken = false;
    g_ms.drewEnlarged = false;
    if (MsaaWanted()) {
        InstallMsHooks(dev);
        g_menuArmed = g_menuPending = false;
        if (dev == g_worldDev) {
            if (g_phase == Phase::World) LeaveMs(dev, true);
            g_phase = Phase::Idle;
        }
    }
    if (g_reconfigure && dev == g_device) Reconfigure(dev);
}

// The 3D world is finished and the interface not drawn yet: anti-alias the back buffer.
void RunSsao(IDirect3DDevice9* dev, IDirect3DSurface9* picture, const D3DSURFACE_DESC& desc, bool veil, bool inCopy);

// The anti-aliasing / sharpening passes: `src` (the multisampled target, or the back buffer itself) is copied to the working texture,
// the result is drawn into the back buffer `bb` (the target of the last pass; `ms` = src is the multisampled target: the passes need the
// single-sampled depth buffer). The game's state is restored; render target 0 is `bb` afterwards.
// `src`: where the picture is (null: in g_color already).
void PostPasses(IDirect3DDevice9* dev, IDirect3DSurface9* bb, IDirect3DSurface9* src, const D3DSURFACE_DESC& desc, bool smaa, bool sharpen, bool ms) {
    g_state->Capture();
    gfx::tweaks::BypassFiltering(true);
    if (src) dev->StretchRect(src, nullptr, g_colorS, nullptr, D3DTEXF_NONE);   // (a multisampled source is resolved by this)
    gputime::Mark(dev, "copy");
    if (ms) {   // the passes below draw into the single-sampled back buffer: it needs the single-sampled depth
        g_internal = true;
        dev->SetDepthStencilSurface(g_ms.depth);
        g_internal = false;
        g_rtMs = false;
    }
    const float metrics[4] = {1.0f / desc.Width, 1.0f / desc.Height, static_cast<float>(desc.Width), static_cast<float>(desc.Height)};
    dev->SetVertexShaderConstantF(0, metrics, 1);
    dev->SetPixelShaderConstantF(0, metrics, 1);
    PassStates(dev);
    IDirect3DTexture9* sharpenFrom = g_color;
    if (smaa) {
        Sampler(dev, 0, g_color, D3DTEXF_LINEAR);
        Pass(dev, g_edgesS, true, g_edgeVS, g_edgePS);
        gputime::Mark(dev, "edges");
        Sampler(dev, 0, nullptr, D3DTEXF_LINEAR);
        Sampler(dev, 1, g_edges, D3DTEXF_LINEAR);
        Sampler(dev, 2, g_area, D3DTEXF_LINEAR);
        Sampler(dev, 3, g_search, D3DTEXF_POINT);
        Pass(dev, g_blendS, true, g_blendVS, g_blendPS);
        gputime::Mark(dev, "weights");
        Sampler(dev, 1, nullptr, D3DTEXF_LINEAR);
        Sampler(dev, 0, g_color, D3DTEXF_LINEAR);
        Sampler(dev, 4, g_blend, D3DTEXF_LINEAR);
        // with sharpening, the anti-aliased image goes to the edges texture (done with by now), then sharpened back
        Pass(dev, sharpen ? g_edgesS : bb, false, g_neighborVS, g_neighborPS);
        gputime::Mark(dev, "smooth");
        Sampler(dev, 4, nullptr, D3DTEXF_LINEAR);
        sharpenFrom = g_edges;
    }
    if (sharpen) {
        const float peak[4] = {-1.0f / (8.0f - 3.0f * g_sharpen), 0, 0, 0};   // -1 / lerp(8, 5, sharpness)
        dev->SetPixelShaderConstantF(1, peak, 1);
        Sampler(dev, 0, sharpenFrom, D3DTEXF_POINT);
        Pass(dev, bb, false, g_casVS, g_casPS);
        gputime::Mark(dev, "sharpen");
    }
    for (DWORD s = 0; s < 5; ++s) dev->SetTexture(s, nullptr);
    gfx::tweaks::BypassFiltering(false);
    g_state->Apply();   // render target 0 is the back buffer again (last pass); the viewport is the game's
}

// Front end: SMAA on the scene drawn so far (see g_menuAa).
void MenuAa(IDirect3DDevice9* dev) {
    if (g_failed) return;
    IDirect3DSurface9* bb = nullptr;
    if (FAILED(dev->GetRenderTarget(0, &bb))) return;
    D3DSURFACE_DESC desc{};
    bb->GetDesc(&desc);
    if (desc.MultiSampleType == D3DMULTISAMPLE_NONE && CreateShared(dev) && CreateTargets(dev, desc.Width, desc.Height, desc.Format))
        PostPasses(dev, bb, bb, desc, true, false, false);
    bb->Release();
}

void WorldDone(IDirect3DDevice9* dev) {
    if (!dev || dev != g_device) return;
    gputime::Mark(dev, "world");
    g_worldPass = false;   // (the interface pass follows: its screen-space draws are left as they are)
    g_inEffect = false;
    g_worldDev = dev;   // a device that runs the interface pass is a world device (not the front end)
    g_menuArmed = g_menuPending = false;
    // MSAA: the world was drawn into the multisampled twins. From here on, the real back buffer and depth are the game's again.
    bool ms = OwnTarget() && g_phase == Phase::World && g_rtMs && g_ms.rt && g_ms.bb;
    const bool supersampled = ssaa::requested && (ms || (g_phase == Phase::Done && !g_msFailed));
    const bool multisampled = ms;
    bool inCopy = false;   // the picture is in g_color, not in the back buffer
    if (OwnTarget()) g_phase = Phase::Done;   // (our own passes below name the real back buffer: they must not be redirected)
    // SSAO: with MSAA the world is resolved into the real back buffer first (the occlusion is applied to the resolved picture; SMAA follows),
    // and the single-sampled depth is made while the multisampled depth is still bound.
    // While a map loads (world state 10) the game can finish a world in which nothing was drawn. Copying the depth of such a frame made the AMD driver (26.12, RESZ) read
    // through a null pointer on a thread of its own, which then kept its lock: the game stood still for good at the next CreateTexture. There is nothing to shade in it either.
    const bool empty = ms && g_worldDraws == 0;
    if (empty) {
        static int shown = 0;
        if (shown++ < 3) ds2::log().Write("post: a world frame with nothing drawn in it: no contact shadows");
    }
    if (g_ssao != Ssao::Off && g_depth && !g_ssaoFailed && !empty && (!ms || g_msDepth != DepthSource::None)) {
        IDirect3DSurface9* target = nullptr;
        if (ms) {
            target = g_ms.bb;
            target->AddRef();
        } else if (FAILED(dev->GetRenderTarget(0, &target))) {
            target = nullptr;
        }
        if (target) {
            D3DSURFACE_DESC d{};
            target->GetDesc(&d);
            if (CreateShared(dev) && CreateTargets(dev, d.Width, d.Height, d.Format) && CreateSsao(dev, d.Width, d.Height)) {
                bool depth = true;
                if (ms || supersampled) {
                    static int frames = 0, drawsMax = 0;
                    static long long drawsSum = 0, ticksSum = 0;
                    ++frames;
                    drawsSum += g_twinDraws;
                    ticksSum += g_twinTicks;
                    if (g_twinDraws > drawsMax) drawsMax = g_twinDraws;
                    if (g_ms.loggedFrames++ < 3)
                        ds2::log().Write("post: SSAO with %s (%s): %d depth draws and %d clears repeated this frame", ssaa::requested ? "SSAA" : g_plain ? "one sample" : "MSAA",
                                         kDepthSource[static_cast<int>(g_msDepth)], g_twinDraws, g_twinClears);
                    else if (g_msDepth == DepthSource::Replay && frames % 3000 == 0) {   // (a long session's draw count, for the soak tests)
                        LARGE_INTEGER freq;
                        QueryPerformanceFrequency(&freq);
                        ds2::log().Write("post: SSAO replay: %d frames, %lld repeated draws per frame on average (%d at most), %.3f ms CPU per frame in the repeats",
                                         frames, drawsSum / frames, drawsMax, 1000.0 * ticksSum / freq.QuadPart / frames);
                    }
                }
                if (ms) {
                    depth = g_depthTaken || TakeDepth(dev);
                    gputime::Mark(dev, "depth copy");
                    // The usual case: the world is resolved once, into the copy the last passes read, and gets its shadows there. The back buffer is
                    // written by the last pass only. (Through the back buffer: two full-screen copies more.)
                    inCopy = g_merge && !supersampled && g_ssao == Ssao::On && !g_failed && (g_enabled || g_sharpen > 0) &&
                             SUCCEEDED(dev->StretchRect(g_ms.rt, nullptr, g_colorS, nullptr, D3DTEXF_NONE));
                    LeaveMs(dev, !inCopy);
                    gputime::Mark(dev, "resolve");
                    ms = false;
                }
                // (the target of this frame still holds the world after it has been left)
                const bool veil = g_veil.on && (inCopy || ((multisampled || supersampled) && g_ms.rt &&
                                  SUCCEEDED(dev->StretchRect(g_ms.rt, nullptr, g_colorS, nullptr, supersampled ? D3DTEXF_LINEAR : D3DTEXF_NONE))));
                gputime::Mark(dev, "veil copy");
                if (depth && !g_ms.readFailed && !(supersampled && g_msFailed)) RunSsao(dev, inCopy ? g_colorS : target, d, veil, inCopy);
            }
            target->Release();
        }
    }
    if (g_veil.target) {
        static int frames = 0, draws = 0;
        draws += g_veil.draws;
        if (++frames == 300) ds2::log().Detail("post: contact shadows under effects: %d draws a frame from the first effect on", draws / frames);
    }
    g_veil.on = false, g_veil.draws = 0;
    g_depthTaken = false;
    g_ms.drewEnlarged = false;
    g_twinDraws = g_twinClears = 0;
    g_twinTicks = 0;
    bool sharpen = g_sharpen > 0;
    if (ms && supersampled) {
        LeaveMs(dev, true);
        ms = false;
    }
    const bool smaa = g_enabled || (g_msaa && !multisampled && !supersampled);   // MSAA that is not active (first frame, refused, failed) falls back to SMAA
    if ((!smaa && !sharpen) || g_failed) {
        if (ms) LeaveMs(dev, true);
        return;
    }
    IDirect3DSurface9* bb = nullptr;   // the real back buffer (the target of the last pass)
    IDirect3DSurface9* src = nullptr;  // where the world is: the multisampled target, or the back buffer itself
    if (ms) {
        bb = g_ms.bb, bb->AddRef();
        src = g_ms.rt, src->AddRef();
    } else if (SUCCEEDED(dev->GetRenderTarget(0, &bb))) {
        src = bb, src->AddRef();
    } else {
        return;
    }
    D3DSURFACE_DESC desc{};
    bb->GetDesc(&desc);
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE || !CreateShared(dev) || !CreateTargets(dev, desc.Width, desc.Height, desc.Format)) {
        if (ms) LeaveMs(dev, true);
        bb->Release(), src->Release();
        return;
    }
    PostPasses(dev, bb, inCopy ? nullptr : src, desc, smaa, sharpen, ms);
    src->Release();
    bb->Release();
}

}  // namespace gfx::post

namespace gfx::post {

// SSAO on the finished world: occlusion from the INTZ depth, two depth-aware blur passes, then multiplied into
// the back buffer (blend zero, source colour). The depth texture is unbound as depth while it is sampled.
// veil: g_color is a copy of the world whose alpha says how much of the surface an effect leaves visible (veil.h).
// `bb`: the picture the shadows go into. `inCopy`: that is our copy g_color (with its alpha when `veil`), which the passes after this read.
void RunSsao(IDirect3DDevice9* dev, IDirect3DSurface9* bb, const D3DSURFACE_DESC& desc, bool veil, bool inCopy) {
    D3DMATRIX p{};
    if (FAILED(dev->GetTransform(D3DTS_PROJECTION, &p)) || p._34 == 0.0f) return;   // not a perspective view
    // Where the world is fogged out: the game's fog (read from the device now, before our passes change it) or, without
    // fog, the last stretch before the far plane. The far plane is the depth buffer's end (d = 1): z = P43 / (1 - P33).
    const float farZ = p._43 / (1.0f - p._33);
    float fogStart = 0.85f * farZ, fogEnd = farZ;
    DWORD fogOn = 0, fogS = 0, fogE = 0;
    dev->GetRenderState(D3DRS_FOGENABLE, &fogOn);
    dev->GetRenderState(D3DRS_FOGSTART, &fogS);
    dev->GetRenderState(D3DRS_FOGEND, &fogE);
    float fs, fe;
    std::memcpy(&fs, &fogS, 4);
    std::memcpy(&fe, &fogE, 4);
    // At this point the game has switched the fog off for the interface, but its start/end (world units, measured: jungle
    // 35..50 m, far plane 50 m) are still set. With fog on the far plane is the fog's end (docs/architecture/camera.md), so
    // values that agree with it are the world's fog; others (no fog in this map or a stale setting) leave the fallback.
    if (fs > 0.0f && fe > fs && std::fabs(fe - farZ) < 0.02f * farZ + 0.5f) {
        fogStart = fs;
        fogEnd = fe;
    }
    if (fogEnd > farZ) fogEnd = farZ;
    if (fogStart >= fogEnd) fogStart = 0.85f * fogEnd;
    static float loggedFar = 0, loggedEnd = 0;   // (a few lines at most: when the far plane or the fade changes, e.g. a new map or mood)
    static int logged = 0;
    if (logged < 8 && (std::fabs(farZ - loggedFar) > 0.5f || std::fabs(fogEnd - loggedEnd) > 0.5f)) {
        ++logged;
        loggedFar = farZ, loggedEnd = fogEnd;
        ds2::log().Write("post: SSAO fog fade: far plane %.1f m, device fog %s (start %.3f, end %.3f) -> AO fades out over %.1f..%.1f m",
                         farZ, fogOn ? "on" : "off", fs, fe, fogStart, fogEnd);
    }
    // A screen-space draw may already have resolved the colour and left the enlarged target.
    auto* source = g_ms.drewEnlarged && !g_depthTaken ? g_ms.enlarged : g_depth;
    IDirect3DSurface9* depth = nullptr;
    const HRESULT bound = dev->GetDepthStencilSurface(&depth);
    if ((FAILED(bound) && bound != D3DERR_NOTFOUND) || FAILED(g_state->Capture()) || FAILED(dev->SetDepthStencilSurface(nullptr))) {
        Release(depth);
        ssaa::Failed("depth unbind");
        return;
    }
    gfx::tweaks::BypassFiltering(true);
    const float metrics[4] = {1.0f / desc.Width, 1.0f / desc.Height, static_cast<float>(desc.Width), static_cast<float>(desc.Height)};
    const float projTerms[4] = {p._11, p._22, p._33, p._43};
    const float params[4] = {g_ssaoRadius, g_ssaoIntensity, 0.05f, g_ssaoFade};
    const float dbg[4] = {g_ssao == Ssao::DebugZPack ? 2.0f : g_ssao == Ssao::DebugDepth ? 1.0f : 0.0f, 0, 0, 0};
    static bool projLogged = false;
    if (g_ssao == Ssao::DebugZPack && !projLogged) {   // the terms an offline tool needs to rebuild view positions from the packed depth
        projLogged = true;
        ds2::log().Write("post: SSAO debug-zpack: projection P11 %.6f P22 %.6f P33 %.6f P43 %.6f, target %ux%u", p._11, p._22, p._33, p._43,
                         desc.Width, desc.Height);
    }
    dev->SetVertexShaderConstantF(0, metrics, 1);
    dev->SetPixelShaderConstantF(0, metrics, 1);
    dev->SetPixelShaderConstantF(1, projTerms, 1);
    dev->SetPixelShaderConstantF(2, params, 1);
    // Keep the sky and the broad key fixed to world axes as the camera turns.
    // The extra colour copy uses the existing post target. Fall back to contact shadows on failure.
    D3DMATRIX view{};
    const bool lit = g_ssao == Ssao::Lit && SUCCEEDED(dev->GetTransform(D3DTS_VIEW, &view)) &&
                     (veil || SUCCEEDED(dev->StretchRect(bb, nullptr, g_colorS, nullptr, D3DTEXF_NONE)));
    const float cover[4] = {veil ? 1.0f : 0.0f, 0, 0, 0};
    dev->SetPixelShaderConstantF(10, cover, 1);
    if (lit) dev->SetPixelShaderConstantF(6, &view._11, 3);
    const float fade[4] = {fogStart, fogEnd, farZ, lit ? 1.0f : 0.0f};
    dev->SetPixelShaderConstantF(5, fade, 1);
    dev->SetPixelShaderConstantF(4, dbg, 1);
    PassStates(dev);
    bool ok = BindDepth(dev, source, metrics);
    const bool occlusion = g_ssao != Ssao::DebugDepth && g_ssao != Ssao::DebugZPack;
    if (ok && occlusion) {
        const UINT fw = FarSize(desc.Width, g_farStep), fh = FarSize(desc.Height, g_farStep);
        const float farMetrics[4] = {1.0f / fw, 1.0f / fh, 0, 0};
        const float farGrid[4] = {static_cast<float>(g_farStep), 1.0f / g_farStep, farMetrics[0], farMetrics[1]};
        dev->SetVertexShaderConstantF(0, farMetrics, 1);
        dev->SetPixelShaderConstantF(19, farGrid, 1);
        ok = Pass(dev, g_farS, false, g_fullVS, g_farPS);
        dev->SetVertexShaderConstantF(0, metrics, 1);
        ok = ok && Sampler(dev, 2, g_far, D3DTEXF_POINT) && Pass(dev, g_aoS, false, g_fullVS, g_aoPS);
        gputime::Mark(dev, "occlusion");
    }
    if (ok && occlusion) {
        Sampler(dev, 1, g_ao, D3DTEXF_POINT);
        const float stop = g_aoFormat == D3DFMT_A8R8G8B8 ? 0.05f : 0.02f;   // (8 bits cannot tell smaller distances apart)
        const float h[4] = {1.0f / desc.Width, 0, stop, 0}, v[4] = {0, 1.0f / desc.Height, stop, 0};
        dev->SetPixelShaderConstantF(3, h, 1);
        Pass(dev, g_ao2S, false, g_fullVS, g_blurPS);
        Sampler(dev, 1, g_ao2, D3DTEXF_POINT);
        dev->SetPixelShaderConstantF(3, v, 1);
        if (inCopy && veil) Sampler(dev, 2, g_color, D3DTEXF_POINT);
        Pass(dev, g_aoS, false, g_fullVS, inCopy && veil ? g_blurSeenPS : g_blurPS);
        dev->SetTexture(2, nullptr);   // (drawn into next)
        gputime::Mark(dev, "blur");
        Sampler(dev, 1, g_ao, D3DTEXF_POINT);
    }
    if (ok && lit) {
        ok = radiance::Illuminate(dev, metrics, view, source) && Sampler(dev, 0, g_color, D3DTEXF_POINT) &&
             Pass(dev, bb, false, g_fullVS, g_applyPS);
    } else if (ok && (g_ssao == Ssao::On || g_ssao == Ssao::Lit)) {
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
        dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        if (veil && !inCopy) Sampler(dev, 0, g_color, D3DTEXF_POINT);
        ok = Pass(dev, bb, false, g_fullVS, inCopy ? g_darkenPS : g_applyPS);
    } else if (ok) {
        ok = Pass(dev, bb, false, g_fullVS, g_debugPS);
    }
    if (!ok) ssaa::Failed("sampling");
    gputime::Mark(dev, "apply");
    for (DWORD s = 0; s < (lit ? 9u : 3u); ++s) dev->SetTexture(s, nullptr);
    if (inCopy || !ok) dev->SetRenderTarget(0, inCopy ? g_ms.bb : bb);
    dev->SetDepthStencilSurface(depth);
    Release(depth);
    gfx::tweaks::BypassFiltering(false);
    g_state->Apply();
}

}  // namespace gfx::post
