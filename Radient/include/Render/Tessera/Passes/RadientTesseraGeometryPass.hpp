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

#pragma once

#include "Render/RadientDrawList.hpp"
#include "Render/RadientFrameRenderTargets.hpp"
#include "Render/RadientPBRRenderer.hpp"
#include "Render/Tessera/RadientTesseraGeometryRenderer.hpp"

#include "RefCntAutoPtr.hpp"
#include "UniqueIdentifier.hpp"

#include "Utilities/RadientAbseilBTreeMap.hpp"
#include "Utilities/RadientAbseilFlatHashMap.hpp"
#include "absl/types/span.h"

#include <array>
#include <vector>

namespace Diligent
{

class RadientTesseraDrawableCache;
struct IBufferSuballocator;
struct RadientDrawableSlot;
struct RadientTesseraMorphAttachment;
struct RadientTesseraSkinAttachment;

/// Mesh geometry render pass used for G-buffer rendering and OIT layer collection.
class RadientTesseraGeometryPass
{
public:
    // OutputFlags selects the Main pass outputs. OIT shading further restricts them to OITOutputFlags.
    explicit RadientTesseraGeometryPass(bool                         EnableAsyncPipelineCompilation = true,
                                        PBR_Renderer::PSO_FLAGS      OutputFlags                    = RadientTesseraGeometryRenderer::AllOutputFlags,
                                        PBR_Renderer::RenderPassType PassType                       = PBR_Renderer::RenderPassType::Main) noexcept;

    // These views display opacity or depth directly, even for blended materials.
    static constexpr bool ShouldBypassOIT(PBR_Renderer::DebugViewType DebugView) noexcept
    {
        return DebugView == PBR_Renderer::DebugViewType::Transparency ||
            DebugView == PBR_Renderer::DebugViewType::SceneDepth;
    }

    struct DrawableFilter
    {
        // Each word covers 64 consecutive drawable IDs, least significant bit first.
        // IDs beyond the mask are treated as unmarked.
        absl::Span<const Uint64> Mask;
        bool                     IncludeMarked = true;
    };

    // Returns OK after synchronizing batches, or OUT_OF_DATE if preparation is skipped.
    // The owner may acknowledge pending drawable changes after every active geometry pass returns OK.
    RADIENT_STATUS Prepare(RadientTesseraGeometryRenderer&    Renderer,
                           IRenderDevice*                     pDevice,
                           IDeviceContext*                    pContext,
                           const RadientTesseraDrawableCache& DrawableCache,
                           const RadientFrameRenderTargets&   Targets,
                           PBR_Renderer::DebugViewType        DebugView,
                           bool                               EnableIBL);

    // Discard cached drawables when the pass becomes inactive. The next Prepare rebuilds its batches.
    void ClearBatches()
    {
        ResetDrawablePassData(0);
        m_RTVFormats = {};
    }

    struct ExecutionResult
    {
        static const ExecutionResult OK;

        // Dependent passes may use the rendered output only when PassStatus is OK.
        RADIENT_STATUS PassStatus = RADIENT_STATUS_OK;

        // Aggregates only batch and drawable issues. OK means none were reported,
        // including when the pass stopped before processing any drawables.
        RADIENT_STATUS DrawStatus = RADIENT_STATUS_OK;
    };

    // Draw the selected lists in order, sharing bindings and primitive buffer
    // space across lists. A null filter draws all eligible items.
    ExecutionResult Execute(RadientTesseraGeometryRenderer&            Renderer,
                            IRenderDevice*                             pDevice,
                            IDeviceContext*                            pContext,
                            IShaderResourceBinding*                    pFrameSRB,
                            absl::Span<const PBR_Renderer::ALPHA_MODE> AlphaModes,
                            const RadientTesseraDrawableCache&         DrawableCache,
                            const RadientFrameRenderTargets&           Targets,
                            RadientTesseraFrameHistory&                FrameHistory,
                            const DrawableFilter*                      pFilter = nullptr);

private:
    static constexpr Uint32 InvalidBatchItemIndex = ~Uint32{0};

    void CreatePsoCaches(PBR_Renderer&                    Renderer,
                         PBR_Renderer::PSO_FLAGS          BaseRenderFlags,
                         absl::Span<const TEXTURE_FORMAT> RTVFormats,
                         TEXTURE_FORMAT                   DSVFormat,
                         bool                             UseReverseDepth);

    struct DrawableBatchKey
    {
        UniqueIdentifier     PSOId            = 0;
        UniqueIdentifier     MaterialId       = 0;
        UniqueIdentifier     VertexPoolId     = 0;
        IBufferSuballocator* pIndexAllocator  = nullptr;
        Uint32               VertexBufferMask = 0;
        VALUE_TYPE           IndexType        = VT_UNDEFINED;
        bool                 IsIndexed        = false;
    };

    struct DrawableBatchKeyLess
    {
        bool operator()(const DrawableBatchKey& Lhs, const DrawableBatchKey& Rhs) const noexcept;
    };

    struct DrawableBatchItem
    {
        bool IsVisible(const DrawableFilter* pFilter) const noexcept;

        // Only fields consumed by Execute() are retained here, keeping the hot
        // per-batch traversal compact and independent of the full drawable slot.
        const RadientMatrix4x4*        pWorldMatrix      = nullptr;
        const Bool*                    pEffectiveVisible = nullptr;
        RadientTesseraSkinAttachment*  pSkinAttachment   = nullptr;
        RadientTesseraMorphAttachment* pMorphAttachment  = nullptr;

        RadientDrawableID DrawableID    = InvalidRadientDrawableID;
        Uint32            Generation    = 0;
        Uint32            ElementCount  = 0;
        Uint32            FirstLocation = 0;
        Uint32            BaseVertex    = 0;
    };

    struct DrawableBatch
    {
        bool IsReady(const DrawableFilter* pFilter, RADIENT_STATUS& DrawStatus) const;

        IPipelineState*         pPSO                 = nullptr;
        PBR_Renderer::PSO_FLAGS PSOFlags             = PBR_Renderer::PSO_FLAG_NONE;
        Uint32                  PrimitiveAttribsSize = 0;

        UniqueIdentifier     MaterialId            = 0;
        IVertexPool*         pVertexPool           = nullptr;
        IBufferSuballocator* pIndexAllocator       = nullptr;
        Uint32               VertexBufferMask      = 0;
        Uint32               MaterialAttribsOffset = ~Uint32{0};
        VALUE_TYPE           IndexType             = VT_UNDEFINED;
        bool                 IsIndexed             = false;

        RadientMaterialSRBLease        MaterialSRB;
        std::vector<DrawableBatchItem> Drawables;
    };

    enum class DrawableStorage : Uint8
    {
        Dense,
        Sparse
    };

    struct DrawablePassData
    {
        PBR_Renderer::ALPHA_MODE AlphaMode = PBR_Renderer::ALPHA_MODE_NUM_MODES;
        DrawableBatchKey         BatchKey;
        Uint32                   BatchItemIndex = InvalidBatchItemIndex;
    };

    struct PendingDraw
    {
        const DrawableBatch* pBatch                 = nullptr;
        Uint32               FirstDrawItem          = 0;
        Uint32               PrimitiveAttribsOffset = 0;
        Uint32               DrawCount              = 0;
    };

    struct DrawState
    {
        RADIENT_STATUS BindBatch(IDeviceContext* pContext, const DrawableBatch& Batch, Uint32 PrimitiveAttribsOffset);

        IShaderResourceBinding* const pFrameSRB;
        IShaderResourceBinding* const pRWOITLayersSRB;

        UniqueIdentifier         MaterialId            = 0;
        IShaderResourceBinding*  pMaterialSRB          = nullptr;
        IShaderResourceVariable* pPrimitiveAttribsVar  = nullptr;
        IShaderResourceVariable* pMaterialAttribsVar   = nullptr;
        IPipelineState*          pPSO                  = nullptr;
        IVertexPool*             pVertexPool           = nullptr;
        IBufferSuballocator*     pIndexAllocator       = nullptr;
        Uint32                   VertexBufferMask      = 0;
        Uint32                   MaterialAttribsOffset = ~Uint32{0};

        // The frame and optional OIT layers SRBs stay bound across draw flushes
        // and are committed only once per Execute(), on the first draw.
        bool PassSRBsCommitted = false;
    };

    struct DrawContext;

    RADIENT_STATUS DrawBatch(DrawContext& Context, const DrawableBatch& Batch, const DrawableFilter* pFilter);
    PendingDraw*   BeginMultiDraw(DrawContext& Context, const DrawableBatch& Batch);
    void           FlushDraws(DrawContext& Context);
    void           ClearPendingDraws();
    RADIENT_STATUS RenderPendingDraws(IDeviceContext* pContext,
                                      DrawState&      State);

    bool ShouldBuildBatchesForAlphaMode(PBR_Renderer::ALPHA_MODE AlphaMode) const noexcept;
    void SyncDrawablePassData(RadientTesseraGeometryRenderer&    Renderer,
                              const RadientTesseraDrawableCache& DrawableCache,
                              bool                               RebuildAll);
    void AddDrawablePassData(RadientTesseraGeometryRenderer& Renderer,
                             const RadientDrawableSlot&      Drawable,
                             RadientDrawableID               DrawableID);
    void ResetDrawablePassData(size_t SparseReserveCount);
    void StoreDrawablePassData(RadientDrawableID DrawableID, const DrawablePassData& PassData);
    void InvalidateDrawablePassData(RadientDrawableID DrawableID);
    void UpdateBatchItemIndex(RadientDrawableID DrawableID, Uint32 Index);
    void RemoveDrawableFromBatch(RadientDrawableID DrawableID, const DrawablePassData& PassData);

private:
    using OrderedDrawableBatchMap = absl::btree_map<DrawableBatchKey, DrawableBatch, DrawableBatchKeyLess>;

    // Keep the pixel shader outputs paired with their attachment write masks.
    struct PipelineConfig
    {
        PBR_Renderer::PsoCacheAccessor PSOCache;
        PBR_Renderer::PSO_FLAGS        OutputFlags = PBR_Renderer::PSO_FLAG_NONE;
    };

    const PBR_Renderer::PSO_FLAGS  m_OutputFlags;
    PipelineConfig                 m_DefaultPipeline;
    PipelineConfig                 m_BlendPipeline;
    PBR_Renderer::PsoCacheAccessor m_WireframePSOCache;

    // The main pass covers all drawables. OIT only tracks blended drawables,
    // whose IDs can be sparse even in a large scene.
    const DrawableStorage                                    m_DrawableStorage;
    std::vector<DrawablePassData>                            m_DenseDrawablePassData;
    absl::flat_hash_map<RadientDrawableID, DrawablePassData> m_SparseDrawablePassData;

    // Incremental drawable changes only move affected records between batches.
    // Execute traverses each compact drawable vector without sorting every frame.
    std::array<OrderedDrawableBatchMap, PBR_Renderer::ALPHA_MODE_NUM_MODES> m_DrawableBatches;
    std::vector<PendingDraw>                                                m_PendingDraws;
    std::vector<MultiDrawItem>                                              m_MultiDrawItems;
    std::vector<MultiDrawIndexedItem>                                       m_MultiDrawIndexedItems;

    const PBR_Renderer::RenderPassType m_PassType;
    PBR_Renderer::PSO_FLAGS            m_RenderFlags = PBR_Renderer::PSO_FLAG_NONE;

    std::array<TEXTURE_FORMAT, RadientFrameRenderTargets::GBUFFER_TARGET_COUNT> m_RTVFormats{};
    TEXTURE_FORMAT                                                              m_DSVFormat                      = TEX_FORMAT_UNKNOWN;
    bool                                                                        m_UseReverseDepth                = false;
    bool                                                                        m_EnableAsyncPipelineCompilation = true;
    bool                                                                        m_EnableIBL                      = true;
    DEVICE_FEATURE_STATE                                                        m_NativeMultiDrawSupported       = DEVICE_FEATURE_STATE_OPTIONAL;
    PBR_Renderer::DebugViewType                                                 m_DebugView                      = PBR_Renderer::DebugViewType::None;
};

inline constexpr RadientTesseraGeometryPass::ExecutionResult RadientTesseraGeometryPass::ExecutionResult::OK{
    RADIENT_STATUS_OK,
    RADIENT_STATUS_OK,
};

} // namespace Diligent
