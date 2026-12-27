#include "SSAO_Common.fxh"
#include "BasicStructures.fxh"
#include "ScreenSpaceAmbientOcclusionStructures.fxh"
#include "FullScreenTriangleVSOutput.fxh"
#include "PostFX_Common.fxh"

cbuffer cbCameraAttribs
{
    CameraAttribs g_Camera;
}

cbuffer cbScreenSpaceAmbientOcclusionAttribs
{
    ScreenSpaceAmbientOcclusionAttribs g_SSAOAttribs;
}

Texture2D<float> g_SourceDepth;

float LoadDepthViewSpace(int2 Location, int2 Offset, int3 MipInfo)
{
    return DepthToCameraZ(LoadSourceMip(g_SourceDepth, Location + Offset, MipInfo), g_Camera.mProj);
}

float2 GetWeightedDepth(float Depth, float MinDepth, float2 Falloff)
{
    float Weight = saturate(abs(MinDepth - Depth) * Falloff.x + Falloff.y);
    return float2(Weight * Depth, Weight);
}

float2 SumWeightedDepths2x2(float4 Depth, float MinDepth, float2 Falloff)
{
    float2 Sum = GetWeightedDepth(Depth.x, MinDepth, Falloff);
    Sum += GetWeightedDepth(Depth.y, MinDepth, Falloff);
    Sum += GetWeightedDepth(Depth.z, MinDepth, Falloff);
    Sum += GetWeightedDepth(Depth.w, MinDepth, Falloff);
    return Sum;
}

float2 SumWeightedDepthsOdd(int2 Position, int3 MipInfo, float4 Depth, float MinDepth, float2 Falloff)
{
    bool IsWidthOdd  = (MipInfo.x & 1) != 0;
    bool IsHeightOdd = (MipInfo.y & 1) != 0;

    // An odd source dimension extends every filter footprint along that axis.
    // Include all extra samples in the minimum before computing any weights.
    float2 ExtraColumn = float2(0.0, 0.0);
    float2 ExtraRow    = float2(0.0, 0.0);
    float  Corner      = 0.0;
    if (IsWidthOdd)
    {
        ExtraColumn = float2(LoadDepthViewSpace(Position, int2(2, 0), MipInfo),
                             LoadDepthViewSpace(Position, int2(2, 1), MipInfo));
        MinDepth = min(MinDepth, min(ExtraColumn.x, ExtraColumn.y));
    }
    if (IsHeightOdd)
    {
        ExtraRow = float2(LoadDepthViewSpace(Position, int2(0, 2), MipInfo),
                          LoadDepthViewSpace(Position, int2(1, 2), MipInfo));
        MinDepth = min(MinDepth, min(ExtraRow.x, ExtraRow.y));
    }
    if (IsWidthOdd && IsHeightOdd)
    {
        Corner = LoadDepthViewSpace(Position, int2(2, 2), MipInfo);
        MinDepth = min(MinDepth, Corner);
    }

    float2 Sum = SumWeightedDepths2x2(Depth, MinDepth, Falloff);
    if (IsWidthOdd)
    {
        Sum += GetWeightedDepth(ExtraColumn.x, MinDepth, Falloff);
        Sum += GetWeightedDepth(ExtraColumn.y, MinDepth, Falloff);
    }
    if (IsHeightOdd)
    {
        Sum += GetWeightedDepth(ExtraRow.x, MinDepth, Falloff);
        Sum += GetWeightedDepth(ExtraRow.y, MinDepth, Falloff);
    }
    if (IsWidthOdd && IsHeightOdd)
    {
        Sum += GetWeightedDepth(Corner, MinDepth, Falloff);
    }
    return Sum;
}

float ComputeFilteredDepth(int2 Position, int3 MipInfo)
{
    float4 Depth = float4(LoadDepthViewSpace(Position, int2(0, 0), MipInfo),
                          LoadDepthViewSpace(Position, int2(0, 1), MipInfo),
                          LoadDepthViewSpace(Position, int2(1, 0), MipInfo),
                          LoadDepthViewSpace(Position, int2(1, 1), MipInfo));
    float MinDepth = min(min(Depth.x, Depth.y), min(Depth.z, Depth.w));

    float  DepthRangeScaleFactor = 0.75; // Chosen empirically.
    float  EffectRadius          = DepthRangeScaleFactor * g_SSAOAttribs.EffectRadius * g_SSAOAttribs.RadiusMultiplier;
    float  FalloffRange          = g_SSAOAttribs.EffectFalloffRange * EffectRadius;
    float2 Falloff               = float2(-1.0 / FalloffRange, (EffectRadius - FalloffRange) / FalloffRange + 1.0);

    // Keep the common 2x2 case separate so the shader can skip all extra taps.
    float2 Sum;
    [branch]
    if ((MipInfo.x & 1) == 0 && (MipInfo.y & 1) == 0)
    {
        Sum = SumWeightedDepths2x2(Depth, MinDepth, Falloff);
    }
    else
    {
        Sum = SumWeightedDepthsOdd(Position, MipInfo, Depth, MinDepth, Falloff);
    }
    return Sum.x / Sum.y;
}

float ComputePrefilteredDepthBufferPS(in FullScreenTriangleVSOutput VSOut) : SV_Target0
{
    int3  MipInfo          = GetSourceMipInfo(g_SourceDepth, VSOut.uInstID);
    int2  RemappedPosition = int2(2.0 * floor(VSOut.f4PixelPos.xy));
    float FilteredDepth    = ComputeFilteredDepth(RemappedPosition, MipInfo);
    return saturate(CameraZToDepth(FilteredDepth, g_Camera.mProj));
}
