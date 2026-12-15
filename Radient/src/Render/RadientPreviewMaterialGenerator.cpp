/*
 *  Copyright 2026 Diligent Graphics LLC
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 *  In no event and under no legal theory, whether in tort (including negligence),
 *  contract, or otherwise, unless required by applicable law (such as deliberate
 *  and grossly negligent acts) or agreed to in writing, shall any Contributor be
 *  liable for any damages, including any direct, indirect, special, incidental,
 *  or consequential damages of any character arising as a result of this License or
 *  out of the use or inability to use the software (including but not limited to damages
 *  for loss of goodwill, work stoppage, computer failure or malfunction, or any and
 *  all other commercial damages or losses), even if such Contributor has been advised
 *  of the possibility of such damages.
 */

#include "Render/RadientPreviewMaterialGenerator.hpp"
#include "Render/RadientPixelReadbackImpl.hpp"
#include "Render/RadientRenderTargetImpl.hpp"
#include "Render/RadientDrawableMesh.hpp"
#include "Render/RadientVertexAttributes.hpp"
#include "Assets/RadientMaterialDefinitionImpl.hpp"
#include "Assets/RadientMeshAssetManager.hpp"
#include "Assets/RadientMaterialAssetManager.hpp"
#include "Assets/RadientAssetManagerImpl.hpp"
#include "Assets/RadientAssetStatus.hpp"
#include "Assets/RadientTextureAssetManager.hpp"
#include "RadientStandardMaterialParameters.h"
#include "PBR_Renderer.hpp"
#include "Utilities/interface/DiligentFXShaderSourceStreamFactory.hpp"
#include "BufferSuballocator.h"
#include "Errors.hpp"
#include "GraphicsAccessories.hpp"
#include "VertexPool.h"
#include "GraphicsUtilities.h"
#include "MapHelper.hpp"
#include "PlatformMisc.hpp"
#include "ShaderMacroHelper.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <optional>

namespace Diligent
{
namespace
{

// Create() resolves the source material and builds a list of texture reductions.
// MaterialUV rasterizes the selected primitive in UV space to mark covered
// samples. MaterialAverage uses those UVs to read the source textures. Poll()
// finishes the averages on the CPU and commits them to the preview material.
//
// MaterialAverage.psh sums 4 x 4 blocks of the 128 x 128 sampling grid.
// MaterialReduce.psh combines 2 x 2 partial sums to keep the readback at
// 16 x 16 pixels per tile. Both targets pack tiles from left to right.
constexpr Uint32 GridSize         = 128;
constexpr Uint32 BlockSize        = 4;
constexpr Uint32 PartialTileSize  = GridSize / BlockSize;
constexpr Uint32 ReadbackTileSize = PartialTileSize / 2;
constexpr Uint32 MaxTiles         = 24;
static_assert(GridSize % BlockSize == 0, "Reduction blocks must cover the sampling grid exactly");
static_assert(PartialTileSize % 2 == 0, "A 2 x 2 reduction must stay within each tile");

// Each job needs one readback. Reusing idle ones first bounds the total
// number of staging textures and fences, including those held between frames.
constexpr Uint32 MaxReadbacks = 8;

// Report a failure where its cause is known. Pending requests are retried
// every frame and cancellation is a normal outcome of asset loading.
template <typename... ArgsType>
RADIENT_STATUS PreviewError(RADIENT_STATUS Status, const ArgsType&... Args)
{
    if (Status != RADIENT_STATUS_PENDING && Status != RADIENT_STATUS_CANCELLED)
    {
        LOG_ERROR_MESSAGE("CreatePreviewMaterial() failed. ", Args...);
    }
    return Status;
}

// A rule maps a standard texture slot to one or two material parameters.
// Channels are RGBA indices. Vector parameters start at R. For example,
// metallic and roughness use B and G of the same texture, respectively.
// Slots sharing an asset can still have different transforms and color spaces.
struct Rule
{
    PBR_Renderer::TEXTURE_ATTRIB_ID                     AttribId;
    const RadientStandardMaterialTextureParameterNames& Names;
    const char*                                         Factor;
    Uint32                                              Channel;
    const char*                                         SecondFactor  = nullptr;
    Uint32                                              SecondChannel = 0;

    constexpr RadientTextureViewType GetViewType() const
    {
        return PBR_Renderer::IsSRGBTextureAttribute(AttribId) ? RadientTextureViewType::SRGB : RadientTextureViewType::Linear;
    }
};

#define SLOT(PBRName, Name) PBR_Renderer::TEXTURE_ATTRIB_ID_##PBRName, RadientStandardMaterial##Name##TextureParameterNames
#define PARAM(Field)        RadientStandardMaterial##Field##Name
// clang-format off
constexpr Rule Rules[] = {
    {SLOT(BASE_COLOR,            BaseColor),            PARAM(BaseColorFactor),             0},
    {SLOT(BASE_COLOR,            Diffuse),              PARAM(DiffuseFactor),               0},
    {SLOT(PHYS_DESC,             MetallicRoughness),    PARAM(MetallicFactor),              2, PARAM(RoughnessFactor), 1},
    {SLOT(PHYS_DESC,             SpecularGlossiness),   PARAM(SpecularFactor),              0, PARAM(GlossinessFactor), 3},
    {SLOT(EMISSIVE,              Emissive),             PARAM(EmissiveFactor),              0},
    {SLOT(CLEAR_COAT,            ClearCoat),            PARAM(ClearCoatFactor),             0},
    {SLOT(CLEAR_COAT_ROUGHNESS,  ClearCoatRoughness),   PARAM(ClearCoatRoughnessFactor),    1},
    {SLOT(SHEEN_COLOR,           SheenColor),           PARAM(SheenColorFactor),            0},
    {SLOT(SHEEN_ROUGHNESS,       SheenRoughness),       PARAM(SheenRoughnessFactor),        3},
    {SLOT(SPECULAR,              Specular),             PARAM(SpecularWeight),              3},
    {SLOT(SPECULAR_COLOR,        SpecularColor),        PARAM(SpecularColorFactor),         0},
    {SLOT(ANISOTROPY,            Anisotropy),           PARAM(AnisotropyStrength),          2},
    {SLOT(IRIDESCENCE,           Iridescence),          PARAM(IridescenceFactor),           0},
    {SLOT(IRIDESCENCE_THICKNESS, IridescenceThickness), PARAM(IridescenceThicknessMaximum), 1},
    {SLOT(TRANSMISSION,          Transmission),         PARAM(TransmissionFactor),          0},
    {SLOT(THICKNESS,             Thickness),            PARAM(ThicknessFactor),             1},
};
// clang-format on
#undef SLOT
#undef PARAM

// These layouts mirror Mapping and cbAverage in MaterialAverage.psh.
struct Mapping
{
    float4 Transform;
    float4 BiasAndClamp;
    float4 Atlas;
    float  Slice = 0;
    Uint32 UVSet = 0;
    float2 Padding{};
};

struct Uniforms
{
    Mapping Map;
    Mapping BaseMap;

    Uint32 UseMeshUVs;
    Uint32 ApplyAlphaMask;
    float  BaseAlphaFactor;
    float  AlphaCutoff;

    Uint32 ReadAlphaAsRGB;
    Uint32 AccumulateOpacity;
    Uint32 DecodeSpecularRGB;
    Uint32 WeightByAlpha;
};
static_assert(sizeof(Uniforms) == 160, "Unexpected material reduction uniform layout");

// The fourth output component normally holds weight. A source alpha
// channel therefore needs either a scalar reduction or a separate opacity
// reduction for the base color.
enum class TileKind
{
    RGB,
    SpecularGlossinessRGB, // Decode the linear view with FastSRGBToLinear, as in RenderPBR.psh.
    Alpha,                 // Scalar data such as glossiness, accumulated in X.
    Opacity                // Base opacity and coverage, independent of the RGB weight.
};

struct ReductionTile
{
    Mapping       Map;
    ITextureView* pSRV = nullptr;
    TileKind      Kind = TileKind::RGB;
};

using TileSums = std::array<float4, MaxTiles>;

// A snapshot of one parameter and the location of its multiplier in the
// readback. Completion never needs to query the source material again.
struct Factor
{
    RadientMaterialParameterHandle Handle;
    float                          Values[4]      = {};
    Uint32                         ComponentCount = 0;
    Uint32                         TileIndex      = 0;
    Uint32                         Channel        = 0;
    float                          Minimum        = 0;

    void ApplyAverage(const TileSums& Totals, std::optional<float> AlphaMaskCutoff);
};

template <typename T>
bool ReadParameter(IRadientMaterialAsset& Source, const char* Name, T& Value)
{
    RadientMaterialParameterHandle Handle;
    return Source.GetDefinition()->FindParameter(Name, &Handle) == RADIENT_STATUS_OK &&
        Source.GetParameter(Handle, &Value, sizeof(Value)) == RADIENT_STATUS_OK;
}

// A missing or disabled slot is valid. Leave pSRV null so the preview
// keeps the authored factor without allocating a tile for this rule.
RADIENT_STATUS ResolveTexture(const RadientMaterialAssetView& View, const Rule& TextureRule, ReductionTile& Tile)
{
    IRadientMaterialAsset&                              Source   = *View.pMaterial;
    const RadientStandardMaterialTextureParameterNames& Names    = TextureRule.Names;
    Int32                                               Selector = -1;
    if (!ReadParameter(Source, Names.UVSelector, Selector) || Selector < 0)
        return RADIENT_STATUS_OK;

    if (Selector > 1)
        return PreviewError(RADIENT_STATUS_UNSUPPORTED, Names.Texture, " uses UV set ", Selector, ". Only UV sets 0 and 1 are supported.");

    RadientMaterialParameterHandle Handle;
    if (Source.GetDefinition()->FindParameter(Names.Texture, &Handle) != RADIENT_STATUS_OK)
        return PreviewError(RADIENT_STATUS_UNSUPPORTED, "The material definition is missing texture parameter '", Names.Texture, "'.");

    IRadientTextureAsset* const pTexture = View.GetTextureAsset(Handle.Index);
    if (!pTexture)
        return RADIENT_STATUS_OK;

    Tile.pSRV = RadientTextureAssetManager::GetTextureSRV(pTexture, TextureRule.GetViewType());
    RadientTextureSamplingInfo Info;
    if (!Tile.pSRV || !RadientTextureAssetManager::GetTextureSamplingInfo(pTexture, Info))
        return PreviewError(RADIENT_STATUS_UNSUPPORTED, "The texture view or sampling information for '", Names.Texture, "' is unavailable.");

    // Texture2DArray.Load expects a floating-point result. Check the typed
    // view, since the backing atlas may use a typeless format.
    const TextureViewDesc& ViewDesc = Tile.pSRV->GetDesc();
    if (ViewDesc.TextureDim != RESOURCE_DIM_TEX_2D_ARRAY)
        return PreviewError(RADIENT_STATUS_UNSUPPORTED, Names.Texture, " requires a 2D array view. Received ", GetResourceDimString(ViewDesc.TextureDim), ".");

    const TextureFormatAttribs& Format = GetTextureFormatAttribs(ViewDesc.Format);
    const COMPONENT_TYPE        Type   = Format.ComponentType;
    if (Type == COMPONENT_TYPE_UINT ||
        Type == COMPONENT_TYPE_SINT ||
        Type == COMPONENT_TYPE_DEPTH ||
        Type == COMPONENT_TYPE_DEPTH_STENCIL ||
        ViewDesc.Format == TEX_FORMAT_RGB10A2_UINT)
    {
        return PreviewError(RADIENT_STATUS_UNSUPPORTED, Names.Texture, " uses unsupported view format ", Format.Name,
                            ". Use a color format that returns floating-point values, such as RGBA8_UNORM.");
    }

    // MaterialAverage.psh transforms and addresses the material UVs before
    // mapping them into the atlas allocation.
    RadientFloat2 Scale, Bias;
    float         Rotation = 0;
    Uint32        WrapU = 0, WrapV = 0;
    if (!ReadParameter(Source, Names.UVScale, Scale) ||
        !ReadParameter(Source, Names.UVBias, Bias) ||
        !ReadParameter(Source, Names.UVRotation, Rotation) ||
        !ReadParameter(Source, Names.WrapU, WrapU) ||
        !ReadParameter(Source, Names.WrapV, WrapV))
    {
        return PreviewError(RADIENT_STATUS_INVALID_DATA, "Could not read the UV transform or address modes for '", Names.Texture, "'.");
    }

    const float2x2 M      = float2x2::Scale(Scale.x, Scale.y) * float2x2::Rotation(-Rotation);
    Tile.Map.Transform    = float4{M._11, M._12, M._21, M._22};
    Tile.Map.BiasAndClamp = float4{Bias.x, Bias.y, WrapU == RADIENT_MATERIAL_TEXTURE_ADDRESS_MODE_CLAMP ? 1.f : 0.f,
                                   WrapV == RADIENT_MATERIAL_TEXTURE_ADDRESS_MODE_CLAMP ? 1.f : 0.f};
    Tile.Map.Atlas        = Info.UVScaleBias;
    Tile.Map.Slice        = Info.TextureSlice;
    Tile.Map.UVSet        = static_cast<Uint32>(Selector);
    return RADIENT_STATUS_OK;
}

bool ReadFactor(IRadientMaterialAsset& Source, const char* Name, Factor& Param)
{
    IRadientMaterialDefinitionAsset* const pDefinition = Source.GetDefinition();
    if (pDefinition->FindParameter(Name, &Param.Handle) != RADIENT_STATUS_OK)
        return false;

    const RadientMaterialParameterDesc& Desc = pDefinition->GetParameterDesc(Param.Handle.Index);
    if (Desc.Type < RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT || Desc.Type > RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4)
        return false;

    Uint32 Size = 0;
    if (!RadientMaterialDetail::GetMaterialParameterDataSize(Desc, Size) || Size > sizeof(Param.Values) ||
        Source.GetParameter(Param.Handle, Param.Values, Size) != RADIENT_STATUS_OK)
    {
        return false;
    }
    Param.ComponentCount = Size / sizeof(float);

    // Film thickness interpolates between authored bounds. All other
    // factors scale from zero to the authored value.
    if (std::strcmp(Name, RadientStandardMaterialIridescenceThicknessMaximumName) == 0)
    {
        ReadParameter(Source, RadientStandardMaterialIridescenceThicknessMinimumName, Param.Minimum);
    }
    return true;
}

void Factor::ApplyAverage(const TileSums& Totals, std::optional<float> AlphaMaskCutoff)
{
    const float4& Sum = Totals[TileIndex];
    if (Sum.w > 0)
    {
        for (Uint32 c = 0; c < std::min(ComponentCount, 3u); ++c)
        {
            Values[c] = Minimum + (Values[c] - Minimum) * (Sum[Channel + c] / Sum.w);
        }
    }

    if (ComponentCount == 4)
    {
        // The adjacent opacity tile stores summed alpha in X, the number
        // of samples passing the mask in Y, and total UV coverage in W.
        // Empty coverage preserves the authored alpha. Fully masked coverage
        // yields zero opacity even though the RGB weight is also zero.
        const float4& Opacity = Totals[TileIndex + 1];
        if (Opacity.y > 0)
        {
            Values[3] *= Opacity.x / Opacity.y;
            // All contributing samples passed the mask. Rounding the final
            // alpha below the cutoff would discard the entire preview.
            if (AlphaMaskCutoff)
            {
                Values[3] = std::max(Values[3], *AlphaMaskCutoff);
            }
        }
        else if (Opacity.w > 0)
        {
            Values[3] = 0.f;
        }
    }
}

// Keep the default texture bindings, UV selectors and neutral occlusion.
// The shader applies OcclusionStrength even when there is no occlusion map.
RADIENT_STATUS CopyConstants(IRadientSurfaceMaterialAsset& Source, IRadientMaterialWriter& Writer)
{
    IRadientMaterialDefinitionAsset* const pDefinition = Source.GetDefinition();
    for (Uint32 i = 0; i < pDefinition->GetParameterCount(); ++i)
    {
        const RadientMaterialParameterDesc& Desc = pDefinition->GetParameterDesc(i);
        if (Desc.Type < RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT || Desc.Type > RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4 ||
            std::strstr(Desc.Name, "Texture") != nullptr || std::strcmp(Desc.Name, RadientStandardMaterialOcclusionStrengthName) == 0)
        {
            continue;
        }
        RadientMaterialParameterHandle Handle;
        float                          Values[4];
        Uint32                         Size = 0;
        if (!RadientMaterialDetail::GetMaterialParameterDataSize(Desc, Size) || Size > sizeof(Values) ||
            pDefinition->GetParameterHandle(i, &Handle) != RADIENT_STATUS_OK ||
            Source.GetParameter(Handle, Values, Size) != RADIENT_STATUS_OK ||
            RADIENT_FAILED(Writer.SetParameter(Handle, Values, Size)))
        {
            return PreviewError(RADIENT_STATUS_FAILED, "Could not copy material parameter '", Desc.Name, "'.");
        }
    }

    RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{&Writer, IID_RadientSurfaceMaterialWriter};
    if (!pSurfaceWriter ||
        RADIENT_FAILED(pSurfaceWriter->SetSurfaceMode(Source.GetSurfaceMode())) ||
        RADIENT_FAILED(pSurfaceWriter->SetAlphaCutoff(Source.GetAlphaCutoff())) ||
        RADIENT_FAILED(pSurfaceWriter->SetDoubleSided(Source.IsDoubleSided())))
    {
        return PreviewError(RADIENT_STATUS_FAILED, "Could not copy the surface mode, alpha cutoff or double-sided setting.");
    }
    return RADIENT_STATUS_OK;
}

constexpr RESOURCE_STATE_TRANSITION_MODE Transition = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;

IBuffer* GetUVBuffer(const RadientDrawableMeshGeometry& Geometry, Uint32 UVSet)
{
    // The vertex pool stores only populated slots, in ascending order.
    const Uint32 Attrib = UVSet == 0 ? PBR_Renderer::VERTEX_ATTRIB_ID_TEXCOORD0 : PBR_Renderer::VERTEX_ATTRIB_ID_TEXCOORD1;
    const Uint32 Bit    = 1u << RadientDefaultVertexAttributes[Attrib].BufferId;
    if ((Geometry.VertexBufferMask & Bit) == 0)
        return nullptr;
    return Geometry.pVertexPool->GetBuffer(PlatformMisc::CountOneBits(Geometry.VertexBufferMask & (Bit - 1)));
}

// Rasterize in the UV set used by the current tiles. Store the other set
// alongside it so a base color map on a different stream can still mask them.
// A missing selected stream tells the reduction shader to use the unit square.
bool DrawCoverage(IDeviceContext*                     pContext,
                  IPipelineState*                     pPSO,
                  ITextureView*                       pRTV,
                  const RadientDrawableMeshGeometry&  Geometry,
                  const RadientDrawableMeshPrimitive& Primitive,
                  Uint32                              UVSet)
{
    IBuffer* const pSelectedUV = GetUVBuffer(Geometry, UVSet);
    if (!pSelectedUV)
        return false;

    IBuffer* const pOtherUV = GetUVBuffer(Geometry, 1 - UVSet);
    // MaterialAverage.psh skips texels that retain the negative U sentinel.
    pContext->SetRenderTargets(1, &pRTV, nullptr, Transition);
    const float Empty[] = {-1.f, -1.f, -1.f, -1.f};
    pContext->ClearRenderTarget(pRTV, Empty, Transition);

    IBuffer* VB[] = {pSelectedUV, pOtherUV ? pOtherUV : pSelectedUV};
    pContext->SetPipelineState(pPSO);
    pContext->SetVertexBuffers(0, 2, VB, nullptr, Transition, SET_VERTEX_BUFFERS_FLAG_RESET);
    if (Primitive.IsIndexed)
    {
        pContext->SetIndexBuffer(Geometry.pIndexAllocator->GetBuffer(), 0, Transition);
        DrawIndexedAttribs Draw{Primitive.ElementCount, Geometry.IndexType, DRAW_FLAG_VERIFY_ALL};
        Draw.FirstIndexLocation = Geometry.FirstIndexLocation + Primitive.FirstElement;
        Draw.BaseVertex         = Geometry.BaseVertex;
        pContext->DrawIndexed(Draw);
    }
    else
    {
        DrawAttribs Draw{Primitive.ElementCount, DRAW_FLAG_VERIFY_ALL};
        Draw.StartVertexLocation = Geometry.BaseVertex + Primitive.FirstElement;
        pContext->Draw(Draw);
    }
    return true;
}

RADIENT_STATUS GetPipelineStatus(IPipelineState* pPSO)
{
    if (!pPSO)
        return RADIENT_STATUS_FAILED;

    const PIPELINE_STATE_STATUS Status = pPSO->GetStatus();
    if (Status == PIPELINE_STATE_STATUS_READY)
        return RADIENT_STATUS_OK;
    return Status == PIPELINE_STATE_STATUS_FAILED ? RADIENT_STATUS_FAILED : RADIENT_STATUS_PENDING;
}

} // namespace

// Only needed while Create() records the draws. The mesh buffers and texture
// views are borrowed. The job keeps the factor snapshots after recording.
struct RadientPreviewMaterialGenerator::Request
{
    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurface;
    RadientDrawableMeshGeometry                 Geometry;
    RadientDrawableMeshPrimitive                Primitive;

    std::vector<ReductionTile> Tiles;
    std::vector<Factor>        Factors;
    bool                       UsedUVSets[2] = {};
    ReductionTile              BaseColor;
    float                      BaseAlpha = 1.f;

    RADIENT_STATUS ResolveSource(const RadientPreviewMaterialCreateInfo& CI);
    RADIENT_STATUS BuildTiles();
    bool           AddFactor(const char* Name, Uint32 Channel, Uint32 TileIndex);
    bool           WriteTileUniforms(IDeviceContext* pContext, IBuffer* pParams, const ReductionTile& Tile, bool UseMesh) const;
    RADIENT_STATUS CreateMaterial(RadientAssetManagerImpl& Manager, IRadientMaterialAsset** ppMaterial, Job* pJob) const;
};

RADIENT_STATUS RadientPreviewMaterialGenerator::Request::ResolveSource(const RadientPreviewMaterialCreateInfo& CI)
{
    // An explicit material overrides the primitive's default. The selected
    // primitive still determines which part of the textures contributes.
    IRadientMaterialAsset* pSource = CI.pMaterial;
    if (CI.pMesh)
    {
        const RadientDrawableMeshResolveResult Resolved = RadientMeshAssetManager::GetDrawableMesh(CI.pMesh, true);
        if (Resolved.Status != RADIENT_STATUS_OK)
            return PreviewError(Resolved.Status, "Could not resolve the source mesh and its material dependencies for rendering.");

        if (!Resolved.pMesh)
            return PreviewError(RADIENT_STATUS_INVALID_ARGUMENT, "The source mesh has no drawable geometry.");

        if (CI.PrimitiveIndex >= Resolved.pMesh->Primitives.size())
        {
            return PreviewError(RADIENT_STATUS_INVALID_ARGUMENT, "PrimitiveIndex ", CI.PrimitiveIndex,
                                " is out of range for a mesh with ", Resolved.pMesh->Primitives.size(), " primitives.");
        }

        Primitive = Resolved.pMesh->Primitives[CI.PrimitiveIndex];
        Geometry  = Resolved.pMesh->Geometries[Primitive.GeometryIndex];
        if (!pSource)
        {
            pSource = Primitive.pMaterialAsset;
        }
    }
    if (!pSource)
        return PreviewError(RADIENT_STATUS_INVALID_ARGUMENT, "Primitive ", CI.PrimitiveIndex, " has no default material. Specify pMaterial.");

    pSurface = RefCntAutoPtr<IRadientSurfaceMaterialAsset>{pSource, IID_RadientSurfaceMaterialAsset};
    if (!pSurface)
        return PreviewError(RADIENT_STATUS_UNSUPPORTED, "The source must be a standard surface material.");

    const RADIENT_STATUS Status = RadientMaterialAssetManager::GetGPUResourceStatus(pSource);
    if (Status != RADIENT_STATUS_OK)
        return PreviewError(Status, "Could not resolve the source material and its textures for rendering.");

    return RADIENT_STATUS_OK;
}

// Assign tile indices before grouping draws by UV set. The indices also
// identify the partial sums that each factor reads back on the CPU.
RADIENT_STATUS RadientPreviewMaterialGenerator::Request::BuildTiles()
{
    const RadientMaterialAssetView View = RadientMaterialAssetManager::GetMaterialView(pSurface);
    if (!View)
        return PreviewError(RADIENT_STATUS_FAILED, "Could not access the source material's texture bindings.");

    for (const Rule& TextureRule : Rules)
    {
        ReductionTile        Tile;
        const RADIENT_STATUS Status = ResolveTexture(View, TextureRule, Tile);
        if (Status != RADIENT_STATUS_OK)
            return Status;
        if (!Tile.pSRV)
        {
            continue;
        }

        UsedUVSets[Tile.Map.UVSet] = true;
        const Uint32 TileIndex     = static_cast<Uint32>(Tiles.size());
        if (TextureRule.Channel == 3)
        {
            Tile.Kind = TileKind::Alpha;
        }
        else if (&TextureRule.Names == &RadientStandardMaterialSpecularGlossinessTextureParameterNames)
        {
            Tile.Kind = TileKind::SpecularGlossinessRGB;
        }
        Tiles.push_back(Tile);

        if (!AddFactor(TextureRule.Factor, TextureRule.Channel, TileIndex))
            return PreviewError(RADIENT_STATUS_INVALID_DATA, "Could not read material factor '", TextureRule.Factor, "'.");
        if (TextureRule.SecondFactor && !AddFactor(TextureRule.SecondFactor, TextureRule.SecondChannel, TileIndex))
            return PreviewError(RADIENT_STATUS_INVALID_DATA, "Could not read material factor '", TextureRule.SecondFactor, "'.");
    }
    if (Tiles.size() > MaxTiles)
        return PreviewError(RADIENT_STATUS_UNSUPPORTED, "The material requires ", Tiles.size(), " reduction tiles. The limit is ", MaxTiles, ".");
    return RADIENT_STATUS_OK;
}

bool RadientPreviewMaterialGenerator::Request::AddFactor(const char* Name, Uint32 Channel, Uint32 TileIndex)
{
    Factor Param;
    if (!ReadFactor(*pSurface, Name, Param) || (Param.ComponentCount > 1 && Channel != 0))
        return false;

    Param.TileIndex = TileIndex;
    Param.Channel   = Channel;
    if (Param.ComponentCount == 4)
    {
        // Base color and diffuse always have a separate opacity tile
        // immediately after RGB. Their alpha also weights the other maps.
        BaseColor             = Tiles[TileIndex];
        BaseAlpha             = Param.Values[3];
        ReductionTile Opacity = BaseColor;
        Opacity.Kind          = TileKind::Opacity;
        Tiles.push_back(Opacity);
    }
    else if (Channel == 3)
    {
        // Alpha-only slots already have a tile. Glossiness shares a texture
        // with specular RGB and needs a second tile to read its alpha.
        Param.Channel = 0;
        if (Tiles[TileIndex].Kind != TileKind::Alpha)
        {
            ReductionTile Alpha = Tiles[TileIndex];
            Alpha.Kind          = TileKind::Alpha;
            Param.TileIndex     = static_cast<Uint32>(Tiles.size());
            Tiles.push_back(Alpha);
        }
    }
    Factors.push_back(Param);
    return true;
}

bool RadientPreviewMaterialGenerator::Request::WriteTileUniforms(IDeviceContext*      pContext,
                                                                 IBuffer*             pParams,
                                                                 const ReductionTile& Tile,
                                                                 bool                 UseMesh) const
{
    MapHelper<Uniforms> Data{pContext, pParams, MAP_WRITE, MAP_FLAG_DISCARD};
    if (!Data)
        return false;

    // Without a base texture every covered sample has equal weight.
    const RADIENT_MATERIAL_SURFACE_MODE Mode = BaseColor.pSRV ? pSurface->GetSurfaceMode() : RADIENT_MATERIAL_SURFACE_MODE_OPAQUE;

    Data->Map               = Tile.Map;
    Data->BaseMap           = BaseColor.pSRV ? BaseColor.Map : Tile.Map;
    Data->UseMeshUVs        = UseMesh ? 1u : 0u;
    Data->ApplyAlphaMask    = Mode == RADIENT_MATERIAL_SURFACE_MODE_MASKED ? 1u : 0u;
    Data->BaseAlphaFactor   = BaseAlpha;
    Data->AlphaCutoff       = pSurface->GetAlphaCutoff();
    Data->ReadAlphaAsRGB    = Tile.Kind == TileKind::Alpha ? 1u : 0u;
    Data->AccumulateOpacity = Tile.Kind == TileKind::Opacity ? 1u : 0u;
    Data->DecodeSpecularRGB = Tile.Kind == TileKind::SpecularGlossinessRGB ? 1u : 0u;
    Data->WeightByAlpha     = Mode == RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT ? 1u : 0u;
    return true;
}

// One in-flight GPU copy. These are the only per-request objects retained
// until a subsequent BeginFrame() can finish the preview without blocking.
struct RadientPreviewMaterialGenerator::Job
{
    // The material retains only the result. Retaining the job would keep its
    // readback alive and form a cycle through the writer's material reference.
    struct Result final : ObjectBase<IRadientAssetDependency>
    {
        using TBase = ObjectBase<IRadientAssetDependency>;
        using TBase::TBase;
        IMPLEMENT_QUERY_INTERFACE_IN_PLACE(IID_RadientAssetDependency, TBase)

        RADIENT_STATUS DILIGENT_CALL_TYPE GetStatus() const noexcept override { return Status.load(std::memory_order_acquire); }

        std::atomic<RADIENT_STATUS> Status{RADIENT_STATUS_PENDING};
    };

    RefCntAutoPtr<Result>                   pResult;
    RefCntAutoPtr<IRadientMaterialWriter>   pWriter;
    RefCntAutoPtr<RadientPixelReadbackImpl> pReadback;
    std::vector<Factor>                     Factors;
    std::optional<float>                    AlphaMaskCutoff;

    RADIENT_STATUS ReadTileSums(TileSums& Totals)
    {
        RadientMappedPixels  Pixels;
        const RADIENT_STATUS Status = pReadback->Map(Pixels);
        if (Status != RADIENT_STATUS_OK)
            return Status;

        // Each row spans all tiles. Tile indices stay fixed even when
        // different UV sets were processed in separate passes.
        for (Uint32 y = 0; y < ReadbackTileSize; ++y)
        {
            const float4* Row = reinterpret_cast<const float4*>(static_cast<const Uint8*>(Pixels.pData) + y * Pixels.RowStride);
            for (Uint32 x = 0; x < pReadback->GetDesc().Width; ++x)
            {
                Totals[x / ReadbackTileSize] += Row[x];
            }
        }
        pReadback->Unmap();
        return RADIENT_STATUS_OK;
    }

    RADIENT_STATUS Finish()
    {
        TileSums             Totals{};
        const RADIENT_STATUS Status = ReadTileSums(Totals);
        if (Status != RADIENT_STATUS_OK)
            return Status;

        for (Factor& Param : Factors)
        {
            Param.ApplyAverage(Totals, AlphaMaskCutoff);
            if (RADIENT_FAILED(pWriter->SetParameter(Param.Handle, Param.Values, Param.ComponentCount * sizeof(float))))
                return RADIENT_STATUS_FAILED;
        }
        return RADIENT_FAILED(pWriter->Commit()) ? RADIENT_STATUS_FAILED : RADIENT_STATUS_OK;
    }
};

// Both paths start with authored constants. A textured preview gives the
// job its initial writer and stays pending until the job commits the factors.
RADIENT_STATUS RadientPreviewMaterialGenerator::Request::CreateMaterial(RadientAssetManagerImpl& Manager,
                                                                        IRadientMaterialAsset**  ppMaterial,
                                                                        Job*                     pJob) const
{
    RadientMaterialCreateInfo CI;
    CI.pDefinition = pSurface->GetDefinition();
    RefCntAutoPtr<IRadientMaterialAsset>  pMaterial;
    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    IRadientAssetDependency* const        pDependency = pJob ? pJob->pResult.RawPtr() : nullptr;
    const RADIENT_STATUS                  Status      = Manager.CreateMaterial(CI, &pMaterial, pDependency, &pWriter, /*ReadOnly=*/true);
    if (Status != RADIENT_STATUS_OK)
        return PreviewError(Status, "Could not create a read-only material from the source definition.");
    if (CopyConstants(*pSurface, *pWriter) != RADIENT_STATUS_OK)
        return RADIENT_STATUS_FAILED;

    if (pJob)
    {
        pJob->pWriter = std::move(pWriter);
        if (pSurface->GetSurfaceMode() == RADIENT_MATERIAL_SURFACE_MODE_MASKED)
        {
            pJob->AlphaMaskCutoff = pSurface->GetAlphaCutoff();
        }
    }
    else if (RADIENT_FAILED(pWriter->Commit()))
    {
        return PreviewError(RADIENT_STATUS_FAILED, "Could not commit the preview material parameters.");
    }

    *ppMaterial = pMaterial.Detach();
    return RADIENT_STATUS_OK;
}

RadientPreviewMaterialGenerator::RadientPreviewMaterialGenerator() = default;

RadientPreviewMaterialGenerator::~RadientPreviewMaterialGenerator()
{
    for (const std::unique_ptr<Job>& pJob : m_Jobs)
    {
        pJob->pResult->Status.store(RADIENT_STATUS_CANCELLED, std::memory_order_release);
    }
}

void RadientPreviewMaterialGenerator::Poll()
{
    for (size_t i = 0; i < m_Jobs.size();)
    {
        Job&                 PendingJob = *m_Jobs[i];
        const RADIENT_STATUS Status     = PendingJob.Finish();
        if (Status == RADIENT_STATUS_PENDING)
        {
            ++i;
        }
        else
        {
            // Publish success only after the writer has committed all factors.
            PendingJob.pResult->Status.store(Status, std::memory_order_release);
            m_IdleReadbacks.emplace_back(std::move(PendingJob.pReadback));
            std::swap(m_Jobs[i], m_Jobs.back());
            m_Jobs.pop_back();
        }
    }
}

// Queue all three pipelines together. The sampling and reduction passes
// share the full-screen vertex shader and use unfiltered texture loads.
void RadientPreviewMaterialGenerator::CreatePipelines(IRenderDevice* pDevice, bool AsyncCompile)
{
    ShaderCreateInfo Shader;
    Shader.SourceLanguage             = SHADER_SOURCE_LANGUAGE_HLSL;
    Shader.pShaderSourceStreamFactory = &DiligentFXShaderSourceStreamFactory::GetInstance();
    if (AsyncCompile && pDevice->GetDeviceInfo().Features.AsyncShaderCompilation)
    {
        Shader.CompileFlags |= SHADER_COMPILE_FLAG_ASYNCHRONOUS;
    }

    const auto CreateShader = [&](SHADER_TYPE Type, const char* File, const char* EntryPoint = "main", ShaderMacroArray Macros = {}) {
        Shader.Desc       = {File, Type, true};
        Shader.FilePath   = File;
        Shader.EntryPoint = EntryPoint;
        Shader.Macros     = Macros;
        RefCntAutoPtr<IShader> pShader;
        pDevice->CreateShader(Shader, &pShader);
        return pShader;
    };

    GraphicsPipelineStateCreateInfo CI;
    CI.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    if (Shader.CompileFlags & SHADER_COMPILE_FLAG_ASYNCHRONOUS)
    {
        CI.Flags |= PSO_CREATE_FLAG_ASYNCHRONOUS;
    }
    GraphicsPipelineDesc& GP             = CI.GraphicsPipeline;
    GP.NumRenderTargets                  = 1;
    GP.RTVFormats[0]                     = TEX_FORMAT_RGBA32_FLOAT;
    GP.PrimitiveTopology                 = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    GP.RasterizerDesc.CullMode           = CULL_MODE_NONE;
    GP.DepthStencilDesc.DepthEnable      = False;
    GP.DepthStencilDesc.DepthWriteEnable = False;

    const auto CreatePass = [&](const char* Name, IShader* pVS, IShader* pPS, RefCntAutoPtr<IPipelineState>& pPass) {
        if (!pVS || !pPS)
            return;
        CI.PSODesc.Name = Name;
        CI.pVS          = pVS;
        CI.pPS          = pPS;
        pDevice->CreateGraphicsPipelineState(CI, &pPass);
    };

    if (!m_pUVPass)
    {
        const LayoutElement UVs[] = {{0, 0, 2, VT_FLOAT32, False}, {1, 1, 2, VT_FLOAT32, False}};
        GP.InputLayout            = {UVs, 2};
        CreatePass("Radient UV coverage", CreateShader(SHADER_TYPE_VERTEX, "MaterialUV.vsh"),
                   CreateShader(SHADER_TYPE_PIXEL, "MaterialUV.psh"), m_pUVPass);
        GP.InputLayout = {};
    }

    if (m_pAveragePass && m_pReducePass)
        return;

    RefCntAutoPtr<IShader> pVS = CreateShader(SHADER_TYPE_VERTEX, "FullScreenTriangleVS.fx", "FullScreenTriangleVS");
    if (!m_pAveragePass)
    {
        ShaderMacroHelper Macros;
        Macros.Add("GRID_SIZE", GridSize);
        Macros.Add("BLOCK_SIZE", BlockSize);
        Macros.Add("TILE_SIZE", PartialTileSize);
        constexpr ShaderResourceVariableDesc Inputs[] = {
            {SHADER_TYPE_PIXEL, "g_UVs", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU},
            {SHADER_TYPE_PIXEL, "g_Texture", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU},
            {SHADER_TYPE_PIXEL, "g_Base", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU},
        };
        CI.PSODesc.ResourceLayout.Variables    = Inputs;
        CI.PSODesc.ResourceLayout.NumVariables = _countof(Inputs);
        CreatePass("Radient material sampling", pVS, CreateShader(SHADER_TYPE_PIXEL, "MaterialAverage.psh", "main", Macros), m_pAveragePass);
    }
    if (!m_pReducePass)
    {
        constexpr ShaderResourceVariableDesc Input{SHADER_TYPE_PIXEL, "g_PartialSums", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE,
                                                   SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU};
        CI.PSODesc.ResourceLayout.Variables    = &Input;
        CI.PSODesc.ResourceLayout.NumVariables = 1;
        CreatePass("Radient material reduction", pVS, CreateShader(SHADER_TYPE_PIXEL, "MaterialReduce.psh"), m_pReducePass);
    }
}

RADIENT_STATUS RadientPreviewMaterialGenerator::Prepare(IRenderDevice* pDevice, bool AsyncCompile)
{
    if (m_pAverageSRB)
        return RADIENT_STATUS_OK;

    if (!m_pUVPass || !m_pAveragePass || !m_pReducePass)
    {
        CreatePipelines(pDevice, AsyncCompile);
    }

    // WebGPU starts native pipeline creation in GetStatus() once the shaders
    // are ready. Poll every pass before returning a pending status.
    const RADIENT_STATUS UVStatus      = GetPipelineStatus(m_pUVPass);
    const RADIENT_STATUS AverageStatus = GetPipelineStatus(m_pAveragePass);
    const RADIENT_STATUS ReduceStatus  = GetPipelineStatus(m_pReducePass);
    if (RADIENT_FAILED(UVStatus))
        return PreviewError(UVStatus, "Could not create the UV coverage pipeline.");
    if (RADIENT_FAILED(AverageStatus))
        return PreviewError(AverageStatus, "Could not create the texture averaging pipeline.");
    if (RADIENT_FAILED(ReduceStatus))
        return PreviewError(ReduceStatus, "Could not create the partial sum reduction pipeline.");
    if (UVStatus == RADIENT_STATUS_PENDING || AverageStatus == RADIENT_STATUS_PENDING || ReduceStatus == RADIENT_STATUS_PENDING)
        return RADIENT_STATUS_PENDING;

    // Recording a copy and recycling it in Poll() must not grow either list.
    m_Jobs.reserve(MaxReadbacks);
    m_IdleReadbacks.reserve(MaxReadbacks);

    TextureDesc Desc;
    Desc.Name  = "Radient material UVs";
    Desc.Type  = RESOURCE_DIM_TEX_2D;
    Desc.Width = Desc.Height = GridSize;
    // Half-precision UVs can round subpixel offsets back onto a regular
    // texel grid for high-resolution textures.
    Desc.Format    = TEX_FORMAT_RGBA32_FLOAT;
    Desc.BindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;
    RefCntAutoPtr<ITexture> pUVs, pPartialSums, pSums;
    pDevice->CreateTexture(Desc, nullptr, &pUVs);

    Desc.Name   = "Radient material partial sums";
    Desc.Width  = PartialTileSize * MaxTiles;
    Desc.Height = PartialTileSize;
    pDevice->CreateTexture(Desc, nullptr, &pPartialSums);

    Desc.Name      = "Radient material readback sums";
    Desc.Width     = ReadbackTileSize * MaxTiles;
    Desc.Height    = ReadbackTileSize;
    Desc.BindFlags = BIND_RENDER_TARGET;
    pDevice->CreateTexture(Desc, nullptr, &pSums);

    RefCntAutoPtr<IShaderResourceBinding> pAverageSRB, pReduceSRB;
    m_pAveragePass->CreateShaderResourceBinding(&pAverageSRB);
    m_pReducePass->CreateShaderResourceBinding(&pReduceSRB);
    RefCntAutoPtr<IBuffer> pParams;
    CreateUniformBuffer(pDevice, sizeof(Uniforms), "Radient average parameters", &pParams, USAGE_DYNAMIC);
    if (!pUVs || !pPartialSums || !pSums || !pParams || !pAverageSRB || !pReduceSRB)
        return PreviewError(RADIENT_STATUS_FAILED, "Could not allocate GPU resources for texture averaging.");

    IShaderResourceVariable* const pPartialSumsVar = pReduceSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_PartialSums");
    if (!pPartialSumsVar)
        return PreviewError(RADIENT_STATUS_FAILED, "The reduction shader is missing the partial sums texture binding.");
    pPartialSumsVar->Set(pPartialSums->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));

    RadientRenderTargetDesc Target;
    Target.pColorRTV = pSums->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    m_pSums          = RadientRenderTargetImpl::Create(Target);
    m_pParams        = std::move(pParams);
    m_pUVs           = std::move(pUVs);
    m_pPartialSums   = std::move(pPartialSums);
    m_pReduceSRB     = std::move(pReduceSRB);
    m_pAverageSRB    = std::move(pAverageSRB);
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientPreviewMaterialGenerator::RenderTiles(IDeviceContext* pContext, const Request& Input)
{
    IShaderResourceVariable* const pParamsVar  = m_pAverageSRB->GetVariableByName(SHADER_TYPE_PIXEL, "cbAverage");
    IShaderResourceVariable* const pUVVar      = m_pAverageSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_UVs");
    IShaderResourceVariable* const pTextureVar = m_pAverageSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_Texture");
    IShaderResourceVariable* const pBaseVar    = m_pAverageSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_Base");
    if (!pParamsVar || !pUVVar || !pTextureVar || !pBaseVar)
        return PreviewError(RADIENT_STATUS_FAILED, "The texture averaging shader is missing a required resource binding.");

    pParamsVar->Set(m_pParams);
    pUVVar->Set(m_pUVs->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));

    // Each UV set can have different seams or even degenerate triangles.
    // Consume every tile for one set before overwriting the coverage target.
    for (Uint32 UVSet = 0; UVSet < 2; ++UVSet)
    {
        if (!Input.UsedUVSets[UVSet])
        {
            continue;
        }

        const bool    UseMesh = DrawCoverage(pContext, m_pUVPass, m_pUVs->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET),
                                             Input.Geometry, Input.Primitive, UVSet);
        ITextureView* pRTV    = m_pPartialSums->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
        pContext->SetRenderTargets(1, &pRTV, nullptr, Transition);
        pContext->SetPipelineState(m_pAveragePass);

        for (Uint32 i = 0; i < Input.Tiles.size(); ++i)
        {
            const ReductionTile& Tile = Input.Tiles[i];
            if (Tile.Map.UVSet != UVSet)
            {
                continue;
            }

            if (!Input.WriteTileUniforms(pContext, m_pParams, Tile, UseMesh))
                return PreviewError(RADIENT_STATUS_FAILED, "Could not map the texture averaging uniform buffer.");

            const Viewport VP{static_cast<float>(i * PartialTileSize), 0, PartialTileSize, PartialTileSize};
            pContext->SetViewports(1, &VP, PartialTileSize * MaxTiles, PartialTileSize);
            pTextureVar->Set(Tile.pSRV);
            // Keep the second SRV valid even when alpha weighting is disabled.
            pBaseVar->Set(Input.BaseColor.pSRV ? Input.BaseColor.pSRV : Tile.pSRV);
            pContext->CommitShaderResources(m_pAverageSRB, Transition);
            pContext->Draw({3, DRAW_FLAG_VERIFY_ALL});
        }
    }

    // A reusable SRB must not keep the last material's textures alive.
    pTextureVar->Set(nullptr);
    pBaseVar->Set(nullptr);
    return RADIENT_STATUS_OK;
}

// After both UV sets have populated their tiles, one draw reduces only the
// occupied columns. The same rectangle is copied to staging.
void RadientPreviewMaterialGenerator::ReduceTiles(IDeviceContext* pContext, const RadientRect& Rect)
{
    ITextureView* pRTV = m_pSums->GetColorRTV();
    pContext->SetRenderTargets(1, &pRTV, nullptr, Transition);
    const Viewport VP{Rect.Width, Rect.Height};
    pContext->SetViewports(1, &VP, ReadbackTileSize * MaxTiles, ReadbackTileSize);
    pContext->SetPipelineState(m_pReducePass);
    pContext->CommitShaderResources(m_pReduceSRB, Transition);
    pContext->Draw({3, DRAW_FLAG_VERIFY_ALL});
}

RefCntAutoPtr<RadientPixelReadbackImpl> RadientPreviewMaterialGenerator::AcquireReadback(IRenderDevice* pDevice, Uint32 Width)
{
    if (m_IdleReadbacks.empty())
        return RefCntAutoPtr<RadientPixelReadbackImpl>{MakeNewRCObj<RadientPixelReadbackImpl>()(pDevice)};

    // Only the tile count varies. Prefer a matching staging texture, but
    // reuse the fence even when ReadPixels() needs to resize the texture.
    for (RefCntAutoPtr<RadientPixelReadbackImpl>& pReadback : m_IdleReadbacks)
    {
        if (pReadback->GetDesc().Width == Width)
        {
            pReadback.swap(m_IdleReadbacks.back());
            break;
        }
    }
    RefCntAutoPtr<RadientPixelReadbackImpl> pReadback = std::move(m_IdleReadbacks.back());
    m_IdleReadbacks.pop_back();
    return pReadback;
}

RADIENT_STATUS RadientPreviewMaterialGenerator::Create(RadientAssetManagerImpl&                Manager,
                                                       IRenderDevice*                          pDevice,
                                                       IDeviceContext*                         pContext,
                                                       const RadientPreviewMaterialCreateInfo& CI,
                                                       bool                                    AsyncCompile,
                                                       IRadientMaterialAsset**                 ppMaterial)
{
    Request        Input;
    RADIENT_STATUS Status = Input.ResolveSource(CI);
    if (Status != RADIENT_STATUS_OK)
        return Status;
    Status = Input.BuildTiles();
    if (Status != RADIENT_STATUS_OK)
        return Status;

    // Constant-only previews bypass pipeline compilation and readback limits.
    if (Input.Tiles.empty())
        return Input.CreateMaterial(Manager, ppMaterial, nullptr);

    if (m_Jobs.size() >= MaxReadbacks)
        return RADIENT_STATUS_PENDING;
    Status = Prepare(pDevice, AsyncCompile);
    if (Status != RADIENT_STATUS_OK)
        return Status;

    std::unique_ptr<Job> pJob = std::make_unique<Job>();
    pJob->pResult             = MakeNewRCObj<Job::Result>()();
    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    Status = Input.CreateMaterial(Manager, &pMaterial, pJob.get());
    if (Status != RADIENT_STATUS_OK)
        return Status;

    Status = RenderTiles(pContext, Input);
    if (Status != RADIENT_STATUS_OK)
        return Status;

    const RadientRect Rect{0, 0, static_cast<Uint32>(Input.Tiles.size()) * ReadbackTileSize, ReadbackTileSize};
    ReduceTiles(pContext, Rect);

    pJob->pReadback = AcquireReadback(pDevice, Rect.Width);
    Status          = pJob->pReadback->ReadPixels(pDevice, pContext, *m_pSums, Rect);
    if (Status != RADIENT_STATUS_OK)
    {
        m_IdleReadbacks.emplace_back(std::move(pJob->pReadback));
        return PreviewError(Status, "Could not record the GPU readback of the averaged material parameters.");
    }

    pJob->Factors = std::move(Input.Factors);
    m_Jobs.emplace_back(std::move(pJob));

    *ppMaterial = pMaterial.Detach();
    return RADIENT_STATUS_OK;
}

} // namespace Diligent
