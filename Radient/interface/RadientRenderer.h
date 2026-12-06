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

#include "RadientBackend.h"
#include "RadientScene.h"
#include "RadientView.h"

#include "../../../DiligentCore/Graphics/GraphicsEngine/interface/TextureView.h"

DILIGENT_BEGIN_NAMESPACE(Diligent)

typedef struct IRadientRenderTarget IRadientRenderTarget;
typedef struct IRadientRenderer     IRadientRenderer;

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

    /// Enables asynchronous geometry pipeline compilation.
    ///
    /// When enabled, geometry drawables are skipped until their pipeline state
    /// is ready instead of blocking the render call.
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


/// Render target description.
struct RadientRenderTargetDesc
{
    /// Target name.
    const Char* Name DEFAULT_INITIALIZER(nullptr);

    /// Native swap chain for local presentation targets. Its current views
    /// are used when the corresponding explicit view below is null.
    ISwapChain* pSwapChain DEFAULT_INITIALIZER(nullptr);

    /// Native color render target view for local texture targets. When set,
    /// this view takes precedence over the swap-chain back buffer and must have
    /// type TEXTURE_VIEW_RENDER_TARGET.
    ITextureView* pColorRTV DEFAULT_INITIALIZER(nullptr);

    /// Native depth-stencil view for local texture targets. When set,
    /// this view takes precedence over the swap-chain depth buffer and must have
    /// type TEXTURE_VIEW_DEPTH_STENCIL (writable depth-stencil view).
    ITextureView* pDepthDSV DEFAULT_INITIALIZER(nullptr);
};
typedef struct RadientRenderTargetDesc RadientRenderTargetDesc;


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


// {E15BDBFE-2B5E-4A5A-AF6C-0B7DD326D182}
static DILIGENT_CONSTEXPR INTERFACE_ID IID_RadientRenderTarget =
    {0xe15bdbfe, 0x2b5e, 0x4a5a, {0xaf, 0x6c, 0xb, 0x7d, 0xd3, 0x26, 0xd1, 0x82}};

#define DILIGENT_INTERFACE_NAME IRadientRenderTarget
#include "../../../DiligentCore/Primitives/interface/DefineInterfaceHelperMacros.h"

#define IRadientRenderTargetInclusiveMethods \
    IObjectInclusiveMethods;                 \
    IRadientRenderTargetMethods RadientRenderTarget

// clang-format off

/// Immutable render target resource association.
///
/// To replace explicit texture views, create a new target and assign it to the view.
/// A swap-chain target follows the swap chain's current buffers and dimensions.
/// Resize the swap chain between frames; the Radient target does not need to be recreated.
DILIGENT_BEGIN_INTERFACE(IRadientRenderTarget, IObject)
{
    /// Returns the render target description.
    VIRTUAL const RadientRenderTargetDesc REF METHOD(GetDesc)(THIS) CONST PURE;

    /// Writes the current output dimensions in pixels to Size.
    ///
    /// An explicit color RTV determines the size from its selected mip level.
    /// Otherwise, the current swap-chain dimensions are used. Writes zero
    /// width and height when neither a color RTV nor a swap chain is supplied.
    ///
    /// \param [out] Size - Current output dimensions.
    VIRTUAL void METHOD(GetSize)(THIS_ RadientExtent2D REF Size) CONST PURE;

    /// Returns the explicit color RTV, or the swap chain's current back-buffer
    /// RTV if no explicit view was supplied. Returns null if neither is available.
    /// The returned pointer is borrowed; query it again after presentation or resizing.
    VIRTUAL ITextureView* METHOD(GetColorRTV)(THIS) PURE;

    /// Returns the explicit depth DSV, or the swap chain's depth-buffer DSV
    /// if no explicit view was supplied. Returns null if neither is available.
    /// The returned pointer is borrowed; query it again after resizing.
    VIRTUAL ITextureView* METHOD(GetDepthDSV)(THIS) PURE;

    /// Returns local swap chain when one exists.
    VIRTUAL ISwapChain* METHOD(GetSwapChain)(THIS) PURE;
};
DILIGENT_END_INTERFACE

#include "../../../DiligentCore/Primitives/interface/UndefInterfaceHelperMacros.h"

#if DILIGENT_C_INTERFACE

#    define IRadientRenderTarget_GetDesc(This)    CALL_IFACE_METHOD(RadientRenderTarget, GetDesc,    This)
#    define IRadientRenderTarget_GetSize(This, ...) CALL_IFACE_METHOD(RadientRenderTarget, GetSize,    This, __VA_ARGS__)
#    define IRadientRenderTarget_GetColorRTV(This) CALL_IFACE_METHOD(RadientRenderTarget, GetColorRTV, This)
#    define IRadientRenderTarget_GetDepthDSV(This) CALL_IFACE_METHOD(RadientRenderTarget, GetDepthDSV, This)
#    define IRadientRenderTarget_GetSwapChain(This) CALL_IFACE_METHOD(RadientRenderTarget, GetSwapChain, This)

#endif


// {B4FB1E81-1497-49A3-AD09-468EA85E3DC9}
static DILIGENT_CONSTEXPR INTERFACE_ID IID_RadientRenderer =
    { 0xb4fb1e81, 0x1497, 0x49a3, { 0xad, 0x9, 0x46, 0x8e, 0xa8, 0x5e, 0x3d, 0xc9 } };

#define DILIGENT_INTERFACE_NAME IRadientRenderer
#include "../../../DiligentCore/Primitives/interface/DefineInterfaceHelperMacros.h"

#define IRadientRendererInclusiveMethods \
    IObjectInclusiveMethods;             \
    IRadientRendererMethods RadientRenderer

/// Scene renderer interface.
DILIGENT_BEGIN_INTERFACE(IRadientRenderer, IObject)
{
    /// Returns the renderer description.
    VIRTUAL const RadientRendererDesc REF METHOD(GetDesc)(THIS) CONST PURE;

    /// Creates a render target.
    /// Returns RADIENT_STATUS_INVALID_ARGUMENT if an explicit texture view has
    /// an incompatible type. On failure, the output target is null.
    VIRTUAL RADIENT_STATUS METHOD(CreateRenderTarget)(THIS_
                                                      const RadientRenderTargetDesc REF Desc,
                                                      IRadientRenderTarget**            ppTarget) PURE;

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
};
DILIGENT_END_INTERFACE

#include "../../../DiligentCore/Primitives/interface/UndefInterfaceHelperMacros.h"

#if DILIGENT_C_INTERFACE

#    define IRadientRenderer_GetDesc(This)                  CALL_IFACE_METHOD(RadientRenderer, GetDesc,            This)
#    define IRadientRenderer_CreateRenderTarget(This, ...)  CALL_IFACE_METHOD(RadientRenderer, CreateRenderTarget, This, __VA_ARGS__)
#    define IRadientRenderer_CreateView(This, ...)          CALL_IFACE_METHOD(RadientRenderer, CreateView,         This, __VA_ARGS__)
#    define IRadientRenderer_BeginFrame(This, ...)          CALL_IFACE_METHOD(RadientRenderer, BeginFrame,         This, __VA_ARGS__)
#    define IRadientRenderer_Render(This, ...)              CALL_IFACE_METHOD(RadientRenderer, Render,             This, __VA_ARGS__)
#    define IRadientRenderer_EndFrame(This)                 CALL_IFACE_METHOD(RadientRenderer, EndFrame,           This)

#endif

// clang-format on

DILIGENT_END_NAMESPACE // namespace Diligent
