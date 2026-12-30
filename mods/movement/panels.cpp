// Does the world have the keyboard, or does something on the screen want it? Asked when a walking key goes down and a few times a second while one is held.
//
// UIShell keeps its interfaces in a vector (+4 / +8); each holds flags at +0 (1 = modal, 4 = visible), its name at +0xc and its windows in a tree at +0x2c. A window's
// fields are read where the engine's own getters read them (the offsets are taken from their code, and nothing is done when that code looks different).
#include "movement.h"
#include <cstring>

namespace widescreen::movement {
namespace {

using namespace ds2::party;

int o_parent = -1, o_name = -1, o_visible = -1, o_enabled = -1, o_rect = -1;
Single g_shell = nullptr;
char g_why[96] = "";

int Offset(const char* name) {   // the field a one-line getter returns: mov / lea reg, [ecx + N]; ret
    auto const c = Export<const BYTE*>(name);
    if (!c || (c[0] != 0x8b && c[0] != 0x8a && c[0] != 0x8d)) return -1;
    if (c[1] == 0x41 && c[3] == 0xc3) return c[2];
    if (c[1] == 0x81 && c[6] == 0xc3) return *reinterpret_cast<const int*>(c + 2);
    return -1;
}

bool Ready() {
    static int ready = -1;
    if (ready >= 0) return ready == 1;
    g_shell = Export<Single>("?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ");
    o_parent = Offset("?GetParentWindow@UIWindow@@QBEPAV1@XZ");
    o_name = Offset("?GetName@UIWindow@@QBEABV?$gpbstring@D@@XZ");
    o_visible = Offset("?GetVisible@UIWindow@@QBE_NXZ");
    o_enabled = Offset("?IsEnabled@UIWindow@@QBE_NXZ");
    o_rect = Offset("?GetPositionX@UIWindow@@QBEHXZ");
    ready = g_shell && o_parent == 0x84 && o_name == 0x9c && o_visible == 0xb0 && o_enabled == 0xe1 && o_rect == 0x60 ? 1 : 0;
    if (!ready) ds2::log().Write("SKIP movement: the interface's windows are not laid out as expected (%x %x %x %x %x): walking with the keyboard stays off", o_parent, o_name,
                                 o_visible, o_enabled, o_rect);
    return ready == 1;
}

template <class T>
T At(const void* p, int off) { return *reinterpret_cast<const T*>(static_cast<const BYTE*>(p) + off); }

// Always on the screen in the world: the portraits, the bar at the bottom, the powers, names over heads, tooltips.
bool Hud(const char* n) {
    static const char* const kHud[] = {"data_bar", "character_awp", "power_bar", "mp_awp", "member_labels", "ui_item_overlay", "tool_tip", "rollover_help"};
    for (const char* h : kHud)
        if (!std::strcmp(n, h)) return true;
    return false;
}

bool Usable(const void* w) {   // something the player can operate: it and everything it sits in is shown and enabled
    static auto const pressable = Export<bool(__fastcall*)(const void*, void*)>("?GetAllowUserPress@UIButton@@QBE_NXZ");
    static auto const disabled = Export<bool(__fastcall*)(const void*, void*)>("?GetDisabled@UIButton@@QBE_NXZ");
    static auto const input = Export<bool(__fastcall*)(const void*, void*)>("?GetAllowInput@UIEditBox@@QBE_NXZ");
    const int type = At<int>(w, 4);
    switch (type) {
        case 1: case 2: case 3: case 4: case 5: case 10: case 13: case 16: case 17: case 19: case 23: break;   // (21, a text box, only shows something: the name of the place on arrival)
        default: return false;
    }
    const RECT r = At<RECT>(w, o_rect);
    if (r.right - r.left < 12 || r.bottom - r.top < 12 || r.right <= 0 || r.bottom <= 0) return false;
    const void* p = w;
    for (int depth = 0; p; p = At<const void*>(p, o_parent))
        if (++depth > 32 || !At<BYTE>(p, o_visible) || !At<BYTE>(p, o_enabled)) return false;
    if (type == 1) return (!disabled || !disabled(w, nullptr)) && (!pressable || pressable(w, nullptr));
    if (type == 16) return !input || input(w, nullptr);
    return true;
}

const void* FindUsable(const void* node, int depth, int* budget) {   // the red-black tree of an interface's windows
    if (!node || depth > 48 || --*budget < 0 || At<BYTE>(node, 0x15)) return nullptr;
    if (const void* const w = FindUsable(At<const void*>(node, 0), depth + 1, budget)) return w;
    const void* const w = At<const void*>(node, 0x10);
    if (w && Usable(w)) return w;
    return FindUsable(At<const void*>(node, 8), depth + 1, budget);
}

// The first window that wants the keys; its name goes to out.
bool Scan(char* out, size_t cap) {
    __try {
        const BYTE* const shell = static_cast<const BYTE*>(g_shell());
        if (!shell) return true;
        const void* const* const first = At<const void* const*>(shell, 4);
        const void* const* const last = At<const void* const*>(shell, 8);
        if (!first || last < first || last - first > 1024) return true;
        for (const void* const* i = first; i != last; ++i) {
            const BYTE flags = At<BYTE>(*i, 0);
            const char* const name = At<const char*>(*i, 0xc);
            if (!(flags & 4) || !name || !*name) continue;
            if (!(flags & 1) && Hud(name)) continue;
            int budget = 4096;
            const void* const head = At<const void*>(*i, 0x2c);
            const void* const w = head && At<unsigned>(*i, 0x30) <= 2048 ? FindUsable(At<const void*>(head, 4), 0, &budget) : nullptr;
            if (!w && !(flags & 1)) continue;
            const char* const wn = w ? At<const char*>(w, o_name) : nullptr;
            _snprintf_s(out, cap, _TRUNCATE, "%s%s/%s", flags & 1 ? "modal " : "", name, wn ? wn : "");
            return true;
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        strcpy_s(out, cap, "(unreadable)");
        return true;
    }
}

bool Is(const char* single, const char* test) {   // a yes/no question to one of the game's singletons
    void* const o = One(single);
    auto const f = Export<bool(__fastcall*)(void*, void*)>(test);
    return o && f && f(o, nullptr);
}

}  // namespace

bool WorldHasKeys() {
    if (!Ready()) { strcpy_s(g_why, "not possible"); return false; }
    static auto const state = Export<Int>("?GetCurrentState@WorldState@@QBE?AW4eWorldState@@XZ");
    void* const ws = One("?FUBI_GetClassSingleton@WorldState@@CAPAV1@XZ");
    const int s = ws && state ? state(ws, nullptr) : -1;
    if (s != 29 && s != 42 && s != 43) { sprintf_s(g_why, "world state %d", s); return false; }   // in game: single player, multiplayer, multiplayer after joining
    if (photo::Active()) { strcpy_s(g_why, "photo mode"); return false; }
    if (Is("?FUBI_GetClassSingleton@AppModule@@CAPAV1@XZ", "?IsUserPaused@AppModule@@QAE_NXZ")) { strcpy_s(g_why, "paused"); return false; }
    if (Is("?FUBI_GetClassSingleton@UIDialogueHandler@@CAPAV1@XZ", "?IsConversationActive@UIDialogueHandler@@QAE_NXZ")) { strcpy_s(g_why, "conversation"); return false; }
    if (Is("?FUBI_GetClassSingleton@UIGameConsole@@CAPAV1@XZ", "?IsActive@UIGameConsole@@QAE_NXZ")) { strcpy_s(g_why, "chat"); return false; }
    if (Scan(g_why, sizeof(g_why))) return false;
    g_why[0] = 0;
    return true;
}

std::string WhyNot() { return g_why; }

}  // namespace widescreen::movement
