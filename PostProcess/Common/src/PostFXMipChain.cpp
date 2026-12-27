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

#include "PostFXTextureCache.hpp"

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

static void PrepareMipChainDesc(TextureDesc& Desc)
{
    // The allocation is independent of how many levels a given pass uses.
    Desc.MipLevels = 0;
    Desc.BindFlags |= BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
}

std::shared_ptr<PostFXMipChain> PostFXMipChainCache::Find(TextureDesc Desc, Uint32 Index)
{
    PrepareMipChainDesc(Desc);
    const std::weak_ptr<PostFXMipChain>* pSlot = FindSlot(Desc, Index);
    return pSlot != nullptr ? pSlot->lock() : nullptr;
}

std::shared_ptr<PostFXMipChain> PostFXMipChainCache::Get(TextureDesc Desc, Uint32 ViewCount, Uint32 Index)
{
    PrepareMipChainDesc(Desc);
    std::weak_ptr<PostFXMipChain>&  Slot   = GetSlot(Desc, Index);
    std::shared_ptr<PostFXMipChain> pChain = Slot.lock();
    if (pChain)
    {
        pChain->PrepareViews(ViewCount);
        return pChain;
    }

    RefCntAutoPtr<ITexture> pTexture;
    m_pDevice->CreateTexture(Desc, nullptr, &pTexture);
    if (!pTexture)
        return {};

    RefCntAutoPtr<ITexture> pIntermediate;
    if (!m_pDevice->GetDeviceInfo().Features.TextureSubresourceViews)
    {
        Desc.Name = "PostFX::MipChainIntermediate";
        m_pDevice->CreateTexture(Desc, nullptr, &pIntermediate);
        if (!pIntermediate)
            return {};
    }

    pChain = std::make_shared<PostFXMipChain>(pTexture, pIntermediate, ViewCount);
    Slot   = pChain;
    return pChain;
}

} // namespace Diligent
