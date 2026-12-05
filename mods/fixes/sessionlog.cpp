// DS2Fixes: one plain line in the log every minute about how the session is doing (frame rate, memory), so a report of "the game
// gets slower over hours" arrives with a time series instead of a guess.
//
//   session: 60 s, state sp_ingame: 6012 frames, 100.2 fps mean, 61.0 fps 1% low, worst frame 85.0 ms; free address space 1124 MB
//   (largest block 372 MB), private 856 MB, 41 GDI objects, 32 threads; text cache 18 entries, 4021 lookups, 12 misses (sampled in 2 ms)
//
// Frame counts come from the d3d hub's per-frame callback (the three Present calls of the renderer; window, borderless, fullscreen and
// the flip model all go through them), one QueryPerformanceCounter and a few additions per frame, nothing else. The 1% low is the
// frame rate of the 99th-percentile frame time of the minute (a histogram in 0.1 ms steps up to 200 ms). The rest is read once per
// minute: address space with VirtualQuery, threads with a Toolhelp snapshot, private bytes, GDI objects, the TrueType string cache
// of DS2Fixes (ttfcache.cpp; "off" when TextCacheKeep and TextMeasureCache are both 0 or the game is not localised: English never
// uses it). The one-off line at the start says whether the exe is Large Address Aware (the PE header flag) and how much address
// space the process was given. Nothing is written anywhere but the existing log.
//
// [Logging] SessionLog = 1 (default) | 0 off;  SessionLogSeconds = 60 (10-3600).
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include <cstdio>
#include <cstring>

void TtfCacheStats(unsigned* entries, unsigned long long* lookups, unsigned long long* misses, bool* active);   // ttfcache.cpp
void ProfMinute(double secs, unsigned frames, double mean, double low, double worst, int state);   // profiler.cpp
void ProfSetStateReader(int (*fn)());
void InstallProfiler(const ds2::Ini& ini, ds2::Exe exe);

namespace {

constexpr int kBuckets = 2000;   // 0.1 ms each; slower frames go to the overflow counter
struct Slice {
    unsigned hist[kBuckets] = {};
    unsigned over = 0;
    unsigned frames = 0;
    LONGLONG ticks = 0, worst = 0, first = 0;
};
Slice g_s;
struct Job {
    double secs, mean, low, worst;
    unsigned frames;
    unsigned long long total;
    int state;
    LONGLONG t0;
    double hookNs;
};
Job g_job;
HANDLE g_event;
LARGE_INTEGER g_freq, g_last;
bool g_haveLast = false, g_logLine = true;
LONGLONG g_periodTicks = 0;
unsigned long long g_totalFrames = 0;
unsigned g_lines = 0;
LONGLONG g_hookTicks;
unsigned long long g_hookSamples;

using GetMemInfo_t = BOOL(WINAPI*)(HANDLE, void*, DWORD);
struct MemCounters {   // PROCESS_MEMORY_COUNTERS_EX
    DWORD cb, PageFaultCount;
    SIZE_T Peak, Working, QPP, QNPP, Paged, PagedPeak, Pagefile, PagefilePeak, Private;
};
using Singleton_t = void*(__cdecl*)();
using GetState_t = int(__thiscall*)(void*);
Singleton_t g_worldState;
GetState_t g_getState;

const char* StateName(int s) {
    static const char* const names[] = {"invalid", "any", "init", "intro", "logo", "main_menu", "preload_intro", "load_map", "loading_map",
                                        "loaded_map", "loaded_intro", "wait_for_begin", "loading_save_game", "credits", "options", "deinit",
                                        "reloading", "game_ended", "ingame_movie", "teleport", "nis", "sp_main_menu", "sp_ingame_menu",
                                        "sp_character_select", "sp_map_select", "sp_difficulty_select", "sp_victory_screen",
                                        "sp_load_game_screen", "sp_save_game_screen", "sp_ingame", "sp_defeat", "sp_victory", "sp_outro",
                                        "mp_provider_select", "mp_internet_game", "mp_lan_game", "mp_match_maker", "mp_staging_area_server",
                                        "mp_staging_area_client", "mp_character_select", "mp_map_select", "mp_save_game_screen", "mp_ingame",
                                        "mp_ingame_jip", "mp_session_lost"};
    return s >= 0 && s < static_cast<int>(sizeof(names) / sizeof(names[0])) ? names[s] : "?";
}

int WorldStateNow() {
    if (!g_worldState || !g_getState) return -1;
    __try {
        void* ws = g_worldState();
        return ws ? g_getState(ws) : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

void Emit() {
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    const Slice& s = g_s;
    const double secs = static_cast<double>(s.ticks) / g_freq.QuadPart;
    const double mean = secs > 0 ? s.frames / secs : 0.0;
    // 99th percentile frame time: walk down from the slowest frames until 1% of the frames are covered.
    unsigned want = s.frames / 100;
    if (!want) want = 1;
    double lowMs = 0;
    unsigned seen = s.over;
    if (seen >= want) lowMs = 200.0;   // at least 1% of the frames took 200 ms or more (the worst frame says how much)
    else
        for (int i = kBuckets - 1; i >= 0; --i) {
            seen += s.hist[i];
            if (seen >= want) { lowMs = (i + 1) * 0.1; break; }
        }
    const double worstMs = s.worst * 1000.0 / g_freq.QuadPart;

    const int state = WorldStateNow();
    ProfMinute(secs, s.frames, mean, lowMs > 0 ? 1000.0 / lowMs : 0.0, worstMs, state);
    if (!g_logLine) return;
    // The rest (threads, address space walk, GDI) is read by a worker thread: it takes tens of milliseconds, too long for a frame.
    g_job = {secs, mean, lowMs > 0 ? 1000.0 / lowMs : 0.0, worstMs, s.frames, g_totalFrames, state, t0.QuadPart, g_hookSamples ? g_hookTicks * 1e9 / g_freq.QuadPart / g_hookSamples : 0.0};
    SetEvent(g_event);
}

void Compose(const Job& j) {
    int threads = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        THREADENTRY32 te{sizeof(te)};
        const DWORD pid = GetCurrentProcessId();
        for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
            if (te.th32OwnerProcessID == pid) ++threads;
        CloseHandle(snap);
    }
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    SIZE_T freeBytes = 0, largest = 0;
    MEMORY_BASIC_INFORMATION mbi;
    for (auto at = static_cast<const BYTE*>(si.lpMinimumApplicationAddress); at < static_cast<const BYTE*>(si.lpMaximumApplicationAddress);) {
        if (!VirtualQuery(at, &mbi, sizeof(mbi))) break;
        if (mbi.State == MEM_FREE) {
            freeBytes += mbi.RegionSize;
            if (mbi.RegionSize > largest) largest = mbi.RegionSize;
        }
        at = static_cast<const BYTE*>(mbi.BaseAddress) + mbi.RegionSize;
    }
    unsigned privMb = 0;
    static const auto getMem = reinterpret_cast<GetMemInfo_t>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32GetProcessMemoryInfo"));
    MemCounters mc = {sizeof(mc)};
    if (getMem && getMem(GetCurrentProcess(), &mc, sizeof(mc))) privMb = static_cast<unsigned>(mc.Private >> 20);
    const DWORD gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);

    unsigned entries = 0;
    unsigned long long lookups = 0, misses = 0;
    bool ttf = false;
    TtfCacheStats(&entries, &lookups, &misses, &ttf);
    char text[96];
    if (ttf) sprintf_s(text, "text cache %u entries, %llu lookups, %llu misses", entries, lookups, misses);
    else sprintf_s(text, "text cache off");

    LARGE_INTEGER t1;
    QueryPerformanceCounter(&t1);
    char st[48];
    if (j.state >= 0) sprintf_s(st, ", state %s", StateName(j.state));
    else st[0] = 0;
    ds2::log().Write("session: %.0f s%s: %u frames (%llu in all), %.1f fps mean, %.1f fps 1%% low, worst frame %.1f ms; free address space %u MB "
                     "(largest block %u MB), private %u MB, %lu GDI objects, %d threads; %s (frame hook %.0f ns, read in %.1f ms off the game thread)",
                     j.secs, st, j.frames, j.total, j.mean, j.low, j.worst, static_cast<unsigned>(freeBytes >> 20), static_cast<unsigned>(largest >> 20), privMb, gdi,
                     threads, text, j.hookNs, (t1.QuadPart - j.t0) * 1000.0 / g_freq.QuadPart);
    ++g_lines;
}

DWORD WINAPI Worker(LPVOID) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        WaitForSingleObject(g_event, INFINITE);
        Compose(g_job);
    }
}

void OnFrame(IDirect3DDevice9*) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!g_haveLast) {
        g_haveLast = true;
        g_last = now;
        return;
    }
    const LONGLONG d = now.QuadPart - g_last.QuadPart;
    g_last = now;
    Slice& s = g_s;
    ++s.frames;
    ++g_totalFrames;
    s.ticks += d;
    if (d > s.worst) s.worst = d;
    const LONGLONG b = d * 10000 / g_freq.QuadPart;   // 0.1 ms steps
    if (b >= kBuckets) ++s.over;
    else ++s.hist[b];
    if ((g_totalFrames & 255) == 0) {   // what this callback itself costs: timed on one frame in 256
        LARGE_INTEGER e;
        QueryPerformanceCounter(&e);
        g_hookTicks += e.QuadPart - now.QuadPart;
        ++g_hookSamples;
    }
    if (s.ticks >= g_periodTicks) {
        Emit();
        g_s = Slice();
    }
}

}  // namespace

void InstallSessionLog(const ds2::Ini& ini, ds2::Exe kind) {
    g_logLine = ini.Bool("Logging", "SessionLog", true);
    const bool prof = ini.Bool("Fixes", "Profile", false);
    if (!g_logLine && !prof) return;
    int secs = ini.Int("Logging", "SessionLogSeconds", 60);
    secs = secs < 10 ? 10 : secs > 3600 ? 3600 : secs;
    QueryPerformanceFrequency(&g_freq);
    g_periodTicks = static_cast<LONGLONG>(secs) * g_freq.QuadPart;
    HMODULE exe = GetModuleHandleA(nullptr);
    g_worldState = reinterpret_cast<Singleton_t>(GetProcAddress(exe, "?FUBI_GetClassSingleton@WorldState@@CAPAV1@XZ"));
    g_getState = reinterpret_cast<GetState_t>(GetProcAddress(exe, "?GetCurrentState@WorldState@@QBE?AW4eWorldState@@XZ"));
    ProfSetStateReader(WorldStateNow);
    if (g_logLine) {
        g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        CloseHandle(CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr));
    }
    InstallProfiler(ini, kind);
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Fixes");
    if (!hub) {
        ds2::log().Write("SKIP session log: no usable d3d hub");
        return;
    }
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes session log";
    cb.priority = 900;
    cb.Frame = OnFrame;
    const DWORD have = hub->Register(&cb);
    if (!(have & ds2::d3dhub::kHavePresent)) {
        ds2::log().Write("SKIP session log: the Present hook is not available");
        return;
    }
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    if (!g_logLine) return;
    const WORD ch = ds2::ExeHeaders()->FileHeader.Characteristics;
    ds2::log().Write("session log: every %d s; exe %s Large Address Aware (PE flag %s, user address space ends at %p = %u MB)", secs,
                     (ch & IMAGE_FILE_LARGE_ADDRESS_AWARE) ? "IS" : "is NOT", (ch & IMAGE_FILE_LARGE_ADDRESS_AWARE) ? "set" : "clear",
                     si.lpMaximumApplicationAddress, static_cast<unsigned>((reinterpret_cast<ULONG_PTR>(si.lpMaximumApplicationAddress) + 1) >> 20));
}

// [Logging] SessionLog / SessionLogSeconds changed while the game runs (DS2ApplyLiveSetting): the log line and the period are read at each
// frame / minute. -1 when the worker thread was not made at start-up (SessionLog was off) or the whole session log was skipped.
int ApplyLiveSessionLog(const char* key, const char* value) {
    if (!g_periodTicks) return -1;   // InstallSessionLog returned early (SessionLog off and no profiler) or has not run
    if (!_stricmp(key, "SessionLog")) {
        const bool on = std::atoi(value) != 0;
        if (on && !g_event) return -1;   // the worker thread exists only when the line was on at start-up
        g_logLine = on;
        ds2::log().Write("session log: SessionLog changed live to %d", on ? 1 : 0);
        return 1;
    }
    int secs = std::atoi(value);
    secs = secs < 10 ? 10 : secs > 3600 ? 3600 : secs;
    g_periodTicks = static_cast<LONGLONG>(secs) * g_freq.QuadPart;
    ds2::log().Write("session log: SessionLogSeconds changed live to %d s", secs);
    return 1;
}
