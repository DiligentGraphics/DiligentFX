/*
 *  Copyright 2027 Diligent Graphics LLC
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

#include "Render/Tessera/Passes/RadientTesseraTransmissionBackgroundPass.hpp"
#include "Render/RadientFrameRenderTargets.hpp"

#include "CommonlyUsedStates.h"
#include "GraphicsTypesX.hpp"
#include "PostProcess/Common/include/PostFXMipGenerator.hpp"
#include "ShaderMacroHelper.hpp"

namespace Diligent
{

RADIENT_STATUS RadientTesseraTransmissionBackgroundPass::Prepare(const RadientRenderContext& Context,
                                                                 RadientFrameRenderTargets&  Targets,
                                                                 RADIENT_TRANSMISSION_FILTER Filter,
                                                                 bool                        AsyncCompile)
{
    const RADIENT_STATUS TargetStatus = Targets.PrepareTransmissionBackground(Context.pDevice, Filter);
    if (TargetStatus != RADIENT_STATUS_OK)
        return TargetStatus;

    const PostFXMipChain& Background = *Targets.GetTransmissionBackground();
    if (Filter == RADIENT_TRANSMISSION_FILTER_STANDARD || Background.pTexture->GetDesc().MipLevels == 1 || m_Filter.IsInitializedSRB())
        return RADIENT_STATUS_OK;

    if (!m_Filter.IsInitializedPSO())
    {
        const RenderDeviceInfo& DeviceInfo = Context.pDevice->GetDeviceInfo();
        m_Features                         = PostFXContext::QuerySupportedFeatures(DeviceInfo);

        const bool                 Async       = AsyncCompile && DeviceInfo.Features.AsyncShaderCompilation;
        const SHADER_COMPILE_FLAGS ShaderFlags = Async ? SHADER_COMPILE_FLAG_ASYNCHRONOUS : SHADER_COMPILE_FLAG_NONE;
        const PSO_CREATE_FLAGS     PSOFlags    = Async ? PSO_CREATE_FLAG_ASYNCHRONOUS : PSO_CREATE_FLAG_NONE;

        ShaderMacroHelper Macros;
        Macros.Add("SUPPORTED_SHADER_SRV", m_Features.TextureSubresourceViews);
        RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
            Context.pDevice, Context.pStateCache, "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
            SHADER_TYPE_VERTEX, {}, ShaderFlags);
        RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
            Context.pDevice, Context.pStateCache, "RadientDownsampleTransmission.psh", "DownsampleTransmissionPS",
            SHADER_TYPE_PIXEL, Macros, ShaderFlags);
        if (!VS || !PS)
            return RADIENT_STATUS_FAILED;

        PipelineResourceLayoutDescX Layout;
        Layout.AddVariable(SHADER_TYPE_PIXEL, "g_Background", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
            .AddImmutableSampler(SHADER_TYPE_PIXEL, "g_Background", Sam_LinearClamp);

        m_Filter.InitializePSO(Context.pDevice, Context.pStateCache, "Radient transmission background",
                               VS, PS, Layout, {Background.GetFormat()}, TEX_FORMAT_UNKNOWN, DSS_DisableDepth, BS_Default, false, PSOFlags);
        if (!m_Filter.IsInitializedPSO())
            return RADIENT_STATUS_FAILED;
    }

    const PIPELINE_STATE_STATUS Status = m_Filter.PSO->GetStatus();
    if (Status != PIPELINE_STATE_STATUS_READY)
        return Status == PIPELINE_STATE_STATUS_FAILED ? RADIENT_STATUS_FAILED : RADIENT_STATUS_PENDING;

    m_Filter.InitializeSRB();
    return m_Filter.IsInitializedSRB() ? RADIENT_STATUS_OK : RADIENT_STATUS_FAILED;
}

void RadientTesseraTransmissionBackgroundPass::Execute(IDeviceContext*             pContext,
                                                       ITextureView*               pColorRTV,
                                                       const PostFXMipChain&       Background,
                                                       RADIENT_TRANSMISSION_FILTER Filter) const
{
    pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->CopyTexture(CopyTextureAttribs{pColorRTV->GetTexture(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                                             Background.pTexture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION});

    const Uint32 MipLevels = Background.pTexture->GetDesc().MipLevels;
    if (MipLevels == 1)
        return;

    // Keep the background usable while the high-quality pipeline compiles asynchronously.
    if (Filter == RADIENT_TRANSMISSION_FILTER_STANDARD || !m_Filter.IsInitializedSRB())
    {
        pContext->GenerateMips(Background.GetSRV());
        return;
    }

    IShaderResourceVariable* const pSource   = m_Filter.SRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_Background");
    const PostFX::MipTarget        Targets[] = {{Background, pSource}};
    PostFX::GenerateMips(pContext, m_Features, m_Filter, MipLevels, Targets);
    pSource->Set(nullptr);
}

} // namespace Diligent
