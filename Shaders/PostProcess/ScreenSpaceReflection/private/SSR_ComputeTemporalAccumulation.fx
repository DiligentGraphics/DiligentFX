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

#if SSR_OPTION_HALF_RESOLUTION
Texture2D<float4> g_TextureGuide;
Texture2D<float4> g_TexturePrevGuide;
#else
Texture2D<float>  g_TexturePrevDepth;
#endif
Texture2D<float4> g_TexturePrevRadiance;
Texture2D<float>  g_TexturePrevVariance;

SamplerState g_TexturePrevRadiance_sampler;

struct ProjectionDesc
{
    float4 Color;
    float  Variance;
    bool   IsSuccess;
    bool   AllTapsValid;
    float2 Position;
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

float2 ComputeReflectionHitPosition(float2 Position, float Depth)
{
    float2 Texcoord = Position * g_CurrCamera.f4ViewportSize.zw + F3NDC_XYZ_TO_UVD_SCALE.xy * g_CurrCamera.f2Jitter;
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

float IsHistoryTapValid(int2 Coord, int2 PrevPixel, float2 DepthRange, float PrevVariance)
{
#if SSR_OPTION_HALF_RESOLUTION
    float4 Guide = g_TexturePrevGuide.Load(int3(Coord, 0));
    // On mask edges, only the selected texel can supply history. Depth alone
    // cannot distinguish coplanar receivers when the reflective pixels change.
    int SampleIdx = GetGuideSampleIndex(Guide);
    int2 Receiver = 2 * Coord + int2(SampleIdx & 1, SampleIdx >> 1);
    bool Covered = SampleIdx >= SSR_FULL_CELL_SAMPLE || all(Equal(Receiver, PrevPixel));
    float PrevDepth = GetGuideDepth(Guide, g_PrevCamera.mProj);
#else
    bool Covered = true;
    float PrevDepth = g_TexturePrevDepth.Load(int3(Coord, 0));
#endif
    // Masked and back-facing pixels have negative variance. A traced miss is still valid history.
    return Covered && PrevVariance >= 0.0 && !IsBackground(PrevDepth) && PrevDepth >= DepthRange.x && PrevDepth <= DepthRange.y ? 1.0 : 0.0;
}

PixelStatistic ComputePixelStatistic(int2 PixelCoord)
{
    int2 Dimensions = GetReflectionDimensions(g_CurrCamera.f4ViewportSize.xy);
    float4 M1 = float4(0.0, 0.0, 0.0, 0.0);
    float4 M2 = float4(0.0, 0.0, 0.0, 0.0);

    const int StatisticRadius = 1;
    [unroll]
    for (int x = -StatisticRadius; x <= StatisticRadius; x++)
    {
        [unroll]
        for (int y = -StatisticRadius; y <= StatisticRadius; y++)
        {
            int2 Location = ClampScreenCoord(PixelCoord + int2(x, y), Dimensions);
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

#if SSR_OPTION_HALF_RESOLUTION
// A five-tap Catmull-Rom filter avoids repeated bilinear blurring during slow pans.
float4 SampleClampedHistory(float2 Position)
{
    // Source: https://advances.realtimerendering.com/s2016/Filmic%20SMAA%20v7.pptx Slide 77
    int2   Dimensions     = GetReflectionDimensions(g_CurrCamera.f4ViewportSize.xy);
    float2 TexelSize      = rcp(float2(Dimensions));
    float2 CenterPosition = floor(Position - 0.5) + 0.5;

    float2 F = Position - CenterPosition;
    float2 F2 = F * F;
    float2 F3 = F2 * F;

    float2 W0 = -0.5 * F3 + F2 - 0.5 * F;
    float2 W1 = 1.5 * F3 - 2.5 * F2 + 1.0;
    float2 W2 = -1.5 * F3 + 2.0 * F2 + 0.5 * F;
    float2 W3 = 0.5 * F3 - 0.5 * F2;
    float2 W12 = W1 + W2;

    float2 TexPos0  = (CenterPosition - 1.0) * TexelSize;
    float2 TexPos3  = (CenterPosition + 2.0) * TexelSize;
    float2 TexPos12 = (CenterPosition + W2 / W12) * TexelSize;

    float P0 = W12.x * W0.y;
    float P1 = W0.x * W12.y;
    float P2 = W12.x * W12.y;
    float P3 = W3.x * W12.y;
    float P4 = W12.x * W3.y;

    float4 Result = float4(0.0, 0.0, 0.0, 0.0);
    Result += g_TexturePrevRadiance.SampleLevel(g_TexturePrevRadiance_sampler, float2(TexPos12.x, TexPos0.y),  0.0) * P0;
    Result += g_TexturePrevRadiance.SampleLevel(g_TexturePrevRadiance_sampler, float2(TexPos0.x,  TexPos12.y), 0.0) * P1;
    Result += g_TexturePrevRadiance.SampleLevel(g_TexturePrevRadiance_sampler, float2(TexPos12.x, TexPos12.y), 0.0) * P2;
    Result += g_TexturePrevRadiance.SampleLevel(g_TexturePrevRadiance_sampler, float2(TexPos3.x,  TexPos12.y), 0.0) * P3;
    Result += g_TexturePrevRadiance.SampleLevel(g_TexturePrevRadiance_sampler, float2(TexPos12.x, TexPos3.y),  0.0) * P4;

    Result *= rcp(P0 + P1 + P2 + P3 + P4);

    // Bound the negative lobes by the four validated history samples.
    int2 A = int2(floor(CenterPosition));
    int2 B = ClampScreenCoord(A + 1, Dimensions);
    A = ClampScreenCoord(A, Dimensions);
    float4 C00 = LoadPrevRadiance(A);
    float4 C10 = LoadPrevRadiance(int2(B.x, A.y));
    float4 C01 = LoadPrevRadiance(int2(A.x, B.y));
    float4 C11 = LoadPrevRadiance(B);
    return clamp(Result, min(min(C00, C10), min(C01, C11)), max(max(C00, C10), max(C01, C11)));
}
#endif

ProjectionDesc ComputeReprojection(float2 PrevPosition, float2 DepthRange, float2 HistoryOffset)
{
    ProjectionDesc Desc;
    Desc.Color        = float4(0.0, 0.0, 0.0, 0.0);
    Desc.Variance     = 0.0;
    Desc.IsSuccess    = false;
    Desc.AllTapsValid = false;

    Desc.Position = PrevPosition;
    if (!IsInsideScreen(PrevPosition, g_CurrCamera.f4ViewportSize.xy))
        return Desc;

    int2 Dimensions = GetReflectionDimensions(g_CurrCamera.f4ViewportSize.xy);
#if SSR_OPTION_HALF_RESOLUTION
    // A valid edge pixel can map just outside the half-resolution grid.
    Desc.Position = clamp(0.5 * PrevPosition + HistoryOffset, float2(0.5, 0.5), float2(Dimensions) - 0.5);
    float2 UV = Desc.Position / float2(Dimensions);
#else
    float2 UV = Desc.Position * g_CurrCamera.f4ViewportSize.zw;
#endif
    int4   Coords;
    float4 Weights;
    GetBilinearSamplingInfoUC(Desc.Position, Dimensions, Coords, Weights);

    // Use hardware filtering for radiance when all four taps are valid.
    Desc.Color = g_TexturePrevRadiance.SampleLevel(g_TexturePrevRadiance_sampler, UV, 0);

    float4 Variance = float4(LoadPrevVariance(Coords.xy), LoadPrevVariance(Coords.zy),
                             LoadPrevVariance(Coords.xw), LoadPrevVariance(Coords.zw));
    int2 PrevPixel = int2(PrevPosition);
    float4 Valid = float4(IsHistoryTapValid(Coords.xy, PrevPixel, DepthRange, Variance.x),
                          IsHistoryTapValid(Coords.zy, PrevPixel, DepthRange, Variance.y),
                          IsHistoryTapValid(Coords.xw, PrevPixel, DepthRange, Variance.z),
                          IsHistoryTapValid(Coords.zw, PrevPixel, DepthRange, Variance.w));
    if (all(Equal(Valid, float4(1.0, 1.0, 1.0, 1.0))))
    {
        Desc.AllTapsValid = true;
        Desc.Variance     = dot(Weights, Variance);
        Desc.IsSuccess    = true;
        return Desc;
    }

#if SSR_OPTION_HALF_RESOLUTION
    // Reprojection always includes the cell containing the full-resolution pixel.
    // Adjacent cells may refine its history, but cannot supply missing coverage.
    int2   PrevCell = PrevPixel >> 1;
    float2 Row      = PrevCell.y == Coords.y ? Valid.xy : Valid.zw;
    if ((PrevCell.x == Coords.x ? Row.x : Row.y) == 0.0)
        return Desc;
#endif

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

#if SSR_OPTION_HALF_RESOLUTION
    // Use the selected full-resolution texel for depth and motion, even for a partial cell.
    SSRReceiver Receiver = GetReflectionReceiver(PixelCoord, g_TextureGuide.Load(int3(PixelCoord, 0)));
    int2   ReceiverCoord    = Receiver.First;
    float2 ReceiverPosition = Receiver.Position;
    // Keep stationary receivers on their original history texel, including off-center samples.
    float2 HistoryOffset = VSOut.f4PixelPos.xy - 0.5 * ReceiverPosition;
#else
    int2   ReceiverCoord    = PixelCoord;
    float2 ReceiverPosition = VSOut.f4PixelPos.xy;
    float2 HistoryOffset = float2(0.0, 0.0);
#endif

    // PostFXContext already reprojected the receiver into the previous camera's depth range.
    float Depth = LoadReprojectedDepth(ReceiverCoord);
    if (!(Depth > 0.0 && Depth < 1.0) || IsBackground(Depth))
        return Output;

    // Secondary reprojection based on ray lengths:
    // https://www.ea.com/seed/news/seed-dd18-presentation-slides-raytracing (Slide 45)
    float2 DepthRange        = GetCompatibleDepthRange(Depth);
    float2 PrevIncidentPoint = ReceiverPosition - LoadMotion(ReceiverCoord) * g_CurrCamera.f4ViewportSize.xy;
    float2 PrevReflectionHit = ComputeReflectionHitPosition(ReceiverPosition, LoadHitDepth(PixelCoord));

    PixelStatistic PixelStat = ComputePixelStatistic(PixelCoord);
    ProjectionDesc Incident  = ComputeReprojection(PrevIncidentPoint, DepthRange, HistoryOffset);
    ProjectionDesc History   = ComputeReprojection(PrevReflectionHit, DepthRange, HistoryOffset);
    if (!Incident.IsSuccess && !History.IsSuccess)
        return Output;

    // Prefer the virtual hit on a tie, but never let an invalid candidate win.
    float IncidentDistance   = abs(Luminance(Incident.Color.rgb) - PixelStat.PremultipliedLuminance);
    float ReflectionDistance = abs(Luminance(History.Color.rgb) - PixelStat.PremultipliedLuminance);
    bool UseIncident = !History.IsSuccess || (Incident.IsSuccess && IncidentDistance < ReflectionDistance);
    if (UseIncident)
        History = Incident;

#if SSR_OPTION_HALF_RESOLUTION
    float2 PrevPos = History.Position;
    if (History.AllTapsValid && any(Greater(abs(PrevPos - VSOut.f4PixelPos.xy), float2(0.001, 0.001))))
        History.Color = SampleClampedHistory(PrevPos);
#endif

    float4 PrevRadiance = ClipHistory(History.Color, Current, PixelStat);
    Output.Radiance = lerp(Output.Radiance, PrevRadiance, g_SSRAttribs.TemporalRadianceStabilityFactor);
    Output.Variance = lerp(CurrentVariance, History.Variance, g_SSRAttribs.TemporalVarianceStabilityFactor);
    return Output;
}
