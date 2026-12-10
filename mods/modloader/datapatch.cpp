// Data patches for mods: see datapatch.h. Recipe file <mod>\datapatch.txt, one edit per line, fields separated by '|'
// ("\t" and "\n" in a field are a tab and a line break; '#' starts a comment line):
//   alias|VICTIM|ENTRY          a kill of template VICTIM also counts for the Bestiary entry with template ENTRY
//   ownentry|1                  an entry's own template belongs to the entry in the kill map the game builds at map load (InstallOwnEntryFix)
//   opening|ENTRY               on Veteran and Elite the Bestiary entry with template ENTRY takes over the party's Mercenary kills (InstallOpeningEntries)
//   file|PATH                   the edits below are for this file of the game (path inside its archives, '/' separators)
//   block|ANCHOR|OLD|NEW        the text ANCHOR occurs once in the file; in the { } block around it OLD occurs once -> NEW
//   replace|COUNT|OLD|NEW       OLD occurs exactly COUNT times in the file -> NEW
//   section|NAME|1or0           everything below (up to the next section line) is switched on (1) or off (0): the player's switch
//   hex|COUNT|OLDHEX|NEWHEX     a binary file: the bytes OLDHEX occur exactly COUNT times -> NEWHEX (same length)
// A file is written only when every edit for it matched exactly; otherwise it is logged and the game's own copy stays in use.
// The tanks (DSg2Tank, tools/tank.py) are searched in the order Broken World's own folder, then the main game's, so a patch
// for a file that Broken World changed starts from Broken World's version.
#include "datapatch.h"

#include "../common/patch.h"
#include "gltf.h"

#include <algorithm>
#include <cwctype>
#include <set>

namespace datapatch {
namespace {

std::string Narrow(const std::wstring& w, UINT cp) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(cp, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(cp, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}
std::wstring Widen(const std::string& s, UINT cp) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(cp, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w(n, L'\0');
    MultiByteToWideChar(cp, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
    return w;
}
std::string U8(const std::wstring& w) { return Narrow(w, CP_UTF8); }
std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}
std::wstring LowerW(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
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

bool MakeDirs(const std::wstring& dir) {
    if (dir.empty()) return false;
    DWORD a = GetFileAttributesW(dir.c_str());
    if (a != INVALID_FILE_ATTRIBUTES) return (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
    size_t s = dir.find_last_of(L'\\');
    if (s != std::wstring::npos && s > 2 && !MakeDirs(dir.substr(0, s))) return false;
    return CreateDirectoryW(dir.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

std::vector<std::wstring> ListNames(const std::wstring& dir, const wchar_t* ext) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    size_t n = wcslen(ext);
    do {
        std::wstring name = fd.cFileName;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && name.size() > n && !_wcsicmp(name.c_str() + name.size() - n, ext)) out.push_back(name);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    return out;
}

// Removes what is below dir and not in keep (lower-case relative paths); folders left empty go too.
void Sweep(const std::wstring& dir, const std::wstring& rel, const std::set<std::wstring>& keep) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<WIN32_FIND_DATAW> all;
    do {
        if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) all.push_back(fd);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    for (const auto& f : all) {
        std::wstring p = dir + L"\\" + f.cFileName, r = rel.empty() ? std::wstring(f.cFileName) : rel + L"\\" + f.cFileName;
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) RemoveDirectoryW(p.c_str());   // never follow a link
            else {
                Sweep(p, r, keep);
                RemoveDirectoryW(p.c_str());   // only succeeds when empty
            }
        } else if (!keep.count(LowerW(r))) {
            DeleteFileW(p.c_str());
        }
    }
}

// --- the tank reader (a minimal tools/tank.py: find one file by path and unpack it) ------------------------------------------
struct Chunk {
    DWORD usize, csize, extra, off;
};
struct TankEntry {
    DWORD size = 0, offset = 0;
    WORD format = 0;
    std::vector<Chunk> chunks;
};

struct Tank {
    std::wstring path;
    DWORD dataOffset = 0;
    std::string index;   // dir set .. end of the index
    DWORD fileset = 0;   // relative to index
    DWORD nfiles = 0;
};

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
            size_t n = chunk ? (static_cast<size_t>(out.size) + chunk - 1) / chunk : 0;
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

bool ReadAt(HANDLE h, ULONGLONG at, void* buf, size_t n) {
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

// --- boss pools ---------------------------------------------------------------------------------------------------------
// region -> the templates of its miniboss combinations (world/maps/<map>/regions/<region>/tuning/tuning_monsters.gas), in file order.
struct Pool {
    std::string region;
    std::vector<std::string> bosses;
};
std::vector<Pool> g_pools;

// the text of a region's tuning_monsters.gas -> its [miniboss] templates
std::vector<std::string> MinibossTemplates(const std::string& t) {
    std::vector<std::string> out;
    size_t at = t.find("[miniboss]");
    while (at != std::string::npos) {
        size_t open = t.find('{', at);
        if (open == std::string::npos) break;
        int depth = 0;
        size_t j = open;
        for (; j < t.size(); ++j) {
            if (t[j] == '{') ++depth;
            else if (t[j] == '}' && --depth == 0) break;
        }
        for (size_t p = t.find("template", open); p != std::string::npos && p < j; p = t.find("template", p + 8)) {
            size_t eq = t.find('=', p);
            size_t end = t.find(';', p);
            if (eq == std::string::npos || end == std::string::npos || eq > end) continue;
            std::string v = t.substr(eq + 1, end - eq - 1);
            static const char kTrim[] = " \t\r\n\"";
            size_t a = v.find_first_not_of(kTrim), b = v.find_last_not_of(kTrim);
            if (a == std::string::npos) continue;
            v = Lower(v.substr(a, b - a + 1));
            if (std::find(out.begin(), out.end(), v) == out.end()) out.push_back(v);
        }
        at = t.find("[miniboss]", j);
    }
    return out;
}

// every ".../regions/<region>/tuning/tuning_monsters.gas" of one tank (region name -> entry)
void CollectTuningFiles(const Tank& t, std::vector<std::pair<std::string, TankEntry>>& out) {
    bool bad = false;
    auto pad4 = [](size_t n) { return (n + 3) & ~static_cast<size_t>(3); };
    auto dir = [&](DWORD rel, DWORD& parent) {
        parent = U32(t.index, rel, bad);
        WORD len = U16(t.index, rel + 16ull, bad);
        if (rel + 18ull + len > t.index.size()) {
            bad = true;
            return std::string();
        }
        return Lower(std::string(t.index.data() + rel + 18, len));
    };
    static const char leaf[] = "tuning_monsters.gas";
    for (DWORD i = 0; i < t.nfiles && !bad; ++i) {
        size_t o = t.fileset + U32(t.index, t.fileset + 4 + 4ull * i, bad);
        WORD len = U16(t.index, o + 28, bad);
        if (bad || o + 30ull + len + 1 > t.index.size()) return;
        if (len != sizeof(leaf) - 1 || _strnicmp(t.index.data() + o + 30, leaf, len) != 0) continue;
        DWORD up = 0, up2 = 0, up3 = 0;
        std::string d1 = dir(U32(t.index, o, bad), up);
        if (bad || d1 != "tuning" || !up) continue;
        std::string region = dir(up, up2);
        std::string d3 = up2 ? dir(up2, up3) : std::string();
        if (bad || d3 != "regions") continue;
        TankEntry e;
        e.size = U32(t.index, o + 4, bad);
        e.offset = U32(t.index, o + 8, bad);
        e.format = U16(t.index, o + 24, bad);
        if (e.format == 1) {
            size_t c = o + pad4(30 + len + 1);
            DWORD chunk = U32(t.index, c + 4, bad);
            size_t n = chunk ? (static_cast<size_t>(e.size) + chunk - 1) / chunk : 0;
            for (size_t k = 0; k < n && !bad; ++k) {
                size_t q = c + 8 + 16 * k;
                e.chunks.push_back({U32(t.index, q, bad), U32(t.index, q + 4, bad), U32(t.index, q + 8, bad), U32(t.index, q + 12, bad)});
            }
        } else if (e.format != 0) {
            continue;
        }
        if (!bad) out.push_back({region, e});
    }
}

// --- the recipe ---------------------------------------------------------------------------------------------------------
bool g_spawnLog = false, g_bossPools = false, g_ownEntry = false;
std::vector<std::string> g_opening;   // entry templates (lower case) of the "opening|" lines of the sections that are on
std::string g_cloneLogFilter;
struct Edit {
    bool block = false, hex = false;
    std::string anchor, oldText, newText;
    int count = 1;
    int line = 0;
};
struct FileRecipe {
    std::string path;   // lower case
    std::vector<Edit> edits;
};
struct Recipe {
    std::vector<std::pair<std::string, std::string>> aliases;
    std::vector<FileRecipe> files;
    std::vector<std::pair<std::string, bool>> sections;   // every "section|" line with the switch it ended up with
};

std::string Unescape(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size() && (s[i + 1] == 't' || s[i + 1] == 'n')) {
            o += s[i + 1] == 't' ? '\t' : '\n';
            ++i;
        } else {
            o += s[i];
        }
    }
    return o;
}

std::string FromHex(const std::string& h) {
    std::string o;
    if (h.size() % 2) return o;
    for (size_t i = 0; i < h.size(); i += 2) {
        char* end = nullptr;
        std::string two = h.substr(i, 2);
        long v = strtol(two.c_str(), &end, 16);
        if (*end) return std::string();
        o += static_cast<char>(v);
    }
    return o;
}

std::vector<std::string> Split(const std::string& s) {
    std::vector<std::string> f;
    size_t a = 0;
    for (;;) {
        size_t b = s.find('|', a);
        f.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return f;
}

bool ParseRecipe(const std::string& text, Recipe& r, const std::string& who, const std::vector<SectionSwitch>& switches) {
    int lineNo = 0;
    bool ok = true, active = true;
    size_t at = 0;
    while (at <= text.size()) {
        size_t end = text.find('\n', at);
        std::string line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
        at = end == std::string::npos ? text.size() + 1 : end + 1;
        ++lineNo;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        size_t a = line.find_first_not_of(" \t");
        if (a == std::string::npos || line[a] == '#') continue;
        line = line.substr(a);
        std::vector<std::string> f = Split(line);
        if (f[0] == "section" && f.size() == 3) {
            active = atoi(f[2].c_str()) != 0;
            const char* from = "datapatch.txt";
            for (const SectionSwitch& w : switches)
                if (!_stricmp(w.section.c_str(), f[1].c_str())) {
                    active = w.on;
                    from = w.source.c_str();
                }
            r.sections.push_back({f[1], active});
            ds2::log().Write("%s: section %s is %s (%s)", who.c_str(), f[1].c_str(), active ? "on" : "off", from);
            continue;
        }
        if (!active) continue;
        if ((f[0] == "alias" || f[0] == "also") && f.size() == 3 && !f[1].empty() && !f[2].empty()) {
            r.aliases.push_back({Lower(f[1]), Lower(f[2]) + (f[0] == "also" ? "|also" : "")});
        } else if (f[0] == "clonelog" && f.size() == 2) {
            g_cloneLogFilter = f[1];
        } else if (f[0] == "spawnlog" && f.size() == 2) {
            g_spawnLog = atoi(f[1].c_str()) != 0;
        } else if (f[0] == "ownentry" && f.size() == 2) {
            g_ownEntry = atoi(f[1].c_str()) != 0;
        } else if (f[0] == "opening" && f.size() == 2 && !f[1].empty()) {
            if (std::find(g_opening.begin(), g_opening.end(), Lower(f[1])) == g_opening.end()) g_opening.push_back(Lower(f[1]));
        } else if (f[0] == "bosspools" && f.size() == 2) {
            g_bossPools = atoi(f[1].c_str()) != 0;
        } else if (f[0] == "file" && f.size() == 2 && !f[1].empty()) {
            r.files.push_back({Lower(f[1]), {}});
        } else if ((f[0] == "block" || f[0] == "replace" || f[0] == "hex") && f.size() == 4 && !r.files.empty() && !f[2].empty()) {
            Edit e;
            e.block = f[0] == "block";
            e.hex = f[0] == "hex";
            if (e.block) e.anchor = Unescape(f[1]);
            else e.count = atoi(f[1].c_str());
            if (e.hex) {
                e.oldText = FromHex(f[2]);
                e.newText = FromHex(f[3]);
                if (e.oldText.empty() || e.oldText.size() != e.newText.size()) e.count = 0;   // rejected below
            } else {
                e.oldText = Unescape(f[2]);
                e.newText = Unescape(f[3]);
            }
            e.line = lineNo;
            if ((e.block && e.anchor.empty()) || (!e.block && e.count < 1)) {
                ds2::log().Write("%s: line %d is not valid - ignored", who.c_str(), lineNo);
                ok = false;
                continue;
            }
            r.files.back().edits.push_back(e);
        } else {
            ds2::log().Write("%s: line %d is not valid - ignored", who.c_str(), lineNo);
            ok = false;
        }
    }
    return ok;
}

size_t CountOf(const std::string& hay, const std::string& needle, size_t from = 0, size_t to = std::string::npos) {
    size_t n = 0;
    if (to > hay.size()) to = hay.size();
    for (size_t p = hay.find(needle, from); p != std::string::npos && p + needle.size() <= to; p = hay.find(needle, p + needle.size())) ++n;
    return n;
}

void ReplaceAll(std::string& s, const std::string& a, const std::string& b) {
    for (size_t p = s.find(a); p != std::string::npos; p = s.find(a, p + b.size())) s.replace(p, a.size(), b);
}

// The { } block around position `at`: [open, close+1).
bool Enclosing(const std::string& t, size_t at, size_t& open, size_t& close) {
    int depth = 0;
    size_t i = at;
    for (;; --i) {
        if (t[i] == '}') ++depth;
        else if (t[i] == '{') {
            if (depth == 0) break;
            --depth;
        }
        if (i == 0) return false;
    }
    open = i;
    depth = 0;
    for (size_t j = i; j < t.size(); ++j) {
        if (t[j] == '{') ++depth;
        else if (t[j] == '}' && --depth == 0) {
            close = j + 1;
            return true;
        }
    }
    return false;
}

// Applies every edit to the file's text; false (text unchanged for the caller) when one does not match exactly.
bool ApplyEdits(std::string& raw, const std::vector<Edit>& edits, const std::string& who) {
    if (!edits.empty() && edits[0].hex) {   // a binary file: byte edits of equal length only, no line-break handling
        std::string b = raw;
        for (const Edit& e : edits) {
            size_t n = e.hex ? CountOf(b, e.oldText) : 0;
            if (!e.hex || n != static_cast<size_t>(e.count)) {
                ds2::log().Write("%s: recipe line %d: the bytes occur %u times, expected %d (or a text edit in a binary file) - file left alone",
                                 who.c_str(), e.line, static_cast<unsigned>(n), e.count);
                return false;
            }
            for (size_t p = b.find(e.oldText); p != std::string::npos; p = b.find(e.oldText, p + e.newText.size()))
                b.replace(p, e.oldText.size(), e.newText);
        }
        raw = b;
        return true;
    }
    const bool crlf = raw.find("\r\n") != std::string::npos;
    std::string t = raw;
    if (crlf) ReplaceAll(t, "\r\n", "\n");
    for (const Edit& e : edits) {
        if (!e.block) {
            size_t n = CountOf(t, e.oldText);
            if (n != static_cast<size_t>(e.count)) {
                ds2::log().Write("%s: recipe line %d: the text occurs %u times, expected %d - file left alone", who.c_str(), e.line,
                                 static_cast<unsigned>(n), e.count);
                return false;
            }
            ReplaceAll(t, e.oldText, e.newText);
        } else {
            size_t n = CountOf(t, e.anchor);
            if (n != 1) {
                ds2::log().Write("%s: recipe line %d: the anchor occurs %u times, expected 1 - file left alone", who.c_str(), e.line,
                                 static_cast<unsigned>(n));
                return false;
            }
            size_t open = 0, close = 0;
            if (!Enclosing(t, t.find(e.anchor), open, close)) {
                ds2::log().Write("%s: recipe line %d: the anchor is not inside a { } block - file left alone", who.c_str(), e.line);
                return false;
            }
            std::string blk = t.substr(open, close - open);
            size_t m = CountOf(blk, e.oldText);
            if (m != 1) {
                ds2::log().Write("%s: recipe line %d: the text occurs %u times in the block, expected 1 - file left alone", who.c_str(),
                                 e.line, static_cast<unsigned>(m));
                return false;
            }
            blk.replace(blk.find(e.oldText), e.oldText.size(), e.newText);
            t = t.substr(0, open) + blk + t.substr(close);
        }
    }
    if (crlf) ReplaceAll(t, "\n", "\r\n");
    raw = t;
    return true;
}

// --- the cache folder -----------------------------------------------------------------------------------------------------
std::wstring CacheRoot(const std::wstring& modsRoot) {
    std::wstring root = modsRoot + L"\\.cache\\datapatch";
    if (MakeDirs(root)) {
        std::wstring probe = root + L"\\write.test";
        HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            return root;
        }
    }
    wchar_t local[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (!n || n >= MAX_PATH) return std::wstring();
    unsigned hash = 2166136261u;
    for (wchar_t c : LowerW(modsRoot)) hash = (hash ^ static_cast<unsigned>(c)) * 16777619u;
    wchar_t sub[32];
    swprintf_s(sub, L"%08x", hash);
    root = std::wstring(local) + L"\\DS2Revival\\datapatch\\" + sub;
    return MakeDirs(root) ? root : std::wstring();
}

std::vector<std::pair<std::string, std::string>> g_aliases;

}  // namespace

std::string Prepare(const std::wstring& modName, const std::wstring& modDir, const std::wstring& modsRoot, const std::wstring& exeDir,
                    const std::wstring& baseDir, bool brokenWorld, const std::vector<SectionSwitch>& switches) {
    const std::string who = "datapatch " + U8(modName);
    std::string text;
    if (!ReadAll(modDir + L"\\datapatch.txt", text)) {
        ds2::log().Write("%s: datapatch.txt cannot be read", who.c_str());
        return std::string();
    }
    if (text.size() >= 3 && !std::memcmp(text.data(), "\xEF\xBB\xBF", 3)) text.erase(0, 3);
    Recipe recipe;
    ParseRecipe(text, recipe, who, switches);
    if (!recipe.sections.empty()) {
        std::string list;
        for (const auto& sec : recipe.sections) list += (list.empty() ? "" : ", ") + sec.first + (sec.second ? " on" : " off");
        ds2::log().Write("%s: switches: %s", who.c_str(), list.c_str());
    }
    for (const auto& a : recipe.aliases) {
        bool dup = false;
        for (const auto& b : g_aliases) dup = dup || b.first == a.first;
        if (!dup) g_aliases.push_back(a);
    }
    if (recipe.files.empty()) {
        ds2::log().Write("%s: %u kill alias(es), no file edits", who.c_str(), static_cast<unsigned>(recipe.aliases.size()));
        return std::string();
    }
    // the tanks, in the engine's order of precedence (Broken World's own first)
    std::vector<std::wstring> paths;
    std::vector<std::wstring> dirs = {exeDir};
    if (brokenWorld && !baseDir.empty()) dirs.push_back(baseDir);
    for (const std::wstring& d : dirs)
        for (const wchar_t* sub : {L"Maps", L"maps", L"Resources"}) {
            const wchar_t* ext = sub[0] == L'R' ? L".ds2res" : L".ds2map";
            for (const std::wstring& n : ListNames(d + L"\\" + sub, ext)) {
                std::wstring p = d + L"\\" + sub + L"\\" + n;
                bool seen = false;
                for (const auto& q : paths) seen = seen || !_wcsicmp(q.c_str(), p.c_str());
                if (!seen) paths.push_back(p);
            }
        }
    if (g_bossPools && g_pools.empty()) {
        std::set<std::string> done;   // regions already read (Broken World's copy wins)
        for (const std::wstring& p : paths) {
            Tank t;
            if (!OpenTank(p, t)) continue;
            std::vector<std::pair<std::string, TankEntry>> found;
            CollectTuningFiles(t, found);
            for (auto& f : found) {
                if (!done.insert(f.first).second) continue;
                std::string tuning;
                if (!ReadEntry(t, f.second, tuning)) continue;
                Pool pool;
                pool.region = f.first;
                pool.bosses = MinibossTemplates(tuning);
                if (!pool.bosses.empty()) g_pools.push_back(pool);
            }
        }
        ds2::log().Write("%s: boss pools of %u regions read", who.c_str(), static_cast<unsigned>(g_pools.size()));
    }
    std::vector<Tank> tanks;   // opened lazily, only until every file is found
    size_t opened = 0;
    std::wstring root = CacheRoot(modsRoot);
    if (root.empty()) {
        ds2::log().Write("%s: no writable cache folder - the data patches are not applied", who.c_str());
        return std::string();
    }
    std::wstring dest = root + L"\\" + modName + L"\\" + (brokenWorld ? L"bw" : L"ds2");
    std::set<std::wstring> keep;
    unsigned done = 0, failed = 0, current = 0;
    for (const FileRecipe& fr : recipe.files) {
        std::string raw;
        bool found = false;
        for (size_t i = 0; i < paths.size() && !found; ++i) {
            if (i >= opened) {
                Tank t;
                if (OpenTank(paths[i], t)) tanks.push_back(std::move(t));
                else tanks.push_back(Tank());
                ++opened;
            }
            const Tank& t = tanks[i];
            TankEntry e;
            if (t.path.empty() || !FindInTank(t, fr.path, e)) continue;
            found = true;
            if (!ReadEntry(t, e, raw)) {
                ds2::log().Write("%s: %s in %s cannot be read - left alone", who.c_str(), fr.path.c_str(), U8(t.path).c_str());
                found = false;
                break;
            }
        }
        if (!found) {
            ds2::log().Write("%s: %s is not in the game's archives (another version of the game?) - skipped", who.c_str(), fr.path.c_str());
            ++failed;
            continue;
        }
        if (!ApplyEdits(raw, fr.edits, who + ": " + fr.path)) {
            ++failed;
            continue;
        }
        std::wstring rel = Widen(fr.path, CP_UTF8);
        for (auto& c : rel)
            if (c == L'/') c = L'\\';
        keep.insert(LowerW(rel));
        std::wstring out = dest + L"\\" + rel;
        std::string old;
        if (ReadAll(out, old) && old == raw) {
            ++current;
            continue;
        }
        size_t s = out.find_last_of(L'\\');
        HANDLE h = MakeDirs(out.substr(0, s)) ? CreateFileW(out.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)
                                              : INVALID_HANDLE_VALUE;
        DWORD put = 0;
        bool ok = h != INVALID_HANDLE_VALUE && WriteFile(h, raw.data(), static_cast<DWORD>(raw.size()), &put, nullptr) && put == raw.size();
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        if (!ok) {
            ds2::log().Write("%s: cannot write %s (error %lu)", who.c_str(), U8(out).c_str(), GetLastError());
            DeleteFileW(out.c_str());
            keep.erase(LowerW(rel));
            ++failed;
            continue;
        }
        ++done;
    }
    Sweep(dest, L"", keep);
    ds2::log().Write("%s: %u file(s) patched, %u already current, %u skipped; %u kill alias(es); cache %s", who.c_str(), done, current,
                     failed, static_cast<unsigned>(recipe.aliases.size()), U8(dest).c_str());
    if (keep.empty()) return std::string();
    std::string a = Narrow(dest, CP_ACP);
    if (Widen(a, CP_ACP) != dest) {
        ds2::log().Write("%s: the cache path is not ANSI - not mounted", who.c_str());
        return std::string();
    }
    return a;
}

// --- kill aliases ----------------------------------------------------------------------------------------------------------
namespace {

// A gpbstring<char> is one pointer to the characters, preceded by {length, reserved, reference count}; a reference count the
// game never brings to zero keeps a static string safe through copies.
struct FakeString {
    int length;
    int reserved;
    long refs;
    char text[96];
};
struct Alias {
    std::string victim;
    FakeString target;
    const char* chars;
    bool also;   // credit the entry in addition to the victim's own, instead of in place of it
};
std::vector<Alias*> g_active;

using KillFn = void(__fastcall*)(void* self, void* edx, const char** name, DWORD team);
KillFn g_teamKill, g_kill;
unsigned g_hits;

const char** Translate(const char** name, const char***  extra) {
    *extra = nullptr;
    if (!name || !*name) return name;
    for (Alias* a : g_active)
        if (!_stricmp(*name, a->victim.c_str())) {
            if (a->also) {
                *extra = &a->chars;
                return name;
            }
            ++g_hits;
            if (g_hits <= 8) ds2::log().Write("bestiary alias: a kill of %s counts for %s", a->victim.c_str(), a->chars);
            return &a->chars;
        }
    return name;
}

void SyncOpeningEntries();   // below: the opening-only entries on Veteran and Elite

void __fastcall HookTeamKill(void* self, void* edx, const char** name, DWORD team) {
    SyncOpeningEntries();
    const char** extra;
    const char** use = Translate(name, &extra);
    g_teamKill(self, edx, use, team);
    if (extra) g_teamKill(self, edx, extra, team);
}
void __fastcall HookKill(void* self, void* edx, const char** name, DWORD machine) {
    SyncOpeningEntries();
    const char** extra;
    const char** use = Translate(name, &extra);
    g_kill(self, edx, use, machine);
    if (extra) g_kill(self, edx, extra, machine);
}

KillFn HookExport(const char* decorated, KillFn hook, const char* what) {
    DWORD site = reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleA(nullptr), decorated));
    if (!site) {
        ds2::log().Write("SKIP %s: export not found", what);
        return nullptr;
    }
    // push ebp; mov ebp,esp; push ecx; push ecx|esi - five whole instructions (the same in the Steam and Broken World exes)
    const BYTE* b = reinterpret_cast<const BYTE*>(site);
    if (b[0] != 0x55 || b[1] != 0x8B || b[2] != 0xEC || b[3] != 0x51 || (b[4] != 0x51 && b[4] != 0x56)) {
        ds2::log().Write("SKIP %s @%08X: unexpected bytes", what, site);
        return nullptr;
    }
    BYTE expect[5];
    std::memcpy(expect, b, 5);
    return reinterpret_cast<KillFn>(ds2::Detour(site, expect, 5, reinterpret_cast<void*>(hook), what));
}

}  // namespace

// --- tuned spawns (the random encounters and boss spots) ----------------------------------------------------------------------
// TuningPlacement's single-spawn function (Steam 0x88003f): __thiscall(this, SpawnRec* rec, int nodeGuid), retn 8. rec[0xb] is the
// template name (what GoCloneReq / GoDb::FindCloneSource are given), rec[0xc] the spot id the monster is tagged with.
namespace {
using SpawnFn = void*(__fastcall*)(void* self, void* edx, void** rec, int node);
SpawnFn g_spawn;
int g_spawnLines;

std::string SpawnName(void* v) {
    auto printable = [](const char* c) { return !IsBadReadPtr(c, 2) && c[0] >= 'a' && c[0] <= 'z'; };
    const char* c = static_cast<const char*>(v);
    if (printable(c)) return c;
    if (!IsBadReadPtr(v, 4)) {
        const char* d = *static_cast<const char* const*>(v);
        if (printable(d)) return d;
    }
    return "?";
}

bool DirectName(void* v) {
    const char* c = static_cast<const char*>(v);
    return !IsBadReadPtr(c, 2) && c[0] >= 'a' && c[0] <= 'z';
}

using SingletonFn = void*(__cdecl*)();
using KillCountFn = int(__fastcall*)(void* qm, void* edx, const char** name);
SingletonFn g_qmSingleton;
KillCountFn g_getKillCount;
bool g_qmTried;
FakeString g_subStr;   // the substitute's name (one spawn at a time, on the main thread)
unsigned g_subCount;

// kills of the entry that `name` counts for, in the played difficulty (what the Bestiary shows); -1 = cannot ask
int KillsOf(const std::string& name) {
    if (!g_qmTried) {
        g_qmTried = true;
        HMODULE exe = GetModuleHandleA(nullptr);
        for (const char* kind : {"S", "C"}) {
            std::string n = std::string("?FUBI_GetClassSingleton@QuestManager@@") + kind + "APAV1@XZ";
            if (FARPROC f = GetProcAddress(exe, n.c_str())) {
                g_qmSingleton = reinterpret_cast<SingletonFn>(f);
                break;
            }
        }
        g_getKillCount = reinterpret_cast<KillCountFn>(GetProcAddress(exe, "?GetKillCount@QuestManager@@QAEHABV?$gpbstring@D@@@Z"));
        if (!g_qmSingleton || !g_getKillCount) ds2::log().Write("boss pools: QuestManager exports not found - no substitution");
    }
    if (!g_qmSingleton || !g_getKillCount || name.size() >= sizeof(FakeString::text)) return -1;
    void* qm = g_qmSingleton();
    if (!qm) return -1;
    FakeString fs;
    fs.length = static_cast<int>(name.size());
    fs.reserved = 0;
    fs.refs = 0x40000000;
    std::memcpy(fs.text, name.c_str(), name.size() + 1);
    const char* chars = fs.text;
    return g_getKillCount(qm, nullptr, &chars);
}

// The boss this spot should offer instead of `cur`, or "" (keep the game's pick). `cur` is a miniboss of some region(s); when the party
// already has a kill of its entry, the next boss in the region's list (after it, wrapping round) with no kill yet - and in every region
// that lists `cur` - is offered. Deterministic: no random numbers, and nothing changes when every boss of the pool is done.
std::string NextBoss(const std::string& cur) {
    std::vector<const Pool*> in;
    for (const Pool& p : g_pools)
        if (std::find(p.bosses.begin(), p.bosses.end(), cur) != p.bosses.end()) in.push_back(&p);
    if (in.empty()) return std::string();
    if (KillsOf(cur) < 1) return std::string();
    const std::vector<std::string>& first = in[0]->bosses;
    size_t at = std::find(first.begin(), first.end(), cur) - first.begin();
    for (size_t k = 1; k < first.size(); ++k) {
        const std::string& c = first[(at + k) % first.size()];
        bool everywhere = true;
        for (const Pool* p : in) everywhere = everywhere && std::find(p->bosses.begin(), p->bosses.end(), c) != p->bosses.end();
        if (everywhere && KillsOf(c) == 0) return c;
    }
    // A boss listed by several regions (the Vaarth bosses are in the Snowbrook caves and the cave dungeon): when the bosses all
    // regions share are done, take the first boss with no kill from any of those regions' lists (listing order).
    for (const Pool* p : in)
        for (const std::string& c : p->bosses)
            if (c != cur && KillsOf(c) == 0) return c;
    return std::string();
}

void* __fastcall HookSpawn(void* self, void* edx, void** rec, int node) {
    if (!rec || IsBadReadPtr(rec, 0x34)) return g_spawn(self, edx, rec, node);
    void* orig = rec[0xb];
    std::string cur = SpawnName(orig), alt;
    if (g_bossPools && cur != "?") alt = NextBoss(cur);
    if (g_spawnLog && g_spawnLines++ < 400)
        ds2::log().Write("tuned spawn: %s%s%s spot 0x%08X node 0x%08X%s", cur.c_str(), alt.empty() ? "" : " -> ", alt.c_str(),
                         static_cast<unsigned>(reinterpret_cast<DWORD>(rec[0xc])), static_cast<unsigned>(node), DirectName(orig) ? "" : " (indirect)");
    if (alt.empty() || alt.size() >= sizeof(FakeString::text)) return g_spawn(self, edx, rec, node);
    g_subStr.length = static_cast<int>(alt.size());
    g_subStr.reserved = 0;
    g_subStr.refs = 0x40000000;
    std::memcpy(g_subStr.text, alt.c_str(), alt.size() + 1);
    static const char* cell;
    cell = g_subStr.text;
    rec[0xb] = DirectName(orig) ? static_cast<void*>(g_subStr.text) : static_cast<void*>(&cell);
    if (++g_subCount <= 20) ds2::log().Write("boss pool: %s was already killed - the spot offers %s", cur.c_str(), alt.c_str());
    void* r = g_spawn(self, edx, rec, node);
    rec[0xb] = orig;
    return r;
}

// every clone request by name (GoCloneReq::Init(const char*)): "clonelog|text" logs the names that contain text (a diagnostic)
using InitFn = void(__fastcall*)(void* self, void* edx, const char* name);
InitFn g_cloneInit;
int g_cloneLines;
void __fastcall HookCloneInit(void* self, void* edx, const char* name) {
    if (name && !IsBadReadPtr(name, 2) && g_cloneLines < 300 && strstr(name, g_cloneLogFilter.c_str())) {
        ++g_cloneLines;
        ds2::log().Write("clone: %s", name);
    }
    g_cloneInit(self, edx, name);
}

void InstallSpawnHook() {
    if (!g_cloneLogFilter.empty()) {
        DWORD site = reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleA(nullptr), "?Init@GoCloneReq@@QAEXPBD@Z"));
        const BYTE* b = reinterpret_cast<const BYTE*>(site);
        if (site && b[0] == 0x55 && b[1] == 0x8B && b[2] == 0xEC && b[3] == 0x56 && b[4] == 0x8B && b[5] == 0xF1) {
            BYTE expect[6];
            std::memcpy(expect, b, 6);
            g_cloneInit = reinterpret_cast<InitFn>(ds2::Detour(site, expect, 6, reinterpret_cast<void*>(&HookCloneInit), "clone log"));
        } else {
            ds2::log().Write("SKIP clone log: GoCloneReq::Init not found or unexpected bytes");
        }
    }
    if (!g_spawnLog && !g_bossPools) return;
    DWORD site = ds2::FindUnique("55 8B EC 83 EC 70 A1 ?? ?? ?? ?? 53 8B 5D 08 83 7B 10 00 89 45 FC 89 4D A8 75");
    if (!site) {
        ds2::log().Write("SKIP tuned spawn hook: function not found");
        return;
    }
    BYTE expect[6];
    std::memcpy(expect, reinterpret_cast<void*>(site), 6);
    g_spawn = reinterpret_cast<SpawnFn>(ds2::Detour(site, expect, 6, reinterpret_cast<void*>(&HookSpawn), "tuned spawn hook"));
}
}  // namespace

// --- the kill map: an entry's own template belongs to the entry ------------------------------------------------------------
// At map load QuestManager builds a map (this+0x38, template name -> Bestiary entry template) from the monster_table: for each entry
// in turn it inserts "entry template -> itself", then "-> entry" for every leaf template below the entry's template, and a
// std::map insert never replaces. An entry whose template is also a leaf below another entry's template (the second Talon entry,
// talon_wounded_bestiary_stats, specializes talon_stats, entry #288) therefore ends up under the other entry when that entry's
// leaves were inserted first, and under itself when its own insert came first. Measured 2026-12-09 (kill map walked in the running
// games): Broken World 4 starts of 4 gave talon_stats, Steam 3 of 4 gave itself and 1 of 4 gave talon_stats - the order the entries
// are visited in is not the file's order and is not the same from start to start (the cause of that order is not established).
// The rule here, applied the moment the game's own insert is refused: when an insert is "T -> T" (an entry's own template) and the
// key is already there under another entry, the key is changed to T. Only the QuestManager's map is touched.
namespace {
using MapInsertFn = void*(__fastcall*)(void* self, void* edx, void** out, void** value);
MapInsertFn g_mapInsert;
std::set<std::string> g_ownFixed;

void* QuestManagerNow() {
    using Single = void*(__cdecl*)();
    static Single single;
    static bool tried;
    if (!tried) {
        tried = true;
        HMODULE exe = GetModuleHandleA(nullptr);
        for (const char* kind : {"S", "C"})
            if (FARPROC f = GetProcAddress(exe, (std::string("?FUBI_GetClassSingleton@QuestManager@@") + kind + "APAV1@XZ").c_str())) {
                single = reinterpret_cast<Single>(f);
                break;
            }
    }
    return single ? single() : nullptr;
}

bool Readable(const void* p, size_t n) { return p && !IsBadReadPtr(p, n); }

void* __fastcall HookMapInsert(void* self, void* edx, void** out, void** value) {
    void* r = g_mapInsert(self, edx, out, value);
    // out = {iterator (the node), inserted}; only a refused insert of "T -> T" matters
    if (!Readable(out, 8) || !Readable(value, 8) || (reinterpret_cast<const BYTE*>(out)[4] & 1)) return r;
    const char* k = static_cast<const char*>(value[0]);
    const char* v = static_cast<const char*>(value[1]);
    void** node = static_cast<void**>(out[0]);
    if (!Readable(k, 4) || !Readable(v, 4) || !Readable(node, 0x18) || _stricmp(k, v)) return r;
    const char* old = static_cast<const char*>(node[4]);
    if (!Readable(old, 4) || !_stricmp(old, v)) return r;
    void* qm = QuestManagerNow();
    if (!qm || static_cast<char*>(self) != static_cast<char*>(qm) + 0x38) return r;
    // share the entry's string the way the game's own copy does (reference count in the word before the characters); the old value
    // string stays referenced (a few bytes kept, never freed under another node)
    LONG* refs = reinterpret_cast<LONG*>(const_cast<char*>(v) - 4);
    if (*refs >= 0xfffe) {
        ds2::log().Write("bestiary kill map: %s stays under %s (its entry string cannot be shared)", k, old);
        return r;
    }
    InterlockedIncrement(refs);
    node[4] = const_cast<char*>(v);
    if (g_ownFixed.insert(Lower(k)).second)
        ds2::log().Write("bestiary kill map: %s was counted for the entry of %s; it counts for its own entry", k, old);
    return r;
}

void InstallOwnEntryFix() {
    static bool done;
    if (!g_ownEntry || done) return;
    done = true;
    // the builder's own-template insert: lea eax,[ebp-2c]; push eax; lea eax,[ebp-40]; push eax; lea ecx,[esi+38]; call <map insert>
    DWORD site = ds2::FindUnique("8D 45 D4 50 8D 45 C0 50 8D 4E 38 E8 ?? ?? ?? ?? 8D 4D D8 E8");
    if (!site) {
        ds2::log().Write("SKIP bestiary kill map fix: the map builder was not found");
        return;
    }
    DWORD fn = site + 16 + *reinterpret_cast<const int*>(site + 12);
    const BYTE* b = reinterpret_cast<const BYTE*>(fn);
    // push ebp; mov ebp,esp; sub esp,8; push ebx; mov ebx,[ebp+0xc]: the start of std::map<gpbstring,gpbstring>::insert
    static const BYTE start[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x53, 0x8B, 0x5D, 0x0C};
    if (IsBadReadPtr(b, sizeof(start)) || std::memcmp(b, start, sizeof(start))) {
        ds2::log().Write("SKIP bestiary kill map fix @%08X: unexpected bytes", fn);
        return;
    }
    BYTE expect[6];
    std::memcpy(expect, b, 6);
    g_mapInsert = reinterpret_cast<MapInsertFn>(ds2::Detour(fn, expect, 6, reinterpret_cast<void*>(&HookMapInsert), "bestiary kill map fix"));
}
}  // namespace

// --- opening-only entries on Veteran and Elite ----------------------------------------------------------------------------------
// A new Veteran or Elite game starts after the opening, and the journal keeps the kill counts per difficulty ("k:<entry template>" in
// the section of the difficulty being played, see QuestManager's kill helper at Steam 0x86d596), so an entry whose monsters stand only
// in the opening (Bracken Defender, Forest Golem, Mystic Protector, Ketril, Infused Ketril) stays empty there. The Bestiary screen asks
// QuestManager::GetKillCount, which reads the played difficulty's count. The rule, run at every GetKillCount and before every kill is
// counted: on "veteran" or "elite", for each "opening|" entry, when the "mercenary" section holds a higher k: than the played section
// the played section's k: is set to it. Counts only ever go up; other keys, other entries and the Mercenary section are never written.
// The journal is the LocalJournal singleton; its layout, read from the exe: this[0] = the played section's map, this[1] = its name,
// this+8 = the map of all sections (head node at this[3]); a node is {left, parent, right, key characters, section map} from +0.
// The Mercenary count is read with the game's own GetInt while this[0] points at the Mercenary section (main thread only, restored
// at once), so the game's own string order is used for the lookup.
namespace {
using JournalSingleFn = void*(__cdecl*)();
using JournalGetFn = int(__fastcall*)(void* self, void* edx, const char* key);
using JournalSetFn = void(__fastcall*)(void* self, void* edx, const char* key, int value, bool allSections);
using GetKillCountFn = int(__fastcall*)(void* qm, void* edx, const char** name);
JournalSingleFn g_jSingle;
JournalGetFn g_jGet;
JournalSetFn g_jSet;
GetKillCountFn g_killCountOrig;
std::vector<std::string> g_openingKeys;   // "k:<entry template>"
std::set<std::string> g_openingLogged;

// the section map of the section called `name`, or null
void* FindSection(void* journal, const char* name) {
    char* const j = static_cast<char*>(journal);
    char* const head = *reinterpret_cast<char**>(j + 0xc);
    if (!Readable(head, 8)) return nullptr;
    std::vector<char*> todo;
    todo.push_back(*reinterpret_cast<char**>(head + 4));   // the root
    for (int steps = 0; !todo.empty() && steps < 64; ++steps) {
        char* n = todo.back();
        todo.pop_back();
        if (n == head || !Readable(n, 0x14)) continue;
        const char* key = *reinterpret_cast<const char**>(n + 0xc);
        if (Readable(key, 2) && !_stricmp(key, name)) return n + 0x10;
        todo.push_back(*reinterpret_cast<char**>(n));
        todo.push_back(*reinterpret_cast<char**>(n + 8));
    }
    return nullptr;
}

void SyncOpeningEntries() {
    if (g_openingKeys.empty() || !g_jSingle || !g_jGet || !g_jSet) return;
    void* const j = g_jSingle();
    if (!Readable(j, 0x10)) return;
    const char* played = *reinterpret_cast<const char* const*>(static_cast<char*>(j) + 4);
    if (!Readable(played, 2) || (_stricmp(played, "veteran") && _stricmp(played, "elite"))) return;
    void* const merc = FindSection(j, "mercenary");
    if (!merc) return;
    void** const slot = static_cast<void**>(j);
    for (const std::string& key : g_openingKeys) {
        void* const keep = *slot;
        *slot = merc;
        const int fromMerc = g_jGet(j, nullptr, key.c_str());
        *slot = keep;
        if (fromMerc <= 0) continue;
        const int now = g_jGet(j, nullptr, key.c_str());
        if (fromMerc <= now) continue;
        g_jSet(j, nullptr, key.c_str(), fromMerc, false);
        char line[200];
        sprintf_s(line, "%s on %s: %d -> %d", key.c_str(), played, now, fromMerc);
        if (g_openingLogged.insert(line).second) ds2::log().Write("bestiary opening entries: %s (the party's Mercenary kills)", line);
    }
}

int __fastcall HookGetKillCount(void* qm, void* edx, const char** name) {
    SyncOpeningEntries();
    return g_killCountOrig(qm, edx, name);
}

void InstallOpeningEntries() {
    static bool done;
    if (g_opening.empty() || done) return;
    done = true;
    HMODULE exe = GetModuleHandleA(nullptr);
    for (const char* kind : {"S", "C"})
        if (FARPROC f = GetProcAddress(exe, (std::string("?FUBI_GetClassSingleton@LocalJournal@@") + kind + "APAV1@XZ").c_str())) {
            g_jSingle = reinterpret_cast<JournalSingleFn>(f);
            break;
        }
    g_jGet = reinterpret_cast<JournalGetFn>(GetProcAddress(exe, "?GetInt@LocalJournal@@QBEHPBD@Z"));
    g_jSet = reinterpret_cast<JournalSetFn>(GetProcAddress(exe, "?SetInt@LocalJournal@@QAEXPBDH_N@Z"));
    const DWORD site = reinterpret_cast<DWORD>(GetProcAddress(exe, "?GetKillCount@QuestManager@@QAEHABV?$gpbstring@D@@@Z"));
    if (!g_jSingle || !g_jGet || !g_jSet || !site) {
        ds2::log().Write("SKIP bestiary opening entries: LocalJournal / GetKillCount exports not found");
        return;
    }
    // push ebp; mov ebp,esp; push esi; push [ebp+8]: the start of QuestManager::GetKillCount (the same in the Steam and Broken World exes)
    static const BYTE start[] = {0x55, 0x8B, 0xEC, 0x56, 0xFF, 0x75, 0x08};
    g_killCountOrig = reinterpret_cast<GetKillCountFn>(
        ds2::DetourOrChain(site, start, sizeof(start), reinterpret_cast<void*>(&HookGetKillCount), "bestiary opening entries (GetKillCount)"));
    if (!g_killCountOrig) return;
    for (const std::string& e : g_opening) g_openingKeys.push_back("k:" + e);
    ds2::log().Write("bestiary opening entries: %u entr%s", static_cast<unsigned>(g_opening.size()), g_opening.size() == 1 ? "y" : "ies");
}
}  // namespace

void InstallKillAliases() {
    InstallSpawnHook();
    InstallOwnEntryFix();
    InstallOpeningEntries();
    static bool killHooks;
    if ((g_aliases.empty() && g_openingKeys.empty()) || killHooks) return;
    killHooks = true;
    for (const auto& a : g_aliases) {
        Alias* al = new Alias();
        std::string to = a.second;
        al->also = to.size() > 5 && to.compare(to.size() - 5, 5, "|also") == 0;
        if (al->also) to.erase(to.size() - 5);
        if (to.size() >= sizeof(FakeString::text)) {
            delete al;
            continue;
        }
        al->victim = a.first;
        al->target.length = static_cast<int>(to.size());
        al->target.reserved = 0;
        al->target.refs = 0x40000000;
        std::memcpy(al->target.text, to.c_str(), to.size() + 1);
        al->chars = al->target.text;
        g_active.push_back(al);
    }
    g_teamKill = HookExport("?SAddToTeamKillCount@QuestManager@@QAEXABV?$gpbstring@D@@K@Z", HookTeamKill, "bestiary kill alias (team kills)");
    g_kill = HookExport("?SAddToKillCount@QuestManager@@QAEXABV?$gpbstring@D@@K@Z", HookKill, "bestiary kill alias (machine kills)");
    if (g_teamKill || g_kill)
        ds2::log().Write("bestiary kill aliases: %u template(s)", static_cast<unsigned>(g_active.size()));
}

}  // namespace datapatch
