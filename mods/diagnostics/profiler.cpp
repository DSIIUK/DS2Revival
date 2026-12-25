// DS2Fixes: an opt-in profiler a player can run for hours and send one file back ([Fixes] Profile=1, default off).
//
// It answers "where does frame time go, where does memory go, and how do both change between minute 5 and hour 2" and writes ONE text file
// next to the log: scripts\logs\DS2Revival.profile.csv (Broken World started from the Steam game: DS2Revival.bw.profile.csv). Tab-separated
// lines, one record per line, at most [Fixes] ProfileMaxMB (default 20) of them; tools/profreport.py turns the file into a report that compares
// the first ten minutes with the last ten and ranks everything by growth. Nothing is written anywhere else.
//
// What is measured (every part is counted per minute; the minute boundary is the one of the session log, sessionlog.cpp):
//  * CPU. A sampler thread suspends the game's main thread about 100 times a second, reads its registers and walks the EBP chain (valid in the
//    game and in our plugins, which keep frame pointers; Windows and driver DLLs are optimised and often break the chain, so for them the
//    stack is also scanned for words that fall inside the Direct3D / driver modules). Between SuspendThread and ResumeThread nothing is
//    allocated, logged or locked. A sample is classed (game exe / plugin / d3d9+driver / system), and counted by module, by the function the
//    instruction is in ("self") and by the innermost game or plugin function on the stack ("incl"). Function names: the exe's 5,780 exports
//    (nearest export below the address, within 4 KB), registered plugin symbols; everything else is "module!~RVA" in 256-byte steps.
//    Time in the driver shows only as the driver module; waiting in Present shows as d3d9+driver with a system wait on top. The main
//    thread's CPU time against wall time gives the share it spent not running (blocked or waiting). Other threads: CPU time per minute.
//    The sampler's own cost is measured (time the main thread is stopped + the sampler's CPU time) and written in every minute record.
//  * Direct3D, per frame average: draw calls (four kinds), Clear, state changes (render state, texture, texture stage, sampler, transform,
//    FVF/declaration, shaders and their constants, streams, indices), UpdateTexture/StretchRect, Lock/Unlock of textures, vertex and index
//    buffers, Reset, creates and frees of textures / vertex / index buffers, and live objects and bytes by kind, pool and format.
//    Counted through the d3d hub's device (vtable hooks of DS2Fixes). Not counted: volume and cube textures, surfaces, queries, state blocks,
//    Present timing in the driver; byte sizes of textures are the format's size times the mip chain (an estimate; drivers pad).
//  * Memory, once a minute (VirtualQuery walk, off the main thread): committed and reserved bytes and regions by type (image / mapped / private),
//    image regions by module, the largest private regions, and a histogram of free blocks. With [Fixes] ProfileAllocs=1 (default) the exe's
//    allocations are tracked by call site (HeapAlloc/HeapReAlloc/HeapFree, VirtualAlloc/VirtualFree, MapViewOfFile in the exe's imports; in the Steam
//    exe also the engine allocator), and every five minutes the 40 call sites holding the most live bytes are written. This costs real time (a lock
//    per allocation and a table of 16 MB): leave it off to measure frame time.
//  * Marks: every change of the game's world state (menu, loading, in game, teleport = a zone change) with the time.
//  * Text: the TrueType string cache's entries, lookups and misses (a miss renders the string).
//  * Header: exe and plugin versions, GPU and driver, resolution, MSAA, Large Address Aware, process address space, Windows version.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include <psapi.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include <array>
#include <set>
#include <intrin.h>

void TtfCacheStats(unsigned* entries, unsigned long long* lookups, unsigned long long* misses, bool* active);   // ttfcache.cpp
unsigned DormantReleasedGos();   // fixes.cpp
void TtfCacheTiming(double* hitNs, double* missUs, unsigned long long* idxHits, unsigned long long* rebuilds);   // ttfcache.cpp
unsigned long long TtfCacheEvicted();

namespace {

// ------------------------------------------------------------------------------------------------------------------------------
// output file
CRITICAL_SECTION g_outLock;
HANDLE g_out = INVALID_HANDLE_VALUE;
unsigned long long g_outBytes, g_outCap = 20ull << 20;
bool g_capped;
LARGE_INTEGER g_freq, g_t0;
bool g_on = false, g_allocs = true;

double Now() {
    LARGE_INTEGER n;
    QueryPerformanceCounter(&n);
    return static_cast<double>(n.QuadPart - g_t0.QuadPart) / g_freq.QuadPart;
}

void Put(const char* fmt, ...) {
    if (g_out == INVALID_HANDLE_VALUE) return;
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > static_cast<int>(sizeof(line)) - 3) n = sizeof(line) - 3;
    line[n++] = '\n';
    EnterCriticalSection(&g_outLock);
    if (!g_capped && g_outBytes + n > g_outCap) {
        g_capped = true;
        static const char msg[] = "E\tcapped\tsize limit reached, nothing more is written\n";
        DWORD w;
        WriteFile(g_out, msg, sizeof(msg) - 1, &w, nullptr);
    }
    if (!g_capped) {
        DWORD w;
        WriteFile(g_out, line, n, &w, nullptr);
        g_outBytes += n;
    }
    LeaveCriticalSection(&g_outLock);
}

// ------------------------------------------------------------------------------------------------------------------------------
// modules, symbols
enum Cat { kExe, kPlugin, kD3d, kDriver, kSystem, kOther };
const char* const kCatName[] = {"game exe", "plugin", "d3d9", "driver", "system", "other"};
struct Mod {
    DWORD lo, hi;
    Cat cat;
    char name[40];
};
std::vector<Mod> g_mods;
CRITICAL_SECTION g_modLock;
DWORD g_exeLo, g_exeHi;
DWORD g_lastModRefresh;

struct Exp {
    DWORD rva;
    std::string name;
};
std::vector<Exp> g_exports;
struct PSym {
    DWORD addr;
    std::string name;
};
std::vector<PSym> g_psyms;

std::string Demangle(const char* m) {   // ?Fn@Class@@... -> Class::Fn ; other names as they are
    if (m[0] != '?') return m;
    const char* end = std::strstr(m, "@@");
    if (!end) return m;
    std::vector<std::string> parts;
    std::string cur;
    for (const char* p = m + 1; p < end; ++p) {
        if (*p == '@') {
            parts.push_back(cur);
            cur.clear();
        } else {
            cur += *p;
        }
    }
    parts.push_back(cur);
    std::string out;
    for (size_t i = parts.size(); i-- > 0;) {
        out += parts[i];
        if (i) out += "::";
    }
    return out;
}

void LoadExports() {
    auto base = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr));
    const IMAGE_DATA_DIRECTORY& d = ds2::ExeHeaders()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!d.VirtualAddress) return;
    auto e = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + d.VirtualAddress);
    auto names = reinterpret_cast<const DWORD*>(base + e->AddressOfNames);
    auto ords = reinterpret_cast<const WORD*>(base + e->AddressOfNameOrdinals);
    auto funcs = reinterpret_cast<const DWORD*>(base + e->AddressOfFunctions);
    for (DWORD i = 0; i < e->NumberOfNames; ++i) {
        const DWORD rva = funcs[ords[i]];
        if (rva >= ds2::ExeHeaders()->OptionalHeader.SizeOfImage) continue;
        g_exports.push_back({rva, Demangle(reinterpret_cast<const char*>(base + names[i]))});
    }
    std::sort(g_exports.begin(), g_exports.end(), [](const Exp& a, const Exp& b) { return a.rva < b.rva; });
}

Cat Classify(const wchar_t* path, const char* name, bool isExe) {
    if (isExe) return kExe;
    char low[40];
    int i = 0;
    for (; name[i] && i < 39; ++i) low[i] = static_cast<char>(tolower(static_cast<unsigned char>(name[i])));
    low[i] = 0;
    if (std::strncmp(low, "ds2", 3) == 0 && std::strstr(low, ".asi")) return kPlugin;
    if (std::strncmp(low, "d3d9", 4) == 0 || std::strncmp(low, "d3dx9", 5) == 0 || std::strncmp(low, "dxgi", 4) == 0 || std::strncmp(low, "d3d1", 4) == 0 ||
        std::strncmp(low, "dxvk", 4) == 0)
        return kD3d;
    wchar_t lp[MAX_PATH];
    int k = 0;
    for (; path[k] && k < MAX_PATH - 1; ++k) lp[k] = static_cast<wchar_t>(towlower(path[k]));
    lp[k] = 0;
    if (wcsstr(lp, L"driverstore") || wcsstr(lp, L"\\drivers\\") || std::strncmp(low, "nv", 2) == 0 || std::strncmp(low, "ati", 3) == 0 ||
        std::strncmp(low, "amd", 3) == 0 || std::strncmp(low, "ig", 2) == 0 || std::strncmp(low, "aticfx", 6) == 0)
        return kDriver;
    wchar_t win[MAX_PATH];
    GetWindowsDirectoryW(win, MAX_PATH);
    for (int j = 0; win[j]; ++j) win[j] = static_cast<wchar_t>(towlower(win[j]));
    if (wcsstr(lp, win)) return kSystem;
    return kOther;
}

void RefreshModules() {
    HMODULE mods[512];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &bytes)) return;
    std::vector<Mod> v;
    const HMODULE exe = GetModuleHandleA(nullptr);
    for (DWORD i = 0; i < bytes / sizeof(HMODULE); ++i) {
        MODULEINFO mi;
        wchar_t path[MAX_PATH];
        if (!K32GetModuleInformation(GetCurrentProcess(), mods[i], &mi, sizeof(mi)) || !K32GetModuleFileNameExW(GetCurrentProcess(), mods[i], path, MAX_PATH)) continue;
        const wchar_t* slash = wcsrchr(path, L'\\');
        Mod m = {};
        m.lo = reinterpret_cast<DWORD>(mi.lpBaseOfDll);
        m.hi = m.lo + mi.SizeOfImage;
        WideCharToMultiByte(CP_ACP, 0, slash ? slash + 1 : path, -1, m.name, sizeof(m.name), nullptr, nullptr);
        m.cat = Classify(path, m.name, mods[i] == exe);
        v.push_back(m);
    }
    std::sort(v.begin(), v.end(), [](const Mod& a, const Mod& b) { return a.lo < b.lo; });
    EnterCriticalSection(&g_modLock);
    g_mods.swap(v);
    LeaveCriticalSection(&g_modLock);
    g_lastModRefresh = GetTickCount();
}

const Mod* FindMod(DWORD a) {   // caller holds nothing; copies are not needed because g_mods only changes in the sampler thread / allocator-free code paths below
    const Mod* r = nullptr;
    EnterCriticalSection(&g_modLock);
    size_t lo = 0, hi = g_mods.size();
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (g_mods[mid].lo <= a) lo = mid + 1;
        else hi = mid;
    }
    if (lo && a < g_mods[lo - 1].hi) r = &g_mods[lo - 1];
    LeaveCriticalSection(&g_modLock);
    return r;
}

Cat CatOf(DWORD a, const Mod** m = nullptr) {
    const Mod* x = FindMod(a);
    if (m) *m = x;
    return x ? x->cat : kOther;
}

// "module!function" for the exe and the plugins; "module" for the rest.
std::string FuncName(DWORD a, bool withModule = true) {
    const Mod* m = FindMod(a);
    char buf[160];
    if (!m) {
        sprintf_s(buf, "?!%08lX", a & ~0xFFul);
        return buf;
    }
    if (m->cat == kExe) {
        const DWORD rva = a - m->lo;
        auto it = std::upper_bound(g_exports.begin(), g_exports.end(), rva, [](DWORD v, const Exp& e) { return v < e.rva; });
        if (it != g_exports.begin()) {
            --it;
            if (rva - it->rva < 0x1000) return withModule ? "exe!" + it->name : it->name;
        }
        sprintf_s(buf, "%s~%06lX", withModule ? "exe!" : "", (a & ~0xFFul));
        return buf;
    }
    if (m->cat == kPlugin) {
        const PSym* best = nullptr;
        for (const PSym& s : g_psyms)
            if (s.addr <= a && a - s.addr < 0x600 && (!best || s.addr > best->addr)) best = &s;
        if (best) return std::string(m->name) + "!" + best->name;
        sprintf_s(buf, "%s!~%05lX", m->name, (a - m->lo) & ~0xFFul);
        return buf;
    }
    return m->name;
}

}  // namespace

// Names a plugin function for the profile (the fault-injection test, a few others).
void ProfRegisterSymbol(const void* fn, const char* name) { g_psyms.push_back({reinterpret_cast<DWORD>(fn), name}); }

namespace {

// ------------------------------------------------------------------------------------------------------------------------------
// Direct3D counters
enum Ctr {
    cDraw, cDrawIdx, cDrawUp, cDrawIdxUp, cClear, cSetRS, cSetTex, cSetTSS, cSetSS, cSetXform, cSetFvf, cSetDecl, cSetVS, cSetPS, cSetStream, cSetIdx,
    cVSConst, cPSConst, cUpdateTex, cStretch, cTexLock, cTexUnlock, cVbLock, cVbUnlock, cIbLock, cIbUnlock, cCreateTex, cCreateVb, cCreateIb, cFreeTex,
    cFreeVb, cFreeIb, cReset, cN
};
const char* const kCtrName[cN] = {"draw",     "draw_idx",   "draw_up",   "draw_idx_up", "clear",    "set_rs",     "set_tex",   "set_tss",   "set_sampler",
                                  "set_xform", "set_fvf",    "set_decl",  "set_vs",      "set_ps",   "set_stream", "set_idx",   "vs_const",  "ps_const",
                                  "update_tex", "stretch",   "tex_lock",  "tex_unlock",  "vb_lock",  "vb_unlock",  "ib_lock",   "ib_unlock", "create_tex",
                                  "create_vb", "create_ib",  "free_tex",  "free_vb",     "free_ib",  "reset"};
volatile LONG g_ctr[cN];
volatile LONGLONG g_createdBytes[3];   // texture, vb, ib

struct Obj {
    DWORD bytes;
    BYTE kind;   // 0 texture 1 vb 2 ib
    BYTE pool;
    DWORD fmt;
};
CRITICAL_SECTION g_objLock;
std::unordered_map<void*, Obj> g_objs;

template <int Slot, int C, class... A>
struct Hk {
    static HRESULT STDMETHODCALLTYPE fn(void* self, A... a) {
        ++g_ctr[C];
        return hook.template Original<HRESULT(STDMETHODCALLTYPE*)(void*, A...)>(self)(self, a...);
    }
    static inline ds2::VtableHook hook{Slot, reinterpret_cast<void*>(&fn)};
};

using HClear = Hk<43, cClear, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD>;
using HXform = Hk<44, cSetXform, DWORD, const D3DMATRIX*>;
using HRs = Hk<57, cSetRS, DWORD, DWORD>;
using HTex = Hk<65, cSetTex, DWORD, void*>;
using HTss = Hk<67, cSetTSS, DWORD, DWORD, DWORD>;
using HSs = Hk<69, cSetSS, DWORD, DWORD, DWORD>;
using HDraw = Hk<81, cDraw, DWORD, UINT, UINT>;
using HDrawIdx = Hk<82, cDrawIdx, DWORD, INT, UINT, UINT, UINT, UINT>;
using HDrawUp = Hk<83, cDrawUp, DWORD, UINT, const void*, UINT>;
using HDrawIdxUp = Hk<84, cDrawIdxUp, DWORD, UINT, UINT, UINT, const void*, DWORD, const void*, UINT>;
using HDecl = Hk<87, cSetDecl, void*>;
using HFvf = Hk<89, cSetFvf, DWORD>;
using HVs = Hk<92, cSetVS, void*>;
using HVsC = Hk<94, cVSConst, UINT, const float*, UINT>;
using HStream = Hk<100, cSetStream, UINT, void*, UINT, UINT>;
using HIdx = Hk<104, cSetIdx, void*>;
using HPs = Hk<107, cSetPS, void*>;
using HPsC = Hk<109, cPSConst, UINT, const float*, UINT>;
using HUpdTex = Hk<31, cUpdateTex, void*, void*>;
using HStretch = Hk<34, cStretch, void*, const RECT*, void*, const RECT*, DWORD>;
using HTexLock = Hk<19, cTexLock, UINT, void*, const RECT*, DWORD>;
using HTexUnlock = Hk<20, cTexUnlock, UINT>;
using HVbLock = Hk<11, cVbLock, UINT, UINT, void**, DWORD>;
using HVbUnlock = Hk<12, cVbUnlock>;
using HIbLock = Hk<11, cIbLock, UINT, UINT, void**, DWORD>;
using HIbUnlock = Hk<12, cIbUnlock>;
using HReset = Hk<16, cReset, void*>;

int FmtBits(DWORD f) {
    switch (f) {
        case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_A2R10G10B10: case D3DFMT_G16R16: case D3DFMT_D24S8: case D3DFMT_D32: return 32;
        case D3DFMT_R5G6B5: case D3DFMT_X1R5G5B5: case D3DFMT_A1R5G5B5: case D3DFMT_A4R4G4B4: case D3DFMT_A8L8: case D3DFMT_V8U8: case D3DFMT_R16F: case D3DFMT_D16: return 16;
        case D3DFMT_A8: case D3DFMT_L8: return 8;
        case D3DFMT_DXT1: return 4;
        case D3DFMT_DXT2: case D3DFMT_DXT3: case D3DFMT_DXT4: case D3DFMT_DXT5: return 8;
        case D3DFMT_A16B16G16R16F: case D3DFMT_A16B16G16R16: return 64;
        case D3DFMT_A32B32G32R32F: return 128;
        default: return 32;
    }
}
const char* FmtName(DWORD f) {
    switch (f) {
        case D3DFMT_A8R8G8B8: return "A8R8G8B8"; case D3DFMT_X8R8G8B8: return "X8R8G8B8"; case D3DFMT_R5G6B5: return "R5G6B5";
        case D3DFMT_A4R4G4B4: return "A4R4G4B4"; case D3DFMT_A1R5G5B5: return "A1R5G5B5"; case D3DFMT_A8: return "A8"; case D3DFMT_L8: return "L8";
        case D3DFMT_DXT1: return "DXT1"; case D3DFMT_DXT3: return "DXT3"; case D3DFMT_DXT5: return "DXT5"; case D3DFMT_A8L8: return "A8L8";
        case D3DFMT_V8U8: return "V8U8"; case D3DFMT_A16B16G16R16F: return "A16B16G16R16F"; case D3DFMT_UNKNOWN: return "-";
        default: return "other";
    }
}
const char* PoolName(int p) { return p == D3DPOOL_DEFAULT ? "default" : p == D3DPOOL_MANAGED ? "managed" : p == D3DPOOL_SYSTEMMEM ? "sysmem" : "scratch"; }

void Track(void* p, const Obj& o) {
    EnterCriticalSection(&g_objLock);
    g_objs[p] = o;
    LeaveCriticalSection(&g_objLock);
}
void Untrack(void* p) {
    EnterCriticalSection(&g_objLock);
    auto it = g_objs.find(p);
    if (it != g_objs.end()) {
        ++g_ctr[cFreeTex + it->second.kind];
        g_objs.erase(it);
    }
    LeaveCriticalSection(&g_objLock);
}

template <int Kind>
struct Rel {
    static ULONG STDMETHODCALLTYPE fn(void* self) {
        const ULONG r = hook.template Original<ULONG(STDMETHODCALLTYPE*)(void*)>(self)(self);
        if (r == 0) Untrack(self);
        return r;
    }
    static inline ds2::VtableHook hook{2, reinterpret_cast<void*>(&fn)};
};


using CreateTex_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
using CreateVb_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer9**, HANDLE*);
using CreateIb_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer9**, HANDLE*);
HRESULT STDMETHODCALLTYPE HookCreateTex(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
HRESULT STDMETHODCALLTYPE HookCreateVb(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer9**, HANDLE*);
HRESULT STDMETHODCALLTYPE HookCreateIb(IDirect3DDevice9*, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer9**, HANDLE*);
ds2::VtableHook g_hCreateTex(23, reinterpret_cast<void*>(HookCreateTex)), g_hCreateVb(26, reinterpret_cast<void*>(HookCreateVb)),
    g_hCreateIb(27, reinterpret_cast<void*>(HookCreateIb));

unsigned long long SurfaceBytes(UINT w, UINT h, D3DFORMAT fmt) {
    if (fmt == D3DFMT_DXT1) return static_cast<unsigned long long>((w + 3) / 4) * ((h + 3) / 4) * 8;
    if (fmt == D3DFMT_DXT2 || fmt == D3DFMT_DXT3 || fmt == D3DFMT_DXT4 || fmt == D3DFMT_DXT5) return static_cast<unsigned long long>((w + 3) / 4) * ((h + 3) / 4) * 16;
    return static_cast<unsigned long long>(w) * h * FmtBits(fmt) / 8;
}

HRESULT STDMETHODCALLTYPE HookCreateTex(IDirect3DDevice9* dev, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture9** out,
                                        HANDLE* shared) {
    const HRESULT hr = g_hCreateTex.Original<CreateTex_t>(dev)(dev, w, h, levels, usage, fmt, pool, out, shared);
    if (SUCCEEDED(hr) && out && *out) {
        ++g_ctr[cCreateTex];
        unsigned long long bytes = 0;
        UINT ww = w, hh = h;
        for (UINT i = 0; i < (levels ? levels : 32); ++i) {
            bytes += SurfaceBytes(ww, hh, fmt);
            if (ww == 1 && hh == 1) break;
            ww = ww > 1 ? ww / 2 : 1;
            hh = hh > 1 ? hh / 2 : 1;
        }
        InterlockedExchangeAdd64(&g_createdBytes[0], static_cast<LONGLONG>(bytes));
        Track(*out, Obj{static_cast<DWORD>(bytes), 0, static_cast<BYTE>(pool), static_cast<DWORD>(fmt)});
        Rel<0>::hook.Install(*out);
        HTexLock::hook.Install(*out);
        HTexUnlock::hook.Install(*out);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HookCreateVb(IDirect3DDevice9* dev, UINT len, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer9** out, HANDLE* shared) {
    const HRESULT hr = g_hCreateVb.Original<CreateVb_t>(dev)(dev, len, usage, fvf, pool, out, shared);
    if (SUCCEEDED(hr) && out && *out) {
        ++g_ctr[cCreateVb];
        InterlockedExchangeAdd64(&g_createdBytes[1], len);
        Track(*out, Obj{len, 1, static_cast<BYTE>(pool), 0});
        Rel<1>::hook.Install(*out);
        HVbLock::hook.Install(*out);
        HVbUnlock::hook.Install(*out);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HookCreateIb(IDirect3DDevice9* dev, UINT len, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DIndexBuffer9** out, HANDLE* shared) {
    const HRESULT hr = g_hCreateIb.Original<CreateIb_t>(dev)(dev, len, usage, fmt, pool, out, shared);
    if (SUCCEEDED(hr) && out && *out) {
        ++g_ctr[cCreateIb];
        InterlockedExchangeAdd64(&g_createdBytes[2], len);
        Track(*out, Obj{len, 2, static_cast<BYTE>(pool), static_cast<DWORD>(fmt)});
        Rel<2>::hook.Install(*out);
        HIbLock::hook.Install(*out);
        HIbUnlock::hook.Install(*out);
    }
    return hr;
}

template <class... H>
void InstallAll(void* dev) {
    (H::hook.Install(dev), ...);
}

void InstallDeviceHooks(IDirect3DDevice9* dev) {
    InstallAll<HClear, HXform, HRs, HTex, HTss, HSs, HDraw, HDrawIdx, HDrawUp, HDrawIdxUp, HDecl, HFvf, HVs, HVsC, HStream, HIdx, HPs, HPsC, HUpdTex, HStretch,
               HReset>(dev);
    g_hCreateTex.Install(dev);
    g_hCreateVb.Install(dev);
    g_hCreateIb.Install(dev);
}

// ------------------------------------------------------------------------------------------------------------------------------
// allocation tracking by call site
struct AEntry {
    DWORD ptr, size, site, kind;
};
struct Site {
    DWORD key;
    DWORD frames[5];
    DWORD kind;
    long long live;
    DWORD liveCount, total;
    DWORD maxEver, growths;   // largest single allocation seen at the site; allocations that were at least 1.5x the largest before (vector doubling)
};
constexpr DWORD kTabBits = 20, kSiteMax = 1u << 15;
AEntry* g_atab;
Site* g_sites;
DWORD g_amask, g_aused, g_nsites;
CRITICAL_SECTION g_aLock;
bool g_aFull;
const char* const kKindName[] = {"engine", "heap", "virtual", "mapped"};

DWORD g_allocLo, g_allocHi;   // the engine allocator's own code: not part of a call site

bool CallPattern(const BYTE* p) {   // the bytes before a return address look like a call (read under SEH: a stack word may point at the start of a module)
    __try {
        if (p[-5] == 0xE8) return true;
        if (p[-6] == 0xFF && (p[-5] == 0x15 || (p[-5] & 0xF8) == 0x90)) return true;
        if (p[-2] == 0xFF && ((p[-1] & 0xF8) == 0xD0 || (p[-1] & 0xF8) == 0x10)) return true;
        if (p[-3] == 0xFF && (p[-2] & 0xF8) == 0x50) return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}

bool IsRet(DWORD v) {
    if (v < 0x1000 || (v >= g_allocLo && v < g_allocHi)) return false;
    const bool inExe = v >= g_exeLo + 6 && v < g_exeHi;
    if (!inExe && !ds2::PluginCode(reinterpret_cast<void*>(v))) return false;
    return CallPattern(reinterpret_cast<const BYTE*>(v));
}

DWORD SiteFor(const DWORD* sp, DWORD kind) {   // call site: the first three return addresses above sp that belong to the exe or a plugin
    DWORD fr[5] = {};
    int n = 0;
    const DWORD* limit = static_cast<const DWORD*>(reinterpret_cast<NT_TIB*>(NtCurrentTeb())->StackBase);
    for (int i = 0; i < 200 && n < 5 && sp + i < limit; ++i)
        if (IsRet(sp[i])) fr[n++] = sp[i];
    DWORD h = 2166136261u ^ kind;
    for (int i = 0; i < 5; ++i) h = (h ^ fr[i]) * 16777619u;
    if (!h) h = 1;
    DWORD i = h & (kSiteMax - 1);
    for (;; i = (i + 1) & (kSiteMax - 1)) {
        if (g_sites[i].key == h) return i + 1;
        if (!g_sites[i].key) {
            if (g_nsites > kSiteMax / 4 * 3) return 0;
            ++g_nsites;
            g_sites[i].key = h;
            std::memcpy(g_sites[i].frames, fr, sizeof(fr));
            g_sites[i].kind = kind;
            return i + 1;
        }
    }
}

DWORD HashP(DWORD p) { return (p >> 3) * 2654435761u; }

void AAdd(DWORD ptr, DWORD size, DWORD kind, const DWORD* sp) {
    if (!ptr || !g_atab) return;
    EnterCriticalSection(&g_aLock);
    if (g_aused > g_amask / 4 * 3) {
        g_aFull = true;
        LeaveCriticalSection(&g_aLock);
        return;
    }
    const DWORD site = SiteFor(sp, kind);
    DWORD i = HashP(ptr) & g_amask;
    for (;; i = (i + 1) & g_amask) {
        if (g_atab[i].ptr == ptr) {   // stale: forget its old accounting
            if (g_atab[i].site) {
                g_sites[g_atab[i].site - 1].live -= g_atab[i].size;
                --g_sites[g_atab[i].site - 1].liveCount;
            }
            --g_aused;
            break;
        }
        if (!g_atab[i].ptr) break;
    }
    ++g_aused;
    g_atab[i] = {ptr, size, site, kind};
    if (site) {
        Site& st = g_sites[site - 1];
        st.live += size;
        ++st.liveCount;
        ++st.total;
        if (size > st.maxEver) {
            if (st.maxEver >= 4096 && size >= st.maxEver + st.maxEver / 2) ++st.growths;
            st.maxEver = size;
        }
    }
    LeaveCriticalSection(&g_aLock);
}

void ARemove(DWORD ptr) {
    if (!ptr || !g_atab) return;
    EnterCriticalSection(&g_aLock);
    DWORD i = HashP(ptr) & g_amask;
    while (g_atab[i].ptr && g_atab[i].ptr != ptr) i = (i + 1) & g_amask;
    if (g_atab[i].ptr == ptr) {
        if (g_atab[i].site) {
            g_sites[g_atab[i].site - 1].live -= g_atab[i].size;
            --g_sites[g_atab[i].site - 1].liveCount;
        }
        DWORD j = i;
        for (;;) {
            j = (j + 1) & g_amask;
            if (!g_atab[j].ptr) break;
            const DWORD k = HashP(g_atab[j].ptr) & g_amask;
            if (i <= j ? (i < k && k <= j) : (i < k || k <= j)) continue;
            g_atab[i] = g_atab[j];
            i = j;
        }
        g_atab[i].ptr = 0;
        --g_aused;
    }
    LeaveCriticalSection(&g_aLock);
}

using HeapAlloc_t = LPVOID(WINAPI*)(HANDLE, DWORD, SIZE_T);
using HeapFree_t = BOOL(WINAPI*)(HANDLE, DWORD, LPVOID);
using HeapReAlloc_t = LPVOID(WINAPI*)(HANDLE, DWORD, LPVOID, SIZE_T);
using VirtualAlloc_t = LPVOID(WINAPI*)(LPVOID, SIZE_T, DWORD, DWORD);
using VirtualFree_t = BOOL(WINAPI*)(LPVOID, SIZE_T, DWORD);
using MapView_t = LPVOID(WINAPI*)(HANDLE, DWORD, DWORD, DWORD, SIZE_T);
using Unmap_t = BOOL(WINAPI*)(LPCVOID);
using CoreAlloc_t = void*(__stdcall*)(void*, DWORD, DWORD);
using CoreFree_t = int(__stdcall*)(void*);
using CoreRealloc_t = void*(__stdcall*)(void*, DWORD, DWORD);
HeapAlloc_t g_HeapAlloc;
HeapFree_t g_HeapFree;
HeapReAlloc_t g_HeapReAlloc;
VirtualAlloc_t g_VirtualAlloc;
VirtualFree_t g_VirtualFree;
MapView_t g_MapView;
Unmap_t g_Unmap;
CoreAlloc_t g_coreAlloc;
CoreFree_t g_coreFree;
CoreRealloc_t g_coreRealloc;

LPVOID WINAPI HookHeapAlloc(HANDLE h, DWORD f, SIZE_T n) {
    LPVOID r = g_HeapAlloc(h, f, n);
    if (r) AAdd(reinterpret_cast<DWORD>(r), static_cast<DWORD>(n), 1, static_cast<const DWORD*>(_AddressOfReturnAddress()));
    return r;
}
BOOL WINAPI HookHeapFree(HANDLE h, DWORD f, LPVOID p) {
    if (p) ARemove(reinterpret_cast<DWORD>(p));
    return g_HeapFree(h, f, p);
}
LPVOID WINAPI HookHeapReAlloc(HANDLE h, DWORD f, LPVOID p, SIZE_T n) {
    if (p) ARemove(reinterpret_cast<DWORD>(p));
    LPVOID r = g_HeapReAlloc(h, f, p, n);
    if (r) AAdd(reinterpret_cast<DWORD>(r), static_cast<DWORD>(n), 1, static_cast<const DWORD*>(_AddressOfReturnAddress()));
    return r;
}
LPVOID WINAPI HookVirtualAlloc(LPVOID a, SIZE_T n, DWORD type, DWORD prot) {
    LPVOID r = g_VirtualAlloc(a, n, type, prot);
    if (r && ((type & MEM_RESERVE) || !a)) AAdd(reinterpret_cast<DWORD>(r), static_cast<DWORD>(n), 2, static_cast<const DWORD*>(_AddressOfReturnAddress()));
    return r;
}
BOOL WINAPI HookVirtualFree(LPVOID a, SIZE_T n, DWORD type) {
    if (type & MEM_RELEASE) ARemove(reinterpret_cast<DWORD>(a));
    return g_VirtualFree(a, n, type);
}
LPVOID WINAPI HookMapView(HANDLE h, DWORD acc, DWORD hi, DWORD lo, SIZE_T n) {
    LPVOID r = g_MapView(h, acc, hi, lo, n);
    if (r) {
        MEMORY_BASIC_INFORMATION mbi;
        const DWORD sz = VirtualQuery(r, &mbi, sizeof(mbi)) ? static_cast<DWORD>(mbi.RegionSize) : static_cast<DWORD>(n);
        AAdd(reinterpret_cast<DWORD>(r), sz, 3, static_cast<const DWORD*>(_AddressOfReturnAddress()));
    }
    return r;
}
BOOL WINAPI HookUnmap(LPCVOID p) {
    ARemove(reinterpret_cast<DWORD>(p));
    return g_Unmap(p);
}
void* __stdcall HookCoreAlloc(void* a, DWORD size, DWORD flags) {
    void* r = g_coreAlloc(a, size, flags);
    if (r) AAdd(reinterpret_cast<DWORD>(r), size, 0, static_cast<const DWORD*>(_AddressOfReturnAddress()));
    return r;
}
int __stdcall HookCoreFree(void* p) {
    if (p) ARemove(reinterpret_cast<DWORD>(p));
    return g_coreFree(p);
}
void* __stdcall HookCoreRealloc(void* p, DWORD size, DWORD flags) {
    const DWORD* sp = static_cast<const DWORD*>(_AddressOfReturnAddress());
    void* r = g_coreRealloc(p, size, flags);
    if (r) {
        EnterCriticalSection(&g_aLock);
        DWORD i = HashP(reinterpret_cast<DWORD>(r)) & g_amask;
        while (g_atab[i].ptr && g_atab[i].ptr != reinterpret_cast<DWORD>(r)) i = (i + 1) & g_amask;
        const bool known = g_atab[i].ptr != 0;
        if (known) {   // an in-place resize: the inner allocate/free did not run
            if (g_atab[i].site) g_sites[g_atab[i].site - 1].live += static_cast<long long>(size) - g_atab[i].size;
            g_atab[i].size = size;
        }
        LeaveCriticalSection(&g_aLock);
        if (!known) AAdd(reinterpret_cast<DWORD>(r), size, 0, sp);
    }
    return r;
}

int g_coreMask = 7;   // [Fixes] ProfileCoreMask (debug): 1 allocate, 2 free, 4 reallocate

void InstallAllocTracking(ds2::Exe exe) {
    g_atab = static_cast<AEntry*>(VirtualAlloc(nullptr, sizeof(AEntry) << kTabBits, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    g_sites = static_cast<Site*>(VirtualAlloc(nullptr, sizeof(Site) * kSiteMax, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!g_atab || !g_sites) {
        ds2::log().Write("profile: allocation tables not allocated, call sites are not tracked");
        return;
    }
    g_amask = (1u << kTabBits) - 1;
    if (exe == ds2::Exe::Steam23) g_allocLo = 0x4f5d00, g_allocHi = 0x4fd300;   // seen on the stacks of the allocator's own VirtualAlloc calls
    else g_allocLo = 0x504000, g_allocHi = 0x50d000;
    InitializeCriticalSection(&g_aLock);
    g_HeapAlloc = static_cast<HeapAlloc_t>(ds2::HookImport("KERNEL32.dll", "HeapAlloc", reinterpret_cast<void*>(HookHeapAlloc), "profile HeapAlloc"));
    g_HeapFree = static_cast<HeapFree_t>(ds2::HookImport("KERNEL32.dll", "HeapFree", reinterpret_cast<void*>(HookHeapFree), "profile HeapFree"));
    g_HeapReAlloc = static_cast<HeapReAlloc_t>(ds2::HookImport("KERNEL32.dll", "HeapReAlloc", reinterpret_cast<void*>(HookHeapReAlloc), "profile HeapReAlloc"));
    g_VirtualAlloc = static_cast<VirtualAlloc_t>(ds2::HookImport("KERNEL32.dll", "VirtualAlloc", reinterpret_cast<void*>(HookVirtualAlloc), "profile VirtualAlloc"));
    g_VirtualFree = static_cast<VirtualFree_t>(ds2::HookImport("KERNEL32.dll", "VirtualFree", reinterpret_cast<void*>(HookVirtualFree), "profile VirtualFree"));
    g_MapView = static_cast<MapView_t>(ds2::HookImport("KERNEL32.dll", "MapViewOfFile", reinterpret_cast<void*>(HookMapView), "profile MapViewOfFile"));
    g_Unmap = static_cast<Unmap_t>(ds2::HookImport("KERNEL32.dll", "UnmapViewOfFile", reinterpret_cast<void*>(HookUnmap), "profile UnmapViewOfFile"));
    {   // the engine's own allocator: the same three functions in both exes (Steam v2.3 / Broken World 2006 build; the prologue is checked by Detour)
        static const BYTE ap[] = {0x56, 0x8B, 0x74, 0x24, 0x08}, fp[] = {0x83, 0xEC, 0x08, 0x53, 0x55, 0x8B, 0x6C, 0x24, 0x14}, rp[] = {0x51, 0x57, 0x8B, 0x7C, 0x24, 0x0C};
        const bool steam = exe == ds2::Exe::Steam23;
        if (steam || exe == ds2::Exe::BrokenWorld) {
            if (g_coreMask & 1) g_coreAlloc = static_cast<CoreAlloc_t>(ds2::Detour(steam ? 0x4f80e0 : 0x506370, ap, sizeof(ap), reinterpret_cast<void*>(HookCoreAlloc), "profile engine allocate"));
            if (g_coreMask & 2) g_coreFree = static_cast<CoreFree_t>(ds2::Detour(steam ? 0x4f6c20 : 0x504eb0, fp, sizeof(fp), reinterpret_cast<void*>(HookCoreFree), "profile engine free"));
            if (g_coreMask & 4) g_coreRealloc = static_cast<CoreRealloc_t>(ds2::Detour(steam ? 0x4f85b0 : 0x506840, rp, sizeof(rp), reinterpret_cast<void*>(HookCoreRealloc), "profile engine reallocate"));
        }
    }
}

// ------------------------------------------------------------------------------------------------------------------------------
// sampler
struct Raw {
    DWORD eip;
    int nf;
    DWORD fr[12];
    DWORD scan[96];
    int nscan;
    DWORD reg[8];   // eax ecx edx ebx esi edi ebp esp at the sample
};

HANDLE g_main;   // the game's main thread, with suspend / context rights
volatile LONG g_quit;

// Between SuspendThread and ResumeThread: no allocation, no logging, no locks (the stopped thread may hold any of them).
bool CaptureStack(HANDLE h, Raw* r, LONGLONG* stopped) {
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    if (SuspendThread(h) == static_cast<DWORD>(-1)) return false;
    CONTEXT c = {};
    c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    const bool ok = GetThreadContext(h, &c) != 0;
    if (ok) {
        r->eip = c.Eip;
        r->reg[0] = c.Eax, r->reg[1] = c.Ecx, r->reg[2] = c.Edx, r->reg[3] = c.Ebx, r->reg[4] = c.Esi, r->reg[5] = c.Edi, r->reg[6] = c.Ebp, r->reg[7] = c.Esp;
        r->nf = 0;
        r->nscan = 0;
        __try {
            DWORD bp = c.Ebp;
            const DWORD sp = c.Esp;
            while (r->nf < 12) {
                if ((bp & 3) || bp < sp || bp - sp > 0x800000) break;
                const DWORD next = *reinterpret_cast<const DWORD*>(bp);
                r->fr[r->nf++] = *reinterpret_cast<const DWORD*>(bp + 4);
                if (next <= bp) break;
                bp = next;
            }
            const DWORD* w = reinterpret_cast<const DWORD*>(sp);
            for (; r->nscan < 96; ++r->nscan) r->scan[r->nscan] = w[r->nscan];
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    ResumeThread(h);
    QueryPerformanceCounter(&t1);
    *stopped += t1.QuadPart - t0.QuadPart;
    return ok;
}

struct Counts {
    unsigned cls[5] = {};
    std::unordered_map<DWORD, unsigned> mod;                 // module base -> samples
    std::unordered_map<DWORD, unsigned> self, incl;          // function key (an address) -> samples
    std::unordered_map<DWORD, unsigned> hot;                 // exe/plugin code address in 16-byte steps -> samples
    std::unordered_map<unsigned long long, unsigned> hotCaller;   // (16-byte bucket, caller function key) -> samples
    std::unordered_map<DWORD, std::vector<std::array<DWORD, 8>>> regs;   // reservoir of register sets per bucket
    unsigned samples = 0;
};
Counts g_counts;
const char* const kClsName[5] = {"game exe", "plugin", "d3d9+driver (incl. waiting in Present)", "system call from game/plugin", "system/other"};

// The function a code address belongs to, as an address that FuncName() turns back into a name: the nearest export of the exe below it, a
// registered plugin symbol, else the 256-byte step.
DWORD FuncKey(DWORD a, const Mod* m) {
    if (m && m->cat == kExe) {
        const DWORD rva = a - m->lo;
        auto it = std::upper_bound(g_exports.begin(), g_exports.end(), rva, [](DWORD v, const Exp& e) { return v < e.rva; });
        if (it != g_exports.begin() && rva - (it - 1)->rva < 0x1000) return m->lo + (it - 1)->rva;
    } else if (m && m->cat == kPlugin) {
        const PSym* best = nullptr;
        for (const PSym& s : g_psyms)
            if (s.addr <= a && a - s.addr < 0x600 && (!best || s.addr > best->addr)) best = &s;
        if (best) return best->addr;
    }
    return a & ~0xFFul;
}

void ClassifySample(const Raw& r, Counts* c) {
    const Mod* m = nullptr;
    const Cat self = CatOf(r.eip, &m);
    ++c->samples;
    ++c->mod[m ? m->lo : 0];
    DWORD gameAddr = 0;
    const Mod* gm = nullptr;
    if (self == kExe || self == kPlugin) {
        ++c->self[FuncKey(r.eip, m)];
        gameAddr = r.eip;
        gm = m;
    } else {
        ++c->self[m ? m->lo : 0];   // other modules: the module (key = its base, no function)
    }
    for (int i = 0; !gameAddr && i < r.nf; ++i) {
        const Mod* fm = nullptr;
        const Cat k = CatOf(r.fr[i], &fm);
        if (k == kExe || k == kPlugin) {
            gameAddr = r.fr[i];
            gm = fm;
        }
    }
    if (gameAddr) ++c->incl[FuncKey(gameAddr, gm)];
    if (self == kExe || self == kPlugin) {   // the instruction-level histogram with the caller and a reservoir of registers
        const DWORD b = r.eip & ~0xFul;
        const unsigned n = ++c->hot[b];
        DWORD caller = 0;
        for (int i = 0; i < r.nf && i < 2; ++i) {
            const Mod* cm = nullptr;
            const Cat k = CatOf(r.fr[i], &cm);
            if (k == kExe || k == kPlugin) {
                const DWORD key = FuncKey(r.fr[i], cm);
                if (key != FuncKey(r.eip, m)) {
                    caller = key;
                    break;
                }
            }
        }
        ++c->hotCaller[(static_cast<unsigned long long>(b) << 32) | caller];
        auto& v = c->regs[b];
        std::array<DWORD, 8> snap;
        std::memcpy(snap.data(), r.reg, sizeof(r.reg));
        if (v.size() < 6) v.push_back(snap);
        else if (static_cast<unsigned>(rand()) % n < 6) v[static_cast<unsigned>(rand()) % 6] = snap;
    }
    bool d3d = self == kD3d || self == kDriver;
    for (int i = 0; !d3d && i < r.nf; ++i) {
        const Cat k = CatOf(r.fr[i]);
        d3d = k == kD3d || k == kDriver;
    }
    for (int i = 0; !d3d && i < r.nscan; ++i) {
        if (r.scan[i] < 0x10000) continue;
        const Cat k = CatOf(r.scan[i]);
        d3d = k == kD3d || k == kDriver;
    }
    ++c->cls[d3d ? 2 : self == kExe ? 0 : self == kPlugin ? 1 : gameAddr ? 3 : 4];
}

// Names the samples at the end of the minute (off the main thread, outside the sampling window).
void TopN(const char* kind, const std::unordered_map<DWORD, unsigned>& m, int n, double t, bool modules) {
    std::vector<std::pair<unsigned, DWORD>> v;
    for (auto& kv : m) v.emplace_back(kv.second, kv.first);
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (int i = 0; i < n && i < static_cast<int>(v.size()); ++i) {
        const DWORD key = v[i].second;
        const Mod* mod = key ? FindMod(key) : nullptr;
        std::string name = !key ? "?" : (modules || (mod && key == mod->lo && mod->cat != kExe && mod->cat != kPlugin)) ? (mod ? mod->name : "?") : FuncName(key);
        Put("%s	%.0f	%u	%s", kind, t, v[i].first, name.c_str());
    }
}

struct Acc {
    unsigned long long commit = 0, reserve = 0;
    unsigned regions = 0;
};

void MemoryWalk(double t) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    Acc image, mapped, priv;
    std::unordered_map<std::string, Acc> byMod;
    unsigned long long freeB = 0, largest = 0;
    unsigned hist[8] = {};
    unsigned long long histB[8] = {};
    std::vector<std::pair<SIZE_T, DWORD>> bigPriv;
    MEMORY_BASIC_INFORMATION mbi;
    DWORD lastAlloc = 0;
    for (auto at = static_cast<const BYTE*>(si.lpMinimumApplicationAddress); at < static_cast<const BYTE*>(si.lpMaximumApplicationAddress);) {
        if (!VirtualQuery(at, &mbi, sizeof(mbi))) break;
        const unsigned long long sz = mbi.RegionSize;
        if (mbi.State == MEM_FREE) {
            freeB += sz;
            largest = std::max<unsigned long long>(largest, sz);
            const int b = sz < (64u << 10) ? 0 : sz < (1u << 20) ? 1 : sz < (16u << 20) ? 2 : sz < (64u << 20) ? 3 : sz < (128u << 20) ? 4 : sz < (256u << 20) ? 5 : sz < (512u << 20) ? 6 : 7;
            ++hist[b];
            histB[b] += sz;
        } else {
            Acc* a = mbi.Type == MEM_IMAGE ? &image : mbi.Type == MEM_MAPPED ? &mapped : &priv;
            if (reinterpret_cast<DWORD>(mbi.AllocationBase) != lastAlloc) {
                ++a->regions;
                lastAlloc = reinterpret_cast<DWORD>(mbi.AllocationBase);
            }
            (mbi.State == MEM_COMMIT ? a->commit : a->reserve) += sz;
            if (mbi.Type == MEM_IMAGE) {
                const Mod* m = FindMod(reinterpret_cast<DWORD>(mbi.AllocationBase));
                Acc& b = byMod[m ? m->name : "?"];
                (mbi.State == MEM_COMMIT ? b.commit : b.reserve) += sz;
            } else if (mbi.Type == MEM_PRIVATE && sz >= (4u << 20)) {
                bigPriv.emplace_back(mbi.RegionSize, reinterpret_cast<DWORD>(mbi.BaseAddress));
            }
        }
        at = static_cast<const BYTE*>(mbi.BaseAddress) + mbi.RegionSize;
    }
    Put("V\t%.0f\t%llu\t%llu\t%llu\t%llu", t, freeB >> 20, largest >> 20, priv.commit >> 20, priv.reserve >> 20);
    Put("R\t%.0f\tprivate\t-\t%llu\t%llu\t%u", t, priv.commit, priv.reserve, priv.regions);
    Put("R\t%.0f\tmapped\t-\t%llu\t%llu\t%u", t, mapped.commit, mapped.reserve, mapped.regions);
    Put("R\t%.0f\timage\t-\t%llu\t%llu\t%u", t, image.commit, image.reserve, image.regions);
    std::vector<std::pair<unsigned long long, std::string>> mv;
    for (auto& kv : byMod) mv.emplace_back(kv.second.commit + kv.second.reserve, kv.first);
    std::sort(mv.rbegin(), mv.rend());
    for (size_t i = 0; i < mv.size() && i < 12; ++i) Put("R\t%.0f\timage\t%s\t%llu\t%llu\t0", t, mv[i].second.c_str(), byMod[mv[i].second].commit, byMod[mv[i].second].reserve);
    static const char* const bn[] = {"<64K", "<1M", "<16M", "<64M", "<128M", "<256M", "<512M", ">=512M"};
    for (int i = 0; i < 8; ++i)
        if (hist[i]) Put("Z\t%.0f\t%s\t%u\t%llu", t, bn[i], hist[i], histB[i]);
    std::sort(bigPriv.rbegin(), bigPriv.rend());
    for (size_t i = 0; i < bigPriv.size() && i < 6; ++i) Put("B\t%.0f\t%08lX\t%llu", t, bigPriv[i].second, static_cast<unsigned long long>(bigPriv[i].first));
}

void AllocTop(double t) {
    if (!g_sites) return;
    struct Row {
        long long live;
        DWORD cnt, total, kind, maxLive, maxEver, growths, fr[5];
    };
    std::vector<Row> rows;
    std::vector<DWORD> maxLive(kSiteMax, 0);
    long long totalLive = 0;
    EnterCriticalSection(&g_aLock);
    for (DWORD i = 0; i <= g_amask; ++i)   // the largest live block of every site
        if (g_atab[i].ptr && g_atab[i].site && g_atab[i].size > maxLive[g_atab[i].site - 1]) maxLive[g_atab[i].site - 1] = g_atab[i].size;
    for (DWORD i = 0; i < kSiteMax; ++i)
        if (g_sites[i].key) {
            rows.push_back({g_sites[i].live, g_sites[i].liveCount, g_sites[i].total, g_sites[i].kind, maxLive[i], g_sites[i].maxEver, g_sites[i].growths,
                            {g_sites[i].frames[0], g_sites[i].frames[1], g_sites[i].frames[2], g_sites[i].frames[3], g_sites[i].frames[4]}});
            totalLive += g_sites[i].live;
        }
    const DWORD used = g_aused;
    LeaveCriticalSection(&g_aLock);
    Put("Q	%.0f	%lld	%lu	%u%s", t, totalLive, used, static_cast<unsigned>(rows.size()), g_aFull ? "	table-full" : "");
    // the union of the top sites by live bytes, by live block count and by largest live block
    std::set<size_t> pick;
    auto top = [&](int n, auto key) {
        std::vector<size_t> idx(rows.size());
        for (size_t i = 0; i < idx.size(); ++i) idx[i] = i;
        std::sort(idx.begin(), idx.end(), [&](size_t x, size_t y) { return key(rows[x]) > key(rows[y]); });
        for (size_t i = 0; i < idx.size() && i < static_cast<size_t>(n); ++i)
            if (key(rows[idx[i]]) > 0) pick.insert(idx[i]);
    };
    top(30, [](const Row& r) { return static_cast<unsigned long long>(r.live > 0 ? r.live : 0); });
    top(20, [](const Row& r) { return static_cast<unsigned long long>(r.cnt); });
    top(15, [](const Row& r) { return static_cast<unsigned long long>(r.maxLive); });
    for (size_t i : pick) {
        const Row& r = rows[i];
        Put("A	%.0f	%lld	%lu	%lu	%lu	%lu	%lu	%s	%s <- %s <- %s <- %s <- %s", t, r.live, r.cnt, r.total, r.maxLive, r.maxEver, r.growths, kKindName[r.kind],
            r.fr[0] ? FuncName(r.fr[0]).c_str() : "-", r.fr[1] ? FuncName(r.fr[1]).c_str() : "-", r.fr[2] ? FuncName(r.fr[2]).c_str() : "-", r.fr[3] ? FuncName(r.fr[3]).c_str() : "-",
            r.fr[4] ? FuncName(r.fr[4]).c_str() : "-");
    }
}

// the handoff from the main thread at the minute boundary
using SimCount_t = unsigned(__thiscall*)(void*);
using Singleton_t = void*(__cdecl*)();
using TableCount_t = int(__cdecl*)();
SimCount_t g_simCount;
Singleton_t g_timeSingleton;
TableCount_t g_tableCount;
unsigned ReadSim() {
    __try {
        void* t = g_timeSingleton ? g_timeSingleton() : nullptr;
        return t ? g_simCount(t) : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
int ReadTables() {
    __try { return g_tableCount(); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

struct Minute {
    volatile LONG pending;
    double secs, mean, low, worst;
    unsigned frames;
    int state;
    unsigned sim;        // WorldTime::GetSimCount (simulation ticks so far)
    int tables;          // Skrit::TableManager::GetTableCount
    unsigned released;   // DS2Fixes dormant animations: Gos whose animation data is released
};
Minute g_minute;
std::set<DWORD> g_dumped;   // hot buckets whose code bytes were written already
LONG g_ctrPrev[cN];
unsigned long long g_misses0, g_lookups0;
unsigned g_minuteNo;
int g_allocEvery = 5;   // minutes
LONGLONG g_stopped;
unsigned long long g_mainCpuPrev, g_selfCpuPrev;
std::unordered_map<DWORD, unsigned long long> g_threadCpu;

unsigned long long FtU(const FILETIME& f) { return (static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime; }

void EmitThreads(double t, double wall) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    using QueryThread_t = LONG(WINAPI*)(HANDLE, int, PVOID, ULONG, PULONG);
    static const auto q = reinterpret_cast<QueryThread_t>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread"));
    std::vector<std::pair<unsigned long long, std::string>> rows;
    THREADENTRY32 te{sizeof(te)};
    const DWORD pid = GetCurrentProcessId();
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid) continue;
        HANDLE th = OpenThread(THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (!th) th = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
        if (!th) continue;
        FILETIME c, e, k, u;
        if (GetThreadTimes(th, &c, &e, &k, &u)) {
            const unsigned long long cpu = FtU(k) + FtU(u);
            const unsigned long long prev = g_threadCpu[te.th32ThreadID];
            g_threadCpu[te.th32ThreadID] = cpu;
            DWORD start = 0;
            if (q) q(th, 9, &start, sizeof(start), nullptr);
            char buf[200];
            sprintf_s(buf, "tid %lu start %s", te.th32ThreadID, start ? FuncName(start).c_str() : "unknown");
            if (prev) rows.emplace_back(cpu - prev, buf);
        }
        CloseHandle(th);
    }
    CloseHandle(snap);
    std::sort(rows.rbegin(), rows.rend());
    for (size_t i = 0; i < rows.size() && i < 8; ++i) Put("T\t%.0f\t%.1f\t%s", t, rows[i].first / 1e5 / wall, rows[i].second.c_str());   // percent of one core
}

// The instruction-level histogram: the 40 busiest 16-byte code ranges of the minute with their caller, the registers of a few samples in
// each of the 12 busiest, and (once per range) 64 code bytes around it for an offline disassembly.
bool ReadCode(DWORD a, BYTE* out) {
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(a), 64);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void EmitHot(double t) {
    std::vector<std::pair<unsigned, DWORD>> hv;
    for (auto& kv : g_counts.hot) hv.emplace_back(kv.second, kv.first);
    std::sort(hv.begin(), hv.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::unordered_map<DWORD, std::pair<unsigned, DWORD>> best;
    for (auto& kv : g_counts.hotCaller) {
        const DWORD b = static_cast<DWORD>(kv.first >> 32), caller = static_cast<DWORD>(kv.first);
        auto& x = best[b];
        if (kv.second > x.first) x = {kv.second, caller};
    }
    for (size_t i = 0; i < hv.size() && i < 40; ++i) {
        const DWORD b = hv[i].second;
        const Mod* m = FindMod(b);
        const DWORD caller = best[b].second;
        Put("P	%.0f	%u	%08lX	%s+%lX	%s	%s", t, hv[i].first, b, m ? m->name : "?", m ? b - m->lo : b, FuncName(b).c_str(), caller ? FuncName(caller).c_str() : "-");
        if (i < 12) {
            for (const auto& r : g_counts.regs[b])
                Put("G	%.0f	%08lX	%08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX", t, b, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
        }
        if (i < 20 && !g_dumped.count(b)) {
            g_dumped.insert(b);
            BYTE code[64];
            if (ReadCode(b - 16, code)) {
                char hex[140];
                for (int k = 0; k < 64; ++k) sprintf_s(hex + k * 2, 3, "%02X", code[k]);
                Put("Y	%.0f	%08lX	%s	%lX	%s", t, b - 16, m ? m->name : "?", m ? b - 16 - m->lo : 0, hex);
            }
        }
    }
}

void EmitMinute() {
    const Minute m = g_minute;
    InterlockedExchange(&g_minute.pending, 0);
    const double t = Now();
    const double wall = m.secs > 0 ? m.secs : 60.0;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    ++g_minuteNo;
    FILETIME c, e, k, u;
    unsigned long long mainCpu = 0, selfCpu = 0;
    if (GetThreadTimes(g_main, &c, &e, &k, &u)) mainCpu = FtU(k) + FtU(u);
    if (GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u)) selfCpu = FtU(k) + FtU(u);
    const double mainPct = (mainCpu - g_mainCpuPrev) / 1e5 / wall;   // 100 ns units -> percent of wall time
    const double stoppedPct = static_cast<double>(g_stopped) / g_freq.QuadPart / wall * 100.0;   // what the game thread loses
    const double samplerCpuPct = (selfCpu - g_selfCpuPrev) / 1e5 / wall;                      // the sampler thread's own CPU (another core)
    g_mainCpuPrev = mainCpu;
    g_selfCpuPrev = selfCpu;
    Put("M\t%.0f\t%u\t%.2f\t%.1f\t%.1f\t%.1f\t%.1f\t%u\t%.3f\t%d\t%.3f\t%.2f", t, m.frames, m.mean, m.low, m.worst, mainPct, 100.0 - mainPct, g_counts.samples, stoppedPct, m.state, samplerCpuPct, wall);
    g_stopped = 0;
    for (int i = 0; i < 5; ++i)
        if (g_counts.cls[i]) Put("C	%.0f	%u	%s", t, g_counts.cls[i], kClsName[i]);
    TopN("S", g_counts.mod, 10, t, true);
    TopN("F", g_counts.self, 30, t, false);
    TopN("I", g_counts.incl, 30, t, false);
    EmitHot(t);
    g_counts = Counts();
    Put("W	%.0f	sim=%u	skrit_tables=%d	dormant_released_gos=%u", t, m.sim, m.tables, m.released);
    EmitThreads(t, wall);
    std::string line;
    char buf[64];
    for (int i = 0; i < cN; ++i) {
        const LONG v = g_ctr[i];
        if (i < cCreateTex) sprintf_s(buf, "\t%s=%.2f", kCtrName[i], m.frames ? static_cast<double>(v - g_ctrPrev[i]) / m.frames : 0.0);
        else sprintf_s(buf, "\t%s=%ld", kCtrName[i], v - g_ctrPrev[i]);   // creates, frees, resets: minute totals
        line += buf;
        g_ctrPrev[i] = v;
    }
    Put("D\t%.0f%s", t, line.c_str());
    {
        struct L {
            unsigned n = 0;
            unsigned long long b = 0;
        };
        std::unordered_map<std::string, L> live;
        EnterCriticalSection(&g_objLock);
        for (auto& kv : g_objs) {
            char key[80];
            sprintf_s(key, "%s\t%s\t%s", kv.second.kind == 0 ? "texture" : kv.second.kind == 1 ? "vb" : "ib", PoolName(kv.second.pool), kv.second.kind == 0 ? FmtName(kv.second.fmt) : "-");
            L& l = live[key];
            ++l.n;
            l.b += kv.second.bytes;
        }
        LeaveCriticalSection(&g_objLock);
        for (auto& kv : live) Put("L\t%.0f\t%s\t%u\t%llu", t, kv.first.c_str(), kv.second.n, kv.second.b);
    }
    unsigned entries = 0;
    unsigned long long lookups = 0, misses = 0;
    bool ttf = false;
    TtfCacheStats(&entries, &lookups, &misses, &ttf);
    if (ttf) {
        double hitNs, missUs;
        unsigned long long idxHits, rebuilds;
        TtfCacheTiming(&hitNs, &missUs, &idxHits, &rebuilds);
        Put("X\t%.0f\t%u\t%llu\t%llu\t%.0f\t%.1f\t%llu\t%llu", t, entries, lookups - g_lookups0, misses - g_misses0, hitNs, missUs, rebuilds, TtfCacheEvicted());
        g_lookups0 = lookups;
        g_misses0 = misses;
    }
    RefreshModules();
    MemoryWalk(t);
    if (g_allocs && g_atab && (g_minuteNo == 1 || g_minuteNo % g_allocEvery == 0)) AllocTop(t);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
}

DWORD WINAPI Sampler(LPVOID) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);   // runs ~0.1% of the time; high only so that a suspended game thread is resumed at once
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x2 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    LARGE_INTEGER due;
    due.QuadPart = -100000;   // 10 ms
    SetWaitableTimer(timer, &due, 10, nullptr, nullptr, FALSE);
    static Raw raw;
    while (!g_quit) {
        WaitForSingleObject(timer, 100);
        if (!g_main) continue;
        if (CaptureStack(g_main, &raw, &g_stopped)) ClassifySample(raw, &g_counts);
        if (g_minute.pending) EmitMinute();
    }
    return 0;
}

// ------------------------------------------------------------------------------------------------------------------------------
// frame callback: hooks, marks, header, fault injection
bool g_headerDone;
int g_lastState = -2;
unsigned g_frameNo, g_zones;
int (*g_worldStateFn)();

#ifdef DS2_PROFILE_FAULT
#pragma optimize("", off)
__declspec(noinline) void ProfFaultLeak() {   // a deliberate leak of 1 MB per zone change (test builds only)
    if (g_HeapAlloc) {
        void* p = HookHeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 1u << 20);
        if (p) std::memset(p, 1, 1u << 20);
    }
}
__declspec(noinline) void ProfFaultSleep() { Sleep(2); }   // a deliberate stall in one function (test builds only)
#pragma optimize("", on)
#endif

#ifdef DS2_PROFILE_FAULT_LOOP
// Test build only (DS2_CL_EXTRA=/DDS2_PROFILE_FAULT_LOOP): a growing global array and a growing linked list, each scanned every frame, with no allocation
// at the loop site (the array is static, the nodes come from a static pool). Growth per minute: 40,000 array elements, 15,000 list nodes.
constexpr unsigned kFaultArrMax = 6u << 20, kFaultPool = 2u << 20, kFaultArrStep = 40000, kFaultListStep = 15000;
unsigned g_faultArr[kFaultArrMax];
unsigned g_faultArrLen;
struct FNode {
    unsigned v;
    FNode* next;
};
FNode g_faultNodes[kFaultPool];
FNode* g_faultHead;
unsigned g_faultNodeCount;
volatile unsigned g_faultSink;
#pragma optimize("", off)
__declspec(noinline) void ProfFaultArrayScan() {
    unsigned s = 0;
    for (unsigned i = 0; i < g_faultArrLen; ++i) s = s * 3 + g_faultArr[i];
    g_faultSink = s;
}
__declspec(noinline) void ProfFaultListScan() {
    unsigned s = 0;
    for (FNode* n = g_faultHead; n; n = n->next) s += n->v;
    g_faultSink = s;
}
#pragma optimize("", on)
void FaultGrow() {   // once a minute, on the game thread
    for (unsigned i = 0; i < kFaultArrStep && g_faultArrLen < kFaultArrMax; ++i, ++g_faultArrLen) g_faultArr[g_faultArrLen] = g_faultArrLen;
    for (unsigned i = 0; i < kFaultListStep && g_faultNodeCount < kFaultPool; ++i, ++g_faultNodeCount) {
        g_faultNodes[g_faultNodeCount] = {g_faultNodeCount, g_faultHead};
        g_faultHead = &g_faultNodes[g_faultNodeCount];
    }
}
#endif

void HeaderLine(const char* k, const char* fmt, ...) {
    char v[300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(v, sizeof(v), fmt, ap);
    va_end(ap);
    Put("H\t%s\t%s", k, v);
}

bool ModuleVersion(HMODULE mod, char* out, size_t n) {   // the file version from the version resource
    out[0] = 0;
    HRSRC r = FindResourceW(mod, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(16));
    if (!r) return false;
    const BYTE* p = static_cast<const BYTE*>(LockResource(LoadResource(mod, r)));
    const DWORD sz = SizeofResource(mod, r);
    for (DWORD i = 0; p && i + 20 < sz; i += 4)
        if (*reinterpret_cast<const DWORD*>(p + i) == 0xFEEF04BD) {
            const DWORD ms = *reinterpret_cast<const DWORD*>(p + i + 8), ls = *reinterpret_cast<const DWORD*>(p + i + 12);
            sprintf_s(out, n, "%u.%u.%u.%u", ms >> 16, ms & 0xFFFF, ls >> 16, ls & 0xFFFF);
            return true;
        }
    return false;
}

void WriteHeader(IDirect3DDevice9* dev) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const IMAGE_NT_HEADERS32* nt = ds2::ExeHeaders();
    HeaderLine("format", "ds2 profile 1");
    HeaderLine("exe", "%s PE timestamp %08lX, Large Address Aware %s, user address space ends at %p",
               ds2::ExeKind() == ds2::Exe::BrokenWorld ? "Broken World" : ds2::ExeKind() == ds2::Exe::Steam23 ? "Steam v2.3" : "unknown", nt->FileHeader.TimeDateStamp,
               (nt->FileHeader.Characteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE) ? "yes" : "no", si.lpMaximumApplicationAddress);
    std::vector<Mod> plugins;
    EnterCriticalSection(&g_modLock);
    for (const Mod& m : g_mods)
        if (m.cat == kPlugin) plugins.push_back(m);
    LeaveCriticalSection(&g_modLock);
    for (const Mod& m : plugins) {
        char ver[40];
        ModuleVersion(reinterpret_cast<HMODULE>(m.lo), ver, sizeof(ver));
        HeaderLine("plugin", "%s %s", m.name, ver);
    }
    HeaderLine("cpus", "%lu logical", si.dwNumberOfProcessors);
    using RtlGetVersion_t = LONG(WINAPI*)(OSVERSIONINFOW*);
    if (auto rv = reinterpret_cast<RtlGetVersion_t>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion"))) {
        OSVERSIONINFOW v = {sizeof(v)};
        rv(&v);
        HeaderLine("windows", "%lu.%lu build %lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    }
    IDirect3D9* d3d = nullptr;
    if (dev && SUCCEEDED(dev->GetDirect3D(&d3d)) && d3d) {
        D3DDEVICE_CREATION_PARAMETERS cp;
        D3DADAPTER_IDENTIFIER9 id;
        if (SUCCEEDED(dev->GetCreationParameters(&cp)) && SUCCEEDED(d3d->GetAdapterIdentifier(cp.AdapterOrdinal, 0, &id))) {
            HeaderLine("gpu", "%s (vendor %04lX device %04lX)", id.Description, id.VendorId, id.DeviceId);
            HeaderLine("driver", "%s %u.%u.%u.%u", id.Driver, HIWORD(id.DriverVersion.HighPart), LOWORD(id.DriverVersion.HighPart), HIWORD(id.DriverVersion.LowPart),
                       LOWORD(id.DriverVersion.LowPart));
        }
        d3d->Release();
    }
    IDirect3DSurface9* bb = nullptr;
    if (dev && SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb) {
        D3DSURFACE_DESC d;
        if (SUCCEEDED(bb->GetDesc(&d))) HeaderLine("backbuffer", "%ux%u format %u multisample %d", d.Width, d.Height, d.Format, static_cast<int>(d.MultiSampleType));
        bb->Release();
    }
    HeaderLine("allocs", "%s", g_allocs ? (g_atab ? "call sites tracked" : "off (table not allocated)") : "off");
    Put("K\t0\tstart");
}

void OnFrameProf(IDirect3DDevice9* dev) {
    InstallDeviceHooks(dev);
#ifdef DS2_PROFILE_FAULT_LOOP
    if (g_lastState == 29) {
        ProfFaultArrayScan();
        ProfFaultListScan();
    }
#endif
    if (!g_headerDone) {
        g_headerDone = true;
        QueryPerformanceCounter(&g_t0);
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_main, THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0);
        RefreshModules();
        WriteHeader(dev);
    }
    if ((++g_frameNo & 7) == 0 && g_worldStateFn) {
        const int s = g_worldStateFn();
        if (s != g_lastState) {
            const int prev = g_lastState;
            g_lastState = s;
            Put("K	%.1f	state %d", Now(), s);
            if (s == 19) {   // eWorldState teleport: a zone change
                ++g_zones;
                Put("K	%.1f	zone %u", Now(), g_zones);
            } else if (s == 29 && prev != 22 && prev != 30 && prev != 31) {
                Put("K	%.1f	world load", Now());
            } else if (s == 5 || s == 21) {
                Put("K	%.1f	menu", Now());
            }
        }
    }
#ifdef DS2_PROFILE_FAULT
    if (g_lastState == 29 && (g_frameNo & 3) == 0) ProfFaultSleep();
#endif
}

}  // namespace

// Called by sessionlog.cpp on the main thread at every minute boundary (also when the session line itself is off).
void ProfMinute(double secs, unsigned frames, double mean, double low, double worst, int state) {
    if (!g_on || g_minute.pending) return;
#ifdef DS2_PROFILE_FAULT
    ProfFaultLeak();   // test build: the Broken World harness cannot change zones, so the leak is made once a minute instead
#endif
#ifdef DS2_PROFILE_FAULT_LOOP
    FaultGrow();
#endif
    g_minute.secs = secs;
    g_minute.frames = frames;
    g_minute.mean = mean;
    g_minute.low = low;
    g_minute.worst = worst;
    g_minute.state = state;
    g_minute.sim = g_simCount ? ReadSim() : 0;
    g_minute.tables = g_tableCount ? ReadTables() : -1;
    g_minute.released = DormantReleasedGos();
    InterlockedExchange(&g_minute.pending, 1);
}

void ProfSetStateReader(int (*fn)()) { g_worldStateFn = fn; }

void InstallProfiler(const ds2::Ini& ini, ds2::Exe exe) {
    if (!ini.Bool("Fixes", "Profile", false)) return;
    g_allocs = ini.Bool("Fixes", "ProfileAllocs", true);
    {
        char e[16];
        if (GetEnvironmentVariableA("DS2_PROFILE_CORE_MASK", e, sizeof(e))) g_coreMask = atoi(e);   // debug: which engine allocator hooks (1 allocate, 2 free, 4 reallocate)
    }
    const int mb = ini.Int("Fixes", "ProfileMaxMB", 20);
    g_outCap = static_cast<unsigned long long>(mb < 1 ? 1 : mb > 200 ? 200 : mb) << 20;
    QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&g_t0);
    InitializeCriticalSection(&g_outLock);
    InitializeCriticalSection(&g_modLock);
    InitializeCriticalSection(&g_objLock);
    const std::string logPath = ds2::log().path();
    const size_t slash = logPath.rfind('\\');
    if (slash == std::string::npos) return;
    const std::string path = logPath.substr(0, slash + 1) + (exe == ds2::Exe::BrokenWorld ? "DS2Revival.bw.profile.csv" : "DS2Revival.profile.csv");
    const std::string prev = path.substr(0, path.size() - 4) + ".1.csv";
    DeleteFileA(prev.c_str());
    MoveFileA(path.c_str(), prev.c_str());
    g_out = CreateFileA(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_out == INVALID_HANDLE_VALUE) {
        ds2::log().Write("profile: cannot create the profile file");
        return;
    }
    const DWORD base = reinterpret_cast<DWORD>(GetModuleHandleA(nullptr));
    g_exeLo = base;
    g_exeHi = base + ds2::ExeHeaders()->OptionalHeader.SizeOfImage;
    LoadExports();
    RefreshModules();
    if (g_allocs) InstallAllocTracking(exe);
    {
        const HMODULE xe = GetModuleHandleA(nullptr);
        g_timeSingleton = reinterpret_cast<Singleton_t>(GetProcAddress(xe, "?FUBI_GetClassSingleton@WorldTime@@CAPAV1@XZ"));
        g_simCount = reinterpret_cast<SimCount_t>(GetProcAddress(xe, "?GetSimCount@WorldTime@@QBEIXZ"));
        g_tableCount = reinterpret_cast<TableCount_t>(GetProcAddress(xe, "?GetTableCount@TableManager@Skrit@@SAHXZ"));
        if (!g_timeSingleton) g_simCount = nullptr;
    }
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Fixes");
    if (!hub) {
        ds2::log().Write("SKIP profile: no usable d3d hub");
        return;
    }
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes profiler";
    cb.priority = 800;
    cb.Frame = OnFrameProf;
    if (!(hub->Register(&cb) & ds2::d3dhub::kHavePresent)) {
        ds2::log().Write("SKIP profile: the Present hook is not available");
        return;
    }
    g_on = true;
#ifdef DS2_PROFILE_FAULT
    ProfRegisterSymbol(reinterpret_cast<void*>(&ProfFaultLeak), "ProfFaultLeak");
    ProfRegisterSymbol(reinterpret_cast<void*>(&ProfFaultSleep), "ProfFaultSleep");
    ds2::log().Write("profile: TEST BUILD with injected faults (1 MB leak per zone change, a sleep in ProfFaultSleep)");
#endif
#ifdef DS2_PROFILE_FAULT_LOOP
    ProfRegisterSymbol(reinterpret_cast<void*>(&ProfFaultArrayScan), "ProfFaultArrayScan");
    ProfRegisterSymbol(reinterpret_cast<void*>(&ProfFaultListScan), "ProfFaultListScan");
    ds2::log().Write("profile: TEST BUILD with a growing array (+40000 a minute) and a growing linked list (+15000 a minute), both scanned every frame");
#endif
    CreateThread(nullptr, 0, Sampler, nullptr, 0, nullptr);
    ds2::log().Write("profile: on, writing %s (cap %d MB, allocation call sites %s)", "the profile file next to the log", static_cast<int>(g_outCap >> 20), g_allocs ? "tracked" : "off");
}
