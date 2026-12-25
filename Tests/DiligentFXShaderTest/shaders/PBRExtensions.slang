#include "HLSLDefinitions.fxh"
#include "BasicStructures.fxh"
#include "PBR_Shading.fxh"
#include "Iridescence.fxh"

// Bind the two uniform buffers per invocation without introducing global state.
struct TransmissionContext
{
    struct Frame
    {
        CameraAttribs Camera;
    };
    Frame                 g_Frame;
    PBRMaterialShaderInfo g_Material;

#include "PBR_Transmission.fxh"
};

export __extern_cpp float TransmissionWeight(float IOR, float3 Specular, float3 BaseColor,
                                            float Metallic, float Roughness, float Transmission, float3 View,
                                            float3 SheenColor, float SheenRoughness,
                                            Texture2D GGX, Texture2D Sheen, TextureCube Environment,
                                            SamplerState Sampler, out float3 Reflected)
{
    float3 N = float3(0, 0, 1);
    SurfaceShadingInfo Shading = (SurfaceShadingInfo)0;
    Shading.View               = View;
    Shading.BaseLayer.Normal   = N;
    Shading.BaseLayer.NdotV    = dot_sat(N, View);
    Shading.BaseLayer.Metallic = Metallic;
    Shading.BaseLayer.Srf      = GetSurfaceReflectanceMR(BaseColor, Metallic, Roughness, GetBaseDielectricF0(IOR), Specular, 1.0);
    Shading.Transmission       = Transmission;
    Shading.Sheen.Color        = SheenColor;
    Shading.Sheen.Roughness    = SheenRoughness;
    Shading.Sheen.DirectionalAlbedoV = SamplePreintegratedSheenBRDF(Sheen, Sampler, Shading.BaseLayer.NdotV, SheenRoughness);

    SurfaceLightingInfo Lighting = GetDefaultSurfaceLightingInfo();
#if USE_IBL
    Shading.Occlusion            = 1.0;
    Shading.IBLScale             = float3(1, 1, 1);
    Shading.Clearcoat.Normal     = N;
    Shading.Anisotropy.Bitangent = float3(0, 1, 0);
    ApplyIBL(Shading, 0.0, float2(1, 0), GGX, Sampler, Environment, Sampler,
             Environment, Sampler, Environment, Sampler, Lighting);
#endif
    Reflected = ResolveLighting(Shading, Lighting).Color;

    TransmissionContext Context = (TransmissionContext)0;
    return Context.GetTransmissionWeight(Shading, Lighting);
}

#if !USE_IBL
export __extern_cpp float IridescentTransmission(float3 Film, float Factor)
{
    SurfaceShadingInfo Shading = (SurfaceShadingInfo)0;
    Shading.Transmission                               = 1.0;
    Shading.BaseLayer.NdotV                            = 1.0;
    Shading.BaseLayer.Srf.DielectricIridescenceFresnel = Film;
    Shading.BaseLayer.Srf.IridescenceFresnel           = Film;
    Shading.BaseLayer.Srf.IridescenceFactor            = Factor;
    TransmissionContext Context = (TransmissionContext)0;
    return Context.GetTransmissionWeight(Shading, GetDefaultSurfaceLightingInfo());
}
#else

// Compile the remaining entry points only once, in the IBL variant.

// View the surface head-on so rotating the tangent frame only changes the light's local direction.
SurfaceLightingInfo EvaluatePunctual(SurfaceShadingInfo Shading, float3 L, float Intensity, float2 Alpha,
                                     Texture2D Sheen, SamplerState Sampler)
{
    Shading.View                       = float3(0, 0, 1);
    Shading.BaseLayer.Normal           = Shading.View;
    Shading.BaseLayer.NdotV            = 1.0;
    Shading.Clearcoat.Normal           = Shading.View;
    Shading.Anisotropy.Tangent         = float3(1, 0, 0);
    Shading.Anisotropy.Bitangent       = float3(0, 1, 0);
    Shading.Anisotropy.AlphaRoughnessT = Alpha.x;
    Shading.Anisotropy.AlphaRoughnessB = Alpha.y;

    PBRLightAttribs Light = (PBRLightAttribs)0;
    Light.Type       = PBR_LIGHT_TYPE_DIRECTIONAL;
    Light.DirectionX = -L.x;
    Light.DirectionY = -L.y;
    Light.DirectionZ = -L.z;
    Light.IntensityR = Intensity;
    Light.IntensityG = Intensity;
    Light.IntensityB = Intensity;

    SurfaceLightingInfo Lighting = GetDefaultSurfaceLightingInfo();
    ApplyPunctualLight(Shading, Light, Sheen, Sampler, Lighting);
    return Lighting;
}

export __extern_cpp float3 Punctual(float3 L, float2 Alpha, float SheenRoughness, float AlbedoV,
                                   Texture2D Sheen, SamplerState Sampler, out float3 SheenLight)
{
    SurfaceShadingInfo Shading = (SurfaceShadingInfo)0;
    Shading.BaseLayer.Metallic       = 1.0;
    Shading.BaseLayer.Srf            = ReconstructSurfaceReflectance(float3(1, 1, 1), 1.0, 0.5);
    Shading.Sheen.Color              = float3(0.8, 0, 0);
    Shading.Sheen.Roughness          = SheenRoughness;
    Shading.Sheen.DirectionalAlbedoV = AlbedoV;

    SurfaceLightingInfo Lighting = EvaluatePunctual(Shading, L, 1.0, Alpha, Sheen, Sampler);
    SheenLight = Lighting.Sheen.Punctual;
    return Lighting.Base.Punctual;
}

export __extern_cpp float3 PunctualDiffuse(float Transmission, Texture2D Sheen, SamplerState Sampler)
{
    SurfaceShadingInfo Shading = (SurfaceShadingInfo)0;
    Shading.BaseLayer.Srf = GetSurfaceReflectanceMR(float3(0.8, 0.5, 0.2), 0.0, 1.0, 0.0, float3(1, 1, 1), 1.0);
    Shading.Transmission  = Transmission;
    return EvaluatePunctual(Shading, float3(0, 0, 1), PI, float2(1, 1), Sheen, Sampler).Base.Punctual;
}

// Use an asymmetric transform so row/column errors change the ray length.
export __extern_cpp float WorldThickness(float Thickness, float3 Ray, float3 Scale)
{
    float4x4 Transform = float4x4(0, Scale.x, 0, 0,
                                  Scale.y, 0, 0, 0,
                                  0, 0, Scale.z, 0,
                                  1, 2, 3, 1);
    TransmissionContext Context = (TransmissionContext)0;
    return Context.GetWorldVolumeThickness(Thickness, Ray, Transform);
}

// Identity projection keeps the projected exit point easy to verify.
export __extern_cpp float3 Transmitted(float IOR, float Thickness, float AttenuationDistance,
                                      float3 View, float Roughness, float LastMip,
                                      Texture2D Buffer, SamplerState Sampler)
{
    float4x4 Identity = float4x4(1, 0, 0, 0,
                                 0, 1, 0, 0,
                                 0, 0, 1, 0,
                                 0, 0, 0, 1);
    TransmissionContext Context = (TransmissionContext)0;
    Context.g_Frame.Camera.f4ViewportSize           = float4(4, 4, 0.25, 0.25);
    Context.g_Frame.Camera.mViewProj                = Identity;
    Context.g_Material.Basic.IOR_or_SpecularFactorR = IOR;
    Context.g_Material.Volume.AttenuationDistance   = AttenuationDistance;
    Context.g_Material.Volume.AttenuationColorR     = 0.5;
    Context.g_Material.Volume.AttenuationColorG     = 0.25;
    Context.g_Material.Volume.AttenuationColorB     = 1.0;

    SurfaceShadingInfo Shading = (SurfaceShadingInfo)0;
    Shading.Pos                               = float3(0, 0, 0.75);
    Shading.View                              = View;
    Shading.BaseLayer.Normal                  = float3(0, 0, 1);
    Shading.BaseLayer.Srf.PerceptualRoughness = Roughness;
    Shading.VolumeThickness                   = Thickness;
    return Context.GetTransmittedRadiance(Shading, float3(1, 1, 1), float2(2, 2), Identity, Buffer, Sampler, LastMip);
}

export __extern_cpp float3 IridescentIBL(float Metallic, float SpecularColor, float SpecularWeight,
                                       float Thickness, out float3 Film, out float2 LayerWeights)
{
    float3 BaseColor = float3(0.8, 0.3, 0.1);
    float3 Specular  = float3(SpecularColor, SpecularColor, SpecularColor);
    SurfaceReflectanceInfo Srf = GetSurfaceReflectanceMR(BaseColor, Metallic, 0.6, GetBaseDielectricF0(2.0),
                                                        Specular, SpecularWeight);
    Film = EvalIridescence(1.0, 1.3, 0.6, Thickness, Srf.DielectricF0, BaseColor, Metallic,
                           Srf.DielectricIridescenceFresnel);
    Srf.IridescenceFresnel = Film;
    Srf.IridescenceFactor  = 1.0;

    IBLSamplingInfo Info = (IBLSamplingInfo)0;
    Info.NdotV      = 0.6;
    Info.PreIntBRDF = float2(0.6, 0.1);
    float3 Single      = GetIBLSingleScattering(Srf, Info);
    float3 Reflectance = Single + GetIBLMultipleScattering(Srf, Info, Single);
    LayerWeights.x = GetDielectricLayerWeight(Srf, Info.NdotV);
    LayerWeights.y = GetIBLDielectricLayerWeight(Srf, Info, Metallic, Reflectance);
    return Reflectance;
}

// Separate red sheen, green emission and blue diffuse lighting from the GGX reflection.
export __extern_cpp float3 SpecularIBLResponse(float CoatFactor, Texture2D GGX, TextureCube Environment,
                                              SamplerState Sampler, out float3 RemainingLighting)
{
    SurfaceShadingInfo Shading = (SurfaceShadingInfo)0;
    Shading.View                     = float3(0, 0, 1);
    Shading.BaseLayer.Normal         = Shading.View;
    Shading.BaseLayer.NdotV          = 1.0;
    Shading.BaseLayer.Srf            = GetSurfaceReflectanceMR(float3(0, 0, 1), 0.0, 0.25, 0.16, float3(1, 0.5, 0), 1.0);
    Shading.Anisotropy.Bitangent     = float3(0, 1, 0);
    Shading.Sheen.Color              = float3(0.5, 0, 0);
    Shading.Sheen.Roughness          = 0.5;
    Shading.Sheen.DirectionalAlbedoV = 0.5;
    Shading.Clearcoat.Normal         = Shading.View;
    Shading.Clearcoat.Factor         = CoatFactor;
    Shading.Clearcoat.Srf            = GetSurfaceReflectanceClearCoat(0.5, 1.5);
    Shading.Emissive                 = float3(0, 0.5, 0);
    Shading.IBLScale                 = float3(4, 3, 1);
    Shading.Occlusion                = 0.5;

    SurfaceLightingInfo Lighting = GetDefaultSurfaceLightingInfo();
    ApplyIBL(Shading, 0.0, float2(1, 0), GGX, Sampler, Environment, Sampler,
             Environment, Sampler, Environment, Sampler, Lighting);
    ResolvedLighting Resolved = ResolveLighting(Shading, Lighting);
    RemainingLighting = Resolved.Color - Resolved.SpecularIBL;
    return Resolved.SpecularIBLResponse;
}

// Give each underlying layer a different channel to check how the coat covers them.
export __extern_cpp float3 ResolveClearCoat(float Factor, float3 View)
{
    SurfaceShadingInfo Shading = (SurfaceShadingInfo)0;
    Shading.View             = View;
    Shading.Emissive         = float3(1, 0, 0);
    Shading.Clearcoat.Normal = float3(0, 0, 1);
    Shading.Clearcoat.Factor = Factor;
    Shading.Clearcoat.Srf    = GetSurfaceReflectanceClearCoat(0.5, 1.5);

    SurfaceLightingInfo Lighting = GetDefaultSurfaceLightingInfo();
    Lighting.TransmittedRadiance = float3(0, 1, 0);
    Lighting.Sheen.Punctual      = float3(0, 0, 1);
    Lighting.Clearcoat.Punctual  = float3(0.4, 0.2, 0.1);
    return ResolveLighting(Shading, Lighting).Color;
}
#endif
