#include "RenderPBR/LightingContext.fxh"

#if USE_VERTEX_TANGENTS
#include "VertexProcessing.fxh"

// Run the vertex shader with the input width selected by the test layout.
struct VertexContext
{
    PBRFrameAttribs     g_Frame;
    PBRPrimitiveAttribs g_Primitive;

#pragma warning(push)
#pragma warning(disable: 15205)
#undef PRIMITIVE
#define cbuffer struct
#define VERTEX_POS_PACK_MODE_64_BIT 1
#include "RenderPBR.vsh"
#undef cbuffer
#pragma warning(pop)
};

float4 TransformTangent(float Handedness, float ScaleY)
{
    VertexContext Vertex;
    Vertex.g_Frame     = (PBRFrameAttribs)0;
    Vertex.g_Primitive = (PBRPrimitiveAttribs)0;
    Vertex.g_Primitive.Transforms.NodeMatrix = float4x4(1, 0,      0, 0,
                                                       0, ScaleY, 0, 0,
                                                       0, 0,      1, 0,
                                                       0, 0,      0, 1);
    VertexContext.VSInput VSIn = (VertexContext.VSInput)0;
    VSIn.Tangent.xyz = float3(1, 0, 0);
#if TANGENT_COMPONENTS == 4
    VSIn.Tangent.w = Handedness;
#endif
    VertexContext.VSOutput VSOut;
    Vertex.main(VSIn, VSOut);
    return VSOut.Tangent;
}
#endif

// A white metal on the XY plane with an optional reflection across the XZ plane.
SurfaceShadingInfo GetMetalShading(float Strength, float Rotation, float3 View, float3 TSNormal,
                                   float Handedness, float ScaleY)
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
    NormalInfo.dPos_dy = float3(0, ScaleY, 0);
    LightingContext.NormalMapUVInfo UV = (LightingContext.NormalMapUVInfo)0;
    // On this XY plane, glTF's positive bitangent points toward decreasing V.
    UV.dUV_dx = float2(1, 0);
    UV.dUV_dy = float2(0, -Handedness);
#if USE_VERTEX_TANGENTS
    VSOut.Tangent = TransformTangent(Handedness, ScaleY);
#endif

    SurfaceShadingInfo Shading = (SurfaceShadingInfo)0;
    Shading.View               = View;
    Shading.BaseLayer.Metallic = 1;
    Shading.BaseLayer.Normal   = PerturbNormal(NormalInfo, UV.dUV_dx, UV.dUV_dy, TSNormal, true);
    Shading.BaseLayer.NdotV    = dot_sat(Shading.BaseLayer.Normal, View);
    Shading.BaseLayer.Srf      = ReconstructSurfaceReflectance(float3(1, 1, 1), 1, 0.1);
    Shading.Anisotropy         = Context.ReadAnisotropyProperties(
        VSOut, Context.g_Material, Context.GetTextureMipBias(0), Shading.BaseLayer, NormalInfo, UV);
    return Shading;
}

// A 45-degree rotation makes opposite frame handedness produce perpendicular axes.
export __extern_cpp float3 AnisotropyAxis(float3 TSNormal, float Handedness, float ScaleY)
{
    return GetMetalShading(1, PI / 4, float3(0, 0, 1), TSNormal, Handedness, ScaleY).Anisotropy.Tangent;
}

// Illuminate the metal with a unit directional light at the camera.
export __extern_cpp float ShadeMetal(float Strength, float Rotation, float3 View, float3 TSNormal, out float Isotropic)
{
    SurfaceShadingInfo Shading = GetMetalShading(Strength, Rotation, View, TSNormal, 1, 1);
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
