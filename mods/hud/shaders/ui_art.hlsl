// Reconstruct a magnified HUD sprite at the output pixel centres (ps_2_b).
// Point samples, in texel space. The game uses straight alpha, but the colours
// in transparent DXT blocks must not contribute to the interpolation.
sampler2D atlas : register(s0);
float4 size : register(c0);     // w, h, 1/w, 1/h
float4 bounds : register(c1);   // first and last texel centres of this sprite
float4 draw : register(c2);     // x = texture only (no diffuse)

float4 tap(float2 p) {
    float4 t = tex2D(atlas, clamp(p, bounds.xy, bounds.zw) * size.zw);
    return float4(t.rgb * t.a, t.a);
}

float signal(float4 t) {
    // Include coverage so a black outline against transparency still has an edge.
    return dot(t, float4(0.25, 0.625, 0.125, 0.5));
}

float4 UiArt(float4 col : COLOR0, float2 uv : TEXCOORD0) : COLOR0 {
    float2 q = uv * size.xy - 0.5;
    float2 f = frac(q);
    float2 p = floor(q) + 0.5;
    //     t u
    //   l a b r
    //   m c d s
    //     v w
    float4 a = tap(p), b = tap(p + float2(1, 0));
    float4 c = tap(p + float2(0, 1)), d = tap(p + float2(1, 1));
    float4 t = tap(p + float2(0,-1)), u = tap(p + float2(1,-1));
    float4 l = tap(p + float2(-1,0)), m = tap(p + float2(-1,1));
    float4 r = tap(p + float2(2, 0)), s = tap(p + float2(2, 1));
    float4 v = tap(p + float2(0, 2)), w = tap(p + float2(1, 2));

    // Compare the two diagonals over five parallel pairs each. A single
    // matching pair is ambiguous on carved highlights and one-pixel lines.
    float A = signal(a), B = signal(b), C = signal(c), D = signal(d);
    float back = 2*abs(A-D) + abs(signal(t)-B) + abs(signal(l)-C)
               + abs(B-signal(s)) + abs(C-signal(w));
    float slash = 2*abs(B-C) + abs(signal(u)-A) + abs(signal(r)-D)
                + abs(A-signal(m)) + abs(D-signal(v));
    float edge = clamp(1.65 * (slash-back) / (slash+back+0.06), -1, 1);

    float4 ab = lerp(a,b,f.x), cd = lerp(c,d,f.x);
    float4 base = lerp(ab,cd,f.y);
    // Cubic correction along each axis, fading into triangular interpolation
    // along the coherent diagonal. The saddle term vanishes at cell edges.
    float4 dx = 2*base - lerp(lerp(l+b,a+r,f.x), lerp(m+d,c+s,f.x), f.y);
    float4 dy = 2*base - lerp(lerp(t+c,u+d,f.x), lerp(a+v,b+w,f.x), f.y);
    float2 weight = 0.5*f*(1-f);
    float4 cubic = dx*weight.x + dy*weight.y;
    float diag = min(f.x*(1-f.y), f.y*(1-f.x));
    float anti = min(f.x*f.y, (1-f.x)*(1-f.y));
    float4 detail = (a-b-c+d) * (edge >= 0 ? diag : anti) * edge;
    float4 result = base + cubic*(1-0.85*abs(edge)) + detail;
    // Restore a little local contrast lost in the resample. Limit the lift
    // on bright ridges and fade it out at cutouts and translucent overlays.
    float3 relief = (dx+dy).rgb - base.rgb * (dx+dy).a;
    result.rgb += clamp(0.12*relief, -0.055, 0.055) * base.a;
    // Keep the gamut local, especially where a metal ridge meets black.
    result = clamp(result, min(min(a,b),min(c,d)), max(max(a,b),max(c,d)));
    result.rgb = saturate(result.rgb / max(result.a, 1.0/255.0));
    return lerp(result * col, result, draw.x);
}
