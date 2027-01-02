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

#pragma once

#include "RefCntAutoPtr.hpp"
#include "ShaderResourceBinding.h"
#include "TextureView.h"

#include <memory>

namespace Diligent
{

struct IBuffer;
struct ITexture;
class RadientFrameSRBCacheState;

/// An empty key selects the regular frame SRB. The transparent SRB keeps both resources alive.
struct RadientFrameSRBOITKey
{
    const IBuffer*  pLayers = nullptr;
    const ITexture* pTail   = nullptr;

    explicit operator bool() const noexcept { return pLayers != nullptr; }
};

/// Resources shared by the regular and OIT frame SRBs. The cached bindings
/// keep the transmission view alive while its address is used as a key.
struct RadientFrameSRBResourceVersions
{
    Uint32              JointsBuffer               = 0;
    Uint32              MorphTargetBuffer          = 0;
    const ITextureView* pTransmissionBackgroundSRV = nullptr;

    bool operator==(const RadientFrameSRBResourceVersions& Rhs) const noexcept
    {
        return JointsBuffer == Rhs.JointsBuffer &&
            MorphTargetBuffer == Rhs.MorphTargetBuffer &&
            pTransmissionBackgroundSRV == Rhs.pTransmissionBackgroundSRV;
    }

    bool operator!=(const RadientFrameSRBResourceVersions& Rhs) const noexcept
    {
        return !(*this == Rhs);
    }
};

/// View-owned IBL resources used as the identity of the cached frame SRBs.
/// The object address is stable for its lifetime and its destructor automatically
/// removes both SRBs from the renderer cache.
class RadientIBLResources final
{
public:
    RadientIBLResources(ITextureView* pIrradianceCubeSRV,
                        ITextureView* pPrefilteredEnvMapSRV,
                        ITextureView* pPrefilteredSheenEnvMapSRV);
    ~RadientIBLResources();

    // clang-format off
    RadientIBLResources           (const RadientIBLResources&) = delete;
    RadientIBLResources& operator=(const RadientIBLResources&) = delete;
    RadientIBLResources           (RadientIBLResources&&)      = delete;
    RadientIBLResources& operator=(RadientIBLResources&&)      = delete;
    // clang-format on

    ITextureView* GetIrradianceCubeSRV() const noexcept
    {
        return m_pIrradianceCubeSRV;
    }

    ITextureView* GetPrefilteredEnvMapSRV() const noexcept
    {
        return m_pPrefilteredEnvMapSRV;
    }

    ITextureView* GetPrefilteredSheenEnvMapSRV() const noexcept
    {
        return m_pPrefilteredSheenEnvMapSRV;
    }

private:
    friend class RadientFrameSRBCache;

    void SetCache(const std::shared_ptr<RadientFrameSRBCacheState>& pCache) noexcept;

    RefCntAutoPtr<ITextureView> m_pIrradianceCubeSRV;
    RefCntAutoPtr<ITextureView> m_pPrefilteredEnvMapSRV;
    RefCntAutoPtr<ITextureView> m_pPrefilteredSheenEnvMapSRV;

    std::weak_ptr<RadientFrameSRBCacheState> m_WeakCache;
};

/// Renderer-owned cache of immutable frame SRBs associated with view IBL resources.
/// Destroying the resource bundle evicts both bindings.
class RadientFrameSRBCache final
{
public:
    RadientFrameSRBCache();
    ~RadientFrameSRBCache();

    // clang-format off
    RadientFrameSRBCache           (const RadientFrameSRBCache&) = delete;
    RadientFrameSRBCache& operator=(const RadientFrameSRBCache&) = delete;
    RadientFrameSRBCache           (RadientFrameSRBCache&&)      = delete;
    RadientFrameSRBCache& operator=(RadientFrameSRBCache&&)      = delete;
    // clang-format on

    /// Changing a shared resource invalidates both bindings.
    void Add(RadientIBLResources*                   pResources,
             IShaderResourceBinding*                pSRB,
             const RadientFrameSRBResourceVersions& ResourceVersions = {},
             RadientFrameSRBOITKey                  OIT              = {});

    /// Returns a strong reference that remains valid if the cache entry is
    /// concurrently removed. Returns null if the requested resources differ.
    RefCntAutoPtr<IShaderResourceBinding> Get(const RadientIBLResources*             pResources,
                                              const RadientFrameSRBResourceVersions& ResourceVersions = {},
                                              RadientFrameSRBOITKey                  OIT              = {}) const noexcept;

    /// Removes both the regular and transparent bindings for this view.
    void Remove(const RadientIBLResources* pResources) noexcept;

    size_t GetSize() const noexcept;

private:
    std::shared_ptr<RadientFrameSRBCacheState> m_pState;
};

} // namespace Diligent
