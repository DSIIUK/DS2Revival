// [Fixes] FixPetJoinCrash (Broken World only): a player who joined a game and buys a pet crashes.
//
// Broken World's party panel stores one number for each of its six places, for drawing pets of any size, and works it out again whenever
// the figures of a pet of your party change (GoPet::RCSetPetStats calls it, 0x4a5819). It looks up the pet's place with 0x4a4568, which
// answers 0 for "not in the panel" and place + 1 otherwise, and goes on with the answer minus one, unchecked. On the PC that runs the
// game the pet always has its place by then. On the PC of a player who joined, the message with the pet's figures arrives before the
// panel has made room for the new pet: place -1 is the memory in front of the panel, the heap's own block size (0x45b), and the write
// to 0x467 ends the game. The base game has no such code.
//
// Fix: a pet without a place is left alone. The panel works the number out itself when it gives the pet its place.
#include "../common/plugin.h"

namespace {

constexpr char kChanged[] = "55 8B EC 83 EC 50 57 FF 75 08 8B F9 8D 4D FC 89 7D F8 E8 ?? ?? ?? ?? 8B 45 FC 85 C0 0F 84 ?? ?? ?? ?? 56 8B B0 8C 00 00 00 85 F6 0F 84 ?? ?? ?? ?? "
                            "8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 3B F0 0F 85 ?? ?? ?? ?? 83 3F 00 0F 84 ?? ?? ?? ?? 53 FF 75 08 8B CF E8 ?? ?? ?? ?? D9 EE";
constexpr BYTE kPrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x50};
constexpr int kLookUpCall = 0x53;                                        // "call 0x4a4568" inside it

using Changed_t = void(__thiscall*)(void* panel, const void* pet);
using LookUp_t = int(__thiscall*)(void* panel, const void* pet);         // place + 1, 0 = not in the panel
Changed_t g_changed = nullptr;
LookUp_t g_lookUp = nullptr;
void*(__thiscall* g_goOf)(const void* goid) = nullptr;
bool(__thiscall* g_mine)(const void* go) = nullptr;

void __fastcall HookChanged(void* panel, void*, const void* pet) {
    // (an empty panel, or somebody else's pet: the game's code leaves by itself)
    void* const go = *static_cast<void**>(panel) ? g_goOf(pet) : nullptr;
    if (!go || !g_mine(go) || g_lookUp(panel, pet)) { g_changed(panel, pet); return; }
    static bool said = false;
    if (!said) ds2::log().Write("a pet's figures arrived before the party panel had a place for it: skipped (the game would have crashed here)");
    said = true;
}

}  // namespace

void InstallPetSlotFix() {
    const DWORD at = ds2::FindUnique(kChanged);
    if (!at) { ds2::log().Write("SKIP FixPetJoinCrash: the party panel's code was not found"); return; }
    const HMODULE exe = GetModuleHandleA(nullptr);
    g_goOf = reinterpret_cast<decltype(g_goOf)>(GetProcAddress(exe, "?GetGo@Goid_@@ABEPAVGo@@XZ"));
    g_mine = reinterpret_cast<decltype(g_mine)>(GetProcAddress(exe, "?IsScreenPartyMember@Go@@QBE_NXZ"));
    if (!g_goOf || !g_mine) { ds2::log().Write("SKIP FixPetJoinCrash: a game function is missing"); return; }
    const DWORD call = at + kLookUpCall;
    g_lookUp = reinterpret_cast<LookUp_t>(call + 5 + *reinterpret_cast<LONG*>(call + 1));
    g_changed = reinterpret_cast<Changed_t>(ds2::Detour(at, kPrologue, sizeof(kPrologue), reinterpret_cast<void*>(HookChanged), "party panel: a pet without a place (FixPetJoinCrash)"));
}
