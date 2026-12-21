#include "HLSLDefinitions.fxh"
#include "PBR_Shading.fxh"

// Keep the field names stable when Slang generates the C++ test interface.
export __extern_cpp struct Reflectance
{
    __extern_cpp float3 F0;
    __extern_cpp float3 F90;
    __extern_cpp float3 DielectricF0;
    __extern_cpp float3 DiffuseColor;
    __extern_cpp float  Roughness;
};

Reflectance GetResult(SurfaceReflectanceInfo Srf)
{
    return {Srf.Reflectance0, Srf.Reflectance90, Srf.DielectricF0, Srf.DiffuseColor, Srf.PerceptualRoughness};
}

export __extern_cpp Reflectance MetallicRoughness(float3 BaseColor, float Metallic, float Roughness,
                                                  float IOR, float3 SpecularColor, float SpecularWeight)
{
    return GetResult(GetSurfaceReflectanceMR(BaseColor, Metallic, Roughness, GetBaseDielectricF0(IOR),
                                             SpecularColor, SpecularWeight));
}

export __extern_cpp Reflectance SpecularGlossiness(float3 DiffuseColor, float3 SpecularColor,
                                                   float Glossiness, out float Metallic)
{
    return GetResult(GetSurfaceReflectanceSG(DiffuseColor, SpecularColor, Glossiness, Metallic));
}

export __extern_cpp Reflectance Reconstruct(float3 BaseColor, float Metallic, float Roughness)
{
    return GetResult(ReconstructSurfaceReflectance(BaseColor, Metallic, Roughness));
}

export __extern_cpp Reflectance ClearCoat(float Roughness, float IOR)
{
    return GetResult(GetSurfaceReflectanceClearCoat(Roughness, IOR));
}
