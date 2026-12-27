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
#include <vector>

#include "../../../../DiligentCore/Common/interface/RefCntAutoPtr.hpp"
#include "../../../../DiligentCore/Common/interface/UniqueIdentifier.hpp"
#include "../../../../DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h"

namespace Diligent
{

/// Intermediate textures shared by sequential passes of one PostFXContext.
class PostFXTextureCache
{
public:
    explicit PostFXTextureCache(IRenderDevice* pDevice) :
        m_pDevice{pDevice}
    {}

    /// Shares a live texture for matching descriptors and indices, ignoring the debug name.
    /// Use different indices for overlapping lifetimes. Each user must initialize every texel
    /// it reads. Keep temporal history and persistent outputs outside this cache.
    /// The callers own the texture. The cache holds only a weak reference.
    RefCntAutoPtr<ITexture> GetTexture(const TextureDesc& Desc, Uint32 Index = 0)
    {
        auto It = std::find_if(m_Textures.begin(), m_Textures.end(), [&](const Entry& Tex) {
            return Tex.Index == Index && Tex.Desc == Desc;
        });
        if (It == m_Textures.end())
        {
            // Keep the requested descriptor because the device may normalize it, e.g. expand a zero mip count.
            It            = m_Textures.insert(It, Entry{Desc, Index, {}});
            It->Desc.Name = nullptr;
        }

        RefCntAutoPtr<ITexture> pTexture = It->pTexture.Lock();
        if (!pTexture)
        {
            m_pDevice->CreateTexture(Desc, nullptr, &pTexture);
            It->pTexture = pTexture;
        }
        return pTexture;
    }

    /// Changes when the cache is cleared or replaced, independently of individual texture lifetimes.
    UniqueIdentifier GetVersion() const noexcept { return m_Version.GetID(); }

    /// Invalidate all cached allocations. Passes must prepare their resources again before executing.
    void Clear()
    {
        m_Textures.clear();
        m_Version = {};
    }

private:
    struct Entry
    {
        TextureDesc             Desc;
        Uint32                  Index = 0;
        RefCntWeakPtr<ITexture> pTexture;
    };

    RefCntAutoPtr<IRenderDevice>       m_pDevice;
    std::vector<Entry>                 m_Textures;
    UniqueIdHelper<PostFXTextureCache> m_Version;
};

} // namespace Diligent
