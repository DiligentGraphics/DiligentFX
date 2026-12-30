#include "HLSLDefinitions.fxh"
#include "ScreenSpaceReflectionStructures.fxh"
#include "BasicStructures.fxh"
#include "PBR_Common.fxh"
#include "SSR_Common.fxh"

// Two columns of rays over a front-facing plane.
struct TestTexture<T>
{
    T Left;
    T Right;

    T Load(int3 Coord) { return Coord.x == 0 ? Left : Right; }
    void GetDimensions(out int Width, out int Height) { Width = 2; Height = 1; }

    // Only the uniform history textures use filtered sampling.
    T SampleLevel(int Sampler, float2 UV, float Level) { return Left; }
};

#define cbuffer struct
#define Texture2D TestTexture
struct SpatialContext
{
    CameraAttribs                g_Camera;
    ScreenSpaceReflectionAttribs g_SSRAttribs;
#include "SSR_ComputeSpatialReconstruction.fx"
};

struct CleanupContext
{
    CameraAttribs                g_Camera;
    ScreenSpaceReflectionAttribs g_SSRAttribs;
#define ddx(Z) 0.0
#define ddy(Z) 0.0
#include "SSR_ComputeBilateralCleanup.fx"
#undef ddy
#undef ddx
};

struct TemporalContext
{
    CameraAttribs                g_CurrCamera;
    CameraAttribs                g_PrevCamera;
    ScreenSpaceReflectionAttribs g_SSRAttribs;
#define SamplerState int
#include "SSR_ComputeTemporalAccumulation.fx"
#undef SamplerState
};
#undef Texture2D
#undef cbuffer

// An orthographic camera with unit depth range makes the depth offset equal to the ray length.
CameraAttribs PlaneCamera()
{
    CameraAttribs Camera = (CameraAttribs)0;
    Camera.f4ViewportSize = float4(2, 1, 0.5, 1);
    Camera.mViewInv = float4x4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1);
    Camera.mProj = Camera.mViewInv;
    Camera.mViewProj = Camera.mViewInv;
    Camera.mViewProjInv = Camera.mViewInv;
    return Camera;
}

export __extern_cpp float4 ReconstructReflection(float4 Left, float4 Right, float2 Distances, out float HitDistance)
{
    SpatialContext Spatial = (SpatialContext)0;
    Spatial.g_Camera = PlaneCamera();
    Spatial.g_SSRAttribs.SpatialReconstructionRadius = 4.0;
    Spatial.g_TextureDepth.Left = 0.25;
    Spatial.g_TextureNormal.Left = float3(0, 0, -1);
    Spatial.g_TextureRoughness.Left = 0.2;
    Spatial.g_TextureRayDirectionPDF = {float4(0, 0, -Distances.x, 1), float4(0, 0, -Distances.y, 1)};
    Spatial.g_TextureIntersectSpecular = {Left, Right};

    SpatialContext.FullScreenTriangleVSOutput VSOut = (SpatialContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(0.5, 0.5, 0, 1);
    SpatialContext.PSOutput Output = Spatial.ComputeSpatialReconstructionPS(VSOut);
    HitDistance = Output.ResolvedDepth - Spatial.g_TextureDepth.Left;
    return Output.ResolvedRadiance;
}

// At the left edge, six of the nine neighborhood taps see Current and three see Neighbor.
export __extern_cpp float4 AccumulateReflection(float4 History, float4 Current, float4 Neighbor, float Stability)
{
    TemporalContext Temporal = (TemporalContext)0;
    Temporal.g_CurrCamera = PlaneCamera();
    Temporal.g_PrevCamera = Temporal.g_CurrCamera;
    Temporal.g_SSRAttribs.TemporalRadianceStabilityFactor = Stability;
    Temporal.g_TextureCurrDepth.Left = 0.25;
    Temporal.g_TexturePrevDepth = {0.25, 0.25};
    Temporal.g_TextureHitDepth.Left = 0.25;
    Temporal.g_TextureCurrRadiance = {Current, Neighbor};
    Temporal.g_TexturePrevRadiance = {History, History};

    TemporalContext.FullScreenTriangleVSOutput VSOut = (TemporalContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(0.5, 0.5, 0, 1);
    return Temporal.ComputeTemporalAccumulationPS(VSOut).Radiance;
}

export __extern_cpp float4 CleanupReflection(float4 Left, float4 Right, float Variance, float Fade)
{
    CleanupContext Cleanup = (CleanupContext)0;
    Cleanup.g_Camera = PlaneCamera();
    Cleanup.g_SSRAttribs.AlphaInterpolation = Fade;
    Cleanup.g_SSRAttribs.RoughnessThreshold = 0.3;
    Cleanup.g_SSRAttribs.BilateralCleanupSpatialSigmaFactor = 1.0;
    Cleanup.g_TextureDepth = {0.25, 0.25};
    Cleanup.g_TextureNormal = {float3(0, 0, -1), float3(0, 0, -1)};
    Cleanup.g_TextureRoughness = {0.2, 0.2};
    Cleanup.g_TextureVariance.Left = Variance;
    Cleanup.g_TextureRadiance = {Left, Right};

    CleanupContext.FullScreenTriangleVSOutput VSOut = (CleanupContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(0.5, 0.5, 0, 1);
    return Cleanup.ComputeBilateralCleanupPS(VSOut);
}

// The current view is identity. Feed the resolved depth into the secondary reprojection.
export __extern_cpp float3 ReprojectReflection(int2 Pixel, float Depth, float HitDistance,
                                              float4x4 Proj, float4x4 ProjInv, float4x4 PrevViewProj)
{
    SpatialContext Spatial;
    Spatial.g_Camera = (CameraAttribs)0;
    Spatial.g_Camera.f4ViewportSize = float4(1920, 1080, 1.0 / 1920, 1.0 / 1080);
    Spatial.g_Camera.mProj          = Proj;
    Spatial.g_Camera.mViewProjInv   = ProjInv;

    float2 UV = (float2(Pixel) + 0.5) * Spatial.g_Camera.f4ViewportSize.zw;
    float3 PositionWS = Spatial.ScreenSpaceToWorldSpace(float3(UV, Depth));
    float ResolvedDepth = Spatial.ComputeResolvedDepth(PositionWS, Depth, HitDistance);

    TemporalContext Temporal;
    Temporal.g_CurrCamera = Spatial.g_Camera;
    Temporal.g_PrevCamera = (CameraAttribs)0;
    Temporal.g_PrevCamera.mViewProj = PrevViewProj;
    return float3(Temporal.ComputeReflectionHitPosition(Pixel, ResolvedDepth), ResolvedDepth);
}
