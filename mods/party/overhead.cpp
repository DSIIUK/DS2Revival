// The names and the bars over the heads (two switches of the game) for the members without a place in the panel. The game draws them for its six places, from
// windows numbered one to six. These members get windows of their own, made from the same templates, and go through the same two functions.
#include "../common/plugin.h"
#include "party.h"
#include <cmath>

namespace party {
namespace {

constexpr int kPlaces = 6, kPlaceHeight = 0x0C, kPlaceGoid = 0xC0, kLabels = 0x18;   // UIPartyManager: six places, then six names; a place: height of the name, member

template <class T> T Export(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }
using Labels = void(__fastcall*)(void* self, void*);
using Bars = void(__fastcall*)(void* self, void*, void* go, void* life, void* mana);
using Volume = void(__fastcall*)(void* aspect, void*, float* turn, float* middle, float* half, int bones);
Labels g_labels;
Bars g_bars;
Volume g_volume;
size_t g_labelsOn;   // UIPartyManager: are the names shown?
struct Game {
    void*(__cdecl* shell)() = Export<void*(__cdecl*)()>("?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ");
    void*(__cdecl* goDb)() = Export<void*(__cdecl*)()>("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ");
    void*(__fastcall* find)(void*, void*, const char* window, const char* iface) = Export<decltype(find)>("?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0@Z");
    void*(__fastcall* create)(void*, void*, const char* iface, const char* block, const char* name) = Export<decltype(create)>("?CreateUIWindow@UIShell@@QAEPAVUIWindow@@PBD00@Z");
    void(__fastcall* show)(void*, void*, bool on) = Export<decltype(show)>("?FUBI_RENAME_SetVisible@UIWindow@@QAEX_N@Z");
    void*(__fastcall* aspect)(void* go, void*) = Export<decltype(aspect)>("?GetAspect@Go@@QAEPAVGoAspect@@XZ");
    void*(__fastcall* placement)(void* go, void*) = Export<decltype(placement)>("?GetPlacement@Go@@QAEPAVGoPlacement@@XZ");
    const float*(__fastcall* position)(void* placement, void*) = Export<decltype(position)>("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ");
    bool(__fastcall* selected)(void* go, void*) = Export<decltype(selected)>("?IsSelected@Go@@QBE_NXZ");
    bool(__fastcall* shown)(void* window, void*) = Export<decltype(shown)>("?GetVisible@UIWindow@@QBE_NXZ");
    bool(__fastcall* visible)(void* aspect, void*) = Export<decltype(visible)>("?GetIsVisible@GoAspect@@QBE_NXZ");
    bool(__fastcall* pointedAt)(void* db, void*, DWORD goid) = Export<decltype(pointedAt)>("?IsMouseShadowed@GoDb@@QBE_NPBUGoid_@@@Z");
    bool Whole() const { return shell && goDb && find && create && show && aspect && placement && position && selected && shown && visible && pointedAt; }
};
const Game& G() { static const Game g; return g; }

struct Over {
    void *name = nullptr, *life = nullptr, *mana = nullptr;
    DWORD goid = 0;
    float height = 0;
};
std::vector<Over> g_over;   // as many as there were members without a place at once, in sixes: the function for the names wants six windows

void* Window(const char* iface, const char* block, const char* name) {
    void* shell = G().shell();
    void* w = G().find(shell, nullptr, name, iface);
    return w ? w : G().create(shell, nullptr, iface, block, name);
}

// The windows go when the game lays its interface out anew (a new world); then they are made again. They go together, so one of each interface is looked up per
// frame (as in panel.cpp).
bool g_same;
void LookUp() {
    void* const shell = G().shell();
    g_same = !g_over.empty() && g_over[0].name && g_over[0].life && G().find(shell, nullptr, "revival_over_0_0", "member_labels") == g_over[0].name && G().find(shell, nullptr, "revival_over_0_1", "status_bars") == g_over[0].life;
    if (!g_same) g_over.assign(g_over.size(), Over());
}
void Hide(void* w) { if (G().shown(w, nullptr)) G().show(w, nullptr, false); }   // (telling a hidden window to hide is not free)
bool Ready(Over& o, int n) {
    if (g_same && o.name && o.life && o.mana) return true;
    char name[3][40];
    for (int i = 0; i < 3; ++i) sprintf_s(name[i], "revival_over_%d_%d", n, i);
    o = Over();
    o.name = Window("member_labels", "ui:interfaces:backend:member_labels:member_labels:member_1", name[0]);
    o.life = Window("status_bars", "ui:interfaces:backend:status_bars:status_bars:health_bar_1", name[1]);
    o.mana = Window("status_bars", "ui:interfaces:backend:status_bars:status_bars:mana_bar_1", name[2]);
    return o.name && o.life && o.mana;
}

// As the game does it for a member that gets a place: the upper edge of the figure as it stands, and a little more.
float Height(void* go) {
    float turn[9] = {}, middle[3] = {}, half[3] = {};
    g_volume(G().aspect(go, nullptr), nullptr, turn, middle, half, -1);
    float up = 0;
    for (int i = 0; i < 3; ++i) up += std::fabs(turn[3 + i] * half[i]);
    const float over = middle[1] + up - G().position(G().placement(go, nullptr), nullptr)[1] + .2f;
    return over > 0 && over < 20 ? over : 2;
}

void __fastcall HookLabels(void* self, void*) {
    g_labels(self, nullptr);
    const std::vector<DWORD> rest = WithoutPlace();
    if ((rest.empty() && g_over.empty()) || !G().shell()) return;
    const size_t want = (rest.size() + kPlaces - 1) / kPlaces * kPlaces;
    static unsigned games;
    if (games != g_games) games = g_games, g_over.assign(g_over.size(), Over());   // looked up again by name
    if (g_over.size() < want) g_over.resize(want);
    LookUp();
    void* db = G().goDb();
    for (size_t at = 0; at < g_over.size(); at += kPlaces) {
        alignas(4) char six[0x200] = {}, place[kPlaces][kPlaceGoid + 8] = {};   // what the function reads of the panel: places, names, the switch
        six[g_labelsOn] = static_cast<char*>(self)[g_labelsOn];
        for (int i = 0; i < kPlaces; ++i) {
            Over& o = g_over[at + i];
            if (!Ready(o, static_cast<int>(at) + i)) return;
            void* go = at + i < rest.size() ? GoOf(rest[at + i]) : nullptr;
            if (go && o.goid != rest[at + i]) o.goid = rest[at + i], o.height = Height(go);
            reinterpret_cast<void**>(six + kLabels)[i] = o.name;
            if (go) {
                *reinterpret_cast<DWORD*>(place[i] + kPlaceGoid) = o.goid, *reinterpret_cast<float*>(place[i] + kPlaceHeight) = o.height;
                reinterpret_cast<void**>(six)[i] = place[i];
            }
            if (go && (G().selected(go, nullptr) || G().pointedAt(db, nullptr, o.goid)) && G().visible(G().aspect(go, nullptr), nullptr)) g_bars(self, nullptr, go, o.life, o.mana);
            else Hide(o.life), Hide(o.mana);
        }
        g_labels(six, nullptr);
    }
}

}  // namespace

bool InstallOverhead() {
    const BYTE head[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x7C};
    const DWORD labels = FindCode("55 8B EC 83 EC 7C A1 ?? ?? ?? ?? 53 89 45 FC 8B D9 E8 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 38 83 ?? ?? 00 00 0F 84");
    const DWORD bars = FindCode("55 8B EC 83 EC 10 A1 ?? ?? ?? ?? 80 B8 85 00 00 00 00 53 56 57 0F 85"), volume = FindCode("55 8B EC D9 41 1C 8B 51 04 D8 49 18 8B 41 40 56 FF 75 14 8B 72 50");
    if (!labels || !bars || !volume || !G().Whole()) return ds2::log().Write("SKIP PartySize: the names and bars over the heads were not found (different exe build?)"), false;
    g_labelsOn = *reinterpret_cast<DWORD*>(labels + 32);
    if (g_labelsOn < 0x100 || g_labelsOn >= 0x200) return ds2::log().Write("SKIP PartySize: the switch for the names is not where it should be"), false;
    g_bars = reinterpret_cast<Bars>(bars), g_volume = reinterpret_cast<Volume>(volume);
    return (g_labels = static_cast<Labels>(ds2::Detour(labels, head, sizeof head, reinterpret_cast<void*>(HookLabels), "party: names and bars over the heads"))) != nullptr;
}

}  // namespace party
