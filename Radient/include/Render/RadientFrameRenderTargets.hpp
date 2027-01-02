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

#pragma once

#include "RadientRenderTarget.h"
#include "RadientTypes.h"
#include "RadientView.h"
#include "PBR_Renderer.hpp"
#include "PostFXMipChain.hpp"
#include "RefCntAutoPtr.hpp"

#include <array>
#include <memory>

namespace Diligent
{

class RadientPBRRenderer;

/// Owns the view's G-buffer, depth history, and optional transmission and OIT resources.
/// References the external output target supplied by the view.
class RadientFrameRenderTargets
{
public:
    enum GBufferTarget : Uint32
    {
        GBUFFER_TARGET_SCENE_COLOR,
        GBUFFER_TARGET_MOTION_VECTOR,
        GBUFFER_TARGET_NORMAL,
        GBUFFER_TARGET_SSR_RESPONSE,
        GBUFFER_TARGET_REMAINING_LIGHTING,
        GBUFFER_TARGET_COUNT
    };

    static constexpr TEXTURE_FORMAT DepthFormat = TEX_FORMAT_D32_FLOAT;

    static TEXTURE_FORMAT GetGBufferFormat(IRenderDevice* pDevice, GBufferTarget Target) noexcept;
    static const Char*    GetGBufferName(GBufferTarget Target) noexcept;

    RADIENT_STATUS Prepare(IRenderDevice* pDevice, IRadientRenderTarget& Target);

    /// Allocates the mipmapped HDR background on demand after Prepare().
    RADIENT_STATUS        PrepareTransmissionBackground(IRenderDevice* pDevice, RADIENT_TRANSMISSION_FILTER Filter);
    void                  ReleaseTransmissionBackground() { m_pTransmissionBackground.reset(); }
    const PostFXMipChain* GetTransmissionBackground() const { return m_pTransmissionBackground.get(); }
    ITextureView*         GetTransmissionBackgroundSRV() const;

    /// Allocates OIT resources on demand after Prepare(), using the view's PBR renderer.
    RADIENT_STATUS                    PrepareOIT(const RadientPBRRenderer& Renderer);
    const PBR_Renderer::OITResources& GetOITResources() const { return m_OIT; }
    IShaderResourceBinding*           GetRWOITLayersSRB() const { return m_RWOITLayersSRBs[m_CurrentDepth]; }
    IShaderResourceBinding*           GetOITAttenuationSRB() const { return m_pOITAttenuationSRB; }

    RADIENT_STATUS BindAndClearGBuffer(IDeviceContext* pContext, const RadientFloat4& ClearColor) const;
    RADIENT_STATUS BindAndClearOITLayers(IDeviceContext* pContext, const PBR_Renderer& Renderer) const;
    RADIENT_STATUS BindColorAndDepth(IDeviceContext* pContext, ITextureView* pColorRTV, bool WriteMotionVectors) const;
    void           CommitFrame() noexcept;

    const RadientExtent2D& GetSize() const;
    Uint32                 GetVersion() const;
    bool                   GetUseReverseDepth() const { return m_UseReverseDepth; }

    ITextureView* GetGBufferRTV(GBufferTarget Target) const;
    ITextureView* GetGBufferSRV(GBufferTarget Target) const;
    ITextureView* GetSceneColorRTV() const;
    ITextureView* GetSceneColorSRV() const;
    ITextureView* GetOutputColorRTV() const;
    ITextureView* GetDepthDSV() const;
    ITextureView* GetOITDepthDSV() const { return m_SampleOITDepth ? nullptr : GetDepthDSV(); }
    ITextureView* GetDepthSRV() const;
    ITextureView* GetPreviousDepthSRV() const;

private:
    void ReleaseOITResources();

    RadientExtent2D m_Size;
    Uint32          m_Version = 0;

    std::array<RefCntAutoPtr<ITexture>, GBUFFER_TARGET_COUNT> m_GBuffer;
    std::array<RefCntAutoPtr<ITexture>, 2>                    m_Depth;
    std::unique_ptr<PostFXMipChain>                           m_pTransmissionBackground;

    PBR_Renderer::OITResources                           m_OIT;
    RefCntAutoPtr<IShaderResourceBinding>                m_pClearOITLayersSRB;
    RefCntAutoPtr<IShaderResourceBinding>                m_pOITAttenuationSRB;
    std::array<RefCntAutoPtr<IShaderResourceBinding>, 2> m_RWOITLayersSRBs;

    ITextureView* m_pOutputColorRTV   = nullptr;
    Uint32        m_CurrentDepth      = 0;
    bool          m_DepthHistoryValid = false;
    bool          m_UseReverseDepth   = false;
    bool          m_SampleOITDepth    = false;
};

} // namespace Diligent
