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
/// Defines the Radient render target interface.

#include "RadientMath.h"

#include "../../../DiligentCore/Graphics/GraphicsEngine/interface/SwapChain.h"
#include "../../../DiligentCore/Graphics/GraphicsEngine/interface/TextureView.h"

DILIGENT_BEGIN_NAMESPACE(Diligent)

typedef struct IRadientRenderTarget IRadientRenderTarget;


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

// clang-format on

DILIGENT_END_NAMESPACE // namespace Diligent
