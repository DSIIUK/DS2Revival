// DS2Fixes: meshes and index lists that did not change are not sent to the graphics card again ([Fixes] SkipRepeatedUploads).
//
// Evidence (docs/analysis/dynamic-upload.md, fps-profiling.md): the game keeps no mesh on the graphics card. Every frame it copies the vertices of every
// object, every piece of ground and every character part into one shared buffer (Rapi::CopyBufferedVertices, Steam 0x501a20) and the list of its corners
// into another (inside Rapi::DrawBufferedIndexedPrimitive, 0x504ca0), about 780 and 730 times a frame: a Lock, a copy and an Unlock each. 92% of the
// vertices and all index lists are the same as in the frame before.
//
// How: we keep a vertex buffer and an index buffer of our own, of the same kind as the game's but filled only once per mesh, and a copy of both in ordinary memory.
//  - A mesh is known by the address of its array and its size. Is it as it was? The bytes are compared with our copy: a mesh that moves differs in its first
//    vertex, so that costs next to nothing, and one that rests is read once and not sent. (A checksum of the content, tried first, cost more than it saved.)
//  - Not in our buffer yet: four places of it are remembered, and when they are the same the next time it goes there.
//  - The draw functions get their first vertex as a number. Ours begin at kOurs, where the game's own buffer (65,536 vertices) can never point; the four
//    functions that read the buffer exchange the game's buffer for ours during such a call. With known indices the call goes to the game's variant of the
//    same draw that takes indices already in the buffer (0x504e70), so textures of several layers are drawn in the game's own passes.
//  - A full buffer begins again from the start (DISCARD: the card keeps what earlier draws use), and everything is copied again once.
// Same vertices, same indices, same order, same states: the same picture.
//
// Level 1 = the index lists only, 2 = the vertices as well. Measured on a Radeon (docs/handoff/main-thread-speed.md): the index lists save 10 to 18% of the time in
// these functions; the vertices nothing, because a third of them moves and reading the rest costs as much as sending it. Where a buffer lock is dearer (NVIDIA) that can be different.
//
// Tests (environment): DS2_UPLOADS_CHECK=1 reads the buffers themselves back and compares them with the game's array at every 64th skipped upload; DS2_UPLOADS_SMALL=1
// makes the buffers so small that they start again several times a second; DS2_UPLOADS_STATS=1 logs the counts; DS2_UPLOADS_TIME=1 changes between the game's way and
// ours every 30 frames and logs the median of the processor cycles per frame inside the hooked functions (a busy PC moves the outliers, not the median); DS2_UPLOADS_PART=1
// = the vertices alone.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include <d3d9.h>
#include <emmintrin.h>
#include <intrin.h>
#include <algorithm>
#include <cstring>
#include <vector>

DWORD FindUploadRoutine();   // upload.cpp
extern const BYTE kUploadPrologue[9];

namespace {

constexpr UINT kOurs = 0x10000;   // first vertex numbers from here on are ours
constexpr DWORD kDevice = 0x6C0, kRing = 0x710, kLocked = 0x718, kIndexRing = 0x74C, kNoDraw = 0x7CC;   // the game's renderer (Rapi), the same in both games
template <class T>
T& At(void* p, DWORD offset) { return *reinterpret_cast<T*>(static_cast<BYTE*>(p) + offset); }

using Copy_t = bool(__fastcall*)(void* rapi, void*, int count, UINT* first, const void* vertices);
using Indexed_t = void(__fastcall*)(void* rapi, void*, int type, UINT first, UINT vertices, const WORD* indices, UINT count);
using Ready_t = void(__fastcall*)(void* rapi, void*, int type, UINT first, UINT vertices, UINT firstIndex, UINT count);
using Plain_t = void(__fastcall*)(void* rapi, void*, int type, UINT first, UINT count);
using Transform_t = int(__fastcall*)(void* rapi, void*, UINT first, int count, void** out);
Copy_t g_copy;
Indexed_t g_indexed;
Ready_t g_ready;
Plain_t g_plain;
Transform_t g_transform;

bool g_whole = false;        // every hook is in
bool g_check = false, g_stats = false;
bool g_doVertices = false, g_doIndices = true;   // (which of the two: the level)
DWORD g_tid = 0;             // the thread that presents: the others go the game's way
unsigned g_frame = 1;
unsigned g_pauseUntil = 0;   // (more content per frame than the buffers hold)

DWORD ThisThread() { return __readfsdword(0x24); }

// Are both the same? Mostly they are, or the first few bytes differ.
#ifdef __clang__
#pragma clang attribute push(__attribute__((target("sse2"))), apply_to = function)
#endif
bool Equal(const BYTE* a, const BYTE* b, size_t bytes) {
    size_t i = 0;
    for (; i + 64 <= bytes; i += 64) {
        const auto same = [&](size_t k) { return _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i + k)), _mm_load_si128(reinterpret_cast<const __m128i*>(b + i + k))); };
        if (_mm_movemask_epi8(_mm_and_si128(_mm_and_si128(same(0), same(16)), _mm_and_si128(same(32), same(48)))) != 0xFFFF) return false;
    }
    return !std::memcmp(a + i, b + i, bytes - i);
}
#ifdef __clang__
#pragma clang attribute pop
#endif

// Four places of it.
struct Glance {
    BYTE at[4][16];
    void Take(const BYTE* p, size_t bytes) {
        if (bytes < 64) {
            std::memset(at, 0, sizeof(at));
            std::memcpy(at, p, bytes);
            return;
        }
        for (size_t i = 0; i < 4; ++i) std::memcpy(at[i], p + (bytes - 16) / 3 * i, 16);
    }
};

// ---- one buffer and what is in it --------------------------------------------------------------------------------------------------------------
struct Counts {
    unsigned long long calls, moving, seen, stored, hits, savedBytes, storedBytes, checked, wrong;
    unsigned wraps;
};

template <class Buffer, UINT kItem, UINT kSets>
class Cache {
public:
    explicit Cache(const char* name, UINT items) : name_(name), items_(items) {}

    void Small(UINT items) { items_ = items; }
    Buffer* Get() const { return buffer_; }
    Counts& Count() { return c_; }

    // The device goes away or is reset.
    void Release() {
        if (buffer_) buffer_->Release();
        buffer_ = nullptr;   // (the next upload makes a new one and starts a new round: everything counts as gone)
    }

    // Where this mesh is in our buffer; false = not there (yet).
    bool Find(void* rapi, const void* data, UINT count, UINT* at) {
        const size_t bytes = static_cast<size_t>(count) * kItem;
        const DWORD k = reinterpret_cast<DWORD>(data);
        Entry* set = sets_[(k >> 4 ^ k >> 15 ^ count * 37) & (kSets - 1)];
        Entry* e = nullptr;
        for (int i = 0; i < kWays; ++i)
            if (set[i].data == data && set[i].count == count) e = &set[i];
        if (!e) {   // new: only remembered
            e = set;
            for (int i = 1; i < kWays; ++i)
                if (g_frame - set[i].frame > g_frame - e->frame) e = &set[i];
            e->data = data, e->count = count, e->round = 0, e->frame = g_frame;
            e->glance.Take(static_cast<const BYTE*>(data), bytes);
            ++c_.seen;
            return false;
        }
        e->frame = g_frame;
        if (e->round && e->round == round_ && buffer_) {
            if (Equal(static_cast<const BYTE*>(data), copy_ + e->first * kItem, bytes)) {
                ++c_.hits;
                c_.savedBytes += bytes;
                *at = e->first;
                if (g_check && c_.hits % 64 == 0) ReadBack(data, bytes, count, e->first);
                return true;
            }
            e->round = 0;
            e->glance.Take(static_cast<const BYTE*>(data), bytes);
            ++c_.moving;
            return false;
        }
        Glance now;
        now.Take(static_cast<const BYTE*>(data), bytes);
        if (std::memcmp(&now, &e->glance, sizeof(now))) {
            e->glance = now;
            ++c_.moving;
            return false;
        }
        if (!Store(rapi, data, bytes, count, &e->first)) return false;
        e->round = round_;
        ++c_.stored;
        c_.storedBytes += bytes;
        *at = e->first;
        return true;
    }

private:
    static constexpr int kWays = 2;
    struct Entry {
        const void* data;
        UINT count, first, round, frame;   // round = the filling of the buffer it is in, 0 = none
        Glance glance;
    };

    // What the graphics card's buffer really holds (slow). No flag: with [Display] DeviceThread a lock with NOOVERWRITE gets memory of that thread, and its Unlock would send that.
    void ReadBack(const void* data, size_t bytes, UINT count, UINT first) {
        void* p = nullptr;
        if (FAILED(buffer_->Lock(first * kItem, static_cast<UINT>(bytes), &p, 0)) || !p) return;
        const bool same = !std::memcmp(p, data, bytes);
        buffer_->Unlock();
        ++c_.checked;
        if (!same && ++c_.wrong <= 20) ds2::log().Write("uploads CHECK: %s, %u items at %u are not what the game wants to draw", name_, count, first);
    }

    static HRESULT Create(IDirect3DDevice9* dev, IDirect3DVertexBuffer9* like, UINT bytes, IDirect3DVertexBuffer9** out) {
        D3DVERTEXBUFFER_DESC d{};
        const HRESULT hr = like->GetDesc(&d);
        return FAILED(hr) ? hr : dev->CreateVertexBuffer(bytes, d.Usage, d.FVF, d.Pool, out, nullptr);
    }
    static HRESULT Create(IDirect3DDevice9* dev, IDirect3DIndexBuffer9* like, UINT bytes, IDirect3DIndexBuffer9** out) {
        D3DINDEXBUFFER_DESC d{};
        const HRESULT hr = like->GetDesc(&d);
        if (SUCCEEDED(hr) && d.Format != D3DFMT_INDEX16) return E_FAIL;
        return FAILED(hr) ? hr : dev->CreateIndexBuffer(bytes, d.Usage, d.Format, d.Pool, out, nullptr);
    }

    bool Store(void* rapi, const void* data, size_t bytes, UINT count, UINT* first) {
        const UINT room = (count + 7) & ~7u;
        if (room > items_ / 4) return false;
        if (!buffer_) {
            Buffer* like = At<Buffer*>(rapi, kItem == 24 ? kRing : kIndexRing);
            const HRESULT hr = like ? Create(At<IDirect3DDevice9*>(rapi, kDevice), like, items_ * kItem, &buffer_) : E_FAIL;
            if (FAILED(hr) || !buffer_) {
                buffer_ = nullptr;
                g_pauseUntil = g_frame + 3600;
                ds2::log().Write("uploads: no %s buffer (0x%08lX), the game's own way for now", name_, static_cast<unsigned long>(hr));
                return false;
            }
            if (!copy_) copy_ = static_cast<BYTE*>(VirtualAlloc(nullptr, static_cast<size_t>(items_) * kItem, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
            if (!copy_) {
                buffer_->Release(), buffer_ = nullptr;
                g_pauseUntil = g_frame + 3600;
                return false;
            }
            cursor_ = items_;
        }
        DWORD flags = D3DLOCK_NOOVERWRITE;
        const bool again = cursor_ + room > items_;
        if (again) flags = D3DLOCK_DISCARD;
        const UINT at = again ? 0 : cursor_;
        void* to = nullptr;
        if (FAILED(buffer_->Lock(at * kItem, room * kItem, &to, flags)) || !to) return false;
        if (again) {
            if (++round_ == 0) round_ = 1;
            ++c_.wraps;
            // A picture that needs more than the buffer holds would start it again and again: then the game's own way is the better one.
            soon_ = g_frame - lastWrap_ < 6 ? soon_ + 1 : 0;
            lastWrap_ = g_frame;
            if (soon_ >= 4) g_pauseUntil = g_frame + 600, soon_ = 0;
        }
        std::memcpy(to, data, bytes);
        buffer_->Unlock();
        std::memcpy(copy_ + at * kItem, data, bytes);
        cursor_ = at + room;
        *first = at;
        return true;
    }

    const char* name_;
    UINT items_, cursor_ = 0, round_ = 0, lastWrap_ = 0, soon_ = 0;
    Buffer* buffer_ = nullptr;
    BYTE* copy_ = nullptr;   // what our buffer holds, in ordinary memory
    Counts c_{};
    Entry sets_[kSets][kWays]{};
};

Cache<IDirect3DVertexBuffer9, 24, 4096> g_vertices("vertex", 0x30000);   // 4.5 MB
Cache<IDirect3DIndexBuffer9, 2, 4096> g_indices("index", 0x100000);      // 2 MB

// ---- the time (DS2_UPLOADS_TIME) -----------------------------------------------------------------------------------------------------------------
bool g_time = false, g_theirs = false;   // theirs: this stretch goes the game's way
unsigned long long g_cycles;             // inside the hooked functions, this frame
int g_deep;
std::vector<unsigned> g_times[2];
struct Clock {
    unsigned long long from = 0;
    Clock() {
        if (g_time && !g_deep++) from = __rdtsc();
    }
    ~Clock() {
        if (g_time && !--g_deep) g_cycles += __rdtsc() - from;
    }
};
unsigned Median(std::vector<unsigned>& v) {
    if (v.empty()) return 0;
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
}

bool AtWork() { return g_whole && !g_theirs && ThisThread() == g_tid && static_cast<int>(g_frame - g_pauseUntil) >= 0; }

// ---- the hooks ---------------------------------------------------------------------------------------------------------------------------------
bool __fastcall HookCopy(void* rapi, void* edx, int count, UINT* first, const void* vertices) {
    const Clock clock;
    UINT at;
    if (g_doVertices && count > 0 && vertices && first && AtWork() && !At<bool>(rapi, kLocked)) {
        ++g_vertices.Count().calls;
        if (g_vertices.Find(rapi, vertices, static_cast<UINT>(count), &at)) {
            *first = kOurs + at;
            return true;
        }
    }
    return g_copy(rapi, edx, count, first, vertices);
}

// The game's buffer is exchanged for ours while a function that reads vertices from `first` on is running.
struct Exchange {
    void*& slot;
    void* const before;
    Exchange(void* rapi, UINT& first) : slot(At<void*>(rapi, kRing)), before(slot) {
        if (first < kOurs || !g_vertices.Get()) return;
        first -= kOurs;
        slot = g_vertices.Get();
    }
    ~Exchange() { slot = before; }
    Exchange(const Exchange&) = delete;
    Exchange& operator=(const Exchange&) = delete;
};

void __fastcall HookIndexed(void* rapi, void* edx, int type, UINT first, UINT vertices, const WORD* indices, UINT count) {
    const Clock clock;
    Exchange exchange(rapi, first);
    UINT at;
    if (g_doIndices && count && count <= 0xFFFF && indices && AtWork() && !At<bool>(rapi, kLocked) && !At<bool>(rapi, kNoDraw)) {
        ++g_indices.Count().calls;
        if (g_indices.Find(rapi, indices, count, &at)) {
            void*& ring = At<void*>(rapi, kIndexRing);
            void* const before = ring;
            ring = g_indices.Get();
            g_ready(rapi, edx, type, first, vertices, at, count);
            ring = before;
            return;
        }
    }
    g_indexed(rapi, edx, type, first, vertices, indices, count);
}
void __fastcall HookReady(void* rapi, void* edx, int type, UINT first, UINT vertices, UINT firstIndex, UINT count) {
    Exchange exchange(rapi, first);
    g_ready(rapi, edx, type, first, vertices, firstIndex, count);
}
void __fastcall HookPlain(void* rapi, void* edx, int type, UINT first, UINT count) {
    Exchange exchange(rapi, first);
    g_plain(rapi, edx, type, first, count);
}
int __fastcall HookTransform(void* rapi, void* edx, UINT first, int count, void** out) {
    Exchange exchange(rapi, first);
    return g_transform(rapi, edx, first, count, out);
}

// ---- the device --------------------------------------------------------------------------------------------------------------------------------
void Drop(IDirect3DDevice9* dev) {
    if (dev && g_vertices.Get()) dev->SetStreamSource(0, nullptr, 0, 0);   // (a buffer that is still set would stop the Reset)
    if (dev && g_indices.Get()) dev->SetIndices(nullptr);
    g_vertices.Release();
    g_indices.Release();
}
void OnBeforeCreate() { Drop(nullptr); }
void OnBeforeReset(IDirect3DDevice9* dev) { Drop(dev); }
void OnFrame(IDirect3DDevice9*) {
    if (!g_tid) g_tid = ThisThread();
    ++g_frame;
    if (g_time) {
        // (the first frames after a change fill the buffer or the caches again)
        if (g_frame % 30 >= 6) g_times[g_theirs ? 0 : 1].push_back(static_cast<unsigned>(g_cycles));
        g_cycles = 0;
        g_theirs = (g_frame / 30 & 3) == 0 || (g_frame / 30 & 3) == 3;
        if (g_frame % 2400 == 0) {
            const size_t n = g_times[0].size();
            const unsigned a = Median(g_times[0]), b = Median(g_times[1]);
            ds2::log().Write("uploads: time: median of %u + %u frames, thousand cycles a frame in the functions: the game's way %u, ours %u", static_cast<unsigned>(n),
                             static_cast<unsigned>(g_times[1].size()), a / 1000, b / 1000);
            g_times[0].clear(), g_times[1].clear();
        }
    }
    if ((!g_stats && !g_check) || g_frame % 600) return;
    const Counts &v = g_vertices.Count(), &i = g_indices.Count();
    ds2::log().Write("uploads: %u frames: vertices: %llu calls, moving %llu, first seen %llu, stored %llu (%llu KB), skipped %llu (%llu KB), %u rounds; indices: %llu calls, changed %llu, first seen %llu, "
                     "stored %llu (%llu KB), skipped %llu (%llu KB), %u rounds; checked %llu + %llu, wrong %llu + %llu%s",
                     g_frame, v.calls, v.moving, v.seen, v.stored, v.storedBytes >> 10, v.hits, v.savedBytes >> 10, v.wraps, i.calls, i.moving, i.seen, i.stored, i.storedBytes >> 10,
                     i.hits, i.savedBytes >> 10, i.wraps, v.checked, i.checked, v.wrong, i.wrong, AtWork() ? "" : " (paused)");
}

}  // namespace

int UploadCacheLevel(const char* value) {
    const int v = std::atoi(value);
    g_doVertices = v >= 2;   // (numbers of ours that are still on their way are understood at every level)
    return v > 0;
}

void InstallUploadCache() {
    const DWORD copy = FindUploadRoutine();
    const DWORD indexed = ds2::FindUnique("55 8B EC 83 EC 08 53 8B D9 8A 83 18 07 00 00 84 C0 0F 85 ?? ?? ?? ?? 8A 83 CC 07 00 00 84 C0 0F 85");
    // (from the 14th byte on: Broken World's own copy protection has replaced the instruction before it in one of them)
    const DWORD ready = ds2::FindUnique("84 C0 0F 85 62 01 00 00 8A 86 CC 07 00 00 84 C0 0F 85 54 01 00 00 8B 86 C0 06 00 00 8B 08 53 57 68 42 01 00 00");
    const DWORD plain = ds2::FindUnique("84 C0 0F 85 38 01 00 00 8A 86 CC 07 00 00 84 C0 0F 85 2A 01 00 00 8B 86 C0 06 00 00 8B 08 53 57 68 42 01 00 00");
    const DWORD transform = ds2::FindUnique("55 8B EC 56 8B F1 8A 86 3C 07 00 00 84 C0 74 07 33 C0 5E 5D C2 0C 00 8B 86 38 07 00 00 53 57 8B 7D 0C");
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Fixes");
    if (!copy || !indexed || !ready || !plain || !transform || !hub) {
        ds2::log().Write("SKIP SkipRepeatedUploads: not found: %s%s%s%s%s%s", copy ? "" : "copy ", indexed ? "" : "indexed draw ", ready ? "" : "draw with ready indices ",
                         plain ? "" : "plain draw ", transform ? "" : "transform ", hub ? "" : "d3d hub");
        return;
    }
    g_check = GetEnvironmentVariableA("DS2_UPLOADS_CHECK", nullptr, 0) != 0;
    g_stats = GetEnvironmentVariableA("DS2_UPLOADS_STATS", nullptr, 0) != 0;
    g_time = GetEnvironmentVariableA("DS2_UPLOADS_TIME", nullptr, 0) != 0;
    if (GetEnvironmentVariableA("DS2_UPLOADS_PART", nullptr, 0)) g_doVertices = true, g_doIndices = false;
    if (GetEnvironmentVariableA("DS2_UPLOADS_SMALL", nullptr, 0)) g_vertices.Small(0x12000), g_indices.Small(0x24000);
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes uploads";
    cb.BeforeCreate = OnBeforeCreate;
    cb.BeforeReset = OnBeforeReset;
    cb.Frame = OnFrame;
    const DWORD need = ds2::d3dhub::kHaveDevice | ds2::d3dhub::kHavePresent;
    if ((hub->Register(&cb) & need) != need) {
        ds2::log().Write("SKIP SkipRepeatedUploads: the Direct3D hooks it needs are not all available");
        return;
    }
    constexpr BYTE kDraw[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x53, 0x8B, 0xD9}, kOther[] = {0x55, 0x8B, 0xEC, 0x51, 0x56, 0x8B, 0xF1}, kShort[] = {0x55, 0x8B, 0xEC, 0x56, 0x8B, 0xF1};
    // The readers first: nothing of ours is in the numbers before the last of them is in place.
    g_indexed = static_cast<Indexed_t>(ds2::Detour(indexed, kDraw, sizeof(kDraw), reinterpret_cast<void*>(HookIndexed), "uploads: indexed draw"));
    g_ready = static_cast<Ready_t>(ds2::Detour(ready - 13, kOther, sizeof(kOther), reinterpret_cast<void*>(HookReady), "uploads: draw with ready indices"));
    g_plain = static_cast<Plain_t>(ds2::Detour(plain - 13, kOther, sizeof(kOther), reinterpret_cast<void*>(HookPlain), "uploads: plain draw"));
    g_transform = static_cast<Transform_t>(ds2::Detour(transform, kShort, sizeof(kShort), reinterpret_cast<void*>(HookTransform), "uploads: transform"));
    g_copy = static_cast<Copy_t>(ds2::DetourOrChain(copy, kUploadPrologue, sizeof(kUploadPrologue), reinterpret_cast<void*>(HookCopy), "uploads: unchanged meshes are not sent again"));
    g_whole = g_indexed && g_ready && g_plain && g_transform && g_copy;
    if (!g_whole) ds2::log().Write("SKIP SkipRepeatedUploads: not every hook went in, the game's own way");
}
