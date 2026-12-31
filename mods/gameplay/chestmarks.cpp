// A glowing chest that you have only looked at opens again when you come back (roadmap R88; docs/roadmap/bug-fixes.md).
//
// The game keeps 32 marks for every placed object. base_chest.skrit unlocks a chest when it comes into view, but only while the chest has no
// mark at all: "if( Godb.GetScidBits( owner.scid ) == 0 )". Its own marks are 1 (opened) and 2 (unlocked). A glow that remembers whether it
// is on (efct_emitter.skrit with maintain_state) keeps two marks on the same object, 16 and 17, and a sound (snd_emitter.skrit) two more, 18
// and 19. They are set on the first visit. Somebody who leaves without opening the chest finds it shut for good. The original campaign has
// no such chest; 42 quest chests of the Legendary Mod are made that way.
//
// Changing the script would change a number that both players of a game must have in common (ContentSyncSpec, the second of the four), so
// nobody without the plugin could join. This does it in the engine: a script that asks for all marks of a chest gets 0 when only those
// four are set. The function that scripts ask has no other caller, in either game; single marks (GetScidBit) are answered as before, so the
// glow still finds its own. Only the PC that runs the game asks (the script is _server_only).
#include "../common/plugin.h"

namespace {

// DWORD GoDb::GetScidBits(Scid) const { return GetScidBits(scid, 0); }
constexpr BYTE kStart[] = {0x55, 0x8B, 0xEC, 0x6A, 0x00, 0xFF, 0x75, 0x08, 0xE8};
constexpr BYTE kEnd[] = {0x5D, 0xC2, 0x04, 0x00};
constexpr DWORD kCallOffset = 8;
constexpr DWORD kEmitterMarks = 0x000F0000;                              // 16 and 17: efct_emitter, 18 and 19: snd_emitter

using Marks_t = DWORD(__thiscall*)(const void* db, DWORD scid, DWORD none);
Marks_t g_marks = nullptr;
void*(__thiscall* g_goOf)(DWORD scid) = nullptr;
bool(__thiscall* g_has)(const void* go, const char* component) = nullptr;

DWORD __fastcall HookMarks(const void* db, void*, DWORD scid, DWORD none) {
    const DWORD marks = g_marks(db, scid, none);
    if (!marks || (marks & ~kEmitterMarks)) return marks;
    const void* go = g_goOf(scid);
    if (!go || !g_has(go, "base_chest")) return marks;
    static bool said = false;
    if (!said) ds2::log().Write("chest %08lX has only its glow's marks (%05lX): it may open (it would have stayed shut)", scid, marks);
    said = true;
    return 0;
}

}  // namespace

void InstallChestMarks() {
    const HMODULE exe = GetModuleHandleA(nullptr);
    const auto at = reinterpret_cast<const BYTE*>(GetProcAddress(exe, "?GetScidBits@GoDb@@QBEKPBUScid_@@@Z"));
    g_goOf = reinterpret_cast<decltype(g_goOf)>(GetProcAddress(exe, "?GetGo@Scid_@@ABEPAVGo@@XZ"));
    g_has = reinterpret_cast<decltype(g_has)>(GetProcAddress(exe, "?HasComponent@Go@@QBE_NPBD@Z"));
    if (!at || !g_goOf || !g_has || std::memcmp(at, kStart, sizeof(kStart)) || std::memcmp(at + kCallOffset + 5, kEnd, sizeof(kEnd))) {
        ds2::log().Write("SKIP glowing chests open on a later visit: the game's code is different");
        return;
    }
    const DWORD site = reinterpret_cast<DWORD>(at) + kCallOffset, target = site + 5 + *reinterpret_cast<const DWORD*>(site + 1);
    g_marks = reinterpret_cast<Marks_t>(target);
    ds2::RedirectCall(site, target, reinterpret_cast<DWORD>(&HookMarks), "glowing chests open on a later visit");
}
