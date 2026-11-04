// Screen-space ambient occlusion for DS2Widescreen (post.cpp), Direct3D 9 shader model 3.0. Our own code.
// Depth comes from an INTZ depth texture that replaces the game's depth buffer (post.cpp); DS2 renders the world
// with a fixed-function perspective projection, whose terms are passed in c1, so view-space positions can be
// rebuilt from depth: z = P43 / (d - P33), x = (2u - 1) z / P11, y = (1 - 2v) z / P22.
// Passes: AoPS (occlusion, full resolution) -> BlurPS twice (depth-aware, horizontal then vertical) ->
// ApplyPS (multiplied into the back buffer by the blend state). DebugPS shows linear depth / AO for checking.
// Compiled offline by ssao/build_shaders.py (fxc) into ssao_shaders.h.
float4 rtMetrics : register(c0);   // 1/w, 1/h, w, h
float4 proj : register(c1);        // P11, P22, P33, P43
float4 params : register(c2);      // radius (m), intensity, bias (m), fade distance (m)
float4 blurDir : register(c3);     // xy = one texel step of the blur
float4 debug : register(c4);       // x: 0 = AO, 1 = depth
float4 fogFade : register(c5);     // x = view distance where the AO starts to fade out, y = where it is gone (the fog's end / the far plane)

sampler2D depthTex : register(s0);   // INTZ: r = depth 0..1
sampler2D aoTex : register(s1);

void FullscreenVS(inout float4 position : POSITION, inout float2 texcoord : TEXCOORD0) {
    position.xy += float2(-rtMetrics.x, rtMetrics.y);   // D3D9 half-pixel offset
}

float ViewZ(float d) { return proj.w / (d - proj.z); }

float3 ViewPos(float2 uv) {
    float z = ViewZ(tex2Dlod(depthTex, float4(uv, 0, 0)).r);
    return float3((uv.x * 2 - 1) * z / proj.x, (1 - uv.y * 2) * z / proj.y, z);
}

// 12 directions on a spiral, scaled by the radius projected to the screen.
static const float2 kDirs[12] = {
    float2(1.000, 0.000), float2(0.866, 0.500), float2(0.500, 0.866), float2(0.000, 1.000),
    float2(-0.500, 0.866), float2(-0.866, 0.500), float2(-1.000, 0.000), float2(-0.866, -0.500),
    float2(-0.500, -0.866), float2(0.000, -1.000), float2(0.500, -0.866), float2(0.866, -0.500)};

float4 AoPS(float2 uv : TEXCOORD0) : COLOR {
    float d = tex2Dlod(depthTex, float4(uv, 0, 0)).r;
    if (d >= 0.99999) return float4(1, 1, 1, 1);                 // nothing drawn (far plane)
    float3 p = ViewPos(uv);
    float3 n = normalize(cross(ddx(p), ddy(p)));                 // face normal (towards the camera) from the depth gradient
    float2 screenRadius = params.x * proj.xy / p.z * 0.5;        // radius in uv units at this depth
    float occlusion = 0;
    float jitter = frac(sin(dot(uv * rtMetrics.zw, float2(12.9898, 78.233))) * 43758.5453) * 6.2831853;
    float2x2 rot = float2x2(cos(jitter), -sin(jitter), sin(jitter), cos(jitter));
    for (int i = 0; i < 12; ++i) {
        float scale = (i % 3 + 1) / 3.0;                         // three rings
        float2 suv = uv + mul(rot, kDirs[i]) * screenRadius * scale * float2(1, -1);
        float sd = tex2Dlod(depthTex, float4(suv, 0, 0)).r;
        float3 s = ViewPos(suv) - p;
        float dist = length(s);
        float ao = max(dot(n, s / max(dist, 1e-4)) - params.z, 0) * saturate(1 - dist / params.x);
        occlusion += sd >= 0.99999 ? 0 : ao;                     // an empty pixel (sky, beyond the far plane) occludes nothing: read as a surface at the
    }                                                            // far plane it would shade the ground along the horizon in a dark band
    occlusion = saturate(occlusion / 12 * params.y);
    occlusion *= saturate(1 - p.z / params.w);                   // fade out with distance
    occlusion *= saturate((fogFade.y - p.z) / max(fogFade.y - fogFade.x, 1e-3));   // and into the fog: the fog colour stays the fog colour
    return float4(1 - occlusion, ViewZ(d) / 128, 0, 1);         // g: depth for the blur
}

float4 BlurPS(float2 uv : TEXCOORD0) : COLOR {
    float4 c = tex2Dlod(aoTex, float4(uv, 0, 0));
    float sum = c.r, wsum = 1;
    for (int i = -4; i <= 4; ++i) {
        if (i == 0) continue;
        float4 s = tex2Dlod(aoTex, float4(uv + blurDir.xy * i, 0, 0));
        float w = exp(-i * i / 8.0) * saturate(1 - abs(s.g - c.g) * 128 / max(c.g * 128 * 0.05, 0.05));
        sum += s.r * w;
        wsum += w;
    }
    return float4(sum / wsum, c.g, 0, 1);
}

float4 ApplyPS(float2 uv : TEXCOORD0) : COLOR {
    float ao = tex2Dlod(aoTex, float4(uv, 0, 0)).r;
    return float4(ao, ao, ao, 1);
}

float4 DebugPS(float2 uv : TEXCOORD0) : COLOR {
    if (debug.x > 1.5) {                                         // debug-zpack: linear view depth in 1/65536 m as a 24-bit number in RGB
        float d = tex2Dlod(depthTex, float4(uv, 0, 0)).r;        // (for offline analysis; white = nothing drawn). Needs AntiAliasing=off
        if (d >= 0.99999) return float4(1, 1, 1, 1);             // and Sharpen=0: later passes would blend the packed values.
        float v = min(ViewZ(d), 255.0) * 65536.0;
        float hi = floor(v / 65536.0), mid = floor((v - hi * 65536.0) / 256.0), lo = floor(v - hi * 65536.0 - mid * 256.0);
        return float4(hi, mid, lo, 255) / 255.0;
    }
    if (debug.x > 0.5) {
        float z = ViewZ(tex2Dlod(depthTex, float4(uv, 0, 0)).r);
        return float4(frac(z / 10), saturate(z / 80), 0, 1);     // depth bands every 10 m, ramp to 80 m
    }
    float ao = tex2Dlod(aoTex, float4(uv, 0, 0)).r;
    return float4(ao, ao, ao, 1);
}
