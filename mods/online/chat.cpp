// See chat.h. Steam v2.3 addresses. A line typed in the console goes 0x43e3e2 -> commands and chants -> UIChat (0x4cae36, slot 0xbcb3ac), which only prints it in a
// single player world. That one call is replaced: in the MMO the line goes to the world service, which sends it to everybody in the region, the writer included.
//
// A line that begins with + or - is a command (0x43df20). The game knows them by the CRC of the word, so that nobody finds them in the exe: one makes the chosen members of the
// party invincible, two drop items with special bonuses, the others are jokes, and all but the harmless ones below ask only for a single player world. The MMO's is one. Here only
// the harmless ones stay commands, and every other word is chat. A chant is typed in the same place, but it has to be learned first and works only at a shrine that is ready, as in
// every game, and what others write is only shown: it never comes this way.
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

constexpr const char* kHarmless[] = {"version", "movie", "ds2log"};    // shows the version; records the picture; writes the game's own network log
constexpr BYTE kTypedStart[] = {0x55, 0x8B, 0xEC, 0x51, 0x51, 0x53, 0x56, 0x8B, 0x75, 0x08};
void(__thiscall* g_typed)(void* console, const void* line);
void __fastcall Typed(void* console, void*, const void* line) {
    if (mmo::InWorld()) {
        const std::string s = eng::Utf8(line);
        if (s[0] == '+' || s[0] == '-') {
            const size_t end = s.find_first_of(" \t=", 1);
            bool harmless = false;
            for (const char* k : kHarmless) harmless |= !_stricmp(s.substr(1, end == std::string::npos ? end : end - 1).c_str(), k);
            if (!harmless) { Submit(eng::Slot<void*>(kChat), nullptr, line, kEveryone); return; }
        }
    }
    g_typed(console, line);
}

}  // namespace

bool Install() {
    g_typed = reinterpret_cast<decltype(g_typed)>(eng::Hook(0x43e3e2, kTypedStart, sizeof(kTypedStart), reinterpret_cast<void*>(Typed), "mmo: + commands"));
    return g_typed && eng::Redirect(kSubmitCall, kSubmit, reinterpret_cast<void*>(Submit), "mmo: chat line");
}

void Show(const std::string& text, unsigned argb) {
    void* chat = eng::Slot<void*>(kChat);
    if (!chat) return;
    eng::WStr w(text.c_str());
    eng::At<void(__thiscall*)(void*, int, const void*, unsigned)>(kSend)(chat, kEveryone, w.p(), argb);
    ds2::log().Write("chat: a line of %zu characters shown, colour %08X", text.size(), argb);       // never the words
}

}  // namespace chat
