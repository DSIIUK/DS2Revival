// DS2Fixes: a teleport ends when the new area is loaded, not after a fixed ten seconds ([Fixes] FastTeleport).
//
// Town portals and teleporters show their effect for exactly 10 s (UITeleport, +0x18), on every PC. Two things make it that long:
//
// 1. The clock. The new area is loaded in a circle around the arrival point that grows with the time passed, and reaches its full size when the ten
//    seconds are over; 1.5 s before that the game begins the arrival effect.
// 2. The loading thread. After every small batch of files it sleeps for 50 ms, 20 batches a second at best, and is idle for most of the ten seconds.
//    Often it is not even done on arrival: objects and textures then appear in front of the player.
//
// Here the circle has its full size after half a second, the loading thread does not rest while a teleport is on, and the arrival effect begins as soon as
// the area stands. It is as long as before (1.5 s) and waits for the last files at its end. The game's ten seconds stay the limit. (The batches keep their
// size: with larger ones the main thread waits for the loader's locks, up to half a second.)
//
// In a multiplayer game every traveller has an entry and an area of their own, and the host's clock ends each trip. So the host's own trips are as short as in
// single player. Another player's trip keeps the game's time: the host cannot see whether that PC has loaded its area. (While both are under way both do, the
// length is one number for all.) Teleports with a travel picture of their own (they have a name and a time of their own) are not touched either.
#include "../common/plugin.h"
#include "../common/framelimit.h"

namespace {

constexpr float kGrow = 0.5f;       // seconds until the circle has its full size
constexpr float kArrival = 1.5f;    // the arrival effect, as in the game (its sound's length times the clock's rate, at least 1.55)
constexpr float kLastFiles = 0.3f;  // what is left of it, at least, once the last file is there

struct Teleport {           // one traveller (0xC0 bytes)
    BYTE* At(int offset) { return reinterpret_cast<BYTE*>(this) + offset; }
    DWORD Player() { return *reinterpret_cast<DWORD*>(At(0x00)); }
    DWORD Frustum() { return *reinterpret_cast<DWORD*>(At(0x04)); }
    const char* Name() { return *reinterpret_cast<const char**>(At(0x98)); }
    float OwnTime() { return *reinterpret_cast<float*>(At(0x9C)); }
    double Elapsed() { return *reinterpret_cast<double*>(At(0xB0)); }
    bool Arriving() { return *At(0xBA) != 0; }
    float Rate() { return *reinterpret_cast<float*>(At(0xBC)); }
};
constexpr int kTeleportSize = 0xC0;

struct Screen {             // UITeleport
    BYTE *first, *end;      // the travellers
    float& Total() { return *reinterpret_cast<float*>(reinterpret_cast<BYTE*>(this) + 0x18); }
    float& EndSound() { return *reinterpret_cast<float*>(reinterpret_cast<BYTE*>(this) + 0x23A64); }
};

struct Area {               // siege::SiegeFrustum
    BYTE pad[0x61];
    bool changed;           // +0x61: its nodes have to be gone through again
    BYTE pad62[0x2E];
    int missing;            // +0x90: nodes it still waits for
};

using Update_t = bool(__fastcall*)(Screen*, void*, bool*);
using SetSize_t = void(__fastcall*)(Area*, void*, float, float, float);
using Ask_t = bool(__cdecl*)();
using LocalPlayer_t = BYTE*(__fastcall*)(void*);
Update_t g_update;
SetSize_t g_setSize;
Ask_t g_isMultiPlayer, g_isServerLocal;
LocalPlayer_t g_localPlayer;   // Server::GetLocalHumanPlayer: +8 = the player's number
void** g_server;
BYTE** g_loader;            // siege::LoadMgr: +0x24 orders waiting
BYTE** g_app;               // AppModule: the frame limit (framelimit.h)

struct {
    bool on = false;        // this Update is ours
    float total = 0;        // the length it is given
    DWORD trip = 0;         // its frustum's number: another one is another teleport
    double last = 0;        // the clock at the last Update
    double asked = -1;      // the arrival effect began
    int still = 0;          // Updates in a row with nothing to load
    Area* area = nullptr;
    int waitingAtArrival = 0;
} g_now;

// What is changed outside of the teleport itself, for as long as it takes. Both threads and the settings page come here: only under the lock.
SRWLOCK g_lock = SRWLOCK_INIT;
bool g_enabled = false;     // the setting
volatile bool g_hurry = false;   // the loading thread does not rest
DWORD g_seen = 0;           // the last Update of ours; the loading thread puts everything back when there was none for a while (the game was left)
LONG g_cap = 0;             // the frame limit, while it is lifted

int Waiting() { return *g_loader ? *reinterpret_cast<int*>(*g_loader + 0x24) : 0; }

// The area grows by one ring of nodes per frame: at 60 frames a second that takes seconds. So there is no cap until the area stands (the picture stands
// still then, and a frame that is not shown costs nothing). Behind that the cap is in place again: a main thread that never waits keeps the loading
// thread from the graphics card, and the rest of the files take twice as long.
void LiftCap(bool lift) {   // (under the lock)
    namespace limit = ds2::framelimit;
    if (lift == (g_cap != 0) || limit::Get(*g_app) < 0) return;
    const LONG none = limit::Bits(limit::kNoLimit);   // (never 0: the game would wait forever)
    if (lift) g_cap = InterlockedExchange(limit::Raw(*g_app), none);
    else InterlockedCompareExchange(limit::Raw(*g_app), g_cap, none), g_cap = 0;   // (the player may have chosen another one meanwhile)
}

void Hurry(bool hurry, bool lift) {
    AcquireSRWLockExclusive(&g_lock);
    if (hurry) g_seen = GetTickCount();
    g_hurry = hurry && g_enabled;
    LiftCap(lift && g_enabled);
    ReleaseSRWLockExclusive(&g_lock);
}

// Not our teleport, or none. The hurry goes on for one second (LoaderRest ends it): what wakes up when the hero arrives asks for more files.
void Leave() {
    AcquireSRWLockExclusive(&g_lock);
    LiftCap(false);
    ReleaseSRWLockExclusive(&g_lock);
}

// The loading thread, behind each batch.
void __stdcall LoaderRest(DWORD ms) {
    if (g_hurry) {
        AcquireSRWLockExclusive(&g_lock);
        if (GetTickCount() - g_seen > 1000) LiftCap(false), g_hurry = false;
        ReleaseSRWLockExclusive(&g_lock);
    }
    Sleep(!g_hurry ? ms : Waiting() ? 0 : 1);
}

void __fastcall SetSize(Area* area, void*, float a, float b, float c) {
    if (g_now.on) {
        g_now.area = area;
        const double e = g_now.last, part = (std::min)(1.0, e / g_now.total), wanted = (std::min)(1.0, e / kGrow);
        if (part > 1e-4 && wanted > part) {
            const float f = static_cast<float>(wanted / part);
            a *= f, b *= f, c *= f;
        }
    }
    g_setSize(area, nullptr, a, b, c);
}

// The trip of the player at this PC, and this PC decides when it ends.
bool Ours(Teleport* t) {
    if (!g_isMultiPlayer()) return true;
    if (!g_isServerLocal() || !*g_server) return false;
    BYTE* me = g_localPlayer(*g_server);
    return me && *reinterpret_cast<DWORD*>(me + 8) == t->Player();
}

bool __fastcall Update(Screen* s, void*, bool* drawn) {
    Teleport* t = reinterpret_cast<Teleport*>(s->first);
    const float total = s->Total(), sound = s->EndSound();
    // (Longer than the game's own ten seconds: something is stuck, and everything is as in the game again.)
    if (s->end - s->first != kTeleportSize || *t->Name() || t->OwnTime() > 1e-4f || t->Elapsed() > total + 1 || !Ours(t)) {
        Leave();
        g_now = {};
        return g_update(s, nullptr, drawn);
    }
    const double e = t->Elapsed();
    if (!g_now.on || e < g_now.last || g_now.trip != t->Frustum()) {   // a new one
        g_now = {};
        g_now.on = true, g_now.total = total, g_now.trip = t->Frustum();
    }
    g_now.last = e;
    const int waiting = Waiting();
    const bool stands = g_now.area && e >= kGrow && !g_now.area->changed && !g_now.area->missing;
    g_now.still = stands ? g_now.still + 1 : 0;
    if (g_now.asked < 0 && g_now.still >= 3) {   // the area stands: arrive
        g_now.asked = e, g_now.waitingAtArrival = waiting;
        g_now.total = (std::min)(total, static_cast<float>(e) + kArrival);
    }
    if (g_now.asked >= 0) {
        if (waiting) g_now.total = (std::min)(total, (std::max)(g_now.total, static_cast<float>(e) + kLastFiles));
        s->Total() = g_now.total;
        if (!t->Arriving()) s->EndSound() = (std::max)(sound, (kArrival + 0.1f) / (std::max)(0.05f, t->Rate()));   // (the game begins the effect this long before the end)
    }
    Hurry(true, g_now.asked < 0);
    const bool r = g_update(s, nullptr, drawn);
    s->Total() = total, s->EndSound() = sound;
    if (s->end == s->first) {
        Leave();
        ds2::log().Detail("teleport: the area stood after %.2f s (%d files to go), arrived after %.2f s (%d to go)", g_now.asked, g_now.waitingAtArrival, e, Waiting());
    }
    return r;
}

}  // namespace

void InstallFastTeleport() {
    const DWORD update = ds2::FindUnique("55 8B EC 81 EC DC 00 00 00 A1 ?? ?? ?? ?? 83 65 A8 00 53 56 57 89 45 FC 8B D9 E8");
    const DWORD size = ds2::FindUnique("D9 1C 24 E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 0F 84 ?? ?? ?? ?? 80 BE BA 00 00 00 00");       // fstp [esp]; call SetSize; IsServerLocal
    const DWORD rest = ds2::FindUnique("8B 15 ?? ?? ?? ?? 8A 42 6C 88 45 E7 3A C3 75 ?? 6A 32 FF 15");                              // ... push 50; call Sleep
    const DWORD own = ds2::FindUnique("84 C0 75 16 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B 0E 3B 48 08 0F 85");   // is it the local player's? mov ecx, [Server]; call GetLocalHumanPlayer
    g_isMultiPlayer = reinterpret_cast<Ask_t>(GetProcAddress(GetModuleHandleA(nullptr), "?IsMultiPlayer@@YA_NXZ"));
    g_isServerLocal = reinterpret_cast<Ask_t>(GetProcAddress(GetModuleHandleA(nullptr), "?IsServerLocal@@YA_NXZ"));
    if (!update || !size || !rest || !own || !g_isMultiPlayer || !g_isServerLocal) {
        ds2::log().Write("SKIP FastTeleport: the game's code was not found (%08lX %08lX %08lX %08lX, different exe build?)", update, size, rest, own);
        return;
    }
    const DWORD app = rest - 0x26;   // mov eax, [app]; cmp [eax+64], ebx: is the game active?
    if (*reinterpret_cast<BYTE*>(app) != 0xA1 || std::memcmp(reinterpret_cast<void*>(app + 5), "\x39\x58\x64", 3) != 0) {
        ds2::log().Write("SKIP FastTeleport: unexpected code at %08lX", app);
        return;
    }
    g_server = *reinterpret_cast<void***>(own + 6), g_localPlayer = reinterpret_cast<LocalPlayer_t>(own + 15 + *reinterpret_cast<LONG*>(own + 11));
    g_loader = *reinterpret_cast<BYTE***>(rest + 2), g_app = *reinterpret_cast<BYTE***>(app + 1);
    const DWORD call = size + 3, target = call + 5 + *reinterpret_cast<LONG*>(call + 1);
    g_setSize = reinterpret_cast<SetSize_t>(target);

    static const BYTE kPrologue[] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0xDC, 0x00, 0x00, 0x00};
    const DWORD sleep = rest + 0x12;
    BYTE before[6], after[6] = {0x90, 0xE8};   // (the call last: the thread that sleeps in it returns to the same place when this is switched)
    std::memcpy(before, reinterpret_cast<void*>(sleep), sizeof(before));
    const LONG rel = static_cast<LONG>(reinterpret_cast<DWORD>(&LoaderRest) - (sleep + 6));
    std::memcpy(after + 2, &rel, 4);
    if (!ds2::PatchBytes(sleep, before, after, sizeof(after), "the loading thread does not rest during a teleport")) return;
    if (!ds2::RedirectCall(call, target, reinterpret_cast<DWORD>(SetSize), "FastTeleport (the area's size)")) return;
    g_update = static_cast<Update_t>(ds2::Detour(update, kPrologue, sizeof(kPrologue), reinterpret_cast<void*>(Update), "a teleport ends when the area is loaded"));
    g_enabled = g_update != nullptr;
}

void SwitchFastTeleport(bool on) {
    AcquireSRWLockExclusive(&g_lock);
    g_enabled = on;
    if (!on) {
        g_hurry = false;
        if (g_app) LiftCap(false);
    }
    ReleaseSRWLockExclusive(&g_lock);
}
