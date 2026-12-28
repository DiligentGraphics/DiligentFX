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

#include "PostFXDepthPyramidBuilder.hpp"
#include "PostProcess/Common/include/PostFXMipGenerator.hpp"

namespace Diligent
{

bool PostFXDepthPyramidBuilder::IsMipZeroReady(IDeviceContext* pContext, ITextureView* pDepthSRV, ITextureView* pMipZeroRTV) const
{
    return m_Base.pContext == pContext &&
        m_Base.SourceViewId == pDepthSRV->GetUniqueID() &&
        m_Base.MipZeroViewId == pMipZeroRTV->GetUniqueID();
}

void PostFXDepthPyramidBuilder::MarkMipZeroReady(IDeviceContext* pContext, ITextureView* pDepthSRV, ITextureView* pMipZeroRTV)
{
    m_Base = {pContext, pDepthSRV->GetUniqueID(), pMipZeroRTV->GetUniqueID()};
}

ITextureView* PostFXDepthPyramidBuilder::GetPendingMipZeroRTV(PostFXContext& PostFX, IDeviceContext* pContext, ITextureView* pDepthSRV) const
{
    // Without per-mip SRVs, Build must also populate the intermediate sampling texture.
    if (!PostFX.GetSupportedFeatures().TextureSubresourceViews)
        return nullptr;

    // Only the effect owns the pyramid. A request for all resources must not allocate one.
    const PostFXContext::FrameDesc&       Frame = PostFX.GetFrameDesc();
    const TextureDesc                     Desc{"PostFX::DepthPyramid", RESOURCE_DIM_TEX_2D, Frame.Width, Frame.Height, 1, TEX_FORMAT_R32_FLOAT};
    const std::shared_ptr<PostFXMipChain> pChain = PostFX.GetMipChainCache().Find(Desc);
    if (!pChain || pChain->RTVs.empty() || pChain->pTexture == pDepthSRV->GetTexture() || IsMipZeroReady(pContext, pDepthSRV, pChain->RTVs[0]))
        return nullptr;

    return pChain->RTVs[0];
}

static void CopyMipZero(PostFXContext& PostFX, IRenderDevice* pDevice, IDeviceContext* pContext, ITextureView* pDepthSRV, ITextureView* pMipZeroRTV)
{
    // A native copy cannot convert depth formats or apply the source view's component mapping.
    const TextureViewDesc& SrcDesc = pDepthSRV->GetDesc();
    if (PostFX.GetSupportedFeatures().CopyDepthToColor &&
        SrcDesc.Format == pMipZeroRTV->GetDesc().Format &&
        SrcDesc.Swizzle == TextureComponentMapping::Identity())
    {
        CopyTextureAttribs Copy{pDepthSRV->GetTexture(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                                pMipZeroRTV->GetTexture(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
        Copy.SrcMipLevel = SrcDesc.MostDetailedMip;
        Copy.SrcSlice    = SrcDesc.FirstArraySlice;
        pContext->CopyTexture(Copy);
    }
    else
    {
        PostFX.CopyTextureDepth({pDevice, nullptr, pContext}, pDepthSRV, pMipZeroRTV);
    }
}

void PostFXDepthPyramidBuilder::PrepareMipZero(PostFXContext& PostFX, IDeviceContext* pContext, ITextureView* pDepthSRV)
{
    PrepareMipZero(PostFX, pContext, pDepthSRV, [&](ITextureView* pMipZeroRTV) {
        if (pMipZeroRTV != nullptr)
        {
            CopyMipZero(PostFX, PostFX.GetMipChainCache().GetDevice(), pContext, pDepthSRV, pMipZeroRTV);
        }
    });
}

void PostFXDepthPyramidBuilder::Build(PostFXContext&               PostFX,
                                      IRenderDevice*               pDevice,
                                      IDeviceContext*              pContext,
                                      ITextureView*                pDepthSRV,
                                      const PostFXRenderTechnique& Filter,
                                      Uint32                       MipCount,
                                      const Target&                Depth,
                                      const Target*                pFirstTarget)
{
    if (MipCount == 0 || Depth.Chain.RTVs.empty() || (pFirstTarget != nullptr && pFirstTarget->Chain.RTVs.empty()))
        return;

    const PostFXContext::SupportedDeviceFeatures& Features = PostFX.GetSupportedFeatures();
    const PostFXContext::FrameDesc&               Frame    = PostFX.GetFrameDesc();
    const TextureDesc&                            Desc     = Depth.Chain.pTexture->GetDesc();

    // Reduced-resolution depth may be regenerated between builds. Keep the full-resolution
    // scene depth available for other filters. A null source explicitly reuses the current base.
    const bool          FullResolution = Desc.Width == Frame.Width && Desc.Height == Frame.Height;
    ITextureView* const pMipZeroRTV    = Depth.Chain.RTVs[0];
    const bool          ReuseDepth     = pDepthSRV == nullptr || (FullResolution && IsMipZeroReady(pContext, pDepthSRV, pMipZeroRTV));

    if (!ReuseDepth)
    {
        CopyMipZero(PostFX, pDevice, pContext, pDepthSRV, pMipZeroRTV);
    }

    const PostFX::MipTarget DepthTarget{Depth.Chain, Depth.pSource, ReuseDepth};
    if (pFirstTarget != nullptr)
    {
        const PostFX::MipTarget Targets[] = {
            {pFirstTarget->Chain, pFirstTarget->pSource},
            DepthTarget};
        PostFX::GenerateMips(pContext, Features, Filter, MipCount, Targets);
    }
    else
    {
        const PostFX::MipTarget Targets[] = {DepthTarget};
        PostFX::GenerateMips(pContext, Features, Filter, MipCount, Targets);
    }

    if (FullResolution && !ReuseDepth)
    {
        MarkMipZeroReady(pContext, pDepthSRV, pMipZeroRTV);
    }
}

} // namespace Diligent
