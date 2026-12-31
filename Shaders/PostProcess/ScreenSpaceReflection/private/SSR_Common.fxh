#ifndef _SSR_COMMON_FXH_
#define _SSR_COMMON_FXH_

#include "PostFX_Common.fxh"

// Keep recovered radiance and variance finite when stored in the FP16 history.
#define SSR_FLOAT16_MAX 65504.0

#if SSR_OPTION_INVERTED_DEPTH
    #define ClosestDepth max
    #define DepthFarPlane 0.0
#else
    #define ClosestDepth min
    #define DepthFarPlane 1.0
#endif // SSR_OPTION_INVERTED_DEPTH

// WGSL does not support explicitly requesting early depth/stencil tests.
#if !defined(DESKTOP_GL) && !defined(GL_ES) && !defined(WEBGPU)
    #define SSR_ATTRIBUTE_EARLY_DEPTH_STENCIL [earlydepthstencil]
#else
    #define SSR_ATTRIBUTE_EARLY_DEPTH_STENCIL 
#endif

float VanDerCorputSequenceBase2(uint SampleIdx)
{
    return float(reversebits(SampleIdx)) / exp2(32.0);
}

float2 HammersleySequence(uint SampleIdx, uint N)
{
    return float2(float(SampleIdx) / float(N), VanDerCorputSequenceBase2(SampleIdx));
}

float2 VogelDiskSample(uint SampleIdx, uint N, float Phi)
{
    float GoldenAngle = 2.4;
    float R = sqrt(float(SampleIdx) + 0.5) / sqrt(float(N));
    float Theta = float(SampleIdx) * GoldenAngle + Phi;

    float Sine, Cosine;
    sincos(Theta, Sine, Cosine);
    return float2(R * Cosine, R * Sine);
}

float2 MapSquareToDisk(float2 Point)
{
    float Lam = sqrt(Point.x);
    float Phi = 2.0 * M_PI * Point.y;
    return float2(cos(Phi) * Lam, sin(Phi) * Lam);
}

bool IsBackground(float Depth)
{
#if SSR_OPTION_INVERTED_DEPTH
    return Depth < 1e-6;
#else
    return Depth >= (1.0 - 1e-6);
#endif // SSR_OPTION_INVERTED_DEPTH
}

bool IsReflectionSample(float Roughness, float Depth, float RoughnessThreshold)
{
    return Roughness <= RoughnessThreshold && !IsBackground(Depth);
}

bool IsMirrorReflection(float Roughness)
{
    return Roughness < 0.01;
}

// R16F has the most precision near zero. Map the perspective far plane and the
// orthographic near plane to zero. The same transform encodes and decodes depth.
float TransformHitDepth(float Depth, float4x4 Proj)
{
    bool Perspective = MATRIX_ELEMENT(Proj, 3, 3) == 0.0;
#if SSR_OPTION_INVERTED_DEPTH
    return Perspective ? Depth : 1.0 - Depth;
#else
    return Perspective ? 1.0 - Depth : Depth;
#endif
}

int2 GetReflectionDimensions(float2 ViewportSize)
{
#if SSR_OPTION_HALF_RESOLUTION
    return (int2(ViewportSize) + 1) >> 1;
#else
    return int2(ViewportSize);
#endif
}

#if SSR_OPTION_HALF_RESOLUTION
// Each guide stores an octahedral normal, transformed depth and a receiver selection.
// FP16 represents the R8 roughness code and all six sample codes together exactly.
// Codes 0..3 select a single pixel. Fully reflective cells use the first pixel or the center.
#define SSR_FULL_CELL_SAMPLE 4
#define SSR_CENTER_SAMPLE    5

// Put the most FP16 precision at the perspective far plane or at the
// orthographic camera, even when the near plane is behind it.
float GetGuideDepthOrigin(float4x4 Proj)
{
    // For an orthographic projection, m32 is the NDC depth at view-space Z = 0.
    float OrthoOrigin = saturate(NormalizedDeviceZToDepth(MATRIX_ELEMENT(Proj, 3, 2)));
    return MATRIX_ELEMENT(Proj, 3, 3) == 0.0 ? DepthFarPlane : OrthoOrigin;
}

// The signed depth offset is in [-1, 1]. Scale it to avoid FP16 subnormals.
#define SSR_GUIDE_DEPTH_SCALE 32768.0

float4 PackReflectionGuide(float2 Normal, float Depth, float Roughness, int SampleIdx, float4x4 Proj)
{
    float GuideDepth = (Depth - GetGuideDepthOrigin(Proj)) * SSR_GUIDE_DEPTH_SCALE;
    return float4(Normal, GuideDepth, float(SampleIdx * 256) + round(Roughness * 255.0));
}

float GetGuideDepth(float4 Guide, float4x4 Proj)
{
    return Guide.z / SSR_GUIDE_DEPTH_SCALE + GetGuideDepthOrigin(Proj);
}

float GetGuideRoughness(float4 Guide)
{
    return float(int(Guide.w) & 255) * (1.0 / 255.0);
}

// Continuous surfaces use the center of the 2x2 cell. At edges both coordinates
// refer to the same reflective texel, including partial cells at the viewport edge.
struct SSRReceiver
{
    int2   First;
    int2   Last;
    float2 Position;
};

int GetGuideSampleIndex(float4 Guide)
{
    return int(Guide.w) >> 8;
}

SSRReceiver GetReflectionReceiver(int2 Cell, float4 Guide)
{
    int SampleIdx = GetGuideSampleIndex(Guide);
    bool Center = SampleIdx == SSR_CENTER_SAMPLE;
    SSRReceiver Receiver;
    Receiver.First    = 2 * Cell + (SampleIdx >= SSR_FULL_CELL_SAMPLE ? int2(0, 0) : int2(SampleIdx & 1, SampleIdx >> 1));
    Receiver.Last     = Receiver.First + (Center ? 1 : 0);
    Receiver.Position = float2(Receiver.First) + (Center ? 1.0 : 0.5);
    return Receiver;
}
#endif

#endif // _SSR_COMMON_FXH_
