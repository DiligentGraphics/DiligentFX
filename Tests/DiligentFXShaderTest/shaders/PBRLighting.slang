#include "HLSLDefinitions.fxh"
#include "PBR_Shading.fxh"
#include "PrecomputeBRDF.psh"

export __extern_cpp struct BRDF
{
    __extern_cpp float3 Diffuse;
    __extern_cpp float3 Specular;
    __extern_cpp float  NdotL;
};

export __extern_cpp BRDF EvaluateBRDF(float3 BaseColor, float Metallic, float Roughness, float IOR,
                                      float3 View, float3 Light)
{
    SurfaceReflectanceInfo Srf = GetSurfaceReflectanceMR(BaseColor, Metallic, Roughness, GetBaseDielectricF0(IOR),
                                                        float3(1.0, 1.0, 1.0), 1.0);
    BRDF Result;
    SmithGGX_BRDF(Light, float3(0.0, 0.0, 1.0), View, Srf, Result.Diffuse, Result.Specular, Result.NdotL);
    return Result;
}

// Use the same GGX integration as the renderer's precomputed BRDF texture.
export __extern_cpp float2 IntegrateGGX(float Roughness, float NdotV, uint Samples)
{
    return IntegrateBRDF(Roughness, NdotV, Samples);
}

// Compute the actual LUT entry for a metal under uniform white illumination.
export __extern_cpp float3 IntegrateMetalIBL(float3 BaseColor, float Roughness, float NdotV, uint Samples,
                                            out float3 MultipleScattering)
{
    SurfaceReflectanceInfo Srf = ReconstructSurfaceReflectance(BaseColor, 1.0, Roughness);
    IBLSamplingInfo Info = (IBLSamplingInfo)0;
    Info.NdotV      = NdotV;
    Info.PreIntBRDF = IntegrateBRDF(Roughness, NdotV, Samples);
    float3 SingleScattering = GetIBLSingleScattering(Srf, Info);
    MultipleScattering = GetIBLMultipleScattering(Srf, Info, SingleScattering);
    return SingleScattering;
}

// A white index-matched diffuse surface at the origin isolates light attenuation.
export __extern_cpp float3 Punctual(int Type, float3 Position, float3 Direction, float Range4)
{
    float3 White = float3(1.0, 1.0, 1.0);
    SurfaceShadingInfo Shading = (SurfaceShadingInfo)0;
    Shading.View             = float3(0.0, 0.0, 1.0);
    Shading.BaseLayer.Normal = Shading.View;
    Shading.BaseLayer.Srf    = GetSurfaceReflectanceMR(White, 0.0, 1.0, 0.0, White, 1.0);

    PBRLightAttribs Light = (PBRLightAttribs)0;
    Light.Type       = Type;
    Light.PosX       = Position.x;
    Light.PosY       = Position.y;
    Light.PosZ       = Position.z;
    Light.DirectionX = Direction.x;
    Light.DirectionY = Direction.y;
    Light.DirectionZ = Direction.z;
    Light.Range4     = Range4;
    Light.IntensityR = PI;
    Light.IntensityG = PI * 0.5;
    Light.IntensityB = PI * 0.25;
    // Inner and outer cone cosines are 0.9 and 0.7.
    Light.SpotAngleScale  = 5.0;
    Light.SpotAngleOffset = -3.5;

    SurfaceLightingInfo Lighting = GetDefaultSurfaceLightingInfo();
    ApplyPunctualLight(Shading, Light, Lighting);
    return Lighting.Base.Punctual;
}
