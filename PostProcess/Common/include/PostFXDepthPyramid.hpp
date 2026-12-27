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

namespace PostFX
{

inline void CreateMipViews(ITexture*                                 pTexture,
                           Uint32                                    MipLevels,
                           bool                                      CreateSRVs,
                           std::vector<RefCntAutoPtr<ITextureView>>& RTVs,
                           std::vector<RefCntAutoPtr<ITextureView>>& SRVs)
{
    RTVs.clear();
    SRVs.clear();
    RTVs.resize(MipLevels);
    if (CreateSRVs)
    {
        SRVs.resize(MipLevels);
    }

    for (Uint32 MipLevel = 0; MipLevel < MipLevels; ++MipLevel)
    {
        TextureViewDesc ViewDesc;
        ViewDesc.ViewType        = TEXTURE_VIEW_RENDER_TARGET;
        ViewDesc.MostDetailedMip = MipLevel;
        ViewDesc.NumMipLevels    = 1;
        pTexture->CreateView(ViewDesc, &RTVs[MipLevel]);

        if (CreateSRVs)
        {
            ViewDesc.ViewType = TEXTURE_VIEW_SHADER_RESOURCE;
            pTexture->CreateView(ViewDesc, &SRVs[MipLevel]);
        }
    }
}

// SSR and SSAO run sequentially and each rebuilds its own pyramid from mip zero.
// Use the same allocation regardless of preparation order, but only create views
// for the levels the current effect generates.
inline bool PrepareDepthPyramid(PostFXContext&                            Context,
                                TextureDesc                               Desc,
                                ResourceRegistry&                         Resources,
                                Uint32                                    DepthId,
                                Uint32                                    IntermediateId,
                                std::vector<RefCntAutoPtr<ITextureView>>& RTVs,
                                std::vector<RefCntAutoPtr<ITextureView>>& SRVs)
{
    const Uint32                    MaxMipLevels = ComputeMipLevelsCount(Desc.Width, Desc.Height);
    const Uint32                    MipLevels    = std::min(Desc.MipLevels, MaxMipLevels);
    const PostFXContext::FrameDesc& Frame        = Context.GetFrameDesc();
    Desc.BindFlags                               = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    Desc.MipLevels                               = MipLevels;
    if (Desc.Width == Frame.Width && Desc.Height == Frame.Height && Desc.Format == TEX_FORMAT_R32_FLOAT)
    {
        constexpr Uint32 SharedMipCount = 1 + std::max({SSR_DEPTH_HIERARCHY_MAX_MIP, SSAO_DEPTH_PREFILTERED_MAX_MIP, SSAO_DEPTH_HISTORY_CONVOLUTED_MAX_MIP});
        Desc.MipLevels                  = std::min(SharedMipCount, MaxMipLevels);
    }

    PostFXTextureCache&           Cache  = Context.GetTextureCache();
    const RefCntAutoPtr<ITexture> pDepth = Cache.GetTexture(Desc);
    if (!pDepth)
        return false;

    const bool SubresourceViews = Context.GetSupportedFeatures().TextureSubresourceViews;
    if (!SubresourceViews)
    {
        // Without per-mip SRVs, read from a separate copy while writing the next mip.
        Desc.Name                                   = "PostFX::DepthPyramidIntermediate";
        const RefCntAutoPtr<ITexture> pIntermediate = Cache.GetTexture(Desc, 1);
        if (!pIntermediate)
            return false;
        Resources.Insert(IntermediateId, pIntermediate);
    }

    Resources.Insert(DepthId, pDepth);
    CreateMipViews(pDepth, MipLevels, SubresourceViews, RTVs, SRVs);
    return true;
}

} // namespace PostFX
} // namespace Diligent
