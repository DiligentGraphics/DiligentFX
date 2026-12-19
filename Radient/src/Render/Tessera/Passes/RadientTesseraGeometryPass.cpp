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

#include "Render/Tessera/Passes/RadientTesseraGeometryPass.hpp"

#include "Assets/RadientAssetStatus.hpp"
#include "Math/RadientMath.hpp"
#include "Render/RadientPBRRenderer.hpp"
#include "Render/Tessera/RadientTesseraDrawableCache.hpp"
#include "Render/Tessera/RadientTesseraSkinData.hpp"

#include "BufferSuballocator.h"
#include "GraphicsAccessories.hpp"
#include "GLTF_PBR_Renderer.hpp"
#include "GLTFLoader.hpp"
#include "PlatformMisc.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <limits>
#include <vector>

namespace Diligent
{

namespace
{

TEXTURE_FORMAT GetTextureViewFormat(ITextureView* pView)
{
    if (pView == nullptr)
        return TEX_FORMAT_UNKNOWN;

    const TextureViewDesc& ViewDesc = pView->GetDesc();
    if (ViewDesc.Format != TEX_FORMAT_UNKNOWN)
        return ViewDesc.Format;

    ITexture* pTexture = pView->GetTexture();
    return pTexture != nullptr ? pTexture->GetDesc().Format : TEX_FORMAT_UNKNOWN;
}

bool RequiresOutputSRGBConversion(TEXTURE_FORMAT Format)
{
    return Format == TEX_FORMAT_RGBA8_UNORM ||
        Format == TEX_FORMAT_BGRA8_UNORM;
}

void SetGBufferWriteMasks(GraphicsPipelineDesc& GraphicsDesc, PBR_Renderer::PSO_FLAGS OutputFlags)
{
    for (Uint32 Index = 0; Index < GraphicsDesc.NumRenderTargets; ++Index)
    {
        const RadientFrameRenderTargets::GBufferTarget Target = static_cast<RadientFrameRenderTargets::GBufferTarget>(Index);
        if ((OutputFlags & RadientTesseraGeometryRenderer::GetOutputFlag(Target)) == 0)
        {
            GraphicsDesc.BlendDesc.RenderTargets[Index].RenderTargetWriteMask = COLOR_MASK_NONE;
        }
    }
}

RADIENT_STATUS GetPipelineStatus(IPipelineState* pPSO)
{
    if (pPSO == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    switch (pPSO->GetStatus())
    {
        case PIPELINE_STATE_STATUS_READY:
            return RADIENT_STATUS_OK;

        case PIPELINE_STATE_STATUS_UNINITIALIZED:
        case PIPELINE_STATE_STATUS_COMPILING:
            return RADIENT_STATUS_PENDING;

        case PIPELINE_STATE_STATUS_FAILED:
            return RADIENT_STATUS_FAILED;

        default:
            UNEXPECTED("Unexpected pipeline state status");
            return RADIENT_STATUS_INVALID_OPERATION;
    }
}

PBR_Renderer::ALPHA_MODE ToPBRAlphaMode(RADIENT_MATERIAL_SURFACE_MODE SurfaceMode)
{
    static_assert(static_cast<PBR_Renderer::ALPHA_MODE>(RADIENT_MATERIAL_SURFACE_MODE_OPAQUE) == PBR_Renderer::ALPHA_MODE_OPAQUE, "Radient opaque surface mode must match PBR alpha mode");
    static_assert(static_cast<PBR_Renderer::ALPHA_MODE>(RADIENT_MATERIAL_SURFACE_MODE_MASKED) == PBR_Renderer::ALPHA_MODE_MASK, "Radient masked surface mode must match PBR alpha mode");
    static_assert(static_cast<PBR_Renderer::ALPHA_MODE>(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT) == PBR_Renderer::ALPHA_MODE_BLEND, "Radient transparent surface mode must match PBR alpha mode");
    return static_cast<PBR_Renderer::ALPHA_MODE>(SurfaceMode);
}

void BindVertexPool(IVertexPool&    VertexPool,
                    Uint32          VertexBufferMask,
                    IDeviceContext* pContext)
{
    const Uint32 NumBuffers = VertexBufferMask != 0 ? PlatformMisc::GetMSB(VertexBufferMask) + 1 : 0;

    std::array<IBuffer*, GLTF::ModelCreateInfo::MaxBuffers> pVBs{};
    VERIFY(NumBuffers != 0 && NumBuffers <= pVBs.size(), "Invalid Radient vertex buffer mask");
    VERIFY(PlatformMisc::CountOneBits(VertexBufferMask) == VertexPool.GetDesc().NumElements,
           "Radient vertex buffer mask does not match the vertex pool");

    // Pool elements are compact; each set bit identifies the corresponding
    // fixed renderer slot, in ascending order.
    for (Uint32 PoolBufferIndex = 0, RemainingMask = VertexBufferMask; RemainingMask != 0; ++PoolBufferIndex)
    {
        const Uint32 BufferSlot = PlatformMisc::GetLSB(RemainingMask);
        pVBs[BufferSlot]        = VertexPool.GetBuffer(PoolBufferIndex);
        RemainingMask &= RemainingMask - 1;
    }

    pContext->SetVertexBuffers(0, NumBuffers, pVBs.data(), nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, SET_VERTEX_BUFFERS_FLAG_RESET);
}

} // namespace

RadientTesseraGeometryPass::RadientTesseraGeometryPass(bool                         EnableAsyncPipelineCompilation,
                                                       PBR_Renderer::PSO_FLAGS      OutputFlags,
                                                       PBR_Renderer::RenderPassType PassType) noexcept :
    m_OutputFlags{OutputFlags & RadientTesseraGeometryRenderer::AllOutputFlags},
    m_DrawableStorage{PassType == PBR_Renderer::RenderPassType::OITLayers ? DrawableStorage::Sparse : DrawableStorage::Dense},
    m_PassType{PassType},
    m_EnableAsyncPipelineCompilation{EnableAsyncPipelineCompilation}
{
    VERIFY_EXPR(m_OutputFlags == OutputFlags);
    VERIFY_EXPR(m_PassType == PBR_Renderer::RenderPassType::Main || m_PassType == PBR_Renderer::RenderPassType::OITLayers);
}

RADIENT_STATUS RadientTesseraGeometryPass::Prepare(RadientTesseraGeometryRenderer&    Renderer,
                                                   IRenderDevice*                     pDevice,
                                                   IDeviceContext*                    pContext,
                                                   const RadientTesseraDrawableCache& DrawableCache,
                                                   const RadientFrameRenderTargets&   Targets,
                                                   PBR_Renderer::DebugViewType        DebugView,
                                                   bool                               EnableIBL)
{
    if (pDevice == nullptr || pContext == nullptr)
        return RADIENT_STATUS_OUT_OF_DATE;

    PBR_Renderer* pRenderer = Renderer.GetRenderer();
    if (pRenderer == nullptr)
    {
        UNEXPECTED("Tessera geometry renderer was not initialized before preparing a geometry pass");
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    std::array<TEXTURE_FORMAT, RadientFrameRenderTargets::GBUFFER_TARGET_COUNT> RTVFormats{};

    Uint32         NumRenderTargets = RadientFrameRenderTargets::GBUFFER_TARGET_COUNT;
    TEXTURE_FORMAT DSVFormat        = TEX_FORMAT_UNKNOWN;
    if (m_PassType == PBR_Renderer::RenderPassType::OITLayers)
    {
        if (pRenderer->GetSettings().OITLayerCount == 0)
            return RADIENT_STATUS_INVALID_OPERATION;
        if (!Targets.GetOITResources())
            return RADIENT_STATUS_OUT_OF_DATE;

        NumRenderTargets = 1;
        RTVFormats[0]    = PBR_Renderer::OITTailFmt;
        DSVFormat        = GetTextureViewFormat(Targets.GetOITDepthDSV());

        DebugView = PBR_Renderer::DebugViewType::None;
        EnableIBL = false;
    }
    else
    {
        DSVFormat = GetTextureViewFormat(Targets.GetDepthDSV());
        for (Uint32 TargetIndex = 0; TargetIndex < NumRenderTargets; ++TargetIndex)
        {
            ITextureView* const pRTV = Targets.GetGBufferRTV(static_cast<RadientFrameRenderTargets::GBufferTarget>(TargetIndex));
            if (pRTV == nullptr)
                return RADIENT_STATUS_OUT_OF_DATE;

            RTVFormats[TargetIndex] = GetTextureViewFormat(pRTV);
            if (RTVFormats[TargetIndex] == TEX_FORMAT_UNKNOWN)
                return RADIENT_STATUS_INVALID_ARGUMENT;
        }
    }

    if (m_NativeMultiDrawSupported == DEVICE_FEATURE_STATE_OPTIONAL)
        m_NativeMultiDrawSupported = pDevice->GetDeviceInfo().Features.NativeMultiDraw;

    bool RebuildDrawablePassData = false;

    if (m_DebugView != DebugView)
    {
        m_DebugView             = DebugView;
        RebuildDrawablePassData = true;
    }

    if (m_EnableIBL != EnableIBL)
    {
        m_EnableIBL             = EnableIBL;
        RebuildDrawablePassData = true;
    }

    const bool UseReverseDepth = Targets.GetUseReverseDepth();
    if (m_RTVFormats != RTVFormats ||
        m_DSVFormat != DSVFormat ||
        m_UseReverseDepth != UseReverseDepth)
    {
        CreatePsoCaches(*pRenderer,
                        Renderer.GetBaseRenderFlags(),
                        absl::MakeConstSpan(RTVFormats).first(NumRenderTargets),
                        DSVFormat,
                        UseReverseDepth);
        m_RTVFormats            = RTVFormats;
        m_DSVFormat             = DSVFormat;
        m_UseReverseDepth       = UseReverseDepth;
        RebuildDrawablePassData = true;
    }

    if (!m_DefaultPipeline.PSOCache)
        return RADIENT_STATUS_OUT_OF_DATE;

    SyncDrawablePassData(Renderer, DrawableCache, RebuildDrawablePassData);
    return RADIENT_STATUS_OK;
}

RadientTesseraGeometryPass::ExecutionResult RadientTesseraGeometryPass::Execute(RadientTesseraGeometryRenderer&            Renderer,
                                                                                IRenderDevice*                             pDevice,
                                                                                IDeviceContext*                            pContext,
                                                                                IShaderResourceBinding*                    pFrameSRB,
                                                                                absl::Span<const PBR_Renderer::ALPHA_MODE> AlphaModes,
                                                                                const RadientTesseraDrawableCache&         DrawableCache,
                                                                                const RadientFrameRenderTargets&           Targets,
                                                                                RadientTesseraFrameHistory&                FrameHistory,
                                                                                const DrawableFilter*                      pFilter)
{
    if (pDevice == nullptr || pContext == nullptr)
        return ExecutionResult::OK;

    PBR_Renderer* const pRenderer = Renderer.GetRenderer();
    if (pRenderer == nullptr)
        return ExecutionResult::OK;

    if (!m_DefaultPipeline.PSOCache)
    {
        const RADIENT_STATUS PrepareStatus = Prepare(Renderer,
                                                     pDevice,
                                                     pContext,
                                                     DrawableCache,
                                                     Targets,
                                                     m_DebugView,
                                                     m_EnableIBL);
        if (PrepareStatus != RADIENT_STATUS_OK)
            return {PrepareStatus, RADIENT_STATUS_OK};
    }

    bool HasBatches = false;
    for (const PBR_Renderer::ALPHA_MODE AlphaMode : AlphaModes)
    {
        if (AlphaMode >= PBR_Renderer::ALPHA_MODE_NUM_MODES)
        {
            UNEXPECTED("Invalid material alpha mode");
            return {RADIENT_STATUS_INVALID_ARGUMENT, RADIENT_STATUS_OK};
        }
        HasBatches = HasBatches || !m_DrawableBatches[AlphaMode].empty();
    }
    if (!HasBatches)
        return ExecutionResult::OK;

    const bool           IsOITLayers = m_PassType == PBR_Renderer::RenderPassType::OITLayers;
    const RADIENT_STATUS BindStatus  = IsOITLayers ? Targets.BindOITLayers(pContext) : Targets.BindGBuffer(pContext);
    if (BindStatus != RADIENT_STATUS_OK)
        return {BindStatus, RADIENT_STATUS_OK};

    VERIFY(pFrameSRB != nullptr, "Radient frame SRB is not initialized");
    if (pFrameSRB == nullptr)
        return {RADIENT_STATUS_INVALID_OPERATION, RADIENT_STATUS_OK};

    IBuffer* const pPrimitiveAttribsCB = pRenderer->GetPBRPrimitiveAttribsCB();
    if (pPrimitiveAttribsCB == nullptr)
        return {RADIENT_STATUS_INVALID_OPERATION, RADIENT_STATUS_OK};

    const BufferDesc& PrimitiveAttribsBufferDesc = pPrimitiveAttribsCB->GetDesc();
    if (PrimitiveAttribsBufferDesc.Usage != USAGE_DYNAMIC)
    {
        UNEXPECTED("Radient primitive attributes buffer must use USAGE_DYNAMIC");
        return {RADIENT_STATUS_INVALID_OPERATION, RADIENT_STATUS_OK};
    }

    const PBR_Renderer::CreateInfo& Settings = pRenderer->GetSettings();

    const Uint32 PrimitiveArraySize      = std::max(Settings.PrimitiveArraySize, 1u);
    const Uint32 PrimitiveAttribsMaxSize = pRenderer->GetPBRPrimitiveAttribsSize(PBR_Renderer::PSO_FLAG_ALL);
    const Uint64 PrimitiveAttribsRange   = Uint64{PrimitiveAttribsMaxSize} * PrimitiveArraySize;
    if (PrimitiveAttribsMaxSize == 0 || PrimitiveAttribsBufferDesc.Size < PrimitiveAttribsRange)
    {
        UNEXPECTED("Radient primitive attributes buffer is too small");
        return {RADIENT_STATUS_INVALID_OPERATION, RADIENT_STATUS_OK};
    }

    const Uint32 PrimitiveAttribsBufferSize    = static_cast<Uint32>(PrimitiveAttribsBufferDesc.Size);
    const Uint32 ConstantBufferOffsetAlignment = pDevice->GetAdapterInfo().Buffer.ConstantBufferOffsetAlignment;

    m_PendingDraws.clear();
    m_MultiDrawItems.clear();
    m_MultiDrawIndexedItems.clear();

    void*  pMappedPrimitiveData = nullptr;
    Uint32 AttribsBufferOffset  = 0;

    // D3D vertex IDs omit draw offsets: indexed IDs are raw index values,
    // and nonindexed IDs start at zero. Other backends include the draw's
    // base vertex or starting vertex, respectively.
    const bool      ShaderVertexIDIncludesDrawOffset = !pDevice->GetDeviceInfo().IsD3DDevice();
    const bool      UsePreviousDeformationData       = FrameHistory.HasCameraHistory();
    DrawState       State{pFrameSRB, IsOITLayers ? Targets.GetRWOITLayersSRB() : nullptr};
    ExecutionResult Result = ExecutionResult::OK;

    auto RenderPendingDraws = [&]() -> RADIENT_STATUS {
        if (pMappedPrimitiveData != nullptr)
        {
            pContext->UnmapBuffer(pPrimitiveAttribsCB, MAP_WRITE);
            pMappedPrimitiveData = nullptr;
        }

        const RADIENT_STATUS Status = this->RenderPendingDraws(pContext, State);
        m_PendingDraws.clear();
        m_MultiDrawItems.clear();
        m_MultiDrawIndexedItems.clear();
        AttribsBufferOffset = 0;
        return Status;
    };

    RadientMatrix4x4 PreviousTransform;
    for (const PBR_Renderer::ALPHA_MODE AlphaMode : AlphaModes)
    {
        for (const OrderedDrawableBatchMap::value_type& BatchEntry : m_DrawableBatches[AlphaMode])
        {
            const DrawableBatch& Batch = BatchEntry.second;
            VERIFY(Batch.pPSO != nullptr && Batch.pVertexPool != nullptr,
                   "Drawable batch contains invalid shared render state");
            if (Batch.pPSO == nullptr || Batch.pVertexPool == nullptr)
                continue;

            // A binding can fail while refreshing an already-published batch.
            // Do not use its retained SRB after a terminal texture failure.
            if (RADIENT_FAILED(Batch.MaterialSRB.GetPreparationStatus()))
                continue;

            // Pipeline and SRB readiness are shared by the whole batch, so each
            // potentially expensive query is made once instead of once per drawable.
            RADIENT_STATUS BatchStatus = GetPipelineStatus(Batch.pPSO);
            if (BatchStatus == RADIENT_STATUS_OK && Batch.MaterialSRB.GetSRB() == nullptr)
                BatchStatus = RADIENT_STATUS_PENDING;

            if (BatchStatus != RADIENT_STATUS_OK && pFilter == nullptr)
            {
                Result.DrawStatus = CombineDependencyStatus(Result.DrawStatus, BatchStatus);
                continue;
            }

            RadientMatrix4x4 SkinnedNodeTransform;

            Uint32 MultiDrawCount = 0;
            for (const DrawableBatchItem& Drawable : Batch.Drawables)
            {
                if (Drawable.pWorldMatrix == nullptr ||
                    Drawable.pEffectiveVisible == nullptr ||
                    !*Drawable.pEffectiveVisible ||
                    Drawable.ElementCount == 0)
                {
                    continue;
                }

                if (pFilter != nullptr)
                {
                    constexpr Uint32 BitsPerWord = std::numeric_limits<Uint64>::digits;
                    const Uint32     WordIndex   = Drawable.DrawableID / BitsPerWord;
                    const Uint64     Bit         = Uint64{1} << (Drawable.DrawableID % BitsPerWord);
                    const bool       IsMarked    = WordIndex < pFilter->Mask.size() && (pFilter->Mask[WordIndex] & Bit) != 0;
                    if (IsMarked != pFilter->IncludeMarked)
                        continue;

                    // A blocked batch matters once an eligible drawable matches.
                    // The rest of the batch shares the same status.
                    if (BatchStatus != RADIENT_STATUS_OK)
                    {
                        Result.DrawStatus = CombineDependencyStatus(Result.DrawStatus, BatchStatus);
                        break;
                    }
                }

                const RadientTesseraSkinAttachment* pSkinAttachment = nullptr;
                if ((Batch.PSOFlags & PBR_Renderer::PSO_FLAG_USE_JOINTS) != 0)
                {
                    pSkinAttachment                 = Drawable.pSkinAttachment;
                    const RADIENT_STATUS SkinStatus = pSkinAttachment != nullptr ?
                        pSkinAttachment->SkinData.GetPreparationStatus() :
                        RADIENT_STATUS_INVALID_OPERATION;
                    if (SkinStatus != RADIENT_STATUS_OK)
                    {
                        Result.DrawStatus = CombineDependencyStatus(Result.DrawStatus, SkinStatus);
                        continue;
                    }
                }

                const RadientTesseraMorphAttachment* pMorphAttachment = nullptr;
                if ((Batch.PSOFlags & PBR_Renderer::PSO_FLAG_USE_MORPH_TARGETS) != 0)
                {
                    pMorphAttachment                 = Drawable.pMorphAttachment;
                    const RADIENT_STATUS MorphStatus = pMorphAttachment != nullptr ?
                        pMorphAttachment->MorphData.GetPreparationStatus() :
                        RADIENT_STATUS_INVALID_OPERATION;
                    if (MorphStatus != RADIENT_STATUS_OK)
                    {
                        Result.DrawStatus = CombineDependencyStatus(Result.DrawStatus, MorphStatus);
                        if (MorphStatus == RADIENT_STATUS_PENDING)
                        {
                            // A drawable may become ready between views, after this
                            // frame's deformation preparation. Wait for its morph
                            // palette instead of briefly rendering it undeformed.
                            continue;
                        }

                        // Morph failure does not prevent the undeformed primitive
                        // or unrelated drawables from being rendered.
                        pMorphAttachment = nullptr;
                    }
                }

                if (MultiDrawCount == PrimitiveArraySize)
                    MultiDrawCount = 0;

                if (MultiDrawCount == 0)
                {
                    AttribsBufferOffset = AlignUp(AttribsBufferOffset, ConstantBufferOffsetAlignment);
                    if (Uint64{AttribsBufferOffset} + PrimitiveAttribsRange > PrimitiveAttribsBufferSize)
                    {
                        Result.PassStatus = CombineDependencyStatus(Result.PassStatus, RenderPendingDraws());
                    }
                }

                const Uint32 PrimitiveAttribsOffset = AttribsBufferOffset;

                if (pMappedPrimitiveData == nullptr)
                {
                    pContext->MapBuffer(pPrimitiveAttribsCB, MAP_WRITE, MAP_FLAG_DISCARD, pMappedPrimitiveData);
                    if (pMappedPrimitiveData == nullptr)
                    {
                        UNEXPECTED("Unable to map PBR primitive attributes buffer");
                        return {RADIENT_STATUS_FAILED, Result.DrawStatus};
                    }
                }

                const RadientMatrix4x4* pNodeTransform = Drawable.pWorldMatrix;
                if (pSkinAttachment != nullptr && pSkinAttachment->SkeletonToMeshTransform)
                {
                    SkinnedNodeTransform = RadientMath::MultiplyMatrices(*pSkinAttachment->SkeletonToMeshTransform, *Drawable.pWorldMatrix);
                    pNodeTransform       = &SkinnedNodeTransform;
                }

                void* const  pPrimitiveAttribs = static_cast<Uint8*>(pMappedPrimitiveData) + PrimitiveAttribsOffset;
                const float4 CustomData{};

                GLTF_PBR_Renderer::PBRPrimitiveShaderAttribsData AttribsData;
                AttribsData.PSOFlags       = Batch.PSOFlags;
                AttribsData.NodeMatrix     = reinterpret_cast<const float4x4*>(pNodeTransform);
                AttribsData.CustomData     = &CustomData;
                AttribsData.CustomDataSize = sizeof(CustomData);
                // Only the main pass advances history, even when its current PSO omits motion vectors.
                if (!IsOITLayers)
                {
                    PreviousTransform          = FrameHistory.UpdateDrawableTransform(Drawable.DrawableID, Drawable.Generation, *pNodeTransform);
                    AttribsData.PrevNodeMatrix = reinterpret_cast<const float4x4*>(&PreviousTransform);
                }
                if (pSkinAttachment != nullptr)
                {
                    const RadientTesseraSkinData& SkinData = pSkinAttachment->SkinData;
                    AttribsData.JointCount                 = SkinData.GetJointCount();
                    AttribsData.FirstJoint                 = SkinData.GetFirstJoint();
                    AttribsData.PrevFirstJoint             = UsePreviousDeformationData ?
                        SkinData.GetPreviousFirstJoint() :
                        SkinData.GetFirstJoint();
                }
                if (pMorphAttachment != nullptr)
                {
                    const RadientTesseraMorphData& MorphData     = pMorphAttachment->MorphData;
                    const Uint32                   GeometryIndex = pMorphAttachment->GeometryIndex;
                    AttribsData.MorphTargetVertexOffset          = ShaderVertexIDIncludesDrawOffset ? Drawable.BaseVertex : 0;
                    if (!ShaderVertexIDIncludesDrawOffset && !Batch.IsIndexed)
                    {
                        // D3D nonindexed IDs start at zero, so add FirstElement to
                        // address geometry-local deltas. The shader subtracts this
                        // unsigned offset: BaseVertex - FirstLocation is -FirstElement.
                        AttribsData.MorphTargetVertexOffset = Drawable.BaseVertex - Drawable.FirstLocation;
                    }
                    AttribsData.ActiveMorphTargetCount     = MorphData.GetActiveTargetCount(false);
                    AttribsData.pActiveMorphTargets        = MorphData.GetShaderAttribs(GeometryIndex, false);
                    AttribsData.PrevActiveMorphTargetCount = MorphData.GetActiveTargetCount(UsePreviousDeformationData);
                    AttribsData.pPrevActiveMorphTargets    = MorphData.GetShaderAttribs(GeometryIndex, UsePreviousDeformationData);
                }

                void* const pPrimitiveAttribsEnd =
                    GLTF_PBR_Renderer::WritePBRPrimitiveShaderAttribs(
                        pPrimitiveAttribs,
                        AttribsData,
                        !Settings.PackMatrixRowMajor,
                        Settings.UseSkinPreTransform,
                        Settings.VertexPosPackMode,
                        Settings.MaxActiveMorphTargetCount);
                const Uint32 PrimitiveAttribsSize =
                    static_cast<Uint32>(static_cast<Uint8*>(pPrimitiveAttribsEnd) - static_cast<Uint8*>(pPrimitiveAttribs));
                if (PrimitiveAttribsSize != Batch.PrimitiveAttribsSize || PrimitiveAttribsSize > PrimitiveAttribsMaxSize)
                {
                    pContext->UnmapBuffer(pPrimitiveAttribsCB, MAP_WRITE);
                    pMappedPrimitiveData = nullptr;
                    UNEXPECTED("PBR primitive attributes size is inconsistent with the bound buffer range");
                    return {RADIENT_STATUS_INVALID_OPERATION, Result.DrawStatus};
                }

                Uint32 FirstDrawItem = 0;
                if (Batch.IsIndexed)
                {
                    FirstDrawItem = static_cast<Uint32>(m_MultiDrawIndexedItems.size());
                    m_MultiDrawIndexedItems.push_back({
                        Drawable.ElementCount,
                        Drawable.FirstLocation,
                        Drawable.BaseVertex,
                    });
                }
                else
                {
                    FirstDrawItem = static_cast<Uint32>(m_MultiDrawItems.size());
                    m_MultiDrawItems.push_back({
                        Drawable.ElementCount,
                        Drawable.FirstLocation,
                    });
                }

                if (MultiDrawCount == 0)
                {
                    m_PendingDraws.push_back({&Batch, FirstDrawItem, PrimitiveAttribsOffset, 1});
                }
                else
                {
                    PendingDraw& Pending = m_PendingDraws.back();
                    VERIFY(Pending.pBatch == &Batch && Pending.FirstDrawItem + Pending.DrawCount == FirstDrawItem,
                           "Pending multi-draw batch is not contiguous");
                    ++Pending.DrawCount;
                }

                AttribsBufferOffset = PrimitiveAttribsOffset + Batch.PrimitiveAttribsSize;
                ++MultiDrawCount;
            }
        }
    }

    Result.PassStatus = CombineDependencyStatus(Result.PassStatus, RenderPendingDraws());
    return Result;
}

RADIENT_STATUS RadientTesseraGeometryPass::RenderPendingDraws(IDeviceContext* pContext,
                                                              DrawState&      State)
{
    VERIFY(m_NativeMultiDrawSupported != DEVICE_FEATURE_STATE_OPTIONAL,
           "Native multi-draw support has not been initialized");
    const bool NativeMultiDrawSupported = m_NativeMultiDrawSupported == DEVICE_FEATURE_STATE_ENABLED;

    for (const PendingDraw& Pending : m_PendingDraws)
    {
        VERIFY(Pending.pBatch != nullptr, "Pending draw references a null batch");
        if (Pending.pBatch == nullptr)
            return RADIENT_STATUS_INVALID_OPERATION;

        const DrawableBatch& Batch = *Pending.pBatch;

        if (State.pVertexPool != Batch.pVertexPool || State.VertexBufferMask != Batch.VertexBufferMask)
        {
            State.pVertexPool      = Batch.pVertexPool;
            State.VertexBufferMask = Batch.VertexBufferMask;
            VERIFY(State.pVertexPool != nullptr, "Pending batch references null vertex pool");
            if (State.pVertexPool != nullptr)
                BindVertexPool(*State.pVertexPool, State.VertexBufferMask, pContext);
        }

        if (Batch.IsIndexed && State.pIndexAllocator != Batch.pIndexAllocator)
        {
            // The index buffer cache starts empty for each Execute(). Resolve the current
            // buffer here so growth does not require rebuilding cached batches.
            IBuffer* const pIndexBuffer = Batch.pIndexAllocator->GetBuffer();
            if (pIndexBuffer == nullptr)
                return RADIENT_STATUS_OUT_OF_DATE;

            pContext->SetIndexBuffer(pIndexBuffer, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
            State.pIndexAllocator = Batch.pIndexAllocator;
        }

        if (State.pPSO != Batch.pPSO)
        {
            State.pPSO = Batch.pPSO;

            if (State.pPSO != nullptr)
                pContext->SetPipelineState(State.pPSO);
        }

        if (!State.PassSRBsCommitted)
        {
            pContext->CommitShaderResources(State.pFrameSRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
            if (State.pRWOITLayersSRB != nullptr)
            {
                pContext->CommitShaderResources(State.pRWOITLayersSRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
            }
            State.PassSRBsCommitted = true;
        }

        bool MaterialSRBChanged = false;
        if (State.MaterialId != Batch.MaterialId)
        {
            State.MaterialId = Batch.MaterialId;

            IShaderResourceBinding* const pMaterialSRB = Batch.MaterialSRB.GetSRB();
            MaterialSRBChanged                         = State.pMaterialSRB != pMaterialSRB;
            if (MaterialSRBChanged)
            {
                State.pMaterialSRB          = pMaterialSRB;
                State.pPrimitiveAttribsVar  = Batch.MaterialSRB.GetPrimitiveAttribsVariable();
                State.pMaterialAttribsVar   = Batch.MaterialSRB.GetMaterialAttribsVariable();
                State.MaterialAttribsOffset = ~Uint32{0};
            }
        }

        if (State.pPrimitiveAttribsVar == nullptr || State.pMaterialAttribsVar == nullptr)
        {
            UNEXPECTED("Material SRB does not contain the PBR attribute buffer variables");
            return RADIENT_STATUS_INVALID_OPERATION;
        }

        // One dynamic offset selects the contiguous primitive array consumed by
        // the entire multi-draw batch.
        State.pPrimitiveAttribsVar->SetBufferOffset(Pending.PrimitiveAttribsOffset);
        if (State.MaterialAttribsOffset != Batch.MaterialAttribsOffset)
        {
            State.pMaterialAttribsVar->SetBufferOffset(Batch.MaterialAttribsOffset);
            State.MaterialAttribsOffset = Batch.MaterialAttribsOffset;
        }
        if (MaterialSRBChanged)
            pContext->CommitShaderResources(State.pMaterialSRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

        VERIFY(Pending.DrawCount > 0, "Pending multi-draw batch is empty");
        if (Batch.IsIndexed)
        {
            VERIFY(Uint64{Pending.FirstDrawItem} + Pending.DrawCount <= m_MultiDrawIndexedItems.size(),
                   "Pending indexed multi-draw batch is invalid");
            const MultiDrawIndexedItem* const pDrawItems = m_MultiDrawIndexedItems.data() + Pending.FirstDrawItem;

            if (Pending.DrawCount > 1 && NativeMultiDrawSupported)
            {
                pContext->MultiDrawIndexed({Pending.DrawCount,
                                            pDrawItems,
                                            Batch.IndexType,
                                            DRAW_FLAG_VERIFY_ALL});
            }
            else
            {
                for (Uint32 DrawIndex = 0; DrawIndex < Pending.DrawCount; ++DrawIndex)
                {
                    const MultiDrawIndexedItem& DrawItem = pDrawItems[DrawIndex];
                    DrawIndexedAttribs          DrawAttrs{DrawItem.NumIndices, Batch.IndexType, DRAW_FLAG_VERIFY_ALL};
                    if (DrawIndex > 0)
                        DrawAttrs.Flags |= DRAW_FLAG_DYNAMIC_RESOURCE_BUFFERS_INTACT;
                    DrawAttrs.FirstIndexLocation    = DrawItem.FirstIndexLocation;
                    DrawAttrs.BaseVertex            = DrawItem.BaseVertex;
                    DrawAttrs.FirstInstanceLocation = DrawIndex;
                    pContext->DrawIndexed(DrawAttrs);
                }
            }
        }
        else
        {
            VERIFY(Uint64{Pending.FirstDrawItem} + Pending.DrawCount <= m_MultiDrawItems.size(),
                   "Pending multi-draw batch is invalid");
            const MultiDrawItem* const pDrawItems = m_MultiDrawItems.data() + Pending.FirstDrawItem;

            if (Pending.DrawCount > 1 && NativeMultiDrawSupported)
            {
                pContext->MultiDraw({Pending.DrawCount,
                                     pDrawItems,
                                     DRAW_FLAG_VERIFY_ALL});
            }
            else
            {
                for (Uint32 DrawIndex = 0; DrawIndex < Pending.DrawCount; ++DrawIndex)
                {
                    const MultiDrawItem& DrawItem = pDrawItems[DrawIndex];
                    DrawAttribs          DrawAttrs{DrawItem.NumVertices, DRAW_FLAG_VERIFY_ALL};
                    if (DrawIndex > 0)
                        DrawAttrs.Flags |= DRAW_FLAG_DYNAMIC_RESOURCE_BUFFERS_INTACT;
                    DrawAttrs.StartVertexLocation   = DrawItem.StartVertexLocation;
                    DrawAttrs.FirstInstanceLocation = DrawIndex;
                    pContext->Draw(DrawAttrs);
                }
            }
        }
    }

    return RADIENT_STATUS_OK;
}

bool RadientTesseraGeometryPass::DrawableBatchKeyLess::operator()(const DrawableBatchKey& Lhs,
                                                                  const DrawableBatchKey& Rhs) const noexcept
{
    if (Lhs.PSOId != Rhs.PSOId)
        return Lhs.PSOId < Rhs.PSOId;

    if (Lhs.MaterialId != Rhs.MaterialId)
        return Lhs.MaterialId < Rhs.MaterialId;

    if (Lhs.VertexPoolId != Rhs.VertexPoolId)
        return Lhs.VertexPoolId < Rhs.VertexPoolId;

    // Allocator identity stays stable when its backing GPU buffer grows.
    // Different allocators must never share an indexed multi-draw batch.
    if (Lhs.pIndexAllocator != Rhs.pIndexAllocator)
        return std::less<IBufferSuballocator*>{}(Lhs.pIndexAllocator, Rhs.pIndexAllocator);

    if (Lhs.VertexBufferMask != Rhs.VertexBufferMask)
        return Lhs.VertexBufferMask < Rhs.VertexBufferMask;

    if (Lhs.IndexType != Rhs.IndexType)
        return Lhs.IndexType < Rhs.IndexType;

    return Lhs.IsIndexed < Rhs.IsIndexed;
}

bool RadientTesseraGeometryPass::ShouldBuildBatchesForAlphaMode(PBR_Renderer::ALPHA_MODE AlphaMode) const noexcept
{
    // The main pass batches all alpha modes. Only blended drawables contribute to OIT layers.
    // Full rebuilds can skip entire draw lists, while incremental updates check each changed material.
    return m_PassType == PBR_Renderer::RenderPassType::Main || AlphaMode == PBR_Renderer::ALPHA_MODE_BLEND;
}

void RadientTesseraGeometryPass::SyncDrawablePassData(RadientTesseraGeometryRenderer&    Renderer,
                                                      const RadientTesseraDrawableCache& DrawableCache,
                                                      bool                               RebuildAll)
{
    if (!RebuildAll && DrawableCache.GetDrawableChanges().empty())
        return;

    // When the last blended drawable disappears, discard the entire OIT cache
    // instead of processing individual changes and retaining the hash table.
    const size_t BlendCount = DrawableCache.GetDrawList(PBR_Renderer::ALPHA_MODE_BLEND).GetItemCount();
    if (m_PassType == PBR_Renderer::RenderPassType::OITLayers && BlendCount == 0)
    {
        ResetDrawablePassData(0);
        return;
    }

    if (RebuildAll)
    {
        ResetDrawablePassData(BlendCount);
        const std::array<PBR_Renderer::ALPHA_MODE, 3> AlphaModes =
            {
                PBR_Renderer::ALPHA_MODE_OPAQUE,
                PBR_Renderer::ALPHA_MODE_MASK,
                PBR_Renderer::ALPHA_MODE_BLEND,
            };

        for (const PBR_Renderer::ALPHA_MODE AlphaMode : AlphaModes)
        {
            if (!ShouldBuildBatchesForAlphaMode(AlphaMode))
            {
                continue;
            }

            for (const RadientDrawItem& DrawItem : DrawableCache.GetDrawList(AlphaMode).GetItems())
            {
                if (const RadientDrawableSlot* pDrawable = DrawableCache.GetDrawableSlot(DrawItem.DrawableID))
                {
                    AddDrawablePassData(Renderer, *pDrawable, DrawItem.DrawableID);
                }
            }
        }
        return;
    }

    for (const RadientDrawableChange& Change : DrawableCache.GetDrawableChanges())
    {
        // An updated drawable may no longer belong to this pass.
        InvalidateDrawablePassData(Change.DrawableID);
        if (Change.Type == RadientDrawableChangeType::Removed)
        {
            continue;
        }

        if (const RadientDrawableSlot* pDrawable = DrawableCache.GetDrawableSlot(Change.DrawableID))
        {
            AddDrawablePassData(Renderer, *pDrawable, Change.DrawableID);
        }
    }

    // Updates remove and reinsert drawables. Only compact after all changes have been applied.
    if (m_DrawableStorage == DrawableStorage::Sparse)
    {
        constexpr size_t MinCapacityToCompact = 1024;
        constexpr size_t CapacityToSizeRatio  = 8;
        const size_t     Capacity             = m_SparseDrawablePassData.capacity();
        if (Capacity >= MinCapacityToCompact && m_SparseDrawablePassData.size() <= (Capacity - 1) / CapacityToSizeRatio)
        {
            m_SparseDrawablePassData.rehash(0);
        }
    }
}

void RadientTesseraGeometryPass::AddDrawablePassData(RadientTesseraGeometryRenderer& Renderer,
                                                     const RadientDrawableSlot&      Drawable,
                                                     RadientDrawableID               DrawableID)
{
    if (DrawableID == InvalidRadientDrawableID)
        return;

    PBR_Renderer* const pRenderer = Renderer.GetRenderer();
    if (pRenderer == nullptr || !Drawable.MaterialData)
        return;

    const RadientTesseraMaterialData&   TesseraMaterialData = *Drawable.MaterialData;
    const RADIENT_MATERIAL_SURFACE_MODE SurfaceMode         = TesseraMaterialData.GetSurfaceMode();
    if (SurfaceMode >= RADIENT_MATERIAL_SURFACE_MODE_COUNT)
    {
        UNEXPECTED("Material has an invalid surface mode");
        return;
    }
    const PBR_Renderer::ALPHA_MODE AlphaMode = ToPBRAlphaMode(SurfaceMode);
    if (!ShouldBuildBatchesForAlphaMode(AlphaMode))
        return;

    PBR_Renderer::PSO_FLAGS       PSOFlags        = Drawable.VertexAttribFlags | TesseraMaterialData.GetMaterialPSOFlags();
    RadientTesseraSkinAttachment* pSkinAttachment = nullptr;
    if ((PSOFlags & PBR_Renderer::PSO_FLAG_USE_JOINTS) != 0)
    {
        pSkinAttachment = Drawable.pSkinAttachment;
        if (pSkinAttachment == nullptr)
        {
            // A mesh containing joint attributes may also be instantiated by
            // an unskinned node. Render that instance in its authored pose.
            PSOFlags &= ~PBR_Renderer::PSO_FLAG_USE_JOINTS;
        }
    }
    else if (Drawable.pSkinAttachment != nullptr)
    {
        UNEXPECTED("A skinned drawable does not contain joint and weight vertex attributes");
    }

    RadientTesseraMorphAttachment* pMorphAttachment = nullptr;
    if (Drawable.pMorphAttachment != nullptr)
    {
        pMorphAttachment = Drawable.pMorphAttachment;
        PSOFlags |= PBR_Renderer::PSO_FLAG_USE_MORPH_TARGETS;
    }

    // Keep the material in the blend draw list, but select the full G-buffer
    // outputs and an opaque PSO when the debug view bypasses OIT.
    PBR_Renderer::ALPHA_MODE PSOAlphaMode = AlphaMode;
    if (AlphaMode == PBR_Renderer::ALPHA_MODE_BLEND &&
        ShouldBypassOIT(m_DebugView) &&
        pRenderer->GetSettings().OITLayerCount > 0)
    {
        PSOAlphaMode = PBR_Renderer::ALPHA_MODE_OPAQUE;
    }
    const PipelineConfig& Pipeline = PSOAlphaMode == PBR_Renderer::ALPHA_MODE_BLEND ? m_BlendPipeline : m_DefaultPipeline;
    PSOFlags |=
        PBR_Renderer::PSO_FLAG_USE_TEXTURE_ATLAS |
        PBR_Renderer::PSO_FLAG_ENABLE_TEXCOORD_TRANSFORM |
        PBR_Renderer::PSO_FLAG_CONVERT_OUTPUT_TO_SRGB |
        PBR_Renderer::PSO_FLAG_USE_LIGHTS;

    // The debug view visualizes motion vectors in the scene color output.
    constexpr PBR_Renderer::PSO_FLAGS MotionVectorOutput =
        RadientTesseraGeometryRenderer::GetOutputFlag(RadientFrameRenderTargets::GBUFFER_TARGET_MOTION_VECTOR);
    if ((Pipeline.OutputFlags & MotionVectorOutput) != 0 || m_DebugView == PBR_Renderer::DebugViewType::MotionVectors)
    {
        PSOFlags |= PBR_Renderer::PSO_FLAG_COMPUTE_MOTION_VECTORS;
    }
    if (m_EnableIBL)
        PSOFlags |= PBR_Renderer::PSO_FLAG_USE_IBL;
    PSOFlags &= m_RenderFlags;
    PSOFlags &= PBR_Renderer::GetEnabledPSOFlags(pRenderer->GetSettings());

    const RadientMaterialSRBLease&        MaterialSRB = TesseraMaterialData.GetMaterialSRB();
    const RadientTesseraBufferAllocation& MaterialBufferAllocation =
        TesseraMaterialData.GetMaterialBufferAllocation();
    if (!MaterialSRB || !MaterialBufferAllocation)
        return;
    const PBR_Renderer::StaticShaderTextureIdsArrayType& ShaderTextureIds =
        TesseraMaterialData.GetShaderTextureIds();

    const PBR_Renderer::PSOKey PsoKey{
        m_PassType,
        PSOFlags | Pipeline.OutputFlags,
        PSOAlphaMode,
        TesseraMaterialData.IsDoubleSided() ? CULL_MODE_NONE : CULL_MODE_BACK,
        m_DebugView,
        PBR_Renderer::LoadingAnimationMode::None,
        0,
        &ShaderTextureIds,
    };
    if (m_PassType == PBR_Renderer::RenderPassType::OITLayers)
    {
        // Layer collection strips flags that affect primitive packing.
        PSOFlags = PsoKey.GetFlags();
    }

    PBR_Renderer::PsoCacheAccessor::GET_FLAGS GetFlags =
        PBR_Renderer::PsoCacheAccessor::GET_FLAG_CREATE_IF_NULL;
    if (m_EnableAsyncPipelineCompilation)
    {
        GetFlags |= PBR_Renderer::PsoCacheAccessor::GET_FLAG_ASYNC_COMPILE;
    }

    IPipelineState* const pPSO = Pipeline.PSOCache.Get(PsoKey, GetFlags);
    if (pPSO == nullptr || Drawable.pVertexPool == nullptr ||
        (Drawable.IsIndexed && Drawable.pIndexAllocator == nullptr))
    {
        UNEXPECTED("Unable to create drawable pass ordering data");
        return;
    }

    const DrawableBatchKey BatchKey = {
        pPSO->GetUniqueID(),
        TesseraMaterialData.GetUniqueID(),
        Drawable.pVertexPool->GetUniqueID(),
        Drawable.pIndexAllocator,
        Drawable.VertexBufferMask,
        Drawable.IndexType,
        Drawable.IsIndexed,
    };

    OrderedDrawableBatchMap& Batches      = m_DrawableBatches[AlphaMode];
    auto                     InsertResult = Batches.emplace(BatchKey, DrawableBatch{});
    DrawableBatch&           Batch        = InsertResult.first->second;
    if (InsertResult.second)
    {
        Batch.pPSO                  = pPSO;
        Batch.PSOFlags              = PSOFlags;
        Batch.PrimitiveAttribsSize  = pRenderer->GetPBRPrimitiveAttribsSize(PSOFlags);
        Batch.MaterialId            = BatchKey.MaterialId;
        Batch.pVertexPool           = Drawable.pVertexPool;
        Batch.pIndexAllocator       = Drawable.pIndexAllocator;
        Batch.VertexBufferMask      = Drawable.VertexBufferMask;
        Batch.MaterialAttribsOffset = MaterialBufferAllocation.GetOffset();
        Batch.IndexType             = Drawable.IndexType;
        Batch.IsIndexed             = Drawable.IsIndexed;
        Batch.MaterialSRB           = MaterialSRB;
    }
    else
    {
        VERIFY(Batch.pPSO == pPSO &&
                   Batch.PSOFlags == PSOFlags &&
                   Batch.MaterialId == BatchKey.MaterialId &&
                   Batch.pVertexPool == Drawable.pVertexPool &&
                   Batch.pIndexAllocator == Drawable.pIndexAllocator &&
                   Batch.VertexBufferMask == Drawable.VertexBufferMask &&
                   Batch.MaterialAttribsOffset == MaterialBufferAllocation.GetOffset() &&
                   Batch.IndexType == Drawable.IndexType &&
                   Batch.IsIndexed == Drawable.IsIndexed,
               "Drawable batch key refers to inconsistent shared render state");
    }

    VERIFY(Batch.Drawables.size() < (std::numeric_limits<Uint32>::max)(),
           "Drawable batch contains too many items");

    StoreDrawablePassData(DrawableID, {AlphaMode, BatchKey, static_cast<Uint32>(Batch.Drawables.size())});

    Batch.Drawables.push_back({
        Drawable.pWorldMatrix,
        Drawable.pEffectiveVisible,
        pSkinAttachment,
        pMorphAttachment,
        DrawableID,
        Drawable.Generation,
        Drawable.ElementCount,
        Drawable.IsIndexed ?
            Drawable.FirstIndexLocation + Drawable.FirstElement :
            Drawable.BaseVertex + Drawable.FirstElement,
        Drawable.BaseVertex,
    });
}

void RadientTesseraGeometryPass::ResetDrawablePassData(size_t SparseReserveCount)
{
    for (OrderedDrawableBatchMap& Batches : m_DrawableBatches)
    {
        Batches.clear();
    }

    if (m_DrawableStorage == DrawableStorage::Dense)
    {
        m_DenseDrawablePassData.clear();
        return;
    }

    m_SparseDrawablePassData.clear();
    if (SparseReserveCount == 0)
    {
        m_SparseDrawablePassData.rehash(0);
    }
    else
    {
        m_SparseDrawablePassData.reserve(SparseReserveCount);
    }
}

void RadientTesseraGeometryPass::StoreDrawablePassData(RadientDrawableID DrawableID, const DrawablePassData& PassData)
{
    if (m_DrawableStorage == DrawableStorage::Sparse)
    {
        m_SparseDrawablePassData.emplace(DrawableID, PassData);
        return;
    }

    if (DrawableID >= m_DenseDrawablePassData.size())
    {
        m_DenseDrawablePassData.resize(static_cast<size_t>(DrawableID) + 1);
    }
    m_DenseDrawablePassData[DrawableID] = PassData;
}

void RadientTesseraGeometryPass::InvalidateDrawablePassData(RadientDrawableID DrawableID)
{
    if (m_DrawableStorage == DrawableStorage::Sparse)
    {
        const auto It = m_SparseDrawablePassData.find(DrawableID);
        if (It != m_SparseDrawablePassData.end())
        {
            RemoveDrawableFromBatch(DrawableID, It->second);
            m_SparseDrawablePassData.erase(It);
        }
    }
    else if (DrawableID < m_DenseDrawablePassData.size())
    {
        DrawablePassData& PassData = m_DenseDrawablePassData[DrawableID];
        if (PassData.BatchItemIndex != InvalidBatchItemIndex)
        {
            RemoveDrawableFromBatch(DrawableID, PassData);
            PassData = {};
        }
    }
}

void RadientTesseraGeometryPass::UpdateBatchItemIndex(RadientDrawableID DrawableID, Uint32 Index)
{
    if (m_DrawableStorage == DrawableStorage::Sparse)
    {
        const auto It = m_SparseDrawablePassData.find(DrawableID);
        VERIFY(It != m_SparseDrawablePassData.end(), "Moved drawable is missing");
        if (It != m_SparseDrawablePassData.end())
        {
            It->second.BatchItemIndex = Index;
        }
    }
    else
    {
        VERIFY(DrawableID < m_DenseDrawablePassData.size(), "Moved drawable has an invalid ID");
        if (DrawableID < m_DenseDrawablePassData.size())
        {
            m_DenseDrawablePassData[DrawableID].BatchItemIndex = Index;
        }
    }
}

void RadientTesseraGeometryPass::RemoveDrawableFromBatch(RadientDrawableID DrawableID, const DrawablePassData& PassData)
{
    VERIFY(PassData.AlphaMode < PBR_Renderer::ALPHA_MODE_NUM_MODES, "Drawable has an invalid alpha mode");
    if (PassData.AlphaMode >= PBR_Renderer::ALPHA_MODE_NUM_MODES)
        return;

    OrderedDrawableBatchMap& Batches = m_DrawableBatches[PassData.AlphaMode];
    const auto               It      = Batches.find(PassData.BatchKey);
    VERIFY(It != Batches.end(), "Drawable batch is missing");
    if (It == Batches.end())
        return;

    std::vector<DrawableBatchItem>& Drawables = It->second.Drawables;
    const Uint32                    Index     = PassData.BatchItemIndex;
    VERIFY(Index < Drawables.size() && Drawables[Index].DrawableID == DrawableID, "Drawable batch index is invalid");
    if (Index >= Drawables.size())
        return;

    if (Index != Drawables.size() - 1)
    {
        Drawables[Index] = std::move(Drawables.back());
        UpdateBatchItemIndex(Drawables[Index].DrawableID, Index);
    }
    Drawables.pop_back();

    if (Drawables.empty())
    {
        Batches.erase(It);
    }
}

void RadientTesseraGeometryPass::CreatePsoCaches(PBR_Renderer&                    Renderer,
                                                 PBR_Renderer::PSO_FLAGS          BaseRenderFlags,
                                                 absl::Span<const TEXTURE_FORMAT> RTVFormats,
                                                 TEXTURE_FORMAT                   DSVFormat,
                                                 bool                             UseReverseDepth)
{
    const bool           IsMainPass     = m_PassType == PBR_Renderer::RenderPassType::Main;
    const bool           IsVulkanDevice = Renderer.GetDevice()->GetDeviceInfo().IsVulkanDevice();
    GraphicsPipelineDesc GraphicsDesc;
    GraphicsDesc.NumRenderTargets = static_cast<Uint8>(RTVFormats.size());
    for (Uint32 TargetIndex = 0; TargetIndex < GraphicsDesc.NumRenderTargets; ++TargetIndex)
    {
        GraphicsDesc.RTVFormats[TargetIndex] = RTVFormats[TargetIndex];
    }
    GraphicsDesc.DSVFormat                    = DSVFormat;
    GraphicsDesc.DepthStencilDesc.DepthEnable = DSVFormat != TEX_FORMAT_UNKNOWN;
    GraphicsDesc.DepthStencilDesc.DepthFunc   = UseReverseDepth ? COMPARISON_FUNC_GREATER : COMPARISON_FUNC_LESS;

    GraphicsDesc.PrimitiveTopology                    = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    GraphicsDesc.RasterizerDesc.FrontCounterClockwise = true;

    // The fragment shader omits disabled outputs on every backend. Vulkan preserves the corresponding
    // attachments with full write masks. Using different masks on Vulkan would require independentBlend.
    if (IsMainPass && !IsVulkanDevice)
    {
        SetGBufferWriteMasks(GraphicsDesc, m_OutputFlags);
    }

    m_DefaultPipeline = {Renderer.GetPsoCacheAccessor(GraphicsDesc), m_OutputFlags};
    m_BlendPipeline   = m_DefaultPipeline;
    m_RenderFlags     = BaseRenderFlags;
    if (!IsMainPass)
        return;

    if (Renderer.GetSettings().OITLayerCount > 0)
    {
        m_BlendPipeline.OutputFlags &= RadientTesseraGeometryRenderer::OITOutputFlags;
        if (!IsVulkanDevice && m_BlendPipeline.OutputFlags != m_DefaultPipeline.OutputFlags)
        {
            GraphicsPipelineDesc BlendDesc = GraphicsDesc;
            SetGBufferWriteMasks(BlendDesc, m_BlendPipeline.OutputFlags);
            m_BlendPipeline.PSOCache = Renderer.GetPsoCacheAccessor(BlendDesc);
        }
    }

    GraphicsDesc.RasterizerDesc.FillMode = FILL_MODE_WIREFRAME;
    m_WireframePSOCache                  = Renderer.GetPsoCacheAccessor(GraphicsDesc);
    if (RequiresOutputSRGBConversion(RTVFormats[RadientFrameRenderTargets::GBUFFER_TARGET_SCENE_COLOR]))
    {
        m_RenderFlags |= PBR_Renderer::PSO_FLAG_CONVERT_OUTPUT_TO_SRGB;
    }
}

} // namespace Diligent
