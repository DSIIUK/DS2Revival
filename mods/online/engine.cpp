// See engine.h. The way of finding and cloning interface windows is the one of mods/revivalmenu/menu.cpp.
#include "engine.h"
#include "bw_table.h"
#include "../common/vtable_hook.h"
#include <algorithm>
#include <cstring>

namespace eng {
namespace {

using Singleton_t = void*(__cdecl*)();
constexpr DWORD kWorldStatePtr = 0xbcb21c, kWideMake = 0x40213e, kWideFree = 0x4016fd;

Singleton_t g_shell, g_frontend;
void*(__thiscall* g_find)(void*, const char*, const char*);
void*(__thiscall* g_findIface)(void*, const char*);
void*(__thiscall* g_create)(void*, const char*, const char*, const char*);
void(__thiscall* g_setRect)(void*, int, int, int, int, bool);
void(__thiscall* g_setVisible)(void*, bool);
bool(__thiscall* g_getVisible)(const void*);
void(__thiscall* g_setText)(void*, const void*, bool);
void(__thiscall* g_getText)(const void*, void*);
void(__thiscall* g_setBox)(void*, const void*);
void(__thiscall* g_showOnTop)(void*, const void*);
void(__thiscall* g_hideIface)(void*, const void*);
bool(__thiscall* g_ifaceVisible)(void*, const void*);
int(__thiscall *g_x)(void*), (__thiscall *g_y)(void*), (__thiscall *g_w)(void*), (__thiscall *g_h)(void*);
bool(__thiscall* g_addEvent)(void*, int, const void*);
void*(__thiscall* g_strCtor)(void*, const char*);
void(__fastcall* g_strDtor)(void*);
bool(__cdecl* g_isMulti)();
bool g_ready;

const BYTE kStrCtorHead[] = {0x55, 0x8B, 0xEC, 0x56, 0xFF, 0x75, 0x08, 0x8B, 0xF1, 0xC7, 0x06};
const BYTE kStrDtorHead[] = {0x56, 0x57, 0x8B, 0xF9, 0x8B, 0x07, 0xBE};

DWORD CallTarget(DWORD site) {
    const BYTE* p = Raw<const BYTE*>(site);
    return p[0] == 0xE8 ? site + 5 + *reinterpret_cast<const LONG*>(p + 1) : 0;
}

void Walk(void* node, std::vector<void*>& out, int depth, int& budget) {
    if (!node || depth > 48 || --budget < 0 || Rd<BYTE>(node, 0x15)) return;
    Walk(Rd<void*>(node, 0), out, depth + 1, budget);
    out.push_back(Rd<void*>(node, 0x10));
    Walk(Rd<void*>(node, 8), out, depth + 1, budget);
}

DWORD g_code, g_address, g_info;

// ---- notify hook ----
NotifyFn g_notify[8];
int g_notifyN;
void* g_dispatcher;
using Notify_t = void(__thiscall*)(void*, const char**, void*);
void __fastcall Hooked(void* self, void*, const char** notify, void* window);
ds2::VtableHook g_hook(10, reinterpret_cast<void*>(Hooked));
const char* g_message;
bool g_taken;
void RunHandlers() {
    for (int i = 0; i < g_notifyN && !g_taken; ++i) g_taken = g_notify[i](g_message);
}
void __fastcall Hooked(void* self, void*, const char** notify, void* window) {
    const std::string text = notify && *notify ? *notify : "";
    g_message = text.c_str();
    g_taken = false;
    Guarded(RunHandlers, "interface message");
    if (!g_taken) g_hook.Original<Notify_t>(self)(self, notify, window);
}

// The interface's message dispatcher: the object UIShell::SendNotify calls through slot 10.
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

const Place* Find(DWORD steam) {
    const Place* p = std::lower_bound(std::begin(kPlaces), std::end(kPlaces), steam, [](const Place& a, DWORD va) { return a.steam < va; });
    if (p != std::end(kPlaces) && p->steam == steam) return p;
    ds2::log().Write("FAIL mmo: %08lX has no place in Broken World's exe", steam);
    return nullptr;
}

}  // namespace

bool Bw() { static const bool bw = ds2::ExeKind() == ds2::Exe::BrokenWorld; return bw; }
DWORD Va(DWORD steam) {
    if (!Bw()) return steam;
    const Place* p = Find(steam);
    return p ? p->bw : 0;
}

// The protection of Broken World reads some of its own code as numbers: the four bytes at 0x419ec1, inside the first five of the function of the save folder, are part of
// the address of a lock (0x443906), and with a jump written over them the game died in its first seconds. Such a function (Place::gap, found by tools/bwmap.py) only gets
// a jump of two bytes, to a long one in the filling in front of it.
void* HookShort(const Place& p, void* hook, const char* what) {
    static const BYTE kFilling[5] = {0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
    BYTE* const tramp = static_cast<BYTE*>(VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tramp) return nullptr;
    const LONG back = static_cast<LONG>(p.bw + p.len - (reinterpret_cast<DWORD>(tramp) + p.len + 5));
    std::memcpy(tramp, p.head, p.len);
    tramp[p.len] = 0xE9;
    std::memcpy(tramp + p.len + 1, &back, sizeof(back));
    FlushInstructionCache(GetCurrentProcess(), tramp, p.len + 5);
    void* const routed = ds2::live::Route(hook, tramp);
    const BYTE jump[2] = {0xEB, static_cast<BYTE>(-p.gap - 2)};
    if (std::memcmp(Raw<const void*>(p.bw), p.head, p.len) == 0 && ds2::JmpReplace(p.bw - p.gap, kFilling, sizeof(kFilling), routed, what, routed == hook) &&
        ds2::PatchBytes(p.bw, p.head, jump, sizeof(jump), what, routed == hook)) return tramp;
    ds2::log().Write("SKIP %s @%08lX: unexpected bytes", what, p.bw);
    ds2::live::Undo(routed, hook);
    VirtualFree(tramp, 0, MEM_RELEASE);
    return nullptr;
}

void* Hook(DWORD steam, const BYTE* expect, size_t len, void* hook, const char* what) {
    if (!Bw()) return ds2::DetourOrChain(steam, expect, len, hook, what);
    const Place* p = Find(steam);
    if (!p || !p->len) {
        ds2::log().Write("%s: Broken World's table has no function start for %08lX", what, steam);
        return nullptr;
    }
    return p->gap ? HookShort(*p, hook, what) : ds2::DetourOrChain(p->bw, p->head, p->len, hook, what);
}

// Broken World calls some functions with "push what comes next, push the function, ret": there the second number is the one to change.
bool Redirect(DWORD site, DWORD target, void* hook, const char* what) {
    const DWORD at = Va(site), old = Va(target), now = reinterpret_cast<DWORD>(hook);
    if (!at || !old) return false;
    return *Raw<const BYTE*>(at) == 0x68 ? ds2::PatchBytes(at + 1, &old, &now, 4, what) : ds2::RedirectCall(at, old, now, what);
}

int WorldState() { void* ws = Slot<void*>(kWorldStatePtr); return ws ? *reinterpret_cast<int*>(static_cast<char*>(ws) + 0x1c) : -1; }
int PendingState() { void* ws = Slot<void*>(kWorldStatePtr); return ws ? *reinterpret_cast<int*>(static_cast<char*>(ws) + 0x24) : -1; }
bool IsMulti() { return g_isMulti && g_isMulti(); }

LONGLONG Ticks() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
double SecondsSince(LONGLONG t) {
    static const LONGLONG f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x.QuadPart; }();
    const LONGLONG d = Ticks() - t;
    return static_cast<double>(d / f) + static_cast<double>(d % f) / static_cast<double>(f);
}

Str::Str(const char* s) { g_strCtor(b, s); }
Str::~Str() { g_strDtor(b); }
WStr::WStr(const char* s) {
    wchar_t w[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, s ? s : "", -1, w, 1024)) w[1023] = 0;
    At<void*(__thiscall*)(void*, const wchar_t*)>(kWideMake)(b, w);
}
WStr::~WStr() { At<void(__thiscall*)(void*)>(kWideFree)(b); }
std::string Utf8(const void* s) {
    const wchar_t* w = s ? *static_cast<const wchar_t* const*>(s) : nullptr;
    int n = 0;
    while (w && w[n] && n < 1023) ++n;
    char r[4096];
    const int k = n ? WideCharToMultiByte(CP_UTF8, 0, w, n, r, sizeof(r), nullptr, nullptr) : 0;
    return std::string(r, k);
}
std::string Ansi(const std::string& s) {
    wchar_t w[1024];
    char r[2048];
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w, 1024);
    return std::string(r, n > 0 ? WideCharToMultiByte(CP_ACP, 0, w, n, r, sizeof(r), nullptr, nullptr) : 0);
}

bool Resolve() {
    if (g_ready) return true;
    int missing = 0;
    auto get = [&](auto& dst, const char* name) {
        dst = reinterpret_cast<std::remove_reference_t<decltype(dst)>>(GetProcAddress(GetModuleHandleA(nullptr), name));
        if (!dst) { ++missing; ds2::log().Write("mmo: export missing: %s", name); }
    };
    get(g_shell, "?FUBI_GetClassSingleton@UIShell@@CAPAV1@XZ");
    get(g_frontend, "?FUBI_GetClassSingleton@UIFrontend@@CAPAV1@XZ");
    get(g_find, "?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0@Z");
    get(g_findIface, "?FindInterface@UIShell@@QAEPAUGUInterface@@PBD@Z");
    get(g_create, "?CreateUIWindow@UIShell@@QAEPAVUIWindow@@PBD00@Z");
    get(g_setRect, "?FUBI_RENAME_SetRect@UIWindow@@QAEXHHHH_N@Z");
    get(g_setVisible, "?FUBI_RENAME_SetVisible@UIWindow@@QAEX_N@Z");
    get(g_getVisible, "?GetVisible@UIWindow@@QBE_NXZ");
    get(g_setText, "?SetText@UIText@@AAEXABV?$gpbstring@D@@_N@Z");
    get(g_getText, "?GetText@UIText@@ABEXAAV?$gpbstring@D@@@Z");
    get(g_setBox, "?SetText@UITextBox@@AAEXABV?$gpbstring@D@@@Z");
    get(g_showOnTop, "?ShowInterfaceOnTop@UIShell@@QAEXABV?$gpbstring@D@@@Z");
    get(g_hideIface, "?HideInterface@UIShell@@QAEXABV?$gpbstring@D@@@Z");
    get(g_ifaceVisible, "?IsInterfaceVisible@UIShell@@QAE_NABV?$gpbstring@D@@@Z");
    get(g_x, "?GetPositionX@UIWindow@@QBEHXZ");
    get(g_y, "?GetPositionY@UIWindow@@QBEHXZ");
    get(g_w, "?GetWidth@UIWindow@@QBEHXZ");
    get(g_h, "?GetHeight@UIWindow@@QBEHXZ");
    get(g_addEvent, "?AddEventToAction@UIWindow@@QAE_NW4eUIMessage@@ABV?$gpbstring@D@@@Z");
    get(g_isMulti, "?IsMultiPlayer@@YA_NXZ");
    const DWORD getString = Export<DWORD>("?FUBI_RENAME_GetString@Config@@QBE?AV?$gpbstring@D@@PBD0@Z");
    const DWORD ctor = getString ? CallTarget(getString + 12) : 0, dtor = getString ? CallTarget(getString + 38) : 0;
    if (!ctor || !dtor || std::memcmp(Raw<void*>(ctor), kStrCtorHead, sizeof(kStrCtorHead)) || std::memcmp(Raw<void*>(dtor), kStrDtorHead, sizeof(kStrDtorHead))) {
        ++missing;
        ds2::log().Write("mmo: the string helpers were not found");
    }
    g_strCtor = Raw<decltype(g_strCtor)>(ctor);
    g_strDtor = Raw<decltype(g_strDtor)>(dtor);
    return g_ready = missing == 0;
}

void* Shell() { return g_shell ? g_shell() : nullptr; }
void* Frontend() { return g_frontend ? g_frontend() : nullptr; }
void* Find(const char* window, const char* iface) { void* s = Shell(); return s ? g_find(s, window, iface) : nullptr; }
void* FindInterface(const char* iface) { void* s = Shell(); return s ? g_findIface(s, iface) : nullptr; }
bool InterfaceVisible(const char* iface) { void* s = Shell(); Str i(iface); return s && g_findIface(s, iface) && g_ifaceVisible(s, i.p()); }
void HideInterface(const char* iface) { if (void* s = Shell()) { Str i(iface); g_hideIface(s, i.p()); } }
void ShowInterface(const char* iface) { if (void* s = Shell()) { Str i(iface); At<void(__thiscall*)(void*, const void*, float)>(0x73c940)(s, i.p(), 0.0f); } }
void ShowOnTop(const char* iface) { if (void* s = Shell()) { Str i(iface); g_showOnTop(s, i.p()); } }
void* Create(const char* iface, const char* t, const char* name) { void* s = Shell(); return s ? g_create(s, iface, t, name) : nullptr; }
void Visible(void* w, bool on) { if (w) g_setVisible(w, on); }
bool IsVisible(void* w) { return w && g_getVisible(w); }
void Rect(void* w, int l, int t, int r, int b) { if (w) g_setRect(w, l, r, t, b, false); }
int X(void* w) { return w ? g_x(w) : 0; }
int Y(void* w) { return w ? g_y(w) : 0; }
int W(void* w) { return w ? g_w(w) : 0; }
int H(void* w) { return w ? g_h(w) : 0; }
void* ChildOf(const char* iface, void* parent) {
    void* i = FindInterface(iface);
    std::vector<void*> v;
    int budget = 4096;
    if (i && Rd<unsigned>(i, 0x30) <= 2048) Walk(Rd<void*>(Rd<void*>(i, 0x2c), 4), v, 0, budget);
    for (void* w : v)
        if (w && Rd<void*>(w, 0x84) == parent) return w;
    return nullptr;
}
void Text(void* w, const std::string& s) { if (w) { Str g(s.c_str()); g_setText(w, g.p(), true); } }
void BoxText(const char* window, const char* iface, const std::string& s) { if (void* w = Find(window, iface)) { Str g(s.c_str()); g_setBox(w, g.p()); } }
std::string GetText(const char* window, const char* iface) {
    void* w = Find(window, iface);
    if (!w) return "";
    Str s("");
    g_getText(w, s.b);
    const char* t = *reinterpret_cast<const char* const*>(s.b);
    return t ? t : "";
}

// A window's action list (UIWindow +0xB8 first, +0xBC last; entries of 0x18 bytes: message +0, its events +8 first, +0xC last). Empties one message's events;
// the strings they held are not freed (a few bytes, once per window).
bool ClearActions(void* win, int message) {
    BYTE* first = Rd<BYTE*>(win, 0xB8);
    BYTE* last = Rd<BYTE*>(win, 0xBC);
    if (!first || last < first || (last - first) % 0x18 || (last - first) > 0x18 * 64 || IsBadReadPtr(first, last - first)) return false;
    for (BYTE* e = first; e < last; e += 0x18)
        if (*reinterpret_cast<int*>(e) == message) {
            *reinterpret_cast<BYTE**>(e + 0xC) = *reinterpret_cast<BYTE**>(e + 8);
            return true;
        }
    return false;
}
bool AddAction(void* w, int message, const char* action) { Str a(action); return w && g_addEvent(w, message, a.p()); }
void Press(const char* window, const char* iface) {
    static auto send = Export<bool(__thiscall*)(void*, int, const char*, const char*)>("?SendUIMessage@UIShell@@QAE_NW4eUIMessage@@PBD1@Z");
    if (void* s = Shell()) if (send) send(s, kMsgPress, window, iface);
}

// The interface's message boxes: a tip manager (front end +0x108, in Broken World +0xc4; in the game UIGame +0x50), a content object 0x752850 (0 = two buttons with these events, 1 = one button),
// show 0x752300, clean-up 0x40f53a over its five strings. The way of mods/savecompat/parties.cpp and of the game's own exit question 0x493698.
namespace {
void Box(void* manager, int kind, const void* a, const void* b, const std::string& text) {
    if (!manager) return;
    alignas(8) BYTE content[0x30] = {};
    Str t(("$MSG$" + text).c_str());
    At<void*(__thiscall*)(void*, int, const void*, const void*)>(0x752850)(content, kind, a, b);
    At<void(__thiscall*)(void*, void*, const void*, int)>(0x752300)(manager, content, t.p(), 0);
    At<void(__stdcall*)(void*, int, int, void*)>(0x40f53a)(content + 4, 4, 5, At<void*>(0x4016c5));
}
void* GameBoxes() { BYTE* ui = Slot<BYTE*>(0xbcb264); return ui ? Rd<void*>(ui, 0x50) : nullptr; }
}  // namespace
void Message(const std::string& text) {
    const int ws = WorldState();
    if (ws == kWsLobby) {                                     // Party Selection has a box of its own, the one of "Unable to download saved file."; the front end's does not exist there
        WStr t(text.c_str());
        if (void* lobby = Slot<void*>(0xbcb3cc)) At<void(__thiscall*)(void*, const void*)>(0x4d0953)(lobby, t.p());
        return;
    }
    BYTE* f = Slot<BYTE*>(0xbcb2d0);
    Str ok("OK");
    Box(ws == kWsSpIngame ? GameBoxes() : f ? Rd<void*>(f, Bw() ? 0xc4 : 0x108) : nullptr, 1, ok.p(), At<void*>(0xbbea78), text);
}
void Ask(const std::string& text, const char* yes, const char* no) {
    Str y(yes), n(no);
    Box(GameBoxes(), 0, y.p(), n.p(), text);
}

void OnNotify(NotifyFn fn) { if (g_notifyN < 8) g_notify[g_notifyN++] = fn; }
bool HookNotify() {
    if (g_dispatcher) return true;
    g_dispatcher = FindDispatcher();
    if (g_dispatcher) g_hook.Install(g_dispatcher);
    return g_dispatcher != nullptr;
}
void Notify(const char* message) {
    if (!g_dispatcher) return;
    const char* m = message;
    (*reinterpret_cast<Notify_t**>(g_dispatcher))[10](g_dispatcher, &m, nullptr);
}

int Filter(EXCEPTION_POINTERS* ep) {
    const EXCEPTION_RECORD* r = ep->ExceptionRecord;
    g_code = r->ExceptionCode;
    g_address = reinterpret_cast<DWORD>(r->ExceptionAddress);
    g_info = r->NumberParameters > 1 ? static_cast<DWORD>(r->ExceptionInformation[1]) : 0;
    // The engine fills resource views from its own handler further up the stack: an access violation on reserved or no-access memory is that mechanism.
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(reinterpret_cast<void*>(static_cast<uintptr_t>(g_info)), &mbi, sizeof(mbi)) && (mbi.State == MEM_RESERVE || (mbi.State == MEM_COMMIT && (mbi.Protect & PAGE_NOACCESS))))
            return EXCEPTION_CONTINUE_SEARCH;
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

bool Guarded(void (*fn)(), const char* what) {
    __try {
        fn();
        return true;
    } __except (Filter(GetExceptionInformation())) {
        ds2::log().Write("FAIL mmo: %s: exception %08lX at %08lX, address %08lX", what, g_code, g_address, g_info);
        return false;
    }
}

}  // namespace eng
