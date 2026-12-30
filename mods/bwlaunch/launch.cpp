#include "launch.h"
#include "../common/nextgame.h"
#include "../common/patch.h"
#include <winternl.h>   // NTSTATUS for bcrypt.h
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

namespace bw {

namespace {

using LaunchGetCommandLineA_t = LPSTR(WINAPI*)();
LaunchGetCommandLineA_t g_launchGetCommandLineA;
char g_bwExe[MAX_PATH];

// One plugin set for both games: Broken World's ASI loader loads the main game's plugins ("Broken World\version.ini",
// LoadExtraPlugins=..\scripts\DS2....asi, see mods/common/bw_version.ini). Full copies of the plugins from an older install in
// Broken World\scripts would load a second time or run instead of the main folder's (an older version next to newer ones). The
// Steam game renames them to .asi.old just before it starts Broken World, when nothing of Broken World is loaded yet (a direct start
// of the Broken World exe leaves them: a plugin that finds another module of its name loaded stays off, mods/common/plugin.h).
// The old .ini and .log files stay.
bool BwUsesMainPlugins(const char* bwDir) {
    char ini[MAX_PATH], list[2048];
    sprintf_s(ini, "%s\\version.ini", bwDir);
    if (!ds2::FileExists(ini)) return false;
    GetPrivateProfileStringA("GlobalSets", "LoadExtraPlugins", "", list, sizeof(list), ini);
    _strlwr_s(list);
    return std::strstr(list, "..\\scripts\\ds2") != nullptr;
}

// SHA-256 of a file (Windows CNG) as lower-case hex in `out` (65 bytes); false when the file cannot be read.
bool FileSha256(const char* path, char* out) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
              BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0;
    static BYTE buf[65536];
    for (DWORD n = 0; ok && ReadFile(f, buf, sizeof(buf), &n, nullptr) && n;) ok = BCryptHashData(hash, buf, n, 0) == 0;
    BYTE sum[32];
    ok = ok && BCryptFinishHash(hash, sum, sizeof(sum), 0) == 0;
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    if (!ok) return false;
    for (int i = 0; i < 32; ++i) sprintf_s(out + i * 2, 3, "%02x", sum[i]);
    return true;
}

// Versions 1.2.0 to 1.4.2 put a small plugin, Broken World\scripts\DS2Revival.asi, into the Broken World folder; it loaded the main
// game's plugins. Since 1.5.0 the loader's version.ini does that, and the file is dead weight (a second loader that finds everything
// loaded already). It is our own file, renamed only when it is byte-identical to a released one (SHA-256 below; the name alone proves
// nothing about a file). Windows locks a loaded DLL, so this runs in the Steam game's process before Broken World starts. It is
// renamed (DS2Revival.asi.old), never deleted; when that fails, leaving it does no harm.
void RetireOldBrokenWorldLoader(const char* bwDir) {
    static const char* const kReleased[] = {
        "7f1440b8e61aeb30ab1e167fc2defeea45d6338fdf40901190f88b8d5dfb80a1",   // 1.2.0, 1.2.1
        "1e6986b046b6f49227f21380dfa53d8aeab07df6b8352db652dc9c9d117a3957",   // 1.2.2, 1.3.0
        "7ecc18c1cc3a600c7b5420bd6d33cc37a9adb3d05db478c50dbb2936727323c0",   // 1.4.0, 1.4.1, 1.4.2
    };
    char file[MAX_PATH], to[MAX_PATH], sum[65];
    sprintf_s(file, "%s\\scripts\\DS2Revival.asi", bwDir);
    if (!ds2::FileExists(file)) return;
    if (!FileSha256(file, sum)) {
        ds2::log().Write("Broken World: could not read %s to check it - left alone", file);
        return;
    }
    bool released = false;
    for (const char* h : kReleased) released = released || std::strcmp(sum, h) == 0;
    if (!released) {
        ds2::log().Write("Broken World: %s is not a file released by DS2Revival (SHA-256 %s) - left alone", file, sum);
        return;
    }
    sprintf_s(to, "%s.old", file);
    if (MoveFileExA(file, to, MOVEFILE_REPLACE_EXISTING))
        ds2::log().Write("Broken World: the old loader plugin %s is not needed any more (version.ini loads the main game's plugins): renamed to DS2Revival.asi.old", file);
    else
        ds2::log().Write("Broken World: could not rename the old loader plugin %s (error %lu): it does no harm; delete it when the game is closed", file, GetLastError());
}

void RetireOldBrokenWorldCopies(const char* bwDir) {
    char main[MAX_PATH];
    const bool listed = BwUsesMainPlugins(bwDir);
    if (!listed) {
        char loader[MAX_PATH];   // the old loader alone (an extraction without version.ini) still loads the main plugins: keep it
        sprintf_s(loader, "%s\\scripts\\DS2Revival.asi", bwDir);
        if (!ds2::FileExists(loader)) return;
    }
    if (listed) RetireOldBrokenWorldLoader(bwDir);   // only when version.ini does its job, else Broken World would lose its plugins
    ds2::ExeDir(main, sizeof(main));
    static const char* const kNames[] = {"DS2Multiplayer", "DS2Widescreen", "DS2Graphics", "DS2Fixes", "DS2BrokenWorld", "DS2ModLoader", "DS2Controller"};
    static const char* const kFolders[] = {"", "\\scripts", "\\plugins", "\\update"};
    for (const char* name : kNames) {
        char twin[MAX_PATH];
        sprintf_s(twin, "%s\\scripts\\%s.asi", main, name);
        if (!std::strcmp(name, "DS2Controller") && !ds2::FileExists(twin)) continue;   // an opt-in plugin: only when the main game has it too
        for (const char* sub : kFolders) {
            char from[MAX_PATH], to[MAX_PATH];
            sprintf_s(from, "%s%s\\%s.asi", bwDir, sub, name);
            if (!ds2::FileExists(from)) continue;
            sprintf_s(to, "%s.old", from);
            if (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING))
                ds2::log().Write("Broken World: old plugin copy %s renamed to %s.asi.old (Broken World runs the main game's plugins)", from, name);
            else
                ds2::log().Write("Broken World: could not rename the old plugin copy %s (error %lu): delete it", from, GetLastError());
        }
    }
}

// The 2018 "Broken World Expansion" download ships Resources\Widescreen Fix.ds2res (a world/contentdb template override and a
// field-of-view skrit). DS2Widescreen does the same job, and the archive changes Broken World's content id (0x790BFE9F plain,
// 0x75112728 with it), so players with and without it cannot join each other. Switched off (renamed to .off) before Broken World
// starts, the same moment as the old plugin copies; only that exact file (its size), and [BrokenWorld] RetireWidescreenFix=0 keeps it.
bool g_retireWidescreenFix = true;

void RetireRepackWidescreenFix(const char* bwDir) {
    if (!g_retireWidescreenFix) return;
    char from[MAX_PATH], to[MAX_PATH];
    sprintf_s(from, "%s\\Resources\\Widescreen Fix.ds2res", bwDir);
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExA(from, GetFileExInfoStandard, &fa) || fa.nFileSizeHigh != 0 || fa.nFileSizeLow != 6252) return;
    sprintf_s(to, "%s.off", from);
    if (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING))
        ds2::log().Write("Broken World: the repack's Widescreen Fix.ds2res renamed to .off (DS2Widescreen sets the field of view; the archive changes the content id, so other players could not join)");
    else
        ds2::log().Write("Broken World: could not rename %s (error %lu)", from, GetLastError());
}

// First GetCommandLineA call = CRT start-up of the Steam exe (loader lock released, no game code run yet).
LPSTR WINAPI LaunchBrokenWorld() {
    LPSTR cmd = g_launchGetCommandLineA();
    static bool done = false;
    if (done) return cmd;
    done = true;
    const char* args = cmd;   // the arguments without the exe path
    if (*args == '"') {
        args = std::strchr(args + 1, '"');
        args = args ? args + 1 : "";
    } else {
        while (*args && *args != ' ') ++args;
    }
    char line[4096], dir[MAX_PATH];
    sprintf_s(line, "%c%s%c%s", 34, g_bwExe, 34, args);
    strcpy_s(dir, g_bwExe);
    if (char* s = std::strrchr(dir, 92)) *s = 0;
    PrepareBrokenWorld();
    STARTUPINFOA si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessA(g_bwExe, line, nullptr, nullptr, FALSE, 0, nullptr, dir, &si, &pi)) {
        ds2::log().Write("started Broken World (pid %lu): %s", pi.dwProcessId, line);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (HMODULE loader = GetModuleHandleA("DS2ModLoader.asi"))   // this start never gets to a main menu, and that is no fault of a mod
            if (auto handedOver = reinterpret_cast<void(__stdcall*)()>(GetProcAddress(loader, "DS2ModsHandedOver"))) handedOver();
        ExitProcess(0);
    }
    ds2::log().Write("could not start Broken World (%lu); running the original game", GetLastError());
    return cmd;
}


}  // namespace

void PrepareBrokenWorld() {
    std::string dir = g_bwExe;
    if (dir.empty()) return;
    dir.resize(dir.rfind('\\'));
    RetireOldBrokenWorldCopies(dir.c_str());
    RetireRepackWidescreenFix(dir.c_str());
}

void SetupBrokenWorldLauncher(const ds2::Ini& ini) {
    char mode[16], dir[MAX_PATH];
    ini.String("BrokenWorld", "Launch", "auto", mode, sizeof(mode));
    g_retireWidescreenFix = ini.Bool("BrokenWorld", "RetireWidescreenFix", true);
    ds2::ExeDir(dir, sizeof(dir));
    sprintf_s(g_bwExe, "%s%cBroken World%cDungeonSiege2.exe", dir, 92, 92);
    if (!ds2::FileExists(g_bwExe)) return;
    if (ds2::next::Has("chosen")) {
        ds2::log().Write("Broken World found; the original game was chosen in the game before this one");
        return;
    }
    // Shift always means the other game: not the one that Launch names.
    const bool original = _stricmp(mode, "off") == 0, shift = ds2::HeldAtStart(VK_SHIFT, "shift");
    if (shift) ds2::log().Write("Broken World found, Shift held: starting %s", original ? "Broken World" : "the original game");
    if (original != shift) return;
    g_launchGetCommandLineA = static_cast<LaunchGetCommandLineA_t>(ds2::HookImport(
        "KERNEL32.dll", "GetCommandLineA", reinterpret_cast<void*>(LaunchBrokenWorld), "GetCommandLineA (Broken World launcher)"));
}


}  // namespace bw
