// [Fixes] MaxBuffs, MaxDebuffs, LimitsForEverybody: how many buffs and curses a character can hold (2 and 1 in the original game).
//
// The numbers are template data (actor:max_buffs, actor:max_debuffs in world/contentdb/components.gas; no template of either game overrides
// them), read through two functions, GoActor::GetMaxBuffs and GoActor::GetMaxDebuffs. Two places ask them: GoMagic::IsCastableOn, which refuses
// a buff or a curse on a target that is full (it does not count for a target that has the same effect already), and the script that prints
// "cannot retain any more buffs" (buffmessage.cpp). Every way to cast goes through IsCastableOn: the player's click, the AI of companions,
// pets and monsters, the job that casts (world/ai/jobs/common/job_cast.skrit), and each target of a spell for a whole group
// (spell_mass_enchant.skrit). So these two functions are all there is to change, and no game file or template is touched: nothing is saved,
// and the content id that has to be the same for all players in a game stays the original's.
//
// The number only says whether one more may be cast. Lowering it ends nothing: what runs, runs out.
//
// In a multiplayer game the host's job_cast has the last word, so the host's numbers count. A joiner's own game asks its own numbers
// first, before it sends the click.
#include "../common/plugin.h"
#include <cstdlib>
#include <cstring>

namespace {

using Max_t = int(__thiscall*)(const void* actor);
using OurSide_t = bool(__thiscall*)(const void* go);

constexpr int kBuffs = 2, kDebuffs = 1, kMost = 8;                // the original's numbers; the largest one: a portrait has eight places for effects
int g_buffs = kBuffs, g_debuffs = kDebuffs;
bool g_everybody = true;
Max_t g_gameBuffs = nullptr, g_gameDebuffs = nullptr;
OurSide_t g_ourSide = nullptr;                                    // a member of any player's party, or a creature that one of them summoned

bool OurSide(const void* actor) {
    const void* const go = static_cast<void* const*>(actor)[1];   // GoComponent: the object it belongs to
    return go && g_ourSide(go);
}

// The original's number means "what the data says", so a mod that changes the data keeps its own.
int __fastcall MaxBuffs(const void* actor, void*) {
    return g_buffs != kBuffs && (g_everybody || OurSide(actor)) ? g_buffs : g_gameBuffs(actor);
}

int __fastcall MaxDebuffs(const void* actor, void*) {
    return g_debuffs != kDebuffs && (g_everybody || !OurSide(actor)) ? g_debuffs : g_gameDebuffs(actor);
}

Max_t Hook(const char* name, void* hook, const char* what) {
    const DWORD at = reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleA(nullptr), name));
    // test byte ptr [address],1 (7 bytes); push esi; push edi; mov edi,ecx
    const BYTE* const b = reinterpret_cast<const BYTE*>(at);
    if (!at || b[0] != 0xF6 || b[1] != 0x05 || std::memcmp(b + 6, "\x01\x56\x57\x8B\xF9", 5) != 0) {
        ds2::log().Write("SKIP %s: not the function we know", what);
        return nullptr;
    }
    BYTE head[7];
    std::memcpy(head, b, sizeof(head));
    return reinterpret_cast<Max_t>(ds2::Detour(at, head, sizeof(head), hook, what));
}

// Hooked when a number differs from the original's for the first time.
bool Ready() {
    static int ready = -1;
    if (ready >= 0) return ready == 1;
    ready = 0;
    g_ourSide = reinterpret_cast<OurSide_t>(GetProcAddress(GetModuleHandleA(nullptr), "?IsAnyHumanPartyMemberOrSummon@Go@@QBE_NXZ"));
    if (!g_ourSide) { ds2::log().Write("SKIP MaxBuffs, MaxDebuffs: IsAnyHumanPartyMemberOrSummon is missing"); return false; }
    ds2::live::InstallNow([] {
        g_gameBuffs = Hook("?GetMaxBuffs@GoActor@@QBEHXZ", MaxBuffs, "buff limit");
        if (g_gameBuffs) g_gameDebuffs = Hook("?GetMaxDebuffs@GoActor@@QBEHXZ", MaxDebuffs, "curse limit");
    });
    if (g_gameBuffs && g_gameDebuffs) ready = 1;
    return ready == 1;
}

int Number(int v) { return v < 0 ? 0 : v > kMost ? kMost : v; }

void Say() { ds2::log().Write("MaxBuffs %d, MaxDebuffs %d (the original: %d and %d), %s", g_buffs, g_debuffs, kBuffs, kDebuffs, g_everybody ? "for everybody" : "buffs on the players' side, curses on the others"); }

}  // namespace

void InstallBuffLimits(const ds2::Ini& ini) {
    const int buffs = Number(ini.Int("Fixes", "MaxBuffs", 2)), debuffs = Number(ini.Int("Fixes", "MaxDebuffs", 1));
    g_everybody = ini.Bool("Fixes", "LimitsForEverybody", true);
    if ((buffs == kBuffs && debuffs == kDebuffs) || !Ready()) return;
    g_buffs = buffs;
    g_debuffs = debuffs;
    Say();
}

int ApplyBuffLimits(const char* key, const char* value) {         // 0 = not one of these settings
    const int v = std::atoi(value);
    const bool buffs = !_stricmp(key, "MaxBuffs"), debuffs = !_stricmp(key, "MaxDebuffs"), everybody = !_stricmp(key, "LimitsForEverybody");
    if (!buffs && !debuffs && !everybody) return 0;
    if (((buffs && v != kBuffs) || (debuffs && v != kDebuffs)) && !Ready()) return -1;
    if (buffs) g_buffs = Number(v);
    if (debuffs) g_debuffs = Number(v);
    if (everybody) g_everybody = v != 0;
    Say();
    return 1;
}
