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

#include "Render/RadientPixelReadbackImpl.hpp"
#include "Assets/RadientTextureFormat.hpp"

#include "Errors.hpp"

#include <utility>

namespace Diligent
{

RadientPixelReadbackImpl::RadientPixelReadbackImpl(IReferenceCounters* pRefCounters, IRenderDevice* pDevice) :
    TBase{pRefCounters},
    m_pDevice{pDevice}
{
}

RadientPixelReadbackImpl::~RadientPixelReadbackImpl()
{
    if (m_Mapped)
        Unmap();
}

RADIENT_STATUS RadientPixelReadbackImpl::ReadPixels(IRenderDevice* pDevice, IDeviceContext* pContext, IRadientRenderTarget& Target, RadientRect Rect)
{
    if (m_pContext)
        return RADIENT_STATUS_INVALID_OPERATION;
    if (pDevice != m_pDevice.RawPtr())
        return RADIENT_STATUS_INVALID_ARGUMENT;

    const DeviceContextDesc& CtxDesc = pContext->GetDesc();
    if (CtxDesc.IsDeferred || (CtxDesc.QueueType & COMMAND_QUEUE_TYPE_GRAPHICS) != COMMAND_QUEUE_TYPE_GRAPHICS)
        return RADIENT_STATUS_UNSUPPORTED;

    const RadientRenderTargetDesc& TargetDesc = Target.GetDesc();
    if (TargetDesc.pColorRTV == nullptr)
    {
        if (TargetDesc.pSwapChain == nullptr)
            return RADIENT_STATUS_INVALID_ARGUMENT;
        if ((TargetDesc.pSwapChain->GetDesc().Usage & SWAP_CHAIN_USAGE_COPY_SOURCE) == 0)
            return RADIENT_STATUS_INVALID_OPERATION;
    }

    RadientExtent2D Size;
    Target.GetSize(Size);
    if (Size.Width == 0 || Size.Height == 0)
        return RADIENT_STATUS_OUT_OF_DATE;
    if (Rect.X == 0 && Rect.Y == 0 && Rect.Width == 0 && Rect.Height == 0)
        Rect = {0, 0, Size.Width, Size.Height};
    if (Rect.Width == 0 || Rect.Height == 0 ||
        Uint64{Rect.X} + Rect.Width > Size.Width || Uint64{Rect.Y} + Rect.Height > Size.Height)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    // Resolve the current back buffer only after validating the request. Never
    // retain a swap-chain view across presentation or resize.
    ITextureView* const pRTV = Target.GetColorRTV();
    if (pRTV == nullptr)
        return RADIENT_STATUS_OUT_OF_DATE;

    ITexture* const              pSource = pRTV->GetTexture();
    const TextureDesc&           SrcDesc = pSource->GetDesc();
    const TextureViewDesc&       View    = pRTV->GetDesc();
    const RADIENT_TEXTURE_FORMAT Format  = TextureFormatToRadient(View.Format);
    if (SrcDesc.Type != RESOURCE_DIM_TEX_2D || SrcDesc.SampleCount != 1 || Format == RADIENT_TEXTURE_FORMAT_UNKNOWN ||
        (SrcDesc.MiscFlags & (MISC_TEXTURE_FLAG_MEMORYLESS | MISC_TEXTURE_FLAG_SUBSAMPLED)) != 0)
        return RADIENT_STATUS_UNSUPPORTED;

    const Uint64 ContextMask = Uint64{1} << CtxDesc.ContextId;
    if ((SrcDesc.ImmediateContextMask & ContextMask) == 0)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (!m_pFence)
    {
        FenceDesc Desc;
        Desc.Name = "Radient pixel readback fence";
        pDevice->CreateFence(Desc, &m_pFence);
        if (!m_pFence)
            return RADIENT_STATUS_FAILED;
    }

    if (!m_pStaging || m_pStaging->GetDesc().Width != Rect.Width || m_pStaging->GetDesc().Height != Rect.Height ||
        m_pStaging->GetDesc().Format != View.Format || m_pStaging->GetDesc().ImmediateContextMask != ContextMask)
    {
        TextureDesc Desc;
        Desc.Name                 = "Radient pixel readback";
        Desc.Type                 = RESOURCE_DIM_TEX_2D;
        Desc.Width                = Rect.Width;
        Desc.Height               = Rect.Height;
        Desc.Format               = View.Format;
        Desc.Usage                = USAGE_STAGING;
        Desc.CPUAccessFlags       = CPU_ACCESS_READ;
        Desc.ImmediateContextMask = ContextMask;
        RefCntAutoPtr<ITexture> pStaging;
        pDevice->CreateTexture(Desc, nullptr, &pStaging);
        if (!pStaging)
            return RADIENT_STATUS_FAILED;
        m_pStaging = std::move(pStaging);
    }

    // GL reads from the lower-left corner. Reverse the row traversal in Map().
    const Uint32       Y = pDevice->GetDeviceInfo().IsGLDevice() ? Size.Height - Rect.Y - Rect.Height : Rect.Y;
    const Box          SrcBox{Rect.X, Rect.X + Rect.Width, Y, Y + Rect.Height};
    CopyTextureAttribs Copy{pSource, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, m_pStaging, RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
    Copy.SrcMipLevel = View.MostDetailedMip;
    Copy.pSrcBox     = &SrcBox;
    pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    pContext->CopyTexture(Copy);
    pContext->EnqueueSignal(m_pFence, ++m_FenceValue);

    m_Desc     = {Rect.Width, Rect.Height, Format};
    m_pContext = pContext;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientPixelReadbackImpl::Map(RadientMappedPixels& Pixels)
{
    Pixels = {};
    if (!m_pContext || m_Mapped)
        return RADIENT_STATUS_INVALID_OPERATION;
    if (m_pFence->GetCompletedValue() < m_FenceValue)
        return RADIENT_STATUS_PENDING;

    MappedTextureSubresource Mapped;
    m_pContext->MapTextureSubresource(m_pStaging, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, Mapped);
    if (Mapped.pData == nullptr)
    {
        // A D3D11 nonblocking map can still report DXGI_ERROR_WAS_STILL_DRAWING
        // after its event query completes. Keep the same request for the retry.
        if (m_pDevice->GetDeviceInfo().Type == RENDER_DEVICE_TYPE_D3D11)
            return RADIENT_STATUS_PENDING;

        m_pContext.Release();
        return RADIENT_STATUS_FAILED;
    }

    m_Mapped         = true;
    Pixels.pData     = Mapped.pData;
    Pixels.RowStride = static_cast<Int64>(Mapped.Stride);
    if (m_pDevice->GetDeviceInfo().IsGLDevice())
    {
        Pixels.pData     = static_cast<const Uint8*>(Mapped.pData) + (m_Desc.Height - 1) * Mapped.Stride;
        Pixels.RowStride = -Pixels.RowStride;
    }
    return RADIENT_STATUS_OK;
}

void RadientPixelReadbackImpl::Unmap()
{
    if (!m_Mapped)
        return;

    m_pContext->UnmapTextureSubresource(m_pStaging, 0, 0);
    m_Mapped = false;
    m_pContext.Release();
}

} // namespace Diligent
