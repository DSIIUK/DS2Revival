#include "../common/plugin.h"

namespace {

// --- "Your hardware configuration is below minimum specification" at the first start ---------------------------------
// system_detail.gas knows each graphics vendor by its PCI id (3dfx ... Intel, ATI, NVIDIA); any other id gets the
// defaults of [video_capabilities] (below_min_spec = true, simple_render = true). That is every driverless "Basic
// Render Driver" (0x1414: remote sessions, VMs, Windows on ARM), Hyper-V/VMware/VirtualBox adapters and new vendors.
// The start-up code (Steam 0x8f7637, string "min_spec_warning") then shows a modal "Dungeon Siege II Message" box
// (MessageBoxW) once and writes min_spec_warning=true to the player's config. The text talks about 32 MB cards; on
// such a PC the game runs fine. The box is answered with OK without showing it (the game still records that it
// warned). The 2.0 GHz CPU warning is handled the same way.
using MessageBoxW_t = int(WINAPI*)(HWND, LPCWSTR, LPCWSTR, UINT);
MessageBoxW_t g_MessageBoxW;

int WINAPI HookMessageBoxW(HWND wnd, LPCWSTR text, LPCWSTR caption, UINT type) {
    if (text && (std::wcsncmp(text, L"Your hardware configuration is below minimum specification", 58) == 0 ||
                 std::wcsncmp(text, L"Your video hardware is supported by Dungeon Siege II but requires a 2.0 GHz", 70) == 0)) {
        ds2::log().Detail("start-up: the \"below minimum specification\" warning is not shown (unknown graphics vendor id in system_detail.gas)");
        return IDOK;
    }
    return g_MessageBoxW(wnd, text, caption, type);
}

}  // namespace

void InstallMinSpecFix() {
    g_MessageBoxW = static_cast<MessageBoxW_t>(ds2::HookImport(
        "USER32.dll", "MessageBoxW", reinterpret_cast<void*>(HookMessageBoxW), "MessageBoxW (no below-minimum-specification box)"));
}
