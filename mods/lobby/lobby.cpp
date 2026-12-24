#include "../multiplayer/multiplayer.h"
#include <objbase.h>
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace {

// --- Multiplayer server for the lobby --------------------------------------------------------
// IsMultiPlayer() (0x7c29a1) is the first byte of the Server singleton [0xbcb290], set only when the
// server is created (World::InitServer = sub_80dd17(World*, bool mp) -> ctor sub_8256aa). The world
// state handler (sub_423071, vtable slot 0xa905ec) creates an MP server only when a state change
// LEAVES a game into mp_internet_game/mp_lan_game/mp_match_maker (block at 0x423139..0x42331a), so in
// a fresh session (main menu -> provider select -> lobby) the server stays single-player: START then
// loads the world as single player (ws_sp_ingame), the DirectPlay session is never unlocked and
// joiners are refused ("Session is locked"). Same code in v2.2. We create the MP server on the
// provider-select -> lobby transition, exactly as the handler does when returning from an MP game.
// Per build: vtable slot, handler, World::InitServer, World* and Server* singletons. Broken World's were
// located by signature from the Steam code (build/xlate.py; the same bug made its joiners crash on READY,
// reading the uninitialised multiplayer map data through 0xd01608+0x14).
struct LobbyAddrs {
    DWORD vtblSlot, handler, initServer, worldPtr, serverPtr;
};
constexpr LobbyAddrs kLobbySteam = {0xa905ec, 0x423071, 0x80dd17, 0xbcb270, 0xbcb290};
constexpr LobbyAddrs kLobbyBrokenWorld = {0xb908f0, 0x42545e, 0x839f2d, 0xd01628, 0xd01554};
LobbyAddrs g_lobby = kLobbySteam;
constexpr int kWsMainMenu = 5, kWsMpProviderSelect = 33, kWsMpInternetGame = 34, kWsMpLanGame = 35, kWsMpMatchMaker = 36;

// --- Leaving the lobby --------------------------------------------------------------------------
// Exit -> Yes in the Internet/LAN lobby goes back to "Select Multiplayer Connection" (state 34 -> 33), but the
// lobby screens (lobby, party selection, chat) are never hidden: the handler only calls the lobby-close routine
// sub_4e2900(1) -> sub_4d9183 (UIMultiplayer::HideLobbyInterface) on the way into staging (0x423f20, 0x424082,
// ...), not on the way out (breakpoints: no call on 34 -> 33 -> 5). They stayed on screen - and clickable -
// behind the connection menu and then the main menu. Do what that routine does on those transitions: hide the
// lobby (found by its export name), then close the party selection (sub_4d58eb: if the lobby object's +0x8c flag (+0xbc in Broken World)
// is set, close the panel and clear it; found by signature, Broken World 0x4e25a7) on the object the export's
// stub loads ("mov ecx,[0xbcb3d0]; jmp ...").
bool g_closeLobby = false, g_lobbyServer = false, g_lobbyHooked = false;
using HideLobby_t = void(__fastcall*)(void*, DWORD);
HideLobby_t g_hideLobby, g_closePartySelect;
void** g_lobbyObject;
constexpr char kClosePartySelectPattern[] =
    "56 8B F1 57 8D BE ?? 00 00 00 80 3F 00 74 12 8B 0E E8 ?? ?? ?? ?? 8B 4E 08 E8 ?? ?? ?? ?? C6 07 00 5F 5E C3";

// --- DirectPlay missing ----------------------------------------------------------------------------
// The game's network layer is DirectPlay 8 (dpnet.dll), a Windows feature that is off by default on Windows 10/11
// ("Legacy Components > DirectPlay"). Without it the game exits without a message as soon as a game is hosted or
// joined (test: every DirectPlay 8 class "not registered" -> the process ended on Host Game > OK). On entering
// "Select Multiplayer Connection" check once whether DirectPlay 8 can be created and, if not, say so and offer
// Windows' own feature installer (fondue.exe /enable-feature:DirectPlay). Both calls go through the game's own
// imports, so test harnesses that fake them see the same thing.
bool g_checkDirectPlay = true;
#define kDirectPlayHelpUrl "https://dsii.uk/faq#directplay-install"   // error codes and fixes when enabling fails

void CheckDirectPlay() {
    static bool checked = false;
    if (checked || !g_checkDirectPlay) return;
    checked = true;
    using Co_t = HRESULT(__stdcall*)(const GUID&, void*, DWORD, const GUID&, void**);
    using Msg_t = int(WINAPI*)(HWND, LPCSTR, LPCSTR, UINT);
    DWORD coSlot = ds2::ImportSlot("ole32.dll", "CoCreateInstance");
    DWORD msgSlot = ds2::ImportSlot("USER32.dll", "MessageBoxA");
    if (!coSlot) return;
    static const GUID kClsidAddress = {0x934A9523, 0xA3CA, 0x4BC5, {0xAD, 0xA0, 0xD6, 0xD9, 0x5D, 0x97, 0x94, 0x21}};
    static const GUID kIidUnknown = {0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
    IUnknown* obj = nullptr;
    HRESULT hr = (*reinterpret_cast<Co_t*>(coSlot))(kClsidAddress, nullptr, CLSCTX_INPROC_SERVER, kIidUnknown,
                                                       reinterpret_cast<void**>(&obj));
    if (SUCCEEDED(hr)) {
        if (obj) obj->Release();
        return;
    }
    ds2::log().Write("DirectPlay 8 is not available (0x%08lX) - offering the Windows feature installer (help: %s)",
                     static_cast<unsigned long>(hr), kDirectPlayHelpUrl);
    int answer = msgSlot ? (*reinterpret_cast<Msg_t*>(msgSlot))(
        GetActiveWindow(),
        "Dungeon Siege II plays online and on LAN through DirectPlay, a Windows feature that is not installed on this "
        "PC. Without it the game closes when you host or join a game.\n\n"
        "Install DirectPlay now? Windows will ask for permission. You can also install it later: Control Panel > "
        "Programs > Turn Windows features on or off > Legacy Components > DirectPlay.\n\n"
        "If DirectPlay cannot be installed or enabled on this PC, see " kDirectPlayHelpUrl,
        "Dungeon Siege II - DirectPlay is missing", MB_YESNO | MB_ICONWARNING | MB_TOPMOST) : IDNO;
    if (answer == IDYES) {
        HINSTANCE r = ShellExecuteA(nullptr, "open", "fondue.exe", "/enable-feature:DirectPlay", nullptr, SW_SHOWNORMAL);
        ds2::log().Write("started the DirectPlay installer (%d)", static_cast<int>(reinterpret_cast<INT_PTR>(r)));
    }
}

bool IsLobbyState(int s) { return s == kWsMpInternetGame || s == kWsMpLanGame || s == kWsMpMatchMaker; }

void __fastcall HookWorldStateChanged(void* self, DWORD, int oldState, int newState) {
    if (newState == kWsMpProviderSelect && oldState != kWsMpProviderSelect) CheckDirectPlay();
    if (g_lobbyServer && oldState == kWsMpProviderSelect &&
        (newState == kWsMpInternetGame || newState == kWsMpLanGame || newState == kWsMpMatchMaker)) {
        void* world = *reinterpret_cast<void**>(g_lobby.worldPtr);
        BYTE* server = *reinterpret_cast<BYTE**>(g_lobby.serverPtr);
        if (world && (!server || !*server)) {
            reinterpret_cast<void(__fastcall*)(void*, DWORD, int)>(g_lobby.initServer)(world, 0, 1);
            ds2::log().Detail("lobby: created multiplayer server (state %d -> %d)", oldState, newState);
        }
    }
    reinterpret_cast<void(__fastcall*)(void*, DWORD, int, int)>(g_lobby.handler)(self, 0, oldState, newState);
    if (g_closeLobby && g_hideLobby && IsLobbyState(oldState) && (newState == kWsMpProviderSelect || newState == kWsMainMenu)) {
        g_hideLobby(nullptr, 0);
        if (g_closePartySelect && g_lobbyObject && *g_lobbyObject) g_closePartySelect(*g_lobbyObject, 0);
        ds2::log().Detail("lobby: closed the lobby screens (state %d -> %d)", oldState, newState);
    }
}

}  // namespace

namespace mp {

void InstallLobbyServer(const ds2::Ini& ini, ds2::Exe exe) {
    g_lobbyServer = ini.Bool("Multiplayer", "LobbyServer", true);
    g_closeLobby = ini.Bool("Multiplayer", "CloseLobbyOnExit", true);
    g_checkDirectPlay = ini.Bool("Multiplayer", "CheckDirectPlay", true);
    if (g_closeLobby) {
        g_hideLobby = reinterpret_cast<HideLobby_t>(
            GetProcAddress(GetModuleHandleA(nullptr), "?HideLobbyInterface@UIMultiplayer@@AAEXXZ"));
        if (!g_hideLobby) ds2::log().Write("SKIP lobby: UIMultiplayer::HideLobbyInterface not exported");
        auto stub = reinterpret_cast<const BYTE*>(g_hideLobby);
        if (stub && stub[0] == 0x8B && stub[1] == 0x0D)   // mov ecx, [lobby object]
            g_lobbyObject = *reinterpret_cast<void** const*>(stub + 2);
        g_closePartySelect = reinterpret_cast<HideLobby_t>(ds2::FindUnique(kClosePartySelectPattern));
        if (!g_closePartySelect || !g_lobbyObject)
            ds2::log().Write("SKIP lobby: party-selection close routine not found (the panel may stay on screen)");
    }
    if (!g_lobbyServer && !g_closeLobby && !g_checkDirectPlay) return;
    g_lobby = exe == ds2::Exe::BrokenWorld ? kLobbyBrokenWorld : kLobbySteam;
    g_lobbyHooked = ds2::PatchPointer(g_lobby.vtblSlot, g_lobby.handler, reinterpret_cast<void*>(HookWorldStateChanged),
                      "world state handler: lobby server and lobby exit");
}

int ApplyLobbySetting(const char* key, bool on) {
    if (!g_lobbyHooked) return -1;
    if (!_stricmp(key, "CloseLobbyOnExit") && on && (!g_hideLobby || !g_closePartySelect || !g_lobbyObject)) return -1;   // looked up only when it was on at start-up
    if (!_stricmp(key, "LobbyServer")) g_lobbyServer = on;
    else if (!_stricmp(key, "CloseLobbyOnExit")) g_closeLobby = on;
    else g_checkDirectPlay = on;
    ds2::log().Write("multiplayer: %s changed live to %d", key, on ? 1 : 0);
    return 1;
}

}  // namespace mp
