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
//
// And the wait of five seconds. When the main thread stops the loading thread (siege::LoadMgr, Steam 0x6BE660: before a save is loaded, on the way to the main
// menu, at the end of the game), it takes the lock for the orders, says "pause" and waits until the other one has stopped: 100 times 50 ms, still holding the
// lock. A loading thread that is between two orders needs that very lock to see the pause. Then the game stands still for the whole five seconds. Ours lets go
// of the lock while it waits. The other thread takes it, sees the pause and stops; no order is begun, because it asks for the pause first.
#include "../common/plugin.h"
#include "readlock.h"

namespace {

// lock inc [ecx+4]; jnz +8; lock inc [ecx]; lock dec [ecx+4]; ret; mov eax,[ecx]; inc eax; jnz -13; push ecx; add ecx,8
constexpr char kPattern[] = "F0 FF 41 04 75 08 F0 FF 01 F0 FF 49 04 C3 8B 01 40 75 F3 51 83 C1 08";
constexpr BYTE kEntry[] = {0xF0, 0xFF, 0x41, 0x04, 0x75, 0x08};
constexpr DWORD kThroughSection = 0x13;          // push ecx: enter the section, count, leave it, take the announcement back

// mov edi, [Sleep]; lea esp, [esp]; again: mov ecx, ebx; inc ebx; cmp ecx, 100; jge done; push 50; call edi; mov edx, [esi+28h]; mov al, [edx+28h]
constexpr char kStopPattern[] = "8B 3D ?? ?? ?? ?? 8D 64 24 00 8B CB 43 83 F9 64 7D 0E 6A 32 FF D7 8B 56 28 8A 42 28";
BYTE** g_loader;   // siege::LoadMgr: +0x28 the thread (its +0x28: it is at work), +0x44 the lock for the orders

void __stdcall StopWait(DWORD ms) {
    CRITICAL_SECTION* const lock = reinterpret_cast<CRITICAL_SECTION*>(*g_loader + 0x44);
    const volatile BYTE* const working = *reinterpret_cast<BYTE**>(*g_loader + 0x28) + 0x28;
    LeaveCriticalSection(lock);
    for (DWORD i = 0; i < ms && *working; ++i) Sleep(1);
    EnterCriticalSection(lock);
}
void(__stdcall* g_stopWait)(DWORD) = StopWait;

void InstallLoaderStop() {
    const DWORD site = ds2::FindUnique(kStopPattern);
    const DWORD rest = ds2::FindUnique("8B 15 ?? ?? ?? ?? 8A 42 6C 88 45 E7 3A C3 75 ?? 6A 32");   // (the loading thread: mov edx, [LoadMgr])
    if (!site || !rest) {
        ds2::log().Write("SKIP safe locks: the wait for the loading thread was not found");
        return;
    }
    g_loader = *reinterpret_cast<BYTE***>(rest + 2);
    BYTE before[6], after[6] = {0x8B, 0x3D};
    std::memcpy(before, reinterpret_cast<void*>(site), sizeof(before));
    const DWORD slot = reinterpret_cast<DWORD>(&g_stopWait);
    std::memcpy(after + 2, &slot, 4);
    ds2::PatchBytes(site, before, after, sizeof(after), "the loading thread stops at once");
}

}  // namespace

void InstallSafeLocks() {
    InstallLoaderStop();
    const DWORD site = ds2::FindUnique(kPattern);
    if (!site) {
        ds2::log().Write("SKIP safe locks: the game's lock for readers was not found");
        return;
    }
    g_readThroughSection = site + kThroughSection;
    ds2::JmpReplace(site, kEntry, 6, reinterpret_cast<void*>(&EnterRead), "reader lock in one step");
}
