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

    // Sample the other side of the closer pixel along the same direction.
    int2 Corner = GetFullResCoord(PixelCoord, ViewportSize);
    int2 SampleCoord = min(2 * PixelCoord + Offset, Corner);
    int2 Step = Corner - SampleCoord;
    float ForegroundDepth = ClosestDepth(Selected, D.w);
    bool CornerIsCloser = ForegroundDepth == D.w;
    int2 Outside = CornerIsCloser ? Corner + Step : SampleCoord - Step;
    float OutsideDepth = g_TextureDepth.Load(int3(clamp(Outside, int2(0, 0), ViewportSize - 1), 0));

    // A thin occluder must be closer than both neighbors. Their depths may differ on a slope.
    float NearestNeighborDepth = ClosestDepth(CornerIsCloser ? Selected : D.w, OutsideDepth);
    float Separation = (ForegroundDepth - NearestNeighborDepth) * (DepthNearPlane - DepthFarPlane);
    return Separation > Block.Threshold ? Selected : Block.ReceiverDepth;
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
    Output.OccluderDepth = QuantizeOcclusionDepth(GetOccluderDepth(Block, PixelCoord, ViewportSize));
    return Output;
}
