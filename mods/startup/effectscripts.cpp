// DS2Fixes: the scripts of the visual effects are compiled when an effect is first wanted, not all of them at every start.
//
// At every start the game compiles the script of every visual effect it has (WorldEffectsMgr::LoadScripts, Steam v2.3 0x8b66ad; every
// spell, trap, monster and cutscene of the whole game) on the main thread, before the main menu. That is half of the start: 10.5 s ->
// about 5.5 s to the main menu without it in Dungeon Siege II, 15.5 s -> 10.5 s in Broken World (docs/analysis/loading-times.md).
//
// LoadScripts fills a std::map, effect name -> handle of the compiled script. Outside the destructor the map has one reader,
// WorldEffectsMgr::CloneScript (0x8b3ec3): look the name up, copy the compiled script for the new effect. So:
//   - LoadScripts still runs as it is and makes the map with every name, but its call to the compiler (HObject::Create, 0x97e29b) only
//     keeps the request (the game's own copy constructor) and the handle stays 0;
//   - the look-up in CloneScript compiles an entry whose handle is still 0, with the request the game made for it and the game's own
//     Create, before it hands the entry on. An effect that does not compile is "not found", as before;
//   - while a menu is on the screen the others are compiled, a few milliseconds per frame, so that few are left for the world.
// Handles are given out in the order of compiling, so their numbers differ from an unmodified start; they are opaque, never saved for these
// scripts and never sent (effects travel by name).
//
// The compiler folds constants with the x87 unit, so each script is compiled with the control word LoadScripts had. The script engine has
// its own lock; two threads that want the same effect at the same time both get the one shared script, and the second reference is given back.
//
// Together with the compiled scripts kept on disk (scriptstore.cpp) this is [Fixes] FastStart = 1 (default); 0 = the game's own start.
// Read once per start.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include "../fixes/rel32.h"
#include <algorithm>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

bool InstallScriptStore();                  // scriptstore.cpp
void ScriptStoreFrame();
void InstallEffectStore();                       // effectstore.cpp
void EffectStoreFrame();
void InstallCubeMaps();                          // cubemaps.cpp
void LogScriptStore(const char* when);
void ScriptStoreMenu();
void InstallFileMaps();                     // filemaps.cpp
void LogFileMaps(const char* when);
void InstallContentIndex();                      // contentindex.cpp
void InstallLoadingPause();                      // loadingpause.cpp
void LogContentIndex();
void InstallAvailableCheck();               // availablecheck.cpp
void ScriptStoreAnyOrder(bool on);
bool ScriptStoreGameOrder();

namespace {

using fixes::Rel32Target;

using Create_t = bool(__fastcall*)(DWORD* handle, void* edx, const void* request, int extra);
using IsValid_t = bool(__fastcall*)(DWORD* handle, void* edx);
using Release_t = void(__fastcall*)(DWORD* handle, void* edx);
using CopyRequest_t = void*(__fastcall*)(void* self, void* edx, const void* from);
using LoadScripts_t = void(__fastcall*)(void* mgr, void* edx);
struct Node {   // std::map<gpstring, HObject>, MSVC 7.1
    Node *left, *parent, *right;
    const char* name;
    volatile LONG handle;
    char color, isNil;
};
struct Map {
    DWORD alloc;
    Node* head;
    DWORD size;
};
using Find_t = Node**(__fastcall*)(Map* map, void* edx, Node** out, const void* name);

Create_t g_create;
IsValid_t g_isValid;
Release_t g_release;
CopyRequest_t g_copyRequest;
LoadScripts_t g_loadScripts;
Find_t g_find;

constexpr size_t kRequestSize = 0x18;   // Skrit::CreateReq: the address (gpstring), flags, three ints
struct Effect {
    std::string name;   // lower case
    DWORD request[kRequestSize / 4];
    Node* node = nullptr;   // nullptr: a second script of the same name (only wanted when the first does not compile)
    Effect* next = nullptr;   // that second script
    volatile LONG failed = 0;
};
std::vector<Effect*> g_effects;
std::unordered_map<Node*, Effect*> g_byNode;   // complete when LoadScripts returns, only read afterwards
bool g_collecting;
WORD g_controlWord = 0;
DWORD g_mainThread;
LARGE_INTEGER g_freq;

struct Stats {
    unsigned menu = 0, wanted = 0, failed = 0;
    double menuMs = 0, wantedMs = 0, longest = 0;
    const char* longestName = "";
} g_stats;
size_t g_next;   // the menu's position in g_effects
bool g_menuDone;

using Singleton_t = void*(__cdecl*)();
using GetState_t = int(__thiscall*)(void*);
Singleton_t g_worldState;
GetState_t g_getState;

std::string Lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

// Whole ticks, and only a difference becomes a fraction: the game's threads compute with 24 bits, and the time since the PC was switched on in
// that precision goes in steps of 0.06 s after a week (2 s on a Linux server that had run for months).
LONGLONG Now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
double MsSince(LONGLONG t0) { return static_cast<double>(Now() - t0) * 1000.0 / static_cast<double>(g_freq.QuadPart); }

WORD ControlWord() {
    WORD w;
    __asm fnstcw w
    return w;
}
void SetControlWord(WORD w) {
    __asm fldcw w
}

// The handle of the effect's compiled script; 0 when it has none (it does not compile).
LONG Compile(Effect* e, bool wanted, bool anyOrder = true) {
    const LONGLONG t0 = Now();
    const WORD before = ControlWord();
    SetControlWord(g_controlWord);
    DWORD handle = 0;
    ScriptStoreAnyOrder(anyOrder);
    for (Effect* s = e; s && !handle; s = s->next) {
        DWORD h = 0;
        g_create(&h, nullptr, s->request, 1);
        if (g_isValid(&h, nullptr)) handle = h;
        else g_release(&h, nullptr);
    }
    ScriptStoreAnyOrder(false);
    SetControlWord(before);
    if (!handle) {
        InterlockedExchange(&e->failed, 1);
        ds2::log().Detail("effects: '%s' does not compile", e->name.c_str());
    } else if (InterlockedCompareExchange(&e->node->handle, static_cast<LONG>(handle), 0) != 0) {
        g_release(&handle, nullptr);   // another thread was first: the same shared script, one reference too many
    }
    const double ms = MsSince(t0);
    if (!handle) ++g_stats.failed;
    (wanted ? g_stats.wanted : g_stats.menu)++;
    (wanted ? g_stats.wantedMs : g_stats.menuMs) += ms;
    if (ms > g_stats.longest) g_stats.longest = ms, g_stats.longestName = e->name.c_str();
    if (!wanted && ms > 8) ds2::log().Detail("effects: '%s' took %.1f ms", e->name.c_str(), ms);
    if (wanted) ds2::log().Detail("effects: '%s' compiled when it was wanted, %.1f ms%s", e->name.c_str(), ms, GetCurrentThreadId() == g_mainThread ? "" : " (not on the main thread)");
    return e->node->handle;
}

// LoadScripts' call to the compiler: keep the request.
bool __fastcall CreateHook(DWORD* handle, void* edx, const void* request, int extra) {
    if (!g_collecting) return g_create(handle, edx, request, extra);
    Effect* e = new Effect;
    g_copyRequest(e->request, nullptr, request);
    const char* address = *reinterpret_cast<const char* const*>(e->request);   // "world:global:effects:<...>:<name>:skrit"
    std::string a(address ? address : "");
    const size_t end = a.rfind(':');
    const size_t start = end == std::string::npos || !end ? std::string::npos : a.rfind(':', end - 1);
    if (end != std::string::npos) e->name = Lower(a.substr(start == std::string::npos ? 0 : start + 1, end - (start == std::string::npos ? 0 : start + 1)));
    g_effects.push_back(e);
    *handle = 0;
    return true;
}

// The question right after it, "did it compile?": yes, so that the name goes into the map (with the handle 0).
bool __fastcall IsValidHook(DWORD* handle, void* edx) { return g_collecting || g_isValid(handle, edx); }

void __fastcall LoadScriptsHook(void* mgr, void* edx) {
    for (Effect* e : g_effects) delete e;   // (the game calls it once per run)
    g_effects.clear();
    g_byNode.clear();
    g_next = 0;
    g_menuDone = false;
    g_mainThread = GetCurrentThreadId();
    g_controlWord = ControlWord();
    const LONGLONG t0 = Now();
    g_collecting = true;
    g_loadScripts(mgr, edx);
    g_collecting = false;
    // the first script of a name belongs to the map's entry of that name
    std::unordered_map<std::string, Effect*> byName;
    for (Effect* e : g_effects) {
        Effect*& first = byName[e->name];
        if (!first) {
            first = e;
            continue;
        }
        Effect* last = first;
        while (last->next) last = last->next;
        last->next = e;
    }
    const Map* map = reinterpret_cast<const Map*>(static_cast<BYTE*>(mgr) + 0x10);
    size_t unknown = 0;
    std::vector<Node*> todo;
    if (map->head->parent && !map->head->parent->isNil) todo.push_back(map->head->parent);
    while (!todo.empty()) {
        Node* n = todo.back();
        todo.pop_back();
        if (!n->left->isNil) todo.push_back(n->left);
        if (!n->right->isNil) todo.push_back(n->right);
        const auto it = byName.find(Lower(n->name));
        if (it == byName.end()) {
            ++unknown;
            continue;
        }
        it->second->node = n;
        g_byNode[n] = it->second;
    }
    if (unknown || g_byNode.size() != byName.size()) {   // never seen; the game would miss effects: compile them all now, as it does itself
        ds2::log().Write("FAIL FastStart: %u of the %u effect names do not fit their scripts - all effects are compiled now", static_cast<unsigned>(unknown + byName.size() - g_byNode.size()),
                         static_cast<unsigned>(map->size));
        g_byNode.clear();
        g_effects.clear();
        g_loadScripts(mgr, edx);
        return;
    }
    // What the last script leaves in the compiler gets into the next one (scriptstore.cpp), so the game's last one is compiled now.
    for (auto e = g_effects.rbegin(); e != g_effects.rend(); ++e) {
        if (!(*e)->node) continue;
        Compile(*e, false, false);
        break;
    }
    // the menu's order: as the game made them (second scripts of a name only on demand)
    g_effects.erase(std::remove_if(g_effects.begin(), g_effects.end(), [](const Effect* e) { return !e->node; }), g_effects.end());
    ds2::log().Write("effects: %u scripts are compiled when they are first wanted, the rest in the menu (list made in %.0f ms)", static_cast<unsigned>(g_effects.size()), MsSince(t0));
}

// The look-up in CloneScript.
Node** __fastcall FindHook(Map* map, void* edx, Node** out, const void* name) {
    Node** r = g_find(map, edx, out, name);
    Node* n = *r;
    if (n == map->head || n->handle) return r;
    const auto it = g_byNode.find(n);
    if (it == g_byNode.end()) return r;
    if (it->second->failed || !Compile(it->second, true)) *r = map->head;   // not found, as in a start that compiled it in vain
    return r;
}

bool InMenu() {
    void* ws = g_worldState ? g_worldState() : nullptr;
    if (!ws || !g_getState) return false;
    switch (g_getState(ws)) {
        case 5:    // main_menu
        case 21: case 23: case 24: case 25: case 27:   // sp_main_menu, character, map and difficulty select, load screen
        case 33: case 34: case 35: case 36: case 37: case 38: case 39: case 40:   // multiplayer: provider, internet, lan, match maker, staging area, character and map select
            return true;
    }
    return false;
}

constexpr double kMenuMsPerFrame = 6.0;

bool g_store, g_menuSeen;

void OnFrame(IDirect3DDevice9*) {
    if (g_store) ScriptStoreFrame();
    EffectStoreFrame();
    if (g_menuDone || GetCurrentThreadId() != g_mainThread || !InMenu()) return;
    if (!g_menuSeen) {
        g_menuSeen = true;
        ScriptStoreMenu();
        if (g_store) LogScriptStore("before the main menu");
        LogFileMaps("before the main menu");
        LogContentIndex();
    }
    const LONGLONG t0 = Now();
    while (g_next < g_effects.size()) {
        Effect* e = g_effects[g_next++];
        if (e->node->handle || e->failed) continue;
        Compile(e, false);
        if (MsSince(t0) >= kMenuMsPerFrame) return;
    }
    g_menuDone = true;
    if (g_effects.empty()) return;
    if (g_store) LogScriptStore("with all effects");
    ds2::log().Write("effects: all there: %u in the menu (%.0f ms), %u when wanted (%.0f ms), %u do not compile; the longest took %.1f ms ('%s')", g_stats.menu, g_stats.menuMs, g_stats.wanted,
                     g_stats.wantedMs, g_stats.failed, g_stats.longest, g_stats.longestName);
}

constexpr BYTE kLoadPrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x60};
constexpr char kLoadPattern[] = "55 8B EC 83 EC 60 53 56 8B F1 8B 4E 14 8B 01 3B C1 57 89 45 F8 74 18 8D 48 10 E8";
constexpr char kClonePattern[] = "55 8B EC 83 EC 24 53 56 8B 75 08 57 B8 ?? ?? ?? ?? 6A 01 89 45 F8 89 45 F4 6A 00 8D 45 FC 8B D9 50 8B CE C6 45 FC 3F E8";
// offsets of the calls from the functions' starts, the same in both exes
constexpr DWORD kReleaseCall = 0x1A, kCreateCall = 0xFD, kIsValidCall = 0x105, kLoadFindCall = 0x118, kCloneFindCall = 0x65, kCopyCall = 0x1C;

bool IsCall(DWORD at) { return *reinterpret_cast<const BYTE*>(at) == 0xE8; }

}  // namespace

static void InstallEffects() {
    const DWORD load = ds2::FindUnique(kLoadPattern), clone = ds2::FindUnique(kClonePattern);
    if (!load || !clone) {
        ds2::log().Write("SKIP FastStart: %s not found (different exe build?)", load ? "the effect look-up" : "the effect loader");
        return;
    }
    if (!IsCall(load + kReleaseCall) || !IsCall(load + kCreateCall) || !IsCall(load + kIsValidCall) || !IsCall(load + kLoadFindCall) || !IsCall(clone + kCloneFindCall) ||
        Rel32Target(load + kLoadFindCall) != Rel32Target(clone + kCloneFindCall)) {
        ds2::log().Write("SKIP FastStart: unexpected code at %08lX / %08lX (different exe build?)", load, clone);
        return;
    }
    const DWORD create = Rel32Target(load + kCreateCall);
    if (!IsCall(create + kCopyCall)) {
        ds2::log().Write("SKIP FastStart: unexpected code at %08lX (different exe build?)", create);
        return;
    }
    g_create = reinterpret_cast<Create_t>(create);
    g_isValid = reinterpret_cast<IsValid_t>(Rel32Target(load + kIsValidCall));
    g_release = reinterpret_cast<Release_t>(Rel32Target(load + kReleaseCall));
    g_copyRequest = reinterpret_cast<CopyRequest_t>(Rel32Target(create + kCopyCall));
    g_find = reinterpret_cast<Find_t>(Rel32Target(clone + kCloneFindCall));
    // the look-up first: it does nothing until the loader hook has made a list
    if (!ds2::RedirectCall(clone + kCloneFindCall, Rel32Target(clone + kCloneFindCall), reinterpret_cast<DWORD>(FindHook), "FastStart (look-up)")) return;
    if (!ds2::RedirectCall(load + kIsValidCall, Rel32Target(load + kIsValidCall), reinterpret_cast<DWORD>(IsValidHook), "FastStart (valid)")) return;
    if (!ds2::RedirectCall(load + kCreateCall, create, reinterpret_cast<DWORD>(CreateHook), "FastStart (compile)")) return;
    g_loadScripts = static_cast<LoadScripts_t>(ds2::Detour(load, kLoadPrologue, sizeof(kLoadPrologue), reinterpret_cast<void*>(LoadScriptsHook), "FastStart (loader)"));
}

void InstallFastStart() {
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2Fixes");
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2Fixes fast start";
    cb.priority = 910;
    cb.Frame = OnFrame;
    if (!hub || !(hub->Register(&cb) & ds2::d3dhub::kHavePresent)) {
        ds2::log().Write("SKIP FastStart: the Present hook is not available");
        return;
    }
    QueryPerformanceFrequency(&g_freq);
    g_mainThread = GetCurrentThreadId();
    HMODULE exe = GetModuleHandleA(nullptr);
    g_worldState = reinterpret_cast<Singleton_t>(GetProcAddress(exe, "?FUBI_GetClassSingleton@WorldState@@CAPAV1@XZ"));
    g_getState = reinterpret_cast<GetState_t>(GetProcAddress(exe, "?GetCurrentState@WorldState@@QBE?AW4eWorldState@@XZ"));
    InstallFileMaps();
    InstallAvailableCheck();
    InstallContentIndex();
    InstallLoadingPause();
    InstallEffectStore();
    InstallCubeMaps();
    g_store = InstallScriptStore();
    if (!ScriptStoreGameOrder()) InstallEffects();
}
