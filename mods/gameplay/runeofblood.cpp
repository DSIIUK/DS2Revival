// [Fixes] FixRuneOfBlood (Broken World only): the Blood Assassin's Rune of Blood does ranged damage, as its own data says, not melee damage.
//
// The data (compared 2026-12-28 for every power and spell of both games): each damaging power names its damage type in [magic]
// damage_type. The rules script asks a spell for that line, and anything that is no spell (no magic class) for the type of its [attack]
// block, which knows only two answers: ranged with is_projectile, melee without. The Ranger's powers are no spells and have is_projectile,
// the mages' powers have a magic class, so all of them come out as their data says. rune_of_blood_power_ds2x
// (world/contentdb/templates/interactive/pwr_ds2x_powers.gas) has damage_type = dmt_ranged and skill_class = "ranged", but neither a magic
// class nor is_projectile, so its victims resist it with their melee resistance. It is the only power in either game that deals damage
// under a wrong type (the three other templates with the same gap hand the rules a weapon or a spell, or deal no damage).
// docs/roadmap/bug-fixes.md, R75.
//
// Fix: when the engine answers "melee" for an object that is no spell and whose own [magic] block says ranged, the answer is ranged. Only
// the PC that runs the game works out damage, so a joined player needs nothing.
#include "../common/plugin.h"

namespace {

using Type_t = int(__thiscall*)(const void*);
using Part_t = void*(__thiscall*)(const void*);
constexpr int kMelee = 2, kRanged = 4;                                   // eDamageType
constexpr BYTE kStart[] = {0x8B, 0x41, 0x14, 0xC1, 0xE8, 0x02};          // mov eax,[ecx+14h]; shr eax,2
Type_t g_attackType, g_magicType;
Part_t g_owner, g_magic;
bool(__thiscall* g_isSpell)(const void*);

int __fastcall HookType(const void* attack, void*) {
    const int type = g_attackType(attack);
    if (type != kMelee) return type;
    const void* const go = g_owner(attack);
    const void* const magic = go ? g_magic(go) : nullptr;
    return magic && !g_isSpell(go) && g_magicType(magic) == kRanged ? kRanged : type;
}

template <typename T> bool Find(T& out, const char* name) {
    out = reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name));
    return out != nullptr;
}

}  // namespace

void InstallRuneOfBloodFix() {
    Type_t at = nullptr;
    if (!Find(at, "?GetDamageType@GoAttack@@QAE?AW4eDamageType@@XZ") || !Find(g_magicType, "?GetDamageType@GoMagic@@QBE?AW4eDamageType@@XZ") ||
        !Find(g_owner, "?FUBI_RENAME_GetGo@GoComponent@@QBEPAVGo@@XZ") || !Find(g_magic, "?GetMagic@Go@@QAEPAVGoMagic@@XZ") || !Find(g_isSpell, "?IsSpell@Go@@QBE_NXZ")) {
        ds2::log().Write("SKIP FixRuneOfBlood: a game function is missing");
        return;
    }
    g_attackType = reinterpret_cast<Type_t>(ds2::Detour(reinterpret_cast<DWORD>(at), kStart, sizeof(kStart), reinterpret_cast<void*>(HookType), "damage type of a power that is no spell (FixRuneOfBlood)"));
}
