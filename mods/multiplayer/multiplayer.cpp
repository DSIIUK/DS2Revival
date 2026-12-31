// DS2Multiplayer.asi - multiplayer for Dungeon Siege II (Steam v2.3) and Broken World without GameSpy:
// our server instead of *.gamespy.com, a CD-key identity for Steam copies, the bugs that stop a fresh session
// from hosting, and a relay for hosts behind routers. Delete the .asi to turn it off.
//
// Loaded by the Ultimate ASI Loader. All patches are version-gated and byte-checked
// (see mods/common/patch.h); evidence for each site is in docs/.
#include <winsock2.h>
#include "../common/plugin.h"
#include "../common/livefeature.h"
#include <cstdlib>
#include <cstring>
#include "multiplayer.h"

// A setting changed while the game runs (the in-game settings page, DS2RevivalUI.asi; docs/handoff/live-settings-audit.md).
// 1 = applied now, 0 = not a live setting of this plugin, -1 = a restart is needed (the hook it drives was not installed at start-up).
#pragma comment(linker, "/EXPORT:DS2ApplyLiveSetting=_DS2ApplyLiveSetting@12")
extern "C" int __stdcall DS2ApplyLiveSetting(const char* section, const char* key, const char* value) {
    if (!section || !key || !value) return 0;
    if (ds2::ExeKind() != ds2::Exe::Steam23 && !_stricmp(section, "Multiplayer") &&
        (!_stricmp(key, "EnableMenuButton") || !_stricmp(key, "FixStartGuard") || !_stricmp(key, "JoinVersionMessage")))
        return 1;   // Steam v2.3 only: nothing of these runs in Broken World, whatever the value
    // patches and import hooks (EnableMenuButton, FixStartGuard, EightPlayers, JoinVersionMessage, SkipFirewallPrompt)
    if (int r = ds2::LiveFeature::Apply(section, key, value)) return r;
    const bool on = std::atoi(value) != 0;
    if (!_stricmp(section, "Multiplayer")) {
        if (!_stricmp(key, "DirectConnectTimeout")) return mp::ApplyDirectConnectTimeout(value);
        if (!_stricmp(key, "LobbyServer") || !_stricmp(key, "CloseLobbyOnExit") || !_stricmp(key, "CheckDirectPlay"))
            return mp::ApplyLobbySetting(key, on);
    } else if (!_stricmp(section, "Network") && !_stricmp(key, "NewsScreen")) {
        return mp::ApplyLiveNewsScreen(on);
    } else if (!_stricmp(section, "Network") && !_stricmp(key, "NewsBanner")) {
        return mp::ApplyLiveNewsBanner(on);
    } else if (!_stricmp(section, "Network") && !_stricmp(key, "VirtualCdKey")) {
        return mp::ApplyLiveVirtualCdKey(on);
    } else if (!_stricmp(section, "Network") && !_stricmp(key, "Relay")) {
        return mp::ApplyLiveRelay(value);
    } else if (!_stricmp(section, "Network") && !_stricmp(key, "DirectPlay")) {
        return mp::ApplyLiveDirectPlay(value);
    } else if (!_stricmp(section, "Network") && !_stricmp(key, "SingleLanAddress")) {   // read in the gethostbyname hook at each lookup
        return mp::ApplySingleLanAddress(on);
    }
    return 0;
}

BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    ds2::Plugin plugin;
    if (!ds2::StartPlugin(self, "DS2Multiplayer", plugin)) return TRUE;
    ds2::SummaryAtExit summary;
    ds2::Ini ini(plugin.ini);
    mp::InstallLoopback();
    mp::InstallDirectPlayShim(ini);   // first: the firewall and relay CoCreateInstance hooks then see its objects
    mp::InstallVirtualCdKey(ini, plugin.exe);
    mp::InstallStaging(ini);
    mp::InstallStagingScreens();
    mp::InstallStagingRedraw();
    mp::InstallNetwork(ini);
    mp::InstallRelay(ini);
    mp::InstallNews(ini, plugin.exe);
    mp::InstallJoinVersionCheck(ini, plugin.exe);
    mp::InstallLobbyServer(ini, plugin.exe);
    mp::InstallSignUpNotice();
    mp::InstallSteamMenuFixes(ini, plugin.exe);
    return TRUE;
}
