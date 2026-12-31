// The message box of the game's own multiplayer screens (the one that says "Passwords do not match"), with a title and a text of ours, in front of whatever screen is open.
// The game's function 0x4e2baf (__thiscall UIMultiplayer: text, title, event of the OK button) in both games: the OK only closes the box. Main thread only.
// Room for about nine lines of 45 characters in Dungeon Siege II and of 36 in Broken World, where the letters are larger.
#pragma once
#include "patch.h"

namespace ds2::menubox {

struct Places { DWORD multiplayer, show, makeWide, freeWide; };

inline bool Show(const wchar_t* title, const wchar_t* text) {
    static constexpr Places kSteam = {0xbcb30c, 0x4e2baf, 0x40213e, 0x4016fd}, kBroken = {0xd01548, 0x4f0c85, 0x403315, 0x40146d};
    static constexpr BYTE kHead[] = {0x55, 0x8b, 0xec, 0x83, 0xec, 0x18, 0x56};     // the same in both
    if (ExeKind() == Exe::Unknown) return false;
    const Places& p = ExeKind() == Exe::BrokenWorld ? kBroken : kSteam;
    void* const screens = *reinterpret_cast<void**>(p.multiplayer);
    if (!screens || std::memcmp(reinterpret_cast<const void*>(p.show), kHead, sizeof(kHead)) != 0) return false;
    using Make = void*(__fastcall*)(void*, void*, const wchar_t*);
    using Free = void(__fastcall*)(void*, void*);
    using ShowBox = void(__fastcall*)(void*, void*, const void* text, const void* title, const char* const* event);
    static struct { int length, reserved; long refs; char text[4]; } ok = {2, 0, 0x20000000, "ok"};   // counted like the game's strings, and never freed
    const char* const event = ok.text;
    void *t = nullptr, *head = nullptr;                                                                // a string of the game is one pointer
    reinterpret_cast<Make>(p.makeWide)(&t, nullptr, text);
    reinterpret_cast<Make>(p.makeWide)(&head, nullptr, title);
    reinterpret_cast<ShowBox>(p.show)(screens, nullptr, &t, &head, &event);
    reinterpret_cast<Free>(p.freeWide)(&head, nullptr);
    reinterpret_cast<Free>(p.freeWide)(&t, nullptr);
    return true;
}

}  // namespace ds2::menubox
