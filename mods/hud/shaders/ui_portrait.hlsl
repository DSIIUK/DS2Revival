// The game samples the top-left corner of the packed icon. Our entire
// 256-square surface belongs to this face, in both camera layouts.
sampler2D face : register(s0);
float4 bounds : register(c0);
float4 mode : register(c1);
float4 UiPortrait(float4 col : COLOR0, float2 uv : TEXCOORD0) : COLOR0 {
    float4 t = tex2D(face, saturate((uv - bounds.xy) * bounds.zw));
    return lerp(t * col, t, mode.x);
}
