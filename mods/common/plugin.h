// Start-up shared by the DS2 plugins (DS2Multiplayer, DS2Widescreen, DS2Fixes, DS2BrokenWorld).
//
// Every plugin works on its own and is turned off by deleting its .asi. Settings are optional: a plugin reads
// <its name>.ini next to itself if present, otherwise uses built-in defaults.
// Broken World (its own exe in a "Broken World" subfolder of the game) gets copies of the plugins; those copies
// follow the base game's scripts folder: they read its ini and stay off when the same .asi was deleted there,
// so deleting a plugin once turns it off for both games.
#pragma once
#include "patch.h"

namespace ds2 {

// Folder of the main exe (no trailing backslash).
inline void ExeDir(char* out, size_t cap) {
    GetModuleFileNameA(nullptr, out, static_cast<DWORD>(cap));
    if (char* s = std::strrchr(out, '\\')) *s = 0;
}

inline bool FileExists(const char* path) { return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES; }

// A Dungeon Siege II install (its base resources are there).
inline bool LooksLikeDs2Folder(const char* dir) {
    char p[MAX_PATH];
    sprintf_s(p, "%s\\Resources\\Logic.ds2res", dir);
    return FileExists(p);
}

struct Plugin {
    Exe exe = Exe::Unknown;
    char ini[MAX_PATH] = {};       // settings file (may not exist: defaults apply)
    char baseDir[MAX_PATH] = {};   // Broken World: the folder above its own (normally the base game); else empty
};

// Opens the plugin's log, identifies the exe and finds the settings. False = apply nothing (unknown exe, or a
// Broken World copy whose twin was deleted from the base game's scripts folder).
inline bool StartPlugin(HMODULE self, const char* name, Plugin& p) {
    char path[MAX_PATH], ext[32] = ".log";
    if (GetEnvironmentVariableA("DS2DEV_DOCS", nullptr, 0))   // test instances (several per PC): one log each
        sprintf_s(ext, ".%lu.log", GetCurrentProcessId());
    SiblingPath(self, ext, path, sizeof(path));
    log().Open(path);
    SiblingPath(self, ".ini", p.ini, sizeof(p.ini));
    p.exe = ExeKind();
    log().Write("%s loaded; exe timestamp %08X (%s)", name, ExeTimestamp(),
                p.exe == Exe::Steam23 ? "Steam v2.3" : p.exe == Exe::BrokenWorld ? "Broken World" : "unknown");
    if (p.exe == Exe::Unknown) {
        log().Write("unknown DungeonSiege2.exe build - no patches applied");
        return false;
    }
    // An older install's all-in-one ds2fix.asi beside us: the same hooks twice would break the display and the
    // relay. The first plugin to start renames it to ds2fix.asi.old; if it was not loaded yet the loader can no
    // longer load it and the new plugins take over at once. If it is already loaded (or cannot be renamed) it
    // handles this session and the new plugins stay off until the next start.
    char old[MAX_PATH];
    GetModuleFileNameA(self, old, MAX_PATH);
    if (char* s = std::strrchr(old, '\\')) strcpy_s(s + 1, MAX_PATH - (s + 1 - old), "ds2fix.asi");
    bool renamed = false;
    if (FileExists(old)) {
        char to[MAX_PATH];
        sprintf_s(to, "%s.old", old);
        renamed = MoveFileExA(old, to, MOVEFILE_REPLACE_EXISTING) != 0;
        log().Write(renamed ? "renamed the old %s to ds2fix.asi.old (replaced by the separate plugins)"
                            : "could not rename the old %s - remove it to use the separate plugins", old);
    }
    if (GetModuleHandleA("ds2fix.asi") || (FileExists(old) && !renamed)) {
        log().Write("the old ds2fix.asi handles this session - %s stays off until the next start", name);
        return false;
    }
    if (p.exe != Exe::BrokenWorld) return true;
    ExeDir(p.baseDir, sizeof(p.baseDir));
    if (char* s = std::strrchr(p.baseDir, '\\')) *s = 0;
    char scripts[MAX_PATH], own[MAX_PATH], twin[MAX_PATH];
    sprintf_s(scripts, "%s\\scripts", p.baseDir);
    if (!FileExists(scripts)) return true;   // no plugins in the base game: this copy stands alone
    GetModuleFileNameA(self, own, MAX_PATH);
    const char* file = std::strrchr(own, '\\');
    sprintf_s(twin, "%s%s", scripts, file ? file : "\\");
    if (!FileExists(twin)) {
        log().Write("%s is not in %s - off for Broken World too", file ? file + 1 : name, scripts);
        return false;
    }
    char baseIni[MAX_PATH];
    sprintf_s(baseIni, "%s\\%s.ini", scripts, name);
    if (FileExists(baseIni)) strcpy_s(p.ini, baseIni);
    return true;
}

}  // namespace ds2
