#pragma once
// Reads a file of the running game through the game's own file system: from its packages, or a mod's replacement for it, whichever the game itself would take.
// Main thread only. FileSys pointer of the Steam v2.3 exe and of Broken World (found with FastStart's pattern, mods/startup/scriptstore.cpp, which calls it the same way).
#include "patch.h"
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <vector>

namespace ds2 {
template <class T, class... A>
T GameFileCall(void* fs, DWORD slot, A... args) {
    return reinterpret_cast<T(__thiscall*)(void*, A...)>((*reinterpret_cast<DWORD**>(fs))[slot / 4])(fs, args...);
}
inline bool ReadGameFile(const char* path, std::vector<BYTE>* out) {
    out->clear();
    const Exe exe = ExeKind();
    const DWORD at = exe == Exe::Steam23 ? 0xBD9508 : exe == Exe::BrokenWorld ? 0xD1032C : 0;
    void* fs = at ? *reinterpret_cast<void**>(at) : nullptr;
    if (!fs) return false;
    DWORD file = 0, memory = 0;
    GameFileCall<void*>(fs, 0x0C, &file, path, 0);
    if (!file) return false;
    GameFileCall<void*>(fs, 0x3C, &memory, file, 0, -1);
    if (memory) {
        const DWORD size = GameFileCall<DWORD>(fs, 0x2C, memory);
        const BYTE* data = GameFileCall<const BYTE*>(fs, 0x44, memory, 0);
        if (data) out->assign(data, data + size);
        GameFileCall<void>(fs, 0x14, memory);
    }
    GameFileCall<void>(fs, 0x18, file);
    return !out->empty();
}
}  // namespace ds2
