#ifndef _SHADER_UTILITIES_FXH_
#define _SHADER_UTILITIES_FXH_

// Transforms camera-space Z to normalized device z coordinate
float CameraZToNormalizedDeviceZ(in float CameraZ, in float4x4 mProj)
{
    // In Direct3D and Vulkan, normalized device z range is [0, +1]
    // In OpengGL, normalized device z range is [-1, +1] (unless GL_ARB_clip_control extension is used to correct this nonsense).
    float m22 = MATRIX_ELEMENT(mProj, 2, 2);
    float m32 = MATRIX_ELEMENT(mProj, 3, 2);
    float m23 = MATRIX_ELEMENT(mProj, 2, 3);
    float m33 = MATRIX_ELEMENT(mProj, 3, 3);
    return (m22 * CameraZ + m32) / (m23 * CameraZ + m33);
}

float CameraZToDepth(in float CameraZ, in float4x4 mProj)
{
    // Transformations to/from normalized device coordinates are the
    // same in both APIs.
    // However, in GL, depth must be transformed to NDC Z first
    return NormalizedDeviceZToDepth(CameraZToNormalizedDeviceZ(CameraZ, mProj));
}

float NormalizedDeviceZToCameraZ(float NdcZ, in float4x4 mProj)
{
    float m22 = MATRIX_ELEMENT(mProj, 2, 2);
    float m32 = MATRIX_ELEMENT(mProj, 3, 2);
    float m23 = MATRIX_ELEMENT(mProj, 2, 3);
    float m33 = MATRIX_ELEMENT(mProj, 3, 3);
    return (m32 - NdcZ * m33) / (NdcZ * m23 - m22);
}

float DepthToCameraZ(in float fDepth, in float4x4 mProj)
{
    // Transformations to/from normalized device coordinates are the
    // same in both APIs.
    // However, in GL, depth must be transformed to NDC Z first
    return NormalizedDeviceZToCameraZ(DepthToNormalizedDeviceZ(fDepth), mProj);
}

float3 GetViewDirectionVS(float3 PositionVS, float4x4 Proj)
{
    // Orthographic rays are parallel and point toward the camera along view-space -Z.
    return MATRIX_ELEMENT(Proj, 3, 3) == 0.0 ? -normalize(PositionVS) : float3(0.0, 0.0, -1.0);
}

float3 GetViewDirectionWS(float3 PositionWS, float3 CameraPosWS, float4x4 ViewInv, float4x4 Proj)
{
    // The third row of the inverse view matrix is the camera's +Z axis in world space.
    float3 ViewDir = MATRIX_ELEMENT(Proj, 3, 3) == 0.0 ?
        CameraPosWS - PositionWS :
        -MATRIX_ROW(ViewInv, 2).xyz;
    return normalize(ViewDir);
}

// Transforms the normal from tangent space to world space using the
// position and UV derivatives.
float3 TransformTangentSpaceNormalGrad(in float3 dPos_dx,     // Position dx derivative
                                       in float3 dPos_dy,     // Position dy derivative
                                       in float2 dUV_dx,      // Normal map UV coordinates dx derivative
                                       in float2 dUV_dy,      // Normal map UV coordinates dy derivative
                                       in float3 MacroNormal, // Macro normal, must be normalized
                                       in float3 TSNormal     // Tangent-space normal
                                       )

{
    float d = dUV_dx.x * dUV_dy.y - dUV_dy.x * dUV_dx.y;
    if (d != 0.0)
    {
        // The derivative formulas divide the tangent and bitangent by d, but
        // the tangent is normalized and the bitangent is only used to determine
        // orientation. The determinant magnitude therefore cancels, and only
        // its sign is required.
        float dSign = d < 0.0 ? -1.0 : +1.0;

        float3 n = MacroNormal;
        float3 t = (dUV_dy.y * dPos_dx - dUV_dx.y * dPos_dy) * dSign;
        t -= n * dot(n, t);
        t *= rsqrt(max(dot(t, t), 1e-20));

        // Deriving the bitangent independently preserves both transform and
        // UV handedness. Normal maps consumed by this helper use the direction
        // opposite to dP/dV, so use the derivative to orient cross(T, N).
        float3 ReferenceB = (dUV_dx.x * dPos_dy - dUV_dy.x * dPos_dx) * dSign;
        float3 b = cross(t, n);
        b *= dot(b, ReferenceB) > 0.0 ? -1.0 : +1.0;

        float3x3 tbn = MatrixFromRows(t, b, n);

        return normalize(mul(TSNormal, tbn));
    }
    else
    {
        return MacroNormal;
    }
}

// Transforms the normal from tangent space to world space, without using the
// explicit tangent frame.
float3 TransformTangentSpaceNormal(in float3 Position,    // Vertex position in world space
                                   in float3 MacroNormal, // Macro normal, must be normalized
                                   in float3 TSNormal,    // Tangent-space normal
                                   in float2 NormalMapUV  // Normal map uv coordinates
                                   )
{
    float3 dPos_dx = ddx(Position);
    float3 dPos_dy = ddy(Position);

    float2 dUV_dx = ddx(NormalMapUV);
    float2 dUV_dy = ddy(NormalMapUV);

    return TransformTangentSpaceNormalGrad(dPos_dx, dPos_dy, dUV_dx, dUV_dy, MacroNormal, TSNormal);
}

float2 GetMotionVector(float2 ClipPos, float2 PrevClipPos, float2 Jitter, float2 PrevJitter)
{
    return (ClipPos - Jitter) - (PrevClipPos - PrevJitter);
}

float2 GetMotionVector(float2 ClipPos, float2 PrevClipPos)
{
    return ClipPos - PrevClipPos;
}

float2 TransformDirectionToSphereMapUV(float3 Direction, bool Row0IsNegativeY)
{
    float OneOverPi = 0.3183098862;
    float Latitude  = asin(Direction.y);
    Latitude *= Row0IsNegativeY ? +1.0 : -1.0;

    // Longitude is arbitrary at the poles; avoid atan2(0, 0), which may return NaN.
    float Longitude = (Direction.x != 0.0 || Direction.z != 0.0) ? atan2(Direction.z, Direction.x) : 0.0;
    return OneOverPi * float2(0.5 * Longitude, Latitude) + float2(0.5, 0.5);
}

float3 RotateDirectionAroundY(float3 Direction, float2 Rotation)
{
    return float3(Rotation.x * Direction.x + Rotation.y * Direction.z,
                  Direction.y,
                  -Rotation.y * Direction.x + Rotation.x * Direction.z);
}

// Project the normal onto the octahedron and fold the lower hemisphere into the corners of [-1, 1]^2.
float2 EncodeOctahedralNormal(float3 Normal)
{
    float3 AbsNormal = abs(Normal);
    float  L1Norm    = AbsNormal.x + AbsNormal.y + AbsNormal.z;

    // For z < 0, 1 - |y| / L1 = (|x| - z) / L1. A zero vector maps to the center.
    float2 Packed = (AbsNormal.xy + max(-Normal.z, 0.0)) / (L1Norm > 0.0 ? L1Norm : 1.0);
    return asfloat(asuint(Packed) | (asuint(Normal.xy) & 0x80000000u));
}

// Return the direction on the octahedron so callers can normalize after transforming it.
float3 UnpackOctahedralNormal(float2 PackedNormal)
{
    float3 Normal = float3(PackedNormal, 1.0 - abs(PackedNormal.x) - abs(PackedNormal.y));

    // Unfold the lower hemisphere. Equivalent to
    //     Normal.xy -= sign(Normal.xy) * max(-Normal.z, 0.0);
    // Copying the sign bits avoids the comparisons and int-to-float conversion FXC emits
    // for sign(), reducing GPU time by 4-9% in vertex-bound D3D11 draws on a Radeon iGPU.
    // If either component is zero, the fold amount is also zero.
    float Fold = max(-Normal.z, 0.0);
    Normal.xy -= asfloat((asuint(Normal.xy) & 0x80000000u) | asuint(Fold));
    return Normal;
}

void BasisFromNormal(in  float3 N,
                     out float3 T,
                     out float3 B)
{
    T = normalize(cross(N, abs(N.y) > 0.5 ? float3(1.0, 0.0, 0.0) : float3(0.0, 1.0, 0.0)));
    B = cross(T, N);
}

/// Returns bilinear sampling information for unnormailzed coordinates.
///
/// \param [in]  Location    - Unnormalized location in the texture space.
/// \param [in]  Dimensions  - Texture dimensions.
/// \param [out] FetchCoords - Texture coordinates to fetch the data from:
///                            (x, y) - lower left corner
///                            (z, w) - upper right corner
/// \param [out] Weights     - Bilinear interpolation weights.
///
/// \remarks    The filtering should be done as follows:
///                 Tex.Load(FetchCoords.xy) * Weights.x +
///                 Tex.Load(FetchCoords.zy) * Weights.y +
///                 Tex.Load(FetchCoords.xw) * Weights.z +
///                 Tex.Load(FetchCoords.zw) * Weights.w
void GetBilinearSamplingInfoUC(in float2  Location,
                               in int2    Dimensions,
                               out int4   FetchCoords,
                               out float4 Weights)
{
    Location -= float2(0.5, 0.5);
    float2 Location00 = floor(Location);

    FetchCoords.xy = int2(Location00);
    FetchCoords.zw = FetchCoords.xy + int2(1, 1); 
    Dimensions -= int2(1, 1);
    FetchCoords = clamp(FetchCoords, int4(0, 0, 0, 0), Dimensions.xyxy);

    float x = Location.x - Location00.x;
    float y = Location.y - Location00.y;
    Weights = float4(1.0 - x, x, 1.0 - x, x) * float4(1.0 - y, 1.0 - y, y, y);
}

#endif //_SHADER_UTILITIES_FXH_
