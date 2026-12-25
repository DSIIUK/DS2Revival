#include "../common/livefeature.h"
#include <cstdlib>
#include <cstring>

namespace gfx::tweaks {

void ConfigureFiltering(int anisotropy, float lodBias);
bool InstallShadersFix();
bool InstallPortraitFix();
void SetShadowSize(const char* value);
void InstallShadowSize();
bool InstallPortraitFixBw();   // portrait_bw.cpp

namespace {

void InstallPortrait() {
    if (ds2::ExeKind() == ds2::Exe::BrokenWorld) InstallPortraitFixBw();   // portrait_bw.cpp: the 2.2 generator is another function
    else InstallPortraitFix();
}

ds2::LiveFeature g_portrait("Graphics", "PortraitFix", InstallPortrait);
ds2::LiveFeature g_shadows("Graphics", "ShadowSize", InstallShadowSize);   // "game" reads as 0 = off

}  // namespace

// Installs the code patches (Shaders, PortraitFix, ShadowSize: no Direct3D needed) and reads the sampler settings.
void Configure(const ds2::Ini& ini) {
    char shaders[16];
    ini.String("Graphics", "Shaders", "fix", shaders, sizeof(shaders), "Display");
    if (_stricmp(shaders, "game") != 0) InstallShadersFix();   // (read by the game once, while it starts: not switched live)
    g_portrait.Start(ini.Bool("Graphics", "PortraitFix", true, "Display"));
    char shadow[16];
    ini.String("Graphics", "ShadowSize", "game", shadow, sizeof(shadow), "Display");
    SetShadowSize(shadow);
    g_shadows.Start(std::atoi(shadow) != 0);
    char bias[16];
    ini.String("Graphics", "TextureLodBias", "0", bias, sizeof(bias), "Display");
    ConfigureFiltering(ini.Int("Graphics", "Anisotropy", 16, "Display"), static_cast<float>(std::atof(bias)));
}

int ApplyPatchLive(const char* key, const char* value) {
    if (!_stricmp(key, "ShadowSize")) SetShadowSize(value);
    return ds2::LiveFeature::Apply("Graphics", key, value);
}

}  // namespace gfx::tweaks
