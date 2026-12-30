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

#include "Render/RadientRendererImpl.hpp"
#include "Render/RadientPixelReadbackImpl.hpp"
#include "Render/RadientRenderPipeline.hpp"
#include "Render/RadientTextureRenderer.hpp"
#include "Render/RadientPreviewMaterialGenerator.hpp"
#include "Assets/RadientAssetManagerImpl.hpp"
#include "Core/RadientViewImpl.hpp"

#include "Cast.hpp"
#include "Errors.hpp"

#include <exception>

namespace Diligent
{

RadientRendererImpl::RadientRendererImpl(IReferenceCounters* pRefCounters,
                                         const CreateInfo&   CI) :
    TBase{pRefCounters},
    m_Name{CI.Desc.Name != nullptr ? CI.Desc.Name : ""},
    m_Desc{CI.Desc},
    m_pBackend{CI.pBackend},
    m_RenderPipeline{std::make_unique<RadientRenderPipeline>(CI.pThreadPool, CI.pBackend, CI.pAssetManager, m_Desc)},
    m_pAssetManager{CI.pAssetManager}
{
    m_Desc.Name = m_Name.c_str();
}

RadientRendererImpl::~RadientRendererImpl()
{
}

RefCntAutoPtr<IRadientRenderer> RadientRendererImpl::Create(const CreateInfo& CI)
{
    return RefCntAutoPtr<RadientRendererImpl>{MakeNewRCObj<RadientRendererImpl>()(CI)};
}

const RadientRendererDesc& RadientRendererImpl::GetDesc() const
{
    return m_Desc;
}

RADIENT_STATUS RadientRendererImpl::CreateView(const RadientViewDesc& Desc, IRadientView** ppView)
{
    if (ppView == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    DEV_CHECK_ERR(*ppView == nullptr, "Output view pointer must be null. Overwriting a non-null output pointer may result in memory leaks.");
    *ppView = nullptr;

    RefCntAutoPtr<IRadientView> pView = RadientViewImpl::Create(Desc, m_UniqueID.GetID());
    if (pView == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    *ppView = pView.Detach();
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientRendererImpl::BeginFrame(const RadientFrameAttribs& Attribs)
{
    if (m_CurrentFrameID != InvalidRadientFrameID)
    {
        LOG_ERROR_MESSAGE("Cannot begin a Radient renderer frame because another frame is already active");
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    if (m_PreviewMaterialGenerator)
    {
        m_PreviewMaterialGenerator->Poll();
    }

    m_FrameAttribs = Attribs;
    if (m_FrameAttribs.pDeviceContext == nullptr)
        m_FrameAttribs.pDeviceContext = m_pBackend->GetNativeImmediateContext();

    const RadientFrameID FrameID = m_NextFrameID;
    const RADIENT_STATUS Status  = m_RenderPipeline->BeginFrame(m_FrameAttribs, FrameID);
    if (RADIENT_FAILED(Status))
    {
        m_FrameAttribs = {};
        return Status;
    }

    m_CurrentFrameID = FrameID;
    ++m_NextFrameID;
    if (m_NextFrameID == InvalidRadientFrameID)
        m_NextFrameID = 1;

    return Status;
}

RADIENT_STATUS RadientRendererImpl::Render(const RadientRenderAttribs& Attribs)
{
    if (m_CurrentFrameID == InvalidRadientFrameID)
    {
        LOG_ERROR_MESSAGE("Cannot render a Radient view outside an active renderer frame; call BeginFrame() first");
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    if (m_pBackend == nullptr || m_RenderPipeline == nullptr || Attribs.pView == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    const RadientViewImpl* const pView = ClassPtrCast<const RadientViewImpl>(Attribs.pView);
    if (pView->GetRendererID() != m_UniqueID.GetID())
    {
        LOG_ERROR_MESSAGE("Cannot render a Radient view created by a different renderer");
        return RADIENT_STATUS_INVALID_ARGUMENT;
    }

    const RadientViewDesc& ViewDesc = pView->GetDesc();
    if (ViewDesc.pScene == nullptr || ViewDesc.pRenderTarget == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    const RADIENT_STATUS UpdateStatus = m_RenderPipeline->Update(m_FrameAttribs, m_CurrentFrameID, Attribs);
    if (RADIENT_FAILED(UpdateStatus))
        return UpdateStatus;

    const RADIENT_STATUS RenderStatus = m_RenderPipeline->Render(m_FrameAttribs, m_CurrentFrameID, Attribs);
    if (RADIENT_FAILED(RenderStatus))
        return RenderStatus;

    return UpdateStatus == RADIENT_STATUS_PENDING ? RADIENT_STATUS_PENDING : RenderStatus;
}

RADIENT_STATUS RadientRendererImpl::EndFrame()
{
    if (m_CurrentFrameID == InvalidRadientFrameID)
    {
        LOG_ERROR_MESSAGE("Cannot end a Radient renderer frame because no frame is active");
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    m_FrameAttribs   = {};
    m_CurrentFrameID = InvalidRadientFrameID;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientRendererImpl::RenderTexture(const RadientRenderTextureAttribs& Attribs)
{
    if (Attribs.pTexture == nullptr || Attribs.pRenderTarget == nullptr ||
        Attribs.Swizzle.R >= RADIENT_TEXTURE_COMPONENT_SWIZZLE_COUNT ||
        Attribs.Swizzle.G >= RADIENT_TEXTURE_COMPONENT_SWIZZLE_COUNT ||
        Attribs.Swizzle.B >= RADIENT_TEXTURE_COMPONENT_SWIZZLE_COUNT ||
        Attribs.Swizzle.A >= RADIENT_TEXTURE_COMPONENT_SWIZZLE_COUNT)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    const RadientRenderTargetDesc& TargetDesc = Attribs.pRenderTarget->GetDesc();
    if (TargetDesc.pColorRTV == nullptr && TargetDesc.pSwapChain == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    IRenderDevice* const pDevice  = m_pBackend->GetNativeDevice();
    IDeviceContext*      pContext = Attribs.pDeviceContext;
    if (pContext == nullptr)
        pContext = m_CurrentFrameID != InvalidRadientFrameID ? m_FrameAttribs.pDeviceContext : m_pBackend->GetNativeImmediateContext();
    if (pDevice == nullptr || pContext == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    try
    {
        if (!m_TextureRenderer)
        {
            m_TextureRenderer = std::make_unique<RadientTextureRenderer>(pDevice, m_pBackend->GetNativeRenderStateCache());
        }

        return m_TextureRenderer->Render(pContext, Attribs, m_Desc.EnableAsyncPipelineCompilation);
    }
    catch (const std::exception& e)
    {
        LOG_ERROR_MESSAGE("Failed to render Radient texture: ", e.what());
        return RADIENT_STATUS_FAILED;
    }
}

RADIENT_STATUS RadientRendererImpl::ReadPixels(const RadientReadPixelsAttribs& Attribs)
{
    if (Attribs.pRenderTarget == nullptr || Attribs.pReadback == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    IDeviceContext* pContext = Attribs.pDeviceContext;
    if (pContext == nullptr)
        pContext = m_CurrentFrameID != InvalidRadientFrameID ? m_FrameAttribs.pDeviceContext : m_pBackend->GetNativeImmediateContext();
    if (pContext == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    auto* const pReadback = ClassPtrCast<RadientPixelReadbackImpl>(Attribs.pReadback);
    return pReadback->ReadPixels(m_pBackend->GetNativeDevice(), pContext, *Attribs.pRenderTarget, Attribs.SrcRect);
}

RADIENT_STATUS RadientRendererImpl::CreatePreviewMaterial(const RadientPreviewMaterialCreateInfo& CI,
                                                          IRadientMaterialAsset**                 ppMaterial)
{
    if (ppMaterial == nullptr)
    {
        LOG_ERROR_MESSAGE("CreatePreviewMaterial() requires a non-null output pointer (ppMaterial).");
        return RADIENT_STATUS_INVALID_ARGUMENT;
    }

    DEV_CHECK_ERR(*ppMaterial == nullptr, "CreatePreviewMaterial() requires *ppMaterial to be null.");
    *ppMaterial = nullptr;
    if (!CI.pMesh && !CI.pMaterial)
    {
        LOG_ERROR_MESSAGE("CreatePreviewMaterial() requires a source material (pMaterial) or a mesh (pMesh).");
        return RADIENT_STATUS_INVALID_ARGUMENT;
    }
    if (!CI.pMesh && CI.PrimitiveIndex != 0)
    {
        LOG_ERROR_MESSAGE("CreatePreviewMaterial() requires PrimitiveIndex to be zero when pMesh is null. Received ", CI.PrimitiveIndex, ".");
        return RADIENT_STATUS_INVALID_ARGUMENT;
    }
    if (m_CurrentFrameID == InvalidRadientFrameID)
    {
        LOG_ERROR_MESSAGE("CreatePreviewMaterial() requires an active renderer frame. Call BeginFrame() first.");
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    IRenderDevice* const pDevice = m_pBackend->GetNativeDevice();
    if (!pDevice)
    {
        LOG_ERROR_MESSAGE("CreatePreviewMaterial() requires a render device. Set RadientEngineCreateInfo.Backend.pDevice when creating the engine. "
                          "Passing a context to BeginFrame() alone is insufficient.");
        return RADIENT_STATUS_INVALID_OPERATION;
    }
    IDeviceContext* const pContext = m_FrameAttribs.pDeviceContext;
    if (!pContext)
    {
        LOG_ERROR_MESSAGE("CreatePreviewMaterial() requires an immediate graphics context. Set RadientEngineCreateInfo.Backend.pImmediateContext "
                          "or pass the context to BeginFrame() through RadientFrameAttribs.pDeviceContext.");
        return RADIENT_STATUS_INVALID_OPERATION;
    }
    if (!m_pAssetManager)
    {
        LOG_ERROR_MESSAGE("CreatePreviewMaterial() failed because the renderer has no asset manager.");
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    // The preview resources use the default immediate context mask. Validate
    // the readback context before recording any coverage or reduction draws.
    const DeviceContextDesc& Desc = pContext->GetDesc();
    if (Desc.IsDeferred || Desc.ContextId != 0 || (Desc.QueueType & COMMAND_QUEUE_TYPE_GRAPHICS) != COMMAND_QUEUE_TYPE_GRAPHICS)
    {
        LOG_ERROR_MESSAGE("CreatePreviewMaterial() requires the engine's immediate graphics context at index 0. "
                          "Pass that context to BeginFrame().");
        return RADIENT_STATUS_UNSUPPORTED;
    }

    try
    {
        if (!m_PreviewMaterialGenerator)
        {
            m_PreviewMaterialGenerator = std::make_unique<RadientPreviewMaterialGenerator>(pDevice, m_pBackend->GetNativeRenderStateCache());
        }
        return m_PreviewMaterialGenerator->Create(*m_pAssetManager, pContext, CI, m_Desc.EnableAsyncPipelineCompilation, ppMaterial);
    }
    catch (const std::exception& e)
    {
        LOG_ERROR_MESSAGE("CreatePreviewMaterial() failed. ", e.what());
        return RADIENT_STATUS_FAILED;
    }
}

} // namespace Diligent
