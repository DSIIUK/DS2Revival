#include "launch.h"
#include "../common/patch.h"
#include "../common/vreg.h"

namespace bw {

namespace {

// --- Install paths --------------------------------------------------------------------------------------
// Broken World finds the base game through AppPath / InstallationDirectory of the DS2 install key ("In order to
// play Dungeon Siege 2: Broken World, you must first install the full version of Dungeon Siege 2"; config var
// ds2_install_path -> %ds2_install_path%/Resources and /Maps) and itself through AppPath of its own key. Steam
// installs have neither; served when the real values are missing (mods/common/vreg.h).
char g_ds2Dir[MAX_PATH];   // the base game
char g_bwDir[MAX_PATH];    // Broken World's own folder

LSTATUS ServeInstallPaths(HKEY key, const char* name, LPDWORD type, LPBYTE data, LPDWORD size) {
    if (_stricmp(name, "AppPath") != 0 && _stricmp(name, "InstallationDirectory") != 0) return ERROR_FILE_NOT_FOUND;
    const char* dir = key == ds2::vreg::kBwKey ? g_bwDir : g_ds2Dir;
    return dir[0] ? ds2::vreg::ServeString(dir, type, data, size) : ERROR_FILE_NOT_FOUND;
}

// --- Miles' add-ons when the expansion's folder has no system\mss ----------------------------------------------------------------
// The exe tells Miles where its add-ons are with AIL_set_redist_directory("%home%/system/mss"), %home% = the running exe's folder:
// mssmp3.asi (the MP3 decoder of the music) and msssoft.m3d (the software 3D mixer). A Broken World folder that holds only the
// expansion's own files (the layout the install page describes, made to work for mss32.dll / binkw32.dll by the DLL search below)
// has no such folder: no music, and the 3D sounds crackled (Finoderi's report 2026-11-27: constant crackling by the teleporters,
// no music; copying the main game's system\mss into "Broken World\system\mss" fixed both). The main game's system\mss holds the
// same files (mss32.dll 6.6g and its four add-ons are byte-identical to the Broken World disc's), so when the expansion's folder
// lacks msssoft.m3d, Miles is pointed at the main game's. mss32.dll is loaded here from the main game's system folder (the game's own
// delay load by name then gets this module) and its exported AIL_set_redist_directory detoured; a folder that has the add-ons is
// passed on unchanged.
char g_milesRedist[MAX_PATH];
using SetRedist_t = const char*(__stdcall*)(const char* dir);
SetRedist_t g_setRedist = nullptr;
int g_redistLogged = 0;

const char* __stdcall HookSetRedist(const char* dir) {
    if (dir && dir[0] && g_milesRedist[0]) {
        char probe[MAX_PATH];
        sprintf_s(probe, "%s\\msssoft.m3d", dir);
        if (!ds2::FileExists(probe)) {
            if (++g_redistLogged <= 3) ds2::log().Write("Broken World: Miles add-ons (music decoder, 3D mixer) not in %s, using %s", dir, g_milesRedist);
            dir = g_milesRedist;
        }
    }
    return g_setRedist(dir);
}

void RedirectMilesAddOns(const char* ds2System) {
    char own[MAX_PATH], base[MAX_PATH], dll[MAX_PATH];
    sprintf_s(own, "%s\\system\\mss\\msssoft.m3d", g_bwDir);
    sprintf_s(base, "%s\\mss\\msssoft.m3d", ds2System);
    if (ds2::FileExists(own) || !ds2::FileExists(base)) return;   // the expansion has its own add-ons, or the main game has none either
    sprintf_s(dll, "%s\\mss32.dll", ds2System);
    HMODULE mss = GetModuleHandleA("mss32.dll");
    if (!mss) mss = LoadLibraryA(dll);
    FARPROC fn = mss ? GetProcAddress(mss, "_AIL_set_redist_directory@4") : nullptr;
    if (!fn) {
        ds2::log().Write("SKIP Broken World: Miles add-ons - %s has no AIL_set_redist_directory; copy the main game's system\\mss to %s\\system\\mss", dll, g_bwDir);
        return;
    }
    sprintf_s(g_milesRedist, "%s\\mss", ds2System);
    // mov eax, [esp+4]; test eax, eax  (Miles 6.6g, the version both games ship)
    static const BYTE expect[6] = {0x8B, 0x44, 0x24, 0x04, 0x85, 0xC0};
    g_setRedist = reinterpret_cast<SetRedist_t>(ds2::Detour(reinterpret_cast<DWORD>(fn), expect, sizeof(expect), reinterpret_cast<void*>(HookSetRedist),
                                                            "Broken World: Miles add-ons from the main game's system\\mss (AIL_set_redist_directory)"));
    if (!g_setRedist) {
        g_milesRedist[0] = 0;
        ds2::log().Write("SKIP Broken World: Miles add-ons - copy the main game's system\\mss to %s\\system\\mss for music and 3D sound", g_bwDir);
    }
}


}  // namespace

const char* SetupInstallPaths(const ds2::Ini& ini, const ds2::Plugin& plugin) {
    // Base game = the parent folder, or [BrokenWorld] BaseGame.
    char base[MAX_PATH];
    ini.String("BrokenWorld", "BaseGame", "", base, sizeof(base));
    if (!base[0]) strcpy_s(base, plugin.baseDir);
    ds2::ExeDir(g_bwDir, sizeof(g_bwDir));
    const bool rootLayout = !ds2::LooksLikeDs2Folder(base) && ds2::LooksLikeDs2Folder(g_bwDir);
    if (rootLayout) {
        // Broken World's files sit in the Dungeon Siege 2 folder itself (a common layout): that folder is the base game.
        strcpy_s(g_ds2Dir, g_bwDir);
        ds2::log().Write("Broken World: installed into the Dungeon Siege 2 folder itself (%s) - no separate Broken World folder", g_ds2Dir);
    } else if (ds2::LooksLikeDs2Folder(base)) {
        strcpy_s(g_ds2Dir, base);
        ds2::log().Write("Broken World: base game in %s", g_ds2Dir);
    } else {
        ds2::log().Write("Broken World: no Dungeon Siege 2 (Resources/Logic.ds2res) in %s or %s - set [BrokenWorld] BaseGame", base, g_bwDir);
    }
    if (g_ds2Dir[0] && _stricmp(g_ds2Dir, g_bwDir) != 0) {
        // binkw32.dll / mss32.dll are delay-loaded by name from the exe's system folder; the expansion's
        // copies are identical to the base game's, so let the search find those instead of duplicating.
        char sys[MAX_PATH], own[MAX_PATH];
        sprintf_s(own, "%s\\system\\binkw32.dll", g_bwDir);
        if (ini.Bool("BrokenWorld", "SystemDllSearch", true) && !ds2::FileExists(own)) {
            sprintf_s(sys, "%s\\system", g_ds2Dir);
            SetDllDirectoryA(sys);
            ds2::log().Detail("Broken World: DLL search includes %s", sys);
        }
        if (ini.Bool("BrokenWorld", "SystemDllSearch", true)) {
            sprintf_s(sys, "%s\\system", g_ds2Dir);
            RedirectMilesAddOns(sys);
        }
    }
    ds2::vreg::Install(ServeInstallPaths, true, true, "install paths");
    return g_ds2Dir;
}

}  // namespace bw
