#include "HLSLDefinitions.fxh"
#include "BasicStructures.fxh"
#include "PostFX_Common.fxh"
#include "TemporalAntiAliasingStructures.fxh"

struct TestTexture<T>
{
    T Center;
    T Neighbor;

    T Load(int3 Coord) { return all(Coord.xy == int2(1, 1)) ? Center : Neighbor; }
};

extension TestTexture<float4>
{
    float4 SampleLevel(int Sampler, float2 UV, float Level)
    {
        // Bilinear footprint of the center texel in the 3x3 image.
        float2 Weight = saturate(1.0 - abs(UV * 3.0 - 1.5));
        return lerp(Neighbor, Center, Weight.x * Weight.y);
    }
}

struct TemporalContext
{
    CameraAttribs               g_CurrCamera;
    CameraAttribs               g_PrevCamera;
    TemporalAntiAliasingAttribs g_TAAAttribs;

#define cbuffer struct
#define Texture2D TestTexture
#define SamplerState int
#include "TAA_ComputeTemporalAccumulation.fx"
#undef SamplerState
#undef Texture2D
#undef cbuffer
};

export __extern_cpp float3 ClipHistory(float3 History, float3 Current, float3 Mean, float3 Extent)
{
    TemporalContext Context = (TemporalContext)0;
    return Context.ClipToAABB(History, Current, Mean, Extent);
}

TemporalContext MakeContext()
{
    TemporalContext Context = (TemporalContext)0;
    Context.g_CurrCamera.f4ViewportSize = float4(3, 3, 1.0 / 3.0, 1.0 / 3.0);
    Context.g_CurrCamera.mProj = float4x4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1);
    Context.g_PrevCamera = Context.g_CurrCamera;
    Context.g_TextureCurrDepth = {0.5, 0.5};
    Context.g_TexturePrevDepth = Context.g_TextureCurrDepth;
    Context.g_TAAAttribs.TemporalStabilityFactor = 15.0 / 16.0;
    return Context;
}

float4 ResolvePixel(TemporalContext Context, float2 Position)
{
    TemporalContext.FullScreenTriangleVSOutput Input = (TemporalContext.FullScreenTriangleVSOutput)0;
    Input.f4PixelPos = float4(Position, 0, 1);
    return Context.ComputeTemporalAccumulationPS(Input);
}

// Resolve a stationary 3x3 image with matching depth and uniform history.
export __extern_cpp float3 ResolveAt(float2 Position, float3 Center, float3 Neighbor, float3 History)
{
    TemporalContext Context = MakeContext();
    Context.g_TextureCurrColor = {Center, Neighbor};
    float4 PrevColor = float4(History, 15.0 / 16.0);
    Context.g_TexturePrevColor = {PrevColor, PrevColor};
    return ResolvePixel(Context, Position).rgb;
}

export __extern_cpp float3 Resolve(float3 Current, float3 Neighbor, float3 History)
{
    return ResolveAt(float2(1.5, 1.5), Current, Neighbor, History);
}

export __extern_cpp float DepthMatch(float2 Position, float Center, float Neighbor)
{
    TemporalContext Context = MakeContext();
    Context.g_TexturePrevDepth = {Center, Neighbor};
    return Context.ComputeDepthDisocclusion(Position, Position);
}

export __extern_cpp float ReprojectedDepthMatch(float4x4 CurrProj, float4x4 PrevProj, float CurrZ, float PrevZ)
{
    TemporalContext Context = MakeContext();
    Context.g_CurrCamera.mProj = CurrProj;
    Context.g_PrevCamera.mProj = PrevProj;
    float ReprojectedDepth = CameraZToDepth(CurrZ, PrevProj);
    float PrevDepth = CameraZToDepth(PrevZ, PrevProj);
    Context.g_TextureCurrDepth = {ReprojectedDepth, ReprojectedDepth};
    Context.g_TexturePrevDepth = {PrevDepth, PrevDepth};
    return Context.ComputeDepthDisocclusion(float2(1.5, 1.5), float2(1.5, 1.5));
}

export __extern_cpp float SampleHistory(float2 Position)
{
    TemporalContext Context = MakeContext();
    Context.g_TexturePrevColor.Center = float4(1, 1, 1, 1);
    return Context.SamplePrevColor(Position).x;
}

export __extern_cpp float4 ResolveFastMotion(bool SkipRejection)
{
    TemporalContext Context = MakeContext();
    Context.g_TextureMotion.Center = float2(0.25, 0);
    Context.g_TextureCurrColor.Center = float3(4, 2, 1);
    float4 PrevColor = float4(0, 0, 0, 0.5);
    Context.g_TexturePrevColor = {PrevColor, PrevColor};
    Context.g_TAAAttribs.TemporalStabilityFactor = 0.25;
    Context.g_TAAAttribs.SkipRejection = SkipRejection;
    return ResolvePixel(Context, float2(1.5, 1.5));
}
