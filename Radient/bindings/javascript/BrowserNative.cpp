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

#include "BrowserNative.h"
#include "RefCntAutoPtr.hpp"

#if WEBGPU_SUPPORTED
#    include "EngineFactoryWebGPU.h"
#    include <webgpu/webgpu.h>
#    include <emscripten/em_js.h>
#    include <emscripten/html5.h>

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

RADIENT_STATUS CreateRadientBrowserEngine(const RadientEngineCreateInfo& CreateInfo, IRadientEngine** ppEngine)
{
    if (ppEngine == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;
    *ppEngine = nullptr;

#if WEBGPU_SUPPORTED
    IEngineFactoryWebGPU* const   pFactory = GetEngineFactoryWebGPU();
    RefCntAutoPtr<IRenderDevice>  pDevice;
    RefCntAutoPtr<IDeviceContext> pContext;
    // Use the same asynchronous JavaScript device initialization and native
    // attachment path as Diligent's Emscripten samples.
    WGPUDevice             Device   = emscripten_webgpu_get_device();
    WGPUInstance           Instance = wgpuCreateInstance(nullptr);
    EngineWebGPUCreateInfo EngineCI;
    pFactory->AttachToWebGPUDevice(Instance, nullptr, Device, EngineCI, &pDevice, &pContext);
    if (!pDevice || !pContext)
        return RADIENT_STATUS_FAILED;

    RadientEngineCreateInfo CI   = CreateInfo;
    CI.Backend.pDevice           = pDevice;
    CI.Backend.pImmediateContext = pContext;
    return CreateRadientEngine(CI, ppEngine);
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
