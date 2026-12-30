// Formations. A shape is a grid of nine by nine with six numbered spots, and the game refuses a party of more than six ("Your party is too large to move in
// formation"). For such a party the shape gets more spots, one per member: behind its last row, in the columns it already uses. The grid is the one of the game's
// data (or of a mod), read by the game's own function: once to learn it, once more with the added spots.
#include "../common/plugin.h"
#include "party.h"
#include <algorithm>

namespace party {
namespace {

constexpr int kSide = 9, kCells = kSide * kSide;   // read row by row, the front row first
using SetShape = void(__fastcall*)(void* self, void*, const char** name, int byList);
using ReadInt = bool(__cdecl*)(const char* text, int* out);
using Format = void*(__cdecl*)(void* out, const char* format, ...);
SetShape g_setShape;
ReadInt g_readInt;
Format g_format;
int* g_limit;            // the game's six: how many members may move in formation, and how many spots a shape has
int g_own[kCells], g_more[kCells], g_cell;
enum { Off, Learn, Use } g_mode;

bool __cdecl HookReadInt(const char* text, int* out) {
    const bool ok = g_readInt(text, out);
    const int cell = g_cell++;
    if (g_mode == Off || cell >= kCells) return ok;
    if (g_mode == Learn) g_own[cell] = *out;
    else *out = g_more[cell];
    return ok;
}

// The spots seven and up: row by row behind the shape, then in front of it.
bool Extend(int want) {
    int top = kSide, bottom = -1, left = kSide, right = -1, have = 0;
    for (int i = 0; i < kCells; ++i) {
        g_more[i] = g_own[i];
        if (g_own[i] <= 0) continue;
        ++have;
        top = (std::min)(top, i / kSide), bottom = (std::max)(bottom, i / kSide);
        left = (std::min)(left, i % kSide), right = (std::max)(right, i % kSide);
    }
    if (have != kStock) return false;
    auto row = [&](int y) { for (int x = left; x <= right && have < want; ++x) g_more[y * kSide + x] = ++have; };
    for (int y = bottom + 1; y < kSide && have < want; ++y) row(y);
    for (int y = top - 1; y >= 0 && have < want; --y) row(y);
    return have == want;
}

void __fastcall HookSetShape(void* self, void*, const char** name, int byList) {
    // Formation +0xDC the party, its +4 the object of the party (as the two functions of the game read it).
    void* party = *reinterpret_cast<void**>(static_cast<char*>(self) + 0xDC);
    const int n = party ? MembersOf(*reinterpret_cast<void**>(static_cast<char*>(party) + 4)) : 0;
    if (n <= kStock || n > kCells) return g_setShape(self, nullptr, name, byList);
    const int limit = *g_limit;
    g_mode = Learn, g_cell = 0, *g_limit = kCells + 1;   // no shape has so many spots: the game reads the grid and leaves it at that
    std::fill(g_own, g_own + kCells, 0);
    g_setShape(self, nullptr, name, byList);
    if (g_cell == kCells && Extend(n)) {
        g_mode = Use, g_cell = 0, *g_limit = n;
        g_setShape(self, nullptr, name, byList);
    }
    g_mode = Off, *g_limit = limit;
}

// The shape for a standing order is named per party size, one to six.
void* __cdecl HookCount(void* out, const char* format, int members) { return g_format(out, format, (std::min)(members, kStock)); }

DWORD Target(DWORD call) { return call + 5 + *reinterpret_cast<int*>(call + 1); }

}  // namespace

bool InstallFormation() {
    const BYTE head[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x68};
    const DWORD shape = FindCode("55 8B EC 83 EC 68 53 56 57 8B F1 E8 ?? ?? ?? ?? 6A FF 33 DB 53 FF 75 08");
    const DWORD limit = FindCode("3B 05 ?? ?? ?? ?? 76 73 E8");
    DWORD read = FindCode("8D 45 E8 50 FF 75 EC E8 ?? ?? ?? ?? 8B 45 E8 83 C4 1C 3B C3 7E 1F 89 45 98");
    DWORD count = FindCode("8B 88 AC 00 00 00 05 A8 00 00 00 2B 08 8D 45 FC C1 F9 02 51 68 ?? ?? ?? ?? 50 E8");
    if (!shape || !limit || !read || !count) return ds2::log().Write("SKIP PartySize: the formations were not found (different exe build?)"), false;
    read += 7, count += 26;
    g_limit = *reinterpret_cast<int**>(limit + 2);
    if (*g_limit != kStock) return ds2::log().Write("SKIP PartySize: a formation has %d places, not six (changed by another mod?)", *g_limit), false;
    g_readInt = reinterpret_cast<ReadInt>(Target(read));
    g_format = reinterpret_cast<Format>(Target(count));
    DWORD old;
    if (!VirtualProtect(g_limit, 4, PAGE_READWRITE, &old)) return false;
    g_setShape = reinterpret_cast<SetShape>(ds2::Detour(shape, head, sizeof head, reinterpret_cast<void*>(HookSetShape), "party: the shape of a formation"));
    return g_setShape && ds2::RedirectCall(read, Target(read), reinterpret_cast<DWORD>(HookReadInt), "party: the spots of a formation") &&
           ds2::RedirectCall(count, Target(count), reinterpret_cast<DWORD>(HookCount), "party: the shape per party size");
}

}  // namespace party
