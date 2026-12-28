#include "HLSLDefinitions.fxh"
#include "PostFX_Common.fxh"

// Two vertical strips spanning a single 2x2 downsampling block.
struct DepthTexture<T>
{
    T Left;
    T Right;

    T Load(int3 Coord)
    {
        return Coord.x == 0 ? Left : Right;
    }
};

#define Texture2D DepthTexture
#include "SSAO_Common.fxh"
#undef Texture2D

export __extern_cpp float DownsampleViewZ(float LeftZ, float RightZ, float4x4 Proj)
{
    DepthTexture<float> Depth;
    Depth.Left  = CameraZToDepth(LeftZ, Proj);
    Depth.Right = CameraZToDepth(RightZ, Proj);
    return DepthToCameraZ(LoadOcclusionDepth(Depth, int2(0, 0), int2(2, 2), Proj), Proj);
}
