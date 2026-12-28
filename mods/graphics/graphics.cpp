#include "../common/livefeature.h"
#include <cstdlib>
#include <cstring>

namespace gfx::tweaks {

void ConfigureFiltering(int anisotropy, float lodBias);
bool InstallShadersFix();
bool InstallPortraitFix();
void ConfigureShadows(const char* size, bool clean);   // shadows/shadows.cpp
int ApplyShadowsLive(const char* key, const char* value);
void InstallMissingShadows();   // shadows/missingshadows.cpp
bool InstallPortraitFixBw();   // portrait_bw.cpp

namespace {

void InstallPortrait() {
    if (ds2::ExeKind() == ds2::Exe::BrokenWorld) InstallPortraitFixBw();   // portrait_bw.cpp: the 2.2 generator is another function
    else InstallPortraitFix();
}

ds2::LiveFeature g_portrait("Graphics", "PortraitFix", InstallPortrait);
ds2::LiveFeature g_missingShadows("Graphics", "FixMissingShadows", InstallMissingShadows);

}  // namespace

// Installs the code patches (Shaders, PortraitFix, the shadows: no Direct3D needed) and reads the sampler settings.
void Configure(const ds2::Ini& ini) {
    char shaders[16];
    ini.String("Graphics", "Shaders", "fix", shaders, sizeof(shaders), "Display");
    if (_stricmp(shaders, "game") != 0) InstallShadersFix();   // (read by the game once, while it starts: not switched live)
    g_portrait.Start(ini.Bool("Graphics", "PortraitFix", true, "Display"));
    char shadow[16];
    ini.String("Graphics", "ShadowSize", "game", shadow, sizeof(shadow), "Display");
    ConfigureShadows(shadow, ini.Bool("Graphics", "CleanShadows", false, "Display"));
    if (ds2::ExeKind() == ds2::Exe::BrokenWorld) g_missingShadows.Start(ini.Bool("Graphics", "FixMissingShadows", true, "Display"));
    char bias[16];
    ini.String("Graphics", "TextureLodBias", "0", bias, sizeof(bias), "Display");
    ConfigureFiltering(ini.Int("Graphics", "Anisotropy", 16, "Display"), static_cast<float>(std::atof(bias)));
}

int ApplyPatchLive(const char* key, const char* value) {
    if (!_stricmp(key, "FixMissingShadows") && ds2::ExeKind() != ds2::Exe::BrokenWorld) return 1;   // Dungeon Siege II has nothing to fix there
    if (const int r = ApplyShadowsLive(key, value)) return r;
    return ds2::LiveFeature::Apply("Graphics", key, value);
}

}  // namespace gfx::tweaks
