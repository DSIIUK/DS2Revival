// Broken World: characters without a shadow, or with a part of one ([Graphics] FixMissingShadows), DS2Graphics. docs/roadmap/bug-fixes.md, R78.
//
// A character's silhouette is drawn part by part (body, head, weapon ...) with each part's own texture, and every pixel whose alpha is 100 of
// 255 or less is thrown away, so that hair and torn cloth keep their holes. Broken World's shiny armour has a second picture on top, the
// mirrored surroundings, and its own alpha only says how strongly that shows. So Broken World takes the alpha from the second picture for the
// whole silhouette (texture stage 1, 0x514110 called from the function around 0x555b22) and locks the stages until it is finished. All other
// parts have no second picture. What a graphics card reads from an empty stage is up to its driver: with 255 the shadow is there, AMD's
// current driver gives 0 and the part is missing. Dungeon Siege II leaves stage 1 off, its shadows are complete.
//
// The draw call that ends the loop over a part's materials (0x5547ce) is wrapped: for a texture with one layer stage 1 is off while the part
// is drawn, as in Dungeon Siege II. The game's own record of the stages is left as it is.
#include "../common/patch.h"
#include <d3d9.h>
#include <cstring>

namespace {

// Rapi::DrawBufferedIndexedPrimitive: primitive type, first vertex, vertices, the indices and their number.
using Draw_t = void(__thiscall*)(BYTE*, int, UINT, UINT, const void*, UINT);
Draw_t g_draw;

constexpr DWORD kDevice = 0x6C0, kTexture0 = 0x878, kStage1 = 0x8C8 + 0x34, kAlphaTest = 0xA68;   // the game's renderer (Rapi)
constexpr DWORD kTechnique = 0x1C, kDescription = 0x28;   // its texture (RapiTexture); the description begins with the number of layers

template <class T>
T At(const BYTE* p, DWORD offset) { return *reinterpret_cast<const T*>(p + offset); }

// The shader "specular1" uses the alpha for the shine; the surface is solid.
bool AlphaIsShine(const BYTE* texture) {
    const BYTE* technique = At<const BYTE*>(texture, kTechnique);
    const char* name = technique ? At<const char*>(technique, 0) : nullptr;
    return name && !_stricmp(name, "specular1");
}

void __fastcall DrawSilhouettePart(BYTE* renderer, void*, int type, UINT first, UINT vertices, const void* indices, UINT count) {
    const BYTE* texture = At<const BYTE*>(renderer, kTexture0);
    const BYTE* description = texture ? At<const BYTE*>(texture, kDescription) : nullptr;
    const DWORD colorOp = At<DWORD>(renderer, kStage1);
    const bool stageOff = description && At<int>(description, 0) < 2 && colorOp != D3DTOP_DISABLE;
    const bool testOff = stageOff && At<bool>(renderer, kAlphaTest) && AlphaIsShine(texture);
    IDirect3DDevice9* dev = At<IDirect3DDevice9*>(renderer, kDevice);
    if (stageOff) dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);   // (ends the alpha of this stage, too)
    if (testOff) dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    g_draw(renderer, type, first, vertices, indices, count);
    if (testOff) dev->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
    if (stageOff) dev->SetTextureStageState(1, D3DTSS_COLOROP, colorOp);
}

}  // namespace

namespace gfx::tweaks {

void InstallMissingShadows() {   // Broken World only (graphics.cpp)
    // "push edx; mov edx,[eax+0x4c]; mov eax,[eax+0x50]; push ecx; ... add edx,edi; push edx; push 4; call"
    const DWORD at = ds2::FindUnique("52 8B 50 4C 8B 40 50 51 8B 0C B2 8B 14 99 8B 0C B0 52 8B 14 99 8B 4D 08 03 D7 52 6A 04 E8");
    if (!at) {
        ds2::log().Write("SKIP graphics: FixMissingShadows - the silhouette code was not found");
        return;
    }
    const DWORD site = at + 29, target = site + 5 + *reinterpret_cast<const LONG*>(site + 1);
    g_draw = reinterpret_cast<Draw_t>(target);
    ds2::RedirectCall(site, target, reinterpret_cast<DWORD>(DrawSilhouettePart), "graphics: every character part in its shadow (FixMissingShadows)");
}

}  // namespace gfx::tweaks
