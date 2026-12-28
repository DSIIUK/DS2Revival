// DS2Graphics.asi - picture quality for Dungeon Siege II (Steam v2.3) and Broken World: anti-aliasing (SMAA), contrast-adaptive
// sharpening, SSAO, anisotropic filtering, texture LOD bias, the Shaders option fix, shadow size and the Steam
// multiplayer portrait fix ([Graphics] section; older files kept the keys in DS2Widescreen's [Display]). Works with or
// without DS2Widescreen and in every window mode; delete the .asi to turn it all off. See docs/architecture/graphics.md.
//
// The Direct3D hooks it needs (device creation / reset, the per-frame point, the "3D world finished" point) are the shared
// hub's (mods/common/d3dhub.h): when DS2Widescreen is loaded too, whichever plugin loads first installs each patch once
// and the other only registers callbacks. Anti-aliasing runs at the world-finished point, priority 100: after the HUD
// scale's setup (0) and before photo mode's picture (200), which therefore shows the anti-aliased world.
#include "../common/d3dhub.h"
#include "../common/plugin.h"

namespace gfx {
namespace tweaks {
int ApplyLive(const char* key, const char* value);
int ApplyPatchLive(const char* key, const char* value);
void Configure(const ds2::Ini& ini);
void DeviceCreated(IDirect3DDevice9* dev);
void Revalidate(IDirect3DDevice9* dev);
}  // namespace tweaks
namespace glow {
void Install(const ds2::Ini& ini);
int ApplyLive(const char* key, const char* value);
}
namespace water {
void Install(const ds2::Ini& ini);
int ApplyLive(const char* key, const char* value);
}
namespace post {
int ApplyLive(const char* key, const char* value);
void Read(const ds2::Ini& ini);
void BeforeCreate();
void DeviceCreated(IDirect3DDevice9* dev);
void BeforeReset();
void AfterReset(IDirect3DDevice9* dev);
void WorldDone(IDirect3DDevice9* dev);
void Frame(IDirect3DDevice9* dev);
}  // namespace post
}  // namespace gfx

namespace {

bool g_hooked = false;   // the hub calls us (device and world-finished point)

// Registered whatever is on at start-up, so that everything can be switched on later; each part returns early while it is off.
void BeforeCreate() { gfx::post::BeforeCreate(); }
void Created(IDirect3DDevice9* dev, const D3DPRESENT_PARAMETERS*, bool) {
    gfx::tweaks::DeviceCreated(dev);
    gfx::post::DeviceCreated(dev);
}
void BeforeReset(IDirect3DDevice9*) { gfx::post::BeforeReset(); }
void AfterReset(IDirect3DDevice9* dev, const D3DPRESENT_PARAMETERS*, bool) { gfx::post::AfterReset(dev); }
void Frame(IDirect3DDevice9* dev) {
    gfx::tweaks::Revalidate(dev);
    gfx::post::Frame(dev);   // (MSAA: hooks back into the table, a frame without the interface pass resolved; changed modes)
}
void WorldFinished(IDirect3DDevice9* dev) { gfx::post::WorldDone(dev); }

}  // namespace

BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    ds2::Plugin plugin;
    if (!ds2::StartPlugin(self, "DS2Graphics", plugin)) return TRUE;
    ds2::SummaryAtExit summary;
    ds2::Ini ini(plugin.ini);   // [Graphics]; older files keep the keys in [Display] (read as the fallback)
    gfx::glow::Install(ini);   // code patch too (FinerGlow)
    gfx::water::Install(ini);   // the same (FinerWater)
    gfx::tweaks::Configure(ini);   // the code patches (Shaders, PortraitFix, the shadows) and the sampler settings
    gfx::post::Read(ini);
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Graphics");
    if (!hub) return TRUE;
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Graphics";
    cb.priority = ds2::d3dhub::kPrioGraphics;
    cb.BeforeCreate = BeforeCreate;
    cb.Created = Created;
    cb.BeforeReset = BeforeReset;
    cb.AfterReset = AfterReset;
    cb.Frame = Frame;   // (the per-frame point puts the sampler / MSAA hooks back)
    cb.WorldFinished = WorldFinished;
    DWORD have = hub->Register(&cb);
    if (!(have & ds2::d3dhub::kHaveDevice))
        ds2::log().Write("graphics: the Direct3D device hook is not available - anti-aliasing and filtering are off");
    else if (!(have & ds2::d3dhub::kHaveWorld))
        ds2::log().Write("graphics: the world-finished point is not available - anti-aliasing, sharpening and SSAO are off");
    g_hooked = (have & ds2::d3dhub::kHaveDevice) && (have & ds2::d3dhub::kHaveWorld);
    return TRUE;
}

// A setting changed while the game runs (the in-game settings page, DS2RevivalUI.asi). 1 = applied now, 0 = not a live setting of this
// plugin, -1 = a restart is needed (docs/handoff/live-settings-audit.md). Same contract as DS2Widescreen's export.
#pragma comment(linker, "/EXPORT:DS2ApplyLiveSetting=_DS2ApplyLiveSetting@12")
extern "C" int __stdcall DS2ApplyLiveSetting(const char* section, const char* key, const char* value) {
    if (!section || !key || !value) return 0;
    const bool hd = !_stricmp(section, "Display") && !_stricmp(key, "HdFeatures");   // HD material lighting is one of them
    if (hd) { const int r = gfx::post::ApplyLive(key, value); return r == 1 && !g_hooked ? -1 : r; }
    if (_stricmp(section, "Graphics") != 0) return 0;
    int r = gfx::tweaks::ApplyPatchLive(key, value);   // code patches: no Direct3D needed
    if (r == 0) r = gfx::glow::ApplyLive(key, value);
    if (r == 0) r = gfx::water::ApplyLive(key, value);
    if (r != 0) return r;
    r = gfx::post::ApplyLive(key, value);
    if (r == 0) r = gfx::tweaks::ApplyLive(key, value);
    if (r == 1 && !g_hooked) r = -1;
    return r;
}
