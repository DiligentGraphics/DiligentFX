#include "SSAO_Common.fxh"
#include "PostFX_Common.fxh"
#include "BasicStructures.fxh"
#include "ScreenSpaceAmbientOcclusionStructures.fxh"
#include "FullScreenTriangleVSOutput.fxh"

cbuffer cbCameraAttribs
{
    CameraAttribs g_Camera;
}

Texture2D<float> g_TextureDepth;
Texture2D<float> g_TextureHalfDepth;
Texture2D<float> g_TextureOcclusion;

float UpsampleOcclusionOnSlope(int2 Pixel, float Depth, float4 Depths, float4 Occlusion)
{
    float Threshold = GetOcclusionDepthThreshold(Depth, g_Camera.mProj);

    // On steep slopes LoadOcclusionDepth keeps the bottom-right pixel of each 2x2 block.
    // Pixel parity selects the tap opposite the top-left tap across the missing pixel.
    bool EvenX = (Pixel.x & 1) == 0;
    bool EvenY = (Pixel.y & 1) == 0;
    float OppositeDepth     = EvenY ? (EvenX ? Depths.w : Depths.z) : (EvenX ? Depths.y : Depths.x);
    float OppositeOcclusion = EvenY ? (EvenX ? Occlusion.w : Occlusion.z) : (EvenX ? Occlusion.y : Occlusion.x);

    // Device depth varies linearly across a projected plane. Only interpolate if
    // the midpoint agrees with the full-resolution depth.
    if (abs(0.5 * (Depths.x + OppositeDepth) - Depth) < Threshold)
        return 0.5 * (Occlusion.x + OppositeOcclusion);

    // At an even row and column, both diagonals straddle the pixel.
    if (EvenX && EvenY && abs(0.5 * (Depths.y + Depths.z) - Depth) < Threshold)
        return 0.5 * (Occlusion.y + Occlusion.z);

    // At a silhouette, check whether the slope continues on either side alone.
    int2 Step = 1 - (Pixel & 1);
    int2 MaxCoord = int2(g_Camera.f4ViewportSize.xy) - 1;
    float NextDepth = g_TextureDepth.Load(int3(min(Pixel + 2 * Step, MaxCoord), 0));
    if (abs(0.5 * (Depth + NextDepth) - OppositeDepth) < Threshold)
        return OppositeOcclusion;

    float PrevDepth = g_TextureDepth.Load(int3(max(Pixel - 2 * Step, int2(0, 0)), 0));
    if (abs(0.5 * (Depth + PrevDepth) - Depths.x) < Threshold)
        return Occlusion.x;

    // Avoid borrowing background occlusion for thin foreground geometry.
    return 1.0;
}

float ComputeBilateralUpsamplingPS(in FullScreenTriangleVSOutput VSOut) : SV_Target0
{
    float2 Position = VSOut.f4PixelPos.xy;
    float Depth = g_TextureDepth.Load(int3(int2(Position), 0));
    if (IsBackground(Depth))
        return 1.0;

    float Z = DepthToCameraZ(Depth, g_Camera.mProj);
    // Fold sqrt(log2(e) / 2) into the scale once per pixel so exp(-x^2 / 2) becomes exp2(-(0.8493218 * x)^2).
    float GaussianScale = (0.8493218 / SSAO_BILATERAL_UPSAMPLING_DEPTH_SIGMA) / max(Z, 1e-6);

    int4 FetchCoords;
    float4 Weights;
    GetBilinearSamplingInfoUC(Position * 0.5, GetOcclusionSize(g_Camera.f4ViewportSize.xy), FetchCoords, Weights);

    int2 Coords[4];
    Coords[0] = FetchCoords.xy;
    Coords[1] = FetchCoords.zy;
    Coords[2] = FetchCoords.xw;
    Coords[3] = FetchCoords.zw;

    float4 Depths;
    float4 Occlusion;
    float OcclusionSum = 0.0;
    float WeightSum = 0.0;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        int2 Coord = Coords[i];
        Depths[i] = g_TextureHalfDepth.Load(int3(Coord, 0));
        Occlusion[i] = g_TextureOcclusion.Load(int3(Coord, 0));
        float SampleZ = DepthToCameraZ(Depths[i], g_Camera.mProj);
        float Error = (SampleZ - Z) * GaussianScale;
        float Weight = Weights[i] * exp2(-Error * Error);
        OcclusionSum += Occlusion[i] * Weight;
        WeightSum += Weight;
    }

    [branch]
    if (WeightSum > SSAO_BILATERAL_UPSAMPLING_MIN_WEIGHT_SUM)
        return OcclusionSum / WeightSum;

    return UpsampleOcclusionOnSlope(int2(Position), Depth, Depths, Occlusion);
}
