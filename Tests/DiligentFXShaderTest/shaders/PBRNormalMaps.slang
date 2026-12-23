#include "HLSLDefinitions.fxh"
#include "PBR_Shading.fxh"
#include "AtlasSampling.fxh"

// Each map contains a single texel, so always sample mip zero.
#define USE_TEXTURE_ATLAS 1
#define SampleTextureAtlas(Tex, Sampler, Attribs) Tex.SampleLevel(Sampler, float3(Attribs.f2UV, Attribs.fSlice), 0)
#include "RenderPBR/LightingContext.fxh"
#undef SampleTextureAtlas
#undef USE_TEXTURE_ATLAS

// Use a flat surface whose tangent frame aligns with the world axes.
export __extern_cpp float3 ReadNormals(Texture2DArray BaseMap, Texture2DArray ClearcoatMap, SamplerState Sampler,
                                      float BaseScale, float ClearcoatScale, out float3 ClearcoatNormal)
{
    LightingContext Context;
    Context.g_NormalMap          = BaseMap;
    Context.g_NormalMap_sampler  = Sampler;
    Context.g_ClearCoatNormalMap = ClearcoatMap;
    Context.g_ClearCoat_sampler  = Sampler;

    PBRMaterialShaderInfo Material = (PBRMaterialShaderInfo)0;
    Material.Basic.NormalScale          = BaseScale;
    Material.Basic.ClearcoatNormalScale = ClearcoatScale;
    Material.Textures[NormalTextureAttribId].PackedProps          = 1u; // UV0
    Material.Textures[ClearCoatNormalTextureAttribId].PackedProps = 1u;

    PerturbNormalInfo NormalInfo;
    NormalInfo.Normal  = float3(0, 0, 1);
    NormalInfo.Face    = 1;
    NormalInfo.dPos_dx = float3(1, 0, 0);
    NormalInfo.dPos_dy = float3(0, -1, 0);
    LightingContext.NormalMapUVInfo UV = (LightingContext.NormalMapUVInfo)0;
    UV.dUV_dx = float2(1, 0);
    UV.dUV_dy = float2(0, 1);

    LightingContext.VSOutput       VSOut = (LightingContext.VSOutput)0;
    LightingContext.TextureMipBias Bias  = Context.GetTextureMipBias(0);
    ClearcoatNormal = Context.ReadClearcoatLayerProperties(VSOut, Material, Bias, NormalInfo, UV).Normal;
    return Context.ReadBaseLayerProperties(VSOut, Material, Bias, float4(1, 1, 1, 1),
                                           NormalInfo, UV, NormalInfo.Normal).Normal;
}
