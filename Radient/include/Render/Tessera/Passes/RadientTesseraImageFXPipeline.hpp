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

#include "PostProcess/Bloom/interface/Bloom.hpp"
#include "PostProcess/Common/interface/PostFXContext.hpp"
#include "PostProcess/DepthOfField/interface/DepthOfField.hpp"
#include "PostProcess/TemporalAntiAliasing/interface/TemporalAntiAliasing.hpp"

#include <memory>

namespace Diligent
{

/// Applies temporal anti-aliasing, depth of field and bloom to an HDR color image.
class RadientTesseraImageFXPipeline
{
public:
    RADIENT_STATUS Prepare(IRenderDevice*                   pDevice,
                           IDeviceContext*                  pContext,
                           PostFXContext*                   pPostFXContext,
                           const RadientFrameRenderTargets& Targets,
                           const RadientViewDesc&           View);

    /// Applies the enabled effects to pColorSRV. Retrieve the result with GetOutputSRV().
    RADIENT_STATUS Execute(IRenderDevice*                   pDevice,
                           IDeviceContext*                  pContext,
                           PostFXContext*                   pPostFXContext,
                           const RadientFrameRenderTargets& Targets,
                           ITextureView*                    pColorSRV,
                           bool                             ResetTemporalHistory);

    /// Returns the last enabled effect's output, or null when no image effects are enabled.
    ITextureView* GetOutputSRV() const;

    float2 GetCameraJitter() const noexcept;

    bool NeedsReprojectedDepth() const noexcept { return m_TemporalAntiAliasingEnabled; }
    bool NeedsClosestMotion() const noexcept { return m_TemporalAntiAliasingEnabled || (m_DepthOfFieldEnabled && m_DepthOfField.TemporalSmoothing); }

private:
    std::unique_ptr<TemporalAntiAliasing> m_pTemporalAntiAliasing;
    std::unique_ptr<DepthOfField>         m_pDepthOfField;
    std::unique_ptr<Bloom>                m_pBloom;

    RadientBloomDesc                m_Bloom;
    RadientTemporalAntiAliasingDesc m_TemporalAntiAliasing;
    RadientDepthOfFieldDesc         m_DepthOfField;

    bool   m_TemporalAntiAliasingEnabled = false;
    bool   m_DepthOfFieldEnabled         = false;
    bool   m_BloomEnabled                = false;
    bool   m_ResetTemporalAntiAliasing   = true;
    bool   m_ResetDepthOfField           = true;
    Uint32 m_TargetVersion               = ~Uint32{0};
};

} // namespace Diligent
