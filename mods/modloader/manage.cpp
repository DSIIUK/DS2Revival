#include "manage.h"
#include "files.h"
#include "../common/plugin.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <set>

namespace manage {
using namespace modfiles;

namespace {

std::wstring OrderFile(const std::wstring& root) { return root + L"\\load_order.txt"; }

// load_order.txt: one folder per line, "-Name" = off, # and ; are comments.
bool Comment(const std::wstring& line) { return line[0] == L'#' || line[0] == L';'; }
std::vector<Entry> ReadOrder(const std::wstring& root) {
    std::vector<Entry> out;
    EachLine(ReadText(OrderFile(root)), [&](std::wstring line) {
        if (Comment(line)) return;
        const bool on = line[0] != L'-';
        if (!on) {
            const size_t a = line.find_first_not_of(L" \t-");
            line = a == std::wstring::npos ? std::wstring() : line.substr(a);
        }
        while (!line.empty() && (line.back() == L'\\' || line.back() == L'/')) line.pop_back();
        if (!line.empty()) out.push_back({line, on});
    });
    return out;
}

bool WriteFileWhole(const std::wstring& file, const std::string& text) {
    const std::wstring temp = file + L".tmp";
    HANDLE h = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    const bool ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &put, nullptr) && put == text.size();
    CloseHandle(h);
    if (ok && MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(temp.c_str());
    return false;
}

std::string Extension(const std::string& path) {
    const size_t dot = path.rfind('.'), slash = path.rfind('/');
    return dot == std::string::npos || (slash != std::string::npos && dot < slash) ? std::string() : path.substr(dot + 1);
}

std::wstring g_note;    // the file that says "a start with mods is under way"
std::string g_before;   // what it said as this start began: the start before this one did not get to the main menu
bool g_noted;           // it is there now

}  // namespace

std::vector<Entry> Order(const std::wstring& root, bool log) {
    std::vector<std::wstring> names;
    for (const auto& f : List(root))
        if ((f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && f.cFileName[0] != L'.' && f.cFileName[0] != L'_') names.push_back(f.cFileName);
    const std::vector<Entry> listed = ReadOrder(root);
    if (log && !listed.empty()) ds2::log().Write("load order from %s (%u lines)", U8(OrderFile(root)).c_str(), static_cast<unsigned>(listed.size()));
    std::vector<Entry> out;
    std::set<std::wstring> placed;   // lower case
    for (const Entry& e : listed) {
        const auto it = std::find_if(names.begin(), names.end(), [&](const std::wstring& n) { return !_wcsicmp(n.c_str(), e.name.c_str()); });
        if (it == names.end()) {
            if (log) ds2::log().Write("  load_order.txt: no folder \"%s\" - ignored", U8(e.name).c_str());
            continue;
        }
        if (placed.insert(Lower(*it)).second) out.push_back({*it, e.on});
    }
    size_t own = 0;
    for (const std::wstring& n : names) {   // what comes with DS2 Revival is loaded first, so a player's mod wins over it; a new mod is loaded last
        if (!placed.insert(Lower(n)).second) continue;
        if (Included(n)) out.insert(out.begin() + own++, {n, true});
        else out.push_back({n, true});
    }
    return out;
}

bool WriteOrder(const std::wstring& root, const std::vector<Entry>& order) {
    std::string text;
    bool top = true;
    EachLine(ReadText(OrderFile(root)), [&](const std::wstring& line) {
        if (!Comment(line)) top = false;
        else if (top) text += U8(line) + "\r\n";
    });
    if (text.empty())
        text = "# The mods in load order: where two mods hold the same file, the later line wins. A minus sign in front turns a mod off.\r\n"
               "# Options > Revival > Mods writes this file; it can be edited by hand as well.\r\n";
    for (const Entry& e : order) text += (e.on ? "" : "-") + U8(e.name) + "\r\n";
    const bool ok = WriteFileWhole(OrderFile(root), text);
    ds2::log().Write(ok ? "saved %s" : "could not write %s", U8(OrderFile(root)).c_str());
    return ok;
}

bool Included(const std::wstring& name) {   // the two fixes of the package, and the HD pack
    return !_wcsicmp(name.c_str(), L"BestiaryFix") || !_wcsicmp(name.c_str(), L"QuestFixes") || !_wcsnicmp(name.c_str(), L"DS2Revival-HD", 13);
}

bool LiveFile(const std::string& path) {
    static const std::set<std::string> kinds = {"dds", "raw", "asp", "prs", "wav", "mp3"};
    return (!path.compare(0, 4, "art/") || !path.compare(0, 6, "sound/")) && kinds.count(Extension(path)) != 0;
}
bool ChangesRules(const std::string& path) {
    const std::string kind = Extension(path);
    return !path.compare(0, 6, "world/") && (kind == "gas" || kind == "skrit");
}

Info ReadInfo(const std::wstring& dir) {
    Info info;
    bool inMod = false;
    EachLine(ReadText(dir + L"\\modinfo.ini"), [&](const std::wstring& line) {
        if (Comment(line)) return;
        if (line[0] == L'[') {
            inMod = Lower(line.substr(0, line.find(L']') + 1)) == L"[mod]";
            return;
        }
        const size_t eq = line.find(L'=');
        if (!inMod || eq == std::wstring::npos) return;
        std::wstring key = Lower(line.substr(0, eq)), value = line.substr(eq + 1);
        while (!key.empty() && (key.back() == L' ' || key.back() == L'\t')) key.pop_back();
        const size_t a = value.find_first_not_of(L" \t");
        std::string* to = key == L"title" ? &info.title : key == L"version" ? &info.version : key == L"author" ? &info.author : key == L"about" ? &info.about : nullptr;
        if (!to || a == std::wstring::npos) return;
        *to = Narrow(value.substr(a));   // the game's texts are in the code page of the PC
        for (char& c : *to)
            if (static_cast<unsigned char>(c) < ' ') c = ' ';
    });
    return info;
}

std::string LeftOut(const std::wstring& folder, bool bw) {
    g_note = folder + L"\\.cache\\" + (bw ? L"starting-bw.txt" : L"starting-ds2.txt");
    g_before = Narrow(ReadText(g_note));
    g_noted = !g_before.empty();
    if (ds2::next::Has("nomods")) return "asked";
    if (ds2::HeldAtStart(VK_CONTROL, "ctrl")) return "key";
    if (g_before.empty()) return "";
    // Another game of the same folder may be starting at this moment (tests do that): then nothing has failed.
    if (HANDLE other = OpenProcess(SYNCHRONIZE, FALSE, std::strtoul(g_before.c_str(), nullptr, 10))) {
        const bool runs = WaitForSingleObject(other, 0) == WAIT_TIMEOUT;
        CloseHandle(other);
        if (runs) return "";
    }
    return "failed";
}

void Starting(int mods) {
    if (mods <= 0 || g_note.empty()) return;
    CreateDirectoryW(g_note.substr(0, g_note.rfind(L'\\')).c_str(), nullptr);
    g_noted = WriteFileWhole(g_note, std::to_string(GetCurrentProcessId()) + "\r\n");
}
void Arrived() {
    if (!g_noted) return;
    g_noted = false;
    DeleteFileW(g_note.c_str());
}
void HandedOver() {
    if (g_before.empty()) Arrived();
    else if (g_noted) WriteFileWhole(g_note, g_before);
}

}  // namespace manage
