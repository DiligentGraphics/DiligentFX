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

/// \file
/// Defines the main Radient engine interface.

#include "RadientAssets.h"
#include "RadientAnimation.h"
#include "RadientPixelReadback.h"
#include "RadientRenderer.h"
#include "RadientRenderTarget.h"
#include "RadientSceneImporter.h"
#include "RadientSceneWriter.h"

DILIGENT_BEGIN_NAMESPACE(Diligent)

struct IRadientEngine;
struct IThreadPool;

/// Engine creation attributes.
struct RadientEngineCreateInfo
{
    /// Backend creation attributes.
    RadientBackendCreateInfo Backend DEFAULT_INITIALIZER({});

    /// Asset manager creation attributes.
    RadientAssetManagerCreateInfo Assets DEFAULT_INITIALIZER({});

    /// Optional thread pool used by Radient for asynchronous CPU work.
    ///
    /// If null, Radient creates an internal pool, drains its work, and joins its workers
    /// during engine destruction.
    ///
    /// For a supplied pool, Radient retains a strong reference but does not stop
    /// or join its workers. The caller owns pool shutdown and must retain its own
    /// strong reference until the workers have been stopped and joined. When
    /// shutting down the pool, first call IRadientAssetManager::Stop(), then call
    /// IThreadPool::StopThreads() from a thread outside the pool before releasing
    /// the caller's pool reference. A shared pool may remain running after a
    /// Radient engine is destroyed, provided its owner continues to retain it.
    ///
    /// Otherwise, an import worker can release the last pool reference and cause
    /// the pool to attempt to join that same worker. WaitForAllTasks() alone is
    /// not a substitute for joining: task-owned references may be released after
    /// that wait returns.
    IThreadPool* pThreadPool DEFAULT_INITIALIZER(nullptr);

    /// Number of worker threads for the internal thread pool.
    /// Zero lets Radient choose a default based on the host system.
    Uint32 WorkerThreadCount DEFAULT_INITIALIZER(0);

    /// GPU resource pool creation attributes. Used when the backend has a native device.
    RadientResourceManagerCreateInfo Resources DEFAULT_INITIALIZER({});
};
typedef struct RadientEngineCreateInfo RadientEngineCreateInfo;


// {8013033E-71B8-4FF6-B2A0-519EE11BA4E0}
static DILIGENT_CONSTEXPR INTERFACE_ID IID_RadientEngine =
    {0x8013033e, 0x71b8, 0x4ff6, {0xb2, 0xa0, 0x51, 0x9e, 0xe1, 0x1b, 0xa4, 0xe0}};


#define DILIGENT_INTERFACE_NAME IRadientEngine
#include "../../../DiligentCore/Primitives/interface/DefineInterfaceHelperMacros.h"

#define IRadientEngineInclusiveMethods \
    IObjectInclusiveMethods;           \
    IRadientEngineMethods RadientEngine

// clang-format off

/// Main Radient engine interface.
DILIGENT_BEGIN_INTERFACE(IRadientEngine, IObject)
{
    /// Returns the execution backend.
    VIRTUAL RADIENT_STATUS METHOD(GetBackend)(THIS_
                                              IRadientBackend** ppBackend) PURE;

    /// Returns the asset manager.
    VIRTUAL RADIENT_STATUS METHOD(GetAssetManager)(THIS_
                                                   IRadientAssetManager** ppAssetManager) PURE;

    /// Creates a scene.
    VIRTUAL RADIENT_STATUS METHOD(CreateScene)(THIS_
                                               const RadientSceneCreateInfo REF CreateInfo,
                                               IRadientScene**                  ppScene) PURE;

    /// Creates a writer for a scene created by this engine. All writers for the
    /// same scene modify shared state and follow IRadientScene's synchronization
    /// requirements.
    VIRTUAL RADIENT_STATUS METHOD(CreateSceneWriter)(THIS_
                                                     IRadientScene*        pScene,
                                                     IRadientSceneWriter** ppWriter) PURE;

    /// Creates a scene importer that writes into the scene through the specified writer.
    VIRTUAL RADIENT_STATUS METHOD(CreateSceneImporter)(THIS_
                                                       IRadientSceneWriter*    pWriter,
                                                       IRadientSceneImporter** ppImporter) PURE;

    /// Creates an external animation registry associated with pScene. The
    /// registry retains the scene and does not become owned by it. On success,
    /// ppRegistry receives a strong reference.
    VIRTUAL RADIENT_STATUS METHOD(CreateAnimationRegistry)(THIS_
                                                           IRadientScene*              pScene,
                                                           IRadientAnimationRegistry** ppRegistry) PURE;

    /// Creates a renderer.
    VIRTUAL RADIENT_STATUS METHOD(CreateRenderer)(THIS_
                                                  const RadientRendererDesc REF Desc,
                                                  IRadientRenderer**            ppRenderer) PURE;

    /// Creates a render target that can be shared by renderers.
    /// Returns RADIENT_STATUS_INVALID_ARGUMENT if an explicit texture view has
    /// an incompatible type. On failure, the output target is null.
    VIRTUAL RADIENT_STATUS METHOD(CreateRenderTarget)(THIS_
                                                      const RadientRenderTargetDesc REF Desc,
                                                      IRadientRenderTarget**            ppTarget) PURE;

    /// Creates a reusable pixel readback for renderers on this device. Staging
    /// resources are allocated on the first ReadPixels() and reused when compatible.
    /// Returns RADIENT_STATUS_INVALID_OPERATION on a CPU-only engine.
    VIRTUAL RADIENT_STATUS METHOD(CreatePixelReadback)(THIS_
                                                       IRadientPixelReadback** ppReadback) PURE;
};
DILIGENT_END_INTERFACE

#include "../../../DiligentCore/Primitives/interface/UndefInterfaceHelperMacros.h"

#if DILIGENT_C_INTERFACE

#    define IRadientEngine_GetBackend(This, ...)        CALL_IFACE_METHOD(RadientEngine, GetBackend,        This, __VA_ARGS__)
#    define IRadientEngine_GetAssetManager(This, ...)   CALL_IFACE_METHOD(RadientEngine, GetAssetManager,   This, __VA_ARGS__)
#    define IRadientEngine_CreateScene(This, ...)       CALL_IFACE_METHOD(RadientEngine, CreateScene,       This, __VA_ARGS__)
#    define IRadientEngine_CreateSceneWriter(This, ...) CALL_IFACE_METHOD(RadientEngine, CreateSceneWriter, This, __VA_ARGS__)
#    define IRadientEngine_CreateSceneImporter(This, ...) CALL_IFACE_METHOD(RadientEngine, CreateSceneImporter, This, __VA_ARGS__)
#    define IRadientEngine_CreateAnimationRegistry(This, ...) CALL_IFACE_METHOD(RadientEngine, CreateAnimationRegistry, This, __VA_ARGS__)
#    define IRadientEngine_CreateRenderer(This, ...)    CALL_IFACE_METHOD(RadientEngine, CreateRenderer,    This, __VA_ARGS__)
#    define IRadientEngine_CreateRenderTarget(This, ...)  CALL_IFACE_METHOD(RadientEngine, CreateRenderTarget, This, __VA_ARGS__)
#    define IRadientEngine_CreatePixelReadback(This, ...) CALL_IFACE_METHOD(RadientEngine, CreatePixelReadback, This, __VA_ARGS__)

#endif

/// Creates a Radient engine.
#include "../../../DiligentCore/Primitives/interface/DefineRefMacro.h"
RADIENT_STATUS DILIGENT_GLOBAL_FUNCTION(CreateRadientEngine)(const RadientEngineCreateInfo REF EngineCI,
                                                             IRadientEngine**                  ppEngine);
#include "../../../DiligentCore/Primitives/interface/UndefRefMacro.h"

// clang-format on

DILIGENT_END_NAMESPACE // namespace Diligent
