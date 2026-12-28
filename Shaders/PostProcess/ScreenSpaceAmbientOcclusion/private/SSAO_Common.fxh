#ifndef _SSAO_COMMON_FXH_
#define _SSAO_COMMON_FXH_

#include "PostFX_Common.fxh"
#include "ScreenSpaceAmbientOcclusionStructures.fxh"

#if SSAO_OPTION_INVERTED_DEPTH
    #define ClosestDepth   max
    #define DepthFarPlane  0.0
    #define DepthNearPlane 1.0
#else
    #define ClosestDepth   min
    #define DepthFarPlane  1.0
    #define DepthNearPlane 0.0
#endif // SSAO_OPTION_INVERTED_DEPTH

bool IsBackground(float Depth)
{
#if SSAO_OPTION_INVERTED_DEPTH
    return Depth < 1e-6;
#else
    return Depth >= (1.0 - 1e-6);
#endif // SSAO_OPTION_INVERTED_DEPTH
}

int2 GetOcclusionSize(float2 ViewportSize)
{
#if SSAO_OPTION_HALF_RESOLUTION
    return (int2(ViewportSize) + 1) >> 1;
#else
    return int2(ViewportSize);
#endif
}

float2 GetInvOcclusionSize(float4 ViewportSize)
{
#if SSAO_OPTION_HALF_RESOLUTION
    // The half-resolution texture rounds odd viewport dimensions up.
    return rcp(float2(GetOcclusionSize(ViewportSize.xy)));
#else
    return ViewportSize.zw;
#endif
}

// Use the same full-resolution pixel for normals, motion and depth at silhouettes.
// The last 2x2 block can be incomplete when a viewport dimension is odd.
int2 GetFullResCoord(int2 PixelCoord, int2 ViewportSize)
{
#if SSAO_OPTION_HALF_RESOLUTION
    return min(2 * PixelCoord + 1, ViewportSize - 1);
#else
    return PixelCoord;
#endif
}

float GetOcclusionDepthThreshold(float Depth, float4x4 Proj)
{
    // Orthographic depth is linear. Subtract the depth at view-space Z = 0 so the
    // depth range and the threshold scale by the same amount when the clip planes change.
    float ReferenceDepth = MATRIX_ELEMENT(Proj, 3, 3) == 0.0 ?
        DepthFarPlane :
        NormalizedDeviceZToDepth(MATRIX_ELEMENT(Proj, 3, 2));
    return SSAO_BILATERAL_UPSAMPLING_DEPTH_SIGMA * abs(Depth - ReferenceDepth);
}

float QuantizeOcclusionDepth(float Depth)
{
#if SSAO_OPTION_HALF_PRECISION_DEPTH
    // Round the receiver and occluder identically, independent of render target rounding.
    return round(Depth * 65535.0) * (1.0 / 65535.0);
#else
    return Depth;
#endif
}

struct OcclusionDepthBlock
{
    float4 Depths;
    float  Threshold;
    float  ReceiverDepth;
};

OcclusionDepthBlock LoadOcclusionDepthBlock(Texture2D<float> Depth, int2 PixelCoord, int2 ViewportSize, float4x4 Proj)
{
    int2 P0 = 2 * PixelCoord;
    int2 P1 = GetFullResCoord(PixelCoord, ViewportSize);
    float4 D = float4(Depth.Load(int3(P0, 0)),
                      Depth.Load(int3(P1.x, P0.y, 0)),
                      Depth.Load(int3(P0.x, P1.y, 0)),
                      Depth.Load(int3(P1, 0)));

    // Average smooth regions to stabilize reprojection. At a depth discontinuity
    // keep the surface that supplied the normal instead of mixing foreground and background.
    float MinDepth = min(min(D.x, D.y), min(D.z, D.w));
    float MaxDepth = max(max(D.x, D.y), max(D.z, D.w));
    float MeanDepth = 0.25 * dot(D, float4(1.0, 1.0, 1.0, 1.0));
    OcclusionDepthBlock Block;
    Block.Depths        = D;
    Block.Threshold     = GetOcclusionDepthThreshold(MeanDepth, Proj);
    Block.ReceiverDepth = MaxDepth - MinDepth < Block.Threshold ? MeanDepth : D.w;
    return Block;
}

float LoadOcclusionDepth(Texture2D<float> Depth, int2 PixelCoord, int2 ViewportSize, float4x4 Proj)
{
#if SSAO_OPTION_HALF_RESOLUTION
    return LoadOcclusionDepthBlock(Depth, PixelCoord, ViewportSize, Proj).ReceiverDepth;
#else
    return Depth.Load(int3(PixelCoord, 0));
#endif
}

float ComputeGeometryWeight(float3 CenterPos, float3 TapPos, float3 CenterNormal, float PlaneDistanceNorm)
{
    return saturate(1.0 - abs(dot((TapPos - CenterPos), CenterNormal)) * PlaneDistanceNorm);
}

#endif // _SSAO_COMMON_FXH_
