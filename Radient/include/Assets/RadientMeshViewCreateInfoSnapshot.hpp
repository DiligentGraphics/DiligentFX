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

#include "Math/RadientMath.hpp"
#include "RadientMeshImportServices.h"
#include "RadientMaterials.h"
#include "RefCntAutoPtr.hpp"

#include <string>
#include <utility>
#include <vector>

namespace Diligent
{

// Owns a stable copy of RadientMeshViewCreateInfo data for asynchronous mesh
// view creation. The public create-info struct contains borrowed arrays,
// strings, bounds, and material pointers, so the worker task must use this snapshot
// after CreateMeshView() returns.
class MeshViewCreateInfoSnapshot
{
public:
    explicit MeshViewCreateInfoSnapshot(const RadientMeshViewCreateInfo& CI)
    {
        if (CI.PrimitiveCount == 0 || CI.pPrimitives == nullptr)
        {
            m_Status = RADIENT_STATUS_INVALID_ARGUMENT;
            return;
        }

        // Validate all boxes before retaining any caller data.
        Uint32 BoundsCount = 0;
        for (Uint32 PrimitiveIndex = 0; PrimitiveIndex < CI.PrimitiveCount; ++PrimitiveIndex)
        {
            const RadientBounds* pBounds = CI.pPrimitives[PrimitiveIndex].pLocalBounds;
            if (pBounds != nullptr)
            {
                if (!RadientMath::IsValidBounds(*pBounds))
                {
                    m_Status = RADIENT_STATUS_INVALID_ARGUMENT;
                    return;
                }
                ++BoundsCount;
            }
        }

        m_Primitives.reserve(CI.PrimitiveCount);
        m_PrimitiveNames.resize(CI.PrimitiveCount);
        m_Materials.reserve(CI.PrimitiveCount);
        // Reserve every supplied box up front so primitive pointers stay valid as we append.
        m_PrimitiveBounds.reserve(BoundsCount);
        for (Uint32 PrimitiveIndex = 0; PrimitiveIndex < CI.PrimitiveCount; ++PrimitiveIndex)
        {
            RadientMeshPrimitiveCreateInfo& Primitive = m_Primitives.emplace_back(CI.pPrimitives[PrimitiveIndex]);
            if (Primitive.pLocalBounds != nullptr)
            {
                Primitive.pLocalBounds = &m_PrimitiveBounds.emplace_back(*Primitive.pLocalBounds);
            }
            if (Primitive.Name != nullptr)
            {
                m_PrimitiveNames[PrimitiveIndex] = Primitive.Name;
                Primitive.Name                   = m_PrimitiveNames[PrimitiveIndex].c_str();
            }
            m_Materials.emplace_back(Primitive.pMaterial);
        }

        if (CI.pGeometryIndices != nullptr)
        {
            m_GeometryIndices.assign(CI.pGeometryIndices, CI.pGeometryIndices + CI.PrimitiveCount);
        }
    }

    // Moving the vectors transfers their storage, preserving all bound addresses.
    MeshViewCreateInfoSnapshot(MeshViewCreateInfoSnapshot&&) noexcept = default;

    // clang-format off
    MeshViewCreateInfoSnapshot           (const MeshViewCreateInfoSnapshot&) = delete;
    MeshViewCreateInfoSnapshot& operator=(const MeshViewCreateInfoSnapshot&) = delete;
    MeshViewCreateInfoSnapshot& operator=(MeshViewCreateInfoSnapshot&&)      = delete;
    // clang-format on

    RadientMeshViewCreateInfo GetCreateInfo() const
    {
        if (m_Status != RADIENT_STATUS_OK)
            return {};

        RadientMeshViewCreateInfo CI;
        CI.pPrimitives      = m_Primitives.data();
        CI.PrimitiveCount   = static_cast<Uint32>(m_Primitives.size());
        CI.pGeometryIndices = m_GeometryIndices.empty() ? nullptr : m_GeometryIndices.data();
        return CI;
    }

    RADIENT_STATUS GetStatus() const
    {
        return m_Status;
    }

private:
    RADIENT_STATUS m_Status = RADIENT_STATUS_OK;

    std::vector<RadientMeshPrimitiveCreateInfo>       m_Primitives;
    std::vector<Uint32>                               m_GeometryIndices;
    std::vector<std::string>                          m_PrimitiveNames;
    std::vector<RadientBounds>                        m_PrimitiveBounds;
    std::vector<RefCntAutoPtr<IRadientMaterialAsset>> m_Materials;
};

} // namespace Diligent
