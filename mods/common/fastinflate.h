// Unpacks one whole zlib stream (RFC 1950 / 1951) from memory to memory. The game's zlib 1.1.4 is made for streams that arrive piece by piece:
// it writes through a 32 KB window of its own, copies from there and allocates its state anew for every block. The game's archives hold every
// block whole, with its size known, so none of that is needed.
//
// InflateAll returns the number of bytes written, or -1 for anything that is not a complete, correct stream that fits (also a wrong checksum):
// the caller then lets the game's own code run, which reports the error the way it always did. It never writes outside `out` and never reads
// outside `in`, whatever the data (test: mods/common/test/fastinflate_test.cpp).
#pragma once
#include <windows.h>
#include <emmintrin.h>
#include <cstring>

namespace ds2 {

// clang-cl (the release build) compiles 32-bit code without SSE unless a function asks for it.
#ifdef __clang__
#pragma clang attribute push(__attribute__((target("sse2"))), apply_to = function)
#endif
namespace inflate {

// A table entry: bits 0-7 the code's length, 8-12 the number of extra bits, 13-15 the kind, 16-31 the literal / base value / subtable start.
constexpr DWORD kLiteral = 0x8000, kEnd = 0x4000, kSub = 0x2000;
constexpr int kLitBits = 11, kDistBits = 9, kMaxBits = 15;

struct Tables {
    DWORD lit[(1 << kLitBits) + 2048];
    DWORD dist[(1 << kDistBits) + 1024];
};

inline DWORD Reverse(DWORD code, int n) {
    DWORD r = 0;
    while (n--) r = r << 1 | (code & 1), code >>= 1;
    return r;
}

// Fills the table for the code lengths; false for lengths that are no complete code (one single distance code of one bit is allowed).
template <class ValueOf>
bool Build(DWORD* table, size_t room, int root, const BYTE* lens, int n, bool oneAllowed, ValueOf valueOf) {
    int count[kMaxBits + 1] = {}, used = 0;
    for (int i = 0; i < n; ++i) ++count[lens[i]];
    used = n - count[0];
    count[0] = 0;
    int left = 1;
    DWORD next[kMaxBits + 2] = {};
    for (int l = 1; l <= kMaxBits; ++l) {
        left = left * 2 - count[l];
        if (left < 0) return false;
        next[l + 1] = (next[l] + count[l]) << 1;
    }
    if (left > 0 && !(oneAllowed && (used == 0 || (used == 1 && count[1] == 1)))) return false;
    const DWORD mask = (1u << root) - 1;
    std::memset(table, 0, sizeof(DWORD) << root);   // 0: no such code
    BYTE longest[1 << kLitBits] = {};
    DWORD codes[320];
    for (int i = 0; i < n; ++i) {
        const int l = lens[i];
        if (!l) continue;
        const DWORD c = codes[i] = Reverse(next[l]++, l);
        if (l > root && longest[c & mask] < l) longest[c & mask] = static_cast<BYTE>(l);
    }
    size_t end = size_t(1) << root;
    for (int i = 0; i < n; ++i) {
        const int l = lens[i];
        if (!l) continue;
        const DWORD value = valueOf(i);
        if (l <= root) {
            for (DWORD c = codes[i]; c <= mask; c += 1u << l) table[c] = value | l;
            continue;
        }
        const DWORD prefix = codes[i] & mask;
        const int bits = longest[prefix] - root;
        if (!table[prefix]) {
            if (end + (size_t(1) << bits) > room) return false;
            table[prefix] = static_cast<DWORD>(end) << 16 | kSub | static_cast<DWORD>(bits) << 8 | root;
            std::memset(table + end, 0, sizeof(DWORD) << bits);
            end += size_t(1) << bits;
        }
        DWORD* sub = table + (table[prefix] >> 16);
        for (DWORD c = codes[i] >> root; c < 1u << bits; c += 1u << (l - root)) sub[c] = value | (l - root);
    }
    return true;
}

inline DWORD LitValue(int s) {
    static constexpr WORD base[31] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr BYTE extra[31] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    if (s < 256) return static_cast<DWORD>(s) << 16 | kLiteral;
    if (s == 256) return kEnd;
    return s < 286 ? static_cast<DWORD>(base[s - 257]) << 16 | static_cast<DWORD>(extra[s - 257]) << 8 : 0;   // 286, 287: base 0, refused when used
}

inline DWORD DistValue(int s) {
    static constexpr WORD base[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                      193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    return s < 30 ? static_cast<DWORD>(base[s]) << 16 | static_cast<DWORD>(s < 4 ? 0 : s / 2 - 1) << 8 : 0;
}

inline DWORD Adler32(const BYTE* p, size_t n) {
    DWORD a = 1, b = 0;
    const __m128i zero = _mm_setzero_si128();
    const __m128i high = _mm_set_epi16(9, 10, 11, 12, 13, 14, 15, 16), low = _mm_set_epi16(1, 2, 3, 4, 5, 6, 7, 8);
    while (n) {
        size_t k = n < 5552 ? n : 5552;   // the most bytes before b can overflow
        n -= k;
        if (k >= 16) {
            __m128i va = zero, vb = zero, sums = zero;   // sum of the bytes; weighted sum in the block; sum of `va` before each block
            const size_t blocks = k / 16;
            for (size_t i = 0; i < blocks; ++i, p += 16) {
                const __m128i x = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
                sums = _mm_add_epi32(sums, va);
                va = _mm_add_epi32(va, _mm_sad_epu8(x, zero));
                vb = _mm_add_epi32(vb, _mm_add_epi32(_mm_madd_epi16(_mm_unpacklo_epi8(x, zero), high), _mm_madd_epi16(_mm_unpackhi_epi8(x, zero), low)));
            }
            const auto total = [](__m128i v) {
                DWORD d[4];
                _mm_storeu_si128(reinterpret_cast<__m128i*>(d), v);
                return d[0] + d[1] + d[2] + d[3];
            };
            b += static_cast<DWORD>(a * blocks * 16 + total(sums) * 16 + total(vb));
            a += total(va);
            k -= blocks * 16;
        }
        while (k--) b += a += *p++;
        a %= 65521, b %= 65521;
    }
    return b << 16 | a;
}

constexpr size_t kPad = 16;   // readable bytes the decoder wants behind the packed data (their value does not matter)

// `in` must have kPad readable bytes behind it and must not overlap `out`.
inline int Decode(BYTE* const out, size_t outSize, const BYTE* const in, size_t inSize, Tables& t) {
    if (inSize < 6 || (in[0] & 15) != 8 || in[0] >> 4 > 7 || (in[0] << 8 | in[1]) % 31 || (in[1] & 0x20)) return -1;
    const BYTE *p = in + 2, *const inEnd = in + inSize;
    BYTE *o = out, *const outEnd = out + outSize;
    DWORD bits = 0;
    int have = 0;
    // After Fill at least 24 bits are there. Bits from behind the data are found out by Over().
    const auto fill = [&] {
        DWORD v;
        std::memcpy(&v, p, 4);
        bits |= v << have;
        const int k = (31 - have) >> 3;
        p += k, have += k * 8;
    };
    const auto take = [&](int n) {
        const DWORD v = bits & ((1u << n) - 1);
        bits >>= n, have -= n;
        return v;
    };
    const auto over = [&] { return p - (have >> 3) > inEnd; };
    for (bool last = false; !last;) {
        if (over()) return -1;
        fill();
        last = take(1) != 0;
        const DWORD kind = take(2);
        if (kind == 3) return -1;
        if (kind == 0) {
            take(have & 7);
            p -= have >> 3, bits = 0, have = 0;   // back to the first byte not used yet
            if (inEnd - p < 4) return -1;
            const DWORD n = p[0] | p[1] << 8;
            if ((n ^ 0xFFFF) != static_cast<DWORD>(p[2] | p[3] << 8)) return -1;
            p += 4;
            if (static_cast<DWORD>(inEnd - p) < n || static_cast<DWORD>(outEnd - o) < n) return -1;
            std::memcpy(o, p, n);
            p += n, o += n;
            continue;
        }
        BYTE lens[320] = {};
        int nLit = 288, nDist = 32;
        if (kind == 1) {
            for (int i = 0; i < 288; ++i) lens[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            for (int i = 0; i < 32; ++i) lens[288 + i] = 5;
        } else {
            static constexpr BYTE order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            nLit = take(5) + 257, nDist = take(5) + 1;
            const int nLen = take(4) + 4;
            if (nLit > 286 || nDist > 30) return -1;
            BYTE cl[19] = {};
            for (int i = 0; i < nLen; ++i) {
                if (have < 3) fill();
                cl[order[i]] = static_cast<BYTE>(take(3));
            }
            if (!Build(t.dist, 1 << 7, 7, cl, 19, false, [](int s) { return static_cast<DWORD>(s) << 16 | kLiteral; })) return -1;
            for (int i = 0; i < nLit + nDist;) {
                if (over()) return -1;
                fill();
                const DWORD e = t.dist[bits & 127];
                if (!e) return -1;
                take(e & 0xFF);
                const int s = e >> 16;
                if (s < 16) {
                    lens[i++] = static_cast<BYTE>(s);
                    continue;
                }
                if (s == 16 && !i) return -1;
                const BYTE v = s == 16 ? lens[i - 1] : 0;
                int n = s == 16 ? 3 + take(2) : s == 17 ? 3 + take(3) : 11 + take(7);
                if (i + n > nLit + nDist) return -1;
                while (n--) lens[i++] = v;
            }
            if (!lens[256]) return -1;
        }
        if (!Build(t.lit, sizeof(t.lit) / 4, kLitBits, lens, nLit, false, LitValue)) return -1;
        if (!Build(t.dist, sizeof(t.dist) / 4, kDistBits, lens + nLit, nDist, true, DistValue)) return -1;
        for (;;) {
            if (over()) return -1;
            fill();
            DWORD e = t.lit[bits & ((1 << kLitBits) - 1)];
            if ((e & kLiteral) && outEnd - o >= 2) {   // up to two literals from one fill: 11 + 11 bits
                take(e & 0xFF);
                *o++ = static_cast<BYTE>(e >> 16);
                e = t.lit[bits & ((1 << kLitBits) - 1)];
                if (e & kLiteral) {
                    take(e & 0xFF);
                    *o++ = static_cast<BYTE>(e >> 16);
                    continue;
                }
                fill();
            }
            if (e & kSub) {
                take(kLitBits);
                e = t.lit[(e >> 16) + (bits & ((1u << (e >> 8 & 31)) - 1))];
            }
            take(e & 0xFF);
            if (e & kLiteral) {
                if (o == outEnd) return -1;
                *o++ = static_cast<BYTE>(e >> 16);
                continue;
            }
            if (e & kEnd) break;
            size_t len = (e >> 16) + take(e >> 8 & 31);
            if (!(e >> 16)) return -1;   // no such code
            fill();
            e = t.dist[bits & ((1 << kDistBits) - 1)];
            if (e & kSub) {
                take(kDistBits);
                e = t.dist[(e >> 16) + (bits & ((1u << (e >> 8 & 31)) - 1))];
            }
            if (!(e >> 16)) return -1;
            take(e & 0xFF);
            fill();
            const size_t dist = (e >> 16) + take(e >> 8 & 31);
            if (dist > static_cast<size_t>(o - out) || len > static_cast<size_t>(outEnd - o)) return -1;
            const BYTE* from = o - dist;
            if (dist >= 16 && static_cast<size_t>(outEnd - o) >= len + 16) {   // 16 at a time, up to 15 bytes too far
                BYTE* to = o;
                o += len;
                do {
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(to), _mm_loadu_si128(reinterpret_cast<const __m128i*>(from)));
                    to += 16, from += 16;
                } while (to < o);
            } else if (dist == 1) {
                std::memset(o, *from, len);
                o += len;
            } else {
                while (len--) *o++ = *from++;
            }
        }
    }
    take(have & 7);
    p -= have >> 3;
    if (inEnd - p < 4) return -1;
    const DWORD sum = static_cast<DWORD>(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3];
    return sum == Adler32(out, o - out) ? static_cast<int>(o - out) : -1;
}

}  // namespace inflate

// The working memory of one thread at a time: the tables and a copy of the packed data (the game reads that into the end of the output buffer).
struct Inflater {
    inflate::Tables tables;
    BYTE* copy = nullptr;
    size_t room = 0;
    bool copied = false;   // the last call got as far as the copy
    ~Inflater() { delete[] copy; }

    int All(BYTE* out, size_t outSize, const BYTE* in, size_t inSize) {
        copied = false;
        if (inSize > 64u << 20) return -1;
        if (room < inSize + inflate::kPad) {
            delete[] copy;
            room = inSize + inflate::kPad + 32768;
            copy = new BYTE[room];
        }
        std::memcpy(copy, in, inSize);
        std::memset(copy + inSize, 0, inflate::kPad);
        copied = true;
        return inflate::Decode(out, outSize, copy, inSize, tables);
    }
    // The packed data of a call that failed, as it was before.
    const BYTE* Packed(const BYTE* in) const { return copied ? copy : in; }
};

#ifdef __clang__
#pragma clang attribute pop
#endif

}  // namespace ds2
