#include "ScreenSpaceReflectionStructures.fxh"
#include "BasicStructures.fxh"
#include "SSR_Common.fxh"
#include "FullScreenTriangleVSOutput.fxh"

cbuffer cbCameraAttribs
{
    CameraAttribs g_Camera;
}

cbuffer cbScreenSpaceReflectionAttribs
{
    ScreenSpaceReflectionAttribs g_SSRAttribs;
}

Texture2D<float>  g_TextureDepth;
Texture2D<float3> g_TextureNormal;
Texture2D<float>  g_TextureRoughness;

Texture2D<float4> g_TextureRadiance;
Texture2D<float>  g_TextureVariance;

float LoadDepth(int2 PixelCoord)
{
    return g_TextureDepth.Load(int3(PixelCoord, 0));
}

float LoadRoughness(int2 PixelCoord)
{
    return g_TextureRoughness.Load(int3(PixelCoord, 0));
}

float3 LoadNormalWS(int2 PixelCoord)
{
    return DecodePostFXUnitNormal(g_TextureNormal.Load(int3(PixelCoord, 0)));
}

float4 LoadRadiance(int2 PixelCoord)
{
    return g_TextureRadiance.Load(int3(PixelCoord, 0));
}

float LoadVariance(int2 PixelCoord)
{
    return g_TextureVariance.Load(int3(PixelCoord, 0));
}

#if SSR_OPTION_HALF_RESOLUTION
Texture2D<float4> g_TextureGuide;

void AccumulateUpsampleTap(int2 Coord, float Weight, float3 NormalWS, float CameraZ, float InvDepthTolerance,
                           float Roughness, inout float4 ColorSum, inout float WeightSum)
{
    if (LoadVariance(Coord) < 0.0)
        return;

    float4 Guide = g_TextureGuide.Load(int3(Coord, 0));
    float SampleZ = DepthToCameraZ(GetGuideDepth(Guide, g_Camera.mProj), g_Camera.mProj);
    float3 SampleNormal = normalize(UnpackOctahedralNormal(Guide.xy));

    // Fade out a tap as soon as any one of the surface attributes stops matching.
    float DepthError     = abs(CameraZ - SampleZ) * InvDepthTolerance;
    float RoughnessError = abs(Roughness - GetGuideRoughness(Guide)) * 8.0;
    float NormalError    = (1.0 - dot(NormalWS, SampleNormal)) * 32.0;
    Weight *= saturate(1.0 - max(DepthError, max(RoughnessError, NormalError)));
    ColorSum  += Weight * LoadRadiance(Coord);
    WeightSum += Weight;
}
#else
void AccumulateBilateralTap(int2 PixelCoord, int2 Offset, float3 NormalWS, float CameraZ, float2 GradCamZ,
                            float Sigma, inout float4 ColorSum, inout float WeightSum)
{
    int2   Location         = ClampScreenCoord(PixelCoord + Offset, int2(g_Camera.f4ViewportSize.xy));
    float  SampledDepth     = LoadDepth(Location);
    float  SampledRoughness = LoadRoughness(Location);
    float4 SampledRadiance  = LoadRadiance(Location);
    float3 SampledNormalWS  = LoadNormalWS(Location);

    if (IsReflectionSample(SampledRoughness, SampledDepth, g_SSRAttribs.RoughnessThreshold))
    {
        float SampledCameraZ = DepthToCameraZ(SampledDepth, g_Camera.mProj);
        float WeightS = exp(-0.5 * dot(float2(Offset), float2(Offset)) / (Sigma * Sigma));
        float WeightZ = exp(-abs(CameraZ - SampledCameraZ) / (SSR_BILATERAL_SIGMA_DEPTH * (abs(dot(float2(Offset), GradCamZ)) + 1e-6)));
        float WeightN = pow(max(0.0, dot(NormalWS, SampledNormalWS)), SSR_BILATERAL_SIGMA_NORMAL);
        float Weight = WeightS * WeightN * WeightZ;

        WeightSum += Weight;
        ColorSum  += Weight * SampledRadiance;
    }
}
#endif

SSR_ATTRIBUTE_EARLY_DEPTH_STENCIL
float4 ComputeBilateralCleanupPS(in FullScreenTriangleVSOutput VSOut) : SV_Target0
{
    int2 PixelCoord = int2(VSOut.f4PixelPos.xy);

    float  Roughness = LoadRoughness(PixelCoord);
    float3 NormalWS  = LoadNormalWS(PixelCoord);
    float  Depth     = LoadDepth(PixelCoord);
    float  CameraZ   = DepthToCameraZ(Depth, g_Camera.mProj);
    float2 GradCamZ  = float2(ddx(CameraZ), ddy(CameraZ));

#if SSR_OPTION_HALF_RESOLUTION
    // A valid half-resolution receiver can share its cell with a back-facing pixel.
    float2 UV = VSOut.f4PixelPos.xy * g_Camera.f4ViewportSize.zw;
    float3 PositionVS = ScreenXYDepthToViewSpace(float3(UV, Depth), g_Camera.mProj);
    float3 NormalVS = mul(float4(NormalWS, 0.0), g_Camera.mView).xyz;
    if (dot(NormalVS, GetViewDirectionVS(PositionVS, g_Camera.mProj)) <= 0.0)
        return float4(0.0, 0.0, 0.0, 0.0);

    // Allow for the local slope over the four taps, limiting the tolerance at silhouettes.
    float DepthTolerance    = clamp(3.0 * (abs(GradCamZ.x) + abs(GradCamZ.y)), 0.025 * abs(CameraZ), 0.08 * abs(CameraZ));
    float InvDepthTolerance = rcp(max(DepthTolerance, FLT_MIN));

    // Each pixel center is a quarter texel from its half-resolution cell center
    // on each axis. Parity selects the neighbor, with weights of 3/4 and 1/4.
    int2 Center   = PixelCoord >> 1;
    int2 Offset   = (PixelCoord & 1) * 2 - 1;
    int2 Neighbor = ClampScreenCoord(Center + Offset, GetReflectionDimensions(g_Camera.f4ViewportSize.xy));

    float4 ColorSum = float4(0.0, 0.0, 0.0, 0.0);
    float WeightSum = 0.0;
    AccumulateUpsampleTap(Center,                     9.0 / 16.0, NormalWS, CameraZ, InvDepthTolerance, Roughness, ColorSum, WeightSum);
    AccumulateUpsampleTap(int2(Neighbor.x, Center.y), 3.0 / 16.0, NormalWS, CameraZ, InvDepthTolerance, Roughness, ColorSum, WeightSum);
    AccumulateUpsampleTap(int2(Center.x, Neighbor.y), 3.0 / 16.0, NormalWS, CameraZ, InvDepthTolerance, Roughness, ColorSum, WeightSum);
    AccumulateUpsampleTap(Neighbor,                   1.0 / 16.0, NormalWS, CameraZ, InvDepthTolerance, Roughness, ColorSum, WeightSum);
    float4 RadianceResult = ColorSum / max(WeightSum, 1.0e-3);
#else
    // A derivative across a silhouette can make the filter accept the depth jump itself.
    float MaxDepthGradient = 0.02 * abs(CameraZ);
    GradCamZ = clamp(GradCamZ, -MaxDepthGradient, MaxDepthGradient);

    float Variance = LoadVariance(PixelCoord);
    float RoughnessTarget = saturate(float(SSR_BILATERAL_ROUGHNESS_FACTOR) * Roughness);
    float Radius = lerp(0.0, Variance > SSS_BILATERAL_VARIANCE_ESTIMATE_THRESHOLD ? 2.0 : 0.0, RoughnessTarget);
    float Sigma = g_SSRAttribs.BilateralCleanupSpatialSigmaFactor;
    int EffectiveRadius = int(min(2.0 * Sigma, Radius));
    float4 RadianceResult = LoadRadiance(PixelCoord);

    if (Variance > SSR_BILATERAL_VARIANCE_EXIT_THRESHOLD && EffectiveRadius > 0)
    {
        float4 ColorSum = float4(0.0, 0.0, 0.0, 0.0);
        float WeightSum = 0.0f;
        // Unroll three taps at a time for the common 3x3 kernel to overlap texture reads.
        if (EffectiveRadius == 1)
        {
            [loop]
            for (int x = -1; x <= 1; x++)
            {
                AccumulateBilateralTap(PixelCoord, int2(x, -1), NormalWS, CameraZ, GradCamZ, Sigma, ColorSum, WeightSum);
                AccumulateBilateralTap(PixelCoord, int2(x,  0), NormalWS, CameraZ, GradCamZ, Sigma, ColorSum, WeightSum);
                AccumulateBilateralTap(PixelCoord, int2(x,  1), NormalWS, CameraZ, GradCamZ, Sigma, ColorSum, WeightSum);
            }
        }
        else
        {
            for (int x = -EffectiveRadius; x <= EffectiveRadius; x++)
            {
                for (int y = -EffectiveRadius; y <= EffectiveRadius; y++)
                {
                    AccumulateBilateralTap(PixelCoord, int2(x, y), NormalWS, CameraZ, GradCamZ, Sigma, ColorSum, WeightSum);
                }
            }
        }

        RadianceResult = ColorSum / max(WeightSum, 1.0e-6f);
    }
#endif

    // Composition applies confidence once. Recover straight radiance before fading in SSR.
    float3 Radiance = RadianceResult.a > 0.0 ? min(RadianceResult.rgb / RadianceResult.a, SSR_FLOAT16_MAX) : float3(0.0, 0.0, 0.0);
    return float4(Radiance, RadianceResult.a * g_SSRAttribs.AlphaInterpolation);
}
