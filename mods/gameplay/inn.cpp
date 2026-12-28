// DS2Fixes: a bigger Inn (community request Q1, docs/handoff/inn-capacity.md).
//
// The game's Inn keeps 20 people and pets together, in one list. [Fixes] InnCapacity = how many may be sent there, 20 (the game's own
// limit) to 100. 0 = nothing is patched at all.
//
// Steam v2.3: the number is a one-byte compare in five places. One of them is the limit a player meets; the other four are how many the
// game KEEPS, and a member above them is lost at the next save:
//   Ask    the click that refuses "Send to the Inn" once the roster is full (cmp eax, 20 / jl)
//   Keep   the search for the first free disbanded_N.ds2 slot (loop 0..19, answer 20 = full)
//          the copy of the old party file's Inn entries into the new one (loop 0..19)
//          the party writer's special type 4 + 20 ("flush, no member"), and the caller that flushes the Inn list with that type
// So the four are raised to 100 whatever the setting says (with 20 or fewer entries the game behaves as before), and only the first
// follows the setting: turning the setting down never costs anyone a member. A game without DS2 Revival still drops entries 21 and up
// when it saves such a party.
//
// Broken World was rewritten there: it draws a random number for each member's file and writes the list as long as it is, so only the
// question exists, with the same bytes as in the Steam game (read in the cleaned exe: 0x1812739, 0x182e650, 0x4b45da).
//
// The Inn window shows 7 entries a page and has page buttons of its own.
#include "../common/plugin.h"
#include <cstring>

namespace {

constexpr int kStock = 20;
constexpr int kMax = 100;   // (a signed byte holds 127, and 4 + capacity has to fit, too)

struct Site {
    const char* name;
    const char* pattern;   // unique in .text
    int offset;            // of the one-byte number inside the pattern
    BYTE stock, wanted;
};

const Site kKeep[] = {
    {"Inn: free slot search", "84 DB 75 0C 46 83 FE 14 75 BB 56 58 5E 5B", 7, kStock, kMax},
    {"Inn: party file copy", "47 83 FF 14 75 AB FF 36 8B 0D", 3, kStock, kMax},
    {"Inn: writer's flush type (compare)", "83 7D 08 02 74 06 83 7D 08 18 75 04 C6 45 FC 01", 9, 4 + kStock, 4 + kMax},
    {"Inn: writer's flush type (call)", "FF 35 ?? ?? ?? ?? 6A 18 E8 ?? ?? ?? ?? 8B 7E", 7, 4 + kStock, 4 + kMax},
};
constexpr char kAskPattern[] = "E8 ?? ?? ?? ?? 83 F8 14 7C 72 68 ?? ?? ?? ??";
constexpr int kAskOffset = 7;

DWORD g_ask;       // where the number of the "Inn is full" question stands; 0 = not patched
bool g_tried;

BYTE& ByteAt(DWORD addr) { return *reinterpret_cast<BYTE*>(addr); }

// All or nothing: with only some of them raised the roster would break.
bool Install(ds2::Exe exe) {
    if (g_tried) return g_ask != 0;
    g_tried = true;
    const DWORD ask = ds2::FindUnique(kAskPattern);
    if (!ask || ByteAt(ask + kAskOffset) != kStock) {
        ds2::log().Write("SKIP InnCapacity: the Inn's question was not found (different exe build?), nothing patched");
        return false;
    }
    if (exe != ds2::Exe::BrokenWorld) {
        constexpr int n = sizeof(kKeep) / sizeof(kKeep[0]);
        DWORD addr[n];
        for (int i = 0; i < n; ++i) {
            const DWORD at = ds2::FindUnique(kKeep[i].pattern);
            addr[i] = at + kKeep[i].offset;
            if (at && ByteAt(addr[i]) == kKeep[i].stock) continue;
            ds2::log().Write("SKIP InnCapacity: '%s' was not found (different exe build?), nothing patched", kKeep[i].name);
            return false;
        }
        for (int i = 0; i < n; ++i) {
            if (ds2::PatchBytes(addr[i], &kKeep[i].stock, &kKeep[i].wanted, 1, kKeep[i].name)) continue;
            while (i--) ds2::PatchBytes(addr[i], &kKeep[i].wanted, &kKeep[i].stock, 1, kKeep[i].name);
            ds2::log().Write("FAIL InnCapacity: a place could not be written, all put back");
            return false;
        }
    }
    g_ask = ask + kAskOffset;
    return true;
}

int Clamp(int cap) { return cap < kStock ? kStock : cap > kMax ? kMax : cap; }

bool SetCapacity(int cap) {
    const BYTE now = ByteAt(g_ask), wanted = static_cast<BYTE>(Clamp(cap));
    if (now != wanted && !ds2::PatchBytes(g_ask, &now, &wanted, 1, "Inn: how many may be sent there")) return false;
    ds2::log().Write("InnCapacity: %d members and pets may be sent to the Inn%s", wanted, wanted == kStock ? " (the game's own limit)" : "");
    return true;
}

}  // namespace

void InstallInnCapacity(const ds2::Ini& ini, ds2::Exe exe) {
    const int cap = ini.Int("Fixes", "InnCapacity", 20);
    if (cap <= 0 || !Install(exe)) return;
    if (SetCapacity(cap)) ds2::log().Feature("InnCapacity");
}

// The setting changed while the game runs: 1 = done, -1 = the places are not in this exe.
int ApplyInnCapacity(ds2::Exe exe, int cap) {
    if (cap <= 0) return g_ask ? (SetCapacity(kStock) ? 1 : -1) : 1;
    return Install(exe) && SetCapacity(cap) ? 1 : -1;
}
