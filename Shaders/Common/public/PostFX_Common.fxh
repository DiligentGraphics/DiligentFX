#ifndef _POST_FX_COMMON_FXH_
#define _POST_FX_COMMON_FXH_

#include "ShaderUtilities.fxh"

#ifndef POSTFX_OPTION_OCTAHEDRAL_NORMALS
#   define POSTFX_OPTION_OCTAHEDRAL_NORMALS 0
#endif

#define M_PI                      3.14159265358979
#define M_HALF_PI                 1.57079632679490
#define M_EPSILON                 1e-3
#define M_GOLDEN_RATIO            1.61803398875

#define FLT_EPS                   5.960464478e-8
#define FLT_MAX                   3.402823466e+38
#define FLT_MIN                   1.175494351e-38

// Return the direction without normalizing it. SSR can normalize after the view transform.
float3 DecodePostFXNormal(float3 SampledNormal)
{
#if POSTFX_OPTION_OCTAHEDRAL_NORMALS
    return UnpackOctahedralNormal(SampledNormal.xy);
#else
    return SampledNormal;
#endif
}

// XYZ buffers already store unit normals.
float3 DecodePostFXUnitNormal(float3 SampledNormal)
{
#if POSTFX_OPTION_OCTAHEDRAL_NORMALS
    return normalize(DecodePostFXNormal(SampledNormal));
#else
    return SampledNormal;
#endif
}

struct CRNG
{
    uint Seed;
};

uint PCGHash(uint Seed)
{
    uint State = Seed * 747796405u + 2891336453u;
    uint Word = ((State >> ((State >> 28u) + 4u)) ^ State) * 277803737u;
    return (Word >> 22u) ^ Word;
}

CRNG InitCRND(uint2 id, uint FrameIndex)
{
    CRNG Rng;
    Rng.Seed = FrameIndex + PCGHash((id.x << 16u) | id.y);
    return Rng;
}

float Rand(inout CRNG Rng)
{
    Rng.Seed = PCGHash(Rng.Seed);
    return asfloat(0x3f800000u | (Rng.Seed >> 9u)) - 1.0;
}

float Luminance(float3 Color)
{
    return dot(Color, float3(0.299f, 0.587f, 0.114f));
}

uint ComputeHalfResolutionOffset(uint2 PixelCoord)
{
    // This is the packed matrix:
    //  0 1 2 3
    //  3 2 1 0
    //  1 0 3 2
    //  2 3 0 1
    uint PackedOffsets = 1320229860u;
    uint Idx = ((PixelCoord.x & 0x3u) << 3u) + ((PixelCoord.y & 0x3u) << 1u);
    return (PackedOffsets >> Idx) & 0x3u;
}

float Bayer4x4(uint2 SamplePos, uint FrameIndex)
{
    uint2 SamplePosWrap = SamplePos & 3u;
    uint A = 2068378560u * (1u - (SamplePosWrap.x >> 1u)) + 1500172770u * (SamplePosWrap.x >> 1u);
    uint B = (SamplePosWrap.y + ((SamplePosWrap.x & 1u) << 2u)) << 2u;
    uint SampleOffset = FrameIndex;
    uint Bayer = ((A >> B) + SampleOffset) & 0xFu;
    return float(Bayer) / 16.0;
}

float4 GetRotator(float Angle)
{
    float Sin = 0.0;
    float Cos = 0.0;
    sincos(Angle, Sin, Cos);
    return float4(Cos, Sin, -Sin, Cos);
}

float4 CombineRotators(float4 R1, float4 R2)
{
    return R1.xyxy * R2.xxzz + R1.zwzw * R2.yyww;
}

float2 RotateVector(float4 Rotator, float2 Vec)
{
    return Vec.x * Rotator.xz + Vec.y * Rotator.yw;
}

float3 ProjectPosition(float3 Origin, float4x4 Transform)
{
    float4 Projected = mul(float4(Origin, 1.0), Transform);
    Projected.xyz /= Projected.w;
    Projected.xy = NormalizedDeviceXYToTexUV(Projected.xy);
    Projected.z = NormalizedDeviceZToDepth(Projected.z);
    return Projected.xyz;
}

// Project the ray direction without projecting a point that may be on or behind the camera.
float3 ProjectDirection(float3 Direction, float3 OriginSS, float4x4 Mat)
{
    float4 ClipDirection = mul(float4(Direction, 0.0), Mat);
    float3 OriginNDC     = float3(TexUVToNormalizedDeviceXY(OriginSS.xy), DepthToNormalizedDeviceZ(OriginSS.z));
    // Differentiate clip.xyz / clip.w along the ray. The positive 1 / origin.w scale
    // does not affect the direction. For orthographic projections, ClipDirection.w is zero.
    return (ClipDirection.xyz - OriginNDC * ClipDirection.w) * F3NDC_XYZ_TO_UVD_SCALE;
}

float3 InvProjectPosition(float3 Coord, float4x4 Transform)
{
    Coord.xy = TexUVToNormalizedDeviceXY(Coord.xy);
    Coord.z = DepthToNormalizedDeviceZ(Coord.z);
    float4 Projected = mul(float4(Coord, 1.0), Transform);
    return Projected.xyz /= Projected.w;
}

float3 ScreenXYDepthToViewSpace(float3 Coord, float4x4 Transform)
{
    float2 NDC       = TexUVToNormalizedDeviceXY(Coord.xy);
    float  ViewZ     = DepthToCameraZ(Coord.z, Transform);
    float2 ProjScale = float2(MATRIX_ELEMENT(Transform, 0, 0), MATRIX_ELEMENT(Transform, 1, 1));

    // Undo the projection offset (including TAA jitter) before scaling perspective XY by view-space Z.
    bool   IsPerspective = MATRIX_ELEMENT(Transform, 3, 3) == 0.0;
    float2 ProjOffset    = IsPerspective ? MATRIX_ROW(Transform, 2).xy : MATRIX_ROW(Transform, 3).xy;
    float2 XY            = (NDC - ProjOffset) * (IsPerspective ? ViewZ : 1.0);
    return float3(XY / ProjScale, ViewZ);
}

bool IsInsideScreen(int2 PixelCoord, int2 Dimension)
{
    return PixelCoord.x >= 0 &&
           PixelCoord.y >= 0 &&
           PixelCoord.x < Dimension.x &&
           PixelCoord.y < Dimension.y;
}

bool IsInsideScreen(float2 PixelCoord, float2 Dimension)
{
    return PixelCoord.x >= 0.0 &&
           PixelCoord.y >= 0.0 &&
           PixelCoord.x < Dimension.x &&
           PixelCoord.y < Dimension.y;
}

// Derive the size from mip zero for Android and WebGL. Each axis stops shrinking at one texel.
int2 GetMipDimensions(int2 BaseDimensions, int MipLevel)
{
    return max(BaseDimensions >> MipLevel, int2(1, 1));
}

int2 ClampScreenCoord(int2 PixelCoord, int2 Dimension)
{
    return clamp(PixelCoord, int2(0, 0), Dimension - int2(1, 1));
}

#ifdef SUPPORTED_SHADER_SRV
// XY are the source dimensions and Z is the mip level relative to the bound view.
int3 GetSourceMipInfo(Texture2D<float> Source, uint InstanceID)
{
    int2 Dimensions;
    Source.GetDimensions(Dimensions.x, Dimensions.y);
#   if SUPPORTED_SHADER_SRV
    return int3(Dimensions, 0);
#   else
    // GenerateMips encodes the source level in the vertex ID when the full chain is bound.
    int MipLevel = int(InstanceID);
    return int3(GetMipDimensions(Dimensions, MipLevel), MipLevel);
#   endif
}

float LoadSourceMip(Texture2D<float> Source, int2 Position, int3 MipInfo)
{
    return Source.Load(int3(ClampScreenCoord(Position, MipInfo.xy), MipInfo.z));
}
#endif

float ComputeSpatialWeight(float Distance, float Sigma)
{
    return exp(-(Distance) / (2.0 * Sigma * Sigma));
}

// Samples a depth buffer at the given unnormalized coordinates and returns the interpolated
// camera space Z value.
float SampleCameraZFromDepthUC(Texture2D<float> DepthBuffer, 
                               int2             Dimensions,
                               float2           Location,
                               int              MipLevel,
                               float4x4         Proj)
{
    int4   FetchCoords;
    float4 Weights;
    GetBilinearSamplingInfoUC(Location, Dimensions, FetchCoords, Weights);

    float Z00 = DepthToCameraZ(DepthBuffer.Load(int3(FetchCoords.xy, MipLevel)), Proj);
    float Z10 = DepthToCameraZ(DepthBuffer.Load(int3(FetchCoords.zy, MipLevel)), Proj);
    float Z01 = DepthToCameraZ(DepthBuffer.Load(int3(FetchCoords.xw, MipLevel)), Proj);
    float Z11 = DepthToCameraZ(DepthBuffer.Load(int3(FetchCoords.zw, MipLevel)), Proj);
    
    return dot(float4(Z00, Z10, Z01, Z11), Weights);
}

float SampleCameraZFromDepthUC(Texture2D<float> DepthBuffer, 
                               float2           Location,
                               int              MipLevel,
                               float4x4         Proj)
{
    int2 Dimensions;
    DepthBuffer.GetDimensions(Dimensions.x, Dimensions.y);
    return SampleCameraZFromDepthUC(DepthBuffer, Dimensions, Location, MipLevel, Proj);
}

#endif // _POST_FX_COMMON_FXH_
