#include "HLSLDefinitions.fxh"
#include "BasicStructures.fxh"
#include "PostFX_Common.fxh"

struct TestTexture<T>
{
    T* Data;
    int Width;

    T Load(int3 Coord)
    {
        return Data[Coord.y * Width + Coord.x];
    }
};

#define Texture2D TestTexture
#include "SSAO_Common.fxh"

#define cbuffer struct
struct DownsamplingContext
{
    CameraAttribs g_Camera;

#include "SSAO_ComputeDownsampledDepth.fx"
};

struct UpsamplingContext
{
    CameraAttribs g_Camera;

#include "SSAO_ComputeBilateralUpsampling.fx"
};

struct TemporalContext
{
    CameraAttribs                     g_CurrCamera;
    CameraAttribs                     g_PrevCamera;
    ScreenSpaceAmbientOcclusionAttribs g_SSAOAttribs;

#include "SSAO_ComputeTemporalAccumulation.fx"
};
#undef cbuffer
#undef Texture2D

// Reproject the first pixel of a 2x2 AO buffer.
float2 RunTemporalOcclusion(float2 PrevLocation, float ReprojectedDepth, float PrevDepth, bool Reset,
                            float4x4 Proj, float StabilityFactor, float PrevHistory, float2 CurrentAO, float PreviousAO)
{
    TemporalContext Context = (TemporalContext)0;
    Context.g_CurrCamera.f4ViewportSize = float4(4, 4, 0.25, 0.25);
    Context.g_PrevCamera.mProj = Proj;
    Context.g_SSAOAttribs.ResetAccumulation = Reset;
    Context.g_SSAOAttribs.TemporalStabilityFactor = StabilityFactor;

    float CurrAO[4] = {CurrentAO.x, CurrentAO.y, CurrentAO.y, CurrentAO.x};
    float PrevAO[4] = {PreviousAO, PreviousAO, PreviousAO, PreviousAO};
    float History[4] = {PrevHistory, PrevHistory, PrevHistory, PrevHistory};
    float CurrDepths[16];
    float PrevDepths[16];
    float2 Motion[16];
    for (int i = 0; i < 16; ++i)
    {
        CurrDepths[i] = ReprojectedDepth;
        PrevDepths[i] = PrevDepth;
        Motion[i] = (0.5 - PrevLocation) / (2.0 * F3NDC_XYZ_TO_UVD_SCALE.xy);
    }
    Context.g_TextureCurrOcclusion = {&CurrAO[0], 2};
    Context.g_TexturePrevOcclusion = {&PrevAO[0], 2};
    Context.g_TextureHistory = {&History[0], 2};
    Context.g_TextureCurrDepth = {&CurrDepths[0], 4};
    Context.g_TexturePrevDepth = {&PrevDepths[0], 4};
    Context.g_TextureMotion = {&Motion[0], 4};

    TemporalContext.FullScreenTriangleVSOutput VSOut = (TemporalContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(0.5, 0.5, 0, 1);
    TemporalContext.PSOutput Output = Context.ComputeTemporalAccumulationPS(VSOut);
    return float2(Output.Occlusion, Output.History);
}

// Keep the old AO inside the current neighborhood range so clipping cannot hide an invalid reprojection.
export __extern_cpp float2 TemporalOcclusion(float2 PrevLocation, float ReprojectedDepth, float PrevDepth, bool Reset,
                                            float4x4 Proj, float StabilityFactor, float PrevHistory)
{
    return RunTemporalOcclusion(PrevLocation, ReprojectedDepth, PrevDepth, Reset, Proj,
                                StabilityFactor, PrevHistory, float2(0.25, 0.75), 0.5);
}

export __extern_cpp float2 UniformTemporalOcclusion(float CurrentAO, float PreviousAO, float4x4 Proj)
{
    return RunTemporalOcclusion(float2(0.5, 0.5), 0.5, 0.5, false, Proj,
                                15.0 / 16.0, 15.0, float2(CurrentAO, CurrentAO), PreviousAO);
}

// Expose one history mip. Unexpected AO loads return a value outside the valid range.
struct HistoryTexture<T>
{
    T Value;
    T* Data;
    int3 MipInfo; // Width, height and level of the supplied mip.

    T Load(int3 Coord)
    {
        if (Data == nullptr || Coord.z != MipInfo.z || any(Coord.xy < 0) || any(Coord.xy >= MipInfo.xy))
            return Value;
        return Data[Coord.y * MipInfo.x + Coord.x];
    }
};

struct ResamplingContext
{
    CameraAttribs g_Camera;

#define cbuffer struct
#define Texture2D HistoryTexture
#define SSAO_HISTORY_MAX_MIP (SSAO_DEPTH_HISTORY_CONVOLUTED_MAX_MIP - 1)
#include "SSAO_ComputeResampledHistory.fx"
#undef SSAO_HISTORY_MAX_MIP
#undef Texture2D
#undef cbuffer
};

// A front-facing plane gives every tap unit geometry weight.
export __extern_cpp float ResampleHistory(int2 Pixel, int2 Size, float History, float4x4 Proj, int3 MipInfo, float* Occlusion)
{
    ResamplingContext Context = (ResamplingContext)0;
    Context.g_Camera.f4ViewportSize = float4(float2(Size), 1.0 / float2(Size));
    Context.g_Camera.mProj = Proj;
    Context.g_Camera.mView = float4x4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1);
    Context.g_TextureDepth.Value = 0.5;
    Context.g_TextureHistory.Value = History;
    Context.g_TextureNormal.Value = float3(0, 0, -1);
    Context.g_TextureOcclusion = {-1.0, Occlusion, MipInfo};

    ResamplingContext.FullScreenTriangleVSOutput VSOut = (ResamplingContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(float2(Pixel) + 0.5, 0, 1);
    return Context.ComputeResampledHistoryPS(VSOut);
}

// Return both render targets from the half-resolution downsampling pass.
export __extern_cpp float2 DownsampleDepth(int2 Pixel, int2 Size, float* Depth, uint Frame, float4x4 Proj)
{
    DownsamplingContext Context;
    Context.g_Camera = (CameraAttribs)0;
    Context.g_Camera.f4ViewportSize = float4(float2(Size), 1.0 / float2(Size));
    Context.g_Camera.mProj = Proj;
    Context.g_Camera.uiFrameIndex = Frame;
    Context.g_TextureDepth = {Depth, Size.x};

    DownsamplingContext.FullScreenTriangleVSOutput VSOut = (DownsamplingContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(float2(Pixel) + 0.5, 0, 1);
    DownsamplingContext.DepthOutput Output = Context.ComputeDownsampledDepthPS(VSOut);
    return float2(Output.ReceiverDepth, Output.OccluderDepth);
}

export __extern_cpp float DownsampleViewZ(float LeftZ, float RightZ, float4x4 Proj)
{
    float Left = CameraZToDepth(LeftZ, Proj);
    float Right = CameraZToDepth(RightZ, Proj);
    float Data[4] = {Left, Right, Left, Right};
    TestTexture<float> Depth = {&Data[0], 2};
    return DepthToCameraZ(LoadOcclusionDepth(Depth, int2(0, 0), int2(2, 2), Proj), Proj);
}

// Downsample a 6x6 depth patch and reconstruct one pixel from the supplied 3x3 AO.
export __extern_cpp float UpsampleOcclusion(int2 Pixel, float* Depth, float* Occlusion, float4x4 Proj)
{
    UpsamplingContext Context;
    Context.g_Camera = (CameraAttribs)0;
    Context.g_Camera.f4ViewportSize = float4(6, 6, 1.0 / 6.0, 1.0 / 6.0);
    Context.g_Camera.mProj = Proj;
    Context.g_TextureDepth = {Depth, 6};
    Context.g_TextureOcclusion = {Occlusion, 3};

    float HalfDepth[9];
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x)
            HalfDepth[3 * y + x] = LoadOcclusionDepth(Context.g_TextureDepth, int2(x, y), int2(6, 6), Proj);
    Context.g_TextureHalfDepth = {&HalfDepth[0], 3};

    UpsamplingContext.FullScreenTriangleVSOutput VSOut = (UpsamplingContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(float2(Pixel) + 0.5, 0, 1);
    return Context.ComputeBilateralUpsamplingPS(VSOut);
}

struct ConstantTexture<T>
{
    T       Value;
    float3* MaxSample;

    T Load(int3 Coord) { return Value; }
    T SampleLevel(int Sampler, float2 UV, float Level)
    {
        if (MaxSample != nullptr)
        {
            *MaxSample = max(*MaxSample, float3(abs(UV - 0.5), Level));
        }
        return Value;
    }
};

struct OcclusionContext
{
    CameraAttribs                     g_Camera;
    ScreenSpaceAmbientOcclusionAttribs g_SSAOAttribs;

#define cbuffer struct
#define Texture2D ConstantTexture
#define SamplerState int
#define SSAO_ALGORITHM SSAO_ALGORITHM_VBAO
#define discard return 2.0 // Make an unexpected background discard fail the test.
#include "SSAO_ComputeAmbientOcclusion.fx"
#undef discard
#undef SSAO_ALGORITHM
#undef SamplerState
#undef Texture2D
#undef cbuffer
};

export __extern_cpp float HorizonAngle(float Cosine)
{
    OcclusionContext Context = (OcclusionContext)0;
    return Context.FastACos(Cosine);
}

OcclusionContext MakeOcclusionContext(float2 Size, float4x4 Proj)
{
    OcclusionContext Context = (OcclusionContext)0;
    Context.g_Camera.f4ViewportSize = float4(Size, 1.0 / Size);
    Context.g_Camera.mProj = Proj;
    Context.g_Camera.mView = float4x4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1);
    Context.g_SSAOAttribs.RadiusMultiplier = 1.457;
    Context.g_SSAOAttribs.EffectFalloffRange = 0.615;
    Context.g_SSAOAttribs.DepthMIPSamplingOffset = 3.3;
    Context.g_SSAOAttribs.BitmaskThickness = 0.5;
    Context.g_TextureBlueNoise.Value = float2(0.25, 0.5);
    return Context;
}

// Record the largest UV offsets and the coarsest depth mip requested at the view center.
export __extern_cpp void SamplingExtent(float2 Size, float4x4 Proj, float3* MaxSample)
{
    OcclusionContext Context = MakeOcclusionContext(Size, Proj);
    Context.g_SSAOAttribs.EffectRadius = 1.0;
    Context.g_TextureNormal.Value = float3(0, 0, -1);
    Context.g_TextureHalfDepth.Value = CameraZToDepth(2.0, Proj);
    Context.g_TexturePrefilteredDepth.Value = Context.g_TextureHalfDepth.Value;
    Context.g_TexturePrefilteredDepth.MaxSample = MaxSample;

    OcclusionContext.FullScreenTriangleVSOutput VSOut = (OcclusionContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(0.5 * float2(GetOcclusionSize(Size)), 0, 1);
    Context.ComputeAmbientOcclusionPS(VSOut);
}

// The sample radius keeps both taps in one texel of a 45-degree plane.
export __extern_cpp float BitmaskVisibility(float Receiver, float Occluder, float4x4 Proj)
{
    OcclusionContext Context = MakeOcclusionContext(float2(64, 64), Proj);
    Context.g_SSAOAttribs.EffectRadius = 0.04;
    Context.g_TextureNormal.Value = normalize(float3(1, 0, -1));
    Context.g_TextureHalfDepth.Value = Receiver;
    Context.g_TexturePrefilteredDepth.Value = Occluder;

    OcclusionContext.FullScreenTriangleVSOutput VSOut = (OcclusionContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(16.5, 16.5, 0, 1);
    return Context.ComputeAmbientOcclusionPS(VSOut);
}
