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

#include "Render/RadientFrameRenderTargets.hpp"
#include "Render/RadientPBRRenderer.hpp"

#include "Errors.hpp"

#include <array>
#include <utility>

namespace Diligent
{

static constexpr BIND_FLAGS GBufferBindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;

TEXTURE_FORMAT RadientFrameRenderTargets::GetGBufferFormat(IRenderDevice* pDevice, GBufferTarget Target) noexcept
{
    const auto SelectFormat = [pDevice](TEXTURE_FORMAT Preferred, TEXTURE_FORMAT Fallback) {
        if (pDevice == nullptr)
            return Fallback;

        const BIND_FLAGS BindFlags = pDevice->GetTextureFormatInfoExt(Preferred).BindFlags;
        return (BindFlags & GBufferBindFlags) == GBufferBindFlags ? Preferred : Fallback;
    };

    switch (Target)
    {
        case GBUFFER_TARGET_SCENE_COLOR: return TEX_FORMAT_RGBA16_FLOAT;
        case GBUFFER_TARGET_MOTION_VECTOR: return TEX_FORMAT_RG16_FLOAT;
        case GBUFFER_TARGET_NORMAL:
            // SNORM16 gives octahedral normals uniform precision across the full [-1, 1] range.
            return SelectFormat(TEX_FORMAT_RG16_SNORM, TEX_FORMAT_RG16_FLOAT);
        case GBUFFER_TARGET_SSR_RESPONSE: return TEX_FORMAT_RGBA8_UNORM;
        case GBUFFER_TARGET_REMAINING_LIGHTING:
            // R11G11B10 render target support is optional on WebGPU.
            return SelectFormat(TEX_FORMAT_R11G11B10_FLOAT, TEX_FORMAT_RGBA16_FLOAT);

        default:
            UNEXPECTED("Unexpected Radient G-buffer target");
            return TEX_FORMAT_UNKNOWN;
    }
}

const Char* RadientFrameRenderTargets::GetGBufferName(GBufferTarget Target) noexcept
{
    switch (Target)
    {
        case GBUFFER_TARGET_SCENE_COLOR: return "Radient HDR scene color";
        case GBUFFER_TARGET_MOTION_VECTOR: return "Radient motion vectors";
        case GBUFFER_TARGET_NORMAL: return "Radient normal";
        case GBUFFER_TARGET_SSR_RESPONSE: return "Radient SSR response and roughness";
        case GBUFFER_TARGET_REMAINING_LIGHTING: return "Radient remaining lighting";

        default:
            UNEXPECTED("Unexpected Radient G-buffer target");
            return "Radient G-buffer";
    }
}

RADIENT_STATUS RadientFrameRenderTargets::Prepare(IRenderDevice* pDevice, IRadientRenderTarget& Target)
{
    RadientExtent2D Size;
    Target.GetSize(Size);
    if (Size.Width == 0 || Size.Height == 0)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    m_pOutputColorRTV = Target.GetColorRTV();
    m_UseReverseDepth = pDevice != nullptr && pDevice->GetDeviceInfo().NDC.MinZ == 0.f;

    // Tessera renders depth into its own shader-readable ping-pong textures so
    // post effects can consume both the current and previous frame depths.

    if (pDevice != nullptr && m_pOutputColorRTV == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    bool TexturesNeedRecreation = false;
    for (Uint32 TargetIndex = 0; TargetIndex < GBUFFER_TARGET_COUNT; ++TargetIndex)
    {
        const GBufferTarget GBufferTargetId = static_cast<GBufferTarget>(TargetIndex);
        ITexture* const     pTexture        = m_GBuffer[TargetIndex];
        TexturesNeedRecreation |=
            pTexture == nullptr ||
            pTexture->GetDesc().Width != Size.Width ||
            pTexture->GetDesc().Height != Size.Height ||
            pTexture->GetDesc().Format != GetGBufferFormat(pDevice, GBufferTargetId);
    }
    for (ITexture* pTexture : m_Depth)
    {
        TexturesNeedRecreation |=
            pTexture == nullptr ||
            pTexture->GetDesc().Width != Size.Width ||
            pTexture->GetDesc().Height != Size.Height ||
            pTexture->GetDesc().Format != DepthFormat;
    }

    const bool RecreateGPUTextures      = pDevice != nullptr && TexturesNeedRecreation;
    const bool SizeChangedWithoutDevice = pDevice == nullptr && m_Size != Size;
    const bool UpdateTargets            = RecreateGPUTextures || SizeChangedWithoutDevice;
    if (UpdateTargets)
    {
        // Free optional storage before allocating replacement G-buffer and depth textures.
        ReleaseTransmissionBackground();
        ReleaseOITResources();
    }

    if (RecreateGPUTextures)
    {
        std::array<RefCntAutoPtr<ITexture>, GBUFFER_TARGET_COUNT> NewGBuffer;
        for (Uint32 TargetIndex = 0; TargetIndex < GBUFFER_TARGET_COUNT; ++TargetIndex)
        {
            const GBufferTarget GBufferTargetId = static_cast<GBufferTarget>(TargetIndex);

            TextureDesc Texture;
            Texture.Name      = GetGBufferName(GBufferTargetId);
            Texture.Type      = RESOURCE_DIM_TEX_2D;
            Texture.Width     = Size.Width;
            Texture.Height    = Size.Height;
            Texture.Format    = GetGBufferFormat(pDevice, GBufferTargetId);
            Texture.BindFlags = GBufferBindFlags;

            pDevice->CreateTexture(Texture, nullptr, NewGBuffer[TargetIndex].GetAddressOfEmpty());
            ITexture* const pTexture = NewGBuffer[TargetIndex];
            if (pTexture == nullptr ||
                pTexture->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET) == nullptr ||
                pTexture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) == nullptr)
            {
                return RADIENT_STATUS_FAILED;
            }
        }

        std::array<RefCntAutoPtr<ITexture>, 2> NewDepth;
        for (Uint32 DepthIndex = 0; DepthIndex < NewDepth.size(); ++DepthIndex)
        {
            TextureDesc Texture;
            Texture.Name      = DepthIndex == 0 ? "Radient depth 0" : "Radient depth 1";
            Texture.Type      = RESOURCE_DIM_TEX_2D;
            Texture.Width     = Size.Width;
            Texture.Height    = Size.Height;
            Texture.Format    = DepthFormat;
            Texture.BindFlags = BIND_DEPTH_STENCIL | BIND_SHADER_RESOURCE;

            pDevice->CreateTexture(Texture, nullptr, NewDepth[DepthIndex].GetAddressOfEmpty());
            ITexture* const pTexture = NewDepth[DepthIndex];
            if (pTexture == nullptr ||
                pTexture->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL) == nullptr ||
                pTexture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) == nullptr)
            {
                return RADIENT_STATUS_FAILED;
            }
        }

        m_GBuffer           = std::move(NewGBuffer);
        m_Depth             = std::move(NewDepth);
        m_CurrentDepth      = 0;
        m_DepthHistoryValid = false;
    }

    if (UpdateTargets)
    {
        ++m_Version;
    }

    m_Size = Size;

    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientFrameRenderTargets::PrepareTransmissionBackground(IRenderDevice* pDevice, RADIENT_TRANSMISSION_FILTER Filter)
{
    if (pDevice == nullptr || m_GBuffer[GBUFFER_TARGET_SCENE_COLOR] == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    if (!m_pTransmissionBackground)
    {
        // Both filters use the same texture and full-chain SRV, even when switching at runtime.
        TextureDesc Desc = m_GBuffer[GBUFFER_TARGET_SCENE_COLOR]->GetDesc();
        Desc.Name        = "Radient transmission background";
        Desc.MipLevels   = 0;
        Desc.MiscFlags   = MISC_TEXTURE_FLAG_GENERATE_MIPS;
        RefCntAutoPtr<ITexture> pTexture;
        pDevice->CreateTexture(Desc, nullptr, &pTexture);
        if (!pTexture || !pTexture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE))
            return RADIENT_STATUS_FAILED;

        m_pTransmissionBackground = std::make_unique<PostFXMipChain>(pTexture, nullptr, 0);
    }

    PostFXMipChain& Background = *m_pTransmissionBackground;
    const Uint32    MipLevels  = Background.pTexture->GetDesc().MipLevels;
    if (Filter == RADIENT_TRANSMISSION_FILTER_HIGH_QUALITY && MipLevels > 1 && Background.RTVs.empty())
    {
        if (!pDevice->GetDeviceInfo().Features.TextureSubresourceViews)
        {
            TextureDesc Desc = Background.pTexture->GetDesc();
            Desc.Name        = "Radient transmission mip input";
            Desc.MiscFlags   = MISC_TEXTURE_FLAG_NONE;
            Desc.BindFlags   = BIND_SHADER_RESOURCE;
            pDevice->CreateTexture(Desc, nullptr, &Background.pIntermediate);
            if (!Background.pIntermediate)
                return RADIENT_STATUS_FAILED;
        }
        Background.PrepareViews(MipLevels);
    }
    return RADIENT_STATUS_OK;
}

ITextureView* RadientFrameRenderTargets::GetTransmissionBackgroundSRV() const
{
    return m_pTransmissionBackground ? m_pTransmissionBackground->GetSRV() : nullptr;
}

RADIENT_STATUS RadientFrameRenderTargets::PrepareOIT(const RadientPBRRenderer& Renderer)
{
    if (Renderer.GetSettings().OITLayerCount == 0)
        return RADIENT_STATUS_UNSUPPORTED;

    if (m_OIT)
        return RADIENT_STATUS_OK;

    IBuffer* const pFrameAttribs = Renderer.GetFrameAttribsCB();
    if (pFrameAttribs == nullptr || m_Depth[0] == nullptr ||
        m_Depth[0]->GetDesc().Width != m_Size.Width ||
        m_Depth[0]->GetDesc().Height != m_Size.Height)
    {
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    PBR_Renderer::OITResources OIT = Renderer.CreateOITResources(m_Size.Width, m_Size.Height);
    if (!OIT ||
        OIT.Layers->GetDefaultView(BUFFER_VIEW_UNORDERED_ACCESS) == nullptr ||
        OIT.Layers->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE) == nullptr ||
        OIT.Tail->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET) == nullptr ||
        OIT.Tail->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) == nullptr)
    {
        return RADIENT_STATUS_FAILED;
    }

    RefCntAutoPtr<IShaderResourceBinding> pClearLayersSRB;
    Renderer.CreateClearOITLayersSRB(pFrameAttribs, OIT.Layers, &pClearLayersSRB);
    if (pClearLayersSRB == nullptr)
        return RADIENT_STATUS_FAILED;

    RefCntAutoPtr<IShaderResourceBinding> pAttenuationSRB;
    Renderer.CreateApplyOITAttenuationSRB(pFrameAttribs, OIT.Layers, OIT.Tail, &pAttenuationSRB);
    if (pAttenuationSRB == nullptr)
        return RADIENT_STATUS_FAILED;

    std::array<RefCntAutoPtr<IShaderResourceBinding>, 2> Bindings;

    const bool SampleOITDepth = Renderer.GetDevice()->GetDeviceInfo().IsWebGPUDevice();
    if (SampleOITDepth)
    {
        // WebGPU samples opaque depth in the shader, so each depth texture needs its own SRB.
        for (Uint32 Index = 0; Index < Bindings.size(); ++Index)
        {
            ITextureView* const pDepthSRV = m_Depth[Index]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
            Renderer.CreateRWOITLayersSRB(OIT.Layers, pDepthSRV, Bindings[Index].GetAddressOfEmpty());
            if (Bindings[Index] == nullptr)
                return RADIENT_STATUS_FAILED;
        }
    }
    else
    {
        // Hardware depth testing lets both slots share an SRB.
        Renderer.CreateRWOITLayersSRB(OIT.Layers, nullptr, Bindings[0].GetAddressOfEmpty());
        if (Bindings[0] == nullptr)
            return RADIENT_STATUS_FAILED;

        Bindings[1] = Bindings[0];
    }

    m_OIT                = std::move(OIT);
    m_pClearOITLayersSRB = std::move(pClearLayersSRB);
    m_pOITAttenuationSRB = std::move(pAttenuationSRB);
    m_RWOITLayersSRBs    = std::move(Bindings);
    m_SampleOITDepth     = SampleOITDepth;
    return RADIENT_STATUS_OK;
}

void RadientFrameRenderTargets::ReleaseOITResources()
{
    m_pClearOITLayersSRB.Release();
    m_pOITAttenuationSRB.Release();
    m_RWOITLayersSRBs = {};
    m_OIT             = {};
    m_SampleOITDepth  = false;
}

RADIENT_STATUS RadientFrameRenderTargets::BindAndClearGBuffer(IDeviceContext* pContext, const RadientFloat4& ClearColor) const
{
    if (pContext == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    std::array<ITextureView*, GBUFFER_TARGET_COUNT> GBufferRTVs{};
    for (Uint32 TargetIndex = 0; TargetIndex < GBUFFER_TARGET_COUNT; ++TargetIndex)
    {
        GBufferRTVs[TargetIndex] = GetGBufferRTV(static_cast<GBufferTarget>(TargetIndex));
        if (GBufferRTVs[TargetIndex] == nullptr)
            return RADIENT_STATUS_OUT_OF_DATE;
    }

    ITextureView* const pDepthDSV = GetDepthDSV();
    if (pDepthDSV == nullptr)
        return RADIENT_STATUS_OUT_OF_DATE;

    pContext->SetRenderTargets(GBUFFER_TARGET_COUNT,
                               GBufferRTVs.data(),
                               pDepthDSV,
                               RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    // Scene-color alpha accumulates opacity over the background.
    const float     SceneColorClear[] = {ClearColor.x, ClearColor.y, ClearColor.z, ClearColor.w};
    constexpr float GBufferClear[]    = {0.f, 0.f, 0.f, 0.f};
    for (Uint32 TargetIndex = 0; TargetIndex < GBUFFER_TARGET_COUNT; ++TargetIndex)
    {
        pContext->ClearRenderTarget(
            GBufferRTVs[TargetIndex],
            TargetIndex == GBUFFER_TARGET_SCENE_COLOR ? SceneColorClear : GBufferClear,
            RESOURCE_STATE_TRANSITION_MODE_VERIFY);
    }
    pContext->ClearDepthStencil(pDepthDSV,
                                CLEAR_DEPTH_FLAG,
                                m_UseReverseDepth ? 0.f : 1.f,
                                0,
                                RESOURCE_STATE_TRANSITION_MODE_VERIFY);
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientFrameRenderTargets::BindAndClearOITLayers(IDeviceContext* pContext, const PBR_Renderer& Renderer) const
{
    if (pContext == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (!m_OIT || m_pClearOITLayersSRB == nullptr || GetRWOITLayersSRB() == nullptr)
        return RADIENT_STATUS_OUT_OF_DATE;

    ITextureView*       pTailRTV  = m_OIT.Tail->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    ITextureView* const pDepthDSV = GetOITDepthDSV();
    if (pTailRTV == nullptr || (!m_SampleOITDepth && pDepthDSV == nullptr))
        return RADIENT_STATUS_OUT_OF_DATE;

    pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Renderer.ClearOITLayers(pContext, m_pClearOITLayersSRB, m_Size.Width, m_Size.Height);
    pContext->SetRenderTargets(1, &pTailRTV, pDepthDSV, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    // An empty tail has zero fragments and full transmittance.
    constexpr float ClearTail[] = {0.f, 0.f, 0.f, 1.f};
    pContext->ClearRenderTarget(pTailRTV, ClearTail, RESOURCE_STATE_TRANSITION_MODE_VERIFY);
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientFrameRenderTargets::BindColorAndDepth(IDeviceContext* pContext, ITextureView* pColorRTV, bool WriteMotionVectors) const
{
    if (pContext == nullptr || pColorRTV == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    ITextureView*       RTVs[]    = {pColorRTV, GetGBufferRTV(GBUFFER_TARGET_MOTION_VECTOR)};
    ITextureView* const pDepthDSV = GetDepthDSV();
    if (pDepthDSV == nullptr || (WriteMotionVectors && RTVs[1] == nullptr))
        return RADIENT_STATUS_OUT_OF_DATE;

    pContext->SetRenderTargets(WriteMotionVectors ? 2 : 1, RTVs, pDepthDSV, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    return RADIENT_STATUS_OK;
}

void RadientFrameRenderTargets::CommitFrame() noexcept
{
    m_DepthHistoryValid = true;
    m_CurrentDepth ^= 1u;
}

const RadientExtent2D& RadientFrameRenderTargets::GetSize() const
{
    return m_Size;
}

Uint32 RadientFrameRenderTargets::GetVersion() const
{
    return m_Version;
}

ITextureView* RadientFrameRenderTargets::GetGBufferRTV(GBufferTarget Target) const
{
    const Uint32 TargetIndex = static_cast<Uint32>(Target);
    if (TargetIndex >= GBUFFER_TARGET_COUNT || m_GBuffer[TargetIndex] == nullptr)
        return nullptr;

    return m_GBuffer[TargetIndex]->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
}

ITextureView* RadientFrameRenderTargets::GetGBufferSRV(GBufferTarget Target) const
{
    const Uint32 TargetIndex = static_cast<Uint32>(Target);
    if (TargetIndex >= GBUFFER_TARGET_COUNT || m_GBuffer[TargetIndex] == nullptr)
        return nullptr;

    return m_GBuffer[TargetIndex]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
}

ITextureView* RadientFrameRenderTargets::GetSceneColorRTV() const
{
    return GetGBufferRTV(GBUFFER_TARGET_SCENE_COLOR);
}

ITextureView* RadientFrameRenderTargets::GetSceneColorSRV() const
{
    return GetGBufferSRV(GBUFFER_TARGET_SCENE_COLOR);
}

ITextureView* RadientFrameRenderTargets::GetOutputColorRTV() const
{
    return m_pOutputColorRTV;
}

ITextureView* RadientFrameRenderTargets::GetDepthDSV() const
{
    return m_Depth[m_CurrentDepth] != nullptr ?
        m_Depth[m_CurrentDepth]->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL) :
        nullptr;
}

ITextureView* RadientFrameRenderTargets::GetDepthSRV() const
{
    return m_Depth[m_CurrentDepth] != nullptr ?
        m_Depth[m_CurrentDepth]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) :
        nullptr;
}

ITextureView* RadientFrameRenderTargets::GetPreviousDepthSRV() const
{
    const Uint32 PreviousDepth = m_DepthHistoryValid ? m_CurrentDepth ^ 1u : m_CurrentDepth;
    return m_Depth[PreviousDepth] != nullptr ?
        m_Depth[PreviousDepth]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) :
        nullptr;
}

} // namespace Diligent
