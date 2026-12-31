#include "ScreenSpaceReflectionStructures.fxh"
#include "SSR_InternalAttribs.fxh"
#include "BasicStructures.fxh"
#include "PBR_Common.fxh"
#include "SSR_Common.fxh"
#include "FullScreenTriangleVSOutput.fxh"

cbuffer cbCameraAttribs
{
    CameraAttribs g_Camera;
}

cbuffer cbScreenSpaceReflectionAttribs
{
    ScreenSpaceReflectionAttribs g_SSRAttribs;
    SSRInternalAttribs           g_SSRInternalAttribs;
}

struct PSOutput
{
    float4 Specular     : SV_Target0;
    float4 DirectionPDF : SV_Target1;
};

Texture2D<float3> g_TextureRadiance;
Texture2D<float3> g_TextureNormal;
#if SSR_OPTION_HALF_RESOLUTION
Texture2D<float4> g_TextureGuide;
#else
Texture2D<float>  g_TextureRoughness;
#endif
Texture2D<float2> g_TextureMotion;

Texture2D<float2> g_TextureBlueNoise;
Texture2D<float>  g_TextureDepthHierarchy;

float2 GetMipResolution(float2 ScreenDimensions, int MipLevel)
{
    return ScreenDimensions * rcp(float(1 << MipLevel));
}

float2 LoadRandomVector2D(int2 PixelCoord)
{
    return g_TextureBlueNoise.Load(int3(PixelCoord & 127, 0));
}

#if !SSR_OPTION_HALF_RESOLUTION
float LoadRoughness(int2 PixelCoord)
{
    return g_TextureRoughness.Load(int3(PixelCoord, 0));
}
#endif

float3 LoadNormalWS(int2 PixelCoord)
{
    return DecodePostFXNormal(g_TextureNormal.Load(int3(PixelCoord, 0)));
}

float LoadDepthHierarchy(int2 PixelCoord, int MipLevel)
{
    return g_TextureDepthHierarchy.Load(int3(PixelCoord, MipLevel));
}

float LoadDepthHierarchy(float2 MipPosition, float2 MipResolution, int MipLevel)
{
    // Keep the fractional grid for traversal. The depth pyramid folds an odd trailing
    // row or column into the last texel. For dimensions below one, int truncates to zero.
    int2 PixelCoord = int2(min(MipPosition, MipResolution - 1.0));
    return LoadDepthHierarchy(PixelCoord, MipLevel);
}

float2 LoadMotion(int2 PixelCoord)
{
    return g_TextureMotion.Load(int3(PixelCoord, 0)) * F3NDC_XYZ_TO_UVD_SCALE.xy;
}

float3 LoadRadiance(int2 PixelCoord)
{
    return g_TextureRadiance.Load(int3(PixelCoord, 0));
}

void InitialAdvanceRay(float3 Origin,
                       float3 Direction,
                       float3 InvDirection,
                       float2 CurrentMipResolution,
                       float2 InvCurrentMipResolution,
                       float2 FloorOffset,
                       float2 UVOffset,
                       out float3 Position,
                       out float  CurrentT)
{
    float2 CurrentMipPosition = CurrentMipResolution * Origin.xy;

    // Intersect ray with the half box that is pointing away from the ray origin.
    float2 XYPlane = floor(CurrentMipPosition) + FloorOffset;
    XYPlane = XYPlane * InvCurrentMipResolution + UVOffset;

    // o + d * t = p' => t = (p' - o) / d
    float2 T = XYPlane * InvDirection.xy - Origin.xy * InvDirection.xy;
    CurrentT = min(T.x, T.y);
    Position = Origin + CurrentT * Direction;
}

bool AdvanceRay(float3 Origin,
                float3 Direction,
                float3 InvDirection,
                float2 CurrentMipPosition,
                float2 InvCurrentMipResolution,
                float2 FloorOffset,
                float2 UVOffset,
                float  SurfaceDepth,
                inout float3 Position,
                inout float  CurrentT,
                out bool     IsParentBoundary)
{
    // Create boundary planes
    float2 TileEdge = floor(CurrentMipPosition) + FloorOffset;
    float2 XYPlane = TileEdge * InvCurrentMipResolution + UVOffset;
    float3 BoundaryPlanes = float3(XYPlane, SurfaceDepth);

    // Intersect ray with the half box that is pointing away from the ray origin.
    // o + d * t = p' => t = (p' - o) / d
    float3 T = BoundaryPlanes * InvDirection - Origin * InvDirection;

    // Near a corner the UV offset can carry the ray across both axes in one step.
    // Compare the offset step with the first unshifted edge of the 2x2 parent.
    float2 ParentEdge = floor(CurrentMipPosition * 0.5) + FloorOffset;
    float2 ParentT = (ParentEdge * (2.0 * InvCurrentMipResolution) - Origin.xy) * InvDirection.xy;
    IsParentBoundary = min(T.x, T.y) >= min(ParentT.x, ParentT.y);

    // Prevent using z plane when shooting out of the depth buffer.
#if SSR_OPTION_INVERTED_DEPTH
    T.z = Direction.z < 0.0 ? T.z : FLT_MAX;
#else
    T.z = Direction.z > 0.0 ? T.z : FLT_MAX;
#endif

    // Choose nearest intersection with a boundary.
    float TMin = min(min(T.x, T.y), T.z);

#if SSR_OPTION_INVERTED_DEPTH
    // Larger z means closer to the camera.
    bool AboveSurface = SurfaceDepth < Position.z;
#else
    // Smaller z means closer to the camera.
    bool AboveSurface = SurfaceDepth > Position.z;
#endif

    // Decide whether we are able to advance the ray until we hit the xy boundaries or if we had to clamp it at the surface.
    // We use the asuint comparison to avoid NaN / Inf logic, also we actually care about bitwise equality here to see if t_min is the t.z we fed into the min3 above.
    bool SkippedTile = asuint(TMin) != asuint(T.z) && AboveSurface;

    // Make sure to only advance the ray if we're still above the surface.
    CurrentT = AboveSurface ? TMin : CurrentT;

    // Advance ray
    Position = Origin + CurrentT * Direction;
    return SkippedTile;
}

// Requires origin and direction of the ray to be in screen space [0, 1] x [0, 1]
float3 HierarchicalRaymarch(float3 Origin, float3 Direction, float2 ScreenSize, int MostDetailedMip, int MaxMip, uint MaxTraversalIntersections, out bool ValidHit)
{
    float3 InvDirection = float3(
                    Direction.x != 0.0 ? rcp(Direction.x) : FLT_MAX,
                    Direction.y != 0.0 ? rcp(Direction.y) : FLT_MAX,
                    Direction.z != 0.0 ? rcp(Direction.z) : FLT_MAX);

    // Offset to the bounding boxes uv space to intersect the ray with the center of the next pixel.
    // This means we ever so slightly over shoot into the next region.
    float2 UVOffset = 0.005 * float(1 << MostDetailedMip) / ScreenSize;
    UVOffset.x = Direction.x < 0.0f ? -UVOffset.x : UVOffset.x;
    UVOffset.y = Direction.y < 0.0f ? -UVOffset.y : UVOffset.y;

    // Offset applied depending on current mip resolution to move the boundary to the left/right upper/lower border depending on ray direction.
    float2 FloorOffset;
    FloorOffset.x = Direction.x < 0.0f ? 0.0f : 1.0f;
    FloorOffset.y = Direction.y < 0.0f ? 0.0f : 1.0f;

    // The ray leaves the screen or the depth range at the first of these three planes.
    // A ray parallel to the depth planes can start on one without crossing it.
    float3 ExitPlane = float3(FloorOffset, Direction.z < 0.0 ? 0.0 : 1.0);
    float3 PlaneExitTimes = (ExitPlane - Origin) * InvDirection;
    float MaxT = min(min(PlaneExitTimes.x, PlaneExitTimes.y), Direction.z == 0.0 ? FLT_MAX : PlaneExitTimes.z);

    // Initially advance ray to avoid immediate self intersections.
    float CurrentT;
    float3 Position;
    float2 InitialResolution = GetMipResolution(ScreenSize, MostDetailedMip);
#if SSR_OPTION_HALF_RESOLUTION
    // The centered ray starts on a full-resolution texel boundary. Leave the entire
    // receiver cell before testing depth, then trace against the normal hierarchy.
    if (MostDetailedMip == 0)
        InitialResolution *= 0.5;
#endif
    InitialAdvanceRay(Origin, Direction, InvDirection, InitialResolution, rcp(InitialResolution), FloorOffset, UVOffset, Position, CurrentT);

    // Start the search at mip 1 when available, without changing the first
    // ray step or the finest mip used to confirm a hit.
    int    CurrentMip              = min(MaxMip, max(MostDetailedMip, 1));
    float2 CurrentMipResolution    = GetMipResolution(ScreenSize, CurrentMip);
    float2 InvCurrentMipResolution = rcp(CurrentMipResolution);

    // If the first step leaves the frustum, use the midpoint to the exit.
    // A zero-length miss would lose its weight in spatial reconstruction.
    float LastSampleT = 0.5 * MaxT;
    uint Idx = 0u;
    while (Idx < MaxTraversalIntersections && CurrentMip >= MostDetailedMip && CurrentT < MaxT)
    {
        LastSampleT = CurrentT;
        float2 CurrentMipPosition = CurrentMipResolution * Position.xy;
        float SurfaceDepth = LoadDepthHierarchy(CurrentMipPosition, CurrentMipResolution, CurrentMip);
        bool IsParentBoundary;
        bool SkippedTile = AdvanceRay(Origin, Direction, InvDirection, CurrentMipPosition, InvCurrentMipResolution,
                                      FloorOffset, UVOffset, SurfaceDepth, Position, CurrentT, IsParentBoundary);

        // Refine potential hits. After skipping a tile, stay at this mip if
        // ascending would revisit the same parent or exceed the hierarchy.
        bool CanAscend = IsParentBoundary && CurrentMip < MaxMip;
        CurrentMip              += SkippedTile ? (CanAscend ? 1 : 0) : -1;
        CurrentMipResolution    *= SkippedTile ? (CanAscend ? 0.5 : 1.0) : 2.0;
        InvCurrentMipResolution *= SkippedTile ? (CanAscend ? 2.0 : 1.0) : 0.5;
        ++Idx;
    }

    // Only descending past the finest mip completes a hit.
    bool InRange = CurrentT < MaxT;
    ValidHit = InRange && CurrentMip < MostDetailedMip;

    // Reconstruction weights misses too. Keep the last sample inside the view frustum.
    return InRange ? Position : Origin + LastSampleT * Direction;
}

float CalculateEdgeVignette(float2 Hit, float2 ScreenSize)
{
    float2 FOV = 0.05 * float2(ScreenSize.y / ScreenSize.x, 1.0);
    float2 Border = smoothstep(float2(0.0f, 0.0f), FOV, Hit.xy) * (1.0 - smoothstep(float2(1.0f, 1.0f) - FOV, float2(1.0f, 1.0f), Hit.xy));
    return Border.x * Border.y;
}

#if SSR_OPTION_PREVIOUS_FRAME
float ValidateHit(float3 Hit,float2 HitPrev, float2 ScreenCoordUV, float3 RayDirectionWS,float2 ScreenSize, float DepthBufferThickness)
#else
float ValidateHit(float3 Hit, float2 ScreenCoordUV, float3 RayDirectionWS, float2 ScreenSize, float DepthBufferThickness)
#endif
{
    // Reject hits outside the view frustum
    if (Hit.x < 0.0f || Hit.y < 0.0f || Hit.x >= 1.0f || Hit.y >= 1.0f)
        return 0.0;
    
    // Reject the hit if we didn't advance the ray significantly to avoid immediate self reflection
    float2 ManhattanDist = abs(Hit.xy - ScreenCoordUV);
    if (ManhattanDist.x < (2.0f / ScreenSize.x) && ManhattanDist.y < (2.0f / ScreenSize.y))
        return 0.0;

    // Don't lookup radiance from the background.
    int2 TexelCoords = int2(ScreenSize * Hit.xy);
    float SurfaceDepth = LoadDepthHierarchy(TexelCoords, 0);

    if (IsBackground(SurfaceDepth))
        return 0.0;

    // We check if we hit the surface from the back, these should be rejected.
    float3 HitNormalWS = LoadNormalWS(TexelCoords);
    if (dot(HitNormalWS, RayDirectionWS) > 0.0)
        return 0.0;

    float3 SurfaceVS = ScreenXYDepthToViewSpace(float3(Hit.xy, SurfaceDepth), g_Camera.mProj);
    float3 HitVS = ScreenXYDepthToViewSpace(Hit, g_Camera.mProj);
    float Distance = distance(SurfaceVS, HitVS);

    // Fade out hits near the screen borders
#if SSR_OPTION_PREVIOUS_FRAME
    float Vignette = min(CalculateEdgeVignette(HitPrev.xy, ScreenSize), CalculateEdgeVignette(Hit.xy, ScreenSize));
#else
    float Vignette = CalculateEdgeVignette(Hit.xy, ScreenSize);
#endif

    // We accept all hits that are within a reasonable minimum screen-space distance below the surface.
    // Add constant in linear space to avoid growing of the reflections towards the reflected objects.
    float Confidence = 1.0f - smoothstep(0.0f, DepthBufferThickness, Distance * rcp(SurfaceVS.z + FLT_EPS));
    Confidence *= Confidence;

    return Vignette * Confidence;
}

float4 SampleReflectionVector(float3 View, float3 N, float NdotV, float Roughness, int2 PixelCoord)
{
    float AlphaRoughness = Roughness * Roughness;
    float3 Direction;
    float NdotH;
    if (Roughness == 0.0)
    {
        // A perfect mirror has only one reflection direction. Keep the GGX PDF for reconstruction.
        Direction = reflect(-View, N);
        NdotH = 1.0;
    }
    else
    {
        float3 T = normalize(cross(N, abs(N.y) > 0.5 ? float3(1.0, 0.0, 0.0) : float3(0.0, 1.0, 0.0)));
        float3 B = cross(T, N);
        float3x3 TangentToWorld = MatrixFromRows(T, B, N);

        float2 Xi = LoadRandomVector2D(PixelCoord);
        // UNORM8 can round to one, where the visible-normal sampler may normalize a zero vector.
        Xi.y = min(lerp(Xi.y, 0.0, g_SSRAttribs.GGXImportanceSampleBias), 1.0 - FLT_EPS);

        float3 ViewDirTS = mul(TangentToWorld, View);
        float3 MicroNormalTS = SmithGGXSampleVisibleNormalSC(ViewDirTS, AlphaRoughness, AlphaRoughness, Xi.x, Xi.y);
        Direction = mul(reflect(-ViewDirTS, MicroNormalTS), TangentToWorld);
        NdotH = MicroNormalTS.z;
    }

    // Normal sampled with PDF: Dv(Ne) / (4 * dot(Ve, Ne))
    // Dv(Ne) = G1(Ve) * max(0, dot(Ve, Ne)) * D(Ne) / Ve.z
    float D = NormalDistribution_GGX(NdotH, AlphaRoughness);
    float G1 = SmithGGXMasking(NdotV, AlphaRoughness);
    float PDF = G1 * D / (4.0 * NdotV + FLT_EPS);
    return float4(Direction, PDF);
}

SSR_ATTRIBUTE_EARLY_DEPTH_STENCIL
PSOutput ComputeIntersectionPS(in FullScreenTriangleVSOutput VSOut)
{
    int2 PixelCoord = int2(VSOut.f4PixelPos.xy);
    // Trace from the original depth samples. The guide's FP16 depth is for filtering only.
#if SSR_OPTION_HALF_RESOLUTION
    float4 Guide = g_TextureGuide.Load(int3(PixelCoord, 0));
    SSRReceiver Receiver = GetReflectionReceiver(PixelCoord, Guide);
    float2 Position = Receiver.Position;
    float3 NormalWS = UnpackOctahedralNormal(Guide.xy);
    float Roughness = GetGuideRoughness(Guide);
    float Depth = 0.5 * (LoadDepthHierarchy(Receiver.First, 0) + LoadDepthHierarchy(Receiver.Last, 0));
#else
    float2 Position = VSOut.f4PixelPos.xy;
    float3 NormalWS = LoadNormalWS(PixelCoord);
    float Roughness = LoadRoughness(PixelCoord);
    float Depth = LoadDepthHierarchy(PixelCoord, 0);
#endif
    float2 ScreenCoordUV = Position * g_Camera.f4ViewportSize.zw;
    float3 NormalVS = normalize(mul(float4(NormalWS, 0.0), g_Camera.mView).xyz);

    bool IsMirror = IsMirrorReflection(Roughness);
    int MostDetailedMip = IsMirror ? 0 : int(g_SSRAttribs.MostDetailedMip);

    float3 RayOriginSS = float3(ScreenCoordUV, Depth);
    float3 RayOriginVS = ScreenXYDepthToViewSpace(RayOriginSS, g_Camera.mProj);

    PSOutput Output;
    Output.Specular     = float4(0.0, 0.0, 0.0, 0.0);
    Output.DirectionPDF = float4(0.0, 0.0, 0.0, 0.0);

    // A mapped normal can face away from the camera even on a visible surface.
    float3 ViewVS = GetViewDirectionVS(RayOriginVS, g_Camera.mProj);
    float NdotV = dot(NormalVS, ViewVS);
    if (NdotV <= 0.0)
        return Output;

    float4 RayDirectionVS = SampleReflectionVector(ViewVS, NormalVS, NdotV, Roughness, int2(VSOut.f4PixelPos.xy));
    float3 RayDirectionSS = ProjectDirection(RayDirectionVS.xyz, RayOriginSS, g_Camera.mProj);

    // A ray that moves at most one pixel across the entire depth range cannot
    // pass ValidateHit's two-pixel test. Advancing it can overflow the ray length.
    float2 PixelStep = abs(RayDirectionSS.xy) * g_Camera.f4ViewportSize.xy;
    if (max(PixelStep.x, PixelStep.y) <= abs(RayDirectionSS.z))
        return Output;

    float3 RayDirectionWS = mul(float4(RayDirectionVS.xyz, 0.0), g_Camera.mViewInv).xyz;
    bool ValidHit = false;
    float3 SurfaceHitSS = HierarchicalRaymarch(RayOriginSS, RayDirectionSS, g_Camera.f4ViewportSize.xy,
                                              MostDetailedMip, int(g_SSRInternalAttribs.MaxHierarchyMip), g_SSRAttribs.MaxTraversalIntersections, ValidHit);
    float3 SurfaceHitVS = ScreenXYDepthToViewSpace(SurfaceHitSS, g_Camera.mProj);

    // Explicit branches let the shader skip texture reads on misses and rejected hits.
    float  Confidence         = 0.0;
    float3 ReflectionRadiance = float3(0.0, 0.0, 0.0);
    if (ValidHit)
    {
        float2 RadianceUV = SurfaceHitSS.xy;
#if SSR_OPTION_PREVIOUS_FRAME
        RadianceUV -= LoadMotion(int2(g_Camera.f4ViewportSize.xy * SurfaceHitSS.xy));
        Confidence = ValidateHit(SurfaceHitSS, RadianceUV, ScreenCoordUV, RayDirectionWS, g_Camera.f4ViewportSize.xy, g_SSRAttribs.DepthBufferThickness);
#else
        Confidence = ValidateHit(SurfaceHitSS, ScreenCoordUV, RayDirectionWS, g_Camera.f4ViewportSize.xy, g_SSRAttribs.DepthBufferThickness);
#endif
        if (Confidence > 0.0)
            ReflectionRadiance = LoadRadiance(int2(g_Camera.f4ViewportSize.xy * RadianceUV));
    }

    // The GGX PDF can exceed FP16 range. Store 1 / sqrt(PDF) so reconstruction
    // can recover the inverse PDF with a single multiplication.
    float InvSqrtPDF = rsqrt(max(RayDirectionVS.w, 1e-5));

    // Premultiply once per ray so spatial reconstruction can filter radiance and confidence together.
    Output.Specular = float4(ReflectionRadiance * Confidence, Confidence);
    //TODO: Try to store inverse RayDirectionWS for more accuracy.
    Output.DirectionPDF = float4(RayDirectionWS * distance(SurfaceHitVS, RayOriginVS), InvSqrtPDF);
    return Output;
}
