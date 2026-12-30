#include "files.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <cwctype>
#include <map>

namespace modfiles {

std::string Narrow(const std::wstring& w, UINT cp) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(cp, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(cp, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring Widen(const std::string& s, UINT cp) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(cp, cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w(n, L'\0');
    MultiByteToWideChar(cp, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

std::string U8(const std::wstring& w) { return Narrow(w, CP_UTF8); }

bool IEndsWith(const std::wstring& s, const wchar_t* tail) {
    size_t n = wcslen(tail);
    return s.size() >= n && _wcsicmp(s.c_str() + s.size() - n, tail) == 0;
}

bool IsDir(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

std::vector<WIN32_FIND_DATAW> List(const std::wstring& dir) {
    std::vector<WIN32_FIND_DATAW> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) out.push_back(fd);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end(), [](const WIN32_FIND_DATAW& a, const WIN32_FIND_DATAW& b) {
        return _wcsicmp(a.cFileName, b.cFileName) < 0;
    });
    return out;
}

bool IsTankName(const std::wstring& n) { return IEndsWith(n, L".ds2res") || IEndsWith(n, L".ds2map"); }

// Lower-case path with '/' separators: how the engine names files inside its namespace.
std::string ResPath(const std::wstring& rel) {
    std::string s = U8(rel);
    for (char& c : s) c = c == '\\' ? '/' : static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

// --- tank index (DSg2Tank, see tools/tank.py): the file paths inside, for the log ------------------------------------
bool ReadTankIndex(const std::wstring& path, std::vector<std::string>& files, int& priority) {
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
        std::memcpy(&priority, head + 0x34, 4);
        ok = dirset && fileset > dirset && indexSize >= fileset - dirset && indexSize < (64u << 20) &&
             static_cast<ULONGLONG>(dirset) + indexSize <= static_cast<ULONGLONG>(size.QuadPart);
    }
    std::vector<BYTE> idx;
    if (ok) {
        idx.resize(indexSize);
        LARGE_INTEGER at;
        at.QuadPart = dirset;
        ok = SetFilePointerEx(h, at, nullptr, FILE_BEGIN) && ReadFile(h, idx.data(), indexSize, &got, nullptr) && got == indexSize;
    }
    CloseHandle(h);
    if (!ok) return false;
    // Sanity checks: a damaged index makes the engine stop with an error dialog, so such tanks are not offered to it.
    // Every read is bounded by the set it belongs to (64-bit offsets: no wrap-around) and a read outside sets 'bad';
    // names must be followed by their NUL, parents must be 0 or a directory entry, and every file's stored bytes (for
    // zlib entries the chunk table and the chunks inside the compressed size) must lie inside the tank. These hold for
    // every retail Dungeon Siege II / Broken World tank and for tools/tank.py's.
    bool bad = false;
    auto u32 = [&](ULONGLONG o, size_t end) -> DWORD {
        DWORD v = 0;
        if (o + 4 <= end) std::memcpy(&v, &idx[static_cast<size_t>(o)], 4);
        else bad = true;
        return v;
    };
    auto u16 = [&](ULONGLONG o, size_t end) -> WORD {
        WORD v = 0;
        if (o + 2 <= end) std::memcpy(&v, &idx[static_cast<size_t>(o)], 2);
        else bad = true;
        return v;
    };
    auto name = [&](ULONGLONG o, size_t len, size_t end) {
        if (o + len + 1 > end || idx[static_cast<size_t>(o + len)]) {
            bad = true;
            return std::string();
        }
        return std::string(reinterpret_cast<const char*>(&idx[static_cast<size_t>(o)]), len);
    };
    auto pad4 = [](ULONGLONG n) { return (n + 3) & ~3ull; };
    DWORD dataOffset = 0;
    std::memcpy(&dataOffset, head + 0x18, 4);
    const size_t fs = fileset - dirset, end = idx.size();
    // directories: offset (relative to the dir set) -> (parent, name). Entry: parent, child count, FILETIME, u16 name
    // length, name + NUL padded to 4, u32 child offsets (relative to the dir set; files' point into the file set).
    std::map<DWORD, std::pair<DWORD, std::string>> dirs;
    DWORD ndirs = u32(0, fs);
    if (bad || dataOffset > dirset || static_cast<ULONGLONG>(ndirs) * 4 + 4 > fs) return false;
    for (DWORD i = 0; i < ndirs; ++i) {
        DWORD rel = u32(4 + 4ull * i, fs), kids = u32(rel + 4ull, fs);
        WORD len = u16(rel + 16ull, fs);
        std::string n = name(rel + 18ull, len, fs);
        ULONGLONG kid = rel + pad4(18 + len + 1);
        if (bad || rel < 4 + 4ull * ndirs || kid + 4ull * kids > fs) return false;
        for (DWORD k = 0; k < kids; ++k)
            if (u32(kid + 4ull * k, fs) >= end) return false;
        dirs[rel] = {u32(rel, fs), n};
    }
    for (const auto& d : dirs)
        if (d.second.first && !dirs.count(d.second.first)) return false;
    auto dirPath = [&](DWORD rel) {
        std::string out;
        for (int guard = 0; rel && guard < 64; ++guard) {
            auto it = dirs.find(rel);
            if (it == dirs.end() || it->second.second.empty()) break;
            out = it->second.second + "/" + out;
            rel = it->second.first;
        }
        return out;
    };
    // files. Entry: parent, size, offset (from the data offset), CRC32, FILETIME, u16 format, u16 flags, u16 name
    // length, name + NUL padded to 4; zlib entries then hold compressed size, chunk size and per chunk (size,
    // compressed size, extra, offset into the compressed bytes).
    DWORD nfiles = u32(fs, end);
    if (bad || static_cast<ULONGLONG>(nfiles) * 4 + 4 > end - fs) return false;
    for (DWORD i = 0; i < nfiles; ++i) {
        ULONGLONG o = fs + static_cast<ULONGLONG>(u32(fs + 4 + 4ull * i, end));
        DWORD parent = u32(o, end), bytes = u32(o + 4, end), at = u32(o + 8, end);
        WORD format = u16(o + 24, end), len = u16(o + 28, end);
        std::string n = name(o + 30, len, end);
        ULONGLONG stored = bytes;
        if (format == 1) {
            ULONGLONG c = o + pad4(30 + len + 1);
            stored = u32(c, end);
            DWORD chunk = u32(c + 4, end);
            ULONGLONG chunks = chunk ? (bytes + chunk - 1ull) / chunk : 0;
            if (bad || (bytes && !chunk) || c + 8 + 16 * chunks > end) return false;
            for (ULONGLONG k = 0, e = c + 8; k < chunks; ++k, e += 16)
                if (u32(e, end) > chunk || static_cast<ULONGLONG>(u32(e + 4, end)) + u32(e + 8, end) + u32(e + 12, end) > stored)
                    return false;
        } else if (format != 0) {
            return false;
        }
        if (bad || o < fs + 4 + 4ull * nfiles || (parent && !dirs.count(parent)) ||
            static_cast<ULONGLONG>(dataOffset) + at + stored > static_cast<ULONGLONG>(size.QuadPart))
            return false;
        std::string p = dirPath(parent) + n;
        for (char& ch : p) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
        files.push_back(p);
    }
    return true;
}

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

// A small text file as UTF-16 (UTF-8 with or without BOM, else the ANSI code page).
std::wstring ReadText(const std::wstring& file) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::wstring();
    std::string text;
    char buf[4096];
    DWORD got;
    while (ReadFile(h, buf, sizeof(buf), &got, nullptr) && got && text.size() < (1u << 20)) text.append(buf, got);
    CloseHandle(h);
    if (text.size() >= 3 && !std::memcmp(text.data(), "\xEF\xBB\xBF", 3)) text.erase(0, 3);
    std::wstring w = Widen(text, CP_UTF8);
    if (w.empty() && !text.empty()) w = Widen(text, CP_ACP);
    return w;
}

void CollectLoose(const std::wstring& dir, const std::wstring& rel, std::vector<std::wstring>& out) {
    for (const auto& f : List(dir)) {
        std::wstring r = rel.empty() ? std::wstring(f.cFileName) : rel + L"\\" + f.cFileName;
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            CollectLoose(dir + L"\\" + f.cFileName, r, out);
        else if (!rel.empty())   // files at the mod's top level are its tanks / readme, not resources
            out.push_back(r);
        if (out.size() > 200000) return;
    }
}

}  // namespace modfiles
