#include "HLSLDefinitions.fxh"
#include "PBR_Shading.fxh"

// Use a white directional light and a fixed normal along +Z.
export __extern_cpp float3 EvaluateDirect(float3 BaseColor, float Metallic, float IOR, float3 View, float3 Light)
{
    SurfaceReflectanceInfo Srf = GetSurfaceReflectanceMR(BaseColor, Metallic, 1.0, GetBaseDielectricF0(IOR),
                                                        float3(1.0, 1.0, 1.0), 1.0);
    return ApplyDirectionalLightGGX(-Light, float3(1.0, 1.0, 1.0), Srf, float3(0.0, 0.0, 1.0), View);
}

export __extern_cpp float3 EvaluateIBL(float3       BaseColor,
                                      float        Metallic,
                                      float        Roughness,
                                      float        IOR,
                                      float        SpecularWeight,
                                      bool         SpecularGlossiness,
                                      float3       View,
                                      float2       EnvironmentRotation,
                                      float        PrefilteredEnvMapLastMip,
                                      Texture2D    PreintegratedGGX,
                                      TextureCube  IrradianceMap,
                                      TextureCube  PrefilteredEnvMap,
                                      SamplerState Sampler)
{
    SurfaceShadingInfo Shading = (SurfaceShadingInfo)0;
    Shading.View             = View;
    Shading.BaseLayer.Normal = float3(0.0, 0.0, 1.0);
    Shading.BaseLayer.NdotV  = dot_sat(Shading.BaseLayer.Normal, View);
    Shading.Occlusion        = 1.0;
    Shading.IBLScale         = float3(1.0, 1.0, 1.0);

    float3 White = float3(1.0, 1.0, 1.0);
    if (SpecularGlossiness)
    {
        Shading.BaseLayer.Srf = GetSurfaceReflectanceSG(BaseColor, White, 1.0 - Roughness, Shading.BaseLayer.Metallic);
    }
    else
    {
        Shading.BaseLayer.Metallic = Metallic;
        Shading.BaseLayer.Srf      = GetSurfaceReflectanceMR(BaseColor, Metallic, Roughness, GetBaseDielectricF0(IOR), White, SpecularWeight);
    }

    SurfaceLightingInfo Lighting = GetDefaultSurfaceLightingInfo();
    ApplyIBL(Shading, PrefilteredEnvMapLastMip, EnvironmentRotation, PreintegratedGGX, Sampler,
             IrradianceMap, Sampler, PrefilteredEnvMap, Sampler, Lighting);
    return GetBaseLayerIBL(Shading, Lighting);
}
