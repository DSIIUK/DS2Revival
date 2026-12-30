// DS2Fixes: the lists behind the shadows of characters keep their memory ([Fixes] FastShadowLists).
//
// Evidence (docs/analysis/fps-profiling.md): a shadow is drawn over the triangles of each piece of ground it can fall on (siege::SiegeWalker::ShadowDrawCallBack, Steam
// 0x6d6e20). For every such piece the game makes a list of triangles (CollectTriangles, 0x6e61c0) and first asks for room for ALL corners of that piece, tens of kilobytes
// of which a few are used, and gives it back a moment later. The heap has no free block of that size lying about: it goes through its whole ring of pages in search of one
// (0x4f7e70, a cache miss each), and in Broken World it then fetches the memory from Windows and returns it, every time. 2.6% of the main thread in a fight in the
// town of Act 3, about 2% in one in Broken World.
//
// How: the block is not given back but kept for the next list, one for the triangles and one for the list of their numbers. It is an ordinary block of the game's heap with the
// game's own note of its size in front, so whoever gets it may let it grow or free it like any other; then the next one is a new one. A list is empty when it starts, so
// nothing reads what is left in the block. The same triangles in the same order: the same picture.
//
// Tests (environment): DS2_SHADOWLISTS_CHECK=1 fills a kept block with rubbish before it is used again; DS2_SHADOWLISTS_TIME=1 changes between the game's way and ours every 30 frames
// and logs the median of the processor cycles per frame for collecting and cutting the triangles; both log how many lists got a kept block.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include <intrin.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace {

// stdx::fast_vector: `first` points behind a word that holds the end of the room.
struct List {
    BYTE *first, *last;
};
using Reserve_t = void(__fastcall*)(List* list, void*, UINT items);
using Free_t = void(__cdecl*)(void* block);
using Destroy_t = void(__fastcall*)(List* list, void*);
using Collect_t = void(__fastcall*)(const void* node, void*, const void* minBox, const void* maxBox, List* triangles);
using Cut_t = void(__cdecl*)(const void* plane, List* triangles);
Reserve_t g_reserveCorners, g_reserveNumbers;
Free_t g_free;
Destroy_t g_destroy;
Collect_t g_collect;
Cut_t g_cut;

bool g_check, g_time, g_ours = true;
unsigned long long g_lists, g_again;

constexpr UINT kMost = 0x20000;   // items; more than that is not kept

struct Spare {
    void* volatile block;   // kept, nobody's
    void* volatile lent;    // the block of the last list that began: the one to keep when it comes back
    volatile UINT most;     // the longest list so far, so that the next block is big enough for all

    // Any thread may come here (the game collects triangles in one other place, too): the block changes hands in one step.
    void Begin(List* list, UINT items, UINT size, Reserve_t reserve) {
        if (list->first || items > kMost || !g_ours) return reserve(list, nullptr, items);
        ++g_lists;
        if (BYTE* const b = static_cast<BYTE*>(_InterlockedExchangePointer(&block, nullptr))) {
            BYTE* const first = b + 4;
            const size_t room = *reinterpret_cast<BYTE**>(b) - first;
            if (room >= static_cast<size_t>(items) * size) {
                if (g_check) std::memset(first, 0xCD, room);
                list->first = list->last = first;
                lent = b;
                ++g_again;
                return;
            }
            g_free(b);
        }
        const UINT longest = most, room = std::max(longest, std::min(kMost, (items + 1023) & ~1023u));   // (another thread may write `most` at the same moment: what we ask for is our own number)
        most = room;
        reserve(list, nullptr, room);
        lent = list->first ? list->first - 4 : nullptr;
    }
    bool Keep(void* b) { return b && b == lent && g_ours && !_InterlockedCompareExchangePointer(&block, b, nullptr); }
};
Spare g_corners, g_numbers;

void __fastcall ReserveCorners(List* list, void*, UINT items) { g_corners.Begin(list, items, 12, g_reserveCorners); }
void __fastcall ReserveNumbers(List* list, void*, UINT items) { g_numbers.Begin(list, items, 2, g_reserveNumbers); }
void __cdecl FreeCorners(void* block) {
    if (!g_corners.Keep(block)) g_free(block);
}
void __cdecl FreeNumbers(void* block) {
    if (!g_numbers.Keep(block)) g_free(block);
}
// (cutting the triangles makes a new, short list, and the long one ends here)
void __fastcall DestroyCorners(List* list, void*) {
    if (!list->first || !g_corners.Keep(list->first - 4)) g_destroy(list, nullptr);
}

// ---- the tests -----------------------------------------------------------------------------------------------------------------------------------
unsigned long long g_cycles;
unsigned g_frame;
std::vector<unsigned> g_times[2];
void __fastcall TimeCollect(const void* node, void*, const void* minBox, const void* maxBox, List* triangles) {
    const unsigned long long from = __rdtsc();
    g_collect(node, nullptr, minBox, maxBox, triangles);
    g_cycles += __rdtsc() - from;
}
void __cdecl TimeCut(const void* plane, List* triangles) {
    const unsigned long long from = __rdtsc();
    g_cut(plane, triangles);
    g_cycles += __rdtsc() - from;
}
unsigned Median(std::vector<unsigned>& v) {
    if (v.empty()) return 0;
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    const unsigned m = v[v.size() / 2];
    v.clear();
    return m;
}
void OnFrame(IDirect3DDevice9*) {
    ++g_frame;
    if (g_time) {
        if (g_frame % 30 >= 6) g_times[g_ours].push_back(static_cast<unsigned>(g_cycles));
        g_cycles = 0;
        g_ours = (g_frame / 30 & 3) == 1 || (g_frame / 30 & 3) == 2;
        if (g_frame % 2400 == 0) {
            const unsigned theirs = Median(g_times[0]), ours = Median(g_times[1]);
            ds2::log().Write("shadow lists: time: thousand cycles a frame for collecting and cutting, median: the game's way %u, ours %u", theirs / 1000, ours / 1000);
        }
    }
    if (g_frame % 600 == 0) ds2::log().Write("shadow lists: %u frames, %llu lists, %llu of them in a kept block; room for %u corners, %u numbers", g_frame, g_lists, g_again, g_corners.most, g_numbers.most);
}

DWORD CallAt(DWORD site) { return site && *reinterpret_cast<BYTE*>(site) == 0xE8 ? site + 5 + *reinterpret_cast<LONG*>(site + 1) : 0; }

}  // namespace

void InstallShadowLists() {
    // The calls, the same in both games. In CollectTriangles: room for the corners, room for the numbers; the end of the numbers.
    const DWORD begin = ds2::FindUnique("3B C7 73 08 57 8B CB E8 ?? ?? ?? ?? 8B 4E 58 33 C0 85 C9 89 45 F4 89 45 F8 76 0C 51 8D 4D F4 E8");
    const DWORD end = ds2::FindUnique("8B 56 04 41 3B CA 89 4D 10 72 94 85 C0 5F 5E 5B 74 0C 83 C0 FC 50 E8");
    // The end of the cutting, and in the drawing: both calls, and the two places where its list ends.
    const DWORD cutEnd = ds2::FindUnique("8B 8D CC FE FF FF 89 08 8D 4D F4 E8 ?? ?? ?? ?? 5F 5E C9 C3");
    const DWORD draw = ds2::FindUnique("55 8B EC 81 EC 94 00 00 00 53 56 8B 75 08 8B 86 64 01 00 00");
    const DWORD corners = begin ? begin + 7 : 0, numbers = begin ? begin + 31 : 0, numbersEnd = end ? end + 22 : 0, destroy = cutEnd ? cutEnd + 11 : 0;
    const DWORD release = CallAt(numbersEnd);
    DWORD ends[4] = {}, collect = 0, cut = 0;
    int n = 0;
    for (DWORD a = draw; draw && a < draw + 0x540; ++a) {
        const DWORD to = CallAt(a);
        if (!to) continue;
        if (to == release && n < 4) ends[n++] = a;
        if (begin && to <= begin && to + 0x40 > begin) collect = a;
        if (cutEnd && to < cutEnd && to + 0x480 > cutEnd) cut = a;
    }
    if (!CallAt(corners) || !CallAt(numbers) || !release || !CallAt(destroy) || n != 2 || !collect || !cut) {
        ds2::log().Write("SKIP FastShadowLists: not as expected (%08lX %08lX %08lX %08lX, %d ends, %08lX %08lX)", begin, end, cutEnd, draw, n, collect, cut);
        return;
    }
    g_reserveCorners = reinterpret_cast<Reserve_t>(CallAt(corners));
    g_reserveNumbers = reinterpret_cast<Reserve_t>(CallAt(numbers));
    g_free = reinterpret_cast<Free_t>(release);
    g_destroy = reinterpret_cast<Destroy_t>(CallAt(destroy));
    g_collect = reinterpret_cast<Collect_t>(CallAt(collect));
    g_cut = reinterpret_cast<Cut_t>(CallAt(cut));
    g_check = GetEnvironmentVariableA("DS2_SHADOWLISTS_CHECK", nullptr, 0) != 0;
    g_time = GetEnvironmentVariableA("DS2_SHADOWLISTS_TIME", nullptr, 0) != 0;
    if (g_check || g_time) {
        const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Fixes");
        static ds2::d3dhub::Callbacks cb;
        cb.name = "DS2Fixes shadow lists";
        cb.Frame = OnFrame;
        if (!hub || !(hub->Register(&cb) & ds2::d3dhub::kHavePresent)) g_time = false;
    }
    if (g_time) {
        ds2::RedirectCall(collect, CallAt(collect), reinterpret_cast<DWORD>(TimeCollect), "shadow lists: time");
        ds2::RedirectCall(cut, CallAt(cut), reinterpret_cast<DWORD>(TimeCut), "shadow lists: time");
    }
    // Each of them is right without the others.
    ds2::RedirectCall(corners, CallAt(corners), reinterpret_cast<DWORD>(ReserveCorners), "shadow lists: room for the triangles");
    ds2::RedirectCall(numbers, CallAt(numbers), reinterpret_cast<DWORD>(ReserveNumbers), "shadow lists: room for their numbers");
    ds2::RedirectCall(numbersEnd, release, reinterpret_cast<DWORD>(FreeNumbers), "shadow lists: the numbers are kept");
    ds2::RedirectCall(destroy, CallAt(destroy), reinterpret_cast<DWORD>(DestroyCorners), "shadow lists: the triangles are kept");
    for (int i = 0; i < n; ++i) ds2::RedirectCall(ends[i], release, reinterpret_cast<DWORD>(FreeCorners), "shadow lists: the triangles are kept");
}
