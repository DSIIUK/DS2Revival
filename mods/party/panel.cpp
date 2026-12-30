// The party panel with more than six members.
//
// UIPartyManager has six places, laid out one below the other on the left (inventory, spell book, trade, powers and buffs hang on a place). They stay as
// they are: whoever has a place works exactly as in the original game. The others get a small portrait with health and mana beside the panel, made of the
// windows the game itself uses for the portraits of other players in multiplayer. Selecting one of them (a click on the small portrait or on the member
// in the world) gives them the sixth place, and who had it gets the small portrait; the click then goes on to the real portrait, so Shift, a right click, a
// double click and an item in the hand do what they always do. Shift+F1 to F6 select the members seven to twelve, as F1 to F6 select the first six.
//
// The windows are created at run time from templates that are in the game's files (UIShell::CreateUIWindow), so no file is shipped for them. They belong to
// the panel's own interface and come and go with it. With six members or fewer nothing here does anything.
#include "../common/plugin.h"
#include "party.h"
#include "partyfile.h"
#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

namespace party {
namespace {

template <class T> T Export(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }
using This = void*(__fastcall*)(void* self, void*);
using Int = int(__fastcall*)(void* self, void*);
using Bool = bool(__fastcall*)(void* self, void*);
using Ratio = float(__fastcall*)(void* self, void*);

struct Game {
    void*(__cdecl* shell)() = Export<void*(__cdecl*)()>("?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ");
    void*(__cdecl* goDb)() = Export<void*(__cdecl*)()>("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ");
    using Find = void*(__fastcall*)(void*, void*, const char* window, const char* iface);
    Find find = Export<Find>("?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0@Z");
    using Create = void*(__fastcall*)(void*, void*, const char* iface, const char* block, const char* name);
    Create create = Export<Create>("?CreateUIWindow@UIShell@@QAEPAVUIWindow@@PBD00@Z");
    using Send = bool(__fastcall*)(void*, void*, int message, const char* window, const char* iface);
    Send send = Export<Send>("?SendUIMessage@UIShell@@QAE_NW4eUIMessage@@PBD1@Z");
    using SetRect = void(__fastcall*)(void*, void*, int left, int right, int top, int bottom, bool relative);
    SetRect setRect = Export<SetRect>("?FUBI_RENAME_SetRect@UIWindow@@QAEXHHHH_N@Z");
    using Texture = bool(__fastcall*)(void*, void*, const char* name, bool keep);
    Texture texture = Export<Texture>("?FUBI_RENAME_LoadTexture@UIWindow@@QAE_NPBD_N@Z");
    using Show = void(__fastcall*)(void*, void*, bool on);
    Show show = Export<Show>("?FUBI_RENAME_SetVisible@UIWindow@@QAEX_N@Z");
    Show hasTexture = Export<Show>("?SetHasTexture@UIWindow@@QAEX_N@Z");
    using Open = bool(__fastcall*)(void*, void*, const char** name);
    Open open = Export<Open>("?IsInterfaceVisible@UIShell@@QAE_NABV?$gpbstring@D@@@Z");
    Int screenWidth = Export<Int>("?GetScreenWidth@UIShell@@QBEHXZ");
    Bool item = Export<Bool>("?GetItemActive@UIShell@@QAE_NXZ");   // is there an item at the mouse?
    using Group = void(__fastcall*)(void*, void*, const char** name);
    Group group = Export<Group>("?SetGroup@UIWindow@@QAEXABV?$gpbstring@D@@@Z");
    using Order = bool(__fastcall*)(void*, void*, const char** iface, const char** window, int order);
    Order order = Export<Order>("?UpdateWindowDrawOrder@UIShell@@QAE_NABV?$gpbstring@D@@0H@Z");
    This deselect = Export<This>("?DeselectAll@GoDb@@QAEXXZ");
    using Pick = bool(__fastcall*)(void*, void*, DWORD goid);
    Pick select = Export<Pick>("?Select@GoDb@@QAE_NPBUGoid_@@@Z"), setFocus = Export<Pick>("?RSSetFocusGo@GoDb@@QAEPAUCookie__@FuBi@@PBUGoid_@@@Z");
    Bool visible = Export<Bool>("?GetVisible@UIWindow@@QBE_NXZ"), over = Export<Bool>("?FUBI_RENAME_GetRollover@UIWindow@@QAE_NXZ");
    Int x = Export<Int>("?GetPositionX@UIWindow@@QBEHXZ"), y = Export<Int>("?GetPositionY@UIWindow@@QBEHXZ"), width = Export<Int>("?GetWidth@UIWindow@@QBEHXZ");
    Int height = Export<Int>("?GetScreenHeight@UIShell@@QBEHXZ");
    Bool left = Export<Bool>("?GetLButtonDown@UIShell@@QBE_NXZ"), right = Export<Bool>("?GetRButtonDown@UIShell@@QBE_NXZ");
    This go = Export<This>("?GetGo@Goid_@@ABEPAVGo@@XZ"), aspect = Export<This>("?GetAspect@Go@@QAEPAVGoAspect@@XZ"), focus = Export<This>("?GetFocusGo@GoDb@@QBEPBUGoid_@@XZ");
    Bool selected = Export<Bool>("?IsSelected@Go@@QBE_NXZ");
    Ratio life = Export<Ratio>("?GetCurrentLife@GoAspect@@QBEMXZ"), mostLife = Export<Ratio>("?GetMaxLife@GoAspect@@QBEMXZ"), mana = Export<Ratio>("?GetManaRatio@GoAspect@@QBEMXZ");
    using State = int(__fastcall*)(void*, void*);
    State state = Export<State>("?GetLifeState@GoAspect@@QBE?AW4eLifeState@@XZ");
    bool Whole() const {
        return open && screenWidth && item && group && order && deselect && select && setFocus && shell && goDb && find && create && send && setRect && texture && show && hasTexture && visible && over && x && y && width && height && left && right && go && aspect && focus &&
               selected && life && mostLife && mana && state;
    }
};
const Game& G() { static const Game g; return g; }

// The game's string is a pointer to the characters with {length, reserved, references} before them; with this many references it is never freed.
struct Text {
    int length, reserved;
    long refs;
    char text[600];
};
void Put(Text& t, const char* s) {
    t.reserved = 0, t.refs = 0x20000000;
    strncpy_s(t.text, s, _TRUNCATE);
    t.length = static_cast<int>(strlen(t.text));
}

using Update = void(__fastcall*)(void* self, void*, float seconds);
using Copy = void*(__fastcall*)(void* to, void*, const void* from);
using Status = void(__fastcall*)(void* bar, void*, float part);
Update g_update;
Copy g_copy;
Status g_status;
// What the game does with the mouse on a large portrait, found by the pattern of its code (the same in both games).
using Do = void(__fastcall*)(void* self, void*, DWORD what);
Do g_under, g_drop, g_cast;   // this member is under the mouse; the item at the mouse is for the member under it; the power at the mouse is for a place's member
This g_closeShop, g_closePages;

// UIPartyManager: the six places (+0; a place's member is a goid at +0xC0) and the size of the party it was laid out for (+0x80). The same in both games.
constexpr int kPlaces = 6, kGoid = 0xC0, kLaidOutFor = 0x80;
DWORD InPlace(void* self, int i) {
    const char* p = static_cast<char**>(self)[i];
    return p ? *reinterpret_cast<const DWORD*>(p + kGoid) : 0;
}

void* g_shell;
void* g_manager;         // UIPartyManager
DWORD g_had[kPlaces];   // who had which place before the panel is laid out: the game empties all places first

// The members in the party's order; who of them has a place, and the others in the order of their small portraits.
std::vector<DWORD> g_order, g_placed, g_rest;
struct Earned { DWORD goid, at; int have; bool risen; };   // skill points of a member without a place
std::vector<Earned> g_points;
bool Has(const std::vector<DWORD>& v, DWORD id) { return std::find(v.begin(), v.end(), id) != v.end(); }

void Sort(const std::vector<DWORD>& members) {
    auto gone = [&](DWORD id) { return !Has(members, id); };
    g_placed.erase(std::remove_if(g_placed.begin(), g_placed.end(), gone), g_placed.end());
    g_rest.erase(std::remove_if(g_rest.begin(), g_rest.end(), gone), g_rest.end());
    for (DWORD id : members)
        if (!Has(g_placed, id) && !Has(g_rest, id)) g_rest.push_back(id);
    while (g_placed.size() < kPlaces && !g_rest.empty()) g_placed.push_back(g_rest.front()), g_rest.erase(g_rest.begin());
}

bool Open(const char* iface) {
    static Text t;
    Put(t, iface);
    const char* name = t.text;
    return G().open(g_shell, nullptr, &name);
}
DWORD g_shown;         // the member in control, whose page may be open
bool g_onlyMoved;      // the panel is laid out again for a member who changed places, not for a member who came or left
bool Bring(void* self, DWORD id) {
    auto at = std::find(g_rest.begin(), g_rest.end(), id);
    if (at == g_rest.end() || g_placed.size() < kPlaces) return false;
    int place = kPlaces - 1;   // always the sixth place - unless the page of that member is open
    if (InPlace(self, place) == g_shown && (Open("character_header_tabs") || Open("pet_header_tabs"))) --place;
    auto last = std::find(g_placed.begin(), g_placed.end(), InPlace(self, place));
    std::swap(*at, last == g_placed.end() ? g_placed.back() : *last);
    *reinterpret_cast<int*>(static_cast<char*>(self) + kLaidOutFor) = -1;   // laid out again in this frame
    return g_onlyMoved = true;
}

// Laying the panel out closes the shop and the pages of the members, as somebody has come or left. When two members only change places these stay open.
void __fastcall HookCloseShop(void* self, void*) {
    if (!g_onlyMoved) g_closeShop(self, nullptr);
}
void __fastcall HookClosePages(void* self, void*) {
    if (!g_onlyMoved) g_closePages(self, nullptr);
    g_onlyMoved = false;
}

// The panel lays itself out from a copy of the party's list of members. Those without a place are taken out of the copy. The others are put in the order of
// their places, new ones last: the game empties all places first and gives a new member the first empty one, even if that is somebody's own who comes later
// in the list and then takes it back; the new one would be in no place at all. (In a party of six the new one is always the last.)
void* __fastcall HookCopy(void* to, void*, const void* from) {
    void* r = g_copy(to, nullptr, from);
    void*** list = static_cast<void***>(to);
    std::vector<DWORD> before;
    before.swap(g_order);
    for (void** at = list[0]; at && at < list[1]; ++at)
        if (*at && IsMember(*at)) g_order.push_back(GoidOf(*at));
    g_onlyMoved = g_onlyMoved && g_order == before;
    Sort(g_order);
    g_points.erase(std::remove_if(g_points.begin(), g_points.end(), [](const Earned& p) { return !Has(g_rest, p.goid); }), g_points.end());
    if (g_order.size() <= kPlaces && before.size() <= kPlaces) return r;
    void** out = list[0];
    for (void** at = list[0]; at < list[1]; ++at)
        if (!*at || !Has(g_rest, GoidOf(*at))) *out++ = *at;
    list[1] = out;
    const auto place = [](void* go) {
        int i = 0;
        while (i < kPlaces && !(go && g_had[i] == GoidOf(go))) ++i;
        return i;
    };
    std::stable_sort(list[0], out, [&](void* a, void* b) { return place(a) < place(b); });
    return r;
}

// --- The small portraits --------------------------------------------------------------------------------------------------------------------------
constexpr char kIface[] = "character_awp";
#define MP "ui:interfaces:multiplayer:mp_awp:"
#define AWP "ui:interfaces:backend:character_awp:character_awp:"
enum Part { Back, Face, Stone, Chosen, Low, Down, Risen, Over, Frame, Health, Mana, Points, Press, kParts };   // from the back to the front
constexpr int kOrder = 600;   // ... from this number on: in front of the panel's own windows
struct Piece { const char* block; int x, y, w, h; const char* texture; } const kPieces[kParts] = {
    {MP "player1_slot1_fill", 4, 2, 39, 40},
    {MP "player1_slot1:player1_slot1_portrait", 9, 4, 32, 40},
    {AWP "awp_itemslot_portrait_1:window_tombstone_1", 9, 8, 32, 32},
    {AWP "awp_itemslot_portrait_1:awp_portrait_selection_1", 2, -4, 46, 57},   // these four lie around the face as they do in the panel
    {AWP "awp_itemslot_portrait_1:awp_portrait_health_warning_1", 2, -4, 46, 57},
    {AWP "awp_itemslot_portrait_1:awp_portrait_unconscious_1", 9, 4, 32, 40},
    {AWP "awp_itemslot_portrait_1:window_tombstone_1", 9, 8, 32, 32, "b_gui_el_levelup"},   // (the panel's own one is a button)
    {AWP "awp_itemslot_portrait_1:awp_portrait_rollover_1", 2, -4, 46, 57},
    {MP "player1_slot1:player1_slot1_bk", 0, 0, 46, 48},
    {AWP "awp_status_health_1", 6, 41, 38, 6},
    {AWP "awp_status_mana_1", 6, 47, 38, 5},
    {AWP "awp_itemslot_portrait_1:window_tombstone_1", -1, 27, 16, 16, "b_gui_ig_m_chiclet-skills-up"},
    {"ui:interfaces:backend:teleport:quick_teleport", 0, 0, 46, 52},
};
constexpr int kStepX = 46, kStepY = 54;

struct Small {
    void* w[kParts] = {};
    DWORD goid = 0;
    int x = -1, y = -1;
    bool on = false, low = false;
    int ring = -1;   // the ring in "Chosen": 1 the bright one of the member in control, 0 the thin one of the others
};
Small g_small[partyfile::kMost];

// (Asked each time: the game shows and hides windows on its own, by group and with the interface.)
void Show(Small& s, int part, bool on) {
    if (s.w[part] && G().visible(s.w[part], nullptr) != on) G().show(s.w[part], nullptr, on);
}

// The windows go when the game lays its interface out anew (a new world); then they are made again. All of them belong to one interface and go together, and the
// game's search by name goes through every open interface: one window is looked up per frame, and while it is the one we know, so are the others.
bool g_same;
void* g_edges[2 * kPlaces];   // the panel's own windows whose right edge counts (Edge)
void LookUp() {
    char name[40];
    sprintf_s(name, "revival_party_0_%d", static_cast<int>(Press));
    void* const first = g_small[0].w[Press];
    g_same = first && G().find(g_shell, nullptr, name, kIface) == first;
    if (first && !g_same)
        for (Small& s : g_small) s = Small();   // also those that are not shown now: they may be shown again later
    for (int i = 0; i < 2 * kPlaces; ++i) {
        if (g_same && g_edges[i]) continue;
        sprintf_s(name, i % 2 ? "awp_itemslot_portrait_%d" : "button_scroll_drag_%d", i / 2 + 1);
        g_edges[i] = G().find(g_shell, nullptr, name, kIface);
    }
}
bool Ready(Small& s, int n) {
    if (g_same && s.w[Press]) return true;
    char name[40];
    sprintf_s(name, "revival_party_%d_%d", n, static_cast<int>(Press));
    void* have = G().find(g_shell, nullptr, name, kIface);
    if (have && have == s.w[Press]) return true;
    s = Small();
    for (int p = 0; p < kParts; ++p) {
        sprintf_s(name, "revival_party_%d_%d", n, p);
        s.w[p] = G().find(g_shell, nullptr, name, kIface);
        if (!s.w[p]) s.w[p] = G().create(g_shell, nullptr, kIface, kPieces[p].block, name);
        if (!s.w[p] && (p == Stone || p == Chosen || p == Low || p == Down || p == Risen || p == Over || p == Points)) continue;   // a mod's interface may lack one of these: the portrait works without
        if (!s.w[p]) {
            static bool told;
            if (!told) told = true, ds2::log().Write("party: the small portraits could not be made (%s)", kPieces[p].block);
            return false;
        }
        if (kPieces[p].texture) G().texture(s.w[p], nullptr, kPieces[p].texture, false);
        G().show(s.w[p], nullptr, false);
        static Text iface, window, group;   // a group of their own: the game shows the groups of the templates now and then
        Put(iface, kIface), Put(window, name), Put(group, "revival_party");
        const char *a = iface.text, *b = window.text, *c = group.text;
        G().group(s.w[p], nullptr, &c);
        G().order(g_shell, nullptr, &a, &b, kOrder + p);
    }
    return true;
}

// Skill points to give out: the panel shows a small cross then, and a large one over the face from the moment the member rises a level until the page is opened
// (or the panel is laid out anew). Counted twice a second, as the game goes through all skills for it. (Pets have no such points.)
using Free = int(__fastcall*)(void* records, void*, void* go);
Free g_free;
void** g_records;
const Earned& PointsOf(void* go, DWORD goid) {
    static auto hasPet = Export<bool(__fastcall*)(void*, void*)>("?HasPet@Go@@QBE_NXZ");
    const DWORD now = GetTickCount();
    auto p = std::find_if(g_points.begin(), g_points.end(), [&](const Earned& q) { return q.goid == goid; });
    const bool first = p == g_points.end();
    if (first) g_points.push_back({goid, now - 1000, 0, false}), p = g_points.end() - 1;
    if (now - p->at >= 500) {
        const int have = g_free && *g_records && hasPet && !hasPet(go, nullptr) ? g_free(*g_records, nullptr, go) : 0;
        p->risen = have > 0 && (p->risen || (!first && have > p->have)), p->have = have, p->at = now;
    }
    return *p;
}

// A bar keeps the full length of its template (UIStatusBar +0x178, the same in both games): ours are shorter.
void Fill(Small& s, int part, float full) {
    if (!s.w[part]) return;
    *reinterpret_cast<float*>(static_cast<char*>(s.w[part]) + 0x178) = static_cast<float>(part == Down ? kPieces[part].h : kPieces[part].w);
    g_status(s.w[part], nullptr, full);
}

void Hide(Small& s) {
    if (!s.on) return;
    for (int p = 0; p < kParts; ++p) Show(s, p, false);
    s.on = s.low = false;
}

// The panel is updated in every frame of a running game. After a pause it may be another game, reached through the main menu: the windows remembered from before
// are gone then, and another one may lie at the same address. So everything is looked up again by name; what is there (it was only a pause) is hidden first.
void AfterPause() {
    static DWORD last;
    const DWORD now = GetTickCount(), since = now - last;
    last = now;
    if (since < 250) return;
    ++g_games;
    for (int n = 0; n < partyfile::kMost; ++n) {
        g_small[n] = Small();
        for (int p = 0; p < kParts; ++p) {
            char name[40];
            sprintf_s(name, "revival_party_%d_%d", n, p);
            void* w = G().find(g_shell, nullptr, name, kIface);
            if (w) G().show(w, nullptr, false);
        }
    }
}

void Draw(Small& s, DWORD goid, int x, int y) {
    void* go = GoOf(goid);
    void* aspect = go ? G().aspect(go, nullptr) : nullptr;
    if (!aspect) return Hide(s);
    if (s.x != x || s.y != y) {
        for (int p = 0; p < kParts; ++p) {
            const Piece& k = kPieces[p];
            if (s.w[p]) G().setRect(s.w[p], nullptr, x + k.x, x + k.x + k.w, y + k.y, y + k.y + k.h, false);
        }
        s.x = x, s.y = y;
    }
    if (s.goid != goid) {
        const std::string icon = PortraitOf(go);
        if (!icon.empty()) G().texture(s.w[Face], nullptr, icon.c_str(), false);
        G().hasTexture(s.w[Face], nullptr, !icon.empty());
        s.goid = goid;
    }
    const float most = G().mostLife(aspect, nullptr), life = most > 0 ? G().life(aspect, nullptr) / most : 0;
    const int state = G().state(aspect, nullptr);
    const bool up = state == 1, out = state == 2, dead = !up && !out;
    // Unconscious members have less than no health. The red layer is the large portrait's: full where they die, 0.4 / 1.06 at zero (measured there).
    Fill(s, Health, up ? life : 0), Fill(s, Mana, G().mana(aspect, nullptr)), Fill(s, Down, (std::min)(1.f, (std::max)(0.f, (.4f - life) / 1.06f)));
    Show(s, Back, true), Show(s, Face, !dead), Show(s, Stone, dead), Show(s, Frame, true), Show(s, Health, true), Show(s, Mana, true), Show(s, Press, true);
    G().hasTexture(s.w[Press], nullptr, false);   // only its area counts; as a button it gets its picture back under the cursor
    Show(s, Down, out);
    const bool low = up && life <= .3f;
    if (low && !s.low && s.w[Low]) {   // the game's own flashing, which is in the window's template
        char name[40];
        sprintf_s(name, "revival_party_%d_%d", static_cast<int>(&s - g_small), static_cast<int>(Low));
        Show(s, Low, true), G().send(g_shell, nullptr, 73, name, kIface);
    }
    s.low = low;
    Show(s, Low, low);
    const bool chosen = G().selected(go, nullptr);
    const int ring = reinterpret_cast<DWORD>(G().focus(G().goDb(), nullptr)) == goid;
    if (chosen && s.w[Chosen] && s.ring != ring) G().texture(s.w[Chosen], nullptr, ring ? "b_gui_ig_m_awp_port-01-sel" : "b_gui_ig_m_awp_port-01-selthin", false), s.ring = ring;
    Show(s, Chosen, chosen);
    Show(s, Over, G().over(s.w[Press], nullptr));
    const Earned& points = PointsOf(go, goid);
    Show(s, Points, points.have > 0), Show(s, Risen, points.risen);
    s.on = true;
}

// Where the panel ends on the right: its handle, which the player can drag. The pages that open beside the panel (inventory, spell book, specialties, a pet's
// pages, the inventories of all members) would cover the small portraits, so these move to the right of the page: an item can be given to everyone.
int RightOf(void* w) { return w && G().visible(w, nullptr) ? G().x(w, nullptr) + G().width(w, nullptr) : 0; }
constexpr int kShop = 272;   // how wide a shop's page is
bool Edge(int* x, int* y) {
    int panel = 0, page = 0;
    for (void* w : g_edges) panel = (std::max)(panel, RightOf(w));
    if (!panel) return false;
    const struct { const char *iface, *window; int from, to; } pages[] = {{"character_header_tabs", "window_header_bg_2", 0, 0}, {"pet_header_tabs", "window_pet_header_bg_2", 0, 0},
                                                                          {"multi_inventories", "window_inv_bg_3_%d", 1, 6}, {"mini_inventories", "window_inv_bg_2_%d", 1, 6}};
    for (const auto& p : pages) {
        if (!Open(p.iface)) continue;
        for (int n = p.from; n <= p.to; ++n) {
            char name[40];
            sprintf_s(name, p.window, n);
            page = (std::max)(page, RightOf(G().find(g_shell, nullptr, name, p.iface)));
        }
    }
    if (page > panel) {
        // The shops, the innkeeper's list and the vault open beside the page of a member. At the end of the row the small portraits are in nobody's way.
        const struct { const char *iface, *window; } shops[] = {{"store", "window_background"}, {"pet_store", "window_background"}, {"party_reserve_store", "window_background"}, {"party_stash", "window_background"},
                                                                {"enchanter_store", "window_background"}, {"multiplayer_trade", "window_background"}, {"skill_trainer_store", "window_store_bg_1"}};
        for (const auto& s : shops) {
            void* w = Open(s.iface) ? G().find(g_shell, nullptr, s.window, s.iface) : nullptr;
            if (w && G().x(w, nullptr) < page + kStepX) page = (std::max)(page, G().x(w, nullptr) + kShop);
        }
        if (page + kStepX <= G().screenWidth(g_shell, nullptr)) panel = page;
    }
    *x = panel, *y = 2;
    return true;
}

enum { kPress = 9, kDouble = 50 };   // eUIMessage (include/game/ui_message.h)
struct { DWORD goid; int message; } g_then;            // sent to the member's real portrait once the panel is laid out
DWORD g_pressedAt, g_pressed;
int g_pressedOn = -1;

void Mouse(void* self) {
    static bool wasLeft, wasRight;
    const bool left = G().left(g_shell, nullptr), right = G().right(g_shell, nullptr), press = left && !wasLeft, rightPress = right && !wasRight;
    wasLeft = left, wasRight = right;
    int at = -1;
    for (int i = 0; i < static_cast<int>(g_rest.size()) && at < 0; ++i)
        if (g_small[i].on && G().over(g_small[i].w[Press], nullptr)) at = i;
    static DWORD under;
    constexpr int kUnder = 0xC0;   // UIShell: the member (or item) under the mouse; the game clears it with every movement
    if (at >= 0) g_under(g_shell, nullptr, under = g_rest[at]);
    else if (under) {
        if (*reinterpret_cast<DWORD*>(static_cast<char*>(g_shell) + kUnder) == under) g_under(g_shell, nullptr, 0);
        under = 0;
    }
    if (at < 0 || (!press && !rightPress)) return;
    if (press && G().item(g_shell, nullptr)) {   // the game's own answer to an item on a portrait; it asks for no more than the window's page
        if (void* any = G().find(g_shell, nullptr, "awp_itemslot_portrait_1", kIface)) g_drop(g_shell, nullptr, reinterpret_cast<DWORD>(any));
        return;
    }
    if (rightPress) {
        char place[kGoid + 4] = {}, *places[] = {place};
        *reinterpret_cast<DWORD*>(place + kGoid) = under;
        g_cast(places, nullptr, 0);
        return;
    }
    if (at == g_pressedOn && GetTickCount() - g_pressedAt < GetDoubleClickTime()) {   // the member is in the panel since the first click
        g_then = {g_pressed, kDouble}, g_pressedOn = -1;
        return;
    }
    if (Bring(self, under)) g_then = {under, kPress}, g_pressed = under, g_pressedOn = at, g_pressedAt = GetTickCount();
}

// F1 to F6 select the members one to six (the game's own keys): with Shift they select seven to twelve.
using Translate = BOOL(WINAPI*)(const MSG*);
Translate g_translate;
int g_key;
bool Held(int vk) {   // as the game asks for it
    static const DWORD slot = ds2::ImportSlot("USER32.dll", "GetKeyState");
    return (slot ? (*reinterpret_cast<SHORT(WINAPI**)(int)>(slot))(vk) : GetKeyState(vk)) < 0;
}
BOOL WINAPI HookTranslate(const MSG* m) {
    if (m && m->message == WM_KEYDOWN && m->wParam >= VK_F1 && m->wParam <= VK_F6 && !(m->lParam & 0x40000000) && Held(VK_SHIFT) && !Held(VK_CONTROL))
        g_key = static_cast<int>(m->wParam - VK_F1) + kPlaces + 1;
    return g_translate(m);
}
void Key(void* db) {   // the same three calls as in the game's own function for its keys
    const size_t n = g_key - 1;
    g_key = 0;
    if (n >= g_order.size()) return;
    G().deselect(db, nullptr), G().select(db, nullptr, g_order[n]), G().setFocus(db, nullptr, g_order[n]);
}

void Strip() {
    int x = 0, y = 0, n = 0;
    if (!g_rest.empty()) LookUp();
    if (!g_rest.empty() && Edge(&x, &y)) {
        const int rows = (std::max)(1, (G().height(g_shell, nullptr) - 40 - y) / kStepY);
        for (; n < static_cast<int>(g_rest.size()) && n < partyfile::kMost && Ready(g_small[n], n); ++n) Draw(g_small[n], g_rest[n], x + 2 + n / rows * kStepX, y + n % rows * kStepY);
    }
    for (; n < partyfile::kMost; ++n) Hide(g_small[n]);
}

// --- Messages -----------------------------------------------------------------------------------------------------------------------------------
std::mutex g_lock;
std::string g_waiting;

void Box(const std::string& what) {
    using ShowBox = void(__fastcall*)(void*, void*, const char**);
    static auto menu = Export<void*(__cdecl*)()>("?FUBI_GetClassSingleton@UIMenuManager@@CAPAV1@XZ");
    static auto box = Export<ShowBox>("?RCShowDialogBox@UIMenuManager@@QAEXABV?$gpbstring@D@@@Z");
    static auto line = Export<void(__cdecl*)(const char*)>("?Screen@Report@@CAXPBD@Z");
    static auto many = Export<bool(__cdecl*)()>("?IsMultiPlayer@@YA_NXZ");
    // The box is one of the calls that reach every player of a multiplayer game: there it is a line of text on this screen only.
    if (many && !many() && menu && menu() && box) {
        static Text t;
        Put(t, what.c_str());
        const char* s = t.text;
        box(menu(), nullptr, &s);
    } else if (line) {
        line((what + "\n").c_str());
    }
}

// The large crosses belong to the places. When two members only change places, each keeps their own.
void* Cross(int place) {
    char name[40];
    sprintf_s(name, "awp_skill_up_%d", place + 1);
    return G().find(g_shell, nullptr, name, kIface);
}
std::vector<DWORD> Crosses(void* self) {
    std::vector<DWORD> who;
    for (const Earned& p : g_points)
        if (p.risen) who.push_back(p.goid);
    for (int i = 0; i < kPlaces; ++i)
        if (void* w = Cross(i)) if (G().visible(w, nullptr)) who.push_back(InPlace(self, i));
    return who;
}
void GiveBack(void* self, const std::vector<DWORD>& who) {
    for (int i = 0; i < kPlaces; ++i)
        if (void* w = Cross(i)) G().show(w, nullptr, InPlace(self, i) && Has(who, InPlace(self, i)));
    for (DWORD id : g_rest)
        if (Has(who, id) && std::none_of(g_points.begin(), g_points.end(), [&](const Earned& p) { return p.goid == id; })) g_points.push_back({id, GetTickCount() - 1000, 1, true});
}

void __fastcall HookUpdate(void* self, void*, float seconds) {
    g_shell = G().shell(), g_manager = self;
    void* db = G().goDb();
    if (g_shell) AfterPause();
    if (g_shell && db && !g_rest.empty()) {
        Mouse(self);
        if (g_key) Key(db);
        const DWORD focus = reinterpret_cast<DWORD>(G().focus(db, nullptr));
        if (!g_then.goid && Has(g_rest, focus)) Bring(self, focus);   // selected in the world, or with a key
        g_shown = focus;
    }
    const bool moved = g_shell && g_onlyMoved;
    const std::vector<DWORD> crosses = moved ? Crosses(self) : std::vector<DWORD>();
    for (int i = 0; i < kPlaces; ++i) g_had[i] = InPlace(self, i);
    g_update(self, nullptr, seconds);
    if (moved) GiveBack(self, crosses);
    if (g_shell) {
        if (g_then.goid) {
            for (int i = 0; i < kPlaces; ++i)
                if (InPlace(self, i) == g_then.goid) {
                    char name[40];
                    sprintf_s(name, "awp_itemslot_portrait_%d", i + 1);
                    G().send(g_shell, nullptr, g_then.message, name, kIface);
                }
            g_then = {};
        }
        Strip();
    }
    std::string what;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        what.swap(g_waiting);
    }
    if (!what.empty()) Box(what);
}

}  // namespace

unsigned g_games;
void* GoOf(DWORD goid) { return goid ? G().go(reinterpret_cast<void*>(goid), nullptr) : nullptr; }
// Asked of the panel itself, not of our own lists: whoever were in neither would be left out of every order and stay behind at a teleport.
// (Between two games of one session the list may still hold members of the first one until the panel is laid out: they are not there any more.)
const std::vector<DWORD>& WithoutPlace() {
    static std::vector<DWORD> out;
    out.clear();
    if (g_order.size() <= kPlaces || !g_manager) return out;
    const auto add = [&](DWORD id) {
        if (Has(out, id)) return;
        for (int i = 0; i < kPlaces; ++i)
            if (InPlace(g_manager, i) == id) return;
        void* go = GoOf(id);
        if (go && IsMember(go)) out.push_back(id);
    };
    for (DWORD id : g_rest) add(id);
    for (DWORD id : g_order) add(id);
    return out;
}

void Tell(const std::string& what) {
    ds2::log().Write("party: told the player: %s", what.c_str());
    std::lock_guard<std::mutex> hold(g_lock);
    g_waiting = what;
}

bool InstallPanel(const PanelSites& s) {
    if (!G().Whole()) return ds2::log().Write("SKIP PartySize: a function of the game's windows was not found"), false;
    const BYTE head[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C};
    g_translate = static_cast<Translate>(ds2::HookImport("USER32.dll", "TranslateMessage", reinterpret_cast<void*>(HookTranslate), "party panel: Shift+F1 to F6"));
    if (!g_translate) return false;
    g_under = reinterpret_cast<Do>(FindCode("55 8B EC 8B 45 08 50 89 81 C0 00 00 00 E8"));
    g_drop = reinterpret_cast<Do>(FindCode("55 8B EC 83 EC 38 53 56 8B 75 08 57 6A FF 8D 45 F8 50 8D 86 80 00 00 00 50 8B F9"));
    g_cast = reinterpret_cast<Do>(FindCode("55 8B EC 8B 45 08 8B 04 81 85 C0 74 ?? 05 C0 00 00 00 8B 08 3B 0D ?? ?? ?? ?? 74 ?? 8B 0D ?? ?? ?? ?? 83 79 48 05"));
    const DWORD close = FindCode("83 78 1C 10 74 12 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B CF E8");
    if (!g_under || !g_drop || !g_cast || !close) return ds2::log().Write("SKIP PartySize: the mouse on a portrait was not found (different exe build?)"), false;
    const auto target = [](DWORD call) { return call + 5 + *reinterpret_cast<int*>(call + 1); };
    const DWORD shop = close + 12, pages = close + 19;
    g_closeShop = reinterpret_cast<This>(target(shop)), g_closePages = reinterpret_cast<This>(target(pages));
    if (!ds2::RedirectCall(shop, target(shop), reinterpret_cast<DWORD>(HookCloseShop), "party panel: an open shop") ||
        !ds2::RedirectCall(pages, target(pages), reinterpret_cast<DWORD>(HookClosePages), "party panel: an open page")) return false;
    if (const DWORD count = FindCode("FF 75 DC 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 85 C0 7E ?? 8B 45 DC 83 78 48 00 75"))   // (without it: no crosses on the small portraits)
        g_records = *reinterpret_cast<void***>(count + 5), g_free = reinterpret_cast<Free>(target(count + 9));
    g_status = reinterpret_cast<Status>(s.status);
    g_copy = reinterpret_cast<Copy>(s.copy);
    if (!ds2::RedirectCall(s.copyCall, s.copy, reinterpret_cast<DWORD>(HookCopy), "party panel: who has a place")) return false;
    g_update = static_cast<Update>(ds2::Detour(s.update, head, sizeof(head), reinterpret_cast<void*>(HookUpdate), "party panel, every frame"));
    return g_update != nullptr;
}

}  // namespace party
