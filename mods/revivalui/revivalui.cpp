// DS2RevivalUI.asi - dispatch both features on the game window thread.
#include "../common/plugin.h"
#include "../common/d3dhub.h"
#include "../options/page.h"
#include "../options/herowindow.h"
#include "../options/leave.h"
#include "../revivalmenu/menu.h"

namespace {

ds2::Plugin g_plugin;
HWND g_wnd;
LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l);
WNDPROC g_prevProc;
constexpr UINT kWm = WM_APP + 0x1E3;
bool g_posted, g_menu, g_asleep;

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == kWm) {
        g_posted = false;
        options::OnFrame(g_wnd);
        if (g_menu) revmenu::OnFrame();   // the main-menu button and menu (menu.cpp), independent of the Options page's state
        g_asleep = options::Asleep();
        return 0;
    }
    if (options::HeroMessage(m, w, l)) return 0;   // while the hero editor is up, the mouse buttons and the keys are its own
    // Ctrl+F on the Revival page: into its search box (not AltGr+F, which is Ctrl and Alt).
    if (m == WM_KEYDOWN && w == 'F' && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0 && options::SearchKey()) return 0;
    return CallWindowProcA(g_prevProc, h, m, w, l);
}

void OnFrame(IDirect3DDevice9* dev) {
    if (!g_wnd) {
        D3DDEVICE_CREATION_PARAMETERS cp = {};
        if (dev && SUCCEEDED(dev->GetCreationParameters(&cp)) && cp.hFocusWindow && IsWindow(cp.hFocusWindow)) {
            g_prevProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(cp.hFocusWindow, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(WndProc)));
            if (g_prevProc) g_wnd = cp.hFocusWindow;
        }
    }
    // Not for every frame: at 200 fps and more, posting and reading the message was 1 to 2% of the game's thread. 140 times a second is plenty for a menu,
    // 30 while neither menu is on the screen.
    static LARGE_INTEGER freq, last;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!g_wnd || g_posted || now.QuadPart - last.QuadPart < freq.QuadPart / (g_asleep ? 30 : 140)) return;
    last = now;
    g_posted = true;
    PostMessageA(g_wnd, kWm, 0, 0);
}

}  // namespace

BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    if (!ds2::StartPlugin(self, "DS2RevivalUI", g_plugin)) return TRUE;
    ds2::Ini ini(g_plugin.ini);
    if (!ini.Bool("RevivalUI", "Enabled", true)) {
        ds2::log().Write("revivalui: off ([RevivalUI] Enabled=0 in %s); the Options menu stays the game's own", g_plugin.ini);
        return TRUE;
    }
    if (!options::Init(g_plugin.ini)) return TRUE;
    if (ini.Bool("RevivalUI", "DeveloperTools", false)) ds2::log().Write("revivalui: developer tools are on ([RevivalUI] DeveloperTools=1): the page has the category Hero editor");
    options::InitLeave(g_plugin.baseDir);
    const ds2::d3dhub::Api* hub = ds2::d3dhub::Connect("DS2RevivalUI");
    if (!hub) { ds2::log().Write("SKIP revivalui: no usable d3d hub"); return TRUE; }
    ds2::d3dhub::Callbacks cb;
    cb.name = "DS2RevivalUI";
    cb.priority = 950;
    cb.Frame = OnFrame;
    hub->Register(&cb);
    g_menu = revmenu::Init(&g_plugin);
    return TRUE;
}
