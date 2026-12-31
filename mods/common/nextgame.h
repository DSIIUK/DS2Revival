// One game follows another: "Start the other game now" on the settings page, and the restart of the mod manager.
//
// The running game starts the next one and then closes the ordinary way. The next one must not go on before the first has ended (two games at
// once are refused, and both would write the same settings), so the first plugin that loads in it waits for that process. What the next game
// needs to know travels in one environment variable, "<process id>|<words>", which only the started process gets:
//   chosen     the player picked this game: the launcher in the main game does not start Broken World instead
//   nomods     start without mods, this once
//   continue   go on with the last hero as soon as the main menu is there
// ds2::next::Has("word") asks for them in any plugin.
#pragma once
#include "patch.h"
#include <cstdlib>
#include <cstring>
#include <string>

namespace ds2 {

// Is a key held while the game starts? Tests have no keyboard: DS2REVIVAL_HOLD="shift ctrl" stands in for it, and in a test game (DS2DEV_DOCS) the real one does not count: on
// 2026-12-30 somebody typed a capital letter at this PC, and a test became the other game.
inline bool HeldAtStart(int vk, const char* word) {
    char v[64];
    const DWORD n = GetEnvironmentVariableA("DS2REVIVAL_HOLD", v, sizeof(v));
    if (n && n < sizeof(v)) return std::strstr(v, word) != nullptr;
    return !GetEnvironmentVariableA("DS2DEV_DOCS", nullptr, 0) && GetAsyncKeyState(vk) < 0;
}

namespace next {

constexpr char kFrom[] = "DS2REVIVAL_NEXT";      // set for the started game only
constexpr char kWords[] = "DS2REVIVAL_STARTED";  // the words, for the other plugins of that game
constexpr DWORD kWaitMs = 30000;

// Called by every plugin as it starts, before it opens its log or reads a file: the first one finds the variable and waits. Returns the line for
// the log ("" = this game was started the ordinary way).
inline std::string Arrive() {
    char v[128], line[160];
    const DWORD n = GetEnvironmentVariableA(kFrom, v, sizeof(v));
    if (!n || n >= sizeof(v)) return "";
    SetEnvironmentVariableA(kFrom, nullptr);
    const char* bar = std::strchr(v, '|');
    if (!bar) return "";
    SetEnvironmentVariableA(kWords, bar + 1);
    const DWORD pid = std::strtoul(v, nullptr, 10);
    HANDLE before = pid && pid != GetCurrentProcessId() ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    if (!before) {
        sprintf_s(line, "started by a game that has closed (%s)", bar + 1);
        return line;
    }
    const DWORD t0 = GetTickCount();
    const bool ended = WaitForSingleObject(before, kWaitMs) == WAIT_OBJECT_0;
    CloseHandle(before);
    sprintf_s(line, "started by the game before (%s): it %s after %lu ms", bar + 1, ended ? "closed" : "still runs", GetTickCount() - t0);
    return line;
}

inline bool Has(const char* word) {
    char v[64];
    const DWORD n = GetEnvironmentVariableA(kWords, v, sizeof(v));
    return n && n < sizeof(v) && std::strstr(v, word) != nullptr;
}

// The arguments of this process without the program itself (Steam's launch options stay in force).
inline std::string Arguments() {
    const char* a = GetCommandLineA();
    if (*a == '"') {
        a = std::strchr(a + 1, '"');
        a = a ? a + 1 : "";
    } else {
        while (*a && *a != ' ') ++a;
    }
    return a;
}

// Starts `exe`; the caller closes this game afterwards. False = nothing was started.
inline bool Start(const std::string& exe, const char* words) {
    const size_t slash = exe.rfind('\\');
    if (slash == std::string::npos) return false;
    char from[96], old[64];
    sprintf_s(from, "%lu|%s", GetCurrentProcessId(), words);
    const DWORD had = GetEnvironmentVariableA(kWords, old, sizeof(old));
    SetEnvironmentVariableA(kFrom, from);
    SetEnvironmentVariableA(kWords, nullptr);
    std::string line = "\"" + exe + "\"" + Arguments();
    STARTUPINFOA si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    const bool ok = CreateProcessA(exe.c_str(), &line[0], nullptr, nullptr, FALSE, 0, nullptr, exe.substr(0, slash).c_str(), &si, &pi) != 0;
    const DWORD error = GetLastError();
    SetEnvironmentVariableA(kFrom, nullptr);
    if (had && had < sizeof(old)) SetEnvironmentVariableA(kWords, old);
    if (!ok) {
        log().Write("could not start %s (error %lu)", exe.c_str(), error);
        return false;
    }
    log().Write("started %s (process %lu, %s); this game closes now", exe.c_str(), pi.dwProcessId, words);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

}  // namespace next
}  // namespace ds2
