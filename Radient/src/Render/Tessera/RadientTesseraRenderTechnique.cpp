/*
 *  Copyright 2026-2027 Diligent Graphics LLC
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

#include "Render/Tessera/RadientTesseraRenderTechnique.hpp"

#include "Assets/RadientAssetManagerImpl.hpp"
#include "Assets/RadientAssetStatus.hpp"
#include "Assets/RadientTextureAssetManager.hpp"
#include "Core/RadientViewImpl.hpp"
#include "Math/RadientMath.hpp"

#include "Cast.hpp"
#include "Errors.hpp"

namespace Diligent
{

namespace
{

const RadientMaterialDefaultTextures& GetDefaultMaterialTextures(RadientAssetManagerImpl* pAssetManager)
{
    if (pAssetManager == nullptr)
        LOG_ERROR_AND_THROW("Radient Tessera render technique asset manager must not be null");

    return pAssetManager->GetDefaultMaterialTextures();
}

IThreadPool* ValidateThreadPool(IThreadPool* pThreadPool)
{
    if (pThreadPool == nullptr)
        LOG_ERROR_AND_THROW("Radient Tessera render technique thread pool must not be null");

    return pThreadPool;
}

float ValidatePostFXTransitionDuration(float Duration)
{
    if (!RadientMath::IsFiniteNonNegative(Duration))
    {
        constexpr float DefaultDuration = 1.f;
        LOG_ERROR_MESSAGE("Radient post-FX transition duration must be finite and non-negative. Using the default value of ", DefaultDuration, " second.");
        return DefaultDuration;
    }

    return Duration;
}

bool GetTextureViewSamplingInfo(ITextureView*               pTextureView,
                                RadientTextureSamplingInfo& SamplingInfo) noexcept
{
    if (pTextureView == nullptr)
        return false;

    ITexture* const pTexture = pTextureView->GetTexture();
    if (pTexture == nullptr)
        return false;

    const TextureDesc& Desc        = pTexture->GetDesc();
    SamplingInfo.Width             = Desc.Width;
    SamplingInfo.Height            = Desc.Height;
    SamplingInfo.MipLevels         = Desc.MipLevels;
    SamplingInfo.CoversEntireSlice = true;
    return SamplingInfo.MipLevels != 0;
}

} // namespace

RadientTesseraRenderTechnique::RadientTesseraRenderTechnique(IThreadPool*               pThreadPool,
                                                             RadientAssetManagerImpl*   pAssetManager,
                                                             const RadientRendererDesc& Desc) :
    m_pThreadPool{ValidateThreadPool(pThreadPool)},
    m_pAssetManager{pAssetManager},
    m_GeometryRenderer{Desc.MaterialTextureSlotCount,
                       GetDefaultMaterialTextures(pAssetManager),
                       Desc.MultiDrawBatchSize,
                       Desc.MaxActiveMorphTargetCount,
                       Desc.OITLayerCount},
    m_EnableAsyncPipelineCompilation{Desc.EnableAsyncPipelineCompilation == True},
    m_PostFXTransitionDuration{ValidatePostFXTransitionDuration(Desc.PostFXTransitionDuration)}
{}

RADIENT_STATUS RadientTesseraRenderTechnique::BeginFrame(const RadientFrameContext& Context)
{
    VERIFY_EXPR(Context.RenderFrameID != InvalidRadientFrameID);

    for (auto It = m_SceneRenderStates.begin(); It != m_SceneRenderStates.end();)
    {
        if ((*It)->WeakScene.Lock() == nullptr)
        {
            It = m_SceneRenderStates.erase(It);
            continue;
        }

        ++It;
    }

    for (auto It = m_ViewRenderStates.begin(); It != m_ViewRenderStates.end();)
    {
        if ((*It)->WeakView.Lock() == nullptr)
        {
            It = m_ViewRenderStates.erase(It);
            continue;
        }

        ++It;
    }

    return m_GeometryRenderer.BeginFrame(Context.pDevice, Context.pStateCache, Context.pContext);
}

RADIENT_STATUS RadientTesseraRenderTechnique::SyncScene(const IRadientScene& Scene)
{
    SceneRenderState& SceneState = GetOrCreateSceneRenderState(Scene);

    const RadientTesseraMaterialResolveContext MaterialResolveContext{
        *m_pThreadPool,
        m_GeometryRenderer.GetMaterialCache(),
    };
    const RADIENT_STATUS Status = SceneState.DrawableCache.SyncScene(Scene, MaterialResolveContext);
    if (RADIENT_FAILED(Status))
        return Status;

    // Keep rendering ready content, but report that renderer-specific mesh or
    // material work is still in flight so explicit synchronization points can
    // wait without relying on a fixed number of warm-up frames.
    return SceneState.DrawableCache.HasPendingRenderables() ? RADIENT_STATUS_PENDING : Status;
}

RADIENT_STATUS RadientTesseraRenderTechnique::PrepareFrame(const RadientRenderContext& Context)
{
    RadientViewImpl* pView = ClassPtrCast<RadientViewImpl>(Context.Attribs.pView);
    if (pView == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    const RadientViewDesc& ViewDesc = pView->GetDesc();
    if (ViewDesc.pRenderTarget == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    ViewRenderState& ViewState = GetOrCreateViewRenderState(pView);

    if (ViewState.FrameTargets.GetTransmissionBackgroundSRV() != nullptr || ViewState.FrameTargets.GetOITResources())
    {
        // Release cached views before allocating replacement render targets.
        RadientExtent2D Size;
        ViewDesc.pRenderTarget->GetSize(Size);
        RadientPBRRenderer* const pRenderer = m_GeometryRenderer.GetRenderer();
        if (pRenderer != nullptr && Size != ViewState.FrameTargets.GetSize())
        {
            pRenderer->RemoveFrameSRBs(pView->GetIBLResources());
        }
    }

    RADIENT_STATUS FrameStatus = ViewState.FrameTargets.Prepare(Context.pDevice, *ViewDesc.pRenderTarget);
    if (RADIENT_FAILED(FrameStatus) || Context.pDevice == nullptr || Context.pContext == nullptr)
        return FrameStatus;

    SceneRenderState* const pSceneState = FindSceneRenderState(ViewDesc.pScene);
    if (pSceneState == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    if (pSceneState->DeformationPreparationFrameID != Context.RenderFrameID)
    {
        // Joint matrices follow the same backend-specific packing as
        // PBR_Renderer::WriteSkinningData(). The first view using this scene
        // establishes both deformation snapshots shared by later views this frame.
        const bool PackJointMatricesRowMajor = Context.pDevice->GetDeviceInfo().IsWebGPUDevice();
        pSceneState->SkinningPreparationStatus =
            pSceneState->DrawableCache.PrepareSkinningData(Context.RenderFrameID, PackJointMatricesRowMajor);
        pSceneState->MorphPreparationStatus =
            pSceneState->DrawableCache.PrepareMorphTargetData(Context.RenderFrameID);
        pSceneState->DeformationPreparationFrameID = Context.RenderFrameID;
    }

    // Deformation readiness is handled per drawable during geometry execution:
    // unavailable skins and pending morph data skip their drawables. Failed
    // morph preparation falls back to the undeformed mesh.
    const RADIENT_STATUS SkinningStatus = pSceneState->SkinningPreparationStatus;
    if (RADIENT_SUCCEEDED(SkinningStatus) && SkinningStatus != RADIENT_STATUS_NO_CHANGE)
        FrameStatus = CombineDependencyStatus(FrameStatus, SkinningStatus);

    const RADIENT_STATUS MorphStatus = pSceneState->MorphPreparationStatus;
    if (RADIENT_SUCCEEDED(MorphStatus) && MorphStatus != RADIENT_STATUS_NO_CHANGE)
        FrameStatus = CombineDependencyStatus(FrameStatus, MorphStatus);

    const RADIENT_STATUS GeometryRendererStatus =
        m_GeometryRenderer.Prepare(Context.pDevice,
                                   Context.pContext,
                                   m_pAssetManager->GetResourceManager());
    if (RADIENT_FAILED(GeometryRendererStatus))
        return GeometryRendererStatus;
    FrameStatus = CombineDependencyStatus(FrameStatus, GeometryRendererStatus);

    // Material preparation refreshes surface state after SyncScene(). Update
    // dependent draw lists before the geometry pass selects replacement PSOs.
    // Compiling PSOs use the normal pending path, temporarily skipping their draws.
    if (const RadientTesseraMaterialCache* pMaterialCache = m_GeometryRenderer.GetMaterialCache())
        pSceneState->DrawableCache.SyncMaterialState(*pMaterialCache);

    RadientPBRRenderer* const pPBRRenderer = m_GeometryRenderer.GetRenderer();
    if (pPBRRenderer == nullptr || pPBRRenderer->GetFrameAttribsCB() == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    const bool HasDrawables = !pSceneState->DrawableCache.GetDrawLists().IsEmpty();
    const bool HasSkybox    = ViewDesc.Skybox.Source != RADIENT_SKYBOX_SOURCE_NONE;
    if (HasDrawables || HasSkybox)
    {
        const RADIENT_STATUS ViewStatus = pView->Prepare(*pPBRRenderer, Context.pContext);
        if (RADIENT_FAILED(ViewStatus))
            return ViewStatus;
        FrameStatus = CombineDependencyStatus(FrameStatus, ViewStatus);
    }

    // Capture only for visible glass, but keep the texture and frame SRBs while it is hidden.
    const PBR_Renderer::DebugViewType DebugView = RadientPBRRenderer::GetDebugViewType(ViewDesc.DebugVisualization);
    ViewState.CaptureTransmissionBackground     = pPBRRenderer->GetSettings().EnableTransmission &&
        RadientPBRRenderer::UsesTransmissionBackground(DebugView) && pSceneState->DrawableCache.HasVisibleTransmission();
    if (ViewState.CaptureTransmissionBackground)
    {
        const RADIENT_STATUS Status = m_TransmissionBackgroundPass.Prepare(
            Context, ViewState.FrameTargets, ViewDesc.Transmission.Filter, m_EnableAsyncPipelineCompilation);
        if (RADIENT_FAILED(Status))
            return Status;
        FrameStatus = CombineDependencyStatus(FrameStatus, Status);
    }
    else if (!pSceneState->DrawableCache.HasTransmission() && ViewState.FrameTargets.GetTransmissionBackgroundSRV() != nullptr)
    {
        pPBRRenderer->RemoveFrameSRBs(pView->GetIBLResources());
        ViewState.FrameTargets.ReleaseTransmissionBackground();
    }

    const bool           HasTransparentDrawables = !pSceneState->DrawableCache.GetDrawList(RadientDrawListType::Transparent).IsEmpty();
    const RADIENT_STATUS PostFXStatus            = ViewState.PostFX.Prepare(
        Context,
        ViewState.FrameTargets,
        ViewDesc,
        *pPBRRenderer,
        ViewState.FrameHistory.GetFrameIndex(),
        m_PostFXTransitionDuration,
        HasTransparentDrawables || pSceneState->DrawableCache.HasVisibleTransmission());
    if (RADIENT_FAILED(PostFXStatus))
        return PostFXStatus;
    FrameStatus = CombineDependencyStatus(FrameStatus, PostFXStatus);

    const bool UseOIT = HasTransparentDrawables && pPBRRenderer->GetSettings().OITLayerCount > 0 &&
        !RadientTesseraGeometryPass::ShouldBypassOIT(DebugView);
    const auto PrepareGeometryPass = [&](RadientTesseraGeometryPass& Pass) {
        return Pass.Prepare(m_GeometryRenderer,
                            Context.pDevice,
                            Context.pContext,
                            pSceneState->DrawableCache,
                            ViewState.FrameTargets,
                            DebugView,
                            ViewDesc.EnableIBL);
    };

    RADIENT_STATUS GeometryPassStatus = PrepareGeometryPass(pSceneState->GeometryPass);
    if (RADIENT_FAILED(GeometryPassStatus))
        return GeometryPassStatus;

    if (UseOIT)
    {
        const RADIENT_STATUS TargetsStatus = ViewState.FrameTargets.PrepareOIT(*pPBRRenderer);
        if (TargetsStatus != RADIENT_STATUS_OK)
            return TargetsStatus;

        const RADIENT_STATUS AttenuationStatus = m_OITAttenuationPass.Prepare(*pPBRRenderer);
        if (AttenuationStatus != RADIENT_STATUS_OK)
            return AttenuationStatus;

        const RADIENT_STATUS LayersStatus = PrepareGeometryPass(pSceneState->OITLayersPass);
        if (RADIENT_FAILED(LayersStatus))
            return LayersStatus;
        GeometryPassStatus = CombineDependencyStatus(GeometryPassStatus, LayersStatus);
    }
    else if (pSceneState->UseOIT)
    {
        // The inactive layer pass will miss drawable changes until OIT resumes.
        pSceneState->OITLayersPass.ClearBatches();
    }
    pSceneState->UseOIT = UseOIT;

    // Both batch caches consume the same incremental drawable changes.
    if (GeometryPassStatus == RADIENT_STATUS_OK)
        pSceneState->DrawableCache.ClearDrawableChanges();
    FrameStatus = CombineDependencyStatus(FrameStatus, GeometryPassStatus);

    const RADIENT_STATUS SkyboxStatus =
        m_SkyboxPass.Prepare(m_GeometryRenderer, Context, ViewState.FrameTargets);
    if (RADIENT_FAILED(SkyboxStatus))
        return SkyboxStatus;
    return CombineDependencyStatus(FrameStatus, SkyboxStatus);
}

RADIENT_STATUS RadientTesseraRenderTechnique::BeginView(const RadientRenderContext& Context)
{
    m_pFrameSRB.Release();
    m_pTransparentFrameSRB.Release();
    m_pActiveViewState  = nullptr;
    m_pActiveSceneState = nullptr;
    m_ViewActive        = false;

    RadientViewImpl* pView = ClassPtrCast<RadientViewImpl>(Context.Attribs.pView);
    if (pView == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    ViewRenderState* const pViewState = FindViewRenderState(pView);
    if (pViewState == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    const RadientViewDesc&  ViewDesc    = pView->GetDesc();
    SceneRenderState* const pSceneState = FindSceneRenderState(ViewDesc.pScene);
    if (pSceneState == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    pViewState->FrameHistory.BeginFrame(Context.RenderFrameID);

    const bool HasDrawables = !pSceneState->DrawableCache.GetDrawLists().IsEmpty();

    GLTF::ResourceManager* const pResourceManager = m_pAssetManager->GetResourceManager();

    RefCntAutoPtr<IShaderResourceBinding> pFrameSRB;
    RefCntAutoPtr<IShaderResourceBinding> pTransparentFrameSRB;
    if (HasDrawables)
    {
        RadientPBRRenderer* const pPBRRenderer = m_GeometryRenderer.GetRenderer();
        if (pPBRRenderer == nullptr)
            return RADIENT_STATUS_INVALID_OPERATION;

        const RadientTesseraBufferSuballocator& JointBuffer = m_GeometryRenderer.GetJointBuffer();

        RadientPBRFrameResources FrameResources;
        FrameResources.pJointsBuffer       = JointBuffer.GetBuffer();
        FrameResources.JointsBufferVersion = JointBuffer.GetVersion();
        FrameResources.pTransmissionBackgroundSRV = pViewState->FrameTargets.GetTransmissionBackgroundSRV();
        if (pResourceManager != nullptr)
        {
            FrameResources.pMorphTargetBuffer       = pResourceManager->GetMorphTargetBuffer();
            FrameResources.MorphTargetBufferVersion = pResourceManager->GetMorphTargetBufferVersion();
        }

        pFrameSRB = pPBRRenderer->GetOrCreateFrameSRB(
            pView->GetIBLResources(),
            FrameResources);
        if (pFrameSRB == nullptr)
            return RADIENT_STATUS_INVALID_OPERATION;

        if (pSceneState->UseOIT)
        {
            pTransparentFrameSRB = pPBRRenderer->GetOrCreateTransparentFrameSRB(
                pView->GetIBLResources(), FrameResources, pViewState->FrameTargets.GetOITResources());
            if (pTransparentFrameSRB == nullptr)
                return RADIENT_STATUS_INVALID_OPERATION;
        }
    }

    const RadientTesseraGeometryFrameAttribs GeometryFrameAttribs{
        ViewDesc.Environment,
        ViewDesc.pScene,
        ViewDesc.Camera,
        pView->GetPrefilteredEnvMapSRV(),
        pViewState->PostFX.GetCameraJitter(),
        RadientPBRRenderer::GetDebugViewType(ViewDesc.DebugVisualization),
        ViewDesc.SSR.RoughnessThreshold,
    };

    const RADIENT_STATUS Status = m_GeometryRenderer.BeginView(
        Context.pDevice,
        Context.pContext,
        pSceneState->DrawableCache.GetLightList(),
        pResourceManager,
        GeometryFrameAttribs,
        pViewState->FrameTargets,
        pViewState->FrameHistory);

    m_ViewActive = !RADIENT_FAILED(Status);
    if (m_ViewActive)
    {
        m_pFrameSRB            = std::move(pFrameSRB);
        m_pTransparentFrameSRB = std::move(pTransparentFrameSRB);
        m_pActiveViewState     = pViewState;
        m_pActiveSceneState    = pSceneState;
    }

    return Status;
}

RADIENT_STATUS RadientTesseraRenderTechnique::Render(const RadientRenderContext& Context)
{
    const RADIENT_STATUS ValidationStatus = ValidateActiveViewContext(Context, "Render");
    if (RADIENT_FAILED(ValidationStatus))
        return ValidationStatus;

    const RadientViewImpl* const pView = ClassPtrCast<RadientViewImpl>(Context.Attribs.pView);
    VERIFY_EXPR(pView != nullptr);

    ViewRenderState&  ViewState   = *m_pActiveViewState;
    SceneRenderState& SceneState  = *m_pActiveSceneState;
    RADIENT_STATUS    FrameStatus = ViewState.FrameTargets.BindAndClearGBuffer(Context.pContext, pView->GetDesc().ClearColor);
    if (FrameStatus != RADIENT_STATUS_OK)
        return FrameStatus;

    const auto ExecuteGeometryPass = [&](RadientTesseraGeometryPass&           Pass,
                                         absl::Span<const RadientDrawListType> DrawListTypes,
                                         IShaderResourceBinding*               pFrameSRB) {
        const RadientTesseraGeometryPass::ExecutionResult Result = Pass.Execute(
            m_GeometryRenderer,
            Context.pDevice,
            Context.pContext,
            pFrameSRB,
            DrawListTypes,
            SceneState.DrawableCache,
            ViewState.FrameTargets,
            ViewState.FrameHistory);

        FrameStatus = CombineDependencyStatus(FrameStatus, Result.PassStatus);
        FrameStatus = CombineDependencyStatus(FrameStatus, Result.DrawStatus);
        return Result;
    };

    ExecuteGeometryPass(SceneState.GeometryPass, {RadientDrawListType::Opaque, RadientDrawListType::Masked}, m_pFrameSRB);

    if (pView->GetDesc().Skybox.Source != RADIENT_SKYBOX_SOURCE_NONE)
    {
        const RADIENT_STATUS SkyboxStatus = RenderSkybox(Context.pContext, *pView, ViewState.FrameTargets);
        FrameStatus                       = CombineDependencyStatus(FrameStatus, SkyboxStatus);
    }

    const bool           ResetTemporalHistory = !ViewState.FrameHistory.HasCameraHistory();
    const RADIENT_STATUS SurfaceFXStatus      = ViewState.PostFX.ExecuteSurfaceFX(
        Context.pContext, ViewState.FrameTargets, ResetTemporalHistory);
    FrameStatus = CombineDependencyStatus(FrameStatus, SurfaceFXStatus);
    if (RADIENT_FAILED(SurfaceFXStatus) || SurfaceFXStatus == RADIENT_STATUS_OUT_OF_DATE)
        return FrameStatus;

    const bool HasTransparentDrawables  = !SceneState.DrawableCache.GetDrawList(RadientDrawListType::Transparent).IsEmpty();
    const bool HasTransmissiveDrawables = SceneState.DrawableCache.HasVisibleTransmission() &&
        (!SceneState.DrawableCache.GetDrawList(RadientDrawListType::TransmissiveOpaque).IsEmpty() ||
         !SceneState.DrawableCache.GetDrawList(RadientDrawListType::TransmissiveMasked).IsEmpty());
    ITextureView* pColorRTV = nullptr;
    if (HasTransmissiveDrawables || HasTransparentDrawables)
    {
        pColorRTV = ViewState.PostFX.GetComposedColorRTV();
        if (pColorRTV == nullptr)
        {
            pColorRTV = ViewState.FrameTargets.GetSceneColorRTV();
        }
        if (ViewState.CaptureTransmissionBackground)
        {
            m_TransmissionBackgroundPass.Execute(Context.pContext, pColorRTV,
                                                 *ViewState.FrameTargets.GetTransmissionBackground(),
                                                 pView->GetDesc().Transmission.Filter);
        }
    }

    bool DepthAndMotionChanged = false;
    // Glass writes foreground depth before alpha blending or OIT layer collection.
    // Debug views still draw these surfaces even when they skip the background capture.
    if (HasTransmissiveDrawables)
    {
        const RADIENT_STATUS Status = ViewState.FrameTargets.BindColorAndDepth(Context.pContext, pColorRTV, true);
        if (Status != RADIENT_STATUS_OK)
            return CombineDependencyStatus(FrameStatus, Status);

        const auto Result = ExecuteGeometryPass(
            SceneState.GeometryPass, {RadientDrawListType::TransmissiveOpaque, RadientDrawListType::TransmissiveMasked}, m_pFrameSRB);
        DepthAndMotionChanged = Result.RenderedDrawables;
    }

    if (HasTransparentDrawables)
    {
        const RadientPBRRenderer& Renderer          = *m_GeometryRenderer.GetRenderer();
        RADIENT_STATUS            TransparentStatus = RADIENT_STATUS_OK;
        if (SceneState.UseOIT)
        {
            TransparentStatus = ViewState.FrameTargets.BindAndClearOITLayers(Context.pContext, Renderer);
            if (TransparentStatus == RADIENT_STATUS_OK)
            {
                // A skipped batch does not invalidate the layers collected for other geometry.
                TransparentStatus = ExecuteGeometryPass(SceneState.OITLayersPass, {RadientDrawListType::Transparent}, m_pFrameSRB).PassStatus;
            }
            if (TransparentStatus == RADIENT_STATUS_OK)
            {
                TransparentStatus = m_OITAttenuationPass.Execute(Context.pContext, Renderer, ViewState.FrameTargets, pColorRTV);
            }
        }

        // Debug views can bypass OIT layer collection while retaining the single-target PSO.
        const bool WriteMotionVectors = Renderer.GetSettings().OITLayerCount == 0;
        if (TransparentStatus == RADIENT_STATUS_OK)
        {
            TransparentStatus = ViewState.FrameTargets.BindColorAndDepth(Context.pContext, pColorRTV, WriteMotionVectors);
        }
        FrameStatus = CombineDependencyStatus(FrameStatus, TransparentStatus);
        if (TransparentStatus == RADIENT_STATUS_OK)
        {
            const RadientTesseraGeometryPass::ExecutionResult Result = ExecuteGeometryPass(
                SceneState.GeometryPass, {RadientDrawListType::Transparent}, SceneState.UseOIT ? m_pTransparentFrameSRB : m_pFrameSRB);
            DepthAndMotionChanged |= WriteMotionVectors && Result.RenderedDrawables;
        }
    }

    const RADIENT_STATUS ImageFXStatus = ViewState.PostFX.ExecuteImageFX(
        Context.pContext, ViewState.FrameTargets, ResetTemporalHistory, DepthAndMotionChanged);
    return CombineDependencyStatus(FrameStatus, ImageFXStatus);
}

RADIENT_STATUS RadientTesseraRenderTechnique::RenderSkybox(IDeviceContext*                  pContext,
                                                           const RadientViewImpl&           View,
                                                           const RadientFrameRenderTargets& Targets)
{
    const RadientViewDesc&     ViewDesc   = View.GetDesc();
    ITextureView*              pSkyboxSRV = nullptr;
    RadientTextureSamplingInfo SamplingInfo;
    bool                       SphereMapRow0IsNegativeY = false;
    Float32                    Yaw                      = 0.f;
    switch (ViewDesc.Skybox.Source)
    {
        case RADIENT_SKYBOX_SOURCE_ENVIRONMENT:
            pSkyboxSRV = RadientAssetManagerImpl::GetTextureSRV(ViewDesc.Environment.pEnvironmentMap);
            RadientTextureAssetManager::GetTextureSamplingInfo(ViewDesc.Environment.pEnvironmentMap, SamplingInfo);
            SphereMapRow0IsNegativeY = ViewDesc.Environment.SphereMapRow0IsNegativeY;
            Yaw                      = ViewDesc.Environment.Yaw;
            break;

        case RADIENT_SKYBOX_SOURCE_TEXTURE:
            pSkyboxSRV = RadientAssetManagerImpl::GetTextureSRV(ViewDesc.Skybox.pTexture);
            RadientTextureAssetManager::GetTextureSamplingInfo(ViewDesc.Skybox.pTexture, SamplingInfo);
            SphereMapRow0IsNegativeY = ViewDesc.Skybox.SphereMapRow0IsNegativeY;
            Yaw                      = ViewDesc.Skybox.Yaw;
            break;

        case RADIENT_SKYBOX_SOURCE_IRRADIANCE:
            pSkyboxSRV = View.GetIrradianceCubeSRV();
            GetTextureViewSamplingInfo(pSkyboxSRV, SamplingInfo);
            Yaw = ViewDesc.Environment.Yaw;
            break;

        case RADIENT_SKYBOX_SOURCE_PREFILTERED_ENVIRONMENT:
            pSkyboxSRV = View.GetPrefilteredEnvMapSRV();
            GetTextureViewSamplingInfo(pSkyboxSRV, SamplingInfo);
            Yaw = ViewDesc.Environment.Yaw;
            break;

        default:
            UNEXPECTED("Unexpected Radient skybox source");
            break;
    }

    if (pSkyboxSRV == nullptr || SamplingInfo.MipLevels == 0)
        return RADIENT_STATUS_OK;

    return m_SkyboxPass.Execute(pContext,
                                ViewDesc.Skybox,
                                pSkyboxSRV,
                                SamplingInfo,
                                SphereMapRow0IsNegativeY,
                                Yaw,
                                Targets);
}

RADIENT_STATUS RadientTesseraRenderTechnique::EndView(const RadientRenderContext& Context)
{
    const RADIENT_STATUS ValidationStatus = ValidateActiveViewContext(Context, "EndView");

    if (m_ViewActive)
    {
        VERIFY_EXPR(m_pActiveViewState != nullptr);
        if (m_pActiveViewState != nullptr)
        {
            m_GeometryRenderer.EndView(m_pActiveViewState->FrameHistory);
            m_pActiveViewState->FrameTargets.CommitFrame();
        }
    }

    m_pActiveViewState  = nullptr;
    m_pActiveSceneState = nullptr;
    m_ViewActive        = false;
    m_pFrameSRB.Release();
    m_pTransparentFrameSRB.Release();

    return ValidationStatus;
}

RADIENT_STATUS RadientTesseraRenderTechnique::ValidateActiveViewContext(
    const RadientRenderContext& Context,
    const Char*                 Operation) const
{
    if (!m_ViewActive || m_pActiveViewState == nullptr || m_pActiveSceneState == nullptr)
    {
        LOG_ERROR_MESSAGE("RadientTesseraRenderTechnique::", Operation, " requires an active view");
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    RefCntAutoPtr<IRadientView> pActiveView = m_pActiveViewState->WeakView.Lock();
    if (Context.Attribs.pView == nullptr || pActiveView.RawPtr() != Context.Attribs.pView)
    {
        LOG_ERROR_MESSAGE("RadientTesseraRenderTechnique::", Operation,
                          " view does not match the view passed to BeginView");
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    RadientViewImpl* const pView = ClassPtrCast<RadientViewImpl>(Context.Attribs.pView);
    VERIFY_EXPR(pView != nullptr);
    if (pView == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    RefCntAutoPtr<IRadientScene> pActiveScene = m_pActiveSceneState->WeakScene.Lock();
    if (pActiveScene.RawPtr() != pView->GetDesc().pScene)
    {
        LOG_ERROR_MESSAGE("RadientTesseraRenderTechnique::", Operation,
                          " scene does not match the scene passed to BeginView");
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    return RADIENT_STATUS_OK;
}

RadientTesseraRenderTechnique::SceneRenderState* RadientTesseraRenderTechnique::FindSceneRenderState(const IRadientScene* pScene)
{
    if (pScene == nullptr)
        return nullptr;

    for (const auto& pState : m_SceneRenderStates)
    {
        if (pState->WeakScene.Lock() == pScene)
            return pState.get();
    }

    return nullptr;
}

RadientTesseraRenderTechnique::SceneRenderState& RadientTesseraRenderTechnique::GetOrCreateSceneRenderState(
    const IRadientScene& Scene)
{
    if (SceneRenderState* pState = FindSceneRenderState(&Scene))
        return *pState;

    m_SceneRenderStates.push_back(
        std::make_unique<SceneRenderState>(const_cast<IRadientScene*>(&Scene),
                                           m_EnableAsyncPipelineCompilation,
                                           m_GeometryRenderer.GetJointBuffer(),
                                           m_GeometryRenderer.GetMaxActiveMorphTargetCount()));
    return *m_SceneRenderStates.back();
}

RadientTesseraRenderTechnique::ViewRenderState* RadientTesseraRenderTechnique::FindViewRenderState(IRadientView* pView)
{
    if (pView == nullptr)
        return nullptr;

    for (const auto& pState : m_ViewRenderStates)
    {
        if (pState->WeakView.Lock() == pView)
            return pState.get();
    }

    return nullptr;
}

RadientTesseraRenderTechnique::ViewRenderState& RadientTesseraRenderTechnique::GetOrCreateViewRenderState(IRadientView* pView)
{
    if (ViewRenderState* pState = FindViewRenderState(pView))
        return *pState;

    m_ViewRenderStates.push_back(std::make_unique<ViewRenderState>(pView, m_CompositionPSOs));
    return *m_ViewRenderStates.back();
}

} // namespace Diligent
