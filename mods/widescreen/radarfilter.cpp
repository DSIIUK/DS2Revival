// [Display] RadarFilter=smooth without the HUD layer (Mode=window).
//
// The game draws the corner radar's map tiles, dots and mask with POINT sampling; while the camera turns, the map rotates under that
// filter and its thin lines crawl (roadmap R20). In the borderless and fullscreen modes the HUD layer (hud.cpp) draws the radar at the
// screen's resolution and filters it bilinearly. In Mode=window that layer is not installed (the world is the window's size and the interface
// is laid out for it), so this file does only the one thing that matters there: while the radar call of the interface pass runs, the
// four draw calls of the device switch a point-sampled stage 0 to bilinear and put it back afterwards. No shader, no layer, no scaling.
#include "../common/d3dhub.h"
#include "../common/patch.h"
#include <d3d9.h>

namespace {

bool g_in = false;   // the radar call is running
using DP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
using DIP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
using DPUP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
using DIPUP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
HRESULT STDMETHODCALLTYPE HookDP(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
HRESULT STDMETHODCALLTYPE HookDIP(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
HRESULT STDMETHODCALLTYPE HookDPUP(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
HRESULT STDMETHODCALLTYPE HookDIPUP(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
ds2::VtableHook g_dp(81, reinterpret_cast<void*>(HookDP));
ds2::VtableHook g_dip(82, reinterpret_cast<void*>(HookDIP));
ds2::VtableHook g_dpup(83, reinterpret_cast<void*>(HookDPUP));
ds2::VtableHook g_dipup(84, reinterpret_cast<void*>(HookDIPUP));

// Bilinear for the length of one draw when the game asked for point sampling.
struct Smooth {
    IDirect3DDevice9* dev;
    DWORD minF = 0, magF = 0;
    bool on = false;
    explicit Smooth(IDirect3DDevice9* d) : dev(d) {
        if (!g_in) return;
        if (FAILED(dev->GetSamplerState(0, D3DSAMP_MINFILTER, &minF)) || FAILED(dev->GetSamplerState(0, D3DSAMP_MAGFILTER, &magF))) return;
        static int logged = 0;
        if (logged < 4) {
            ++logged;
            ds2::log().Write("hud: radar draw #%d (window mode): game sampler min=%lu mag=%lu (1 = point, 2 = linear)", logged, static_cast<unsigned long>(minF),
                             static_cast<unsigned long>(magF));
        }
        if (minF == D3DTEXF_POINT || magF == D3DTEXF_POINT) {
            dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
            dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
            on = true;
        }
    }
    ~Smooth() {
        if (!on) return;
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, minF);
        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, magF);
    }
};

HRESULT STDMETHODCALLTYPE HookDP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT a, UINT b) {
    Smooth s(dev);
    return g_dp.Original<DP_t>(dev)(dev, t, a, b);
}
HRESULT STDMETHODCALLTYPE HookDIP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT a, UINT b, UINT c, UINT d, UINT e) {
    Smooth s(dev);
    return g_dip.Original<DIP_t>(dev)(dev, t, a, b, c, d, e);
}
HRESULT STDMETHODCALLTYPE HookDPUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT a, const void* b, UINT c) {
    Smooth s(dev);
    return g_dpup.Original<DPUP_t>(dev)(dev, t, a, b, c);
}
HRESULT STDMETHODCALLTYPE HookDIPUP(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, UINT a, UINT b, UINT c, const void* d, D3DFORMAT e, const void* f, UINT g) {
    Smooth s(dev);
    return g_dipup.Original<DIPUP_t>(dev)(dev, t, a, b, c, d, e, f, g);
}

void Install(IDirect3DDevice9* dev) {
    g_dp.Install(dev);
    g_dip.Install(dev);
    g_dpup.Install(dev);
    g_dipup.Install(dev);
}

void Created(IDirect3DDevice9* dev, const D3DPRESENT_PARAMETERS*, bool) { Install(dev); }
void Frame(IDirect3DDevice9* dev) { Install(dev); }
void WorldFinished(IDirect3DDevice9*) {}

// The radar call (`radar` = the UIRadar, its mode at +4: 0 and 2 the round corner radar, 3 the Tab overlay map, 1 hidden). Returning true makes the hub call
// Unbind afterwards; nothing is bound.
bool BindRadar(IDirect3DDevice9*, void* radar) {
    g_in = radar != nullptr;
    return g_in;
}
void Unbind() { g_in = false; }

}  // namespace

namespace widescreen::radarfilter {

bool Wanted(const ds2::Ini& ini) {
    char v[16];
    ini.String("Display", "RadarFilter", "smooth", v, sizeof(v));
    return _stricmp(v, "point") != 0;
}

bool Register(const ds2::d3dhub::Api* hub) {
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Widescreen radar filter";
    cb.priority = ds2::d3dhub::kPrioHud;
    cb.Created = Created;
    cb.Frame = Frame;
    cb.WorldFinished = WorldFinished;   // (asks the hub for the radar call)
    cb.BindRadar = BindRadar;
    cb.UnbindInterface = Unbind;
    const DWORD need = ds2::d3dhub::kHaveDevice | ds2::d3dhub::kHavePresent | ds2::d3dhub::kHaveWorld;
    const DWORD have = hub->Register(&cb);
    if ((have & need) != need) {
        ds2::log().Write("SKIP display: radar filter (window mode) - the Direct3D hooks it needs are not all available (0x%lX of 0x%lX)", have, need);
        return false;
    }
    ds2::log().Write("display: radar filter (window mode): the radar's point-sampled map is drawn bilinear");
    return true;
}

}  // namespace widescreen::radarfilter
