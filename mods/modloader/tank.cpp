#include "tank.h"
#include "../gltf/gltf.h"
#include <algorithm>

namespace tank {

std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

bool ReadAll(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart < (16 << 20);
    if (ok) {
        out.resize(static_cast<size_t>(size.QuadPart));
        DWORD got = 0;
        ok = out.empty() || (ReadFile(h, &out[0], static_cast<DWORD>(out.size()), &got, nullptr) && got == out.size());
    }
    CloseHandle(h);
    return ok;
}

DWORD U32(const std::string& s, size_t at, bool& bad) {
    DWORD v = 0;
    if (at + 4 <= s.size()) std::memcpy(&v, s.data() + at, 4);
    else bad = true;
    return v;
}
WORD U16(const std::string& s, size_t at, bool& bad) {
    WORD v = 0;
    if (at + 2 <= s.size()) std::memcpy(&v, s.data() + at, 2);
    else bad = true;
    return v;
}

bool OpenTank(const std::wstring& path, Tank& t) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    BYTE head[0x60] = {};
    DWORD got = 0;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    bool ok = ReadFile(h, head, sizeof(head), &got, nullptr) && got == sizeof(head) && !std::memcmp(head, "DSg2Tank", 8);
    DWORD dirset = 0, fileset = 0, indexSize = 0;
    if (ok) {
        std::memcpy(&dirset, head + 0x0c, 4);
        std::memcpy(&fileset, head + 0x10, 4);
        std::memcpy(&indexSize, head + 0x14, 4);
        std::memcpy(&t.dataOffset, head + 0x18, 4);
        ok = dirset && fileset > dirset && indexSize >= fileset - dirset && indexSize < (64u << 20) &&
             static_cast<ULONGLONG>(dirset) + indexSize <= static_cast<ULONGLONG>(size.QuadPart);
    }
    if (ok) {
        t.index.resize(indexSize);
        LARGE_INTEGER at;
        at.QuadPart = dirset;
        ok = SetFilePointerEx(h, at, nullptr, FILE_BEGIN) && ReadFile(h, &t.index[0], indexSize, &got, nullptr) && got == indexSize;
    }
    CloseHandle(h);
    if (!ok) return false;
    t.path = path;
    t.fileset = fileset - dirset;
    bool bad = false;
    t.nfiles = U32(t.index, t.fileset, bad);
    return !bad;
}

// Finds a file by its lower-case path; false if the tank does not hold it.
bool FindInTank(const Tank& t, const std::string& want, TankEntry& out) {
    bool bad = false;
    auto pad4 = [](size_t n) { return (n + 3) & ~static_cast<size_t>(3); };
    auto dirName = [&](DWORD rel, DWORD& parent) {
        parent = U32(t.index, rel, bad);
        WORD len = U16(t.index, rel + 16ull, bad);
        if (rel + 18ull + len > t.index.size()) {
            bad = true;
            return std::string();
        }
        return Lower(std::string(t.index.data() + rel + 18, len));
    };
    // the wanted path split at '/': name = last part, dirs = the rest
    std::vector<std::string> parts;
    for (size_t a = 0; a <= want.size();) {
        size_t b = want.find('/', a);
        if (b == std::string::npos) b = want.size();
        parts.push_back(want.substr(a, b - a));
        a = b + 1;
    }
    std::string leaf = parts.back();
    parts.pop_back();
    for (DWORD i = 0; i < t.nfiles && !bad; ++i) {
        size_t o = t.fileset + U32(t.index, t.fileset + 4 + 4ull * i, bad);
        WORD len = U16(t.index, o + 28, bad);
        if (bad || o + 30ull + len + 1 > t.index.size()) return false;
        if (len != leaf.size() || _strnicmp(t.index.data() + o + 30, leaf.c_str(), len) != 0) continue;
        // the directory chain must match
        DWORD parent = U32(t.index, o, bad);
        bool match = true;
        for (size_t k = parts.size(); k-- > 0 && match;) {
            if (!parent) {
                match = false;
                break;
            }
            DWORD up = 0;
            if (dirName(parent, up) != parts[k]) match = false;
            parent = up;
        }
        if (match && parent) {   // what is left must be the root entry (empty name)
            DWORD up = 0;
            if (!dirName(parent, up).empty()) match = false;
        }
        if (!match || bad) continue;
        out.size = U32(t.index, o + 4, bad);
        out.offset = U32(t.index, o + 8, bad);
        out.format = U16(t.index, o + 24, bad);
        out.chunks.clear();
        if (out.format == 1) {
            size_t c = o + pad4(30 + len + 1);
            DWORD chunk = U32(t.index, c + 4, bad);
            if (!chunk || out.size > (16u << 20)) return false;
            size_t n = out.size / chunk + (out.size % chunk != 0);
            if (c + 8ull + 16ull * n > t.index.size()) return false;
            for (size_t k = 0; k < n && !bad; ++k) {
                size_t e = c + 8 + 16 * k;
                out.chunks.push_back({U32(t.index, e, bad), U32(t.index, e + 4, bad), U32(t.index, e + 8, bad), U32(t.index, e + 12, bad)});
            }
        } else if (out.format != 0) {
            return false;
        }
        return !bad;
    }
    return false;
}

static bool ReadAt(HANDLE h, ULONGLONG at, void* buf, size_t n) {
    LARGE_INTEGER p;
    p.QuadPart = static_cast<LONGLONG>(at);
    DWORD got = 0;
    return SetFilePointerEx(h, p, nullptr, FILE_BEGIN) && ReadFile(h, buf, static_cast<DWORD>(n), &got, nullptr) && got == n;
}

bool ReadEntry(const Tank& t, const TankEntry& e, std::string& out) {
    if (e.size > (16u << 20)) return false;
    HANDLE h = CreateFileW(t.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    ULONGLONG base = static_cast<ULONGLONG>(t.dataOffset) + e.offset;
    bool ok = true;
    out.clear();
    if (e.format == 0) {
        out.resize(e.size);
        ok = e.size == 0 || ReadAt(h, base, &out[0], e.size);
    } else {
        for (const Chunk& c : e.chunks) {
            // Check sizes before adding them on the 32-bit game build.
            if (c.usize > e.size - out.size() || c.extra > c.usize ||
                c.csize > (16u << 20) || c.extra > (16u << 20) - c.csize) {
                ok = false;
                break;
            }
            std::vector<BYTE> raw(static_cast<size_t>(c.csize) + c.extra);
            if (!raw.empty() && !ReadAt(h, base + c.off, raw.data(), raw.size())) {
                ok = false;
                break;
            }
            if (c.usize == c.csize) {
                out.append(reinterpret_cast<const char*>(raw.data()), std::min<size_t>(c.usize, raw.size()));
            } else {
                gltf::Bytes plain;
                if (!gltf::Inflate(raw.data(), c.csize, c.usize, plain)) {
                    ok = false;
                    break;
                }
                // the last 'extra' bytes of a chunk are stored uncompressed after its zlib stream
                plain.insert(plain.end(), raw.begin() + c.csize, raw.end());
                if (plain.size() > c.usize) plain.resize(c.usize);
                out.append(reinterpret_cast<const char*>(plain.data()), plain.size());
            }
        }
        if (ok && out.size() != e.size) ok = false;
    }
    CloseHandle(h);
    return ok;
}

}  // namespace tank
