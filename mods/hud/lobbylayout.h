// List reports cull a column that ends left of logical x=0. Allocate the
// additional space when the game creates the headers, before it binds rows.
using AddColumn = void(__thiscall*)(void*, const void*, int, void*);
AddColumn g_addColumn = nullptr;
using QueryReport = void*(__cdecl*)(void*);
QueryReport g_report = nullptr;
struct Report {
    const char* ui;
    const char* list;
    const char* bar;
    int ds;
    int bw;
};
constexpr Report reports[] = {{"lobby_gamelist_groups", "listreport_grouplist", "window_groups_toolbar_background", 28, 88},
                              {"lobby_gamelist_games", "listreport_gamelist", "gamelist_toolbar_bk", 29, 79},
                              {"lobby_chat_groups", "listreport_chat_groups", "chat_grouplist_toolbar_bk", 26, 86},
                              {"lobby_chat_channel", "listreport_chat_channels", "room_list_toolbar_bk", 29, 85}};
int LobbyMargin(const MenuLayout& m) {
    const bool bw = m.uh == 768;
    const int cap = g_addColumn ? (bw ? 250 : 204) : (bw ? 160 : 105);
    return std::max(0, std::min(cap, int(m.Left() / m.ScaleX()) - (bw ? 24 : 16)));
}
void __fastcall LobbyColumn(void* self, void*, const void* label, int width, void* button) {
    MenuLayout m;
    if (width > 0 && width < 1024 && g_shell && m.Read(g_shell) && m.h != m.uh) {
        for (const auto& t : reports) {
            // Game list widths are user-configurable and persist across
            // lobby visits. Multiplying those would compound on each return.
            if (&t == &reports[1]) continue;
            void* w = g_findWindow(g_shell, nullptr, t.list, t.ui);
            if (!w || g_report(w) != self) continue;
            const int base = m.uh == 768 ? 850 : 746;
            int extra = (2 * LobbyMargin(m) * width + base / 2) / base;

            width += extra;
            break;
        }
    }
    g_addColumn(self, label, width, button);
}
void InstallLobbyColumns(HMODULE exe) {
    auto add = GetProcAddress(exe, "?InsertColumn@UIListReport@@AAEXABV?$gpbstring@D@@H@Z");
    g_report = reinterpret_cast<QueryReport>(GetProcAddress(exe, "?QueryDerivedListReport@@YAPAVUIListReport@@PAVUIWindow@@@Z"));
    if (!add || !g_report || !g_findWindow || !g_winX || !g_winY || !g_winSetPos) return;
    // The exported two-argument scripting wrapper calls the three-argument
    // implementation at +27. The lobby calls that implementation directly.
    // Only accept the verified Steam 2.30 and BW targets and entry signature.
    const auto site = reinterpret_cast<const BYTE*>(add) + 27;
    if (*site != 0xe8) return;
    int offset;
    std::memcpy(&offset, site + 1, sizeof(offset));
    DWORD target = reinterpret_cast<DWORD>(site + 5) + offset;
    const DWORD rva = target - reinterpret_cast<DWORD>(exe);
    if (rva != (ds2::ExeKind() == ds2::Exe::BrokenWorld ? 0x35d2d0u : 0x3357b0u)) return;
    const BYTE signature[] = {0x55, 0x8b, 0xec, 0x83, 0xec, 0x7c};
    g_addColumn = reinterpret_cast<AddColumn>(
        ds2::Detour(target, signature, sizeof(signature), reinterpret_cast<void*>(LobbyColumn), "hud: lobby column widths"));
}
// Adjust the named UIWindows once per layout. A wider list must own its
// additional pixels so scrolling, hover, row selection and typing agree.
void ArrangeLobby(void* shell, const MenuLayout& m) {
    const int state = widescreen::MenuState();
    if (state < 34 || state > 38 || !g_findWindow || !g_winX || !g_winY || !g_winSetPos) return;
    const bool bw = m.uh == 768;
    const bool stage = state == 37 || state == 38;
    const char* page = stage ? "staging_area" : "lobby";
    const int dx = LobbyMargin(m);
    if (dx <= 0) return;
    using Rect = void(__thiscall*)(void*, int, int, int, int, bool);
    const static HMODULE exe = GetModuleHandleA(nullptr);
    const static auto set = reinterpret_cast<Rect>(GetProcAddress(exe, "?FUBI_RENAME_SetRect@UIWindow@@QAEXHHHH_N@Z"));
    const static auto width = reinterpret_cast<WinInt_t>(GetProcAddress(exe, "?GetWidth@UIWindow@@QBEHXZ"));
    const static auto height = reinterpret_cast<WinInt_t>(GetProcAddress(exe, "?GetHeight@UIWindow@@QBEHXZ"));
    if (!set || !width || !height) return;
    auto find = [&](const char* group, const char* name) { return g_findWindow(shell, nullptr, name, group); };
    auto fit = [&](void* p, int dl, int dr) {
        if (!p) return;
        int x = g_winX(p, nullptr), y = g_winY(p, nullptr);
        if (dl == dr)
            g_winSetPos(p, nullptr, x + dl, y);
        else
            set(p, x + dl, x + width(p, nullptr) + dr, y, y + height(p, nullptr), false);
    };
    auto group = [&](const char* ui, int l, int r, std::initializer_list<const char*> ids) {
        for (const char* id : ids) fit(find(ui, id), l, r);
    };
    void* anchor = find(page, stage ? "staging_area_chatbox" : "lobby_chatbox");
    if (!anchor || g_winX(anchor, nullptr) != (bw ? 88 : 26)) return;
    {
        if (bw) {
            group(page, -dx, dx,
                  {"dialog_box_tapestry_bottom_background", "dialog_box_tob_background", "window_tab_bar",
                   "window_tapestry_background_top", "window_tapestry_background_bottom", "options_toolbar_bk"});
            group(page, -dx, -dx,
                  {"window_tapestry_trim_left", "button_exit", "button_choose_party", "chat_window_tab_text",
                   "staging_area_button_leave_game"});
            group(page, dx, dx,
                  {"window_tapestry_trim_right", "dialog_box_chat_list_bg", "tab_chat", "tab_games", "tab_options",
                   "window_gamespy_logo", "tab_players", "tab_map_settings", "tab_game_settings"});
        } else {
            // This stock panel starts at (-313,-96), hidden by the 4:3 clip.
            // Keep it underneath the staging frame on wider monitors too.
            if (stage) {
                auto panel = find(page, "players_background");
                if (panel && g_winX(panel, nullptr) == -313) g_winSetPos(panel, nullptr, 18 - dx, 88);
            }
            group(page, -dx, -dx,
                  {"window_mp_background_1", "window_mp_background_5", "window_mp_background_9", "tab_games", "tab_chat"});
            group(page, -dx, -dx, {"window_mp_background_2", "window_mp_background_6", "window_mp_background_10"});
            group(page, -dx, dx, {"window_mp_background_3", "window_mp_background_7", "window_mp_background_11"});
            group(page, dx, dx, {"window_mp_background_4", "window_mp_background_8", "window_mp_background_12"});
            group(page, -dx, dx, {"window_0", "window_1", "window_chat_area_tab_background"});
            group(page, dx, dx,
                  {"button_exit", "button_choose_party", "button_options", "button_game_settings", "button_map_settings",
                   "staging_area_button_leave_game"});
        }
        group(page, -dx, -dx, {"window_portrait_panel", "active_party_portrait", "text_party_name"});
        group(page, dx, dx,
              {"listbox_clients", "listbox_friendslist", "tab_chatroom", "tab_buddylist", "button_add_buddy", "button_remove_buddy",
               "text_add_buddy_desc", "text_remove_buddy_desc", "button_send_message", "friendlist_utilitybar_bk", "button_login",
               "button_notready", "button_ready", "staging_area_button_enter_game", "staging_area_button_start_game",
               "staging_area_button_join_game"});
        group(page, -dx, dx, {"edit_box_room_msg", "staging_area_chat_editbox"});
        fit(anchor, -dx, dx);
        ds2::log().Detail("wide lobby: %s +%d each side, chat at %d", page, dx, g_winX(anchor, nullptr));
    }
    if (stage) return;
    for (auto& t : reports) {
        void* list = find(t.ui, t.list);
        if (!list || g_winX(list, nullptr) != (bw ? t.bw : t.ds)) continue;
        fit(list, -dx, dx);
        fit(find(t.ui, t.bar), -dx, dx);
        group(t.ui, dx, dx,
              {"button_join_group", "button_first_time_help", "button_host_game", "button_create_room", "button_filter_rooms"});
        group(t.ui, -dx, -dx,
              {"button_refresh", "button_leave_group", "button_refresh_channel_list", "text_1", "text_6", "text_total_client_count",
               "text_total_room_count"});
        group(t.ui, -dx / 2, -dx / 2, {"button_gameinfo"});
        if (bw)
            group(t.ui, dx / 2, dx / 2, {"button_join_game"});
        else
            group(t.ui, dx, dx, {"button_search"});
        ds2::log().Detail("wide lobby: %s left %d, width %d", t.ui, g_winX(list, nullptr), width(list, nullptr));
    }
}
