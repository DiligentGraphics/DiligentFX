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

#include <algorithm>

#include "PostFXContext.hpp"
#include "PostFXMipChain.hpp"

namespace Diligent
{
namespace PostFX
{

struct MipTarget
{
    const PostFXMipChain&    Chain;
    IShaderResourceVariable* pSource = nullptr;
    // The previous pass already populated both mip zero and its optional sampling copy.
    bool ReuseMipZero = false;
};

namespace Detail
{

inline void CopyMipToIntermediate(IDeviceContext* pContext, const PostFXMipChain& Chain, Uint32 MipLevel)
{
    CopyTextureAttribs Copy{Chain.pTexture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                            Chain.pIntermediate, RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
    Copy.SrcMipLevel = Copy.DstMipLevel = MipLevel;
    pContext->CopyTexture(Copy);
}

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

} // namespace Detail

// The caller supplies a populated mip zero and a shader input for each render target.
// All chains are filtered together, in render target order, by the caller's technique.
template <size_t NumTargets>
void GenerateMips(IDeviceContext*                               pContext,
                  const PostFXContext::SupportedDeviceFeatures& Features,
                  const PostFXRenderTechnique&                  Filter,
                  Uint32                                        MipLevels,
                  const MipTarget (&Targets)[NumTargets])
{
    bool ReuseMipZero = false;
    for (const MipTarget& Target : Targets)
    {
        VERIFY_EXPR(Target.pSource != nullptr);
        MipLevels = std::min(MipLevels, static_cast<Uint32>(Target.Chain.RTVs.size()));
        ReuseMipZero |= Target.ReuseMipZero;
    }
    if (MipLevels == 0)
        return;

    if (!Features.TextureSubresourceViews)
    {
        for (const MipTarget& Target : Targets)
        {
            if (!Target.ReuseMipZero)
            {
                Detail::CopyMipToIntermediate(pContext, Target.Chain, 0);
            }
            Target.pSource->Set(Target.Chain.pIntermediate->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
        }
    }

    if (Features.TransitionSubresources)
    {
        Detail::TransitionMips(pContext, Targets, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_RENDER_TARGET);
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
                Targets[i].pSource->Set(Chain.SRVs[Mip - 1]);
            }
        }

        if (Features.TransitionSubresources)
        {
            Detail::TransitionMips(pContext, Targets, RESOURCE_STATE_RENDER_TARGET, RESOURCE_STATE_SHADER_RESOURCE, Mip - 1, 1);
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
                Detail::CopyMipToIntermediate(pContext, Target.Chain, Mip);
            }
        }
    }

    if (Features.TransitionSubresources)
    {
        // Restore the entire chain, including any levels used only by the other effect.
        Detail::TransitionMips(pContext, Targets, RESOURCE_STATE_RENDER_TARGET, RESOURCE_STATE_SHADER_RESOURCE, MipLevels - 1);
    }
    pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

} // namespace PostFX
} // namespace Diligent
