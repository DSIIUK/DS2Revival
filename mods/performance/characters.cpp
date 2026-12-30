// DS2Fixes: the light on characters and objects only when it changes, and their light and their bending on a second processor core ([Fixes] FastCharacters).
//
// Evidence (docs/analysis/fps-profiling.md): before it draws the world the game goes through all visible objects once (siege::SiegeWalker::RenderVisibleNodes,
// Steam 0x6dd1a0) and prepares each (LightAndDeformObject, 0x6dba40): bend the mesh to the pose, choose the lights that reach it, give every corner of the
// mesh the light of the surroundings (nema::Aspect, 0x544380) and add each fixed (0x544fd0) and moving light (0x5446e0). It does so again in the next picture
// for every object near a light that flickers or moves, although most of those objects do not notice: counted on a Broken World map, 85% of them got the
// very colours they had.
//
// 1: the calls are put down first. The same calls as in the picture before, for a mesh that nobody has bent or coloured since: the colours are there
//    already, and nothing is worked out. "Nobody": every bend (0x54fac0) and every other start of a lighting (the hero in the inventory, the menus)
//    is counted; what hangs on the object, its flags, its meshes and a sample of its colours have to be the same too.
// 2: and for the others a second thread makes the calls, one object after the other, with the game's own functions and in the game's order, while the
//    main thread goes on to the next object and to the ground. Before the first object is drawn (RenderObject, 0x6d8cc0) the main thread takes whatever
//    has not been begun itself and waits for the one object the other thread may still be at. The functions write only the colours of their
//    object and of what hangs on it, so two objects never share anything.
//    Bending goes the same way: the call answers "yes, bent" for a mesh that three flags say will be bent, and the second thread bends it before it lights
//    it. Only one thing reads the bent mesh before it is drawn: a complex shadow, whose picture the game makes between bending and lighting. Such an
//    object is bent there and then (CallShadow). A simple shadow uses the size in the list of objects. Bending uses scratch space the whole game shares,
//    so only one thread bends at a time.
// Either way the same functions, the same numbers, the same order for each object (and the same arithmetic mode of the processor): the same colours.
// An object that comes up twice in one picture, one that hangs on another, more lights than there is room for: the game's own way, at once.
//
// Tests (environment): DS2_CHARACTERS_CHECK=1 works out everything that was skipped or given away once more and compares all colours; DS2_CHARACTERS_STATS=1
// logs the counts; DS2_CHARACTERS_NOBEND=1 leaves the bending to the main thread;
// DS2_CHARACTERS_TIME=1 goes through the levels 0 1 2 2 1 0, 30 pictures each, and logs the median of the main thread's processor cycles per picture for preparing the
// objects and for the wait before they are drawn (a busy PC moves the outliers, not the median).
#include "../common/plugin.h"
#include <intrin.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace {

struct Light {   // nema::LightSource
    DWORD v[13];
};
using Init_t = void(__fastcall*)(BYTE* aspect, void*, DWORD ambience, DWORD alpha);
using Shade_t = void(__fastcall*)(BYTE* aspect, void*, const Light* light, DWORD drawRays);
using Scale_t = void(__fastcall*)(BYTE* aspect, void*, DWORD scale);
using Bend_t = DWORD(__fastcall*)(BYTE* aspect, void*, DWORD, DWORD);
using Shadow_t = void(__fastcall*)(void* walker, void*, void* object, const void* light, DWORD generate);
using Prepare_t = void(__fastcall*)(void* walker, void*, BYTE* object);
using Visible_t = void(__fastcall*)(void* walker, void*);
using Scene_t = DWORD(__fastcall*)(void* walker, void*, DWORD mainPass, DWORD depthOnly, DWORD mask);
using Draw_t = DWORD(__fastcall*)(void* walker, void*, void* object, DWORD alpha, DWORD mainPass);
using Blend_t = DWORD(__fastcall*)(void* rapi, void*, DWORD on);
Init_t g_init;
Shade_t g_fixed, g_moving;
Scale_t g_scale;
Bend_t g_bend;
Prepare_t g_prepare;
Visible_t g_visible;
Scene_t g_scene;
Draw_t g_draw;
Blend_t g_blend;

constexpr int kObjectAspect = 0x08;   // siege::SiegeWalker::ASPECTINFO
// nema::Aspect
constexpr int kMesh = 0x00, kFlags = 0x10, kVertices = 0x3C, kParent = 0x48, kFirstChild = 0x4C, kEndChild = 0x50, kGone = 0x8C, kAmbience = 0xB4, kAlpha = 0xB8, kTint = 0xBC;
constexpr int kNormals = 0x44, kPosed = 0x90, kBendDue = 0x93;
constexpr DWORD kLocked = 0x10000;   // (a flag: bending asks a handle of the game's then, not something for a second thread)
constexpr int kParts = 0x14, kCounts = 0x20;   // its mesh: how many parts, the vertices of each
template <class T>
T& At(BYTE* p, int offset) { return *reinterpret_cast<T*>(p + offset); }

DWORD ThisThread() { return __readfsdword(0x24); }

struct Step {
    enum Kind : DWORD { kFixed, kMoving, kScaled } kind;
    DWORD scale;
    Light light;
};
struct Node {   // an aspect that belongs to the object: itself and what hangs on it
    BYTE *aspect, *mesh, *vertices;
    DWORD flags, tint;
    LONG touched;
};
constexpr unsigned kSteps = 15, kObjects = 64, kNodes = 24, kLasts = 2048;
struct Last {   // the light an object has
    BYTE* aspect;   // nullptr = not known
    DWORD ambience, alpha;
    unsigned picture, steps, nodes;
    unsigned long long sample;
    Node node[kNodes];
    Step step[kSteps];
};
struct Object {
    BYTE* aspect;
    DWORD ambience, alpha;
    bool bend, lit, initLeft;   // bend: to be bent first; lit: the game wants it lit; initLeft: the first step is not made yet
    unsigned steps;
    Last* last;
    Step step[kSteps];
};
Object g_ring[kObjects];
std::vector<Last> g_lasts;

int g_level, g_now;                     // the setting, and what this picture is made with
volatile LONG g_touched[4096];          // how often an aspect was bent, or lit by someone else, by address (two that share a place only cost a skipped skip)
unsigned g_picture;
DWORD g_mainThread, g_workThread;
bool g_ours;                            // main thread: the calls being made are our own

// Counted up for ever; the place in the ring is the remainder. done <= claimed <= published.
alignas(64) volatile LONG g_published;
alignas(64) volatile LONG g_claimed;
alignas(64) volatile LONG g_done;
alignas(64) volatile LONG g_open;       // the main thread is preparing objects: more may come
alignas(64) volatile LONG g_asleep;
alignas(64) volatile LONG g_bending;    // the thread that is bending a mesh
HANDLE g_wake;
BYTE** g_engine;                        // the game's siege engine: +0x9C its options, there +0x13 = complex shadows (for a member of the party switched on around the call)
Shadow_t g_shadow;
volatile WORD g_controlWord;            // the arithmetic mode of the main thread
volatile unsigned g_mxcsr;

bool g_whole;                           // all hooks are in
bool g_inside;                          // main thread: in RenderVisibleNodes, before the scene
Object* g_object;                       // the object being prepared; nullptr = its calls are made at once
BYTE* g_seen[1024];                     // the objects of this picture, by address (the next free place if it is taken)
unsigned g_seenCount;
bool g_stats, g_check, g_noBend;
struct {
    unsigned long long objects, bends, shadowed, complex, stale, steps, same, sameSteps, given, helped, waited, direct, checked, colours, wrong;
} g_c;

unsigned Place(const BYTE* aspect) { return reinterpret_cast<DWORD>(aspect) >> 4 ^ reinterpret_cast<DWORD>(aspect) >> 15; }

// ---- an object and what hangs on it ----------------------------------------------------------------------------------------------------------------
BYTE*** g_aspects;   // nema's table of all aspects: +4 its lock, +0x24 its entries, 24 bytes each (+0 the aspect, +8 the number of its handle), +0x28 their end
using Lock_t = void(__fastcall*)(BYTE* lock);
Lock_t *g_lockShared, *g_unlockShared;   // the game's own lock for readers: a thread that loads something may be making the table longer

BYTE* Child(DWORD handle) {
    if (!handle) return nullptr;
    BYTE* const table = reinterpret_cast<BYTE*>(*g_aspects);
    (*g_lockShared)(table + 4);
    BYTE* const first = At<BYTE*>(table, 0x24);
    const DWORD i = handle & 0xFFFFFF;
    BYTE* const child = i < static_cast<DWORD>(At<BYTE*>(table, 0x28) - first) / 24 && At<DWORD>(first, i * 24 + 8) == handle >> 24 ? At<BYTE*>(first, i * 24) : nullptr;   // (nullptr: it is gone)
    (*g_unlockShared)(table + 4);
    return child;
}

// false = more than we have room for, or something is not in memory.
bool Walk(BYTE* aspect, Node* to, unsigned& n) {
    if (n == kNodes || At<DWORD>(aspect, kGone) >= 2) return false;
    to[n++] = {aspect, At<BYTE*>(aspect, kMesh), At<BYTE*>(aspect, kVertices), At<DWORD>(aspect, kFlags), At<DWORD>(aspect, kTint), g_touched[Place(aspect) & 4095]};
    for (BYTE* c = At<BYTE*>(aspect, kFirstChild); c != At<BYTE*>(aspect, kEndChild); c += 8)
        if (BYTE* const child = Child(At<DWORD>(c, 0)))
            if (!Walk(child, to, n)) return false;
    return true;
}

// Four colours of each part.
unsigned long long Sample(const Node* node, unsigned n) {
    unsigned long long h = 0xCBF29CE484222325;
    for (unsigned i = 0; i < n; ++i) {
        const DWORD parts = node[i].vertices ? At<DWORD>(node[i].mesh, kParts) : 0;
        for (DWORD p = 0; p < parts; ++p) {
            const DWORD count = At<DWORD*>(node[i].mesh, kCounts)[p];
            const BYTE* const v = reinterpret_cast<BYTE**>(node[i].vertices)[p];
            if (!count || !v) continue;
            for (DWORD k = 0; k < 4; ++k) h = (h ^ *reinterpret_cast<const DWORD*>(v + (count - 1) * k / 3 * 24 + 12)) * 0x100000001B3;
        }
    }
    return h;
}

// ---- the calls -----------------------------------------------------------------------------------------------------------------------------------
void Make(BYTE* aspect, const Step& s) {
    if (s.kind == Step::kScaled) g_scale(aspect, nullptr, s.scale);
    else (s.kind == Step::kFixed ? g_fixed : g_moving)(aspect, nullptr, &s.light, 0);
}
DWORD Bend(BYTE* aspect, DWORD a, DWORD b) {
    const LONG me = static_cast<LONG>(ThisThread());
    if (g_bending == me) return g_bend(aspect, nullptr, a, b);   // (what hangs on the object)
    for (unsigned spins = 0; _InterlockedCompareExchange(&g_bending, me, 0); ++spins) {
        if (spins < 20000) _mm_pause();
        else SwitchToThread();
    }
    const DWORD bent = g_bend(aspect, nullptr, a, b);
    _InterlockedExchange(&g_bending, 0);
    return bent;
}
void Run(const Object& o) {
    const bool main = ThisThread() == g_mainThread;
    if (main) g_ours = true;
    if (o.bend) Bend(o.aspect, 0, 0);
    if (o.initLeft) g_init(o.aspect, nullptr, o.ambience, o.alpha);
    for (unsigned i = 0; i < o.steps; ++i) Make(o.aspect, o.step[i]);
    if (main) g_ours = false;
    if (o.last) o.last->sample = Sample(o.last->node, o.last->nodes);
}

#ifdef __clang__
#pragma clang attribute push(__attribute__((target("sse2"))), apply_to = function)
#endif
unsigned GetCsr() { return _mm_getcsr(); }
void SetCsr(unsigned v) { _mm_setcsr(v); }
#ifdef __clang__
#pragma clang attribute pop
#endif

// The second thread works in the arithmetic mode of the main thread, looked up after each claim: whoever puts an object on the list has set it before.
void TakeOverMode() {
    static WORD nowCw;
    static unsigned nowCsr = ~0u;
    const WORD cw = g_controlWord;
    const unsigned csr = g_mxcsr;
    if (cw != nowCw) {
        __asm fldcw cw
        nowCw = cw;
    }
    if (csr != nowCsr) SetCsr(nowCsr = csr);
}

// Takes the oldest object nobody has begun; false = there is none.
bool TakeOne(bool worker) {
    for (;;) {
        const LONG at = g_claimed;
        if (g_published - at <= 0) return false;
        if (_InterlockedCompareExchange(&g_claimed, at + 1, at) != at) continue;
        if (worker) TakeOverMode();
        Run(g_ring[static_cast<unsigned>(at) % kObjects]);
        _InterlockedIncrement(&g_done);
        return true;
    }
}

DWORD WINAPI Worker(void*) {
    g_workThread = ThisThread();
    for (;;) {
        while (TakeOne(true) || g_open) _mm_pause();
        _InterlockedExchange(&g_asleep, 1);
        if (!g_open && g_published == g_claimed) WaitForSingleObject(g_wake, INFINITE);
        _InterlockedExchange(&g_asleep, 0);
    }
}

// ---- the time (DS2_CHARACTERS_TIME) --------------------------------------------------------------------------------------------------------------
bool g_time;
unsigned long long g_cycles;   // of the main thread, this picture
int g_deep;
std::vector<unsigned> g_times[3];
struct Clock {
    unsigned long long from = 0;
    Clock() {
        if (g_time && !g_deep++) from = __rdtsc();
    }
    ~Clock() {
        if (g_time && !--g_deep) g_cycles += __rdtsc() - from;
    }
};
void NextTime() {
    constexpr int kOrder[] = {0, 1, 2, 2, 1, 0};
    if (g_picture % 30 >= 6) g_times[g_now].push_back(static_cast<unsigned>(g_cycles));   // (not the first ones after a change)
    g_cycles = 0;
    g_now = kOrder[(g_picture + 1) / 30 % 6];
    if (g_picture % 1800) return;
    unsigned median[3] = {};
    for (int i = 0; i < 3; ++i) {
        std::vector<unsigned>& v = g_times[i];
        if (v.empty()) continue;
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        median[i] = v[v.size() / 2] / 1000;
        v.clear();
    }
    ds2::log().Write("characters: time: thousand cycles a picture on the main thread, median: the game's way %u, level 1: %u, level 2: %u", median[0], median[1], median[2]);
}

// ---- the check: every colour, worked out twice ---------------------------------------------------------------------------------------------------
struct Piece {   // a stretch of memory the calls may write
    BYTE* at;
    const char* what;
    std::vector<BYTE> value;
};
std::vector<Piece> g_expected;

void Collect(BYTE* aspect, std::vector<Piece>& to) {
    if (At<DWORD>(aspect, kGone) >= 2) return;   // its mesh is not in memory: the game's functions leave it (and what hangs on it) alone too
    const auto add = [&](BYTE* at, size_t bytes, const char* what) {
        if (at && bytes) to.push_back({at, what, std::vector<BYTE>(at, at + bytes)});
    };
    BYTE* const mesh = At<BYTE*>(aspect, kMesh);
    const DWORD parts = At<DWORD>(mesh, kParts);
    for (DWORD i = 0; i < parts; ++i) {
        const DWORD n = At<DWORD*>(mesh, kCounts)[i];
        if (!n) continue;
        add(At<BYTE**>(aspect, kVertices)[i], n * 24, "position or colour");
        add(At<BYTE**>(aspect, kNormals)[i], n * 12, "normal");
    }
    add(aspect + kPosed, kTint - kPosed, "box, flag or ambience");
    for (BYTE* c = At<BYTE*>(aspect, kFirstChild); c != At<BYTE*>(aspect, kEndChild); c += 8)
        if (BYTE* const child = Child(At<DWORD>(c, 0))) Collect(child, to);
}
void Compare(std::vector<Piece>& expected, const char* who) {
    for (const Piece& e : expected) {
        ++g_c.checked;
        if (e.what[0] == 'p') g_c.colours += e.value.size() / 24;
        if (!std::memcmp(e.at, e.value.data(), e.value.size())) continue;
        size_t k = 0;
        while (e.at[k] == e.value[k]) ++k;
        if (++g_c.wrong <= 20)
            ds2::log().Write("characters CHECK (%s): %s, byte %u of %u is %02X, not %02X", who, e.what, static_cast<unsigned>(k), static_cast<unsigned>(e.value.size()), e.at[k], e.value[k]);
    }
    expected.clear();
}
// What the object is about to get from the other thread; it is put back to what it was.
void Expect(Object& o) {
    std::vector<Piece> before;
    Collect(o.aspect, before);
    Last* const last = o.last;
    o.last = nullptr;
    Run(o);
    o.last = last;
    Collect(o.aspect, g_expected);
    for (const Piece& c : before) std::memcpy(c.at, c.value.data(), c.value.size());
}
// What a skipped object has, against what the game would have worked out.
void CheckSkipped(Object& o) {
    std::vector<Piece> has;
    Collect(o.aspect, has);
    o.last = nullptr, o.initLeft = true;
    Run(o);
    Compare(has, "skipped");
}

// ---- the main thread -----------------------------------------------------------------------------------------------------------------------------
// Afterwards every object on the list has its light.
void Finish() {
    const Clock clock;
    if (g_done != g_published) {
        while (TakeOne(false)) ++g_c.helped;
        if (g_done != g_published) ++g_c.waited;
        for (unsigned spins = 0; g_done != g_published; ++spins) {
            if (spins < 20000) _mm_pause();
            else SwitchToThread();   // (the other thread has lost its processor)
        }
    }
    _ReadWriteBarrier();
    if (!g_expected.empty()) Compare(g_expected, "second thread");
}

void Forget() {
    std::memset(g_seen, 0, sizeof(g_seen));
    g_seenCount = 0;
}
// false = this object has come up since the last Forget.
bool Remember(BYTE* aspect) {
    for (unsigned i = Place(aspect);; ++i) {
        BYTE*& s = g_seen[i & 1023];
        if (s == aspect) return false;
        if (s) continue;
        s = aspect;
        ++g_seenCount;
        return true;
    }
}

void Open() {
    WORD cw;
    __asm fnstcw cw
    g_controlWord = cw;
    g_mxcsr = GetCsr() & ~0x3Fu;   // (without the flags of past calculations)
    _InterlockedExchange(&g_open, 1);
    if (g_asleep) SetEvent(g_wake);
}

// Puts an object on the list for the other thread.
void Give(Object& o) {
    if (!g_open) Open();
    if (g_check) Expect(o);
    ++g_c.given;
    _InterlockedIncrement(&g_published);
}

bool Same(const Last& l, const Object& o, const Node* node, unsigned nodes) {
    return l.aspect == o.aspect && l.picture + 1 == g_picture && l.ambience == o.ambience && l.alpha == o.alpha && l.steps == o.steps && l.nodes == nodes &&
           !std::memcmp(l.node, node, nodes * sizeof(Node)) && !std::memcmp(l.step, o.step, o.steps * sizeof(Step)) && Sample(node, nodes) == l.sample;
}

// The game has said how the object is to be lit.
void Settle(Object& o) {
    ++g_c.objects;
    g_c.steps += o.steps;
    Node node[kNodes];
    unsigned nodes = 0;
    const bool known = Walk(o.aspect, node, nodes);
    bool settled = known;   // the first step would leave the ambience and the alpha of all of them as they are
    for (unsigned i = 0; settled && i < nodes; ++i) settled = At<DWORD>(node[i].aspect, kAmbience) == o.ambience && At<DWORD>(node[i].aspect, kAlpha) == o.alpha;
    Last& l = g_lasts[Place(o.aspect) % kLasts];
    // Another object of this picture has the place: the other thread may be reading it. This one goes without.
    const bool taken = l.picture == g_picture && l.aspect != o.aspect;
    if (l.picture == g_picture && !taken) Finish();   // (the same object once more: its first light has to be done)
    if (settled && !taken && Same(l, o, node, nodes)) {
        ++g_c.same;
        g_c.sameSteps += o.steps;
        l.picture = g_picture;
        if (g_check) CheckSkipped(o);
        return;
    }
    if (!taken) l.aspect = nullptr;
    if (known && !taken && o.lit) {
        l.aspect = o.aspect, l.ambience = o.ambience, l.alpha = o.alpha, l.picture = g_picture, l.steps = o.steps, l.nodes = nodes;
        std::memcpy(l.node, node, nodes * sizeof(Node));
        std::memcpy(l.step, o.step, o.steps * sizeof(Step));
        o.last = &l;
    }
    // Here and now: without a second thread; an object that is not known; one that has to be bent before the first step, which the main thread needs at once.
    if (g_now < 2 || !g_wake || !known || !o.lit || (o.bend && !settled)) return Run(o);
    if (!settled) {   // the main thread reads the alpha right after this: it has to be there
        g_ours = true;
        g_init(o.aspect, nullptr, o.ambience, o.alpha);
        g_ours = false;
        o.initLeft = false;
    }
    Give(o);
}

// ---- the hooks -----------------------------------------------------------------------------------------------------------------------------------
void Touch(const BYTE* aspect) { _InterlockedIncrement(&g_touched[Place(aspect) & 4095]); }

DWORD __fastcall HookBend(BYTE* aspect, void*, DWORD a, DWORD b) {
    const DWORD thread = ThisThread();
    if (thread != g_workThread && !(g_ours && thread == g_mainThread)) Touch(aspect);
    return Bend(aspect, a, b);
}
// Every start of a lighting, also for each thing that hangs on an object.
void __fastcall HookInit(BYTE* aspect, void* edx, DWORD ambience, DWORD alpha) {
    const DWORD thread = ThisThread();
    if (thread != g_workThread && !(g_ours && thread == g_mainThread)) Touch(aspect);
    g_init(aspect, edx, ambience, alpha);
}

// Can bending wait for the other thread? Only if the answer is known: a posed mesh that is due is bent, and then the function says so.
bool Plain(BYTE* aspect) {
    if (At<DWORD>(aspect, kFlags) & kLocked) return false;
    for (BYTE* c = At<BYTE*>(aspect, kFirstChild); c != At<BYTE*>(aspect, kEndChild); c += 8)
        if (BYTE* const child = Child(At<DWORD>(c, 0)))
            if (!Plain(child)) return false;
    return true;
}
DWORD __fastcall CallBend(BYTE* aspect, void* edx, DWORD a, DWORD b) {
    Object* const o = g_object;
    if (o && g_now == 2 && g_wake && !g_noBend && o->aspect == aspect && !o->lit && !o->bend && !a && !b && At<BYTE>(aspect, kPosed) && At<BYTE>(aspect, kBendDue) && At<DWORD>(aspect, kGone) < 2 &&
        Plain(aspect)) {
        Touch(aspect);
        o->bend = true;
        ++g_c.bends;
        return 1;
    }
    return HookBend(aspect, edx, a, b);
}

// Between bending and lighting the game makes the shadow, a complex one from the mesh itself.
void __fastcall CallShadow(void* walker, void* edx, void* object, const void* light, DWORD generate) {
    Object* const o = g_object;
    if (o && o->bend && !o->lit && At<BYTE>(At<BYTE*>(*g_engine, 0x9C), 0x13)) {
        o->bend = false;
        --g_c.bends, ++g_c.shadowed;
        g_ours = true;
        Bend(o->aspect, 0, 0);
        g_ours = false;
    }
    // (the test: at this place the game has bent every mesh that was due)
    if (g_check && At<BYTE>(At<BYTE*>(*g_engine, 0x9C), 0x13)) {
        BYTE* const aspect = At<BYTE*>(static_cast<BYTE*>(object), kObjectAspect);
        ++g_c.complex;
        if (At<BYTE>(aspect, kPosed) && At<BYTE>(aspect, kBendDue) && At<DWORD>(aspect, kGone) < 2) ++g_c.stale;
    }
    g_shadow(walker, edx, object, light, generate);
}

void __fastcall HookVisible(void* walker, void* edx) {
    g_mainThread = ThisThread();
    ++g_picture;
    Forget();
    if (!g_time) g_now = g_level;
    g_inside = g_whole && g_now;
    g_visible(walker, edx);
    g_inside = false;
    _InterlockedExchange(&g_open, 0);
    Finish();
    if (g_time) NextTime();
    if (g_stats && g_picture % 600 == 0)
        ds2::log().Write("characters: level %d, %u pictures: %llu objects, %llu lights; %llu objects had their light already (%llu lights), %llu given to the other thread (%llu to be bent; %llu bent at once for their shadow), %llu of them taken back, waited %llu times, "
                         "%llu objects the game's own way; checked %llu meshes, %llu colours, wrong %llu; %llu complex shadows, %llu of them of a mesh not bent yet", g_level, g_picture, g_c.objects, g_c.steps, g_c.same, g_c.sameSteps, g_c.given, g_c.bends, g_c.shadowed, g_c.helped, g_c.waited, g_c.direct,
                         g_c.checked, g_c.colours, g_c.wrong, g_c.complex, g_c.stale);
}

DWORD __fastcall HookScene(void* walker, void* edx, DWORD mainPass, DWORD depthOnly, DWORD mask) {
    g_inside = false;
    if (g_open) _InterlockedExchange(&g_open, 0);   // no more objects: the other thread sleeps when the list is empty
    return g_scene(walker, edx, mainPass, depthOnly, mask);
}
DWORD __fastcall HookDraw(void* walker, void* edx, void* object, DWORD alpha, DWORD mainPass) {
    Finish();
    return g_draw(walker, edx, object, alpha, mainPass);
}
DWORD __fastcall HookBlend(void* rapi, void* edx, DWORD on) {   // the first call after the loop over the opaque objects (there may have been none)
    Finish();
    return g_blend(rapi, edx, on);
}

void __fastcall HookPrepare(void* walker, void* edx, BYTE* object) {
    const Clock clock;
    if (!g_inside) return g_prepare(walker, edx, object);
    BYTE* const aspect = At<BYTE*>(object, kObjectAspect);
    if (g_seenCount >= 768) Finish(), Forget();
    if (At<DWORD>(aspect, kParent) || !Remember(aspect)) {
        ++g_c.direct;
        Finish();
        return g_prepare(walker, edx, object);
    }
    if (g_published - g_done >= static_cast<LONG>(kObjects)) Finish();
    Object& o = g_ring[static_cast<unsigned>(g_published) % kObjects];
    o.aspect = aspect;
    o.steps = 0;
    o.last = nullptr;
    o.bend = o.lit = o.initLeft = false;
    g_object = &o;
    g_prepare(walker, edx, object);
    if (g_object && (o.lit || o.bend)) {
        Settle(o);
    } else {
        // Not lit this time: it keeps the light it has.
        Last& l = g_lasts[Place(aspect) % kLasts];
        if (l.aspect == aspect && l.picture + 1 == g_picture) l.picture = g_picture;
    }
    g_object = nullptr;
}

// The next free place for a call on this aspect; nullptr = make it now (what was put down before it has been made then).
Step* Next(BYTE* aspect, bool possible) {
    Object* const o = g_object;
    if (!o) return nullptr;
    if (possible && o->lit && o->aspect == aspect && o->steps < kSteps) return &o->step[o->steps++];
    if (o->lit || o->bend) Touch(o->aspect), Run(*o);   // (it counts as lit by someone else: nothing is remembered about it)
    g_object = nullptr;
    return nullptr;
}

void __fastcall CallInit(BYTE* aspect, void* edx, DWORD ambience, DWORD alpha) {
    Object* const o = g_object;
    if (o && !o->lit && o->aspect == aspect) {
        o->lit = o->initLeft = true;
        o->ambience = ambience, o->alpha = alpha;
        return;
    }
    Next(aspect, false);
    HookInit(aspect, edx, ambience, alpha);
}
void Shade(BYTE* aspect, const Light* light, DWORD drawRays, Step::Kind kind) {
    if (Step* const s = Next(aspect, (drawRays & 0xFF) == 0)) {
        s->kind = kind;
        s->scale = 0;
        s->light = *light;
        return;
    }
    (kind == Step::kFixed ? g_fixed : g_moving)(aspect, nullptr, light, drawRays);
}
void __fastcall CallFixed(BYTE* aspect, void*, const Light* light, DWORD drawRays) { Shade(aspect, light, drawRays, Step::kFixed); }
void __fastcall CallMoving(BYTE* aspect, void*, const Light* light, DWORD drawRays) { Shade(aspect, light, drawRays, Step::kMoving); }
void __fastcall CallScale(BYTE* aspect, void* edx, DWORD scale) {
    if (Step* const s = Next(aspect, true)) {
        s->kind = Step::kScaled;
        s->scale = scale;
        s->light = {};
        return;
    }
    g_scale(aspect, edx, scale);
}

DWORD CallAt(DWORD site) { return site && *reinterpret_cast<BYTE*>(site) == 0xE8 ? site + 5 + *reinterpret_cast<LONG*>(site + 1) : 0; }

void StartWorker() {
    if (g_wake) return;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    if (si.dwNumberOfProcessors < 4) {
        ds2::log().Write("FastCharacters=2 needs 4 processor cores, there are %lu: as 1", si.dwNumberOfProcessors);
        return;
    }
    const HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const HANDLE thread = wake ? CreateThread(nullptr, 256 * 1024, Worker, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr) : nullptr;
    if (!thread) {
        ds2::log().Write("FastCharacters=2: no second thread (%lu), as 1", GetLastError());
        return;
    }
    SetThreadPriority(thread, THREAD_PRIORITY_ABOVE_NORMAL);
    CloseHandle(thread);
    g_wake = wake;
}

}  // namespace

// The value of the setting: 0 = the game's own way, 1, 2.
int CharactersLevel(const char* value) {
    const int v = std::atoi(value);
    g_level = v < 0 ? 0 : v > 2 ? 2 : v;
    if (g_level == 2 && g_whole) StartWorker();
    return g_level;
}

// While it was off nobody counted: nothing that was known is known any more.
void CharactersChanged(bool on) {
    if (on)
        for (Last& l : g_lasts) l.aspect = nullptr;
}

void InstallCharacters() {
    // The calls, the same in both games.
    struct Site {
        const char* name;
        const char* pattern;
        DWORD offset;
        DWORD site, target;
    } s[] = {
        {"prepare", "8B 4D C0 8B 87 7C FF FF FF 51 8B CE 89 45 BC E8", 15},
        {"first light", "51 74 08 8B 82 7C 01 00 00 EB 06 8B 82 80 01 00 00 50 8B 4D ?? E8", 21},
        {"fixed lights", "33 D2 8A 51 10 8D 45 C0 8B CB 52 50 E8", 12},
        {"moving lights", "33 C9 8A 48 10 8D 55 C0 51 52 8B CB E8", 12},
        {"scale", "D9 5D 08 D9 45 08 DB 5D A8 8B 45 A8 8B 4D 94 50 E8", 16},
        {"visible", "A1 ?? ?? ?? ?? 8B 48 34 E8 ?? ?? ?? ?? D9 45 08 51 8B 0D", 8},
        {"scene", "6A 00 6A 00 6A 01 8B CE E8", 8},
        {"draw", "8B 0F 6A 00 51 8B 4D FC E8 ?? ?? ?? ?? 8B 55 FC 8B 82 8C 00 00 00 83 C7 04 3B F8", 8},
        {"after the objects", "8B 4D F4 6A 01 E8 ?? ?? ?? ?? 88 45 EC A1 ?? ?? ?? ?? 8B 88 9C 00 00 00 8A 41 21 84 C0 0F 84", 5},
        {"bend", "6A 00 6A 00 8B CE E8 ?? ?? ?? ?? 84 C0 75", 6},
        {"shadow", "33 C0 B0 01 50 8D 45 C8 50 53 E8 ?? ?? ?? ?? 8A 45 BB 84 C0 74 17 8B 0D ?? ?? ?? ?? 8B 81 9C 00 00 00 8A 48 13", 10},
    };
    enum { kPrepare, kInit, kFixed, kMoving, kScale, kVisible, kScene, kDraw, kAfter, kBend, kShadow };
    for (Site& x : s) {
        const DWORD at = ds2::FindUnique(x.pattern);
        x.site = at ? at + x.offset : 0;
        x.target = CallAt(x.site);
        if (!x.target) {
            ds2::log().Write("SKIP FastCharacters: call '%s' not found", x.name);
            return;
        }
    }
    const DWORD visible = s[kVisible].target, scene = s[kScene].target, draw = s[kDraw].target;
    DWORD scenes[16], draws[16];
    int n = 0, m = 0;
    for (DWORD a = visible; a < visible + 0x1200 && n < 16; ++a)
        if (CallAt(a) == scene) scenes[n++] = a;
    for (DWORD a = scene; a < scene + 0xA00 && m < 16; ++a)
        if (CallAt(a) == draw) draws[m++] = a;
    const DWORD table = ds2::FindUnique("A1 ?? ?? ?? ?? 8B 33 8D 48 04 89 45 08 89 4D F4 FF 15");   // in the scaling: the table of the aspects, and the lock for it
    DWORD unlock = 0;
    for (DWORD a = table + 22; table && a < table + 0x80 && !unlock; ++a)
        if (!std::memcmp(reinterpret_cast<void*>(a), "\x8B\x4D\xF4\xFF\x15", 5)) unlock = a + 5;
    // The beginnings of the two functions that are hooked whole. Bending begins in Broken World with a jump of its copy protection, which can be moved as it is.
    constexpr BYTE kInitStart[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x1C};
    BYTE bendStart[9];
    std::memcpy(bendStart, reinterpret_cast<void*>(s[kBend].target), sizeof(bendStart));
    const bool bendKnown = !std::memcmp(bendStart, "\x55\x8B\xEC\x81\xEC\x88\x01\x00\x00", 9) || !std::memcmp(bendStart, "\x55\x8B\xEC\xFF\x25", 5);
    if (n != 6 || m != 3 || s[kPrepare].site < visible || s[kPrepare].site > scenes[0] || !table || !unlock || !bendKnown) {
        ds2::log().Write("SKIP FastCharacters: RenderVisibleNodes is not as expected (%d calls of the scene, %d of an object%s%s)", n, m, table && unlock ? "" : ", no table", bendKnown ? "" : ", bending");
        return;
    }
    g_aspects = *reinterpret_cast<BYTE****>(table + 1);
    g_lockShared = *reinterpret_cast<Lock_t**>(table + 18);
    g_unlockShared = *reinterpret_cast<Lock_t**>(unlock);
    g_engine = *reinterpret_cast<BYTE***>(s[kShadow].site + 14);
    g_shadow = reinterpret_cast<Shadow_t>(s[kShadow].target);
    g_check = GetEnvironmentVariableA("DS2_CHARACTERS_CHECK", nullptr, 0) != 0;
    g_noBend = GetEnvironmentVariableA("DS2_CHARACTERS_NOBEND", nullptr, 0) != 0;
    g_time = GetEnvironmentVariableA("DS2_CHARACTERS_TIME", nullptr, 0) != 0;
    g_stats = g_check || GetEnvironmentVariableA("DS2_CHARACTERS_STATS", nullptr, 0) != 0;
    g_lasts.resize(kLasts);
    g_prepare = reinterpret_cast<Prepare_t>(s[kPrepare].target);
    g_fixed = reinterpret_cast<Shade_t>(s[kFixed].target);
    g_moving = reinterpret_cast<Shade_t>(s[kMoving].target);
    g_scale = reinterpret_cast<Scale_t>(s[kScale].target);
    g_visible = reinterpret_cast<Visible_t>(visible);
    g_scene = reinterpret_cast<Scene_t>(scene);
    g_draw = reinterpret_cast<Draw_t>(draw);
    g_blend = reinterpret_cast<Blend_t>(s[kAfter].target);

    // The two that count first: nothing is skipped before they are in.
    g_init = static_cast<Init_t>(ds2::DetourOrChain(s[kInit].target, kInitStart, sizeof(kInitStart), reinterpret_cast<void*>(HookInit), "characters: every start of a lighting"));
    g_bend = static_cast<Bend_t>(ds2::DetourOrChain(s[kBend].target, bendStart, sizeof(bendStart), reinterpret_cast<void*>(HookBend), "characters: every bend"));
    if (!g_init || !g_bend) {
        ds2::log().Write("SKIP FastCharacters: not every hook went in, the game's own way");
        return;
    }
    bool ok = true;
    for (int i = 0; i < m; ++i) ok &= ds2::RedirectCall(draws[i], draw, reinterpret_cast<DWORD>(HookDraw), "characters: drawing an object");
    ok &= ds2::RedirectCall(s[kAfter].site, s[kAfter].target, reinterpret_cast<DWORD>(HookBlend), "characters: after the objects");
    for (int i = 0; i < n; ++i) ok &= ds2::RedirectCall(scenes[i], scene, reinterpret_cast<DWORD>(HookScene), "characters: the scene");
    ok &= ds2::RedirectCall(s[kVisible].site, visible, reinterpret_cast<DWORD>(HookVisible), "characters: visible objects");
    ok &= ds2::RedirectCall(s[kBend].site, s[kBend].target, reinterpret_cast<DWORD>(CallBend), "characters: bending");
    ok &= ds2::RedirectCall(s[kShadow].site, s[kShadow].target, reinterpret_cast<DWORD>(CallShadow), "characters: shadows");
    ok &= ds2::RedirectCall(s[kInit].site, s[kInit].target, reinterpret_cast<DWORD>(CallInit), "characters: first light");
    ok &= ds2::RedirectCall(s[kFixed].site, s[kFixed].target, reinterpret_cast<DWORD>(CallFixed), "characters: fixed lights");
    ok &= ds2::RedirectCall(s[kMoving].site, s[kMoving].target, reinterpret_cast<DWORD>(CallMoving), "characters: moving lights");
    ok &= ds2::RedirectCall(s[kScale].site, s[kScale].target, reinterpret_cast<DWORD>(CallScale), "characters: scaling");
    ok &= ds2::RedirectCall(s[kPrepare].site, s[kPrepare].target, reinterpret_cast<DWORD>(HookPrepare), "characters: one object");
    if (!ok) {
        ds2::log().Write("SKIP FastCharacters: not every call could be redirected, the game's own way");
        return;
    }
    if (g_level == 2) StartWorker();
    g_whole = true;
}
