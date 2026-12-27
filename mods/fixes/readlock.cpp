// DS2Fixes: the game's lock for readers, repaired ([Fixes] SafeLocks = 1, on by default).
//
// kerneltool::RwCritical (Steam 0x659CB7) guards the game's tables (textures, objects, resource handles) against a writer on another thread:
// +0 the readers - 1, +4 the announcements - 1, +8 the writers' critical section. A writer announces itself, takes the section and waits until
// no reader is counted. A reader announces itself, and if nobody else has, counts itself and takes the announcement back.
//
// Two faults of the game's code (docs/roadmap/bug-fixes.md, R57). Between a reader's announcement and its count the writer sees nobody and starts;
// the reader goes on as well. And a reader that finds others inside joins them without asking again whether they are still there. Both then read
// a table that is being changed: with six readers and two writers on one lock, 1 read in 450 (tools/readlock_test/run.py). Ours: none.
//
// Ours: "nobody announced: count me", as one step over both counts (cmpxchg8b). Otherwise "others are inside: count me if they still are", as one
// step too (a thread may enter twice, so it has to get in while a writer waits). Otherwise the game's own way through the writers' critical section.
// Leaving and writing stay the game's: a writer that is announced makes our first step fail, and one that was not yet sees our count.
#include "../common/plugin.h"
#include "readlock.h"

namespace {

// lock inc [ecx+4]; jnz +8; lock inc [ecx]; lock dec [ecx+4]; ret; mov eax,[ecx]; inc eax; jnz -13; push ecx; add ecx,8
constexpr char kPattern[] = "F0 FF 41 04 75 08 F0 FF 01 F0 FF 49 04 C3 8B 01 40 75 F3 51 83 C1 08";
constexpr BYTE kEntry[] = {0xF0, 0xFF, 0x41, 0x04, 0x75, 0x08};
constexpr DWORD kThroughSection = 0x13;          // push ecx: enter the section, count, leave it, take the announcement back

}  // namespace

void InstallSafeLocks() {
    const DWORD site = ds2::FindUnique(kPattern);
    if (!site) {
        ds2::log().Write("SKIP safe locks: the game's lock for readers was not found");
        return;
    }
    g_readThroughSection = site + kThroughSection;
    ds2::JmpReplace(site, kEntry, 6, reinterpret_cast<void*>(&EnterRead), "reader lock in one step");
}
