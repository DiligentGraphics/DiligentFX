#include "HLSLDefinitions.fxh"
#include "BasicStructures.fxh"
#include "PostFX_Common.fxh"

struct OcclusionTexture<T>
{
    T       Value;
    float3* MaxSample;
    float   Slope;
    float   StepU;
    float   StepDepth;

    T Load(int3 Coord) { return Value; }
};

extension OcclusionTexture<float>
{
    float SampleLevel(int Sampler, float2 UV, float Level)
    {
        if (MaxSample != nullptr)
        {
            *MaxSample = max(*MaxSample, float3(abs(UV - 0.5), Level));
        }
        return UV.x >= StepU ? StepDepth : Value + Slope * length(UV - 0.5);
    }
}

#define Texture2D OcclusionTexture
#include "SSAO_Common.fxh"

struct OcclusionContext
{
    CameraAttribs                     g_Camera;
    ScreenSpaceAmbientOcclusionAttribs g_SSAOAttribs;

#define cbuffer struct
#define SamplerState int
#define discard return 2.0 // Make an unexpected background discard fail the test.
#include "SSAO_ComputeAmbientOcclusion.fx"
#undef discard
#undef SamplerState
#undef cbuffer
};
#undef Texture2D

export __extern_cpp float HorizonAngle(float Cosine)
{
    OcclusionContext Context = (OcclusionContext)0;
    return Context.FastACos(Cosine);
}

OcclusionContext MakeOcclusionContext(float2 Size, float4x4 Proj, float Depth)
{
    OcclusionContext Context = (OcclusionContext)0;
    Context.g_Camera.f4ViewportSize = float4(Size, 1.0 / Size);
    Context.g_Camera.mProj = Proj;
    Context.g_Camera.mView = float4x4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1);
    Context.g_SSAOAttribs.EffectRadius = 1.0;
    Context.g_SSAOAttribs.RadiusMultiplier = 1.457;
    Context.g_SSAOAttribs.EffectFalloffRange = 0.615;
    Context.g_SSAOAttribs.DepthMIPSamplingOffset = 3.3;
    Context.g_SSAOAttribs.BitmaskThickness = 0.5;
    Context.g_TextureBlueNoise.Value = float2(0.25, 0.5);
    Context.g_TextureNormal.Value = float3(0, 0, -1);
#if SSAO_OPTION_HALF_RESOLUTION
    Context.g_TextureHalfDepth.Value = Depth;
#endif
    Context.g_TexturePrefilteredDepth.Value = Depth;
    Context.g_TexturePrefilteredDepth.StepU = 2.0;
    return Context;
}

float EvaluateVisibility(OcclusionContext Context, float2 Position)
{
    OcclusionContext.FullScreenTriangleVSOutput VSOut = (OcclusionContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(Position, 0, 1);
    return Context.ComputeAmbientOcclusionPS(VSOut);
}

// Record the largest UV offsets and the coarsest depth mip requested at the view center.
export __extern_cpp void SamplingExtent(float2 Size, float4x4 Proj, float3* MaxSample)
{
    OcclusionContext Context = MakeOcclusionContext(Size, Proj, CameraZToDepth(2.0, Proj));
    Context.g_TexturePrefilteredDepth.MaxSample = MaxSample;
    EvaluateVisibility(Context, 0.5 * float2(GetOcclusionSize(Size)));
}

// All taps stay in the receiver texel on a 45-degree slope. Only the half-resolution
// pyramid can hold a different occluder depth in that texel.
export __extern_cpp float SlopeVisibility(float Receiver, float Occluder, float4x4 Proj)
{
    OcclusionContext Context = MakeOcclusionContext(float2(64, 64), Proj, Receiver);
    Context.g_SSAOAttribs.EffectRadius = 0.04;
    Context.g_TextureNormal.Value = normalize(float3(1, 0, -1));
#if SSAO_OPTION_HALF_RESOLUTION
    Context.g_TexturePrefilteredDepth.Value = Occluder;
#endif
    return EvaluateVisibility(Context, float2(16.5, 16.5));
}

// Keep the same 513x513 AO grid in both resolution modes.
#if SSAO_OPTION_HALF_RESOLUTION
static const float2 ViewportSize = float2(1026, 1026);
#else
static const float2 ViewportSize = float2(513, 513);
#endif

// The orthographic aperture and depth range are both four units.
export __extern_cpp float ConeVisibility(float4x4 Proj, float Slope)
{
    OcclusionContext Context = MakeOcclusionContext(ViewportSize, Proj, 0.5);
    Context.g_TexturePrefilteredDepth.Slope = (DepthNearPlane - DepthFarPlane) * Slope;
    return EvaluateVisibility(Context, float2(256.5, 256.5));
}

// Sample a depth step to the right of the receiver.
float EvaluateStep(float4x4 Proj, float ReceiverX, float StepZ, float Falloff, float2 Noise)
{
    OcclusionContext Context = MakeOcclusionContext(ViewportSize, Proj, CameraZToDepth(2.0, Proj));
    Context.g_TextureBlueNoise.Value = Noise;
    Context.g_SSAOAttribs.EffectFalloffRange = Falloff;
    Context.g_TexturePrefilteredDepth.StepU = ReceiverX / 513.0 + 0.01;
    Context.g_TexturePrefilteredDepth.StepDepth = CameraZToDepth(StepZ, Proj);
    return EvaluateVisibility(Context, float2(ReceiverX, 256.5));
}

export __extern_cpp float StepVisibility(float4x4 Proj, float ReceiverX, float StepZ, float Falloff)
{
    return EvaluateStep(Proj, ReceiverX, StepZ, Falloff, float2(0.25, 0.5));
}
