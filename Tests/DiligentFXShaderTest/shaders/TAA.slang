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
    float4 SampleLevel(int Sampler, float2 UV, float Level) { return Center; }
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

// Resolve the center of a stationary 3x3 neighborhood with matching depth and uniform history.
export __extern_cpp float3 Resolve(float3 Current, float3 Neighbor, float3 History)
{
    TemporalContext Context = (TemporalContext)0;
    Context.g_CurrCamera.f4ViewportSize = float4(3, 3, 1.0 / 3.0, 1.0 / 3.0);
    Context.g_CurrCamera.mProj = float4x4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1);
    Context.g_PrevCamera = Context.g_CurrCamera;
    Context.g_TextureCurrDepth = {0.5, 0.5};
    Context.g_TexturePrevDepth = Context.g_TextureCurrDepth;
    Context.g_TextureCurrColor = {Current, Neighbor};
    Context.g_TexturePrevColor.Center = float4(History, 15.0 / 16.0);
    Context.g_TAAAttribs.TemporalStabilityFactor = 15.0 / 16.0;

    TemporalContext.FullScreenTriangleVSOutput Input = (TemporalContext.FullScreenTriangleVSOutput)0;
    Input.f4PixelPos = float4(1.5, 1.5, 0, 1);
    return Context.ComputeTemporalAccumulationPS(Input).rgb;
}
