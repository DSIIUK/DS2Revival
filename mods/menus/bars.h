#pragma once
#include <d3d9.h>

namespace widescreen::menus {
// [Display] MenuBars: what fills the side bars around the menus (prototype). black = nothing; blur = the menu picture covering the
// whole screen, strongly blurred and dark; blurlight = lighter blur, less dark; mirror = the picture mirrored outwards, dark.
enum class MenuBars { Black, Blur, BlurLight, Mirror };

struct BarFrame {
    MenuBars style;
    UINT width, height;
    IDirect3DSurface9* corner;
    IDirect3DTexture9* upscaled;
};

void ReleaseBars();
void ResetBars();
bool CreateRenderTexture(IDirect3DDevice9* dev, UINT w, UINT h, D3DFORMAT fmt, IDirect3DTexture9** tex, IDirect3DSurface9** surf);
bool DrawBarsMeasured(IDirect3DDevice9* dev, IDirect3DSurface9* bb, const D3DSURFACE_DESC& desc, const RECT& d, const BarFrame& frame);
}  // namespace widescreen::menus
