// DS2Fixes, the Storage Vault page store: zlib + base64 text form of a stored page. See vault_store.h.
// The deflate and inflate here are written from RFC 1950/1951 (public); nothing is copied from the game.
#include "vault_store.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace vault {
namespace {

// ---- checksums -----------------------------------------------------------------------------------------------------
uint32_t Crc32(const unsigned char* p, size_t n) {
    static uint32_t table[256];
    static bool made = false;
    if (!made) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        made = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

uint32_t Adler32(const unsigned char* p, size_t n) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; ++i) {
        a = (a + p[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

// ---- deflate: fixed Huffman code, greedy matching through a hash of 3 bytes ------------------------------------------
const uint16_t kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

struct BitOut {
    std::vector<unsigned char>& out;
    uint32_t acc = 0;
    int nbits = 0;
    explicit BitOut(std::vector<unsigned char>& o) : out(o) {}
    void Bits(uint32_t v, int n) {   // LSB first
        acc |= v << nbits;
        nbits += n;
        while (nbits >= 8) { out.push_back(static_cast<unsigned char>(acc & 0xFF)); acc >>= 8; nbits -= 8; }
    }
    void Code(uint32_t code, int len) {   // Huffman codes go MSB first
        uint32_t r = 0;
        for (int i = 0; i < len; ++i) r |= ((code >> i) & 1) << (len - 1 - i);
        Bits(r, len);
    }
    void Flush() { if (nbits) { out.push_back(static_cast<unsigned char>(acc & 0xFF)); acc = 0; nbits = 0; } }
};

void PutLiteralOrLength(BitOut& b, int sym) {
    if (sym < 144) b.Code(0x30 + sym, 8);
    else if (sym < 256) b.Code(0x190 + (sym - 144), 9);
    else if (sym < 280) b.Code(sym - 256, 7);
    else b.Code(0xC0 + (sym - 280), 8);
}

std::vector<unsigned char> ZlibCompress(const unsigned char* d, size_t n) {
    std::vector<unsigned char> out;
    out.push_back(0x78);
    out.push_back(0x9C);
    BitOut b(out);
    b.Bits(1, 1);   // final block
    b.Bits(1, 2);   // fixed Huffman
    const size_t kHash = 1 << 15;
    std::vector<int> head(kHash, -1), prev(n ? n : 1, -1);
    auto hash = [&](size_t i) { return ((d[i] << 10) ^ (d[i + 1] << 5) ^ d[i + 2]) & (kHash - 1); };
    size_t i = 0;
    while (i < n) {
        int bestLen = 0, bestDist = 0;
        if (i + 3 <= n) {
            int cand = head[hash(i)];
            for (int tries = 0; cand >= 0 && tries < 64 && i - cand <= 32768; ++tries, cand = prev[cand]) {
                int len = 0;
                while (i + len < n && len < 258 && d[cand + len] == d[i + len]) ++len;
                if (len > bestLen) { bestLen = len; bestDist = static_cast<int>(i - cand); if (len == 258) break; }
            }
        }
        size_t step = 1;
        if (bestLen >= 3) {
            int lc = 28;
            while (kLenBase[lc] > bestLen) --lc;
            PutLiteralOrLength(b, 257 + lc);
            b.Bits(bestLen - kLenBase[lc], kLenExtra[lc]);
            int dc = 29;
            while (kDistBase[dc] > bestDist) --dc;
            b.Code(dc, 5);
            b.Bits(bestDist - kDistBase[dc], kDistExtra[dc]);
            step = bestLen;
        } else {
            PutLiteralOrLength(b, d[i]);
        }
        for (size_t k = 0; k < step; ++k, ++i) {
            if (i + 3 <= n) { size_t h = hash(i); prev[i] = head[h]; head[h] = static_cast<int>(i); }
        }
    }
    PutLiteralOrLength(b, 256);
    b.Flush();
    const uint32_t ad = Adler32(d, n);
    for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<unsigned char>(ad >> s));
    return out;
}

// ---- inflate (stored, fixed and dynamic blocks) ----------------------------------------------------------------------
struct BitIn {
    const unsigned char* p; size_t n; size_t pos = 0; uint32_t acc = 0; int nbits = 0; bool bad = false;
    uint32_t Bits(int need) {
        while (nbits < need) {
            if (pos >= n) { bad = true; return 0; }
            acc |= static_cast<uint32_t>(p[pos++]) << nbits;
            nbits += 8;
        }
        uint32_t v = acc & ((1u << need) - 1);
        acc >>= need;
        nbits -= need;
        return v;
    }
};

struct Huff { uint16_t count[16]; uint16_t symbol[320]; };

void BuildHuff(Huff& h, const uint8_t* lengths, int n) {
    std::memset(&h, 0, sizeof(h));
    for (int i = 0; i < n; ++i) ++h.count[lengths[i]];
    uint16_t offs[16];
    offs[1] = 0;
    for (int l = 1; l < 15; ++l) offs[l + 1] = offs[l] + h.count[l];
    for (int i = 0; i < n; ++i) if (lengths[i]) h.symbol[offs[lengths[i]]++] = static_cast<uint16_t>(i);
}

int DecodeSym(BitIn& in, const Huff& h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; ++len) {
        code |= static_cast<int>(in.Bits(1));
        if (in.bad) return -1;
        const int count = h.count[len];
        if (code - count < first) return h.symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

bool InflateCodes(BitIn& in, std::vector<unsigned char>& out, const Huff& lit, const Huff& dist) {
    for (;;) {
        int sym = DecodeSym(in, lit);
        if (sym < 0) return false;
        if (sym < 256) { out.push_back(static_cast<unsigned char>(sym)); continue; }
        if (sym == 256) return true;
        sym -= 257;
        if (sym >= 29) return false;
        const int len = kLenBase[sym] + static_cast<int>(in.Bits(kLenExtra[sym]));
        const int ds = DecodeSym(in, dist);
        if (ds < 0 || ds >= 30) return false;
        const size_t dd = kDistBase[ds] + in.Bits(kDistExtra[ds]);
        if (in.bad || dd > out.size()) return false;
        for (int k = 0; k < len; ++k) out.push_back(out[out.size() - dd]);
    }
}

bool ZlibDecompress(const unsigned char* d, size_t n, std::vector<unsigned char>& out) {
    if (n < 6 || (d[0] & 0x0F) != 8 || ((d[0] << 8) | d[1]) % 31 != 0) return false;
    BitIn in{d + 2, n - 2 - 4};
    for (bool last = false; !last;) {
        last = in.Bits(1) != 0;
        const uint32_t type = in.Bits(2);
        if (in.bad) return false;
        if (type == 0) {
            in.acc = 0; in.nbits = 0;
            if (in.pos + 4 > in.n) return false;
            const size_t len = in.p[in.pos] | (in.p[in.pos + 1] << 8);
            in.pos += 4;
            if (in.pos + len > in.n) return false;
            out.insert(out.end(), in.p + in.pos, in.p + in.pos + len);
            in.pos += len;
        } else if (type == 1) {
            uint8_t l[288];
            int i = 0;
            for (; i < 144; ++i) l[i] = 8;
            for (; i < 256; ++i) l[i] = 9;
            for (; i < 280; ++i) l[i] = 7;
            for (; i < 288; ++i) l[i] = 8;
            Huff lit, dist;
            BuildHuff(lit, l, 288);
            uint8_t dl[30];
            std::memset(dl, 5, sizeof(dl));
            BuildHuff(dist, dl, 30);
            if (!InflateCodes(in, out, lit, dist)) return false;
        } else if (type == 2) {
            const int nlen = static_cast<int>(in.Bits(5)) + 257, ndist = static_cast<int>(in.Bits(5)) + 1, ncode = static_cast<int>(in.Bits(4)) + 4;
            if (nlen > 286 || ndist > 30) return false;
            static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            uint8_t lengths[320] = {};
            for (int i = 0; i < ncode; ++i) lengths[order[i]] = static_cast<uint8_t>(in.Bits(3));
            Huff lencode;
            BuildHuff(lencode, lengths, 19);
            int idx = 0;
            uint8_t all[320] = {};
            while (idx < nlen + ndist) {
                int sym = DecodeSym(in, lencode);
                if (sym < 0) return false;
                if (sym < 16) { all[idx++] = static_cast<uint8_t>(sym); continue; }
                int rep, val = 0;
                if (sym == 16) { if (!idx) return false; val = all[idx - 1]; rep = 3 + static_cast<int>(in.Bits(2)); }
                else if (sym == 17) rep = 3 + static_cast<int>(in.Bits(3));
                else rep = 11 + static_cast<int>(in.Bits(7));
                if (idx + rep > nlen + ndist) return false;
                while (rep--) all[idx++] = static_cast<uint8_t>(val);
            }
            Huff lit, dist;
            BuildHuff(lit, all, nlen);
            BuildHuff(dist, all + nlen, ndist);
            if (!InflateCodes(in, out, lit, dist)) return false;
        } else {
            return false;
        }
        if (in.bad) return false;
    }
    return true;
}

// ---- base64 --------------------------------------------------------------------------------------------------------
const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string B64Encode(const std::vector<unsigned char>& d) {
    std::string s;
    s.reserve((d.size() + 2) / 3 * 4);
    for (size_t i = 0; i < d.size(); i += 3) {
        const uint32_t v = (d[i] << 16) | (i + 1 < d.size() ? d[i + 1] << 8 : 0) | (i + 2 < d.size() ? d[i + 2] : 0);
        s += kB64[(v >> 18) & 63];
        s += kB64[(v >> 12) & 63];
        s += i + 1 < d.size() ? kB64[(v >> 6) & 63] : '=';
        s += i + 2 < d.size() ? kB64[v & 63] : '=';
    }
    return s;
}

bool B64Decode(const char* s, size_t n, std::vector<unsigned char>& out) {
    int val = 0, bits = -8;
    for (size_t i = 0; i < n; ++i) {
        const char* p = s[i] == '=' ? nullptr : std::strchr(kB64, s[i]);
        if (s[i] == '=') break;
        if (!p || !s[i]) return false;
        val = (val << 6) | static_cast<int>(p - kB64);
        bits += 6;
        if (bits >= 0) { out.push_back(static_cast<unsigned char>((val >> bits) & 0xFF)); bits -= 8; }
    }
    return true;
}

}  // namespace

std::string Encode(const unsigned char* data, size_t n) {
    char head[64];
    std::snprintf(head, sizeof(head), "v1|%u|%08x|", static_cast<unsigned>(n), Crc32(data, n));
    return std::string(head) + B64Encode(ZlibCompress(data, n));
}

bool Decode(const char* text, std::vector<unsigned char>& raw) {
    raw.clear();
    if (!text || std::strncmp(text, "v1|", 3) != 0) return false;
    const char* p = text + 3;
    char* end = nullptr;
    const unsigned long len = std::strtoul(p, &end, 10);
    if (end == p || *end != '|' || len > (256u << 20)) return false;
    p = end + 1;
    const unsigned long crc = std::strtoul(p, &end, 16);
    if (end != p + 8 || *end != '|') return false;
    p = end + 1;
    std::vector<unsigned char> z;
    if (!B64Decode(p, std::strlen(p), z) || !ZlibDecompress(z.data(), z.size(), raw) || raw.size() != len || Crc32(raw.data(), raw.size()) != crc) {
        raw.clear();
        return false;
    }
    return true;
}

}  // namespace vault
