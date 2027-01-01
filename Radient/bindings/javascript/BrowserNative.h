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

// Private bridge used by RadientBrowser.mjs. Native graphics interfaces do not
// cross the JavaScript boundary; ordinary Radient interfaces use generated glue.
#include "../../interface/RadientEngine.h"
#include "../../../../DiligentCore/Graphics/GraphicsTools/interface/RenderStateCache.h"

DILIGENT_BEGIN_NAMESPACE(Diligent)
#include "../../../../DiligentCore/Primitives/interface/DefineRefMacro.h"

/// Compression for newly archived shaders in the browser render state cache.
DILIGENT_TYPED_ENUM(RADIENT_SHADER_CACHE_COMPRESSION_MODE, Uint8)
{
    /// Store shaders without compression.
    RADIENT_SHADER_CACHE_COMPRESSION_MODE_NONE = 0,

    /// Favor compression speed. This is the browser default.
    RADIENT_SHADER_CACHE_COMPRESSION_MODE_FAST,

    /// Favor smaller archives at the cost of slower compression.
    RADIENT_SHADER_CACHE_COMPRESSION_MODE_HIGH
};

/// Browser engine settings resolved by RadientBrowser.mjs before Wasm startup.
struct RadientBrowserEngineCreateInfo
{
    /// Radient settings, including the asset worker count.
    RadientEngineCreateInfo Engine DEFAULT_INITIALIZER({});

    /// Number of shader compilation workers for the WebGPU device.
    Uint32 NumShaderCompilationThreads DEFAULT_INITIALIZER(0);

    /// Optional archive from ExportRadientRenderStateCache. Provide both data and
    /// a nonzero size, or neither. The engine copies the bytes during creation
    /// and ignores rejected archive contents.
    const void* pRenderStateCacheData DEFAULT_INITIALIZER(nullptr);
    Uint32 RenderStateCacheSize       DEFAULT_INITIALIZER(0);

    /// Imported shaders retain their original compression.
    RADIENT_SHADER_CACHE_COMPRESSION_MODE ShaderCacheCompressionMode DEFAULT_INITIALIZER(RADIENT_SHADER_CACHE_COMPRESSION_MODE_FAST);
};
typedef struct RadientBrowserEngineCreateInfo RadientBrowserEngineCreateInfo;

/// Attaches to the preinitialized WebGPU device. Both worker counts must be
/// positive and fit in the module's available preloaded workers.
RADIENT_STATUS DILIGENT_GLOBAL_FUNCTION(CreateRadientBrowserEngine)(const RadientBrowserEngineCreateInfo REF CreateInfo,
                                                                    IRadientEngine**                         ppEngine);

/// Serializes loaded and newly created render states into a read-only blob.
/// Call between frames after pending shader and pipeline creation has finished.
RADIENT_STATUS DILIGENT_GLOBAL_FUNCTION(ExportRadientRenderStateCache)(IRadientEngine*    pEngine,
                                                                       IRadientDataBlob** ppBlob);

/// Reads cumulative shader and pipeline lookup counters without serializing the cache.
RADIENT_STATUS DILIGENT_GLOBAL_FUNCTION(GetRadientRenderStateCacheStats)(IRadientEngine*           pEngine,
                                                                         RenderStateCacheStats REF Stats);

/// Inspects a serialized render state cache without loading it into an engine.
RADIENT_STATUS DILIGENT_GLOBAL_FUNCTION(GetRadientArchiveStats)(const void*      pData,
                                                                Uint32           Size,
                                                                ArchiveStats REF Stats);

/// Creates a render target for the canvas temporarily registered by RadientBrowser.mjs.
RADIENT_STATUS DILIGENT_GLOBAL_FUNCTION(CreateRadientCanvasRenderTarget)(IRadientEngine*        pEngine,
                                                                         IRadientRenderTarget** ppTarget,
                                                                         Bool EnableCapture     DEFAULT_VALUE(False));

/// Resizes the canvas swap chain between frames, in physical pixels.
RADIENT_STATUS DILIGENT_GLOBAL_FUNCTION(ResizeRadientCanvas)(IRadientRenderTarget* pTarget, Uint32 Width, Uint32 Height);

/// Presents the supplied canvases and completes one frame on the engine's immediate context.
/// Supply each swap chain once. The target list is processed in order without deduplication.
/// With no canvases, submits pending offscreen work and performs the same frame cleanup.
RADIENT_STATUS DILIGENT_GLOBAL_FUNCTION(PresentRadientFrame)(IRadientEngine*              pEngine,
                                                             IRadientRenderTarget* const* ppTargets,
                                                             Uint32                       TargetCount);

/// Cancels pending uploads before releasing the engine and its worker pool.
RADIENT_STATUS DILIGENT_GLOBAL_FUNCTION(StopRadientBrowserEngine)(IRadientEngine* pEngine);

#include "../../../../DiligentCore/Primitives/interface/UndefRefMacro.h"
DILIGENT_END_NAMESPACE
