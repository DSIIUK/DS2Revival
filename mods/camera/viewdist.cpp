// [Camera] ViewDistance (DS2Widescreen): load the world further out than the game does, without making anything there active.
// See docs/handoff/view-distance.md (findings, measurements) and docs/architecture/camera.md.
//
// The game loads the nodes and creates the objects inside each player's world frustum (the map's world_frustum_radius, 45 m). The
// objects are simulated (AI, triggers, elevators, multiplayer sync) only when their frustum is in the GoDb's active word: a frustum the
// engine knows but GoDb does not loads the land and the objects and leaves them idle; the game itself has one of these for every
// companion of a human party. So this adds ONE more engine frustum, bigger than the party's, centred on the same place, and never
// gives it to GoDb:
//   * made with the engine's own frustum factory (siege engine, new id), sized with the frustum's size setter, placed with its position
//     setter from the SiegePos the party's frustum keeps (the party's frustum is moved by the leader's placement; ours has no owner, so
//     it is re-placed here whenever that position changes);
//   * created after the world has been entered (and a short settle), only in single player (the server owns Go creation in multiplayer);
//   * released through the engine's own release (the one WorldTerrain uses for a frustum, deferred delete) as soon as the game is not
//     interactive in the world: a loading screen, a save load, a teleport, a cutscene, a menu, leaving the map. The game deletes
//     frustums itself on a map change too; a frustum that is no longer the object we made (looked up by id) is dropped without release.
// Steam v2.3 only: the functions are found by short byte signatures (no copied code); anything else (Broken World) logs SKIP.
#include "../common/patch.h"
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {

// ---- the engine's frustum functions (thiscall, all found by signature) ------------------------------------------------------
using Lookup_t = BYTE*(__fastcall*)(void* engine, void* edx, DWORD id);                   // frustum object for an id bit, or null
using Create_t = DWORD(__fastcall*)(void* engine, void* edx, DWORD id);                   // id 0: a new frustum, returns its id bit
using Release_t = void(__fastcall*)(void* engine, void* edx, DWORD id, BYTE immediate);   // the WorldTerrain release: immediate 0 = deferred delete
using Size_t = void(__fastcall*)(BYTE* frustum, void* edx, float width, float depth, float height);
using Place_t = void(__fastcall*)(BYTE* frustum, void* edx, const void* siegePos);        // the position setter, takes a 40-byte SiegePos
using ScreenFrustum_t = DWORD(__fastcall*)(void* godb, void* edx);                        // the screen player's frustum bit
using Singleton_t = void*(__cdecl*)();
using Multi_t = unsigned char(__cdecl*)();
using StateOf_t = int(__fastcall*)(void* ws, void* edx);
using Interactive_t = unsigned char(__cdecl*)(int state);

Lookup_t g_lookup;
Create_t g_create;
Release_t g_release;
Size_t g_size;
Place_t g_place;
ScreenFrustum_t g_screen;
Singleton_t g_engine, g_godb, g_worldState;
Multi_t g_isMulti;
StateOf_t g_currentState;
Interactive_t g_interactive;

// frustum object layout (read in docs/handoff/view-distance.md)
constexpr DWORD kId = 0x08, kPos = 0x10, kWidth = 0x98, kHeight = 0x9c, kDepth = 0xa0, kInterest = 0xa4, kSiegePos = 0x38, kSiegePosSize = 0x28;

float g_wanted = 0;   // metres, 0 = off
bool g_ok = false;

// state
DWORD g_id = 0;
BYTE* g_obj = nullptr;
BYTE g_lastPos[kSiegePosSize];
float g_lastRadius = 0;
DWORD g_lastPlace = 0;   // GetTickCount of the last re-placement, 0 = place at once
int g_inWorld = 0;      // frames in a row the world has been interactive
bool g_mpLogged = false;
int g_moves = 0;
int g_wait = 0, g_failures = 0;   // a refused create is tried again after a while (the engine refuses during some loads)

float Rf(const BYTE* p, DWORD off) { return *reinterpret_cast<const float*>(p + off); }

bool Valid(void* engine) {
    if (!g_id) return false;
    BYTE* o = g_lookup(engine, nullptr, g_id);
    return o && o == g_obj && *reinterpret_cast<const DWORD*>(o + kId) == g_id;
}

void Drop(void* engine, const char* why, bool release) {
    if (!g_id) return;
    if (release && Valid(engine)) {
        g_release(engine, nullptr, g_id, 0);
        ds2::log().Write("ViewDistance: frustum %#lx released (%s)", g_id, why);
    } else {
        ds2::log().Write("ViewDistance: frustum %#lx not ours any more (%s)", g_id, why);
    }
    g_id = 0;
    g_obj = nullptr;
    g_lastRadius = 0;
}

void Step() {
    void* ws = g_worldState();
    void* engine = g_engine();
    void* godb = g_godb();
    if (!ws || !engine || !godb) return;
    bool multi = g_isMulti() != 0;
    bool live = !multi && (g_interactive(g_currentState(ws, nullptr)) & 0xFF) != 0;
    if (multi && !g_mpLogged) {
        g_mpLogged = true;
        ds2::log().Write("ViewDistance: multiplayer session, off (the world is loaded as the game does)");
    }
    if (!multi) g_mpLogged = false;
    if (g_id && !Valid(engine)) Drop(engine, "the game removed it", false);
    if (!live) {
        static int shown = 0;
        if (g_inWorld && shown++ < 20) ds2::log().Detail("ViewDistance: world not interactive (state %d, multi %d)", g_currentState(ws, nullptr), multi ? 1 : 0);
        g_inWorld = 0;
        if (g_id) Drop(engine, multi ? "multiplayer session" : "not in the world", true);
        return;
    }
    if (++g_inWorld < 45) return;   // a short settle after the world became interactive
    DWORD screen = g_screen(godb, nullptr);
    screen &= 0u - screen;   // the player's word can hold several frustum bits (hero + companion = 0x3): the first is the hero's
    BYTE* real = screen ? g_lookup(engine, nullptr, screen) : nullptr;
    if (!real || screen == g_id) {
        static int shown = 0;
        if (shown++ < 3) ds2::log().Detail("ViewDistance: no party frustum yet (screen frustum %#lx)", screen);
        return;
    }
    float radius = Rf(real, kWidth);
    if (!(radius > 1.0f) || !(g_wanted > radius + 1.0f)) {
        if (g_id) Drop(engine, "not larger than the game's", true);
        return;
    }
    if (!g_id) {
        if (g_wait > 0) {
            --g_wait;
            return;
        }
        DWORD id = g_create(engine, nullptr, 0);
        BYTE* o = id ? g_lookup(engine, nullptr, id) : nullptr;
        if (!o) {
            if (++g_failures <= 3) ds2::log().Write("ViewDistance: the engine made no frustum (%#lx), trying again in a while", id);
            g_wait = 120;
            return;
        }
        g_failures = 0;
        g_id = id, g_obj = o;
        std::memset(g_lastPos, 0, sizeof(g_lastPos));
        g_lastRadius = 0;
        g_lastPlace = 0;
        ds2::log().Write("ViewDistance: frustum %#lx made around the party's (%.0f m instead of the game's %.0f m)", id, g_wanted, radius);
    }
    // The party's SiegePos bytes differ from frame to frame even when the party stands still, so the engine's position setter (which
    // re-evaluates the frustum's nodes) is called at most every 200 ms; a freshly made frustum is placed at once (g_lastPlace = 0).
    DWORD now = GetTickCount();
    if ((!g_lastPlace || now - g_lastPlace >= 200) && std::memcmp(g_lastPos, real + kSiegePos, kSiegePosSize) != 0) {
        g_lastPlace = now ? now : 1;
        std::memcpy(g_lastPos, real + kSiegePos, kSiegePosSize);
        g_place(g_obj, nullptr, g_lastPos);
        if (g_moves++ < 40 || g_moves % 100 == 0)
            ds2::log().Detail("ViewDistance: frustum %#lx placed at %.1f %.1f %.1f (party's frustum there)", g_id,
                              Rf(g_obj, kPos), Rf(g_obj, kPos + 4), Rf(g_obj, kPos + 8));
    }
    if (g_lastRadius != g_wanted) {
        g_lastRadius = g_wanted;
        g_size(g_obj, nullptr, g_wanted, Rf(real, kDepth), Rf(real, kHeight));
        *reinterpret_cast<float*>(g_obj + kInterest) = Rf(real, kInterest);
    }
}

}  // namespace

namespace widescreen::viewdist {

// [Camera] ViewDistance=M : metres of the world frustum around the party (the game's own is 45); empty = off.
static void Parse(const char* v) {
    g_wanted = 0;
    float m = static_cast<float>(std::atof(v));
    if (!(m > 0)) return;
    if (m <= 46.0f) {
        ds2::log().Write("ViewDistance=%.0f is not larger than the game's 45 m: off", m);
        return;
    }
    g_wanted = m > 90.0f ? 90.0f : m;
}

void Configure(const ds2::Ini& ini) {
    char v[32];
    ini.String("Camera", "ViewDistance", "", v, sizeof(v));
    Parse(v);
}

bool Wanted() { return g_wanted > 0; }

// Finds the engine functions; call once the exe is ready (Steam v2.3 signatures).
void Resolve() {
    if (!g_wanted) return;
    if (ds2::ExeKind() == ds2::Exe::BrokenWorld) {   // the frustum layout and the signatures were read and tested in the Steam exe only
        ds2::log().Write("SKIP camera: ViewDistance (Dungeon Siege II only, not tested in Broken World)");
        g_wanted = 0;
        return;
    }
    HMODULE exe = GetModuleHandleA(nullptr);
    g_engine = reinterpret_cast<Singleton_t>(GetProcAddress(exe, "?FUBI_GetClassSingleton@SiegeEngine@siege@@CAPAV12@XZ"));
    g_godb = reinterpret_cast<Singleton_t>(GetProcAddress(exe, "?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"));
    g_worldState = reinterpret_cast<Singleton_t>(GetProcAddress(exe, "?FUBI_GetClassSingleton@WorldState@@CAPAV1@XZ"));
    g_isMulti = reinterpret_cast<Multi_t>(GetProcAddress(exe, "?IsMultiPlayer@@YA_NXZ"));
    g_currentState = reinterpret_cast<StateOf_t>(GetProcAddress(exe, "?GetCurrentState@WorldState@@QBE?AW4eWorldState@@XZ"));
    g_interactive = reinterpret_cast<Interactive_t>(GetProcAddress(exe, "?IsInGameInteractive@@YA_NW4eWorldState@@@Z"));
    g_lookup = reinterpret_cast<Lookup_t>(ds2::FindUnique("55 8B EC 8B 45 08 57 33 FF 85 C0"));
    g_create = reinterpret_cast<Create_t>(ds2::FindUnique("55 8B EC 57 8B F9 8A 87 D8 00 00 00"));
    g_size = reinterpret_cast<Size_t>(ds2::FindUnique("55 8B EC 83 EC 0C D9 45 08 D9 81 98 00 00 00"));
    g_place = reinterpret_cast<Place_t>(ds2::FindUnique("55 8B EC 83 EC 4C A1 ?? ?? ?? ?? 53 8B D9 89 45 FC"));
    g_screen = reinterpret_cast<ScreenFrustum_t>(ds2::FindUnique("53 56 8B 35 ?? ?? ?? ?? 8B D9"));
    g_release = reinterpret_cast<Release_t>(ds2::FindUnique("55 8B EC 56 8B F1 8A 86 D8 00 00 00"));
    g_ok = g_engine && g_godb && g_worldState && g_isMulti && g_currentState && g_interactive && g_lookup && g_create && g_size && g_place &&
           g_screen && g_release;
    if (g_ok) ds2::log().Write("ViewDistance: %.0f m around the party (a passive frustum: loads, never active; off in multiplayer)", g_wanted);
    else {
        ds2::log().Write("SKIP camera: ViewDistance (frustum functions not found: engine %p lookup %p create %p size %p place %p screen %p release %p)",
                         g_engine, g_lookup, g_create, g_size, g_place, g_screen, g_release);
        g_wanted = 0;
    }
}

// The engine fills lazily loaded resource views from its own access-violation handler further up the stack, and creating or moving
// a frustum loads nodes: such a fault (on reserved or no-access memory) is normal and must reach the engine, not this handler.
int Filter(EXCEPTION_POINTERS* e) {
    const EXCEPTION_RECORD* r = e->ExceptionRecord;
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
        MEMORY_BASIC_INFORMATION mbi = {};
        if (VirtualQuery(reinterpret_cast<const void*>(r->ExceptionInformation[1]), &mbi, sizeof(mbi)) &&
            (mbi.State == MEM_RESERVE || (mbi.State == MEM_COMMIT && (mbi.Protect & PAGE_NOACCESS))))
            return EXCEPTION_CONTINUE_SEARCH;
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

// The setting while the game runs. `hooked` = the camera update hook (which calls OnFrame) is in place. 1 = applied, -1 = next start.
int ApplyLive(const char* value, bool hooked) {
    Parse(value);
    if (g_wanted && !hooked) return -1;
    if (g_wanted && !g_ok) Resolve();
    ds2::log().Write("ViewDistance changed live to %.0f m (0 = the game's)", g_wanted);
    return 1;   // (in Broken World Resolve leaves it off, as at every start)
}

// Once per frame, from the main camera's update (main thread).
void OnFrame() {
    if (!g_ok || (!g_wanted && !g_id)) return;   // switched off with our frustum still there: one more step releases it
    __try {
        Step();
    } __except (Filter(GetExceptionInformation())) {
        ds2::log().Write("ViewDistance: exception in the frame step, off for this session");
        g_wanted = 0;
        g_id = 0;
        g_obj = nullptr;
    }
}

}  // namespace widescreen::viewdist
