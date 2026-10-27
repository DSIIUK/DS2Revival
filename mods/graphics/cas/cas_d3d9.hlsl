// Contrast-adaptive sharpening for DS2Widescreen (post.cpp), Direct3D 9 shader model 3.0. Our own code, after
// the algorithm of AMD FidelityFX CAS (MIT; see tools/third_party/THIRD-PARTY-NOTICES.txt): a 3x3 neighbourhood
// sets how much headroom each channel has before it would clip, and the cross of four neighbours is subtracted
// with a weight that shrinks where the local contrast is already high - flat areas sharpen, edges do not ring.
// Runs on the finished 3D world (after SMAA, before the interface). Compiled offline by cas/build_shaders.py (fxc)
// into cas_shaders.h.
float4 rtMetrics : register(c0);   // 1/w, 1/h, w, h
float4 params : register(c1);      // x: peak weight, -1 / lerp(8, 5, sharpness)

sampler2D colorTex : register(s0);   // point sampled

void FullscreenVS(inout float4 position : POSITION, inout float2 texcoord : TEXCOORD0) {
    position.xy += float2(-rtMetrics.x, rtMetrics.y);   // D3D9 half-pixel offset
}

float3 At(float2 uv, float dx, float dy) { return tex2Dlod(colorTex, float4(uv + float2(dx, dy) * rtMetrics.xy, 0, 0)).rgb; }

float4 SharpenPS(float2 uv : TEXCOORD0) : COLOR {
    // a b c
    // d e f
    // g h i
    float3 a = At(uv, -1, -1), b = At(uv, 0, -1), c = At(uv, 1, -1);
    float3 d = At(uv, -1, 0), e = At(uv, 0, 0), f = At(uv, 1, 0);
    float3 g = At(uv, -1, 1), h = At(uv, 0, 1), i = At(uv, 1, 1);
    // soft minimum and maximum: the cross plus the whole 3x3 (range 0..2)
    float3 mnCross = min(min(min(d, e), min(f, b)), h);
    float3 mxCross = max(max(max(d, e), max(f, b)), h);
    float3 mn = mnCross + min(mnCross, min(min(a, c), min(g, i)));
    float3 mx = mxCross + max(mxCross, max(max(a, c), max(g, i)));
    // headroom to the nearer limit, relative to the maximum, shaped by a square root
    float3 amp = sqrt(saturate(min(mn, 2.0 - mx) / max(mx, 1.0 / 256.0)));
    float3 w = amp * params.x;
    float3 result = (b * w + d * w + f * w + h * w + e) / (1.0 + 4.0 * w);
    return float4(saturate(result), 1);
}
