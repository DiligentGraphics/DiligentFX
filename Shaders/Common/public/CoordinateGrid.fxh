#ifndef _COORDINATE_GRID_FXH_
#define _COORDINATE_GRID_FXH_

#include "CoordinateGridStructures.fxh"
#include "ShaderUtilities.fxh"

struct Ray
{
    float3 Origin;
    float3 Direction;
};

Ray CreateCameraRay(float2   NormalizedXY,
                    float4x4 CameraProj,
                    float4x4 CameraViewProjInv,
                    float3   CameraPosition,
                    float    NearPlaneDepth,
                    float    FarPlaneDepth)
{
    Ray CameraRay;
    float4 RayStart = mul(float4(NormalizedXY, DepthToNormalizedDeviceZ(NearPlaneDepth), 1.0f), CameraViewProjInv);
    float4 RayEnd   = mul(float4(NormalizedXY, DepthToNormalizedDeviceZ(FarPlaneDepth),  1.0f), CameraViewProjInv);

    RayStart.xyz /= RayStart.w;
    RayEnd.xyz   /= RayEnd.w;
    CameraRay.Direction = normalize(RayEnd.xyz - RayStart.xyz);
    CameraRay.Origin    = CameraProj[3][3] == 0.0 ? CameraPosition : RayStart.xyz;
    return CameraRay;
}

float ComputeRayPlaneIntersection(Ray RayWS, float3 PlaneNormal, float3 PlaneOrigin)
{
    float NdotD = dot(RayWS.Direction, PlaneNormal);
    NdotD = max(abs(NdotD), 1e-6) * (NdotD > 0.0 ? +1.0 : -1.0);
    return dot(PlaneNormal, (PlaneOrigin - RayWS.Origin)) / NdotD;
}

float2 GridLineDistance(float2 Coord, float CellSize)
{
    return abs(Coord - round(Coord / CellSize) * CellSize);
}

float ComputeGridCoverage(float2 DistanceInPixels, float LineWidth)
{
    // Intersect each line with a one-pixel box. A subpixel line can cover
    // at most its own width, even when centered on the pixel.
    float2 Coverage = min(saturate(0.5 * (1.0 + LineWidth) - DistanceInPixels), LineWidth);

    // Count the overlap of horizontal and vertical lines only once.
    return Coverage.x + Coverage.y - Coverage.x * Coverage.y;
}

float4 ComputeGrid(float2 PlanePos, float PlaneAlpha, float Scale, float Subdivision, CoordinateGridAttribs GridAttribs)
{
    float2 Coord          = PlanePos * Scale;
    float2 PixelSize      = max(fwidth(Coord), 1e-10);
    float  TargetCellSize = length(PixelSize) * GridAttribs.GridMinCellWidth;

    // Include the footprint in the condition so FXC keeps the derivatives
    // outside divergent control flow at silhouettes and the horizon.
    float4 Result = float4(0.0, 0.0, 0.0, 0.0);
    [branch]
    if (PlaneAlpha > 0.0 && TargetCellSize >= 0.0)
    {
        float2 InvPixelSize = 1.0 / PixelSize;

        // Preserve the integrated coverage of the original triangular line profile.
        float LineWidth = 0.5 * GridAttribs.GridLineWidth;

        // Integer subdivisions keep every coarser grid line aligned with a finer line.
        Subdivision = max(round(Subdivision), 2.0);

        // Choose the finest spacing that meets the minimum cell width in pixels.
        float LogSubdivision = log2(Subdivision);
        float LodLevel       = max(0.0, log2(TargetCellSize / GridAttribs.GridMinCellSize) / LogSubdivision + 1.0);
        float LodFade        = frac(LodLevel);
        float CellSize       = GridAttribs.GridMinCellSize * exp2(floor(LodLevel) * LogSubdivision);

        float2 FineDistance   = GridLineDistance(Coord, CellSize);
        float2 MediumDistance = GridLineDistance(Coord, CellSize * Subdivision);
        float  Fine           = ComputeGridCoverage(FineDistance * InvPixelSize, LineWidth);
        float  Medium         = ComputeGridCoverage(MediumDistance * InvPixelSize, LineWidth);
        float  Alpha          = lerp(Fine, Medium, LodFade);

        // Every coarse line is also a medium line. Expand the test slightly
        // to allow for rounding when the grid is far from the world origin.
        float2 Radius = 0.5 * (1.0 + LineWidth) * PixelSize + abs(Coord) * 1e-6;
        float3 Color  = GridAttribs.GridMinorColor.rgb;
        [branch]
        if (any(Less(MediumDistance, Radius)))
        {
            // Fade total and major coverage together to preserve minor lines at crossings.
            float2 CoarseDistance = GridLineDistance(Coord, CellSize * Subdivision * Subdivision);
            float  Coarse         = ComputeGridCoverage(CoarseDistance * InvPixelSize, LineWidth);
            float  MajorCoverage  = lerp(Medium, Coarse, LodFade);
            float  MajorWeight    = saturate(MajorCoverage / max(Alpha, 1e-6));
            Color = lerp(Color, GridAttribs.GridMajorColor.rgb, MajorWeight);
        }
        Result = float4(Color, Alpha);
    }
    return Result * PlaneAlpha;
}

float4 ComputeAxis(float3   AxisDirection, 
                   Ray      ViewRay,
                   float    AxisLen,
                   float    PixelSize,
                   float    WidthScale,
                   float    MaxCameraZ,
                   float    CameraZRange,
                   float4x4 CameraView,
                   float4x4 CameraProj,
                   float3   PositiveColor,
                   float3   NegativeColor)
{
    float3 AxisOrigin = float3(0.0, 0.0, 0.0);

    float3 Cross = cross(AxisDirection, ViewRay.Direction);
    float3 Delta = ViewRay.Origin - AxisOrigin;
    float  Denom = dot(Cross, Cross);
    
    float4 AxisRGBA = float4(0.0, 0.0, 0.0, 0.0);

    // In perspective, DistFromCamera * length(Cross) <= length(cross(Delta, AxisDirection)).
    // Keep nearly parallel rays on the full path because the distance calculation clamps length(Cross).
    const float MinCrossLength = 0.001;
    float DistanceNumerator = abs(dot(Delta, Cross));
    [branch]
    if (Denom > 1e-7 && (Denom < MinCrossLength * MinCrossLength || DistanceNumerator <= PixelSize * WidthScale))
    {
        // Distance from the camera to the point on the camera ray that is closest to the axis ray
        float DistFromCamera = dot(cross(Delta, AxisDirection), Cross) / Denom;
        if (DistFromCamera > 0.0)
        {
            // Distance from the origin of the axis to the point on the axis ray that is closest to the camera ray
            float DistFromOrigin = dot(cross(Delta, ViewRay.Direction), Cross) / Denom;
            // Point on the axis ray that is closest to the camera ray
            float3 AxisPos = AxisOrigin + AxisDirection * DistFromOrigin;

            // Shortest distance between the axis and the view ray
            float DistToAxis = DistanceNumerator / max(length(Cross), MinCrossLength);

            // Axis width in world space
            float AxisWidth = PixelSize;
            if (CameraProj[3][3] == 0.0)
            {
                AxisWidth *= DistFromCamera;
            }
            float Line = abs(DistToAxis) / AxisWidth;
            float Alpha = (1.0 - min(Line * Line, 1.0)) * saturate(1.0 - DistFromCamera / AxisLen);

            float AxisPosZ = mul(float4(AxisPos, 1.0), CameraView).z;
            // Move the point along the view direction to alleviate z-fighting with the geometry
            AxisPosZ += AxisWidth;
            // Compute smooth visibility
            // Note: using minimum depth when TAA is enabled looks bad from the distance
            //       when there is small geometry (e.g. bicycle wheel spokes)
            float Visibility = saturate((MaxCameraZ - AxisPosZ) / CameraZRange);
            Alpha *= Visibility;
    
            // Make axis fade out when looking straight along it
            Alpha *= saturate((1.0 - abs(dot(normalize(ViewRay.Origin), AxisDirection))) * 1e+6);

            float3 Color = DistFromOrigin > 0.0 ? PositiveColor : NegativeColor;
            AxisRGBA = float4(Color * Alpha, Alpha);
        }
    }
    
    return AxisRGBA;
}

void ComputePlaneIntersectionAttribs(in CameraAttribs Camera,
                                     in Ray           RayWS,
                                     in float3        Normal,
                                     in float         MaxCameraZ,
                                     in float         CameraZRange,
                                     out float3       Position,
                                     out float        Alpha)
{
    float DistToPlane = ComputeRayPlaneIntersection(RayWS, Normal, float3(0.0, 0.0, 0.0));
    Position = RayWS.Origin + RayWS.Direction * DistToPlane;
    float CameraZ = mul(float4(Position, 1.0), Camera.mView).z;

    // Perspective rays start at the eye. When the eye is nearly on the grid,
    // intersections before the near plane can magnify a grid line into a wedge.
    Alpha = DistToPlane > 0.0 && CameraZ >= Camera.fNearPlaneZ ? 1.0 : 0.0;

    // Note: using minimum depth when TAA is enabled looks bad from the distance
    //       when there is small geometry (e.g. bicycle while spokes)
    // Add bias to avoid z-fighting with geometry in the plane
    float Visibility = saturate((MaxCameraZ - CameraZ) / CameraZRange + 0.1);
    Alpha *= Visibility;
    
    // Attenuate alpha based on the CameraZ to make the grid fade out in the distance
    Alpha *= saturate(1.0 - CameraZ / Camera.fFarPlaneZ);
}

float4 ComputeCoordinateGrid(in float2                f2NormalizedXY,
                             in CameraAttribs         Camera,
                             in float                 MinDepth,
                             in float                 MaxDepth,
                             in CoordinateGridAttribs GridAttribs)
{
    Ray RayWS = CreateCameraRay(f2NormalizedXY, Camera.mProj, Camera.mViewProjInv, Camera.f4Position.xyz, Camera.fNearPlaneDepth, Camera.fFarPlaneDepth);

    float3 Positions[3];
    float  PlaneAlpha[3];
    
    float PixelSize = length(Camera.f4ViewportSize.zw / float2(Camera.mProj[0][0], Camera.mProj[1][1]));

    // The depth bounds coincide without jitter and in constant-depth regions.
    float MaxCameraZ   = DepthToCameraZ(MinDepth, Camera.mProj);
    float CameraZRange = 1e-6;
    [branch]
    if (MinDepth != MaxDepth)
    {
        float OtherCameraZ = DepthToCameraZ(MaxDepth, Camera.mProj);
        CameraZRange       = max(abs(OtherCameraZ - MaxCameraZ), 1e-6);
        MaxCameraZ         = max(MaxCameraZ, OtherCameraZ);
    }

    ComputePlaneIntersectionAttribs(Camera, RayWS, float3(1.0, 0.0, 0.0), MaxCameraZ, CameraZRange, Positions[0], PlaneAlpha[0]);
    ComputePlaneIntersectionAttribs(Camera, RayWS, float3(0.0, 1.0, 0.0), MaxCameraZ, CameraZRange, Positions[1], PlaneAlpha[1]);
    ComputePlaneIntersectionAttribs(Camera, RayWS, float3(0.0, 0.0, 1.0), MaxCameraZ, CameraZRange, Positions[2], PlaneAlpha[2]);

    // For each axis, the L1 norm of cross(CameraPosition, AxisDirection) is the
    // sum of the other two absolute coordinates. Compute all three bounds together.
    float3 AbsCameraPos = abs(Camera.f4Position.xyz);
    float3 WidthScale   = Camera.mProj[3][3] == 0.0 ? AbsCameraPos.yzx + AbsCameraPos.zxy : float3(1.0, 1.0, 1.0);

    float4 GridResult = float4(0.0, 0.0, 0.0, 0.0);
    float4 AxisResult = float4(0.0, 0.0, 0.0, 0.0);
    
#if COORDINATE_GRID_AXIS_X
    {
        AxisResult += ComputeAxis(float3(1.0, 0.0, 0.0), RayWS, Camera.fFarPlaneZ, PixelSize * GridAttribs.XAxisWidth, WidthScale.x, MaxCameraZ,
                                  CameraZRange, Camera.mView, Camera.mProj, GridAttribs.PositiveXAxisColor.rgb, GridAttribs.NegativeXAxisColor.rgb);
    }
#endif

#if COORDINATE_GRID_AXIS_Y
    {
        AxisResult += ComputeAxis(float3(0.0, 1.0, 0.0), RayWS, Camera.fFarPlaneZ, PixelSize * GridAttribs.YAxisWidth, WidthScale.y, MaxCameraZ,
                                  CameraZRange, Camera.mView, Camera.mProj, GridAttribs.PositiveYAxisColor.rgb, GridAttribs.NegativeYAxisColor.rgb);
    }
#endif

#if COORDINATE_GRID_AXIS_Z
    {
        AxisResult += ComputeAxis(float3(0.0, 0.0, 1.0), RayWS, Camera.fFarPlaneZ, PixelSize * GridAttribs.ZAxisWidth, WidthScale.z, MaxCameraZ,
                                  CameraZRange, Camera.mView, Camera.mProj, GridAttribs.PositiveZAxisColor.rgb, GridAttribs.NegativeZAxisColor.rgb);
    }
#endif

#if COORDINATE_GRID_PLANE_YZ
    {
        GridResult += ComputeGrid(Positions[0].yz, PlaneAlpha[0], GridAttribs.GridScale.x, GridAttribs.GridSubdivision.x, GridAttribs);
    }
#endif 

#if COORDINATE_GRID_PLANE_XZ
    {
        GridResult += ComputeGrid(Positions[1].xz, PlaneAlpha[1], GridAttribs.GridScale.y, GridAttribs.GridSubdivision.y, GridAttribs);
    }
#endif

#if COORDINATE_GRID_PLANE_XY
    {
        GridResult += ComputeGrid(Positions[2].xy, PlaneAlpha[2], GridAttribs.GridScale.z, GridAttribs.GridSubdivision.z, GridAttribs);
    }
#endif

    float4 Result;
    Result.rgb = GridResult.rgb * exp(-10.0 * AxisResult.a * AxisResult.a) + AxisResult.rgb;
    Result.a   = GridResult.a * (1.0 - AxisResult.a) + AxisResult.a;

    return Result;
}

#endif //_COORDINATE_GRID_FXH_
