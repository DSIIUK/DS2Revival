// [Fixes] FixDeathBurst (Broken World only): the "Death Burst" of weapons does death damage, not ice damage.
//
// The data (compared 2026-12-28 for every spell, power, weapon and armour effect of both games: type against name, description and the skills in the damage
// formula): Broken World has a burst of each element that a weapon can set off, in five strengths each ("Chance on Hit: Death Burst for 60 - 95 Damage").
// Fire, ice and lightning do their own kind of damage. All five of spell_proc_death_burst* (world/contentdb/templates/interactive/spl_ds2x_proc_weapon.gas) have
// the name, the figures and the effect of the death burst (ffx_spell_death_sword_hit), but damage_type = dmt_ice, as the ice burst above them.
// docs/roadmap/bug-fixes.md, R80.
//
// Fix: when the engine answers "ice" for one of these five, the answer is death. Only the PC that runs the game works out damage, so a joined player needs nothing.
#include "../common/plugin.h"
#include <cstring>

namespace {

using Type_t = int(__thiscall*)(const void*);
constexpr int kIce = 0x10, kDeath = 0x40;              // eDamageType
constexpr char kBurst[] = "spell_proc_death_burst";    // _minor, _lesser, (none), _major, _superior
Type_t g_type;
void*(__thiscall* g_owner)(const void*);
const char*(__thiscall* g_template)(const void*);

int __fastcall HookType(const void* magic, void*) {
    const int type = g_type(magic);
    if (type != kIce) return type;
    const void* const go = g_owner(magic);
    const char* const name = go ? g_template(go) : nullptr;
    return name && !_strnicmp(name, kBurst, sizeof(kBurst) - 1) ? kDeath : type;
}

template <typename T> bool Find(T& out, const char* name) {
    out = reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name));
    return out != nullptr;
}

}  // namespace

void InstallDeathBurstFix() {
    BYTE* at = nullptr;
    // test byte ptr [the function's "looked up" flag], 1
    if (!Find(at, "?GetDamageType@GoMagic@@QBE?AW4eDamageType@@XZ") || !Find(g_owner, "?FUBI_RENAME_GetGo@GoComponent@@QBEPAVGo@@XZ") ||
        !Find(g_template, "?GetTemplateName@Go@@QBEPBDXZ") || at[0] != 0xF6 || at[1] != 0x05 || at[6] != 0x01) {
        ds2::log().Write("SKIP FixDeathBurst: a game function is missing or different");
        return;
    }
    BYTE start[7];
    std::memcpy(start, at, sizeof(start));
    g_type = reinterpret_cast<Type_t>(ds2::Detour(reinterpret_cast<DWORD>(at), start, sizeof(start), reinterpret_cast<void*>(HookType), "damage type of the Death Burst (FixDeathBurst)"));
}
