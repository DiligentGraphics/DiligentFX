#include "HLSLDefinitions.fxh"
#include "PBR_Shading.fxh"

// For UV = (x, scale * y) at (1, 1), each derivative is one component of the selected UV.
#define ddx(UV) float2((UV).x, 0)
#define ddy(UV) float2(0, (UV).y)
#include "RenderPBR/LightingContext.fxh"
#undef ddy
#undef ddx

// Reconstruct a 45-degree anisotropy axis on the XY plane without vertex tangents.
export __extern_cpp float3 AnisotropyAxis(float ScaleV0, float ScaleV1, int Selector, out float NormalMapSelector)
{
    LightingContext Context;
    Context.g_Material = (PBRMaterialShaderInfo)0;
    Context.g_Material.Anisotropy.Strength = 1;
    Context.g_Material.Anisotropy.Rotation = PI / 4;

    LightingContext.VSOutput VSOut = (LightingContext.VSOutput)0;
    VSOut.UV0 = float2(1, ScaleV0);
    VSOut.UV1 = float2(1, ScaleV1);

    PBRMaterialTextureAttribs Attribs = Context.GetDefaultTextureAttribs();
    if (Selector >= 0)
    {
        Attribs.PackedProps |= uint(Selector + 1);
    }

    LightingContext.NormalMapUVInfo UV = Context.GetNormalMapUVInfo(VSOut, Attribs);
    NormalMapSelector = UV.Selector;

    PerturbNormalInfo NormalInfo;
    NormalInfo.Normal  = float3(0, 0, 1);
    NormalInfo.Face    = 1;
    NormalInfo.dPos_dx = float3(1, 0, 0);
    NormalInfo.dPos_dy = float3(0, 1, 0);

    BaseLayerShadingInfo Base = (BaseLayerShadingInfo)0;
    Base.Normal = NormalInfo.Normal;
    return Context.ReadAnisotropyProperties(VSOut, Context.g_Material, Context.GetTextureMipBias(0),
                                            Base, NormalInfo, UV).Tangent;
}
