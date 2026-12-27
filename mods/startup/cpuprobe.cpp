// DS2Fixes: the start-up CPU speed probe takes 10 ms (100 ms on an old processor) instead of 1000 ms.
//
// Steam v2.3 0x608232, Broken World 0x5f893d (a function with no name) measures the processor's speed: it asks
// timeGetDevCaps / timeBeginPeriod(wPeriodMax), reads rdtsc, busy-waits on timeGetTime until 1000 ms have passed, reads rdtsc again
// and returns the difference as a long double in ST0, i.e. time-stamp counter ticks per second. It runs on one core with no sleep:
// a full second of start-up (a second call exists, the "cpu_warning" minimum-spec check at 0x8f86ce; it needs a flag of the video
// card's entry in system_detail.gas and did not run in any of the measured starts: docs/roadmap/bug-fixes.md R32). Callers:
//   0x4312f6 (engine configuration): value * 1e-6 -> MHz, rounded to tens and compared with the "NNNmhz-NNNmhz" ranges of
//            [config:default_settings] to pick the detail profile;
//   0x8f86ce : the same MHz, compared with 2000 ("requires a 2.0 GHz processor" box).
// Neither needs more than tens of MHz. First done by "Dungeon Siege II Remastered" 0.5.1 by Amlidos (one of the two calls, redirected to a
// 100 ms probe); this is our own implementation from docs/analysis/remastered-comparison.md, item 5b.
//
// The replacement returns the same quantity (ticks per second), measured over 100 ms of QueryPerformanceCounter time instead of
// timeGetTime time: the original's clock is timeGetTime, whose tick on a default Windows is up to 15.6 ms, so its 1000 ms window is
// uncertain by about 1.5% (and a 100 ms window by 15%); the performance counter has a resolution of 100 ns or better, so a 10 ms
// window is good to well under 0.1%. 10 ms are enough where the time-stamp counter runs at one rate whatever the core's clock does
// ("invariant TSC", every processor since about 2008). On an older one the counter follows the clock, and the core needs time to clock up:
// 100 ms there. It still busy-waits, as before. The function is detoured as a whole, so both callers get the quick probe. If the performance counter is not available the
// original runs.
//
// Broken World: the copy protection moved the third instruction (the 1000 ms) out of the function, a jump through a slot stands in its place.
// The six bytes the detour moves are the same in both games.
//
// [Fixes] FastCpuProbe = 1 (default), 0 = the original 1000 ms probe.
// [Fixes] CpuProbeCompare = 1: diagnostic, runs the original probe after each quick one and logs both values and times.
#include "../common/plugin.h"
#include <intrin.h>

namespace {

using Probe_t = double(__cdecl*)();
Probe_t g_original;
bool g_compare;
int g_calls;

// The time-stamp counter's rate does not depend on the core's clock (CPUID 80000007h, EDX bit 8).
bool InvariantCounter() {
    int r[4];
    __cpuid(r, static_cast<int>(0x80000000));
    if (static_cast<unsigned>(r[0]) < 0x80000007u) return false;
    __cpuid(r, static_cast<int>(0x80000007));
    return (r[3] & 0x100) != 0;
}

// push ebp; mov ebp,esp; sub esp,2Ch  (the three whole instructions the detour moves)
constexpr BYTE kProbePrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x2C};
// ... mov [ebp-1Ch],3E8h (the 1000 ms); push 8; lea eax,[ebp-24h]; push eax; call [timeGetDevCaps]
constexpr char kProbePattern[] = "55 8B EC 83 EC 2C C7 45 E4 E8 03 00 00 6A 08 8D 45 DC 50 FF 15 ?? ?? ?? ??";
// Broken World: jmp [slot] and a filler byte instead of the mov.
constexpr char kBwProbePattern[] = "55 8B EC 83 EC 2C FF 25 ?? ?? ?? ?? ?? 6A 08 8D 45 DC 50 FF 15 ?? ?? ?? ?? 85 C0 74 08 DD 05";

double QuickProbe(double* ms) {
    LARGE_INTEGER freq, a, b;
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0 || !QueryPerformanceCounter(&a)) return 0;
    const LONGLONG until = a.QuadPart + freq.QuadPart / (InvariantCounter() ? 100 : 10);
    const unsigned __int64 t0 = __rdtsc();
    do {
        QueryPerformanceCounter(&b);
    } while (b.QuadPart < until);
    const unsigned __int64 t1 = __rdtsc();
    const double seconds = static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(freq.QuadPart);
    if (ms) *ms = seconds * 1000.0;
    return seconds > 0 ? static_cast<double>(t1 - t0) / seconds : 0;
}

double __cdecl FastProbe() {
    const DWORD start = GetTickCount();
    double ms = 0;
    const double hz = QuickProbe(&ms);
    if (hz <= 0) {
        ds2::log().Write("CPU speed probe: no usable performance counter - the original probe runs");
        return g_original();
    }
    const int n = ++g_calls;
    if (g_compare) {
        const DWORD t1 = GetTickCount();
        const double orig = g_original();
        const DWORD t2 = GetTickCount();
        ds2::log().Write("CPU speed probe #%d compare: quick %.3f MHz in %.1f ms (call took %lu ms), original %.3f MHz in %lu ms, quick/original = %.4f",
                         n, hz / 1e6, ms, t1 - start, orig / 1e6, t2 - t1, hz / orig);
    } else {
        ds2::log().Detail("CPU speed probe #%d: %.1f MHz measured over %.1f ms (the original waits 1000 ms)", n, hz / 1e6, ms);
    }
    return hz;
}

}  // namespace

void InstallFastCpuProbe(const ds2::Ini& ini) {
    const DWORD site = ds2::FindUnique(ds2::ExeKind() == ds2::Exe::BrokenWorld ? kBwProbePattern : kProbePattern);
    if (!site) {
        ds2::log().Write("SKIP FastCpuProbe: the probe was not found (different exe build?)");
        return;
    }
    g_compare = ini.Bool("Fixes", "CpuProbeCompare", false);
    g_original = static_cast<Probe_t>(ds2::Detour(site, kProbePrologue, sizeof(kProbePrologue), reinterpret_cast<void*>(FastProbe),
                                                  "FastCpuProbe (CPU speed probe)"));
    if (g_original) ds2::log().Detail("FastCpuProbe: probe %08lX", site);
}
