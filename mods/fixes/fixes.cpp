// DS2Fixes.asi - small fixes for Dungeon Siege II (Steam v2.3) and Broken World on modern Windows.
// Delete the .asi to turn them off; [Fixes] in DS2Fixes.ini (optional) turns single fixes off.
#include "../common/plugin.h"
#include "../common/livefeature.h"

void InstallInputFixes(const ds2::Ini& ini);
void InstallSafeVertexUpload();
void InstallConfigCache();
void InstallTextBatch();                         // textbatch.cpp
void InstallKerning();                           // kerning.cpp
void KerningChanged(bool on);
void InstallUploadCache();                       // uploadcache.cpp
int UploadCacheLevel(const char* value);
void InstallShadowLists();                       // shadowlists.cpp
void InstallCharacters();                       // characters.cpp
void CharactersChanged(bool on);
int CharactersLevel(const char* value);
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
void InstallStateCalls();                        // statecalls.cpp
int ApplySkipRepeatedStates(bool on);
void InstallTextureFill();                       // texfill.cpp
void InstallTtfCache(const ds2::Ini& ini, ds2::Exe exe);   // ttfcache.cpp
void InstallSessionLog(const ds2::Ini& ini, ds2::Exe exe);               // sessionlog.cpp
void InstallCrashNote();                                                 // crashnote.cpp
void InstallMaxBuffsMessage();                   // buffmessage.cpp
void InstallLargeMesh(ds2::Exe exe);             // large_mesh.cpp
void InstallFastCpuProbe(const ds2::Ini& ini);   // cpuprobe.cpp
void InstallFastStart();                         // effectscripts.cpp, scriptstore.cpp
void InstallFastTeleport();                      // fastteleport.cpp
void SwitchFastTeleport(bool on);
void InstallSafeRadarSave(ds2::Exe exe);         // saveradar.cpp
int ApplyTtfLive(const char* key, const char* value);   // ttfcache.cpp
int ApplyLiveSessionLog(const char* key, const char* value);   // sessionlog.cpp
int ApplyLiveRescue(const char* value);                        // vault.cpp
void InstallKeepRunningInBackground(const ds2::Ini& ini);       // background.cpp
int ApplyLiveBackground(const char* value);                     // background.cpp
void InstallVaultPages(const ds2::Ini& ini, ds2::Exe exe);               // vault.cpp
void InstallSaveStringFix();                     // savestrings.cpp ...
void SwitchSaveStringFix(bool on);
void InstallSaveStringTap();
bool SaveStringFixWhole();
bool ConfigCacheWhole();                         // config.cpp
void ResetRebellionMorden();                     // rebellion.cpp
int ApplyNoGlobalKeyboardHook(bool on);          // input.cpp
int ApplyQuietCursor(bool on);
int ApplySteadyCameraDrag(const ds2::Ini& ini, bool on);
int ApplyHideFirstWorldFrame(bool on);           // firstframe.cpp
int ApplyRadarDots(bool on);                     // radardots.cpp
int ApplySkipRepeatedBinds(bool on);             // statefilter.cpp
int ApplyDormantAnimations(const ds2::Ini& ini, bool on);                // animations.cpp
int ApplyTtfSwitch(ds2::Exe exe, const char* key, bool on);              // ttfcache.cpp
int ApplyLivePages(bool stash, int n);                                   // vault.cpp
void InstallRebellionMorden(const ds2::Ini& ini);                         // rebellion.cpp
void InstallAzuniteArcherHero(const ds2::Ini& ini);                       // azunitearcher.cpp
void InstallFastSkinning();                      // skinning.cpp
void InstallSafeLocks();                         // readlock.cpp
void InstallFastLighting();                      // vtxlight.cpp
void InstallWeaponDps();                                                   // weapondps.cpp
void InstallInnCapacity(const ds2::Ini& ini, ds2::Exe exe);                // inn.cpp
int ApplyInnCapacity(ds2::Exe exe, int cap);
void InstallPartySize(const ds2::Ini& ini, ds2::Exe exe);                   // party.cpp
int ApplyPartySize(int n);
int ApplyLobbyPartySize(int n);                                            // lobby.cpp
void InstallAutoEngage(const ds2::Ini& ini);                               // autoengage.cpp
int ApplyAutoEngage(const char* key, const char* value);
void InstallClearLine(const ds2::Ini& ini);                                // clearline.cpp
int ApplyClearLine(const char* key, const char* value);
void InstallAutocast(const ds2::Ini& ini, ds2::Exe exe);                    // autocast.cpp, spellbook.cpp
int ApplyAutocast(const char* key, const char* value);
void InstallBuffLimits(const ds2::Ini& ini);                               // bufflimits.cpp
int ApplyBuffLimits(const char* key, const char* value);
void InstallSuitable(const ds2::Ini& ini, ds2::Exe exe);                    // suitable.cpp
int ApplySuitable(const char* key, const char* value);
void InstallProtect(const ds2::Ini& ini);                                  // protect.cpp
int ApplyProtect(const char* key, const char* value);
void InstallDeathBurstFix();                                               // deathburst.cpp
void InstallPetSlotFix();                                                  // petslot.cpp
void InstallRuneOfBloodFix();                                              // runeofblood.cpp
void InstallImmobilizeFix();                                               // vines.cpp
void InstallArchmageShieldFix();                                           // archmageshield.cpp
void InstallChestMarks();                                                  // chestmarks.cpp

namespace {

ds2::Plugin g_plugin;   // the settings file and the exe, for what is installed while the game runs

void InstallRadarSave() { InstallSafeRadarSave(g_plugin.exe); }
void InstallMorden() { InstallRebellionMorden(ds2::Ini(g_plugin.ini)); }   // (the file already holds 1 when this runs live)
void SwitchedMorden(bool on) { if (on) ResetRebellionMorden(); }

// Switched at once while the game runs (common/livefeature.h); the rest of the settings have their own function (below).
ds2::LiveFeature g_safeUpload("Fixes", "SafeVertexUpload", InstallSafeVertexUpload);
ds2::LiveFeature g_uploadCache("Fixes", "SkipRepeatedUploads", InstallUploadCache, nullptr, UploadCacheLevel);
ds2::LiveFeature g_characters("Fixes", "FastCharacters", InstallCharacters, CharactersChanged, CharactersLevel);
ds2::LiveFeature g_shadowLists("Fixes", "FastShadowLists", InstallShadowLists);
ds2::LiveFeature g_configCache("Fixes", "ConfigReadCache", InstallConfigCache);
void InstallText() { InstallTextBatch(), InstallKerning(); }
ds2::LiveFeature g_textBatch("Fixes", "BatchText", InstallText, KerningChanged);
ds2::LiveFeature g_levelUpRevive("Fixes", "LevelUpRevive", InstallLevelUpRevive);
ds2::LiveFeature g_radarSave("Fixes", "SafeRadarSave", InstallRadarSave);
ds2::LiveFeature g_fastSkinning("Fixes", "FastSkinning", InstallFastSkinning);
ds2::LiveFeature g_weaponDps("Fixes", "WeaponDps", InstallWeaponDps);
ds2::LiveFeature g_fastLighting("Fixes", "FastLighting", InstallFastLighting);
ds2::LiveFeature g_safeLocks("Fixes", "SafeLocks", InstallSafeLocks);
ds2::LiveFeature g_fastTeleport("Fixes", "FastTeleport", InstallFastTeleport, SwitchFastTeleport);
ds2::LiveFeature g_petSlot("Fixes", "FixPetJoinCrash", InstallPetSlotFix);   // Broken World only
ds2::LiveFeature g_runeOfBlood("Fixes", "FixRuneOfBlood", InstallRuneOfBloodFix);   // Broken World only
ds2::LiveFeature g_deathBurst("Fixes", "FixDeathBurst", InstallDeathBurstFix);   // Broken World only
ds2::LiveFeature g_immobilize("Fixes", "FixImmobilize", InstallImmobilizeFix);
ds2::LiveFeature g_archmageShield("Fixes", "FixArchmageShield", InstallArchmageShieldFix);
ds2::LiveFeature g_saveStrings("Fixes", "FixSaveStringGrowth", InstallSaveStringFix, SwitchSaveStringFix);
ds2::LiveFeature g_morden("Fixes", "FixRebellionMorden", InstallMorden, SwitchedMorden);

}  // namespace

BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    ds2::Plugin& plugin = g_plugin;
    if (!ds2::StartPlugin(self, "DS2Fixes", plugin)) return TRUE;
    ds2::SummaryAtExit summary;
    ds2::Ini ini(plugin.ini);
    InstallTtfCache(ini, plugin.exe);
    InstallTextCodepage(ini);   // first: the saves code below asks which code page the game really uses
    InstallInputFixes(ini);
    InstallLargeMesh(plugin.exe);
    g_safeUpload.Start(ini.Bool("Fixes", "SafeVertexUpload", true));
    g_uploadCache.Start(UploadCacheLevel(std::to_string(ini.Int("Fixes", "SkipRepeatedUploads", 1)).c_str()) != 0);   // after SafeVertexUpload: both hook the copy
    g_characters.Start(CharactersLevel(std::to_string(ini.Int("Fixes", "FastCharacters", 2)).c_str()) != 0);
    g_shadowLists.Start(ini.Bool("Fixes", "FastShadowLists", true));
    g_configCache.Start(ini.Bool("Fixes", "ConfigReadCache", true));
    g_textBatch.Start(ini.Bool("Fixes", "BatchText", true));
    if (ini.Bool("Fixes", "SkipMinSpecWarning", true)) InstallMinSpecFix();
    // On by default in both games (docs/architecture/teleport-memory.md): Broken World has the same code, and since 2026-12-28 its rebuilding is shown, too.
    if (ini.BoolOrAuto("Fixes", "DormantAnimations", true)) InstallDormantAnimations(ini);
    g_levelUpRevive.Start(ini.Bool("Fixes", "LevelUpRevive", true));
    if (ini.Bool("Fixes", "SkipSignUpForm", true)) SkipSignUpForm(plugin.exe == ds2::Exe::BrokenWorld);
    if (ini.Bool("Fixes", "HideFirstWorldFrame", true)) InstallHideFirstWorldFrame();
    if (ini.Bool("Fixes", "RadarDots", true)) InstallRadarDots();
    if (ini.Bool("Fixes", "SkipRepeatedBinds", false)) InstallStateFilter();
    if (ini.Bool("Fixes", "SkipRepeatedStates", true)) InstallStateCalls();
    // (the environment variable is the benchmarks' switch for the same thing)
    if (ini.Bool("Fixes", "SkipDeviceLock", true) || GetEnvironmentVariableA("DS2_SINGLE_THREAD_DEVICE", nullptr, 0)) InstallTextureFill();
    if (ini.Bool("Fixes", "FixMaxBuffsMessage", true)) InstallMaxBuffsMessage();
    if (ini.Bool("Fixes", "FastCpuProbe", true)) InstallFastCpuProbe(ini);
    if (ini.Bool("Fixes", "FastStart", true)) InstallFastStart();
    g_radarSave.Start(ini.Bool("Fixes", "SafeRadarSave", true));
    g_fastSkinning.Start(ini.Bool("Fixes", "FastSkinning", true));
    g_fastLighting.Start(ini.Bool("Fixes", "FastLighting", true));
    g_safeLocks.Start(ini.Bool("Fixes", "SafeLocks", true));
    g_fastTeleport.Start(ini.Bool("Fixes", "FastTeleport", true));
    InstallKeepRunningInBackground(ini);   // opt-in (default off)
    InstallSessionLog(ini, plugin.exe);
    InstallCrashNote();
    InstallChestMarks();
    InstallVaultPages(ini, plugin.exe);
    g_saveStrings.Start(ini.Bool("Fixes", "FixSaveStringGrowth", true));
    InstallSaveStringTap();
    g_morden.Start(ini.Bool("Fixes", "FixRebellionMorden", true));   // after LevelUpRevive: both wrap Victory::Update
    InstallAzuniteArcherHero(ini);
    g_weaponDps.Start(ini.Bool("Fixes", "WeaponDps", false));
    InstallInnCapacity(ini, plugin.exe);
    InstallPartySize(ini, plugin.exe);
    if (plugin.exe == ds2::Exe::BrokenWorld) g_petSlot.Start(ini.Bool("Fixes", "FixPetJoinCrash", true));
    if (plugin.exe == ds2::Exe::BrokenWorld) g_runeOfBlood.Start(ini.Bool("Fixes", "FixRuneOfBlood", true));
    if (plugin.exe == ds2::Exe::BrokenWorld) g_deathBurst.Start(ini.Bool("Fixes", "FixDeathBurst", true));
    g_immobilize.Start(ini.Bool("Fixes", "FixImmobilize", true));
    g_archmageShield.Start(ini.Bool("Fixes", "FixArchmageShield", true));
    InstallAutoEngage(ini);                // opt-in (default off)
    InstallClearLine(ini);                 // opt-in (default off)
    InstallAutocast(ini, plugin.exe);      // opt-in (default: the original's places)
    InstallBuffLimits(ini);                // (default: the original's numbers)
    InstallSuitable(ini, plugin.exe);      // opt-in (default off)
    InstallProtect(ini);                   // opt-in (default off)
    InstallSaveFolderFixes(ini.Bool("Fixes", "AsciiDocumentsPath", true), ini.Bool("Fixes", "SaveFolderCheck", true),
                           plugin.exe == ds2::Exe::BrokenWorld);
    return TRUE;
}

namespace {

// The rows of [Fixes] that are not plain LiveFeatures, and the checks some of those need. 0 = not handled here.
int ApplyFix(const char* key, const char* value) {
    const ds2::Ini ini(g_plugin.ini);
    const bool on = std::atoi(value) != 0;
    const bool steam = g_plugin.exe == ds2::Exe::Steam23;
    if ((!_stricmp(key, "ConfigReadCache") && !steam) || ((!_stricmp(key, "FixPetJoinCrash") || !_stricmp(key, "FixRuneOfBlood") || !_stricmp(key, "FixDeathBurst")) && steam)) return 1;   // does nothing on this exe, on or off
    if (const int r = ds2::LiveFeature::Apply("Fixes", key, value)) {
        // (a feature of several hooks of which one did not go in is taken out again)
        ds2::LiveFeature* partial = !_stricmp(key, "ConfigReadCache") && !ConfigCacheWhole() ? &g_configCache
                                    : !_stricmp(key, "FixSaveStringGrowth") && !SaveStringFixWhole() ? &g_saveStrings : nullptr;
        if (r == 1 && partial && partial->On()) {
            partial->Set(false);
            return -1;
        }
        return r;
    }
    if (!_stricmp(key, "DormantAnimations")) {
        int r = 0;
        ds2::live::InstallNow([&] { r = ApplyDormantAnimations(ini, _stricmp(value, "auto") == 0 || on); });
        return r;
    }
    if (!_stricmp(key, "HideFirstWorldFrame")) return ApplyHideFirstWorldFrame(on);
    if (!_stricmp(key, "RadarDots")) return ApplyRadarDots(on);
    if (!_stricmp(key, "SkipRepeatedBinds")) return ApplySkipRepeatedBinds(on);
    if (!_stricmp(key, "SkipRepeatedStates")) {
        int r = 0;
        ds2::live::InstallNow([&] { r = ApplySkipRepeatedStates(on); });
        return r;
    }
    if (!_stricmp(key, "NoGlobalKeyboardHook")) return ApplyNoGlobalKeyboardHook(on);
    if (!_stricmp(key, "QuietCursor")) return ApplyQuietCursor(on);
    if (!_stricmp(key, "SteadyCameraDrag")) return ApplySteadyCameraDrag(ini, on);
    if (!_stricmp(key, "StashPages")) return ApplyLivePages(true, std::atoi(value));
    if (!_stricmp(key, "InventoryPages")) return ApplyLivePages(false, std::atoi(value));
    if (!_stricmp(key, "InnCapacity")) return ApplyInnCapacity(g_plugin.exe, std::atoi(value));
    if (!_stricmp(key, "PartySize")) return ApplyPartySize(std::atoi(value));
    if (!_stricmp(key, "LobbyPartySize")) return ApplyLobbyPartySize(std::atoi(value));
    if (const int r = ApplyAutoEngage(key, value)) return r;
    if (const int r = ApplyClearLine(key, value)) return r;
    if (const int r = ApplyAutocast(key, value)) return r;
    if (const int r = ApplyBuffLimits(key, value)) return r;
    if (const int r = ApplySuitable(key, value)) return r;
    if (const int r = ApplyProtect(key, value)) return r;
    // The lock belongs to the Direct3D device, and with [Display] FlipModel (the default) the first device is kept for the whole run.
    if (!_stricmp(key, "SkipDeviceLock")) return -1;
    // Read once while the game starts: the message script is compiled then, the template data is built then and at the first load, and
    // the code page has by then been used for names already read.
    if (!_stricmp(key, "FixMaxBuffsMessage") || !_stricmp(key, "FixAzuniteArcherHero") || !_stricmp(key, "TextCodepage")) return -1;
    int r = 0;
    ds2::live::InstallNow([&] { r = ApplyTtfSwitch(g_plugin.exe, key, on); });
    return r;
}

}  // namespace

// A setting changed while the game runs (the in-game settings page, DS2RevivalUI.asi; docs/handoff/live-settings-audit.md).
// 1 = applied now, 0 = not a setting of this plugin, -1 = a restart is needed.
#pragma comment(linker, "/EXPORT:DS2ApplyLiveSetting=_DS2ApplyLiveSetting@12")
extern "C" int __stdcall DS2ApplyLiveSetting(const char* section, const char* key, const char* value) {
    if (!section || !key || !value) return 0;
    ds2::live::Running() = true;   // past start-up: code bytes are written with the other threads stopped
    if (!_stricmp(section, "Logging") && (!_stricmp(key, "SessionLog") || !_stricmp(key, "SessionLogSeconds"))) return ApplyLiveSessionLog(key, value);
    if (_stricmp(section, "Fixes") != 0) return 0;
    if (!_stricmp(key, "DormantDelaySeconds")) return ApplyDormantDelay(value);
    if (!_stricmp(key, "RescueOversizedHeroes")) return ApplyLiveRescue(value);
    if (!_stricmp(key, "KeepRunningInBackground")) return ApplyLiveBackground(value);
    if (const int r = ApplyTtfLive(key, value)) return r;
    const int r = ApplyFix(key, value);
    if (r) ds2::log().Detail("live: [%s] %s=%s -> %s", section, key, value, r == 1 ? "applied" : "at the next start");
    return r;
}
