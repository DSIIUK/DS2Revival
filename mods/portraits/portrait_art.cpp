// Regenerated companion and pet portraits from the optional HD pack. The files keep the layout of the game's own 64-square picture at four
// times its size, so they go through the same drawing as the enlarged original and the frame needs no change.
#include "portrait_art.h"
#include <windows.h>
#include <cstdio>
#include <cstring>

namespace widescreen::fixed {
namespace {
constexpr int kSide = 256;
constexpr DWORD kPixels = kSide * kSide * 4;
constexpr DWORD kHeader = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);

// <game>\, from the plugin's own place in <game>\scripts (one folder for both games).
bool GameFolder(wchar_t (&path)[MAX_PATH]) {
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&GameFolder), &self))
        return false;
    const DWORD n = GetModuleFileNameW(self, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    for (int i = 0; i < 2; ++i) {
        wchar_t* slash = wcsrchr(path, L'\\');
        if (!slash) return false;
        *slash = 0;
    }
    return true;
}
} // namespace

bool LoadArt(const char* name, uint32_t* dst) {
    // "Objects/i_ic_c_eva" is Dungeon Siege II's, in the pack for both games (Broken World draws them too). "xObjects/..." is Broken World's.
    const char* key = name ? std::strchr(name, '/') : nullptr;
    wchar_t path[MAX_PATH];
    if (!key || !dst || !GameFolder(path)) return false;
    wchar_t file[MAX_PATH];
    if (_snwprintf_s(file, _TRUNCATE, L"%s\\Mods\\%s\\art\\revival\\portraits\\%hs.bmp", path,
                     name[0] == 'x' ? L"DS2Revival-HD-BW" : L"DS2Revival-HD", key + 1) < 0)
        return false;
    HANDLE h = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    BYTE head[kHeader];
    DWORD got = 0;
    BITMAPFILEHEADER bf;
    BITMAPINFOHEADER bi;
    bool ok = GetFileSize(h, nullptr) == kHeader + kPixels && ReadFile(h, head, kHeader, &got, nullptr) && got == kHeader;
    if (ok) {
        std::memcpy(&bf, head, sizeof(bf));
        std::memcpy(&bi, head + sizeof(bf), sizeof(bi));
        ok = bf.bfType == 0x4d42 && bf.bfOffBits == kHeader && bi.biSize == sizeof(bi) && bi.biWidth == kSide && bi.biHeight == kSide &&
             bi.biBitCount == 32 && bi.biCompression == BI_RGB;
    }
    for (int y = kSide - 1; ok && y >= 0; --y)   // (a BMP starts with its lowest row)
        ok = ReadFile(h, dst + y * kSide, kSide * 4, &got, nullptr) && got == kSide * 4;
    CloseHandle(h);
    return ok;
}
} // namespace widescreen::fixed
