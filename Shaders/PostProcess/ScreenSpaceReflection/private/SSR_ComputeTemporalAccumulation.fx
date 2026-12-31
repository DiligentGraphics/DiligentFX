#include "ScreenSpaceReflectionStructures.fxh"
#include "SSR_InternalAttribs.fxh"
#include "SSR_Common.fxh"
#include "BasicStructures.fxh"
#include "FullScreenTriangleVSOutput.fxh"

cbuffer cbCameraAttribs
{
    CameraAttribs g_CurrCamera;
    CameraAttribs g_PrevCamera;
}

cbuffer cbScreenSpaceReflectionAttribs
{
    ScreenSpaceReflectionAttribs g_SSRAttribs;
    SSRInternalAttribs           g_SSRInternalAttribs;
}

Texture2D<float2> g_TextureMotion;
Texture2D<float>  g_TextureHitDepth;

Texture2D<float>  g_TextureCurrDepth;
Texture2D<float4> g_TextureCurrRadiance;
Texture2D<float>  g_TextureCurrVariance;

Texture2D<float>  g_TexturePrevDepth;
Texture2D<float4> g_TexturePrevRadiance;
Texture2D<float>  g_TexturePrevVariance;

SamplerState g_TexturePrevRadiance_sampler;

struct ProjectionDesc
{
    float4 Color;
    float  Variance;
    bool   IsSuccess;
};

struct PixelStatistic
{
    float4 Mean;
    float4 StdDev;
    float  PremultipliedLuminance;
};

struct PSOutput
{
    float4 Radiance : SV_Target0;
    float  Variance : SV_Target1;
};

float2 LoadMotion(int2 PixelCoord)
{
    return g_TextureMotion.Load(int3(PixelCoord, 0)) * F3NDC_XYZ_TO_UVD_SCALE.xy;
}

float LoadReprojectedDepth(int2 PixelCoord)
{
    return g_TextureCurrDepth.Load(int3(PixelCoord, 0));
}

float LoadPrevDepth(int2 PixelCoord)
{
    return g_TexturePrevDepth.Load(int3(PixelCoord, 0));
}

float LoadHitDepth(int2 PixelCoord)
{
    return TransformHitDepth(g_TextureHitDepth.Load(int3(PixelCoord, 0)), g_CurrCamera.mProj);
}

float4 LoadCurrRadiance(int2 PixelCoord)
{
    return g_TextureCurrRadiance.Load(int3(PixelCoord, 0));
}

float LoadCurrVariance(int2 PixelCoord)
{
    return g_TextureCurrVariance.Load(int3(PixelCoord, 0));
}

float4 LoadPrevRadiance(int2 PixelCoord)
{
    return g_TexturePrevRadiance.Load(int3(PixelCoord, 0));
}

float LoadPrevVariance(int2 PixelCoord)
{
    return g_TexturePrevVariance.Load(int3(PixelCoord, 0));
}

float2 ComputeReflectionHitPosition(int2 PixelCoord, float Depth)
{
    float2 Texcoord = (float2(PixelCoord) + 0.5) * g_CurrCamera.f4ViewportSize.zw + F3NDC_XYZ_TO_UVD_SCALE.xy * g_CurrCamera.f2Jitter;
    // Keep the virtual hit homogeneous until it has been projected into the previous view.
    float4 CurrClip = float4(TexUVToNormalizedDeviceXY(Texcoord), DepthToNormalizedDeviceZ(Depth), 1.0);
    float4 PrevClip = mul(mul(CurrClip, g_CurrCamera.mViewProjInv), g_PrevCamera.mViewProj);
    if (!(PrevClip.w > 0.0))
        return float2(-1.0, -1.0);

    float2 PrevUV = NormalizedDeviceXYToTexUV(PrevClip.xy / PrevClip.w);
    return (PrevUV - F3NDC_XYZ_TO_UVD_SCALE.xy * g_PrevCamera.f2Jitter) * g_CurrCamera.f4ViewportSize.xy;
}

float2 GetCompatibleDepthRange(float Depth)
{
    // exp(-abs(Z0 - Z1) / max(Z0, Z1)) > threshold is equivalent to
    // min(Z0, Z1) > (1 + log(threshold)) * max(Z0, Z1).
    // Project the interval once so each history tap can compare device depth directly.
    float Ratio = 1.0 + log(SSR_DISOCCLUSION_THRESHOLD);
    float Z     = DepthToCameraZ(Depth, g_PrevCamera.mProj);
    float D0    = CameraZToDepth(Z * Ratio, g_PrevCamera.mProj);
    float D1    = CameraZToDepth(Z / Ratio, g_PrevCamera.mProj);
    return float2(min(D0, D1), max(D0, D1));
}

float IsHistoryTapValid(float2 DepthRange, float PrevDepth, float PrevVariance)
{
    // Masked and back-facing pixels have negative variance. A traced miss is still valid history.
    return PrevVariance >= 0.0 && !IsBackground(PrevDepth) && PrevDepth >= DepthRange.x && PrevDepth <= DepthRange.y ? 1.0 : 0.0;
}

PixelStatistic ComputePixelStatistic(int2 PixelCoord)
{
    float4 M1 = float4(0.0, 0.0, 0.0, 0.0);
    float4 M2 = float4(0.0, 0.0, 0.0, 0.0);

    const int StatisticRadius = 1;
    [unroll]
    for (int x = -StatisticRadius; x <= StatisticRadius; x++)
    {
        [unroll]
        for (int y = -StatisticRadius; y <= StatisticRadius; y++)
        {
            int2 Location = ClampScreenCoord(PixelCoord + int2(x, y), int2(g_CurrCamera.f4ViewportSize.xy));
            float4 SampleColor = LoadCurrRadiance(Location);

            // Weight radiance by confidence. All nine taps, including misses,
            // contribute equally to the confidence statistics.
            float4 WeightedColor = float4(SampleColor.rgb * SampleColor.a, SampleColor.a);
            M1 += WeightedColor;
            M2 += WeightedColor * SampleColor;
        }
    }

    float  InvConfidence = M1.a > 0.0 ? rcp(M1.a) : 0.0;
    float4 InvWeight     = float4(InvConfidence, InvConfidence, InvConfidence, 1.0 / 9.0);

    PixelStatistic Desc;
    Desc.Mean                   = M1 * InvWeight;
    Desc.StdDev                 = sqrt(max(M2 * InvWeight - Desc.Mean * Desc.Mean, 0.0));
    Desc.PremultipliedLuminance = Luminance(M1.rgb / 9.0);
    return Desc;
}

float4 ClipHistory(float4 History, float4 Current, PixelStatistic Stat)
{
    // Clip straight radiance so a change in confidence cannot change brightness.
    // Seed empty history from the current pixel to avoid retaining a neighbor's color.
    float3 Radiance = History.a > 0.0 ? History.rgb / History.a : Current.rgb;
    float4 Extent   = SSR_TEMPORAL_VARIANCE_GAMMA * Stat.StdDev;
    // An isolated hit or miss can lie outside the neighborhood bounds. Preserve matching history.
    float4 Clipped  = clamp(float4(Radiance, History.a), min(Stat.Mean - Extent, Current), max(Stat.Mean + Extent, Current));
    return float4(Clipped.rgb * Clipped.a, Clipped.a);
}

ProjectionDesc ComputeReprojection(float2 PrevPos, float2 DepthRange)
{
    ProjectionDesc Desc;
    Desc.Color     = float4(0.0, 0.0, 0.0, 0.0);
    Desc.Variance  = 0.0;
    Desc.IsSuccess = false;
    if (!IsInsideScreen(PrevPos, g_CurrCamera.f4ViewportSize.xy))
        return Desc;

    int4   Coords;
    float4 Weights;
    GetBilinearSamplingInfoUC(PrevPos, int2(g_CurrCamera.f4ViewportSize.xy), Coords, Weights);

    // Use hardware filtering for radiance when all four taps are valid.
    float2 UV  = PrevPos * g_CurrCamera.f4ViewportSize.zw;
    Desc.Color = g_TexturePrevRadiance.SampleLevel(g_TexturePrevRadiance_sampler, UV, 0);

    float4 Variance = float4(LoadPrevVariance(Coords.xy), LoadPrevVariance(Coords.zy),
                             LoadPrevVariance(Coords.xw), LoadPrevVariance(Coords.zw));
    float4 Valid    = float4(IsHistoryTapValid(DepthRange, LoadPrevDepth(Coords.xy), Variance.x),
                             IsHistoryTapValid(DepthRange, LoadPrevDepth(Coords.zy), Variance.y),
                             IsHistoryTapValid(DepthRange, LoadPrevDepth(Coords.xw), Variance.z),
                             IsHistoryTapValid(DepthRange, LoadPrevDepth(Coords.zw), Variance.w));
    if (all(Equal(Valid, float4(1.0, 1.0, 1.0, 1.0))))
    {
        Desc.Variance  = dot(Weights, Variance);
        Desc.IsSuccess = true;
        return Desc;
    }

    // At depth or mask boundaries, filter both history values using only the surviving taps.
    Weights *= Valid;
    float TotalWeight = dot(Weights, float4(1.0, 1.0, 1.0, 1.0));
    // Limit renormalization to 10x so subpixel drift cannot promote a negligible tap to full history.
    if (TotalWeight > 0.1)
    {
        Weights /= TotalWeight;
        Desc.Color = LoadPrevRadiance(Coords.xy) * Weights.x +
                     LoadPrevRadiance(Coords.zy) * Weights.y +
                     LoadPrevRadiance(Coords.xw) * Weights.z +
                     LoadPrevRadiance(Coords.zw) * Weights.w;
        Desc.Variance  = dot(Weights, Variance);
        Desc.IsSuccess = true;
    }
    return Desc;
}

SSR_ATTRIBUTE_EARLY_DEPTH_STENCIL
PSOutput ComputeTemporalAccumulationPS(in FullScreenTriangleVSOutput VSOut)
{
    int2 PixelCoord = int2(VSOut.f4PixelPos.xy);

    // History and bilateral cleanup filter premultiplied radiance.
    float4 Current         = LoadCurrRadiance(PixelCoord);
    float  CurrentVariance = LoadCurrVariance(PixelCoord);

    // Preserve rejected receivers through cleanup and next-frame reprojection, even on reset.
    bool Rejected = CurrentVariance < 0.0;
    PSOutput Output;
    Output.Radiance = float4(Current.rgb * Current.a, Current.a);
    Output.Variance = Rejected ? CurrentVariance : 1.0;
    if (Rejected || g_SSRInternalAttribs.ResetAccumulation)
        return Output;

    // PostFXContext already reprojected the receiver into the previous camera's depth range.
    float Depth = LoadReprojectedDepth(PixelCoord);
    if (!(Depth > 0.0 && Depth < 1.0) || IsBackground(Depth))
        return Output;

    // Secondary reprojection based on ray lengths:
    // https://www.ea.com/seed/news/seed-dd18-presentation-slides-raytracing (Slide 45)
    float2 DepthRange        = GetCompatibleDepthRange(Depth);
    float2 PrevIncidentPoint = VSOut.f4PixelPos.xy - LoadMotion(PixelCoord) * g_CurrCamera.f4ViewportSize.xy;
    float2 PrevReflectionHit = ComputeReflectionHitPosition(PixelCoord, LoadHitDepth(PixelCoord));

    PixelStatistic PixelStat = ComputePixelStatistic(PixelCoord);
    ProjectionDesc Incident  = ComputeReprojection(PrevIncidentPoint, DepthRange);
    ProjectionDesc History   = ComputeReprojection(PrevReflectionHit, DepthRange);
    if (!Incident.IsSuccess && !History.IsSuccess)
        return Output;

    // Prefer the virtual hit on a tie, but never let an invalid candidate win.
    float IncidentDistance   = abs(Luminance(Incident.Color.rgb) - PixelStat.PremultipliedLuminance);
    float ReflectionDistance = abs(Luminance(History.Color.rgb) - PixelStat.PremultipliedLuminance);
    if (!History.IsSuccess || (Incident.IsSuccess && IncidentDistance < ReflectionDistance))
        History = Incident;

    float4 PrevRadiance = ClipHistory(History.Color, Current, PixelStat);
    Output.Radiance = lerp(Output.Radiance, PrevRadiance, g_SSRAttribs.TemporalRadianceStabilityFactor);
    Output.Variance = lerp(CurrentVariance, History.Variance, g_SSRAttribs.TemporalVarianceStabilityFactor);
    return Output;
}
