// Which lock is the main thread waiting for right now? Only for Wine; the texture loader (texfill.cpp, LookAtMain) has to know it: it holds a lock of the game while
// it asks the main thread for a texture, and a main thread that waits for this very lock never answers. In Windows the loader sees that wait by itself, from who
// called the Windows function; Wine's functions keep no frames, so there the game's import leads through Noted. The section itself is entered by the system either way.
#pragma once
#include <windows.h>

namespace lockwait {

using Fn = void(WINAPI*)(CRITICAL_SECTION*);
inline Fn g_enter, g_leave;
inline BOOL(WINAPI* g_try)(CRITICAL_SECTION*);
inline volatile DWORD g_watched;   // the main thread
inline CRITICAL_SECTION* volatile g_waitsFor;

inline bool Find() {
    const HMODULE kernel = GetModuleHandleA("kernel32.dll");
    g_enter = reinterpret_cast<Fn>(GetProcAddress(kernel, "EnterCriticalSection"));
    g_leave = reinterpret_cast<Fn>(GetProcAddress(kernel, "LeaveCriticalSection"));
    g_try = reinterpret_cast<BOOL(WINAPI*)(CRITICAL_SECTION*)>(GetProcAddress(kernel, "TryEnterCriticalSection"));
    return g_enter && g_leave && g_try;
}

inline void WINAPI Noted(CRITICAL_SECTION* c) {
    if (g_try(c)) return;
    const bool watched = GetCurrentThreadId() == g_watched;
    if (watched) g_waitsFor = c;
    g_enter(c);
    if (watched) g_waitsFor = nullptr;
}

// Windows since Vista: LockCount -1 = free, -2 = taken and nobody waits. Wine counts differently.
inline bool CountsLikeWindows() {
    CRITICAL_SECTION c;
    InitializeCriticalSection(&c);
    const DWORD me = GetCurrentThreadId();
    const auto is = [&c](LONG lock, LONG depth, DWORD owner) {
        return c.LockCount == lock && c.RecursionCount == depth && static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(c.OwningThread)) == owner;
    };
    bool ok = is(-1, 0, 0);
    g_enter(&c);
    ok = ok && is(-2, 1, me);
    g_enter(&c);
    ok = ok && is(-2, 2, me);
    g_leave(&c);
    ok = ok && is(-2, 1, me);
    g_leave(&c);
    ok = ok && is(-1, 0, 0);
    DeleteCriticalSection(&c);
    return ok;
}

}  // namespace lockwait
