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

#include "Render/RadientRenderTargetImpl.hpp"

#include "Texture.h"

#include <algorithm>

namespace Diligent
{

RadientRenderTargetImpl::RadientRenderTargetImpl(IReferenceCounters* pRefCounters, const RadientRenderTargetDesc& Desc) :
    TBase{pRefCounters},
    m_Name{Desc.Name != nullptr ? Desc.Name : ""},
    m_Desc{Desc},
    m_pSwapChain{Desc.pSwapChain},
    m_pColorRTV{Desc.pColorRTV},
    m_pDepthDSV{Desc.pDepthDSV}
{
    m_Desc.Name = m_Name.c_str();
}

RadientRenderTargetImpl::~RadientRenderTargetImpl()
{
}

RefCntAutoPtr<IRadientRenderTarget> RadientRenderTargetImpl::Create(const RadientRenderTargetDesc& Desc)
{
    return RefCntAutoPtr<RadientRenderTargetImpl>{MakeNewRCObj<RadientRenderTargetImpl>()(Desc)};
}

const RadientRenderTargetDesc& RadientRenderTargetImpl::GetDesc() const
{
    return m_Desc;
}

void RadientRenderTargetImpl::GetSize(RadientExtent2D& Size) const
{
    if (m_pColorRTV != nullptr)
    {
        const TextureDesc& Desc     = m_pColorRTV->GetTexture()->GetDesc();
        const Uint32       MipLevel = m_pColorRTV->GetDesc().MostDetailedMip;
        Size                        = {std::max(Desc.Width >> MipLevel, 1u), std::max(Desc.Height >> MipLevel, 1u)};
    }
    else if (m_pSwapChain != nullptr)
    {
        const SwapChainDesc& Desc = m_pSwapChain->GetDesc();
        Size                      = {Desc.Width, Desc.Height};
    }
    else
    {
        Size = {};
    }
}

ITextureView* RadientRenderTargetImpl::GetColorRTV()
{
    if (m_pColorRTV != nullptr)
        return m_pColorRTV;

    // The back buffer may change after presentation or resizing.
    return m_pSwapChain != nullptr ? m_pSwapChain->GetCurrentBackBufferRTV() : nullptr;
}

ITextureView* RadientRenderTargetImpl::GetDepthDSV()
{
    if (m_pDepthDSV != nullptr)
        return m_pDepthDSV;

    return m_pSwapChain != nullptr ? m_pSwapChain->GetDepthBufferDSV() : nullptr;
}

ISwapChain* RadientRenderTargetImpl::GetSwapChain()
{
    return m_pSwapChain;
}

} // namespace Diligent
