#include "HLSLDefinitions.fxh"
#include "PostFX_Common.fxh"

export __extern_cpp float3 ReconstructViewPosition(float3 Coord, float4x4 Projection)
{
    return ScreenXYDepthToViewSpace(Coord, Projection);
}
