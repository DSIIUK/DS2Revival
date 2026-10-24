// SMAA 1x (Jimenez et al., MIT - see LICENSE.txt and SMAA.hlsl) for Direct3D 9, shader model 3.0, as used by
// DS2Widescreen (post.cpp). Three full-screen passes over the finished 3D world, before the interface:
//   EdgeVS/EdgePS:       luma edge detection        colorTex -> edgesTex
//   BlendVS/BlendPS:     blending weights            edgesTex + areaTex + searchTex -> blendTex
//   NeighborVS/NeighborPS: neighbourhood blending     colorTex + blendTex -> back buffer
// Compiled offline by mods/widescreen/smaa/build_shaders.py (fxc) into smaa_shaders.h, so builds need no fxc.
// Vertex input: a full-screen quad in clip space (POSITION) with texture coordinates (TEXCOORD0); the half-pixel
// offset of Direct3D 9 is applied here. Constant c0 = SMAA_RT_METRICS (1/w, 1/h, w, h), set for VS and PS.
float4 rtMetrics : register(c0);
#define SMAA_RT_METRICS rtMetrics
#define SMAA_HLSL_3
#define SMAA_PRESET_HIGH
#include "SMAA.hlsl"

sampler2D colorTex : register(s0);
sampler2D edgesTex : register(s1);
sampler2D areaTex : register(s2);
sampler2D searchTex : register(s3);
sampler2D blendTex : register(s4);

void HalfPixel(inout float4 position) {
    position.xy += float2(-rtMetrics.x, rtMetrics.y);   // D3D9: pixel centres sit half a pixel off
}

void EdgeVS(inout float4 position : POSITION, inout float2 texcoord : TEXCOORD0, out float4 offset[3] : TEXCOORD1) {
    HalfPixel(position);
    SMAAEdgeDetectionVS(texcoord, offset);
}

float4 EdgePS(float2 texcoord : TEXCOORD0, float4 offset[3] : TEXCOORD1) : COLOR {
    return float4(SMAALumaEdgeDetectionPS(texcoord, offset, colorTex), 0.0, 0.0);
}

void BlendVS(inout float4 position : POSITION, inout float2 texcoord : TEXCOORD0, out float2 pixcoord : TEXCOORD1,
             out float4 offset[3] : TEXCOORD2) {
    HalfPixel(position);
    SMAABlendingWeightCalculationVS(texcoord, pixcoord, offset);
}

float4 BlendPS(float2 texcoord : TEXCOORD0, float2 pixcoord : TEXCOORD1, float4 offset[3] : TEXCOORD2) : COLOR {
    return SMAABlendingWeightCalculationPS(texcoord, pixcoord, offset, edgesTex, areaTex, searchTex, float4(0, 0, 0, 0));
}

void NeighborVS(inout float4 position : POSITION, inout float2 texcoord : TEXCOORD0, out float4 offset : TEXCOORD1) {
    HalfPixel(position);
    SMAANeighborhoodBlendingVS(texcoord, offset);
}

float4 NeighborPS(float2 texcoord : TEXCOORD0, float4 offset : TEXCOORD1) : COLOR {
    return SMAANeighborhoodBlendingPS(texcoord, offset, colorTex, blendTex);
}
