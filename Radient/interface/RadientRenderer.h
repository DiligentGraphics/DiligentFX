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
/// Defines Radient renderer interfaces.

#include "RadientAssets.h"
#include "RadientBackend.h"
#include "RadientPixelReadback.h"
#include "RadientRenderTarget.h"
#include "RadientScene.h"
#include "RadientView.h"

DILIGENT_BEGIN_NAMESPACE(Diligent)

typedef struct IRadientRenderer IRadientRenderer;

/// Maximum supported number of morph targets blended by one drawable.
/// This limits the active palette, not the number of targets stored in a mesh.
static DILIGENT_CONSTEXPR Uint32 RADIENT_MAX_ACTIVE_MORPH_TARGET_COUNT = 64;

/// Maximum supported number of depth-sorted OIT layers per pixel.
static DILIGENT_CONSTEXPR Uint32 RADIENT_MAX_OIT_LAYER_COUNT = 8;


/// Renderer description.
struct RadientRendererDesc
{
    /// Renderer name.
    const Char* Name DEFAULT_INITIALIZER(nullptr);

    /// Enables asynchronous compilation of geometry and texture preview pipelines.
    ///
    /// When enabled, geometry drawables are skipped until their pipeline state
    /// is ready instead of blocking the render call. RenderTexture() returns
    /// RADIENT_STATUS_PENDING while its pipeline is compiling.
    Bool EnableAsyncPipelineCompilation DEFAULT_INITIALIZER(True);

    /// Number of texture slots in each material SRB. Zero selects the default
    /// value of 8. The value must not exceed the number of PBR texture attributes.
    Uint32 MaterialTextureSlotCount DEFAULT_INITIALIZER(8);

    /// Maximum number of compatible primitives submitted in one multi-draw batch.
    /// Zero selects the default value of 16; one disables batching.
    ///
    /// Multi-draw is automatically disabled when the backend cannot provide a
    /// primitive ID through native multi-draw or base-instance emulation.
    Uint32 MultiDrawBatchSize DEFAULT_INITIALIZER(16);

    /// Maximum number of morph targets blended by one drawable. Targets with
    /// the greatest absolute weights are selected. Zero disables morph-target
    /// rendering. Values above RADIENT_MAX_ACTIVE_MORPH_TARGET_COUNT cause
    /// IRadientEngine::CreateRenderer() to return RADIENT_STATUS_INVALID_ARGUMENT.
    Uint32 MaxActiveMorphTargetCount DEFAULT_INITIALIZER(4);

    /// Duration, in seconds, over which newly ready post-processing effects
    /// fade in. Zero applies effects immediately.
    Float32 PostFXTransitionDuration DEFAULT_INITIALIZER(1.f);

    /// Number of depth-sorted layers per pixel for order-independent transparency
    /// (OIT). Additional fragments contribute to an approximate background layer.
    /// Zero disables OIT and uses conventional alpha blending.
    ///
    /// Each layer requires 4 bytes per pixel in addition to the shared tail texture.
    /// The layer buffer must fit the device's storage buffer limits at the view's
    /// resolution. Values above RADIENT_MAX_OIT_LAYER_COUNT cause
    /// IRadientEngine::CreateRenderer() to return RADIENT_STATUS_INVALID_ARGUMENT.
    Uint32 OITLayerCount DEFAULT_INITIALIZER(0);
};
typedef struct RadientRendererDesc RadientRendererDesc;


/// Renderer frame attributes.
struct RadientFrameAttribs
{
    /// Optional device context for local rendering. If null, the renderer uses
    /// the immediate context provided by its backend. The context must remain
    /// valid until EndFrame() is called.
    IDeviceContext* pDeviceContext DEFAULT_INITIALIZER(nullptr);

    /// Time since the previous application render frame, in seconds.
    double DeltaTime DEFAULT_INITIALIZER(0.0);

    /// Absolute application time, in seconds.
    double Time DEFAULT_INITIALIZER(0.0);
};
typedef struct RadientFrameAttribs RadientFrameAttribs;


/// Per-view render call attributes.
struct RadientRenderAttribs
{
    /// View to render. It must have been created by the renderer receiving this call.
    IRadientView* pView DEFAULT_INITIALIZER(nullptr);
};
typedef struct RadientRenderAttribs RadientRenderAttribs;


/// Attributes for IRadientRenderer::RenderTexture().
struct RadientRenderTextureAttribs
{
    /// Required filterable 2D texture asset from this engine. For an atlased
    /// texture, the renderer selects the asset's region and array slice.
    IRadientTextureAsset* pTexture DEFAULT_INITIALIZER(nullptr);

    /// Required color target on the renderer's device. Supply an explicit color
    /// view or a swap chain. Only sRGB render target views encode the output
    /// as sRGB. The depth buffer is unused.
    IRadientRenderTarget* pRenderTarget DEFAULT_INITIALIZER(nullptr);

    /// Optional context on the renderer's device. Defaults to the active frame's
    /// context, or the backend's immediate context outside a frame.
    IDeviceContext* pDeviceContext DEFAULT_INITIALIZER(nullptr);

    /// Destination rectangle in pixels relative to the target's top-left corner.
    /// All zeros select the entire target. Otherwise both dimensions must be
    /// positive and the rectangle must fit entirely within the target.
    /// Pixels outside the rectangle are preserved.
    RadientRect DstRect;

    /// Map sampled channels before compositing straight alpha over a checkerboard.
    /// Output is opaque. Set A to RADIENT_TEXTURE_COMPONENT_SWIZZLE_ONE to ignore
    /// transparency. The default mapping preserves all four channels.
    RadientTextureComponentMapping Swizzle;

    /// When true (the default), scale the image uniformly to fit DstRect,
    /// center it, and fill unused space with dark gray. A fitted dimension of
    /// one pixel or less occupies one row or column. When two are equally close
    /// to the center, the upper row or left column is used.
    /// When false, stretch the image to fill DstRect.
    Bool PreserveAspectRatio DEFAULT_INITIALIZER(True);

    /// Decode source RGB through an sRGB view when true and available.
    /// Decoding precedes filtering and swizzling. Source alpha is always linear.
    Bool IsSRGB DEFAULT_INITIALIZER(False);
};
typedef struct RadientRenderTextureAttribs RadientRenderTextureAttribs;


/// Inputs to IRadientRenderer::CreatePreviewMaterial().
struct RadientPreviewMaterialCreateInfo
{
    /// Optional mesh supplying UV coverage. Without a mesh, sample the unit square.
    IRadientMeshAsset* pMesh DEFAULT_INITIALIZER(nullptr);

    /// Zero-based index into pMesh's primitives. Must be zero without a mesh.
    Uint32 PrimitiveIndex DEFAULT_INITIALIZER(0);

    /// Effective standard material. Null selects the primitive's default material.
    IRadientMaterialAsset* pMaterial DEFAULT_INITIALIZER(nullptr);
};
typedef struct RadientPreviewMaterialCreateInfo RadientPreviewMaterialCreateInfo;

/// Attributes for IRadientRenderer::ReadPixels().
struct RadientReadPixelsAttribs
{
    /// Source color target on the renderer's device. An explicit color view
    /// takes precedence over the swap chain, as in IRadientRenderTarget::GetColorRTV().
    IRadientRenderTarget* pRenderTarget DEFAULT_INITIALIZER(nullptr);

    /// Idle readback object created for the same device.
    IRadientPixelReadback* pReadback DEFAULT_INITIALIZER(nullptr);

    /// Immediate graphics context on that device. Defaults to the active frame's
    /// context or the backend's immediate context outside a frame.
    IDeviceContext* pDeviceContext DEFAULT_INITIALIZER(nullptr);

    /// Top-left origin in the color view's selected mip. All zeros select the
    /// entire view. Otherwise the rectangle must be nonempty and in bounds.
    RadientRect SrcRect;
};
typedef struct RadientReadPixelsAttribs RadientReadPixelsAttribs;


// {B4FB1E81-1497-49A3-AD09-468EA85E3DC9}
static DILIGENT_CONSTEXPR INTERFACE_ID IID_RadientRenderer =
    { 0xb4fb1e81, 0x1497, 0x49a3, { 0xad, 0x9, 0x46, 0x8e, 0xa8, 0x5e, 0x3d, 0xc9 } };

#define DILIGENT_INTERFACE_NAME IRadientRenderer
#include "../../../DiligentCore/Primitives/interface/DefineInterfaceHelperMacros.h"

#define IRadientRendererInclusiveMethods \
    IObjectInclusiveMethods;             \
    IRadientRendererMethods RadientRenderer

// clang-format off

/// Scene renderer interface.
DILIGENT_BEGIN_INTERFACE(IRadientRenderer, IObject)
{
    /// Returns the renderer description.
    VIRTUAL const RadientRendererDesc REF METHOD(GetDesc)(THIS) CONST PURE;

    /// Creates a persistent render view owned by this renderer.
    /// The view can only be rendered by this renderer, including after its
    /// scene or render target changes. The view does not retain the renderer.
    VIRTUAL RADIENT_STATUS METHOD(CreateView)(THIS_
                                              const RadientViewDesc REF Desc,
                                              IRadientView**            ppView) PURE;

    /// Begins an application render frame.
    ///
    /// Zero or more views may be rendered before EndFrame() is called. Frames
    /// may not be nested. After this method succeeds, EndFrame() must be called
    /// regardless of the status returned by Render().
    VIRTUAL RADIENT_STATUS METHOD(BeginFrame)(THIS_
                                              const RadientFrameAttribs REF Attribs) PURE;

    /// Renders one view in the current application frame. Returns
    /// RADIENT_STATUS_PENDING when the view is rendered with ready content
    /// while renderer-specific drawable resources are still being prepared
    /// asynchronously. BeginFrame() must have succeeded before this method is
    /// called. Returns RADIENT_STATUS_INVALID_ARGUMENT if the view was created
    /// by another renderer; the view and scene are not modified in this case.
    ///
    /// The scene follows the single-renderer lifetime restriction documented by
    /// IRadientScene. Rendering a scene previously rendered by another renderer
    /// may return RADIENT_STATUS_INVALID_OPERATION. This call requires exclusive
    /// access to the scene as described by IRadientScene's synchronization contract.
    VIRTUAL RADIENT_STATUS METHOD(Render)(THIS_
                                          const RadientRenderAttribs REF Attribs) PURE;

    /// Ends the current application render frame.
    VIRTUAL RADIENT_STATUS METHOD(EndFrame)(THIS) PURE;

    /// Draws a 2D texture without requiring a scene, view, or active frame.
    ///
    /// Call on the render thread outside native render passes. The draw changes
    /// the context's render targets, viewport, pipeline, and shader bindings.
    /// It does not advance frame history, process uploads, flush the context,
    /// or present the target.
    ///
    /// Returns RADIENT_STATUS_OK once the draw is recorded. Returns
    /// RADIENT_STATUS_PENDING without drawing while the texture or pipeline
    /// is being prepared. Outside a frame, advance uploads with
    /// IRadientAssetManager::UpdateGPUResources() on the immediate context.
    ///
    /// Presenting the primary swap chain normally handles submission and
    /// frame cleanup for its immediate context. If the application does not
    /// present a primary swap chain on that context, call the following methods
    /// once per offscreen batch of updates and draws, even if the preview is
    /// still pending.
    /// \code
    /// pContext->Flush();
    /// pContext->FinishFrame();
    /// pDevice->ReleaseStaleResources();
    /// \endcode
    /// Flush() submits commands. FinishFrame() retires the context's dynamic
    /// allocations, and ReleaseStaleResources() reclaims resources the GPU
    /// has finished using. Presenting only a secondary swap chain does not
    /// perform this frame cleanup.
    ///
    /// Returns RADIENT_STATUS_INVALID_ARGUMENT for a missing texture or color
    /// target, an invalid swizzle or rectangle, or a source texture also
    /// used as the explicit color target. Returns RADIENT_STATUS_UNSUPPORTED for
    /// an unsupported texture dimension or format, RADIENT_STATUS_INVALID_OPERATION
    /// if the device or context is unavailable, and RADIENT_STATUS_OUT_OF_DATE
    /// if the target has zero size or its current color view is unavailable.
    /// Texture loading and upload errors propagate to the caller. Returns
    /// RADIENT_STATUS_FAILED if the renderer cannot prepare the draw.
    VIRTUAL RADIENT_STATUS METHOD(RenderTexture)(THIS_
                                                 const RadientRenderTextureAttribs REF Attribs) PURE;

    /// Records a copy from a single-sampled 2D color target on the render thread,
    /// inside or outside a frame and outside native render passes. For a swap-chain
    /// back buffer, enable SWAP_CHAIN_USAGE_COPY_SOURCE and call before Present().
    /// Submit the context separately. This method never presents or waits.
    ///
    /// Returns RADIENT_STATUS_OK when recorded. Poll IRadientPixelReadback::Map()
    /// for completion. Pending and mapped requests cannot be overwritten and
    /// return RADIENT_STATUS_INVALID_OPERATION. Unsupported sources return
    /// RADIENT_STATUS_UNSUPPORTED, including formats without a RADIENT_TEXTURE_FORMAT
    /// equivalent. The copy unbinds the current render targets.
    VIRTUAL RADIENT_STATUS METHOD(ReadPixels)(THIS_
                                              const RadientReadPixelsAttribs REF Attribs) PURE;

    /// Creates a preview material by folding texture contributions into the constant
    /// parameters of a standard surface material. Normal maps and baked occlusion are omitted.
    /// Each texture uses its selected UV set over [0,1] on the primitive. Missing
    /// UV sets use the unit square. Empty coverage leaves factors unchanged.
    /// Anisotropy uses the average strength and the authored rotation.
    ///
    /// Call on the render thread inside a frame, outside native render passes.
    /// Use assets from this engine and its immediate graphics context (index 0).
    /// Unsupported contexts and integer texture views return RADIENT_STATUS_UNSUPPORTED.
    /// PENDING with a null output means inputs or pipelines are still being
    /// prepared, or all readback slots are busy. Retry in a later frame.
    /// OK returns an owned, read-only material. Wait for GetRadientAssetLoadStatus()
    /// to return OK before reading its parameters.
    /// BeginFrame() polls readbacks without waiting. EndFrame() does not submit
    /// GPU commands. Present the primary swap chain or follow the offscreen
    /// submission and cleanup steps in RenderTexture() after each batch.
    /// Continue processing frames and platform events until the result is ready.
    /// Destroying the renderer cancels outstanding results.
    VIRTUAL RADIENT_STATUS METHOD(CreatePreviewMaterial)(THIS_
                                                         const RadientPreviewMaterialCreateInfo REF CreateInfo,
                                                         IRadientMaterialAsset**                    ppMaterial) PURE;
};
DILIGENT_END_INTERFACE

#include "../../../DiligentCore/Primitives/interface/UndefInterfaceHelperMacros.h"

#if DILIGENT_C_INTERFACE

#    define IRadientRenderer_GetDesc(This)                  CALL_IFACE_METHOD(RadientRenderer, GetDesc,            This)
#    define IRadientRenderer_CreateView(This, ...)          CALL_IFACE_METHOD(RadientRenderer, CreateView,         This, __VA_ARGS__)
#    define IRadientRenderer_BeginFrame(This, ...)          CALL_IFACE_METHOD(RadientRenderer, BeginFrame,         This, __VA_ARGS__)
#    define IRadientRenderer_Render(This, ...)              CALL_IFACE_METHOD(RadientRenderer, Render,             This, __VA_ARGS__)
#    define IRadientRenderer_EndFrame(This)                 CALL_IFACE_METHOD(RadientRenderer, EndFrame,           This)
#    define IRadientRenderer_RenderTexture(This, ...)       CALL_IFACE_METHOD(RadientRenderer, RenderTexture,      This, __VA_ARGS__)
#    define IRadientRenderer_ReadPixels(This, ...)          CALL_IFACE_METHOD(RadientRenderer, ReadPixels,         This, __VA_ARGS__)
#    define IRadientRenderer_CreatePreviewMaterial(This, ...) CALL_IFACE_METHOD(RadientRenderer, CreatePreviewMaterial, This, __VA_ARGS__)

#endif

// clang-format on

DILIGENT_END_NAMESPACE // namespace Diligent
