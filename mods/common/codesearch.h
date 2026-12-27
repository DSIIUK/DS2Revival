// The search for a place in the game's code by a byte pattern with wildcards ("6A 00 ?? 50"), and for the calls of a function.
//
// The plugins find their places at every start, about a hundred patterns in 7 MB of code, each searched to the end to prove that it is the only
// one. Comparing byte by byte from every position took 0.6 s of the start altogether. Here 16 positions are tested at once (SSE2, which every
// plugin needs anyway) on two bytes of the pattern: the two that are rarest in this code, by a sample counted once per plugin.
#pragma once
#include <windows.h>
#include <emmintrin.h>
#include <cstdlib>
#include <cstring>
#include <string>

namespace ds2 {

// clang-cl (the release build) compiles 32-bit code without SSE unless a function asks for it.
#ifdef __clang__
#pragma clang attribute push(__attribute__((target("sse2"))), apply_to = function)
#endif

struct Pattern {
    BYTE bytes[64];
    bool any[64];
    size_t n = 0;   // 64 at most: what follows in a longer text is not compared
};

inline Pattern ParsePattern(const char* text) {
    Pattern p;
    for (const char* c = text; *c && p.n < sizeof(p.bytes);) {
        if (*c == ' ') {
            ++c;
        } else if (c[0] == '?') {
            p.any[p.n] = true, p.bytes[p.n++] = 0;
            c += c[1] == '?' ? 2 : 1;
        } else {
            const char digits[3] = {c[0], c[1], 0};
            p.any[p.n] = false, p.bytes[p.n++] = static_cast<BYTE>(std::strtoul(digits, nullptr, 16));
            c += c[1] ? 2 : 1;
        }
    }
    return p;
}

inline bool PatternAt(const BYTE* at, const Pattern& p) {
    for (size_t k = 0; k < p.n; ++k)
        if (!p.any[k] && at[k] != p.bytes[k]) return false;
    return true;
}

// How often each byte value occurs in a sample of the block (counted again only for another block).
inline const unsigned* ByteCounts(const BYTE* start, size_t size) {
    static unsigned counts[256];
    static const BYTE* of = nullptr;
    if (of != start) {
        std::memset(counts, 0, sizeof(counts));
        for (size_t i = 0; i < size; i += 61) ++counts[start[i]];
        of = start;
    }
    return counts;
}

// Calls found(place) for every occurrence in [start, start + size), in order, until it returns false.
template <class Found>
void ForEachMatch(const BYTE* start, size_t size, const Pattern& p, Found found) {
    if (!p.n || size < p.n) return;
    const unsigned* counts = ByteCounts(start, size);
    size_t a = p.n, b = p.n;   // the rarest byte of the pattern and the next one
    for (size_t k = 0; k < p.n; ++k) {
        if (p.any[k]) continue;
        if (a == p.n || counts[p.bytes[k]] < counts[p.bytes[a]]) b = a, a = k;
        else if (b == p.n || counts[p.bytes[k]] < counts[p.bytes[b]]) b = k;
    }
    const size_t last = size - p.n;   // the last position the pattern fits at
    size_t i = 0;
    if (a != p.n) {
        if (b == p.n) b = a;
        const __m128i wantA = _mm_set1_epi8(static_cast<char>(p.bytes[a])), wantB = _mm_set1_epi8(static_cast<char>(p.bytes[b]));
        for (; i + 15 <= last; i += 16) {   // reads up to i + 15 + a, inside the block since a < n
            const __m128i isA = _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(start + i + a)), wantA);
            const __m128i isB = _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(start + i + b)), wantB);
            unsigned mask = static_cast<unsigned>(_mm_movemask_epi8(_mm_and_si128(isA, isB)));
            for (size_t k = 0; mask; ++k, mask >>= 1)
                if ((mask & 1) && PatternAt(start + i + k, p) && !found(start + i + k)) return;
        }
    }
    for (; i <= last; ++i)
        if (PatternAt(start + i, p) && !found(start + i)) return;
}

// The only occurrence in the block; nullptr if there is none or more than one.
inline const BYTE* OnlyMatch(const BYTE* start, size_t size, const Pattern& p) {
    const BYTE* only = nullptr;
    int n = 0;
    ForEachMatch(start, size, p, [&](const BYTE* at) {
        only = at;
        return ++n < 2;
    });
    return n == 1 ? only : nullptr;
}

// Calls found(site) for every `call target` (E8 rel32) in the block, in order.
template <class Found>
void ForEachCall(const BYTE* start, size_t size, DWORD target, Found found) {
    const auto test = [&](size_t i) {
        LONG rel;
        std::memcpy(&rel, start + i + 1, 4);
        const DWORD site = reinterpret_cast<DWORD>(start + i);
        if (site + 5 + static_cast<DWORD>(rel) == target) found(site);
    };
    const __m128i call = _mm_set1_epi8(static_cast<char>(0xE8));
    size_t i = 0;
    for (; i + 20 <= size; i += 16) {
        unsigned mask = static_cast<unsigned>(_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(start + i)), call)));
        for (size_t k = 0; mask; ++k, mask >>= 1)
            if (mask & 1) test(i + k);
    }
    for (; i + 5 <= size; ++i)
        if (start[i] == 0xE8) test(i);
}

#ifdef __clang__
#pragma clang attribute pop
#endif

}  // namespace ds2
