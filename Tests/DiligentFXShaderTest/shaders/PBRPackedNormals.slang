#include "RenderPBR/VertexContext.fxh"

#if USE_MORPH_TARGETS
export __extern_cpp float3 TransformNormal(float2 PackedNormal, StructuredBuffer<float> Deltas)
#else
export __extern_cpp float3 TransformNormal(float2 PackedNormal)
#endif
{
    VertexContext Vertex;
    Vertex.g_Frame     = (PBRFrameAttribs)0;
    Vertex.g_Primitive = (PBRPrimitiveAttribs)0;
    Vertex.g_Primitive.Transforms.NodeMatrix = float4x4(1, 0, 0, 0,
                                                       0, 1, 0, 0,
                                                       0, 0, 1, 0,
                                                       0, 0, 0, 1);
#if USE_MORPH_TARGETS
    Vertex.g_MorphTargetDeltas = Deltas;
    Vertex.g_Primitive.MorphTargets.Targets[0].Weight = 1.0;
    Vertex.g_Primitive.MorphTargets.Targets[0].PositionDeltaOffset = INVALID_MORPH_TARGET_DATA_OFFSET;
#endif
    VertexContext.VSInput VSIn = (VertexContext.VSInput)0;
    VSIn.Normal = PackedNormal;
    VertexContext.VSOutput VSOut;
    Vertex.main(VSIn, VSOut);
    return VSOut.Normal;
}
