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

#include "Render/Tessera/Passes/RadientTesseraSurfaceFXPipeline.hpp"

#include "Assets/RadientAssetStatus.hpp"
#include "Render/RadientPostFXParameters.hpp"

namespace Diligent
{

namespace
{

ScreenSpaceAmbientOcclusion::FEATURE_FLAGS GetSSAOFeatureFlags(const RadientSSAODesc& Desc)
{
    ScreenSpaceAmbientOcclusion::FEATURE_FLAGS Flags = ScreenSpaceAmbientOcclusion::FEATURE_FLAG_OCTAHEDRAL_NORMALS;
    if (Desc.HalfResolution)
        Flags |= ScreenSpaceAmbientOcclusion::FEATURE_FLAG_HALF_RESOLUTION;
    return Flags;
}

ScreenSpaceReflection::FEATURE_FLAGS GetSSRFeatureFlags(const RadientSSRDesc& Desc)
{
    ScreenSpaceReflection::FEATURE_FLAGS Flags = ScreenSpaceReflection::FEATURE_FLAG_OCTAHEDRAL_NORMALS;
    if (Desc.HalfResolution)
        Flags |= ScreenSpaceReflection::FEATURE_FLAG_HALF_RESOLUTION;
    return Flags;
}

} // namespace

PostFXContext::RESOURCE_FLAGS RadientTesseraSurfaceFXPipeline::GetRequiredResources(const RadientViewDesc& View)
{
    PostFXContext::RESOURCE_FLAGS Resources = PostFXContext::RESOURCE_NONE;
    if (View.SSR.Enabled)
    {
        Resources |= ScreenSpaceReflection::GetRequiredResources(GetSSRFeatureFlags(View.SSR));
    }
    if (View.SSAO.Enabled)
    {
        Resources |= ScreenSpaceAmbientOcclusion::GetRequiredResources(GetSSAOFeatureFlags(View.SSAO));
    }
    return Resources;
}

RADIENT_STATUS RadientTesseraSurfaceFXPipeline::Prepare(IDeviceContext*                  pContext,
                                                        PostFXContext*                   pPostFXContext,
                                                        const RadientFrameRenderTargets& Targets,
                                                        const RadientViewDesc&           View)
{
    const bool SSAOEnabled = pPostFXContext != nullptr && View.SSAO.Enabled;
    const bool SSREnabled  = pPostFXContext != nullptr && View.SSR.Enabled;
    if ((SSAOEnabled || SSREnabled) &&
        (Targets.GetDepthSRV() == nullptr ||
         Targets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_NORMAL) == nullptr ||
         (SSREnabled && Targets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_MOTION_VECTOR) == nullptr)))
    {
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    if (SSAOEnabled)
    {
        if (m_pSSAO == nullptr)
        {
            m_pSSAO = std::make_unique<ScreenSpaceAmbientOcclusion>(pPostFXContext->GetDevice(), ScreenSpaceAmbientOcclusion::CreateInfo{});
        }

        m_pSSAO->PrepareResources(pContext, pPostFXContext, GetSSAOFeatureFlags(View.SSAO));
        if (m_pSSAO->GetAmbientOcclusionSRV() == nullptr)
            return RADIENT_STATUS_FAILED;

        if (m_TargetVersion != Targets.GetVersion() || m_SSAO != View.SSAO)
        {
            m_ResetSSAO = true;
        }
    }
    else if (m_SSAO.Enabled)
    {
        m_pSSAO->ReleaseBindings();
    }

    if (SSREnabled)
    {
        if (Targets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_SSR_RESPONSE) == nullptr)
            return RADIENT_STATUS_INVALID_OPERATION;

        if (m_pSSR == nullptr)
        {
            m_pSSR = std::make_unique<ScreenSpaceReflection>(pPostFXContext->GetDevice(), ScreenSpaceReflection::CreateInfo{});
        }

        m_pSSR->PrepareResources(pContext, pPostFXContext, GetSSRFeatureFlags(View.SSR));
        if (m_pSSR->GetSSRRadianceSRV() == nullptr)
            return RADIENT_STATUS_FAILED;

        if (m_TargetVersion != Targets.GetVersion() || m_SSR != View.SSR)
            m_pSSR->ResetHistory();
    }
    else if (m_SSR.Enabled)
    {
        m_pSSR->ReleaseBindings();
    }

    m_SSAO          = View.SSAO;
    m_SSR           = View.SSR;
    m_SSAO.Enabled  = SSAOEnabled;
    m_SSR.Enabled   = SSREnabled;
    m_TargetVersion = Targets.GetVersion();
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientTesseraSurfaceFXPipeline::Execute(IDeviceContext*                  pContext,
                                                        PostFXContext*                   pPostFXContext,
                                                        const RadientFrameRenderTargets& Targets,
                                                        bool                             ResetTemporalHistory)
{
    if (pContext == nullptr || !IsEnabled())
        return RADIENT_STATUS_OK;

    ITextureView* const pDepthSRV         = Targets.GetDepthSRV();
    ITextureView* const pMotionVectorsSRV = Targets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_MOTION_VECTOR);
    ITextureView* const pNormalSRV        = Targets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_NORMAL);
    if (pNormalSRV == nullptr)
        return RADIENT_STATUS_OUT_OF_DATE;

    RADIENT_STATUS PostFXStatus = RADIENT_STATUS_OK;
    if (m_SSR.Enabled)
    {
        if (ResetTemporalHistory)
            m_pSSR->ResetHistory();

        HLSL::ScreenSpaceReflectionAttribs SSRAttribs = RadientPostFX::MakeSSRAttribs(m_SSR);

        ScreenSpaceReflection::RenderAttributes SSRRenderAttribs;
        SSRRenderAttribs.pDeviceContext     = pContext;
        SSRRenderAttribs.pPostFXContext     = pPostFXContext;
        SSRRenderAttribs.pColorBufferSRV    = Targets.GetSceneColorSRV();
        SSRRenderAttribs.pDepthBufferSRV    = pDepthSRV;
        SSRRenderAttribs.pNormalBufferSRV   = pNormalSRV;
        SSRRenderAttribs.pMaterialBufferSRV = Targets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_SSR_RESPONSE);
        SSRRenderAttribs.pMotionVectorsSRV  = pMotionVectorsSRV;
        SSRRenderAttribs.pSSRAttribs        = &SSRAttribs;
        PostFXStatus                        = RadientPostFX::ToRadientStatus(m_pSSR->Execute(SSRRenderAttribs));
    }

    if (m_SSAO.Enabled)
    {
        HLSL::ScreenSpaceAmbientOcclusionAttribs SSAOAttribs = RadientPostFX::MakeSSAOAttribs(m_SSAO);
        SSAOAttribs.ResetAccumulation                        = ResetTemporalHistory || m_ResetSSAO;

        ScreenSpaceAmbientOcclusion::RenderAttributes SSAORenderAttribs;
        SSAORenderAttribs.pDeviceContext          = pContext;
        SSAORenderAttribs.pPostFXContext          = pPostFXContext;
        SSAORenderAttribs.pDepthBufferSRV         = pDepthSRV;
        SSAORenderAttribs.pNormalBufferSRV        = pNormalSRV;
        SSAORenderAttribs.pSSAOAttribs            = &SSAOAttribs;
        const POST_FX_EXECUTION_STATUS SSAOStatus = m_pSSAO->Execute(SSAORenderAttribs);
        PostFXStatus                              = CombineDependencyStatus(PostFXStatus, RadientPostFX::ToRadientStatus(SSAOStatus));
        if (SSAOStatus == POST_FX_EXECUTION_STATUS_READY)
        {
            m_ResetSSAO = false;
        }
    }

    return PostFXStatus;
}

} // namespace Diligent
