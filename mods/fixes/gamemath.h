// Shared by the replacements of the game's vertex loops (skinning.cpp, corners.cpp): the game's arithmetic with SSE.
// The game runs its x87 unit with 24-bit precision and rounding toward zero, so SSE gives the same bits if it does the same operations in the
// same order and rounds toward zero as well. Users with clang need the "sse2" target (see there).
#pragma once
#include <intrin.h>
#include <xmmintrin.h>

namespace ds2::gamemath {

#ifdef __clang__
#pragma clang attribute push(__attribute__((target("sse2"))), apply_to = function)
#endif

// While one of our functions computes: the SSE unit rounds toward zero, and only if the x87 unit is in the game's usual mode (24 bits, toward
// zero; early in a load it is still in the default mode) is that the same arithmetic. Outside our functions the MXCSR is the game's.
class RoundToZero {
public:
    RoundToZero() : saved_(_mm_getcsr()), exact_((ControlWord() & 0x0F00) == 0x0C00) {   // precision control 00 = 24 bits, rounding control 11 = toward zero
        if (exact_) _mm_setcsr(saved_ | 0x6000);
    }
    ~RoundToZero() {
        if (exact_) _mm_setcsr(saved_);
    }
    RoundToZero(const RoundToZero&) = delete;
    RoundToZero& operator=(const RoundToZero&) = delete;
    bool exact() const { return exact_; }

private:
    static unsigned short ControlWord() {
        unsigned short cw;
        __asm fnstcw cw
        return cw;
    }
    unsigned saved_;
    bool exact_;
};

inline __m128 Load3(const float* p) { return _mm_movelh_ps(_mm_loadl_pi(_mm_setzero_ps(), reinterpret_cast<const __m64*>(p)), _mm_load_ss(p + 2)); }
inline void Store3(float* p, __m128 v) {
    _mm_storel_pi(reinterpret_cast<__m64*>(p), v);
    _mm_store_ss(p + 2, _mm_movehl_ps(v, v));
}

#ifdef __clang__
#pragma clang attribute pop
#endif

}  // namespace ds2::gamemath
