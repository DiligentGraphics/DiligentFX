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

#include "Render/Tessera/Passes/RadientTesseraOITAttenuationPass.hpp"

#include <array>

namespace Diligent
{

namespace
{

// Only the outputs accumulated by transparent shading need background attenuation.
constexpr std::array<RadientFrameRenderTargets::GBufferTarget, 4> OITBlendTargets = {
    RadientFrameRenderTargets::GBUFFER_TARGET_SCENE_COLOR,
    RadientFrameRenderTargets::GBUFFER_TARGET_BASE_COLOR,
    RadientFrameRenderTargets::GBUFFER_TARGET_MATERIAL,
    RadientFrameRenderTargets::GBUFFER_TARGET_IBL,
};

} // namespace

RADIENT_STATUS RadientTesseraOITAttenuationPass::Prepare(const PBR_Renderer& Renderer)
{
    if (Renderer.GetSettings().OITLayerCount == 0)
        return RADIENT_STATUS_UNSUPPORTED;
    if (m_pPSO != nullptr)
        return RADIENT_STATUS_OK;

    std::array<TEXTURE_FORMAT, OITBlendTargets.size()> Formats;
    for (size_t i = 0; i < OITBlendTargets.size(); ++i)
    {
        Formats[i] = RadientFrameRenderTargets::GetGBufferFormat(OITBlendTargets[i]);
    }
    Renderer.CreateApplyOITAttenuationPSO(Formats.data(), static_cast<Uint32>(Formats.size()), ~0u, TEX_FORMAT_UNKNOWN, &m_pPSO);
    return m_pPSO != nullptr ? RADIENT_STATUS_OK : RADIENT_STATUS_FAILED;
}

RADIENT_STATUS RadientTesseraOITAttenuationPass::Execute(IDeviceContext*                  pContext,
                                                         const PBR_Renderer&              Renderer,
                                                         const RadientFrameRenderTargets& Targets) const
{
    if (pContext == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    IShaderResourceBinding* const pSRB = Targets.GetOITAttenuationSRB();
    if (m_pPSO == nullptr || pSRB == nullptr)
        return RADIENT_STATUS_OUT_OF_DATE;

    std::array<ITextureView*, OITBlendTargets.size()> RTVs;
    for (size_t i = 0; i < OITBlendTargets.size(); ++i)
    {
        RTVs[i] = Targets.GetGBufferRTV(OITBlendTargets[i]);
        if (RTVs[i] == nullptr)
            return RADIENT_STATUS_OUT_OF_DATE;
    }

    // Replace the tail RTV before ApplyOITAttenuation transitions both OIT resources for sampling.
    pContext->SetRenderTargets(static_cast<Uint32>(RTVs.size()), RTVs.data(), nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Renderer.ApplyOITAttenuation(pContext, m_pPSO, pSRB);
    return RADIENT_STATUS_OK;
}

} // namespace Diligent
