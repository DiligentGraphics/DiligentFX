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

#include "NativeAdapters.hpp"
#include "RefCntAutoPtr.hpp"
#include "../include/Assets/RadientMaterialDefinitionImpl.hpp"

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
Uint64 GetMaterialDefaultByteCount(const RadientMaterialParameterDesc& Desc)
{
    if (Desc.pDefaultValue == nullptr)
        return 0;

    Uint32 Size = 0;
    RadientMaterialDetail::GetMaterialParameterDataSize(Desc, Size);
    return Size;
}
} // namespace RadientBindings
} // namespace Diligent
