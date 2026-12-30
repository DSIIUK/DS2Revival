// The portraits of the other players' parties in multiplayer. The game has one row for each of seven other players, with room for 6, 4, 3, 2, 2, 1 and 1
// portraits (a table in the exe, Steam 0xBBED40), copies one portrait per member into the row and does not check the number. A party larger than its row
// ends the game of everyone who sees it: a seventh member in the first row (docs/analysis/party-size-multiplayer.md), but also a fifth in the second row,
// which three players with six members each reach at once. Here a row gets as many as it has room for; the members behind that are in the world, without a portrait.
#include "../common/plugin.h"
#include "party.h"

namespace party {
namespace {

struct Row { char *first, *end; };   // the row's portraits, g_stride bytes each
using Members = int(__fastcall*)(void* player, void*, void*** list);
Members g_members;
int g_stride;

int __fastcall Fit(void* player, const Row* row, void*** list) {
    const int n = g_members(player, nullptr, list), room = row->first ? static_cast<int>((row->end - row->first) / g_stride) : 0;
    if (n <= room) return n;
    if (list[0] && list[1] > list[0] + room) list[1] = list[0] + room;
    return room;
}

// Both callers have the row as their second argument, at [ebp+0Ch], and expect nothing in edx.
__declspec(naked) void HookMembers() {
    __asm {
        mov edx, [ebp + 0Ch]
        jmp Fit
    }
}

}  // namespace

bool InstallRemote() {
    // The row is filled in one place; another asks whether it still shows the party as it is. Both must count the same, or the row is made anew in every frame.
    const DWORD fill = FindCode("85 C0 0F 84 ?? ?? ?? ?? 21 7D ?? 21 7D ?? 8D 45 ?? 50 8B CB E8 ?? ?? ?? ?? 8B 5D ?? 8B 45 ?? 3B D8 89 5D 0C");
    const DWORD same = FindCode("8D 45 F8 50 8B CE 89 5D F8 89 5D FC E8 ?? ?? ?? ?? 8B 55 FC 8B 4D F8 8B 75 0C 8B 46 1C");
    const DWORD size = FindCode("6A ?? 99 59 F7 F9 89 7E 1C 89 7E 20"), members = reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleA(nullptr), "?GetPartyMembers@Player@@QAEHAAUGopColl@@@Z"));
    const DWORD calls[] = {fill + 20, same + 12};
    bool whole = fill && same && size && members;
    for (const DWORD call : calls) whole = whole && call + 5 + *reinterpret_cast<int*>(call + 1) == members;
    if (!whole) return ds2::log().Write("SKIP PartySize: the portraits of other players were not found (different exe build?)"), false;
    g_members = reinterpret_cast<Members>(members), g_stride = *reinterpret_cast<BYTE*>(size + 1);
    for (const DWORD call : calls) if (!ds2::RedirectCall(call, members, reinterpret_cast<DWORD>(HookMembers), "party: as many portraits per other player as there is room for")) return false;
    return true;
}

}  // namespace party
