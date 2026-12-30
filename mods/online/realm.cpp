// DS2Online realm: entry point A of docs/mmo/entry-point.md. Three small pieces, all on Steam v2.3 and all behind the MMO's switch and [Instances] Enabled=1.
//
//  1. The marker. The lobby asks the server browser for the portal list with a field string the SDK builds from a fixed text plus ONE caller-supplied
//     extra string (the builder at 0x5b5b46 appends it with a length cap). The caller (the peer wrapper at 0x57b424) pushes the address of an empty string
//     at 0x57b442. This plugin replaces that 4-byte immediate with the address of "\ds2online", so the request carries one more field name. A server that
//     knows the field adds the "Online World" row (id 201, registered=1 so GameSpy mode shows it); every other server, and every client without this
//     plugin, sees the unchanged nine-name list. The five bytes are checked before they are written (a different build skips the patch and logs it).
//  2. The portal-join trace (test aid, only with DS2ONLINE_TEST=1): a detour on the lobby's join handler 0x4d6860 that logs what the handler is about to
//     use (the selected row's value that it hands to the peer link, the row tag, its text, the world state) and then calls the original unchanged.
//  3. The GP identity: after the GameSpy-mode login the SDK connection object holds the profile id and the login ticket the server sent in `\lc\2`. The
//     per-frame poll reads both (path in realm.h) and logs the profile id and the ticket length, never its text. The
//     password is never read.
#define _CRT_SECURE_NO_WARNINGS
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include "engine.h"
#include "realm.h"
#include <cstdio>
#include <cstring>
#include <string>

namespace online {
namespace {

// ---- the marker -------------------------------------------------------------------------------------------------------------------------
constexpr DWORD kMarkerPush = 0x57B442;                              // push imm32 (the empty extra-fields string) in the peer wrapper's group-list call
const BYTE kMarkerExpect[5] = {0x68, 0xE0, 0xE9, 0xA8, 0x00};        // push 0x00A8E9E0
const char kMarkerText[] = "\\ds2online";                            // appended to "\hostname\numwaiting\...\registered" by the SDK

// ---- the portal-join handler ------------------------------------------------------------------------------------------------------------
constexpr DWORD kPortalJoin = 0x4D6860;
const BYTE kPortalHead[10] = {0x55, 0x8B, 0xEC, 0x51, 0x8B, 0x0D, 0xD4, 0xB2, 0xBC, 0x00};   // push ebp; mov ebp,esp; push ecx; mov ecx,[0xbcb2d4]
constexpr DWORD kSelectedValue = 0x72F590;                            // int __fastcall (UIListReport*): the selected row's value (what the handler passes to the peer link)
constexpr DWORD kWorldStatePtr = 0xBCB21C;
constexpr DWORD kStrDtor = 0x4016C5;

using PortalFn = void(__thiscall*)(void*, int);
PortalFn g_portalOrig;
bool g_test;   // DS2ONLINE_TEST=1

template <class T> T Export(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }

int WorldState() {
    void* ws = *reinterpret_cast<void**>(kWorldStatePtr);
    return ws ? *reinterpret_cast<int*>(static_cast<char*>(ws) + 0x1c) : -1;
}

int(__thiscall* g_selTag)(void*);
void*(__thiscall* g_selText)(void*, void*, int);

bool ReadPortalRaw(void* list, int& value, int& tag, char (&text)[64]) {   // no C++ objects with destructors in the __try
    __try {
        value = reinterpret_cast<int(__fastcall*)(void*)>(static_cast<uintptr_t>(kSelectedValue))(list);
        if (!g_selTag || !g_selText) return false;
        tag = g_selTag(list);
        char str[8] = {};
        g_selText(list, str, 0);
        const char* p = *reinterpret_cast<const char**>(str);
        std::strncpy(text, p ? p : "", sizeof(text) - 1);
        reinterpret_cast<void(__fastcall*)(void*)>(static_cast<uintptr_t>(kStrDtor))(str);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void* PortalList() {
    static auto singleton = Export<void*(__cdecl*)()>("?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ");
    static auto find = Export<void*(__thiscall*)(void*, const char*, const char*, int)>("?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0W4eUIWindowExistanceState@@@Z");
    static auto query = Export<void*(__cdecl*)(void*)>("?QueryDerivedListReport@@YAPAVUIListReport@@PAVUIWindow@@@Z");
    if (!singleton || !find || !query) return nullptr;
    void* shell = singleton();
    void* w = shell ? find(shell, "listreport_grouplist", "lobby_gamelist_groups", 0) : nullptr;
    return w ? query(w) : nullptr;
}

void __fastcall PortalHook(void* self, void*, int arg) {
    int value = -2, tag = -2;
    char text[64] = {};
    void* list = PortalList();
    const bool ok = list && ReadPortalRaw(list, value, tag, text);
    ds2::log().Write("realm: portal join handler 0x4d6860: stack argument 0x%08X, world state %d, selected row value %d (what the peer link gets), tag %d, text '%s'%s",
                     static_cast<unsigned>(arg), WorldState(), value, tag, text, ok ? "" : " (list unreadable)");
    g_portalOrig(self, arg);
}

// ---- the GP identity ----------------------------------------------------------------------------------------------------------------------
constexpr DWORD kPeerWrapperPtr = 0xBCB2C4;   // singleton of the GameSpy wrapper (base constructor 0x56f619 stores `this`)
constexpr DWORD kWrapperVtable = 0xAA8488, kWrapperVtableBw = 0xBA9CF0;    // set by its constructor 0x56f37f, in Broken World 0x57e2bf
constexpr DWORD kProfileMemberOff = 8;        // wrapper +8: the profile object (0x5855c0); sub_58aaa7 passes it to the SDK login
constexpr DWORD kConnHandleOff = 4;           // profile object +4: the SDK's connection handle (a pointer to the connection object)
constexpr DWORD kProfileIdOff = 0x1BC, kTicketOff = 0x490, kTicketCap = 0x19;   // connection object (set in the \lc\2 reply handler 0x5c5726)
constexpr DWORD kProfileIdOffBw = 0x1A0, kTicketOffBw = 0x488;                 // the same in Broken World (0x5d6a67): its SDK is another version

uint32_t g_lastPid;
char g_lastTicket[25];

}  // namespace

bool GpIdentity(uint32_t& profileId, char (&ticket)[25]) {
    __try {
        const BYTE* w = eng::Slot<const BYTE*>(kPeerWrapperPtr);
        if (!w || *reinterpret_cast<const DWORD*>(w) != (eng::Bw() ? kWrapperVtableBw : kWrapperVtable)) return false;
        const BYTE* profile = *reinterpret_cast<BYTE* const*>(w + kProfileMemberOff);
        if (!profile) return false;
        const BYTE* conn = *reinterpret_cast<BYTE* const*>(profile + kConnHandleOff);
        if (!conn) return false;
        const uint32_t pid = *reinterpret_cast<const uint32_t*>(conn + (eng::Bw() ? kProfileIdOffBw : kProfileIdOff));
        std::memcpy(ticket, conn + (eng::Bw() ? kTicketOffBw : kTicketOff), kTicketCap - 1);
        ticket[kTicketCap - 1] = 0;
        if (pid == 0 || ticket[0] == 0) return false;
        profileId = pid;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

namespace {

void Frame(IDirect3DDevice9*) {
    static DWORD lastTick;
    const DWORD now = GetTickCount();
    if (now - lastTick < 500) return;
    lastTick = now;
    uint32_t pid = 0;
    char ticket[25] = {};
    if (!GpIdentity(pid, ticket)) return;
    if (pid == g_lastPid && std::strcmp(ticket, g_lastTicket) == 0) return;
    g_lastPid = pid;
    std::memcpy(g_lastTicket, ticket, sizeof(ticket));
    ds2::log().Write("realm: GP identity at world state %d: profile id %u, login ticket %u chars", WorldState(), pid, static_cast<unsigned>(std::strlen(ticket)));
}

}  // namespace

void InstallRealm() {
    g_test = GetEnvironmentVariableA("DS2ONLINE_TEST", nullptr, 0) > 0;
    g_selTag = Export<int(__thiscall*)(void*)>("?FUBI_RENAME_GetSelectedElementTag@UIListReport@@AAEHXZ");
    g_selText = Export<void*(__thiscall*)(void*, void*, int)>("?FUBI_RENAME_GetSelectedElementText@UIListReport@@AAE?AV?$gpbstring@D@@H@Z");
    const BYTE patch[5] = {0x68, static_cast<BYTE>(reinterpret_cast<DWORD>(kMarkerText) & 0xFF), static_cast<BYTE>((reinterpret_cast<DWORD>(kMarkerText) >> 8) & 0xFF),
                           static_cast<BYTE>((reinterpret_cast<DWORD>(kMarkerText) >> 16) & 0xFF), static_cast<BYTE>((reinterpret_cast<DWORD>(kMarkerText) >> 24) & 0xFF)};
    if (ds2::PatchBytes(kMarkerPush, kMarkerExpect, patch, sizeof(patch), "realm marker: group-list request extra field"))
        ds2::log().Write("realm: the group-list request now carries the field '%s'", kMarkerText);
    if (g_test) {
        g_portalOrig = reinterpret_cast<PortalFn>(ds2::Detour(kPortalJoin, kPortalHead, sizeof(kPortalHead), reinterpret_cast<void*>(&PortalHook), "realm: portal join trace"));
        if (g_portalOrig) ds2::log().Write("realm: portal join trace on (DS2ONLINE_TEST=1)");
    }
    if (const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Online")) {
        ds2::d3dhub::Callbacks cb;
        cb.name = "DS2Online realm";
        cb.priority = 410;
        cb.Frame = Frame;
        hub->Register(&cb);
        ds2::log().Write("realm: GP identity poll on (profile id, ticket length only)");
    } else {
        ds2::log().Write("realm: no d3d hub - the GP identity poll is off");
    }
}

}  // namespace online
