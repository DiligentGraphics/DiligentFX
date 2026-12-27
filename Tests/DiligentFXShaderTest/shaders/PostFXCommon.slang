#include "HLSLDefinitions.fxh"
#define POSTFX_OPTION_OCTAHEDRAL_NORMALS 1
#include "PostFX_Common.fxh"

export __extern_cpp int2 MipDimensions(int2 BaseDimensions, int MipLevel)
{
    return GetMipDimensions(BaseDimensions, MipLevel);
}

export __extern_cpp float2 PackNormal(float3 Normal)
{
    return EncodeOctahedralNormal(Normal);
}

export __extern_cpp float3 ReadNormalDirection(float2 PackedNormal)
{
    return DecodePostFXNormal(float3(PackedNormal, 0.0));
}

export __extern_cpp float3 ReadNormal(float2 PackedNormal)
{
    return DecodePostFXUnitNormal(float3(PackedNormal, 0.0));
}

export __extern_cpp float3 ReconstructViewPosition(float3 Coord, float4x4 Projection)
{
    return ScreenXYDepthToViewSpace(Coord, Projection);
}

export __extern_cpp float3 ReconstructViewDirection(float3 Coord, float4x4 Projection)
{
    float3 PositionVS = ScreenXYDepthToViewSpace(Coord, Projection);
    return GetViewDirectionVS(PositionVS, Projection);
}

export __extern_cpp float3 ProjectRayDirection(float3 Origin, float3 Direction, float4x4 Projection, out float3 ShortStepDirection)
{
    float3 OriginSS = ProjectPosition(Origin, Projection);
    ShortStepDirection = normalize(ProjectPosition(Origin + 0.125 * Direction, Projection) - OriginSS);
    return normalize(ProjectDirection(Direction, OriginSS, Projection));
}

export __extern_cpp float3 WorldSpaceViewDirection(float3 PositionWS, float3 CameraPosWS, float4x4 ViewInv, float4x4 Projection)
{
    return GetViewDirectionWS(PositionWS, CameraPosWS, ViewInv, Projection);
}
