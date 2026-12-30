#include "leave.h"
#include "language.h"
#include "rows.h"
#include "enginetext.h"
#include "../common/plugin.h"
#include <cstring>

namespace options {
namespace {

int g_asked = -1;           // the button that asked and waits for the second press
bool g_failedStart;
std::string g_other;        // the other game's exe ("" = not installed)
bool g_inBw;

}  // namespace

void InitLeave(const char* baseDir) {
    char own[MAX_PATH];
    ds2::ExeDir(own, sizeof(own));
    g_inBw = ds2::ExeKind() == ds2::Exe::BrokenWorld;
    const std::string other = g_inBw ? std::string(baseDir) + "\\DungeonSiege2.exe" : std::string(own) + "\\Broken World\\DungeonSiege2.exe";
    g_other = ds2::FileExists(other.c_str()) ? other : "";
}

std::string ExeOfThisGame() {
    char path[MAX_PATH];
    const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    return n && n < MAX_PATH ? path : "";
}

bool InMainMenu() {
    static auto get = Export<int(__thiscall*)(void*)>("?GetCurrentState@WorldState@@QBE?AW4eWorldState@@XZ");
    static auto self = Export<void*(__cdecl*)()>("?FUBI_GetClassSingleton@WorldState@@CAPAV1@XZ");
    void* state = get && self ? self() : nullptr;
    return state && get(state) == 5;   // ws_main_menu
}

bool ClickMainMenu(const char* button, bool only) {
    static auto shellOf = Export<void*(__cdecl*)()>("?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ");
    static auto find = Export<void*(__thiscall*)(void*, const char*, const char*)>("?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0@Z");
    static auto receive = Export<bool(__thiscall*)(void*, const void*)>("?ReceiveMessage@UIWindow@@QAE_NABV?$gpbstring@D@@@Z");
    void* shell = shellOf ? shellOf() : nullptr;
    void* window = shell && find ? find(shell, button, "main_menu") : nullptr;
    EngineText press("onbuttonpress");
    if (!InMainMenu() || !window || !receive || !press.ok) {
        ds2::log().Write("main menu: %s cannot be pressed here (main menu %d, button %p)", button, InMainMenu(), window);
        return false;
    }
    if (!only) receive(window, press.b);
    return true;
}

bool CloseAndStart(const std::string& exe, const char* words) {
    return ClickMainMenu("button_exit", true) && ds2::next::Start(exe, words) && ClickMainMenu("button_exit");
}

bool IsLeave(int row) { return !std::strcmp(g_rows[row].g->section, "Do") && !std::strcmp(g_rows[row].g->key, "OtherGame"); }

const char* LeaveGrey(int) {
    if (g_other.empty()) return T(g_inBw ? "Dungeon Siege II was not found next to Broken World." : "Broken World is not installed in the \"Broken World\" folder.");
    return InMainMenu() ? nullptr : T("Save and leave your game first: this works in the main menu.");
}
std::string LeaveText(int row) { return T(g_asked == row ? "Yes, change" : "Start"); }
std::string LeaveNote(int row) {
    if (g_failedStart) return T("It could not be started. The log says why.");
    if (g_asked == row) return T(g_inBw ? "Press again: this closes, Dungeon Siege II opens." : "Press again: this closes, Broken World opens.");
    return "";
}
void DisarmLeave() { g_asked = -1; g_failedStart = false; }
bool PressLeave(int row) {
    const bool confirmed = g_asked == row;
    DisarmLeave();
    if (!confirmed) g_asked = row;
    return confirmed;
}
bool Leave(int) {
    if (!g_inBw)
        if (HMODULE bw = GetModuleHandleA("DS2BrokenWorld.asi"))
            if (auto prepare = reinterpret_cast<void(__stdcall*)()>(GetProcAddress(bw, "DS2PrepareBrokenWorld"))) prepare();
    const bool ok = CloseAndStart(g_other, "chosen");
    g_failedStart = !ok;
    return ok;
}

}  // namespace options
