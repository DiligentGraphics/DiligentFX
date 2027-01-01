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

#include "BrowserNative.h"
#include "Errors.hpp"
#include "RefCntAutoPtr.hpp"

#if WEBGPU_SUPPORTED
#    include "EngineFactoryWebGPU.h"
#    if DILIGENT_RENDER_STATE_CACHE_SUPPORTED
#        include "ArchiverFactoryLoader.h"
#        include "DataBlobImpl.hpp"
#        include "ProxyDataBlob.hpp"
#    endif
#    include <webgpu/webgpu.h>
#    include <emscripten/em_js.h>
#    include <emscripten/html5.h>

EM_JS(unsigned, GetAvailableRadientWorkers, (), {
    return PThread.unusedWorkers.length;
});

// Check the registration before Emscripten can fall back to document.querySelector.
// The generated factory is also callable directly, including from a raw Wasm module.
EM_JS(bool, IsRadientCanvasAvailable, (const char* selector), {
    const canvas = specialHTMLTargets[UTF8ToString(selector)];
    return typeof HTMLCanvasElement !== "undefined" && canvas instanceof HTMLCanvasElement &&
           canvas.getContext("webgpu")?.getConfiguration?.() === null;
});
#endif

namespace Diligent
{

#if DILIGENT_RENDER_STATE_CACHE_SUPPORTED
// Version of the browser's cache contents, independent of Core's archive format.
static constexpr Uint32 RenderStateCacheContentVersion = 1;

// The engine retains the backend and its cache for the duration of the call.
static RADIENT_STATUS GetBrowserRenderStateCache(IRadientEngine* pEngine, IRenderStateCache*& pCache)
{
    RefCntAutoPtr<IRadientBackend> pBackend;
    const RADIENT_STATUS           Status = pEngine->GetBackend(&pBackend);
    if (RADIENT_FAILED(Status))
        return Status;

    pCache = pBackend->GetNativeRenderStateCache();
    return pCache != nullptr ? RADIENT_STATUS_OK : RADIENT_STATUS_UNSUPPORTED;
}

#    if WEBGPU_SUPPORTED
static bool LoadBrowserRenderStateCache(IRenderStateCache& Cache, const RadientBrowserEngineCreateInfo& CreateInfo)
{
    try
    {
        // The binding releases its temporary span on return. Load retains the
        // native blob, so the cache needs no further copy of the archive.
        const RefCntAutoPtr<DataBlobImpl> pData = DataBlobImpl::Create(CreateInfo.RenderStateCacheSize, CreateInfo.pRenderStateCacheData);
        return pData && Cache.Load(pData, RenderStateCacheContentVersion);
    }
    catch (...)
    {
        // An exception while indexing the archive may leave partial entries.
        Cache.Reset();
        return false;
    }
}
#    endif
#endif

RADIENT_STATUS CreateRadientBrowserEngine(const RadientBrowserEngineCreateInfo& CreateInfo,
                                          IRadientEngine**                      ppEngine)
{
    if (ppEngine == nullptr)
    {
        LOG_ERROR_MESSAGE("Cannot create the Radient browser engine because ppEngine is null.");
        return RADIENT_STATUS_INVALID_ARGUMENT;
    }
    *ppEngine = nullptr;

#if WEBGPU_SUPPORTED
    // A dynamically started worker needs the browser event loop to initialize.
    // Even direct factory calls must be safe to join before returning to that loop.
    if (CreateInfo.Engine.WorkerThreadCount == 0)
    {
        LOG_ERROR_MESSAGE("CreateInfo.Engine.WorkerThreadCount must be greater than zero. "
                          "Resolve the asset worker count before preloading Wasm workers.");
        return RADIENT_STATUS_INVALID_ARGUMENT;
    }
    if (CreateInfo.NumShaderCompilationThreads == 0)
    {
        LOG_ERROR_MESSAGE("CreateInfo.NumShaderCompilationThreads must be greater than zero. "
                          "Resolve the shader compilation worker count before preloading Wasm workers.");
        return RADIENT_STATUS_INVALID_ARGUMENT;
    }

    const Uint64 RequiredWorkers  = Uint64{CreateInfo.Engine.WorkerThreadCount} + CreateInfo.NumShaderCompilationThreads;
    const Uint32 AvailableWorkers = GetAvailableRadientWorkers();
    if (RequiredWorkers > AvailableWorkers)
    {
        LOG_ERROR_MESSAGE("The browser engine requires ", RequiredWorkers, " workers (",
                          CreateInfo.Engine.WorkerThreadCount, " for assets and ",
                          CreateInfo.NumShaderCompilationThreads, " for shader compilation), but only ",
                          AvailableWorkers, " preloaded workers are available.");
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    IEngineFactoryWebGPU* const   pFactory = GetEngineFactoryWebGPU();
    RefCntAutoPtr<IRenderDevice>  pDevice;
    RefCntAutoPtr<IDeviceContext> pContext;
    // Use the same asynchronous JavaScript device initialization and native
    // attachment path as Diligent's Emscripten samples.
    WGPUDevice             Device   = emscripten_webgpu_get_device();
    WGPUInstance           Instance = wgpuCreateInstance(nullptr);
    EngineWebGPUCreateInfo EngineCI;
    EngineCI.NumAsyncShaderCompilationThreads = CreateInfo.NumShaderCompilationThreads;
    pFactory->AttachToWebGPUDevice(Instance, nullptr, Device, EngineCI, &pDevice, &pContext);
    if (!pDevice || !pContext)
    {
        LOG_ERROR_MESSAGE("Failed to attach the Radient browser engine to the preinitialized WebGPU device.");
        return RADIENT_STATUS_FAILED;
    }

    RadientEngineCreateInfo CI   = CreateInfo.Engine;
    CI.Backend.pDevice           = pDevice;
    CI.Backend.pImmediateContext = pContext;
#    if DILIGENT_RENDER_STATE_CACHE_SUPPORTED
    if ((CreateInfo.pRenderStateCacheData == nullptr) != (CreateInfo.RenderStateCacheSize == 0))
    {
        LOG_ERROR_MESSAGE("Render state cache data and a nonzero byte count must be supplied together.");
        return RADIENT_STATUS_INVALID_ARGUMENT;
    }

    RenderStateCacheCreateInfo CacheCI{pDevice, LoadAndGetArchiverFactory(), RENDER_STATE_CACHE_LOG_LEVEL_DISABLED};
    switch (CreateInfo.ShaderCacheCompressionMode)
    {
        case RADIENT_SHADER_CACHE_COMPRESSION_MODE_NONE: CacheCI.CompressionMode = ARCHIVE_COMPRESSION_MODE_NONE; break;
        case RADIENT_SHADER_CACHE_COMPRESSION_MODE_FAST: CacheCI.CompressionMode = ARCHIVE_COMPRESSION_MODE_FAST; break;
        case RADIENT_SHADER_CACHE_COMPRESSION_MODE_HIGH: CacheCI.CompressionMode = ARCHIVE_COMPRESSION_MODE_HIGH; break;
        default:
            LOG_ERROR_MESSAGE("Invalid shader cache compression mode.");
            return RADIENT_STATUS_INVALID_ARGUMENT;
    }

    RefCntAutoPtr<IRenderStateCache> pStateCache;
    CreateRenderStateCache(CacheCI, &pStateCache);
    if (!pStateCache)
    {
        LOG_WARNING_MESSAGE("Failed to create the render state cache. Continuing without caching.");
    }
    else if (CreateInfo.pRenderStateCacheData != nullptr && !LoadBrowserRenderStateCache(*pStateCache, CreateInfo))
    {
        LOG_WARNING_MESSAGE("Failed to load the render state cache. Starting with an empty cache.");
    }
    CI.Backend.pStateCache = pStateCache;
#    else
    if (CreateInfo.pRenderStateCacheData != nullptr || CreateInfo.RenderStateCacheSize != 0)
    {
        LOG_WARNING_MESSAGE("Ignoring the render state cache because this build lacks archiver support.");
    }
#    endif
    return CreateRadientEngine(CI, ppEngine);
#else
    LOG_ERROR_MESSAGE("Creating a Radient browser engine requires a Wasm build with WebGPU support.");
    return RADIENT_STATUS_UNSUPPORTED;
#endif
}

RADIENT_STATUS ExportRadientRenderStateCache(IRadientEngine* pEngine, IRadientDataBlob** ppBlob)
{
    if (ppBlob == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;
    *ppBlob = nullptr;
    if (pEngine == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

#if DILIGENT_RENDER_STATE_CACHE_SUPPORTED
    IRenderStateCache*   pStateCache = nullptr;
    const RADIENT_STATUS Status      = GetBrowserRenderStateCache(pEngine, pStateCache);
    if (RADIENT_FAILED(Status))
        return Status;

    RefCntAutoPtr<IDataBlob> pData;
    const Bool               Serialized = pStateCache->WriteToBlob(RenderStateCacheContentVersion, &pData);
    if (!Serialized || !pData)
    {
        LOG_ERROR_MESSAGE("Failed to serialize the Radient browser render state cache.");
        return RADIENT_STATUS_FAILED;
    }

    // Transfer the archive's reference to the read-only binding wrapper.
    // JavaScript copies the bytes out of Wasm before releasing the wrapper.
    RadientDataBlobCreateInfo BlobCI;
    BlobCI.Size      = pData->GetSize();
    BlobCI.pData     = pData->GetConstDataPtr();
    BlobCI.pUserData = pData.RawPtr();
    BlobCI.OnDestroy = [](void* pUserData) {
        static_cast<IDataBlob*>(pUserData)->Release();
    };
    const RADIENT_STATUS Result = CreateRadientDataBlob(BlobCI, RADIENT_DATA_BLOB_STORAGE_MODE_REFERENCE, ppBlob);
    if (RADIENT_SUCCEEDED(Result))
    {
        pData.Detach();
    }
    return Result;
#else
    return RADIENT_STATUS_UNSUPPORTED;
#endif
}

RADIENT_STATUS GetRadientRenderStateCacheStats(IRadientEngine* pEngine, RenderStateCacheStats& Stats)
{
    Stats = {};
    if (pEngine == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

#if DILIGENT_RENDER_STATE_CACHE_SUPPORTED
    IRenderStateCache*   pStateCache = nullptr;
    const RADIENT_STATUS Status      = GetBrowserRenderStateCache(pEngine, pStateCache);
    if (RADIENT_FAILED(Status))
        return Status;

    pStateCache->GetStats(Stats);
    return RADIENT_STATUS_OK;
#else
    return RADIENT_STATUS_UNSUPPORTED;
#endif
}

RADIENT_STATUS GetRadientArchiveStats(const void* pData, Uint32 Size, ArchiveStats& Stats)
{
    Stats = {};
    if (pData == nullptr || Size == 0)
        return RADIENT_STATUS_INVALID_ARGUMENT;

#if WEBGPU_SUPPORTED && DILIGENT_RENDER_STATE_CACHE_SUPPORTED
    IArchiverFactory* const pFactory = LoadAndGetArchiverFactory();
    if (pFactory == nullptr)
        return RADIENT_STATUS_UNSUPPORTED;

    // GetArchiveStats only borrows the binding's byte span during this call.
    const auto pArchive = ProxyDataBlob::Create(pData, Size);
    return pFactory->GetArchiveStats(pArchive, Stats) ? RADIENT_STATUS_OK : RADIENT_STATUS_FAILED;
#else
    return RADIENT_STATUS_UNSUPPORTED;
#endif
}

RADIENT_STATUS CreateRadientCanvasRenderTarget(IRadientEngine* pEngine, IRadientRenderTarget** ppTarget, Bool EnableCapture)
{
    if (ppTarget == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;
    *ppTarget = nullptr;
    if (pEngine == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

#if WEBGPU_SUPPORTED
    static constexpr char CanvasSelector[] = "!radient-canvas";
    if (!IsRadientCanvasAvailable(CanvasSelector))
        return RADIENT_STATUS_INVALID_OPERATION;

    RefCntAutoPtr<IRadientBackend> pBackend;
    const RADIENT_STATUS           Status = pEngine->GetBackend(&pBackend);
    if (RADIENT_FAILED(Status))
        return Status;
    IRenderDevice* const  pDevice  = pBackend->GetNativeDevice();
    IDeviceContext* const pContext = pBackend->GetNativeImmediateContext();
    if (pDevice == nullptr || pContext == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    // The selector is registered only for this call. Explicit dimensions let
    // WebGPU use the retained surface on resize without looking it up again.
    int Width  = 0;
    int Height = 0;
    if (emscripten_get_canvas_element_size(CanvasSelector, &Width, &Height) != EMSCRIPTEN_RESULT_SUCCESS || Width <= 0 || Height <= 0)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    SwapChainDesc SCDesc;
    SCDesc.Width             = static_cast<Uint32>(Width);
    SCDesc.Height            = static_cast<Uint32>(Height);
    SCDesc.DepthBufferFormat = TEX_FORMAT_UNKNOWN; // Tessera manages its own depth buffers. Texture previews only need color.
    SCDesc.IsPrimary         = false; // PresentRadientFrame completes the shared context once for all canvases.
    if (EnableCapture)
        SCDesc.Usage |= SWAP_CHAIN_USAGE_COPY_SOURCE;
    RefCntAutoPtr<ISwapChain> pSwapChain;
    GetEngineFactoryWebGPU()->CreateSwapChainWebGPU(pDevice, pContext, SCDesc, NativeWindow{CanvasSelector}, &pSwapChain);
    if (!pSwapChain)
        return RADIENT_STATUS_FAILED;

    RadientRenderTargetDesc Desc;
    Desc.Name       = "Radient canvas";
    Desc.pSwapChain = pSwapChain;
    return pEngine->CreateRenderTarget(Desc, ppTarget);
#else
    return RADIENT_STATUS_UNSUPPORTED;
#endif
}

RADIENT_STATUS ResizeRadientCanvas(IRadientRenderTarget* pTarget, Uint32 Width, Uint32 Height)
{
    if (pTarget == nullptr || Width == 0 || Height == 0)
        return RADIENT_STATUS_INVALID_ARGUMENT;
    ISwapChain* const pSwapChain = pTarget->GetSwapChain();
    if (pSwapChain == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;
    pSwapChain->Resize(Width, Height);
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS PresentRadientFrame(IRadientEngine* pEngine, IRadientRenderTarget* const* ppTargets, Uint32 TargetCount)
{
    if (pEngine == nullptr || (TargetCount != 0 && ppTargets == nullptr))
        return RADIENT_STATUS_INVALID_ARGUMENT;

    RefCntAutoPtr<IRadientBackend> pBackend;
    const RADIENT_STATUS           Status = pEngine->GetBackend(&pBackend);
    if (RADIENT_FAILED(Status))
        return Status;
    IRenderDevice* const  pDevice  = pBackend->GetNativeDevice();
    IDeviceContext* const pContext = pBackend->GetNativeImmediateContext();
    if (pDevice == nullptr || pContext == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    // Check the entire batch before submitting anything or releasing a back buffer.
    for (Uint32 i = 0; i < TargetCount; ++i)
    {
        if (ppTargets[i] == nullptr)
            return RADIENT_STATUS_INVALID_ARGUMENT;
        ISwapChain* const pSwapChain = ppTargets[i]->GetSwapChain();
        if (pSwapChain == nullptr || pSwapChain->GetDesc().IsPrimary)
            return RADIENT_STATUS_INVALID_OPERATION;
    }

    // WebGPU Present flushes the context and releases that canvas's current texture.
    if (TargetCount == 0)
        pContext->Flush();
    for (Uint32 i = 0; i < TargetCount; ++i)
        ppTargets[i]->GetSwapChain()->Present();

    pContext->FinishFrame();
    pDevice->ReleaseStaleResources();
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS StopRadientBrowserEngine(IRadientEngine* pEngine)
{
    if (pEngine == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;
    RefCntAutoPtr<IRadientBackend> pBackend;
    RADIENT_STATUS                 Status = pEngine->GetBackend(&pBackend);
    if (RADIENT_FAILED(Status))
        return Status;
    RefCntAutoPtr<IRadientAssetManager> pAssets;
    Status = pEngine->GetAssetManager(&pAssets);
    if (RADIENT_FAILED(Status))
        return Status;
    return pAssets->Stop(pBackend->GetNativeImmediateContext());
}

} // namespace Diligent
