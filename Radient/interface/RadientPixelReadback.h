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
/// Defines the Radient pixel readback interface.

#include "RadientAssets.h"

DILIGENT_BEGIN_NAMESPACE(Diligent)

typedef struct IRadientPixelReadback IRadientPixelReadback;


/// Dimensions and pixel format of the last successfully recorded readback.
struct RadientPixelReadbackDesc
{
    Uint32                 Width  DEFAULT_INITIALIZER(0);
    Uint32                 Height DEFAULT_INITIALIZER(0);
    RADIENT_TEXTURE_FORMAT Format DEFAULT_INITIALIZER(RADIENT_TEXTURE_FORMAT_UNKNOWN);
};
typedef struct RadientPixelReadbackDesc RadientPixelReadbackDesc;

/// Borrowed pixel data valid until IRadientPixelReadback::Unmap().
struct RadientMappedPixels
{
    /// First pixel of the top row, in the source color view's format.
    const void* pData DEFAULT_INITIALIZER(nullptr);

    /// Signed byte offset to the next logical row. May include padding or be
    /// negative. Use signed arithmetic when applying this offset to pData.
    Int64 RowStride DEFAULT_INITIALIZER(0);
};
typedef struct RadientMappedPixels RadientMappedPixels;


// {922ABE6F-6C05-4EEA-A066-9E28B98C5319}
static DILIGENT_CONSTEXPR INTERFACE_ID IID_RadientPixelReadback =
    {0x922abe6f, 0x6c05, 0x4eea, {0xa0, 0x66, 0x9e, 0x28, 0xb9, 0x8c, 0x53, 0x19}};

#define DILIGENT_INTERFACE_NAME IRadientPixelReadback
#include "../../../DiligentCore/Primitives/interface/DefineInterfaceHelperMacros.h"

#define IRadientPixelReadbackInclusiveMethods \
    IObjectInclusiveMethods;                  \
    IRadientPixelReadbackMethods RadientPixelReadback

// clang-format off

/// Reusable staging storage for one outstanding readback. Use on the render
/// thread. Releasing a pending readback discards the result without waiting.
DILIGENT_BEGIN_INTERFACE(IRadientPixelReadback, IObject)
{
    /// Initially returns zero dimensions and RADIENT_TEXTURE_FORMAT_UNKNOWN.
    VIRTUAL const RadientPixelReadbackDesc REF METHOD(GetDesc)(THIS) CONST PURE;

    /// Returns RADIENT_STATUS_PENDING until the copy completes, without flushing
    /// or waiting. On RADIENT_STATUS_OK, call Unmap() once after reading Pixels.
    /// Returns RADIENT_STATUS_INVALID_OPERATION if idle or already mapped.
    /// Pixels is cleared unless mapping succeeds. A failed GPU mapping returns
    /// RADIENT_STATUS_FAILED and leaves the readback idle. Continue processing
    /// backend events while polling (yield to the browser on WebGPU).
    VIRTUAL RADIENT_STATUS METHOD(Map)(THIS_ RadientMappedPixels REF Pixels) PURE;

    /// Ends a successful mapping and makes the object available for reuse.
    VIRTUAL void METHOD(Unmap)(THIS) PURE;
};
DILIGENT_END_INTERFACE

#include "../../../DiligentCore/Primitives/interface/UndefInterfaceHelperMacros.h"

#if DILIGENT_C_INTERFACE
#    define IRadientPixelReadback_GetDesc(This)  CALL_IFACE_METHOD(RadientPixelReadback, GetDesc, This)
#    define IRadientPixelReadback_Map(This, ...) CALL_IFACE_METHOD(RadientPixelReadback, Map, This, __VA_ARGS__)
#    define IRadientPixelReadback_Unmap(This)    CALL_IFACE_METHOD(RadientPixelReadback, Unmap, This)
#endif

// clang-format on

DILIGENT_END_NAMESPACE // namespace Diligent
