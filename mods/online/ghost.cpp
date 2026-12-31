// Ghost players of the MMO (docs/mmo/design.md): the other people of the world as local "ghost" game objects.
//
// Every other person is a GHOST on each client: an ordinary local object cloned from the sender's hero template (GoDb::SCloneGo), dressed
// like the sender (custom head, skin texture, weapon / shield / armor items) and moved from network updates. No Player slot, no frustum
// of its own. Each client plays its own single player world; only appearance and movement are shared. Wire format: docs/mmo/ghost-protocol.md.
//
//   * the timer (10 ms WM_TIMER on the game window, about 60 Hz) reads the local hero, sends STATE messages (default 10 Hz) and APPEAR
//     messages (on change and every 5 s), receives the others', spawns and dresses ghosts (at most one expensive step per kOpGapMs);
//   * the hub sends the others' places in batches, the ones near by at the full rate and the others less often; once a second this side says
//     who is near and whose look is missing (Want);
//   * a per-frame callback (the Present hook of mods/common/d3dhub.h, same thread) interpolates every ghost at the frame rate: position
//     between the buffered updates (render time = now - Ghost::lag, at least LagMs and more for a ghost that is updated less often), the
//     heading from the movement direction, the walk chore while it moves and the idle chore when it stops;
//   * Record=1 appends every STATE this client sends to ghost_track.bin; Replay=file + Clones=N makes N replay ghosts that play the track
//     from evenly spaced starting points (scale test); ghost.cmd (polled once a second): clones N, replay FILE, lag MS, stat, clear.
// Only calls the exe's own exported (FuBi) functions, resolved by decorated name, plus the Steam v2.3 internal SiegeEngine::GetNode (0x6ab770)
// to test that a node is loaded, and one field read (GoInventory + 0xec, the custom head string).
#define _CRT_SECURE_NO_WARNINGS
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include "online.h"
#include "engine.h"
#include "ghost.h"
#include "bridge.h"
#include "world.h"
#include "standins.h"
#include <winsock2.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace {

template <class T> T Export(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }

// ---- wire format (docs/mmo/ghost-protocol.md) ------------------------------------------------------------------------------------
#pragma pack(push, 1)
struct Hdr {
    uint16_t magic;   // 0x4847 "GH"
    uint8_t type;     // kHello and so on
    uint8_t ver;      // kVer, or kOldVer with an older hub; the hub's own messages carry the version that brought their form
    uint32_t id;      // sender
};
struct StateMsg {
    Hdr h;
    uint16_t seq;
    uint8_t chore;    // nema chore of the sender's hero, at most kChoreLast (the service takes more for a broken message)
    uint8_t flags;    // bit 0 clear: on a lift or bridge that is moving (bridge.cpp), the place is seen from its landing; bit 1 teleported, bits 2-4 the animation's variant, bits 5-7 a counter that changes with every animation that starts
    uint32_t node[2]; // SiegePos node guid (8 bytes at +0x10 of the engine's SiegePos)
    float x, y, z;    // node-local position
    uint16_t heading; // atan2(fx, fz) mapped to 0..65535
};
struct Place {        // one player in a batch of the hub (version 3): what StateMsg has, with an age instead of a counter
    uint32_t id;
    uint8_t age;      // in steps of kAgeMs since it reached the hub; kRested: that player stood still at the place before until just before this one
    uint8_t look;     // the number of that player's look (AppearMsg::rev as the hub writes it); 0: the hub has none
    uint8_t chore, flags;
    uint32_t node[2];
    float x, y, z;
    uint16_t heading;
};
struct PlacesMsg {
    Hdr h;
    uint16_t count;   // of these datagrams
    Place at[1];      // as many as the datagram is long
};
struct WantMsg {      // what this client wants of the hub: who is near, nearest first, then whose look is missing
    Hdr h;
    uint8_t close, looks;
    uint32_t id[48];
};
constexpr int kEditionAt = 23;   // the last byte of the name field, behind the zero: 1 = that player has Broken World (written by the hub)
constexpr int kSlots = 6;   // equipment slots 0..5 (shield, weapon, boots, body, head/hands: the visible ones)
struct AppearMsg {
    Hdr h;
    uint16_t rev;
    char name[24];
    char tmpl[48];
    char head[48];
    char skin[96];     // aspect texture 0 of the hero
    char equip[kSlots][48];
};
// Hub mode only (docs/mmo/world-service.md): where this client is, so the world service can pick the ghosts to send. Version 2 stays: an
// older relay drops the unknown type.
struct RoomMsg {
    Hdr h;
    uint16_t rev;
    char map[48];     // WorldMap::GetMapName, characters outside [A-Za-z0-9_-] replaced by '_'
    char area[48];    // WorldMap::GetRegionNameForNode of the hero's node, same rule
};
struct RoomAck {      // the service's answer to a room message: the layer this client got and how many are in it
    Hdr h;
    uint16_t layer, players;
};
#pragma pack(pop)
// Instance entry (messages 8 / 9): ENTER carries the instance key, a group tag and the 48-byte compatibility fingerprint; the answer says whether the instance is ready.
#pragma pack(push, 1)
struct EnterMsg {
    Hdr h;
    uint16_t rev;
    char key[96];
    uint32_t tag;
    uint8_t fp[48];
};
struct InfoMsg {
    Hdr h;
    uint16_t rev;
    uint8_t status, reason;
    uint16_t port;
    uint8_t ip[4];
    char game[32];
    uint8_t token[16];
    uint16_t seconds;
};
#pragma pack(pop)
static_assert(sizeof(StateMsg) == 34, "state size");
static_assert(sizeof(EnterMsg) == 158 && sizeof(InfoMsg) == 68, "enter sizes");
static_assert(sizeof(RoomMsg) == 106 && sizeof(RoomAck) == 12, "room sizes");
static_assert(sizeof(Place) == 30 && offsetof(PlacesMsg, at) == 10 && offsetof(WantMsg, id) == 10, "batch sizes");
constexpr uint8_t kRested = 128;
constexpr double kAgeMs = 4, kFarMs = 400;                 // hub.py: AGE_MS; how often it sends somebody who is not near
constexpr int kCloseMost = 32, kLooksMost = 16;            // hub.py: NEAR_MOST, LOOKS_MOST
constexpr float kCloseRange = 40;                          // metres; what lies farther away is hardly on the screen
constexpr uint16_t kMagic = 0x4847;
#pragma pack(push, 1)
struct AuthMsg {          // docs/mmo/world-protocol.md, "UDP: HELLO_AUTH"
    Hdr h;
    uint32_t session, counter;
    uint8_t proof[16];
};
#pragma pack(pop)
static_assert(sizeof(AuthMsg) == 32, "auth size");
constexpr uint8_t kHello = 1, kState = 2, kAppear = 3, kBye = 4, kRoom = 5, kRoomAck = 6, kAuth = 7, kEnter = 8, kEnterInfo = 9, kPlaces = 10, kWant = 11, kVer = 3, kOldVer = 2;
online::EnterInfo g_enterInfo;
bool g_haveEnterInfo = false;

// ---- engine calls ---------------------------------------------------------------------------------------------------------------
using Singleton = void* (__cdecl*)();
using Obj0 = void* (__thiscall*)(void*);
using CObj0 = const void* (__thiscall*)(void*);
using GoOf = void* (__thiscall*)(const void*);

Singleton g_server, g_goDb, g_mcp, g_uiGame, g_worldMap;
const void* (__thiscall* g_mapName)(void*);                                    // WorldMap::GetMapName() const -> gpbstring const&
const void* (__thiscall* g_regionName)(void*, const void*);                    // WorldMap::GetRegionNameForNode(database_guid const&) const
Obj0 g_screenHero, g_getPlacement, g_getMind, g_getAspect, g_getInventory, g_getCommon;
CObj0 g_getPosition, g_getOrientation, g_getGoid, g_getPlayerId;
const char* (__thiscall* g_templateName)(void*);
GoOf g_goOf;
void* (__thiscall* g_aspectPtr)(void*);
int(__thiscall* g_curChore)(void*);
int(__thiscall* g_curSubAnim)(void*);                                          // which of the chore's variants plays
unsigned long(__thiscall* g_curReqBlock)(void*);                               // changes with every animation that is started
void(__thiscall* g_setInvincible)(void*, bool);
void(__thiscall* g_setSelectable)(void*, bool);
void(__thiscall* g_cloneInit)(void*);
void(__thiscall* g_cloneInitTemplate)(void*, const char*);
void(__thiscall* g_cloneInitTemplatePlayer)(void*, const char*, const void*);
void(__thiscall* g_cloneStartPos)(void*, const void*);
void(__thiscall* g_cloneStartOrient)(void*, const void*);
using CloneBool = void(__thiscall*)(void*, bool);
CloneBool g_cloneForcePos, g_cloneNoFx, g_cloneClientOk;
const void* (__thiscall* g_sCloneGo)(void*, const void*);
const void* (__thiscall* g_findCloneSource)(void*, const char*);
void(__thiscall* g_markDelete)(void*, const void*);                             // with all it wears and carries: the object alone would drop them as loot
void(__thiscall* g_setMayAttack)(void*, bool);
void(__thiscall* g_setMayBeAttacked)(void*, bool);
int(__thiscall* g_makeRequestChore)(void*, const void*, int, int, unsigned, unsigned);
int(__thiscall* g_makeRequestPos)(void*, const void*, int, const void*, int);
const char* (__cdecl* g_requestName)(int);
const void* (__thiscall* g_teleport)(void*, const void*, const void*, bool);   // UIGame::RSTeleportGameObject
void*(__thiscall* g_getEquipped)(void*, int);                                  // GoInventory::GetEquipped(eEquipSlot)
bool(__thiscall* g_autoGet)(void*, const void*, int);                          // GoInventory::SAutoGet(Goid, origin)
void*(__thiscall* g_rsEquip)(void*, int, const void*, int);                    // GoInventory::RSEquip(slot, Goid, origin)
void*(__thiscall* g_rsUnequip)(void*, int, int);
void(__thiscall* g_setCustomHead)(void*, const void*);                         // GoInventory::SSetCustomHead(gpbstring)
void(__thiscall* g_setSkin)(void*, int, const char*);                          // GoAspect::SSetDynamicTexture(part, names)
void*(__thiscall* g_getNode)(void*, const void*) = nullptr;                    // SiegeEngine::GetNode, Steam v2.3 only (0x6ab770)
void** g_engineSlot = nullptr;                                                 // the SiegeEngine pointer (0xbcb288)
int g_plPlayAnim = -1, g_plFace = -1;
constexpr int kAoReflex = 2, kChoreWalk = 4, kChoreAttack = 7, kChoreMagic = 8, kChoreIdle = 9, kChoreLast = 14;

struct Cfg {
    uint32_t id = 0;
    int port = 47900;
    int sendMs = 100;
    int lagMs = 150;          // render time = now - lag: this, or what the gaps between a ghost's updates need (Ghost::need)
    int spawnDelayMs = 1500;  // wait for the APPEAR message of a new sender this long, then use the default look
    bool owner = true;        // the ghost belongs to the local human player (else the computer player)
    bool record = false;
    bool frameDrive = true;   // per-frame interpolation through the Present hook
    char replay[MAX_PATH] = {};
    char name[24] = {};
    int clones = 0;
    // hub mode (DS2Online.ini [Online] HubServer / HubPort, EXPERIMENTAL, empty = off = the loopback relay as before)
    char hubHost[128] = {};
    int hubPort = 47900;
} g_cfg;

// Milliseconds since the first call. Whole ticks are subtracted first: milliseconds since boot lose their fraction after days of uptime.
double Now() {
    static const LONGLONG t0 = eng::Ticks();
    return eng::SecondsSince(t0) * 1000.0;
}

bool g_run = false;           // in the world of the MMO, or [Ghost] Always=1
bool g_always = false;

// ---- state ----------------------------------------------------------------------------------------------------------------------
struct Snap { double t = 0; uint32_t node[2] = {}; float x = 0, y = 0, z = 0, heading = 0; uint8_t chore = 0, flags = 1; bool crossing = false; };
struct Ghost {
    uint32_t id = 0;
    const void* goid = nullptr;
    void* go = nullptr;
    std::deque<Snap> q;
    AppearMsg ap{};
    bool haveAp = false;
    int appliedRev = -1, dressPhase = 0;
    double lastRx = 0, firstRx = 0, lastChoreReq = -1e9, lastFaceReq = -1e9;
    bool close = false;       // one of those we asked the hub for at the full rate
    bool needFar = false;     // need is that of one who is not
    double needNew = 0, needSince = 0;
    uint8_t look = 0, haveLook = 0;                                                // number of its look, by the last batch and of the one that is here
    double lookSince = 0;     // since when they differ
    double need = 0, lag = 0, lastAnim = 0;                                        // how old its newest update gets before the next one comes; how far behind it is drawn
    bool replay = false;
    size_t replayIdx = 0;
    double replayT = 0;
    // render state
    uint8_t pos[0x28] = {};   // scratch SiegePos (hero's bytes + our fields; the engine cache words are refreshed by the node test)
    uint32_t posNode[2] = {};
    bool posValid = false;
    float px = 1e9f, py = 0, pz = 0, heading = 0, appliedHeading = 1e9f, speed = 0;
    bool moving = false;
    double stillSince = 0;
    int appliedChore = -1;
    int swing = -1;           // counter of the animation played last
    bool named = false;
    bool otherGame = false;                                                        // that player has the other edition
};

SOCKET g_sock = INVALID_SOCKET;
sockaddr_in g_relay{};
std::map<uint32_t, Ghost> g_ghosts;
std::vector<StateMsg> g_track;
HWND g_window = nullptr;
WNDPROC g_previous = nullptr;
constexpr UINT_PTR kTimer = 0xD53F;
char g_dir[MAX_PATH];
double g_lastSend = -1e9, g_lastCmd = -1e9, g_lastStat = 0, g_lastOp = -1e9, g_lastApRead = -1e9, g_lastApSend = -1e9, g_frameSeen = -1e9;
uint16_t g_seq = 0;
// hub mode state (room names, answers of the service)
char g_roomMap[48] = {}, g_roomArea[48] = {};
bool g_hubAddrOk = false;       // the server address is known (an IP literal at start, a name after the first tick's lookup)
double g_lastRoomRead = -1e9, g_lastRoomSend = -1e9, g_lastAuth = -1e9;
uint32_t g_authCount = 0;
uint16_t g_roomRev = 0, g_layer = 0, g_roomPlayers = 0;
bool g_roomKnown = false;
uint8_t g_ver = 0;              // the version the hub answered in; 0: not yet
int g_asked = 0;                // rooms asked for without an answer
double g_lastAck = -1e9, g_lastWant = -1e9;
bool g_failed = false, g_setupDone = false;
FILE* g_trackOut = nullptr;
DWORD g_timerThread = 0, g_frameThread = 0;
AppearMsg g_own{};            // our own appearance as last read
bool g_haveOwn = false;
uint16_t g_ownRev = 0;
constexpr double kOpGapMs = 33.0;   // at most one expensive step (clone / equip / head) per this interval

// statistics
long g_ticks = 0, g_frames = 0, g_rx = 0, g_tx = 0, g_created = 0, g_createFail = 0, g_noNode = 0, g_choreReq = 0, g_faceReq = 0, g_badPkt = 0, g_ops = 0;
double g_tickUs = 0, g_frameUs = 0, g_opMaxMs = 0, g_rate0 = 0;
// what the viewer would see: per-frame step of the first live ghost while it is commanded to move
long g_fMoving = 0, g_fMoved = 0, g_fIdle = 0, g_fIdleMoved = 0;
double g_fSum = 0, g_fSq = 0, g_fMax = 0;
// of all live ghosts, [0] those near by, [1] the others: frames of one that moves, how many of them had no newer update to move to, and the sum of the lag
long g_gMoving[2] = {}, g_gDry[2] = {};
double g_gLag[2] = {};
int g_stage = 0;

bool Valid(const void* p, size_t n = 0x70) { return p && !IsBadReadPtr(p, n); }
float F(const uint8_t* p, int off) { float v; std::memcpy(&v, p + off, 4); return v; }
uint32_t U(const uint8_t* p, int off) { uint32_t v; std::memcpy(&v, p + off, 4); return v; }
void SetF(uint8_t* p, int off, float v) { std::memcpy(p + off, &v, 4); }
void SetU(uint8_t* p, int off, uint32_t v) { std::memcpy(p + off, &v, 4); }

uint8_t g_heroPos[0x28] = {};   // the local hero's SiegePos as the engine holds it
bool g_heroPosOk = false;
uint32_t g_heroGuid = 0;

// ---- node validation ------------------------------------------------------------------------------------------------------------
// SiegeEngine::GetNode(guid*) (0x6ab770, Steam v2.3) looks the node up through the guid's own cache words: the guid object is 0x18 bytes, the
// 8 guid bytes at SiegePos+0x10 followed by two words that stamp the cache generation (+0x18, +0x1c) and a cached node pointer (+0x20). A guid whose
// stamp equals the engine's current one is answered from the cached pointer WITHOUT a lookup. The spike copied the local hero's bytes and replaced only
// the 8 guid bytes, so the cache words still described the HERO's node: GetNode then answered "loaded" for any guid (and a stale pointer when the
// stamp matched an older table state: the "wild pointer"). We now give every guid we test a stamp that can never match (all ones) and a null
// cache, so the engine does the real lookup and fills the cache for this process; the node object it returns is also range-checked before use.
bool SafeGetNode(void* engine, const void* guid, void** out) {
    __try { *out = g_getNode(engine, guid); return true; }
    __except (eng::Filter(GetExceptionInformation())) { *out = nullptr; return false; }
}

bool NodeLoaded(uint8_t* pos) {   // pos: our scratch SiegePos; its cache words are reset and refilled
    uint32_t guid = U(pos, 0x10);
    if (!guid) return false;
    if (guid == g_heroGuid && U(pos, 0x14) == U(g_heroPos, 0x14)) { std::memcpy(pos + 0x18, g_heroPos + 0x18, 0x10); return true; }   // the hero's node is loaded: its own cache is valid
    if (!g_getNode || !g_engineSlot) return false;
    void* engine = *g_engineSlot;
    if (!Valid(engine, 0x30)) return false;
    SetU(pos, 0x18, 0xFFFFFFFFu); SetU(pos, 0x1c, 0xFFFFFFFFu); SetU(pos, 0x20, 0); SetU(pos, 0x24, 0);
    void* node = nullptr;
    if (!SafeGetNode(engine, pos + 0x10, &node) || !node) return false;
    if (reinterpret_cast<uintptr_t>(node) < 0x10000 || IsBadReadPtr(node, 0x160)) return false;
    return true;
}

void* GoFromId(const void* goid) { return goid && g_goOf ? g_goOf(goid) : nullptr; }
// The ghosts belong to the single player world (the hub): outside it (menus, loading screens, a multiplayer instance) there is no local hero for this
// code, so it neither reads nor sends engine state there. ws_sp_ingame = 29 (WorldState at 0xbcb21c, +0x1c). Found 2026-11-04: with the hub on, a client
// that came back from an instance died while the single player save loaded; the ghost code touched engine objects during the transition.
void* LocalHero() {
    void* const* wsSlot = &eng::Slot<void*>(0xbcb21c);
    const char* ws = static_cast<const char*>(*wsSlot);
    if (!g_run || !ws || *reinterpret_cast<const int*>(ws + 0x1c) != 29) return nullptr;
    void* s = g_server ? g_server() : nullptr;
    void* h = s && g_screenHero ? g_screenHero(s) : nullptr;
    return Valid(h) ? h : nullptr;
}

// ---- strings the engine wants as gpbstring<char> --------------------------------------------------------------------------------
// A gpbstring is a pointer to the characters; three words before them: length (with the NUL), capacity, reference count (measured on a live hero's
// custom head). A copy of ours gets the count raised and a copy released lowers it; ours starts so high that the engine never frees it.
struct FakeStr { uint32_t hdr[4]; char text[96]; };
std::map<std::string, FakeStr*> g_fake;
const void* GpbString(const char* s) {
    static std::map<std::string, void*> objs;
    auto it = objs.find(s);
    if (it != objs.end()) return it->second;
    FakeStr* f = static_cast<FakeStr*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(FakeStr)));
    size_t n = std::min<size_t>(std::strlen(s), 90);
    std::memcpy(f->text, s, n);
    f->hdr[0] = 0x60; f->hdr[1] = static_cast<uint32_t>(n + 1); f->hdr[2] = static_cast<uint32_t>(n + 1); f->hdr[3] = 0x3fffffff;
    void** obj = static_cast<void**>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 16));
    obj[0] = f->text;
    objs[s] = obj;
    return obj;
}

// ---- reading the local hero -----------------------------------------------------------------------------------------------------
struct HeroState { uint8_t pos[0x28]; float quat[4]; int chore = 0, sub = 0; unsigned long started = 0; bool ok = false; };
HeroState ReadState(void* go) {
    HeroState h{};
    void* pl = go ? g_getPlacement(go) : nullptr;
    const void* p = pl ? g_getPosition(pl) : nullptr;
    const void* q = pl ? g_getOrientation(pl) : nullptr;
    if (!Valid(p, 0x28) || !Valid(q, 16)) return h;
    std::memcpy(h.pos, p, 0x28);
    std::memcpy(h.quat, q, 16);
    void* asp = g_getAspect ? g_getAspect(go) : nullptr;
    void* na = asp && g_aspectPtr ? g_aspectPtr(asp) : nullptr;
    if (Valid(na, 0x100)) { h.chore = g_curChore(na); h.sub = g_curSubAnim(na); h.started = g_curReqBlock(na); }
    h.ok = true;
    return h;
}

float HeadingOfQuat(const float* q) {
    float fx = 2 * (q[0] * q[2] + q[3] * q[1]), fz = 1 - 2 * (q[0] * q[0] + q[1] * q[1]);
    return std::atan2(fx, fz);
}

void CopyStr(char* dst, size_t n, const char* src) { if (src) { strncpy_s(dst, n, src, _TRUNCATE); } else dst[0] = 0; }

// The head string of a Go's inventory (field +0xec of GoInventory, Steam v2.3) or "".
const char* HeadOf(void* inv) {
    if (!inv) return "";
    const char* const* pp = reinterpret_cast<const char* const*>(static_cast<uint8_t*>(inv) + 0xec);
    if (!Valid(pp, 4) || !Valid(*pp, 2)) return "";
    return *pp;
}

// What the skin of a Go is made of: one texture name or several with commas (GoAspect +0x2c, two strings; SetDynamicTexture 0x8471e8 builds the texture from it).
// The name GetCurrentAspectTexture gives is only that of the finished picture in this process.
const char* SkinOf(void* aspect, int part) {
    const char* const* pp = reinterpret_cast<const char* const*>(static_cast<uint8_t*>(aspect) + 0x2c + part * 4);
    return aspect && Valid(pp, 4) && Valid(*pp, 1) ? *pp : "";
}

bool ReadAppearance(void* hero, AppearMsg& a) {
    std::memset(&a, 0, sizeof(a));
    a.h.magic = kMagic; a.h.type = kAppear; a.h.id = g_cfg.id;
    CopyStr(a.name, kEditionAt, g_cfg.name);
    a.name[kEditionAt] = eng::Bw();
    const char* t = g_templateName ? g_templateName(hero) : nullptr;
    if (!Valid(t, 1)) return false;
    CopyStr(a.tmpl, sizeof(a.tmpl), t);
    void* inv = g_getInventory ? g_getInventory(hero) : nullptr;
    CopyStr(a.head, sizeof(a.head), HeadOf(inv));
    void* asp = g_getAspect ? g_getAspect(hero) : nullptr;
    CopyStr(a.skin, sizeof(a.skin), SkinOf(asp, 0));
    for (int s = 0; s < kSlots && inv && g_getEquipped; ++s) {
        void* it = g_getEquipped(inv, s);
        if (!Valid(it)) continue;
        const char* n = g_templateName(it);
        if (Valid(n, 1)) CopyStr(a.equip[s], sizeof(a.equip[s]), n);
    }
    return true;
}

bool SameLook(const AppearMsg& a, const AppearMsg& b) {
    return !std::memcmp(a.tmpl, b.tmpl, sizeof(a.tmpl)) && !std::memcmp(a.head, b.head, sizeof(a.head)) && !std::memcmp(a.skin, b.skin, sizeof(a.skin)) &&
           !std::memcmp(a.equip, b.equip, sizeof(a.equip)) && !std::memcmp(a.name, b.name, sizeof(a.name));
}

// ---- ghosts ---------------------------------------------------------------------------------------------------------------------
void Delete(Ghost& g) {
    if (g.goid && GoFromId(g.goid) && g_goDb && g_markDelete) g_markDelete(g_goDb(), g.goid);
    g.goid = nullptr;
    g.go = nullptr;
    g.posValid = false;
}

const AppearMsg& LookOf(const Ghost& g) { return g.replay ? g_own : g.ap; }

// What somebody else's game says about a look is only a name: a hero has to be a hero here, and a piece of equipment something to wear in that very slot.
bool IsHero(void* db, const char* tmpl) {
    void** go = std::strncmp(tmpl, "hero_", 5) ? nullptr : static_cast<void**>(GoFromId(g_findCloneSource(db, tmpl)));
    return Valid(go) && go[0];                                                     // Go + 0x00: GoActor
}
// The engine equips whatever it is told: clothes are built from the armor values of the item (GoBody 0x930ca2 reads Go + 0x20 without a look at it), so a dagger or a spell as clothes ends in an exception.
bool Fits(void* db, const char* tmpl, int slot) {
    void** go = static_cast<void**>(GoFromId(g_findCloneSource(db, tmpl)));
    if (!Valid(go) || go[0] || !go[0x30 / 4]) return false;                        // Go + 0x30: GoGui, what every item of an inventory has
    static auto slotOf = eng::At<int(__thiscall*)(void*)>(0x7d923d);               // GoGui::GetEquipSlot
    const int own = slotOf(go[0x30 / 4]);
    if (slot > 1) return own == slot && go[0x20 / 4];                              // GoDefend
    return (own == 0 || own == 1) && (go[0x08 / 4] || go[0x20 / 4]);               // the hands: either takes what belongs into the other (two weapons); GoAttack, or GoDefend of a shield
}
// A skin is a list of pictures, one over the other. One that this game does not have (a mod of the other player) would leave the face gray; without it the template's own face stays. A head that is not here needs no such look: the engine keeps the body's own.
bool SkinIsHere(const std::string& names) {
    static auto find = eng::At<bool(__thiscall*)(void*, const char*, const char**)>(0x64e507);      // NamingKey::BuildIMGLocation
    static auto exists = eng::At<bool(__cdecl*)(const char*, void*)>(0x5e7bf9);                     // FileSys::DoesResourceFileExist, the pair as at 0x846061
    static auto release = eng::At<void(__thiscall*)(const char**)>(0x4016c5);
    void* const key = eng::Slot<void*>(0xbcb23c);
    for (size_t at = 0; key && at < names.size();) {
        const size_t end = std::min(names.find(',', at), names.size());
        const std::string one = names.substr(at, end - at);
        at = end + 1;
        if (one.empty()) continue;
        const char* path = eng::At<const char*>(0xbcb1bc);                         // an empty string of the engine
        const bool here = find(key, one.c_str(), &path) && exists(path, nullptr);
        release(&path);
        if (!here) return false;
    }
    return key != nullptr;
}
// A name from the other player's game as this game has it. Dungeon Siege II lacks some heroes and things of Broken World and takes the closest of its own (standins.h).
const char* Ours(void* db, const char* tmpl) {
    if (!tmpl[0] || eng::Bw() || GoFromId(g_findCloneSource(db, tmpl))) return tmpl;
    const auto end = std::end(kStandIns);
    const auto it = std::lower_bound(std::begin(kStandIns), end, tmpl, [](const StandIn& s, const char* t) { return std::strcmp(s.theirs, t) < 0; });
    return it != end && !std::strcmp(it->theirs, tmpl) ? it->ours : tmpl;
}
bool OpAllowed(double now) { return now - g_lastOp >= kOpGapMs; }

bool Spawn(Ghost& g, const Snap& s) {
    uint8_t pos[0x28];
    std::memcpy(pos, g_heroPos, 0x28);
    SetF(pos, 0, s.x); SetF(pos, 4, s.y); SetF(pos, 8, s.z); SetU(pos, 0x10, s.node[0]); SetU(pos, 0x14, s.node[1]);
    if (!NodeLoaded(pos)) { ++g_noNode; return false; }
    void* db = g_goDb ? g_goDb() : nullptr;
    if (!db) return false;
    const AppearMsg& look = LookOf(g);
    std::string tpl = Ours(db, look.tmpl);
    if (tpl.empty() || !IsHero(db, tpl.c_str())) tpl = g_own.tmpl[0] ? g_own.tmpl : "hero_human_female";   // unknown here: use ours
    uint8_t* req = static_cast<uint8_t*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 256));
    g_stage = 10;
    g_cloneInit(req);
    const void* pid = nullptr;
    if (g_cfg.owner) { void* hero = LocalHero(); pid = hero && g_getPlayerId ? g_getPlayerId(hero) : nullptr; }
    if (pid) g_cloneInitTemplatePlayer(req, tpl.c_str(), pid); else g_cloneInitTemplate(req, tpl.c_str());
    float q[4] = {0, std::sin(s.heading / 2), 0, std::cos(s.heading / 2)};
    g_cloneStartPos(req, pos);
    g_cloneStartOrient(req, q);
    g_cloneForcePos(req, true);   // NOT omni: an omni clone gets no frustum membership and is never drawn
    g_cloneNoFx(req, true);
    g_cloneClientOk(req, true);
    g_stage = 12;
    const void* goid = g_sCloneGo(db, req);
    HeapFree(GetProcessHeap(), 0, req);
    void* go = GoFromId(goid);
    if (!Valid(go)) { ++g_createFail; ds2::log().Write("ghost: clone of %s failed (goid %p)", tpl.c_str(), goid); return false; }
    g.goid = goid; g.go = go; g.appliedChore = -1; g.appliedHeading = 1e9f; g.px = 1e9f; g.dressPhase = 0; g.appliedRev = -1; g.named = false; g.swing = -1;
    g_created++;
    void* mind = g_getMind(go);
    if (mind) { g_setMayAttack(mind, false); g_setMayBeAttacked(mind, false); }
    if (void* aspect = g_getAspect(go)) { g_setInvincible(aspect, true); g_setSelectable(aspect, false); }   // a click goes through to what is behind; the name is over the head
    ds2::log().Write("ghost: id %u spawned as %s goid %p go %p", g.id, tpl.c_str(), goid, go);
    return true;
}

// One dress-up step per call (head, skin texture, one item). Returns true when the ghost looks like the sender.
bool DressStep(Ghost& g) {
    const AppearMsg& look = LookOf(g);
    void* db = g_goDb();
    void* inv = g_getInventory(g.go);
    void* asp = g_getAspect(g.go);
    if (!inv || !asp) return true;
    int ph = g.dressPhase++;
    if (ph == 0) {
        if (!g.named && look.name[0] && g_getCommon) {
            void* com = g_getCommon(g.go);
            eng::WStr name(look.name);
            if (com) eng::At<void*(__thiscall*)(void*, const void*)>(0x7d8c39)(com, name.p());       // GoCommon::RCSetScreenName
        }
        g.named = true;
        if (look.head[0] && std::strcmp(HeadOf(inv), look.head)) g_setCustomHead(inv, GpbString(look.head));
    } else if (ph == 1) {
        if (look.skin[0] && std::strcmp(SkinOf(asp, 0), look.skin) && SkinIsHere(look.skin)) g_setSkin(asp, 0, look.skin);
    } else if (ph >= 2 && ph < 2 + kSlots) {
        int slot = ph - 2;
        const char* want = Ours(db, look.equip[slot]);
        void* have = g_getEquipped(inv, slot);
        const char* haveName = Valid(have) ? g_templateName(have) : "";
        if (std::strcmp(haveName, want) && (!want[0] || Fits(db, want, slot))) {
            if (Valid(have)) {                                       // also what the template wears and the sender does not; taken off first: a worn chest piece is the body (GoAspect +0x44 keeps the bare one), and deleting it left nothing to draw
                g_rsUnequip(inv, slot, kAoReflex);
                g_markDelete(db, g_getGoid(have));
            }
            uint8_t req[256] = {};
            g_cloneInit(req);
            if (want[0]) g_cloneInitTemplate(req, want);
            const void* iid = want[0] ? g_sCloneGo(db, req) : nullptr;
            if (iid && GoFromId(iid)) {
                g_autoGet(inv, iid, kAoReflex);
                g_rsEquip(inv, slot, iid, kAoReflex);
            }
        }
    } else { g.appliedRev = look.h.type ? 1 : 0; return true; }
    return false;
}

void RequestChore(Ghost& g, int chore, int variant, double now) {
    if (g_plPlayAnim < 0 || !g_mcp || !g_makeRequestChore || !g.goid) return;
    void* mgr = g_mcp();
    if (!mgr) return;
    g_makeRequestChore(mgr, g.goid, g_plPlayAnim, chore, static_cast<unsigned>(variant), 0);
    g.lastChoreReq = now;
    ++g_choreReq;
}

void Face(Ghost& g, float heading, double now) {
    if (g_plFace < 0 || !g_mcp || !g_makeRequestPos || !g.posValid) return;
    uint8_t ahead[0x28];
    std::memcpy(ahead, g.pos, 0x28);
    SetF(ahead, 0, F(g.pos, 0) + std::sin(heading) * 3.f);
    SetF(ahead, 8, F(g.pos, 8) + std::cos(heading) * 3.f);
    void* mgr = g_mcp();
    if (mgr) g_makeRequestPos(mgr, g.goid, g_plFace, ahead, 0);
    g.appliedHeading = heading;
    g.lastFaceReq = now;
    ++g_faceReq;
}

float AngDiff(float a, float b) {
    float d = std::fmod(a - b, 6.2831853f);
    if (d > 3.1415927f) d -= 6.2831853f;
    if (d < -3.1415927f) d += 6.2831853f;
    return d;
}

// The point p of its node in the frame of another node, over the world space that both are placed in (SiegePos::WorldPos, 0x6c0580). False: one is not loaded.
bool WorldOf(const uint32_t* node, float x, float y, float z, float* out) {
    uint8_t p[0x28] = {};
    SetF(p, 0, x); SetF(p, 4, y); SetF(p, 8, z); SetU(p, 0x10, node[0]); SetU(p, 0x14, node[1]);
    if (!NodeLoaded(p)) return false;
    eng::At<float*(__thiscall*)(const void*, float*)>(0x6c0580)(p, out);
    return true;
}
bool InNodeOf(const Snap& frame, Snap& s) {
    float at[3] = {s.x, s.y, s.z};
    if (!frames::Into(frame.node, s.node, at, s.heading)) return false;
    s.x = at[0]; s.y = at[1]; s.z = at[2];
    s.node[0] = frame.node[0]; s.node[1] = frame.node[1];
    return true;
}

// Interpolated pose at render time rt. Returns false when there is nothing to show.
bool Sample(Ghost& g, double rt, Snap& out, float& vx, float& vz) {
    vx = vz = 0;
    if (g.q.empty()) return false;
    while (g.q.size() > 2 && g.q[1].t <= rt - 1000) g.q.pop_front();
    size_t i = 0;
    while (i + 1 < g.q.size() && g.q[i + 1].t <= rt) ++i;
    out = g.q[i];
    if (i + 1 >= g.q.size()) return true;   // newest snapshot: hold
    const Snap& a = g.q[i];
    Snap b = g.q[i + 1];
    if (b.t <= a.t || (b.flags & 2)) return true;
    if ((a.node[0] != b.node[0] || a.node[1] != b.node[1]) && !InNodeOf(a, b)) return true;
    double dt = (b.t - a.t) / 1000.0, k = (rt - a.t) / (b.t - a.t);
    k = std::max(0.0, std::min(1.0, k));
    out.x = static_cast<float>(a.x + (b.x - a.x) * k);
    out.y = static_cast<float>(a.y + (b.y - a.y) * k);
    out.z = static_cast<float>(a.z + (b.z - a.z) * k);
    out.heading = a.heading + static_cast<float>(AngDiff(b.heading, a.heading) * k);
    if (k >= 0.5) { out.chore = b.chore; out.flags = b.flags; }
    vx = static_cast<float>((b.x - a.x) / dt);
    vz = static_cast<float>((b.z - a.z) / dt);
    return true;
}

// Per frame (and per timer tick): place, face and animate one ghost.
void Animate(Ghost& g, double now) {
    if (!g.goid || !Valid(g.go) || GoFromId(g.goid) != g.go) { g.goid = nullptr; g.go = nullptr; g.posValid = false; return; }
    if (g.appliedRev < 0) return;   // still being dressed
    // How far behind: the longest gap of its updates, reached by drawing it a little slower or faster, never by a jump.
    const double lag = std::max<double>(g_cfg.lagMs, std::min(g.need + 15, 1000.0)), dt = std::min(now - g.lastAnim, 100.0);
    g.lag = g.lastAnim ? g.lag + std::max(-.08 * dt, std::min(lag - g.lag, .4 * dt)) : lag;
    g.lastAnim = now;
    Snap s;
    float vx, vz;
    if (!Sample(g, now - g.lag, s, vx, vz)) return;
    if (g.moving && !g.replay) { const int k = g.close || g_ver < 3 ? 0 : 1; ++g_gMoving[k]; g_gLag[k] += g.lag; if (now - g.lag > g.q.back().t) ++g_gDry[k]; }
    float at[3] = {s.x, s.y, s.z};
    if (bridge::Ride(g.id, s.crossing, std::strstr(g_roomArea, "town") != nullptr, s.node, at, s.heading)) { vx = vz = 0; g.moving = false; }
    s.x = at[0]; s.y = at[1]; s.z = at[2];
    float spd = std::sqrt(vx * vx + vz * vz);
    // moving / stopped with hysteresis (a stop has to last 120 ms)
    if (spd > 0.4f) { g.moving = true; g.stillSince = 0; }
    else if (g.moving && spd < 0.15f) { if (!g.stillSince) g.stillSince = now; if (now - g.stillSince > 120) g.moving = false; }
    g.speed = spd;
    float heading = g.moving && spd > 0.3f ? std::atan2(vx, vz) : s.heading;
    // placement (scratch SiegePos with our fields; the node test refills the engine cache words)
    if (!g.posValid || g.posNode[0] != s.node[0] || g.posNode[1] != s.node[1]) {
        uint8_t p[0x28];
        std::memcpy(p, g_heroPos, 0x28);
        SetU(p, 0x10, s.node[0]); SetU(p, 0x14, s.node[1]);
        if (!NodeLoaded(p)) { ++g_noNode; g.posValid = false; return; }
        std::memcpy(g.pos, p, 0x28);
        g.posNode[0] = s.node[0]; g.posNode[1] = s.node[1];
        g.posValid = true;
        g.px = 1e9f;
    }
    float dx = s.x - g.px, dy = s.y - g.py, dz = s.z - g.pz;
    bool moved = g.px > 1e8f || dx * dx + dy * dy + dz * dz > 1e-8f;
    if (moved) {
        SetF(g.pos, 0, s.x); SetF(g.pos, 4, s.y); SetF(g.pos, 8, s.z);
        void* ui = g_uiGame ? g_uiGame() : nullptr;
        if (ui && g_teleport) g_teleport(ui, g.goid, g.pos, false);
        g.px = s.x; g.py = s.y; g.pz = s.z;
    }
    // facing: when the heading differs from the last request by more than 6 degrees (at most every 90 ms)
    if (std::fabs(AngDiff(heading, g.appliedHeading)) > 0.105f && now - g.lastFaceReq > 90) Face(g, heading, now);
    g.heading = heading;
    // Walk while it moves, else what the sender's hero plays (idle when that only walks), in the same variant. A blow, a spell or a shot is asked for every time the
    // sender starts one; what loops is asked for once.
    const int want = g.moving ? kChoreWalk : (s.chore != kChoreWalk && s.chore > 0 && s.chore <= kChoreLast ? s.chore : kChoreIdle), variant = g.moving ? 0 : (s.flags >> 2) & 7, swing = s.flags >> 5;
    const bool once = want == kChoreAttack || want == kChoreMagic;
    if ((want != g.appliedChore && now - g.lastChoreReq > 150) || (once && swing != g.swing)) { g.appliedChore = want; g.swing = swing; RequestChore(g, want, variant, now); }
    // what the viewer sees: frame-to-frame step of the first live ghost
    static uint32_t statId = 0;
    if (!g.replay && (!statId || statId == g.id)) {
        statId = g.id;
        static float lx = 1e9f, lz = 0; static uint32_t ln = 0;
        float cx = g.px, cz = g.pz;
        if (lx < 1e8f && ln == g.posNode[0]) {
            double d = std::sqrt((cx - lx) * (cx - lx) + (cz - lz) * (cz - lz));
            if (g.moving) { ++g_fMoving; if (d > 0.0005) { ++g_fMoved; g_fSum += d; g_fSq += d * d; g_fMax = std::max(g_fMax, d); } }
            else { ++g_fIdle; if (d > 0.0005) ++g_fIdleMoved; }
        }
        lx = cx; lz = cz; ln = g.posNode[0];
    }
}

// ---- network --------------------------------------------------------------------------------------------------------------------
Snap SnapOf(const StateMsg& m, double now) {
    Snap s;
    s.t = now; s.node[0] = m.node[0]; s.node[1] = m.node[1]; s.x = m.x; s.y = m.y; s.z = m.z; s.chore = m.chore; s.crossing = !(m.flags & 1); s.flags = m.flags;
    s.heading = m.heading * (6.2831853f / 65536.f) - (m.heading >= 32768 ? 6.2831853f : 0.f);
    return s;
}

bool FiniteOk(const StateMsg& m) { return std::isfinite(m.x) && std::isfinite(m.y) && std::isfinite(m.z) && std::fabs(m.x) < 1e5f && std::fabs(m.y) < 1e5f && std::fabs(m.z) < 1e5f && m.node[0]; }

constexpr size_t kMostGhosts = 128;      // the hub sends at most 100 of one room
// t: when the state reached the hub, in this process's time. rested: the sender stood still at the place before until just before this one.
Ghost* IngestState(const StateMsg& m, double now, double t, bool rested) {
    if (m.h.id == g_cfg.id || !g_heroPosOk || !FiniteOk(m)) { if (m.h.id != g_cfg.id) ++g_badPkt; return nullptr; }
    if (g_ghosts.size() >= kMostGhosts && !g_ghosts.count(m.h.id)) return nullptr;
    Ghost& g = g_ghosts[m.h.id];
    g.id = m.h.id;
    g.lastRx = now;
    if (!g.firstRx) g.firstRx = now;
    if (!g.q.empty()) {
        Snap last = g.q.back();
        if (t < last.t + 15) return &g;                                            // the same one again, or one that was overtaken on the way
        const double step = g.close ? 100 : kFarMs;
        if (rested && t - last.t > step + 20) { last.t = t - step; last.flags &= ~2; g.q.push_back(last); }        // else it would glide off slowly while it still stood
        else if (last.x != m.x || last.z != m.z || last.node[0] != m.node[0]) {            // the longest wait of the last 3 to 6 seconds
            if (now - g.needSince > 3000) g.need = g.needNew, g.needNew = 0, g.needSince = now;
            g.needNew = std::max(g.needNew, now - last.t);
            g.need = std::max(g.need, g.needNew);
        }
    }
    g.q.push_back(SnapOf(m, t));
    while (g.q.size() > 24) g.q.pop_front();
    return &g;
}

void IngestPlace(const Place& p, double now) {
    StateMsg m{};
    m.h.id = p.id; m.chore = p.chore; m.flags = p.flags; m.x = p.x; m.y = p.y; m.z = p.z; m.heading = p.heading;
    m.node[0] = p.node[0]; m.node[1] = p.node[1];
    Ghost* g = IngestState(m, now, now - (p.age & ~kRested) * kAgeMs, (p.age & kRested) != 0);
    if (!g) return;
    g->look = p.look;
    if (!p.look || p.look == g->haveLook) g->lookSince = 0;
    else if (!g->lookSince) g->lookSince = now;
}

void IngestAppear(const AppearMsg& a, double now) {
    if (a.h.id == g_cfg.id || (g_ghosts.size() >= kMostGhosts && !g_ghosts.count(a.h.id))) return;
    Ghost& g = g_ghosts[a.h.id];
    g.id = a.h.id;
    g.lastRx = now;
    if (!g.firstRx) g.firstRx = now;
    const bool other = (a.name[kEditionAt] == 1) != eng::Bw();
    if (other && !g.otherGame) ds2::log().Write("ghost: id %u plays %s", g.id, eng::Bw() ? "Dungeon Siege II" : "Broken World");
    g.otherGame = other;
    AppearMsg c = a;   // the text fields are length-limited and terminated here, whatever came over the wire
    c.name[sizeof(c.name) - 1] = 0; c.tmpl[sizeof(c.tmpl) - 1] = 0; c.head[sizeof(c.head) - 1] = 0; c.skin[sizeof(c.skin) - 1] = 0;
    for (auto& e : c.equip) e[sizeof(e) - 1] = 0;
    g.haveLook = static_cast<uint8_t>(a.rev);
    if (!g.haveAp || !SameLook(g.ap, c)) { g.ap = c; if (g.goid) g.dressPhase = 0, g.appliedRev = -1; }
    g.haveAp = true;
}

void Net(double now) {
    if (g_sock == INVALID_SOCKET) return;
    for (int i = 0; i < 128; ++i) {
        uint8_t buf[2048];
        sockaddr_in who = {};
        int whoLen = sizeof(who);
        int n = recvfrom(g_sock, reinterpret_cast<char*>(buf), sizeof(buf), 0, reinterpret_cast<sockaddr*>(&who), &whoLen);
        if (n < static_cast<int>(sizeof(Hdr))) break;
        if (who.sin_addr.s_addr != g_relay.sin_addr.s_addr || who.sin_port != g_relay.sin_port) continue;            // nobody but the hub
        const Hdr* h = reinterpret_cast<const Hdr*>(buf);
        ++g_rx;
        if (h->magic != kMagic || h->ver < kOldVer || h->ver > kVer) { ++g_badPkt; continue; }
        if (h->type == kPlaces && n >= static_cast<int>(sizeof(PlacesMsg)) && (n - offsetof(PlacesMsg, at)) % sizeof(Place) == 0) {
            const PlacesMsg* m = reinterpret_cast<const PlacesMsg*>(buf);
            for (size_t k = 0; k < (n - offsetof(PlacesMsg, at)) / sizeof(Place); ++k) IngestPlace(m->at[k], now);
        }
        else if (h->type == kState && n == static_cast<int>(sizeof(StateMsg))) IngestState(*reinterpret_cast<const StateMsg*>(buf), now, now, false);
        else if ((h->type == kHello || h->type == kAppear) && n == static_cast<int>(sizeof(AppearMsg))) IngestAppear(*reinterpret_cast<const AppearMsg*>(buf), now);
        else if (h->type == kRoomAck && n == static_cast<int>(sizeof(RoomAck))) {
            const RoomAck* a = reinterpret_cast<const RoomAck*>(buf);
            if (a->layer != g_layer || a->players != g_roomPlayers) ds2::log().Write("ghost: hub room '%s' '%s': layer %u, %u in it", g_roomMap, g_roomArea, a->layer, a->players);
            if (h->ver > g_ver) { g_ver = h->ver; ds2::log().Write("ghost: the hub speaks version %d", g_ver); }
            g_layer = a->layer; g_roomPlayers = a->players;
            g_lastAck = now; g_asked = 0;
        }
        else if (h->type == kEnterInfo && n == static_cast<int>(sizeof(InfoMsg)) && h->id == g_cfg.id) {
            const InfoMsg* m = reinterpret_cast<const InfoMsg*>(buf);
            online::EnterInfo& e = g_enterInfo;
            e.rev = m->rev; e.status = m->status; e.reason = m->reason; e.port = m->port;
            std::memcpy(e.ip, m->ip, 4); std::memcpy(e.game, m->game, 32); e.game[32] = 0;
            for (char& c : e.game) if (c && (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7e)) c = '?';   // printable ASCII only, whatever came over the wire
            std::memcpy(e.token, m->token, 16); e.seconds = m->seconds;
            g_haveEnterInfo = true;
        }
        else if (h->type == kBye && h->id != g_cfg.id) {
            auto it = g_ghosts.find(h->id);
            if (it != g_ghosts.end() && !it->second.replay) { ds2::log().Write("ghost: id %u left", h->id); Delete(it->second); g_ghosts.erase(it); }
        } else ++g_badPkt;
    }
}

void SendRaw(const void* p, int n) {
    if (g_sock != INVALID_SOCKET) sendto(g_sock, static_cast<const char*>(p), n, 0, reinterpret_cast<sockaddr*>(&g_relay), sizeof(g_relay));
}

// ---- hub mode: which room are we in --------------------------------------------------------------------------------------------
// A room is the map's name and the name of the region the hero stands in (WorldMap::GetMapName, GetRegionNameForNode). The service keeps
// the ghosts of one room apart from every other room, so a client in another map or town receives none of them. A failed lookup leaves
// the room unknown and nothing is sent; the calls are exception-guarded on their own (a fault here does not disable the plugin).

const char* GpbChars(const void* s) {   // a gpbstring's first word points at its characters (see HeadOf)
    const char* const* pp = static_cast<const char* const*>(s);
    if (!Valid(pp, 4) || !Valid(*pp, 1)) return "";
    return *pp;
}

bool GuardedRoomNames(const char** map, const char** area) {
    __try {
        void* wm = g_worldMap ? g_worldMap() : nullptr;
        if (!Valid(wm, 0x20) || !g_mapName) return false;
        *map = GpbChars(g_mapName(wm));
        uint8_t guid[0x20] = {};   // the 8 guid bytes of the hero's node; the cache words left zero are rebuilt by the engine
        std::memcpy(guid, g_heroPos + 0x10, 8);
        *area = g_regionName ? GpbChars(g_regionName(wm, guid)) : "";
        return true;
    } __except (eng::Filter(GetExceptionInformation())) { return false; }
}

void RoomName(char* dst, size_t n, const char* src) {
    size_t i = 0;
    for (; i + 1 < n && src[i]; ++i) {
        const char c = src[i];
        dst[i] = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ? c : '_';
    }
    dst[i] = 0;
}

// Returns false while the room is unknown (nothing is sent then).
bool RoomTick(double now) {
    if (!g_hubAddrOk) {
        if (now - g_lastRoomRead < 5000) return false;
        g_lastRoomRead = now;
        hostent* he = gethostbyname(g_cfg.hubHost);
        if (!he || he->h_addrtype != AF_INET || !he->h_addr_list[0]) { ds2::log().Write("ghost: hub server '%s' not found - retrying", g_cfg.hubHost); return false; }
        std::memcpy(&g_relay.sin_addr, he->h_addr_list[0], 4);
        g_hubAddrOk = true;
        ds2::log().Write("ghost: hub server '%s' is %s", g_cfg.hubHost, inet_ntoa(g_relay.sin_addr));
    }
    if (now - g_lastRoomRead >= 1000 && g_heroPosOk) {
        g_lastRoomRead = now;
        const char *m = "", *a = "";
        char map[48], area[48];
        if (GuardedRoomNames(&m, &a)) {
            RoomName(map, sizeof(map), m);
            RoomName(area, sizeof(area), a);
            if (!map[0]) { g_roomKnown = false; }
            else {
                if (!area[0]) std::strcpy(area, "hub");
                if (std::strcmp(map, g_roomMap) || std::strcmp(area, g_roomArea)) {
                    ds2::log().Write("ghost: room map '%s' area '%s' (was '%s' '%s')", map, area, g_roomMap, g_roomArea);
                    std::strcpy(g_roomMap, map); std::strcpy(g_roomArea, area);
                    ++g_roomRev;
                    g_lastRoomSend = -1e9;
                    g_lastApSend = -1e9;
                }
                g_roomKnown = true;
            }
        } else g_roomKnown = false;
    }
    if (!g_roomKnown) return false;
    if (g_ver && now - g_lastAck > 15000) { g_ver = 0; g_roomPlayers = 0; ds2::log().Write("ghost: the hub does not answer"); }
    // Every version of the hub refuses datagrams of a newer one, so the older form is tried as well when nothing comes back; the version of the answer counts.
    const bool both = !g_ver && g_asked >= 3;
    if (!g_always && now - g_lastAuth >= (g_roomPlayers ? 5000 : 1000)) {      // first, and again so that a changed address is known within seconds
        AuthMsg a{};
        a.h.magic = kMagic; a.h.type = kAuth; a.h.id = g_cfg.id;
        for (uint8_t v = kVer; v >= kOldVer; --v) {
            if (v != (g_ver ? g_ver : kVer) && !both) continue;
            uint32_t profile = 0;
            if (!world::HubProof(profile, a.session, a.counter = ++g_authCount, a.proof) || profile != g_cfg.id) return false;
            a.h.ver = v;
            SendRaw(&a, sizeof(a));
        }
        g_lastAuth = now;
        if (!g_roomPlayers) g_lastRoomSend = -1e9;
    }
    if (now - g_lastRoomSend >= 5000) {   // on a change at once, then every 5 s (the service treats the same room again as a keepalive)
        g_lastRoomSend = now;
        RoomMsg r{};
        r.h.magic = kMagic; r.h.type = kRoom; r.h.id = g_cfg.id;
        r.rev = g_roomRev;
        std::strcpy(r.map, g_roomMap); std::strcpy(r.area, g_roomArea);
        for (uint8_t v = kVer; v >= kOldVer; --v) {
            if (v != (g_ver ? g_ver : kVer) && !both) continue;
            r.h.ver = v;
            SendRaw(&r, sizeof(r));
        }
        ++g_asked;
    }
    return g_ver != 0;          // looks and places only once the hub has answered: else it would take them for broken ones
}

// Once a second: which ghosts are near, nearest first, and whose look is not here. The hub cannot tell how far apart two people are, because a place
// belongs to a piece of ground (node) and only a game knows how those lie. Who is on ground that is not loaded here is not near.
void Want(double now) {
    if (g_ver < 3 || now - g_lastWant < 1000 || !g_heroPosOk || g_ghosts.empty()) return;
    g_lastWant = now;
    WantMsg w{};
    w.h.magic = kMagic; w.h.type = kWant; w.h.ver = g_ver; w.h.id = g_cfg.id;
    const uint32_t node[2] = {U(g_heroPos, 0x10), U(g_heroPos, 0x14)};
    float me[3], at[3];
    const bool placed = WorldOf(node, F(g_heroPos, 0), F(g_heroPos, 4), F(g_heroPos, 8), me);
    std::vector<std::pair<float, Ghost*>> by;
    for (auto& kv : g_ghosts) {
        Ghost& g = kv.second;
        if (g.replay || g.q.empty()) continue;
        const Snap& s = g.q.back();
        const bool was = g.close;
        g.close = false;
        if (!placed || !WorldOf(s.node, s.x, s.y, s.z, at)) continue;
        const float d = std::sqrt((at[0] - me[0]) * (at[0] - me[0]) + (at[1] - me[1]) * (at[1] - me[1]) + (at[2] - me[2]) * (at[2] - me[2]));
        by.push_back({was ? d * .85f : d, &g});                                    // who is in stays in a little longer
    }
    std::sort(by.begin(), by.end());
    for (const auto& b : by) {
        if (w.close >= kCloseMost || b.first >= kCloseRange) break;
        b.second->close = true;
        if (b.second->needFar) b.second->need = b.second->needNew = 0, b.second->needFar = false;       // sent at the full rate from now on: measured anew
        w.id[w.close++] = b.second->id;
    }
    for (auto& kv : g_ghosts) {
        Ghost& g = kv.second;
        if (!g.close && !g.replay) g.need = std::max(g.need, kFarMs + 100), g.needFar = true;        // its next update takes longer: begin to fall back now
        if (w.looks < kLooksMost && g.lookSince && now - g.lookSince > 700) w.id[w.close + w.looks++] = g.id;       // it is not just on its way
    }
    SendRaw(&w, static_cast<int>(offsetof(WantMsg, id) + 4 * (w.close + w.looks)));
}

void Send(double now) {
    if (g_sock == INVALID_SOCKET) return;
    void* hero = LocalHero();
    if (!hero) return;
    if (!g_cfg.hubHost[0]) g_ver = kOldVer;                    // the test relay (tools/ghost_relay.py)
    else if (!RoomTick(now)) return;
    Want(now);
    if (now - g_lastApRead > 2000) {   // look of the hero: a change is sent at once, the same look again every 5 s
        g_lastApRead = now;
        AppearMsg a;
        if (ReadAppearance(hero, a)) {
            if (!g_haveOwn || !SameLook(a, g_own)) { ++g_ownRev; g_lastApSend = -1e9; ds2::log().Write("ghost: own look rev %u: %s head '%s' skin '%s' '%s' equip '%s' '%s' '%s' '%s' '%s' '%s'", g_ownRev, a.tmpl, a.head, a.skin, SkinOf(g_getAspect(hero), 1), a.equip[0], a.equip[1], a.equip[2], a.equip[3], a.equip[4], a.equip[5]); }
            a.rev = g_ownRev;
            g_own = a;
            g_haveOwn = true;
        }
    }
    if (g_haveOwn && now - g_lastApSend > 5000) { g_lastApSend = now; g_own.h.type = g_ownRev == 1 ? kHello : kAppear; g_own.h.ver = g_ver; SendRaw(&g_own, sizeof(g_own)); }
    if (now - g_lastSend < g_cfg.sendMs) return;
    g_lastSend = now;
    HeroState h = ReadState(hero);
    if (!h.ok) return;
    StateMsg m{};
    m.h.magic = kMagic; m.h.type = kState; m.h.ver = g_ver; m.h.id = g_cfg.id;
    m.seq = ++g_seq;
    m.chore = static_cast<uint8_t>(h.chore);
    static unsigned long started = 0;
    static unsigned swing = 0;
    if (h.started != started) { started = h.started; ++swing; }
    m.flags = static_cast<uint8_t>(1 | (h.sub & 7) << 2 | (swing & 7) << 5);
    uint32_t node[2] = {U(h.pos, 0x10), U(h.pos, 0x14)};
    float at[3] = {F(h.pos, 0), F(h.pos, 4), F(h.pos, 8)}, hd = HeadingOfQuat(h.quat);
    bool crossing;
    if (bridge::FromLanding(node, at, hd, crossing) && crossing) m.flags &= ~1;
    m.node[0] = node[0]; m.node[1] = node[1];
    m.x = at[0]; m.y = at[1]; m.z = at[2];
    if (hd < 0) hd += 6.2831853f;
    m.heading = static_cast<uint16_t>(hd * (65536.f / 6.2831853f));
    if (g_cfg.record && g_trackOut) { fwrite(&m, sizeof(m), 1, g_trackOut); fflush(g_trackOut); }
    SendRaw(&m, sizeof(m));
    ++g_tx;
}

void SendBye() {
    if (!g_ver) return;
    Hdr b{kMagic, kBye, g_ver, g_cfg.id};
    for (int i = 0; i < 3; ++i) SendRaw(&b, sizeof(b));
}

// Replay ghosts: Clones=N ghosts follow the recorded track from evenly spaced starting points
void ReplayFeed(double now) {
    if (g_track.empty()) return;
    for (auto& kv : g_ghosts) {
        Ghost& g = kv.second;
        if (!g.replay || now - g.replayT < g_cfg.sendMs) continue;
        g.replayT = now;
        g.replayIdx = (g.replayIdx + 1) % g_track.size();
        StateMsg m = g_track[g.replayIdx];
        m.h.id = g.id;
        {   // spread the replay ghosts around the recorded path (a spiral of node-local offsets) so they do not stand on top of each other
            const float i = static_cast<float>(g.id - 1000), a = i * 2.4f, r = i > 0 ? 2.5f + 0.35f * i : 0.f;
            m.x += std::cos(a) * r;
            m.z += std::sin(a) * r;
        }
        g.lastRx = now;
        if (!g.firstRx) g.firstRx = now;
        g.q.push_back(SnapOf(m, now));
        while (g.q.size() > 24) g.q.pop_front();
    }
}

void SetClones(int n) {
    int have = 0;
    for (auto& kv : g_ghosts) if (kv.second.replay) ++have;
    for (int i = have; i < n && !g_track.empty(); ++i) {
        Ghost& g = g_ghosts[1000 + i];
        g.id = 1000 + i;
        g.replay = true;
        g.replayIdx = g_track.size() * i / (n ? n : 1);
    }
    for (auto it = g_ghosts.begin(); it != g_ghosts.end();) {
        if (it->second.replay && it->first >= 1000u + static_cast<unsigned>(n)) { Delete(it->second); it = g_ghosts.erase(it); }
        else ++it;
    }
    g_cfg.clones = n;
    ds2::log().Write("ghost: replay clones now %d (track %zu messages)", n, g_track.size());
}

void Stat(double now) {
    int alive = 0;
    for (auto& kv : g_ghosts) if (kv.second.go) ++alive;
    double per = now - g_rate0 + 1;
    ds2::log().Write("ghost: stat ghosts=%zu alive=%d tick_avg_us=%.1f ticks/s=%.1f frame_avg_us=%.1f frames/s=%.1f rx=%ld tx=%ld bad=%ld created=%ld createFail=%ld noNode=%ld choreReq=%ld faceReq=%ld ops=%ld opMax_ms=%.1f",
                     g_ghosts.size(), alive, g_ticks ? g_tickUs / g_ticks : 0, g_ticks * 1000.0 / per, g_frames ? g_frameUs / g_frames : 0, g_frames * 1000.0 / per, g_rx, g_tx, g_badPkt, g_created, g_createFail, g_noNode, g_choreReq, g_faceReq, g_ops, g_opMaxMs);
    double mean = g_fMoved ? g_fSum / g_fMoved : 0, var = g_fMoved ? g_fSq / g_fMoved - mean * mean : 0;
    ds2::log().Write("ghost: smooth (first live ghost, per rendered frame) moving_frames=%ld of_which_moved=%ld mean_step=%.4f m sd=%.4f max=%.4f idle_frames=%ld idle_but_moved=%ld frame_thread=%lu timer_thread=%lu",
                     g_fMoving, g_fMoved, mean, std::sqrt(var > 0 ? var : 0), g_fMax, g_fIdle, g_fIdleMoved, g_frameThread, g_timerThread);
    for (int k = 0; k < 2; ++k)
        if (g_gMoving[k]) ds2::log().Write("ghost: all that move%s: %ld frames, %ld without a newer update, %.0f ms behind on average", k ? " farther away" : "", g_gMoving[k], g_gDry[k], g_gLag[k] / g_gMoving[k]);
    g_fMoving = g_fMoved = g_fIdle = g_fIdleMoved = 0; g_fSum = g_fSq = g_fMax = 0; g_gMoving[0] = g_gMoving[1] = g_gDry[0] = g_gDry[1] = 0; g_gLag[0] = g_gLag[1] = 0;
    g_tickUs = g_frameUs = 0; g_ticks = g_frames = 0; g_rate0 = now; g_opMaxMs = 0;
}

void Commands(double now) {
    if (now - g_lastCmd < 1000) return;
    g_lastCmd = now;
    char path[MAX_PATH];
    sprintf_s(path, "%s\\ghost.cmd", g_dir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    char line[256];
    std::vector<std::string> lines;
    while (fgets(line, sizeof(line), f)) lines.push_back(line);
    fclose(f);
    DeleteFileA(path);
    for (auto& l : lines) {
        char verb[32] = {}, arg[200] = {};
        if (sscanf_s(l.c_str(), "%31s %199[^\r\n]", verb, 32, arg, 200) < 1) continue;
        ds2::log().Write("ghost: command %s %s", verb, arg);
        if (!_stricmp(verb, "clones")) SetClones(std::atoi(arg));
        else if (!_stricmp(verb, "lag")) g_cfg.lagMs = std::atoi(arg);
        else if (!_stricmp(verb, "replay")) {
            g_track.clear();
            FILE* rf = fopen(arg, "rb");
            StateMsg rp;
            while (rf && fread(&rp, sizeof(rp), 1, rf) == 1) g_track.push_back(rp);
            if (rf) fclose(rf);
            ds2::log().Write("ghost: replay track %s: %zu messages", arg, g_track.size());
        }
        else if (!_stricmp(verb, "record")) {   // record FILE: append every state this client sends to FILE; record off
            if (g_trackOut) { fclose(g_trackOut); g_trackOut = nullptr; }
            g_cfg.record = _stricmp(arg, "off") != 0;
            if (g_cfg.record) g_trackOut = fopen(arg, "wb");
        }
        else if (!_stricmp(verb, "stat")) Stat(now);
        else if (!_stricmp(verb, "clear")) { for (auto& kv : g_ghosts) Delete(kv.second); g_ghosts.clear(); }
    }
}

void Setup() {
    for (int i = 0; i < 40 && g_requestName; ++i) {
        const char* n = g_requestName(i);
        if (!n || IsBadStringPtrA(n, 64)) continue;
        if (g_plPlayAnim < 0 && std::strstr(n, "playanim")) g_plPlayAnim = i;
        if (g_plFace < 0 && !std::strcmp(n, "pl_face")) g_plFace = i;
    }
    g_timerThread = GetCurrentThreadId();
    ds2::log().Write("ghost: PL_PLAYANIM = %d PL_FACE = %d, timer thread %lu", g_plPlayAnim, g_plFace, g_timerThread);
    g_setupDone = true;
}

// Winsock set-up. NOT in DllMain: the loader lock is held there and WSAStartup / socket load providers (one launch of three hung at exactly this point,
// docs/mmo/instance-join.md section 12). Called from the first tick on the game's main thread.
bool g_sockTried = false;
void OpenSocket() {
    g_sockTried = true;
    static WSADATA wsa;
    static const int up = WSAStartup(MAKEWORD(2, 2), &wsa);
    g_sock = up == 0 ? socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP) : INVALID_SOCKET;
    if (g_sock == INVALID_SOCKET) { ds2::log().Write("ghost: no socket (%d)", WSAGetLastError()); return; }
    u_long nb = 1;
    ioctlsocket(g_sock, FIONBIO, &nb);
    g_relay.sin_family = AF_INET;
    g_relay.sin_port = htons(static_cast<u_short>(g_cfg.port));
    g_relay.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // the test relay, unless a hub is named
    g_hubAddrOk = true;
    sockaddr_in me{};
    me.sin_family = AF_INET;
    me.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (g_cfg.hubHost[0]) {
        g_relay.sin_port = htons(static_cast<u_short>(g_cfg.hubPort));
        const unsigned long a = inet_addr(g_cfg.hubHost);
        g_hubAddrOk = a != INADDR_NONE;                 // a name: looked up at the first tick
        if (g_hubAddrOk) g_relay.sin_addr.s_addr = a;
        if (!g_hubAddrOk || (a & 0xff) != 127) me.sin_addr.s_addr = htonl(INADDR_ANY);
    }
    bind(g_sock, reinterpret_cast<sockaddr*>(&me), sizeof(me));
}

// The timer: network, spawning, dressing, and (when the per-frame hook is not running) placement.
void Tick() {
    if (!g_run) return;
    const double t0 = Now();
    if (!g_sockTried) OpenSocket();
    if (!g_setupDone && LocalHero()) Setup();
    void* hero = LocalHero();
    if (hero) { const void* hp = g_getPlacement ? g_getPosition(g_getPlacement(hero)) : nullptr; if (Valid(hp, 0x28)) { std::memcpy(g_heroPos, hp, 0x28); std::memcpy(&g_heroGuid, g_heroPos + 0x10, 4); g_heroPosOk = true; } }
    Net(t0);
    Send(t0);
    Commands(t0);
    ReplayFeed(t0);
    const int state = eng::WorldState();
    if (!hero && (state == eng::kWsSpIngame || state == eng::kWsMovie || state == eng::kWsTeleport || state == eng::kWsNis)) return;   // the same world goes on behind it, with the ghosts in it
    if (!hero) {   // menu, loading: forget the ghosts without touching stale ids
        if (!g_ghosts.empty()) ds2::log().Write("ghost: no hero - dropping %zu ghost records", g_ghosts.size());
        std::map<uint32_t, Ghost> keep;
        for (auto& kv : g_ghosts) if (kv.second.replay) { kv.second.goid = nullptr; kv.second.go = nullptr; kv.second.posValid = false; kv.second.q.clear(); keep[kv.first] = kv.second; }
        g_ghosts.swap(keep);
        return;
    }
    const bool frameRuns = g_cfg.frameDrive && t0 - g_frameSeen < 250;
    for (auto it = g_ghosts.begin(); it != g_ghosts.end();) {
        Ghost& g = it->second;
        if (!g.replay && t0 - g.lastRx > 5000) { ds2::log().Write("ghost: id %u silent for 5 s - removed", g.id); Delete(g); it = g_ghosts.erase(it); continue; }
        if (!g.goid || !Valid(g.go) || GoFromId(g.goid) != g.go) { g.goid = nullptr; g.go = nullptr; g.posValid = false; }
        if (!g.goid) {   // spawn once the first state is in and the look has arrived (or 1.5 s passed)
            bool lookOk = g.replay ? g_haveOwn : (g.haveAp || t0 - g.firstRx > g_cfg.spawnDelayMs);
            if (!g.q.empty() && lookOk && OpAllowed(t0) && t0 - g.firstRx > 300) {
                double a = Now();
                g_lastOp = a;
                Snap s = g.q.back();
                if (Spawn(g, s)) { g.appliedRev = -1; g.dressPhase = 0; }
                ++g_ops; g_opMaxMs = std::max(g_opMaxMs, Now() - a);
            }
        } else if (g.appliedRev < 0 && OpAllowed(t0)) {
            double a = Now();
            g_lastOp = a;
            if (DressStep(g)) { g.appliedRev = 1; ds2::log().Write("ghost: id %u dressed (%s head '%s' skin '%s')", g.id, LookOf(g).tmpl, LookOf(g).head, LookOf(g).skin); }
            ++g_ops; g_opMaxMs = std::max(g_opMaxMs, Now() - a);
        }
        if (!frameRuns && g.goid) Animate(g, t0);
        ++it;
    }
    g_tickUs += (Now() - t0) * 1000.0;
    ++g_ticks;
    if (t0 - g_lastStat > 5000) { g_lastStat = t0; Stat(t0); }
}

// The per-frame callback (Present hook): only interpolation and placement of ghosts that are already dressed.
void FrameWork() {
    const double t0 = Now();
    g_frameSeen = t0;
    if (!g_frameThread) { g_frameThread = GetCurrentThreadId(); ds2::log().Write("ghost: first frame callback on thread %lu (timer thread %lu)", g_frameThread, g_timerThread); }
    if (!g_run || g_ghosts.empty() || !g_heroPosOk || !LocalHero()) return;
    for (auto& kv : g_ghosts) if (kv.second.goid) Animate(kv.second, t0);
    g_frameUs += (Now() - t0) * 1000.0;
    ++g_frames;
}

// ---- names over the heads --------------------------------------------------------------------------------------------------------
// The game draws the names of a single player party over the heads while a key is held (UIPartyManager::DrawMemberLabels 0x4a302e, windows member_1.. of the
// interface member_labels). Ours are clones of those windows, placed in the same step of the frame with the same functions, so they stay with the head.
constexpr DWORD kLabelCall = 0x478426, kDrawLabels = 0x4a302e, kOnScreenCall = 0x4a3268, kOnScreen = 0x6c0660, kTextSet = 0x74c2c0, kTextColor = 0x46a4c2, kInFrustum = 0x870109;
constexpr const char* kLabels = "member_labels";
bool g_labelsOn = true;
constexpr unsigned kNameColor = 0xff9fd8ff, kGameColor = 0xffa8a090;
int g_labelsMade = 0;                     // in the interface as it is now
void* g_labelPage = nullptr;

void* LabelWindow(int i, bool make) {
    char name[24];
    sprintf_s(name, "ghost_%d", i);
    void* w = eng::Find(name, kLabels);
    if (w || !make) return w;
    w = eng::Create(kLabels, "ui:interfaces:backend:member_labels:member_labels:member_1", name);
    return w;
}
// Where a place in the world is on the interface: through the game's own call for the party's names, because DS2 Revival, which draws the interface N times larger on
// a large screen, corrects the result there (mods/hud, HookLabelProject). The plain function gives pixels of the whole screen.
void OnInterface(const void* pos, float* out) {
    const DWORD at = eng::Va(kOnScreenCall);
    const BYTE* call = eng::Raw<const BYTE*>(at);
    const DWORD to = at && *call == 0xE8 ? at + 5 + *reinterpret_cast<const DWORD*>(call + 1) : eng::Va(kOnScreen);
    eng::Raw<float*(__thiscall*)(const void*, float*)>(to)(pos, out);
}
// line: 0 over the head, 1 the one above it.
void PutLabel(void* w, const Ghost& g, const uint8_t* at, const char* text, int line, unsigned color) {
    uint8_t head[0x28];
    std::memcpy(head, at, 0x28);
    SetF(head, 4, F(head, 4) + (std::strstr(LookOf(g).tmpl, "giant") ? 2.75f : 2.1f));
    float p[3];
    OnInterface(head, p);
    eng::WStr shown(text);
    eng::At<void(__thiscall*)(void*, unsigned)>(kTextColor)(w, color);
    eng::At<void(__thiscall*)(void*, const void*, bool, bool)>(kTextSet)(w, shown.p(), true, false);
    const int width = eng::W(w), height = eng::H(w), x = static_cast<int>(p[0] + 0.5f), y = static_cast<int>(p[1] + 0.5f) - line * height;
    eng::Rect(w, x - width / 2, y - height, x - width / 2 + width, y);
    eng::Visible(w, true);
}
// A cutscene (UIGame::HideGameInterfaces) and letting go of the name key (0x4a2fc1) hide the page, and only that key shows it again.
bool ShowLabelPage() {
    if (eng::InterfaceVisible(kLabels)) return true;
    if (!eng::InterfaceVisible("data_bar")) return false;         // the whole game interface is hidden: a cutscene
    const BYTE* party = eng::Slot<const BYTE*>(0xbcb268);
    if (!party || !party[eng::Bw() ? 0x19d : 0x14d])                                  // the key is up: the party's own names keep the state they had
        for (int i = 1; i <= 6; ++i) {
            char name[16];
            sprintf_s(name, "member_%d", i);
            eng::Visible(eng::Find(name, kLabels), false);
        }
    eng::ShowInterface(kLabels);
    return true;
}
void DrawLabels() {
    void* page = eng::FindInterface(kLabels);
    if (page != g_labelPage) { g_labelPage = page; g_labelsMade = 0; }
    if (!page || (!g_ghosts.empty() && !ShowLabelPage())) return;
    int used = 0;
    if (g_run && g_labelsOn && LocalHero())
        for (auto& kv : g_ghosts) {
            const Ghost& g = kv.second;
            if (!g.goid || !Valid(g.go) || GoFromId(g.goid) != g.go || !LookOf(g).name[0] || !eng::At<bool(__thiscall*)(void*)>(kInFrustum)(g.go)) continue;
            void* pl = g_getPlacement(g.go);
            const uint8_t* at = pl ? static_cast<const uint8_t*>(g_getPosition(pl)) : nullptr;
            if (!Valid(at, 0x28)) continue;
            void* w = LabelWindow(used, true);
            if (!w) break;
            ++used;
            PutLabel(w, g, at, LookOf(g).name, g.otherGame, kNameColor);
            if (g.otherGame && (w = LabelWindow(used, true)) != nullptr) {          // under the name: this one plays the other game
                ++used;
                PutLabel(w, g, at, eng::Bw() ? "Dungeon Siege II" : "Broken World", 0, kGameColor);
            }
        }
    for (int i = used; i < g_labelsMade; ++i) if (void* w = LabelWindow(i, false)) eng::Visible(w, false);
    g_labelsMade = std::max(used, g_labelsMade);
}
void __fastcall LabelsHook(void* self, void*) {
    eng::At<void(__thiscall*)(void*)>(kDrawLabels)(self);
    if (!g_failed && (!g_ghosts.empty() || g_labelsMade) && !eng::Guarded(DrawLabels, "names")) { g_labelsOn = false; g_labelsMade = 0; }
}

void Guarded(void (*fn)(), const char* where) {
    if (eng::Guarded(fn, where)) return;
    g_failed = true;
    ds2::log().Write("ghost: off until the game is started again (stage %d)", g_stage);
}

bool g_busy = false;
void FrameCallback(IDirect3DDevice9*) {
    if (g_busy || g_failed || !g_cfg.frameDrive) return;
    g_busy = true;
    Guarded(FrameWork, "ghosts, frame");
    g_busy = false;
}

LRESULT CALLBACK WindowProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER && wp == kTimer) {
        if (!g_busy && !g_failed) { g_busy = true; Guarded(Tick, "ghosts, tick"); g_busy = false; }
        return 0;
    }
    if (msg == WM_DESTROY) { SendBye(); KillTimer(w, kTimer); }
    return CallWindowProcA(g_previous, w, msg, wp, lp);
}

// The ghosts' tick on the game's main thread: a timer of the game's window.
void Attach(HWND w) {
    g_window = w;
    g_previous = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(w, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(WindowProc)));
    SetTimer(w, kTimer, 10, nullptr);
    ds2::log().Write("ghost: main-thread timer installed on %p", w);
}
bool IsGameWindow(const char* cls) { return !_strnicmp(cls, "gpgwndclass_", 12); }
BOOL CALLBACK AttachFound(HWND w, LPARAM) {
    char cls[64] = {};
    if (!GetClassNameA(w, cls, sizeof(cls)) || !IsGameWindow(cls)) return TRUE;
    Attach(w);
    return FALSE;
}

using Create_t = HWND(WINAPI*)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
Create_t g_create;
HWND WINAPI Create(DWORD ex, LPCSTR cls, LPCSTR title, DWORD style, int x, int y, int width, int height, HWND parent, HMENU menu, HINSTANCE inst, LPVOID data) {
    HWND w = g_create(ex, cls, title, style, x, y, width, height, parent, menu, inst, data);
    if (w && !g_window && reinterpret_cast<UINT_PTR>(cls) > 0xffff && IsGameWindow(cls)) Attach(w);
    return w;
}

int Missing = 0;
bool g_installed = false;
template <class T> void Need(T& slot, const char* name) {
    slot = Export<T>(name);
    if (!slot) { ++Missing; ds2::log().Write("ghost: export missing: %s", name); }
}
template <class T> void Want(T& slot, const char* name) {
    slot = Export<T>(name);
    if (!slot) ds2::log().Write("ghost: optional export missing: %s", name);
}

bool ResolveAll() {
    Need(g_server, "?FUBI_GetClassSingleton@Server@@CAPAV1@XZ");
    Need(g_goDb, "?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ");
    Need(g_mcp, "?FUBI_GetClassSingleton@Manager@MCP@@CAPAV12@XZ");
    Need(g_screenHero, "?GetScreenHero@Server@@QAEPAVGo@@XZ");
    Need(g_getPlacement, "?GetPlacement@Go@@QAEPAVGoPlacement@@XZ");
    Need(g_getMind, "?GetMind@Go@@QAEPAVGoMind@@XZ");
    Need(g_getAspect, "?GetAspect@Go@@QAEPAVGoAspect@@XZ");
    Need(g_getInventory, "?GetInventory@Go@@QAEPAVGoInventory@@XZ");
    Need(g_getPosition, "?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ");
    Need(g_getOrientation, "?GetOrientation@GoPlacement@@QBEABUQuat@@XZ");
    Need(g_getGoid, "?GetGoid@Go@@QBEPBUGoid_@@XZ");
    Need(g_getPlayerId, "?GetPlayerId@Go@@QBEPBUPlayerId_@@XZ");
    Need(g_templateName, "?GetTemplateName@Go@@QBEPBDXZ");
    Need(g_goOf, "?GetGo@Goid_@@ABEPAVGo@@XZ");
    Need(g_aspectPtr, "?GetAspectPtr@GoAspect@@QBEPAVAspect@nema@@XZ");
    Need(g_curChore, "?GetCurrentChore@Aspect@nema@@QBE?AW4eAnimChore@@XZ");
    Need(g_curSubAnim, "?GetCurrentSubAnim@Aspect@nema@@QBEHXZ");
    Need(g_curReqBlock, "?GetCurrentReqBlock@Aspect@nema@@QBEKXZ");
    Need(g_setInvincible, "?SSetIsInvincible@GoAspect@@QAEX_N@Z");
    Need(g_setSelectable, "?SSetIsSelectable@GoAspect@@QAEX_N@Z");
    Need(g_cloneInit, "?Init@GoCloneReq@@QAEXXZ");
    Need(g_cloneInitTemplate, "?Init@GoCloneReq@@QAEXPBD@Z");
    Need(g_cloneInitTemplatePlayer, "?Init@GoCloneReq@@QAEXPBDPBUPlayerId_@@@Z");
    Need(g_cloneStartPos, "?SetStartingPos@GoCloneReq@@QAEXABUSiegePos@@@Z");
    Need(g_cloneStartOrient, "?SetStartingOrient@GoCloneReq@@QAEXABUQuat@@@Z");
    Need(g_cloneForcePos, "?SetForcePosition@GoCloneReq@@QAEX_N@Z");
    Need(g_cloneNoFx, "?SetNoStartupFx@GoCloneReq@@QAEX_N@Z");
    Need(g_cloneClientOk, "?SetForceClientAllowed@GoCloneReq@@QAEX_N@Z");
    Need(g_sCloneGo, "?SCloneGo@GoDb@@QAEPBUGoid_@@ABUGoCloneReq@@@Z");
    Need(g_findCloneSource, "?FindCloneSource@GoDb@@QAEPBUGoid_@@PBD@Z");
    Need(g_markDelete, "?SMarkGoAndChildrenForDeletion@GoDb@@QAEXPBUGoid_@@@Z");
    Need(g_setMayAttack, "?SSetMayAttack@GoMind@@QAEX_N@Z");
    Need(g_setMayBeAttacked, "?SSetMayBeAttacked@GoMind@@QAEX_N@Z");
    Need(g_makeRequestChore, "?MakeRequest@Manager@MCP@@QAE?AW4eReqRetCode@2@PBUGoid_@@W4eRequest@2@W4eAnimChore@@KK@Z");
    Need(g_makeRequestPos, "?MakeRequest@Manager@MCP@@QAE?AW4eReqRetCode@2@PBUGoid_@@W4eRequest@2@ABUSiegePos@@W4eReqFlag@2@@Z");
    Need(g_teleport, "?RSTeleportGameObject@UIGame@@QBEPAUCookie__@FuBi@@PBUGoid_@@ABUSiegePos@@_N@Z");
    Need(g_getEquipped, "?GetEquipped@GoInventory@@QBEPAVGo@@W4eEquipSlot@@@Z");
    Need(g_autoGet, "?SAutoGet@GoInventory@@QAE_NPBUGoid_@@W4eActionOrigin@@@Z");
    Need(g_rsEquip, "?RSEquip@GoInventory@@QAEPAUCookie__@FuBi@@W4eEquipSlot@@PBUGoid_@@W4eActionOrigin@@@Z");
    Need(g_rsUnequip, "?RSUnequip@GoInventory@@QAEPAUCookie__@FuBi@@W4eEquipSlot@@W4eActionOrigin@@@Z");
    Need(g_setCustomHead, "?SSetCustomHead@GoInventory@@QAEXABV?$gpbstring@D@@@Z");
    Need(g_setSkin, "?SSetDynamicTexture@GoAspect@@QAEXW4ePlayerSkin@@PBD@Z");
    Need(g_requestName, "?ToString@@YAPBDW4eRequest@MCP@@@Z");
    {
        g_worldMap = Export<Singleton>("?FUBI_GetClassSingleton@WorldMap@@CAPAV1@XZ");
        Want(g_mapName, "?GetMapName@WorldMap@@QBEABV?$gpbstring@D@@XZ");
        Want(g_regionName, "?GetRegionNameForNode@WorldMap@@QBEABV?$gpbstring@D@@ABVdatabase_guid@siege@@@Z");
        if (!g_worldMap || !g_mapName) ds2::log().Write("ghost: hub mode needs WorldMap::GetMapName - no room can be named");
    }
    Want(g_getCommon, "?GetCommon@Go@@QAEPAVGoCommon@@XZ");
    g_uiGame = Export<Singleton>("?FUBI_GetClassSingleton@UIGame@@CAPAV1@XZ");
    if (!g_uiGame) g_uiGame = Export<Singleton>("?FUBI_GetClassSingleton@UIGame@@SAPAV1@XZ");
    if (!g_uiGame) { ++Missing; ds2::log().Write("ghost: export missing: UIGame singleton"); }
    return Missing == 0;
}

}  // namespace

namespace online {

bool GhostHubReady() { return g_cfg.hubHost[0] && g_sock != INVALID_SOCKET && g_hubAddrOk && g_roomKnown && g_lastRoomSend > -1e8 && g_ver; }

bool GhostSendEnter(const char* key, uint32_t tag, const uint8_t* fp, uint16_t rev) {
    if (!GhostHubReady() || !key || !fp || !key[0] || std::strlen(key) > 95) return false;
    EnterMsg m{};
    m.h.magic = kMagic; m.h.type = kEnter; m.h.ver = g_ver; m.h.id = g_cfg.id;
    m.rev = rev;
    std::strncpy(m.key, key, 95);
    m.tag = tag;
    std::memcpy(m.fp, fp, 48);
    SendRaw(&m, sizeof(m));
    return true;
}

bool GhostEnterInfo(uint16_t rev, EnterInfo& out) {
    if (!g_haveEnterInfo || g_enterInfo.rev != rev) return false;
    out = g_enterInfo;
    return true;
}

// Called by InstallMmo (online.cpp): at the start, or when the MMO is switched on in Options > Revival.
void InstallGhost(HMODULE self, const ds2::Ini& ini) {
    g_always = g_run = ini.Bool("Ghost", "Always", false);
    char who[32];
    ini.String("Ghost", "Id", "", who, sizeof(who));
    char env[64];
    if (GetEnvironmentVariableA("DS2GHOST_ID", env, sizeof(env))) lstrcpynA(who, env, sizeof(who));
    g_cfg.id = who[0] ? static_cast<uint32_t>(std::atoi(who)) : GetCurrentProcessId();
    ini.String("Ghost", "Name", "", g_cfg.name, sizeof(g_cfg.name));
    if (GetEnvironmentVariableA("DS2GHOST_NAME", env, sizeof(env))) lstrcpynA(g_cfg.name, env, sizeof(g_cfg.name));
    if (!g_cfg.name[0]) sprintf_s(g_cfg.name, "Hero %u", g_cfg.id);
    g_cfg.port = ini.Int("Ghost", "Port", 47900);
    g_cfg.sendMs = std::max(20, ini.Int("Ghost", "SendMs", 100));
    g_cfg.lagMs = ini.Int("Ghost", "LagMs", 150);
    g_cfg.spawnDelayMs = ini.Int("Ghost", "SpawnDelayMs", 1500);
    g_cfg.record = ini.Bool("Ghost", "Record", false);
    g_cfg.owner = ini.Bool("Ghost", "Owner", true);
    g_cfg.frameDrive = ini.Bool("Ghost", "FrameDrive", true);
    ini.String("Ghost", "Replay", "", g_cfg.replay, sizeof(g_cfg.replay));
    g_cfg.clones = ini.Int("Ghost", "Clones", 0);
    if (g_always && GetEnvironmentVariableA("DS2GHOST_HUB", env, sizeof(env))) {   // tests: host or host:port, without a sign-in
        lstrcpynA(g_cfg.hubHost, env, sizeof(g_cfg.hubHost));
        if (char* c = std::strrchr(g_cfg.hubHost, ':')) { *c = 0; g_cfg.hubPort = std::atoi(c + 1); }
    }
    g_labelsOn = ini.Bool("World", "Names", true);
    if (g_cfg.port <= 0) { ds2::log().Write("ghost: no relay port configured - off"); return; }
    GetModuleFileNameA(self, g_dir, MAX_PATH);
    if (char* s = std::strrchr(g_dir, '\\')) *s = 0;
    if (!ResolveAll()) { ds2::log().Write("ghost: %d exports missing - plugin stays off", Missing); return; }
    g_getNode = eng::At<void*(__thiscall*)(void*, const void*)>(0x6ab770);
    g_engineSlot = &eng::Slot<void*>(0xbcb288);
    if (!bridge::Install()) ds2::log().Write("ghost: people on lifts and bridges are shown where they stood before the ride");
    char trackPath[MAX_PATH];
    sprintf_s(trackPath, "%s\\ghost_track.bin", g_dir);
    if (g_cfg.record) g_trackOut = fopen(trackPath, "wb");
    if (g_cfg.replay[0]) {
        FILE* f = fopen(g_cfg.replay, "rb");
        StateMsg p;
        while (f && fread(&p, sizeof(p), 1, f) == 1) g_track.push_back(p);
        if (f) fclose(f);
    }
    if (g_always) ds2::log().Write("ghost: TEST MODE: always on, id %u name '%s', %s:%d", g_cfg.id, g_cfg.name, g_cfg.hubHost[0] ? g_cfg.hubHost : "relay 127.0.0.1", g_cfg.hubHost[0] ? g_cfg.hubPort : g_cfg.port);
    ds2::log().Write("ghost: ready: id %u name '%s' relay 127.0.0.1:%d sendMs %d lagMs %d frameDrive %d record %d replay '%s' (%zu messages) clones %d", g_cfg.id, g_cfg.name, g_cfg.port,
                     g_cfg.sendMs, g_cfg.lagMs, g_cfg.frameDrive, g_cfg.record, g_cfg.replay, g_track.size(), g_cfg.clones);
    if (g_cfg.clones > 0 && !g_track.empty()) SetClones(g_cfg.clones);
    if (g_labelsOn && !eng::Redirect(kLabelCall, kDrawLabels, reinterpret_cast<void*>(LabelsHook), "ghost: names over the heads")) g_labelsOn = false;
    g_installed = true;
    if (ds2::live::Running()) EnumThreadWindows(GetCurrentThreadId(), AttachFound, 0);      // switched on in Options > Revival: the window is there already
    else g_create = reinterpret_cast<Create_t>(ds2::HookImport("USER32.dll", "CreateWindowExA", reinterpret_cast<void*>(Create), "ghost window tick"));
    if (g_cfg.frameDrive) {
        const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Online");
        if (hub) {
            ds2::d3dhub::Callbacks cb;
            cb.name = "DS2Ghost";
            cb.priority = 300;
            cb.Frame = FrameCallback;
            DWORD have = hub->Register(&cb);
            ds2::log().Write("ghost: per-frame hook %s", (have & ds2::d3dhub::kHavePresent) ? "installed" : "NOT available - the timer drives the ghosts");
        } else ds2::log().Write("ghost: no d3d hub - the timer drives the ghosts");
    }
}

}  // namespace online

namespace frames {
bool Placed(uint32_t node) {
    uint32_t guid[6] = {node, 0, 0xFFFFFFFFu, 0xFFFFFFFFu, 0, 0};
    void* engine = g_engineSlot ? *g_engineSlot : nullptr;
    void* n = nullptr;
    return node && Valid(engine, 0x30) && SafeGetNode(engine, guid, &n) && Valid(n, 0x170) && eng::Rd<uint32_t>(n, 0x164) != 0;   // m_FrustumOwned
}
bool World(const uint32_t* node, const float* at, float* out) { return WorldOf(node, at[0], at[1], at[2], out); }
bool Into(const uint32_t* frame, const uint32_t* node, float* at, float& heading) {
    float o[3], ax[3], ay[3], az[3], w[3], f[3];
    if (!WorldOf(node, at[0], at[1], at[2], w) || !WorldOf(node, at[0] + std::sin(heading), at[1], at[2] + std::cos(heading), f)) return false;
    if (!WorldOf(frame, 0, 0, 0, o) || !WorldOf(frame, 1, 0, 0, ax) || !WorldOf(frame, 0, 1, 0, ay) || !WorldOf(frame, 0, 0, 1, az)) return false;
    auto along = [&](const float* p, const float* from, const float* a) { return (p[0] - from[0]) * (a[0] - o[0]) + (p[1] - from[1]) * (a[1] - o[1]) + (p[2] - from[2]) * (a[2] - o[2]); };
    at[0] = along(w, o, ax); at[1] = along(w, o, ay); at[2] = along(w, o, az);
    heading = std::atan2(along(f, w, ax), along(f, w, az));
    return true;
}
}  // namespace frames

namespace ghosts {

void Start(uint32_t id, const std::string& name, const std::string& host, int port) {
    if (!g_installed || g_always) return;
    Stop();
    g_cfg.id = id;
    strncpy_s(g_cfg.name, name.c_str(), _TRUNCATE);
    strncpy_s(g_cfg.hubHost, host.c_str(), _TRUNCATE);
    g_cfg.hubPort = port;
    g_roomMap[0] = g_roomArea[0] = 0;
    bridge::Forget();
    g_roomKnown = g_haveOwn = g_heroPosOk = g_sockTried = false;
    g_lastRoomRead = g_lastRoomSend = g_lastAuth = g_lastAck = g_lastWant = -1e9;
    g_ver = 0;
    g_asked = 0;
    g_lastApRead = -1e9;
    g_lastApSend = g_lastSend = -1e9;
    g_layer = g_roomPlayers = 0;
    g_run = true;
    ds2::log().Write("ghost: on: %s:%d", g_cfg.hubHost, port);
}

void Stop() {
    if (!g_run || g_always) return;
    SendBye();
    if (g_sock != INVALID_SOCKET) closesocket(g_sock);
    g_sock = INVALID_SOCKET;
    if (LocalHero()) for (auto& kv : g_ghosts) Delete(kv.second);      // else the world they stand in is gone already
    g_ghosts.clear();
    g_run = false;
    ds2::log().Write("ghost: off");
}

static const void* Make(const char* model, uint32_t node, float x, float y, float z, const float* heading) {
    void* db = g_goDb ? g_goDb() : nullptr;
    if (!db || !LocalHero() || !g_heroPosOk) return nullptr;
    uint8_t pos[0x28];
    std::memcpy(pos, g_heroPos, 0x28);
    SetF(pos, 0, x); SetF(pos, 4, y); SetF(pos, 8, z); SetU(pos, 0x10, node); SetU(pos, 0x14, 0);
    if (!NodeLoaded(pos)) return nullptr;
    if (!g_findCloneSource(db, model)) { ds2::log().Write("ghost: this game has no %s", model); return nullptr; }
    uint8_t* req = static_cast<uint8_t*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 256));
    g_cloneInit(req);
    g_cloneInitTemplate(req, model);
    g_cloneStartPos(req, pos);
    if (heading) {
        float q[4] = {0, std::sin(*heading / 2), 0, std::cos(*heading / 2)};
        g_cloneStartOrient(req, q);
    }
    g_cloneForcePos(req, true);
    const void* goid = g_sCloneGo(db, req);
    HeapFree(GetProcessHeap(), 0, req);
    return Valid(GoFromId(goid)) ? goid : nullptr;
}
const void* Monster(const char* model, uint32_t node, float x, float y, float z) { return Make(model, node, x, y, z, nullptr); }
const void* Person(const char* model, uint32_t node, float x, float y, float z, float heading) {
    const void* goid = Make(model, node, x, y, z, &heading);
    void* go = goid ? GoFromId(goid) : nullptr;
    if (!go) return nullptr;
    if (void* mind = g_getMind(go)) { g_setMayAttack(mind, false); g_setMayBeAttacked(mind, false); }
    if (void* aspect = g_getAspect(go)) g_setInvincible(aspect, true);
    return goid;
}
void Remove(const void* goid) { if (goid && GoFromId(goid) && LocalHero()) g_markDelete(g_goDb(), goid); }
void* Hero() { return LocalHero(); }

int Shown() {
    int n = 0;
    for (const auto& kv : g_ghosts) if (kv.second.goid) ++n;
    return n;
}

}  // namespace ghosts
