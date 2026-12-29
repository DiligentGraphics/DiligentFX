#include "BasicStructures.fxh"
#include "FullScreenTriangleVSOutput.fxh"
#include "PostFX_Common.fxh"

#if POSTFX_OPTION_INVERTED_DEPTH
    #define DepthFarPlane  0.0
#else
    #define DepthFarPlane  1.0
#endif // POSTFX_OPTION_INVERTED_DEPTH

cbuffer cbCameraAttribs
{
    CameraAttribs g_CurrCamera;
    CameraAttribs g_PrevCamera;
}

Texture2D<float>  g_TextureDepth;
Texture2D<float2> g_TextureMotion;

float SampleDepth(int2 PixelCoord)
{
    return g_TextureDepth.Load(int3(PixelCoord, 0));
}

float2 SampleMotion(int2 PixelCoord)
{
    return g_TextureMotion.Load(int3(PixelCoord, 0));
}

float2 SampleClosestMotion(int2 PixelCoord)
{
    // Clamp the 3x3 neighborhood once. An out-of-bounds depth load can return zero and win the closest-depth test.
    int2 Size = int2(g_CurrCamera.f4ViewportSize.xy);
    int2 Lo   = max(PixelCoord - 1, int2(0, 0));
    int2 Hi   = min(PixelCoord + 1, Size - 1);
    int3 X    = int3(Lo.x, PixelCoord.x, Hi.x);
    int3 Y    = int3(Lo.y, PixelCoord.y, Hi.y);

    float ClosestDepth = DepthFarPlane;
    int2  ClosestCoord = PixelCoord;

    [unroll]
    for (int x = 0; x < 3; x++)
    {
        [unroll]
        for (int y = 0; y < 3; y++)
        {
            int2  Coord         = int2(X[x], Y[y]);
            float NeighborDepth = SampleDepth(Coord);
#if POSTFX_OPTION_INVERTED_DEPTH
            if (NeighborDepth > ClosestDepth)
#else
            if (NeighborDepth < ClosestDepth)
#endif
            {
                ClosestCoord = Coord;
                ClosestDepth = NeighborDepth;
            }
        }
    }

    return SampleMotion(ClosestCoord);
}

float2 ComputeClosestMotionPS(in FullScreenTriangleVSOutput VSOut) : SV_Target0
{
    float4 Position = VSOut.f4PixelPos;
    return SampleClosestMotion(int2(Position.xy));
}
