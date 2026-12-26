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

#include "Render/Tessera/Passes/RadientTesseraCompositionPass.hpp"
#include "Render/Tessera/Passes/RadientTesseraImageFXPipeline.hpp"
#include "Render/Tessera/Passes/RadientTesseraSurfaceFXPipeline.hpp"

#include "PostProcess/Common/interface/PostFXContext.hpp"

#include <memory>

namespace Diligent
{

class RadientPBRRenderer;

/// Coordinates surface effects, image effects and composition for one Tessera view.
class RadientTesseraPostFX
{
public:
    explicit RadientTesseraPostFX(RadientTesseraCompositionPass::PSOCache& Cache) noexcept :
        m_SurfaceCompositionPass{RadientTesseraCompositionPass::Output::IntermediateHDR, Cache},
        m_FinalCompositionPass{RadientTesseraCompositionPass::Output::Final, Cache}
    {}

    RADIENT_STATUS Prepare(IRenderDevice*                   pDevice,
                           IDeviceContext*                  pDeviceContext,
                           const RadientFrameRenderTargets& FrameTargets,
                           const RadientViewDesc&           View,
                           const RadientPBRRenderer&        Renderer,
                           Uint32                           FrameIndex,
                           float                            TransitionDuration,
                           bool                             HasTransparentDrawables);

    RADIENT_STATUS ExecuteSurfaceFX(IRenderDevice*                   pDevice,
                                    IDeviceContext*                  pDeviceContext,
                                    const RadientFrameRenderTargets& FrameTargets,
                                    bool                             ResetTemporalHistory);

    RADIENT_STATUS ExecuteImageFX(IRenderDevice*                   pDevice,
                                  IDeviceContext*                  pDeviceContext,
                                  const RadientFrameRenderTargets& FrameTargets,
                                  bool                             ResetTemporalHistory,
                                  bool                             DepthAndMotionChanged);

    /// Transparent geometry blends directly into the HDR result of surface composition.
    ITextureView* GetComposedColorRTV() const
    {
        return m_UseIntermediateColor ? m_SurfaceCompositionPass.GetComposedColorRTV() : nullptr;
    }

    float2 GetCameraJitter() const noexcept { return m_ImagePipeline.GetCameraJitter(); }

private:
    RADIENT_STATUS PrepareContext(IRenderDevice*                   pDevice,
                                  IDeviceContext*                  pDeviceContext,
                                  IBuffer*                         pFrameAttribs,
                                  const RadientViewDesc&           View,
                                  const RadientFrameRenderTargets& FrameTargets,
                                  Uint32                           FrameIndex,
                                  float                            TransitionDuration);

    RADIENT_STATUS PrepareComposition(IRenderDevice*                   pDevice,
                                      IDeviceContext*                  pDeviceContext,
                                      const RadientFrameRenderTargets& FrameTargets,
                                      const RadientViewDesc&           View,
                                      const RadientPBRRenderer&        Renderer,
                                      bool                             HasTransparentDrawables);

    void EnsureResources(IDeviceContext*                  pDeviceContext,
                         const RadientFrameRenderTargets& FrameTargets,
                         PostFXContext::RESOURCE_FLAGS    Resources,
                         ITextureView*                    pPrevDepthSRV = nullptr);

    // Keep cached pipelines when effects are disabled. Expose only a context prepared for this frame.
    PostFXContext* GetActiveContext() const { return m_ContextRequired ? m_pContext.get() : nullptr; }

private:
    std::unique_ptr<PostFXContext>  m_pContext;
    bool                            m_ContextRequired  = false;
    PostFXContext::RESOURCE_FLAGS   m_SurfaceResources = PostFXContext::RESOURCE_NONE;
    PostFXContext::RESOURCE_FLAGS   m_ImageResources   = PostFXContext::RESOURCE_NONE;
    RadientTesseraSurfaceFXPipeline m_SurfacePipeline;
    RadientTesseraCompositionPass   m_SurfaceCompositionPass;
    RadientTesseraImageFXPipeline   m_ImagePipeline;
    RadientTesseraCompositionPass   m_FinalCompositionPass;
    bool                            m_UseIntermediateColor  = false;
    bool                            m_HasOpaqueDepthHistory = false;
};

} // namespace Diligent
