#include "../common/patch.h"
#include <cstdlib>
#include <cstring>

namespace gfx::tweaks {

bool ConfigureFiltering(int anisotropy, float lodBias);
bool InstallShadersFix();
bool InstallPortraitFix();
bool InstallShadowSize(const char* value);
bool InstallPortraitFixBw();   // portrait_bw.cpp

// Installs the code patches (Shaders, PortraitFix, ShadowSize: no Direct3D needed) and reads the sampler settings; true =
// the sampler hook (Anisotropy, TextureLodBias) is wanted.
bool Wanted(const ds2::Ini& ini) {
    const int anisotropy = ini.Int("Graphics", "Anisotropy", 16, "Display");
    char shaders[16];
    ini.String("Graphics", "Shaders", "fix", shaders, sizeof(shaders), "Display");
    if (_stricmp(shaders, "game") != 0) InstallShadersFix();
    if (ini.Bool("Graphics", "PortraitFix", true, "Display")) {
        if (ds2::ExeKind() == ds2::Exe::BrokenWorld) InstallPortraitFixBw();   // portrait_bw.cpp: the 2.2 generator is another function
        else InstallPortraitFix();
    }
    char shadow[16];
    ini.String("Graphics", "ShadowSize", "game", shadow, sizeof(shadow), "Display");
    InstallShadowSize(shadow);
    char bias[16];
    ini.String("Graphics", "TextureLodBias", "0", bias, sizeof(bias), "Display");
    return ConfigureFiltering(anisotropy, static_cast<float>(std::atof(bias)));
}

}  // namespace gfx::tweaks
