#include "HLSLDefinitions.fxh"
#include "ScreenSpaceReflectionStructures.fxh"
#include "SSR_InternalAttribs.fxh"
#include "BasicStructures.fxh"
#include "PBR_Common.fxh"

// Count depth hierarchy reads to distinguish early rejection from a miss after traversal.
struct TestTexture<T>
{
    T     Value;
    uint* LoadCount;

    int2  Size;
    int2  Occluder;
    T     Background;
    uint* InvalidReads;
    int   WallX;
    T     Wall;

    void GetDimensions(out int Width, out int Height)
    {
        Width  = Size.x;
        Height = Size.y;
    }

    T Load(int3 Coord)
    {
        if (LoadCount != nullptr)
        {
            ++(*LoadCount);
        }
        if (WallX > 0 && Coord.x >= (WallX >> Coord.z))
            return Wall;

        if (InvalidReads != nullptr)
        {
            int2 MipSize   = Size >> Coord.z;
            int2 LastTexel = max(MipSize - 1, int2(0, 0));
            if (all(MipSize == 0) || any(Coord.xy < 0) || any(Coord.xy > LastTexel))
            {
                ++(*InvalidReads);
                return Background;
            }

            // Each mip folds the last unpaired row or column into its last texel.
            if (any(Occluder >= Size) || any(Coord.xy != min(Occluder >> Coord.z, LastTexel)))
                return Background;
        }
        return Value;
    }
};

#define Texture2D TestTexture
#define SUPPORTED_SHADER_SRV 1
#include "SSR_Common.fxh"
#undef SUPPORTED_SHADER_SRV

struct DepthPyramidContext
{
#include "SSR_ComputeHierarchicalDepthBuffer.fx"
};

struct IntersectionContext
{
    CameraAttribs                g_Camera;
    ScreenSpaceReflectionAttribs g_SSRAttribs;
    SSRInternalAttribs           g_SSRInternalAttribs;

#define cbuffer struct
#include "SSR_ComputeIntersection.fx"
#undef cbuffer
};
#undef Texture2D

export __extern_cpp float ReduceDepth(int2 Size, int2 Occluder, int2 Texel)
{
    DepthPyramidContext Context = (DepthPyramidContext)0;
    uint InvalidReads = 0;
    Context.g_SourceDepth = {0.5, nullptr, Size, Occluder, DepthFarPlane, &InvalidReads};
    DepthPyramidContext.FullScreenTriangleVSOutput VSOut = (DepthPyramidContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(float2(Texel) + 0.5, 0, 1);
    float Depth = Context.ComputeHierarchicalDepthBufferPS(VSOut);
    return InvalidReads == 0 ? Depth : -1.0;
}

export __extern_cpp bool TraceDepthPlane(float3 Origin, float3 Direction, uint MaxSteps)
{
    IntersectionContext Context = (IntersectionContext)0;
    Context.g_TextureDepthHierarchy.Value = 0.5;
    bool ValidHit;
    Context.HierarchicalRaymarch(Origin, Direction, float2(16, 16), 0, 4, MaxSteps, ValidHit);
    return ValidHit;
}

// Start far enough from the occluder to traverse the coarsest mip.
export __extern_cpp bool TraceEdgeOccluder(int2 Size, int2 Occluder, float2 Direction, int FinestMip, int MaxMip, uint* InvalidReads)
{
    IntersectionContext Context = (IntersectionContext)0;
    Context.g_TextureDepthHierarchy.Value        = 0.5;
    Context.g_TextureDepthHierarchy.Background   = DepthFarPlane;
    Context.g_TextureDepthHierarchy.Size         = Size;
    Context.g_TextureDepthHierarchy.Occluder     = Occluder;
    Context.g_TextureDepthHierarchy.InvalidReads = InvalidReads;

    float2 Origin = (float2(Occluder) + 0.5 - 120.0 * Direction) / float2(Size);
    bool ValidHit;
    float3 Hit = Context.HierarchicalRaymarch(float3(Origin, 0.5), float3(Direction, 0), float2(Size), FinestMip, MaxMip, 128, ValidHit);
    return ValidHit && all(int2(Hit.xy * float2(Size)) == Occluder);
}

export __extern_cpp bool TraceOccluder(int2 Size, int2 Start, int2 Target, float2 Direction, int WallX)
{
    IntersectionContext Context = (IntersectionContext)0;
    uint InvalidReads = 0;
    Context.g_TextureDepthHierarchy = {0.5, nullptr, Size, Target, DepthFarPlane, &InvalidReads, WallX, 0.5};

    float2 Origin = (float2(Start) + 0.5) / float2(Size);
    bool ValidHit;
    float3 Hit = Context.HierarchicalRaymarch(float3(Origin, 0.5), float3(Direction, 0), float2(Size), 0, 6, 128, ValidHit);
    return ValidHit && all(int2(Hit.xy * float2(Size)) == Target) && InvalidReads == 0;
}

// The ray passes slightly behind the occluder, giving the hit fractional confidence.
export __extern_cpp float4 TraceReflectionHit(float3 Radiance)
{
    IntersectionContext Context = (IntersectionContext)0;
    Context.g_Camera.f4ViewportSize = float4(16, 16, 1.0 / 16, 1.0 / 16);
    Context.g_Camera.mView = float4x4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1);
    Context.g_Camera.mViewInv = Context.g_Camera.mView;
    Context.g_Camera.mProj = Context.g_Camera.mView;
    Context.g_SSRInternalAttribs.MaxHierarchyMip = 4;
    Context.g_SSRAttribs.MaxTraversalIntersections = 16;
    Context.g_SSRAttribs.DepthBufferThickness = 1.0;

    uint InvalidReads = 0;
    int2 Occluder = int2(10, 8);
    Context.g_TextureDepthHierarchy = {0.5, nullptr, int2(16, 16), Occluder, 1.0, &InvalidReads};
    Context.g_TextureNormal = {float3(-1, 0, 0), nullptr, int2(16, 16), Occluder, float3(0.6, 0, -0.8), &InvalidReads};
    Context.g_TextureRadiance.Value = Radiance;
    IntersectionContext.FullScreenTriangleVSOutput VSOut = (IntersectionContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(2.5, 8.5, 0, 1);
    return Context.ComputeIntersectionPS(VSOut).Specular;
}

// Trace from (6, 16) toward the wall. The foreground at (6, 17) shares the
// receiver's mip-one texel but lies outside the ray's path.
export __extern_cpp float TraceCoarseReflection(float NeighborDepth)
{
    IntersectionContext Context = (IntersectionContext)0;
    Context.g_Camera.f4ViewportSize = float4(128, 64, 1.0 / 128, 1.0 / 64);
    Context.g_Camera.mView = float4x4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1);
    Context.g_Camera.mViewInv = Context.g_Camera.mView;
    Context.g_Camera.mProj = Context.g_Camera.mView;
    Context.g_SSRInternalAttribs.MaxHierarchyMip = 6;
    Context.g_SSRAttribs.MaxTraversalIntersections = 128;
    Context.g_SSRAttribs.DepthBufferThickness = 0.025;
    Context.g_SSRAttribs.MostDetailedMip = 1;

    uint InvalidReads = 0;
    Context.g_TextureDepthHierarchy = {NeighborDepth, nullptr, int2(128, 64), int2(6, 17), 0.5, &InvalidReads, 38, 0.355};
    Context.g_TextureNormal.Value = float3(0.6, 0, -0.8);
    Context.g_TextureNormal.WallX = 38;
    Context.g_TextureNormal.Wall = float3(-1, 0, 0);
    Context.g_TextureRoughness.Value = 0.1;
    IntersectionContext.FullScreenTriangleVSOutput VSOut = (IntersectionContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(6.5, 16.5, 0, 1);
    return Context.ComputeIntersectionPS(VSOut).Specular.a;
}

export __extern_cpp void TraceReflection(float4x4 Projection, float3 Normal, float2 Pixel, float Depth,
                                        float Roughness, float2 Noise,
                                        out float4 Specular, out float4 DirectionPDF, uint* DepthReads)
{
    IntersectionContext Context = (IntersectionContext)0;
    Context.g_Camera.f4ViewportSize = float4(1920, 1080, 1.0 / 1920, 1.0 / 1080);
    Context.g_Camera.mProj          = Projection;
    Context.g_Camera.mView          = float4x4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1);
    Context.g_Camera.mViewInv       = Context.g_Camera.mView;

    Context.g_SSRInternalAttribs.MaxHierarchyMip  = SSR_DEPTH_HIERARCHY_MAX_MIP;
    Context.g_SSRAttribs.MaxTraversalIntersections = 128;
    Context.g_SSRAttribs.DepthBufferThickness     = 0.025;
    Context.g_TextureDepthHierarchy.Value         = Depth;
    Context.g_TextureDepthHierarchy.LoadCount     = DepthReads;
    Context.g_TextureNormal.Value                 = Normal;
    Context.g_TextureRoughness.Value              = Roughness;
    Context.g_TextureBlueNoise.Value              = Noise;

    IntersectionContext.FullScreenTriangleVSOutput VSOut = (IntersectionContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(Pixel, 0, 1);
    IntersectionContext.PSOutput Result = Context.ComputeIntersectionPS(VSOut);
    Specular     = Result.Specular;
    DirectionPDF = Result.DirectionPDF;
}

export __extern_cpp void TraceMirror(float4x4 Projection, float3 Normal, float2 Pixel, float Depth,
                                    out float4 Specular, out float4 DirectionPDF, uint* DepthReads)
{
    TraceReflection(Projection, Normal, Pixel, Depth, 0.0, float2(0, 0), Specular, DirectionPDF, DepthReads);
}
