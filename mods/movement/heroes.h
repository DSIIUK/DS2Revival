// The party on the ground, for the features that move it (mods/movement) and the camera behind the hero (mods/camera/thirdperson.cpp).
//
// Everything goes through functions both executables export under the same names. Two conventions of the engine to know:
//   * a `Goid_ const*` argument or result is the goid VALUE (32 bits) carried as a pointer, not an address;
//   * a SiegePos is 0x28 bytes: x y z in the space of one terrain node, that node's guid at +0x10. Two nodes differ by a shift and a turn about
//     the vertical axis, so a direction is an angle IN a node, and it is carried to another node by converting two points.
#pragma once
#include "../common/patch.h"
#include <cmath>
#include <cstring>

namespace ds2::party {

constexpr float kPi = 3.14159265f, kDeg = kPi / 180.0f;

template <class T>
T Export(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }

inline bool Readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!p || !VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    return static_cast<const BYTE*>(p) + n <= static_cast<const BYTE*>(mbi.BaseAddress) + mbi.RegionSize;
}

inline float Wrap(float a) {
    while (a > kPi) a -= 2 * kPi;
    while (a < -kPi) a += 2 * kPi;
    return a;
}

struct Pos {
    float v[3];
    BYTE rest[0x28 - 12];
    const BYTE* node() const { return reinterpret_cast<const BYTE*>(this) + 0x10; }
    DWORD nodeId() const { return *reinterpret_cast<const DWORD*>(node()); }
};
static_assert(sizeof(Pos) == 0x28, "SiegePos");

using Go = void*;
using Goid = const void*;
using Mind = void*;
using Single = void*(__cdecl*)();
using Obj = void*(__fastcall*)(void* self, void* edx);
using Int = int(__fastcall*)(void* self, void* edx);
using Name = const char*(__cdecl*)(int);

struct Quat { float x, y, z, w; };

inline void* One(const char* mangled) {   // a singleton of the engine (null before the game made it)
    Single const s = Export<Single>(mangled);
    return s ? s() : nullptr;
}

// ---- who ---------------------------------------------------------------------------------------------------------------------------
inline Go FromId(Goid id) {
    static auto const f = Export<Obj>("?GetGo@Goid_@@ABEPAVGo@@XZ");
    void* const go = id && f ? f(const_cast<void*>(id), nullptr) : nullptr;
    return go && Readable(go, 0xd0) ? go : nullptr;
}
inline Goid IdOf(Go go) {
    static auto const f = Export<Obj>("?GetGoid@Go@@QBEPBUGoid_@@XZ");
    return go && f ? f(go, nullptr) : nullptr;
}
inline Mind MindOf(Go go) {
    static auto const f = Export<Obj>("?GetMind@Go@@QAEPAVGoMind@@XZ");
    return go && f ? f(go, nullptr) : nullptr;
}
inline void* PlacementOf(Go go) {
    static auto const f = Export<Obj>("?GetPlacement@Go@@QAEPAVGoPlacement@@XZ");
    return go && f ? f(go, nullptr) : nullptr;
}
inline void* AspectOf(Go go) {
    static auto const f = Export<Obj>("?GetAspect@Go@@QAEPAVGoAspect@@XZ");
    return go && f ? f(go, nullptr) : nullptr;
}
inline bool ServerLocal() {
    static auto const f = Export<bool(__cdecl*)()>("?IsServerLocal@@YA_NXZ");
    return f && f();
}

inline void* PartyManager() {
    static auto const s = Export<Single>("?FUBI_GetClassSingleton@UIPartyManager@@CAPAV1@XZ");
    return s ? s() : nullptr;
}
inline bool Alive(Go go) {
    static auto const life = Export<Int>("?GetLifeState@GoAspect@@QBE?AW4eLifeState@@XZ");
    static auto const name = Export<Name>("?ToString@@YAPBDW4eLifeState@@@Z");
    void* const a = AspectOf(go);
    const char* const n = a && life && name ? name(life(a, nullptr)) : nullptr;
    return n && !std::strncmp(n, "ls_alive", 8);
}
// UIPartyManager keeps its members in six slots (0..5); GetCharacterFromIndex has no bound of its own.
using Slot_t = Goid(__fastcall*)(void* pm, void* edx, int i);
inline Goid GuardedSlot(Slot_t f, void* pm, int i) {
    __try {
        return f(pm, nullptr, i);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}
inline Goid Slot(void* pm, int i) {
    static auto const f = Export<Slot_t>("?GetCharacterFromIndex@UIPartyManager@@QAEPBUGoid_@@H@Z");
    return f ? GuardedSlot(f, pm, i) : nullptr;
}
// Everybody in the party of this PC's player, also those without a place in the panel ([Fixes] PartySize, mods/party): the children of the player's party object.
constexpr int kMostMembers = 32;
inline int Everybody(Go* out, int room) {
    struct List { Go *first, *last; };
    using Is = bool(__fastcall*)(const void* self, void* edx);
    static auto const party = Export<Obj>("?GetScreenParty@Server@@QAEPAVGo@@XZ");
    static auto const children = Export<Obj>("?GetChildren@Go@@QBEABUGopColl@@XZ");
    static auto const member = Export<Is>("?IsScreenPartyMember@Go@@QBE_NXZ");
    void* const server = One("?FUBI_GetClassSingleton@Server@@CAPAV1@XZ");
    Go const team = server && party && children && member ? party(server, nullptr) : nullptr;
    if (!team || !Readable(team, 0xd0)) return 0;
    const List* const list = static_cast<const List*>(children(team, nullptr));
    int n = 0;
    if (list && list->first && list->last > list->first && list->last - list->first < 4096)
        for (Go* at = list->first; at < list->last && n < room; ++at)
            if (*at && Readable(*at, 0xd0) && member(*at, nullptr)) out[n++] = *at;
    return n;
}
// The character the player controls: the game's "focus" (GoDb::GetFocusGo 0x7e8892), which the keys . and , a click on a portrait and the fall of a hero change. The other two
// candidates do not follow it: UIPartyManager::GetSelectedCharacter 0x49a8b8 is the inventory's page, Server::GetScreenHero 0x821194 always the player's own hero.
inline Go Hero() {
    static auto const db = Export<Single>("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ");
    static auto const focus = Export<Obj>("?GetFocusGo@GoDb@@QBEPBUGoid_@@XZ");
    static auto const server = Export<Single>("?FUBI_GetClassSingleton@Server@@CAPAV1@XZ");
    static auto const screenHero = Export<Obj>("?GetScreenHero@Server@@QAEPAVGo@@XZ");
    void* const d = db ? db() : nullptr;
    if (Goid const id = d && focus ? focus(d, nullptr) : nullptr) {
        void* const pm = PartyManager();
        for (int i = 0; pm && i < 6; ++i)   // (one of the party, not a monster a cheat or a script put in focus)
            if (Slot(pm, i) == id)
                if (Go const go = FromId(id)) return go;
        Go all[kMostMembers];   // (a member without a place gets one a frame after it was chosen)
        const int n = Everybody(all, kMostMembers);
        for (int i = 0; i < n; ++i)
            if (IdOf(all[i]) == id) return all[i];
    }
    void* const sv = server ? server() : nullptr;
    Go const go = sv && screenHero ? screenHero(sv, nullptr) : nullptr;
    return go && Readable(go, 0xd0) ? go : nullptr;
}
// The other living members of the party, in the order of the panel, then those without a place in it; returns how many were written to out.
inline int Others(Go hero, Go (&out)[kMostMembers]) {
    int n = 0;
    void* const pm = PartyManager();
    for (int i = 0; pm && i < 6; ++i) {
        Go const go = FromId(Slot(pm, i));
        if (go && go != hero && Alive(go)) out[n++] = go;
    }
    Go all[kMostMembers];
    const int placed = n, k = Everybody(all, kMostMembers);
    for (int i = 0; i < k && n < kMostMembers; ++i) {
        bool have = all[i] == hero || !Alive(all[i]);
        for (int j = 0; j < placed; ++j) have |= out[j] == all[i];
        if (!have) out[n++] = all[i];
    }
    return n;
}

// ---- what they do -----------------------------------------------------------------------------------------------------------------
// The front job of a character's mind. A player who joined does not know the jobs of its own party (they run on the host): "" then.
inline const char* Job(Go go) {
    static auto const jat = Export<Int>("?GetFrontActionJat@GoMind@@QBE?AW4eJobAbstractType@@XZ");
    static auto const name = Export<Name>("?ToString@@YAPBDW4eJobAbstractType@@@Z");
    Mind const m = MindOf(go);
    const char* const n = m && jat && name ? name(jat(m, nullptr)) : nullptr;
    return !n || !*n || *n == '?' || !std::strcmp(n, "jat_invalid") ? "" : n;
}
inline const char* Chore(Go go) {   // the animation, known on every machine
    static auto const body = Export<Obj>("?GetAspectPtr@GoAspect@@QBEPAVAspect@nema@@XZ");
    static auto const chore = Export<Int>("?GetCurrentChore@Aspect@nema@@QBE?AW4eAnimChore@@XZ");
    static auto const name = Export<Name>("?ToString@@YAPBDW4eAnimChore@@@Z");
    void* const a = AspectOf(go);
    void* const b = a && body ? body(a, nullptr) : nullptr;
    const char* const n = b && chore && name ? name(chore(b, nullptr)) : nullptr;
    return n ? n : "";
}
inline bool Moves(const char* job) { return !std::strcmp(job, "jat_move"); }
// jat_guard: with the party's order to stand guard every companion has this job all the time. A guard that fights gets the attack in front of it (job_guard.skrit, QP_FRONT).
inline bool Idles(const char* job) { return !*job || !std::strcmp(job, "jat_fidget") || !std::strcmp(job, "jat_stop") || !std::strcmp(job, "jat_none") || !std::strcmp(job, "jat_guard"); }
// Fighting, talking, using something: an order that is neither walking nor standing about.
inline bool Occupied(Go go) {
    const char* const job = Job(go);
    if (*job) return !Moves(job) && !Idles(job);
    const char* const c = Chore(go);
    return std::strstr(c, "attack") || std::strstr(c, "magic") || std::strstr(c, "cast");
}

// A fight that goes on until the enemy is dead: when to give the attack order again on the PC of a player who joined. The job reads empty there, so the animation has to tell, and an order
// that comes while a blow is under way starts that blow anew and none ever lands (measured: 45 s without one hit at an order every 0.3 s). With the game's own Auto-Attack option
// (GoBits "attr:autoattack") the host goes on by itself, and the pause between two blows looks like standing about. mods/gameplay/autoengage.cpp waits in the same way.
struct AttackAgain {
    DWORD ordered = 0, idle = 0;
    bool acted = false;
    void Ordered(DWORD now) { *this = AttackAgain(); ordered = now; }
    bool Due(Go hero, DWORD now) {   // to be asked every frame
        const char* const c = Chore(hero);
        if (_stricmp(c, "chore_default") && _stricmp(c, "chore_fidget")) { idle = 0; acted = true; return false; }
        if (!idle) idle = now ? now : 1;
        return acted ? now - idle >= (AutoOption(hero) ? 2000u : 100u) : now - ordered >= 1000;
    }
    static bool AutoOption(Go hero) {
        static auto const bits = Export<Single>("?FUBI_GetClassSingleton@GoBits@@SAPAV1@XZ");
        static auto const bit = Export<bool(__fastcall*)(const void*, void*, Goid, const char*, bool)>("?GetGoBitBool@GoBits@@QBE_NPBUGoid_@@PBD_N@Z");
        void* const b = bits ? bits() : nullptr;
        return b && bit && bit(b, nullptr, IdOf(hero), "attr:autoattack", false);
    }
};

// ---- where ------------------------------------------------------------------------------------------------------------------------
inline bool PosOf(Go go, Pos* out) {
    static auto const f = Export<Obj>("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ");
    void* const pl = PlacementOf(go);
    const void* const p = pl && f ? f(pl, nullptr) : nullptr;
    if (!p || !Readable(p, sizeof(Pos))) return false;
    std::memcpy(out, p, sizeof(Pos));
    return std::isfinite(out->v[0]) && std::isfinite(out->v[2]);
}
// ConvertSiegePosToNode does nothing, silently, when either node is not loaded: the guid tells.
inline bool ToNode(Pos* p, const BYTE* node) {
    static auto const f = Export<void(__cdecl*)(void*, const void*)>("?ConvertSiegePosToNode@@YAXAAUSiegePos@@ABVdatabase_guid@siege@@@Z");
    if (!std::memcmp(p->node(), node, 0x18)) return true;
    if (!f) return false;
    f(p, node);
    return !std::memcmp(p->node(), node, 0x18) && std::isfinite(p->v[0]) && std::isfinite(p->v[2]);
}
// to - from on the ground, in the space of from's node.
inline bool Between(const Pos& from, Pos to, float* x, float* z) {
    if (!ToNode(&to, from.node())) return false;
    *x = to.v[0] - from.v[0];
    *z = to.v[2] - from.v[2];
    return true;
}
inline float Distance(const Pos& a, const Pos& b) {   // horizontal metres; a large number when it cannot be told
    float x, z;
    return Between(a, b, &x, &z) ? std::sqrt(x * x + z * z) : 1e6f;
}
inline Pos Ahead(const Pos& from, float yaw, float metres) {   // yaw = atan2(x, z) in from's node
    Pos p = from;
    p.v[0] += std::sin(yaw) * metres;
    p.v[2] += std::cos(yaw) * metres;
    return p;
}
// A direction seen at `at` (an angle in its node), as an angle in another node.
inline bool YawInNode(float yaw, const Pos& at, const BYTE* node, float* out) {
    Pos a = at, b = Ahead(at, yaw, 1.0f);
    if (!ToNode(&a, node) || !ToNode(&b, node)) return false;
    *out = std::atan2(b.v[0] - a.v[0], b.v[2] - a.v[2]);
    return true;
}
// Which way the body faces, in its own node (an orientation about the vertical axis: y = sin, w = cos of half the angle).
inline bool FaceOf(Go go, float* yaw) {
    static auto const f = Export<Obj>("?GetOrientation@GoPlacement@@QBEABUQuat@@XZ");
    void* const pl = PlacementOf(go);
    const Quat* const q = pl && f ? static_cast<const Quat*>(f(pl, nullptr)) : nullptr;
    if (!q || !Readable(q, sizeof(Quat)) || q->y * q->y + q->w * q->w < 1e-6f) return false;
    *yaw = Wrap(2.0f * std::atan2(q->y, q->w));
    return true;
}
// The terrain under a point, with the node it really lies in (the planner refuses a point whose node does not contain it). A player who joined has
// incomplete node data, on which the ray can fault: guarded.
using Hit_t = bool(__cdecl*)(const void* from, const void* to, void* hit, void* normal);
inline unsigned g_groundFaults = 0;
inline bool GuardedHit(Hit_t f, const Pos* a, const Pos* b, Pos* r, float* n) {
    __try {
        return f(a, b, r, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ++g_groundFaults;
        return false;
    }
}
inline bool HostGround(const Pos& at, Pos* out) {   // never on a joiner: the same ray for the camera crashed the game there
    static auto const hit = Export<Hit_t>("?HitTestTerrain@@YA_NABUSiegePos@@0AAU1@AAUvector_3@@@Z");
    Pos a = at, b = at, r;
    std::memset(&r, 0, sizeof(r));
    float n[3] = {0, 0, 0};
    a.v[1] += 3.0f;
    b.v[1] -= 3.0f;
    if (!hit || !GuardedHit(hit, &a, &b, &r, n)) return false;
    if (!std::isfinite(r.v[0]) || !std::isfinite(r.v[1]) || !std::isfinite(r.v[2])) return false;
    *out = r;
    return true;
}

// How far the character can walk straight towards a point: WorldPathFinder::FindLinePath (0x938205, src/world/world_path_finder.cpp) follows the line over the walkable ground and gives
// its last point. It asks only the terrain, which a player who joined has loaded too. Guarded like the ray above.
using Line_t = bool(__fastcall*)(void* finder, void* edx, Go go, const void* to, void* end);
inline bool GuardedLine(Line_t f, void* finder, Go go, const Pos* to, Pos* end) {
    __try {
        return f(finder, nullptr, go, to, end);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ++g_groundFaults;
        return false;
    }
}
inline bool Line(Go go, const Pos& to, Pos* end) {
    static auto const f = Export<Line_t>("?FindLinePath@WorldPathFinder@@QAE_NPBVGo@@ABUSiegePos@@AAU3@@Z");
    void* const finder = One("?FUBI_GetClassSingleton@WorldPathFinder@@CAPAV1@XZ");
    Pos r;
    std::memset(&r, 0, sizeof(r));
    if (!f || !finder || !GuardedLine(f, finder, go, &to, &r)) return false;
    if (!std::isfinite(r.v[0]) || !std::isfinite(r.v[1]) || !std::isfinite(r.v[2])) return false;
    *end = r;
    return true;
}

// Is there walkable ground at this place? On a joiner: can `from` walk there in a straight line?
inline bool Ground(Go from, const Pos& at, Pos* out) {
    if (ServerLocal()) return HostGround(at, out);
    Pos end;
    if (!Line(from, at, &end) || Distance(end, at) > 0.5f) return false;
    *out = end;
    return true;
}

// ---- orders -----------------------------------------------------------------------------------------------------------------------
// Requests to the machine that runs the game: the same for a host and for a player who joined. Given to the mind and not through the click commands
// (commands.skrit): those also speak the hero's "order_move" line at every call.
constexpr int kClear = 5, kUser = 1;   // eQPlace QP_CLEAR, eActionOrigin AO_USER: what a click gives
inline bool OrderMove(Go go, const Pos& to) {
    static auto const f = Export<bool(__fastcall*)(void*, void*, const void*, int, int)>("?RSMove@GoMind@@QAE_NABUSiegePos@@W4eQPlace@@W4eActionOrigin@@@Z");
    Mind const m = MindOf(go);
    return m && f && f(m, nullptr, &to, kClear, kUser);
}
inline void OrderStop(Go go) {
    static auto const f = Export<void(__fastcall*)(void*, void*, int)>("?RSStop@GoMind@@QAEXW4eActionOrigin@@@Z");
    Mind const m = MindOf(go);
    if (m && f) f(m, nullptr, kUser);
}

}  // namespace ds2::party
