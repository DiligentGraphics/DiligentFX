#include "BasicStructures.fxh"
#include "FullScreenTriangleVSOutput.fxh"
#include "PostFX_Common.fxh"

cbuffer cbCameraAttribs
{
    CameraAttribs g_CurrCamera;
    CameraAttribs g_PrevCamera;
}

Texture2D<float> g_TextureDepth;

float ReprojectDepth(float2 Position, out float Depth)
{
    Depth = g_TextureDepth.Load(int3(int2(Position), 0));

    float3 CurrScreenCoord = float3(Position * g_CurrCamera.f4ViewportSize.zw, Depth);
    CurrScreenCoord.xy += F3NDC_XYZ_TO_UVD_SCALE.xy * g_CurrCamera.f2Jitter;

    float3 WorldPosition = InvProjectPosition(CurrScreenCoord, g_CurrCamera.mViewProjInv);
    float3 PrevScreenCoord = ProjectPosition(WorldPosition, g_PrevCamera.mViewProj);

    return PrevScreenCoord.z;
}

float ComputeReprojectedDepthPS(in FullScreenTriangleVSOutput VSOut) : SV_Target0
{
    float Depth;
    return ReprojectDepth(VSOut.f4PixelPos.xy, Depth);
}

void ComputeReprojectedDepthAndMipZeroPS(in FullScreenTriangleVSOutput VSOut,
                                         out float ReprojectedDepth : SV_Target0,
                                         out float OriginalDepth    : SV_Target1)
{
    ReprojectedDepth = ReprojectDepth(VSOut.f4PixelPos.xy, OriginalDepth);
}
