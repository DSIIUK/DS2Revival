// DS2Fixes.asi - small fixes for Dungeon Siege II (Steam v2.3) and Broken World on modern Windows.
// Delete the .asi to turn them off; [Fixes] in DS2Fixes.ini (optional) turns single fixes off.
#include "../common/plugin.h"

void InstallInputFixes(const ds2::Ini& ini);
void InstallSafeVertexUpload();
void InstallConfigCache();
void InstallMinSpecFix();
void InstallDormantAnimations(const ds2::Ini& ini);
int ApplyDormantDelay(const char* value);
void InstallLevelUpRevive();
void SkipSignUpForm(bool brokenWorld);
void InstallSaveFolderFixes(bool asciiDocs, bool check, bool brokenWorld);
void InstallTextCodepage(const ds2::Ini& ini);   // text.cpp
void InstallHideFirstWorldFrame();               // firstframe.cpp
void InstallRadarDots();                         // radardots.cpp
void InstallStateFilter();                       // statefilter.cpp
void InstallTextureFill();                       // texfill.cpp
void InstallTtfCache(const ds2::Ini& ini, ds2::Exe exe);   // ttfcache.cpp
void InstallSessionLog(const ds2::Ini& ini, ds2::Exe exe);               // sessionlog.cpp
void InstallMaxBuffsMessage();                   // buffmessage.cpp
void InstallLargeMesh(ds2::Exe exe);             // large_mesh.cpp
void InstallFastCpuProbe(const ds2::Ini& ini);   // cpuprobe.cpp
void InstallSafeRadarSave(ds2::Exe exe);         // saveradar.cpp
int ApplyTtfLive(const char* key, const char* value);   // ttfcache.cpp
int ApplyLiveSessionLog(const char* key, const char* value);   // sessionlog.cpp
int ApplyLiveRescue(const char* value);                        // vault.cpp
void InstallVaultPages(const ds2::Ini& ini, ds2::Exe exe);               // vault.cpp
void InstallSaveStringGrowth(const ds2::Ini& ini);                       // savestrings.cpp
void InstallRebellionMorden(const ds2::Ini& ini);                         // rebellion.cpp
void InstallAzuniteArcherHero(const ds2::Ini& ini);                       // azunitearcher.cpp
void InstallFastSkinning();                      // skinning.cpp
void InstallFastLighting();                      // vtxlight.cpp

BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    ds2::Plugin plugin;
    if (!ds2::StartPlugin(self, "DS2Fixes", plugin)) return TRUE;
    ds2::SummaryAtExit summary;
    ds2::Ini ini(plugin.ini);
    InstallTtfCache(ini, plugin.exe);
    InstallTextCodepage(ini);   // first: the saves code below asks which code page the game really uses
    InstallInputFixes(ini);
    InstallLargeMesh(plugin.exe);
    if (ini.Bool("Fixes", "SafeVertexUpload", true)) InstallSafeVertexUpload();
    if (ini.Bool("Fixes", "ConfigReadCache", true)) InstallConfigCache();
    if (ini.Bool("Fixes", "SkipMinSpecWarning", true)) InstallMinSpecFix();
    // Steam v2.3: on by default (proven in single player and multiplayer). Broken World has the same code (found by the same
    // signatures) but its wake/rebuild was not demonstrated yet: off by default there, [Fixes] DormantAnimations=1 turns it on.
    if (ini.BoolOrAuto("Fixes", "DormantAnimations", plugin.exe != ds2::Exe::BrokenWorld)) InstallDormantAnimations(ini);
    if (ini.Bool("Fixes", "LevelUpRevive", true)) InstallLevelUpRevive();
    if (ini.Bool("Fixes", "SkipSignUpForm", true)) SkipSignUpForm(plugin.exe == ds2::Exe::BrokenWorld);
    if (ini.Bool("Fixes", "HideFirstWorldFrame", true)) InstallHideFirstWorldFrame();
    if (ini.Bool("Fixes", "RadarDots", true)) InstallRadarDots();
    if (ini.Bool("Fixes", "SkipRepeatedBinds", false)) InstallStateFilter();
    // (the environment variable is the benchmarks' switch for the same thing)
    if (ini.Bool("Fixes", "SkipDeviceLock", false) || GetEnvironmentVariableA("DS2_SINGLE_THREAD_DEVICE", nullptr, 0)) InstallTextureFill();
    if (ini.Bool("Fixes", "FixMaxBuffsMessage", true)) InstallMaxBuffsMessage();
    if (ini.Bool("Fixes", "FastCpuProbe", true)) InstallFastCpuProbe(ini);
    if (ini.Bool("Fixes", "SafeRadarSave", true)) InstallSafeRadarSave(plugin.exe);
    if (ini.Bool("Fixes", "FastSkinning", false)) InstallFastSkinning();
    if (ini.Bool("Fixes", "FastLighting", false)) InstallFastLighting();
    InstallSessionLog(ini, plugin.exe);
    InstallVaultPages(ini, plugin.exe);
    InstallSaveStringGrowth(ini);
    InstallRebellionMorden(ini);   // after LevelUpRevive: both wrap Victory::Update
    InstallAzuniteArcherHero(ini);
    InstallSaveFolderFixes(ini.Bool("Fixes", "AsciiDocumentsPath", true), ini.Bool("Fixes", "SaveFolderCheck", true),
                           plugin.exe == ds2::Exe::BrokenWorld);
    return TRUE;
}

// A setting changed while the game runs (the in-game settings page, DS2RevivalUI.asi; docs/handoff/live-settings-audit.md).
// 1 = applied now, 0 = not a live setting of this plugin, -1 = a restart is needed (the hook it drives was not installed at start-up).
#pragma comment(linker, "/EXPORT:DS2ApplyLiveSetting=_DS2ApplyLiveSetting@12")
extern "C" int __stdcall DS2ApplyLiveSetting(const char* section, const char* key, const char* value) {
    if (!section || !key || !value) return 0;
    if (!_stricmp(section, "Logging") && (!_stricmp(key, "SessionLog") || !_stricmp(key, "SessionLogSeconds"))) return ApplyLiveSessionLog(key, value);
    if (_stricmp(section, "Fixes") != 0) return 0;
    if (!_stricmp(key, "DormantDelaySeconds")) return ApplyDormantDelay(value);
    if (!_stricmp(key, "RescueOversizedHeroes")) return ApplyLiveRescue(value);
    return ApplyTtfLive(key, value);
}
