#include "storage.h"
#include <set>
#include <tlhelp32.h>

namespace options {
const char* g_ini;

namespace {

using Live_t = int(__stdcall*)(const char* section, const char* key, const char* value);
std::set<std::string> g_restartRows;   // rows saved but not applied in the running game (a restart is needed), by "Section.Key"
std::set<std::string> g_uselessRows;   // rows whose value a plugin took although it cannot work on this PC
int CallLive(Live_t fn, const char* section, const char* key, const char* value) {   // (no objects here: __try)
    __try { return fn(section, key, value); } __except (PassAv(GetExceptionCode())) { return -2; }
}

}  // namespace

// ---- the settings file ---------------------------------------------------------------------------------------------------------
std::string GetSetting(const char* section, const char* key) {
    std::string bytes, v;
    ds2::settings::Doc d;
    if (ds2::settings::ReadAll(g_ini, bytes) && ds2::settings::Parse(bytes, d) && ds2::settings::GetValue(d, section, key, v)) return ds2::settings::Trim(v);
    ds2::settings::Doc def = ds2::settings::DefaultDoc();
    if (ds2::settings::GetValue(def, section, key, v)) return ds2::settings::Trim(v);
    return "";
}
// One value into the player's file: the line is changed in place (or added to its section), everything else stays; the file is replaced
// atomically under the same named mutex the plugins' start-up uses. A file that does not exist is not made here (the plugins make it).
bool PutSettings(const Changes& changes) {
    ds2::settings::Lock lock(g_ini);
    if (!lock.held()) { ds2::log().Write("revivalui: settings file busy, nothing written"); return false; }
    std::string bytes;
    ds2::settings::Doc d;
    if (!ds2::settings::ReadAll(g_ini, bytes) || !ds2::settings::Parse(bytes, d)) {
        ds2::log().Write("revivalui: %s is missing or not editable (UTF-16?): nothing written", g_ini);
        return false;
    }
    for (const auto& c : changes) ds2::settings::SetValue(d, c.first.first, c.first.second, c.second);
    if (!ds2::settings::WriteFileAtomic(g_ini, ds2::settings::Serialize(d), true)) {
        ds2::log().Write("revivalui: could not write %s", g_ini);
        return false;
    }
    for (const auto& c : changes) ds2::log().Write("revivalui: wrote [%s] %s=%s", c.first.first.c_str(), c.first.second.c_str(), c.second.c_str());
    return true;
}

void MarkRestart(const std::string& ref) { g_restartRows.insert(ref); }
bool NeedsRestart(const std::string& ref) { return g_restartRows.count(ref) != 0; }
bool NoEffectHere(const std::string& ref) { return g_uselessRows.count(ref) != 0; }
void SetNeedsRestart(const std::string& ref, bool needs) {
    if (needs) g_restartRows.insert(ref);
    else g_restartRows.erase(ref);
}


// Asks every loaded Revival plugin (every module of the process that exports DS2ApplyLiveSetting; the first non-zero answer wins).
// 1 = applied now, 2 = taken, but it cannot work on this PC (the plugin's log line says why, the page says so), -1 = the plugin owns the key but a restart is
// needed, 0 = no plugin took it. Rows that got neither 1 nor 2 are remembered in g_restartRows: the help line of such a row says that a restart is needed, whatever the row's class says.
__declspec(noinline) int AskPlugins(const char* section, const char* key, const char* value) {
    int answer = 0;
    const bool everyone = !_stricmp(key, "HdFeatures");   // more than one plugin has a part in it: ask them all, the worst answer counts
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me = {};
    me.dwSize = sizeof(me);
    for (BOOL ok = Module32First(snap, &me); ok && (!answer || everyone); ok = Module32Next(snap, &me)) {
        Live_t fn = reinterpret_cast<Live_t>(GetProcAddress(me.hModule, "DS2ApplyLiveSetting"));
        if (!fn) continue;
        const int before = answer;
        answer = CallLive(fn, section, key, value);
        if (answer == -2) { ds2::log().Write("FAIL revivalui: %s raised an exception in DS2ApplyLiveSetting", me.szModule); answer = -1; }
        const int own = answer;
        if (before < 0 || !own) answer = before;
        if (own) ds2::log().Write("revivalui: live [%s] %s=%s -> %d (%s)", section, key, value, own, me.szModule);
    }
    CloseHandle(snap);
    if (!answer) ds2::log().Write("revivalui: live [%s] %s=%s -> no plugin took it", section, key, value);
    const std::string ref = std::string(section) + "." + key;
    if (answer > 0) g_restartRows.erase(ref); else g_restartRows.insert(ref);
    if (answer == 2) g_uselessRows.insert(ref); else g_uselessRows.erase(ref);
    return answer;
}


}  // namespace options
