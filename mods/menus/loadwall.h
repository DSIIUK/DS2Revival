// The sides of the loading screen: the game's own wall, continued. Included in menuwings.h.
// The picture behind "Preparing World" and the multiplayer loading panel is nine tiles of 256 x 256 (b_gui_fe_mn_prepworld-back-01 to -09, at 14,1 of the 800 x 600
// screen): a wall of bays that repeat every 640 pixels, exactly and unmirrored; the next bay's arch begins at both edges before the picture fades to black. So nothing
// is painted: the bay (columns 56 to 695) is drawn again beside the picture, as often as the screen needs it, from the tiles the player's game has.
constexpr float kBay = 640, kBayFrom = 56, kTileX = 14, kTileY = 1;
// The picture is lit from its middle. Percent by which the wall must be drawn to have the light of the picture's edge (column 64 / 704) in every row instead:
// rows 0, 32 .. 608, columns 32, 64 .. 736. Measured from the tiles (local mean, 30 x 22 pixels), mean of both sides.
constexpr BYTE kWallLight[20][23] = {
    {185, 113, 85, 71, 62, 54, 50, 47, 45, 44, 44, 43, 42, 41, 42, 42, 44, 49, 55, 61, 69, 90, 153},
    {181, 112, 87, 73, 63, 56, 52, 50, 50, 49, 46, 43, 44, 46, 45, 45, 47, 51, 56, 62, 72, 90, 147},
    {176, 111, 89, 75, 66, 59, 56, 55, 54, 51, 48, 46, 47, 49, 50, 50, 51, 53, 57, 63, 73, 91, 145},
    {174, 110, 90, 78, 69, 63, 61, 60, 57, 54, 53, 53, 53, 52, 54, 56, 55, 56, 60, 67, 75, 91, 145},
    {173, 110, 91, 80, 72, 67, 64, 61, 59, 57, 59, 61, 58, 56, 56, 56, 57, 59, 63, 69, 76, 92, 144},
    {172, 110, 90, 79, 72, 67, 64, 60, 58, 55, 54, 55, 54, 54, 55, 56, 58, 59, 62, 67, 76, 92, 143},
    {170, 109, 89, 78, 72, 68, 65, 61, 58, 55, 53, 52, 52, 53, 55, 56, 59, 61, 62, 66, 75, 92, 143},
    {170, 109, 88, 80, 76, 72, 65, 59, 56, 55, 53, 52, 51, 52, 53, 55, 60, 66, 66, 69, 76, 92, 142},
    {171, 109, 91, 86, 83, 78, 71, 65, 62, 58, 55, 52, 52, 54, 58, 61, 65, 70, 74, 78, 81, 93, 140},
    {172, 109, 93, 88, 83, 76, 68, 64, 61, 57, 53, 51, 50, 53, 56, 58, 62, 67, 73, 79, 83, 93, 140},
    {172, 109, 91, 84, 77, 70, 62, 57, 55, 52, 50, 48, 48, 49, 50, 52, 56, 62, 68, 75, 81, 93, 141},
    {171, 109, 90, 80, 71, 63, 57, 53, 50, 48, 46, 46, 45, 45, 46, 49, 53, 58, 63, 70, 78, 92, 142},
    {169, 109, 87, 76, 67, 60, 56, 53, 49, 46, 45, 44, 43, 43, 46, 49, 52, 55, 59, 66, 75, 92, 142},
    {170, 109, 86, 74, 67, 61, 56, 53, 51, 48, 46, 44, 44, 45, 48, 49, 51, 54, 59, 65, 74, 92, 142},
    {171, 109, 86, 73, 65, 59, 53, 49, 48, 47, 45, 43, 43, 44, 46, 46, 48, 52, 58, 66, 75, 92, 142},
    {172, 109, 86, 76, 70, 62, 54, 49, 47, 47, 46, 45, 45, 45, 46, 47, 49, 55, 62, 68, 75, 92, 140},
    {174, 110, 86, 75, 69, 62, 56, 52, 48, 45, 45, 44, 44, 45, 47, 49, 52, 55, 59, 64, 73, 92, 141},
    {179, 111, 84, 72, 65, 59, 54, 51, 46, 43, 43, 43, 42, 42, 45, 48, 49, 51, 54, 61, 71, 91, 141},
    {185, 111, 82, 71, 64, 57, 51, 48, 45, 44, 43, 42, 40, 41, 42, 44, 46, 49, 54, 62, 73, 91, 139},
    {189, 112, 82, 71, 63, 55, 48, 45, 43, 42, 41, 40, 38, 38, 40, 42, 43, 47, 53, 62, 73, 91, 139}
};
float WallLight(float u, int row) {
    const float c = std::min(21.999f, std::max(0.f, u / 32 - 1));
    const int i = int(c);
    return (kWallLight[row][i] * (i + 1 - c) + kWallLight[row][i + 1] * (c - i)) * .01f;
}
struct LoadWall {
    IDirect3DTexture9* texture = nullptr;
    bool tried = false;
    void Release() {
        if (texture) texture->Release();
        texture = nullptr;
        tried = false;
    }
    // The nine tiles' blocks side by side in one compressed texture, so that no tile border shows.
    IDirect3DTexture9* Get(IDirect3DDevice9* d) {
        if (tried) return texture;
        tried = true;
        std::vector<BYTE> tile[9];
        DWORD edge = 0, code = 0;
        bool ok = true;
        for (int i = 0; i < 9 && ok; ++i) {
            char path[96];
            sprintf_s(path, "art/bitmaps/gui/front_end/main/b_gui_fe_mn_prepworld-back-%02d.dds", i + 1);
            ok = ds2::ReadGameFile(path, &tile[i]) && tile[i].size() > 128 && !memcmp(tile[i].data(), "DDS ", 4);
            if (!ok) break;
            const DWORD* head = reinterpret_cast<const DWORD*>(tile[i].data());
            if (!i) edge = head[4], code = head[21];
            const DWORD block = code == D3DFMT_DXT1 ? 8 : 16;
            ok = head[3] == edge && head[4] == edge && head[21] == code && edge >= 64 && edge <= 1024 && !(edge & (edge - 1)) &&
                 (code == D3DFMT_DXT1 || code == D3DFMT_DXT3 || code == D3DFMT_DXT5) && tile[i].size() >= 128 + (edge / 4) * (edge / 4) * block;
        }
        IDirect3DTexture9* src = nullptr;
        if (ok && SUCCEEDED(d->CreateTexture(edge * 4, edge * 4, 1, 0, D3DFORMAT(code), D3DPOOL_SYSTEMMEM, &src, nullptr))) {
            D3DLOCKED_RECT lr{};
            if (SUCCEEDED(src->LockRect(0, &lr, nullptr, 0))) {
                const DWORD rows = edge / 4, line = rows * (code == D3DFMT_DXT1 ? 8 : 16);
                memset(lr.pBits, 0, size_t(lr.Pitch) * edge);
                for (DWORD i = 0; i < 9; ++i)
                    for (DWORD r = 0; r < rows; ++r)
                        memcpy(static_cast<BYTE*>(lr.pBits) + (i / 3 * rows + r) * lr.Pitch + i % 3 * line, tile[i].data() + 128 + r * line, line);
                src->UnlockRect(0);
                if (SUCCEEDED(d->CreateTexture(edge * 4, edge * 4, 1, 0, D3DFORMAT(code), D3DPOOL_DEFAULT, &texture, nullptr)) && FAILED(d->UpdateTexture(src, texture))) {
                    texture->Release();
                    texture = nullptr;
                }
            }
            src->Release();
        }
        ds2::log().Write("loading screen: %s", texture ? "the sides are the game's own wall" : "the wall's tiles were not read (another format or size?): the sides are the picture's own border");
        return texture;
    }
};
LoadWall g_wall;
// How the wall's light goes on falling beyond the picture's edges (columns 64 and 704), as it does towards them: to 22% over about this many units.
constexpr float kWallFall = 330, kDragonFall = 560;   // (with the dragons slower: a wide screen shows them whole)
float SideLight(float x, float fall) {
    const float far_ = std::max(0.f, std::max(64 - x, x - 704));
    return .22f + .78f * std::exp(-far_ / fall);
}
// Both sides of the picture, up to `reach` units beside the 800 units of the screen.
void DrawWall(const Surface& a, IDirect3DTexture9* wall, float reach, float fall) {
    a.dev->SetTexture(0, wall);
    a.dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE2X);
    const auto bay = [&](int k) {
        for (float u = kBayFrom; u < kBayFrom + kBay;) {
            const float next = std::min(kBayFrom + kBay, 32 * (std::floor(u / 32) + 1));
            const float x[2] = {u + k * kBay, next + k * kBay}, uv[2] = {u, next};
            u = next;
            if (x[1] + kTileX < -reach || x[0] + kTileX > 800 + reach) continue;
            Vtx q[40];
            for (int side = 0; side < 2; ++side) {
                const float light = SideLight(x[side], fall);
                for (int row = 0; row < 20; ++row)
                    q[row * 2 + side] = {a.ox + (x[side] + kTileX) * a.sx - .5f, a.oy + (row * 32 + kTileY) * a.sy - .5f, 0, 1, Grey(.5f * light * WallLight(uv[side], row)),
                                         uv[side] / 1024, row / 32.f};
            }
            a.dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 38, q, sizeof(Vtx));
        }
    };
    for (int k = 0; kBayFrom + (k + 1) * kBay + kTileX > -reach; --k) bay(k);
    for (int k = 1; kBayFrom + k * kBay + kTileX < 800 + reach; ++k) bay(k);
    a.dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
}
// The optional HD pack's dragons (Mods\DS2Revival-HD\art\revival\menus\dragons.bmp): one relief, laid over the player's own wall on both sides, mirrored, so that
// they face the picture. 1000 x 1200 pixels with premultiplied alpha, two to a unit: columns -420 to 80 of the tiles, all 600 rows. The painting is brighter than the
// wall is (its numbers are 2.125 times the picture's), so that the dark tones keep their steps.
constexpr wchar_t kDragonArt[] = L"Mods\\DS2Revival-HD\\art\\revival\\menus\\dragons.bmp";
constexpr int kDragonW = 1000, kDragonH = 1200;
constexpr float kDragonFrom = -420, kDragonLight = .4706f;
ArtFile g_dragons;
bool g_dragonsOn = false;   // [Display] LoadingDragons, or HdFeatures for all of them
void DrawDragons(const Surface& a, IDirect3DTexture9* relief) {
    a.dev->SetTexture(0, relief);
    a.dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    a.dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    a.dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    a.dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    a.dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    a.dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    a.dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    constexpr int kSteps = 25;
    const float y0 = a.oy + kTileY * a.sy - .5f, y1 = y0 + kDragonH * .5f * a.sy;
    for (int side = 0; side < 2; ++side) {
        Vtx q[(kSteps + 1) * 2];
        for (int i = 0; i <= kSteps; ++i) {
            const float u = float(i) / kSteps, col = kDragonFrom + u * kDragonW * .5f, x = side ? 768 - col : col;
            const DWORD c = Grey(kDragonLight * SideLight(col, kDragonFall));
            const float sx = a.ox + (x + kTileX) * a.sx - .5f;
            q[i * 2] = {sx, y0, 0, 1, c, u, 0};
            q[i * 2 + 1] = {sx, y1, 0, 1, c, u, 1};
        }
        a.dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, kSteps * 2, q, sizeof(Vtx));
    }
    a.dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    a.dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
}
