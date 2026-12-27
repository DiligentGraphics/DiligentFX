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
#include <memory>
#include <vector>

#include "../../../../DiligentCore/Common/interface/RefCntAutoPtr.hpp"
#include "../../../../DiligentCore/Common/interface/UniqueIdentifier.hpp"
#include "../../../../DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h"

#include "PostFXMipChain.hpp"

namespace Diligent
{

namespace PostFX
{
namespace Detail
{

// The caller owns each resource. Cache entries retain only a weak reference.
template <typename WeakPtrType>
class ResourceCacheBase
{
public:
    explicit ResourceCacheBase(IRenderDevice* pDevice) :
        m_pDevice{pDevice}
    {}

    IRenderDevice* GetDevice() const { return m_pDevice; }

    /// Changes when the cache is cleared or replaced, independently of individual resource lifetimes.
    UniqueIdentifier GetVersion() const noexcept { return m_Version.GetID(); }

    void Clear()
    {
        m_Entries.clear();
        m_Version = {};
    }

protected:
    WeakPtrType* FindSlot(const TextureDesc& Desc, Uint32 Index)
    {
        const auto It = std::find_if(m_Entries.begin(), m_Entries.end(), [&](const Entry& Item) {
            return Item.Index == Index && Item.Desc == Desc;
        });
        return It == m_Entries.end() ? nullptr : &It->pResource;
    }

    WeakPtrType& GetSlot(const TextureDesc& Desc, Uint32 Index)
    {
        if (WeakPtrType* pSlot = FindSlot(Desc, Index))
            return *pSlot;

        // Keep the requested descriptor because the device may expand a zero mip count.
        m_Entries.push_back(Entry{Desc, Index, {}});
        m_Entries.back().Desc.Name = nullptr;
        return m_Entries.back().pResource;
    }

    RefCntAutoPtr<IRenderDevice> m_pDevice;

private:
    struct Entry
    {
        TextureDesc Desc;
        Uint32      Index = 0;
        WeakPtrType pResource;
    };

    std::vector<Entry>                m_Entries;
    UniqueIdHelper<ResourceCacheBase> m_Version;
};

} // namespace Detail
} // namespace PostFX

/// Shares intermediate textures between sequential passes of a PostFXContext.
/// Use different indices for overlapping lifetimes. Each user must initialize every texel
/// it reads. Keep temporal history and persistent outputs outside the cache.
class PostFXTextureCache final : public PostFX::Detail::ResourceCacheBase<RefCntWeakPtr<ITexture>>
{
public:
    using ResourceCacheBase::ResourceCacheBase;

    /// Shares a live texture for matching descriptors and indices, ignoring the debug name.
    RefCntAutoPtr<ITexture> Get(const TextureDesc& Desc, Uint32 Index = 0)
    {
        RefCntWeakPtr<ITexture>& Slot     = GetSlot(Desc, Index);
        RefCntAutoPtr<ITexture>  pTexture = Slot.Lock();
        if (!pTexture)
        {
            m_pDevice->CreateTexture(Desc, nullptr, &pTexture);
            Slot = pTexture;
        }
        return pTexture;
    }
};

/// Shares mip chains and their per-level views independently of standalone textures.
class PostFXMipChainCache final : public PostFX::Detail::ResourceCacheBase<std::weak_ptr<PostFXMipChain>>
{
public:
    using ResourceCacheBase::ResourceCacheBase;

    /// Look up a live chain without allocating a texture or extending its views.
    std::shared_ptr<PostFXMipChain> Find(TextureDesc Desc, Uint32 Index = 0);

    /// Shares a full mip chain, creating views only for the requested levels.
    std::shared_ptr<PostFXMipChain> Get(TextureDesc Desc, Uint32 ViewCount, Uint32 Index = 0);
};

} // namespace Diligent
