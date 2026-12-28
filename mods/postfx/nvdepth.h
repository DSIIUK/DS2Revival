// A multisampled depth buffer copied into a readable texture on NVIDIA cards, which offer no RESZ: NvAPI_D3D9_StretchRectEx of the driver's
// own nvapi.dll. Functions, ids and signatures: NVIDIA's public nvapi.h / nvapi_interface.h (https://github.com/NVIDIA/nvapi).
// Nothing is linked or shipped; without the dll, or when a call fails, post.cpp repeats the depth-writing draws instead.
#pragma once
#include <windows.h>
#include <d3d9.h>
#include <cwchar>
#include <iterator>

namespace nvdepth {

using Query_t = void*(__cdecl*)(unsigned id);
using Initialize_t = int(__cdecl*)();
using Resource_t = int(__cdecl*)(IDirect3DResource9*);
using StretchRectEx_t = int(__cdecl*)(IDirect3DDevice9*, IDirect3DResource9* from, const RECT*, IDirect3DResource9* to, const RECT*, D3DTEXTUREFILTERTYPE);

inline Resource_t g_register = nullptr, g_unregister = nullptr;
inline StretchRectEx_t g_stretch = nullptr;
inline IDirect3DSurface9* g_from = nullptr;   // registered with the driver while set (no references held: Release() comes before theirs)
inline IDirect3DTexture9* g_to = nullptr;
inline IDirect3DDevice9* g_real = nullptr;    // Direct3D's own device (no reference held either)
inline const char* g_why = "";               // why the copy is not used, for the log

inline bool Load() {
    static bool tried = false;
    if (tried) return g_stretch != nullptr;
    tried = true;
    HMODULE dll = LoadLibraryExW(L"nvapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto query = dll ? reinterpret_cast<Query_t>(reinterpret_cast<void*>(GetProcAddress(dll, "nvapi_QueryInterface"))) : nullptr;
    if (!query) return false;
    auto initialize = reinterpret_cast<Initialize_t>(query(0x0150e828));
    if (!initialize || initialize() != 0) return false;
    g_register = reinterpret_cast<Resource_t>(query(0xa064bdfc));
    g_unregister = reinterpret_cast<Resource_t>(query(0xbb2b17aa));
    if (g_register && g_unregister) g_stretch = reinterpret_cast<StretchRectEx_t>(query(0x22de03aa));
    return g_stretch != nullptr;
}

// The driver looks inside the objects it is given. With a replacement d3d9.dll in the game folder (DXVK, ReShade, RTX Remix) they are not
// Microsoft's: true only when the code of the device that made them is in the d3d9.dll of the Windows folder. (Its QueryInterface: a method nobody here
// hooks. That of textures and surfaces is hooked by [Fixes] SkipDeviceLock.)
inline bool Native(IUnknown* object) {
    HMODULE module = nullptr;
    const auto code = static_cast<LPCWSTR>((*reinterpret_cast<void***>(object))[0]);
    wchar_t path[MAX_PATH], windows[MAX_PATH];
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, code, &module)) return false;
    const DWORD n = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
    const UINT w = GetWindowsDirectoryW(windows, static_cast<UINT>(std::size(windows)));
    return n && n < std::size(path) && w && w < std::size(windows) && _wcsnicmp(path, windows, w) == 0 && path[w] == L'\\';
}

// Before the two surfaces are let go of, and so before a device reset. GetDevice is asked for its side effect only: with [Display] DeviceThread it waits until the
// second thread has made its calls, and the driver is not called from two threads.
inline void Release() {
    IDirect3DDevice9* d = nullptr;
    if (g_from && SUCCEEDED(g_from->GetDevice(&d)) && d) d->Release();
    if (g_from) g_unregister(g_from);
    if (g_to) g_unregister(g_to);
    g_from = nullptr, g_to = nullptr, g_real = nullptr;
}

// The device the game and we draw with can be our own wrapper (borderless with FlipModel=1, the default: mods/common/d3dproxy.h), which the driver must
// not be given. A surface always names the device that really made it. v1.6.2 to v1.6.3-beta5 tested the wrapper and the hooked surfaces themselves, so
// the copy was never used in the default window mode (R60).
inline bool Use(IDirect3DSurface9* from, IDirect3DTexture9* to) {
    Release();
    const auto no = [](const char* why) { return g_why = why, false; };
    IDirect3DDevice9 *real = nullptr, *other = nullptr;
    if (from) from->GetDevice(&real);
    if (to) to->GetDevice(&other);
    if (real) real->Release();   // (it lives as long as its surfaces)
    if (other) other->Release();
    if (!real || real != other || !Native(real)) return no("Direct3D is not Windows' own");
    if (!Load()) return no("nvapi.dll does not offer it");
    g_real = real;
    if (g_register(from) == 0) g_from = from;
    if (g_register(to) == 0) g_to = to;
    if (g_from && g_to) return true;
    Release();
    return no("the driver does not take the depth buffer");
}

// The driver is called past our wrapper: with [Display] DeviceThread the calls before this one must have been made (any call that asks the device something waits for them).
inline int Copy(IDirect3DDevice9* dev) {
    dev->TestCooperativeLevel();
    return g_stretch(g_real, g_from, nullptr, g_to, nullptr, D3DTEXF_POINT);
}

}  // namespace nvdepth
