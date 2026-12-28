// DS2Fixes: a few plain lines in the log when the game stops with its "Exception Detected!" box, so a player's crash report says where
// it happened and what was wrong with the memory, not only that it happened.
//
//   crash: access violation reading 22C30008 at DungeonSiege2.exe+6C4116, main thread, state mp_internet_game, 48 s after the start
//   crash: that memory is free (nothing is there any more); the game has 2210 MB of address space left, Windows can still hand out 9120 MB
//   crash: calls DungeonSiege2.exe+6C42E8 < DungeonSiege2.exe+67905E < ...
//
// Where it hooks: the game's last-resort exception filter (Steam 0x5edf12, Broken World 0x612de8) first lets the game answer its own
// page faults (its file views are filled page by page from an exception filter) and calls the report function only for what is left.
// That one call is redirected, so nothing here runs before the game has already crashed. No setting: it only writes to our own log.
// Only file names of modules are written, never a path (a path can hold the player's Windows name).
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include <cstdio>
#include <cstring>

namespace {

namespace hub = ds2::d3dhub::impl;
using Report_t = int(__stdcall*)(EXCEPTION_POINTERS*, DWORD, const char*, int);
Report_t g_report;
DWORD g_start;

const char* MemoryNow(DWORD a) {
    MEMORY_BASIC_INFORMATION m{};
    if (!VirtualQuery(reinterpret_cast<void*>(a), &m, sizeof m)) return "outside the address space";
    if (m.State == MEM_FREE) return "free (nothing is there any more)";
    if (m.State == MEM_RESERVE) return "reserved, but was never filled";
    return m.Protect & (PAGE_NOACCESS | PAGE_GUARD) ? "there, but closed to the game" : m.Protect & (PAGE_READONLY | PAGE_EXECUTE_READ) ? "there, read only" : "there";
}

void Note(const EXCEPTION_POINTERS* ep) {
    const EXCEPTION_RECORD& r = *ep->ExceptionRecord;
    const CONTEXT& c = *ep->ContextRecord;
    char at[160], what[96];
    hub::Where(reinterpret_cast<DWORD>(r.ExceptionAddress), at, sizeof at);
    const bool memory = (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION || r.ExceptionCode == EXCEPTION_IN_PAGE_ERROR) && r.NumberParameters >= 2;
    const DWORD touched = memory ? static_cast<DWORD>(r.ExceptionInformation[1]) : 0;
    if (memory)
        sprintf_s(what, "%s %s %08lX", r.ExceptionCode == EXCEPTION_IN_PAGE_ERROR ? "disk error" : "access violation",
                  r.ExceptionInformation[0] == 1 ? "writing" : r.ExceptionInformation[0] == 8 ? "running" : "reading", touched);
    else sprintf_s(what, "exception %08lX", r.ExceptionCode);
    int state = -1, pending = -1;
    hub::ReadWorldState(&state, &pending);
    const DWORD tid = GetCurrentThreadId();
    ds2::log().Write("crash: %s at %s, %s %lu, state %s, %lu s after the start", what, at, tid == hub::g_mainThread ? "main thread" : "another thread", tid,
                     hub::WorldStateName(state), (GetTickCount() - g_start) / 1000);
    MEMORYSTATUSEX ms{sizeof ms};
    GlobalMemoryStatusEx(&ms);
    ds2::log().Write("crash: %s%s%sthe game has %llu MB of address space left, Windows can still hand out %llu MB", memory ? "that memory is " : "", memory ? MemoryNow(touched) : "",
                     memory ? "; " : "", ms.ullAvailVirtual >> 20, ms.ullAvailPageFile >> 20);
    ds2::log().Write("crash: eax %08lX ebx %08lX ecx %08lX edx %08lX esi %08lX edi %08lX ebp %08lX esp %08lX", c.Eax, c.Ebx, c.Ecx, c.Edx, c.Esi, c.Edi, c.Ebp, c.Esp);
    // Return addresses on the crashed thread's stack: words that point behind a call instruction. Some are left over from earlier calls.
    static char line[2600];
    int len = sprintf_s(line, "crash: calls"), n = 0;
    const DWORD* sp = reinterpret_cast<const DWORD*>(c.Esp & ~3UL);
    const DWORD* top = reinterpret_cast<const DWORD*>(reinterpret_cast<NT_TIB*>(NtCurrentTeb())->StackBase);
    for (int i = 0; i < 3000 && sp + i < top && n < 32 && len < static_cast<int>(sizeof line) - 200; ++i) {
        const DWORD v = sp[i];
        if (!hub::IsCodeAddress(v) || !hub::IsCodeAddress(v - 6)) continue;
        const BYTE* b = reinterpret_cast<const BYTE*>(v);
        if (b[-5] != 0xE8 && b[-2] != 0xFF && b[-3] != 0xFF && b[-6] != 0xFF) continue;
        hub::Where(v, at, sizeof at);
        len += sprintf_s(line + len, sizeof line - len, "%s%s", n++ ? " < " : " ", at);
    }
    ds2::log().Write("%s", line);
}

int __stdcall HkReport(EXCEPTION_POINTERS* ep, DWORD lastError, const char* text, int flag) {
    static LONG once = 0;
    if (ep && ep->ExceptionRecord && ep->ContextRecord && !InterlockedExchange(&once, 1)) {
        __try {
            Note(ep);
        } __except (EXCEPTION_EXECUTE_HANDLER) {   // (the crash itself still goes to the game's own report below)
        }
    }
    return g_report(ep, lastError, text, flag);
}

}  // namespace

void InstallCrashNote() {
    g_start = GetTickCount();
    // push 0; push offset banner; push [ebp-8]; push [ebp+8]; call Report; leave; ret 4: once in Steam v2.3 (0x5edf5c) and in Broken World (0x612e32)
    const DWORD at = ds2::FindUnique("6A 00 68 ?? ?? ?? ?? FF 75 F8 FF 75 08 E8 ?? ?? ?? ?? C9 C2 04 00");
    if (!at) {
        ds2::log().Write("SKIP last words: the game's exception filter was not found");
        return;
    }
    const DWORD call = at + 13, target = call + 5 + *reinterpret_cast<const LONG*>(call + 1);
    g_report = reinterpret_cast<Report_t>(target);
    ds2::RedirectCall(call, target, reinterpret_cast<DWORD>(&HkReport), "last words (this log says where, when the game stops with an error)");
}
