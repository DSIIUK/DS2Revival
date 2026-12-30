// DS2Fixes: AVX2 directional vertex lighting ([Fixes] FastLighting = 1, default on since 1.6.3).
//
// The game's lighting routine for character meshes (docs/analysis/main-thread-profile.md: 3.7-7.4% of the main thread) is an SSE2 loop that
// lights four vertices per step (a dot product of the light direction with each vertex normal, a scale, a clamp, and an integer colour
// blend into the vertex colour at +0xC of 24-byte vertices) and a scalar x87 tail. Every step works on its own four vertices, so eight
// vertices can run through the very same operations in the two halves of a 256-bit register. This replaces the routine's one call site
// with a function that does that, and hands whatever is left to the game's own routine.
//
// Same results, bit for bit, by construction: the operations are the game's, in the game's order (every product and sum separate, no FMA;
// the cross-vertex step is the game's (x + y) + z; rounding of the float-to-int conversions follows the current MXCSR, as the game's does);
// the 256-bit forms used all work inside each 128-bit half, so each half is the game's four-vertex step. The constants are read from the
// game's own constant block at every call (the addresses are taken from the routine's code). The split between the vectorised part and the
// game's tail is the same as the game's: the game vectorises the largest multiple of 4 that leaves at least one vertex (a block reads 4 bytes
// past its last normal), we take blocks of 8 only while a ninth vertex exists, which keeps every block inside the game's vectorised range, and
// give the rest (starting at a multiple of 8) to the game's routine, which splits it exactly as it would have split the whole.
// DS2_LIGHT_CHECK=1 runs ours and the game's routine on a copy of the vertex range every call, compares every byte and times both (rdtsc).
// Used only when the CPU and the OS support AVX2 (CPUID + XGETBV); otherwise the game's call is left alone.
#include "../common/plugin.h"
#include "rel32.h"
#include <immintrin.h>
#include <intrin.h>
#include <vector>
#include <cstring>

namespace {

constexpr DWORD kCallSite = 0x544DE3;        // Steam: the one call of the lighting routine (from the vertex lighting caller)
constexpr DWORD kRoutine = 0x53D5F0;         // Steam: the routine
// The routine's prologue, to recognise it: push ebx; mov ebx,esp; sub esp,8; and esp,-16; add esp,4; push ebp; mov ebp,[ebx+4]; ...
constexpr char kRoutinePattern[] = "53 8B DC 83 EC 08 83 E4 F0 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 81 EC A8 00 00 00 A1 ?? ?? ?? ?? 89 45 FC 56 57 F3 0F 10 43 0C";
// The call site: ... push edx; push esi; sub esp,0xC; mov edx,esp; mov [edx],eax; mov eax,[ebp-0x2C]; mov [edx+4],eax; mov eax,[ebp-0x28]; push ecx; mov [edx+8],eax; call
constexpr char kCallPattern[] = "52 56 83 EC 0C 8B D4 89 02 8B 45 D4 89 42 04 8B 45 D8 51 89 42 08 E8 ?? ?? ?? ?? 83 C4 20";
constexpr DWORD kPatternToCall = 22;         // offset of the E8 in kCallPattern

// The 16-byte constants the SSE loop uses, as operands of its instructions: offset of the 4-byte address inside the routine and the
// instruction bytes in front of it (checked before the address is trusted).
struct ConstRef { DWORD off; BYTE prefix[4]; BYTE prefixLen; };
constexpr ConstRef kRefs[] = {
    {0x152, {0x0F, 0x28, 0x1D}, 3},        // movaps xmm3,[c]      clamp
    {0x15F, {0x0F, 0x28, 0x05}, 3},        // movaps xmm0,[c]
    {0x173, {0x0F, 0x28, 0x15}, 3},        // movaps xmm2,[c]
    {0x17B, {0x66, 0x0F, 0x66, 0x05}, 4},  // pcmpgtd xmm0,[c]     zero
    {0x189, {0x66, 0x0F, 0x6F, 0x0D}, 4},  // movdqa xmm1,[c]
    {0x1D2, {0x66, 0x0F, 0x6F, 0x15}, 4},  // movdqa xmm2,[c]
    {0x1DE, {0x66, 0x0F, 0x6F, 0x35}, 4},  // movdqa xmm6,[c]
    {0x21C, {0x66, 0x0F, 0x6F, 0x1D}, 4},  // movdqa xmm3,[c]
    {0x258, {0x66, 0x0F, 0x6F, 0x25}, 4},  // movdqa xmm4,[c]
    {0x281, {0x66, 0x0F, 0x6F, 0x1D}, 4},  // movdqa xmm3,[c]
    {0x29D, {0x66, 0x0F, 0xDB, 0x25}, 4},  // pand xmm4,[c]
    {0x2B1, {0x66, 0x0F, 0xEF, 0x2D}, 4},  // pxor xmm5,[c]
    {0x2C1, {0x66, 0x0F, 0x6F, 0x2D}, 4},  // movdqa xmm5,[c]
    {0x2CD, {0x66, 0x0F, 0x6F, 0x2D}, 4},  // movdqa xmm5,[c]
};
enum { kClamp, kMul1, kMul2, kZero, kMaskB, kAdd1, kMaskF, kAdd2, kOldMask, kMaskE, kMaskA, kNot, kMaskD, kMaskC, kRefCount };
static_assert(sizeof(kRefs) / sizeof(kRefs[0]) == kRefCount, "refs");

using LightFn = void(__cdecl*)(int n, float dx, float dy, float dz, const float* normals, BYTE* out, DWORD colour, float scale);
LightFn g_game;                       // the game's routine
const void* g_const[kRefCount];       // the game's constant block entries
bool g_checking;

struct Check {
    long long calls, vertices, bytesDifferent, callsDifferent, cyclesGame, cyclesOurs, vectorVertices;
} g_check;

// clang-cl (the release build, tools/ci_build.py) needs the instruction set named where it is used. It is given to these functions only, never
// to the whole file: everything else here, and every inline function of a header that the linker may take from this file for the whole plugin,
// has to run on a processor without AVX2.
// Lighting() is one of them although it computes nothing itself: Clang gives a private function that has SSE its float arguments in registers and
// expects them on the stack from a caller without it (crash in the first CI-style build). Lighting() is only installed when the CPU has AVX2.
#ifdef __clang__
#pragma clang attribute push(__attribute__((target("avx2"))), apply_to = function)
#endif

inline __m256 Wide(const void* p) { return _mm256_broadcast_ps(static_cast<const __m128*>(p)); }
inline __m256i WideI(const void* p) { return _mm256_broadcastsi128_si256(*static_cast<const __m128i*>(p)); }

// The game's four-vertex step on two groups of four (vertices 0-3 in the low half, 4-7 in the high half).
inline void Block8(const float* nrm, BYTE* out, __m256 light, __m256 scale, __m256i colour, __m256i colourHi) {
    const __m256 kClampV = Wide(g_const[kClamp]), kMul1V = Wide(g_const[kMul1]), kMul2V = Wide(g_const[kMul2]);
    const __m256i kz = WideI(g_const[kZero]), kB = WideI(g_const[kMaskB]), kAdd1V = WideI(g_const[kAdd1]), kF = WideI(g_const[kMaskF]),
                  kAdd2V = WideI(g_const[kAdd2]), kOld = WideI(g_const[kOldMask]), kE = WideI(g_const[kMaskE]), kA = WideI(g_const[kMaskA]),
                  vNot = WideI(g_const[kNot]), kD = WideI(g_const[kMaskD]), kC = WideI(g_const[kMaskC]);
    __m256 r[4];
    for (int k = 0; k < 4; ++k) {
        const __m256 n = _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps(nrm + 3 * k)), _mm_loadu_ps(nrm + 3 * (k + 4)), 1);
        const __m256 m = _mm256_mul_ps(light, n);
        r[k] = _mm256_add_ps(_mm256_add_ps(m, _mm256_shuffle_ps(m, m, 0x55)), _mm256_shuffle_ps(m, m, 0xAA));   // (x + y) + z in lane 0
    }
    const __m256 d = _mm256_shuffle_ps(_mm256_unpacklo_ps(r[0], r[1]), _mm256_unpacklo_ps(r[2], r[3]), 0x44);   // (d0 d1 d2 d3) per half
    const __m256i m1 = _mm256_cmpgt_epi32(_mm256_cvtps_epi32(_mm256_mul_ps(d, kMul1V)), kz);
    const __m256i inten = _mm256_cvttps_epi32(_mm256_mul_ps(_mm256_min_ps(kClampV, _mm256_mul_ps(d, scale)), kMul2V));
    const __m256i pa = _mm256_mullo_epi32(_mm256_and_si256(colour, kB), inten);
    const __m256i t1 = _mm256_add_epi32(kAdd1V, pa);
    const __m256i pb = _mm256_mullo_epi32(_mm256_and_si256(kF, colourHi), inten);
    const __m256i t2 = _mm256_add_epi32(kAdd2V, pb);
    const __m256i t1b = _mm256_add_epi32(t1, _mm256_and_si256(kB, _mm256_srli_epi32(t1, 8)));
    const __m256i u1 = _mm256_and_si256(kB, _mm256_srli_epi32(t1b, 8));
    const BYTE* oc = out + 12;
    // (put together in registers: eight small writes to memory read back as one block make the processor wait, a quarter of this function)
    const auto four = [](const BYTE* p) {
        int c[4];
        for (int i = 0; i < 4; ++i) std::memcpy(&c[i], p + 24 * i, 4);
        return _mm_unpacklo_epi64(_mm_unpacklo_epi32(_mm_cvtsi32_si128(c[0]), _mm_cvtsi32_si128(c[1])), _mm_unpacklo_epi32(_mm_cvtsi32_si128(c[2]), _mm_cvtsi32_si128(c[3])));
    };
    const __m256i old = _mm256_inserti128_si256(_mm256_castsi128_si256(four(oc)), four(oc + 96), 1);
    const __m256i r1 = _mm256_add_epi32(u1, _mm256_and_si256(old, kB));   // the vertex colour's red and blue
    const __m256i o1 = _mm256_and_si256(old, kOld);
    const __m256i t2b = _mm256_add_epi32(t2, _mm256_and_si256(kF, _mm256_srli_epi32(t2, 8)));
    const __m256i r2 = _mm256_add_epi32(_mm256_and_si256(kE, t2b), o1);
    const __m256i q1 = _mm256_cmpgt_epi32(_mm256_and_si256(r1, kA), kz);
    const __m256i v1 = _mm256_or_si256(_mm256_and_si256(_mm256_or_si256(kC, _mm256_and_si256(r1, kD)), q1), _mm256_and_si256(r1, _mm256_xor_si256(q1, vNot)));
    const __m256i q2 = _mm256_cmpgt_epi32(_mm256_and_si256(v1, kE), kz);
    const __m256i q3 = _mm256_cmpgt_epi32(_mm256_and_si256(r2, kC), kz);
    const __m256i w7 = _mm256_and_si256(_mm256_xor_si256(m1, vNot), old);
    const __m256i v2 = _mm256_or_si256(_mm256_and_si256(_mm256_or_si256(kE, _mm256_and_si256(r2, kA)), q3), _mm256_and_si256(r2, _mm256_xor_si256(q3, vNot)));
    const __m256i v3 = _mm256_or_si256(_mm256_and_si256(_mm256_or_si256(kF, _mm256_and_si256(v1, kC)), q2), _mm256_and_si256(v1, _mm256_xor_si256(q2, vNot)));
    const __m256i res = _mm256_or_si256(_mm256_and_si256(m1, _mm256_add_epi32(v3, v2)), w7);
    DWORD o[8];
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(o), res);
    for (int i = 0; i < 8; ++i) std::memcpy(out + 12 + 24 * i, &o[i], 4);
}

void RunOurs(int n, float dx, float dy, float dz, const float* normals, BYTE* out, DWORD colour, float scale) {
    int i = 0;
    if (n >= 9) {
        const __m128 l = _mm_setr_ps(dx, dy, dz, 0.0f);
        const __m256 light = _mm256_set_m128(l, l);
        const __m256 s = _mm256_set1_ps(scale);
        const __m256i c = _mm256_set1_epi32(static_cast<int>(colour));
        const __m256i c8 = _mm256_srli_epi32(c, 8);
        for (; i + 9 <= n; i += 8) Block8(normals + 3 * i, out + 24 * i, light, s, c, c8);
        _mm256_zeroupper();
    }
    if (i < n) g_game(n - i, dx, dy, dz, normals + 3 * i, out + 24 * i, colour, scale);
}

void __cdecl Lighting(int n, float dx, float dy, float dz, const float* normals, BYTE* out, DWORD colour, float scale) {
    static bool dumped;
    if (!dumped && g_checking) {
        dumped = true;
    for (int i = 0; i < kRefCount; ++i) {
        const DWORD* c = static_cast<const DWORD*>(g_const[i]);
        ds2::log().Write("lighting constant %d at %p: %08X %08X %08X %08X", i, g_const[i], c[0], c[1], c[2], c[3]);
    }
    }
    if (!g_checking) {
        RunOurs(n, dx, dy, dz, normals, out, colour, scale);
        return;
    }
    if (n <= 0) {
        g_game(n, dx, dy, dz, normals, out, colour, scale);
        return;
    }
    const size_t span = 24 * static_cast<size_t>(n - 1) + 16;   // the colours are at +0xC of each 24-byte vertex
    static thread_local std::vector<BYTE> before, ours;   // (FastCharacters=2 lights on two threads)
    before.assign(out, out + span);
    RunOurs(n, dx, dy, dz, normals, out, colour, scale);
    ours.assign(out, out + span);
    std::memcpy(out, before.data(), span);
    const unsigned long long t0 = __rdtsc();
    RunOurs(n, dx, dy, dz, normals, out, colour, scale);
    g_check.cyclesOurs += __rdtsc() - t0;
    std::memcpy(out, before.data(), span);
    const unsigned long long t1 = __rdtsc();
    g_game(n, dx, dy, dz, normals, out, colour, scale);
    g_check.cyclesGame += __rdtsc() - t1;
    ++g_check.calls;
    g_check.vertices += n;
    g_check.vectorVertices += ((n - 1) / 8) * 8;
    long different = 0;
    for (size_t i = 0; i < span; ++i) different += ours[i] != out[i];
    g_check.bytesDifferent += different;
    if (different) {
        ++g_check.callsDifferent;
        if (g_check.callsDifferent <= 4) {
            for (size_t i = 0; i < span; ++i)
                if (ours[i] != out[i]) {
                    ds2::log().Write("lighting check: n=%d differs at byte %u (vertex %u +%u): game %02X ours %02X, %ld bytes in this call", n, unsigned(i), unsigned(i / 24),
                                     unsigned(i % 24), out[i], ours[i], different);
                    const size_t v = i / 24;
                    DWORD oc, gc, uc; std::memcpy(&oc, before.data() + 24 * v + 12, 4); std::memcpy(&gc, out + 24 * v + 12, 4); std::memcpy(&uc, ours.data() + 24 * v + 12, 4);
                    ds2::log().Write("lighting check: vertex %u normal %.9g %.9g %.9g old %08X game %08X ours %08X; light %.9g %.9g %.9g colour %08X scale %.9g", unsigned(v),
                                     normals[3 * v], normals[3 * v + 1], normals[3 * v + 2], oc, gc, uc, dx, dy, dz, colour, scale);
                    break;
                }
        }
    }
    if (g_check.calls % 5000 == 1)
        ds2::log().Write("lighting check: %lld calls, %lld vertices (%lld in 8-blocks), %lld bytes differ in %lld calls; cycles per call: game %.0f, ours %.0f; per vertex: game %.2f, ours %.2f (rdtsc, overhead included)",
                         g_check.calls, g_check.vertices, g_check.vectorVertices, g_check.bytesDifferent, g_check.callsDifferent, double(g_check.cyclesGame) / g_check.calls,
                         double(g_check.cyclesOurs) / g_check.calls, double(g_check.cyclesGame) / g_check.vertices, double(g_check.cyclesOurs) / g_check.vertices);
}

#ifdef __clang__
#pragma clang attribute pop
#endif

#ifdef __clang__
#pragma clang attribute push(__attribute__((target("xsave"))), apply_to = function)
#endif
bool CpuHasAvx2() {
    int r[4];
    __cpuid(r, 0);
    if (r[0] < 7) return false;
    __cpuid(r, 1);
    const bool osxsave = (r[2] >> 27) & 1, avx = (r[2] >> 28) & 1;
    if (!osxsave || !avx) return false;
    if ((_xgetbv(0) & 6) != 6) return false;   // the OS saves the XMM and YMM state
    __cpuidex(r, 7, 0);
    return (r[1] >> 5) & 1;
}
#ifdef __clang__
#pragma clang attribute pop
#endif

}  // namespace

void InstallFastLighting() {
    if (!CpuHasAvx2()) {
        ds2::log().Write("SKIP fast lighting: the CPU or the OS has no AVX2");
        return;
    }
    const DWORD call = ds2::FindUnique(kCallPattern);
    if (!call) {
        ds2::log().Write("SKIP fast lighting: the lighting call was not found");
        return;
    }
    const DWORD site = call + kPatternToCall;
    const DWORD routine = fixes::Rel32Target(site);
    if (!ds2::FindUnique(kRoutinePattern) || ds2::FindUnique(kRoutinePattern) != routine) {
        ds2::log().Write("SKIP fast lighting: the routine at %08X does not look as expected", routine);
        return;
    }
    const BYTE* code = reinterpret_cast<const BYTE*>(routine);
    for (int i = 0; i < kRefCount; ++i) {
        const ConstRef& ref = kRefs[i];
        if (std::memcmp(code + ref.off - ref.prefixLen, ref.prefix, ref.prefixLen) != 0) {
            ds2::log().Write("SKIP fast lighting: instruction %d of the constant block does not look as expected", i);
            return;
        }
        g_const[i] = reinterpret_cast<const void*>(*reinterpret_cast<const DWORD*>(code + ref.off));
    }
    g_game = reinterpret_cast<LightFn>(routine);
    g_checking = GetEnvironmentVariableA("DS2_LIGHT_CHECK", nullptr, 0) != 0;
    const bool done = ds2::RedirectCall(site, routine, reinterpret_cast<DWORD>(&Lighting), "lighting call");
    ds2::log().Write("fast lighting: AVX2 routine for the call at %08X (game routine %08X) %s%s", site, routine, done ? "installed" : "left alone",
                     g_checking ? ", checking against the game's routine" : "");
}
