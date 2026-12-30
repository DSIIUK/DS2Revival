// See chat.h. Steam v2.3 addresses. A line typed in the console goes 0x43e3e2 -> commands and chants -> UIChat (0x4cae36, slot 0xbcb3ac), which only prints it in a
// single player world. That one call is replaced: in the MMO the line goes to the world service, which sends it to everybody in the region, the writer included.
#include "chat.h"
#include "engine.h"
#include "../common/patch.h"
#include "mmo.h"
#include "world.h"
#include <cstring>

namespace chat {
namespace {

constexpr DWORD kSubmitCall = 0x43e531, kSubmit = 0x4cae36, kSubmitted = 0x4cadf2, kChat = 0xbcb3ac, kSend = 0x4caff7;
constexpr int kEveryone = -1;

void __fastcall Submit(void* chat, void*, const void* line, int color) {
    std::string s;
    if (mmo::InWorld()) s = eng::Utf8(line);
    size_t from = s.find_first_not_of(" \t");
    if (from == std::string::npos) { eng::At<void(__thiscall*)(void*, const void*, int)>(kSubmit)(chat, line, color); return; }
    s.erase(0, from);
    unsigned channel = 0;
    if (!_stricmp(s.c_str(), "/who")) { world::Send(world::kWho); return; }
    if (s[0] == '/') {                                     // "/w text" reaches everybody in the world; the game's own commands (/help, the emotes) stay its own
        if (_strnicmp(s.c_str(), "/w ", 3) && _strnicmp(s.c_str(), "/world ", 7)) { eng::At<void(__thiscall*)(void*, const void*, int)>(kSubmit)(chat, line, color); return; }
        channel = 1;
        from = s.find_first_not_of(' ', s.find(' '));
        if (from == std::string::npos) return;
        s.erase(0, from);
    }
    eng::At<void(__thiscall*)(void*, const void*)>(kSubmitted)(chat, line);      // the console's history (arrow up)
    if (world::Now() != world::Online) { Show("You are not connected to the online world right now.", kInfo); return; }
    if (s.size() > 600) s.resize(600);                                           // the service cuts at 200 characters
    world::Send(world::kChat, world::Out().U8(channel).S16(s));
}

}  // namespace

bool Install() { return eng::Redirect(kSubmitCall, kSubmit, reinterpret_cast<void*>(Submit), "mmo: chat line"); }

void Show(const std::string& text, unsigned argb) {
    void* chat = eng::Slot<void*>(kChat);
    if (!chat) return;
    eng::WStr w(text.c_str());
    eng::At<void(__thiscall*)(void*, int, const void*, unsigned)>(kSend)(chat, kEveryone, w.p(), argb);
    ds2::log().Write("chat: a line of %zu characters shown, colour %08X", text.size(), argb);       // never the words
}

}  // namespace chat
