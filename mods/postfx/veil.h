// Contact shadows are not drawn over smoke, spells and names (docs/roadmap/bug-fixes.md, R58). Included by post.cpp (inside its namespace).
//
// The occlusion is made from the depth and multiplied into the finished picture. Smoke writes no depth: the corner behind it was darkened on top of
// the smoke. The game draws effects between walls, floors and roofs, all from far to near (siege::SiegeWalker::RenderScene, Steam 0x6da860), so there
// is no moment in the frame at which every surface is drawn and no effect yet. Instead the target of the world gets an alpha channel, and from the
// first effect of a frame on it says how much of the surface can still be seen in a pixel:
//   an effect or a name that covers (DESTBLEND = INVSRCALPHA)   alpha *= 1 - its own alpha
//   a surface drawn over it (a roof, a fence)                   alpha = alpha * (1 - its own alpha) + its own alpha
//   light that is added (DESTBLEND = ONE)                       unchanged
// ApplyPS weakens the shadow by it. Blending of the colours is not touched (D3DRS_SEPARATEALPHABLENDENABLE). The game and its effect files never set
// the four states used here. Up to the first effect alpha stays 1, as the target without the channel reads: glow.fx and heatshimmer.fx blend with it.
// The back buffer has no alpha. Without multisampling (AntiAliasing=off, smaa) the world therefore goes into a target of ours too (g_plain).

constexpr DWORD kRgb = D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE;

void VeilSet(IDirect3DDevice9* dev, D3DRENDERSTATETYPE state, DWORD value) {
    DWORD now = 0;
    dev->GetRenderState(state, &now);
    if (now != value) dev->SetRenderState(state, value);
}

// The world's target was bound or left (`bound`): elsewhere (shadows, reflections) the game writes alpha as ever.
void VeilTarget(IDirect3DDevice9* dev, bool bound) {
    if (!g_veil.target) return;
    VeilSet(dev, D3DRS_COLORWRITEENABLE, bound && !g_veil.on ? kRgb : 0xF);
    if (!bound) VeilSet(dev, D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
}

// The world begins: alpha 1 in the whole target (the game may clear only a part of it, or not the colours).
void VeilStart(IDirect3DDevice9* dev) {
    if (!g_veil.target) return;
    D3DVIEWPORT9 vp{};
    D3DSURFACE_DESC d{};
    g_internal = true;   // (with ssaa4 the game's viewport is half the real one: read and put back the real one)
    dev->GetViewport(&vp);
    g_ms.rt->GetDesc(&d);
    const D3DVIEWPORT9 all = {0, 0, d.Width, d.Height, 0.0f, 1.0f};
    dev->SetViewport(&all);
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
    dev->SetViewport(&vp);
    g_internal = false;
    VeilTarget(dev, true);
}

void VeilDraw(IDirect3DDevice9* dev) {
    if (!g_veil.target || !(g_veil.on || g_inEffect) || g_internal || !g_rtMs || g_phase != Phase::World || dev != g_worldDev) return;
    g_veil.on = true;
    ++g_veil.draws;
    DWORD blend = 0, dest = 0, source = 0;
    dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    dev->GetRenderState(D3DRS_DESTBLEND, &dest);
    VeilSet(dev, D3DRS_COLORWRITEENABLE, blend ? 0xF : kRgb);
    if (!blend) return;
    // Some effects name the target's alpha (WorldEffectsMgr::SetEffectDestBlend, PB_DESTALPHA). A target without the channel reads as 1.
    if (dest == D3DBLEND_DESTALPHA || dest == D3DBLEND_INVDESTALPHA)
        dev->SetRenderState(D3DRS_DESTBLEND, dest == D3DBLEND_DESTALPHA ? D3DBLEND_ONE : D3DBLEND_ZERO);
    dev->GetRenderState(D3DRS_SRCBLEND, &source);
    if (source == D3DBLEND_DESTALPHA || source == D3DBLEND_INVDESTALPHA)
        dev->SetRenderState(D3DRS_SRCBLEND, source == D3DBLEND_DESTALPHA ? D3DBLEND_ONE : D3DBLEND_ZERO);
    VeilSet(dev, D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
    VeilSet(dev, D3DRS_SRCBLENDALPHA, dest == D3DBLEND_INVSRCALPHA && !g_inEffect ? D3DBLEND_ONE : D3DBLEND_ZERO);
    VeilSet(dev, D3DRS_DESTBLENDALPHA, dest == D3DBLEND_INVSRCALPHA ? D3DBLEND_INVSRCALPHA : D3DBLEND_ONE);
}

// Can the pictures be copied between the formats with and without alpha?
bool VeilFormats(IDirect3DDevice9* dev) {
    IDirect3D9* d3d = nullptr;
    D3DDEVICE_CREATION_PARAMETERS cp{};
    if (!CanDrawTo(dev, D3DFMT_A8R8G8B8) || FAILED(dev->GetDirect3D(&d3d)) || !d3d) return false;
    const bool ok = SUCCEEDED(dev->GetCreationParameters(&cp)) &&
                    SUCCEEDED(d3d->CheckDeviceFormatConversion(cp.AdapterOrdinal, cp.DeviceType, D3DFMT_A8R8G8B8, D3DFMT_X8R8G8B8)) &&
                    SUCCEEDED(d3d->CheckDeviceFormatConversion(cp.AdapterOrdinal, cp.DeviceType, D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8));
    d3d->Release();
    return ok;
}

// The two places in RenderScene that call an effect (`push ecx; call [esi+10h]; add esp, 4` and the same with eax and edi).
void* g_effectBack[2];
__declspec(naked) void EffectFar() {
    __asm {
        push ecx
        mov byte ptr [g_inEffect], 1
        call dword ptr [esi + 0x10]
        add esp, 4
        mov byte ptr [g_inEffect], 0
        jmp dword ptr [g_effectBack]
    }
}
__declspec(naked) void EffectNear() {
    __asm {
        push eax
        mov byte ptr [g_inEffect], 1
        call dword ptr [edi + 0x10]
        add esp, 4
        mov byte ptr [g_inEffect], 0
        jmp dword ptr [g_effectBack + 4]
    }
}

using WorldDraw_t = void(__thiscall*)(void*, float);
WorldDraw_t g_worldDraw = nullptr;
void __fastcall HookWorldDraw(void* world, void*, float seconds) {
    g_inEffect = true;   // effects, lines, rain, names: until the world is finished (WorldDone)
    g_worldDraw(world, seconds);
}

void InstallVeil() {
    static bool done = false;
    if (done) return;
    done = true;
    const DWORD a = ds2::FindUnique("8D 4E 04 DD D8 51 FF 56 10 83 C4 04 83 C6 14"), b = ds2::FindUnique("8D 47 04 50 FF 57 10 83 C4 04 83 C7 14");
    // MohawkGame::UpdateFrame: RenderVisibleNodes(); World::Draw(deltaTime)
    const DWORD c = ds2::FindUnique("8B 48 34 E8 ?? ?? ?? ?? D9 45 08 51 8B 0D ?? ?? ?? ?? D9 1C 24 E8 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 83 C1 44");
    if (!a || !b || !c) {
        ds2::log().Write("SKIP post: contact shadows under effects: the places in the game's code were not found (%08lX %08lX %08lX)", a, b, c);
        g_veilWanted = false;
        return;
    }
    static const BYTE kFar[] = {0x51, 0xFF, 0x56, 0x10, 0x83, 0xC4, 0x04}, kNear[] = {0x50, 0xFF, 0x57, 0x10, 0x83, 0xC4, 0x04};
    g_effectBack[0] = reinterpret_cast<void*>(a + 5 + sizeof(kFar));
    g_effectBack[1] = reinterpret_cast<void*>(b + 3 + sizeof(kNear));
    const DWORD call = c + 21;
    LONG rel;
    std::memcpy(&rel, reinterpret_cast<const void*>(call + 1), 4);
    const DWORD draw = call + 5 + rel;
    g_worldDraw = reinterpret_cast<WorldDraw_t>(draw);
    ds2::JmpReplace(a + 5, kFar, sizeof(kFar), reinterpret_cast<void*>(EffectFar), "post: an effect is drawn (among the surfaces)");
    ds2::JmpReplace(b + 3, kNear, sizeof(kNear), reinterpret_cast<void*>(EffectNear), "post: an effect is drawn (the nearest ones)");
    ds2::RedirectCall(call, draw, reinterpret_cast<DWORD>(HookWorldDraw), "post: effects behind the world pass");
}
