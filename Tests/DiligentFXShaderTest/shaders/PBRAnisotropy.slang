#include "RenderPBR/LightingContext.fxh"

// A white metal with a unit directional light at the camera. Supply the decoded
// normal map texel and matching position and UV gradients for a flat XY plane.
export __extern_cpp float ShadeMetal(float Strength, float Rotation, float3 View, float3 TSNormal, out float Isotropic)
{
    LightingContext Context;
    Context.g_Material = (PBRMaterialShaderInfo)0;
    Context.g_Material.Anisotropy.Strength = Strength;
    Context.g_Material.Anisotropy.Rotation = Rotation;

    LightingContext.VSOutput VSOut = (LightingContext.VSOutput)0;
    PerturbNormalInfo NormalInfo;
    NormalInfo.Normal  = float3(0, 0, 1);
    NormalInfo.Face    = 1;
    NormalInfo.dPos_dx = float3(1, 0, 0);
    NormalInfo.dPos_dy = float3(0, 1, 0);
    LightingContext.NormalMapUVInfo UV = (LightingContext.NormalMapUVInfo)0;
    UV.dUV_dx = float2(1, 0);
    UV.dUV_dy = float2(0, 1);

    SurfaceShadingInfo Shading = (SurfaceShadingInfo)0;
    Shading.View               = View;
    Shading.BaseLayer.Metallic = 1;
    Shading.BaseLayer.Normal   = PerturbNormal(NormalInfo, UV.dUV_dx, UV.dUV_dy, TSNormal, true);
    Shading.BaseLayer.NdotV    = dot_sat(Shading.BaseLayer.Normal, View);
    Shading.BaseLayer.Srf      = ReconstructSurfaceReflectance(float3(1, 1, 1), 1, 0.1);
    Shading.Anisotropy         = Context.ReadAnisotropyProperties(
        VSOut, Context.g_Material, Context.GetTextureMipBias(0), Shading.BaseLayer, NormalInfo, UV);
    Isotropic = ApplyDirectionalLightGGX(-View, float3(1, 1, 1), Shading.BaseLayer.Srf, Shading.BaseLayer.Normal, View).r;

    PBRLightAttribs Light = (PBRLightAttribs)0;
    Light.Type       = PBR_LIGHT_TYPE_DIRECTIONAL;
    Light.DirectionX = -View.x;
    Light.DirectionY = -View.y;
    Light.DirectionZ = -View.z;
    Light.IntensityR = 1;
    Light.IntensityG = 1;
    Light.IntensityB = 1;
    SurfaceLightingInfo Lighting = GetDefaultSurfaceLightingInfo();
    ApplyPunctualLight(Shading, Light, Lighting);
    return Lighting.Base.Punctual.r;
}
