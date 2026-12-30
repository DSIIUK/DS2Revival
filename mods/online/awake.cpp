// The game goes on while its window is not the active one, as long as the player is in the MMO.
//
// A single-player game stops completely when the player goes to another window (mods/performance/background.cpp has the whole story): the main loop then waits
// for a window message. The world of the MMO is a single-player world, so everybody else stood still for the player, their chat did not arrive, nothing was
// saved, and the others saw a figure that did not answer. The engine's own multiplayer games do not stop: the option word of the application object
// (AppModule +0x3c) has the bit 2 there, ALWAYS_MINIMALLY_ACTIVE. Keep() sets the same bit while the player is in the MMO.
//
// The activation handler (0x5ebc6f) pauses the game at a deactivation and wakes it at the next activation, both only without the bit, so the two must see the
// same one. The start of a single-player world takes the bit away (Server::Init), and a player may leave the window just then: so the handler has a hook that
// sets the bit before it looks. While the window is in the background the bit is only set again if the deactivation saw it.
//
// With the bit alone nothing is drawn in the background (the interface pass asks the active counter, +0x64), nothing drawn would be shown (the renderer is told
// to keep its frames to itself, Rapi +0x7c2, at a deactivation), and the game runs at 10 frames per second. Many
// have the game on one screen and something else on the other: in the MMO a window that can be seen is drawn, at about 30. Minimised, or in exclusive fullscreen
// (its device is lost in the background, and the renderer waits for it), nothing is drawn, and the engine's 10 stay.
//
// All places are found by their bytes, once each in Steam v2.3 and in Broken World.
#include "awake.h"
#include "engine.h"

namespace awake {
namespace {

constexpr LONG kMinimallyActive = 2;
constexpr int kOptions = 0x3c, kWindow = 0x5c, kActive = 0x64;   // AppModule
constexpr float kFpsUnseen = 10.0f, kFpsSeen = 40.0f;   // 40 ends as about 30: the game waits with Sleep there, in steps of the system's 15.6 ms

// sub_42b4c4, before the interface pass: cmp [ebx+64h],edi (0); jle <no picture>; mov eax,[..]; cmp [eax+44h],edi; jz +0Ch; cmp [..],edi
constexpr char kDrawPattern[] = "39 7B 64 0F 8E ?? ?? ?? ?? A1 ?? ?? ?? ?? 39 78 44 74 0C 39 3D";
// Rapi's present, 0x509dd0: push esi; mov esi,ecx; mov al,[esi+7C2h]; test al,al; jne <nothing>; push 0; call ..
constexpr char kShowPattern[] = "56 8B F1 8A 86 C2 07 00 00 84 C0 0F 85 ?? ?? ?? ?? 6A 00 E8 ?? ?? ?? ?? 84 C0 0F 84 ?? ?? ?? ?? 57 8B 3D";
constexpr BYTE kShow[8] = {0x8A, 0x86, 0xC2, 0x07, 0x00, 0x00, 0x84, 0xC0};
// AppModule::OnUpdate: active ? [eax+7Ch] : 10.0f
constexpr char kFpsPattern[] = "74 11 8B 85 28 FE FF FF D9 40 7C D9 9D 24 FE FF FF EB 0C D9 05 ?? ?? ?? ?? D9 9D 24 FE FF FF";

void *(__cdecl* g_app)();
bool g_installed, g_want, g_ours, g_held;   // the player is in the MMO; the bit is from here; the last deactivation saw it
bool g_windowed, g_active = true;
volatile LONG g_draw;                    // read by the game's code
float g_fps = kFpsUnseen;
DWORD g_picture, g_none, g_shown, g_lastDrawn;

// The activation handler: push ebp; mov ebp,esp; sub esp,0Ch; mov [ebp-0Ch],ecx; mov ecx,[ebp-0Ch], and after that: (by what follows, since DS2Fixes may have a jump there)
constexpr char kActivatePattern[] = "E8 ?? ?? ?? ?? 0F B6 C0 85 C0 75 05 E9 ?? ?? ?? ?? 0F B6 45 08 85 C0 0F 84";
constexpr BYTE kActivate[12] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0x89, 0x4D, 0xF4, 0x8B, 0x4D, 0xF4};
unsigned(__fastcall* g_activate)(void* app, void*, char active);

volatile LONG* Options(void* app) { return reinterpret_cast<volatile LONG*>(static_cast<BYTE*>(app) + kOptions); }
bool Has(void* app) { return (*Options(app) & kMinimallyActive) != 0; }
void Set(void* app) {
    if (Has(app)) return;                 // the game's own (multiplayer) or that of DS2Fixes: theirs to take away
    InterlockedOr(Options(app), kMinimallyActive);
    g_ours = true;
}

unsigned __fastcall HookActivate(void* app, void* edx, char active) {
    if (active ? g_held : g_want) Set(app);
    if (!active) g_held = Has(app);
    return g_activate(app, edx, active);
}

__declspec(naked) void DrawGate() {
    __asm {
        cmp dword ptr [g_draw], 0
        jne picture
        cmp dword ptr [ebx + 64h], edi
        jg picture
        jmp dword ptr [g_none]
    picture:
        jmp dword ptr [g_picture]
    }
}

__declspec(naked) void ShowGate() {
    __asm {
        mov al, byte ptr [esi + 7C2h]
        cmp dword ptr [g_draw], 0
        je asked
        xor al, al
    asked:
        test al, al
        jmp dword ptr [g_shown]
    }
}

}  // namespace

bool Install() {
    g_app = eng::Export<decltype(g_app)>("?FUBI_GetClassSingleton@AppModule@@CAPAV1@XZ");
    const DWORD draw = ds2::FindUnique(kDrawPattern), fps = ds2::FindUnique(kFpsPattern), activate = ds2::FindUnique(kActivatePattern), show = ds2::FindUnique(kShowPattern);
    if (!g_app || !draw || !fps || !activate || !show) { ds2::log().Write("SKIP mmo: the game stops while its window is not active: its main loop was not found"); return false; }
    float was = 0;
    const DWORD at = fps + 21;
    std::memcpy(&was, *reinterpret_cast<const void* const*>(at), sizeof(was));
    if (was != kFpsUnseen) { ds2::log().Write("SKIP mmo: the game stops while its window is not active: %.1f frames per second in the background", was); return false; }
    BYTE expect[9];
    std::memcpy(expect, reinterpret_cast<const void*>(draw), sizeof(expect));
    g_picture = draw + 9;
    g_none = draw + 9 + *reinterpret_cast<const LONG*>(draw + 5);
    g_shown = show + 3 + sizeof(kShow);
    const float* const mine = &g_fps;
    g_activate = static_cast<decltype(g_activate)>(ds2::DetourOrChain(activate - sizeof(kActivate), kActivate, sizeof(kActivate), reinterpret_cast<void*>(HookActivate), "mmo: the window comes and goes"));
    g_installed = g_activate && ds2::PatchBytes(at, reinterpret_cast<const void*>(at), &mine, sizeof(mine), "mmo: frames per second in the background") &&
                  ds2::JmpReplace(draw, expect, sizeof(expect), reinterpret_cast<void*>(DrawGate), "mmo: the picture in the background") &&
                  ds2::JmpReplace(show + 3, kShow, sizeof(kShow), reinterpret_cast<void*>(ShowGate), "mmo: showing it");
    return g_installed;
}

// In the menus only with a windowed device: in exclusive fullscreen the renderer would have to make its next device while the screen belongs to another program.
void Keep(bool world, bool menus) {
    g_want = world || (menus && g_windowed);
    BYTE* const app = g_installed ? static_cast<BYTE*>(g_app()) : nullptr;
    if (!app) return;
    const bool active = *reinterpret_cast<const LONG*>(app + kActive) > 0;
    if (g_want && (active || g_held)) Set(app);
    else if (!g_want && g_ours && active) {
        InterlockedAnd(Options(app), ~kMinimallyActive);
        g_ours = false;
    }
    g_active = active;
    const bool seen = g_want && !active && g_windowed && !IsIconic(*reinterpret_cast<const HWND*>(app + kWindow));
    static bool wasActive = true;
    if (g_want && wasActive != active) ds2::log().Write("mmo: the window is %s", active ? "active again" : seen ? "not active: the game goes on, still drawn" : "not active: the game goes on without a picture");
    wasActive = active;
    g_fps = seen ? kFpsSeen : kFpsUnseen;
    InterlockedExchange(&g_draw, seen);
}

void Drawn(IDirect3DDevice9* dev) {
    static IDirect3DDevice9* last;
    static int count;
    g_lastDrawn = GetTickCount();
    if (!dev || (dev == last && ++count < 64)) return;
    last = dev;
    count = 0;
    IDirect3DSwapChain9* chain = nullptr;
    D3DPRESENT_PARAMETERS pp = {};
    if (FAILED(dev->GetSwapChain(0, &chain)) || !chain) return;
    if (SUCCEEDED(chain->GetPresentParameters(&pp))) g_windowed = pp.Windowed != FALSE;
    chain->Release();
}

bool Idle() { return g_installed && !g_active && GetTickCount() - g_lastDrawn > 250; }

}  // namespace awake
