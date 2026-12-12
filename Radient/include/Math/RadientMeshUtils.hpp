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

#include <cstring>

namespace Diligent
{

namespace RadientMeshUtils
{

inline RadientBounds ToRadientBounds(const BoundBox& Box)
{
    return {RadientMath::ToRadientFloat3(Box.Min), RadientMath::ToRadientFloat3(Box.Max)};
}

// Position and index streams may be interleaved or unaligned.
template <typename T>
T ReadElement(const void* pData, size_t Stride, Uint32 Index)
{
    T Value;
    std::memcpy(&Value, static_cast<const Uint8*>(pData) + size_t{Index} * Stride, sizeof(Value));
    return Value;
}

template <typename ReadPositionType>
bool ComputeBounds(Uint32 Count, RadientBounds& Bounds, ReadPositionType ReadPosition)
{
    if (Count == 0)
        return false;

    BoundBox Box = BoundBox::Invalid();
    for (Uint32 i = 0; i < Count; ++i)
    {
        float3 Position;
        if (!ReadPosition(i, Position) || !RadientMath::IsFinite(RadientMath::ToRadientFloat3(Position)))
            return false;

        Box = Box.Enclose(Position);
    }
    Bounds = ToRadientBounds(Box);
    return true;
}

inline bool ComputePositionBounds(const void* pPositions, Uint32 Stride, Uint32 Count, RadientBounds& Bounds)
{
    return ComputeBounds(Count, Bounds, [&](Uint32 i, float3& Position) {
        Position = ReadElement<float3>(pPositions, Stride, i);
        return true;
    });
}

template <typename IndexType>
bool ComputeIndexedBounds(const void* pPositions, Uint32 Stride, Uint32 VertexCount, const void* pIndices, Uint32 IndexCount, RadientBounds& Bounds)
{
    return ComputeBounds(IndexCount, Bounds, [&](Uint32 i, float3& Position) {
        const Uint32 Vertex = ReadElement<IndexType>(pIndices, sizeof(IndexType), i);
        if (Vertex >= VertexCount)
            return false;

        Position = ReadElement<float3>(pPositions, Stride, Vertex);
        return true;
    });
}

} // namespace RadientMeshUtils

} // namespace Diligent
