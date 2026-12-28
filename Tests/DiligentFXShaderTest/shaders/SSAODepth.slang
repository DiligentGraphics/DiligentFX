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
#undef cbuffer
#undef Texture2D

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
