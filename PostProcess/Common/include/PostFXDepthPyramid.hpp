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

#include <memory>
#include <vector>

#include "PostFXContext.hpp"
#include "GraphicsAccessories.hpp"

namespace Diligent
{
namespace HLSL
{
#include "Shaders/Common/public/ShaderDefinitions.fxh"
#include "Shaders/PostProcess/ScreenSpaceReflection/public/ScreenSpaceReflectionStructures.fxh"
#include "Shaders/PostProcess/ScreenSpaceAmbientOcclusion/public/ScreenSpaceAmbientOcclusionStructures.fxh"
} // namespace HLSL

// Resources for one output of a mip generation pass. SSAO filters its history
// alongside depth, using a separate, persistent chain.
struct PostFXMipChain
{
    PostFXMipChain(ITexture* pTexture, ITexture* pIntermediate, Uint32 MipLevels);

    ITextureView* GetSRV() const { return pTexture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE); }
    void          PrepareViews(Uint32 MipLevels);
    void          CopyToIntermediate(IDeviceContext* pContext, Uint32 MipLevel) const;

    RefCntAutoPtr<ITexture>                  pTexture;
    RefCntAutoPtr<ITexture>                  pIntermediate;
    std::vector<RefCntAutoPtr<ITextureView>> RTVs;
    std::vector<RefCntAutoPtr<ITextureView>> SRVs;
};

// Sequential passes share storage and mip views. Each pass supplies its own
// filtering technique and generates only the levels it needs.
class PostFXDepthPyramid
{
public:
    static std::shared_ptr<PostFXDepthPyramid> Acquire(PostFXContext& Context, TextureDesc Desc);

    ITextureView*  GetSRV() const { return m_Depth.GetSRV(); }
    TEXTURE_FORMAT GetFormat() const { return m_Depth.pTexture->GetDesc().Format; }

    enum class MipZeroMode
    {
        SampleDepth,
        CopyIfSupported,
        Reuse // The caller has already populated mip zero and its optional intermediate copy.
    };

    void Build(PostFXContext&                                Context,
               const PostFXContext::TextureOperationAttribs& Attribs,
               const PostFXRenderTechnique&                  Filter,
               ITexture*                                     pDepth,
               Uint32                                        MipLevels,
               MipZeroMode                                   Mode,
               const PostFXMipChain*                         pHistory = nullptr) const;

private:
    PostFXDepthPyramid(ITexture* pDepth, ITexture* pIntermediate, Uint32 MipLevels) :
        m_Depth{pDepth, pIntermediate, MipLevels}
    {}

    PostFXMipChain m_Depth;
};

} // namespace Diligent
