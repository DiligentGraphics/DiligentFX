#include "BasicStructures.fxh"
#include "SSAO_Common.fxh"
#include "FullScreenTriangleVSOutput.fxh"

cbuffer cbCameraAttribs
{
    CameraAttribs g_Camera;
}

Texture2D<float> g_TextureDepth;

float ComputeDownsampledDepthPS(in FullScreenTriangleVSOutput VSOut) : SV_Target0
{
    return LoadOcclusionDepth(g_TextureDepth, int2(VSOut.f4PixelPos.xy), int2(g_Camera.f4ViewportSize.xy), g_Camera.mProj);
}
