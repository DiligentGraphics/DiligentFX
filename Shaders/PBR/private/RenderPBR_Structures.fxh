#ifndef _RENDER_PBR_STRUCTURES_FXH_
#define _RENDER_PBR_STRUCTURES_FXH_

// #include "BasicStructures.fxh"
// #include "PBR_Structures.fxh"

#ifndef COMPUTE_MOTION_VECTORS
#   define COMPUTE_MOTION_VECTORS 0
#endif

#if defined(PBR_MAX_LIGHTS) && PBR_MAX_LIGHTS > 0
#   define USE_PUNCTUAL_LIGHTS 1
#else
#   define USE_PUNCTUAL_LIGHTS 0
#endif

struct PBRFrameAttribs
{
    CameraAttribs               Camera;
    CameraAttribs               PrevCamera; // Previous frame camera used to compute motion vectors
    PBRRendererShaderParameters Renderer;
       
#if USE_PUNCTUAL_LIGHTS
    PBRLightAttribs Lights[PBR_MAX_LIGHTS];
#endif
    
#if defined(ENABLE_SHADOWS) && ENABLE_SHADOWS && defined(PBR_MAX_SHADOW_MAPS) && PBR_MAX_SHADOW_MAPS > 0
    PBRShadowMapInfo ShadowMaps[PBR_MAX_SHADOW_MAPS];
#endif
};
#ifdef CHECK_STRUCT_ALIGNMENT
	CHECK_STRUCT_ALIGNMENT(PBRFrameAttribs);
#endif


struct PBRPrimitiveAttribs
{
    GLTFNodeShaderTransforms Transforms;

#if USE_MORPH_TARGETS
    PBRMorphTargetsShaderAttribs MorphTargets;
#endif

#if defined(VERTEX_POS_PACK_MODE) && VERTEX_POS_PACK_MODE != VERTEX_POS_PACK_MODE_NONE
    PBRVertexPositionUnpackShaderAttribs PositionUnpack;
#endif

    float4 FallbackColor;
    float4 CustomData;
};
#ifdef CHECK_STRUCT_ALIGNMENT
	CHECK_STRUCT_ALIGNMENT(PBRPrimitiveAttribs);
#endif


#endif // _RENDER_PBR_STRUCTURES_FXH_
