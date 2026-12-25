// Pixel shader for HudRender=native: "sharp bilinear" sampling of the game's interface textures. The game draws its interface with
// point-sampled textures, one texel per layout pixel; enlarged by the HUD scale S (1.5 at 1080p) a point filter gives uneven blocks of one
// and two screen pixels. Here the texture coordinate is snapped to the texel grid so that a texel stays flat across the screen and only
// the S-th of a texel next to every texel edge (one screen pixel) is blended: bilinear hardware filtering is asked for a coordinate that
// is nearest-neighbour except in that narrow band. The fixed-function stage the game sets up for these draws (texture * vertex colour, or
// the texture alone) is reproduced here: pixel shaders replace it.
// Our own code. Compiled by build_shaders.py into ui_shaders.h (ps_2_0).
// c0 = (texture width, texture height, 1 / width, 1 / height); c1 = (sx, sy, 1 = texture only / 0 = texture * colour, 0);
// c2 = (0.5 - 0.5 / sx, 0.5 - 0.5 / sy, 0, 0): the half width of the flat middle of a texel (the rest, 1 / (2 S) at each edge, is blended).

sampler2D g_tex : register(s0);
float4 g_size : register(c0);
float4 g_sharp : register(c1);
float4 g_flat : register(c2);

float4 UiPS(float4 col : COLOR0, float2 uv : TEXCOORD0) : COLOR0 {
    float2 p = uv * g_size.xy;
    float2 i = floor(p);
    float2 cd = p - i - 0.5;
    float2 f = (cd - clamp(cd, -g_flat.xy, g_flat.xy)) * g_sharp.xy + 0.5;
    float4 t = tex2D(g_tex, (i + f) * g_size.zw);
    return lerp(t * col, t, g_sharp.z);
}
