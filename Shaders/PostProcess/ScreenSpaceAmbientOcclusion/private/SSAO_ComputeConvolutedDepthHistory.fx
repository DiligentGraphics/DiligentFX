#include "SSAO_Common.fxh"
#include "PostFX_Common.fxh"
#include "FullScreenTriangleVSOutput.fxh"

Texture2D<float> g_SourceHistory;
Texture2D<float> g_SourceDepth;

struct PSOutput
{
    float History : SV_Target0;
    float Depth   : SV_Target1;
};

float ComputeAverage(in float SampledValues[9], uint Count)
{
    float Result = 0.0f;
    for (uint Idx = 0u; Idx < Count; Idx++)
        Result += SampledValues[Idx];
    
    return Result / float(Count);
}

void ArrayAppend(float Element, inout float Array[9], inout uint Index)
{
    Array[Index] = Element;
    Index++;
}

float ComputeAverageForTexture(Texture2D<float> Source, int2 RemappedPosition, int3 MipInfo)
{
    uint SampleCount = 0u;
    float SampledPixels[9];
    ArrayAppend(LoadSourceMip(Source, RemappedPosition + int2(0, 0), MipInfo), SampledPixels, SampleCount);
    ArrayAppend(LoadSourceMip(Source, RemappedPosition + int2(0, 1), MipInfo), SampledPixels, SampleCount);
    ArrayAppend(LoadSourceMip(Source, RemappedPosition + int2(1, 0), MipInfo), SampledPixels, SampleCount);
    ArrayAppend(LoadSourceMip(Source, RemappedPosition + int2(1, 1), MipInfo), SampledPixels, SampleCount);

    bool IsWidthOdd  = (MipInfo.x & 1) != 0;
    bool IsHeightOdd = (MipInfo.y & 1) != 0;
    
    if (IsWidthOdd)
    {
        ArrayAppend(LoadSourceMip(Source, RemappedPosition + int2(2, 0), MipInfo), SampledPixels, SampleCount);
        ArrayAppend(LoadSourceMip(Source, RemappedPosition + int2(2, 1), MipInfo), SampledPixels, SampleCount);
    }
    
    if (IsHeightOdd)
    {
        ArrayAppend(LoadSourceMip(Source, RemappedPosition + int2(0, 2), MipInfo), SampledPixels, SampleCount);
        ArrayAppend(LoadSourceMip(Source, RemappedPosition + int2(1, 2), MipInfo), SampledPixels, SampleCount);
    }
    
    if (IsWidthOdd && IsHeightOdd)
    {
        ArrayAppend(LoadSourceMip(Source, RemappedPosition + int2(2, 2), MipInfo), SampledPixels, SampleCount);
    }

    return ComputeAverage(SampledPixels, SampleCount);
}

PSOutput ComputeConvolutedDepthHistoryPS(in FullScreenTriangleVSOutput VSOut)
{
    // Both render targets use the same mip dimensions.
    int3 MipInfo          = GetSourceMipInfo(g_SourceDepth, VSOut.uInstID);
    int2 RemappedPosition = int2(2.0 * floor(VSOut.f4PixelPos.xy));

    PSOutput Output;
    Output.History = ComputeAverageForTexture(g_SourceHistory, RemappedPosition, MipInfo);
    Output.Depth   = ComputeAverageForTexture(g_SourceDepth, RemappedPosition, MipInfo);
    return Output;
}
