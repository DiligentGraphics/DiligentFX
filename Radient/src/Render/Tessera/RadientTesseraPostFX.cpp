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

#include "Render/Tessera/RadientTesseraPostFX.hpp"

#include "Assets/RadientAssetStatus.hpp"
#include "Render/RadientPBRRenderer.hpp"

namespace Diligent
{

RADIENT_STATUS RadientTesseraPostFX::Prepare(
    IRenderDevice*                   pDevice,
    IDeviceContext*                  pDeviceContext,
    const RadientFrameRenderTargets& FrameTargets,
    const RadientViewDesc&           View,
    const RadientPBRRenderer&        Renderer,
    Uint32                           FrameIndex,
    float                            TransitionDuration,
    bool                             HasTransparentDrawables)
{
    const RADIENT_STATUS ContextStatus = PrepareContext(
        pDevice, Renderer.GetFrameAttribsCB(), View, FrameTargets, FrameIndex, TransitionDuration);
    if (RADIENT_FAILED(ContextStatus))
        return ContextStatus;

    // Prepare both pipelines even when effects are disabled to clear the previous frame's selections.
    PostFXContext* const pActiveContext  = GetActiveContext();
    const RADIENT_STATUS SurfaceFXStatus = m_SurfacePipeline.Prepare(
        pDevice, pDeviceContext, pActiveContext, FrameTargets, View);
    if (RADIENT_FAILED(SurfaceFXStatus))
        return SurfaceFXStatus;

    const RADIENT_STATUS ImageFXStatus = m_ImagePipeline.Prepare(
        pDevice, pDeviceContext, pActiveContext, FrameTargets, View);
    if (RADIENT_FAILED(ImageFXStatus))
        return ImageFXStatus;

    return PrepareComposition(pDevice, pDeviceContext, FrameTargets, View, Renderer, HasTransparentDrawables);
}

RADIENT_STATUS RadientTesseraPostFX::PrepareContext(
    IRenderDevice*                   pDevice,
    IBuffer*                         pFrameAttribs,
    const RadientViewDesc&           View,
    const RadientFrameRenderTargets& FrameTargets,
    Uint32                           FrameIndex,
    float                            TransitionDuration)
{
    m_ContextRequired = View.DebugVisualization == RADIENT_DEBUG_VISUALIZATION_NONE &&
        (View.SSAO.Enabled || View.SSR.Enabled || View.TemporalAntiAliasing.Enabled || View.DepthOfField.Enabled || View.Bloom.Enabled);
    if (!m_ContextRequired)
        return RADIENT_STATUS_OK;

    if (FrameTargets.GetDepthSRV() == nullptr ||
        FrameTargets.GetPreviousDepthSRV() == nullptr ||
        FrameTargets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_MOTION_VECTOR) == nullptr)
    {
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    if (m_pContext == nullptr)
    {
        PostFXContext::CreateInfo CI;
        CI.PackMatrixRowMajor = true;
        CI.TransitionDuration = TransitionDuration;
        m_pContext            = std::make_unique<PostFXContext>(pDevice, CI);
    }

    const RadientExtent2D&             Size        = FrameTargets.GetSize();
    const PostFXContext::FEATURE_FLAGS PostFXFlags = FrameTargets.GetUseReverseDepth() ?
        PostFXContext::FEATURE_FLAG_REVERSED_DEPTH :
        PostFXContext::FEATURE_FLAG_NONE;
    m_pContext->PrepareResources(pDevice, {FrameIndex, Size.Width, Size.Height}, PostFXFlags);
    m_pFrameAttribsCB = pFrameAttribs;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientTesseraPostFX::PrepareComposition(
    IRenderDevice*                   pDevice,
    IDeviceContext*                  pDeviceContext,
    const RadientFrameRenderTargets& FrameTargets,
    const RadientViewDesc&           View,
    const RadientPBRRenderer&        Renderer,
    bool                             HasTransparentDrawables)
{
    RadientTesseraCompositionPass::PrepareInfo Info{FrameTargets, View};
    Info.pFrameAttribsCB              = Renderer.GetFrameAttribsCB();
    Info.pColorSRV                    = FrameTargets.GetSceneColorSRV();
    Info.Surface.pSSRSRV              = m_SurfacePipeline.GetSSRRadianceSRV();
    Info.Surface.pSSAOSRV             = m_SurfacePipeline.GetAmbientOcclusionSRV();
    Info.Surface.pPreintegratedGGXSRV = Renderer.GetPreintegratedGGX_SRV();

    // Fuse surface effects with final output unless transparency or image effects need the HDR result first.
    ITextureView* const pImageColorSRV = m_ImagePipeline.GetOutputSRV();
    m_UseIntermediateColor             = m_SurfacePipeline.IsEnabled() && (HasTransparentDrawables || pImageColorSRV != nullptr);
    if (m_UseIntermediateColor)
    {
        const RADIENT_STATUS Status = m_SurfaceCompositionPass.Prepare(pDevice, pDeviceContext, Info);
        if (RADIENT_FAILED(Status))
            return Status;

        Info.Surface   = {};
        Info.pColorSRV = m_SurfaceCompositionPass.GetComposedColorSRV();
    }
    else
    {
        m_SurfaceCompositionPass.ReleaseBindings();
    }

    if (pImageColorSRV != nullptr)
    {
        Info.pColorSRV = pImageColorSRV;
    }
    return m_FinalCompositionPass.Prepare(pDevice, pDeviceContext, Info);
}

RADIENT_STATUS RadientTesseraPostFX::ExecuteSurfaceFX(
    IRenderDevice*                   pDevice,
    IDeviceContext*                  pDeviceContext,
    const RadientFrameRenderTargets& FrameTargets,
    bool                             ResetTemporalHistory)
{
    const bool ResetOpaqueHistory = ResetTemporalHistory || !m_HasOpaqueDepthHistory;
    m_HasOpaqueDepthHistory       = false;
    if (!m_SurfacePipeline.IsEnabled() || pDeviceContext == nullptr)
        return RADIENT_STATUS_OK;

    // On reset, seed history with current opaque depth. Otherwise SSR and SSAO consume the last saved depth.
    RADIENT_STATUS Status = ExecuteContext(
        pDevice, pDeviceContext, FrameTargets, ResetOpaqueHistory ? FrameTargets.GetDepthSRV() : nullptr, m_SurfacePipeline.NeedsClosestMotion());
    if (RADIENT_FAILED(Status) || Status == RADIENT_STATUS_OUT_OF_DATE)
        return Status;

    const RADIENT_STATUS SurfaceFXStatus = m_SurfacePipeline.Execute(
        pDevice, pDeviceContext, GetActiveContext(), FrameTargets, ResetOpaqueHistory);
    Status = CombineDependencyStatus(Status, SurfaceFXStatus);
    if (RADIENT_FAILED(SurfaceFXStatus) || SurfaceFXStatus == RADIENT_STATUS_OUT_OF_DATE)
        return Status;

    // Capture before transparency overwrites depth. The reset copy already contains this frame's depth.
    if (!ResetOpaqueHistory)
    {
        m_pContext->StoreDepthHistory(pDeviceContext, FrameTargets.GetDepthSRV());
    }
    m_HasOpaqueDepthHistory = m_pContext->IsPSOsReady();
    if (!m_UseIntermediateColor)
        return Status;

    const RADIENT_STATUS CompositionStatus = m_SurfaceCompositionPass.Execute(pDeviceContext, FrameTargets, FrameTargets.GetSceneColorSRV());
    return CombineDependencyStatus(Status, CompositionStatus);
}

RADIENT_STATUS RadientTesseraPostFX::ExecuteImageFX(
    IRenderDevice*                   pDevice,
    IDeviceContext*                  pDeviceContext,
    const RadientFrameRenderTargets& FrameTargets,
    bool                             ResetTemporalHistory,
    bool                             DepthAndMotionChanged)
{
    // Without surface effects, prepare depth and motion history after transparent geometry as before.
    RADIENT_STATUS Status = RADIENT_STATUS_OK;
    if (!m_SurfacePipeline.IsEnabled())
    {
        Status = ExecuteContext(pDevice, pDeviceContext, FrameTargets, nullptr, m_ImagePipeline.NeedsClosestMotion());
        if (RADIENT_FAILED(Status) || Status == RADIENT_STATUS_OUT_OF_DATE)
            return Status;
    }
    else if (pDeviceContext != nullptr)
    {
        // Reuse opaque inputs when blending submitted no draws. SSR alone defers closest motion to this point.
        const bool ReprojectDepth       = m_ImagePipeline.NeedsReprojectedDepth() && DepthAndMotionChanged;
        const bool ComputeClosestMotion = m_ImagePipeline.NeedsClosestMotion() && (DepthAndMotionChanged || !m_SurfacePipeline.NeedsClosestMotion());
        if (ReprojectDepth || ComputeClosestMotion)
        {
            pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        }
        if (ReprojectDepth)
        {
            m_pContext->ComputeReprojectedDepth(pDeviceContext, FrameTargets.GetDepthSRV());
        }
        if (ComputeClosestMotion)
        {
            m_pContext->ComputeClosestMotion(pDeviceContext, FrameTargets.GetDepthSRV(), FrameTargets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_MOTION_VECTOR));
        }
    }

    ITextureView*        pColorSRV     = m_UseIntermediateColor ? m_SurfaceCompositionPass.GetComposedColorSRV() : FrameTargets.GetSceneColorSRV();
    const RADIENT_STATUS ImageFXStatus = m_ImagePipeline.Execute(
        pDevice, pDeviceContext, GetActiveContext(), FrameTargets, pColorSRV, ResetTemporalHistory);
    Status = CombineDependencyStatus(Status, ImageFXStatus);
    if (ImageFXStatus == RADIENT_STATUS_OUT_OF_DATE || ImageFXStatus == RADIENT_STATUS_INVALID_OPERATION)
        return Status;

    if (ITextureView* pImageColorSRV = m_ImagePipeline.GetOutputSRV())
    {
        pColorSRV = pImageColorSRV;
    }

    const RADIENT_STATUS FinalStatus = m_FinalCompositionPass.Execute(pDeviceContext, FrameTargets, pColorSRV);
    return CombineDependencyStatus(Status, FinalStatus);
}

RADIENT_STATUS RadientTesseraPostFX::ExecuteContext(
    IRenderDevice*                   pDevice,
    IDeviceContext*                  pDeviceContext,
    const RadientFrameRenderTargets& FrameTargets,
    ITextureView*                    pPrevDepthSRV,
    bool                             ComputeClosestMotion)
{
    if (!m_ContextRequired || pDeviceContext == nullptr)
        return RADIENT_STATUS_OK;

    if (pDevice == nullptr || m_pContext == nullptr || m_pFrameAttribsCB == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    PostFXContext::RenderAttributes Attribs;
    Attribs.pDevice             = pDevice;
    Attribs.pDeviceContext      = pDeviceContext;
    Attribs.pCurrDepthBufferSRV = FrameTargets.GetDepthSRV();
    Attribs.pPrevDepthBufferSRV = pPrevDepthSRV;
    Attribs.pCameraAttribsCB    = m_pFrameAttribsCB;
    if (Attribs.pCurrDepthBufferSRV == nullptr)
        return RADIENT_STATUS_OUT_OF_DATE;

    if (ComputeClosestMotion)
    {
        Attribs.pMotionVectorsSRV = FrameTargets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_MOTION_VECTOR);
        if (Attribs.pMotionVectorsSRV == nullptr)
            return RADIENT_STATUS_OUT_OF_DATE;
    }

    pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    m_pContext->Execute(Attribs);
    return m_pContext->IsPSOsReady() ? RADIENT_STATUS_OK : RADIENT_STATUS_PENDING;
}

} // namespace Diligent
