#include "SSR_Common.fxh"
#include "FullScreenTriangleVSOutput.fxh"

Texture2D<float> g_SourceDepth;

void UpdateClosestDepth(int2 Location, int3 MipInfo, inout float MinDepth)
{
    float Depth = LoadSourceMip(g_SourceDepth, Location, MipInfo);
    MinDepth = ClosestDepth(MinDepth, Depth);
}

float ComputeHierarchicalDepthBufferPS(in FullScreenTriangleVSOutput VSOut) : SV_Target0
{
    int3 MipInfo          = GetSourceMipInfo(g_SourceDepth, VSOut.uInstID);
    int2 RemappedPosition = int2(2.0 * floor(VSOut.f4PixelPos.xy));

    float MinDepth = DepthFarPlane;
    UpdateClosestDepth(RemappedPosition + int2(0, 0), MipInfo, MinDepth);
    UpdateClosestDepth(RemappedPosition + int2(0, 1), MipInfo, MinDepth);
    UpdateClosestDepth(RemappedPosition + int2(1, 0), MipInfo, MinDepth);
    UpdateClosestDepth(RemappedPosition + int2(1, 1), MipInfo, MinDepth);

    bool IsWidthOdd  = (MipInfo.x & 1) != 0;
    bool IsHeightOdd = (MipInfo.y & 1) != 0;
    
    if (IsWidthOdd)
    {
        UpdateClosestDepth(RemappedPosition + int2(2, 0), MipInfo, MinDepth);
        UpdateClosestDepth(RemappedPosition + int2(2, 1), MipInfo, MinDepth);
    }
    
    if (IsHeightOdd)
    {
        UpdateClosestDepth(RemappedPosition + int2(0, 2), MipInfo, MinDepth);
        UpdateClosestDepth(RemappedPosition + int2(1, 2), MipInfo, MinDepth);
    }
    
    if (IsWidthOdd && IsHeightOdd)
    {
        UpdateClosestDepth(RemappedPosition + int2(2, 2), MipInfo, MinDepth);
    }

    return MinDepth;
}
