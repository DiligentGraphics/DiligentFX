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

#include "NativeAdapters.hpp"
#include "RefCntAutoPtr.hpp"
#include "GraphicsAccessories.hpp"
#include "../include/Assets/RadientMaterialDefinitionImpl.hpp"
#include "../include/Assets/RadientTextureFormat.hpp"

#include <limits>

namespace Diligent
{
RADIENT_STATUS UpdateRadientGPUResources(IRadientEngine* pEngine, Bool FlushContext)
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

    IDeviceContext* const pContext = pBackend->GetNativeImmediateContext();
    Status = pAssets->UpdateGPUResources(pContext);
    if (FlushContext && pContext != nullptr && RADIENT_SUCCEEDED(Status))
        pContext->Flush();

    return Status;
}

namespace RadientBindings
{
RADIENT_STATUS ApplyRadientSSAOQualitySettings(RADIENT_QUALITY_PROFILE Profile, const RadientSSAODesc& Input, RadientSSAODesc& SSAO)
{
    SSAO = Input;
    return Diligent::ApplyRadientSSAOQualitySettings(Profile, SSAO);
}

RADIENT_STATUS ApplyRadientSSRQualitySettings(RADIENT_QUALITY_PROFILE Profile, const RadientSSRDesc& Input, RadientSSRDesc& SSR)
{
    SSR = Input;
    return Diligent::ApplyRadientSSRQualitySettings(Profile, SSR);
}

RADIENT_STATUS ApplyRadientTAAQualitySettings(RADIENT_QUALITY_PROFILE                Profile,
                                              const RadientTemporalAntiAliasingDesc& Input,
                                              RadientTemporalAntiAliasingDesc&       TAA)
{
    TAA = Input;
    return Diligent::ApplyRadientTAAQualitySettings(Profile, TAA);
}

Uint64 GetMaterialDefaultByteCount(const RadientMaterialParameterDesc& Desc)
{
    if (Desc.pDefaultValue == nullptr)
        return 0;

    Uint32 Size = 0;
    RadientMaterialDetail::GetMaterialParameterDataSize(Desc, Size);
    return Size;
}

RADIENT_STATUS MapPixelRows(IRadientPixelReadback* pReadback, const void*& Data,
                            std::uint32_t& RowBytes, std::uint32_t& Rows, std::ptrdiff_t& Stride)
{
    RadientMappedPixels Pixels;
    const RADIENT_STATUS Status = pReadback->Map(Pixels);
    if (Status != RADIENT_STATUS_OK)
        return Status;

    // Expose only the pixels, skipping any padding between mapped rows.
    const auto&  Desc      = pReadback->GetDesc();
    const auto&  Format    = GetTextureFormatAttribs(RadientToTextureFormat(Desc.Format));
    const Uint64 ByteWidth = Uint64{Desc.Width} * Format.GetElementSize();
    const Uint64 Pitch     = Pixels.RowStride < 0 ? 0 - static_cast<Uint64>(Pixels.RowStride) : static_cast<Uint64>(Pixels.RowStride);
    const Uint64 MaxOffset = (std::numeric_limits<std::ptrdiff_t>::max)();
    if (!Pixels.pData || ByteWidth == 0 || Desc.Height == 0 || ByteWidth > (std::numeric_limits<std::uint32_t>::max)() ||
        Pitch < ByteWidth || Pitch > MaxOffset || (Desc.Height > 1 && Pitch > MaxOffset / (Desc.Height - 1)))
    {
        pReadback->Unmap();
        return RADIENT_STATUS_FAILED;
    }

    Data     = Pixels.pData;
    RowBytes = static_cast<std::uint32_t>(ByteWidth);
    Rows     = Desc.Height;
    Stride   = static_cast<std::ptrdiff_t>(Pixels.RowStride);
    return RADIENT_STATUS_OK;
}
} // namespace RadientBindings
} // namespace Diligent
