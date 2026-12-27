#include "HLSLDefinitions.fxh"
#include "BasicStructures.fxh"
#include "ShaderUtilities.fxh"
#include "VertexProcessing.fxh"
#include "PBR_Structures.fxh"

#pragma warning(push)
#pragma warning(disable: 15205) // Unspecified renderer features default to zero.
#include "RenderPBR_Structures.fxh"

// Run the vertex shader with the input layout selected by the test.
struct VertexContext
{
    PBRFrameAttribs     g_Frame;
    PBRPrimitiveAttribs g_Primitive;

#ifdef PRIMITIVE
#   undef PRIMITIVE
#endif
#define cbuffer struct
#define VERTEX_POS_PACK_MODE_64_BIT 1
#include "RenderPBR.vsh"
#undef cbuffer
};
#pragma warning(pop)
