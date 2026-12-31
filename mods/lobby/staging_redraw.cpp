// A new difficulty announced while the game is being played must not redraw the staging area (roadmap R87; docs/roadmap/bug-fixes.md).
//
// What the game does without this. WorldMap::RCSetMpWorld (Steam 0x7a5414) stores the name of the difficulty on one player's PC and sends the
// event we_mp_set_map_world (0x25). UIMultiplayer's handler (sub_4e789c, case at 0x4e7932) answers it by filling the staging area's
// list of players again (sub_4e2135 -> 0x4e93d0 -> 0x4eef1f -> 0x4ecc4e -> 0x4eb0d1). The only state it leaves out is a game that has
// ended. During play the staging screens are gone, FindUIWindow("player1_ping") returns nothing, and 0x4eb176 reads through that null pointer.
// The game itself changes the difficulty in the staging area only. A mod can do it at any time: the Legendary Mod does when somebody
// steps on Gom's platform, and the game of a player who joined ends there.
//
// What we do. The list is filled again only while that window exists, asked for exactly as the game does. In the staging area nothing changes.
// Found by signature: the call at Steam v2.3 0x4e7934, Broken World 0x4f541d.
#include "../multiplayer/multiplayer.h"

namespace {

// "mov ecx, edi; call <redraw>; jmp end" and the case behind it; the jump is long in Steam's exe and short in Broken World's.
constexpr char kSteamPattern[] = "8B CF E8 ?? ?? ?? ?? E9 ?? 00 00 00 FF 76 1C 8B CF E8 ?? ?? ?? ?? 83 67 10 00 EB";
constexpr char kBrokenWorldPattern[] = "8B CF E8 ?? ?? ?? ?? EB ?? FF 76 1C 8B CF E8 ?? ?? ?? ?? 83 67 10 00 EB";
constexpr DWORD kCallOffset = 2;

using Redraw_t = void(__fastcall*)(void* self);
using Shell_t = void*(__cdecl*)();
using Find_t = void*(__thiscall*)(void* shell, const char* window, const char* screen, int mayBeMissing);
Redraw_t g_redraw = nullptr;
Shell_t g_shell = nullptr;
Find_t g_find = nullptr;

void __fastcall HookRedraw(void* self) {
    void* shell = g_shell();
    if (shell && g_find(shell, "player1_ping", "", 0)) {
        g_redraw(self);
        return;
    }
    ds2::log().Write("staging area: a new difficulty came while its screens are not loaded; not redrawn (the game would have ended here)");
}

}  // namespace

namespace mp {

void InstallStagingRedraw() {
    DWORD site = ds2::FindUnique(kSteamPattern);
    if (!site) site = ds2::FindUnique(kBrokenWorldPattern);
    const HMODULE exe = GetModuleHandleA(nullptr);
    g_shell = reinterpret_cast<Shell_t>(GetProcAddress(exe, "?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ"));
    g_find = reinterpret_cast<Find_t>(GetProcAddress(exe, "?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0W4eUIWindowExistanceState@@@Z"));
    if (!site || !g_shell || !g_find) {
        ds2::log().Write("SKIP staging area: no redraw while playing (%08lX %p %p)", site, reinterpret_cast<void*>(g_shell),
                         reinterpret_cast<void*>(g_find));
        return;
    }
    site += kCallOffset;
    const DWORD target = site + 5 + *reinterpret_cast<const DWORD*>(site + 1);
    g_redraw = reinterpret_cast<Redraw_t>(target);
    ds2::RedirectCall(site, target, reinterpret_cast<DWORD>(&HookRedraw), "staging area: no redraw while playing");
}

}  // namespace mp
