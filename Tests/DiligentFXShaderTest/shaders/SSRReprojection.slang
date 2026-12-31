#include "HLSLDefinitions.fxh"
#include "ScreenSpaceReflectionStructures.fxh"
#include "SSR_InternalAttribs.fxh"
#include "BasicStructures.fxh"
#include "PBR_Common.fxh"
#include "SSR_Common.fxh"

// The second row is used for bilinear reprojection tests.
struct TestTexture<T>
{
    T Left;
    T Right;
    T BottomLeft;
    T BottomRight;

    T Load(int3 Coord)
    {
        // Repeat the 2x2 tile so BottomRight can also represent an isolated center in a 3x3 neighborhood.
        Coord.xy &= 1;
        if (Coord.y == 0)
            return Coord.x == 0 ? Left : Right;
        return Coord.x == 0 ? BottomLeft : BottomRight;
    }
};

extension TestTexture<float4>
{
    float4 SampleLevel(int Sampler, float2 UV, float Level)
    {
        float2 F = saturate(2.0 * UV - 0.5);
        return lerp(lerp(Left, Right, F.x), lerp(BottomLeft, BottomRight, F.x), F.y);
    }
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
    float                        DepthGradientX;
#define ddx(Z) DepthGradientX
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
    SSRInternalAttribs           g_SSRInternalAttribs;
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
    Camera.mView = Camera.mViewInv;
    Camera.mProj = Camera.mViewInv;
    Camera.mViewProj = Camera.mViewInv;
    Camera.mViewProjInv = Camera.mViewInv;
    return Camera;
}

// A single row or column with enough space for the reconstruction kernel on both sides.
struct StripTexture<T>
{
    T Texels[14];
    T Load(int3 Coord) { return Texels[Coord.x + Coord.y]; }
};

struct StripContext
{
    CameraAttribs                g_Camera;
    ScreenSpaceReflectionAttribs g_SSRAttribs;
#define cbuffer struct
#define Texture2D StripTexture
#include "SSR_ComputeSpatialReconstruction.fx"
#undef Texture2D
#undef cbuffer
};

// Keep the shading normal fixed as the geometric slope changes.
export __extern_cpp float4 ReconstructDepthStrip(uint FrameIndex, bool Vertical, float Slope, float2 Steps, int StripRadius)
{
    StripContext Spatial = (StripContext)0;
    Spatial.g_Camera = PlaneCamera();
    Spatial.g_Camera.uiFrameIndex = FrameIndex;
    float2 Size = Vertical ? float2(1, 14) : float2(14, 1);
    Spatial.g_Camera.f4ViewportSize = float4(Size, 1.0 / Size);
    Spatial.g_SSRAttribs.SpatialReconstructionRadius = 4.0;
    float3 Normal = float3(0, 0, -1);
    for (int i = 0; i < 14; ++i)
    {
        float Step = i < 6 - StripRadius ? Steps.x : (i > 6 + StripRadius ? Steps.y : 0.0);
        Spatial.g_TextureDepth.Texels[i] = 0.25 + (i - 6) * Slope + Step;
    }
#if SSR_OPTION_HALF_RESOLUTION
    int Scale = 2;
#else
    int Scale = 1;
#endif
    for (int j = 0; j < 14 / Scale; ++j)
    {
        int Position = j * Scale;
#if SSR_OPTION_HALF_RESOLUTION
        // Alternate corners so the selected receivers are not uniformly spaced.
        int Offset = (j + 1) & 1;
        int Index = Vertical ? 2 * Offset : Offset;
        Position += Offset;
        float Depth = Spatial.g_TextureDepth.Texels[Position];
        Spatial.g_TextureGuide.Texels[j] = PackReflectionGuide(EncodeOctahedralNormal(Normal), Depth, 0.2, Index, Spatial.g_Camera.mProj);
#else
        Spatial.g_TextureNormal.Texels[j] = Normal;
        Spatial.g_TextureRoughness.Texels[j] = 0.2;
#endif
        Spatial.g_TextureRayDirectionPDF.Texels[j] = float4(0, 0, -0.25, 1);
        // Red marks the center. For a wide strip, distinguish neighbors on the strip
        // from foreign surfaces. For a single texel, distinguish the two sides.
        bool Green = StripRadius > 0 ? abs(Position - 6) <= StripRadius : Position < 6;
        Spatial.g_TextureIntersectSpecular.Texels[j] = Position == 6 ? float4(1, 0, 0, 1) :
                                                     (Green ? float4(0, 1, 0, 1) : float4(0, 0, 1, 1));
    }

    StripContext.FullScreenTriangleVSOutput VSOut = (StripContext.FullScreenTriangleVSOutput)0;
    float2 Axis = Vertical ? float2(0, 1) : float2(1, 0);
    VSOut.f4PixelPos = float4(0.5 + Axis * (6 / Scale), 0, 1);
    return Spatial.ComputeSpatialReconstructionPS(VSOut).ResolvedRadiance;
}

// On a 3x3 reflection grid, only the center reads BottomRight from the repeating 2x2 tile.
// Extend that hit along either axis to form a one-texel-wide strip.
export __extern_cpp float4 ReconstructThinReflector(uint FrameIndex, bool Horizontal, bool Vertical)
{
    SpatialContext Spatial = (SpatialContext)0;
    Spatial.g_Camera = PlaneCamera();
    Spatial.g_Camera.uiFrameIndex = FrameIndex;
    Spatial.g_SSRAttribs.SpatialReconstructionRadius = 4.0;
    Spatial.g_TextureDepth = {0.25, 0.25, 0.25, 0.25};
    float3 Normal = float3(0, 0, -1);
#if SSR_OPTION_HALF_RESOLUTION
    Spatial.g_Camera.f4ViewportSize = float4(6, 6, 1.0 / 6.0, 1.0 / 6.0);
    float4 Guide = PackReflectionGuide(EncodeOctahedralNormal(Normal), 0.25, 0.2, 0, Spatial.g_Camera.mProj);
    Spatial.g_TextureGuide = {Guide, Guide, Guide, Guide};
#else
    Spatial.g_Camera.f4ViewportSize = float4(3, 3, 1.0 / 3.0, 1.0 / 3.0);
    Spatial.g_TextureNormal.BottomRight = Normal;
    Spatial.g_TextureRoughness.BottomRight = 0.2;
#endif
    float4 Ray = float4(0, 0, -0.25, 1);
    float4 Hit = float4(1, 0.5, 0.25, 1);
    Spatial.g_TextureRayDirectionPDF = {0, Vertical ? Ray : 0, Horizontal ? Ray : 0, Ray};
    Spatial.g_TextureIntersectSpecular = {0, Vertical ? Hit : 0, Horizontal ? Hit : 0, Hit};

    SpatialContext.FullScreenTriangleVSOutput VSOut = (SpatialContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(1.5, 1.5, 0, 1);
    return Spatial.ComputeSpatialReconstructionPS(VSOut).ResolvedRadiance;
}

#if !SSR_OPTION_HALF_RESOLUTION
// Signed distances along -Z let neighboring rays point below the receiver's surface.
export __extern_cpp float4 ReconstructReflectionWithVariance(float4 Left, float4 Right, float2 Distances, float3 Normal,
                                                            float Roughness, out float HitDistance, out float Variance)
{
    SpatialContext Spatial = (SpatialContext)0;
    Spatial.g_Camera = PlaneCamera();
    Spatial.g_SSRAttribs.SpatialReconstructionRadius = 4.0;
    Spatial.g_TextureDepth = {0.25, 0.25};
    Spatial.g_TextureNormal.Left = Normal;
    Spatial.g_TextureRoughness.Left = Roughness;
    Spatial.g_TextureRayDirectionPDF = {float4(0, 0, -Distances.x, 1), float4(0, 0, -Distances.y, 1)};
    Spatial.g_TextureIntersectSpecular = {Left, Right};

    SpatialContext.FullScreenTriangleVSOutput VSOut = (SpatialContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(0.5, 0.5, 0, 1);
    SpatialContext.PSOutput Output = Spatial.ComputeSpatialReconstructionPS(VSOut);
    HitDistance = Output.ResolvedDepth - Spatial.g_TextureDepth.Left;
    Variance = Output.ResolvedVariance;
    return Output.ResolvedRadiance;
}

export __extern_cpp float4 ReconstructReflection(float4 Left, float4 Right, float2 Distances, float3 Normal, out float HitDistance)
{
    float Variance;
    return ReconstructReflectionWithVariance(Left, Right, Distances, Normal, 0.2, HitDistance, Variance);
}

// At the left edge, six of the nine neighborhood taps see Current and three see Neighbor.
export __extern_cpp float4 AccumulateReflectionWithVariance(float4 History, float4 Current, float4 Neighbor,
                                                          float Stability, bool Reset, float CurrentVariance, out float Variance)
{
    TemporalContext Temporal = (TemporalContext)0;
    Temporal.g_CurrCamera = PlaneCamera();
    Temporal.g_PrevCamera = Temporal.g_CurrCamera;
    Temporal.g_SSRAttribs.TemporalRadianceStabilityFactor = Stability;
    Temporal.g_SSRAttribs.TemporalVarianceStabilityFactor = Stability;
    Temporal.g_SSRInternalAttribs.ResetAccumulation = Reset;
    Temporal.g_TextureCurrDepth.Left = 0.25;
    Temporal.g_TexturePrevDepth = {0.25, 0.25};
    Temporal.g_TextureHitDepth.Left = 0.25;
    Temporal.g_TextureCurrRadiance = {Current, Neighbor};
    Temporal.g_TextureCurrVariance.Left = CurrentVariance;
    Temporal.g_TexturePrevRadiance = {History, History, History, History};
    Temporal.g_TexturePrevVariance = {0.25, 0.25, 0.25, 0.25};

    TemporalContext.FullScreenTriangleVSOutput VSOut = (TemporalContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(0.5, 0.5, 0, 1);
    TemporalContext.PSOutput Output = Temporal.ComputeTemporalAccumulationPS(VSOut);
    Variance = Output.Variance;
    return Output.Radiance;
}

export __extern_cpp float4 AccumulateReflection(float4 History, float4 Current, float4 Neighbor, float Stability)
{
    float Variance;
    return AccumulateReflectionWithVariance(History, Current, Neighbor, Stability, false, 0.0, Variance);
}

export __extern_cpp float4 AccumulateIsolatedReflection(float4 History, float4 Current, float4 Neighbor, float Stability)
{
    TemporalContext Temporal = (TemporalContext)0;
    Temporal.g_CurrCamera = PlaneCamera();
    Temporal.g_CurrCamera.f4ViewportSize = float4(3, 3, 1.0 / 3.0, 1.0 / 3.0);
    Temporal.g_PrevCamera = Temporal.g_CurrCamera;
    Temporal.g_SSRAttribs.TemporalRadianceStabilityFactor = Stability;
    Temporal.g_TextureCurrDepth.BottomRight = 0.25;
    Temporal.g_TexturePrevDepth = {0.25, 0.25, 0.25, 0.25};
    Temporal.g_TextureHitDepth.BottomRight = 0.25;
    Temporal.g_TextureCurrRadiance = {Neighbor, Neighbor, Neighbor, Current};
    Temporal.g_TexturePrevRadiance = {History, History, History, History};

    TemporalContext.FullScreenTriangleVSOutput VSOut = (TemporalContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(1.5, 1.5, 0, 1);
    return Temporal.ComputeTemporalAccumulationPS(VSOut).Radiance;
}

// Reproject a black hit next to a white column so clipping admits all four history colors.
export __extern_cpp float2 ReprojectHistoryWithVariance(float2 Incident, float2 Reflection, float ReprojectedDepth,
                                                       float4 PrevDepth, float4 PrevVariance)
{
    TemporalContext Temporal = (TemporalContext)0;
    Temporal.g_CurrCamera = PlaneCamera();
    Temporal.g_CurrCamera.f4ViewportSize = float4(2, 2, 0.5, 0.5);
    Temporal.g_PrevCamera = Temporal.g_CurrCamera;
    // The current camera has twice the depth range of the previous one.
    Temporal.g_CurrCamera.mProj[2][2] = 0.5;
    Temporal.g_CurrCamera.mViewProjInv[2][2] = 2.0;
    Temporal.g_PrevCamera.f2Jitter = (0.5 - Reflection) / (2.0 * F3NDC_XYZ_TO_UVD_SCALE.xy);
    Temporal.g_TextureMotion.Left = (0.5 - Incident) / (2.0 * F3NDC_XYZ_TO_UVD_SCALE.xy);
    Temporal.g_TextureCurrDepth.Left = ReprojectedDepth;
    Temporal.g_TextureHitDepth.Left = 0.25;
    Temporal.g_TexturePrevDepth = {PrevDepth.x, PrevDepth.y, PrevDepth.z, PrevDepth.w};
    Temporal.g_SSRAttribs.TemporalRadianceStabilityFactor = 1.0;
    Temporal.g_SSRAttribs.TemporalVarianceStabilityFactor = 1.0;
    float4 Black = float4(0, 0, 0, 1);
    float4 White = float4(1, 1, 1, 1);
    Temporal.g_TextureCurrRadiance = {Black, White, Black, White};
    Temporal.g_TexturePrevRadiance = {float4(0.125, 0.125, 0.125, 1), float4(0.375, 0.375, 0.375, 1),
                                      float4(0.625, 0.625, 0.625, 1), float4(0.875, 0.875, 0.875, 1)};
    Temporal.g_TexturePrevVariance = {PrevVariance.x, PrevVariance.y, PrevVariance.z, PrevVariance.w};

    TemporalContext.FullScreenTriangleVSOutput VSOut = (TemporalContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(0.5, 0.5, 0, 1);
    TemporalContext.PSOutput Output = Temporal.ComputeTemporalAccumulationPS(VSOut);
    return float2(Output.Radiance.r, Output.Variance);
}

export __extern_cpp float2 ReprojectHistory(float2 Incident, float2 Reflection, float ReprojectedDepth, float4 PrevDepth)
{
    return ReprojectHistoryWithVariance(Incident, Reflection, ReprojectedDepth, PrevDepth, float4(0.75, 0.5, 0.25, 0.0));
}

export __extern_cpp float4 CleanupReflectionWithSigma(float4 Left, float4 Right, float Variance, float Fade, float Sigma, float RightDepth)
{
    CleanupContext Cleanup = (CleanupContext)0;
    Cleanup.g_Camera = PlaneCamera();
    Cleanup.g_SSRAttribs.AlphaInterpolation = Fade;
    Cleanup.g_SSRAttribs.RoughnessThreshold = 0.3;
    Cleanup.g_SSRAttribs.BilateralCleanupSpatialSigmaFactor = Sigma;
    Cleanup.g_TextureDepth = {0.25, RightDepth};
    Cleanup.DepthGradientX = RightDepth - 0.25;
    Cleanup.g_TextureNormal = {float3(0, 0, -1), float3(0, 0, -1)};
    Cleanup.g_TextureRoughness = {0.2, 0.2};
    Cleanup.g_TextureVariance.Left = Variance;
    Cleanup.g_TextureRadiance = {Left, Right};

    CleanupContext.FullScreenTriangleVSOutput VSOut = (CleanupContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(0.5, 0.5, 0, 1);
    return Cleanup.ComputeBilateralCleanupPS(VSOut);
}

export __extern_cpp float4 CleanupReflection(float4 Left, float4 Right, float Variance, float Fade)
{
    return CleanupReflectionWithSigma(Left, Right, Variance, Fade, 1.0, 0.25);
}

// The current view is identity. Feed the resolved depth into the secondary reprojection.
export __extern_cpp float3 ReprojectReflection(int2 Pixel, float Depth, float HitDistance,
                                              float4x4 Proj, float4x4 ProjInv, float4x4 PrevViewProj, bool UseFP16)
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
    Temporal.g_TextureHitDepth.Left = UseFP16 ? f16tof32(f32tof16(ResolvedDepth)) : ResolvedDepth;
    float HitDepth = Temporal.LoadHitDepth(int2(0, 0));
    return float3(Temporal.ComputeReflectionHitPosition(float2(Pixel) + 0.5, HitDepth), HitDepth);
}
#endif
