#include "BasicStructures.fxh"
#include "VertexProcessing.fxh"
#include "PBR_Structures.fxh"
#include "RenderPBR_Structures.fxh"

#include "VSInputStruct.generated"
//struct VSInput
//{
//    float3 Pos     : ATTRIB0;
//    float3 Normal  : ATTRIB1; // float2 when packed
//    float2 UV0     : ATTRIB2;
//    float2 UV1     : ATTRIB3;
//    float4 Joint0  : ATTRIB4; // uint4 when packed
//    float4 Weight0 : ATTRIB5;
//    float4 Color   : ATTRIB6; // May be float3
//    float4 Tangent : ATTRIB7; // May be float3
//    uint VertexID  : SV_VertexID; // If USE_MORPH_TARGETS
//};

#include "VSOutputStruct.generated"
// struct VSOutput
// {
//     float4 ClipPos     : SV_Position;
//     float3 WorldPos    : WORLD_POS;
//     float4 Color       : COLOR;
//     float3 Normal      : NORMAL;
//     float2 UV0         : UV0;
//     float2 UV1         : UV1;
//     float4 Tangent     : TANGENT;
//     float4 PrevClipPos : PREV_CLIP_POS;
// };

#ifndef MAX_JOINT_COUNT
#   define MAX_JOINT_COUNT 64
#endif

cbuffer cbFrameAttribs 
{
    PBRFrameAttribs g_Frame;
}

cbuffer cbPrimitiveAttribs
{
#if PRIMITIVE_ARRAY_SIZE > 0
    PBRPrimitiveAttribs g_Primitive[PRIMITIVE_ARRAY_SIZE];
#else
    PBRPrimitiveAttribs g_Primitive;
#endif
}


#if PRIMITIVE_ARRAY_SIZE > 0
// PRIMITIVE_ID is defined by the host as gl_DrawID or gl_DrawIDARB
#   define PRIMITIVE g_Primitive[PRIMITIVE_ID]
#else
#   define PRIMITIVE g_Primitive
#endif


#if MAX_JOINT_COUNT > 0 && USE_JOINTS

#if JOINTS_BUFFER_MODE == JOINTS_BUFFER_MODE_UNIFORM

struct SkinnigData
{
#   if COMPUTE_MOTION_VECTORS
        float4x4 Joints[MAX_JOINT_COUNT * 2];
#   else
        float4x4 Joints[MAX_JOINT_COUNT];
#   endif
};

cbuffer cbJointTransforms
{
    SkinnigData g_Skin;
}

float4x4 GetJointMatrix(int JointIndex, int FirstJoint)
{
    return g_Skin.Joints[JointIndex + FirstJoint];
}

#elif JOINTS_BUFFER_MODE == JOINTS_BUFFER_MODE_STRUCTURED

StructuredBuffer<float4x4> g_JointTransforms;

float4x4 GetJointMatrix(int JointIndex, int FirstJoint)
{
    return g_JointTransforms[JointIndex + FirstJoint];
}

#endif // JOINTS_BUFFER_MODE == JOINTS_BUFFER_MODE_STRUCTURED

#endif // MAX_JOINT_COUNT > 0 && USE_JOINTS

#if MAX_ACTIVE_MORPH_TARGET_COUNT > 0 && USE_MORPH_TARGETS

StructuredBuffer<float> g_MorphTargetDeltas;

#define INVALID_MORPH_TARGET_DATA_OFFSET 0xFFFFFFFFu

float3 LoadMorphTargetDelta(uint Offset, uint VertexIndex)
{
    uint ElementIndex = Offset + VertexIndex * 3u;
    return float3(g_MorphTargetDeltas[ElementIndex + 0u],
                  g_MorphTargetDeltas[ElementIndex + 1u],
                  g_MorphTargetDeltas[ElementIndex + 2u]);
}

#endif // MAX_ACTIVE_MORPH_TARGET_COUNT > 0 && USE_MORPH_TARGETS


float4 GetVertexColor(float3 Color)
{
    return float4(Color, 1.0);
}

float4 GetVertexColor(float4 Color)
{
    return Color;
}

float4 GetVertexTangent(float3 Tangent)
{
    return float4(Tangent, 1.0);
}

float4 GetVertexTangent(float4 Tangent)
{
    return Tangent;
}

#if PACK_VERTEX_NORMALS
float3 GetNormal(in float2 PackedNormal)
{
    // WriteOctahedralNormals reserves this corner for zero normals.
    if (PackedNormal.x == -1.0 && PackedNormal.y == -1.0)
        return float3(0.0, 0.0, 0.0);

    float3 Normal = float3(PackedNormal, 1.0 - abs(PackedNormal.x) - abs(PackedNormal.y));

    // Unfold the lower hemisphere. Equivalent to
    //     Normal.xy -= sign(Normal.xy) * max(-Normal.z, 0.0);
    // Copying the sign bits avoids the comparisons and int-to-float conversion FXC emits
    // for sign(), reducing GPU time by 4-9% in vertex-bound D3D11 draws on a Radeon iGPU.
    // If either component is zero, the fold amount is also zero.
    float Fold = max(-Normal.z, 0.0);
    Normal.xy -= asfloat((asuint(Normal.xy) & 0x80000000u) | asuint(Fold));

#   if MAX_ACTIVE_MORPH_TARGET_COUNT > 0 && USE_MORPH_TARGETS
    // Morph deltas require a unit base normal. Otherwise GLTF_TransformVertex normalizes it.
    Normal = normalize(Normal);
#   endif
    return Normal;
}
#else
float3 GetNormal(in float3 Normal)
{
    return Normal;
}
#endif

#if VERTEX_POS_PACK_MODE == VERTEX_POS_PACK_MODE_64_BIT
// Reverse of PBR_Renderer::PackVertexPos64()
float3 GetPosition(VSInput VSIn)
{
    uint2 PackedPos = VSIn.Pos;
    
    //       PackedPos.x               PackedPos.y
    //      X           Y             Y		     Z
    // | 0 ... 20 | 21 ... 31|   | 0 ... 9 | 10 ... 30 |  |
    //      21         11             10         21     31
    float U21Scale = 1.0 / 2097151.0; // 2^21 - 1
    uint  U21Mask  = 2097151u;
    
    float3 Pos;
    Pos.x = float(PackedPos.x & U21Mask) * U21Scale;
    Pos.y = float((PackedPos.x >> 21u) | ((PackedPos.y & 1023u) << 11u)) * U21Scale;
    Pos.z = float(PackedPos.y >> 10u) * U21Scale;
    
    PBRVertexPositionUnpackShaderAttribs PositionUnpack = PRIMITIVE.PositionUnpack;
    return Pos * PositionUnpack.Scale.xyz + PositionUnpack.Bias.xyz;
}
#else
float3 GetPosition(VSInput VSIn)
{
    return VSIn.Pos;
}
#endif

void main(in  VSInput  VSIn,
          out VSOutput VSOut)
{
    PBRPrimitiveAttribs Primitive = PRIMITIVE;
    
    // Warning: moving this block into GLTF_TransformVertex() function causes huge
    // performance degradation on Vulkan because glslang/SPIRV-Tools are apparently not able
    // to eliminate the copy of g_Transforms structure.
    float4x4 Transform = Primitive.Transforms.NodeMatrix;

#if COMPUTE_MOTION_VECTORS
    float4x4 PrevTransform = Primitive.Transforms.PrevNodeMatrix;
#endif
    
#if MAX_JOINT_COUNT > 0 && USE_JOINTS
    int JointCount = Primitive.Transforms.Skinning.JointCount;
    int FirstJoint = Primitive.Transforms.Skinning.FirstJoint;
    int PrevFirstJoint = Primitive.Transforms.Skinning.PrevFirstJoint;
    if (JointCount > 0)
    {
        // For affine joints, the homogeneous divide in GLTF_TransformVertex
        // cancels small deviations from unit weight sum after quantization.
        float4x4 SkinMat = 
            VSIn.Weight0.x * GetJointMatrix(int(VSIn.Joint0.x), FirstJoint) +
            VSIn.Weight0.y * GetJointMatrix(int(VSIn.Joint0.y), FirstJoint) +
            VSIn.Weight0.z * GetJointMatrix(int(VSIn.Joint0.z), FirstJoint) +
            VSIn.Weight0.w * GetJointMatrix(int(VSIn.Joint0.w), FirstJoint);
        Transform = mul(SkinMat, Transform);
#       if USE_SKIN_PRE_TRANSFORM
        {
            Transform = mul(Primitive.Transforms.Skinning.PreTransform, Transform);
        }
#       endif
    
#       if COMPUTE_MOTION_VECTORS
        {
            float4x4 PrevSkinMat = 
                VSIn.Weight0.x * GetJointMatrix(int(VSIn.Joint0.x), PrevFirstJoint) +
                VSIn.Weight0.y * GetJointMatrix(int(VSIn.Joint0.y), PrevFirstJoint) +
                VSIn.Weight0.z * GetJointMatrix(int(VSIn.Joint0.z), PrevFirstJoint) +
                VSIn.Weight0.w * GetJointMatrix(int(VSIn.Joint0.w), PrevFirstJoint);
            PrevTransform = mul(PrevSkinMat, PrevTransform);
#           if USE_SKIN_PRE_TRANSFORM
            {
                PrevTransform = mul(Primitive.Transforms.Skinning.PrevPreTransform, PrevTransform);
            }
#           endif    
        }
#       endif
    }
#endif

#if USE_VERTEX_NORMALS
    float3 Normal = GetNormal(VSIn.Normal);
#else
    float3 Normal = float3(0.0, 0.0, 1.0);
#endif

    float3 Pos = GetPosition(VSIn);

#if COMPUTE_MOTION_VECTORS
    float3 PrevPos = Pos;
#endif

#if USE_VERTEX_TANGENTS
    float4 Tangent = GetVertexTangent(VSIn.Tangent);
#endif

#if MAX_ACTIVE_MORPH_TARGET_COUNT > 0 && USE_MORPH_TARGETS
    uint MorphVertexIndex = VSIn.VertexID - Primitive.MorphTargets.VertexOffset;
    for (int MorphTargetIndex = 0; MorphTargetIndex < MAX_ACTIVE_MORPH_TARGET_COUNT; ++MorphTargetIndex)
    {
        PBRMorphTargetShaderAttribs MorphTarget = Primitive.MorphTargets.Targets[MorphTargetIndex];
        if (MorphTarget.Weight == 0.0)
            break;

        if (MorphTarget.PositionDeltaOffset != INVALID_MORPH_TARGET_DATA_OFFSET)
            Pos += LoadMorphTargetDelta(MorphTarget.PositionDeltaOffset, MorphVertexIndex) * MorphTarget.Weight;
#   if USE_VERTEX_NORMALS
        if (MorphTarget.NormalDeltaOffset != INVALID_MORPH_TARGET_DATA_OFFSET)
            Normal += LoadMorphTargetDelta(MorphTarget.NormalDeltaOffset, MorphVertexIndex) * MorphTarget.Weight;
#   endif
#   if USE_VERTEX_TANGENTS
        if (MorphTarget.TangentDeltaOffset != INVALID_MORPH_TARGET_DATA_OFFSET)
            Tangent.xyz += LoadMorphTargetDelta(MorphTarget.TangentDeltaOffset, MorphVertexIndex) * MorphTarget.Weight;
#   endif
    }

#   if COMPUTE_MOTION_VECTORS
    for (int PrevMorphTargetIndex = 0; PrevMorphTargetIndex < MAX_ACTIVE_MORPH_TARGET_COUNT; ++PrevMorphTargetIndex)
    {
        PBRMorphTargetShaderAttribs PrevMorphTarget = Primitive.MorphTargets.PrevTargets[PrevMorphTargetIndex];
        if (PrevMorphTarget.Weight == 0.0)
            break;

        if (PrevMorphTarget.PositionDeltaOffset != INVALID_MORPH_TARGET_DATA_OFFSET)
            PrevPos += LoadMorphTargetDelta(PrevMorphTarget.PositionDeltaOffset, MorphVertexIndex) * PrevMorphTarget.Weight;
    }
#   endif
#endif

    GLTF_TransformedVertex TransformedVert = GLTF_TransformVertex(Pos, Normal, Transform);    
    VSOut.ClipPos = mul(float4(TransformedVert.WorldPos, 1.0), g_Frame.Camera.mViewProj);

#if COMPUTE_MOTION_VECTORS
    GLTF_TransformedVertex PrevTransformedVert = GLTF_TransformVertex(PrevPos, Normal, PrevTransform);
    VSOut.PrevClipPos  = mul(float4(PrevTransformedVert.WorldPos, 1.0), g_Frame.PrevCamera.mViewProj);
#endif  
    
    VSOut.WorldPos = TransformedVert.WorldPos;

#if USE_VERTEX_COLORS
    VSOut.Color    = GetVertexColor(VSIn.Color);
#endif

#if USE_VERTEX_NORMALS
    VSOut.Normal   = TransformedVert.Normal;
#endif

#if USE_TEXCOORD0
    VSOut.UV0      = VSIn.UV0;
#endif

#if USE_TEXCOORD1
    VSOut.UV1      = VSIn.UV1;
#endif
    
#if USE_VERTEX_TANGENTS
    // A mirrored transform reverses the handedness of the tangent frame.
    float3x3 TangentTransform = float3x3(Transform[0].xyz, Transform[1].xyz, Transform[2].xyz);
    VSOut.Tangent.xyz = normalize(mul(Tangent.xyz, TangentTransform));
    VSOut.Tangent.w   = Determinant3x3(TangentTransform) < 0.0 ? -Tangent.w : Tangent.w;
#endif

#ifdef USE_GL_POINT_SIZE
#   if defined(GLSL) || defined(GL_ES)
        // If gl_PointSize is not defined, points are not rendered in GLES
        gl_PointSize = g_Frame.Renderer.PointSize;
#   else
        VSOut.PointSize = g_Frame.Renderer.PointSize;
#   endif
#endif
    
#if PRIMITIVE_ARRAY_SIZE > 0
    VSOut.PrimitiveID = PRIMITIVE_ID;
#endif
}
