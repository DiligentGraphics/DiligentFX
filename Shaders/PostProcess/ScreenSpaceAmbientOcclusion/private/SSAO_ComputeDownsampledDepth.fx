#include "BasicStructures.fxh"
#include "SSAO_Common.fxh"
#include "FullScreenTriangleVSOutput.fxh"

cbuffer cbCameraAttribs
{
    CameraAttribs g_Camera;
}

Texture2D<float> g_TextureDepth;

// Interleave the corners spatially and visit all four in a four-frame cycle.
// Interleaved gradient noise shifts the pattern between tiles to avoid missing diagonal rails.
int2 GetOccluderOffset(int2 PixelCoord, uint Frame)
{
    float2 Tile = float2(PixelCoord >> 1);
    float Noise = frac(52.982 * frac(dot(Tile, float2(0.06711056, 0.00583715))));
    int Phase = int(4.0 * Noise);
    int2 Spatial = PixelCoord.yx ^ int2(Phase, Phase >> 1);
    int2 Temporal = int2(Frame, Frame ^ (Frame >> 1u));
    return (Spatial ^ Temporal) & 1;
}

float GetOccluderDepth(OcclusionDepthBlock Block, int2 PixelCoord, int2 ViewportSize)
{
    int2 Offset = GetOccluderOffset(PixelCoord, g_Camera.uiFrameIndex);
    float4 D = Block.Depths;
    float Selected = Offset.y != 0 ? (Offset.x != 0 ? D.w : D.z) : (Offset.x != 0 ? D.y : D.x);

    // Only switch samples if the closer pixel is flanked by matching background
    // depths. This keeps the regular sampling grid on slopes and ordinary edges.
    int2 Corner = GetFullResCoord(PixelCoord, ViewportSize);
    int2 SampleCoord = min(2 * PixelCoord + Offset, Corner);
    int2 Step = Corner - SampleCoord;
    bool CornerIsCloser = ClosestDepth(Selected, D.w) == D.w;
    int2 Outside = CornerIsCloser ? Corner + Step : SampleCoord - Step;
    float OutsideDepth = g_TextureDepth.Load(int3(clamp(Outside, int2(0, 0), ViewportSize - 1), 0));
    float BackgroundDepth = CornerIsCloser ? Selected : D.w;
    bool Thin = abs(Selected - D.w) > Block.Threshold && abs(BackgroundDepth - OutsideDepth) < Block.Threshold;
    return Thin ? Selected : Block.ReceiverDepth;
}

struct DepthOutput
{
    float ReceiverDepth : SV_Target0;
    float OccluderDepth : SV_Target1;
};

DepthOutput ComputeDownsampledDepthPS(in FullScreenTriangleVSOutput VSOut)
{
    int2 PixelCoord = int2(VSOut.f4PixelPos.xy);
    int2 ViewportSize = int2(g_Camera.f4ViewportSize.xy);
    OcclusionDepthBlock Block = LoadOcclusionDepthBlock(g_TextureDepth, PixelCoord, ViewportSize, g_Camera.mProj);

    DepthOutput Output;
    Output.ReceiverDepth = Block.ReceiverDepth;
    Output.OccluderDepth = GetOccluderDepth(Block, PixelCoord, ViewportSize);
    return Output;
}
