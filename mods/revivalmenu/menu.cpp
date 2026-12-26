// DS2RevivalUI: the "Revival" button of the main menu and the menu behind it (docs/handoff/revival-menu-spike.md).
//
// Same method as the Options page (options/page.cpp): nothing is shipped as a game file. While the stock "main_menu" interface is up
//   1. a button is cloned from the stock Options button (UIShell::CreateUIWindow from its gas address); its own press action
//      (call(SelectOptions$())) is removed from the clone's action list and replaced by notify(revival_open);
//   2. the stock buttons are re-spaced so the column still fits the frame;
//   3. a notify hook of its own on the UI event dispatcher (slot 10) takes revival_open and the page's buttons;
//   4. the page itself is a blank interface "revival_menu" built from clones of stock widgets, shown in place of the main menu.
// Behind [RevivalUI] MainMenu=1. Everything is found through exported names or by signature, so the same file runs in both exes.
#include "menu.h"
#include "../common/plugin.h"
#include "../common/vtable_hook.h"
#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <shellapi.h>
#include <winver.h>
#pragma comment(lib, "version.lib")

namespace revmenu {
namespace {

using Singleton_t = void*(__cdecl*)();
using Find_t = void*(__thiscall*)(void* shell, const char* name, const char* iface);
using FindIface_t = void*(__thiscall*)(void* shell, const char* name);
using Create_t = void*(__thiscall*)(void* shell, const char* iface, const char* templateAddress, const char* name);
using SetRect_t = void(__thiscall*)(void* win, int left, int right, int top, int bottom, bool relative);
using SetVisible_t = void(__thiscall*)(void* win, bool on);
using SetText_t = void(__thiscall*)(void* text, const void* gpbstring, bool resize);
using GetText_t = void(__thiscall*)(const void* text, void* gpbstring);
using GetUIText_t = void*(__cdecl*)(void* window);
using StrCtor_t = void*(__thiscall*)(void* self, const char* s);
using StrDtor_t = void(__fastcall*)(void* self);
using IfaceStr_t = void(__thiscall*)(void* shell, const void* gpbstring);
using IfaceBool_t = bool(__thiscall*)(void* shell, const void* gpbstring);
using ThisInt_t = int(__thiscall*)(void* self);
using Notify_t = void(__thiscall*)(void* dispatcher, const char** notify, void* window);
using AddEvent_t = bool(__thiscall*)(void* win, int message, const void* gpbstring);

template <class T> T Export(const char* name) { return reinterpret_cast<T>(GetProcAddress(GetModuleHandleA(nullptr), name)); }
DWORD CallTarget(DWORD site) {
    const BYTE* p = reinterpret_cast<const BYTE*>(site);
    return p[0] == 0xE8 ? site + 5 + *reinterpret_cast<const LONG*>(p + 1) : 0;
}
const BYTE kStrCtorHead[] = {0x55, 0x8B, 0xEC, 0x56, 0xFF, 0x75, 0x08, 0x8B, 0xF1, 0xC7, 0x06};
const BYTE kStrDtorHead[] = {0x56, 0x57, 0x8B, 0xF9, 0x8B, 0x07, 0xBE};

Singleton_t g_shellSingleton;
Find_t g_find;
Create_t g_create;
FindIface_t g_findIface;
SetRect_t g_setRect;
SetVisible_t g_setVisible;
SetText_t g_setText;
GetText_t g_getText;
GetUIText_t g_getUIText;
StrCtor_t g_strCtor;
StrDtor_t g_strDtor;
IfaceStr_t g_addBlank, g_showOnTop, g_show, g_hideIface;
IfaceBool_t g_ifaceVisible;
ThisInt_t g_getPosX, g_getPosY, g_getW, g_getH;
AddEvent_t g_addEvent;

ds2::Plugin* g_plugin;
bool g_ready, g_failed, g_testHook;

DWORD g_exAddr, g_exInfo;
int ExFilter(EXCEPTION_POINTERS* ep) {   // remembers where the fault was (module + offset is logged by the caller)
    g_exAddr = reinterpret_cast<DWORD>(ep->ExceptionRecord->ExceptionAddress);
    g_exInfo = ep->ExceptionRecord->NumberParameters > 1 ? static_cast<DWORD>(ep->ExceptionRecord->ExceptionInformation[1]) : 0;
    // The engine fills resource views (textures, ...) from its own access-violation handler further up the stack: an access violation on
    // reserved or no-access memory is that mechanism, not our failure, so it must pass (docs/handoff: SEH catch-all breaks lazy views).
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(reinterpret_cast<void*>(g_exInfo), &mbi, sizeof(mbi)) && (mbi.State == MEM_RESERVE || (mbi.State == MEM_COMMIT && (mbi.Protect & PAGE_NOACCESS))))
            return EXCEPTION_CONTINUE_SEARCH;
    }
    return EXCEPTION_EXECUTE_HANDLER;
}
void* Shell() { return g_shellSingleton ? g_shellSingleton() : nullptr; }

struct GStr {
    alignas(8) BYTE b[16] = {};
    explicit GStr(const char* s) { g_strCtor(b, s); }
    ~GStr() { g_strDtor(b); }
    const void* p() const { return b; }
};

template <class T> T Rd(const void* p, int off) { return p && !IsBadReadPtr(static_cast<const BYTE*>(p) + off, sizeof(T)) ? *reinterpret_cast<const T*>(static_cast<const BYTE*>(p) + off) : T{}; }
void Walk(void* node, std::vector<void*>& out, int depth, int& budget) {
    if (!node || depth > 48 || --budget < 0 || Rd<BYTE>(node, 0x15)) return;
    Walk(Rd<void*>(node, 0), out, depth + 1, budget);
    out.push_back(Rd<void*>(node, 0x10));
    Walk(Rd<void*>(node, 8), out, depth + 1, budget);
}
std::vector<void*> Windows(void* iface) {
    std::vector<void*> v;
    void* head = Rd<void*>(iface, 0x2c);
    int budget = 4096;
    if (Rd<unsigned>(iface, 0x30) <= 2048) Walk(Rd<void*>(head, 4), v, 0, budget);
    return v;
}
const char* WinName(void* w) {
    const char* s = Rd<const char*>(w, 0x9c);
    return s && !IsBadReadPtr(s, 1) ? s : "";
}
void* ChildOf(void* iface, void* parent) {   // the first child window of `parent`
    for (void* w : Windows(iface))
        if (w && Rd<void*>(w, 0x84) == parent) return w;
    return nullptr;
}
void SetVis(void* w, bool on) { if (w) g_setVisible(w, on); }
void SetText(void* textWin, const std::string& s) {
    if (!textWin) return;
    GStr g(s.c_str());
    g_setText(textWin, g.p(), true);
}
void Rect(void* w, int l, int r, int t, int b) { g_setRect(w, l, r, t, b, false); }
void Log(const char* fmt, ...) {
    char buf[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ds2::log().Write("revmenu: %s", buf);
}

// ---- the button and the page ---------------------------------------------------------------------------------------------------
// The page reuses the main menu interface itself (same tapestry, logo, bars and info strip): while it is up the stock bars, the Continue
// panel and the Exit plaque are hidden and our clones take their places - one bar per entry, a "Back" plaque cloned from Exit. No
// interface of its own and no frame art is needed, so it looks like the game by construction (docs/handoff/revival-menu-spike.md).
constexpr const char* kTpl = "ui:interfaces:frontend:main_menu:main_menu:";
constexpr int kMsgButtonPress = 9;   // eUIMessage MSG_ONBUTTONPRESS (include/game/ui_window.h)

// A window's action list (UIWindow +0xB4: allocator word, first +0xB8, last +0xBC, end +0xC0; entries of 0x18 bytes: message code +0,
// a vector of events +4 (allocator, first +8, last +0xC, end +0x10), flag +0x14). Empties the events of one message so the stock action
// (here: call(SelectOptions$()) or the exit call) does not run; the strings the events held are not freed (a few bytes, once per button).
bool ClearActions(void* win, int message) {
    BYTE* first = Rd<BYTE*>(win, 0xB8);
    BYTE* last = Rd<BYTE*>(win, 0xBC);
    if (!first || last < first || (last - first) % 0x18 || (last - first) > 0x18 * 64 || IsBadReadPtr(first, last - first)) return false;
    for (BYTE* e = first; e < last; e += 0x18)
        if (*reinterpret_cast<int*>(e) == message) {
            *reinterpret_cast<BYTE**>(e + 0xC) = *reinterpret_cast<BYTE**>(e + 8);   // last = first: no events
            return true;
        }
    return false;
}
void SetTextColor(void* w, unsigned c) {
    static auto f = Export<void(__thiscall*)(void*, unsigned)>("?SetColor@UIText@@QAEXI@Z");
    if (w && f) f(w, c);
}
unsigned GetTextColor(void* w) {
    static auto f = Export<unsigned(__thiscall*)(void*)>("?GetColor@UIText@@QBEIXZ");
    return w && f ? f(w) : 0xFFFFFFFFu;
}

// A clone whose press sends notify(message) instead of what the stock window did. Hidden until the caller shows it.
void* CloneButton(void* shell, void* iface, const char* tpl, const char* name, const char* message) {
    if (void* w = g_find(shell, name, "main_menu")) return w;
    void* b = g_create(shell, "main_menu", (std::string(kTpl) + tpl).c_str(), name);
    Log("clone %s -> %p", tpl, b);
    if (!b) { Log("FAIL: clone of %s failed", tpl); return nullptr; }
    const bool cleared = ClearActions(b, kMsgButtonPress);
    GStr act((std::string("notify(") + message + ")").c_str());
    const bool added = g_addEvent(b, kMsgButtonPress, act.p());
    Log("actions of %s: cleared %d added %d", name, cleared, added);
    if (!cleared || !added) Log("FAIL: %s: stock action removed %d, notify added %d", name, cleared, added);
    SetVis(b, false);
    SetVis(ChildOf(iface, b), false);
    return b;
}

struct Entry {
    const char* name;
    const char* desc;       // one line, shown in the info strip when the entry is focused or pointed at
    bool soon;              // placeholder: dimmed, the press only says so
};
const Entry kEntries[] = {
    {"Save Browser", "Coming soon: list your saved heroes and look inside them.", true},
    {"Save Fixer", "Coming soon: repair known save problems, with a backup first.", true},
    {"Map Viewer", "Coming soon: look at a map without starting the game.", true},
    {"Version and Log", "Press to show the DS2 Revival version and the log file of this run.", false},
};
constexpr int kEntryCount = sizeof(kEntries) / sizeof(kEntries[0]);
constexpr int kMaxSlots = 8;

struct Win { void* w = nullptr; void* t = nullptr; };   // a button and its text child
Win g_rev;                      // the Revival button of the main menu
Win g_entry[kMaxSlots];         // the page's bars
Win g_back;                     // the page's Back plaque
void *g_title, *g_info[2];      // title text, two info lines
void* g_titleStock;             // Broken World has its own "Main Menu" heading: reused
void* g_menuIface;
bool g_pageUp, g_built, g_wasContinue;
int g_focus = -2;
std::string g_result[2];
int g_slotTop[kMaxSlots], g_slotBot[kMaxSlots], g_slotL, g_slotR, g_slots;
unsigned g_textColor = 0xFFFFFFFFu;

struct Stock { const char* name; void* w; void* t; };
Stock g_col[6];                 // the stock bars, hidden while the page is up
int g_colN;
Stock g_exit;

// The stock column (Single Player, Multiplayer, Options, News in Broken World, About) plus Revival after Options, squeezed into the same
// frame: the span from just above the first bar to just below the last one is shared by one bar more. A bar's text window keeps its
// stock offsets inside the bar, scaled with it.
struct Rc { Stock s; int top, bottom, l, r, tt, tb; };
std::vector<Rc> g_stockRects;   // the column as the game laid it out, for MainMenu switched off while the game runs
void Layout(void* shell, void* iface) {
    static const char* const names[] = {"button_single_player", "button_multiplayer", "button_options", "button_news", "button_about_bg"};
    std::vector<Rc> stock;
    for (const char* n : names) {
        Rc c = {};
        c.s.name = n;
        c.s.w = g_find(shell, n, "main_menu");
        if (!c.s.w) continue;
        c.s.t = ChildOf(iface, c.s.w);
        c.top = g_getPosY(c.s.w); c.bottom = c.top + g_getH(c.s.w); c.l = g_getPosX(c.s.w); c.r = c.l + g_getW(c.s.w);
        if (c.s.t) { c.tt = g_getPosY(c.s.t); c.tb = c.tt + g_getH(c.s.t); }
        stock.push_back(c);
    }
    std::sort(stock.begin(), stock.end(), [](const Rc& a, const Rc& b) { return a.top < b.top; });
    g_stockRects = stock;
    const Rc* opt = nullptr;
    for (const Rc& c : stock) if (!std::strcmp(c.s.name, "button_options")) opt = &c;
    if (stock.size() < 3 || !opt) { Log("FAIL: the stock column has %d bars (Options %s)", static_cast<int>(stock.size()), opt ? "found" : "missing"); g_failed = true; return; }
    void* exitBtn = g_find(shell, "button_exit", "main_menu");
    const int origH = stock[0].bottom - stock[0].top, n = static_cast<int>(stock.size()) + 1;
    int T = stock.front().top - 4, B = stock.back().bottom + 8;
    if (exitBtn && B > g_getPosY(exitBtn) - 2) B = g_getPosY(exitBtn) - 2;
    const int pitch = std::min(origH + 1, (B - T) / n), h = pitch - 1;
    Log("column: %d bars + Revival, span %d..%d, stock bar height %d -> pitch %d, height %d", static_cast<int>(stock.size()), T, B, origH, pitch, h);
    std::vector<Rc> order;
    const Rc optCopy = *opt;
    for (const Rc& c : stock) {
        order.push_back(c);
        if (c.s.w == optCopy.s.w) { Rc r2 = optCopy; r2.s.name = "button_revival"; r2.s.w = g_rev.w; r2.s.t = g_rev.t; order.push_back(r2); }
    }
    g_colN = 0;
    for (size_t i = 0; i < order.size(); ++i) {
        const Rc& c = order[i];
        const int top = T + static_cast<int>(i) * pitch, bot = top + h;
        const int off = c.tt - c.top, offB = c.bottom - c.tb;   // the text window's offsets inside the stock bar
        Rect(c.s.w, c.l, c.r, top, bot);
        if (c.s.t) Rect(c.s.t, c.l, c.r, top + off * h / origH, bot - offB * h / origH);
        if (c.s.w != g_rev.w) g_col[g_colN++] = c.s;
    }
    g_slots = std::min<int>(static_cast<int>(order.size()), kMaxSlots);
    for (int i = 0; i < g_slots; ++i) { g_slotTop[i] = T + i * pitch; g_slotBot[i] = g_slotTop[i] + h; }
    g_slotL = opt->l; g_slotR = opt->r;
    g_exit = {"button_exit", exitBtn, exitBtn ? ChildOf(iface, exitBtn) : nullptr};
}

void BuildPage(void* shell, void* iface) {
    Log("build: back plaque");
    g_back.w = CloneButton(shell, iface, "button_exit", "button_revival_back", "revival_back");
    g_back.t = ChildOf(iface, g_back.w);
    {   // Escape (the pad's B sends it) goes back too: msg_onescape = 86 in the FuBi help
        GStr esc("notify(revival_back)");
        const bool ok = g_back.w && g_addEvent(g_back.w, 86, esc.p());
        Log("Back plaque: onescape event added %d", ok);
    }
    Log("build: entries (back %p)", g_back.w);
    for (int i = 0; i < g_slots && i < kEntryCount; ++i) {
        char nm[40], msg[40];
        std::snprintf(nm, sizeof(nm), "button_revival_entry_%d", i);
        std::snprintf(msg, sizeof(msg), "revival_entry_%d", i);
        g_entry[i].w = CloneButton(shell, iface, "button_options", nm, msg);
        g_entry[i].t = ChildOf(iface, g_entry[i].w);
        if (!g_entry[i].w) { g_failed = true; return; }
        Rect(g_entry[i].w, g_slotL, g_slotR, g_slotTop[i], g_slotBot[i]);
        if (g_entry[i].t) Rect(g_entry[i].t, g_slotL, g_slotR, g_slotTop[i] + (g_slotBot[i] - g_slotTop[i]) / 4, g_slotBot[i]);
        SetText(g_entry[i].t, kEntries[i].name);
    }
    if (g_exit.w && g_back.w) {
        const int l = g_getPosX(g_exit.w), t = g_getPosY(g_exit.w), r = l + g_getW(g_exit.w), b = t + g_getH(g_exit.w);
        Rect(g_back.w, l, r, t, b);
        if (g_back.t) Rect(g_back.t, l, r, t + 2, b);
        SetText(g_back.t, "Back");
    }
    Log("build: title");
    g_titleStock = g_find(shell, "text_party_name_0", "main_menu");   // Broken World's "Main Menu" heading
    if (void* ver = g_find(shell, "text_version", "main_menu")) g_textColor = GetTextColor(ver);
    g_title = g_titleStock;
    const std::string tpl = std::string(kTpl) + "text_version";
    if (!g_title) {
        g_title = g_create(shell, "main_menu", tpl.c_str(), "text_revival_title");
        if (g_title) { SetVis(g_title, false); Rect(g_title, g_slotL, g_slotR, g_slotTop[0] - 22, g_slotTop[0] - 2); }
    }
    Log("build: info lines");
    static const char* const names[2] = {"text_revival_info_0", "text_revival_info_1"};
    void* strip = g_find(shell, "window_info_middle", "main_menu");
    for (int i = 0; i < 2; ++i) {
        g_info[i] = g_create(shell, "main_menu", tpl.c_str(), names[i]);
        if (!g_info[i]) continue;
        SetVis(g_info[i], false);
        if (strip) Rect(g_info[i], g_getPosX(strip) - 60, g_getPosX(strip) + g_getW(strip) + 60, g_getPosY(strip) + 3 + i * 17, g_getPosY(strip) + 21 + i * 17);
        else if (g_exit.w) Rect(g_info[i], g_slotL - 60, g_slotR + 60, g_getPosY(g_exit.w) + g_getH(g_exit.w) + 4 + i * 17, g_getPosY(g_exit.w) + g_getH(g_exit.w) + 22 + i * 17);   // Broken World has no info strip: under the Back plaque
    }
    static auto setJust = Export<void(__thiscall*)(void*, int)>("?SetJustification@UIText@@QAEXW4JUSTIFICATION@@@Z");
    static auto getJust = Export<int(__thiscall*)(void*)>("?GetJustification@UIText@@QBE?AW4JUSTIFICATION@@XZ");
    if (getJust && g_entry[0].t) {
        void* video = g_find(shell, "text_filtering", "options_video");
        Log("justification: heading/version text %d, bar text %d, Options Video label %d", g_title ? getJust(g_title) : -1, getJust(g_entry[0].t), video ? getJust(video) : -1);
        const int centre = getJust(g_entry[0].t);   // the stock bar text is centered: copy its value
        if (setJust) for (void* w : {g_title, g_info[0], g_info[1]}) if (w && w != g_titleStock) setJust(w, centre);
    }
    // The info strip's own windows are drawn at order 80: text above them needs a higher one (UpdateWindowDrawOrder re-keys the interface's order map).
    static auto upd = Export<bool(__thiscall*)(void*, const void*, const void*, int)>("?UpdateWindowDrawOrder@UIShell@@QAE_NABV?$gpbstring@D@@0H@Z");
    if (upd) {
        GStr mm("main_menu");
        for (const char* nm : {"text_revival_title", "text_revival_info_0", "text_revival_info_1"}) { GStr w(nm); if (g_find(shell, nm, "main_menu")) upd(shell, mm.p(), w.p(), 95); }
    }
    g_built = true;
    Log("page built: %d entries in %d slots", std::min(kEntryCount, g_slots), g_slots);
}

void ShowInfo() {   // the info strip: the pressed entry's result, else the focused or pointed-at entry's description
    std::string a, b;
    if (g_focus >= 0 && g_focus < kEntryCount) {
        a = kEntries[g_focus].desc;
        if (!kEntries[g_focus].soon && !g_result[0].empty()) { a = g_result[0]; b = g_result[1]; }
    }
    SetText(g_info[0], a);
    SetText(g_info[1], b);
}

void SetPage(void* shell, bool up) {
    if (up == g_pageUp) return;
    void* iface = g_findIface(shell, "main_menu");
    if (up && !g_built) BuildPage(shell, iface);
    if (!g_built || g_failed) return;
    g_pageUp = up;
    for (int i = 0; i < g_colN; ++i) { SetVis(g_col[i].w, !up); SetVis(g_col[i].t, !up); }
    SetVis(g_rev.w, !up); SetVis(g_rev.t, !up);
    SetVis(g_exit.w, !up); SetVis(g_exit.t, !up);
    static auto getVis = Export<bool(__thiscall*)(const void*)>("?GetVisible@UIWindow@@QBE_NXZ");
    using Group_t = void(__thiscall*)(void*, const char*, bool, const char*);
    static auto hideG = Export<Group_t>("?HideGroup@UIShell@@QAEXPBD_N0@Z");
    static auto showG = Export<Group_t>("?ShowGroup@UIShell@@QAEXPBD_N0@Z");
    if (up) {
        void* cont = g_find(shell, "button_continue", "main_menu");
        g_wasContinue = cont && getVis && getVis(cont);
        if (hideG) hideG(shell, "party_continue", false, "main_menu");
    } else if (g_wasContinue && showG) {
        showG(shell, "party_continue", false, "main_menu");
    }
    for (int i = 0; i < kMaxSlots; ++i) if (g_entry[i].w) { SetVis(g_entry[i].w, up); SetVis(g_entry[i].t, up); }
    SetVis(g_back.w, up); SetVis(g_back.t, up);
    for (void* w : {g_title, g_info[0], g_info[1]}) if (w && w != g_titleStock) SetVis(w, up);
    SetText(g_title, up ? "Revival" : (g_titleStock ? "Main Menu" : ""));
    for (int i = 0; i < kEntryCount && i < kMaxSlots; ++i)
        if (g_entry[i].t) SetTextColor(g_entry[i].t, kEntries[i].soon ? ((g_textColor & 0xFF000000u) | 0x00808080u) : g_textColor);
    g_focus = up ? 0 : -2;
    g_result[0].clear(); g_result[1].clear();
    if (up) ShowInfo(); else { SetText(g_info[0], ""); SetText(g_info[1], ""); }
    Log("page %s", up ? "open" : "closed");
}

std::string Version() {
    char path[MAX_PATH];
    HMODULE self = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&Version), &self);
    if (!GetModuleFileNameA(self, path, MAX_PATH)) return "?";
    DWORD h = 0, n = GetFileVersionInfoSizeA(path, &h);
    std::vector<char> buf(n ? n : 1);
    VS_FIXEDFILEINFO* fi = nullptr;
    UINT len = 0;
    if (n && GetFileVersionInfoA(path, 0, n, buf.data()) && VerQueryValueA(buf.data(), "\\", reinterpret_cast<void**>(&fi), &len) && fi) {
        char v[48];
        std::snprintf(v, sizeof(v), "%u.%u.%u", HIWORD(fi->dwProductVersionMS), LOWORD(fi->dwProductVersionMS), HIWORD(fi->dwProductVersionLS));
        if (fi->dwProductVersionMS || fi->dwProductVersionLS) return v;
    }
    return "(development build)";
}
std::string Tail(const std::string& s, size_t n) { return s.size() <= n ? s : "..." + s.substr(s.size() - (n - 3)); }
void RunEntry(int i) {
    if (i < 0 || i >= kEntryCount) return;
    Log("entry %d '%s' pressed%s", i, kEntries[i].name, kEntries[i].soon ? " (placeholder)" : "");
    g_focus = i;
    if (i == 3) {   // the working demo: version and log path, shown in the info strip
        char dir[MAX_PATH] = {};
        std::snprintf(dir, sizeof(dir), "%s", g_plugin ? g_plugin->ini : "");
        if (char* sl = std::strrchr(dir, '\\')) *sl = 0;
        char pidtxt[24];
        std::snprintf(pidtxt, sizeof(pidtxt), "%lu", GetCurrentProcessId());
        g_result[0] = "DS2 Revival plugins " + Version() + ", game process " + pidtxt + ".";
        std::string logFile = std::string(dir) + "\\scripts\\logs\\DS2Revival." + pidtxt + ".log";
        char env[2 * MAX_PATH] = {};   // the plugins' shared log of this run: DS2REVIVAL_LOG = "<pid>|<path>" (mods/common/patch.h)
        if (GetEnvironmentVariableA("DS2REVIVAL_LOG", env, sizeof(env)))
            if (const char* bar = std::strchr(env, '|')) logFile = bar + 1;
        g_result[1] = "Log: " + Tail(logFile, 52);
        Log("version %s, log folder %s", Version().c_str(), dir);
    }
    ShowInfo();
}

void* FocusedWindow() {
    static void* (__cdecl* f)() = nullptr;
    if (!f)
        if (HMODULE cm = GetModuleHandleA("DS2Controller.asi")) f = reinterpret_cast<void*(__cdecl*)()>(GetProcAddress(cm, "DS2Pad_FocusedWindow"));
    return f ? f() : nullptr;
}

void Test(void* shell) {
    char path[MAX_PATH];
    std::snprintf(path, sizeof(path), "%s", g_plugin->ini);
    char* slash = std::strrchr(path, '\\');
    if (!slash) return;
    std::snprintf(slash + 1, 24, "revmenu_test.cmd");
    FILE* f = nullptr;
    fopen_s(&f, path, "rb");
    if (!f) return;
    char cmd[32] = {};
    std::fread(cmd, 1, sizeof(cmd) - 1, f);
    std::fclose(f);
    std::remove(path);
    Log("test command '%.10s'", cmd);
    if (!std::strncmp(cmd, "open", 4)) SetPage(shell, true);
    else if (!std::strncmp(cmd, "back", 4)) SetPage(shell, false);
    else if (!std::strncmp(cmd, "entry", 5) && cmd[5] >= '0' && cmd[5] <= '7') { if (g_pageUp) RunEntry(cmd[5] - '0'); }
    else if (!std::strncmp(cmd, "press", 5)) {   // what a mouse click does: the window receives msg_onbuttonpress and runs its action list
        static auto recv = Export<bool(__thiscall*)(void*, const void*)>("?ReceiveMessage@UIWindow@@QAE_NABV?$gpbstring@D@@@Z");
        void* w = !std::strncmp(cmd + 6, "rev", 3) ? g_rev.w : !std::strncmp(cmd + 6, "back", 4) ? g_back.w : (cmd[6] == 'e' && cmd[7] >= '0' && cmd[7] <= '7') ? g_entry[cmd[7] - '0'].w : nullptr;
        GStr m("onbuttonpress");
        Log("press %.6s -> window %p, handled %d", cmd + 6, w, w && recv ? recv(w, m.p()) : -1);
    }
    else if (!std::strncmp(cmd, "count", 5)) {   // leak check: windows of the main menu interface, how many are ours
        int ours = 0, all = 0;
        for (void* w : Windows(g_findIface(shell, "main_menu"))) { ++all; if (std::strstr(WinName(w), "revival")) ++ours; }
        Log("count: %d windows in main_menu, %d with 'revival' in the name", all, ours);
    }
    else if (!std::strncmp(cmd, "rects", 5)) {
        auto one = [&](const char* n, void* w) { if (w) Log("rect %s centre %d,%d size %dx%d", n, g_getPosX(w) + g_getW(w) / 2, g_getPosY(w) + g_getH(w) / 2, g_getW(w), g_getH(w)); };
        one("revival", g_rev.w); one("back", g_back.w); one("exit", g_exit.w);
        for (int i = 0; i < kMaxSlots; ++i) { char n[16]; std::snprintf(n, sizeof(n), "entry%d", i); one(n, g_entry[i].w); }
        for (int i = 0; i < g_colN; ++i) one(g_col[i].name, g_col[i].w);
    }
}

// MainMenu switched off while the game runs: the stock column goes back where it was and our button is hidden (the windows stay, for on again).
bool g_on = false;       // [RevivalUI] MainMenu
bool g_hidden = false;   // switched off: our button exists and is hidden
void Hide(void* shell) {
    SetPage(shell, false);
    for (const Rc& c : g_stockRects) {
        Rect(c.s.w, c.l, c.r, c.top, c.bottom);
        if (c.s.t) Rect(c.s.t, c.l, c.r, c.tt, c.tb);
    }
    SetVis(g_rev.w, false); SetVis(g_rev.t, false);
    g_hidden = true;
    Log("Revival button hidden (MainMenu=0)");
}

void Tick(void* shell) {
    void* iface = g_findIface(shell, "main_menu");
    if (!iface) { g_pageUp = false; return; }
    if (g_menuIface != iface || (g_rev.w && g_find(shell, "button_revival", "main_menu") != g_rev.w)) {   // a new main menu interface: nothing of ours is in it
        g_menuIface = iface;
        g_rev = Win{};
        g_back = Win{};
        for (Win& e : g_entry) e = Win{};
        g_title = g_info[0] = g_info[1] = nullptr;
        g_built = g_pageUp = g_hidden = false;
    }
    if (!g_on) {
        if (g_rev.w && !g_hidden) Hide(shell);
        return;
    }
    if (g_hidden) {
        g_hidden = false;
        SetVis(g_rev.w, true); SetVis(g_rev.t, true);
        Layout(shell, iface);
        if (g_failed) return;
    }
    if (!g_rev.w) {
        if (g_find(shell, "button_revival", "main_menu")) { g_failed = true; Log("FAIL: a Revival button exists that this plugin did not make"); return; }
        g_rev.w = CloneButton(shell, iface, "button_options", "button_revival", "revival_open");
        if (!g_rev.w) { g_failed = true; return; }
        g_rev.t = ChildOf(iface, g_rev.w);
        SetText(g_rev.t, "Revival");
        SetVis(g_rev.w, true); SetVis(g_rev.t, true);
        Layout(shell, iface);
        if (g_failed) return;
        Log("Revival button made (%p), page slots %d", g_rev.w, g_slots);
    }
    if (g_testHook) Test(shell);
    if (g_pageUp) {
        GStr mm("main_menu");
        if (!g_ifaceVisible(shell, mm.p())) { SetPage(shell, false); return; }
        void* f = FocusedWindow();
        int focus = g_focus;
        for (int i = 0; i < kEntryCount && i < kMaxSlots; ++i) if (f && g_entry[i].w == f) focus = i;
        if (focus != g_focus) { g_focus = focus; ShowInfo(); }
    }
}

// ---- the dispatcher --------------------------------------------------------------------------------------------------------------
void* FindDispatcher() {
    const BYTE* f = Export<const BYTE*>("?SendNotify@UIShell@@AAEXPBD00@Z");
    if (!f) return nullptr;
    bool slotCall = false;
    const BYTE* getter = nullptr;
    for (int i = 0; i < 0x60; ++i) {
        if (!getter && f[i] == 0xE8) {
            const BYTE* t = f + i + 5 + *reinterpret_cast<const LONG*>(f + i + 1);
            if (t[0] == 0xA1 && t[5] == 0xC3) getter = t;
        }
        if (f[i] == 0xFF && f[i + 1] == 0x52 && f[i + 2] == 0x28) slotCall = true;
    }
    if (!getter || !slotCall) return nullptr;
    return **reinterpret_cast<void***>(const_cast<BYTE*>(getter) + 1);
}
void __fastcall HookedNotify(void* self, void*, const char** notify, void* window);
ds2::VtableHook g_hook(10, reinterpret_cast<void*>(HookedNotify));

bool OnNotify(const char* n, void* window) {
    void* shell = Shell();
    if (!shell) return false;
    if (!std::strcmp(n, "revival_open")) { Log("Revival pressed"); SetPage(shell, true); return true; }
    if (!std::strcmp(n, "revival_back")) { Log("Back pressed"); SetPage(shell, false); return true; }
    if (!std::strncmp(n, "revival_entry_", 14)) { RunEntry(n[14] - '0'); return true; }
    (void)window;
    return false;
}
void __fastcall HookedNotify(void* self, void*, const char** notify, void* window) {
    const char* n = notify && *notify ? *notify : "";
    if (!g_failed) {
        __try {
            if (OnNotify(n, window)) return;
        } __except (ExFilter(GetExceptionInformation())) {
            g_failed = true;
            Log("FAIL: exception %08lX while handling '%s'; the Revival menu is off for this run", GetExceptionCode(), n);
        }
    }
    g_hook.Original<Notify_t>(self)(self, notify, window);
}

}  // namespace

namespace {
bool Resolve() {
    if (g_ready) return true;
    g_testHook = GetEnvironmentVariableA("DS2_REVIVALUI_TEST", nullptr, 0) > 0;
    g_shellSingleton = Export<Singleton_t>("?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ");
    g_find = Export<Find_t>("?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0@Z");
    g_create = Export<Create_t>("?CreateUIWindow@UIShell@@QAEPAVUIWindow@@PBD00@Z");
    g_findIface = Export<FindIface_t>("?FindInterface@UIShell@@QAEPAUGUInterface@@PBD@Z");
    g_setRect = Export<SetRect_t>("?FUBI_RENAME_SetRect@UIWindow@@QAEXHHHH_N@Z");
    g_setVisible = Export<SetVisible_t>("?FUBI_RENAME_SetVisible@UIWindow@@QAEX_N@Z");
    g_setText = Export<SetText_t>("?SetText@UIText@@AAEXABV?$gpbstring@D@@_N@Z");
    g_getUIText = Export<GetUIText_t>("?GetUIText@UIText@@SAPAV1@PAVUIWindow@@@Z");
    g_getText = Export<GetText_t>("?GetText@UIText@@ABEXAAV?$gpbstring@D@@@Z");
    g_addBlank = Export<IfaceStr_t>("?AddBlankInterface@UIShell@@QAEXABV?$gpbstring@D@@@Z");
    g_showOnTop = Export<IfaceStr_t>("?ShowInterfaceOnTop@UIShell@@QAEXABV?$gpbstring@D@@@Z");
    g_show = Export<IfaceStr_t>("?ShowInterface@UIShell@@QAEXABV?$gpbstring@D@@@Z");
    g_hideIface = Export<IfaceStr_t>("?HideInterface@UIShell@@QAEXABV?$gpbstring@D@@@Z");
    g_ifaceVisible = Export<IfaceBool_t>("?IsInterfaceVisible@UIShell@@QAE_NABV?$gpbstring@D@@@Z");
    g_getPosX = Export<ThisInt_t>("?GetPositionX@UIWindow@@QBEHXZ");
    g_getPosY = Export<ThisInt_t>("?GetPositionY@UIWindow@@QBEHXZ");
    g_getW = Export<ThisInt_t>("?GetWidth@UIWindow@@QBEHXZ");
    g_getH = Export<ThisInt_t>("?GetHeight@UIWindow@@QBEHXZ");
    g_addEvent = Export<AddEvent_t>("?AddEventToAction@UIWindow@@QAE_NW4eUIMessage@@ABV?$gpbstring@D@@@Z");
    const DWORD getString = reinterpret_cast<DWORD>(Export<void*>("?FUBI_RENAME_GetString@Config@@QBE?AV?$gpbstring@D@@PBD0@Z"));
    const DWORD ctor = getString ? CallTarget(getString + 12) : 0, dtor = getString ? CallTarget(getString + 38) : 0;
    if (!g_shellSingleton || !g_find || !g_create || !g_findIface || !g_setRect || !g_setVisible || !g_setText || !g_addBlank || !g_showOnTop ||
        !g_show || !g_hideIface || !g_ifaceVisible || !g_addEvent || !ctor || !dtor ||
        std::memcmp(reinterpret_cast<void*>(ctor), kStrCtorHead, sizeof(kStrCtorHead)) != 0 ||
        std::memcmp(reinterpret_cast<void*>(dtor), kStrDtorHead, sizeof(kStrDtorHead)) != 0) {
        ds2::log().Write("SKIP revmenu: an engine export or the string helpers were not found");
        return false;
    }
    g_strCtor = reinterpret_cast<StrCtor_t>(ctor);
    g_strDtor = reinterpret_cast<StrDtor_t>(dtor);
    g_ready = true;
    ds2::log().Write("revmenu: on ([RevivalUI] MainMenu=1)");
    return true;
}
}  // namespace

bool Init(ds2::Plugin* plugin) {
    g_plugin = plugin;
    ds2::Ini ini(plugin->ini);
    g_on = ini.Bool("RevivalUI", "MainMenu", false);
    if (!g_on) {
        ds2::log().Write("revmenu: off ([RevivalUI] MainMenu=0): the main menu stays the game's own");
        return true;   // (OnFrame does nothing until the settings page switches it on)
    }
    return Resolve();
}

// The settings page, on the game's main thread: the next frame's Tick makes, shows or hides the button.
int Apply(bool on) {
    if (!g_plugin || g_failed || (on && !Resolve())) return -1;
    g_on = on;
    return 1;
}

void OnFrame() {
    if (!g_ready || g_failed || (!g_on && (!g_rev.w || g_hidden))) return;
    void* shell = Shell();
    if (!shell) return;
    static bool hooked;
    if (!hooked) {
        hooked = true;
        void* d = FindDispatcher();
        Log("UI event dispatcher %p", d);
        if (d) g_hook.Install(d);
    }
    __try {
        Tick(shell);
    } __except (ExFilter(GetExceptionInformation())) {
        g_failed = true;
        Log("FAIL: exception %08lX at %08lX (exe +%lX) address %08lX in the per-frame step; the Revival menu is off for this run", GetExceptionCode(), g_exAddr, g_exAddr - 0x400000, g_exInfo);
    }
}

}  // namespace revmenu

namespace options { int ApplyOwn(const char* section, const char* key, const char* value); }   // mods/options/page.cpp

// DS2RevivalUI's answer to the settings page (mods/options asks every plugin): the rows this plugin carries out itself.
#pragma comment(linker, "/EXPORT:DS2ApplyLiveSetting=_DS2ApplyLiveSetting@12")
extern "C" int __stdcall DS2ApplyLiveSetting(const char* section, const char* key, const char* value) {
    if (!section || !key || !value) return 0;
    if (const int own = options::ApplyOwn(section, key, value)) return own;   // page.cpp
    if (_stricmp(section, "RevivalUI") != 0 || _stricmp(key, "MainMenu") != 0) return 0;
    const int r = revmenu::Apply(std::atoi(value) != 0);
    ds2::log().Write("revmenu: MainMenu=%s -> %s", value, r == 1 ? "applied" : "at the next start");
    return r;
}
