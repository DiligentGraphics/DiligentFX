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

#include "Render/Tessera/RadientTesseraPostFX.hpp"

#include "Assets/RadientAssetStatus.hpp"
#include "Render/RadientPBRRenderer.hpp"
#include "Render/RadientRenderTechnique.hpp"

namespace Diligent
{

RADIENT_STATUS RadientTesseraPostFX::Prepare(
    const RadientRenderContext&      Context,
    const RadientFrameRenderTargets& FrameTargets,
    const RadientViewDesc&           View,
    const RadientPBRRenderer&        Renderer,
    Uint32                           FrameIndex,
    float                            TransitionDuration,
    bool                             NeedsOpaqueColor)
{
    const RADIENT_STATUS ContextStatus = PrepareContext(
        Context, Renderer.GetFrameAttribsCB(), View, FrameTargets, FrameIndex, TransitionDuration);
    if (RADIENT_FAILED(ContextStatus))
        return ContextStatus;

    // Prepare both pipelines even when effects are disabled to clear the previous frame's selections.
    PostFXContext* const pActiveContext  = GetActiveContext();
    const RADIENT_STATUS SurfaceFXStatus = m_SurfacePipeline.Prepare(
        Context.pContext, pActiveContext, FrameTargets, View);
    if (RADIENT_FAILED(SurfaceFXStatus))
        return SurfaceFXStatus;

    const RADIENT_STATUS ImageFXStatus = m_ImagePipeline.Prepare(
        Context.pContext, pActiveContext, FrameTargets, View);
    if (RADIENT_FAILED(ImageFXStatus))
        return ImageFXStatus;

    const RADIENT_STATUS CompositionStatus = PrepareComposition(Context, FrameTargets, View, Renderer, NeedsOpaqueColor);
    return CombineDependencyStatus(ContextStatus, CompositionStatus);
}

RADIENT_STATUS RadientTesseraPostFX::PrepareContext(
    const RadientRenderContext&      Context,
    IBuffer*                         pFrameAttribs,
    const RadientViewDesc&           View,
    const RadientFrameRenderTargets& FrameTargets,
    Uint32                           FrameIndex,
    float                            TransitionDuration)
{
    m_ContextRequired = View.DebugVisualization == RADIENT_DEBUG_VISUALIZATION_NONE &&
        (View.SSAO.Enabled || View.SSR.Enabled || View.TemporalAntiAliasing.Enabled || View.DepthOfField.Enabled || View.Bloom.Enabled);
    if (!m_ContextRequired && !m_pContext)
        return RADIENT_STATUS_OK;

    m_SurfaceResources = m_ContextRequired ? RadientTesseraSurfaceFXPipeline::GetRequiredResources(View) : PostFXContext::RESOURCE_NONE;
    m_ImageResources   = m_ContextRequired ? RadientTesseraImageFXPipeline::GetRequiredResources(View) : PostFXContext::RESOURCE_NONE;
    if (!(m_SurfaceResources & PostFXContext::RESOURCE_PREVIOUS_DEPTH))
    {
        m_HasOpaqueDepthHistory = false;
    }

    if (m_pContext == nullptr)
    {
        PostFXContext::CreateInfo CI;
        CI.pDevice            = Context.pDevice;
        CI.pStateCache        = Context.pStateCache;
        CI.PackMatrixRowMajor = true;
        CI.TransitionDuration = TransitionDuration;
        m_pContext            = std::make_unique<PostFXContext>(CI);
    }

    const RadientExtent2D&             Size        = FrameTargets.GetSize();
    const PostFXContext::FEATURE_FLAGS PostFXFlags = FrameTargets.GetUseReverseDepth() ?
        PostFXContext::FEATURE_FLAG_REVERSED_DEPTH :
        PostFXContext::FEATURE_FLAG_NONE;
    const PostFXContext::RESOURCE_FLAGS Resources = m_SurfaceResources | m_ImageResources;
    m_pContext->PrepareResources({FrameIndex, Size.Width, Size.Height}, PostFXFlags, Resources);
    if (!m_ContextRequired)
        return RADIENT_STATUS_OK;

    if (pFrameAttribs == nullptr || Context.pContext == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;
    if ((Resources & PostFXContext::RESOURCE_CLOSEST_MOTION) &&
        FrameTargets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_MOTION_VECTOR) == nullptr)
    {
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    PostFXContext::RenderAttributes Attribs;
    Attribs.pDeviceContext   = Context.pContext;
    Attribs.pCameraAttribsCB = pFrameAttribs;
    m_pContext->BeginFrame(Attribs);
    return m_pContext->IsPSOsReady() ? RADIENT_STATUS_OK : RADIENT_STATUS_PENDING;
}

RADIENT_STATUS RadientTesseraPostFX::PrepareComposition(
    const RadientRenderContext&      Context,
    const RadientFrameRenderTargets& FrameTargets,
    const RadientViewDesc&           View,
    const RadientPBRRenderer&        Renderer,
    bool                             NeedsOpaqueColor)
{
    RadientTesseraCompositionPass::PrepareInfo Info{FrameTargets, View};
    Info.pStateCache      = Context.pStateCache;
    Info.pFrameAttribsCB  = Renderer.GetFrameAttribsCB();
    Info.pColorSRV        = FrameTargets.GetSceneColorSRV();
    Info.Surface.pSSRSRV  = m_SurfacePipeline.GetSSRRadianceSRV();
    Info.Surface.pSSAOSRV = m_SurfacePipeline.GetAmbientOcclusionSRV();

    // Fuse surface effects with final output unless later geometry or image effects need the HDR result first.
    ITextureView* const pImageColorSRV = m_ImagePipeline.GetOutputSRV();
    m_UseIntermediateColor             = m_SurfacePipeline.IsEnabled() && (NeedsOpaqueColor || pImageColorSRV != nullptr);
    if (m_UseIntermediateColor)
    {
        Info.pTextureCache          = &m_pContext->GetTextureCache();
        const RADIENT_STATUS Status = m_SurfaceCompositionPass.Prepare(Context.pDevice, Context.pContext, Info);
        if (RADIENT_FAILED(Status))
            return Status;

        Info.Surface   = {};
        Info.pColorSRV = m_SurfaceCompositionPass.GetComposedColorSRV();
    }
    else
    {
        m_SurfaceCompositionPass.ReleaseBindings();

        // Keep the HDR target across visibility changes while the transmission background is retained.
        if (!m_SurfacePipeline.IsEnabled() || FrameTargets.GetTransmissionBackgroundSRV() == nullptr)
            m_SurfaceCompositionPass.ReleaseHDRTarget();
    }

    if (pImageColorSRV != nullptr)
    {
        Info.pColorSRV = pImageColorSRV;
    }
    return m_FinalCompositionPass.Prepare(Context.pDevice, Context.pContext, Info);
}

RADIENT_STATUS RadientTesseraPostFX::ExecuteSurfaceFX(
    IDeviceContext*                  pDeviceContext,
    const RadientFrameRenderTargets& FrameTargets,
    bool                             ResetTemporalHistory)
{
    if (!m_SurfacePipeline.IsEnabled() || pDeviceContext == nullptr)
        return RADIENT_STATUS_OK;

    // Half-resolution SSR keeps its own depth history in the previous receiver guide.
    const bool NeedsDepthHistory = (m_SurfaceResources & PostFXContext::RESOURCE_PREVIOUS_DEPTH) != 0;
    const bool SeedDepthHistory  = NeedsDepthHistory && (ResetTemporalHistory || !m_HasOpaqueDepthHistory);
    m_HasOpaqueDepthHistory      = false;
    EnsureResources(pDeviceContext, FrameTargets, m_SurfaceResources, SeedDepthHistory ? FrameTargets.GetDepthSRV() : nullptr);

    const RADIENT_STATUS SurfaceFXStatus = m_SurfacePipeline.Execute(
        pDeviceContext, GetActiveContext(), FrameTargets, ResetTemporalHistory || SeedDepthHistory);
    if (RADIENT_FAILED(SurfaceFXStatus) || SurfaceFXStatus == RADIENT_STATUS_OUT_OF_DATE)
        return SurfaceFXStatus;

    // Capture before transparency overwrites depth unless we already seeded it this frame.
    if (NeedsDepthHistory && !SeedDepthHistory)
    {
        m_pContext->StoreDepthHistory(pDeviceContext, FrameTargets.GetDepthSRV());
    }
    m_HasOpaqueDepthHistory = NeedsDepthHistory && m_pContext->IsPSOsReady();
    if (!m_UseIntermediateColor)
        return SurfaceFXStatus;

    const RADIENT_STATUS CompositionStatus = m_SurfaceCompositionPass.Execute(pDeviceContext, FrameTargets, FrameTargets.GetSceneColorSRV());
    return CombineDependencyStatus(SurfaceFXStatus, CompositionStatus);
}

RADIENT_STATUS RadientTesseraPostFX::ExecuteImageFX(
    IDeviceContext*                  pDeviceContext,
    const RadientFrameRenderTargets& FrameTargets,
    bool                             ResetTemporalHistory,
    bool                             DepthAndMotionChanged)
{
    if (m_ImagePipeline.IsEnabled() && pDeviceContext != nullptr)
    {
        if (DepthAndMotionChanged)
        {
            m_pContext->InvalidateResources(PostFXContext::RESOURCE_REPROJECTED_DEPTH | PostFXContext::RESOURCE_CLOSEST_MOTION);
        }

        EnsureResources(pDeviceContext, FrameTargets, m_ImageResources);
    }

    ITextureView*        pColorSRV     = m_UseIntermediateColor ? m_SurfaceCompositionPass.GetComposedColorSRV() : FrameTargets.GetSceneColorSRV();
    const RADIENT_STATUS ImageFXStatus = m_ImagePipeline.Execute(
        pDeviceContext, GetActiveContext(), FrameTargets, pColorSRV, ResetTemporalHistory);
    if (ImageFXStatus == RADIENT_STATUS_OUT_OF_DATE || ImageFXStatus == RADIENT_STATUS_INVALID_OPERATION)
        return ImageFXStatus;

    if (ITextureView* pImageColorSRV = m_ImagePipeline.GetOutputSRV())
    {
        pColorSRV = pImageColorSRV;
    }

    const RADIENT_STATUS FinalStatus = m_FinalCompositionPass.Execute(pDeviceContext, FrameTargets, pColorSRV);
    return CombineDependencyStatus(ImageFXStatus, FinalStatus);
}

void RadientTesseraPostFX::EnsureResources(
    IDeviceContext*                  pDeviceContext,
    const RadientFrameRenderTargets& FrameTargets,
    PostFXContext::RESOURCE_FLAGS    Resources,
    ITextureView*                    pPrevDepthSRV)
{
    pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    PostFXContext::RenderAttributes Attribs;
    Attribs.pDeviceContext      = pDeviceContext;
    Attribs.pCurrDepthBufferSRV = FrameTargets.GetDepthSRV();
    Attribs.pMotionVectorsSRV   = FrameTargets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_MOTION_VECTOR);
    Attribs.pPrevDepthBufferSRV = pPrevDepthSRV;
    m_pContext->EnsureResources(Attribs, Resources);
}

} // namespace Diligent
