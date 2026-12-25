// DS2Fixes: the radar's coloured dots (party members, friends, enemies) are invisible on some graphics drivers.
//
// Evidence (docs/handoff/bw-radar-dots-flip-softness.md, measured with the ds2dev harness on an RX 7900 XTX, native Direct3D 9 and DXVK, stock game
// included): the radar draws each dot as a pre-transformed 2x2 pixel quad (DrawPrimitive, two triangles, vertex colour green / blue / red) with NO
// texture bound. Its stage 0 is colour = SELECTARG2 (the diffuse colour) and alpha = MODULATE with ARG1 = TEXTURE, so the alpha of every dot is read
// from a texture that is not there. The Direct3D 9 rule is that an unbound texture reads as opaque (alpha 1), which is what the hardware of 2006 did;
// the current AMD driver and DXVK read alpha 0 instead, and the dots are blended away (dgVoodoo's d3d9.dll shows them). The fix gives exactly those
// draws what the rule says: a 1x1 opaque texture for the length of the draw, NULL again afterwards.
//
// Narrow on purpose: only while the radar call of the interface pass runs (d3dhub RadarCall), only DrawPrimitive (what the dots use), only when
// stage 0 is enabled, has no texture bound, reads TEXTURE in its ALPHA arguments and does NOT read it in its colour arguments (so the texture's
// colour cannot change what is drawn: a white and a black texture give the same result). Everything else in the interface keeps what it had.
// Cost: outside the radar call the hook is one boolean test; inside it (a few dozen draws) a GetTexture per draw and, for an untextured draw, the stage state.
//
// [Fixes] RadarDots = 1 (default), 0 = off. Needs the d3d hub (any of the plugins can own it); an older hub ignores the RadarCall member and the dots stay as the driver draws them.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include "../common/vtable_hook.h"

namespace {

using DP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
HRESULT STDMETHODCALLTYPE HookDP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT start, UINT count);
ds2::VtableHook g_dp(81, reinterpret_cast<void*>(HookDP));   // IDirect3DDevice9::DrawPrimitive

bool g_inRadar = false;                    // the radar call of the interface pass is running (main thread only)
volatile LONG g_enabled = 1;               // [Fixes] RadarDots (also the test harness' switch): 0 = hook does nothing (ds2dev `poke` at the address the Detail log names): one process, same frame, fix on and off
IDirect3DTexture9* g_white = nullptr;      // 1x1 opaque white, D3DPOOL_DEFAULT (a managed pool does not exist on a Direct3D 9Ex device)
IDirect3DDevice9* g_whiteDev = nullptr;
bool g_whiteFailed = false;
long g_fixed = 0, g_skippedColour = 0;
bool g_registered = false;                 // the hub callbacks are in (they cannot be taken out)

// Does a stage argument read the stage's texture?
bool IsTexture(DWORD arg) { return (arg & D3DTA_SELECTMASK) == D3DTA_TEXTURE; }

// Which of the three arguments an operation uses (bit 0 = ARG0, 1 = ARG1, 2 = ARG2), and whether the operation itself reads the texture's alpha.
struct OpUse {
    unsigned args;
    bool texAlpha;
};
OpUse Use(DWORD op) {
    switch (op) {
    case D3DTOP_DISABLE: return {0, false};
    case D3DTOP_SELECTARG1: return {2, false};
    case D3DTOP_SELECTARG2: return {4, false};
    case D3DTOP_BLENDTEXTUREALPHA:
    case D3DTOP_BLENDTEXTUREALPHAPM: return {6, true};
    case D3DTOP_MULTIPLYADD:
    case D3DTOP_LERP: return {7, false};
    default: return {6, false};   // MODULATE, ADD, SUBTRACT, the blends, the bump and dot-product ops: ARG1 and ARG2
    }
}

// Does stage 0's alpha read the texture, and its colour? (Get* calls: only for a draw that has no texture bound.)
bool Stage0(IDirect3DDevice9* dev, bool* alphaReads, bool* colourReads) {
    DWORD cop = 0, aop = 0, c0 = 0, c1 = 0, c2 = 0, a0 = 0, a1 = 0, a2 = 0;
    if (FAILED(dev->GetTextureStageState(0, D3DTSS_COLOROP, &cop)) || FAILED(dev->GetTextureStageState(0, D3DTSS_ALPHAOP, &aop))) return false;
    if (aop == D3DTOP_DISABLE) {   // (stage 0 with no alpha operation: the alpha comes from the colour operation's stage, never from the texture)
        *alphaReads = *colourReads = false;
        return true;
    }
    dev->GetTextureStageState(0, D3DTSS_COLORARG0, &c0);
    dev->GetTextureStageState(0, D3DTSS_COLORARG1, &c1);
    dev->GetTextureStageState(0, D3DTSS_COLORARG2, &c2);
    dev->GetTextureStageState(0, D3DTSS_ALPHAARG0, &a0);
    dev->GetTextureStageState(0, D3DTSS_ALPHAARG1, &a1);
    dev->GetTextureStageState(0, D3DTSS_ALPHAARG2, &a2);
    const OpUse cu = Use(cop), au = Use(aop);
    *colourReads = cu.texAlpha || ((cu.args & 1) && IsTexture(c0)) || ((cu.args & 2) && IsTexture(c1)) || ((cu.args & 4) && IsTexture(c2));
    *alphaReads = au.texAlpha || ((au.args & 1) && IsTexture(a0)) || ((au.args & 2) && IsTexture(a1)) || ((au.args & 4) && IsTexture(a2));
    return true;
}

void ReleaseWhite() {
    if (g_white) g_white->Release();
    g_white = nullptr;
    g_whiteDev = nullptr;
    g_whiteFailed = false;
}

IDirect3DTexture9* White(IDirect3DDevice9* dev) {
    if (g_white && g_whiteDev == dev) return g_white;
    if (g_white) ReleaseWhite();   // (made for another device: the game replaced it without our BeforeCreate, or the reuse path)
    if (g_whiteFailed) return nullptr;
    IDirect3DTexture9* tex = nullptr;
    HRESULT hr = dev->CreateTexture(1, 1, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &tex, nullptr);
    D3DLOCKED_RECT lr;
    if (SUCCEEDED(hr) && SUCCEEDED(tex->LockRect(0, &lr, nullptr, D3DLOCK_DISCARD))) {
        *static_cast<DWORD*>(lr.pBits) = 0xFFFFFFFF;
        tex->UnlockRect(0);
    } else if (SUCCEEDED(hr)) {
        hr = D3DERR_INVALIDCALL;
        tex->Release();
        tex = nullptr;
    }
    if (FAILED(hr)) {
        g_whiteFailed = true;   // (until the next device event: one line, no retry on every draw)
        ds2::log().Write("RadarDots: could not make the 1x1 texture (0x%08lX): the radar's dots stay as the driver draws them", static_cast<unsigned long>(hr));
        return nullptr;
    }
    g_white = tex;
    g_whiteDev = dev;
    return g_white;
}

HRESULT STDMETHODCALLTYPE HookDP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT start, UINT count) {
    const DP_t orig = g_dp.Original<DP_t>(dev);
    if (!g_inRadar || !g_enabled) return orig(dev, t, start, count);
    IDirect3DBaseTexture9* bound = nullptr;
    if (FAILED(dev->GetTexture(0, &bound))) return orig(dev, t, start, count);   // (a pure device cannot be asked: leave it)
    if (bound) {
        bound->Release();
        return orig(dev, t, start, count);
    }
    bool alphaReads = false, colourReads = false;
    if (!Stage0(dev, &alphaReads, &colourReads) || !alphaReads) return orig(dev, t, start, count);
    if (colourReads) {   // an unbound texture's colour is up to the driver too, and a white one is not what the rule says: not ours to change
        if (++g_skippedColour == 1) ds2::log().Detail("RadarDots: a radar draw reads an unbound texture in its colour too: left as it is");
        return orig(dev, t, start, count);
    }
    IDirect3DTexture9* white = White(dev);
    if (!white) return orig(dev, t, start, count);
    if (++g_fixed == 1)
        ds2::log().Write("RadarDots: first radar draw whose alpha reads an unbound texture (%u triangles): given a 1x1 opaque texture, as in the Direct3D 9 rule", count);
    dev->SetTexture(0, white);
    const HRESULT hr = orig(dev, t, start, count);
    dev->SetTexture(0, nullptr);
    return hr;
}

void RadarCall(IDirect3DDevice9*, void*, bool begin) {
    g_inRadar = begin;
    if (!begin && g_fixed) {
        static long logged = 0;
        if (g_fixed - logged >= 100000) {   // (a once-in-a-while count for a long session's log, not per frame)
            logged = g_fixed;
            ds2::log().Detail("RadarDots: %ld radar draws given the 1x1 texture so far", g_fixed);
        }
    }
}

void Install(IDirect3DDevice9* dev) { g_dp.Install(dev); }
void OnCreated(IDirect3DDevice9* dev, const D3DPRESENT_PARAMETERS*, bool) { Install(dev); }
void OnFrame(IDirect3DDevice9* dev) { Install(dev); }   // (the native Direct3D 9 on current AMD drivers rewrites a new device's table)
void OnBeforeCreate() { ReleaseWhite(); }               // a texture keeps its device alive: let go before the game makes the next one
void OnBeforeReset(IDirect3DDevice9*) { ReleaseWhite(); g_inRadar = false; }

}  // namespace

void InstallRadarDots() {
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Fixes");
    if (!hub) {
        ds2::log().Write("SKIP RadarDots: no usable d3d hub");
        return;
    }
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes radar dots";
    cb.priority = 60;
    cb.BeforeCreate = OnBeforeCreate;
    cb.Created = OnCreated;
    cb.BeforeReset = OnBeforeReset;
    cb.AfterReset = [](IDirect3DDevice9* dev, const D3DPRESENT_PARAMETERS*, bool) { Install(dev); };
    cb.Frame = OnFrame;
    cb.RadarCall = RadarCall;
    const DWORD need = ds2::d3dhub::kHaveDevice | ds2::d3dhub::kHavePresent | ds2::d3dhub::kHaveWorld;
    const DWORD have = hub->Register(&cb);
    g_registered = (have & need) == need;
    if ((have & need) != need)
        ds2::log().Write("SKIP RadarDots: the Direct3D hooks it needs are not all available (0x%lX of 0x%lX)", static_cast<unsigned long>(have), static_cast<unsigned long>(need));
    else
        ds2::log().Detail("RadarDots: on (an untextured radar draw whose alpha reads the texture gets a 1x1 opaque one); test switch @%p", const_cast<LONG*>(&g_enabled));
}

int ApplyRadarDots(bool on) {
    g_enabled = on ? 1 : 0;
    static bool tried = false;                     // (callbacks cannot be taken out: never register twice)
    if (on && !g_registered && !tried) tried = true, InstallRadarDots();   // (the next frame hooks the device there is)
    return !on || g_registered ? 1 : -1;
}
