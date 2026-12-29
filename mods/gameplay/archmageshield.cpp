// [Fixes] FixArchmageShield (both games): the Archmage of Act 3 stays invincible for ever when you leave his fight for ten minutes with his shield up.
//
// His shield is three crystals; he is invincible until the last one has reported that it broke (dark_mage_shield_controller.skrit). Objects
// that no player is near are deleted by the game after a while, by the class their template names (auto_expiration_class, GoCommon). The
// crystals of the other mages have "never" there (base_mage_shield in evil_mage_shield.gas); his, arch_mage_crystal_shield, has no such line,
// so it gets the default "normal", ten minutes. He himself is never deleted. So after ten minutes away the crystals are gone without having
// reported anything, the script still counts three, and a new shield is refused because one "is up": nothing can hurt him again.
//
// Fix: the clock is not started for this crystal, which is all that "never" does. No game data changes. Only the PC that runs the game keeps
// these clocks, so in multiplayer the host's setting counts. docs/roadmap/bug-fixes.md, R76; proof: tools/archmage.py.
#include "../common/plugin.h"
#include <cstring>

namespace {

constexpr BYTE kPrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x30};       // push ebp; mov ebp,esp; sub esp,30h

using Expire_t = bool(__thiscall*)(void* db, void* go, bool forced);
Expire_t g_start, g_cancel;
const char*(__thiscall* g_template)(const void* go);

bool __fastcall HookStart(void* db, void*, void* go, bool forced) {
    if (!forced && go) {
        const char* const name = g_template(go);
        if (name && _stricmp(name, "arch_mage_crystal_shield") == 0) {
            g_cancel(db, go, false);                                     // (the game's own first step: a clock that runs already is stopped)
            return false;
        }
    }
    return g_start(db, go, forced);
}

}  // namespace

void InstallArchmageShieldFix() {
    const HMODULE exe = GetModuleHandleA(nullptr);
    const auto at = reinterpret_cast<DWORD>(GetProcAddress(exe, "?StartExpiration@GoDb@@QAE_NPAVGo@@_N@Z"));
    g_cancel = reinterpret_cast<Expire_t>(GetProcAddress(exe, "?CancelExpiration@GoDb@@QAE_NPAVGo@@_N@Z"));
    g_template = reinterpret_cast<decltype(g_template)>(GetProcAddress(exe, "?GetTemplateName@Go@@QBEPBDXZ"));
    if (!at || !g_cancel || !g_template) { ds2::log().Write("SKIP FixArchmageShield: a game function is missing"); return; }
    g_start = reinterpret_cast<Expire_t>(ds2::Detour(at, kPrologue, sizeof(kPrologue), reinterpret_cast<void*>(HookStart), "clock of an object nobody is near (FixArchmageShield)"));
}
