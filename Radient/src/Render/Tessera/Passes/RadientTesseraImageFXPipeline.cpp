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

#include "Render/Tessera/Passes/RadientTesseraImageFXPipeline.hpp"

#include "Assets/RadientAssetStatus.hpp"
#include "Render/RadientPostFXParameters.hpp"

namespace Diligent
{

PostFXContext::RESOURCE_FLAGS RadientTesseraImageFXPipeline::GetRequiredResources(const RadientViewDesc& View)
{
    PostFXContext::RESOURCE_FLAGS Resources = PostFXContext::RESOURCE_NONE;
    if (View.TemporalAntiAliasing.Enabled)
    {
        // TAA uses the previous final depth from the frame targets, including transparency.
        Resources |= TemporalAntiAliasing::GetRequiredResources(/*UseExternalPreviousDepth=*/true);
    }
    if (View.DepthOfField.Enabled)
    {
        Resources |= DepthOfField::GetRequiredResources(RadientPostFX::GetDepthOfFieldFeatureFlags(View.DepthOfField));
    }
    if (View.Bloom.Enabled)
    {
        Resources |= Bloom::GetRequiredResources();
    }
    return Resources;
}

RADIENT_STATUS RadientTesseraImageFXPipeline::Prepare(IRenderDevice*                   pDevice,
                                                      IDeviceContext*                  pContext,
                                                      PostFXContext*                   pPostFXContext,
                                                      const RadientFrameRenderTargets& Targets,
                                                      const RadientViewDesc&           View)
{
    const RadientBloomDesc&                BloomDesc                = View.Bloom;
    const RadientTemporalAntiAliasingDesc& TemporalAntiAliasingDesc = View.TemporalAntiAliasing;
    const RadientDepthOfFieldDesc&         DepthOfFieldDesc         = View.DepthOfField;

    const bool TemporalAntiAliasingEnabled = pPostFXContext != nullptr && TemporalAntiAliasingDesc.Enabled;
    const bool DepthOfFieldEnabled         = pPostFXContext != nullptr && DepthOfFieldDesc.Enabled;
    const bool BloomEnabled                = pPostFXContext != nullptr && BloomDesc.Enabled;

    if ((TemporalAntiAliasingEnabled || DepthOfFieldEnabled) && Targets.GetDepthSRV() == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;
    if (TemporalAntiAliasingEnabled && Targets.GetPreviousDepthSRV() == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    if (TemporalAntiAliasingEnabled)
    {
        if (m_pTemporalAntiAliasing == nullptr)
        {
            m_pTemporalAntiAliasing = std::make_unique<TemporalAntiAliasing>(pDevice, TemporalAntiAliasing::CreateInfo{});
        }

        m_pTemporalAntiAliasing->PrepareResources(pDevice,
                                                  pContext,
                                                  pPostFXContext,
                                                  TemporalAntiAliasing::FEATURE_FLAG_BICUBIC_FILTER);
        if (m_pTemporalAntiAliasing->GetAccumulatedFrameSRV() == nullptr)
            return RADIENT_STATUS_FAILED;
    }
    else if (m_TemporalAntiAliasingEnabled)
    {
        m_pTemporalAntiAliasing->ReleaseBindings();
    }

    if (DepthOfFieldEnabled)
    {
        if (m_pDepthOfField == nullptr)
        {
            m_pDepthOfField = std::make_unique<DepthOfField>(pDevice, DepthOfField::CreateInfo{});
        }

        m_pDepthOfField->PrepareResources(pDevice,
                                          pContext,
                                          pPostFXContext,
                                          RadientPostFX::GetDepthOfFieldFeatureFlags(DepthOfFieldDesc));
        if (m_pDepthOfField->GetDepthOfFieldTextureSRV() == nullptr)
            return RADIENT_STATUS_FAILED;
    }
    else if (m_DepthOfFieldEnabled)
    {
        m_pDepthOfField->ReleaseBindings();
    }

    if (BloomEnabled)
    {
        if (m_pBloom == nullptr)
        {
            m_pBloom = std::make_unique<Bloom>(pDevice, Bloom::CreateInfo{});
        }

        m_pBloom->PrepareResources(pDevice,
                                   pContext,
                                   pPostFXContext,
                                   Bloom::FEATURE_FLAG_NONE);
        if (m_pBloom->GetBloomTextureSRV() == nullptr)
            return RADIENT_STATUS_FAILED;
    }
    else if (m_BloomEnabled)
    {
        m_pBloom->ReleaseBindings();
    }

    if (TemporalAntiAliasingEnabled &&
        (!m_TemporalAntiAliasingEnabled ||
         m_TargetVersion != Targets.GetVersion() ||
         m_TemporalAntiAliasing != TemporalAntiAliasingDesc))
    {
        m_ResetTemporalAntiAliasing = true;
    }
    if (DepthOfFieldEnabled &&
        (!m_DepthOfFieldEnabled ||
         m_TargetVersion != Targets.GetVersion() ||
         RadientPostFX::GetDepthOfFieldFeatureFlags(m_DepthOfField) != RadientPostFX::GetDepthOfFieldFeatureFlags(DepthOfFieldDesc)))
    {
        m_ResetDepthOfField = true;
    }

    m_TargetVersion               = Targets.GetVersion();
    m_Bloom                       = BloomDesc;
    m_TemporalAntiAliasing        = TemporalAntiAliasingDesc;
    m_DepthOfField                = DepthOfFieldDesc;
    m_TemporalAntiAliasingEnabled = TemporalAntiAliasingEnabled;
    m_DepthOfFieldEnabled         = DepthOfFieldEnabled;
    m_BloomEnabled                = BloomEnabled;
    return RADIENT_STATUS_OK;
}

ITextureView* RadientTesseraImageFXPipeline::GetOutputSRV() const
{
    if (m_BloomEnabled)
        return m_pBloom->GetBloomTextureSRV();
    if (m_DepthOfFieldEnabled)
        return m_pDepthOfField->GetDepthOfFieldTextureSRV();
    if (m_TemporalAntiAliasingEnabled)
        return m_pTemporalAntiAliasing->GetAccumulatedFrameSRV();

    return nullptr;
}

float2 RadientTesseraImageFXPipeline::GetCameraJitter() const noexcept
{
    return m_TemporalAntiAliasingEnabled &&
            !m_ResetTemporalAntiAliasing &&
            m_pTemporalAntiAliasing != nullptr ?
        m_pTemporalAntiAliasing->GetJitterOffset() :
        float2{};
}

RADIENT_STATUS RadientTesseraImageFXPipeline::Execute(IRenderDevice*                   pDevice,
                                                      IDeviceContext*                  pContext,
                                                      PostFXContext*                   pPostFXContext,
                                                      const RadientFrameRenderTargets& Targets,
                                                      ITextureView*                    pColorSRV,
                                                      bool                             ResetTemporalHistory)
{
    // Keep the reset pending if execution is skipped or DOF shaders are not ready.
    m_ResetDepthOfField = m_ResetDepthOfField || ResetTemporalHistory;

    if (pContext == nullptr || pPostFXContext == nullptr)
        return RADIENT_STATUS_OK;

    if (pDevice == nullptr ||
        (m_TemporalAntiAliasingEnabled && m_pTemporalAntiAliasing == nullptr) ||
        (m_DepthOfFieldEnabled && m_pDepthOfField == nullptr) ||
        (m_BloomEnabled && m_pBloom == nullptr))
    {
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    RADIENT_STATUS PostFXStatus = RADIENT_STATUS_OK;
    if (m_TemporalAntiAliasingEnabled)
    {
        if (pColorSRV == nullptr)
            return RADIENT_STATUS_OUT_OF_DATE;

        HLSL::TemporalAntiAliasingAttribs TemporalAntiAliasingAttribs =
            RadientPostFX::MakeTemporalAntiAliasingAttribs(m_TemporalAntiAliasing);
        TemporalAntiAliasingAttribs.ResetAccumulation =
            ResetTemporalHistory || m_ResetTemporalAntiAliasing;

        TemporalAntiAliasing::RenderAttributes TemporalAntiAliasingRenderAttribs;
        TemporalAntiAliasingRenderAttribs.pDevice         = pDevice;
        TemporalAntiAliasingRenderAttribs.pDeviceContext  = pContext;
        TemporalAntiAliasingRenderAttribs.pPostFXContext  = pPostFXContext;
        TemporalAntiAliasingRenderAttribs.pColorBufferSRV = pColorSRV;
        TemporalAntiAliasingRenderAttribs.pTAAAttribs     = &TemporalAntiAliasingAttribs;
        // The post-FX context retains opaque depth. TAA needs the previous frame including transparency.
        TemporalAntiAliasingRenderAttribs.pPrevDepthBufferSRV = ResetTemporalHistory ? Targets.GetDepthSRV() : Targets.GetPreviousDepthSRV();
        const POST_FX_EXECUTION_STATUS TemporalAntiAliasingStatus =
            m_pTemporalAntiAliasing->Execute(TemporalAntiAliasingRenderAttribs);
        PostFXStatus = CombineDependencyStatus(
            PostFXStatus,
            RadientPostFX::ToRadientStatus(TemporalAntiAliasingStatus));

        if (TemporalAntiAliasingStatus == POST_FX_EXECUTION_STATUS_READY)
        {
            m_ResetTemporalAntiAliasing = false;
        }

        pColorSRV = m_pTemporalAntiAliasing->GetAccumulatedFrameSRV();
        if (pColorSRV == nullptr)
            return RADIENT_STATUS_OUT_OF_DATE;
    }

    if (m_DepthOfFieldEnabled)
    {
        if (pColorSRV == nullptr)
            return RADIENT_STATUS_OUT_OF_DATE;

        HLSL::DepthOfFieldAttribs DepthOfFieldAttribs =
            RadientPostFX::MakeDepthOfFieldAttribs(m_DepthOfField);
        // Replace accumulated CoC with the current frame without clearing the history textures.
        if (m_ResetDepthOfField)
        {
            DepthOfFieldAttribs.TemporalStabilityFactor = 0.f;
        }

        DepthOfField::RenderAttributes DepthOfFieldRenderAttribs;
        DepthOfFieldRenderAttribs.pDevice                 = pDevice;
        DepthOfFieldRenderAttribs.pDeviceContext          = pContext;
        DepthOfFieldRenderAttribs.pPostFXContext          = pPostFXContext;
        DepthOfFieldRenderAttribs.pColorBufferSRV         = pColorSRV;
        DepthOfFieldRenderAttribs.pDepthBufferSRV         = Targets.GetDepthSRV();
        DepthOfFieldRenderAttribs.pDOFAttribs             = &DepthOfFieldAttribs;
        const POST_FX_EXECUTION_STATUS DepthOfFieldStatus = m_pDepthOfField->Execute(DepthOfFieldRenderAttribs);

        PostFXStatus = CombineDependencyStatus(
            PostFXStatus,
            RadientPostFX::ToRadientStatus(DepthOfFieldStatus));

        if (DepthOfFieldStatus == POST_FX_EXECUTION_STATUS_READY)
        {
            m_ResetDepthOfField = false;
        }

        pColorSRV = m_pDepthOfField->GetDepthOfFieldTextureSRV();
        if (pColorSRV == nullptr)
            return RADIENT_STATUS_OUT_OF_DATE;
    }

    if (m_BloomEnabled)
    {
        if (pColorSRV == nullptr)
            return RADIENT_STATUS_OUT_OF_DATE;

        HLSL::BloomAttribs BloomAttribs = RadientPostFX::MakeBloomAttribs(m_Bloom);

        Bloom::RenderAttributes BloomRenderAttribs;
        BloomRenderAttribs.pDevice         = pDevice;
        BloomRenderAttribs.pDeviceContext  = pContext;
        BloomRenderAttribs.pPostFXContext  = pPostFXContext;
        BloomRenderAttribs.pColorBufferSRV = pColorSRV;
        BloomRenderAttribs.pBloomAttribs   = &BloomAttribs;
        PostFXStatus                       = CombineDependencyStatus(
            PostFXStatus,
            RadientPostFX::ToRadientStatus(m_pBloom->Execute(BloomRenderAttribs)));

        if (m_pBloom->GetBloomTextureSRV() == nullptr)
            return RADIENT_STATUS_OUT_OF_DATE;
    }

    return PostFXStatus;
}

} // namespace Diligent
