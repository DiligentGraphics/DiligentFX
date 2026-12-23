#include "HLSLDefinitions.fxh"
#include "PostFX_Common.fxh"

export __extern_cpp float3 ReconstructViewPosition(float3 Coord, float4x4 Projection)
{
    return ScreenXYDepthToViewSpace(Coord, Projection);
}

export __extern_cpp float3 ReconstructViewDirection(float3 Coord, float4x4 Projection)
{
    float3 PositionVS = ScreenXYDepthToViewSpace(Coord, Projection);
    return GetViewDirectionVS(PositionVS, Projection);
}
