#include "../fixes/rel32.h"
#include <intrin.h>

namespace {

// --- "Alive but dead": a hero brought back by a level-up still gets the Defeat screen ----------------------------------
// Single player only. Rules::ChangeLife treats every positive life change that ends at 1 or more as a revive (no check
// of who asked), and rules.skrit OnLevelUp gives the levelling member full life, so XP that arrives after the killing
// blow (the kill of the enemy that dies in the same moment, a projectile in the air, damage over time) stands a dead or
// unconscious hero up again. But the defeat was already decided: Victory::Update (Steam 0x8df5d3, Broken World
// 0x8f713e; called every frame by the world update) finds no conscious member, kills the unconscious ones
// (SSetLifeState 3), sets Victory+6 (m_bDefeated) and the countdown Victory+8 = 4.0, and when it runs out requests
// ws_sp_defeat (0x1e): "Defeat / Respawn", the simulation paused, and Respawn teleports the party back to the starting
// group. Nothing ever looks at the party again once Victory+6 is set (UIPartyManager::RSEndRespawnParty clears it), so the
// player sees the Defeat screen with a living, levelled hero.
//
// Fix (the owner's "lenient" decision: a hero who dies and is brought back by a level-up simply plays on, it is no
// defeat): before each Victory::Update, when a defeat is pending (+6) and the screen party has a conscious member again,
//   - during the countdown: clear +6, so the pending defeat is gone and the normal check runs again (it finds the
//     conscious member; if that one dies too the countdown starts afresh), and undo what the defeat callback
//     (Victory+0x24, the UI's handler: posts message 0x2a, closes the dialogue windows and sets the flag UI+0x6c that keeps
//     the in-game menu shut) did to the UI;
//   - when ws_sp_defeat is already current (the dialog is up): do what the Respawn button does at its end without the
//     respawn - release the pause (the wrapper around MohawkGame::RSUserPause that also updates the HUD's pause label),
//     ask for ws_sp_ingame (0x1d; the world-state handler hides defeat_menu for 0x1e -> 0x1d), clear +6 and the UI flag.
//     No teleport, no corpse, no gold left at a gravestone (Respawn loses 25% of the gold), no "deaths" count.
// A genuine defeat (nobody conscious) never matches. The level-up heal itself is untouched. Multiplayer never sets +6 (the
// MP branch of Victory::Update has no defeat), and the hook also stays out of it by asking IsMultiPlayer.
// [Fixes] LevelUpRevive=0 turns this off.
constexpr char kVictoryUpdate[] = "55 8B EC 83 EC 4C 57 8B F9 80 7F 04 00 0F 85 ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 8A 4F 06 84 C9";
// The same, when FixRebellionMorden (switched on before this one) already replaced the first nine bytes by a jump and four nops.
constexpr char kVictoryUpdateDetoured[] = "E9 ?? ?? ?? ?? 90 90 90 90 80 7F 04 00 0F 85 ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 8A 4F 06 84 C9";
constexpr BYTE kVictoryUpdatePrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x4C, 0x57, 0x8B, 0xF9};
constexpr int kStateIngame = 0x1d, kStateDefeat = 0x1e;   // eWorldState ws_sp_ingame, ws_sp_defeat
constexpr int kLifeConscious = 1;

struct GopColl { void** first; void** last; };
using VictoryUpdate_t = void(__fastcall*)(void* victory);
using Singleton_t = void*(__cdecl*)();
using ThisBool_t = bool(__thiscall*)(void*);
using ThisPtr_t = void*(__thiscall*)(void*);
using GetChildren_t = const GopColl&(__thiscall*)(void*);
using GetLifeState_t = int(__thiscall*)(void*);
using WsRequest_t = int(__thiscall*)(void*, int, double);
using Pause_t = void(__thiscall*)(void*, bool);

VictoryUpdate_t g_victoryUpdate;
bool(__cdecl* g_isMultiPlayer)();
Singleton_t g_serverSingleton, g_worldStateSingleton, g_gameSingleton;
ThisPtr_t g_getScreenParty;
GetChildren_t g_getChildren;
ThisBool_t g_isHumanMember, g_isPackOnly;
GetLifeState_t g_getLifeState, g_getCurrentState, g_getPendingState;
WsRequest_t g_wsRequest;
Pause_t g_setPause;        // the engine's wrapper: RSUserPause for the local player, then the HUD's pause label
long g_levelUpCancels, g_levelUpCloses;

// Victory+0x24 holds the UI's defeat callback {method, ?, object, thunk}: the method (Steam 0x494c8a) ends with "mov byte
// [reg+0x6c], 1" on the UI object, a flag that keeps the in-game menu shut (RSEndRespawnParty clears it again). Recognise the
// store in the method's first bytes and clear the flag on the callback's object; false when the callback is not what we know.
bool ClearDefeatUiFlag(BYTE* victory) {
    __try {
        const BYTE* method = *reinterpret_cast<BYTE* const*>(victory + 0x24);
        BYTE* ui = *reinterpret_cast<BYTE* const*>(victory + 0x2C);
        if (!method || !ui) return false;
        for (int i = 0; i < 0x40; ++i)
            if (method[i] == 0xC6 && (method[i + 1] & 0xF8) == 0x40 && method[i + 2] == 0x6C && method[i + 3] == 1) {
                ui[0x6C] = 0;
                return true;
            }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}

// A conscious, non-pack member of the screen party: what Victory::Update itself looks for before it declares a defeat.
bool PartyHasConsciousMember() {
    void* server = g_serverSingleton();
    void* party = server ? g_getScreenParty(server) : nullptr;
    if (!party) return false;
    const GopColl& kids = g_getChildren(party);
    if (!kids.first || kids.last < kids.first || kids.last - kids.first > 64) return false;
    for (void** p = kids.first; p != kids.last; ++p)
        if (*p && g_isHumanMember(*p) && !g_isPackOnly(*p) && g_getLifeState(*p) == kLifeConscious) return true;
    return false;
}

void __fastcall HookVictoryUpdate(void* victory) {
    BYTE* v = static_cast<BYTE*>(victory);
    // +4 game ended, +5 defeat enabled, +6 defeated (countdown running or screen requested)
    if (!v[4] && v[5] && v[6] && !g_isMultiPlayer() && PartyHasConsciousMember()) {
        void* ws = g_worldStateSingleton();
        int cur = ws ? g_getCurrentState(ws) : 0, pending = ws ? g_getPendingState(ws) : 0;
        if (ws && cur == kStateDefeat) {
            void* game = g_gameSingleton();
            if (game) g_setPause(game, false);
            g_wsRequest(ws, kStateIngame, 0.0);
            v[6] = 0;
            bool ui = ClearDefeatUiFlag(v);
            ++g_levelUpCloses;
            ds2::log().Write("LevelUpRevive: a party member is conscious again while the Defeat screen was up: pause released, back to the game (no respawn); UI flag %s", ui ? "cleared" : "NOT found");
        } else if (ws && pending != kStateDefeat) {
            v[6] = 0;   // countdown only: nothing was shown yet
            bool ui = ClearDefeatUiFlag(v);
            ++g_levelUpCancels;
            ds2::log().Write("LevelUpRevive: a party member is conscious again during the defeat countdown (%.2f s left): defeat cancelled; UI flag %s",
                             *reinterpret_cast<float*>(v + 8), ui ? "cleared" : "NOT found");
        }
        // else: the request for the screen is in flight (the world state changes on the next update); the next call closes it
    }
    g_victoryUpdate(victory);
}

template <class T>
T ExeExport(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }

}  // namespace

void InstallLevelUpRevive() {
    DWORD update = ds2::FindUnique(kVictoryUpdate);
    if (!update) update = ds2::FindUnique(kVictoryUpdateDetoured);
    if (!update) {
        ds2::log().Write("SKIP LevelUpRevive: Victory::Update not found (different exe build?)");
        return;
    }
    g_isMultiPlayer = ExeExport<bool(__cdecl*)()>("?IsMultiPlayer@@YA_NXZ");
    g_serverSingleton = ExeExport<Singleton_t>("?FUBI_GetClassSingleton@Server@@CAPAV1@XZ");
    g_worldStateSingleton = ExeExport<Singleton_t>("?FUBI_GetClassSingleton@WorldState@@CAPAV1@XZ");
    g_gameSingleton = ExeExport<Singleton_t>("?FUBI_GetClassSingleton@MohawkGame@@CAPAV1@XZ");
    g_getScreenParty = ExeExport<ThisPtr_t>("?GetScreenParty@Server@@QAEPAVGo@@XZ");
    g_getChildren = ExeExport<GetChildren_t>("?GetChildren@Go@@QBEABUGopColl@@XZ");
    g_isHumanMember = ExeExport<ThisBool_t>("?IsAnyHumanPartyMember@Go@@QBE_NXZ");
    g_isPackOnly = ExeExport<ThisBool_t>("?IsPackOnly@Go@@QBE_NXZ");
    g_getLifeState = ExeExport<GetLifeState_t>("?GetLifeState@Go@@QBE?AW4eLifeState@@XZ");
    g_getCurrentState = ExeExport<GetLifeState_t>("?GetCurrentState@WorldState@@QBE?AW4eWorldState@@XZ");
    g_getPendingState = ExeExport<GetLifeState_t>("?GetPendingState@WorldState@@QBE?AW4eWorldState@@XZ");
    g_wsRequest = ExeExport<WsRequest_t>("?Request@WorldState@@QAEHW4eWorldState@@N@Z");
    DWORD rsUserPause = reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleA(nullptr), "?RSUserPause@MohawkGame@@QAEX_NPBUPlayerId_@@@Z"));
    if (!g_isMultiPlayer || !g_serverSingleton || !g_worldStateSingleton || !g_gameSingleton || !g_getScreenParty || !g_getChildren ||
        !g_isHumanMember || !g_isPackOnly || !g_getLifeState || !g_getCurrentState || !g_getPendingState || !g_wsRequest || !rsUserPause) {
        ds2::log().Write("SKIP LevelUpRevive: an engine export is missing");
        return;
    }
    // The pause wrapper (Steam 0x42b26e, Broken World 0x42d966) is the only code that calls RSUserPause: 0x1d bytes in.
    auto nt = ds2::ExeHeaders();
    auto sec = IMAGE_FIRST_SECTION(nt);
    auto text = reinterpret_cast<BYTE*>(GetModuleHandleA(nullptr)) + sec->VirtualAddress;
    DWORD site = 0;
    int calls = 0;
    for (size_t i = 0; i + 5 <= sec->Misc.VirtualSize; ++i) {
        if (text[i] != 0xE8) continue;
        if (fixes::Rel32Target(reinterpret_cast<DWORD>(text + i)) == rsUserPause) { site = reinterpret_cast<DWORD>(text + i); ++calls; }
    }
    static const BYTE wrapperStart[] = {0x55, 0x8B, 0xEC, 0x56, 0x8B, 0xF1};   // push ebp; mov ebp,esp; push esi; mov esi,ecx
    if (calls != 1 || std::memcmp(reinterpret_cast<void*>(site - 0x1D), wrapperStart, sizeof(wrapperStart)) != 0) {
        ds2::log().Write("SKIP LevelUpRevive: pause wrapper not found (%d call sites of RSUserPause)", calls);
        return;
    }
    g_setPause = reinterpret_cast<Pause_t>(site - 0x1D);
    g_victoryUpdate = static_cast<VictoryUpdate_t>(ds2::DetourOrChain(update, kVictoryUpdatePrologue, sizeof(kVictoryUpdatePrologue),
                                                               reinterpret_cast<void*>(HookVictoryUpdate), "LevelUpRevive (Victory::Update)"));
    if (g_victoryUpdate) ds2::log().Detail("LevelUpRevive: Victory::Update %08lX, pause wrapper %08lX", update, site - 0x1D);
}
