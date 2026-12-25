#ifndef _PBR_SHADING_FXH_
#define _PBR_SHADING_FXH_

#include "PBR_Structures.fxh"
#include "PBR_Common.fxh"
#include "ShaderUtilities.fxh"
#include "SRGBUtilities.fxh"

#ifndef TEX_COLOR_CONVERSION_MODE_NONE
#   define TEX_COLOR_CONVERSION_MODE_NONE 0
#endif

#ifndef TEX_COLOR_CONVERSION_MODE_SRGB_TO_LINEAR
#   define TEX_COLOR_CONVERSION_MODE_SRGB_TO_LINEAR 1
#endif

#ifndef TEX_COLOR_CONVERSION_MODE
#   define TEX_COLOR_CONVERSION_MODE TEX_COLOR_CONVERSION_MODE_SRGB_TO_LINEAR
#endif

#if TEX_COLOR_CONVERSION_MODE == TEX_COLOR_CONVERSION_MODE_NONE
#   define  TO_LINEAR(x) (x)
#elif TEX_COLOR_CONVERSION_MODE == TEX_COLOR_CONVERSION_MODE_SRGB_TO_LINEAR
#   define  TO_LINEAR FastSRGBToLinear
#endif

#ifndef USE_IBL_ENV_MAP_LOD
#   define USE_IBL_ENV_MAP_LOD 1
#endif

#ifndef USE_HDR_IBL_CUBEMAPS
#   define USE_HDR_IBL_CUBEMAPS 1
#endif

#ifndef USE_IBL_MULTIPLE_SCATTERING
#   define USE_IBL_MULTIPLE_SCATTERING 1
#endif


#ifndef ENABLE_CLEAR_COAT
#   define ENABLE_CLEAR_COAT 0
#endif
    
#ifndef ENABLE_SHEEN
#   define ENABLE_SHEEN 0
#endif

#ifndef ENABLE_ANISOTROPY
#   define ENABLE_ANISOTROPY 0
#endif
    
#ifndef ENABLE_IRIDESCENCE
#   define ENABLE_IRIDESCENCE 0
#endif

#ifndef ENABLE_TRANSMISSION
#   define ENABLE_TRANSMISSION 0
#endif
    
#ifndef ENABLE_VOLUME
#   define ENABLE_VOLUME 0
#endif

#ifndef USE_IBL
#   define USE_IBL 1
#endif


#ifndef PBR_LIGHT_TYPE_DIRECTIONAL
#   define PBR_LIGHT_TYPE_DIRECTIONAL 1
#endif

#ifndef PBR_LIGHT_TYPE_POINT
#   define PBR_LIGHT_TYPE_POINT 2
#endif

#ifndef PBR_LIGHT_TYPE_SPOT
#   define PBR_LIGHT_TYPE_SPOT 3
#endif


#ifndef ENABLE_SHADOWS
#   define ENABLE_SHADOWS 0
#endif

#if ENABLE_SHADOWS
#   ifndef PCF_FILTER_SIZE
#       define PCF_FILTER_SIZE 3
#   endif
#   include "PCF.fxh"
#endif

float GetPerceivedBrightness(float3 rgb)
{
    return sqrt(0.299 * rgb.r * rgb.r + 0.587 * rgb.g * rgb.g + 0.114 * rgb.b * rgb.b);
}

// https://github.com/KhronosGroup/glTF/blob/master/extensions/2.0/Khronos/KHR_materials_pbrSpecularGlossiness/examples/convert-between-workflows/js/three.pbrUtilities.js#L34
float SolveMetallic(float3 diffuse,
                    float3 specular,
                    float  unreflectedEnergy)
{
    const float c_MinReflectance = 0.04;
    float specularBrightness = GetPerceivedBrightness(specular);
    if (specularBrightness >= c_MinReflectance)
    {
        float diffuseBrightness = GetPerceivedBrightness(diffuse);

        float a = c_MinReflectance;
        float b = diffuseBrightness * unreflectedEnergy / (1.0 - c_MinReflectance) + specularBrightness - 2.0 * c_MinReflectance;
        float c = c_MinReflectance - specularBrightness;
        float D = b * b - 4.0 * a * c;

        return clamp((-b + sqrt(D)) / (2.0 * a), 0.0, 1.0);
    }
    else
    {
        return 0.0;
    }    
}

float3 ApplyDirectionalLightGGX(float3 lightDir, float3 lightColor, SurfaceReflectanceInfo srfInfo, float3 N, float3 V)
{
    float3 L = -lightDir;
    float3 diffuseContrib, specContrib;
    float  NdotL;
    SmithGGX_BRDF(L, N, V, srfInfo, diffuseContrib, specContrib, NdotL);
    // Obtain final intensity as reflectance (BRDF) scaled by the energy of the light (cosine law)
    float3 shade = (diffuseContrib + specContrib) * NdotL;
    return lightColor * shade;
}

float3 ApplyDirectionalLightSheen(float3 lightDir, float3 lightColor, float3 SheenColor, float SheenRoughness, float3 N, float3 V)
{
    float3 L = -lightDir;
    float3 H = normalize(V + L);
    float NdotL = dot_sat(N, L);
    float NdotV = dot_sat(N, V);
    float NdotH = dot_sat(N, H);

    return lightColor * NdotL * SheenSpecularBRDF(SheenColor, SheenRoughness, NdotL, NdotV, NdotH);
}

struct PerturbNormalInfo
{
    float3 dPos_dx;
    float3 dPos_dy;
    float3 Normal;
    float  Face; // +1.0 if front face, -1.0 if back face
};

PerturbNormalInfo GetPerturbNormalInfo(in float3 Pos,           // World position
                                       in float3 Normal,        // Mesh normal
                                       in bool   IsFrontFace,   // True if front face
                                       in float  CameraHandness // 1.0 if right-handed, -1.0 if left-handed
                                      )
{
    PerturbNormalInfo Info;
    Info.dPos_dx = ddx(Pos);
    Info.dPos_dy = ddy(Pos);
    Info.Face    = IsFrontFace ? +1.0 : -1.0;

    float NormalLen = length(Normal);
    if (NormalLen > 1e-5)
    {
        Info.Normal = Normal / (NormalLen * Info.Face);
    }
    else
    {
        Info.Normal = normalize(cross(Info.dPos_dx, Info.dPos_dy)) * CameraHandness;
#if (defined(GLSL) || defined(GL_ES)) && !defined(VULKAN)
        // In OpenGL, the screen is upside-down, so we have to invert the vector
        Info.Normal *= -1.0;
#endif
        // The normal computed from gradients is always facing the viewer
    }
    
    return Info;
}


// Find the normal for this fragment, pulling either from a predefined normal map
// or from the interpolated mesh normal and tangent attributes.
float3 PerturbNormal(PerturbNormalInfo NormalInfo,
                     in float2         dUV_dx,
                     in float2         dUV_dy,
                     in float3         TSNormal,
                     bool              HasUV)
{
    if (HasUV)
    {
        // Build the tangent frame for the original surface orientation, then
        // negate the complete transformed normal when rendering the back face.
        float3 SurfaceNormal = NormalInfo.Normal * NormalInfo.Face;
        return TransformTangentSpaceNormalGrad(NormalInfo.dPos_dx,
                                               NormalInfo.dPos_dy,
                                               dUV_dx,
                                               dUV_dy,
                                               SurfaceNormal,
                                               TSNormal) * NormalInfo.Face;
    }
    else
    {
        return NormalInfo.Normal;
    }
}

float3 SamplePrefilteredEnvMap(in TextureCube  PrefilteredEnvMap,
                               in SamplerState PrefilteredEnvMap_sampler,
                               in float3       Dir,
                               in float        LOD)
{
#if USE_IBL_ENV_MAP_LOD
    float3 Sample = PrefilteredEnvMap.SampleLevel(PrefilteredEnvMap_sampler, Dir, LOD).rgb;
#else
    float3 Sample = PrefilteredEnvMap.Sample(PrefilteredEnvMap_sampler, Dir).rgb;
#endif

#if USE_HDR_IBL_CUBEMAPS
    // Already linear.
    return Sample;
#else
    return TO_LINEAR(Sample);
#endif
}

struct IBLSamplingInfo
{
    // Geometric directions remain in world space. Environment orientation is
    // applied separately to the direction passed to an environment-map sample.
    float3 N;
    float3 V;
    float3 L;
    float  NdotV;
    float2 PreIntBRDF;
};

IBLSamplingInfo GetIBLSamplingInfo(in SurfaceReflectanceInfo SrfInfo,
                                   in Texture2D              PreintegratedBRDF,
                                   in SamplerState           PreintegratedBRDF_sampler,
                                   in float3                 N,
                                   in float3                 V)
{
    IBLSamplingInfo Info;

    Info.N = N;
    Info.V = V;
    Info.L = normalize(reflect(-V, N));
    
    Info.NdotV = dot_sat(N, V);
    
    Info.PreIntBRDF = PreintegratedBRDF.Sample(PreintegratedBRDF_sampler, float2(Info.NdotV, SrfInfo.PerceptualRoughness)).rg;

    return Info;
}

IBLSamplingInfo GetClearcoatIBLSamplingInfo(in SurfaceReflectanceInfo SrfInfo,
                                            in Texture2D              PreintegratedBRDF,
                                            in SamplerState           PreintegratedBRDF_sampler,
                                            in float3                 N,
                                            in float3                 V)
{
    IBLSamplingInfo Info;

    Info.N = N;
    Info.V = V;
    Info.L = normalize(reflect(-V, N));

    // Do not allow clear coat normal to face away from the view direction as this
    // produces artifacts (see https://github.com/DiligentGraphics/DiligentFX/issues/27).
    Info.NdotV = max(dot(N, V), 0.1);
    
    Info.PreIntBRDF = PreintegratedBRDF.Sample(PreintegratedBRDF_sampler, float2(Info.NdotV, SrfInfo.PerceptualRoughness)).rg;

    return Info;
}

float3 GetIBLSingleScattering(in SurfaceReflectanceInfo SrfInfo,
                              in IBLSamplingInfo        IBLInfo)
{
    // The LUT already integrates Schlick's angular dependence into the weights of F0 and F90.
    float3 SingleScattering = SrfInfo.Reflectance0 * IBLInfo.PreIntBRDF.x + SrfInfo.Reflectance90 * IBLInfo.PreIntBRDF.y;
#if ENABLE_IRIDESCENCE
    float3 FilmScattering = SrfInfo.IridescenceFresnel;
#   if USE_IBL_MULTIPLE_SCATTERING
    // Thin-film Fresnel is already evaluated at NdotV. Treat it as constant over
    // the GGX lobe and apply only the single-scattering albedo (A + B).
    FilmScattering *= IBLInfo.PreIntBRDF.x + IBLInfo.PreIntBRDF.y;
#   endif
    SingleScattering = lerp(SingleScattering, FilmScattering, SrfInfo.IridescenceFactor);
#endif
    return SingleScattering;
}

#if USE_IBL_MULTIPLE_SCATTERING
// A Multiple-Scattering Microfacet Model for Real-Time Image-based Lighting by Fdez-Aguera.
// https://www.jcgt.org/published/0008/01/03/paper.pdf
float3 GetIBLMultipleScattering(in SurfaceReflectanceInfo SrfInfo,
                                in IBLSamplingInfo        IBLInfo,
                                in float3                 SingleScattering)
{
    float Ess = IBLInfo.PreIntBRDF.x + IBLInfo.PreIntBRDF.y;
    float Ems = 1.0 - Ess;

    float3 EffectiveF90 = SrfInfo.Reflectance90;
#   if ENABLE_IRIDESCENCE
    // The thin-film fraction approaches unit reflectance at grazing angles.
    EffectiveF90 = lerp(EffectiveF90, float3(1.0, 1.0, 1.0), SrfInfo.IridescenceFactor);
#   endif
    // The cosine-weighted average of Schlick's (1 - cos(theta))^5 over the hemisphere is 1/21.
    float3 Favg = lerp(SrfInfo.Reflectance0, EffectiveF90, 1.0 / 21.0);
    float3 Fms  = SingleScattering * Favg / (float3(1.0, 1.0, 1.0) - Ems * Favg);
    return Fms * Ems;
}
#endif

// Specular component of the image-based light (IBL) using the split-sum approximation.
float3 GetSpecularIBL_GGX(in SurfaceReflectanceInfo SrfInfo,
                          in IBLSamplingInfo        IBLInfo,
                          in float3                 SpecularLight)
{
    return SpecularLight * GetIBLSingleScattering(SrfInfo, IBLInfo);
}

// Expose the GGX response before multiplying it by the incoming radiance.
float3 GetSpecularIBL_GGX(in SurfaceReflectanceInfo SrfInfo,
                          in IBLSamplingInfo        IBLInfo,
                          in float2                 EnvironmentRotation,
                          in TextureCube            PrefilteredEnvMap,
                          in SamplerState           PrefilteredEnvMap_sampler,
                          in float                  PrefilteredEnvMapLastMip,
                          out float3                SpecularIBLResponse)
{
    float  lod                  = SrfInfo.PerceptualRoughness * PrefilteredEnvMapLastMip;
    float3 EnvironmentDirection = RotateDirectionAroundY(IBLInfo.L, EnvironmentRotation);
    float3 SpecularLight        = SamplePrefilteredEnvMap(PrefilteredEnvMap, PrefilteredEnvMap_sampler, EnvironmentDirection, lod);
    SpecularIBLResponse = GetIBLSingleScattering(SrfInfo, IBLInfo);
    return SpecularLight * SpecularIBLResponse;
}

// Remove the metallic contribution while keeping the original dielectric film response.
SurfaceReflectanceInfo GetDielectricReflectance(in SurfaceReflectanceInfo SrfInfo)
{
    SrfInfo.Reflectance0  = SrfInfo.DielectricF0;
    SrfInfo.Reflectance90 = SrfInfo.DielectricF90.xxx;
#if ENABLE_IRIDESCENCE
    SrfInfo.IridescenceFresnel = SrfInfo.DielectricIridescenceFresnel;
#endif
    return SrfInfo;
}

#if USE_IBL_MULTIPLE_SCATTERING
float GetIBLDielectricLayerWeight(in SurfaceReflectanceInfo SrfInfo,
                                  in IBLSamplingInfo        IBLInfo,
                                  in float                  Metallic,
                                  in float3                 Reflectance)
{
#   if ENABLE_IRIDESCENCE
    // The film can change the strongest channel. Only partial metals need a separate RGB evaluation.
    [branch]
    if (Metallic > 0.0 && Metallic < 1.0)
    {
        SurfaceReflectanceInfo Dielectric = GetDielectricReflectance(SrfInfo);
        float3 SingleScattering = GetIBLSingleScattering(Dielectric, IBLInfo);
        Reflectance = SingleScattering + GetIBLMultipleScattering(Dielectric, IBLInfo, SingleScattering);
    }
    return saturate(GetUnreflectedEnergy(Reflectance, 1.0));
#   else
    // With a common F90 the channel with the highest F0 also reflects the most after all bounces.
    float F0     = MaxComponent(SrfInfo.DielectricF0);
    float F90    = SrfInfo.DielectricF90;
    float FssEss = F0 * IBLInfo.PreIntBRDF.x + F90 * IBLInfo.PreIntBRDF.y;
    float Favg   = lerp(F0, F90, 1.0 / 21.0);
    float Ems    = 1.0 - (IBLInfo.PreIntBRDF.x + IBLInfo.PreIntBRDF.y);

    // Single + multiple scattering simplifies to FssEss / (1 - Ems * Favg).
    return saturate(1.0 - FssEss / (1.0 - Ems * Favg));
#   endif
}
#endif

float3 GetLambertianIBL(in SurfaceReflectanceInfo SrfInfo,
                        in IBLSamplingInfo        IBLInfo,
                        in float                  Metallic,
#if ENABLE_TRANSMISSION
                        out float                 TransmissionScale,
#endif
                        in float2                 EnvironmentRotation,
                        in TextureCube            IrradianceMap,
                        in SamplerState           IrradianceMap_sampler)
{
    float3 EnvironmentDirection = RotateDirectionAroundY(IBLInfo.N, EnvironmentRotation);
    float3 Irradiance           = IrradianceMap.Sample(IrradianceMap_sampler, EnvironmentDirection).rgb;
#if !USE_HDR_IBL_CUBEMAPS
    Irradiance = TO_LINEAR(Irradiance);
#endif

#if USE_IBL_MULTIPLE_SCATTERING
    float3 SingleScattering   = GetIBLSingleScattering(SrfInfo, IBLInfo);
    float3 MultipleScattering = GetIBLMultipleScattering(SrfInfo, IBLInfo, SingleScattering);
    float  UnreflectedEnergy  = GetIBLDielectricLayerWeight(SrfInfo, IBLInfo, Metallic, SingleScattering + MultipleScattering);
#else
    // Normalize the Fresnel weights so that energy lost to masking cannot reach the substrate.
    float Ess = IBLInfo.PreIntBRDF.x + IBLInfo.PreIntBRDF.y;
    IBLInfo.PreIntBRDF = Ess > 0.0 ? IBLInfo.PreIntBRDF / Ess : float2(1.0, 0.0);
    float3 Reflectance        = GetIBLSingleScattering(GetDielectricReflectance(SrfInfo), IBLInfo);
    float3 MultipleScattering = float3(0.0, 0.0, 0.0);
    float  UnreflectedEnergy  = saturate(GetUnreflectedEnergy(Reflectance, 1.0));
#endif
#if ENABLE_TRANSMISSION
    TransmissionScale = UnreflectedEnergy;
#endif
    return (MultipleScattering + SrfInfo.DiffuseColor * UnreflectedEnergy) * Irradiance;
}

float SamplePreintegratedSheenBRDF(in Texture2D    PreintegratedSheen,
                                    in SamplerState PreintegratedSheen_sampler,
                                    in float        NdotV,
                                    in float        SheenRoughness)
{
    // At zero roughness, Charlie converges to an infinitely narrow grazing
    // lobe that a finite rasterized lookup table cannot represent.
    float BRDF = 0.0;
    if (SheenRoughness > 0.0)
        BRDF = PreintegratedSheen.Sample(PreintegratedSheen_sampler, float2(NdotV, SheenRoughness)).r;
    return BRDF;
}

float3 GetSpecularIBL_Charlie(in float3       SheenColor,
                              in float        SheenRoughness,
                              in float        DirectionalAlbedoV,
                              in float3       n,
                              in float2       EnvironmentRotation,
                              in float        PrefilteredCubeLastMip,
                              in TextureCube  PrefilteredSheenEnvMap,
                              in SamplerState PrefilteredSheenEnvMap_sampler)
{
    float3 SpecularIBL = float3(0.0, 0.0, 0.0);
    if (SheenRoughness > 0.0)
    {
        float lod = SheenRoughness * PrefilteredCubeLastMip;
        // The view-averaged Charlie map is indexed by the surface normal.
        float3 EnvironmentDirection = RotateDirectionAroundY(n, EnvironmentRotation);

        float3 SpecularLight = SamplePrefilteredEnvMap(PrefilteredSheenEnvMap, PrefilteredSheenEnvMap_sampler, EnvironmentDirection, lod);
        SpecularIBL = SpecularLight * SheenColor * DirectionalAlbedoV;
    }
    return SpecularIBL;
}


// Normal-incidence reflectance for the default IOR of 1.5.
#define PBR_DEFAULT_DIELECTRIC_F0 0.04

/// Calculates dielectric reflectance at normal incidence before applying specular factors.
/// An IOR of zero represents an infinite IOR and yields unit reflectance.
float GetBaseDielectricF0(float IOR)
{
    float R = (IOR - 1.0) / (IOR + 1.0);
    return R * R;
}

SurfaceReflectanceInfo MakeSurfaceReflectance(float  Roughness,
                                              float3 DiffuseColor,
                                              float3 Reflectance0,
                                              float  Reflectance90)
{
    SurfaceReflectanceInfo SrfInfo;
    SrfInfo.PerceptualRoughness = Roughness;
    SrfInfo.DiffuseColor        = DiffuseColor;
    SrfInfo.Reflectance0        = Reflectance0;
    SrfInfo.Reflectance90       = float3(Reflectance90, Reflectance90, Reflectance90);
    SrfInfo.DielectricF0        = Reflectance0;
    SrfInfo.DielectricF90       = Reflectance90;
#if ENABLE_IRIDESCENCE
    SrfInfo.DielectricIridescenceFresnel = float3(0.0, 0.0, 0.0);
    SrfInfo.IridescenceFresnel           = float3(0.0, 0.0, 0.0);
    SrfInfo.IridescenceFactor            = 0.0;
#endif
    return SrfInfo;
}

/// Calculates surface reflectance for the specular-glossiness workflow.
SurfaceReflectanceInfo GetSurfaceReflectanceSG(float3    DiffuseColor,
                                               float3    SpecularColor,
                                               float     Glossiness,
                                               out float Metallic)
{
    float MaxR0 = MaxComponent(SpecularColor);
    float R90   = clamp(MaxR0 * 50.0, 0.0, 1.0);

    Metallic = SolveMetallic(DiffuseColor, SpecularColor, 1.0 - MaxR0);
    return MakeSurfaceReflectance(saturate(1.0 - Glossiness), DiffuseColor, SpecularColor, R90);
}

/// Calculates surface reflectance for the metallic-roughness workflow.
SurfaceReflectanceInfo GetSurfaceReflectanceMR(float3 BaseColor,
                                               float  Metallic,
                                               float  Roughness,
                                               float  BaseDielectricF0,
                                               float3 DielectricSpecularColor,
                                               float  DielectricSpecularWeight)
{
    float3 DielectricF0 = min(BaseDielectricF0 * DielectricSpecularColor,
                              float3(1.0, 1.0, 1.0)) * DielectricSpecularWeight;
    float3 DiffuseColor = BaseColor * (1.0 - Metallic);

    // Matching the exterior IOR eliminates dielectric reflection even at grazing angles.
    float DielectricF90 = BaseDielectricF0 == 0.0 ? 0.0 : DielectricSpecularWeight;

    // Only the specular reflection includes the metal.
    SurfaceReflectanceInfo SrfInfo = MakeSurfaceReflectance(Roughness, DiffuseColor, DielectricF0, DielectricF90);
    SrfInfo.Reflectance0  = lerp(SrfInfo.Reflectance0, BaseColor, Metallic);
    SrfInfo.Reflectance90 = lerp(SrfInfo.Reflectance90, float3(1.0, 1.0, 1.0), Metallic);
    return SrfInfo;
}

/// Reconstructs metallic-roughness reflectance assuming the default dielectric F0,
/// white specular color, and unit specular weight.
SurfaceReflectanceInfo ReconstructSurfaceReflectance(float3 BaseColor, float Metallic, float Roughness)
{
    return GetSurfaceReflectanceMR(BaseColor, Metallic, Roughness, PBR_DEFAULT_DIELECTRIC_F0,
                                   float3(1.0, 1.0, 1.0), 1.0);
}

/// Gets surface reflectance for the clear coat layer
SurfaceReflectanceInfo GetSurfaceReflectanceClearCoat(float Roughness, float IOR)
{
    float F0 = GetBaseDielectricF0(IOR);
    return MakeSurfaceReflectance(Roughness, float3(0.0, 0.0, 0.0), float3(F0, F0, F0), 1.0);
}

struct BaseLayerShadingInfo
{
    SurfaceReflectanceInfo Srf;

#if ENABLE_SPECULAR
    float3 SpecularColorFactor;
    float  SpecularFactor;
#endif
    
    float Metallic;
    
    // Shading normal in world space
    float3 Normal;
    
    float NdotV;
};

struct ClearcoatShadingInfo
{
    SurfaceReflectanceInfo Srf;

    // Clearcoat normal in world space
    float3 Normal;
    
    float Factor;
};

struct SheenShadingInfo
{
    float3 Color;
    float  Roughness;
    float  DirectionalAlbedoV;
};

// IBL and transmission have no single light direction, so use the view term.
float GetSheenAlbedoScaling(in SheenShadingInfo Sheen)
{
    // The Charlie LUT can exceed one at grazing angles and low roughness.
    return GetUnreflectedEnergy(Sheen.Color, saturate(Sheen.DirectionalAlbedoV));
}

struct IridescenceShadingInfo
{
    float Thickness;
};

struct AnisotropyShadingInfo
{
    float2 Direction;
    float  Strength;
    float3 Tangent;
    float3 Bitangent;
    float  AlphaRoughnessT;
    float  AlphaRoughnessB;
};

struct SurfaceShadingInfo
{
    // World space position
    float3 Pos;
    
    // Camera view direction in world space
    float3 View;
    
    float  Occlusion;
    float3 Emissive;

    BaseLayerShadingInfo BaseLayer;    
    
#if ENABLE_CLEAR_COAT
    ClearcoatShadingInfo Clearcoat;
#endif
    
#if ENABLE_SHEEN
    SheenShadingInfo Sheen;
#endif

#if ENABLE_ANISOTROPY
    AnisotropyShadingInfo Anisotropy;
#endif
    
#if ENABLE_IRIDESCENCE
    IridescenceShadingInfo Iridescence;
#endif

#if ENABLE_TRANSMISSION
    float Transmission;
#endif
    
#if ENABLE_VOLUME
    float VolumeThickness;
#endif
    
    float3 IBLScale;
};

struct LayerLightingInfo
{
    float3 Punctual;
    float3 DiffuseIBL;
    float3 SpecularIBL;

    // Single-scattering GGX response, including attenuation by sheen on the base layer.
    float3 SpecularIBLResponse;
};

struct SurfaceLightingInfo
{
    LayerLightingInfo Base;

#if ENABLE_TRANSMISSION
    float3 TransmittedRadiance;
    float  IBLTransmissionScale;
#endif

#if ENABLE_SHEEN
    LayerLightingInfo Sheen;
#endif
    
#if ENABLE_CLEAR_COAT
    LayerLightingInfo Clearcoat;
#endif
};

LayerLightingInfo GetDefaultLayerLightingInfo()
{
    LayerLightingInfo Lighting;
    Lighting.Punctual            = float3(0.0, 0.0, 0.0);
    Lighting.DiffuseIBL          = float3(0.0, 0.0, 0.0);
    Lighting.SpecularIBL         = float3(0.0, 0.0, 0.0);
    Lighting.SpecularIBLResponse = float3(0.0, 0.0, 0.0);
    return Lighting;
}

SurfaceLightingInfo GetDefaultSurfaceLightingInfo()
{
    SurfaceLightingInfo Lighting;
    Lighting.Base = GetDefaultLayerLightingInfo();

#if ENABLE_TRANSMISSION
    Lighting.TransmittedRadiance  = float3(0.0, 0.0, 0.0);
    Lighting.IBLTransmissionScale = 1.0;
#endif

#if ENABLE_SHEEN
    Lighting.Sheen = GetDefaultLayerLightingInfo();
#endif

#if ENABLE_CLEAR_COAT
    Lighting.Clearcoat = GetDefaultLayerLightingInfo();
#endif

    return Lighting;
}

void ApplyPunctualLight(in    SurfaceShadingInfo     Shading,
                        in    PBRLightAttribs        Light,
#if ENABLE_SHEEN
                        in    Texture2D              PreintegratedSheen,
                        in    SamplerState           PreintegratedSheen_sampler,
#endif 
#if ENABLE_SHADOWS
                        in    Texture2DArray<float>  ShadowMap,
                        in    SamplerComparisonState ShadowMap_sampler,
                        in    PBRShadowMapInfo       ShadowMapInfo,
#endif
                        inout SurfaceLightingInfo    SrfLighting)
{
    float3 LightDirection = float3(Light.DirectionX, Light.DirectionY, Light.DirectionZ);

    float Attenuation = 1.0;
    if (Light.Type != PBR_LIGHT_TYPE_DIRECTIONAL)
    {
        float3 LightToPoint = Shading.Pos - float3(Light.PosX, Light.PosY, Light.PosZ);
        float  Distance2    = dot(LightToPoint, LightToPoint);
        LightToPoint /= sqrt(Distance2);
        float RangeAttenuation = 1.0 / Distance2;
        if (Light.Range4 > 0.0)
        {
            // Attenuation = clamp(1.0 - (Distance / Range)^4, 0, 1) / Distance^2
            RangeAttenuation *= saturate(1.0 - (Distance2 * Distance2) / Light.Range4);
        }
        
        float AngularAttenuation = 1.0;
        if (Light.Type == PBR_LIGHT_TYPE_SPOT)
        {
            float CosAngle     = dot(LightToPoint, LightDirection);
            AngularAttenuation = saturate(CosAngle * Light.SpotAngleScale + Light.SpotAngleOffset);
        }

        // The spot light axis only determines cone attenuation.
        LightDirection = LightToPoint;
        Attenuation    = RangeAttenuation * AngularAttenuation;
    }
    
#if ENABLE_SHADOWS
    if (Light.ShadowMapIndex >= 0)
    {
        float4 ShadowPos = mul(float4(Shading.Pos, 1.0), ShadowMapInfo.WorldToLightProjSpace);
        ShadowPos.xy /= ShadowPos.w;
        ShadowPos.xy = NormalizedDeviceXYToTexUV(ShadowPos.xy) * ShadowMapInfo.UVScale + ShadowMapInfo.UVBias;
        ShadowPos.z  = NormalizedDeviceZToDepth(ShadowPos.z);
        float4 ShadowMapSize;
        float Elems;
        ShadowMap.GetDimensions(ShadowMapSize.x, ShadowMapSize.y, Elems);
        ShadowMapSize.zw = float2(1.0, 1.0) / ShadowMapSize.xy;
        float Shadowing = FilterShadowMapFixedPCF(ShadowMap, ShadowMap_sampler, ShadowMapSize,
                                                  ShadowPos.xy, ShadowMapInfo.ShadowMapSlice, ShadowPos.z,
                                                  float2(0.0, 0.0));
        Attenuation *= Shadowing;
    }
#endif
    
    if (Attenuation <= 0.0)
        return;
    
    float3 LightIntensity = float3(Light.IntensityR, Light.IntensityG, Light.IntensityB) * Attenuation;
        
    float NdotL = dot_sat(Shading.BaseLayer.Normal, -LightDirection);
    
    float3 BasePunctual;
    {
        float3 BasePunctualDiffuse;
        float3 BasePunctualSpecular;
#       if ENABLE_ANISOTROPY
        {
            SmithGGX_BRDF_Anisotropic(-LightDirection,
                                      Shading.BaseLayer.Normal,
                                      Shading.View,
                                      Shading.Anisotropy.Tangent,
                                      Shading.Anisotropy.Bitangent,
                                      Shading.BaseLayer.Srf,
                                      Shading.Anisotropy.AlphaRoughnessT,
                                      Shading.Anisotropy.AlphaRoughnessB,
                                      BasePunctualDiffuse,
                                      BasePunctualSpecular,
                                      NdotL);
        }
#       else
        {
            SmithGGX_BRDF(-LightDirection, Shading.BaseLayer.Normal, Shading.View, Shading.BaseLayer.Srf, BasePunctualDiffuse, BasePunctualSpecular, NdotL);
        }
#       endif

#if ENABLE_TRANSMISSION
        {
            BasePunctualDiffuse *= 1.0 - Shading.Transmission;
        }
#endif
        BasePunctual = (BasePunctualDiffuse + BasePunctualSpecular) * LightIntensity * NdotL;
    }

#if ENABLE_SHEEN
    {
        SrfLighting.Sheen.Punctual += ApplyDirectionalLightSheen(LightDirection, LightIntensity, Shading.Sheen.Color, Shading.Sheen.Roughness, Shading.BaseLayer.Normal, Shading.View);
    
        float DirectionalAlbedoL = SamplePreintegratedSheenBRDF(
            PreintegratedSheen, PreintegratedSheen_sampler, NdotL, Shading.Sheen.Roughness);
        float DirectionalAlbedo = saturate(max(Shading.Sheen.DirectionalAlbedoV, DirectionalAlbedoL));
        BasePunctual *= GetUnreflectedEnergy(Shading.Sheen.Color, DirectionalAlbedo);
    }
#endif
    
    SrfLighting.Base.Punctual += BasePunctual;

#if ENABLE_CLEAR_COAT
    {
        SrfLighting.Clearcoat.Punctual += ApplyDirectionalLightGGX(LightDirection, LightIntensity, Shading.Clearcoat.Srf, Shading.Clearcoat.Normal, Shading.View);
    }
#endif
}

#if USE_IBL
void ApplyIBL(in SurfaceShadingInfo Shading,
              in float              PrefilteredCubeLastMip,
              in float2             EnvironmentRotation,
              in Texture2D          PreintegratedGGX,
              in SamplerState       PreintegratedGGX_sampler,
              in TextureCube        IrradianceMap,
              in SamplerState       IrradianceMap_sampler,
              in TextureCube        PrefilteredEnvMap,
              in SamplerState       PrefilteredEnvMap_sampler,
#   if ENABLE_SHEEN
              in TextureCube  PrefilteredSheenEnvMap,
              in SamplerState PrefilteredSheenEnvMap_sampler,
#   endif
              inout SurfaceLightingInfo SrfLighting)
{
    {
        IBLSamplingInfo IBLInfo = GetIBLSamplingInfo(
            Shading.BaseLayer.Srf, PreintegratedGGX, PreintegratedGGX_sampler,
            Shading.BaseLayer.Normal, Shading.View);

        SurfaceReflectanceInfo DiffuseSrf = Shading.BaseLayer.Srf;
#       if ENABLE_TRANSMISSION
        // Attenuate only diffuse light. GetLambertianIBL also returns reflected multiple scattering.
        DiffuseSrf.DiffuseColor *= 1.0 - Shading.Transmission;
#       endif
        SrfLighting.Base.DiffuseIBL =
            GetLambertianIBL(DiffuseSrf, IBLInfo, Shading.BaseLayer.Metallic,
#                            if ENABLE_TRANSMISSION
                             SrfLighting.IBLTransmissionScale,
#                            endif
                             EnvironmentRotation, IrradianceMap, IrradianceMap_sampler);

#       if ENABLE_ANISOTROPY
        {
            // https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_anisotropy#image-based-lighting
            float  TangentRoughness   = lerp(Shading.BaseLayer.Srf.PerceptualRoughness, 1.0, Shading.Anisotropy.Strength * Shading.Anisotropy.Strength);
            float3 AnisotropicTangent = cross(Shading.Anisotropy.Bitangent, Shading.View);
            float3 AnisotropicNormal  = cross(AnisotropicTangent, Shading.Anisotropy.Bitangent);
            float  BendFactor         = 1.0 - Shading.Anisotropy.Strength * (1.0 - Shading.BaseLayer.Srf.PerceptualRoughness);
            float  BendFactorPow4     = BendFactor * BendFactor * BendFactor * BendFactor;
            float3 BentNormal         = normalize(lerp(AnisotropicNormal, Shading.BaseLayer.Normal, float3(BendFactorPow4, BendFactorPow4, BendFactorPow4)));

            IBLInfo.N = BentNormal;
            IBLInfo.L = normalize(reflect(-IBLInfo.V, IBLInfo.N));
        }
#       endif

        SrfLighting.Base.SpecularIBL = GetSpecularIBL_GGX(
            Shading.BaseLayer.Srf, IBLInfo, EnvironmentRotation, PrefilteredEnvMap, PrefilteredEnvMap_sampler,
            PrefilteredCubeLastMip, SrfLighting.Base.SpecularIBLResponse);
    }
#   if ENABLE_SHEEN
    {
        float AlbedoScaling = GetSheenAlbedoScaling(Shading.Sheen);
        SrfLighting.Base.DiffuseIBL          *= AlbedoScaling;
        SrfLighting.Base.SpecularIBL         *= AlbedoScaling;
        SrfLighting.Base.SpecularIBLResponse *= AlbedoScaling;

        SrfLighting.Sheen.SpecularIBL =
            GetSpecularIBL_Charlie(Shading.Sheen.Color, Shading.Sheen.Roughness, saturate(Shading.Sheen.DirectionalAlbedoV),
                                   Shading.BaseLayer.Normal, EnvironmentRotation, PrefilteredCubeLastMip,
                                   PrefilteredSheenEnvMap, PrefilteredSheenEnvMap_sampler);
    }
#   endif

#   if ENABLE_CLEAR_COAT
    {
        IBLSamplingInfo IBLInfo = GetClearcoatIBLSamplingInfo(
            Shading.Clearcoat.Srf, PreintegratedGGX, PreintegratedGGX_sampler,
            Shading.Clearcoat.Normal, Shading.View);

        SrfLighting.Clearcoat.SpecularIBL = GetSpecularIBL_GGX(
            Shading.Clearcoat.Srf, IBLInfo, EnvironmentRotation, PrefilteredEnvMap, PrefilteredEnvMap_sampler,
            PrefilteredCubeLastMip, SrfLighting.Clearcoat.SpecularIBLResponse);
    }
#   endif
}
#endif

float3 GetBaseLayerDiffuseIBL(in SurfaceShadingInfo  Shading,
                              in SurfaceLightingInfo SrfLighting)
{
    return SrfLighting.Base.DiffuseIBL * Shading.IBLScale * Shading.Occlusion;
}

float3 GetBaseLayerSpecularIBL(in SurfaceShadingInfo  Shading,
                               in SurfaceLightingInfo SrfLighting)
{
    return SrfLighting.Base.SpecularIBL * Shading.IBLScale * Shading.Occlusion;
}

float3 GetBaseLayerIBL(in SurfaceShadingInfo  Shading,
                       in SurfaceLightingInfo SrfLighting)
{
    return (SrfLighting.Base.DiffuseIBL + SrfLighting.Base.SpecularIBL) * Shading.IBLScale * Shading.Occlusion;
}

float3 GetBaseLayerLighting(in SurfaceShadingInfo  Shading,
                            in SurfaceLightingInfo SrfLighting)
{
    return SrfLighting.Base.Punctual + GetBaseLayerIBL(Shading, SrfLighting);
}

#if ENABLE_SHEEN
float3 GetSheenIBL(in SurfaceShadingInfo  Shading,
                   in SurfaceLightingInfo SrfLighting)
{
    return SrfLighting.Sheen.SpecularIBL * Shading.IBLScale * Shading.Occlusion;
}

float3 GetSheenLighting(in SurfaceShadingInfo  Shading,
                        in SurfaceLightingInfo SrfLighting)
{
    return SrfLighting.Sheen.Punctual + GetSheenIBL(Shading, SrfLighting);
}
#endif

#if ENABLE_CLEAR_COAT
float GetClearcoatAttenuation(in SurfaceShadingInfo Shading)
{
    // Clamp NdotV as in GetClearcoatIBLSamplingInfo to avoid artifacts on back-facing clearcoat normals.
    float NdotV   = max(dot(Shading.Clearcoat.Normal, Shading.View), 0.1);
    float Fresnel = SchlickReflection(NdotV, Shading.Clearcoat.Srf.Reflectance0.x, Shading.Clearcoat.Srf.Reflectance90.x);
    return 1.0 - Shading.Clearcoat.Factor * Fresnel;
}

float3 GetClearcoatIBL(in SurfaceShadingInfo  Shading,
                       in SurfaceLightingInfo SrfLighting)
{
    return SrfLighting.Clearcoat.SpecularIBL * Shading.IBLScale * Shading.Occlusion * Shading.Clearcoat.Factor;
}

float3 GetClearcoatLighting(in SurfaceShadingInfo  Shading,
                            in SurfaceLightingInfo SrfLighting)
{
    return SrfLighting.Clearcoat.Punctual * Shading.Clearcoat.Factor + GetClearcoatIBL(Shading, SrfLighting);
}
#endif

struct ResolvedLighting
{
    float3 Color;
    // Base and clearcoat GGX lighting and their response to unit incoming radiance.
    float3 SpecularIBL;
    float3 SpecularIBLResponse;
    float  ClearcoatAttenuation;
};

float3 GetSpecularIBLResponse(in SurfaceShadingInfo  Shading,
                              in SurfaceLightingInfo SrfLighting,
                              in float               ClearcoatAttenuation)
{
    float3 Response = SrfLighting.Base.SpecularIBLResponse;
#if ENABLE_CLEAR_COAT
    Response = Response * ClearcoatAttenuation + SrfLighting.Clearcoat.SpecularIBLResponse * Shading.Clearcoat.Factor;
#endif
    return Response * Shading.Occlusion;
}

ResolvedLighting ResolveLighting(in SurfaceShadingInfo  Shading,
                                 in SurfaceLightingInfo SrfLighting)
{
    ResolvedLighting Result;
    Result.Color                = GetBaseLayerLighting(Shading, SrfLighting) + Shading.Emissive;
    Result.SpecularIBL          = GetBaseLayerSpecularIBL(Shading, SrfLighting);
    Result.ClearcoatAttenuation = 1.0;

#if ENABLE_TRANSMISSION
    Result.Color += SrfLighting.TransmittedRadiance;
#endif

#if ENABLE_SHEEN
    Result.Color += GetSheenLighting(Shading, SrfLighting);
#endif

#if ENABLE_CLEAR_COAT
    Result.ClearcoatAttenuation = GetClearcoatAttenuation(Shading);
    Result.Color                = Result.Color * Result.ClearcoatAttenuation + GetClearcoatLighting(Shading, SrfLighting);
    Result.SpecularIBL          = Result.SpecularIBL * Result.ClearcoatAttenuation + GetClearcoatIBL(Shading, SrfLighting);
#endif

    Result.SpecularIBLResponse = GetSpecularIBLResponse(Shading, SrfLighting, Result.ClearcoatAttenuation);
    return Result;
}

#ifdef DEBUG_VIEW
float3 GetDebugColor(in SurfaceShadingInfo  Shading,
                     in SurfaceLightingInfo SrfLighting)
{
#if (DEBUG_VIEW == DEBUG_VIEW_OCCLUSION)
    {
        return Shading.Occlusion * float3(1.0, 1.0, 1.0);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_EMISSIVE)
    {
        return Shading.Emissive.rgb;
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_METALLIC)
    {
        return Shading.BaseLayer.Metallic * float3(1.0, 1.0, 1.0);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_ROUGHNESS)
    {
        return Shading.BaseLayer.Srf.PerceptualRoughness * float3(1.0, 1.0, 1.0);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_DIFFUSE_COLOR)
    {
        return Shading.BaseLayer.Srf.DiffuseColor;
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_SPECULAR_COLOR)
    {
        return Shading.BaseLayer.Srf.Reflectance0;
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_REFLECTANCE90)
    {
        return Shading.BaseLayer.Srf.Reflectance90;
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_SHADING_NORMAL)
    {
        return Shading.BaseLayer.Normal * float3(0.5, 0.5, 0.5) + float3(0.5, 0.5, 0.5);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_NDOTV)
    {
        return Shading.BaseLayer.NdotV * float3(1.0, 1.0, 1.0);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_PUNCTUAL_LIGHTING)
    {
        return SrfLighting.Base.Punctual;
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_DIFFUSE_IBL && USE_IBL)
    {
        return SrfLighting.Base.DiffuseIBL;
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_SPECULAR_IBL && USE_IBL)
    {
        return SrfLighting.Base.SpecularIBL;
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_CLEAR_COAT && ENABLE_CLEAR_COAT)
    {
        return GetClearcoatLighting(Shading, SrfLighting);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_CLEAR_COAT_FACTOR && ENABLE_CLEAR_COAT)
    {
        return Shading.Clearcoat.Factor * float3(1.0, 1.0, 1.0);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_CLEAR_COAT_ROUGHNESS && ENABLE_CLEAR_COAT)
    {
        return Shading.Clearcoat.Srf.PerceptualRoughness * float3(1.0, 1.0, 1.0);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_CLEAR_COAT_NORMAL && ENABLE_CLEAR_COAT)
    {
        return Shading.Clearcoat.Normal * float3(0.5, 0.5, 0.5) + float3(0.5, 0.5, 0.5);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_SHEEN && ENABLE_SHEEN)
    {
        return GetSheenLighting(Shading, SrfLighting);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_SHEEN_COLOR && ENABLE_SHEEN)
    {
        return Shading.Sheen.Color.rgb;
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_SHEEN_ROUGHNESS && ENABLE_SHEEN)
    {
        return Shading.Sheen.Roughness * float3(1.0, 1.0, 1.0);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_SPECULAR_FACTOR && ENABLE_SPECULAR)
    {
        return Shading.BaseLayer.SpecularFactor * float3(1.0, 1.0, 1.0);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_SPECULAR_COLOR_FACTOR && ENABLE_SPECULAR)
    {
        return Shading.BaseLayer.SpecularColorFactor;
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_ANISOTROPY_STRENGTH && ENABLE_ANISOTROPY)
    {
        return Shading.Anisotropy.Strength * float3(1.0, 1.0, 1.0);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_ANISOTROPY_DIRECTION && ENABLE_ANISOTROPY)
    {
        return float3(Shading.Anisotropy.Direction * 0.5 + 0.5, 0.0);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_IRIDESCENCE && ENABLE_IRIDESCENCE)
    {        
        return Shading.BaseLayer.Srf.IridescenceFresnel;
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_IRIDESCENCE_FACTOR && ENABLE_IRIDESCENCE)
    {        
        return Shading.BaseLayer.Srf.IridescenceFactor * float3(1.0, 1.0, 1.0);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_IRIDESCENCE_THICKNESS && ENABLE_IRIDESCENCE)
    {
        return Shading.Iridescence.Thickness * float3(1.0, 1.0, 1.0) / 1200.0;
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_TRANSMISSION && ENABLE_TRANSMISSION)
    {
        return Shading.Transmission * float3(1.0, 1.0, 1.0);
    }
#elif (DEBUG_VIEW == DEBUG_VIEW_THICKNESS && ENABLE_VOLUME)
    {
        return Shading.VolumeThickness * float3(1.0, 1.0, 1.0);
    }
#endif
    
    return float3(0.0, 0.0, 0.0);
}
#endif // DEBUG_VIEW

#endif // _PBR_SHADING_FXH_
