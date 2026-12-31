#include "ScreenSpaceReflectionStructures.fxh"
#include "BasicStructures.fxh"
#include "SSR_Common.fxh"
#include "FullScreenTriangleVSOutput.fxh"

cbuffer cbCameraAttribs
{
    CameraAttribs g_Camera;
}

cbuffer cbScreenSpaceReflectionAttribs
{
    ScreenSpaceReflectionAttribs g_SSRAttribs;
}

Texture2D<float>  g_TextureRoughness;
Texture2D<float>  g_TextureDepth;
Texture2D<float3> g_TextureNormal;

// Test the same octahedral coordinates that will be stored in the FP16 guide.
float2 QuantizeGuideNormal(float2 Oct)
{
    // FP16 has ten fraction bits and a minimum normal exponent of -14.
    // Round explicitly since GLSL 4.10 lacks half packing intrinsics and
    // some drivers fold a pack/unpack pair into an identity operation.
    float2 Scale = asfloat(asuint(Oct) & 0x7F800000u);
    float2 Step  = max(Scale, 1.0 / 16384.0) * (1.0 / 1024.0);
    return round(Oct / Step) * Step;
}

// Unnormalized camera rays are affine in screen coordinates. Compute the
// top-left ray and pixel steps once for all four facing tests and the center.
void GetCellRays(int2 Base, out float3 Ray, out float3 StepX, out float3 StepY)
{
    Ray   = MATRIX_ROW(g_Camera.mViewInv, 2).xyz;
    StepX = float3(0.0, 0.0, 0.0);
    StepY = float3(0.0, 0.0, 0.0);
    if (MATRIX_ELEMENT(g_Camera.mProj, 3, 3) == 0.0)
    {
        float2 UV       = (float2(Base) + 0.5) * g_Camera.f4ViewportSize.zw;
        float2 InvScale = rcp(float2(MATRIX_ELEMENT(g_Camera.mProj, 0, 0), MATRIX_ELEMENT(g_Camera.mProj, 1, 1)));
        float2 XY       = (TexUVToNormalizedDeviceXY(UV) - MATRIX_ROW(g_Camera.mProj, 2).xy) * InvScale;
        float2 Step     = g_Camera.f4ViewportSize.zw * InvScale / F3NDC_XYZ_TO_UVD_SCALE.xy;
        Ray   += XY.x * MATRIX_ROW(g_Camera.mViewInv, 0).xyz + XY.y * MATRIX_ROW(g_Camera.mViewInv, 1).xyz;
        StepX  = Step.x * MATRIX_ROW(g_Camera.mViewInv, 0).xyz;
        StepY  = Step.y * MATRIX_ROW(g_Camera.mViewInv, 1).xyz;
    }
}

bool CanShareCellHistory(float4 Depth, out bool CanCenter)
{
    // Device depth is monotonic, so only the two extrema need conversion.
    float D0 = min(min(Depth.x, Depth.y), min(Depth.z, Depth.w));
    float D1 = max(max(Depth.x, Depth.y), max(Depth.z, Depth.w));
    float Z0 = DepthToCameraZ(D0, g_Camera.mProj);
    float Z1 = DepthToCameraZ(D1, g_Camera.mProj);

    // Centering requires nearly constant depth. A sloped surface can still
    // share history if the entire cell passes the temporal depth test.
    float Span      = abs(Z1 - Z0);
    float Tolerance = 0.01 * min(abs(Z0), abs(Z1));
    CanCenter = Span <= Tolerance;

    // On a plane both rows have the same device-depth gradient. Convert their
    // difference to view units with Span / (D1 - D0), comparing without division.
    float Step = abs((Depth.y - Depth.x) - (Depth.w - Depth.z));
    return Span <= -log(SSR_DISOCCLUSION_THRESHOLD) * max(abs(Z0), abs(Z1)) &&
           (CanCenter || Step * Span <= Tolerance * (D1 - D0));
}

float4 ComputeDownsampledStencilMaskPS(in FullScreenTriangleVSOutput VSOut) : SV_Target0
{
    int2 Base = 2 * int2(VSOut.f4PixelPos.xy);
    int2 Last = int2(g_Camera.f4ViewportSize.xy) - 1;

    // Reject empty cells before loading normals.
    float4 SampleDepth;
    float4 SampleRoughness;
    bool4  Eligible;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        int2 Coord    = Base + int2(i & 1, i >> 1);
        int3 Location = int3(min(Coord, Last), 0);
        SampleDepth[i]     = g_TextureDepth.Load(Location);
        SampleRoughness[i] = g_TextureRoughness.Load(Location);
        Eligible[i]        = all(LessEqual(Coord, Last)) && IsReflectionSample(SampleRoughness[i], SampleDepth[i], g_SSRAttribs.RoughnessThreshold);
    }
    // An explicit return lets the shader skip receiver selection after discard.
    [branch]
    if (!any(Eligible))
    {
        discard;
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float3 Ray, StepX, StepY;
    GetCellRays(Base, Ray, StepX, StepY);

    float3 Normals[4];
    float3 CameraRays[4];
    [unroll]
    for (int j = 0; j < 4; ++j)
    {
        int2 Offset   = int2(j & 1, j >> 1);
        Normals[j]    = g_TextureNormal.Load(int3(min(Base + Offset, Last), 0));
        CameraRays[j] = Ray + float(Offset.x) * StepX + float(Offset.y) * StepY;
        Eligible[j]   = Eligible[j] && dot(CameraRays[j], DecodePostFXNormal(Normals[j])) < 0.0;
    }

    int    SampleIdx    = -1;
    float2 PackedNormal = float2(0.0, 0.0);
    float  Depth        = SampleDepth.x;
    float  Roughness    = SampleRoughness.x;

    // On continuous surfaces try the center first, without packing the four corners.
    bool CanCenter = false;
    bool FullCell  = all(Eligible) && CanShareCellHistory(SampleDepth, CanCenter);
    if (FullCell && CanCenter && abs(SampleRoughness.w - SampleRoughness.x) < 0.01)
    {
        float3 N0 = DecodePostFXUnitNormal(Normals[0]);
        float3 N1 = DecodePostFXUnitNormal(Normals[3]);
        if (dot(N0, N1) > 0.995)
        {
            float2 CenterNormal = QuantizeGuideNormal(EncodeOctahedralNormal(N0 + N1));
            float3 CenterRay    = Ray + 0.5 * (StepX + StepY);
            if (dot(CenterRay, UnpackOctahedralNormal(CenterNormal)) < 0.0)
            {
                SampleIdx    = SSR_CENTER_SAMPLE;
                PackedNormal = CenterNormal;
                Depth        = 0.5 * (SampleDepth.x + SampleDepth.w);
            }
        }
    }

    // If the center cannot be used, pick the first corner that still faces
    // the camera after packing. A grazing normal can round to tangent.
    [branch]
    if (SampleIdx < 0)
    {
        [unroll]
        for (int k = 0; k < 4; ++k)
        {
            if (!Eligible[k])
                continue;

#if POSTFX_OPTION_OCTAHEDRAL_NORMALS
            float2 Candidate = QuantizeGuideNormal(Normals[k].xy);
#else
            float2 Candidate = QuantizeGuideNormal(EncodeOctahedralNormal(Normals[k]));
#endif
            if (dot(CameraRays[k], UnpackOctahedralNormal(Candidate)) < 0.0)
            {
                SampleIdx    = FullCell && k == 0 ? SSR_FULL_CELL_SAMPLE : k;
                PackedNormal = Candidate;
                Depth        = SampleDepth[k];
                Roughness    = SampleRoughness[k];
                break;
            }
        }
        if (SampleIdx < 0)
            discard;
    }

    return PackReflectionGuide(PackedNormal, Depth, Roughness, SampleIdx, g_Camera.mProj);
}
