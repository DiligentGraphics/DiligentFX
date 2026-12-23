#include "HLSLDefinitions.fxh"
#include "ScreenSpaceReflectionStructures.fxh"
#include "BasicStructures.fxh"
#include "PBR_Common.fxh"
#include "SSR_Common.fxh"

// Count depth hierarchy reads to distinguish early rejection from a miss after traversal.
struct TestTexture<T>
{
    T     Value;
    uint* LoadCount;

    T Load(int3 Coord)
    {
        if (LoadCount != nullptr)
        {
            ++(*LoadCount);
        }
        return Value;
    }
};

struct IntersectionContext
{
    CameraAttribs                g_Camera;
    ScreenSpaceReflectionAttribs g_SSRAttribs;

#define cbuffer struct
#define Texture2D TestTexture
#include "SSR_ComputeIntersection.fx"
#undef Texture2D
#undef cbuffer
};

export __extern_cpp bool TraceDepthPlane(float3 Origin, float3 Direction, uint MaxSteps)
{
    IntersectionContext Context = (IntersectionContext)0;
    Context.g_TextureDepthHierarchy.Value = 0.5;
    bool ValidHit;
    Context.HierarchicalRaymarch(Origin, Direction, float2(16, 16), 0, MaxSteps, ValidHit);
    return ValidHit;
}

export __extern_cpp void TraceMirror(float4x4 Projection, float3 Normal, float2 Pixel, float Depth,
                                    out float4 Specular, out float4 DirectionPDF, uint* DepthReads)
{
    IntersectionContext Context = (IntersectionContext)0;
    Context.g_Camera.f4ViewportSize = float4(1920, 1080, 1.0 / 1920, 1.0 / 1080);
    Context.g_Camera.mProj          = Projection;
    Context.g_Camera.mView          = float4x4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1);
    Context.g_Camera.mViewInv       = Context.g_Camera.mView;

    Context.g_SSRAttribs.MaxTraversalIntersections = 128;
    Context.g_SSRAttribs.DepthBufferThickness     = 0.025;
    Context.g_TextureDepthHierarchy.Value         = Depth;
    Context.g_TextureDepthHierarchy.LoadCount     = DepthReads;
    Context.g_TextureNormal.Value                 = Normal;

    IntersectionContext.FullScreenTriangleVSOutput VSOut = (IntersectionContext.FullScreenTriangleVSOutput)0;
    VSOut.f4PixelPos = float4(Pixel, 0, 1);
    IntersectionContext.PSOutput Result = Context.ComputeIntersectionPS(VSOut);
    Specular     = Result.Specular;
    DirectionPDF = Result.DirectionPDF;
}
