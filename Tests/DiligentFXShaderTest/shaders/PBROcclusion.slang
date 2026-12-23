#include "HLSLDefinitions.fxh"
#include "PBR_Shading.fxh"
#include "AtlasSampling.fxh"

// A constant one-texel atlas needs neither neighboring pixels nor mip selection.
#define USE_TEXTURE_ATLAS 1
#define ddx(UV) float2(0, 0)
#define ddy(UV) float2(0, 0)
#define SampleTextureAtlas(Tex, Sampler, Attribs) Tex.SampleLevel(Sampler, float3(Attribs.f2UV, Attribs.fSlice), 0)
#include "RenderPBR/LightingContext.fxh"
#undef SampleTextureAtlas
#undef ddy
#undef ddx
#undef USE_TEXTURE_ATLAS

// Read the visibility after both the material and frame controls have been applied.
export __extern_cpp float Visibility(float MaterialStrength, float FrameStrength, bool HasMap,
                                    Texture2DArray Map, SamplerState Sampler)
{
    LightingContext Context;
    Context.g_OcclusionMap         = Map;
    Context.g_OcclusionMap_sampler = Sampler;
    Context.g_Frame                = (PBRFrameAttribs)0;
    Context.g_Frame.Camera.f4Position.z        = 1;
    Context.g_Frame.Renderer.OcclusionStrength = FrameStrength;

    PBRMaterialShaderInfo Material = (PBRMaterialShaderInfo)0;
    Material.Basic.OcclusionFactor = MaterialStrength;
    Material.Textures[OcclusionTextureAttribId].PackedProps = HasMap ? 1u : 0u; // UV0 or no texture.
    Context.g_Material = Material;

    LightingContext.VSOutput VSOut = (LightingContext.VSOutput)0;
    PerturbNormalInfo NormalInfo = (PerturbNormalInfo)0;
    NormalInfo.Normal = float3(0, 0, 1);
    NormalInfo.Face   = 1;
    LightingContext.NormalMapUVInfo NoMap = (LightingContext.NormalMapUVInfo)0;
    NoMap.Selector = -1;
    return Context.GetSurfaceShadingInfo(VSOut, Material, Context.GetTextureMipBias(0),
                                         float4(1, 1, 1, 1), NormalInfo, NoMap, NoMap).Occlusion;
}
