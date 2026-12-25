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
// The third cost is the advance of a single character (Steam 0x527260, Broken World 0x53eb10): a text box that lays out its text (word wrap,
// size to the text) asks it for every character, and the TrueType version takes a device context for each one (GetDC, SelectObject,
// CreateCompatibleDC, GetTextMetrics, DeleteDC, ReleaseDC: 25 microseconds). The rollover box that the game shows at the top of the screen
// while the cursor is on a hero or an enemy does this every frame for all of its characters (about 100 a frame), which was the whole of the
// frame-rate loss Bati reported when the highlight appeared (docs/analysis/hover-perf.md). The answer for a font and a character pair is
// remembered too (same switch, [Fixes] TextMeasureCache).
// [Fixes] TextCacheKeep = 1 (default) | 0 off.
#include "../common/plugin.h"
#include <algorithm>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <cstring>
#include <cstdio>

namespace {

using Lookup_t = int(__thiscall*)(void*, void**, int, int);
using Release_t = int(__thiscall*)(void*, const wchar_t*);
using Clear_t = int(__fastcall*)(void*);
using Measure_t = int(__thiscall*)(void*, const char*, int*, int*);
Lookup_t g_Lookup;
Release_t g_Release;
Clear_t g_Clear;
Measure_t g_Measure;
using CharAdv_t = int(__thiscall*)(void*, int, int);
CharAdv_t g_CharAdv;
bool g_advOn = true;   // runtime switch (DS2Fixes_TtfAdv)
std::unordered_map<std::string, std::pair<int, int>> g_measureMemo;   // font pointer (4 bytes) + the narrow text -> width, height
unsigned long long g_measureHits;
bool g_keepOn = true, g_memoOn = true;   // runtime switches (DS2Fixes_TtfFix, used by the test harness for A/B runs in one session)
DWORD g_keepMs = 15000;
size_t g_maxPending = 600;
DWORD g_lastSweep;
unsigned long long g_kept, g_resurrected, g_freedLate;
unsigned long long g_lookups, g_misses;   // for the session log: lookups of rendered strings, and those that added an entry
void* g_fonts[16];                        // fonts seen by the lookup (the session log counts their entries)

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

// The entry of `text` in the font's list (linear scan), or nullptr.
BYTE* FindLinear(void* font, const wchar_t* text, int len) {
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

// ---- hash index over the game's string list (TextIndex) ----------------------------------------------------------------------------------
// The game finds a string by scanning the Font's list from the start, comparing every entry (0x528af0 / 0x5403a0), so a lookup costs time proportional to the
// number of cached strings (measured in Polish Broken World: 1.7 us at 311 entries, 10-14 us at 1138, eight lookups per frame; docs/analysis/session-profiler.md).
// The list itself is left alone. For every font we keep a map from the text to the entry's address, plus when the string was first and last looked up and how
// often. A hit is answered by the game's own lookup, but with the list narrowed to that one entry for the duration of the call (the hit path only copies the entry
// found; it does not look at the list again), so the cost no longer depends on the length. A miss runs on the full list, as before (the game appends there).
// The index is kept in step: an append is added incrementally, anything else that changed the list (a release that removed an entry, a clear) marks the font
// dirty and the index is rebuilt at the next lookup; every candidate is verified against the entry's own key before it is used, and a failed check rebuilds.
struct EntInfo {
    BYTE* e;
    DWORD first, last;
    unsigned uses;
};
struct FontIdx {
    BYTE* b = nullptr;
    BYTE* e = nullptr;
    bool dirty = true;
    std::unordered_map<std::wstring, EntInfo> m;
};
std::unordered_map<void*, FontIdx> g_idx;
bool g_indexOn = true;
unsigned long long g_idxHits, g_idxRebuilds, g_hitTicks, g_hitCalls, g_missTicks, g_missCalls;
LARGE_INTEGER g_qpf;

bool EntryKey(BYTE* p, const wchar_t** key, int* len) {
    __try {
        const wchar_t* k = *reinterpret_cast<const wchar_t**>(p);
        if (!k) return false;
        const int n = reinterpret_cast<const int*>(k)[-3];
        if (n < 0 || n > 4096) return false;
        *key = k;
        *len = n;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool ListBounds(void* font, BYTE** b, BYTE** e) {
    *b = *reinterpret_cast<BYTE**>(static_cast<BYTE*>(font) + kBegin);
    *e = *reinterpret_cast<BYTE**>(static_cast<BYTE*>(font) + kEnd);
    return *e >= *b && (*e - *b) < 0x1000000 && ((*e - *b) % kStride) == 0;
}

void IdxRebuild(void* font, FontIdx& fi) {
    std::unordered_map<std::wstring, EntInfo> old;
    old.swap(fi.m);
    BYTE *b, *e;
    fi.dirty = false;
    fi.b = fi.e = nullptr;
    if (!ListBounds(font, &b, &e)) return;
    const DWORD now = GetTickCount();
    fi.m.reserve(static_cast<size_t>((e - b) / kStride) * 2 + 16);
    for (BYTE* p = b; p != e; p += kStride) {
        const wchar_t* k;
        int n;
        if (!EntryKey(p, &k, &n)) continue;
        EntInfo ei{p, now, now, 0};
        std::wstring key(k, n);
        auto it = old.find(key);
        if (it != old.end()) ei = EntInfo{p, it->second.first, it->second.last, it->second.uses};
        fi.m[std::move(key)] = ei;
    }
    fi.b = b;
    fi.e = e;
    ++g_idxRebuilds;
}

void IdxSync(void* font, FontIdx& fi) {
    BYTE *b, *e;
    if (!ListBounds(font, &b, &e)) {
        fi.dirty = true;
        return;
    }
    if (!fi.dirty && b == fi.b && e == fi.e) return;
    if (!fi.dirty && b == fi.b && e == fi.e + kStride) {   // one entry appended (a miss): add it
        const wchar_t* k;
        int n;
        if (EntryKey(e - kStride, &k, &n)) {
            const DWORD now = GetTickCount();
            fi.m[std::wstring(k, n)] = EntInfo{e - kStride, now, now, 0};
            fi.e = e;
            return;
        }
    }
    IdxRebuild(font, fi);
}

// The entry for `text` from the index (verified against the entry's key), or nullptr.
EntInfo* IdxFind(void* font, FontIdx& fi, const wchar_t* text, int len) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        IdxSync(font, fi);
        auto it = fi.m.find(std::wstring(text, len));
        if (it == fi.m.end()) return nullptr;
        const wchar_t* k;
        int n;
        if (EntryKey(it->second.e, &k, &n) && n == len && std::wmemcmp(k, text, len) == 0 && it->second.e >= fi.b && it->second.e < fi.e) return &it->second;
        fi.dirty = true;   // stale: rebuild and look again
    }
    return nullptr;
}

// The game's own lookup with the list narrowed to one entry (a hit never reads the list again; the original begin/end are put back in any case).
int CallNarrow(void* font, BYTE* ent, void** key, int x, int y) {
    BYTE* const f = static_cast<BYTE*>(font);
    BYTE* const b = *reinterpret_cast<BYTE**>(f + kBegin);
    BYTE* const e = *reinterpret_cast<BYTE**>(f + kEnd);
    int r = 0;
    __try {
        *reinterpret_cast<BYTE**>(f + kBegin) = ent;
        *reinterpret_cast<BYTE**>(f + kEnd) = ent + kStride;
        r = g_Lookup(font, key, x, y);
    } __finally {
        *reinterpret_cast<BYTE**>(f + kBegin) = b;
        *reinterpret_cast<BYTE**>(f + kEnd) = e;
    }
    return r;
}

// The entry of `text`: through the index when it is on.
BYTE* Find(void* font, const wchar_t* text, int len) {
    if (!g_indexOn) return FindLinear(font, text, len);
    EntInfo* ei = IdxFind(font, g_idx[font], text, len);
    return ei ? ei->e : nullptr;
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
        g_idx[font].dirty = true;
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

// The list is bounded: a font whose list holds more than g_limit strings loses the ones that have not been looked up for g_idleMs (oldest first, down to
// three quarters of the limit). A string a widget shows is looked up every time it is drawn, so it is never idle; what is freed is freed through the game's
// own release (same textures, same bookkeeping), and anything drawn again later is simply rendered again (a miss, as for a new string). A widget that still
// holds the text and releases it later finds no entry, which the game's release handles (it only drops its own reference).
int g_limit = 400;
DWORD g_idleMs = 120000;
unsigned long long g_evicted;

void Evict() {
    static DWORD lastRun;
    const DWORD now = GetTickCount();
    if (g_limit <= 0 || now - lastRun < 2000) return;
    lastRun = now;
    std::vector<std::pair<void*, std::wstring>> victims;
    for (auto& kv : g_idx) {
        FontIdx& fi = kv.second;
        IdxSync(kv.first, fi);
        if (fi.m.size() <= static_cast<size_t>(g_limit)) continue;
        std::vector<std::pair<DWORD, const std::wstring*>> cand;
        for (auto& e : fi.m)
            if (now - e.second.last >= g_idleMs) cand.emplace_back(now - e.second.last, &e.first);
        std::sort(cand.begin(), cand.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        const size_t excess = fi.m.size() - static_cast<size_t>(g_limit) * 3 / 4;
        for (size_t i = 0; i < cand.size() && i < excess; ++i) victims.emplace_back(kv.first, MakeKey(kv.first, cand[i].second->c_str(), static_cast<int>(cand[i].second->size())));
    }
    for (auto& v : victims) {
        g_pending.erase(v.second);
        FreeNow(v.first, v.second);
        ++g_evicted;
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
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    BYTE* const f = static_cast<BYTE*>(font);
    const BYTE* b0 = *reinterpret_cast<BYTE**>(f + kBegin);
    const BYTE* e0 = *reinterpret_cast<BYTE**>(f + kEnd);
    int r;
    bool hit = false;
    int len = 0;
    const wchar_t* text = key ? static_cast<const wchar_t*>(*key) : nullptr;
    if (g_indexOn && text && Len(text, &len) && len > 0) {
        EntInfo* ei = IdxFind(font, g_idx[font], text, len);
        if (ei) {
            ++ei->uses;
            ei->last = GetTickCount();
            hit = true;
            ++g_idxHits;
            r = CallNarrow(font, ei->e, key, x, y);
        } else {
            r = g_Lookup(font, key, x, y);
        }
    } else {
        r = g_Lookup(font, key, x, y);
    }
    QueryPerformanceCounter(&t1);
    ++g_lookups;
    if (static_cast<size_t>(*reinterpret_cast<BYTE**>(f + kEnd) - *reinterpret_cast<BYTE**>(f + kBegin)) > static_cast<size_t>(e0 - b0)) ++g_misses;
    if (hit) {
        g_hitTicks += t1.QuadPart - t0.QuadPart;
        ++g_hitCalls;
    } else {
        g_missTicks += t1.QuadPart - t0.QuadPart;
        ++g_missCalls;
    }
    for (void*& slot : g_fonts) {
        if (slot == font) break;
        if (!slot) { slot = font; break; }
    }
    if (g_indexOn) Evict();
    return r;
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
    BYTE *rb0, *re0, *rb1, *re1;
    ListBounds(font, &rb0, &re0);
    const int r = g_Release(font, text);
    ListBounds(font, &rb1, &re1);
    if (rb0 != rb1 || re0 != re1) g_idx[font].dirty = true;   // an entry was removed
    return r;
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

// Font::GetCharAdvance(char, next char): the answer of a TrueType font depends only on the font and the two characters. The original also fills the
// font's glyph map on its first call for a character (which makes later answers come from the map), so the memo is taken from the SECOND original
// answer of a pair: what it remembers is what the game itself would answer from then on.
struct Adv { int value; int seen; DWORD scale; };
std::unordered_map<void*, std::unordered_map<unsigned long long, Adv>> g_advMemo;
unsigned long long g_advHits;
int __fastcall HookCharAdv(void* font, void*, int ch, int next) {
    if (!g_advOn || !font || !*reinterpret_cast<void* const*>(static_cast<BYTE*>(font) + 0xc24)) return g_CharAdv(font, ch, next);   // bitmap fonts: untouched
    const DWORD scale = *reinterpret_cast<const DWORD*>(static_cast<BYTE*>(font) + 0xcb4);   // the font's size factor (a change drops the entry)
    const unsigned long long key = (static_cast<unsigned long long>(static_cast<DWORD>(ch)) << 32) | static_cast<DWORD>(next);
    auto& m = g_advMemo[font];
    auto it = m.find(key);
    if (it != m.end() && it->second.seen >= 2 && it->second.scale == scale) {
        ++g_advHits;
        return it->second.value;
    }
    const int r = g_CharAdv(font, ch, next);
    if (m.size() > 70000) m.clear();
    Adv& a = m[key];
    if (a.seen == 0 || a.scale != scale) { a.seen = 1; a.scale = scale; } else if (a.value == r) ++a.seen; else a.seen = 1;
    a.value = r;
    return r;
}

int __fastcall HookClear(void* font) {   // the Font is being destroyed: forget what is pending for it
    g_measureMemo.clear();
    g_advMemo.clear();
    g_idx.erase(font);
    for (void*& slot : g_fonts)
        if (slot == font) slot = nullptr;
    for (auto it = g_pending.begin(); it != g_pending.end();)
        it = (it->second.font == font) ? g_pending.erase(it) : std::next(it);
    return g_Clear(font);
}

}  // namespace

// The hooks come in two groups, each put in when a setting first needs it and never taken out: off = the flag makes them pass through.
namespace {

bool g_measureHooked, g_cacheHooked;

bool HookMeasures(ds2::Exe exe) {
    const bool steam = exe == ds2::Exe::Steam23;
    static const BYTE ms[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x14};                   // measure: ...; sub esp,14h
    static const BYTE ca[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x2C};                   // char advance: ...; sub esp,2Ch
    if (!g_measureHooked) {
        g_measureHooked = true;
        g_Measure = static_cast<Measure_t>(ds2::DetourOrChain(steam ? 0x526c30 : 0x53e4e0, ms, sizeof(ms), reinterpret_cast<void*>(HookMeasure), "TrueType string measure (memo)"));
        g_CharAdv = static_cast<CharAdv_t>(ds2::DetourOrChain(steam ? 0x527260 : 0x53eb10, ca, sizeof(ca), reinterpret_cast<void*>(HookCharAdv), "TrueType character advance (memo)"));
    }
    return g_Measure && g_CharAdv;
}

bool HookStringCache(ds2::Exe exe) {
    const bool steam = exe == ds2::Exe::Steam23;
    static const BYTE lk[9] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x98, 0x00, 0x00, 0x00};   // lookup: push ebp; mov ebp,esp; sub esp,98h
    static const BYTE rl[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x14};                   // release: ...; sub esp,14h
    static const BYTE cl[10] = {0x55, 0x8B, 0xEC, 0x51, 0x8B, 0x81, 0x30, 0x0C, 0x00, 0x00};   // clear all: ...; mov eax,[ecx+0xc30]
    if (!g_cacheHooked) {
        g_cacheHooked = true;
        g_Clear = static_cast<Clear_t>(ds2::DetourOrChain(steam ? 0x528360 : 0x53fc10, cl, sizeof(cl), reinterpret_cast<void*>(HookClear), "TrueType string cache clear (keep fix)"));
        g_Release = static_cast<Release_t>(ds2::DetourOrChain(steam ? 0x5281c0 : 0x53fa70, rl, sizeof(rl), reinterpret_cast<void*>(HookRelease), "TrueType string release (keep fix)"));
        g_Lookup = static_cast<Lookup_t>(ds2::DetourOrChain(steam ? 0x528af0 : 0x5403a0, lk, sizeof(lk), reinterpret_cast<void*>(HookLookup), "TrueType string lookup (keep fix)"));
        if (!g_Lookup || !g_Release || !g_Clear)
            ds2::log().Write("TextCacheKeep: a hook did not install (lookup %p release %p clear %p): the fix is partial", g_Lookup, g_Release, g_Clear);
    }
    return g_Lookup && g_Release && g_Clear;
}

}  // namespace

// A setting changed while the game runs (DS2ApplyLiveSetting in fixes.cpp). The three values are read each time the string cache is
// swept or a string is released (g_keepMs in the clear hook, g_limit / g_idleMs in Evict), so a new value is just stored.
int ApplyTtfLive(const char* key, const char* value) {
    const bool keepSecs = !_stricmp(key, "TextCacheKeepSeconds"), limit = !_stricmp(key, "TextListLimit"), idle = !_stricmp(key, "TextListIdleSeconds");
    if (!keepSecs && !limit && !idle) return 0;
    const int n = std::atoi(value);
    if (keepSecs) g_keepMs = static_cast<DWORD>((n < 1 ? 1 : n > 600 ? 600 : n) * 1000);
    else if (limit) g_limit = n;
    else g_idleMs = static_cast<DWORD>(n) * 1000;
    ds2::log().Write("textcache: %s changed live to %d", key, n);
    return 1;
}

// TextCacheKeep / TextMeasureCache / TextIndex switched while the game runs (main thread, which is also the one that draws text).
// 0 = not one of the three.
int ApplyTtfSwitch(ds2::Exe exe, const char* key, bool on) {
    if (!_stricmp(key, "TextMeasureCache")) {
        if (on && !HookMeasures(exe)) return -1;
        g_measureMemo.clear();
        g_advMemo.clear();
        g_memoOn = g_advOn = on;
    } else if (!_stricmp(key, "TextCacheKeep")) {
        if (on && !HookStringCache(exe)) return -1;
        g_keepOn = on;   // off: the next lookup frees what is being kept
    } else if (!_stricmp(key, "TextIndex")) {
        if (on && !HookStringCache(exe)) return -1;
        g_idx.clear();   // the lists changed unseen while it was off
        g_indexOn = on;
    } else {
        return 0;
    }
    return 1;
}

void InstallTtfCache(const ds2::Ini& ini, ds2::Exe exe) {
    const bool keep = ini.Bool("Fixes", "TextCacheKeep", true), memo = ini.Bool("Fixes", "TextMeasureCache", true);
    g_indexOn = ini.Bool("Fixes", "TextIndex", true);
    g_limit = ini.Int("Fixes", "TextListLimit", 400);
    g_idleMs = static_cast<DWORD>(ini.Int("Fixes", "TextListIdleSeconds", 120)) * 1000;
    const int secs = ini.Int("Fixes", "TextCacheKeepSeconds", 15);
    g_keepMs = static_cast<DWORD>((secs < 1 ? 1 : secs > 600 ? 600 : secs) * 1000);
    g_keepOn = keep;
    g_memoOn = g_advOn = memo;
    if (memo) HookMeasures(exe);
    if (keep || g_indexOn) HookStringCache(exe);
}

// For the session log (sessionlog.cpp): entries in the lists of the fonts seen, lookups, lookups that added an entry.
void TtfCacheStats(unsigned* entries, unsigned long long* lookups, unsigned long long* misses, bool* active) {
    *active = g_Lookup != nullptr;
    *lookups = g_lookups;
    *misses = g_misses;
    unsigned n = 0;
    for (void* f : g_fonts) {
        if (!f) continue;
        __try {
            const BYTE* b = *reinterpret_cast<BYTE* const*>(static_cast<BYTE*>(f) + kBegin);
            const BYTE* e = *reinterpret_cast<BYTE* const*>(static_cast<BYTE*>(f) + kEnd);
            if (e >= b && (e - b) < 0x1000000) n += static_cast<unsigned>((e - b) / kStride);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    *entries = n;
}

// Per-call time of lookups since the last call: hits (answered through the index) and misses (render + append), in ns / us, and the index counters.
unsigned long long TtfCacheEvicted() { return g_evicted; }

void TtfCacheTiming(double* hitNs, double* missUs, unsigned long long* idxHits, unsigned long long* rebuilds) {
    if (!g_qpf.QuadPart) QueryPerformanceFrequency(&g_qpf);
    *hitNs = g_hitCalls ? g_hitTicks * 1e9 / g_qpf.QuadPart / g_hitCalls : 0.0;
    *missUs = g_missCalls ? g_missTicks * 1e6 / g_qpf.QuadPart / g_missCalls : 0.0;
    *idxHits = g_idxHits;
    *rebuilds = g_idxRebuilds;
    g_hitTicks = g_missTicks = 0;
    g_hitCalls = g_missCalls = 0;
}

int ReadRefs(BYTE* p) {
    __try { return *reinterpret_cast<int*>(p + kRefs); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// Test harness: dump the lists of all fonts seen (one line per entry: font, index, entry refs, uses, age since first and last lookup in s, length, text).
extern "C" __declspec(dllexport) int __stdcall DS2Fixes_TtfDump(const char* path) {
    FILE* f = nullptr;
    if (fopen_s(&f, path, "wb") != 0 || !f) return -1;
    const DWORD now = GetTickCount();
    int total = 0;
    for (void* font : g_fonts) {
        if (!font) continue;
        BYTE *b, *e;
        if (!ListBounds(font, &b, &e)) continue;
        FontIdx& fi = g_idx[font];
        IdxSync(font, fi);
        fprintf(f, "font\t%p\t%u entries\n", font, static_cast<unsigned>((e - b) / kStride));
        int i = 0;
        for (BYTE* p = b; p != e; p += kStride, ++i) {
            const wchar_t* k;
            int n;
            if (!EntryKey(p, &k, &n)) continue;
            const int refs = ReadRefs(p);
            auto it = fi.m.find(std::wstring(k, n));
            char text[1200];
            int w = WideCharToMultiByte(CP_UTF8, 0, k, n > 300 ? 300 : n, text, sizeof(text) - 1, nullptr, nullptr);
            if (w < 0) w = 0;
            text[w] = 0;
            for (char* c = text; *c; ++c)
                if (static_cast<unsigned char>(*c) < 0x20) *c = ' ';
            fprintf(f, "e\t%d\t%d\t%u\t%.0f\t%.0f\t%d\t%s\n", i, refs, it != fi.m.end() ? it->second.uses : 0u,
                    it != fi.m.end() ? (now - it->second.first) / 1000.0 : -1.0, it != fi.m.end() ? (now - it->second.last) / 1000.0 : -1.0, n, text);
            ++total;
        }
    }
    fclose(f);
    return total;
}

// Test harness switch (ds2dev "ttfindex 0|1"): the hash index on or off at run time.
extern "C" __declspec(dllexport) void __stdcall DS2Fixes_TtfIndex(int on) { g_indexOn = on != 0; }

// For the log at exit / the harness: what the fix did.
unsigned long long TtfCacheKept() { return g_kept; }

// Test harness switch (ds2dev "ttffix KEEP MEMO"): both fixes on or off at run time, so one game session can alternate.
extern "C" __declspec(dllexport) void __stdcall DS2Fixes_TtfFix(int keep, int memo) {
    g_keepOn = keep != 0;
    g_memoOn = memo != 0;
    if (!g_memoOn) { g_measureMemo.clear(); g_advMemo.clear(); }
}

// Test harness switch (ds2dev "ttfadv 0|1"): the character-advance memo on or off at run time.
extern "C" __declspec(dllexport) void __stdcall DS2Fixes_TtfAdv(int on) {
    g_advOn = on != 0;
    if (!g_advOn) g_advMemo.clear();
}
