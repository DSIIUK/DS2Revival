// See storage.h.
#include <winsock2.h>
#include "storage.h"
#include "engine.h"
#include <atomic>
#include <cstring>

namespace storage {
namespace {

std::string g_host;
int g_port;
std::atomic<bool> g_mmo{false};          // the vault that the player's menus are about now
std::atomic<bool> g_connected{false};    // the vault that the open connection belongs to

// The four places of the vault's code that build "%save_path%/" + "/Gamespy/" + "<name>/" read the middle part from here. It follows the connection, not the menus: a download that
// is still on its way when the player turns back must not end up in the other folder. Written on the storage thread, before the connection it is for is up.
char g_folder[32] = "/Gamespy/";
constexpr char kOrdinary[] = "/Gamespy/", kLobby[] = "/OnlineWorld/lobby/";

// ---- the connection -----------------------------------------------------------------------------------------------------------------
// 0x59f737 (GameSpy's InitStatsConnection, on the "GS Download Thread") connects to gamestats.gamespy.com:29920, which DS2Multiplayer resolves to the server.
int __stdcall ConnectHook(SOCKET s, const sockaddr* to, int size) {
    const auto connect_ = eng::At<int(__stdcall*)(SOCKET, const sockaddr*, int)>(0xa437f6);
    const bool mmo = g_mmo;
    g_connected = mmo;
    std::strcpy(g_folder, mmo ? kLobby : kOrdinary);
    if (!mmo) return connect_(s, to, size);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<u_short>(g_port));
    a.sin_addr.s_addr = inet_addr(g_host.c_str());
    if (a.sin_addr.s_addr == INADDR_NONE) {
        const hostent* h = gethostbyname(g_host.c_str());
        if (!h || h->h_addrtype != AF_INET || !h->h_addr_list[0]) { ds2::log().Write("storage: %s was not found", g_host.c_str()); return SOCKET_ERROR; }      // and never the other vault instead
        std::memcpy(&a.sin_addr, h->h_addr_list[0], sizeof(a.sin_addr));
    }
    const int r = connect_(s, reinterpret_cast<const sockaddr*>(&a), sizeof(a)), error = r ? WSAGetLastError() : 0;
    ds2::log().Write("storage: the characters of the MMO, port %d: %s", g_port, !r ? "connected" : error == WSAEWOULDBLOCK ? "connecting" : "no connection");     // Broken World's socket does not wait
    if (r) WSASetLastError(error);                                  // the game asks for it
    return r;
}

// 0x56fc5f, a sign-in: the game keeps an open connection of the same account. Not when it leads to the other vault: "not connected" makes it close that one and open a new one.
bool __fastcall ConnectedHook(void* self, void*) {
    const bool up = eng::At<bool(__thiscall*)(void*)>(0x5831d9)(self);
    if (up && g_connected != g_mmo) { ds2::log().Write("storage: a new connection for the other vault"); return false; }
    return up;
}

// Whatever else happens: with the MMO's menus open nothing is written to, or asked of, the ordinary vault.
int __stdcall SendHook(SOCKET s, const char* data, int size, int flags) {
    if (g_mmo && !g_connected) {
        static bool told = false;
        if (!told) ds2::log().Write("storage: FAIL the lobby wanted to use the ordinary vault from the MMO; not sent");
        told = true;
        return SOCKET_ERROR;
    }
    return eng::At<int(__stdcall*)(SOCKET, const char*, int, int)>(0xa437ea)(s, data, size, flags);
}

// 0x418468: the button that copies a character of the vault to this PC, for games over the local network: characters of the MMO stay in the MMO.
bool __fastcall CopyHook(void* self, void*, const void* from, const void* to) { return !g_mmo && eng::At<bool(__thiscall*)(void*, const void*, const void*)>(0x418468)(self, from, to); }

bool Folder(DWORD at) {
    const DWORD old = eng::Va(0xaaa4b4), now = reinterpret_cast<DWORD>(g_folder);
    return ds2::PatchBytes(eng::Va(at), &old, &now, 4, "mmo: folder of the vault's files");
}

}  // namespace

bool Mmo() { return g_mmo; }

void Use(bool mmo) {
    if (mmo == g_mmo) return;
    g_mmo = mmo;
    ds2::log().Write("storage: the lobby works with %s", mmo ? "the characters of the MMO" : "the GameSpy Vault");
}

bool Install(const std::string& host, int port) {
    g_host = host;
    g_port = port;
    return Folder(0x58cf62) && Folder(0x58cf8b) && Folder(0x5895ef) && Folder(0x589636) &&
           eng::Redirect(0x59f98b, 0xa437f6, reinterpret_cast<void*>(ConnectHook), "mmo: connection to the characters") &&
           eng::Redirect(0x56fcb8, 0x5831d9, reinterpret_cast<void*>(ConnectedHook), "mmo: a connection per vault") &&
           eng::Redirect(0x5a09e3, 0xa437ea, reinterpret_cast<void*>(SendHook), "mmo: requests to the right vault") &&
           eng::Redirect(0x5a0b9a, 0xa437ea, reinterpret_cast<void*>(SendHook), "mmo: requests to the right vault (kept ones)") &&
           eng::Redirect(0x4d8555, 0x418468, reinterpret_cast<void*>(CopyHook), "mmo: characters stay in the MMO");
}

}  // namespace storage
