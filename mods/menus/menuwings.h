// Side geometry for the original 1024-square hall and optional local art.
// hall.bmp: 1696x768 = the hall continued to the left (columns 0..847) and to the right (848..1695), painted for exactly the texels beside the game's
// picture (its rows 256..1023), so the walls, the ledge and the rune band run on and the join cannot be seen. Any other size is not used.
// Included in bwbackdrop.cpp, inside its private namespace.
constexpr wchar_t kHallArt[] = L"Mods\\DS2Revival-HD-BW\\art\\revival\\menus\\hall.bmp";
// <game>\name: the shared ASI lives in <game>\scripts for both editions.
bool ArtPath(const wchar_t* name, wchar_t (&path)[MAX_PATH]) {
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&g_look), &self))
        return false;
    const DWORD n = GetModuleFileNameW(self, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash) return false;
    *slash = 0;
    slash = wcsrchr(path, L'\\');
    if (!slash) return false;
    slash[1] = 0;
    if (wcslen(path) + wcslen(name) >= MAX_PATH) return false;
    wcscat_s(path, name);
    return true;
}
struct ArtFile {
    IDirect3DTexture9* texture = nullptr;
    bool tried = false;
    void Release() {
        if (texture) texture->Release();
        texture = nullptr;
        tried = false;
    }
    // bits: 24, or 32 with an alpha channel.
    IDirect3DTexture9* Get(IDirect3DDevice9* d, const wchar_t* name, int w, int h, int bits = 24) {
        if (tried) return texture;
        tried = true;
        wchar_t path[MAX_PATH];
        if (!ArtPath(name, path)) return nullptr;
        HBITMAP bmp = reinterpret_cast<HBITMAP>(LoadImageW(nullptr, path, IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION));
        if (!bmp) return nullptr;
        BITMAP b{};
        GetObjectW(bmp, sizeof(b), &b);
        IDirect3DTexture9* src = nullptr;
        const D3DFORMAT format = bits == 32 ? D3DFMT_A8R8G8B8 : D3DFMT_X8R8G8B8;
        if (b.bmWidth == w && b.bmHeight == h && b.bmBitsPixel == bits && b.bmBits &&
            SUCCEEDED(d->CreateTexture(w, h, 1, 0, format, D3DPOOL_SYSTEMMEM, &src, nullptr))) {
            D3DLOCKED_RECT lr{};
            if (SUCCEEDED(src->LockRect(0, &lr, nullptr, 0))) {
                for (int j = 0; j < h; j++) {
                    const BYTE* s = static_cast<BYTE*>(b.bmBits) + (h - 1 - j) * b.bmWidthBytes;
                    DWORD* row = reinterpret_cast<DWORD*>(static_cast<BYTE*>(lr.pBits) + j * lr.Pitch);
                    if (bits == 32)
                        memcpy(row, s, size_t(w) * 4);
                    else
                        for (int i = 0; i < w; i++, s += 3) row[i] = D3DCOLOR_XRGB(s[2], s[1], s[0]);
                }
                src->UnlockRect(0);
                if (SUCCEEDED(d->CreateTexture(w, h, 1, 0, format, D3DPOOL_DEFAULT, &texture, nullptr)) &&
                    FAILED(d->UpdateTexture(src, texture))) {
                    texture->Release();
                    texture = nullptr;
                }
            }
            src->Release();
        }
        DeleteObject(bmp);
        ds2::log().Write("wide art: %ls %s", wcsrchr(name, L'\\') + 1, texture ? "loaded" : "not used (another size than this version's: an older HD pack?)");
        return texture;
    }
};
ArtFile g_hall;
bool g_painted = false;
bool g_panorama = false;
struct Surface {
    IDirect3DDevice9* dev;
    float ox, oy, sx, sy, uw, vh, tu, tv;
    void Panel(float x, float y, float w, float h, float u, float v, float a, float b, float lit = 1, float drop = 0,
               float end = -1) const {
        float x0 = ox + x * sx - .5f, x1 = x0 + w * sx, y0 = oy + y * sy - .5f, y1 = y0 + h * sy;
        const float l = (tu + u) / uw, r = (tu + u + a) / uw, t = (tv + v) / vh, bt = (tv + v + b) / vh;
        const DWORD c = Grey(lit), e = Grey(end < 0 ? lit : end);
        drop *= sy;
        const Vtx q[] = {
            {x0, y0, 0, 1, c, l, t}, {x1, y0 + drop, 0, 1, e, r, t}, {x0, y1, 0, 1, c, l, bt}, {x1, y1 + drop, 0, 1, e, r, bt}};
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(Vtx));
    }
};
void ClampArt(IDirect3DDevice9* d) {
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
}
// The visible hall starts 256 rows into the material. Build side aisles from
// masonry, carved piers, rune friezes and recessed doors hidden by the menu.
// Each bay has a fixed size in local art units. Wider monitors reveal more bays.
void Aisle(const Surface& s, float edge, float reach, bool right) {
    const float step = 390;
    for (int i = 0; i * step < reach + 2; i++) {
        const float x = edge + (right ? i : -1 - i) * step;
        const float light = 1.f / (1 + .38f * i);
        s.Panel(x, 0, 390, 768, 5, 0, 390, 768, .12f * light);
        // The back wall, stepped recess and crown.
        for (int j = 0; j < 3; j++) {
            s.Panel(x + j * 130, 0, 130, 238, 4, 0, 130, 238, .82f * light);
            s.Panel(x + j * 130, 540, 130, 228, 4, 0, 130, 228, .56f * light);
        }
        s.Panel(x + 14, 102, 362, 356, 317, 0, 372, 366, .68f * light);
        s.Panel(x + 14, 458, 362, 151, 317, 395, 372, 155, .51f * light);
        // Recess top and bottom mouldings.
        for (int j = 0; j < 4; j++) {
            s.Panel(x + 15 + j * 90, 80, 90, 25, 297, 0, 86, 25, .65f * light);
            s.Panel(x + 15 + j * 90, 432, 90, 27, 281, 440, 90, 27, .6f * light);
            s.Panel(x + 15 + j * 90, 599, 90, 27, 297, 0, 86, 27, .75f * light);
        }
        for (int k = 0; k < 2; k++) {
            float p = x + (k ? 304.f : 0.f);
            for (int j = 0; j < 3; j++) s.Panel(p, j * 256.f, 86, 256, 39, 2, 86, 256, light * (j == 1 ? .93f : .77f));
            // Narrow furnace channels use the source's glowing shaft, not its fire bowl.
            if ((k != 0) == right) {
                s.Panel(p + 8, 87, 70, 232, 218, 16, 69, 232, .68f * light);
                s.Panel(p + 8, 319, 70, 232, 218, 16, 69, 232, .7f * light);
            }
            for (int j = 0; j < 2; j++) s.Panel(p + 2, 101 + j * 251.f, 17, 251, 120, 0, 17, 251, .84f * light);
            s.Panel(p, 601, 86, 167, 50, 8, 86, 167, .8f * light);
        }
        // A low stone parapet receding towards the central aisle.
        float fall = right ? 9.f : -9.f;
        for (int j = 0; j < 4; j++) {
            float px = x + 97.5f * j, py = 521.f + (right ? j : 4 - j) * 9.f;
            s.Panel(px, py, 97.5f, 177, 280, 334, 95, 151, .82f * light, fall);
            s.Panel(px, py + 104, 97.5f, 34, 278, 436, 96, 34, .84f * light, fall);
            s.Panel(px, py - 6, 97.5f, 15, 287, 347, 95, 15, .88f * light, fall);
        }
        for (int j = 0; j < 3; j++) {
            s.Panel(x, j * 256.f, 44, 256, 64, 0, 44, 256, .8f * light);
            s.Panel(x + 346, j * 256.f, 44, 256, 64, 0, 44, 256, .8f * light);
        }
    }
}
// A piece of the hall's sheet: `x`..`x + w` in the hall's own texels (left of 0 and right of 1024 lie the sides), the visible 768 rows, showing the
// texels `u`..`u + a` of a picture `size` wide whose first visible row is `top` of `rows`. Eight steps and the sheet's own perspective in each vertex.
void SheetPiece(IDirect3DDevice9* d, const Plane& sheet, float x, float w, float u, float a, float size, float top, float rows, DWORD left = 0xFFFFFFFF, DWORD right = 0xFFFFFFFF) {
    constexpr int kSteps = 8;
    for (int i = 0; i < kSteps; ++i) {
        Vtx q[4];
        for (int k = 0; k < 4; ++k) {
            const float t = static_cast<float>(i + (k & 1)) / kSteps, row = k & 2 ? 768.f : 0.f;
            Vtx& o = q[k];
            sheet.At((x + w * t) / 1024.0, (256 + row) / 1024.0, &o.x, &o.y, &o.rhw);
            o.x -= .5f;
            o.y -= .5f;
            o.z = 0;
            o.color = left == right ? left : t <= 0 ? left : t >= 1 ? right : Grey(left == 0xFFFFFFFF ? 1 - t : t);
            o.u = (u + a * t) / size;
            o.v = (top + row) / rows;
        }
        d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(Vtx));
    }
}
void Hall(IDirect3DDevice9* d, const Fit& fu, const Fit& fv, float xl, float xr, float W, float H, const Plane* sheet, float first, float last) {
    ClampArt(d);
    const Surface s{d, fu.ax, fv.ay + fv.by * .25f, fu.bx / 1024.f, fv.by / 1024.f, 1024, 1024, 0, 256};
    auto picture = g_painted && sheet ? g_hall.Get(d, kHallArt, 1696, 768) : nullptr;
    if (picture) {
        // The game's own mesh stops some texels short of its picture's edges: a strip of the picture itself lies under it and reaches the sides.
        SheetPiece(d, *sheet, .5f, first + 8, .5f, first + 8, 1024, 256, 1024);
        SheetPiece(d, *sheet, last - 8, 1023.5f - last + 8, last - 8, 1023.5f - last + 8, 1024, 256, 1024);
        // The painted sides are in the hall's own texels and lie on the hall's own sheet. Half a texel at the join and at the outer edge is left out:
        // bilinear filtering would mix the left side's last column with the right side's first.
        d->SetTexture(0, picture);
        SheetPiece(d, *sheet, -847.5f, 848, .5f, 847, 1696, 0, 768);
        SheetPiece(d, *sheet, 1023.5f, 848, 848.5f, 847, 1696, 0, 768);
        // Wider than 32:9: the last column runs out into black.
        float x, y, w;
        sheet->At(-847.5 / 1024, .625, &x, &y, &w);
        if (x > 0) SheetPiece(d, *sheet, -1247.5f, 400, .5f, 0, 1696, 0, 768, 0xFF000000, 0xFFFFFFFF);
        sheet->At(1871.5 / 1024, .625, &x, &y, &w);
        if (x < W) SheetPiece(d, *sheet, 1871.5f, 400, 1695.5f, 0, 1696, 0, 768, 0xFFFFFFFF, 0xFF000000);
        (void)H;
    } else {
        Aisle(s, (xl + 2 - s.ox) / s.sx, xl / s.sx, false);
        Aisle(s, (xr - 2 - s.ox) / s.sx, (W - xr) / s.sx, true);
    }
}

// Capture and restore only the frames that the loader draws incrementally.
// The caller runs outside BeginScene immediately before Present.
IDirect3DTexture9* g_frameTex = nullptr;
IDirect3DSurface9* g_frameSurf = nullptr;
bool g_restoreFrame = false;
void ReleaseFrame() {
    g_restoreFrame = false;
    if (g_frameSurf) g_frameSurf->Release();
    if (g_frameTex) g_frameTex->Release();
    g_frameTex = nullptr;
    g_frameSurf = nullptr;
}
bool Snapshot(IDirect3DDevice9* d, IDirect3DSurface9* bb, const D3DSURFACE_DESC& bd) {
    if (g_frameSurf) {
        D3DSURFACE_DESC a{};
        g_frameSurf->GetDesc(&a);
        if (a.Width != bd.Width || a.Height != bd.Height || a.Format != bd.Format) ReleaseFrame();
    }
    if (!g_frameTex) {
        if (FAILED(d->CreateTexture(bd.Width, bd.Height, 1, D3DUSAGE_RENDERTARGET, bd.Format, D3DPOOL_DEFAULT, &g_frameTex, nullptr)))
            return false;
        if (FAILED(g_frameTex->GetSurfaceLevel(0, &g_frameSurf))) {
            ReleaseFrame();
            return false;
        }
    }
    return SUCCEEDED(d->StretchRect(bb, nullptr, g_frameSurf, nullptr, D3DTEXF_NONE));
}
void EdgeFade(const Surface& a, float x, float y, float w, float h, float u, float v, float du, float dv, bool right, DWORD rgb = 0xffffff) {
    // Fade into the unmodified panel, sampling only static portions of the loading artwork.
    IDirect3DDevice9* d = a.dev;
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    const DWORD c = right ? rgb : rgb | 0xff000000, e = right ? rgb | 0xff000000 : rgb;
    float x0 = a.ox + x * a.sx - .5f, x1 = x0 + w * a.sx, y0 = a.oy + y * a.sy - .5f, y1 = y0 + h * a.sy;
    float l = (a.tu + u) / a.uw, r = (a.tu + u + du) / a.uw, t = (a.tv + v) / a.vh, b = (a.tv + v + dv) / a.vh;
    const Vtx q[] = {{x0, y0, 0, 1, c, l, t}, {x1, y0, 0, 1, e, r, t}, {x0, y1, 0, 1, c, l, b}, {x1, y1, 0, 1, e, r, b}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(Vtx));
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
}
#include "loadwall.h"
// The loading screen: the game's 800 x 600 picture in the middle at the screen's height, its wall beside it.
void Book(IDirect3DDevice9* d, float w, float h, float cx, float cy) {
    float scale = h / 600.f, pad = .5f * (w / scale - 800);
    Surface s{d, pad * scale, 0, scale, scale, w, h, cx - 400, cy - 300};
    if (IDirect3DTexture9* wall = g_wall.Get(d)) {
        IDirect3DTexture9* dragons = g_dragonsOn ? g_dragons.Get(d, kDragonArt, kDragonW, kDragonH, 32) : nullptr;
        DrawWall(s, wall, pad, dragons ? kDragonFall : kWallFall);
        if (dragons) DrawDragons(s, dragons);
        // The game's picture over it, faded in where its own dark edge ends: there the wall below shows the same stones.
        d->SetTexture(0, g_frameTex);
        s.Panel(86, 0, 624, 600, 86, 0, 624, 600);
        EdgeFade(s, 58, 0, 28, 600, 58, 0, 28, 600, true);
        EdgeFade(s, 710, 0, 28, 600, 710, 0, 28, 600, false);
        // The dark edge itself moves out to the screen's sides.
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
        const float rim = std::min(56.f, pad);
        EdgeFade(s, -pad, 0, rim, 600, 0, 0, 1, 1, false, 0);
        EdgeFade(s, 800 + pad - rim, 0, rim, 600, 0, 0, 1, 1, true, 0);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    } else {
        // Fold narrow, unlettered strips of the illuminated border around
        // their own edges. The rails stay level and share exact end samples.
        // This sampling range stops before the first moving highlight.
        for (int side = 0; side < 2; ++side) {
            constexpr float step = 96;
            const float span = pad + 104;
            for (int i = 0; i * step < span; ++i) {
                const float x = side ? 696 + i * step : 104 - (i + 1) * step;
                const float u = (side ? 696.f - step : 104.f) + (i % 2 ? 0.f : step);
                auto dim = [&](float dist) { return 1.f - .79f * std::min(1.f, dist / span); };
                s.Panel(x, 0, step, 600, u, 0, (i % 2 ? step : -step), 600, dim((side ? i : i + 1) * step), 0,
                        dim((side ? i + 1 : i) * step));
            }
        }
        s.Panel(104, 0, 592, 600, 104, 0, 592, 600);
    }
}
bool MakeLoading(IDirect3DDevice9* d, int shellW, int shellH, bool cornerPanel) {
    if (!d || g_restoreFrame) return false;
    IDirect3DSurface9* bb = nullptr;
    if (FAILED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return false;
    D3DSURFACE_DESC bd{};
    bb->GetDesc(&bd);
    if (bd.Width * 3 <= bd.Height * 4 || bd.Width < 800 || bd.Height < 600 ||
        (cornerPanel && (bd.Width < UINT(shellW) || bd.Height < UINT(shellH))) ||
        (!g_state && FAILED(d->CreateStateBlock(D3DSBT_ALL, &g_state))) || !Snapshot(d, bb, bd)) {
        bb->Release();
        return false;
    }
    IDirect3DSurface9* prev = nullptr;
    if (SUCCEEDED(d->GetRenderTarget(0, &prev)) && SUCCEEDED(g_state->Capture()) && SUCCEEDED(d->BeginScene())) {
        D3DVIEWPORT9 old{}, vp{0, 0, bd.Width, bd.Height, 0, 1};
        d->GetViewport(&old);
        if (SUCCEEDED(d->SetRenderTarget(0, bb))) {
            d->SetViewport(&vp);
            SetCommonStates(d, g_frameTex);
            ClampArt(d);
            int areaW = shellW, areaH = shellH;
            if (!cornerPanel) widescreen::GameArea(d, bd, &areaW, &areaH);
            Book(d, float(bd.Width), float(bd.Height), areaW * .5f, areaH * .5f);
            g_restoreFrame = true;
            d->SetRenderTarget(0, prev);
            static int seen = 0;
            if (seen++ < 12)
                ds2::log().Detail("wide loading: shell %dx%d cornerPanel=%d target %ux%u", shellW, shellH, cornerPanel, bd.Width,
                                  bd.Height);
        }
        d->EndScene();
        d->SetViewport(&old);
        g_state->Apply();
    }
    if (prev) prev->Release();
    bb->Release();
    return g_restoreFrame;
}
