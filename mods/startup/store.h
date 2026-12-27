#pragma once
// DS2Fixes: what the stores of the faster start share (scriptstore.cpp, effectstore.cpp): the check sum and the folder.
#include "../common/plugin.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace startup {

struct Hash {
    DWORD w[4];
    bool operator==(const Hash& o) const { return !std::memcmp(w, o.w, sizeof(w)); }
};
struct HashOf {
    size_t operator()(const Hash& h) const { return h.w[0]; }
};

inline DWORD Rotl(DWORD v, int n) { return (v << n) | (v >> (32 - n)); }
inline DWORD Mix(DWORD h) {
    h ^= h >> 16, h *= 0x85ebca6b, h ^= h >> 13, h *= 0xc2b2ae35;
    return h ^ (h >> 16);
}
// MurmurHash3 x86_128 (Austin Appleby, public domain); `seed` chains several pieces.
inline Hash HashBytes(const void* data, size_t size, const Hash& seed = {}) {
    constexpr DWORD c1 = 0x239b961b, c2 = 0xab0e9789, c3 = 0x38b34ae5, c4 = 0xa1e38b93;
    DWORD a = seed.w[0], b = seed.w[1], c = seed.w[2], d = seed.w[3];
    const BYTE* p = static_cast<const BYTE*>(data);
    const size_t blocks = size / 16;
    for (size_t i = 0; i < blocks; ++i, p += 16) {
        DWORD k[4];
        std::memcpy(k, p, 16);
        a ^= Rotl(k[0] * c1, 15) * c2, a = (Rotl(a, 19) + b) * 5 + 0x561ccd1b;
        b ^= Rotl(k[1] * c2, 16) * c3, b = (Rotl(b, 17) + c) * 5 + 0x0bcaa747;
        c ^= Rotl(k[2] * c3, 17) * c4, c = (Rotl(c, 15) + d) * 5 + 0x96cd1c35;
        d ^= Rotl(k[3] * c4, 18) * c1, d = (Rotl(d, 13) + a) * 5 + 0x32ac3b17;
    }
    DWORD k[4] = {};
    std::memcpy(k, p, size & 15);
    d ^= Rotl(k[3] * c4, 18) * c1, c ^= Rotl(k[2] * c3, 17) * c4, b ^= Rotl(k[1] * c2, 16) * c3, a ^= Rotl(k[0] * c1, 15) * c2;
    const DWORD n = static_cast<DWORD>(size);
    a ^= n, b ^= n, c ^= n, d ^= n;
    a += b + c + d, b += a, c += a, d += a;
    a = Mix(a), b = Mix(b), c = Mix(c), d = Mix(d);
    a += b + c + d, b += a, c += a, d += a;
    return {{a, b, c, d}};
}

inline bool WritableDir(const std::string& dir) {
    CreateDirectoryA(dir.c_str(), nullptr);
    char probe[32];
    std::snprintf(probe, sizeof(probe), "\\probe%lu.tmp", GetCurrentProcessId());
    HANDLE f = CreateFileA((dir + probe).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    CloseHandle(f);
    return true;
}

// <scripts>\cache\NAME-<exe time stamp>.bin, or in %LOCALAPPDATA%\DS2Revival\cache if that cannot be written; "" = nowhere.
inline std::string CacheFile(const char* name) {
    char dir[MAX_PATH];
    HMODULE self = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&CacheFile), &self);
    const DWORD n = GetModuleFileNameA(self, dir, MAX_PATH);
    if (!n || n >= MAX_PATH) return std::string();
    std::string d(dir, static_cast<size_t>(std::strrchr(dir, '\\') - dir));
    d += "\\cache";
    if (!WritableDir(d)) {
        char local[MAX_PATH];
        const DWORD k = GetEnvironmentVariableA("LOCALAPPDATA", local, MAX_PATH);
        if (!k || k >= MAX_PATH) return std::string();
        d = std::string(local) + "\\DS2Revival";
        CreateDirectoryA(d.c_str(), nullptr);
        d += "\\cache";
        if (!WritableDir(d)) return std::string();
    }
    char file[64];
    std::snprintf(file, sizeof(file), "\\%s-%08lx.bin", name, ds2::ExeTimestamp());
    return d + file;
}

}  // namespace startup
