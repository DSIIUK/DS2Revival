// DS2BrokenWorld.asi - Dungeon Siege II: Broken World next to the Steam game, without a registry script, and
// Steam-made heroes imported into it. Delete the .asi to turn it off.
//
// The expansion is its own exe (v2.30.0.4277). Layout: <Dungeon Siege 2>/Broken World/DungeonSiege2.exe
// with its Resources/x*.ds2res and Maps/x*.ds2map; the base game's resources come from the parent folder,
// which we hand to it as the (virtual) DS2 install directory - no registry script needed.
// The Steam exe starts it automatically when that folder exists ([BrokenWorld] Launch=auto; Launch=off starts the
// original game). Shift held while starting means the other one of the two.
#include "../common/patch.h"
#include "../common/plugin.h"
#include "../bwlaunch/launch.h"
#include "../bwperformance/startup.h"
#include "../bwinput/mouse.h"
#include "../kerth/kerth_shop.h"
#include "../savecompat/parties.h"

namespace {

bool g_fixesRun = false;   // this is the Broken World exe and its fixes may patch it

// The disc's Broken World exe and the RELOADED crack share one PE timestamp (0x449B02B3), so ds2::ExeKind() cannot tell them
// apart. The retail exe keeps SecuROM 7 live in a section named ".securom" (its .text is still encrypted when a plugin loads, and
// the slot/constant region 0x17fc000-0x1800000 belongs to SecuROM); the crack calls that same region ".rld". Every fix below
// patches code or that region at fixed addresses, so none of them may run on the retail image (docs/brokenworld.md).
bool IsLiveSecuRomImage() {
    const IMAGE_NT_HEADERS32* nt = ds2::ExeHeaders();
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    bool securom = false, rld = false;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        char name[9] = {};
        std::memcpy(name, sec[i].Name, 8);
        if (_stricmp(name, ".securom") == 0) securom = true;
        else if (_stricmp(name, ".rld") == 0) rld = true;
    }
    return securom && !rld;
}

void SetupBrokenWorld(const ds2::Ini& ini, const ds2::Plugin& plugin) {
    const char* baseDir = bw::SetupInstallPaths(ini, plugin);
    if (IsLiveSecuRomImage()) {
        // Step 1 for the disc exe: only start. The install-path values above are what it needs; nothing that writes into its
        // SecuROM section or into its still-encrypted code runs (no late patching, no retail feature support yet).
        ds2::log().Write("SKIP Broken World: retail exe with live SecuROM (.securom section) - BindSlots, AcceptSteamParties, "
                         "AcceptSteamContentCrc, FastCpuid, RestoreMouse and the Kerth shop not applied");
        return;
    }
    g_fixesRun = true;
    bw::BindSlots(ini, baseDir);
    bw::ImportSteamParties(ini);
    bw::FastCpuid(ini);  // fallback when binding was skipped
    bw::RestoreMouse(ini);
    kerth::Install(ini.Int("BrokenWorld", "CrossoverShop", 0));
}

}  // namespace

// For the settings page's button "Change to the other game" (mods/options/leave.cpp).
#pragma comment(linker, "/EXPORT:DS2PrepareBrokenWorld=_DS2PrepareBrokenWorld@0")
extern "C" void __stdcall DS2PrepareBrokenWorld() { bw::PrepareBrokenWorld(); }

#pragma comment(linker, "/EXPORT:DS2ApplyLiveSetting=_DS2ApplyLiveSetting@12")
extern "C" int __stdcall DS2ApplyLiveSetting(const char* section, const char* key, const char* value) {
    if (!section || !key || !value || _stricmp(section, "BrokenWorld") != 0) return 0;
    const bool mouse = !_stricmp(key, "RestoreMouse"), shop = !_stricmp(key, "CrossoverShop");
    if (mouse || shop || !_stricmp(key, "AcceptSteamParties") || !_stricmp(key, "BindSlots")) {
        // the Steam exe (Broken World reads the settings file when it starts) or a Broken World exe none of this patches
        if (!g_fixesRun) return 1;
        if (mouse) return bw::ApplyLiveMouse(value);
        if (shop) return kerth::ApplyLive(value);
        if (!_stricmp(key, "BindSlots")) return -1;   // binds the protection's slots before the game first runs: not taken back later
    }
    return bw::ApplySaveSetting(section, key, value);
}

BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    ds2::Plugin plugin;
    if (!ds2::StartPlugin(self, "DS2BrokenWorld", plugin)) return TRUE;
    ds2::SummaryAtExit summary;
    ds2::Ini ini(plugin.ini);
    if (plugin.exe == ds2::Exe::BrokenWorld)
        SetupBrokenWorld(ini, plugin);
    else {
        if (plugin.exe == ds2::Exe::Steam23) bw::AcceptAnySaveSteam(ini);
        bw::SetupBrokenWorldLauncher(ini);
    }
    return TRUE;
}
