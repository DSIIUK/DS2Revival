// Waits of less than a millisecond, for a thread that another one is waiting for.
//
// Sleep(1) and WaitForSingleObject(h, 2) take 15.6 ms when nobody in this process has asked Windows for a finer clock. The game does not, and neither does its sound
// library. Since Windows 10 2004 the wish of another program no longer counts, and Windows 11 ignores even our own while the window cannot be seen.
#pragma once
#include <windows.h>
#include <intrin.h>

namespace ds2::shortwait {

inline unsigned long long Us() {
    static const unsigned long long freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<unsigned long long>(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<unsigned long long>(t.QuadPart) * 1000 / freq * 1000 + static_cast<unsigned long long>(t.QuadPart) * 1000 % freq * 1000 / freq;
}

// Until the event is set (true) or `us` microseconds are over (false). Up to 0.1 ms the thread stays awake and offers its processor to others; longer waits sleep on a
// timer of half a millisecond's precision (Windows 10 1803 and later; before that whole milliseconds, as good as the system's clock is).
inline bool For(HANDLE event, DWORD us) {
    if (us <= 100) {
        const unsigned long long end = Us() + us;
        do {
            if (event && WaitForSingleObject(event, 0) == WAIT_OBJECT_0) return true;
            if (!SwitchToThread()) _mm_pause();
        } while (Us() < end);
        return false;
    }
    static __declspec(thread) HANDLE timer;
    static __declspec(thread) bool asked;
    if (!asked) asked = true, timer = CreateWaitableTimerExW(nullptr, nullptr, 0x2 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    LARGE_INTEGER due;
    due.QuadPart = -static_cast<LONGLONG>(us) * 10;
    if (!timer || !SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
        const DWORD ms = (us + 999) / 1000;
        if (event) return WaitForSingleObject(event, ms) == WAIT_OBJECT_0;
        Sleep(ms);
        return false;
    }
    if (!event) return WaitForSingleObject(timer, INFINITE), false;
    const HANDLE both[2] = {event, timer};
    return WaitForMultipleObjects(2, both, FALSE, INFINITE) == WAIT_OBJECT_0;
}

}  // namespace ds2::shortwait
