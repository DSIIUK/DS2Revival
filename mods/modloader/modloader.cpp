// DS2ModLoader.asi - drop-in mods for Dungeon Siege II (Steam v2.3) and Broken World, no game files edited.
//
//   <game>\Mods\<ModName>\*.ds2res, *.ds2map   tank archives, mounted on top of the game's own
//   <game>\Mods\<ModName>\<path>                loose files (e.g. art\bitmaps\gui\...\x.dds,
//                                               world\global\effects\shaders\glow.fx) override the same path
//   <game>\Mods\*.ds2res, *.ds2map              tanks dropped straight into Mods\ (loaded first)
//   <game>\Mods\[<ModName>\]...\NAME.glb|.gltf  glTF models, converted at start-up into Mods\.cache\gltf (gltf_mods.cpp,
//                                               docs/architecture/gltf-loading.md) and mounted above the mod's loose files
//   <game>\Mods\load_order.txt                  optional: one mod folder per line, later lines win; "-Name" turns a
//                                               mod off; mods not listed load after the listed ones, by name
// Later mods override earlier ones; inside a mod, its loose files override its tanks; every mod overrides the game's
// own archives (base game, Broken World's overlays, priority-0x3000 patch tanks). Broken World also loads the base
// game's Mods folder first ([ModLoader] BaseGameMods=1), then its own "Broken World\Mods".
//
// How (docs/architecture/file-system.md): the engine mounts its archives in TankMgr's mount function (Steam
// sub_81f9d3, Broken World sub_84bfdf - the same code): it expands the path variable %res_paths% / %map_paths% into a
// ';'-separated folder list, opens every *.ds2res / *.ds2map found there as a TankFileMgr, and adds each to the
// MasterFileMgr with priority 0x3fffffff - (tank header priority at +0x34); lower values are searched first. Three
// call sites in that function are redirected:
//   1. the path expansion  - our mod folders are appended to the list, so the engine finds and opens their tanks
//                            itself (maps in mods are listed like the game's own);
//   2. TankFileMgr::Open   - remembers which tank objects come from a mod (and refuses files that are not tanks);
//   3. MasterFileMgr::Add  - mod tanks get a priority above every game tank, in load order; the first call also adds
//                            one PathFileMgr per mod with loose files (the engine's own loose-folder file manager,
//                            used retail for "system_detail://" and "player://"), unnamed so it serves the main
//                            namespace, at a priority above that mod's tanks.
// Everything is found by byte signatures, so both exes are handled by the same code. DS2ModLoader.log lists the mods,
// their files, cross-mod overrides and what the engine mounted.
#include "../common/plugin.h"
#include "gltf_mods.h"   // glTF files in mods: converted into a cache mounted above the mod's loose files
#include <algorithm>
#include <cctype>
#include <cwctype>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

struct Mod {
    std::wstring name;   // folder name ("(Mods folder)" for tanks directly in Mods\)
    std::wstring dir;    // absolute folder, no trailing backslash
    std::string dirA;    // the same in the ANSI code page (the engine's narrow paths)
    bool res = false, map = false, loose = false;
    bool gltf = false;       // .glb/.gltf at its top level (gltf_mods.cpp places them by the naming key)
    bool modsFolder = false; // the "(Mods folder)" entry
    std::string gltfCache;   // converted glTF files to mount above the loose files ("" = none)
};

std::vector<Mod> g_mods;   // load order: later entries win

// Engine functions, resolved from the call sites (thiscall, called as fastcall with an unused EDX).
using Expand_t = void*(__fastcall*)(void* config, void* edx, void* out, const wchar_t* in, int flags);
using TankOpen_t = bool(__fastcall*)(void* tank, void* edx, const char* path, int report, int verify);
using AddFileMgr_t = DWORD(__fastcall*)(void* master, void* edx, void* mgr, int owned, int priority, const char* prefix);
using PathCtor_t = void*(__fastcall*)(void* self, void* edx);
using SetRoot_t = bool(__fastcall*)(void* self, void* edx, const char* path, int flag);
Expand_t g_expand;
TankOpen_t g_tankOpen;
AddFileMgr_t g_addFileMgr;
PathCtor_t g_pathCtor;
SetRoot_t g_setRoot;
bool g_looseFiles = true;

std::map<void*, int> g_tankMod;   // TankFileMgr object -> mod index (last successful open of that object)
std::set<void*> g_masters;        // MasterFileMgrs that already have our loose-file managers

// --- priorities ----------------------------------------------------------------------------------------------------
// The engine gives a tank 0x3fffffff - header priority (base 0 -> 0x3fffffff, Broken World 0x2000, patches 0x3000)
// and searches lower values first. Mod i gets a band below 0x20000000 that later mods undercut: its tanks keep their
// own header priority order inside the band, its loose files sit below all of its tanks.
int ModBand(int i) { return 0x20000000 - (i + 1) * 0x20000; }
int ModTankPriority(int i, int header) { return ModBand(i) - std::min(header < 0 ? 0 : header, 0xffff); }
int ModLoosePriority(int i) { return ModBand(i) - 0x18000; }
int ModGltfPriority(int i) { return ModBand(i) - 0x1c000; }   // converted glTF files win over the mod's own loose files

// --- helpers -------------------------------------------------------------------------------------------------------
std::string Narrow(const std::wstring& w, UINT cp = CP_ACP) {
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

// --- discovering the mods ------------------------------------------------------------------------------------------
std::vector<std::pair<std::wstring, bool>> ReadLoadOrder(const std::wstring& file) {
    std::vector<std::pair<std::wstring, bool>> out;
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    std::string text;
    char buf[4096];
    DWORD got;
    while (ReadFile(h, buf, sizeof(buf), &got, nullptr) && got && text.size() < (1u << 20)) text.append(buf, got);
    CloseHandle(h);
    if (text.size() >= 3 && !std::memcmp(text.data(), "\xEF\xBB\xBF", 3)) text.erase(0, 3);
    std::wstring w = Widen(text, CP_UTF8);
    if (w.empty() && !text.empty()) w = Widen(text, CP_ACP);
    size_t at = 0;
    while (at <= w.size()) {
        size_t end = w.find_first_of(L"\r\n", at);
        std::wstring line = w.substr(at, end == std::wstring::npos ? std::wstring::npos : end - at);
        at = end == std::wstring::npos ? w.size() + 1 : end + 1;
        size_t a = line.find_first_not_of(L" \t"), b = line.find_last_not_of(L" \t");
        if (a == std::wstring::npos) continue;
        line = line.substr(a, b - a + 1);
        if (line[0] == L'#' || line[0] == L';') continue;
        bool on = line[0] != L'-';
        if (!on) line = line.substr(line.find_first_not_of(L" \t-") == std::wstring::npos ? line.size() : line.find_first_not_of(L" \t-"));
        while (!line.empty() && (line.back() == L'\\' || line.back() == L'/')) line.pop_back();
        if (!line.empty()) out.push_back({line, on});
    }
    return out;
}

Mod Describe(const std::wstring& name, const std::wstring& dir, bool tanksOnly) {
    Mod m;
    m.name = name;
    m.dir = dir;
    m.dirA = Narrow(dir);
    for (const auto& f : List(dir)) {
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!tanksOnly) m.loose = true;
        } else if (IEndsWith(f.cFileName, L".ds2res")) {
            m.res = true;
        } else if (IEndsWith(f.cFileName, L".ds2map")) {
            m.map = true;
        } else if (IEndsWith(f.cFileName, L".glb") || IEndsWith(f.cFileName, L".gltf")) {
            m.gltf = true;
        }
    }
    return m;
}

// The mods of one Mods folder, in load order.
void ScanModsFolder(const std::wstring& root) {
    if (!IsDir(root)) {
        ds2::log().Write("no mods folder %s", U8(root).c_str());
        return;
    }
    std::vector<std::wstring> names;
    for (const auto& f : List(root))
        if ((f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && f.cFileName[0] != L'.' && f.cFileName[0] != L'_')
            names.push_back(f.cFileName);
    std::vector<std::wstring> order;
    std::set<std::wstring> placed;   // lower-case names already ordered or turned off
    auto lower = [](std::wstring s) {
        for (auto& c : s) c = towlower(c);
        return s;
    };
    std::wstring lo = root + L"\\load_order.txt";
    auto listed = ReadLoadOrder(lo);
    if (!listed.empty()) ds2::log().Write("load order from %s (%u lines)", U8(lo).c_str(), static_cast<unsigned>(listed.size()));
    for (const auto& e : listed) {
        auto it = std::find_if(names.begin(), names.end(), [&](const std::wstring& n) { return !_wcsicmp(n.c_str(), e.first.c_str()); });
        if (it == names.end()) {
            ds2::log().Write("  load_order.txt: no folder \"%s\" - ignored", U8(e.first).c_str());
            continue;
        }
        if (!placed.insert(lower(*it)).second) continue;
        if (e.second)
            order.push_back(*it);
        else
            ds2::log().Write("  %s: turned off in load_order.txt", U8(*it).c_str());
    }
    for (const auto& n : names)
        if (placed.insert(lower(n)).second) order.push_back(n);   // not listed: after the listed ones, by name
    Mod top = Describe(L"(Mods folder)", root, true);
    top.modsFolder = true;
    if (top.res || top.map || top.gltf) g_mods.push_back(top);
    for (const auto& n : order) {
        Mod m = Describe(n, root + L"\\" + n, false);
        if (m.res || m.map || m.loose || m.gltf)
            g_mods.push_back(m);
        else
            ds2::log().Write("  %s: no .ds2res/.ds2map and no subfolders - nothing to load", U8(n).c_str());
    }
}

// Every file a mod brings, for the log: loose files (relative path) and each tank's contents.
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

void LogMods() {
    std::map<std::string, std::string> owner;   // resource path -> "mod (where)" that provides it so far
    int lines = 0, overrides = 0;
    auto note = [&](const std::string& path, const std::string& who) {
        auto it = owner.find(path);
        if (it != owner.end()) {
            ++overrides;
            if (lines++ < 300) ds2::log().Write("    overrides %s from %s", path.c_str(), it->second.c_str());
        }
        owner[path] = who;
    };
    for (size_t i = 0; i < g_mods.size(); ++i) {
        const Mod& m = g_mods[i];
        ds2::log().Write("mod %u: %s (%s)%s%s%s", static_cast<unsigned>(i + 1), U8(m.name).c_str(), U8(m.dir).c_str(),
                         m.res ? " [resource tanks]" : "", m.map ? " [map tanks]" : "", m.loose ? " [loose files]" : "");
        for (const auto& f : List(m.dir)) {
            if ((f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !IsTankName(f.cFileName)) continue;
            std::vector<std::string> files;
            int prio = 0;
            std::wstring path = m.dir + L"\\" + f.cFileName;
            if (!ReadTankIndex(path, files, prio)) {
                ds2::log().Write("  tank %s: not a readable DSg2Tank archive - it will be skipped", U8(f.cFileName).c_str());
                continue;
            }
            ds2::log().Write("  tank %s: %u files, header priority 0x%X", U8(f.cFileName).c_str(), static_cast<unsigned>(files.size()), prio);
            std::string who = U8(m.name) + " (" + U8(f.cFileName) + ")";
            for (const auto& p : files) note(p, who);
        }
        if (m.loose) {
            std::vector<std::wstring> loose;
            CollectLoose(m.dir, L"", loose);
            ds2::log().Write("  loose files: %u", static_cast<unsigned>(loose.size()));
            std::string who = U8(m.name) + " (loose)";
            for (const auto& r : loose) {
                std::string p = ResPath(r);
                if (lines++ < 300) ds2::log().Write("    %s", p.c_str());
                note(p, who);
            }
        }
    }
    if (lines > 300) ds2::log().Write("(%d more lines not shown)", lines - 300);
    if (overrides) ds2::log().Write("%d file(s) are provided by more than one mod: the later mod wins", overrides);
}

// --- hooks ---------------------------------------------------------------------------------------------------------
int ModOfPath(const char* path) {
    if (!path) return -1;
    std::string p = path;
    if (p.size() > 1 && p[1] == '\0') p = Narrow(reinterpret_cast<const wchar_t*>(path));   // wide, just in case
    for (char& c : p)
        if (c == '/') c = '\\';
    int best = -1;
    size_t bestLen = 0;
    for (size_t i = 0; i < g_mods.size(); ++i) {
        const std::string& d = g_mods[i].dirA;
        if (p.size() > d.size() && p[d.size()] == '\\' && !_strnicmp(p.c_str(), d.c_str(), d.size()) &&
            p.find('\\', d.size() + 1) == std::string::npos && d.size() > bestLen) {
            best = static_cast<int>(i);
            bestLen = d.size();
        }
    }
    return best;
}

bool ValidTank(const char* path) {
    std::vector<std::string> files;
    int priority = 0;
    return ReadTankIndex(Widen(path, CP_ACP), files, priority);
}

// 1. "%res_paths%" / "%map_paths%" -> the same followed by the mod folders that have such tanks.
void* __fastcall HookExpand(void* config, void* edx, void* out, const wchar_t* in, int flags) {
    bool res = in && !_wcsicmp(in, L"%res_paths%"), map = in && !_wcsicmp(in, L"%map_paths%");
    if (!res && !map) {
        ds2::log().Write("tank mount: path list \"%s\" left as it is", in ? U8(in).c_str() : "(null)");
        return g_expand(config, edx, out, in, flags);
    }
    std::wstring list = in;
    int n = 0;
    for (const Mod& m : g_mods) {
        if (!(res ? m.res : m.map)) continue;
        list += m.dir.find(L';') != std::wstring::npos ? L";\"" + m.dir + L"\"" : L";" + m.dir;
        ++n;
    }
    ds2::log().Write("tank mount: %s + %d mod folder(s)", res ? "%res_paths%" : "%map_paths%", n);
    return g_expand(config, edx, out, list.c_str(), flags);
}

// 2. Opening a tank: note mod tanks; a mod file that is not a tank is refused quietly (ERROR_BAD_FORMAT is the error
// the engine does not report).
bool __fastcall HookTankOpen(void* tank, void* edx, const char* path, int report, int verify) {
    int mod = ModOfPath(path);
    if (mod >= 0 && !ValidTank(path)) {
        ds2::log().Write("skipped %s: not a DSg2Tank archive, or its index is damaged", path);
        g_tankMod.erase(tank);
        SetLastError(ERROR_BAD_FORMAT);
        return false;
    }
    bool ok = g_tankOpen(tank, edx, path, report, verify);
    if (mod >= 0) {
        ds2::log().Write("opened %s (%s): %s", path, U8(g_mods[mod].name).c_str(), ok ? "ok" : "FAILED");
        if (ok) {
            g_tankMod[tank] = mod;
            return ok;
        }
    }
    g_tankMod.erase(tank);
    return ok;
}

void AddLooseFolders(void* master, void* edx) {
    if (!g_looseFiles || !g_pathCtor || !g_setRoot) return;
    // The engine allocates 0x88 bytes for a PathFileMgr; ours is not owned by the master (never deleted).
    auto mount = [&](const Mod& m, const std::string& folder, int prio, const char* what) {
        void* mgr = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 0x200);
        if (!mgr) return;
        g_pathCtor(mgr, nullptr);
        if (!g_setRoot(mgr, nullptr, folder.c_str(), 1)) {
            ds2::log().Write("%s of %s: the engine refused the folder %s (error %lu)", what, U8(m.name).c_str(),
                             folder.c_str(), GetLastError());
            return;
        }
        g_addFileMgr(master, edx, mgr, 0, prio, nullptr);
        ds2::log().Write("mounted %s of %s (priority 0x%08X)", what, U8(m.name).c_str(), prio);
    };
    for (size_t i = 0; i < g_mods.size(); ++i) {
        const Mod& m = g_mods[i];
        if (m.loose) mount(m, m.dirA, ModLoosePriority(static_cast<int>(i)), "loose files");
        if (!m.gltfCache.empty()) mount(m, m.gltfCache, ModGltfPriority(static_cast<int>(i)), "converted glTF files");
    }
}

// 3. Adding a tank to the master file manager: mod tanks above the game's, in load order. The first call per master
// also adds the loose-file folders (the master rebuilds its index after the mount, as for every unnamed manager).
DWORD __fastcall HookAddFileMgr(void* master, void* edx, void* mgr, int owned, int priority, const char* prefix) {
    if (g_masters.insert(master).second) AddLooseFolders(master, edx);
    auto it = g_tankMod.find(mgr);
    if (it != g_tankMod.end() && !prefix) {
        int header = 0x3fffffff - priority;
        int mine = ModTankPriority(it->second, header);
        ds2::log().Write("mounted a tank of %s: header priority 0x%X -> 0x%08X (game tanks 0x3FFFxxxx)",
                         U8(g_mods[it->second].name).c_str(), header, mine);
        priority = mine;
    }
    return g_addFileMgr(master, edx, mgr, owned, priority, prefix);
}

// --- installation --------------------------------------------------------------------------------------------------
DWORD CallTarget(DWORD site) { return site + 5 + *reinterpret_cast<const LONG*>(site + 1); }

// Signatures (the same bytes in Steam v2.3 and Broken World). Inside TankMgr's mount function:
//   expansion of the path variable: push 1; push [eax]; lea eax,[ebp-18h]; push eax; call -> config expand
//   open: push ebx; push [ebp+0Ch]; mov ecx,esi; push [ebp-0Ch]; call TankFileMgr::Open; test al,al; jz
//   add: the final loop - header (+34h) -> 0x3fffffff - priority; push 1; push edi; call MasterFileMgr::Add
// Application start-up, the "%home%" PathFileMgr ("system_detail"): new; call ctor ... expand "%home%"; push 1;
// push eax; call PathFileMgr::SetRoot.
const char kExpandSig[] = "6A 01 FF 30 8D 45 E8 50 E8 ?? ?? ?? ?? 8D 4D E4 E8";
const char kOpenSig[] = "53 FF 75 0C 8B CE FF 75 F4 E8 ?? ?? ?? ?? 84 C0 0F 84";
const char kAddSig[] = "8B 46 08 8B 78 10 8B CF E8 ?? ?? ?? ?? 8B 40 34 53 B9 FF FF FF 3F 2B C8 8B 45 E0 51 8B 08 6A 01 57 E8";
const char kPathMgrSig[] = "3B C3 59 74 0C 8B C8 E8 ?? ?? ?? ?? 89 45 B0 EB 03 89 5D B0 39 5D B0 8B 0D ?? ?? ?? ?? "
                           "68 84 00 00 00 68 ?? ?? ?? ?? 8D 45 AC 50 0F 95 45 ?? E8 ?? ?? ?? ?? 8B 00 8B 4D B0 6A 01 50 E8";

bool InstallHooks() {
    DWORD expand = ds2::FindUnique(kExpandSig), open = ds2::FindUnique(kOpenSig), add = ds2::FindUnique(kAddSig);
    if (!expand || !open || !add) {
        ds2::log().Write("SKIP: TankMgr mount function not found (expand %08X open %08X add %08X) - no mods loaded", expand, open, add);
        return false;
    }
    DWORD expandSite = expand + 8, openSite = open + 9, addSite = add + 33;
    // the three sites lie in the one mount function (about 0x500 bytes)
    if (openSite < expandSite || addSite < openSite || addSite - expandSite > 0x800) {
        ds2::log().Write("SKIP: mount function sites out of order (%08X %08X %08X)", expandSite, openSite, addSite);
        return false;
    }
    g_expand = reinterpret_cast<Expand_t>(CallTarget(expandSite));
    g_tankOpen = reinterpret_cast<TankOpen_t>(CallTarget(openSite));
    g_addFileMgr = reinterpret_cast<AddFileMgr_t>(CallTarget(addSite));
    if (DWORD pm = ds2::FindUnique(kPathMgrSig)) {
        g_pathCtor = reinterpret_cast<PathCtor_t>(CallTarget(pm + 7));
        g_setRoot = reinterpret_cast<SetRoot_t>(CallTarget(pm + 0x3c));
        ds2::log().Write("PathFileMgr ctor %08X, SetRoot %08X", reinterpret_cast<DWORD>(g_pathCtor), reinterpret_cast<DWORD>(g_setRoot));
    } else {
        ds2::log().Write("SKIP loose files: PathFileMgr not found");
    }
    bool ok = ds2::RedirectCall(expandSite, reinterpret_cast<DWORD>(g_expand), reinterpret_cast<DWORD>(&HookExpand), "mods: tank folders");
    ok = ok && ds2::RedirectCall(openSite, reinterpret_cast<DWORD>(g_tankOpen), reinterpret_cast<DWORD>(&HookTankOpen), "mods: tank open");
    ok = ok && ds2::RedirectCall(addSite, reinterpret_cast<DWORD>(g_addFileMgr), reinterpret_cast<DWORD>(&HookAddFileMgr), "mods: priorities + loose files");
    return ok;
}

std::wstring ExeDirW() {
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    if (wchar_t* s = wcsrchr(p, L'\\')) *s = 0;
    return p;
}

std::wstring Absolute(const std::wstring& base, const std::wstring& folder) {
    if (folder.size() > 1 && (folder[1] == L':' || (folder[0] == L'\\' && folder[1] == L'\\'))) return folder;
    std::wstring p = base + L"\\" + folder, out(MAX_PATH, L'\0');
    DWORD n = GetFullPathNameW(p.c_str(), MAX_PATH, &out[0], nullptr);
    if (!n || n >= MAX_PATH) return p;
    out.resize(n);
    while (out.size() > 3 && out.back() == L'\\') out.pop_back();
    return out;
}

}  // namespace

BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    ds2::Plugin plugin;
    if (!ds2::StartPlugin(self, "DS2ModLoader", plugin)) return TRUE;
    ds2::Ini ini(plugin.ini);
    if (!ini.Bool("ModLoader", "Enabled", true)) {
        ds2::log().Write("[ModLoader] Enabled=0 - off");
        return TRUE;
    }
    g_looseFiles = ini.Bool("ModLoader", "LooseFiles", true);
    char folderA[MAX_PATH];
    ini.String("ModLoader", "Folder", "Mods", folderA, sizeof(folderA));
    std::wstring folder = Widen(folderA, CP_ACP);
    if (folder.empty()) folder = L"Mods";
    std::wstring exeDir = ExeDirW();
    if (plugin.exe == ds2::Exe::BrokenWorld && plugin.baseDir[0] && ini.Bool("ModLoader", "BaseGameMods", true) &&
        ds2::LooksLikeDs2Folder(plugin.baseDir))
        ScanModsFolder(Absolute(Widen(plugin.baseDir, CP_ACP), folder));
    ScanModsFolder(Absolute(exeDir, folder));
    if (g_mods.empty()) {
        ds2::log().Write("no mods found - nothing to do");
        return TRUE;
    }
    LogMods();
    if (!InstallHooks()) return TRUE;
    ds2::log().Write("%u mod(s) will be mounted (later ones win)", static_cast<unsigned>(g_mods.size()));
    if (g_looseFiles && ini.Bool("ModLoader", "GLTF", true)) {   // .glb/.gltf in mods -> .asp/.prs/.dds (gltf_mods.cpp)
        std::vector<gltfmods::ModInfo> info;
        for (const Mod& m : g_mods) info.push_back({m.name, m.dir, m.modsFolder});
        std::vector<std::wstring> res = {exeDir + L"\\Resources"};
        if (plugin.baseDir[0]) res.push_back(Widen(plugin.baseDir, CP_ACP) + L"\\Resources");
        std::vector<std::string> caches = gltfmods::Prepare(info, res);
        for (size_t i = 0; i < g_mods.size() && i < caches.size(); ++i) g_mods[i].gltfCache = caches[i];
    }
    return TRUE;
}
