#include "BasicStructures.fxh"
#include "FullScreenTriangleVSOutput.fxh"
#include "PostFX_Common.fxh"
#include "ScreenSpaceAmbientOcclusionStructures.fxh"
#include "SSAO_Common.fxh"

cbuffer cbCameraAttribs
{
    CameraAttribs g_Camera;
}

Texture2D<float>  g_TextureOcclusion;
Texture2D<float>  g_TextureDepth;
Texture2D<float>  g_TextureHistory;
Texture2D<float3> g_TextureNormal;

float LoadOcclusion(int2 PixelCoord, int MipLevel)
{
    return g_TextureOcclusion.Load(int3(PixelCoord, MipLevel));
}

float LoadDepth(int2 PixelCoord, int MipLevel)
{
    return g_TextureDepth.Load(int3(PixelCoord, MipLevel));
}

float LoadHistory(int2 PixelCoord)
{
    return g_TextureHistory.Load(int3(PixelCoord, 0));
}

float3 LoadNormalWS(int2 PixelCoord)
{
    int2 Coord = GetFullResCoord(PixelCoord, int2(g_Camera.f4ViewportSize.xy));
    return DecodePostFXUnitNormal(g_TextureNormal.Load(int3(Coord, 0)));
}

float ComputeResampledHistoryPS(in FullScreenTriangleVSOutput VSOut) : SV_Target0
{
    int2 PixelCoord = int2(VSOut.f4PixelPos.xy);
    float Depth = LoadDepth(PixelCoord, 0);
    float History = LoadHistory(PixelCoord);
    float AccumulationFactor = (History - 1.0) / float(SSAO_OCCLUSION_HISTORY_MAX_FRAMES_WITH_HISTORY_FIX);
    
    if (IsBackground(Depth) || AccumulationFactor >= 1.0)
        return LoadOcclusion(PixelCoord, 0);

    int2 OcclusionSize = GetOcclusionSize(g_Camera.f4ViewportSize.xy);
    int MipLevel = int(float(SSAO_HISTORY_MAX_MIP) * (1.0 - saturate(AccumulationFactor)));
    // Small viewports may have fewer mips than the history filter requests.
    MipLevel = min(MipLevel, int(log2(float(max(OcclusionSize.x, OcclusionSize.y)))));

    float3 PositionSS = float3(VSOut.f4PixelPos.xy * GetInvOcclusionSize(g_Camera.f4ViewportSize), Depth);
    float3 PositionVS = ScreenXYDepthToViewSpace(PositionSS, g_Camera.mProj);
    float3 NormalVS = mul(float4(LoadNormalWS(PixelCoord), 0.0), g_Camera.mView).xyz;
    float PlaneNormalFactor = 10.0 / (1.0 + DepthToCameraZ(Depth, g_Camera.mProj));

    for (; MipLevel > 0; --MipLevel)
    {
        // Odd dimensions round down at each mip. Map the receiver's UV to the actual texel grid.
        int2 MipSize = GetMipDimensions(OcclusionSize, MipLevel);
        int4 FetchCoords;
        float4 Weights;
        GetBilinearSamplingInfoUC(PositionSS.xy * float2(MipSize), MipSize, FetchCoords, Weights);

        int2 Coords[4];
        Coords[0] = FetchCoords.xy;
        Coords[1] = FetchCoords.zy;
        Coords[2] = FetchCoords.xw;
        Coords[3] = FetchCoords.zw;

        float2 InvMipSize = rcp(float2(MipSize));
        float OcclusionSum = 0.0;
        float WeightSum = 0.0;
        [unroll]
        for (int i = 0; i < 4; ++i)
        {
            int2 Coord = Coords[i];
            float2 Texcoord = (float2(Coord) + 0.5) * InvMipSize;
            float3 SamplePositionSS = float3(Texcoord, LoadDepth(Coord, MipLevel));
            float3 SamplePositionVS = ScreenXYDepthToViewSpace(SamplePositionSS, g_Camera.mProj);
            float Weight = Weights[i] * ComputeGeometryWeight(PositionVS, SamplePositionVS, NormalVS, PlaneNormalFactor);
            OcclusionSum += LoadOcclusion(Coord, MipLevel) * Weight;
            WeightSum += Weight;
        }

        if (WeightSum >= 0.995)
            return OcclusionSum / WeightSum;
    }

    // At mip zero the receiver is exactly at the center of its own texel.
    return LoadOcclusion(PixelCoord, 0);
}
