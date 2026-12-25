#include "../multiplayer/multiplayer.h"
#include "../common/livefeature.h"
#include <cstdlib>
#include <cstring>

namespace {

// --- Multiplayer menu button -----------------------------------------------------------
// UIFrontend::TransitionToMain (0x44c2d3) looks up "button_multiplayer" in "main_menu" and
// unconditionally calls UIButton::DisableButton on it (call at 0x44c37a). The v2.3 Steam
// build ships every multiplayer code path; only this call hides it. We retarget the call
// to UIButton::EnableButton. See docs/multiplayer/menu-button.md.
constexpr DWORD kSiteDisableMpButton = 0x44c37a;
constexpr DWORD kUIButton_DisableButton = 0x7663b0;
constexpr DWORD kUIButton_EnableButton = 0x766440;

// --- Multiplayer START guard ------------------------------------------------------------
// The staging-area START handler (sub_4e32c3, UI command "staging_start_game") returns early unless
// WorldMap+0x1c (count of local party members placed on start positions) >= the number of human
// players. Nothing raises that count before START in a fresh session; retail only passed the check
// on a count left over from an earlier world in the same process (docs/multiplayer/start-guard.md).
// Remove the early return: cmp esi,eax / jb +0x67 at 0x4e32df -> cmp esi,eax / nop nop.
constexpr DWORD kSiteStartGuard = 0x4e32df;
constexpr BYTE kStartGuardOrig[4] = {0x3B, 0xF0, 0x72, 0x67};
constexpr BYTE kStartGuardPatch[4] = {0x3B, 0xF0, 0x90, 0x90};

// --- Direct-connection timeout ------------------------------------------------------------
// A joiner gives up on the direct DirectPlay connection after a hard-coded 10 s (staging update
// sub_4ed7b6: fcomp qword [0xa8fe68] at 0x4ed86c, 10.0 shared with other code) and falls back to
// GameSpy NAT negotiation. The host only unlocks its session once it has loaded into the world
// (sub_423071, ws_sp_ingame/ws_mp_ingame), which takes longer than 10 s on a real world load, so
// point that one comparison at our own constant instead. Found by signature (Steam 0x4ed86c, Broken World
// 0x4fbec7; the pattern starts 23 bytes before the fcomp); the operand must point at the double 10.0.
constexpr char kDirectConnectTimeoutPattern[] =
    "00 00 ?? ?? ?? ?? ?? ?? 8B F0 E8 ?? ?? ?? ?? DC A6 50 01 00 00 D9 C0 DC 1D ?? ?? ?? ?? DF E0 DD D8 F6 C4 41 75 6D 68";
constexpr DWORD kDirectConnectTimeoutOffset = 23;
double g_directConnectTimeout = 60.0;
bool g_timeoutPatched = false;   // the game compares against g_directConnectTimeout (ApplyLive may change it)

void PatchDirectConnectTimeout(const ds2::Ini& ini) {
    g_directConnectTimeout = ini.Int("Multiplayer", "DirectConnectTimeout", 60);
    DWORD found = ds2::FindUnique(kDirectConnectTimeoutPattern);
    if (!found) {
        ds2::log().Write("SKIP staging: direct-connection timeout (signature not found)");
        return;
    }
    DWORD site = found + kDirectConnectTimeoutOffset;
    BYTE orig[6];
    std::memcpy(orig, reinterpret_cast<const void*>(site), sizeof(orig));
    DWORD constant = *reinterpret_cast<const DWORD*>(site + 2);
    if (orig[0] != 0xDC || orig[1] != 0x1D || *reinterpret_cast<const double*>(constant) != 10.0) {
        ds2::log().Write("SKIP staging: direct-connection timeout (unexpected code at %08lX)", site);
        return;
    }
    BYTE patch[6] = {0xDC, 0x1D};
    DWORD addr = reinterpret_cast<DWORD>(&g_directConnectTimeout);
    std::memcpy(patch + 2, &addr, 4);
    if (ds2::PatchBytes(site, orig, patch, sizeof(patch), "staging: direct-connection timeout")) {
        g_timeoutPatched = true;
        ds2::log().Detail("     direct-connection timeout = %.0f s", g_directConnectTimeout);
    }
}

// --- Eight players --------------------------------------------------------------------------
// The stock data (world/global/ui/multiplayer.gas [gamemodes]) defines five modes: 8x1 "Old School" (8 players,
// 1 hero each) and 6x2 next to the default 4x1, 3x2 and 1x4. The engine is built for 8 (Server::GetMaxPlayers
// 0x4f4b26 returns 8, nine Player slots, CGameOptions::SetPlayerLimit 0x404d90 clamps to 2..8, the limit flows
// into DirectPlay's dwMaxPlayers, the GameSpy room and the staging UI's 8 rows). The 8x1 and 6x2 entries carry
// "oldschool = true", and both mode lists - host game (sub_4d4f94, test at 0x4d518d) and the game-list filter
// (sub_4e07f9, test at 0x4e0871) - skip such modes unless the provider is type 3 and the config bool
// "oldschool" is set, so online they never appear. Treat every mode as listable: "je" -> "jmp" after the flag
// test. Only the host needs it. Found by signature (Broken World: 0x4e1e49 / 0x4edf14).
struct ModeGate {
    const char* pattern;
    DWORD jeOffset;
};
constexpr ModeGate kModeGates[] = {
    {"38 5E 14 74 33 8B 0D ?? ?? ?? ?? 8B 01 FF 50 0C 83 F8 03 75", 3},          // host game: game_mode_list
    {"80 7B 14 00 74 35 8B 0D ?? ?? ?? ?? 8B 01 FF 50 0C 83 F8 03 75", 4},       // game list: mode filter
};

void ShowAllGameModes() {
    DWORD found[2];
    for (int i = 0; i < 2; ++i)
        if (!(found[i] = ds2::FindUnique(kModeGates[i].pattern))) {   // both lists or neither
            ds2::log().Write("SKIP game modes: a mode-list gate was not found (signature)");
            return;
        }
    const BYTE je = 0x74, jmp = 0xEB;
    for (int i = 0; i < 2; ++i)
        ds2::PatchBytes(found[i] + kModeGates[i].jeOffset, &je, &jmp, 1, "game modes: list the 8-player modes (8x1, 6x2) online");
}
// (the mode lists are built when the host screen or the game list opens, so the gates may change at any time)
ds2::LiveFeature g_eightPlayers("Multiplayer", "EightPlayers", ShowAllGameModes);

// Patches with fixed Steam v2.3 addresses (not located in other builds yet).
bool g_steamMenus = false;

void RemoveStartGuard() {
    if (g_steamMenus)
        ds2::PatchBytes(kSiteStartGuard, kStartGuardOrig, kStartGuardPatch, sizeof(kStartGuardOrig),
                        "staging START: remove placed-party guard");
}
void EnableMenuButton() {
    if (g_steamMenus)
        ds2::RedirectCall(kSiteDisableMpButton, kUIButton_DisableButton, kUIButton_EnableButton,
                          "main menu: enable Multiplayer button");
}
ds2::LiveFeature g_startGuard("Multiplayer", "FixStartGuard", RemoveStartGuard);
// (the call is made when the main menu is entered: a change shows the next time it opens)
ds2::LiveFeature g_menuButton("Multiplayer", "EnableMenuButton", EnableMenuButton);

}  // namespace

namespace mp {

void InstallStaging(const ds2::Ini& ini) {
    PatchDirectConnectTimeout(ini);
    g_eightPlayers.Start(ini.Bool("Multiplayer", "EightPlayers", true));
}

void InstallSteamMenuFixes(const ds2::Ini& ini, ds2::Exe exe) {
    g_steamMenus = exe == ds2::Exe::Steam23;
    if (!g_steamMenus) return;
    g_startGuard.Start(ini.Bool("Multiplayer", "FixStartGuard", true));
    g_menuButton.Start(ini.Bool("Multiplayer", "EnableMenuButton", true));
}

int ApplyDirectConnectTimeout(const char* value) {
    if (!g_timeoutPatched) return -1;
    g_directConnectTimeout = std::atoi(value);
    ds2::log().Write("multiplayer: DirectConnectTimeout changed live to %.0f s", g_directConnectTimeout);
    return 1;
}

}  // namespace mp
