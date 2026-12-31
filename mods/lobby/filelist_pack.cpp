// The list of archives as text, and what differs between two of them. No game code here: mods/lobby/test/filelist_test.cpp.
#include "filelist.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace filelist {
namespace {

constexpr char kVersion = '1';
constexpr int kMostParts = 24;       // about 100 archives; more than that: the ones that only hold looks and sounds are left out first

std::string Lower(std::string s) {
    for (char& c : s) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    return s;
}

int Rank(char kind) { return kind == 'm' ? 0 : kind == 'd' ? 1 : 2; }

// Names travel in a chat line whose keys and values are separated by backslashes: everything unusual is written as %xx.
std::string Quote(const std::string& s) {
    std::string out;
    for (char ch : s) {
        const BYTE c = static_cast<BYTE>(ch);
        if (c > 0x20 && c < 0x7f && !std::strchr("%\\/|:;\"", c)) out += ch;
        else { char b[4]; sprintf_s(b, "%%%02x", c); out += b; }
    }
    return out;
}

std::string Unquote(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '%' || i + 2 >= s.size()) { out += s[i]; continue; }
        const char hex[3] = {s[i + 1], s[i + 2], 0};
        const char c = static_cast<char>(std::strtoul(hex, nullptr, 16));
        out += static_cast<BYTE>(c) < 0x20 ? '?' : c;       // from another player's PC: never a control character
        i += 2;
    }
    return out;
}

// "DS1_Map_Yesterhaven_v1.01" -> "ds1_map_yesterhaven": two versions of an archive often differ only in the number at the end.
std::string Stem(const std::string& name) {
    const std::string s = Lower(name);
    const size_t cut = s.find_last_of("_- ");
    if (cut == std::string::npos || cut < 3) return s;
    size_t i = cut + 1;
    for (const char* word : {"version", "beta", "alpha", "rc", "v"})
        if (s.compare(i, std::strlen(word), word) == 0) { i += std::strlen(word); break; }
    if (i >= s.size() || s[i] < '0' || s[i] > '9') return s;
    while (i < s.size() && ((s[i] >= '0' && s[i] <= '9') || s[i] == '.')) ++i;
    return s.size() - i <= 1 ? s.substr(0, cut) : s;        // one letter may follow ("beta02e")
}

std::string Date(DWORD d) {
    char b[16];
    sprintf_s(b, "%04lu-%02lu-%02lu", d / 10000 % 10000, d / 100 % 100, d % 100);
    return b;
}

}  // namespace

std::vector<std::string> Pack(std::vector<File> files) {
    std::stable_sort(files.begin(), files.end(), [](const File& a, const File& b) { return Rank(a.kind) < Rank(b.kind); });
    std::string all;
    for (const File& f : files) {
        char b[32];
        sprintf_s(b, "|%c%08lx%08lu", f.kind, f.sum, f.date % 100000000);
        const std::string one = b + Quote(f.name);
        if (all.size() + one.size() > kPart * kMostParts) break;
        all += one;
    }
    std::vector<std::string> parts(1);
    for (size_t at = 0; at < all.size(); at += kPart) parts.push_back(all.substr(at, kPart));
    parts[0] = kVersion + std::to_string(parts.size() - 1);
    return parts;
}

int Parts(const std::string& head) {
    const int n = head.size() > 1 && head.size() < 5 && head[0] == kVersion ? std::atoi(head.c_str() + 1) : 0;
    return n > 0 && n <= kMostParts ? n : 0;
}

std::vector<File> Unpack(const std::vector<std::string>& parts) {
    std::string all;
    for (const std::string& p : parts) all += p;
    std::vector<File> files;
    for (size_t at = all.find('|'); at != std::string::npos;) {
        const size_t end = all.find('|', at + 1);
        const std::string one = all.substr(at + 1, end == std::string::npos ? end : end - at - 1);
        at = end;
        if (one.size() < 18) continue;
        File f;
        f.kind = one[0];
        f.sum = std::strtoul(one.substr(1, 8).c_str(), nullptr, 16);
        f.date = std::strtoul(one.substr(9, 8).c_str(), nullptr, 10);
        f.name = Unquote(one.substr(17)).substr(0, 80);
        files.push_back(f);
    }
    return files;
}

std::vector<std::string> Compare(const std::vector<File>& host, const std::vector<File>& mine, int* harmless) {
    std::vector<const File*> onlyHost, onlyMine;
    std::vector<std::pair<int, std::string>> found;
    *harmless = 0;
    auto say = [&](char kind, const std::string& line) {
        if (kind == 'x') ++*harmless;
        else found.emplace_back(Rank(kind), line);
    };
    for (const File& m : mine)
        if (std::none_of(host.begin(), host.end(), [&](const File& h) { return Lower(h.name) == Lower(m.name) || h.sum == m.sum; })) onlyMine.push_back(&m);
    for (const File& h : host) {
        if (std::any_of(mine.begin(), mine.end(), [&](const File& m) { return m.sum == h.sum; })) continue;    // the same archive, under any name
        const auto same = std::find_if(mine.begin(), mine.end(), [&](const File& m) { return Lower(m.name) == Lower(h.name); });
        if (same == mine.end()) { onlyHost.push_back(&h); continue; }
        std::string line = h.name + ": ";
        if (same->date < h.date) line += "yours is older (" + Date(same->date) + ")";
        else if (same->date > h.date) line += "yours is newer (" + Date(same->date) + ")";
        else line += "not the same file as the host's";
        say(h.kind, line);
    }
    for (const File* h : onlyHost) {
        const auto other = std::find_if(onlyMine.begin(), onlyMine.end(), [&](const File* m) { return Stem(m->name) == Stem(h->name); });
        if (other == onlyMine.end()) { say(h->kind, h->name + ": missing on your PC"); continue; }
        say(h->kind, h->name + ": you have " + (*other)->name);
        onlyMine.erase(other);
    }
    for (const File* m : onlyMine) say(m->kind, m->name + ": only on your PC");
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::string> lines;
    for (const auto& f : found) lines.push_back(f.second);
    return lines;
}

std::string Text(const std::vector<std::string>& lines, int harmless, size_t room) {
    if (lines.empty()) return std::string();
    auto height = [](const std::string& l) { return 1 + (l.size() - 1) / 58; };
    size_t all = 0, used = 0, shown = 0;
    for (const std::string& l : lines) all += height(l);
    std::string t = "\n\nThese files differ:";
    for (; shown < lines.size() && (!shown || used + height(lines[shown]) <= room - (all > room)); ++shown) {
        used += height(lines[shown]);
        t += "\n" + lines[shown];
    }
    if (shown < lines.size()) t += "\nand " + std::to_string(lines.size() - shown) + " more, see DS2Revival.log";
    else if (harmless && used < room) t += "\n" + std::to_string(harmless) + (harmless == 1 ? " more differs" : " more differ") + " only in looks or sounds.";
    return t;
}

}  // namespace filelist
