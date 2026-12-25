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
#include "../bestiary/bestiary.h"
#include "../modloader/tank.h"

#include <algorithm>
#include <cwctype>
#include <set>

namespace datapatch {
using namespace tank;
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
std::wstring LowerW(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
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

// --- the recipe ---------------------------------------------------------------------------------------------------------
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
    bestiary::Aliases aliases;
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
        if (bestiary::ParseDirective(f, r.aliases)) continue;
        if (f[0] == "file" && f.size() == 2 && !f[1].empty()) {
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

}  // namespace

// the tanks, in the engine's order of precedence (Broken World's own first)
std::vector<std::wstring> GameTanks(const std::wstring& exeDir, const std::wstring& baseDir, bool brokenWorld) {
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
    return paths;
}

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
    bestiary::AddAliases(recipe.aliases);
    if (recipe.files.empty()) {
        ds2::log().Write("%s: %u kill alias(es), no file edits", who.c_str(), static_cast<unsigned>(recipe.aliases.size()));
        return std::string();
    }
    const std::vector<std::wstring> paths = GameTanks(exeDir, baseDir, brokenWorld);
    bestiary::LoadPools(paths, who);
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

}  // namespace datapatch
