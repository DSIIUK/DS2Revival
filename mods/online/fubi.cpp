// FuBi extension of DS2Online.asi: our own script-callable / RS-RC FuBi functions (formerly the separate experimental plugin DS2FubiExt; folded in by
// the owner's decision 2026-11-04). Spike and evidence: docs/multiplayer/fubi-extension.md; the compatibility rule: docs/mmo/instance-join.md section 14.
//
// Route B of docs/analysis/bw-on-steam-spike.md 2.3: FuBi builds its function table in SysExports::Init (0x9a764b), which reads the PE
// export directory of the module it is given (the exe: handle 0).  The exe's init (sub_8f6442) calls it once, at 0x8f6468, with module 0.
// This part redirects that call site to a wrapper that runs the original and then runs the same routine once more with this plugin's own
// module handle, so the exports of DS2Online.asi (the /EXPORT lines below) become FuBi functions: callable from skrit text (Skrit::Command / EvalInt)
// and, for the RS/RC pair, carried by the engine's own RPC netcode.  The class-spec pass (0x9a837a) runs after both, as in the exe.
//
// THE COMPATIBILITY RULE.  Registering a FuBi function changes the FuBi sync digest (names are folded into it, and the plugin FILE adds a module
// record), and a machine with another digest is refused at connect.  So InstallFubi installs the redirect only when the MMO is on ([Multiplayer] Mmo=1 in DS2Revival.ini) and [Fubi]
// Enabled=1; with Mmo=0 DllMain returns before this file is reached, nothing is hooked, the exe's table stays the stock one and a
// DS2Online that is installed but off is compatible with stock players (digest 284095B4, one module).  The decision must be taken before the exe's
// init reaches 0x8f6468, i.e. in DllMain (measured: the redirect installed from DllMain is hit by the exe's one scan, docs/multiplayer/fubi-extension.md section 3); a later switch has no effect.
//
//   int  RevivalPing(int v)                    script function: returns v + 1 and logs the call
//   void RevivalPingServer(int v)              script helper: asks the server (RSRevivalPing) with this machine's id
//   void RSRevivalPing(int v, ulong machine)   server side of the pair: logs, answers the caller's machine with RCRevivalPong(v + 1)
//   void RCRevivalPong(int v, ulong machine)   client side of the pair: logs the answer
//
// The RS/RC bodies open with the FuBi RPC macro of include/game/fubi_rpc.h (the only header that may hold the original's inline assembler;
// this file has none).  The macro needs the exe's helpers (ResolveRpc, SendRpc, AutoRpcTag ...), reached below through their addresses.
//
// NOT IN A BUILD FOR PLAYERS.  Only the November instances use it, never the MMO, and a player who switched it on could not join ordinary games any more. The
// release toolchain (clang) could not compile the macro's inline assembler either, so it gets the stand-in below: no functions, no exports.
#include "../common/plugin.h"
#include "online.h"

#ifdef __clang__

namespace online {
void InstallFubi(HMODULE, const ds2::Ini& ini) {
    ds2::log().Write("fubi: not in this build%s: the FuBi sync digest stays the stock one", ini.Bool("Fubi", "Enabled", false) ? " ([Fubi] Enabled=1 is ignored)" : "");
}
}  // namespace online

#else

#include "../../include/game/fubi_rpc.h"

// The decorated C++ names that FuBi's export scan reads.
#pragma comment(linker, "/EXPORT:?RevivalPing@@YAHH@Z")
#pragma comment(linker, "/EXPORT:?RevivalPingServer@@YAXH@Z")
#pragma comment(linker, "/EXPORT:?RSRevivalPing@@YAXHPBUPlayerId_@@@Z")
#pragma comment(linker, "/EXPORT:?RCRevivalPong@@YAXHK@Z")

namespace {

HMODULE g_self;
constexpr DWORD kSiteInit = 0x8f6468;      // call sub_9a764b in sub_8f6442 (the one call of the FuBi export scan)
constexpr DWORD kInit = 0x9a764b;          // SysExports::Init(this=ecx, HMODULE, void* importMap, char runClassSpecs), callee pops 12
typedef int (__thiscall *InitFn)(void* self, HMODULE module, void* importMap, char classSpecs);
InitFn g_origInit;

int __fastcall HookInit(void* self, void* /*edx*/, HMODULE module, void* importMap, char classSpecs) {
    const int r = g_origInit(self, module, importMap, classSpecs);
    if (module == nullptr && importMap == nullptr) {   // the exe's own scan has run: add the plugin's exports
        const int r2 = g_origInit(self, g_self, nullptr, 0);
        ds2::log().Write("FuBi export scan of the exe -> %d; scan of the plugin's own exports (module %p) -> %d", r & 0xff, static_cast<void*>(g_self), r2 & 0xff);
    }
    return r;
}

}  // namespace

// ---- what the FuBi RPC macro needs, from the exe (addresses of the Steam v2.3 image) ----
namespace FuBi {
AutoRpcTagBase* g_pAutoRpcTagBase = nullptr;   // the exe's variable at 0xbe784c is a null pointer in every shipped site (the tag then reads the thread byte)

AutoRpcTag::AutoRpcTag(AutoRpcTagBase* base) { reinterpret_cast<void(__thiscall*)(AutoRpcTag*, AutoRpcTagBase*)>(0x9a4e58)(this, base); }
AutoRpcTag::~AutoRpcTag() { reinterpret_cast<void(__thiscall*)(AutoRpcTag*)>(0x9a4ead)(this); }

const FunctionSpec* __cdecl ResolveRpc(DWORD eip, const char* funcName, int funcNameLen) {
    return reinterpret_cast<const FunctionSpec*(__cdecl*)(DWORD, const char*, int)>(0x9a49a5)(eip, funcName, funcNameLen);
}
bool __cdecl RpcTestMacro(DWORD addr, const FunctionSpec* spec) {
    return reinterpret_cast<bool(__cdecl*)(DWORD, const FunctionSpec*)>(0x9a4a0b)(addr, spec);
}
RpcCookie __cdecl SendRpc(const FunctionSpec* spec, void* thisParam, const void* firstParam, DWORD toAddr) {
    return reinterpret_cast<RpcCookie(__cdecl*)(const FunctionSpec*, void*, const void*, DWORD)>(0x9a49be)(spec, thisParam, firstParam, toAddr);
}
DWORD __cdecl PopMachineRedirect(void) { return reinterpret_cast<DWORD(__cdecl*)()>(0x7d7855)(); }
}  // namespace FuBi

FUBI_DEFINE_GETEIP()

// RPC_TO_LOCAL / RPC_TO_SERVER are references the exe's net pipe sets up at run time (pointers at 0xbe7888 / 0xbe788c).
#define RPC_TO_LOCAL  ( **reinterpret_cast<const DWORD* const*>( 0xbe7888 ) )
#define RPC_TO_SERVER ( **reinterpret_cast<const DWORD* const*>( 0xbe788c ) )

struct PlayerId_;   // the engine's player id type (the exports mangle it as struct PlayerId_)

namespace {
// This machine's id, as the engine's RC addresses use it: Server::GetLocalHumanPlayer (0x820f72, this = *0xbcb290), Player::GetMachineId (0x412579).
unsigned long LocalMachineId() {
    void* server = *reinterpret_cast<void**>(0xbcb290);
    if (!server) return 0xffffffff;
    void* player = reinterpret_cast<void*(__thiscall*)(void*)>(0x820f72)(server);
    if (!player) return 0xffffffff;
    return reinterpret_cast<unsigned long(__thiscall*)(void*)>(0x412579)(player);
}
// Player::GetId (0x41256b) of the local human player: the id the engine's own RS functions send to name the caller.
const PlayerId_* LocalPlayerId() {
    void* server = *reinterpret_cast<void**>(0xbcb290);
    if (!server) return nullptr;
    void* player = reinterpret_cast<void*(__thiscall*)(void*)>(0x820f72)(server);
    return player ? reinterpret_cast<const PlayerId_*(__thiscall*)(void*)>(0x41256b)(player) : nullptr;
}
// On the server: the machine id of the player an id names (Server::GetPlayer 0x821976, Player::GetMachineId 0x412579).
unsigned long MachineOfPlayerId(const PlayerId_* id) {
    void* server = *reinterpret_cast<void**>(0xbcb290);
    if (!server || !id) return 0xffffffff;
    void* player = reinterpret_cast<void*(__thiscall*)(void*, const PlayerId_*)>(0x821976)(server, id);
    return player ? reinterpret_cast<unsigned long(__thiscall*)(void*)>(0x412579)(player) : 0xffffffff;
}
}  // namespace

void RCRevivalPong(int value, unsigned long machineId);

// The script function.
int RevivalPing(int value) {
    ds2::log().Write("RevivalPing(%d) called from script -> %d", value, value + 1);
    return value + 1;
}

// Server side of the request: RS body.  The engine sends the call to the server from any other machine and calls this function again
// there; on the host itself it runs directly.
// The caller is named by its player id (the engine's own RS functions do the same, e.g. RSGeneratePortrait); the server looks the player up and
// answers on that player's machine.  (The thread's pending machine id, FuBi::PopMachineRedirect, was -1 inside an RS body: not the sender.)
void RSRevivalPing(int value, const PlayerId_* player) {
    FUBI_RPC_CALL( RSRevivalPing, FUBI_RPC_ADDR_SERVER );
    const unsigned long replyTo = MachineOfPlayerId(player);
    ds2::log().Write("RS  RSRevivalPing(%d, player %p) executing on the server (local machine %lu) - answering machine %lu with RCRevivalPong(%d)",
                     value, static_cast<const void*>(player), LocalMachineId(), replyTo, value + 1);
    RCRevivalPong(value + 1, replyTo);
}

// The answer, addressed to one machine: RC body.  Runs on that machine.
void RCRevivalPong(int value, unsigned long machineId) {
    FUBI_RPC_CALL( RCRevivalPong, machineId );
    ds2::log().Write("RC  RCRevivalPong(%d, machine %lu) arrived (local machine %lu)", value, machineId, LocalMachineId());
}

// Script helper: send the request with this machine's id.
void RevivalPingServer(int value) {
    ds2::log().Write("RevivalPingServer(%d): asking the server as player %p (machine id here %lu)", value, static_cast<const void*>(LocalPlayerId()), LocalMachineId());
    RSRevivalPing(value, LocalPlayerId());
}

namespace online {

void InstallFubi(HMODULE self, const ds2::Ini& ini) {
    if (!ini.Bool("Fubi", "Enabled", false)) {
        ds2::log().Write("fubi: off ([Fubi] Enabled=0): no FuBi function registered, the FuBi sync digest stays the stock one (this machine cannot join hosts that run the extension)");
        return;
    }
    g_self = self;
    g_origInit = reinterpret_cast<InitFn>(kInit);
    if (!ds2::RedirectCall(kSiteInit, kInit, reinterpret_cast<DWORD>(&HookInit), "FuBi export scan of the plugin")) {
        ds2::log().Write("fubi: not installed (the call site at %08X is not the Steam v2.3 one); the FuBi digest stays the stock one", kSiteInit);
        return;
    }
    ds2::log().Write("fubi: armed: the plugin's exports join FuBi's table right after the exe's own scan (the FuBi sync digest changes: every online machine needs the byte-identical DS2Online.asi)");
}

}  // namespace online

#endif  // __clang__
