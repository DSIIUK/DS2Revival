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
// Microsoft's: true only when the object's code is in the d3d9.dll of the Windows folder. (QueryInterface: a method nobody here hooks.)
inline bool Native(IUnknown* object) {
    HMODULE module = nullptr;
    const auto code = static_cast<LPCWSTR>((*reinterpret_cast<void***>(object))[0]);
    wchar_t path[MAX_PATH], windows[MAX_PATH];
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, code, &module)) return false;
    const DWORD n = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
    const UINT w = GetWindowsDirectoryW(windows, static_cast<UINT>(std::size(windows)));
    return n && n < std::size(path) && w && w < std::size(windows) && _wcsnicmp(path, windows, w) == 0 && path[w] == L'\\';
}

// Before the two surfaces are let go of, and so before a device reset.
inline void Release() {
    if (g_from) g_unregister(g_from);
    if (g_to) g_unregister(g_to);
    g_from = nullptr, g_to = nullptr;
}

inline bool Use(IDirect3DDevice9* dev, IDirect3DSurface9* from, IDirect3DTexture9* to) {
    Release();
    if (!from || !to || !Native(dev) || !Native(from) || !Native(to) || !Load()) return false;
    if (g_register(from) == 0) g_from = from;
    if (g_register(to) == 0) g_to = to;
    if (g_from && g_to) return true;
    Release();
    return false;
}

inline int Copy(IDirect3DDevice9* dev) { return g_stretch(dev, g_from, nullptr, g_to, nullptr, D3DTEXF_POINT); }

}  // namespace nvdepth
