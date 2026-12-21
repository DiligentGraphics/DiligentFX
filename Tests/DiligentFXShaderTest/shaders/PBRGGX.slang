#include "HLSLDefinitions.fxh"
#include "PBR_Common.fxh"

export __extern_cpp float Distribution(float NdotH, float Alpha)
{
    return NormalDistribution_GGX(NdotH, Alpha);
}

export __extern_cpp float Visibility(float NdotL, float NdotV, float Alpha)
{
    return SmithGGXVisibilityCorrelated(NdotL, NdotV, Alpha);
}

export __extern_cpp float Masking(float NdotV, float Alpha)
{
    return SmithGGXMasking(NdotV, Alpha);
}

export __extern_cpp float ShadowMasking(float NdotL, float NdotV, float Alpha)
{
    return SmithGGXShadowMasking(NdotL, NdotV, Alpha);
}

// Directions are in tangent space with the normal along +Z.
export __extern_cpp float DistributionAnisotropic(float3 H, float2 Alpha)
{
    return NormalDistribution_GGX_Anisotropic(H.z, H.x, H.y, Alpha.x, Alpha.y);
}

export __extern_cpp float VisibilityAnisotropic(float3 L, float3 V, float2 Alpha)
{
    return SmithGGXVisibilityCorrelated_Anisotropic(L.z, V.z, L.x, V.x, L.y, V.y, Alpha.x, Alpha.y);
}

export __extern_cpp float3 SampleVisibleNormal(float3 V, float2 Alpha, float2 UV)
{
    return SmithGGXSampleVisibleNormal(V, Alpha.x, Alpha.y, UV.x, UV.y);
}

export __extern_cpp float3 SampleVisibleNormalSC(float3 V, float2 Alpha, float2 UV)
{
    return SmithGGXSampleVisibleNormalSC(V, Alpha.x, Alpha.y, UV.x, UV.y);
}

export __extern_cpp float DirectionPDF(float3 V, float3 L, float Alpha)
{
    return SmithGGXSampleDirectionPDF(V, float3(0.0, 0.0, 1.0), L, Alpha);
}
