// DS2Fixes: faster character skinning ([Fixes] FastSkinning = 1, default on since 1.6.3).
//
// The main-thread profile (docs/analysis/main-thread-profile.md, skinning-plan.md) puts the game's CPU skinning (the deformer that blends the
// bones of every visible character into its vertices every frame) at 9-11% of the main thread. Its hot part is the loop that walks one bone's
// list of (vertex, weight) pairs: per pair a 3x3 matrix times vector (a helper call, x87, nine multiplications in a dependent chain), then
// position += (offset + matrix * rest) * weight and frame[0..8] += matrix[0..8] * weight, about 180 cycles per pair.
//
// The loop is replaced as a whole by an SSE function of ours. The game runs its x87 unit in an unusual mode, 24-bit precision (every product
// and sum is rounded to a float) and rounding toward zero, so SSE gives the same bits only if it does the same arithmetic in the same order
// ((x*m0 + y*m1) + z*m2 for every row) with the MXCSR rounding control set to "toward zero". That is done inside our function only
// (RoundToZero: set on entry, put back on exit; nothing of the game runs while it is set), and only if the x87 unit really is in that mode;
// otherwise the game's own loop runs. (DS2_SKIN_CHECK=1 runs both loops for every bone and compares every vertex they touched byte for
// byte; the log says what it found.)
//
// The deformer keeps the loop's state in its stack frame, so our function reads it there by ebp (the offsets below). A thunk written as machine
// code at start-up takes the place of the call that builds the bone's matrix just before the loop. It makes that call, calls our function, and
// jumps either to the first instruction after the loop or into the game's loop. Steam and Broken World have the same code around the loop, so
// the site is found by the bytes of the helper's first call inside the loop and everything else is at a fixed distance from it.
#include "../common/plugin.h"
#include <xmmintrin.h>
#include <float.h>
#include <algorithm>
#include <intrin.h>
#include <vector>

namespace {

// "push eax; lea ecx,[ebp-0xd0]; push ecx; lea ecx,[ebp-0xf4]; call helper; fld [ebp-0x84]; fadd [ebp-0xd0]; mov eax,[ebp-0x4c]; lea edx,..."
// (the matrix times vector call inside the loop); the call's rel32 follows the E8.
constexpr char kLoopCallPattern[] = "50 8D 8D 30 FF FF FF 51 8D 8D 0C FF FF FF E8 ?? ?? ?? ?? D9 85 7C FF FF FF D8 85 30 FF FF FF 8B 45 B4 8D 14";
constexpr DWORD kBeforeCall = 14;                       // bytes of the pattern before the E8
constexpr DWORD kLoopStartToCall = 0x25;                // the loop's first instruction is this far before that call
constexpr DWORD kLoopStartToExit = 0x10C;               // ... and the first instruction after the loop this far after the start
constexpr BYTE kLoopHead[] = {0x8B, 0x45, 0xA4, 0x8B, 0x30};   // mov eax,[ebp-0x5c]; mov esi,[eax]
constexpr BYTE kLoopPre[] = {0x8D, 0x64, 0x24, 0x00};   // lea esp,[esp], 4 bytes before the loop, after the call that builds the bone matrix
constexpr DWORD kLoopCallBack = 9;                      // that call (E8 rel32) is this far before the loop
constexpr BYTE kLoopExit[] = {0x8B, 0x45, 0xF8, 0x8B, 0x75, 0xA0};   // mov eax,[ebp-8]; mov esi,[ebp-0x60]
// The loop's state in the deformer's frame, from ebp: the pair pointer and its end, the rest positions, the position and frame outputs, the
// bone's offset (3 floats) and matrix (9 floats).
constexpr int kPairPtr = -0x5C, kPairEnd = -0x1C, kRest = -0xC, kPositions = -0x4C, kFrames = -0x58, kBone = -0x84, kMatrix = -0xF4;
constexpr unsigned kRoundToZero = 0x6000;               // MXCSR rounding control bits

struct Check {
    long loops, pairs, compared, different, sizes[16];
    long long cyclesGame, cyclesOurs;
} g_check;
bool g_checking;

// clang-cl (the release build, tools/ci_build.py) compiles 32-bit code without SSE unless a function asks for it. Only the functions that
// compute with SSE do, so nothing else in this file changes.
#ifdef __clang__
#pragma clang attribute push(__attribute__((target("sse2"))), apply_to = function)
#endif

// While one of our functions computes: the SSE unit rounds toward zero, as the game's x87 does, and only if the x87 unit is in the game's usual
// mode (24 bits, rounding toward zero; early in a load it is still in the default mode) is that the same arithmetic. Outside our functions the
// MXCSR is the game's: it is set here and put back at the end of the scope.
class RoundToZero {
public:
    RoundToZero() : saved_(_mm_getcsr()), exact_((_control87(0, 0) & (_MCW_PC | _MCW_RC)) == (_PC_24 | _RC_CHOP)) {
        if (exact_) _mm_setcsr(saved_ | kRoundToZero);
    }
    ~RoundToZero() {
        if (exact_) _mm_setcsr(saved_);
    }
    bool exact() const { return exact_; }

private:
    unsigned saved_;
    bool exact_;
};

struct Influence {
    DWORD vertex;
    float weight;
};

struct LoopState {
    const Influence* p;
    const Influence* end;
    const float* rest;
    float* positions;
    float* frames;
    const float* bone;
    const float* matrix;
};

LoopState ReadLoopState(const BYTE* ebp) {
    LoopState s;
    s.p = *reinterpret_cast<const Influence* const*>(ebp + kPairPtr);
    s.end = *reinterpret_cast<const Influence* const*>(ebp + kPairEnd);
    s.rest = *reinterpret_cast<const float* const*>(ebp + kRest);
    s.positions = *reinterpret_cast<float* const*>(ebp + kPositions);
    s.frames = *reinterpret_cast<float* const*>(ebp + kFrames);
    s.bone = reinterpret_cast<const float*>(ebp + kBone);
    s.matrix = reinterpret_cast<const float*>(ebp + kMatrix);
    return s;
}

// What one pair changed (check mode): the 3 position and 9 frame floats before and after.
struct Journal {
    DWORD vertex;
    float before[12], after[12];
};
std::vector<Journal> g_journal;
bool g_armed;
unsigned long long g_loopStart;

inline __m128 Load3(const float* p) { return _mm_movelh_ps(_mm_loadl_pi(_mm_setzero_ps(), reinterpret_cast<const __m64*>(p)), _mm_load_ss(p + 2)); }
inline void Store3(float* p, __m128 v) {
    _mm_storel_pi(reinterpret_cast<__m64*>(p), v);
    p[2] = _mm_cvtss_f32(_mm_movehl_ps(v, v));
}

// The matrix is the same for every pair, so its columns and rows are set up once instead of once per pair. The pairs run one after the other
// (a vertex that appears twice in a list sees the first pair's result).
void RunInfluences(const LoopState& s, std::vector<Journal>* journal) {
    __m128 c0 = _mm_loadu_ps(s.matrix), c1 = _mm_loadu_ps(s.matrix + 3), c2 = Load3(s.matrix + 6), c3 = _mm_setzero_ps();
    _MM_TRANSPOSE4_PS(c0, c1, c2, c3);                  // the matrix's columns: (m0 m3 m6), (m1 m4 m7), (m2 m5 m8)
    const __m128 bone = Load3(s.bone);
    const __m128 row0 = _mm_loadu_ps(s.matrix), row1 = _mm_loadu_ps(s.matrix + 4), row2 = _mm_load_ss(s.matrix + 8);
    for (const Influence* p = s.p; p != s.end; ++p) {
        float* position = s.positions + 3 * p->vertex;
        float* frame = s.frames + 9 * p->vertex;
        if (journal) {
            journal->emplace_back();
            journal->back().vertex = p->vertex;
            std::memcpy(journal->back().before, position, 12);
            std::memcpy(journal->back().before + 3, frame, 36);
        }
        const __m128 w = _mm_set1_ps(p->weight);
        const __m128 v = Load3(s.rest + 3 * p->vertex);
        const __m128 t = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(v, v, 0x00), c0), _mm_mul_ps(_mm_shuffle_ps(v, v, 0x55), c1)),
                                    _mm_mul_ps(_mm_shuffle_ps(v, v, 0xAA), c2));         // matrix * rest, (x*m0 + y*m1) + z*m2 per row
        Store3(position, _mm_add_ps(_mm_mul_ps(_mm_add_ps(bone, t), w), Load3(position)));
        _mm_storeu_ps(frame, _mm_add_ps(_mm_mul_ps(row0, w), _mm_loadu_ps(frame)));
        _mm_storeu_ps(frame + 4, _mm_add_ps(_mm_mul_ps(row1, w), _mm_loadu_ps(frame + 4)));
        _mm_store_ss(frame + 8, _mm_add_ss(_mm_mul_ss(row2, w), _mm_load_ss(frame + 8)));
        if (journal) {
            std::memcpy(journal->back().after, position, 12);
            std::memcpy(journal->back().after + 3, frame, 36);
        }
    }
}

// Called by the thunk with the deformer's frame pointer; true = done (the loop's end state is in the frame).
bool __cdecl InfluenceLoop(BYTE* ebp) {
    const RoundToZero mode;
    if (!mode.exact()) return false;
    const LoopState s = ReadLoopState(ebp);
    if (!g_checking) {
        RunInfluences(s, nullptr);
        *reinterpret_cast<const Influence**>(ebp + kPairPtr) = s.end;
        return true;
    }
    // Check mode: run ours (recording what changed), put the buffers back as they were, time a second run without the recording, put them
    // back again and let the game's loop run (the rounding mode is the game's again when this function returns); the exit hook compares.
    g_journal.clear();
    RunInfluences(s, &g_journal);
    auto restore = [&] {
        for (auto j = g_journal.rbegin(); j != g_journal.rend(); ++j) {
            std::memcpy(s.positions + 3 * j->vertex, j->before, 12);
            std::memcpy(s.frames + 9 * j->vertex, j->before + 3, 36);
        }
    };
    restore();
    const unsigned long long t0 = __rdtsc();
    RunInfluences(s, nullptr);
    g_check.cyclesOurs += __rdtsc() - t0;
    restore();
    g_armed = true;
    g_loopStart = __rdtsc();
    return false;
}

#ifdef __clang__
#pragma clang attribute pop
#endif

// Check mode, at the loop's exit: the game's loop has run; compare its buffers with what ours produced for the same pairs.
void __cdecl AfterLoop(BYTE* ebp) {
    if (!g_armed) return;
    g_armed = false;
    g_check.cyclesGame += __rdtsc() - g_loopStart;
    const LoopState s = ReadLoopState(ebp);
    g_check.pairs += static_cast<long>(g_journal.size());
    ++g_check.loops;
    ++g_check.sizes[std::min<size_t>(g_journal.size(), 15)];
    std::vector<DWORD> seen;   // a vertex that occurs twice: only its last pair's result is what the buffers hold
    for (auto j = g_journal.rbegin(); j != g_journal.rend(); ++j) {
        if (std::find(seen.begin(), seen.end(), j->vertex) != seen.end()) continue;
        seen.push_back(j->vertex);
        ++g_check.compared;
        if (std::memcmp(s.positions + 3 * j->vertex, j->after, 12) != 0 || std::memcmp(s.frames + 9 * j->vertex, j->after + 3, 36) != 0) {
            if (++g_check.different <= 4)
                ds2::log().Write("skinning check: vertex %lu differs: game position %.9g %.9g %.9g ours %.9g %.9g %.9g, frame[0] game %.9g ours %.9g, before %.9g %.9g %.9g",
                                 j->vertex, s.positions[3 * j->vertex], s.positions[3 * j->vertex + 1], s.positions[3 * j->vertex + 2], j->after[0], j->after[1], j->after[2],
                                 s.frames[9 * j->vertex], j->after[3], j->before[0], j->before[1], j->before[2]);
        }
    }
    if (g_check.loops % 20000 == 1) {
        long big = 0;
        for (int i = 9; i < 16; ++i) big += g_check.sizes[i];
        ds2::log().Write("skinning check: %ld influence loops (%ld with 1 pair, %ld with 9 or more), %ld pairs, %ld vertices compared, %ld differ; cycles per pair: game %.1f, ours %.1f (rdtsc, overhead included)",
                         g_check.loops, g_check.sizes[1], big, g_check.pairs, g_check.compared, g_check.different, double(g_check.cyclesGame) / g_check.pairs,
                         double(g_check.cyclesOurs) / g_check.pairs);
    }
}

// The thunks, written as machine code (a call to the C++ function and the jumps around it); returns false if memory is not to be had.
// entry:  call <bone matrix builder>; push ebp; call InfluenceLoop; add esp,4; test al,al; jz +5; jmp exit; jmp start
// leave:  push ebp; call AfterLoop; add esp,4; mov eax,[ebp-8]; mov esi,[ebp-0x60]; jmp exit+6          (check mode only)
// The entry thunk takes the place of the call that builds the bone's matrix just before the loop (the loop's own first instruction is the
// target of its back edge, so it cannot be patched).
bool InstallLoop(DWORD start, DWORD loopExit, bool check) {
    BYTE* b = static_cast<BYTE*>(VirtualAlloc(nullptr, 96, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!b) return false;
    auto rel = [](BYTE* at, DWORD target) {
        const LONG r = static_cast<LONG>(target - (reinterpret_cast<DWORD>(at) + 4));
        std::memcpy(at, &r, 4);
    };
    const DWORD site = start - kLoopCallBack;
    const BYTE* call = reinterpret_cast<const BYTE*>(site);
    const DWORD builder = site + 5 + *reinterpret_cast<const LONG*>(call + 1);
    const BYTE entryCode[] = {0xE8, 0, 0, 0, 0, 0x55, 0xE8, 0, 0, 0, 0, 0x83, 0xC4, 0x04, 0x84, 0xC0, 0x74, 0x05, 0xE9, 0, 0, 0, 0, 0xE9, 0, 0, 0, 0};
    std::memcpy(b, entryCode, sizeof(entryCode));
    rel(b + 1, builder);
    rel(b + 7, reinterpret_cast<DWORD>(InfluenceLoop));
    rel(b + 19, loopExit);
    rel(b + 24, start);
    BYTE* leave = b + 48;
    const BYTE leaveCode[] = {0x55, 0xE8, 0, 0, 0, 0, 0x83, 0xC4, 0x04, 0x8B, 0x45, 0xF8, 0x8B, 0x75, 0xA0, 0xE9, 0, 0, 0, 0};
    std::memcpy(leave, leaveCode, sizeof(leaveCode));
    rel(leave + 2, reinterpret_cast<DWORD>(AfterLoop));
    rel(leave + 16, loopExit + sizeof(kLoopExit));
    FlushInstructionCache(GetCurrentProcess(), b, 96);
    if (check && !ds2::JmpReplace(loopExit, kLoopExit, sizeof(kLoopExit), leave, "skinning: influence loop exit")) return false;
    BYTE expect[5];
    std::memcpy(expect, call, 5);
    return ds2::JmpReplace(site, expect, sizeof(expect), b, "skinning: influence loop");
}

}  // namespace

void InstallFastSkinning() {
    const DWORD call = ds2::FindUnique(kLoopCallPattern);
    if (!call) {
        ds2::log().Write("SKIP fast skinning: the deformer's influence loop was not found");
        return;
    }
    const DWORD loopStart = call + kBeforeCall - kLoopStartToCall, loopExit = loopStart + kLoopStartToExit;
    if (std::memcmp(reinterpret_cast<const void*>(loopStart), kLoopHead, sizeof(kLoopHead)) != 0 ||
        std::memcmp(reinterpret_cast<const void*>(loopStart - sizeof(kLoopPre)), kLoopPre, sizeof(kLoopPre)) != 0 ||
        *reinterpret_cast<const BYTE*>(loopStart - kLoopCallBack) != 0xE8 ||
        std::memcmp(reinterpret_cast<const void*>(loopExit), kLoopExit, sizeof(kLoopExit)) != 0) {
        ds2::log().Write("SKIP fast skinning: the code around the influence loop does not look as expected");
        return;
    }
    const bool check = GetEnvironmentVariableA("DS2_SKIN_CHECK", nullptr, 0) != 0;
    g_checking = check;
    const bool done = InstallLoop(loopStart, loopExit, check);
    ds2::log().Write("fast skinning: influence loop at %08X %s%s", loopStart, done ? "replaced" : "left alone", check ? ", checking against the game's loop" : "");
}
