#include "SSRReprojection.slang"

struct DownsampleContext
{
    CameraAttribs                g_Camera;
    ScreenSpaceReflectionAttribs g_SSRAttribs;
#define cbuffer struct
#define Texture2D TestTexture
#define discard return float4(0, 0, 0, -1)
#pragma warning(push)
#pragma warning(disable: 41000) // The CPU discard returns before the shader's explicit early exit.
#include "SSR_ComputeDownsampledStencilMask.fx"
#pragma warning(pop)
#undef discard
#undef Texture2D
#undef cbuffer
};

float4 MakeGuide(CameraAttribs Camera, float2 Position, float4 Depth, TestTexture<float3> Normals, float4 Roughness)
{
    DownsampleContext Mask = (DownsampleContext)0;
    Mask.g_Camera = Camera;
    Mask.g_SSRAttribs.RoughnessThreshold = 0.3;
    Mask.g_TextureDepth = {Depth.x, Depth.y, Depth.z, Depth.w};
    Mask.g_TextureNormal = Normals;
    Mask.g_TextureRoughness = {Roughness.x, Roughness.y, Roughness.z, Roughness.w};
    DownsampleContext.FullScreenTriangleVSOutput VSOut = (DownsampleContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(Position, 0, 1);
    return f16tof32(f32tof16(Mask.ComputeDownsampledStencilMaskPS(VSOut)));
}

float4 MakeGuide(CameraAttribs Camera, float2 Position, float4 Depth, float3 Normal, float4 Roughness)
{
    TestTexture<float3> Normals = {Normal, Normal, Normal, Normal};
    return MakeGuide(Camera, Position, Depth, Normals, Roughness);
}

// A miss has zero hit distance, so its virtual depth is exactly the receiver depth.
export __extern_cpp float ResolveReceiverDepth(float4 Depth)
{
    SpatialContext Spatial = (SpatialContext)0;
    Spatial.g_Camera = PlaneCamera();
    Spatial.g_Camera.f4ViewportSize = float4(2, 2, 0.5, 0.5);
    Spatial.g_TextureDepth = {Depth.x, Depth.y, Depth.z, Depth.w};
    Spatial.g_TextureGuide.Left = MakeGuide(Spatial.g_Camera, 0.5, Depth, float3(0, 0, -1), 0.0);
    SpatialContext.FullScreenTriangleVSOutput VSOut = (SpatialContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(0.5, 0.5, 0, 1);
    return Spatial.ComputeSpatialReconstructionPS(VSOut).ResolvedDepth;
}

// Only one normal faces the camera. All pixels have the same roughness and depth.
export __extern_cpp float ReflectorConfidence(int Front, float Roughness)
{
    SpatialContext Spatial = (SpatialContext)0;
    Spatial.g_Camera = PlaneCamera();
    Spatial.g_Camera.f4ViewportSize = float4(2, 2, 0.5, 0.5);
    Spatial.g_SSRAttribs.SpatialReconstructionRadius = 4.0;
    float3 Back = float3(0, 0, 1);
    float3 Facing = -Back;
    TestTexture<float3> Normals = {Front == 0 ? Facing : Back, Front == 1 ? Facing : Back,
                                   Front == 2 ? Facing : Back, Front == 3 ? Facing : Back};
    float4 Guide = MakeGuide(Spatial.g_Camera, 0.5, 0.25, Normals, Roughness);
    if (Guide.w < 0.0)
        return 0.0;

    Spatial.g_TextureGuide.Left = Guide;
    Spatial.g_TextureDepth = {0.25, 0.25, 0.25, 0.25};
    Spatial.g_TextureRayDirectionPDF.Left = float4(0, 0, -0.25, 1);
    Spatial.g_TextureIntersectSpecular.Left = float4(1, 1, 1, 1);
    SpatialContext.FullScreenTriangleVSOutput VSOut = (SpatialContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(0.5, 0.5, 0, 1);
    return Spatial.ComputeSpatialReconstructionPS(VSOut).ResolvedRadiance.a;
}

// A vertical mirror faces the right-hand ray until the projection offset moves both rays left.
export __extern_cpp float PerspectiveReceiver(float Offset)
{
    CameraAttribs Camera = PlaneCamera();
    Camera.mProj[2][0] = Offset;
    Camera.mProj[2][3] = 1.0;
    Camera.mProj[3][2] = -0.1;
    Camera.mProj[3][3] = 0.0;
    float4 Guide = MakeGuide(Camera, 0.5, 0.25, float3(-1, 0, 0), 0.0);
    if (Guide.w < 0.0)
        return -1.0;
    return GetReflectionReceiver(int2(0, 0), Guide).Position.x;
}

float ReceiverVariance(CameraAttribs Camera, float4 Depth, TestTexture<float3> Normals)
{
    float4 Guide = MakeGuide(Camera, 0.5, Depth, Normals, 0.0);
    if (Guide.w < 0.0)
        return -1.0;

    SpatialContext Spatial = (SpatialContext)0;
    Spatial.g_Camera = Camera;
    Spatial.g_TextureGuide.Left = Guide;
    Spatial.g_TextureDepth = {Depth.x, Depth.y, Depth.z, Depth.w};
    SpatialContext.FullScreenTriangleVSOutput VSOut = (SpatialContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(0.5, 0.5, 0, 1);
    return Spatial.ComputeSpatialReconstructionPS(VSOut).ResolvedVariance;
}

// The diagonal rays (-0.5, 0.5, 1) and (0.5, -0.5, 1) each see their normal,
// but the center ray (0, 0, 1) can see a back-facing or tangent normal.
export __extern_cpp float GrazingReceiverVariance(float NormalZ)
{
    CameraAttribs Camera = PlaneCamera();
    Camera.f4ViewportSize = float4(2, 2, 0.5, 0.5);
    Camera.mProj[2][3] = 1.0;
    Camera.mProj[3][2] = -0.1;
    Camera.mProj[3][3] = 0.0;
    Camera.mViewProjInv = float4x4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, -10, 0, 0, 1, 10);
    float3 First = normalize(float3(1.04, 0.96, NormalZ));
    float3 Last = normalize(float3(0.96, 1.04, NormalZ));
    TestTexture<float3> Normals = {First, float3(0, 0, -1), float3(0, 0, -1), Last};
    return ReceiverVariance(Camera, 0.25, Normals);
}

// The depth step forces a corner ray. The first few normals round to tangent in the guide.
export __extern_cpp float GrazingCornerVariance(int FirstUsable)
{
    CameraAttribs Camera = PlaneCamera();
    Camera.f4ViewportSize = float4(2, 2, 0.5, 0.5);
    float3 Grazing = normalize(float3(1, 1, -0.0005));
    float3 Facing  = normalize(float3(1, 1, -0.05));
    TestTexture<float3> Normals = {FirstUsable > 0 ? Grazing : Facing, FirstUsable > 1 ? Grazing : Facing,
                                   FirstUsable > 2 ? Grazing : Facing, FirstUsable > 3 ? Grazing : Facing};
    return ReceiverVariance(Camera, float4(0.25, 0.255, 0.25, 0.25), Normals);
}

// The lower row is farther away on a sloped mirror. A horizontal pan should
// reproject onto the same surface even when the rows are too far apart to average.
export __extern_cpp bool HasSlopedReceiverHistory(float BottomDepth)
{
    CameraAttribs Camera = PlaneCamera();
    Camera.f4ViewportSize = float4(2, 2, 0.5, 0.5);
    float4 Depth = float4(0.25, 0.25, BottomDepth, BottomDepth);
    float3 Normal = normalize(float3(0, 0.25 - BottomDepth, -1));
    float4 Guide = MakeGuide(Camera, 0.5, Depth, Normal, 0.0);

    TemporalContext Temporal = (TemporalContext)0;
    Temporal.g_PrevCamera = Camera;
    Temporal.g_CurrCamera = Camera;
    Temporal.g_TexturePrevGuide.Left = Guide;
    return Temporal.ComputeReprojection(float2(1.5, 0.5), Temporal.GetCompatibleDepthRange(Depth.x), 0.25).IsSuccess;
}

// Change only the reprojected pixel in a continuous reflective surface.
export __extern_cpp bool HasReceiverHistory(float2 Current, float2 Previous, float PrevDepth, float NormalZ, float Roughness, float Variance)
{
    CameraAttribs Camera = PlaneCamera();
    Camera.f4ViewportSize = float4(4, 4, 0.25, 0.25);
    int2 Pixel = int2(Previous);
    int Index = (Pixel.x & 1) + 2 * (Pixel.y & 1);
    float4 Depth = 0.25;
    Depth[Index] = PrevDepth;
    float4 Z = -1.0;
    Z[Index] = NormalZ;
    float4 R = 0.0;
    R[Index] = Roughness;
    TestTexture<float3> Normals = {float3(0, 0, Z.x), float3(0, 0, Z.y), float3(0, 0, Z.z), float3(0, 0, Z.w)};
    int2 Cell = Pixel >> 1;
    float4 Guide = MakeGuide(Camera, float2(Cell) + 0.5, Depth, Normals, R);
    float4 Full = MakeGuide(Camera, 0.5, 0.25, float3(0, 0, -1), 0.0);

    TemporalContext Temporal = (TemporalContext)0;
    Temporal.g_PrevCamera = Camera;
    Temporal.g_CurrCamera = Camera;
    int Owner = Cell.x + 2 * Cell.y;
    Temporal.g_TexturePrevGuide = {Owner == 0 ? Guide : Full, Owner == 1 ? Guide : Full,
                                  Owner == 2 ? Guide : Full, Owner == 3 ? Guide : Full};
    Temporal.g_TexturePrevVariance = {Owner == 0 ? Variance : 0.0, Owner == 1 ? Variance : 0.0,
                                     Owner == 2 ? Variance : 0.0, Owner == 3 ? Variance : 0.0};
    float2 Offset = floor(0.5 * Current) + 0.5 - 0.5 * Current;
    return Temporal.ComputeReprojection(Previous, Temporal.GetCompatibleDepthRange(0.25), Offset).IsSuccess;
}

// Surround the one reflective pixel with background and rough geometry.
// A negative previous index represents a fully reflective surface.
export __extern_cpp float2 ReprojectThinReflector(int Receiver, int PrevReceiver, float PrevDepth, float2 Shift, int CellX)
{
    CameraAttribs Camera = PlaneCamera();
    Camera.f4ViewportSize = float4(4, 4, 0.25, 0.25);
    float4 Depth = float4(1, 0.75, 0.75, 1);
    float4 Roughness = float4(0, 1, 1, 0);
    Depth[Receiver] = 0.25;
    Roughness[Receiver] = 0.0;

    SpatialContext Spatial = (SpatialContext)0;
    Spatial.g_Camera = Camera;
    Spatial.g_TextureGuide.Left = MakeGuide(Camera, 0.5, Depth, float3(0, 0, -1), Roughness);
    Spatial.g_TextureDepth = {Depth.x, Depth.y, Depth.z, Depth.w};
    Spatial.g_TextureRayDirectionPDF.Left = float4(0, 0, -0.25, 1);
    Spatial.g_TextureIntersectSpecular.Left = float4(0, 0, 0, 1);
    SpatialContext.FullScreenTriangleVSOutput Ray = (SpatialContext.FullScreenTriangleVSOutput)0;
    Ray.f4PixelPos = float4(0.5, 0.5, 0, 1);
    SpatialContext.PSOutput Hit = Spatial.ComputeSpatialReconstructionPS(Ray);

    TemporalContext Temporal = (TemporalContext)0;
    Temporal.g_CurrCamera = Camera;
    Temporal.g_PrevCamera = Camera;
    float2 Motion = -Shift * Camera.f4ViewportSize.zw / F3NDC_XYZ_TO_UVD_SCALE.xy;
    Temporal.g_PrevCamera.f2Jitter = Motion;
    Temporal.g_TextureMotion = {Motion, Motion, Motion, Motion};
    Temporal.g_SSRAttribs.TemporalRadianceStabilityFactor = 1.0;
    Temporal.g_TextureGuide = {Spatial.g_TextureGuide.Left, Spatial.g_TextureGuide.Left};
    Temporal.g_TextureCurrDepth = Spatial.g_TextureDepth;
    float4 PrevRoughness = 0.0;
    if (PrevReceiver >= 0)
    {
        PrevRoughness = 1.0;
        PrevRoughness[PrevReceiver] = 0.0;
    }
    float4 PrevGuide = MakeGuide(Camera, 0.5, PrevDepth, float3(0, 0, -1), PrevRoughness);
    Temporal.g_TexturePrevGuide = {PrevGuide, PrevGuide, PrevGuide, PrevGuide};
    Temporal.g_TextureHitDepth = {Hit.ResolvedDepth, Hit.ResolvedDepth};
    Temporal.g_TextureCurrVariance = {Hit.ResolvedVariance, Hit.ResolvedVariance};
    float4 White = float4(1, 1, 1, 1);
    Temporal.g_TextureCurrRadiance = {Hit.ResolvedRadiance, Hit.ResolvedRadiance, White, White};
    Temporal.g_TexturePrevRadiance = {float4(0.25, 0.25, 0.25, 1), White, White, White};

    TemporalContext.FullScreenTriangleVSOutput VSOut = (TemporalContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(float(CellX) + 0.5, 0.5, 0, 1);
    return float2(Hit.ResolvedDepth, Temporal.ComputeTemporalAccumulationPS(VSOut).Radiance.r);
}

// A flat surface with red, green and blue hits and a miss in the lower-right corner.
export __extern_cpp float4 UpsampleReflectionTile(float2 Position)
{
    CleanupContext Cleanup = (CleanupContext)0;
    CameraAttribs Camera = PlaneCamera();
    Camera.f4ViewportSize = float4(4, 4, 0.25, 0.25);
    Cleanup.g_Camera = Camera;
    Cleanup.g_SSRAttribs.AlphaInterpolation = 1.0;
    float3 Normal = float3(0, 0, -1);
    float4 Guide = MakeGuide(Camera, 0.5, 0.25, Normal, 0.0);
    Cleanup.g_TextureDepth = {0.25, 0.25, 0.25, 0.25};
    Cleanup.g_TextureNormal = {Normal, Normal, Normal, Normal};
    Cleanup.g_TextureGuide = {Guide, Guide, Guide, Guide};
    Cleanup.g_TextureRadiance = {float4(1, 0, 0, 1), float4(0, 1, 0, 1),
                                 float4(0, 0, 1, 1), float4(0, 0, 0, 0)};

    CleanupContext.FullScreenTriangleVSOutput VSOut = (CleanupContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(Position, 0, 1);
    return Cleanup.ComputeBilateralCleanupPS(VSOut);
}

// The final column of a 3x2 viewport has its own half-resolution sample.
export __extern_cpp float4 UpsampleReflection(float Depth, float3 Normal, float Roughness, float Variance)
{
    CleanupContext Cleanup = (CleanupContext)0;
    CameraAttribs Camera = PlaneCamera();
    Camera.f4ViewportSize = float4(3, 2, 1.0 / 3.0, 0.5);
    Cleanup.g_Camera = Camera;
    Cleanup.g_SSRAttribs.AlphaInterpolation = 1.0;
    Cleanup.g_SSRAttribs.RoughnessThreshold = 0.3;
    Cleanup.g_TextureDepth.Left = 0.25;
    Cleanup.g_TextureNormal.Left = float3(0, 0, -1);
    Cleanup.g_TextureGuide.Left = MakeGuide(Camera, float2(0.5, 0.5), Depth, Normal, Roughness);
    Cleanup.g_TextureGuide.Right = MakeGuide(Camera, float2(1.5, 0.5), 0.25, float3(0, 0, -1), 0.0);
    Cleanup.g_TextureVariance.Left = Variance;
    Cleanup.g_TextureRadiance = {float4(0.5, 0, 0, 0.5), float4(0, 1, 0, 1)};

    CleanupContext.FullScreenTriangleVSOutput VSOut = (CleanupContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(2.5, 0.5, 0, 1);
    return Cleanup.ComputeBilateralCleanupPS(VSOut);
}

// Exercise the FP16 round trip through both consumers of the guide depth.
export __extern_cpp float2 OrthographicGuide(float Z, float Near, float Far)
{
    CameraAttribs Camera = PlaneCamera();
    Camera.mProj[2][2] = 1.0 / (Far - Near);
    Camera.mProj[3][2] = -Near * Camera.mProj[2][2];
    float Depth = CameraZToDepth(Z, Camera.mProj);
    float3 Normal = float3(0, 0, -1);
    float4 Guide = MakeGuide(Camera, 0.5, Depth, Normal, 0.0);

    CleanupContext Cleanup = (CleanupContext)0;
    Cleanup.g_Camera = Camera;
    Cleanup.g_SSRAttribs.AlphaInterpolation = 1.0;
    Cleanup.g_TextureDepth.Left = Depth;
    Cleanup.g_TextureNormal.Left = Normal;
    Cleanup.g_TextureGuide.Left = Guide;
    Cleanup.g_TextureRadiance.Left = float4(1, 1, 1, 1);
    CleanupContext.FullScreenTriangleVSOutput VSOut = (CleanupContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(0.5, 0.5, 0, 1);
    float Confidence = Cleanup.ComputeBilateralCleanupPS(VSOut).a;

    TemporalContext Temporal = (TemporalContext)0;
    Temporal.g_PrevCamera = Camera;
    Temporal.g_CurrCamera = Camera;
    Temporal.g_TexturePrevGuide.Left = Guide;
    Temporal.g_TexturePrevRadiance.Left = float4(1, 1, 1, 1);
    TemporalContext.ProjectionDesc History = Temporal.ComputeReprojection(0.5, Temporal.GetCompatibleDepthRange(Depth), 0.25);
    return float2(Confidence, History.IsSuccess ? 1.0 : 0.0);
}
