// Graphics quality options the engine does not have ([Graphics] section, DS2Graphics; older files had them in [Display]):
//   Anisotropy=16 (default; 0/1 = off, or 2..16): the engine only knows bilinear/trilinear filtering
//     ("texture_filtering"), and DS2's tilted camera looks at the ground at a grazing angle, so ground textures
//     blur a few metres from the hero. IDirect3DDevice9::SetSamplerState (vtable slot 69) is hooked: a linear
//     minification filter becomes anisotropic (capped at the device's MaxAnisotropy) and a point mip filter
//     becomes linear (trilinear). Point filters (our sharp menu/HUD scaling, pixel art) are left alone.
#include "../common/patch.h"
#include "../common/vtable_hook.h"
#include <d3d9.h>
#include <cstdlib>
#include <cstring>

namespace {

int g_anisotropy = 16;
DWORD g_maxAnisotropy = 0;   // effective, from the device's caps
float g_lodBias = 0.0f;      // [Graphics] TextureLodBias: negative = sharper (higher-resolution) mip levels
bool g_logged = false;
DWORD g_deviceMaxAniso = 0;   // the device's MaxAnisotropy cap (0 = not known / not supported), kept for ApplyLive

using SetSamplerState_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, D3DSAMPLERSTATETYPE, DWORD);
HRESULT STDMETHODCALLTYPE HookSetSamplerState(IDirect3DDevice9* dev, DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value);
ds2::VtableHook g_samplerHook(69, reinterpret_cast<void*>(HookSetSamplerState));

bool g_bypass = false;   // our own passes (post.cpp) set exactly the filters they need

HRESULT STDMETHODCALLTYPE HookSetSamplerState(IDirect3DDevice9* dev, DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value) {
    static unsigned calls = 0;   // diagnostics: a driver that swaps the device's table after creation would silence this hook
    ++calls;
    if (calls == 1 || calls == 5000 || calls == 100000 || calls == 1000000 || calls == 10000000)
        ds2::log().Detail("graphics: SetSamplerState hook call #%u", calls);
    auto real = g_samplerHook.Original<SetSamplerState_t>(dev);
    if (g_lodBias != 0.0f && !g_bypass && type == D3DSAMP_MIPFILTER && value != D3DTEXF_NONE) {
        DWORD bias;   // the state takes the float's bits
        std::memcpy(&bias, &g_lodBias, sizeof(bias));
        real(dev, sampler, D3DSAMP_MIPMAPLODBIAS, bias);
    }
    if (g_maxAnisotropy > 1 && !g_bypass) {
        if (type == D3DSAMP_MINFILTER && value == D3DTEXF_LINEAR) {
            real(dev, sampler, D3DSAMP_MAXANISOTROPY, g_maxAnisotropy);
            value = D3DTEXF_ANISOTROPIC;
        } else if (type == D3DSAMP_MIPFILTER && value == D3DTEXF_POINT) {
            value = D3DTEXF_LINEAR;
        } else if (type == D3DSAMP_MAXANISOTROPY && value < g_maxAnisotropy) {
            value = g_maxAnisotropy;
        }
    }
    return real(dev, sampler, type, value);
}

}  // namespace

namespace gfx::tweaks {

void BypassFiltering(bool on) { g_bypass = on; }

bool ConfigureFiltering(int anisotropy, float lodBias) {
    g_anisotropy = anisotropy;
    g_lodBias = lodBias;
    return g_anisotropy > 1 || g_lodBias != 0.0f;
}

void Revalidate(IDirect3DDevice9* dev) {
    if (dev && (g_anisotropy > 1 || g_lodBias != 0.0f) && g_logged) g_samplerHook.Install(dev);
}

void DeviceCreated(IDirect3DDevice9* dev) {
    if ((g_anisotropy <= 1 && g_lodBias == 0.0f) || !dev) return;
    D3DCAPS9 caps{};
    if (g_anisotropy > 1 && SUCCEEDED(dev->GetDeviceCaps(&caps))) {
        g_deviceMaxAniso = caps.MaxAnisotropy;
        g_maxAnisotropy = static_cast<DWORD>(g_anisotropy) < caps.MaxAnisotropy ? g_anisotropy : caps.MaxAnisotropy;
        if (!(caps.TextureFilterCaps & D3DPTFILTERCAPS_MINFANISOTROPIC)) g_maxAnisotropy = 0;
    }
    if (!g_logged) {
        if (g_anisotropy > 1)
            ds2::log().Write(g_maxAnisotropy > 1 ? "graphics: %lux anisotropic filtering (device max %lu), trilinear mipmaps"
                                                 : "graphics: anisotropic filtering not supported (device max %lu)",
                             g_maxAnisotropy > 1 ? g_maxAnisotropy : caps.MaxAnisotropy, caps.MaxAnisotropy);
        if (g_lodBias != 0.0f) ds2::log().Write("graphics: texture LOD bias %.2f", g_lodBias);
        g_logged = true;
    }
    g_samplerHook.Install(dev);
}

// A setting changed while the game runs (DS2ApplyLiveSetting of DS2Graphics). The sampler hook reads g_lodBias and g_maxAnisotropy at
// every SetSamplerState call; the game sets its samplers again for every material, so a new value reaches the picture within a frame.
// -1 = the hook was never installed (both settings were off at start-up): a restart is needed.
int ApplyLive(const char* key, const char* value) {
    if (!_stricmp(key, "TextureLodBias")) {
        if (!g_logged) return -1;
        g_lodBias = static_cast<float>(std::atof(value));
        ds2::log().Write("graphics: TextureLodBias changed live to %.2f", g_lodBias);
        return 1;
    }
    if (!_stricmp(key, "Anisotropy")) {
        if (!g_logged || !g_deviceMaxAniso) return -1;
        g_anisotropy = std::atoi(value);
        g_maxAnisotropy = g_anisotropy > 1 ? (static_cast<DWORD>(g_anisotropy) < g_deviceMaxAniso ? g_anisotropy : g_deviceMaxAniso) : 0;
        ds2::log().Write("graphics: Anisotropy changed live to %d (effective %lu)", g_anisotropy, g_maxAnisotropy);
        return 1;
    }
    return 0;
}

}  // namespace gfx::tweaks
