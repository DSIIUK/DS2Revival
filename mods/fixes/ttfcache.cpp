// DS2Fixes: the TrueType string cache of a localised game (Language.dll with a code page other than 1252: Polish, Russian,
// Czech, Hungarian, Japanese, Korean, Chinese...). English and the 1252 languages draw with bitmap fonts and never touch this.
//
// What goes wrong (docs/analysis/localisation-perf.md, measured with the ds2dev ttfstat/ttftop probe): the game draws a string by
// looking it up in a per-font list of already rendered strings (Steam 0x528af0, Broken World 0x5403a0); on a miss it renders every
// glyph with GetGlyphOutlineW into a GDI bitmap, creates two D3D textures and fills them texel by texel. The list entry is freed
// (textures included) the moment any widget releases the string (0x5281c0 / 0x53fa70), and a release does not look at whether
// another widget shows the same string: the entry has a reference count of one, whoever draws it. The text widget's SetText
// (0x74c2c0 / 0x760cd0) releases the old text on every change, and the loot-label list re-assigns its label widgets to different
// items every frame as the camera and the distance order change. With a few dozen item labels on the screen the game therefore throws away
// and re-renders thousands of strings a second (81,000 renders and frees in 50 seconds with 120 items on the ground, the cache holding
// 20 entries all along), each costing a GDI render, two CreateTexture calls and a texel loop.
//
// The fix: a string that nobody holds any more is not freed at once but kept for [Fixes] TextCacheKeepSeconds (default 15). A release
// of the last reference marks the entry "pending"; a lookup of the same text before the time is up cancels that (the entry is simply
// still there: a hit), and a sweep every quarter of a second frees what stayed pending too long or beyond a cap, through the game's
// own release function. Nothing else about the list changes: same entries, same textures, same drawing.
// The second cost in the same path is measuring: every label measures its text each frame (centering, collision with the other labels),
// and each measure of a TrueType string takes a device context (GetDC, SelectObject, ReleaseDC) and walks the glyph map: 16 microseconds,
// a fifth of the frame time with a hundred labels. The result for a given font and text never changes, so it is remembered
// ([Fixes] TextMeasureCache, default on).
// [Fixes] TextCacheKeep = 1 (default) | 0 off.
#include "../common/plugin.h"
#include <algorithm>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <cstring>

namespace {

using Lookup_t = int(__thiscall*)(void*, void**, int, int);
using Release_t = int(__thiscall*)(void*, const wchar_t*);
using Clear_t = int(__fastcall*)(void*);
using Measure_t = int(__thiscall*)(void*, const char*, int*, int*);
Lookup_t g_Lookup;
Release_t g_Release;
Clear_t g_Clear;
Measure_t g_Measure;
std::unordered_map<std::string, std::pair<int, int>> g_measureMemo;   // font pointer (4 bytes) + the narrow text -> width, height
unsigned long long g_measureHits;
bool g_keepOn = true, g_memoOn = true;   // runtime switches (DS2Fixes_TtfFix, used by the test harness for A/B runs in one session)
DWORD g_keepMs = 15000;
size_t g_maxPending = 600;
DWORD g_lastSweep;
unsigned long long g_kept, g_resurrected, g_freedLate;

struct Pending { void* font; DWORD tick; };
std::unordered_map<std::wstring, Pending> g_pending;   // key: the font pointer as two wchar_t, then the text

constexpr DWORD kBegin = 0xc2c, kEnd = 0xc30, kStride = 0x18, kRefs = 0x14;   // Font: vector of cached strings

bool Len(const wchar_t* s, int* n) {   // length of a game string (the count sits in the header before the characters)
    __try {
        const int v = reinterpret_cast<const int*>(s)[-3];
        if (v < 0 || v > 4096) return false;
        *n = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// The entry of `text` in the font's list, or nullptr.
BYTE* Find(void* font, const wchar_t* text, int len) {
    __try {
        BYTE* b = *reinterpret_cast<BYTE**>(static_cast<BYTE*>(font) + kBegin);
        BYTE* e = *reinterpret_cast<BYTE**>(static_cast<BYTE*>(font) + kEnd);
        if (e < b || (e - b) > 0x1000000) return nullptr;
        for (BYTE* p = b; p != e; p += kStride) {
            const wchar_t* k = *reinterpret_cast<const wchar_t**>(p);
            if (k && reinterpret_cast<const int*>(k)[-3] == len && std::wmemcmp(k, text, len) == 0) return p;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return nullptr;
}

std::wstring MakeKey(void* font, const wchar_t* text, int len) {
    std::wstring k;
    k.reserve(len + 2);
    k.push_back(static_cast<wchar_t>(reinterpret_cast<DWORD>(font) >> 16));
    k.push_back(static_cast<wchar_t>(reinterpret_cast<DWORD>(font) & 0xffff));
    k.append(text, len);
    return k;
}

// Free the (pending) entry through the game's own release: its count is set to one, and the key string it is called with gets one
// extra owner, because the release consumes its argument (and the erase then drops the entry's own).
void FreeNow(void* font, const std::wstring& key) {
    const wchar_t* text = key.c_str() + 2;
    const int len = static_cast<int>(key.size()) - 2;
    BYTE* e = Find(font, text, len);
    if (!e) return;
    __try {
        wchar_t* k = *reinterpret_cast<wchar_t**>(e);
        int* refs = reinterpret_cast<int*>(k) - 1;
        if (*refs != 0xffff) InterlockedIncrement(reinterpret_cast<volatile LONG*>(refs));
        *reinterpret_cast<int*>(e + kRefs) = 1;
        ++g_freedLate;
        g_Release(font, k);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void Sweep() {
    const DWORD now = GetTickCount();
    if (now - g_lastSweep < 250) return;
    g_lastSweep = now;
    std::vector<std::pair<void*, std::wstring>> due;
    for (auto& kv : g_pending)
        if (now - kv.second.tick > g_keepMs) due.emplace_back(kv.second.font, kv.first);
    if (g_pending.size() - due.size() > g_maxPending) {   // beyond the cap: the oldest of the rest too
        std::vector<std::pair<DWORD, const std::wstring*>> rest;
        for (auto& kv : g_pending)
            if (now - kv.second.tick <= g_keepMs) rest.emplace_back(now - kv.second.tick, &kv.first);
        std::sort(rest.begin(), rest.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (size_t i = 0; i < rest.size() && g_pending.size() - due.size() > g_maxPending; ++i)
            due.emplace_back(g_pending[*rest[i].second].font, *rest[i].second);
    }
    for (auto& d : due) {
        g_pending.erase(d.second);
        FreeNow(d.first, d.second);
    }
}

void FlushPending() {   // everything pending is freed at once (the fix was switched off)
    std::vector<std::pair<void*, std::wstring>> all;
    for (auto& kv : g_pending) all.emplace_back(kv.second.font, kv.first);
    g_pending.clear();
    for (auto& a : all) FreeNow(a.first, a.second);
}

int __fastcall HookLookup(void* font, void*, void** key, int x, int y) {
    if (!g_pending.empty()) {
        if (!g_keepOn) FlushPending();
        int len;
        if (key && *key && Len(static_cast<const wchar_t*>(*key), &len) && g_pending.erase(MakeKey(font, static_cast<const wchar_t*>(*key), len))) ++g_resurrected;
        Sweep();
    }
    return g_Lookup(font, key, x, y);
}

int __fastcall HookRelease(void* font, void*, const wchar_t* text) {
    int len;
    if (g_keepOn && text && Len(text, &len) && len > 0) {
        BYTE* e = Find(font, text, len);
        if (e && *reinterpret_cast<int*>(e + kRefs) == 1) {   // the last holder lets go: keep it for a while instead of freeing it
            *reinterpret_cast<int*>(e + kRefs) = 2;           // the game's own decrement below brings it back to one
            g_pending[MakeKey(font, text, len)] = Pending{font, GetTickCount()};
            ++g_kept;
        }
    }
    return g_Release(font, text);
}

int __fastcall HookMeasure(void* font, void*, const char* text, int* w, int* h) {
    if (!g_memoOn || !text || !*text || !w || !h || !*reinterpret_cast<void* const*>(static_cast<BYTE*>(font) + 0xc24)) return g_Measure(font, text, w, h);   // bitmap fonts: untouched
    std::string key(reinterpret_cast<const char*>(&font), 4);
    key += text;
    auto it = g_measureMemo.find(key);
    if (it != g_measureMemo.end()) {
        *w = it->second.first;
        *h = it->second.second;
        ++g_measureHits;
        return 1;
    }
    const int r = g_Measure(font, text, w, h);
    if (g_measureMemo.size() > 20000) g_measureMemo.clear();
    g_measureMemo[key] = std::make_pair(*w, *h);
    return r;
}

int __fastcall HookClear(void* font) {   // the Font is being destroyed: forget what is pending for it
    g_measureMemo.clear();
    for (auto it = g_pending.begin(); it != g_pending.end();)
        it = (it->second.font == font) ? g_pending.erase(it) : std::next(it);
    return g_Clear(font);
}

}  // namespace

void InstallTtfCache(const ds2::Ini& ini, ds2::Exe exe) {
    const bool keep = ini.Bool("Fixes", "TextCacheKeep", true), memo = ini.Bool("Fixes", "TextMeasureCache", true);
    if (!keep && !memo) return;
    const int secs = ini.Int("Fixes", "TextCacheKeepSeconds", 15);
    g_keepMs = static_cast<DWORD>((secs < 1 ? 1 : secs > 600 ? 600 : secs) * 1000);
    const bool steam = exe == ds2::Exe::Steam23;
    static const BYTE lk[9] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x98, 0x00, 0x00, 0x00};   // lookup: push ebp; mov ebp,esp; sub esp,98h
    static const BYTE rl[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x14};                   // release: ...; sub esp,14h
    static const BYTE cl[10] = {0x55, 0x8B, 0xEC, 0x51, 0x8B, 0x81, 0x30, 0x0C, 0x00, 0x00};   // clear all: ...; mov eax,[ecx+0xc30]
    static const BYTE ms[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x14};                   // measure: ...; sub esp,14h
    if (memo) g_Measure = static_cast<Measure_t>(ds2::DetourOrChain(steam ? 0x526c30 : 0x53e4e0, ms, sizeof(ms), reinterpret_cast<void*>(HookMeasure), "TrueType string measure (memo)"));
    if (!keep) return;
    g_Clear = static_cast<Clear_t>(ds2::DetourOrChain(steam ? 0x528360 : 0x53fc10, cl, sizeof(cl), reinterpret_cast<void*>(HookClear), "TrueType string cache clear (keep fix)"));
    g_Release = static_cast<Release_t>(ds2::DetourOrChain(steam ? 0x5281c0 : 0x53fa70, rl, sizeof(rl), reinterpret_cast<void*>(HookRelease), "TrueType string release (keep fix)"));
    g_Lookup = static_cast<Lookup_t>(ds2::DetourOrChain(steam ? 0x528af0 : 0x5403a0, lk, sizeof(lk), reinterpret_cast<void*>(HookLookup), "TrueType string lookup (keep fix)"));
    if (!g_Lookup || !g_Release || !g_Clear)
        ds2::log().Write("TextCacheKeep: a hook did not install (lookup %p release %p clear %p): the fix is partial", g_Lookup, g_Release, g_Clear);
}

// For the log at exit / the harness: what the fix did.
unsigned long long TtfCacheKept() { return g_kept; }

// Test harness switch (ds2dev "ttffix KEEP MEMO"): both fixes on or off at run time, so one game session can alternate.
extern "C" __declspec(dllexport) void __stdcall DS2Fixes_TtfFix(int keep, int memo) {
    g_keepOn = keep != 0;
    g_memoOn = memo != 0;
    if (!g_memoOn) g_measureMemo.clear();
}
