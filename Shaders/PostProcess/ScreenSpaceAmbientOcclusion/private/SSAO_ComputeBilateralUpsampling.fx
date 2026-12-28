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

float ComputeBilateralUpsamplingPS(in FullScreenTriangleVSOutput VSOut) : SV_Target0
{
    float2 Position = VSOut.f4PixelPos.xy;
    float Depth = g_TextureDepth.Load(int3(int2(Position), 0));
    if (IsBackground(Depth))
        return 1.0;

    float Z = DepthToCameraZ(Depth, g_Camera.mProj);
    float InvSigma = rcp(max(Z, 1e-6) * SSAO_BILATERAL_UPSAMPLING_DEPTH_SIGMA);

    int4 FetchCoords;
    float4 Weights;
    GetBilinearSamplingInfoUC(Position * 0.5, GetOcclusionSize(g_Camera.f4ViewportSize.xy), FetchCoords, Weights);

    int2 Coords[4];
    Coords[0] = FetchCoords.xy;
    Coords[1] = FetchCoords.zy;
    Coords[2] = FetchCoords.xw;
    Coords[3] = FetchCoords.zw;

    float OcclusionSum = 0.0;
    float WeightSum = 0.0;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        int2 Coord = Coords[i];
        float SampleZ = DepthToCameraZ(g_TextureHalfDepth.Load(int3(Coord, 0)), g_Camera.mProj);
        float Error = (SampleZ - Z) * InvSigma;
        float Weight = Weights[i] * exp(-0.5 * Error * Error);
        OcclusionSum += g_TextureOcclusion.Load(int3(Coord, 0)) * Weight;
        WeightSum += Weight;
    }

    // Thin foreground geometry may have no matching sample. Avoid borrowing background AO.
    return WeightSum > 1e-8 ? OcclusionSum / WeightSum : 1.0;
}
