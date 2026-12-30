// [Fixes] LobbyPartySize: how many characters each player may have in a multiplayer game that this PC hosts, whatever the mode of the lobby says. The game
// takes the number from the mode (world/global/ui/multiplayer.gas: 1, 2 or 3) also for a host who plays alone. One place in the game puts the three numbers of
// the chosen mode into its options (players, characters a player, characters in all), and only the host gets there; the options then go to every joiner.
// The option for one player takes up to 6, which is also what the panel and the portraits of the other players have room for. The one for all characters stops
// at 12 in its setter: raised here for everybody, so that a joiner stores the host's number as well. No number above 12 comes unless a host asks for it.
#include "../common/plugin.h"
#include "party.h"

namespace party {
namespace {

using SetOption = void(__fastcall*)(void* options, void*, int value);
using Ask = bool(__cdecl*)();
constexpr int kAllStock = 12, kAll = 24;     // characters in one game: the original's limit, and four full parties
SetOption g_setParty, g_setAll, g_setPlayers;
Ask g_multiPlayer, g_serverHere;
int g_lobby;                                 // the setting, 0 = the mode's own numbers
void* g_options;                             // set when a game is hosted, with the mode's own numbers
int g_modePlayers, g_modeParty, g_modeAll;

int Party() { return g_lobby > g_modeParty ? g_lobby : g_modeParty; }
int All() {
    const int all = Party() * g_modePlayers;
    return g_lobby <= g_modeParty || all <= g_modeAll ? g_modeAll : all < kAll ? all : kAll;
}

void __fastcall HookPlayers(void* options, void*, int n) { g_modePlayers = n; g_setPlayers(options, nullptr, n); }
void __fastcall HookParty(void* options, void*, int n) { g_modeParty = n; g_setParty(options, nullptr, Party()); }
void __fastcall HookAll(void* options, void*, int n) {
    g_options = options;
    g_modeAll = n;
    g_setAll(options, nullptr, All());
    ds2::log().Write("LobbyPartySize: this game is for %d players with %d characters each, %d in all (the mode says %d and %d)", g_modePlayers, Party(), All(), g_modeParty, g_modeAll);
}

template <class T> T Export(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }

}  // namespace

bool InstallLobby() {
    g_setPlayers = Export<SetOption>("?SetPlayerLimit@CGameOptions@@QAEXH@Z");
    g_setParty = Export<SetOption>("?SetMaxPartySize@CGameOptions@@QAEXH@Z");
    g_setAll = Export<SetOption>("?SetCharacterLimit@CGameOptions@@QAEXH@Z");
    g_multiPlayer = Export<Ask>("?IsMultiPlayer@@YA_NXZ");
    g_serverHere = Export<Ask>("?IsServerLocal@@YA_NXZ");
    const DWORD at = FindCode("FF 76 0C 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? FF 76 14 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? FF 76 10 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ??");
    struct Site { int at; DWORD own; DWORD ours; } const sites[] = {
        {9, reinterpret_cast<DWORD>(g_setPlayers), reinterpret_cast<DWORD>(HookPlayers)},
        {23, reinterpret_cast<DWORD>(g_setParty), reinterpret_cast<DWORD>(HookParty)},
        {37, reinterpret_cast<DWORD>(g_setAll), reinterpret_cast<DWORD>(HookAll)},
    };
    bool whole = at && g_setPlayers && g_setParty && g_setAll && g_multiPlayer && g_serverHere;
    for (const Site& s : sites) whole = whole && at + s.at + 5 + *reinterpret_cast<int*>(at + s.at + 1) == s.own;
    const DWORD bound = reinterpret_cast<DWORD>(g_setAll);       // cmp eax, 12 at +0xD, and the 12 stored behind it at +0x12
    const BYTE compare[] = {0x83, 0xF8, kAllStock}, store[] = {0xC7, 0x45, 0x08, kAllStock, 0, 0, 0};
    whole = whole && !memcmp(reinterpret_cast<void*>(bound + 0xD), compare, sizeof(compare)) && !memcmp(reinterpret_cast<void*>(bound + 0x12), store, sizeof(store));
    if (!whole) return ds2::log().Write("SKIP LobbyPartySize: the numbers of the lobby's mode were not found (different exe build?), nothing patched"), false;
    const BYTE twelve = kAllStock, more = kAll;
    if (!ds2::PatchBytes(bound + 0xF, &twelve, &more, 1, "lobby: characters in one game (compare)") || !ds2::PatchBytes(bound + 0x15, &twelve, &more, 1, "lobby: characters in one game (value)")) return false;
    for (const Site& s : sites) if (!ds2::RedirectCall(at + s.at, s.own, s.ours, "lobby: a number of the chosen mode")) return false;
    return true;
}

// 0 or 2 to 6. The host of a running game changes it for that game as well, in the lobby and in the world. Nobody is sent away by a lower number.
void SetLobby(int n) {
    g_lobby = n < 2 ? 0 : n > kStock ? kStock : n;
    if (!g_options || !g_multiPlayer() || !g_serverHere()) return;
    g_setParty(g_options, nullptr, Party());
    g_setAll(g_options, nullptr, All());
    ds2::log().Write("LobbyPartySize: changed for the running game: %d characters each, %d in all", Party(), All());
}

}  // namespace party
