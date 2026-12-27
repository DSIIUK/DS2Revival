// DS2Fixes: the water's reflection pictures reach the graphics card in one piece ([Fixes] FastStart).
//
// The water effect names seven cube maps (three times the same one; eight in Broken World), 512x512, DXT3 with all their smaller sizes, 2 MB each.
// The effect loader (Steam v2.3 0x5323c0) reads them with D3DXCreateCubeTextureFromFileInMemory. On the Direct3D 9Ex device of [Display] FlipModel,
// which has no managed textures, the helper fills a dynamic texture: 60 pictures (6 sides, 10 sizes) that are locked and sent one by one, 11 to 15 ms
// for each cube map (RX 7900 XTX). This file stands in front of the loader's one call (Steam v2.3 0x53301A, Broken World 0x532E6A), copies the file
// into one texture in normal memory and has the card fetch it with one UpdateTexture: about 1 ms.
// The result is byte for byte the helper's, except for the two smallest sizes (2x2 and 1x1), which the helper unpacks and compresses again with a
// small rounding error. Any other file, any other device and any failure: the helper.
#include "../common/plugin.h"
#include "../fixes/rel32.h"

#include <algorithm>
#include <cstring>
#include <d3d9.h>

namespace {

using CubeFromFile_t = HRESULT(__stdcall*)(IDirect3DDevice9* device, const void* file, UINT size, IDirect3DCubeTexture9** out);
CubeFromFile_t g_cubeFromFile;

struct DdsHeader {
    DWORD magic, size, flags, height, width, pitch, depth, mips, reserved[11];
    DWORD pfSize, pfFlags, fourCC, bits, mask[4];
    DWORD caps, caps2, caps3, caps4, reserved2;
};
static_assert(sizeof(DdsHeader) == 128, "DDS header");

bool Copy(IDirect3DDevice9* device, const BYTE* file, UINT size, IDirect3DCubeTexture9** out) {
    DdsHeader h;
    if (!device || !file || !out || size < sizeof(h)) return false;
    std::memcpy(&h, file, sizeof(h));
    const bool dxt1 = h.fourCC == D3DFMT_DXT1;
    if (h.magic != MAKEFOURCC('D', 'D', 'S', ' ') || h.size != 124 || !(h.pfFlags & 4) || (!dxt1 && h.fourCC != D3DFMT_DXT3 && h.fourCC != D3DFMT_DXT5)) return false;
    if ((h.caps2 & 0xFE00) != 0xFE00 || h.width != h.height || h.width < 4 || h.width > 4096 || (h.width & (h.width - 1))) return false;   // a cube with all six sides
    UINT levels = 1, need = sizeof(h);
    while (h.width >> levels) ++levels;
    if (h.mips != levels) return false;   // smaller sizes are missing: the helper makes them
    const UINT block = dxt1 ? 8 : 16;
    for (UINT l = 0; l < levels; ++l) {
        const UINT n = std::max<UINT>(1, (h.width >> l) / 4);
        need += 6 * n * n * block;
    }
    if (size != need) return false;
    D3DCAPS9 caps;
    if (FAILED(device->GetDeviceCaps(&caps)) || h.width > caps.MaxTextureWidth || !(caps.TextureCaps & D3DPTEXTURECAPS_MIPCUBEMAP)) return false;
    // Only on a Direct3D 9Ex device (FlipModel): a texture of the card's own memory survives a Reset there. It has no managed textures, so the helper's
    // became a dynamic one, whose 60 pictures are locked and sent one by one; here all of them go in one call.
    IDirect3DDevice9Ex* ex = nullptr;
    if (FAILED(device->QueryInterface(__uuidof(IDirect3DDevice9Ex), reinterpret_cast<void**>(&ex))) || !ex) return false;
    ex->Release();
    IDirect3DCubeTexture9 *texture = nullptr, *card = nullptr;
    if (FAILED(device->CreateCubeTexture(h.width, levels, 0, static_cast<D3DFORMAT>(h.fourCC), D3DPOOL_SYSTEMMEM, &texture, nullptr)) || !texture) return false;
    const BYTE* from = file + sizeof(h);
    for (UINT side = 0; side < 6; ++side)
        for (UINT l = 0; l < levels; ++l) {
            const UINT n = std::max<UINT>(1, (h.width >> l) / 4), row = n * block;
            D3DLOCKED_RECT r;
            if (FAILED(texture->LockRect(static_cast<D3DCUBEMAP_FACES>(side), l, &r, nullptr, 0)) || !r.pBits) {
                texture->Release();
                return false;
            }
            for (UINT y = 0; y < n; ++y, from += row) std::memcpy(static_cast<BYTE*>(r.pBits) + static_cast<LONG_PTR>(y) * r.Pitch, from, row);
            texture->UnlockRect(static_cast<D3DCUBEMAP_FACES>(side), l);
        }
    const bool sent = SUCCEEDED(device->CreateCubeTexture(h.width, levels, 0, static_cast<D3DFORMAT>(h.fourCC), D3DPOOL_DEFAULT, &card, nullptr)) && card &&
                      SUCCEEDED(device->UpdateTexture(texture, card));
    texture->Release();
    if (!sent) {
        if (card) card->Release();
        return false;
    }
    *out = card;
    return true;
}

HRESULT __stdcall HookCubeFromFile(IDirect3DDevice9* device, const void* file, UINT size, IDirect3DCubeTexture9** out) {
    return Copy(device, static_cast<const BYTE*>(file), size, out) ? D3D_OK : g_cubeFromFile(device, file, size, out);
}

}  // namespace

void InstallCubeMaps() {
    // lea ecx,[pCube]; push ecx; mov edi,eax; mov eax,[edx+6C0h] (the device); mov edx,[ebx]; push esi; mov ecx,ebx; mov [..],eax; call [edx+2Ch] (size); push eax; mov eax,[..]; push edi; push eax; call
    constexpr char kPattern[] = "8D 8D 6C FF FF FF 51 8B F8 8B 82 C0 06 00 00 8B 13 56 8B CB 89 45 F8 FF 52 2C 50 8B 45 F8 57 50 E8";
    constexpr DWORD kCall = 32;
    const DWORD at = ds2::FindUnique(kPattern);
    if (!at) {
        ds2::log().Write("SKIP FastStart, reflection pictures: the game's call was not found (different exe build?)");
        return;
    }
    const DWORD target = fixes::Rel32Target(at + kCall);
    const BYTE* t = reinterpret_cast<const BYTE*>(target);
    bool known = false;
    if (t[0] == 0xFF && t[1] == 0x25) {   // jmp [D3DXCreateCubeTextureFromFileInMemory of d3dx9_29.dll]
        HMODULE lib = GetModuleHandleA("d3dx9_29.dll");
        known = lib && **reinterpret_cast<void* const* const*>(t + 2) == reinterpret_cast<void*>(GetProcAddress(lib, "D3DXCreateCubeTextureFromFileInMemory"));
    } else {   // Broken World: the library is inside the exe; push [out]; xor ecx,ecx; push D3DRTYPE_CUBETEXTURE
        static const BYTE kOwn[] = {0x8B, 0xFF, 0x55, 0x8B, 0xEC, 0xFF, 0x75, 0x14, 0x33, 0xC9, 0x6A, 0x05, 0x51, 0x51, 0x51, 0x83, 0xC8, 0xFF};
        known = !std::memcmp(t, kOwn, sizeof(kOwn));
    }
    if (!known) {
        ds2::log().Write("SKIP FastStart, reflection pictures: unexpected code at %08lX", target);
        return;
    }
    g_cubeFromFile = reinterpret_cast<CubeFromFile_t>(target);
    ds2::RedirectCall(at + kCall, target, reinterpret_cast<DWORD>(HookCubeFromFile), "FastStart (reflection pictures)");
}
