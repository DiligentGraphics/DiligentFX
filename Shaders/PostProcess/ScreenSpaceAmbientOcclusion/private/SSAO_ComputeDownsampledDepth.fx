#include "SSAO_Common.fxh"
#include "FullScreenTriangleVSOutput.fxh"

Texture2D<float> g_TextureDepth;

float ComputeDownsampledDepthPS(in FullScreenTriangleVSOutput VSOut) : SV_Target0
{
    int2 ViewportSize;
    g_TextureDepth.GetDimensions(ViewportSize.x, ViewportSize.y);
    return LoadOcclusionDepth(g_TextureDepth, int2(VSOut.f4PixelPos.xy), ViewportSize);
}
