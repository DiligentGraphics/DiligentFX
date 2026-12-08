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

#include "Core/RadientEngineImpl.hpp"

#include "Animation/RadientAnimationRegistryImpl.hpp"
#include "Assets/RadientAssetManagerImpl.hpp"
#include "Core/RadientBackendImpl.hpp"
#include "Core/RadientValidation.hpp"
#include "Render/RadientPixelReadbackImpl.hpp"
#include "Render/RadientRendererImpl.hpp"
#include "Render/RadientRenderTargetImpl.hpp"
#include "Scene/RadientSceneImpl.hpp"
#include "Import/RadientSceneImporterImpl.hpp"
#include "Scene/RadientSceneWriterImpl.hpp"

#include "Align.hpp"
#include "Errors.hpp"
#include "ThreadPool.hpp"

#include <algorithm>
#include <exception>
#include <thread>

namespace Diligent
{

namespace
{

size_t GetDefaultRadientWorkerThreadCount()
{
    const unsigned int HardwareThreads = std::thread::hardware_concurrency();
    return std::max(1u, HardwareThreads != 0 ? HardwareThreads - 1u : 1u);
}

bool NormalizeResourceManagerCreateInfo(RadientResourceManagerCreateInfo& ResourceCI)
{
    constexpr RadientResourceManagerCreateInfo Defaults{};
    if (ResourceCI.IndexBufferSize == 0)
        ResourceCI.IndexBufferSize = Defaults.IndexBufferSize;
    if (ResourceCI.MorphTargetBufferSize == 0)
        ResourceCI.MorphTargetBufferSize = Defaults.MorphTargetBufferSize;
    if (ResourceCI.VertexPoolSize == 0)
        ResourceCI.VertexPoolSize = Defaults.VertexPoolSize;
    if (ResourceCI.TextureAtlasSize == 0)
        ResourceCI.TextureAtlasSize = Defaults.TextureAtlasSize;
    if (ResourceCI.TextureAtlasMaxSlices == 0)
        ResourceCI.TextureAtlasMaxSlices = Defaults.TextureAtlasMaxSlices;

    constexpr Uint32 VertexPoolAlignment = 1024;
    if (!RadientValidation::IsSumRepresentable<Uint32>(ResourceCI.VertexPoolSize, VertexPoolAlignment - 1u))
    {
        LOG_ERROR_MESSAGE("Radient resource manager VertexPoolSize (", ResourceCI.VertexPoolSize,
                          ") cannot be rounded up to a multiple of ", VertexPoolAlignment, " without overflowing Uint32.");
        return false;
    }
    ResourceCI.VertexPoolSize = AlignUp(ResourceCI.VertexPoolSize, VertexPoolAlignment);

    constexpr Uint64 AtlasMipLevel0SizeAlignment = 64ull * 1024ull;
    if (!RadientValidation::IsSumRepresentable<Uint64>(ResourceCI.TextureAtlasMipLevel0Size, AtlasMipLevel0SizeAlignment - 1u))
    {
        LOG_ERROR_MESSAGE("Radient resource manager TextureAtlasMipLevel0Size (", ResourceCI.TextureAtlasMipLevel0Size,
                          ") cannot be rounded up to a multiple of ", AtlasMipLevel0SizeAlignment, " bytes without overflowing Uint64.");
        return false;
    }
    ResourceCI.TextureAtlasMipLevel0Size = AlignUp(ResourceCI.TextureAtlasMipLevel0Size, AtlasMipLevel0SizeAlignment);

    return true;
}

} // namespace

RadientEngineImpl::RadientEngineImpl(IReferenceCounters* pRefCounters, const RadientEngineCreateInfo& CreateInfo) :
    TBase{pRefCounters},
    m_pBackend{RadientBackendImpl::Create(CreateInfo.Backend)}
{
    if (CreateInfo.pThreadPool != nullptr)
    {
        m_pThreadPool = CreateInfo.pThreadPool;
    }
    else
    {
        ThreadPoolCreateInfo ThreadPoolCI;
        ThreadPoolCI.NumThreads = CreateInfo.WorkerThreadCount != 0 ?
            CreateInfo.WorkerThreadCount :
            GetDefaultRadientWorkerThreadCount();

        m_pThreadPool    = CreateThreadPool(ThreadPoolCI);
        m_OwnsThreadPool = true;
    }

    RadientAssetManagerImpl::CreateInfo AssetManagerCI{};
    AssetManagerCI.Assets      = CreateInfo.Assets;
    AssetManagerCI.Resources   = CreateInfo.Resources;
    AssetManagerCI.pThreadPool = m_pThreadPool;
    AssetManagerCI.pDevice     = m_pBackend != nullptr ? m_pBackend->GetNativeDevice() : nullptr;
    m_pAssetManager            = RadientAssetManagerImpl::Create(AssetManagerCI);
}

RadientEngineImpl::~RadientEngineImpl()
{
    if (m_OwnsThreadPool && m_pThreadPool)
    {
        m_pThreadPool->WaitForAllTasks();
        m_pThreadPool->StopThreads();
    }
}

RefCntAutoPtr<IRadientEngine> RadientEngineImpl::Create(const RadientEngineCreateInfo& CreateInfo)
{
    return RefCntAutoPtr<RadientEngineImpl>{MakeNewRCObj<RadientEngineImpl>()(CreateInfo)};
}

RADIENT_STATUS RadientEngineImpl::GetBackend(IRadientBackend** ppBackend)
{
    if (ppBackend == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    DEV_CHECK_ERR(*ppBackend == nullptr, "Output backend pointer must be null. Overwriting a non-null output pointer may result in memory leaks.");
    *ppBackend = nullptr;
    if (m_pBackend == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    m_pBackend->AddRef();
    *ppBackend = m_pBackend.RawPtr();
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientEngineImpl::GetAssetManager(IRadientAssetManager** ppAssetManager)
{
    if (ppAssetManager == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    DEV_CHECK_ERR(*ppAssetManager == nullptr, "Output asset manager pointer must be null. Overwriting a non-null output pointer may result in memory leaks.");
    *ppAssetManager = nullptr;
    if (m_pAssetManager == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    m_pAssetManager->AddRef();
    *ppAssetManager = m_pAssetManager;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientEngineImpl::CreateScene(const RadientSceneCreateInfo& CreateInfo, IRadientScene** ppScene)
{
    if (ppScene == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    DEV_CHECK_ERR(*ppScene == nullptr, "Output scene pointer must be null. Overwriting a non-null output pointer may result in memory leaks.");
    *ppScene = nullptr;

    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create(CreateInfo);
    *ppScene                               = pScene.Detach();
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientEngineImpl::CreateSceneWriter(IRadientScene* pScene, IRadientSceneWriter** ppWriter)
{
    if (ppWriter == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    DEV_CHECK_ERR(*ppWriter == nullptr, "Output scene writer pointer must be null. Overwriting a non-null output pointer may result in memory leaks.");
    *ppWriter = nullptr;
    if (pScene == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(static_cast<RadientSceneImpl*>(pScene));
    *ppWriter                                  = pWriter.Detach();
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientEngineImpl::CreateSceneImporter(IRadientSceneWriter* pWriter, IRadientSceneImporter** ppImporter)
{
    if (ppImporter == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    DEV_CHECK_ERR(*ppImporter == nullptr, "Output scene importer pointer must be null. Overwriting a non-null output pointer may result in memory leaks.");
    *ppImporter = nullptr;
    if (pWriter == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (m_pAssetManager == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    RefCntAutoPtr<IRadientSceneImporter> pImporter = RadientSceneImporterImpl::Create(m_pAssetManager, pWriter);
    *ppImporter                                    = pImporter.Detach();
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientEngineImpl::CreateAnimationRegistry(IRadientScene*              pScene,
                                                          IRadientAnimationRegistry** ppRegistry)
{
    if (ppRegistry == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    DEV_CHECK_ERR(*ppRegistry == nullptr, "Output animation registry pointer must be null. Overwriting a non-null output pointer may result in memory leaks.");
    *ppRegistry = nullptr;
    if (pScene == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    RefCntAutoPtr<IRadientAnimationRegistry> pRegistry = CreateRadientAnimationRegistry(pScene);
    if (pRegistry == nullptr)
        return RADIENT_STATUS_FAILED;

    *ppRegistry = pRegistry.Detach();
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientEngineImpl::CreateRenderer(const RadientRendererDesc& Desc, IRadientRenderer** ppRenderer)
{
    if (ppRenderer == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    DEV_CHECK_ERR(*ppRenderer == nullptr, "Output renderer pointer must be null. Overwriting a non-null output pointer may result in memory leaks.");
    *ppRenderer = nullptr;
    if (Desc.MaxActiveMorphTargetCount > RADIENT_MAX_ACTIVE_MORPH_TARGET_COUNT)
    {
        LOG_ERROR_MESSAGE("Invalid Radient active morph target count ", Desc.MaxActiveMorphTargetCount,
                          "; the maximum supported count is ", RADIENT_MAX_ACTIVE_MORPH_TARGET_COUNT);
        return RADIENT_STATUS_INVALID_ARGUMENT;
    }

    if (Desc.OITLayerCount > RADIENT_MAX_OIT_LAYER_COUNT)
    {
        LOG_ERROR_MESSAGE("Invalid Radient OIT layer count ", Desc.OITLayerCount,
                          ". The maximum supported count is ", RADIENT_MAX_OIT_LAYER_COUNT);
        return RADIENT_STATUS_INVALID_ARGUMENT;
    }

    if (m_pBackend == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    RadientRendererImpl::CreateInfo RendererCI{};
    RendererCI.Desc          = Desc;
    RendererCI.pThreadPool   = m_pThreadPool;
    RendererCI.pBackend      = m_pBackend;
    RendererCI.pAssetManager = m_pAssetManager;

    try
    {
        RefCntAutoPtr<IRadientRenderer> pRenderer = RadientRendererImpl::Create(RendererCI);
        *ppRenderer                               = pRenderer.Detach();
    }
    catch (const std::exception& Error)
    {
        LOG_ERROR_MESSAGE("Failed to create Radient renderer: ", Error.what());
        return RADIENT_STATUS_FAILED;
    }
    catch (...)
    {
        LOG_ERROR_MESSAGE("Failed to create Radient renderer");
        return RADIENT_STATUS_FAILED;
    }

    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientEngineImpl::CreateRenderTarget(const RadientRenderTargetDesc& Desc, IRadientRenderTarget** ppTarget)
{
    if (ppTarget == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    DEV_CHECK_ERR(*ppTarget == nullptr, "Output render target pointer must be null. Overwriting a non-null output pointer may result in memory leaks.");
    *ppTarget = nullptr;

    if (Desc.pColorRTV != nullptr && Desc.pColorRTV->GetDesc().ViewType != TEXTURE_VIEW_RENDER_TARGET)
    {
        LOG_ERROR_MESSAGE("Cannot create a Radient render target: pColorRTV must be a render-target view");
        return RADIENT_STATUS_INVALID_ARGUMENT;
    }

    if (Desc.pDepthDSV != nullptr && Desc.pDepthDSV->GetDesc().ViewType != TEXTURE_VIEW_DEPTH_STENCIL)
    {
        LOG_ERROR_MESSAGE("Cannot create a Radient render target: pDepthDSV must be a writable depth-stencil view");
        return RADIENT_STATUS_INVALID_ARGUMENT;
    }

    RefCntAutoPtr<IRadientRenderTarget> pTarget = RadientRenderTargetImpl::Create(Desc);
    *ppTarget                                   = pTarget.Detach();
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientEngineImpl::CreatePixelReadback(IRadientPixelReadback** ppReadback)
{
    if (ppReadback == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    DEV_CHECK_ERR(*ppReadback == nullptr, "Output pixel readback pointer must be null.");
    *ppReadback = nullptr;

    IRenderDevice* const pDevice = m_pBackend ? m_pBackend->GetNativeDevice() : nullptr;
    if (pDevice == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    try
    {
        RefCntAutoPtr<IRadientPixelReadback> pReadback{MakeNewRCObj<RadientPixelReadbackImpl>()(pDevice)};
        *ppReadback = pReadback.Detach();
        return RADIENT_STATUS_OK;
    }
    catch (const std::exception& Error)
    {
        LOG_ERROR_MESSAGE("Failed to create Radient pixel readback: ", Error.what());
        return RADIENT_STATUS_FAILED;
    }
}

RADIENT_STATUS DILIGENT_GLOBAL_FUNCTION(CreateRadientEngine)(const RadientEngineCreateInfo& EngineCI,
                                                             IRadientEngine**               ppEngine)
{
    if (ppEngine == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    DEV_CHECK_ERR(*ppEngine == nullptr, "Output engine pointer must be null. Overwriting a non-null output pointer may result in memory leaks.");
    *ppEngine = nullptr;

    RadientEngineCreateInfo NormalizedCI = EngineCI;
    if (NormalizedCI.Backend.pDevice != nullptr && !NormalizeResourceManagerCreateInfo(NormalizedCI.Resources))
        return RADIENT_STATUS_INVALID_ARGUMENT;

    RefCntAutoPtr<IRadientEngine> pEngine = RadientEngineImpl::Create(NormalizedCI);
    *ppEngine                             = pEngine.Detach();
    return RADIENT_STATUS_OK;
}

} // namespace Diligent
