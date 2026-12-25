#include "../multiplayer/multiplayer.h"
#include "../common/livefeature.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

using Bind_t = int(WSAAPI*)(SOCKET, const sockaddr*, int);
Bind_t g_bind;
int WSAAPI TestBind(SOCKET s, const sockaddr* addr, int len) {
    if (addr && len >= static_cast<int>(sizeof(sockaddr_in)) && addr->sa_family == AF_INET) {
        sockaddr_in local = *reinterpret_cast<const sockaddr_in*>(addr);
        local.sin_addr.s_addr = mp::TestLoopbackNet();
        return g_bind(s, reinterpret_cast<const sockaddr*>(&local), sizeof(local));
    }
    return g_bind(s, addr, len);
}

// --- Windows Firewall prompt -------------------------------------------------------------
// UIFrontend::TransitionToMP (0x44aa15) first calls sub_44a84a, which asks Windows Firewall whether the exe
// and dpnsvr.exe are in its exception list and otherwise shows "error_window_firewall_exception_list".
// Its Yes handler (sub_44a77b) tries to add them, which needs administrator rights the game does not have,
// so Yes and No both just continue. The package's "Firewall setup.cmd" adds proper rules instead.
// All of it goes through the firewall helper (sub_67db6a: CoCreateInstance(CLSID_NetFwMgr), 0 = no
// firewall API -> no question). Answering "class not registered" for that CLSID skips the question in every
// build (in Broken World the caller sits in the crack-rebuilt .rld section, so a code patch is not an option).
const GUID kClsidNetFwMgr = {0x304CE942, 0x6E39, 0x40D8, {0x94, 0x3A, 0xB9, 0x13, 0xC4, 0x0C, 0x9C, 0xD4}};
using FwCoCreateInstance_t = HRESULT(__stdcall*)(const GUID&, void*, DWORD, const GUID&, void**);
FwCoCreateInstance_t g_fwCoCreateInstance;

HRESULT __stdcall FirewallCoCreateInstance(const GUID& clsid, void* outer, DWORD ctx, const GUID& iid, void** out) {
    if (std::memcmp(&clsid, &kClsidNetFwMgr, sizeof(GUID)) == 0) {
        if (out) *out = nullptr;
        return REGDB_E_CLASSNOTREG;
    }
    return g_fwCoCreateInstance(clsid, outer, ctx, iid, out);
}

void SkipFirewallQuestion() {
    // the original is noted first: once the slot is written another thread may call through it
    if (DWORD slot = ds2::ImportSlot("ole32.dll", "CoCreateInstance"))
        g_fwCoCreateInstance = *reinterpret_cast<FwCoCreateInstance_t*>(slot);
    ds2::HookImport("ole32.dll", "CoCreateInstance", reinterpret_cast<void*>(FirewallCoCreateInstance),
                    "CoCreateInstance (skip the Windows Firewall exception prompt)");
}
// (the question is asked each time Multiplayer is opened)
ds2::LiveFeature g_firewall("Multiplayer", "SkipFirewallPrompt", SkipFirewallQuestion);

// --- GameSpy hostname redirect ---------------------------------------------------------
// Every GameSpy SDK component resolves "<x>.gamespy.com" through WSOCK32 gethostbyname (ordinal 52,
// IAT slot 0xa8e650): <game>.available, <game>.master / <game>.ms<N>, peerchat, gpcm/gpsp, ...
// GameSpy is gone; those lookups resolve to [Network] Server instead (empty = no redirect).
using gethostbyname_t = void*(WINAPI*)(const char*);
gethostbyname_t g_gethostbyname;
constexpr char kDefaultServer[] = "use1.dsii.uk";   // the public revival server
char g_server[256];

bool IsGameSpyHost(const char* name) {
    static const char kSuffix[] = ".gamespy.com";
    size_t n = name ? std::strlen(name) : 0, k = sizeof(kSuffix) - 1;
    return n > k && _stricmp(name + n - k, kSuffix) == 0;
}

// --- Single LAN address -------------------------------------------------------------------
// LAN mode runs a peer-to-peer chat network: every instance hosts a small chat server and nicknames are
// verified across the LAN ("NICKVRFY" / "Nickname failed"). The game resolves this computer's own name
// and uses every address it gets; on PCs with extra adapters (Hyper-V, WSL, Docker, VPNs) an instance
// meets its own server again through another adapter and rejects its own nickname ("'X' is already
// being used by another player"; the 2006 GPG FAQ blames "multiple LAN network connections"). When
// the game resolves its own host name we answer with the primary IPv4 only (the default-route adapter).
bool g_singleLanAddress = true;

bool IsOwnHostName(const char* name) {
    char own[256];
    return name && gethostname(own, sizeof(own)) == 0 && _stricmp(name, own) == 0;
}

void* PrimaryAddressOnly(void* hostentPtr) {
    auto* he = static_cast<hostent*>(hostentPtr);
    if (mp::TestLoopback() && he && he->h_addrtype == AF_INET && he->h_addr_list && he->h_addr_list[0]) {
        in_addr local; local.s_addr = mp::TestLoopbackNet();
        std::memcpy(he->h_addr_list[0], &local, 4); he->h_addr_list[1] = nullptr;
        return hostentPtr;
    }
    if (!he || he->h_addrtype != AF_INET || !he->h_addr_list || !he->h_addr_list[0] || !he->h_addr_list[1])
        return hostentPtr;
    in_addr primary;
    if (!mp::PrimaryIPv4(&primary)) return hostentPtr;
    for (char** a = he->h_addr_list; *a; ++a) {
        if (std::memcmp(*a, &primary, 4) == 0) {
            std::memcpy(he->h_addr_list[0], *a, 4);  // primary first, and the only one
            he->h_addr_list[1] = nullptr;
            return hostentPtr;
        }
    }
    return hostentPtr;
}

void* WINAPI HookGethostbyname(const char* name) {
    if (g_server[0] && IsGameSpyHost(name)) {
        ds2::log().Detail("redirect %s -> %s", name, g_server);
        return g_gethostbyname(g_server);
    }
    void* r = g_gethostbyname(name);
    if (g_singleLanAddress && IsOwnHostName(name)) r = PrimaryAddressOnly(r);
    return r;
}

}  // namespace

namespace mp {

const char* ServerName() { return g_server; }

void InstallLoopback() {
    if (mp::TestLoopback()) {
        g_bind = reinterpret_cast<Bind_t>(ds2::HookImport("WSOCK32.dll", "#2",
            reinterpret_cast<void*>(TestBind), "bind (private loopback harness)"));
        ds2::log().Write("private loopback harness: game/shim sockets restricted to 127.0.0.1; relay disabled");
    }
}

void InstallNetwork(const ds2::Ini& ini) {
    ini.String("Network", "Server", kDefaultServer, g_server, sizeof(g_server));
    ds2::log().Write("server: '%s'", g_server);
    g_singleLanAddress = ini.Bool("Network", "SingleLanAddress", true);
    if (g_server[0] || g_singleLanAddress) {
        g_gethostbyname = static_cast<gethostbyname_t>(ds2::HookImport(
            "WSOCK32.dll", "#52", reinterpret_cast<void*>(HookGethostbyname), "gethostbyname (GameSpy redirect, LAN address)"));
        if (g_server[0]) ds2::log().Detail("GameSpy hosts redirect to '%s'", g_server);
    }
    g_firewall.Start(ini.Bool("Multiplayer", "SkipFirewallPrompt", true));
}

int ApplySingleLanAddress(bool on) {
    if (!g_gethostbyname) return -1;
    g_singleLanAddress = on;
    ds2::log().Write("multiplayer: SingleLanAddress changed live to %d", on ? 1 : 0);
    return 1;
}

}  // namespace mp
