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
    // scene depth available for other filters, including history convolution.
    const bool          FullResolution = Desc.Width == Frame.Width && Desc.Height == Frame.Height;
    ITextureView* const pMipZeroRTV    = Depth.Chain.RTVs[0];
    const DepthBase     Base{pContext, pDepthSRV->GetUniqueID(), pMipZeroRTV->GetUniqueID()};
    const bool          ReuseDepth = FullResolution &&
        m_Base.pContext == Base.pContext &&
        m_Base.SourceViewId == Base.SourceViewId &&
        m_Base.MipZeroViewId == Base.MipZeroViewId;

    if (!ReuseDepth)
    {
        // A native copy cannot convert packed or lower-precision depth to R32_FLOAT.
        if (Features.CopyDepthToColor && pDepthSRV->GetDesc().Format == Desc.Format)
        {
            pContext->CopyTexture({pDepthSRV->GetTexture(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                                   Depth.Chain.pTexture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION});
        }
        else
        {
            PostFX.CopyTextureDepth({pDevice, nullptr, pContext}, pDepthSRV, pMipZeroRTV);
        }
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

    if (FullResolution)
    {
        m_Base = Base;
    }
}

} // namespace Diligent
