// DS2Fixes: the rest of the character deformer, faster (part of [Fixes] FastSkinning; skinning.cpp has the loop over the bones' weights).
//
// After the bones are blended the deformer (Steam 0x54fac0) walks the vertices once more. For each it turns the normals of its corners (a corner
// = vertex + texture coordinates; most vertices have several) by the vertex's blended frame, one function call each, copies the position to the
// corners and widens the model's bounding box with six x87 comparisons. That was 8% of the main thread in a fight, more than the blending
// itself after FastSkinning (docs/analysis/fps-profiling.md). For a model that is not posed it copies the rest positions and writes a unit
// matrix per vertex before. Both loops are replaced as a whole, with the same arithmetic in the same order (gamemath.h), so the vertices, the
// normals and the box are the same bit for bit. DS2_SKIN_CHECK=1 lets the game's loops run after ours and compares everything they wrote.
//
// Both loops keep their state in the deformer's stack frame, read here by ebp. Steam and Broken World have the same bytes.
#include "../common/plugin.h"
#include "gamemath.h"
#include <cstring>
#include <emmintrin.h>
#include <vector>

namespace {

using ds2::gamemath::Load3;
using ds2::gamemath::Store3;

// The corner loop from its set-up to the end of the bounding box; the first 22 bytes are the "no vertices" test before it.
constexpr char kCornerPattern[] = "8B 13 8B 42 1C 83 3C 88 00 C7 45 E4 00 00 00 00 0F 86 ?? ?? ?? ?? 8B 4D A8 8B 7D B4 89 4D F8 8B 06 83 C6 04 83 F8 01 72 50 89 45 F4 8B 06 8B 4D A0 8B D0 "
                                  "6B D2 38 8D 54 0A 20 8B 8D 78 FF FF FF 52 8D 04 40 8D 14 81 8B 4D F8 52 E8";
constexpr DWORD kCornerSite = 0x16;              // mov ecx,[ebp-0x58]; mov edi,[ebp-0x4c] (6 bytes)
constexpr DWORD kCornerExit = 0x111;             // mov ecx,[ebp-0x14], the first instruction after the loop
constexpr DWORD kCornerCheck = 0x125;            // mov edx,[ebp-0x58]; lea ecx,[ecx+ecx*8] (6 bytes), a little later
constexpr BYTE kCornerSiteBytes[] = {0x8B, 0x4D, 0xA8, 0x8B, 0x7D, 0xB4};
constexpr BYTE kCornerExitBytes[] = {0x8B, 0x4D, 0xEC, 0x8B, 0x33};
constexpr BYTE kCornerCheckBytes[] = {0x8B, 0x55, 0xA8, 0x8D, 0x0C, 0xC9};
// The copy loop of a model that is not posed.
constexpr char kRestPattern[] = "8B 40 1C 83 3C 90 00 C7 45 F8 00 00 00 00 76 4A 8B 45 B4 8B 55 A8 2B C8 89 4D F4 8B 4D F4 03 C8 8B 39 8B F0 89 3E 8B 79 04 89 7E 04 8B 49 08 89 4E 08 8B FA "
                                "B9 09 00 00 00 BE ?? ?? ?? ?? F3 A5 8B 4D F8 8B 33 8B 76 1C 8B 7D EC 41 83 C0 0C 83 C2 24 3B 0C BE 89 4D F8 72 C1";
constexpr DWORD kRestSite = 0x10;                // mov eax,[ebp-0x4c]; mov edx,[ebp-0x58] (6 bytes)
constexpr DWORD kRestMatrix = 0x3A;              // the address of the unit matrix
constexpr DWORD kRestExit = 0x5A;                // mov ecx,[ebp-0x14]; test ecx,ecx (5 bytes)
constexpr BYTE kRestSiteBytes[] = {0x8B, 0x45, 0xB4, 0x8B, 0x55, 0xA8};
constexpr BYTE kRestAgain[] = {0x8B, 0x4D, 0xF4, 0x8B, 0x45, 0xB4, 0x8B, 0x55, 0xA8};   // the same after our function: it needs ecx,[ebp-0xc] again
constexpr BYTE kRestExitBytes[] = {0x8B, 0x4D, 0xEC, 0x85, 0xC9};
// The deformer's variables, from ebp.
constexpr int kSubMesh = -0x14, kRest = -0xC, kPositions = -0x4C, kFrames = -0x58, kCorners = -0x5C, kCornerData = -0x60, kNormals = -0x88;
constexpr int kMax[3] = {-0x24, -0x30, -0x28}, kMin[3] = {-0x40, -0x3C, -0x38};

template <class T>
T& At(BYTE* ebp, int offset) { return *reinterpret_cast<T*>(ebp + offset); }

const float* g_unit;                             // the game's unit matrix (9 floats)
bool g_checking;

struct Corner {                                  // what one corner got (check mode)
    DWORD index;
    float normal[3], position[3];
};
struct Expected {
    std::vector<Corner> corners;
    std::vector<float> positions, frames;
    float low[3], high[3];
    bool cornersArmed, restArmed;
} g_expected;
struct Counts {
    long loops, restLoops, corners, vertices, different;
    long long cycles;
} g_count;

DWORD VertexCount(BYTE* ebp, const BYTE* aspect) {
    const BYTE* mesh = *reinterpret_cast<const BYTE* const*>(aspect);
    return (*reinterpret_cast<const DWORD* const*>(mesh + 0x1C))[At<DWORD>(ebp, kSubMesh)];
}

#ifdef __clang__
#pragma clang attribute push(__attribute__((target("sse2"))), apply_to = function)
#endif

// list: per vertex the number of its corners and their indices.
constexpr DWORD kAhead = 32;                     // corners; the best of 0, 8, 16 and 32 in both games (61 instead of 73 cycles per corner)
template <bool kJournal>
void RunCorners(BYTE* ebp, DWORD count, const DWORD* list, std::vector<Corner>* journal) {
    const float* frame = At<const float*>(ebp, kFrames);
    const float* position = At<const float*>(ebp, kPositions);
    const BYTE* const data = At<const BYTE*>(ebp, kCornerData) + 0x20;   // the corners' own normals, one every 0x38 bytes
    float* const normals = At<float*>(ebp, kNormals);
    float* const corners = At<float*>(ebp, kCorners);
    __m128 high = _mm_setr_ps(At<float>(ebp, kMax[0]), At<float>(ebp, kMax[1]), At<float>(ebp, kMax[2]), 0);
    __m128 low = _mm_setr_ps(At<float>(ebp, kMin[0]), At<float>(ebp, kMin[1]), At<float>(ebp, kMin[2]), 0);
    for (DWORD left = count; left; --left, frame += 9, position += 3) {
        const __m128 p = Load3(position);
        high = _mm_max_ps(p, high);              // (a value that is no number leaves the box as it is, as the game's comparisons do)
        low = _mm_min_ps(p, low);
        // The corners lie all over a large list: have the ones to come fetched. (A word ahead may be a count: a wrong fetch does no harm.
        // Every vertex to come has at least one word, so this never reads behind the list.)
        const bool fetch = left > kAhead + 8;
        for (DWORD n = *list++; n; --n) {
            const DWORD i = *list++;
            if (fetch) {
                const DWORD next = list[kAhead];
                _mm_prefetch(reinterpret_cast<const char*>(data + 0x38 * next), _MM_HINT_T0);
                _mm_prefetch(reinterpret_cast<const char*>(normals + 3 * next), _MM_HINT_T0);
                _mm_prefetch(reinterpret_cast<const char*>(corners + 6 * next), _MM_HINT_T0);
            }
            const float* const r = reinterpret_cast<const float*>(data + 0x38 * i);
            float* const normal = normals + 3 * i;
            for (int k = 0; k < 3; ++k) {
                const float* const m = frame + 3 * k;   // (x*m0 + y*m1) + z*m2 per row
                _mm_store_ss(normal + k, _mm_add_ss(_mm_add_ss(_mm_mul_ss(_mm_load_ss(r), _mm_load_ss(m)), _mm_mul_ss(_mm_load_ss(r + 1), _mm_load_ss(m + 1))),
                                                    _mm_mul_ss(_mm_load_ss(r + 2), _mm_load_ss(m + 2))));
            }
            Store3(corners + 6 * i, p);
            if (kJournal) {
                journal->push_back({i});
                std::memcpy(journal->back().normal, normal, 12);
                Store3(journal->back().position, p);
            }
        }
    }
    float h[4], l[4];
    _mm_storeu_ps(h, high);
    _mm_storeu_ps(l, low);
    for (int k = 0; k < 3; ++k) At<float>(ebp, kMax[k]) = h[k], At<float>(ebp, kMin[k]) = l[k];
}

void RunRest(BYTE* ebp, DWORD count, float* position, float* frame) {
    const float* rest = At<const float*>(ebp, kRest);
    std::memcpy(position, rest, 12 * static_cast<size_t>(count));
    const __m128 a = _mm_loadu_ps(g_unit), b = _mm_loadu_ps(g_unit + 4), c = _mm_load_ss(g_unit + 8);
    for (DWORD v = 0; v < count; ++v, frame += 9) {
        _mm_storeu_ps(frame, a);
        _mm_storeu_ps(frame + 4, b);
        _mm_store_ss(frame + 8, c);
    }
}

#ifdef __clang__
#pragma clang attribute pop
#endif

// Called by the thunks; true = done, go on after the loop.
bool __cdecl CornerLoop(BYTE* ebp, const DWORD* list, const BYTE* aspect) {
    const ds2::gamemath::RoundToZero mode;
    if (!mode.exact()) return false;
    const DWORD count = VertexCount(ebp, aspect);
    if (!g_checking) {
        RunCorners<false>(ebp, count, list, nullptr);
        return true;
    }
    Expected& e = g_expected;
    float before[6];
    for (int k = 0; k < 3; ++k) before[k] = At<float>(ebp, kMax[k]), before[3 + k] = At<float>(ebp, kMin[k]);
    e.corners.clear();
    RunCorners<true>(ebp, count, list, &e.corners);
    for (int k = 0; k < 3; ++k) {
        e.high[k] = At<float>(ebp, kMax[k]), e.low[k] = At<float>(ebp, kMin[k]);
        At<float>(ebp, kMax[k]) = before[k], At<float>(ebp, kMin[k]) = before[3 + k];
    }
    for (const Corner& c : e.corners) {          // nothing of ours may be left for the comparison to find
        std::memset(At<float*>(ebp, kNormals) + 3 * c.index, 0xCD, 12);
        std::memset(At<float*>(ebp, kCorners) + 6 * c.index, 0xCD, 12);
    }
    g_count.vertices += count;
    e.cornersArmed = true;
    return false;
}

bool __cdecl RestLoop(BYTE* ebp, const BYTE* aspect) {
    const DWORD count = VertexCount(ebp, aspect);
    if (!g_checking) {
        RunRest(ebp, count, At<float*>(ebp, kPositions), At<float*>(ebp, kFrames));
        return true;
    }
    g_expected.positions.assign(3 * count, 0);
    g_expected.frames.assign(9 * count, 0);
    RunRest(ebp, count, g_expected.positions.data(), g_expected.frames.data());
    g_expected.restArmed = true;
    return false;
}

void Different(const char* what, DWORD index) {
    if (++g_count.different <= 6) ds2::log().Write("skinning check: %s %lu differs", what, index);
}

// Check mode, behind the game's loops.
void __cdecl AfterCorners(BYTE* ebp) {
    Expected& e = g_expected;
    if (!e.cornersArmed) return;
    e.cornersArmed = false;
    const float* normals = At<const float*>(ebp, kNormals);
    const float* corners = At<const float*>(ebp, kCorners);
    for (const Corner& c : e.corners) {
        if (std::memcmp(normals + 3 * c.index, c.normal, 12) != 0) Different("the normal of corner", c.index);
        if (std::memcmp(corners + 6 * c.index, c.position, 12) != 0) Different("the position of corner", c.index);
    }
    for (int k = 0; k < 3; ++k)
        if (std::memcmp(&At<float>(ebp, kMax[k]), &e.high[k], 4) != 0 || std::memcmp(&At<float>(ebp, kMin[k]), &e.low[k], 4) != 0) Different("the box, axis", k);
    g_count.corners += static_cast<long>(e.corners.size());
    if (++g_count.loops % 5000 == 1)
        ds2::log().Write("skinning check: %ld corner loops (%ld corners, %ld vertices), %ld loops of unposed models, %ld differ", g_count.loops, g_count.corners, g_count.vertices,
                         g_count.restLoops, g_count.different);
}

void __cdecl AfterRest(BYTE* ebp) {
    Expected& e = g_expected;
    if (!e.restArmed) return;
    e.restArmed = false;
    ++g_count.restLoops;
    if (std::memcmp(At<const float*>(ebp, kPositions), e.positions.data(), 4 * e.positions.size()) != 0) Different("an unposed model's positions, loop", g_count.restLoops);
    if (std::memcmp(At<const float*>(ebp, kFrames), e.frames.data(), 4 * e.frames.size()) != 0) Different("an unposed model's matrices, loop", g_count.restLoops);
}

// The thunks as machine code. entry: push arguments; call ours; add esp,n; test al,al; jz +5; jmp exit; <the replaced instructions>; jmp back
// after (check mode): pushad; push ebp; call; add esp,4; popad; <the replaced instructions>; jmp back
class Writer {
public:
    explicit Writer(BYTE* p) : p_(p) {}
    BYTE* at() const { return p_; }
    Writer& Bytes(const BYTE* b, size_t n) {
        std::memcpy(p_, b, n);
        p_ += n;
        return *this;
    }
    template <size_t N>
    Writer& Bytes(const BYTE (&b)[N]) { return Bytes(b, N); }
    Writer& Jump(BYTE opcode, DWORD target) {    // E8 call, E9 jmp
        *p_ = opcode;
        const LONG r = static_cast<LONG>(target - (reinterpret_cast<DWORD>(p_) + 5));
        std::memcpy(p_ + 1, &r, 4);
        p_ += 5;
        return *this;
    }

private:
    BYTE* p_;
};

template <size_t N, size_t M>
void Entry(Writer& w, const BYTE (&push)[N], BYTE pop, DWORD function, DWORD exit, const BYTE (&replaced)[M], DWORD back) {
    const BYTE test[] = {0x83, 0xC4, pop, 0x84, 0xC0, 0x74, 0x05};
    w.Bytes(push).Jump(0xE8, function).Bytes(test).Jump(0xE9, exit).Bytes(replaced).Jump(0xE9, back);
}

template <size_t M>
void After(Writer& w, DWORD function, const BYTE (&replaced)[M], DWORD back) {
    constexpr BYTE in[] = {0x60, 0x55}, out[] = {0x83, 0xC4, 0x04, 0x61};
    w.Bytes(in).Jump(0xE8, function).Bytes(out).Bytes(replaced).Jump(0xE9, back);
}

bool Is(DWORD at, const BYTE* bytes, size_t n) { return std::memcmp(reinterpret_cast<const void*>(at), bytes, n) == 0; }

}  // namespace

// False: nothing was changed (the reason is in the log).
bool InstallFastCorners() {
    const DWORD corner = ds2::FindUnique(kCornerPattern), rest = ds2::FindUnique(kRestPattern);
    if (!corner || !rest || !Is(corner + kCornerExit, kCornerExitBytes, sizeof(kCornerExitBytes)) || !Is(corner + kCornerCheck, kCornerCheckBytes, sizeof(kCornerCheckBytes)) ||
        !Is(rest + kRestExit, kRestExitBytes, sizeof(kRestExitBytes))) {
        ds2::log().Write("SKIP fast skinning: the loops over the vertices' corners were not found");
        return false;
    }
    std::memcpy(&g_unit, reinterpret_cast<const void*>(rest + kRestMatrix), 4);
    g_checking = GetEnvironmentVariableA("DS2_SKIN_CHECK", nullptr, 0) != 0;
    static BYTE* code = static_cast<BYTE*>(VirtualAlloc(nullptr, 256, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!code) return false;
    Writer w(code);
    constexpr BYTE pushCorner[] = {0x53, 0x56, 0x55};    // push ebx (the aspect); push esi (the list); push ebp
    constexpr BYTE pushRest[] = {0x53, 0x55};
    BYTE* const cornerEntry = w.at();
    Entry(w, pushCorner, 12, reinterpret_cast<DWORD>(&CornerLoop), corner + kCornerExit, kCornerSiteBytes, corner + kCornerSite + 6);
    BYTE* const restEntry = w.at();
    Entry(w, pushRest, 8, reinterpret_cast<DWORD>(&RestLoop), rest + kRestExit, kRestAgain, rest + kRestSite + 6);
    BYTE* const cornerAfter = w.at();
    After(w, reinterpret_cast<DWORD>(&AfterCorners), kCornerCheckBytes, corner + kCornerCheck + 6);
    BYTE* const restAfter = w.at();
    After(w, reinterpret_cast<DWORD>(&AfterRest), kRestExitBytes, rest + kRestExit + 5);
    FlushInstructionCache(GetCurrentProcess(), code, 256);
    if (g_checking && (!ds2::JmpReplace(corner + kCornerCheck, kCornerCheckBytes, 6, cornerAfter, "skinning: behind the corner loop") ||
                       !ds2::JmpReplace(rest + kRestExit, kRestExitBytes, 5, restAfter, "skinning: behind the unposed copy")))
        return false;
    return ds2::JmpReplace(corner + kCornerSite, kCornerSiteBytes, 6, cornerEntry, "skinning: corner loop") &&
           ds2::JmpReplace(rest + kRestSite, kRestSiteBytes, 6, restEntry, "skinning: unposed copy");
}
