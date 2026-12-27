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

#include "PostProcess/Common/include/PostFXDepthPyramid.hpp"
#include "GraphicsTypesX.hpp"

namespace Diligent
{

PostFXMipChain::PostFXMipChain(ITexture* _pTexture, ITexture* _pIntermediate, Uint32 MipLevels) :
    pTexture{_pTexture},
    pIntermediate{_pIntermediate}
{
    PrepareViews(MipLevels);
}

void PostFXMipChain::PrepareViews(Uint32 MipLevels)
{
    MipLevels             = std::min(MipLevels, pTexture->GetDesc().MipLevels);
    const Uint32 FirstMip = static_cast<Uint32>(RTVs.size());
    if (FirstMip >= MipLevels)
        return;

    RTVs.resize(MipLevels);
    if (!pIntermediate)
    {
        SRVs.resize(MipLevels);
    }

    for (Uint32 Mip = FirstMip; Mip < MipLevels; ++Mip)
    {
        TextureViewDesc View;
        View.ViewType        = TEXTURE_VIEW_RENDER_TARGET;
        View.MostDetailedMip = Mip;
        View.NumMipLevels    = 1;
        pTexture->CreateView(View, &RTVs[Mip]);

        if (!pIntermediate)
        {
            View.ViewType = TEXTURE_VIEW_SHADER_RESOURCE;
            pTexture->CreateView(View, &SRVs[Mip]);
        }
    }
}

void PostFXMipChain::CopyToIntermediate(IDeviceContext* pContext, Uint32 MipLevel) const
{
    if (!pIntermediate)
        return;

    CopyTextureAttribs Copy{pTexture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                            pIntermediate, RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
    Copy.SrcMipLevel = Copy.DstMipLevel = MipLevel;
    pContext->CopyTexture(Copy);
}

std::shared_ptr<PostFXDepthPyramid> PostFXDepthPyramid::Acquire(PostFXContext& Context, TextureDesc Desc)
{
    const Uint32                    RequestedMips = Desc.MipLevels;
    const PostFXContext::FrameDesc& Frame         = Context.GetFrameDesc();
    const bool                      Shared        = Desc.Width == Frame.Width && Desc.Height == Frame.Height && Desc.Format == TEX_FORMAT_R32_FLOAT;
    if (Shared)
    {
        // Allocate the longer chain even when the effect requesting fewer levels prepares first.
        Desc.MipLevels = 1 + std::max({SSR_DEPTH_HIERARCHY_MAX_MIP, SSAO_DEPTH_PREFILTERED_MAX_MIP, SSAO_DEPTH_HISTORY_CONVOLUTED_MAX_MIP});
    }
    Desc.MipLevels = std::min(Desc.MipLevels, ComputeMipLevelsCount(Desc.Width, Desc.Height));
    Desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;

    PostFXTextureCache&           Cache  = Context.GetTextureCache();
    const RefCntAutoPtr<ITexture> pDepth = Cache.GetTexture(Desc);
    if (!pDepth)
        return {};

    if (Shared)
    {
        // A cache reset can replace the texture without changing the dimensions.
        std::shared_ptr<PostFXDepthPyramid> pExisting = Context.m_pDepthPyramid.lock();
        if (pExisting && pExisting->m_Depth.pTexture == pDepth)
        {
            // Only create views for the extra levels when SSR needs them.
            pExisting->m_Depth.PrepareViews(RequestedMips);
            return pExisting;
        }
    }

    RefCntAutoPtr<ITexture> pIntermediate;
    if (!Context.GetSupportedFeatures().TextureSubresourceViews)
    {
        // Without per-mip SRVs, sample a separate copy while writing the next level.
        Desc.Name     = "PostFX::DepthPyramidIntermediate";
        pIntermediate = Cache.GetTexture(Desc, 1);
        if (!pIntermediate)
            return {};
    }

    std::shared_ptr<PostFXDepthPyramid> pPyramid{new PostFXDepthPyramid{pDepth, pIntermediate, RequestedMips}};
    if (Shared)
    {
        Context.m_pDepthPyramid = pPyramid;
    }
    return pPyramid;
}

namespace
{

struct MipTarget
{
    const PostFXMipChain& Chain;
    const char*           LastMipVariable;
    const char*           AllMipsVariable;
};

// Track the state of the whole texture only when all mips have reached the same state.
template <size_t NumTargets>
void TransitionMips(IDeviceContext* pContext,
                    const MipTarget (&Targets)[NumTargets],
                    RESOURCE_STATE OldState,
                    RESOURCE_STATE NewState,
                    Uint32         FirstMip = 0,
                    Uint32         MipCount = REMAINING_MIP_LEVELS)
{
    const STATE_TRANSITION_FLAGS Flags = MipCount == REMAINING_MIP_LEVELS ? STATE_TRANSITION_FLAG_UPDATE_STATE : STATE_TRANSITION_FLAG_NONE;
    StateTransitionDesc          Transitions[NumTargets];
    for (size_t i = 0; i < NumTargets; ++i)
    {
        Transitions[i] = StateTransitionDesc{Targets[i].Chain.pTexture, OldState, NewState, FirstMip, MipCount, 0, REMAINING_ARRAY_SLICES,
                                             STATE_TRANSITION_TYPE_IMMEDIATE, Flags};
    }
    pContext->TransitionResourceStates(NumTargets, Transitions);
}

// A filter may write depth alone or history and depth together in a single draw.
template <size_t NumTargets>
void GenerateMips(IDeviceContext*                               pContext,
                  const PostFXContext::SupportedDeviceFeatures& Features,
                  const PostFXRenderTechnique&                  Filter,
                  Uint32                                        MipLevels,
                  bool                                          ReuseMipZero,
                  const MipTarget (&Targets)[NumTargets])
{
    ShaderResourceVariableX Sources[NumTargets];
    for (size_t i = 0; i < NumTargets; ++i)
    {
        const MipTarget& Target = Targets[i];
        VERIFY_EXPR(Target.Chain.RTVs.size() >= MipLevels);
        Sources[i] = ShaderResourceVariableX{Filter.SRB, SHADER_TYPE_PIXEL,
                                             Features.TextureSubresourceViews ? Target.LastMipVariable : Target.AllMipsVariable};
        if (!Features.TextureSubresourceViews)
        {
            Sources[i].Set(Target.Chain.pIntermediate->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
        }
    }

    if (Features.TransitionSubresources)
    {
        TransitionMips(pContext, Targets, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_RENDER_TARGET);
    }

    // Without per-mip views, draw from the fallback texture and copy each new level to it.
    VERIFY_EXPR(Features.TextureSubresourceViews || Features.ShaderBaseVertexOffset);
    const RESOURCE_STATE_TRANSITION_MODE TransitionMode = Features.TextureSubresourceViews ?
        RESOURCE_STATE_TRANSITION_MODE_NONE :
        RESOURCE_STATE_TRANSITION_MODE_TRANSITION;

    for (Uint32 Mip = 1; Mip < MipLevels; ++Mip)
    {
        ITextureView* pRTVs[NumTargets];
        for (size_t i = 0; i < NumTargets; ++i)
        {
            const PostFXMipChain& Chain = Targets[i].Chain;
            pRTVs[i]                    = Chain.RTVs[Mip];
            if (Features.TextureSubresourceViews)
            {
                Sources[i].Set(Chain.SRVs[Mip - 1]);
            }
        }

        if (Features.TransitionSubresources)
        {
            TransitionMips(pContext, Targets, RESOURCE_STATE_RENDER_TARGET, RESOURCE_STATE_SHADER_RESOURCE, Mip - 1, 1);
        }

        // On D3D11 the skipped mip-zero copy would have unbound the full-pyramid SRV.
        const bool UnbindSRV = ReuseMipZero && Mip == 1 && !Features.TransitionSubresources;
        pContext->SetRenderTargets(NumTargets, pRTVs, nullptr, UnbindSRV ? RESOURCE_STATE_TRANSITION_MODE_TRANSITION : TransitionMode);
        pContext->SetPipelineState(Filter.PSO);
        pContext->CommitShaderResources(Filter.SRB, TransitionMode);

        // The fallback shader obtains the source mip from the vertex ID.
        const Uint32 VertexOffset = Features.TextureSubresourceViews ? 0 : 3u * (Mip - 1);
        pContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1, VertexOffset});

        if (!Features.TextureSubresourceViews)
        {
            pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
            for (const MipTarget& Target : Targets)
            {
                Target.Chain.CopyToIntermediate(pContext, Mip);
            }
        }
    }

    if (Features.TransitionSubresources)
    {
        // Restore the entire chain, including any levels used only by the other effect.
        TransitionMips(pContext, Targets, RESOURCE_STATE_RENDER_TARGET, RESOURCE_STATE_SHADER_RESOURCE, MipLevels - 1);
    }
    pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

} // namespace

void PostFXDepthPyramid::Build(PostFXContext&                                Context,
                               const PostFXContext::TextureOperationAttribs& Attribs,
                               const PostFXRenderTechnique&                  Filter,
                               ITexture*                                     pDepth,
                               Uint32                                        MipLevels,
                               MipZeroMode                                   Mode,
                               const PostFXMipChain*                         pHistory) const
{
    const PostFXContext::SupportedDeviceFeatures& Features = Context.GetSupportedFeatures();
    IDeviceContext* const                         pContext = Attribs.pDeviceContext;
    if (Mode == MipZeroMode::CopyIfSupported && Features.CopyDepthToColor)
    {
        pContext->CopyTexture({pDepth, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                               m_Depth.pTexture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION});
    }
    else if (Mode != MipZeroMode::Reuse)
    {
        Context.CopyTextureDepth(Attribs, pDepth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE), m_Depth.RTVs[0]);
    }

    if (pHistory)
    {
        pHistory->CopyToIntermediate(pContext, 0);
    }
    if (Mode != MipZeroMode::Reuse)
    {
        m_Depth.CopyToIntermediate(pContext, 0);
    }

    MipLevels = std::min(MipLevels, m_Depth.pTexture->GetDesc().MipLevels);
    if (pHistory)
    {
        const MipTarget Targets[] = {
            {*pHistory, "g_TextureHistoryLastMip", "g_TextureHistoryMips"},
            {m_Depth, "g_TextureDepthLastMip", "g_TextureDepthMips"}};
        GenerateMips(pContext, Features, Filter, MipLevels, Mode == MipZeroMode::Reuse, Targets);
    }
    else
    {
        const MipTarget Targets[] = {
            {m_Depth, "g_TextureLastMip", "g_TextureMips"}};
        GenerateMips(pContext, Features, Filter, MipLevels, Mode == MipZeroMode::Reuse, Targets);
    }
}

} // namespace Diligent
