#include "HLSLDefinitions.fxh"
#include "PBR_Structures.fxh"
#include "AtlasSampling.fxh"

struct VSOutput
{
    float2 UV0;
};

static const float2 GradientX = float2(0.125, 0.0);
static const float2 GradientY = float2(0.0, 0.25);

// Capture both explicit gradients and the smooth coordinate used for LOD queries.
float4 ReadAtlasGradients(SampleTextureAtlasAttribs Attribs)
{
    return float4(Attribs.f2dSmoothUV_dx.x, Attribs.f2dSmoothUV_dy.y, Attribs.f2SmoothUV.x, 1.0);
}

// A CPU invocation has no neighboring pixels or hardware texture filtering.
#define USE_TEXCOORD0 1
#define USE_TEXTURE_ATLAS 1
#define ddx(UV) GradientX
#define ddy(UV) GradientY
#define SampleTextureAtlas(Tex, Sampler, Attribs) ReadAtlasGradients(Attribs)
#pragma warning(push)
#pragma warning(disable: 15205) // Unused material features default to zero.
#include "PBR_Textures.fxh"
#pragma warning(pop)
#undef SampleTextureAtlas
#undef ddy
#undef ddx
#undef USE_TEXTURE_ATLAS
#undef USE_TEXCOORD0

// Exercise the shader variant with occlusion sampling compiled out.
export __extern_cpp float OcclusionWithoutMap(float Strength)
{
    PBRMaterialShaderInfo Material = (PBRMaterialShaderInfo)0;
    Material.Basic.OcclusionFactor = Strength;
    return GetOcclusion((VSOutput)0, Material, GetTextureMipBias(0));
}

export __extern_cpp float3 AtlasGradients(float Bias, bool NormalMap, Texture2DArray Texture, SamplerState Sampler)
{
    VSOutput VSOut;
    VSOut.UV0 = float2(0.75, 0.5);

    PBRMaterialTextureAttribs Attribs = (PBRMaterialTextureAttribs)0;
    Attribs.PackedProps         = (ATLAS_MAX_MIP_LEVEL_COUNT << 9u) | 1u; // UV0, no additional mip limit.
    Attribs.AtlasUVScaleAndBias = float4(0.5, 0.125, 0.5, 0.4375);

    TextureMipBias MipBias = GetTextureMipBias(Bias);
    if (NormalMap)
    {
        // The caller supplies normal map coordinates and derivatives in atlas space.
        return SampleNormalTexture(Attribs, Texture, Sampler, 1.0, VSOut.UV0, VSOut.UV0, GradientX, GradientY, MipBias);
    }

    return SampleTexture(Texture, Sampler, 1.0, VSOut, Attribs, MipBias, float4(0.0)).xyz;
}
