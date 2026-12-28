// The game's own frame limiter (AppModule; its frame function is Steam 0x5efd3e). Three plugins' parts look at it or change it, so what it means is here:
//  +0x7C  float, frames per second. Never 0: the frame function computes 1 / limit - frame time and waits that long, and with a limit of 0 that is forever.
//  +0x38  flags: 0x200000 = limited in exclusive fullscreen, 0x400000 = limited in a window. "maxfps=0" on the command line clears both and leaves 75 in +0x7C.
// The same in the Steam and the Broken World exe.
#pragma once
#include <windows.h>

namespace ds2::framelimit {

constexpr LONG kFullscreen = 0x200000, kWindowed = 0x400000;
constexpr float kNoLimit = 10000;   // as good as none, for a moment: a wait of a tenth of a millisecond at most

inline BYTE* App() {
    static const auto singleton = reinterpret_cast<BYTE*(__cdecl*)()>(GetProcAddress(GetModuleHandleA(nullptr), "?FUBI_GetClassSingleton@AppModule@@CAPAV1@XZ"));
    return singleton ? singleton() : nullptr;
}
inline volatile LONG* Flags(BYTE* app) { return reinterpret_cast<volatile LONG*>(app + 0x38); }
inline volatile LONG* Raw(BYTE* app) { return reinterpret_cast<volatile LONG*>(app + 0x7C); }
inline LONG Bits(float f) { LONG l; memcpy(&l, &f, 4); return l; }
inline float Value(LONG l) { float f; memcpy(&f, &l, 4); return f; }

// Frames per second, 0 = no limit, -1 = this does not look like the game's limiter.
inline float Get(BYTE* app, LONG kind = kWindowed) {
    if (!app) return -1;
    const float fps = Value(*Raw(app));
    if (!(fps >= 1 && fps <= 100000)) return -1;
    return *Flags(app) & kind ? fps : 0;
}

// The same as maxfps=FPS on the command line, now.
inline bool Set(BYTE* app, int fps) {
    if (Get(app) < 0 || fps < 0) return false;
    if (fps) InterlockedExchange(Raw(app), Bits(static_cast<float>(fps))), InterlockedOr(Flags(app), kFullscreen | kWindowed);
    else InterlockedAnd(Flags(app), ~(kFullscreen | kWindowed));
    return true;
}

}  // namespace ds2::framelimit
