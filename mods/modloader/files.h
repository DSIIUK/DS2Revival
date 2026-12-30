// The files of a mod folder: names, small text files, the index of a tank archive.
#pragma once
#include "../common/plugin.h"
#include <string>
#include <vector>

namespace modfiles {

std::string Narrow(const std::wstring& w, UINT cp = CP_ACP);
std::wstring Widen(const std::string& s, UINT cp);
std::string U8(const std::wstring& w);
std::wstring Lower(std::wstring s);
bool IEndsWith(const std::wstring& s, const wchar_t* tail);
bool IsDir(const std::wstring& p);
std::vector<WIN32_FIND_DATAW> List(const std::wstring& dir);   // sorted by name, without "." and ".."
bool IsTankName(const std::wstring& n);                        // *.ds2res, *.ds2map
std::string ResPath(const std::wstring& rel);                  // the name of a loose file inside the game
// The paths inside a tank and its header priority. False = not a tank, or its index is damaged (the engine would stop with an error).
bool ReadTankIndex(const std::wstring& path, std::vector<std::string>& files, int& priority);
void CollectLoose(const std::wstring& dir, const std::wstring& rel, std::vector<std::wstring>& out);   // the loose files below a mod's folder
std::wstring ReadText(const std::wstring& file);

// Calls fn(line) for every non-blank line, trimmed.
template <class Fn>
void EachLine(const std::wstring& w, Fn fn) {
    size_t at = 0;
    while (at <= w.size()) {
        size_t end = w.find_first_of(L"\r\n", at);
        std::wstring line = w.substr(at, end == std::wstring::npos ? std::wstring::npos : end - at);
        at = end == std::wstring::npos ? w.size() + 1 : end + 1;
        size_t a = line.find_first_not_of(L" \t"), b = line.find_last_not_of(L" \t");
        if (a == std::wstring::npos) continue;
        fn(line.substr(a, b - a + 1));
    }
}

}  // namespace modfiles
