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

#include "Assets/RadientAssetStatus.hpp"
#include "Assets/RadientMaterialChangeTracker.hpp"
#include "RadientMaterials.h"

#include "DebugUtilities.hpp"
#include "RefCntAutoPtr.hpp"

namespace Diligent
{

namespace RadientMaterialDetail
{

struct MaterialAssetCreateInfo
{
    MaterialAssetIdentity    Identity;
    const Char*              Name        = nullptr;
    bool                     ReadOnly    = false;
    IRadientAssetDependency* pDependency = nullptr;
};

inline void ResetMaterialOutputs(IRadientMaterialAsset** ppMaterial, IRadientMaterialWriter** ppInitialWriter)
{
    if (ppMaterial != nullptr)
    {
        DEV_CHECK_ERR(*ppMaterial == nullptr, "Output material pointer must be null. Overwriting a non-null output pointer may result in memory leaks.");
        *ppMaterial = nullptr;
    }
    if (ppInitialWriter != nullptr)
    {
        DEV_CHECK_ERR(*ppInitialWriter == nullptr, "Output material writer pointer must be null.");
        *ppInitialWriter = nullptr;
    }
}

RefCntAutoPtr<IRadientMaterialAsset> MakeGenericMaterialAsset(
    IRadientMaterialDefinitionAsset* pDefinition,
    RadientHandle                    DefinitionHandle,
    const MaterialAssetCreateInfo&   CI,
    IRadientMaterialWriter**         ppInitialWriter);

RefCntAutoPtr<IRadientMaterialAsset> MakeSurfaceMaterialAsset(
    IRadientMaterialDefinitionAsset* pDefinition,
    RadientHandle                    DefinitionHandle,
    const MaterialAssetCreateInfo&   CI,
    IRadientMaterialWriter**         ppInitialWriter);

} // namespace RadientMaterialDetail

} // namespace Diligent
