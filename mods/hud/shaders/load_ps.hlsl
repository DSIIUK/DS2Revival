// Loading screen fit ([Display] LoadingFit): the game's 800x600 loading picture, taken from the back buffer, enlarged to the screen's height.
// c0 = (source width, source height, 1 / width, 1 / height); c1.x = filter: 0 = Lanczos 3 (6 x 6 taps), 1 = bilinear (hardware, 1 tap).
// Lanczos is a windowed sinc: it keeps edges as sharp as an enlargement can without blocks, at the price of a faint ring next to a hard edge,
// which the final saturate clips. It adds no detail the picture does not have. Our own code. Compiled by build_shaders.py (ps_3_0; the
// vertex shader is the HUD's own vs_3_0 pass-through for pre-transformed vertices).
sampler2D g_tex : register(s0);
float4 g_size : register(c0);
float4 g_mode : register(c1);

float Lanczos(float x) {
    x = abs(x);
    if (x < 1e-4) return 1.0;
    if (x >= 3.0) return 0.0;
    float px = 3.14159265 * x;
    return 3.0 * sin(px) * sin(px / 3.0) / (px * px);
}

float4 LoadPS(float4 col : COLOR0, float2 uv : TEXCOORD0) : COLOR0 {
    if (g_mode.x > 0.5) return tex2D(g_tex, uv) * col;
    float2 p = uv * g_size.xy - 0.5;
    float2 base = floor(p);
    float2 f = p - base;
    float wx[6], wy[6];
    [unroll] for (int k = 0; k < 6; ++k) {
        wx[k] = Lanczos(k - 2 - f.x);
        wy[k] = Lanczos(k - 2 - f.y);
    }
    float4 sum = 0;
    float total = 0;
    [unroll] for (int j = 0; j < 6; ++j) {
        [unroll] for (int i = 0; i < 6; ++i) {
            float w = wx[i] * wy[j];
            float2 q = clamp(base + float2(i - 2, j - 2), 0, g_size.xy - 1);
            sum += w * tex2Dlod(g_tex, float4((q + 0.5) * g_size.zw, 0, 0));
            total += w;
        }
    }
    return saturate(sum / total) * col;
}
