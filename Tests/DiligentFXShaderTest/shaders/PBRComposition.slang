#include "RenderPBR/LightingContext.fxh"

// Shade a flat dielectric facing the camera. A normal directional light of
// intensity pi returns the diffuse albedo for a perfectly diffuse surface.
export __extern_cpp float3 ShadePixel(float3 BaseColor, float IOR, float Transmission, float Thickness,
                                     float RedSheen, float Clearcoat, int LightCount, float LastMip,
                                     float3 Position, bool Orthographic, Texture2D Background,
                                     Texture2D GGX, Texture2D Sheen, TextureCube Irradiance,
                                     TextureCube PrefilteredEnv, SamplerState Sampler)
{
    LightingContext Context;
    Context.g_LinearClampSampler = Sampler;
    Context.g_TransmissionBuffer = Background;
    Context.g_PreintegratedSheen = Sheen;
#if USE_IBL
    Context.g_PreintegratedGGX       = GGX;
    Context.g_IrradianceMap          = Irradiance;
    Context.g_PrefilteredEnvMap      = PrefilteredEnv;
    Context.g_PrefilteredSheenEnvMap = PrefilteredEnv;
#endif

    float4x4 Identity = float4x4(1, 0, 0, 0,
                                 0, 1, 0, 0,
                                 0, 0, 1, 0,
                                 0, 0, 0, 1);
    Context.g_Primitive = (PBRPrimitiveAttribs)0;
    Context.g_Primitive.Transforms.NodeMatrix = Identity;

    PBRFrameAttribs Frame = (PBRFrameAttribs)0;
    Frame.Camera.f4ViewportSize              = float4(4, 4, 0.25, 0.25);
    Frame.Camera.mViewInv                    = Identity;
    Frame.Camera.mProj[3][3]                 = Orthographic ? 1.0 : 0.0;
    Frame.Camera.mViewProj                   = Identity;
    Frame.Renderer.TransmissionBufferLastMip = LastMip;
    Frame.Renderer.EnvironmentRotation       = float2(1, 0);
    Frame.Renderer.IBLScale                  = float4(1, 1, 1, 1);
    Frame.Renderer.LightCount                = LightCount;
    Frame.Lights[0].Type                     = PBR_LIGHT_TYPE_DIRECTIONAL;
    Frame.Lights[0].DirectionZ               = 1;
    Frame.Lights[0].IntensityR               = PI;
    Frame.Lights[0].IntensityG               = PI;
    Frame.Lights[0].IntensityB               = PI;
    Frame.Lights[1].Type                     = PBR_LIGHT_TYPE_DIRECTIONAL;
    Frame.Lights[1].DirectionZ               = 1;
    Frame.Lights[1].IntensityR               = PI;
    Context.g_Frame = Frame;

    PBRMaterialShaderInfo Material = (PBRMaterialShaderInfo)0;
    Material.Basic.Workflow                            = PBR_WORKFLOW_METALLIC_ROUGHNESS;
    Material.Basic.IOR_or_SpecularFactorR              = IOR;
    Material.Basic.RoughnessFactor_or_GlossinessFactor = 1;
    Material.Basic.ClearcoatFactor                     = Clearcoat;
    Material.Basic.ClearcoatRoughnessFactor            = 1;
    Material.Sheen.ColorFactorR                        = RedSheen;
    Material.Sheen.RoughnessFactor                     = 0.5;
    Material.Transmission.Factor                       = Transmission;
    Material.Volume.ThicknessFactor                    = Thickness;
    Material.Volume.AttenuationDistance                = 1;
    Material.Volume.AttenuationColorR                  = 0.5;
    Material.Volume.AttenuationColorG                  = 1;
    Material.Volume.AttenuationColorB                  = 0.25;
    Context.g_Material = Material;

    LightingContext.VSOutput VSOut;
    VSOut.ClipPos  = float4(2, 2, 0.5, 1);
    VSOut.WorldPos = Position;
    PerturbNormalInfo NormalInfo = (PerturbNormalInfo)0;
    NormalInfo.Normal = float3(0, 0, -1);
    NormalInfo.Face   = 1;
    LightingContext.NormalMapUVInfo NoMap = (LightingContext.NormalMapUVInfo)0;
    NoMap.Selector = -1;

    SurfaceShadingInfo Shading = Context.GetSurfaceShadingInfo(
        VSOut, Material, Context.GetTextureMipBias(0), float4(BaseColor, 1), NormalInfo, NoMap, NoMap);
    SurfaceLightingInfo Lighting = GetDefaultSurfaceLightingInfo();
    Context.AccumulateLighting(VSOut, BaseColor, Shading, Lighting);
    return ResolveLighting(Shading, Lighting).Color;
}
