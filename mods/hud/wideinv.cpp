// Full-size inventory panels for 4 to 6 heroes on a wide interface (DS2Widescreen, [Display] WideInventories=1).
//
// "Inventory: Open All" (V, the multi_inventory binding) opens one panel per hero. The game picks the layout from the config
// block ui:config:multi_inventories:multi_inventories: it walks arrangement_1, arrangement_2, ... until a block's max_members
// is at least the number of heroes, then reads that block's scale and member_N_x / member_N_y. A scale other than 1 selects the
// interface "mini_inventories" (104 pixel wide compact panels, items drawn at the scale) instead of "multi_inventories" (the
// 169x512 panels of one to three heroes). The stock data gives arrangement_1 scale 1 up to 3 heroes and arrangement_2 /
// arrangement_3 scale 0.6 up to 5 / 6 heroes, positions for a ~800 pixel wide layout. The interface multi_inventories has the
// groups multi_1 .. multi_6, and the function moves each group with the member positions, so six full-size panels only need
// positions, not new art. On a layout wide enough for them (HudScale 2 at 3440x1440 is 1720x720; 1080p at 1.5 is 1280x720) the
// compact view is not needed.
//
// The patch redirects three call sites in the open-all function (Steam v2.3 0x4ab618, Broken World 0x4b5805: found by their
// bytes, see Install), the reads of "scale", "member_N_x" and "member_N_y":
//  - scale: the game's value is read first. When it is not 1 (a compact arrangement), the layout is wide enough and the hero
//    count is 4..6, 1.0 is returned instead, so the game picks multi_inventories and sets the grids to scale 1 - exactly what it
//    does for one to three heroes (items on the cursor, grid hit tests and the panel art are those of the stock full-size view;
//    nothing is rescaled by this plugin). The hero count is the function's local at [ebp-8] (the count that the arrangement
//    loop compared with max_members; the member loop later reuses the slot as its counter, after this read).
//  - member_N_x / member_N_y (only while the scale read above switched to full size): the grid's top-left corner of member N,
//    spread evenly over the layout width and centred (x), at the stock row of arrangement_1 (y).
// Anything else (1 to 3 heroes, a layout too narrow, WideInventories=0, an unknown exe) is the game's own behaviour.
#include "../common/livefeature.h"
#include <intrin.h>
#include <cmath>
#include <cstring>
#include <cstdio>

namespace {

using GetFloat_t = float(__fastcall*)(void* block, void* edx, const char* key, float def);
using GetInt_t = int(__fastcall*)(void* block, void* edx, const char* key, int def);

GetFloat_t g_getFloat = nullptr;
GetInt_t g_getInt = nullptr;
DWORD g_scaleSite = 0;        // the call to the float read of "scale"
DWORD g_shellPtrAddr = 0;     // address of the pointer to the UI shell (+0x78 width, +0x7c height of the interface layout)

bool g_wide = false;          // the current open-all uses the full-size layout
int g_count = 0, g_w = 0, g_h = 0, g_pitch = 0, g_left = 0;

// multi_inventories panel geometry (interfaces/backend/multi_inventories: window_cover_N 191,16 - 360,528; window_grid_space_N
// starts at 194,108). The game places a member by the top-left corner of the item grid, which is the grid space window.
constexpr int kPanelW = 169, kPanelH = 512;
constexpr int kGridInsetX = 3;                  // window_grid_space left - panel left
constexpr int kTopY = 93;                       // arrangement_1 member_N_y: the panel's top edge is then at y = 1
constexpr int kPanelBottom = kTopY - 92 + kPanelH;   // 513: the panel's bottom edge (grid space top is 92 below the panel top); it must fit in the layout height
constexpr int kMinGap = 8, kMaxPitch = kPanelW + 60;
constexpr int kLeftEdge = 212;                  // arrangement_1's first panel (member_1_x 215 - 3): right of the HUD's party list
constexpr int kRightMargin = 8;

int ShellInt(int off) {
    const BYTE* shell = g_shellPtrAddr ? *reinterpret_cast<const BYTE* const*>(g_shellPtrAddr) : nullptr;
    return shell ? *reinterpret_cast<const int*>(shell + off) : 0;
}

float __fastcall HookScale(void* block, void* edx, const char* key, float def) {
    float scale = g_getFloat(block, edx, key, def);
    g_wide = false;
    DWORD* ra = static_cast<DWORD*>(_AddressOfReturnAddress());
    if (ra[0] != g_scaleSite + 5) return scale;          // not the call we patched
    if (std::fabs(scale - 1.0f) < 0.0001f) return scale; // already the full-size view
    // ra[-1] is OUR saved ebp, i.e. the patched function's frame pointer. That holds only while this wrapper keeps a standard
    // frame (push ebp; mov ebp,esp): mods/build.py compiles with /Oy- for exactly that (CFLAGS); do not drop it. The hero count
    // is then the local at [ebp-8]; a value outside 1..8 means the assumption is broken, so the game's own layout stays.
    const BYTE* callerEbp = reinterpret_cast<const BYTE*>(ra[-1]);
    int n = *reinterpret_cast<const int*>(callerEbp - 8);
    if (n < 1 || n > 8) {
        static bool logged = false;
        if (!logged) {
            logged = true;
            ds2::log().Write("wideinv: hero count %d read from the open-all frame is outside 1..8 (frame layout changed? built without /Oy-?): the game's own layout is kept", n);
        }
        return scale;
    }
    int w = ShellInt(0x78), h = ShellInt(0x7c);
    if (n < 4 || n > 6 || w <= 0 || h < kPanelBottom) return scale;
    // the party list of the HUD fills the left kLeftEdge pixels (the stock panels start right of it); the panels use the rest
    const int avail = (w - kRightMargin) - kLeftEdge;
    int pitch = (avail - kPanelW) / (n - 1);             // the panels spread over the whole area...
    if (pitch > kMaxPitch) pitch = kMaxPitch;            // ...but not further apart than this
    if (pitch < kPanelW + kMinGap) return scale;         // does not fit: keep the compact view
    g_count = n; g_w = w; g_h = h; g_pitch = pitch;
    g_left = kLeftEdge + (avail - ((n - 1) * pitch + kPanelW)) / 2;   // centred in the area
    g_wide = true;
    ds2::log().Detail("wideinv: %d heroes on a %dx%d layout (the game's scale %.2f): full-size panels, pitch %d, first panel at x=%d", n, w, h, scale, pitch, g_left);
    return 1.0f;
}

int MemberIndex(const char* key) {
    if (!key || std::strncmp(key, "member_", 7) != 0) return 0;
    int k = 0;
    for (const char* p = key + 7; *p >= '0' && *p <= '9'; ++p) k = k * 10 + (*p - '0');
    return k;
}

int __fastcall HookMemberX(void* block, void* edx, const char* key, int def) {
    int v = g_getInt(block, edx, key, def);
    int k = MemberIndex(key);
    if (g_wide && k >= 1 && k <= g_count) return g_left + (k - 1) * g_pitch + kGridInsetX;
    return v;
}

int __fastcall HookMemberY(void* block, void* edx, const char* key, int def) {
    int v = g_getInt(block, edx, key, def);
    int k = MemberIndex(key);
    if (g_wide && k >= 1 && k <= g_count) return kTopY;
    return v;
}

}  // namespace

namespace widescreen::wideinv {

namespace {

bool g_complete = false;

void Patch() {
    DWORD scale = ds2::FindUnique("51 D9 EE D9 1C 24 8D 4D B4 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? D9 5D E4 68 ?? ?? ?? ?? 8D 4D FC E8");
    DWORD mx = ds2::FindUnique("FF 75 F8 8D 45 D8 68 ?? ?? ?? ?? 50 E8 ?? ?? ?? ?? 8B 00 83 C4 0C 53 50 8D 4D B4 E8 ?? ?? ?? ?? 8D 4D D8 89 45 E0");
    DWORD my = ds2::FindUnique("FF 75 F8 8D 45 D4 68 ?? ?? ?? ?? 50 E8 ?? ?? ?? ?? 8B 00 83 C4 0C 53 50 8D 4D B4 E8 ?? ?? ?? ?? 8D 4D D4 89 45 E8");
    DWORD shell = ds2::FindUnique("8B 0D ?? ?? ?? ?? 83 C4 0C 68 ?? ?? ?? ?? 53 FF 30 E8 ?? ?? ?? ?? 8D 4D E0 E8 ?? ?? ?? ?? FF 75 08 8D 45 E8 57 50 E8");
    if (!scale || !mx || !my || !shell) {
        ds2::log().Write("SKIP wideinv: the open-all inventory function was not found (scale %08X, x %08X, y %08X, shell %08X)", scale, mx, my, shell);
        return;
    }
    auto target = [](DWORD site) { return site + 5 + *reinterpret_cast<const LONG*>(site + 1); };
    DWORD scaleCall = scale + 14, xCall = mx + 27, yCall = my + 27;
    DWORD floatFn = target(scaleCall), intFn = target(xCall);
    if (target(yCall) != intFn) {
        ds2::log().Write("SKIP wideinv: x and y reads go to different functions");
        return;
    }
    g_getFloat = reinterpret_cast<GetFloat_t>(floatFn);
    g_getInt = reinterpret_cast<GetInt_t>(intFn);
    g_scaleSite = scaleCall;
    g_shellPtrAddr = *reinterpret_cast<const DWORD*>(shell + 2);
    bool ok = ds2::RedirectCall(scaleCall, floatFn, reinterpret_cast<DWORD>(&HookScale), "wideinv: open-all inventory scale (full-size panels for 4-6 heroes)");
    ok = ds2::RedirectCall(xCall, intFn, reinterpret_cast<DWORD>(&HookMemberX), "wideinv: open-all inventory member x") && ok;
    ok = ds2::RedirectCall(yCall, intFn, reinterpret_cast<DWORD>(&HookMemberY), "wideinv: open-all inventory member y") && ok;
    g_complete = ok;
}

// Switched while the game runs: read at every open of the inventories, so it shows at the next V.
ds2::LiveFeature g_feature("Display", "WideInventories", Patch);

}  // namespace

void Install(const ds2::Ini& ini) { g_feature.Start(ini.Bool("Display", "WideInventories", true)); }
bool Complete() { return g_complete; }

}  // namespace widescreen::wideinv
