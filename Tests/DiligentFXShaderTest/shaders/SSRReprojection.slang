#include "HLSLDefinitions.fxh"
#include "ScreenSpaceReflectionStructures.fxh"
#include "BasicStructures.fxh"
#include "PBR_Common.fxh"
#include "SSR_Common.fxh"

#define cbuffer struct
struct SpatialContext
{
    CameraAttribs                g_Camera;
    ScreenSpaceReflectionAttribs g_SSRAttribs;
#include "SSR_ComputeSpatialReconstruction.fx"
};

struct TemporalContext
{
    CameraAttribs                g_CurrCamera;
    CameraAttribs                g_PrevCamera;
    ScreenSpaceReflectionAttribs g_SSRAttribs;
#include "SSR_ComputeTemporalAccumulation.fx"
};
#undef cbuffer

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
