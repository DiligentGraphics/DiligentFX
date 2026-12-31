#include "ScreenSpaceReflectionStructures.fxh"
#include "BasicStructures.fxh"
#include "PBR_Common.fxh"
#include "SSR_Common.fxh"
#include "FullScreenTriangleVSOutput.fxh"
#include "PostFX_Common.fxh"

cbuffer cbCameraAttribs
{
    CameraAttribs g_Camera;
}

cbuffer cbScreenSpaceReflectionAttribs
{
    ScreenSpaceReflectionAttribs g_SSRAttribs;
}

struct PSOutput
{
    float4 ResolvedRadiance : SV_Target0;
    float  ResolvedVariance : SV_Target1;
    float  ResolvedDepth    : SV_Target2;
};

#if SSR_OPTION_HALF_RESOLUTION
Texture2D<float4> g_TextureGuide;
#else
Texture2D<float>  g_TextureRoughness;
Texture2D<float3> g_TextureNormal;
#endif
Texture2D<float>  g_TextureDepth;
Texture2D<float4> g_TextureRayDirectionPDF;
Texture2D<float4> g_TextureIntersectSpecular;

struct PixelAreaStatistic
{
    float Mean;
    float Variance;
    float WeightSum;
    float4 ColorSum;
};

#if !SSR_OPTION_HALF_RESOLUTION
float LoadRoughness(int2 PixelCoord)
{
    return g_TextureRoughness.Load(int3(PixelCoord, 0));
}

float3 LoadNormalWS(int2 PixelCoord)
{
    return DecodePostFXNormal(g_TextureNormal.Load(int3(PixelCoord, 0)));
}
#endif

float LoadDepth(int2 PixelCoord)
{
    return g_TextureDepth.Load(int3(PixelCoord, 0));
}

float2 LoadDepthAlongAxes(int2 PixelCoord, int2 Neighbor)
{
    return float2(LoadDepth(int2(Neighbor.x, PixelCoord.y)), LoadDepth(int2(PixelCoord.x, Neighbor.y)));
}

float SelectDepthGradient(float Backward, float Forward, float Backward2, float Forward2, float Tolerance)
{
    // Device depth is affine on a projected plane. Prefer the side with the smaller second difference.
    float BackwardError = abs(Backward2 - 2.0 * Backward);
    float ForwardError  = abs(Forward2 - 2.0 * Forward);
    float Gradient      = BackwardError <= ForwardError ? Backward : Forward;

    // Both outer samples can lie beyond a narrow strip. Prefer the immediate neighbors
    // when they agree on the slope, otherwise estimate it across the outer samples.
    float Fallback = abs(Backward - Forward) <= Tolerance ? (Backward + Forward) * 0.5 : (Backward2 + Forward2) * 0.25;
    return min(BackwardError, ForwardError) <= Tolerance ? Gradient : Fallback;
}

float2 ComputeDepthGradient(int2 PixelCoord, float Depth, float Tolerance)
{
    int2 Last = int2(g_Camera.f4ViewportSize.xy) - 1;
    float2 Backward  = Depth - LoadDepthAlongAxes(PixelCoord, max(PixelCoord - 1, int2(0, 0)));
    float2 Forward   = LoadDepthAlongAxes(PixelCoord, min(PixelCoord + 1, Last)) - Depth;
    float2 Backward2 = Depth - LoadDepthAlongAxes(PixelCoord, max(PixelCoord - 2, int2(0, 0)));
    float2 Forward2  = LoadDepthAlongAxes(PixelCoord, min(PixelCoord + 2, Last)) - Depth;

    float2 Gradient;
    Gradient.x = SelectDepthGradient(Backward.x, Forward.x, Backward2.x, Forward2.x, Tolerance);
    Gradient.y = SelectDepthGradient(Backward.y, Forward.y, Backward2.y, Forward2.y, Tolerance);

    // At the viewport boundary only the inward difference is available.
    Gradient.x = PixelCoord.x == 0 ? Forward.x : (PixelCoord.x == Last.x ? Backward.x : Gradient.x);
    Gradient.y = PixelCoord.y == 0 ? Forward.y : (PixelCoord.y == Last.y ? Backward.y : Gradient.y);
    return Gradient;
}

float ComputeDepthTolerance(float Depth)
{
    // Convert a 2.5% change in view-space Z to device depth using the local slope of A + B/Z or A + B*Z.
    bool  Perspective = MATRIX_ELEMENT(g_Camera.mProj, 3, 3) == 0.0;
    float CameraZ     = DepthToCameraZ(Depth, g_Camera.mProj);
    float Scale       = Perspective ? MATRIX_ELEMENT(g_Camera.mProj, 3, 2) : MATRIX_ELEMENT(g_Camera.mProj, 2, 2);
    return 0.025 * abs(Scale * F3NDC_XYZ_TO_UVD_SCALE.z * (Perspective ? rcp(CameraZ) : CameraZ));
}

float4 ComputeBlurKernelRotation(uint2 PixelCoord, uint FrameIndex)
{
    float Angle = Bayer4x4(PixelCoord, FrameIndex);
    return GetRotator(2.0 * M_PI * Angle);
}

float2 ComputeWeightRayLength(int2 PixelCoord, float3 V, float3 N, float Roughness, float NdotV, float Weight)
{
    float4 RayDirectionPDF = g_TextureRayDirectionPDF.Load(int3(PixelCoord, 0));
    float NdotRay = dot(N, RayDirectionPDF.xyz);
    if (NdotRay <= 0.0)
    {
        // This also rejects empty samples with a zero-length direction.
        return float2(0.0, 0.0);
    }
    else
    {
        float RayLength = length(RayDirectionPDF.xyz);
        float3 RayDirection = RayDirectionPDF.xyz / RayLength;
        // The intersection pass stores the inverse square root of the PDF in FP16.
        float InvPDF = RayDirectionPDF.w * RayDirectionPDF.w;
        float AlphaRoughness = Roughness * Roughness;

        float3 L = RayDirection;
        float3 H = normalize(L + V);

        float NdotH = saturate(dot(N, H));
        float NdotL = saturate(NdotRay / RayLength);

        float Vis = SmithGGXVisibilityCorrelated(NdotL, NdotV, AlphaRoughness);
        float D = NormalDistribution_GGX(NdotH, AlphaRoughness);
        float LocalBRDF = Vis * D * NdotL;
        LocalBRDF *= Weight;
        return float2(max(LocalBRDF * InvPDF, 1e-6), RayLength);
    }
}

void AccumulateSpatialSample(inout PixelAreaStatistic Stat, float4 SampleColor, float Weight)
{
    Stat.ColorSum += Weight * SampleColor;
    Stat.WeightSum += Weight;

#if !SSR_OPTION_HALF_RESOLUTION
    // Only full-resolution cleanup uses the variance magnitude. At half resolution
    // the sign alone marks rejected receivers, so valid samples can keep zero variance.
    // https://en.wikipedia.org/wiki/Algorithms_for_calculating_variance
    float Value = Luminance(SampleColor.rgb);
    float PrevMean = Stat.Mean;

    // The first taps may all have zero weight. Valid rays weigh at least 1e-6.
    Stat.Mean += Weight * rcp(max(Stat.WeightSum, 1e-6)) * (Value - PrevMean);
    Stat.Variance += Weight * (Value - PrevMean) * (Value - Stat.Mean);
#endif
}

float ComputeResolvedDepth(float3 PositionWS, float SurfaceDepth, float SurfaceHitDistance)
{
    float HitDepth;
    if (MATRIX_ELEMENT(g_Camera.mProj, 3, 3) != 0.0)
    {
        // Orthographic depth is linear in view-space Z. Extend the virtual point
        // along the camera axis using the signed depth scale for reversed Z.
        float DepthScale = MATRIX_ELEMENT(g_Camera.mProj, 2, 2) * F3NDC_XYZ_TO_UVD_SCALE.z;
        HitDepth = SurfaceDepth + SurfaceHitDistance * DepthScale;
    }
    else
    {
        // Along a perspective ray, view-space Z scales in proportion to the distance from the camera.
        float SurfaceZ              = DepthToCameraZ(SurfaceDepth, g_Camera.mProj);
        float CameraSurfaceDistance = distance(g_Camera.f4Position.xyz, PositionWS);
        float HitZ                  = SurfaceZ * (1.0 + SurfaceHitDistance / CameraSurfaceDistance);
        HitDepth = CameraZToDepth(HitZ, g_Camera.mProj);
    }
    return TransformHitDepth(HitDepth, g_Camera.mProj);
}

float3 ScreenSpaceToWorldSpace(float3 ScreenCoordUV)
{
    return InvProjectPosition(ScreenCoordUV, g_Camera.mViewProjInv);
}

SSR_ATTRIBUTE_EARLY_DEPTH_STENCIL
PSOutput ComputeSpatialReconstructionPS(in FullScreenTriangleVSOutput VSOut)
{
    // Always sample the center so isolated hits and thin reflectors survive every kernel rotation.
    float3 Poisson[SSR_SPATIAL_RECONSTRUCTION_SAMPLES];
    Poisson[0] = float3(-0.4706069, -0.4427112, +0.6461146);
    Poisson[1] = float3(-0.9057375, +0.3003471, +0.9542373);
    Poisson[2] = float3(-0.3487388, +0.4037880, +0.5335386);
    Poisson[3] = float3(+0.1023042, +0.6439373, +0.6520134);
    Poisson[4] = float3(+0.5699277, +0.3513750, +0.6695386);
    Poisson[5] = float3(0.0, 0.0, 0.0);
    Poisson[6] = float3(+0.7836658, -0.4208784, +0.8895339);
    Poisson[7] = float3(+0.1564120, -0.8198990, +0.8346850);

    int2 PixelCoord = int2(VSOut.f4PixelPos.xy);
    int2 Dimensions = GetReflectionDimensions(g_Camera.f4ViewportSize.xy);
#if SSR_OPTION_HALF_RESOLUTION
    float4 Guide = g_TextureGuide.Load(int3(PixelCoord, 0));
    SSRReceiver Receiver = GetReflectionReceiver(PixelCoord, Guide);
    float2 Position = Receiver.Position;
    float FirstDepth = LoadDepth(Receiver.First);
    float SurfaceDepth = 0.5 * (FirstDepth + LoadDepth(Receiver.Last));
    float3 NormalWS = normalize(UnpackOctahedralNormal(Guide.xy));
    float Roughness = GetGuideRoughness(Guide);
#else
    float2 Position = VSOut.f4PixelPos.xy;
    float SurfaceDepth = LoadDepth(PixelCoord);
    // Small length errors in FP16 normals can suppress the GGX peak on smooth surfaces.
    float3 NormalWS = normalize(LoadNormalWS(PixelCoord));
    float Roughness = LoadRoughness(PixelCoord);
#endif
    float2 ScreenCoordUV = Position * g_Camera.f4ViewportSize.zw;
    float3 PositionWS = ScreenSpaceToWorldSpace(float3(ScreenCoordUV, SurfaceDepth));
    float3 ViewWS = GetViewDirectionWS(PositionWS, g_Camera.f4Position.xyz, g_Camera.mViewInv, g_Camera.mProj);
    float NdotV = saturate(dot(NormalWS, ViewWS));

    // Match the intersection pass so rejected receivers cannot inherit neighboring rays.
    PSOutput Output;
    if (NdotV <= 0.0)
    {
        Output.ResolvedRadiance = float4(0.0, 0.0, 0.0, 0.0);
        Output.ResolvedVariance = -1.0; // Reject history even if the receiver's depth is unchanged.
        Output.ResolvedDepth    = TransformHitDepth(SurfaceDepth, g_Camera.mProj);
        return Output;
    }

    float RoughnessFactor = saturate(float(SSR_SPATIAL_RECONSTRUCTION_ROUGHNESS_FACTOR) * Roughness);
    float Radius = lerp(0.0, g_SSRAttribs.SpatialReconstructionRadius, RoughnessFactor);

#if SSR_OPTION_HALF_RESOLUTION
    Radius *= 0.5;
#endif

    // All Poisson offsets are inside the unit disk. Within half a pixel every tap
    // reads the same texel, so the weights cancel and the variance is zero.
    if (abs(Radius) <= 0.5)
    {
        float3 Ray = g_TextureRayDirectionPDF.Load(int3(PixelCoord, 0)).xyz;
        float4 Hit = g_TextureIntersectSpecular.Load(int3(PixelCoord, 0));
        float  Confidence  = dot(NormalWS, Ray) > 0.0 ? Hit.a : 0.0;
        float  HitDistance = Confidence > 0.0 ? length(Ray) : 0.0;
        float3 Radiance    = Confidence > 0.0 ? min(Hit.rgb / Confidence, SSR_FLOAT16_MAX) : float3(0.0, 0.0, 0.0);

        Output.ResolvedRadiance = float4(Radiance, Confidence);
        Output.ResolvedVariance = 0.0;
        Output.ResolvedDepth    = ComputeResolvedDepth(PositionWS, SurfaceDepth, HitDistance);
        return Output;
    }

    // Normal maps can tilt the shading normal away from the plane that produced the depth buffer.
    float DepthTolerance = ComputeDepthTolerance(SurfaceDepth);
#if SSR_OPTION_HALF_RESOLUTION
    float2 DepthGradient = ComputeDepthGradient(Receiver.First, FirstDepth, DepthTolerance);
    // Compare guide depths directly. Their common origin cancels in the difference.
    float CenterDepth = Guide.z;
    DepthGradient  *= SSR_GUIDE_DEPTH_SCALE;
    DepthTolerance *= SSR_GUIDE_DEPTH_SCALE;
#else
    float2 DepthGradient = ComputeDepthGradient(PixelCoord, SurfaceDepth, DepthTolerance);
    float CenterDepth = SurfaceDepth;
#endif

    float4 Rotator = ComputeBlurKernelRotation(uint2(PixelCoord), g_Camera.uiFrameIndex);

    PixelAreaStatistic PixelAreaStat;
    PixelAreaStat.ColorSum = float4(0.0, 0.0, 0.0, 0.0);
    PixelAreaStat.WeightSum = 0.0;
    PixelAreaStat.Variance = 0.0;
    PixelAreaStat.Mean = 0.0;

    float HitDistanceSum = 0.0;

    // TODO: Try to implement sampling from https://youtu.be/MyTOGHqyquU?t=1043
    for (int SampleIdx = 0; SampleIdx < SSR_SPATIAL_RECONSTRUCTION_SAMPLES; SampleIdx++)
    {
        float2 Xi = RotateVector(Rotator, Poisson[SampleIdx].xy);
        int2 SampleCoord = ClampScreenCoord(int2(VSOut.f4PixelPos.xy + Radius * Xi), Dimensions);
#if SSR_OPTION_HALF_RESOLUTION
        float4 SampleGuide = g_TextureGuide.Load(int3(SampleCoord, 0));
        SSRReceiver SampleReceiver = GetReflectionReceiver(SampleCoord, SampleGuide);
        float2 SamplePosition = SampleReceiver.Position;
        float SampleDepth = SampleGuide.z;
#else
        float2 SamplePosition = float2(SampleCoord) + 0.5;
        float SampleDepth = LoadDepth(SampleCoord);
#endif
        float DepthDelta = SampleDepth - CenterDepth;
        float ExpectedDelta = dot(DepthGradient, SamplePosition - Position);
        float WeightS = ComputeSpatialWeight(Poisson[SampleIdx].z * Poisson[SampleIdx].z, SSR_SPATIAL_RECONSTRUCTION_SIGMA);
        float2 WeightLength = ComputeWeightRayLength(SampleCoord, ViewWS, NormalWS, Roughness, NdotV, WeightS);
        WeightLength.x = abs(DepthDelta - ExpectedDelta) <= DepthTolerance ? WeightLength.x : 0.0;
        float4 SampleColor = g_TextureIntersectSpecular.Load(int3(SampleCoord, 0));
        AccumulateSpatialSample(PixelAreaStat, SampleColor, WeightLength.x);

        // Misses lower confidence but have no hit distance to reproject.
        HitDistanceSum += WeightLength.x * SampleColor.a * WeightLength.y;
    }

    // Resolve straight radiance once per pixel, sharing the hit weight with reprojection.
    // This avoids dividing by confidence for every tap of the temporal filter.
    float  InvHitWeight = PixelAreaStat.ColorSum.a > 0.0 ? rcp(PixelAreaStat.ColorSum.a) : 0.0;
    float  HitDistance  = HitDistanceSum * InvHitWeight;
    float3 Radiance     = min(PixelAreaStat.ColorSum.rgb * InvHitWeight, SSR_FLOAT16_MAX);

    Output.ResolvedRadiance = float4(Radiance, PixelAreaStat.ColorSum.a / max(PixelAreaStat.WeightSum, 1e-6f));
    // Keep variance finite in R16F so rejected history taps cannot contribute 0 * infinity.
    Output.ResolvedVariance = clamp(PixelAreaStat.Variance / max(PixelAreaStat.WeightSum, 1e-6f), 0.0, SSR_FLOAT16_MAX);
    Output.ResolvedDepth = ComputeResolvedDepth(PositionWS, SurfaceDepth, HitDistance);
    return Output;
}
