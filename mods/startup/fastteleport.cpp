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
// the area stands: the clock of the trip is put forward to 1.5 s before its end. It waits for the last files at its end. The game's ten seconds stay the
// limit: nothing here can make a trip longer. (The batches keep their size: with larger ones the main thread waits for the loader's locks, up to half a second.)
//
// In a multiplayer game every traveller has an entry and an area of their own, and the host's clock ends each trip. The host knows its own area only, not the
// one on another player's PC, so that PC has to say when it is there. It does so with a message the game has anyway, RSFinishTownPortalTeleport ("these party
// members go through that town portal"), with no members and no portal: a host without this mod ignores it, and the trip takes ten seconds as ever. Behind
// the part the game reads stand our mark, the trip, the player and how far that PC is (Tell, Heard). A joiner without the mod says nothing.
//
// The host plays on while another player travels. The first node of a region needs the region's list of objects, a folder of texts that takes 0.1 to 0.3 s
// to open in Broken World. While the circle is small the loading thread opens it, and nobody waits. In a circle that grows at once the main thread needs it
// first, for the objects or for the next node, and the host's picture stood still. So the circle of another player's trip stays as small as it begins until
// nothing is missing in it and the loading thread has nothing left to do; then it grows.
//
// Teleports with a travel picture of their own (they have a name and a time of their own) are not touched.
#include "../common/plugin.h"
#include "../common/framelimit.h"
#include "../common/shortwait.h"

namespace {

constexpr float kGrow = 0.5f;       // seconds until the circle has its full size
constexpr float kArrival = 1.5f;    // the arrival effect, as in the game (its sound's length times the clock's rate, at least 1.55)
constexpr float kLastFiles = 0.3f;  // what is left of it, at least, once the last file is there
constexpr double kSettled = 0.1, kSettleAtMost = 1.0;   // seconds without anything missing until the circle of another player's trip grows; and in any case
constexpr DWORD kRestForAnother = 5;   // ms the loading thread rests after a batch while another player travels

struct Teleport {           // one traveller (0xC0 bytes)
    BYTE* At(int offset) { return reinterpret_cast<BYTE*>(this) + offset; }
    DWORD Player() { return *reinterpret_cast<DWORD*>(At(0x00)); }
    DWORD Frustum() { return *reinterpret_cast<DWORD*>(At(0x04)); }
    const char* Name() { return *reinterpret_cast<const char**>(At(0x98)); }
    float OwnTime() { return *reinterpret_cast<float*>(At(0x9C)); }
    double& Began() { return *reinterpret_cast<double*>(At(0xA8)); }      // the game's clock (g_seconds) at the start
    double& Elapsed() { return *reinterpret_cast<double*>(At(0xB0)); }    // follows clock - Began, each Update by the difference times Rate
    bool Arriving() { return *At(0xBA) != 0; }
    float& Rate() { return *reinterpret_cast<float*>(At(0xBC)); }         // below 1 while parts of the area are missing
    void PutTo(double elapsed, double clock) { Elapsed() = elapsed, Began() = clock - elapsed; }

    BYTE raw[0xC0];
};
static_assert(sizeof(Teleport) == 0xC0, "the game's list has records of this size");

struct Screen {             // UITeleport
    Teleport *first, *end;  // the travellers
    float& Total() { return *reinterpret_cast<float*>(reinterpret_cast<BYTE*>(this) + 0x18); }
    float& EndStart() { return *reinterpret_cast<float*>(reinterpret_cast<BYTE*>(this) + 0x23A5C); }   // Elapsed at the start of the arrival effect
    float& EndSound() { return *reinterpret_cast<float*>(reinterpret_cast<BYTE*>(this) + 0x23A64); }
};

struct Area {               // siege::SiegeFrustum
    BYTE pad[8];
    DWORD id;               // +0x08: Teleport::Frustum
    BYTE pad0C[0x55];
    bool changed;           // +0x61: its nodes have to be gone through again
    BYTE pad62[0x2E];
    int missing;            // +0x90: nodes it still waits for
};

using Update_t = bool(__fastcall*)(Screen*, void*, bool*);
using SetSize_t = void(__fastcall*)(Area*, void*, float, float, float);
using Ask_t = bool(__cdecl*)();
using LocalPlayer_t = BYTE*(__fastcall*)(void*);
using Seconds_t = double(__cdecl*)();
using Finish_t = void*(__fastcall*)(Screen*, void*, const void* data, DWORD size, DWORD portal);   // RSFinishTownPortalTeleport(const_mem_ptr, Goid)
using Read_t = void*(__fastcall*)(void*, void*, const void* data, DWORD size);
Update_t g_update;
SetSize_t g_setSize;
Ask_t g_isMultiPlayer, g_isServerLocal;
LocalPlayer_t g_localPlayer;   // Server::GetLocalHumanPlayer: +8 = the player's number
Seconds_t g_seconds;           // GetGlobalSeconds
Finish_t g_sendFinish;
Read_t g_read;                // the constructor of what reads a message
Screen* g_screen;             // there is one; known from its first Update
float g_total = 10;            // UITeleport's length of a trip
void** g_server;
BYTE** g_loader;            // siege::LoadMgr: +0x24 orders waiting
BYTE** g_app;               // AppModule: the frame limit (framelimit.h)

// What we know of one trip, by its area's number. Only the main thread comes here (messages are handled there, too).
enum Said : DWORD { kNothing, kOnMyWay, kReady };
struct Trip {
    DWORD id = 0;           // 0: free
    bool mine = false;      // the player at this PC
    DWORD said = kNothing;  // what the other player's PC said, or what this one told the host
    double first = 0;       // the game's clock at our first Update
    double last = 0;        // Elapsed at the last Update
    Area* area = nullptr;
    double quiet = -1;      // seconds since `first`: since then nothing is missing in the small circle
    float size[3] = {};     // the small circle
    double grows = -1;      // seconds since `first`: the circle grows quickly from here on; and Elapsed then
    double from = 0;
    int still = 0;          // Updates in a row with nothing to load
    double stood = -1, asked = -1, told = -1;   // seconds since `first`: the area stands here; the arrival began; the other PC is ready
    int waitingAtArrival = 0;
} g_trips[8];

Trip* Find(DWORD id) {
    for (Trip& t : g_trips) if (t.id == id) return &t;
    return nullptr;
}

Trip* FindOrAdd(DWORD id) {
    Trip* t = id ? Find(id) : nullptr;
    if (!t && id && (t = Find(0)) != nullptr) *t = {}, t->id = id, t->first = g_seconds();
    return t;
}

// What is changed outside of the teleport itself, for as long as it takes. Both threads and the settings page come here: only under the lock.
SRWLOCK g_lock = SRWLOCK_INIT;
bool g_enabled = false;     // the setting
volatile int g_hurry = 0;   // the loading thread: 2 = does not rest, 1 = rests a little (the player here goes on playing, someone else is on the way)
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

void Hurry(int hurry, bool lift) {
    AcquireSRWLockExclusive(&g_lock);
    g_seen = GetTickCount();
    g_hurry = g_enabled ? hurry : 0;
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
        if (GetTickCount() - g_seen > 1000) LiftCap(false), g_hurry = 0;
        ReleaseSRWLockExclusive(&g_lock);
    }
    const int hurry = g_hurry;
    if (!hurry) Sleep(ms);
    else if (hurry == 1) ds2::shortwait::For(nullptr, kRestForAnother * 1000);
    else if (Waiting()) Sleep(0);
    else ds2::shortwait::For(nullptr, 1000);
}

void __fastcall SetSize(Area* area, void*, float a, float b, float c) {
    if (Trip* t = area->id ? Find(area->id) : nullptr) {
        t->area = area;
        if (!t->mine && t->said && t->grows < 0 && t->size[0] > 0) a = t->size[0], b = t->size[1], c = t->size[2];
        t->size[0] = a, t->size[1] = b, t->size[2] = c;
        const double part = (std::min)(1.0, t->last / g_total), wanted = (std::min)(1.0, (t->last - t->from) / kGrow);
        if (t->grows >= 0 && part > 1e-4 && wanted > part) {
            const float f = static_cast<float>(wanted / part);
            a *= f, b *= f, c *= f;
        }
    }
    g_setSize(area, nullptr, a, b, c);
}

// What the game reads: the first bit, "no members", and it ends there (RPC_FAILURE_IGNORE). What we read: the rest.
struct Message {
    BYTE members[8] = {};
    char mark[4] = {'R', 'V', 'T', '1'};
    DWORD trip = 0, player = 0, said = 0;
};
constexpr DWORD kNoPortal = 0xFFFFFFFE;

void Tell(Screen* s, Teleport* t, Trip* trip, Said said) {   // (this PC to the host)
    Message m;
    m.trip = t->Frustum(), m.player = t->Player(), m.said = trip->said = said;
    if (g_sendFinish) g_sendFinish(s, nullptr, &m, sizeof(m), kNoPortal);
}

// On the host, where RSFinishTownPortalTeleport begins to read a message. (Not a hook at the function's start: the game makes its table of messages from its
// exports, follows a jump it finds there, and then takes this message for the one before it in memory.)
void* __fastcall Heard(void* reader, void*, const void* data, DWORD size) {
    Message m;
    if (g_screen && size == sizeof(m) && std::memcmp(static_cast<const BYTE*>(data) + sizeof(m.members), m.mark, sizeof(m.mark)) == 0 && g_isServerLocal()) {
        std::memcpy(&m, data, sizeof(m));
        for (Teleport* t = g_screen->first; t != g_screen->end; ++t) {
            if (t->Frustum() != m.trip || t->Player() != m.player || (m.said != kOnMyWay && m.said != kReady)) continue;
            if (Trip* trip = FindOrAdd(m.trip)) {
                trip->said = m.said;
                if (m.said == kReady && trip->told < 0) trip->told = g_seconds() - trip->first;
            }
        }
    }
    return g_read(reader, nullptr, data, size);
}

bool __fastcall Update(Screen* s, void*, bool* drawn) {
    g_screen = s;
    const bool several = g_isMultiPlayer(), host = !several || g_isServerLocal();
    BYTE* player = several && *g_server ? g_localPlayer(*g_server) : nullptr;
    const DWORD me = player ? *reinterpret_cast<DWORD*>(player + 8) : 0;
    const float total = g_total = s->Total(), sound = s->EndSound();
    const double clock = g_seconds();
    static DWORD s_last = 0;
    const DWORD tick = GetTickCount();
    if (tick - s_last > 3000) for (Trip& trip : g_trips) trip = {};   // (another game than the last time: its areas are gone)
    s_last = tick;
    const int waiting = Waiting();
    bool own = false, lift = false, another = false, arrive = false;
    for (Teleport* t = s->first; t != s->end; ++t) {
        const bool mine = !several || (player && t->Player() == me);
        Trip* trip = Find(t->Frustum());
        // (Longer than the game's own ten seconds: something is stuck, and everything is as in the game again.)
        const bool ours = !*t->Name() && t->OwnTime() <= 1e-4f && t->Elapsed() <= total + 1 && (mine || (host && trip && trip->said));
        if (trip && (!ours || t->Elapsed() < trip->last - 0.5)) *trip = {}, trip = nullptr;   // (another one with the same number)
        if (!ours || (!trip && !(trip = FindOrAdd(t->Frustum())))) continue;
        trip->mine = mine;
        const double now = clock - trip->first;
        if (trip->grows < 0) {
            if (!trip->area || trip->area->changed || trip->area->missing || waiting) trip->quiet = -1;
            else if (trip->quiet < 0) trip->quiet = now;
            if (mine) trip->grows = 0;
            else if ((trip->quiet >= 0 && now - trip->quiet >= kSettled) || now > kSettleAtMost) trip->grows = now, trip->from = t->Elapsed();
        }
        const bool stands = trip->area && trip->grows >= 0 && now >= trip->grows + kGrow && !trip->area->changed && !trip->area->missing;
        trip->still = stands ? trip->still + 1 : 0;
        if (trip->still >= 3 && trip->stood < 0) trip->stood = now;
        if (host) {
            if (trip->asked < 0 && trip->still >= 3 && (mine || trip->said == kReady)) {   // the area stands, here and there: arrive
                trip->asked = now, trip->waitingAtArrival = waiting;
                if (!t->Arriving() && t->Elapsed() < total - kArrival) t->PutTo(total - kArrival, clock), t->Rate() = 1;
            }
            if (mine && trip->asked >= 0 && waiting && now < total && t->Elapsed() > total - kLastFiles) t->PutTo(total - kLastFiles, clock);
            arrive |= trip->asked >= 0 && !t->Arriving();
        } else if (trip->asked < 0) {
            if (trip->said == kNothing) Tell(s, t, trip, kOnMyWay);
            // (With the last file, or a little later: some wait for what the host sends at the very end.)
            if (trip->said == kOnMyWay && trip->still >= 3 && (!waiting || now > trip->stood + kArrival)) Tell(s, t, trip, kReady), trip->told = now;
            if (t->Arriving()) {   // the host says so (RCRequestEndWarp), and that message has set the clock's speed so that it gets to the end in time: seconds before it, that overshoots
                trip->asked = now, trip->waitingAtArrival = waiting;
                if (t->Elapsed() < total - kArrival - 0.25) t->PutTo(total - kArrival, clock), t->Rate() = 1, s->EndStart() = total - kArrival;
            }
        }
        trip->last = t->Elapsed();
        if (mine) own = true, lift = trip->asked < 0 && (host || trip->said != kReady);
        else another = true;
    }
    if (own || another) Hurry(own ? 2 : 1, lift);
    else Leave();
    if (arrive) s->EndSound() = (std::max)(sound, kArrival + 0.1f);   // (the game begins the effect this long before the end)
    const bool r = g_update(s, nullptr, drawn);
    s->EndSound() = sound;
    for (Trip& trip : g_trips) {
        if (!trip.id) continue;
        bool there = false;
        for (Teleport* t = s->first; t != s->end; ++t) there |= t->Frustum() == trip.id;
        if (there) continue;
        if (trip.mine) Leave();
        ds2::log().Detail("teleport%s: the area grew after %.2f s and stood after %.2f s, %s after %.2f s, arriving from %.2f s (%d files to go), there after %.2f s (%d to go)", trip.mine ? "" : " of another player",
                          trip.grows, trip.stood, trip.mine ? "told the host" : "the other PC was ready", trip.told, trip.asked, trip.waitingAtArrival, g_seconds() - trip.first, Waiting());
        trip = {};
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
    g_seconds = reinterpret_cast<Seconds_t>(update + 0x1F + *reinterpret_cast<LONG*>(update + 0x1B));   // (the call the pattern ends with)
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
    if (!g_enabled) return;
    const DWORD finish = reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleA(nullptr), "?RSFinishTownPortalTeleport@UITeleport@@QAEPAUCookie__@FuBi@@Uconst_mem_ptr@@PBUGoid_@@@Z"));
    const DWORD read = finish + 0x104;   // push size; push data; lea ecx, [the reader]; call its constructor
    if (!finish || std::memcmp(reinterpret_cast<void*>(read - 9), "\xFF\x75\x0C\xFF\x75\x08\x8D\x4D\xCC\xE8", 10) != 0) {
        ds2::log().Write("SKIP FastTeleport: a joining player's trips keep their ten seconds (unexpected code at %08lX)", read);
        return;
    }
    const DWORD reader = read + 5 + *reinterpret_cast<LONG*>(read + 1);
    g_read = reinterpret_cast<Read_t>(reader);
    if (ds2::RedirectCall(read, reader, reinterpret_cast<DWORD>(Heard), "a joining player's PC says when it is there")) g_sendFinish = reinterpret_cast<Finish_t>(finish);
}

void SwitchFastTeleport(bool on) {
    AcquireSRWLockExclusive(&g_lock);
    g_enabled = on;
    if (!on) {
        g_hurry = 0;
        if (g_app) LiftCap(false);
    }
    ReleaseSRWLockExclusive(&g_lock);
}
