// DS2Online.asi - the MMO (docs/mmo/design.md). Part of DS2 Revival, on by default (owner, 2026-12-30), and also in the DS2MMO download.
// The switch is [Multiplayer] Mmo in DS2Revival.ini, a row of Options > Revival. While it is 0 the plugin installs nothing: no hook, no patch, no thread. While it is 1 nothing goes to the server before the player signs in under Multiplayer > MMO.
// Broken World loads the plugin, too, and has only the MMO of it. The MMO itself is mmo.cpp, character.cpp, storage.cpp, world.cpp, ghost.cpp, chat.cpp and
// shared.cpp. DS2Online.ini beside the plugin is optional, only the download has it: finer settings, and the parts of November 2026, which are each off there:
//   * online.cpp (this file): the join driver, the client half of instance entry (below; [Instances]);
//   * dedicated.cpp: a multiplayer host with no hero and a frame limit ([Dedicated] Enabled / Fps);
//   * fubi.cpp: our own FuBi functions (script-callable, RS/RC), the only part that changes the FuBi sync digest ([Fubi] Enabled).
//
// The join driver (docs/mmo/instance-join.md, stage 2) is the client half of instance entry in the planned online world: from the main menu
// (or from a single player world, the "hub") into a NAMED multiplayer game on a host, by itself, with no UI clicks. It drives the same engine functions the buttons of the Internet lobby run, one action per frame, and waits for the
// world state after each one. It only calls the exe's exported functions (resolved by decorated name) and four unexported functions at
// byte-checked sites (a mismatch logs SKIP and the plugin stays off). It does not register FuBi functions itself (that is fubi.cpp, a separate part
// with its own switch, armed from DllMain) and does not use DS2Multiplayer's code: DS2Multiplayer provides the
// transport (server redirect, DirectPlay shim) and must be loaded for a join to work.
//
// Trigger ([Instances] Enabled=1): a file online.cmd next to the plugin, polled once a second, or the environment variable DS2ONLINE_JOIN, one line:
//     join|GAME NAME|NICKNAME|PORTAL (optional, default: the first portal)|PARTY (optional; the party question is stage 2 item 3)
#define _CRT_SECURE_NO_WARNINGS
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include "mmo.h"
#include "online.h"
#include "realm.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

template <class T> T Export(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }

// ---- Steam v2.3 data and unexported functions (head bytes checked at start-up) --------------------------------------------------------
constexpr DWORD kWorldStatePtr = 0xbcb21c;   // WorldState*; +0x1c = current state, +0x24 = pending
constexpr DWORD kUiGamePtr = 0xbcb264;       // UIGame*
constexpr DWORD kUiMultiplayerModeOff = 0x34;
constexpr int kWsMainMenu = 5, kWsGameEnded = 17, kWsSpIngame = 29, kWsProvider = 33, kWsInternet = 34, kWsStagingClient = 38,
              kWsMpIngame = 42, kWsMpIngameJip = 43;
constexpr int kMsgButtonPress = 9;           // eUIMessage msg_onbuttonpress (inventory/fubi_help.json)

struct Site { DWORD va; BYTE head[16]; const char* what; };
const Site kSites[] = {
    {0x494900, {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x38, 0x56, 0x8B, 0xF1, 0x8B, 0x0D, 0x50, 0xB2, 0xBC, 0x00, 0x6A}, "UIGame exit_game_yes handler"},
    {0x4D6860, {0x55, 0x8B, 0xEC, 0x51, 0x8B, 0x0D, 0xD4, 0xB2, 0xBC, 0x00, 0x56, 0x6A, 0x00, 0xFF, 0x35, 0xEC}, "lobby portal join handler"},
    {0x40FF70, {0x55, 0x8B, 0xEC, 0x56, 0x6A, 0xFF, 0x6A, 0x00, 0xFF, 0x75, 0x08, 0x8B, 0xF1, 0x8D, 0x4E, 0x04}, "GameProfile active party setter"},
    {0x4016C5, {0x56, 0x57, 0x8B, 0xF9, 0x8B, 0x07, 0xBE, 0xBC, 0xB1, 0xBC, 0x00, 0x3B, 0xC6, 0x74, 0x26, 0x83}, "gpbstring destructor"},
    {0x9A4FC9, {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x20, 0x56, 0x57, 0x33, 0xC0, 0x8D, 0x7D, 0xF0, 0xAB, 0xAB, 0xAB}, "FuBi sync spec getter"},
};
constexpr DWORD kFubiSpec = 0x9A4FC9;        // int32_t* __cdecl (int32_t out[4]): the FuBi sync spec {0x10, 0x10000, digest, module count}
constexpr DWORD kContentDbPtr = 0xBCB220;    // ContentDb*; +0x140 = the 16-byte content sync spec
constexpr int kContentSpecOff = 0x140;
constexpr uint32_t kOnlineBuild = 1;         // the "online plugin build" word of the fingerprint: bump when the ENTER protocol or the fingerprint layout changes
constexpr DWORD kExitYes = 0x494900, kPortalJoin = 0x4D6860, kStrDtor = 0x4016C5;

using Singleton_t = void*(__cdecl*)();
using Void0_t = void(__thiscall*)(void*);
using Bool0_t = bool(__thiscall*)(void*);
using Int0_t = int(__thiscall*)(void*);
using Int1_t = void(__thiscall*)(void*, int);
using Connect_t = void(__thiscall*)(void*, const char*, int);
using Request_t = int(__thiscall*)(void*, int);
using Find_t = void*(__thiscall*)(void*, const char*, const char*, int);
using SendMsg_t = bool(__thiscall*)(void*, int, const char*, const char*);
using Query_t = void*(__cdecl*)(void*);
using GetText_t = void*(__thiscall*)(void*, void*, int);
using StrDtor_t = void(__fastcall*)(void*);
using Fast0_t = void(__fastcall*)(void*);

struct Api {
    Void0_t toContinue;
    Bool0_t hasContinue;
    Singleton_t frontend, gamespy, multiplayer, shell, gameSave;
    Void0_t toMP, startListing;
    Connect_t connectPeer;
    Int1_t joinGame, setSelected;
    Bool0_t saveAll;
    Request_t request;
    Find_t find;
    SendMsg_t sendMsg;
    Query_t queryList;
    Int0_t numElements, selectedTag;
    GetText_t selectedText;
    bool(__cdecl* isMulti)();   // ?IsMultiPlayer@@YA_NXZ
} g_api;

int g_timeout = 60, g_enterTimeout = 900;
char g_dir[MAX_PATH];
bool g_testAids;   // DS2ONLINE_TEST=1: the stage 2 measurement aids (setparty, back, the pause step) are available; never without it

int WorldState() {
    void* ws = *reinterpret_cast<void**>(kWorldStatePtr);
    return ws ? *reinterpret_cast<int*>(static_cast<char*>(ws) + 0x1c) : -1;
}

const char* StateName(int s) {
    static const char* n[] = {"invalid", "any", "init", "intro", "logo", "main_menu", "preload_intro", "load_map", "loading_map", "loaded_map", "loaded_intro",
        "wait_for_begin", "loading_save_game", "credits", "options", "deinit", "reloading", "game_ended", "ingame_movie", "teleport", "nis",
        "sp_main_menu", "sp_ingame_menu", "sp_character_select", "sp_map_select", "sp_difficulty_select", "sp_victory_screen",
        "sp_load_game_screen", "sp_save_game_screen", "sp_ingame", "sp_defeat", "sp_victory", "sp_outro", "mp_provider_select",
        "mp_internet_game", "mp_lan_game", "mp_match_maker", "mp_staging_area_server", "mp_staging_area_client", "mp_character_select",
        "mp_map_select", "mp_save_game_screen", "mp_ingame", "mp_ingame_jip", "mp_session_lost"};
    return s >= 0 && s < 45 ? n[s] : "?";
}

double NowSec() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) / static_cast<double>(f.QuadPart);
}

// ---- the compatibility fingerprint (docs/mmo/world-service.md "Compatibility fingerprint", docs/mmo/instance-join.md section 8) -------------------
// 48 bytes, version 1, little-endian: +0 u8 version (1), +1..3 zero, +4 u32 ExeCrc, +8 4 x u32 FuBi sync spec, +24 4 x u32 content sync spec,
// +40 u32 map checksum, +44 u32 online plugin build. The first three are read from the same places the engine's builder of the local NetPipeSession::Info
// reads them (the values the host compares at connect, see ReadInfo), so the plugin cannot disagree with the engine; the map checksum is the CRC-32 of the 0x58-byte
// header of the map's tank file Maps\<map>.ds2map in the game folder (0 when the folder has no such file: the stock campaign maps live in the
// resource tanks, whose identity the exe / content check covers); the build word is kOnlineBuild. Self-reported matchmaking data, not proof.
std::string g_forcedMapsum;   // set from the trigger's seventh field with DS2ONLINE_TEST=1
struct BaseInfo { bool have = false; uint8_t exeCrc[4], fubi[16], content[16]; } g_base;

// The engine's own builder of the local Info (sub_8cb359) cannot be called at the main menu: it reads the NetPipe object (0xbcb394), which does not exist
// until the multiplayer pages create it (access violation C0000005 seen at the first main menu). So the three values are read from the places the builder
// reads them: the exe header checksum (sub_5eb787 returns the PE optional header's CheckSum field of the running module), the FuBi sync spec
// (sub_9a4fc9, cdecl, one output pointer: four dwords; built once at start-up) and the ContentDb's sync spec (16 bytes at [0xbcb220] + 0x140).
bool CallFubiSpec(uint32_t* out) {   // no C++ objects here: __try
    __try {
        reinterpret_cast<void*(__cdecl*)(void*)>(static_cast<uintptr_t>(kFubiSpec))(out);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool ReadInfo(BaseInfo& out) {
    const BYTE* exe = reinterpret_cast<const BYTE*>(GetModuleHandleA(nullptr));
    const DWORD pe = *reinterpret_cast<const DWORD*>(exe + 0x3c);
    std::memcpy(out.exeCrc, exe + pe + 0x58, 4);
    uint32_t fubi[5] = {};   // the builder writes four dwords; one spare
    if (!CallFubiSpec(fubi) || fubi[0] != 0x10) return false;
    std::memcpy(out.fubi, fubi, 16);
    const BYTE* cdb = *reinterpret_cast<BYTE* const*>(kContentDbPtr);
    if (!cdb || IsBadReadPtr(cdb + kContentSpecOff, 16)) return false;
    std::memcpy(out.content, cdb + kContentSpecOff, 16);
    out.have = true;
    return true;
}

uint32_t Crc32(const BYTE* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

// The map of an instance key ("map" or "map/area") is the part before the slash.
std::string MapOfKey(const std::string& key) { return key.substr(0, key.find('/')); }

uint32_t MapChecksum(const std::string& map, const char** how) {
    char env[32];
    if (!g_forcedMapsum.empty()) { *how = "forced by the trigger, test aid"; return static_cast<uint32_t>(std::strtoul(g_forcedMapsum.c_str(), nullptr, 16)); }
    if (GetEnvironmentVariableA("DS2ONLINE_MAPSUM", env, sizeof(env))) { *how = "DS2ONLINE_MAPSUM test override"; return static_cast<uint32_t>(std::strtoul(env, nullptr, 16)); }
    char dir[MAX_PATH], path[MAX_PATH];
    ds2::ExeDir(dir, sizeof(dir));
    sprintf_s(path, "%s\\Maps\\%s.ds2map", dir, map.c_str());
    BYTE head[0x58] = {};
    size_t got = 0;
    if (FILE* f = fopen(path, "rb")) { got = fread(head, 1, sizeof(head), f); fclose(f); }
    if (got != sizeof(head)) { *how = "no tank file in the Maps folder, stock map"; return 0; }
    *how = "CRC-32 of the tank header";
    return Crc32(head, sizeof(head));
}

void BuildFingerprint(const BaseInfo& b, const std::string& key, uint8_t out[48], const char** mapHow) {
    std::memset(out, 0, 48);
    out[0] = 1;
    std::memcpy(out + 4, b.exeCrc, 4);
    std::memcpy(out + 8, b.fubi, 16);
    std::memcpy(out + 24, b.content, 16);
    const uint32_t sum = MapChecksum(MapOfKey(key), mapHow), build = kOnlineBuild;
    std::memcpy(out + 40, &sum, 4);
    std::memcpy(out + 44, &build, 4);
}

std::string Hex(const uint8_t* p, size_t n) {
    std::string s;
    char t[4];
    for (size_t i = 0; i < n; ++i) { sprintf_s(t, "%02x", p[i]); s += t; }
    return s;
}

char g_fpMap[48] = "ds2_world";   // [Online] FingerprintMap: the map the main-menu log line uses (tools/pool_fp.py prints it for a pool file)

// At the first main menu: read the engine's Info once, cache it, and log the fingerprint a pool file can declare for a host copy.
void LogBaseFingerprint() {
    if (g_base.have) return;
    static int tries = 0;
    static double last = 0;
    const double now = NowSec();
    if (tries >= 60 || now - last < 1.0) return;   // once a second for a minute: the Info is only valid once the NetPipe exists
    last = now;
    ++tries;
    if (!ReadInfo(g_base)) return;
    uint8_t fp[48];
    const char* how = "";
    BuildFingerprint(g_base, g_fpMap, fp, &how);
    ds2::log().Write("online: fingerprint (map '%s', %s): %s", g_fpMap, how, Hex(fp, 48).c_str());
    ds2::log().Write("online: fingerprint parts: exe crc %s, fubi sync %s, content sync %s, online build %u", Hex(fp + 4, 4).c_str(), Hex(fp + 8, 16).c_str(), Hex(fp + 24, 16).c_str(), kOnlineBuild);
}

// ---- the request and the state machine -------------------------------------------------------------------------------------------------
struct Request { std::string game, nick, portal, party, key, mapsum; uint32_t tag = 0; bool enter = false; int stopAt = -1; };

enum Step { Idle, Begin, SaveHero, LeaveSp, WaitMenu, ToProvider, WaitProvider, Connect, WaitLobby, Portal, WaitGames, WaitStaging, PressJoin, Done, Failed, Paused, LeaveMp, WaitEnded, ToContinue, WaitSp, Enter, WaitEnter };
const char* kStepName[] = {"idle", "begin", "save hero", "leave single player", "wait for main menu", "multiplayer page", "wait for provider page", "connect (Internet, nickname)",
                           "wait for lobby", "join portal", "wait for game", "wait for staging area", "press Join Game", "done", "FAILED", "paused (test stop)", "leave multiplayer", "wait for the game summary", "continue the hub hero", "wait for the single player world", "ask the hub for an instance (ENTER)", "wait for the instance (ENTER_INFO)"};

Step g_step = Idle;
Request g_req;
uint16_t g_enterRev;
double g_enterSent;
int g_lastEnterStatus = -1;
double g_t0, g_stepAt, g_lastAction, g_lastPoll, g_lastListing, g_lobbyAt;
int g_lastWs = -2;
bool g_envTaken, g_noRead, g_back;
int g_pausedStep;
char g_fail[160];

void Go(Step s) {
    g_step = s;
    g_stepAt = NowSec();
    g_lastAction = 0;
    ds2::log().Write("online: [+%.1fs] step: %s (world state %s)", NowSec() - g_t0, kStepName[s], StateName(WorldState()));
}

void Fail(const char* why) {
    sprintf_s(g_fail, "%s", why);
    ds2::log().Write("online: [+%.1fs] FAILED in step '%s': %s (world state %s, pending %d)", NowSec() - g_t0, kStepName[g_step], why, StateName(WorldState()),
                     *reinterpret_cast<int*>(*reinterpret_cast<char**>(kWorldStatePtr) + 0x24));
    g_step = Failed;
}

bool Parse(const char* line, Request& r) {
    std::string s(line);
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
    std::string part[7];
    int n = 0;
    size_t from = 0;
    while (n < 7) {
        size_t bar = s.find('|', from);
        part[n++] = s.substr(from, bar == std::string::npos ? std::string::npos : bar - from);
        if (bar == std::string::npos) break;
        from = bar + 1;
    }
    if (part[0] == "enter") {   // enter|KEY|TAG|NICK|PORTAL|PARTY: ask the hub for the instance of KEY (the key chars the hub accepts), then join the game it names
        const std::string& k = part[1];
        bool ok = !k.empty() && k.size() <= 95;
        for (char c : k) ok = ok && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '/');
        if (!ok) return false;
        r.enter = true;
        r.key = k;
        r.tag = static_cast<uint32_t>(std::strtoul(part[2].c_str(), nullptr, 10));
        r.nick = part[3].empty() ? "Online" : part[3];
        r.portal = part[4];
        r.party = part[5];
        if (g_testAids) r.mapsum = part[6];   // test aid: a forced map checksum (hex) for the refusal proof, without a fake map file in the game folder
        return true;
    }
    if (!g_testAids && (part[0] == "setparty" || part[0] == "back")) return false;   // the measurement aids need DS2ONLINE_TEST=1
    if (part[0] == "setparty") { r.game = "setparty"; r.nick = part[1]; return true; }   // test aid (stage 2 item 3): the active party setter on its own name
    if (part[0] == "back") { r.game = "back"; return true; }   // test aid: from a multiplayer world back to the main menu and Continue
    if (part[0] != "join" || part[1].empty()) return false;
    r.game = part[1];
    r.nick = part[2].empty() ? "Online" : part[2];
    r.portal = part[3];
    r.party = part[4];
    r.stopAt = part[5].empty() || !g_testAids ? -1 : std::atoi(part[5].c_str());   // test aid: pause when this step (enum number) is reached
    return true;
}

bool TakeTrigger(Request& r) {
    char path[MAX_PATH];
    sprintf_s(path, "%s\\online.cmd", g_dir);
    if (FILE* f = fopen(path, "rb")) {
        char line[512] = {};
        size_t n = fread(line, 1, sizeof(line) - 1, f);
        fclose(f);
        line[n] = 0;
        DeleteFileA(path);
        if (Parse(line, r)) return true;
        ds2::log().Write("online: online.cmd ignored (expected 'join|GAME|NICK[|PORTAL[|PARTY]]')");
    }
    return false;
}

// The text of row `row` (column 0) of a list report window, "" when unreadable. SetSelectedElement(row) first: the accessor reads the selection.
std::string RowText(void* list, int row) {
    g_api.setSelected(list, row);
    char str[8] = {};
    g_api.selectedText(list, str, 0);
    const char* p = *reinterpret_cast<const char**>(str);
    std::string out = p ? p : "";
    reinterpret_cast<StrDtor_t>(static_cast<uintptr_t>(kStrDtor))(str);
    return out;
}

void* ListWindow(const char* window, const char* iface) {
    void* shell = g_api.shell();
    if (!shell) return nullptr;
    void* w = g_api.find(shell, window, iface, 0);
    return w ? g_api.queryList(w) : nullptr;
}

// Test aid (stage 2 item 3). GameProfile (0xbcb228) +4 = the active party's name; the setter (0x40ff70, thiscall, ret 4) stores a name there and writes the
// ini key sp_active_party or mp_active_party depending on IsMultiPlayer(). Called with the profile's own name the value does not change.
void SetPartyTest(int ws, const char* name) {
    char* prof = *reinterpret_cast<char**>(0xbcb228);
    const bool mp = g_api.isMulti();
    ds2::log().Write("online: setparty test '%s' in world state %s: IsMultiPlayer %d, profile %p", name, StateName(ws), mp ? 1 : 0, static_cast<void*>(prof));
    if (!prof) return;
    char wide[8] = {};   // a gpwstring made by the engine's own converter (0x62cb34, as DS2Multiplayer's join messages use it), destroyed by 0x4016fd
    reinterpret_cast<void*(__cdecl*)(void*, const char*)>(static_cast<uintptr_t>(0x62cb34))(wide, name);
    reinterpret_cast<void(__thiscall*)(void*, void*)>(static_cast<uintptr_t>(0x40FF70))(prof, wide);
    reinterpret_cast<void(__fastcall*)(void*)>(static_cast<uintptr_t>(0x4016fd))(wide);
    ds2::log().Write("online: setparty test done");
}

void Tick() {
    const double now = NowSec();
    const int ws = WorldState();
    if (g_step != Idle && ws != g_lastWs) {
        ds2::log().Write("online: [+%.1fs] world state %s -> %s (IsMultiPlayer %d)", now - g_t0, StateName(g_lastWs), StateName(ws), g_api.isMulti() ? 1 : 0);
    }
    g_lastWs = ws;
    if (ws == kWsMainMenu) LogBaseFingerprint();
    if (g_step != Idle && g_step != Done && g_step != Failed && g_step != Paused && now - g_stepAt > (g_step == WaitEnter ? g_enterTimeout : g_timeout) * (g_step == WaitGames ? 2 : 1)) {
        Fail(g_step == Enter ? "no hub room (needs [Online] HubServer, [Ghost] Enabled=1 and a hero standing in a hub)" : "timeout");
        return;
    }
    if (g_req.stopAt >= 0 && g_step == g_req.stopAt && g_step != Paused) {
        ds2::log().Write("online: [+%.1fs] test stop before step '%s'", now - g_t0, kStepName[g_step]);
        g_pausedStep = g_step;
        g_step = Paused;
        return;
    }
    switch (g_step) {
    case Idle: {
        if (now - g_lastPoll < 1.0) return;
        g_lastPoll = now;
        Request r;
        char env[512];
        if (!g_envTaken && ws == kWsMainMenu && GetEnvironmentVariableA("DS2ONLINE_JOIN", env, sizeof(env)) && Parse(env, r)) {
            g_envTaken = true;
            g_req = r;
        } else if (TakeTrigger(r)) {
            g_req = r;
        } else return;
        if (g_req.game == "setparty") { SetPartyTest(ws, g_req.nick.c_str()); return; }
        g_t0 = now;
        if (g_req.game == "back") {
            g_back = true;
            ds2::log().Write("online: trigger: back to the single player hub");
            if (ws == kWsMpIngame || ws == kWsMpIngameJip) Go(LeaveMp); else Fail("not in a multiplayer world");
            return;
        }
        if (g_req.enter) {
            ds2::log().Write("online: trigger: enter key '%s' group tag %u as '%s' portal '%s' party '%s'", g_req.key.c_str(), g_req.tag, g_req.nick.c_str(), g_req.portal.c_str(), g_req.party.c_str());
            Go(Enter);
            return;
        }
        ds2::log().Write("online: trigger: join game '%s' as '%s' portal '%s' party '%s'", g_req.game.c_str(), g_req.nick.c_str(), g_req.portal.c_str(), g_req.party.c_str());
        Go(Begin);
        return;
    }
    case Enter: {
        if (!online::GhostHubReady()) return;   // the hub knows us only after our first accepted room message; the step timeout reports it
        BaseInfo here;
        if (!g_base.have) {
            if (!ReadInfo(g_base)) { Fail("the engine's version information (Info) could not be read"); return; }
        } else if (ReadInfo(here)) {   // docs/mmo/instance-join.md section 9 item 5: the same values in the world as at the main menu?
            const bool same = !std::memcmp(here.exeCrc, g_base.exeCrc, 4) && !std::memcmp(here.fubi, g_base.fubi, 16) && !std::memcmp(here.content, g_base.content, 16);
            ds2::log().Write("online: fingerprint read in world state %s %s the main menu reading", StateName(ws), same ? "equals" : "DIFFERS from");
        }
        uint8_t fp[48];
        const char* how = "";
        g_forcedMapsum = g_req.mapsum;
        BuildFingerprint(g_base, g_req.key, fp, &how);
        g_enterRev = static_cast<uint16_t>(g_enterRev % 65535 + 1);
        ds2::log().Write("online: [+%.1fs] ENTER rev %u key '%s' tag %u fingerprint (map %s) %s", now - g_t0, g_enterRev, g_req.key.c_str(), g_req.tag, how, Hex(fp, 48).c_str());
        if (!online::GhostSendEnter(g_req.key.c_str(), g_req.tag, fp, g_enterRev)) { Fail("the ENTER datagram could not be sent"); return; }
        g_enterSent = now;
        g_lastEnterStatus = -1;
        Go(WaitEnter);
        return;
    }
    case WaitEnter: {
        static const char* kReason[] = {"none", "bad key or fingerprint shape", "group too big", "service has no instances", "no free slot", "instance full for the group", "key not allowed", "fingerprint mismatch (no slot serves it)"};
        static const char* kStatus[] = {"queued", "starting", "ready", "refused"};
        online::EnterInfo inf;
        if (online::GhostEnterInfo(g_enterRev, inf)) {
            if (inf.status != g_lastEnterStatus) {
                g_lastEnterStatus = inf.status;
                ds2::log().Write("online: [+%.1fs] ENTER_INFO %s (status %u, reason %u: %s) host %u.%u.%u.%u:%u game '%s' ticket valid %u s", now - g_t0, inf.status < 4 ? kStatus[inf.status] : "?", inf.status, inf.reason,
                                 inf.reason < 8 ? kReason[inf.reason] : "?", inf.ip[0], inf.ip[1], inf.ip[2], inf.ip[3], inf.port, inf.game, inf.seconds);
            }
            if (inf.status == 3) {
                char why[160];
                sprintf_s(why, "the hub refused: reason %u (%s)", inf.reason, inf.reason < 8 ? kReason[inf.reason] : "?");
                Fail(why);
                return;
            }
            if (inf.status == 2) {
                if (!inf.game[0]) { Fail("the hub said ready but named no game"); return; }
                g_req.game = inf.game;
                ds2::log().Write("online: [+%.1fs] the instance is ready: joining game '%s' with the existing join driver", now - g_t0, inf.game);
                Go(Begin);
                return;
            }
        }
        if (now - g_enterSent > 3.0) {   // queued / starting: ask again (the service answers a burst of 2, then one request per 2 s)
            g_enterSent = now;
            uint8_t fp[48];
            const char* how = "";
            BuildFingerprint(g_base, g_req.key, fp, &how);
            online::GhostSendEnter(g_req.key.c_str(), g_req.tag, fp, g_enterRev);
        }
        return;
    }
    case Begin:
        if (ws == kWsSpIngame) Go(SaveHero);
        else if (ws == kWsMainMenu) Go(ToProvider);
        else Fail("neither the main menu nor a single player world");
        return;
    case SaveHero: {
        bool ok = g_api.saveAll(g_api.gameSave());
        ds2::log().Write("online: [+%.1fs] GameSave::SaveAll -> %d", now - g_t0, ok);
        if (!ok) { Fail("the hero could not be saved"); return; }
        Go(LeaveSp);
        return;
    }
    case LeaveSp: {
        // What the Exit confirmation's Yes does in single player: un-pause, then request ws_game_ended; the exe goes on to the main menu by itself.
        void* ui = *reinterpret_cast<void**>(kUiGamePtr);
        if (!ui) { Fail("no UIGame"); return; }
        reinterpret_cast<Fast0_t>(static_cast<uintptr_t>(kExitYes))(ui);
        Go(WaitMenu);
        return;
    }
    case WaitMenu:
        if (ws == kWsMainMenu) {
            if (!g_lastAction) g_lastAction = now;
            if (now - g_lastAction > 2.0) Go(g_back ? ToContinue : ToProvider);   // let the menu build itself
        }
        return;
    case LeaveMp: {
        // The Exit confirmation's Yes in multiplayer: a client asks the server to end the game for it (Victory::RSRequestGameEnd), state ws_game_ended.
        void* ui = *reinterpret_cast<void**>(kUiGamePtr);
        if (!ui) { Fail("no UIGame"); return; }
        reinterpret_cast<Fast0_t>(static_cast<uintptr_t>(kExitYes))(ui);
        Go(WaitEnded);
        return;
    }
    case WaitEnded:
        if (ws == kWsGameEnded) {
            if (!g_lastAction) g_lastAction = now;
            if (now - g_lastAction > 3.0) {   // the summary page needs its EXIT (button end_game_close of end_game_summary)
                g_lastAction = now;
                bool ok = g_api.sendMsg(g_api.shell(), kMsgButtonPress, "end_game_close", "end_game_summary");
                ds2::log().Write("online: [+%.1fs] summary Exit button -> %d", now - g_t0, ok);
            }
        } else if (ws == kWsMainMenu) Go(WaitMenu);
        return;
    case ToContinue: {
        if (!g_api.hasContinue(g_api.frontend())) { Fail("the main menu has no Continue"); return; }
        g_api.toContinue(g_api.frontend());
        Go(WaitSp);
        return;
    }
    case WaitSp:
        if (ws == kWsSpIngame) { ds2::log().Write("online: [+%.1fs] DONE: back in the single player world", now - g_t0); g_step = Done; }
        return;
    case ToProvider: {
        if (ws != kWsMainMenu) { Fail("not at the main menu"); return; }
        if (!g_lastAction) g_lastAction = now;
        if (now - g_lastAction < 1.0) return;
        g_api.toMP(g_api.frontend());
        Go(WaitProvider);
        return;
    }
    case WaitProvider:
        if (ws == kWsProvider) {
            if (!g_lastAction) g_lastAction = now;
            if (now - g_lastAction > 1.0) Go(Connect);
        }
        return;
    case Connect: {
        // The Internet button: provider mode 2 (UIMultiplayer+0x34), then the nickname dialog's OK = UIGamespy::ConnectPeerWithProfile(nick, 0).
        char* mp = static_cast<char*>(g_api.multiplayer());
        if (!mp) { Fail("no UIMultiplayer"); return; }
        *reinterpret_cast<int*>(mp + kUiMultiplayerModeOff) = 2;
        g_api.connectPeer(g_api.gamespy(), g_req.nick.c_str(), 0);
        Go(WaitLobby);
        return;
    }
    case WaitLobby:
        if (ws == kWsInternet) { g_lobbyAt = now; Go(Portal); }
        return;
    case Portal: {
        if (now - g_lastAction < 0.5) return;
        g_lastAction = now;
        if (now - g_lobbyAt < 2.0) return;   // the lobby builds its lists after the state change
        void* groups = ListWindow("listreport_grouplist", "lobby_gamelist_groups");
        if (!groups) return;
        const int n = g_api.numElements(groups);
        if (n <= 0) return;
        int pick = 0;
        std::string names;
        for (int i = 0; i < (g_noRead ? 0 : n); ++i) {
            std::string t = RowText(groups, i);
            names += (i ? ", " : "") + t;
            if (!g_req.portal.empty() && _stricmp(t.c_str(), g_req.portal.c_str()) == 0) pick = i;
        }
        ds2::log().Write("online: [+%.1fs] portals (%d): %s -> row %d", now - g_t0, n, names.c_str(), pick);
        g_api.setSelected(groups, pick);
        reinterpret_cast<void(__thiscall*)(void*, void*)>(static_cast<uintptr_t>(kPortalJoin))(g_api.gamespy(), nullptr);   // a notify handler: thiscall, one stack argument (the message, unused), ret 4
        g_lastListing = 0;
        Go(WaitGames);
        return;
    }
    case WaitGames: {
        if (now - g_lastAction < 2.0) return;
        g_lastAction = now;
        if (now - g_lastListing > 6.0) { g_lastListing = now; g_api.startListing(g_api.gamespy()); }
        void* games = ListWindow("listreport_gamelist", "lobby_gamelist_games");
        if (!games) return;
        const int n = g_api.numElements(games);
        for (int i = 0; i < n; ++i) {
            if (_stricmp(RowText(games, i).c_str(), g_req.game.c_str()) != 0) continue;
            const int tag = g_api.selectedTag(games);
            ds2::log().Write("online: [+%.1fs] game '%s' is row %d of %d, tag %d: JoinGame", now - g_t0, g_req.game.c_str(), i, n, tag);
            g_api.joinGame(g_api.gamespy(), tag);
            Go(WaitStaging);
            return;
        }
        return;
    }
    case WaitStaging:
        if (ws == kWsStagingClient) { g_lastAction = 0; Go(PressJoin); }
        return;
    case PressJoin:
        if (ws == kWsMpIngame || ws == kWsMpIngameJip) {
            ds2::log().Write("online: [+%.1fs] DONE: in the multiplayer world (%s)", now - g_t0, StateName(ws));
            g_step = Done;
            return;
        }
        if (ws == kWsStagingClient && now - g_lastAction > 4.0) {   // like the harness: the Join Game button every 4 s until the host's world takes us in
            g_lastAction = now;
            bool ok = g_api.sendMsg(g_api.shell(), kMsgButtonPress, "staging_area_button_join_game", "staging_area");
            ds2::log().Write("online: [+%.1fs] Join Game button -> %d", now - g_t0, ok);
        }
        return;
    case Paused: {   // test aid: online.cmd = "resume[ noread]" continues at the paused step
        if (now - g_lastPoll < 1.0) return;
        g_lastPoll = now;
        char path[MAX_PATH];
        sprintf_s(path, "%s\\online.cmd", g_dir);
        if (FILE* f = fopen(path, "rb")) {
            char line[64] = {};
            fread(line, 1, sizeof(line) - 1, f);
            fclose(f);
            DeleteFileA(path);
            if (std::strncmp(line, "setparty", 8) == 0) { std::string n(line + 8); while (!n.empty() && (n[0] == ' ' || n[0] == '|')) n.erase(0, 1); SetPartyTest(ws, n.c_str()); return; }
            g_noRead = std::strstr(line, "noread") != nullptr;
            if (std::strncmp(line, "resume", 6) == 0) { g_req.stopAt = -1; ds2::log().Write("online: resume%s", g_noRead ? " (noread)" : ""); Go(static_cast<Step>(g_pausedStep)); }
        }
        return;
    }
    case Done:
    case Failed: {   // a new trigger starts a new run (the file is taken by the Idle step)
        if (now - g_lastPoll < 1.0) return;
        g_lastPoll = now;
        char path[MAX_PATH];
        sprintf_s(path, "%s\\online.cmd", g_dir);
        if (ds2::FileExists(path)) g_step = Idle;
        return;
    }
    }
}

void FrameCallback(IDirect3DDevice9*) { Tick(); }

bool Resolve() {
    int missing = 0;
    auto get = [&](auto& dst, const char* name) {
        dst = reinterpret_cast<std::remove_reference_t<decltype(dst)>>(GetProcAddress(GetModuleHandleA(nullptr), name));
        if (!dst) { ++missing; ds2::log().Write("online: export missing: %s", name); }
    };
    get(g_api.frontend, "?FUBI_GetClassSingleton@UIFrontend@@CAPAV1@XZ");
    get(g_api.gamespy, "?FUBI_GetClassSingleton@UIGamespy@@CAPAV1@XZ");
    get(g_api.multiplayer, "?FUBI_GetClassSingleton@UIMultiplayer@@CAPAV1@XZ");
    get(g_api.shell, "?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ");
    get(g_api.gameSave, "?FUBI_GetClassSingleton@GameSave@@CAPAV1@XZ");
    get(g_api.toContinue, "?TransitionToContinue@UIFrontend@@QAEXXZ");
    get(g_api.hasContinue, "?HasPartyContinue@UIFrontend@@QAE_NXZ");
    get(g_api.toMP, "?TransitionToMP@UIFrontend@@QAEXXZ");
    get(g_api.startListing, "?StartListingGames@UIGamespy@@QAEXXZ");
    get(g_api.connectPeer, "?ConnectPeerWithProfile@UIGamespy@@QAEXPBDH@Z");
    get(g_api.joinGame, "?JoinGame@UIGamespy@@QAEXH@Z");
    get(g_api.setSelected, "?SetSelectedElement@UIListReport@@QAEXH@Z");
    get(g_api.saveAll, "?SaveAll@GameSave@@QAE_NXZ");
    get(g_api.find, "?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0W4eUIWindowExistanceState@@@Z");
    get(g_api.sendMsg, "?SendUIMessage@UIShell@@QAE_NW4eUIMessage@@PBD1@Z");
    get(g_api.queryList, "?QueryDerivedListReport@@YAPAVUIListReport@@PAVUIWindow@@@Z");
    get(g_api.numElements, "?FUBI_RENAME_GetNumElements@UIListReport@@AAEHXZ");
    get(g_api.selectedTag, "?FUBI_RENAME_GetSelectedElementTag@UIListReport@@AAEHXZ");
    get(g_api.selectedText, "?FUBI_RENAME_GetSelectedElementText@UIListReport@@AAE?AV?$gpbstring@D@@H@Z");
    get(g_api.isMulti, "?IsMultiPlayer@@YA_NXZ");
    return missing == 0;
}

bool CheckSites() {
    bool ok = true;
    for (const Site& s : kSites) {
        if (std::memcmp(reinterpret_cast<const void*>(static_cast<uintptr_t>(s.va)), s.head, sizeof(s.head)) != 0) {
            ds2::log().Write("SKIP online: %s @%08X: unexpected bytes (different exe build?)", s.what, s.va);
            ok = false;
        }
    }
    return ok;
}

// The join driver: exports resolved, sites byte-checked, the per-frame callback registered. Logs why and returns when it cannot be installed;
// the other parts of the plugin do not depend on it.
void InstallJoinDriver(HMODULE self, const ds2::Ini& ini) {
    g_timeout = ini.Int("Instances", "StepTimeout", 60);
    g_enterTimeout = ini.Int("Instances", "EnterTimeout", 900);
    ini.String("Instances", "FingerprintMap", "ds2_world", g_fpMap, sizeof(g_fpMap));
    g_testAids = GetEnvironmentVariableA("DS2ONLINE_TEST", nullptr, 0) > 0;
    GetModuleFileNameA(self, g_dir, MAX_PATH);
    if (char* s = std::strrchr(g_dir, '\\')) *s = 0;
    if (!Resolve()) { ds2::log().Write("online: exports missing - join driver not installed"); return; }
    if (!CheckSites()) { ds2::log().Write("online: unexpected exe - join driver not installed"); return; }
    if (!GetModuleHandleA("DS2Multiplayer.asi")) ds2::log().Write("online: DS2Multiplayer.asi is not loaded: the transport (server redirect, DirectPlay shim) will be the game's own");
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Online");
    if (!hub) { ds2::log().Write("online: no d3d hub - join driver not installed"); return; }
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Online";
    cb.priority = 400;
    cb.Frame = FrameCallback;
    const DWORD have = hub->Register(&cb);
    if (!(have & ds2::d3dhub::kHavePresent)) { ds2::log().Write("online: the per-frame hook is not available"); return; }
    ds2::log().Write("online: join driver on; trigger %s\\online.cmd or DS2ONLINE_JOIN; step timeout %d s", g_dir, g_timeout);
}

// ---- the switch --------------------------------------------------------------------------------------------------------------------
HMODULE g_self;
ds2::Plugin g_plugin;
char g_ownIni[MAX_PATH];     // DS2Online.ini beside the plugin
bool g_mmoTried, g_mmoIn;    // the MMO's hooks went in once in this process; and all of them did

// The DS2MMO download cannot bring a DS2Revival.ini (that is the player's own file), so its DS2Online.ini says [Online] Enabled=1. That is carried over once: Mmo=1 in
// DS2Revival.ini, and the line here goes back to 0. From then on there is one switch, and Options > Revival shows the truth.
bool CarryOver() {
    const char* file = std::strrchr(g_plugin.ini, '\\');
    std::string bytes;
    ds2::settings::Doc doc;
    ds2::settings::Lock lock(g_plugin.ini);
    if (!file || _stricmp(file + 1, ds2::kSharedIni) != 0 || !lock.held() || !ds2::settings::ReadAll(g_plugin.ini, bytes) || !ds2::settings::Parse(bytes, doc)) return false;
    ds2::settings::SetValue(doc, "Multiplayer", "Mmo", "1");
    return ds2::settings::WriteFileAtomic(g_plugin.ini, ds2::settings::Serialize(doc), true) && WritePrivateProfileStringA("Online", "Enabled", "0", g_ownIni);
}

// Hooks of the MMO, at the start or later from the settings page. Both plugins of the way to the server have to be on: the sign-in is DS2Multiplayer's. At the start it may not be
// loaded yet (the loader takes the files in the order of the disk, which is not the alphabet everywhere), so its file counts, too.
bool InstallMmo() {
    if (g_mmoTried) return g_mmoIn;
    char other[MAX_PATH];
    ds2::SiblingPath(g_self, "", other, sizeof(other));
    if (char* slash = std::strrchr(other, '\\')) strcpy_s(slash + 1, other + sizeof(other) - slash - 1, "DS2Multiplayer.asi");
    if ((!GetModuleHandleA("DS2Multiplayer.asi") && GetFileAttributesA(other) == INVALID_FILE_ATTRIBUTES) || !ds2::SwitchedOn("DS2Multiplayer", g_plugin)) {
        ds2::log().Write("mmo: DS2Multiplayer is not on, and the way to the server is its work - off");
        return false;
    }
    g_mmoTried = true;
    ds2::Ini own(g_ownIni);
    ds2::live::InstallNow([&] {
        online::InstallGhost(g_self, own);
        g_mmoIn = mmo::Install(g_self, own, g_plugin.ini);
    });
    return g_mmoIn;
}

}  // namespace

// Options > Revival > Multiplayer. On: the hooks go in now, if they are not in, and the button is there the next time the Multiplayer page opens. Off: the button goes; what
// is hooked leads to the game's own code outside of the MMO, and a player who is in the MMO right now stays until they leave.
#pragma comment(linker, "/EXPORT:DS2ApplyLiveSetting=_DS2ApplyLiveSetting@12")
extern "C" int __stdcall DS2ApplyLiveSetting(const char* section, const char* key, const char* value) {
    if (_stricmp(section, "Multiplayer") != 0 || _stricmp(key, "Mmo") != 0) return 0;
    if (ds2::ExeKind() == ds2::Exe::Unknown) return 2;
    const bool on = std::atoi(value) != 0;
    ds2::live::Running() = true;
    const bool ok = !on || InstallMmo();
    mmo::Offer(on && ok);
    ds2::log().Write("live: [Multiplayer] Mmo=%s -> %s", value, ok ? on ? "on" : "off" : "could not be switched on");
    return ok ? 1 : -1;
}

// For the other plugins: 1 = this player is in the MMO. To the game it is a single player game, so what is for single player only has to ask this, too (the hero editor).
#pragma comment(linker, "/EXPORT:DS2InMmo=_DS2InMmo@0")
extern "C" int __stdcall DS2InMmo() { return mmo::Inside(); }

BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    if (!ds2::StartPlugin(self, "DS2Online", g_plugin)) return TRUE;
    ds2::SummaryAtExit summary;
    g_self = self;
    ds2::SiblingPath(self, ".ini", g_ownIni, sizeof(g_ownIni));
    ds2::Ini ini(g_ownIni);
    const bool asked = ini.Bool("Online", "Enabled", false);
    if (asked) ds2::log().Write("mmo: switched on by DS2Online.ini; %s", CarryOver() ? "from now on [Multiplayer] Mmo in DS2Revival.ini is the switch" : "DS2Revival.ini could not be written, so it is asked again at the next start");
    const ds2::Ini revival(g_plugin.ini);
    if (!asked && !revival.Bool("Multiplayer", "Mmo", true)) { ds2::log().Write("mmo: off ([Multiplayer] Mmo=0): nothing installed"); return TRUE; }
    if (ds2::ExeKind() == ds2::Exe::BrokenWorld) { mmo::Offer(InstallMmo()); return TRUE; }     // the MMO only: hosts of our own and their messages are the base game's
    online::InstallFubi(self, ini);   // first: the registration has to be armed before the exe's FuBi start-up scan
    online::InstallDedicated(ini);
    if (ini.Bool("Dedicated", "Enabled", false)) ds2::log().Write("ghost: not installed on a dedicated host ([Dedicated] Enabled=1)");
    else mmo::Offer(InstallMmo());
    if (!ini.Bool("Instances", "Enabled", false)) return TRUE;   // co-op instances on dedicated hosts: a later way to fight together (docs/mmo/design.md)
    InstallJoinDriver(self, ini);
    online::InstallRealm();   // realm.cpp, after the join driver: its start-up byte check of 0x4d6860 must see the unpatched head before the test-aid trace detours it
    return TRUE;
}
