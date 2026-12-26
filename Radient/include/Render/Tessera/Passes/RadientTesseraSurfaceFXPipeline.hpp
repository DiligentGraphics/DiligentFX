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

#include "Render/RadientFrameRenderTargets.hpp"
#include "RadientView.h"

#include "PostProcess/ScreenSpaceAmbientOcclusion/interface/ScreenSpaceAmbientOcclusion.hpp"
#include "PostProcess/ScreenSpaceReflection/interface/ScreenSpaceReflection.hpp"

#include <memory>

namespace Diligent
{

/// Computes reflections and ambient occlusion for composition with the scene color.
class RadientTesseraSurfaceFXPipeline
{
public:
    RADIENT_STATUS Prepare(IRenderDevice*                   pDevice,
                           IDeviceContext*                  pContext,
                           PostFXContext*                   pPostFXContext,
                           const RadientFrameRenderTargets& Targets,
                           const RadientViewDesc&           View);

    RADIENT_STATUS Execute(IRenderDevice*                   pDevice,
                           IDeviceContext*                  pContext,
                           PostFXContext*                   pPostFXContext,
                           const RadientFrameRenderTargets& Targets,
                           bool                             ResetTemporalHistory);

    bool IsEnabled() const noexcept { return m_SSR.Enabled || m_SSAO.Enabled; }

    // SSR samples the original motion vectors directly.
    bool NeedsClosestMotion() const noexcept { return m_SSAO.Enabled; }

    ITextureView* GetSSRRadianceSRV() const { return m_SSR.Enabled ? m_pSSR->GetSSRRadianceSRV() : nullptr; }
    ITextureView* GetAmbientOcclusionSRV() const { return m_SSAO.Enabled ? m_pSSAO->GetAmbientOcclusionSRV() : nullptr; }

private:
    std::unique_ptr<ScreenSpaceAmbientOcclusion> m_pSSAO;
    std::unique_ptr<ScreenSpaceReflection>       m_pSSR;

    RadientSSAODesc m_SSAO;
    RadientSSRDesc  m_SSR;

    Uint32 m_TargetVersion = ~Uint32{0};
    bool   m_ResetSSAO     = true;
};

} // namespace Diligent
