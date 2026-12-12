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

#include "Math/RadientMeshUtils.hpp"
#include "Math/RadientSIMD.hpp"

#include <cfloat>

namespace Diligent
{

namespace RadientMeshUtils
{

namespace
{

#if RADIENT_SIMD_SUPPORTED

namespace SIMD = RadientSIMD;

struct BoundsAccumulator
{
    SIMD::Float4 Min       = SIMD::Splat(FLT_MAX);
    SIMD::Float4 Max       = SIMD::Splat(-FLT_MAX);
    SIMD::Mask4  NonFinite = {};

    void Enclose(SIMD::Float4 Value)
    {
        Min       = SIMD::Min(Min, Value);
        Max       = SIMD::Max(Max, Value);
        NonFinite = SIMD::Or(NonFinite, SIMD::IsNonFinite(Value));
    }

    void Combine(const BoundsAccumulator& Other)
    {
        Min       = SIMD::Min(Min, Other.Min);
        Max       = SIMD::Max(Max, Other.Max);
        NonFinite = SIMD::Or(NonFinite, Other.NonFinite);
    }
};

// Four packed float3s occupy three vectors (XYZX, YZXY, ZXYZ). Each lane
// always sees the same component, so we only need to rearrange the final bounds.
bool ComputePackedPositionBounds(const Uint8* pPositions, Uint32 Count, RadientBounds& Bounds)
{
    BoundsAccumulator Acc[3];

    const auto EncloseFour = [&](Uint32 First) {
        const Uint8* pData = pPositions + size_t{First} * sizeof(float3);
        Acc[0].Enclose(SIMD::LoadFloat4(pData));
        Acc[1].Enclose(SIMD::LoadFloat4(pData + sizeof(SIMD::Float4)));
        Acc[2].Enclose(SIMD::LoadFloat4(pData + 2 * sizeof(SIMD::Float4)));
    };

    Uint32 i = 0;
    for (; Count - i >= 4; i += 4)
    {
        EncloseFour(i);
    }
    if (i < Count)
    {
        // Overlap the previous group to finish without reading past the stream.
        EncloseFour(Count - 4);
    }

    float Min[12];
    float Max[12];
    for (Uint32 j = 0; j < 3; ++j)
    {
        if (SIMD::Any(Acc[j].NonFinite))
            return false;
        SIMD::Store(Min + 4 * j, Acc[j].Min);
        SIMD::Store(Max + 4 * j, Acc[j].Max);
    }

    BoundBox Box = BoundBox::Invalid();
    for (Uint32 j = 0; j < 12; j += 3)
    {
        Box = Box.Combine({float3::MakeVector(Min + j), float3::MakeVector(Max + j)});
    }
    Bounds = ToRadientBounds(Box);
    return true;
}

template <typename GetPositionType>
bool ComputeBoundsSIMD(Uint32 Count, RadientBounds& Bounds, GetPositionType GetPosition)
{
    const auto Enclose = [&](Uint32 i, BoundsAccumulator& Acc) {
        const void* pPosition = GetPosition(i);
        if (pPosition == nullptr)
            return false;

        Acc.Enclose(SIMD::LoadFloat3(pPosition));
        return true;
    };

    // Independent accumulators let the processor overlap indexed loads and reductions.
    BoundsAccumulator Acc[4];
    Uint32            i = 0;
    for (; Count - i >= 4; i += 4)
    {
        if (!Enclose(i, Acc[0]) || !Enclose(i + 1, Acc[1]) ||
            !Enclose(i + 2, Acc[2]) || !Enclose(i + 3, Acc[3]))
            return false;
    }
    Acc[0].Combine(Acc[1]);
    Acc[2].Combine(Acc[3]);
    Acc[0].Combine(Acc[2]);
    for (; i < Count; ++i)
    {
        if (!Enclose(i, Acc[0]))
            return false;
    }

    if (SIMD::Any(Acc[0].NonFinite))
        return false;

    float Min[4];
    float Max[4];
    SIMD::Store(Min, Acc[0].Min);
    SIMD::Store(Max, Acc[0].Max);
    Bounds = {{Min[0], Min[1], Min[2]}, {Max[0], Max[1], Max[2]}};
    return true;
}

#endif // RADIENT_SIMD_SUPPORTED

template <typename GetPositionType>
bool ComputeFloatBounds(Uint32 Count, RadientBounds& Bounds, GetPositionType GetPosition)
{
#if RADIENT_SIMD_SUPPORTED
    if (Count >= 4)
        return ComputeBoundsSIMD(Count, Bounds, GetPosition);
#endif

    return ComputeBounds(Count, Bounds, [&](Uint32 i, float3& Position) {
        const void* pPosition = GetPosition(i);
        if (pPosition == nullptr)
            return false;

        std::memcpy(&Position, pPosition, sizeof(Position));
        return true;
    });
}

} // namespace

bool ComputePositionBounds(const void* pPositions, Uint32 Stride, Uint32 Count, RadientBounds& Bounds)
{
    const Uint8* pData = static_cast<const Uint8*>(pPositions);
#if RADIENT_SIMD_SUPPORTED
    if (Stride == sizeof(float3) && Count >= 4)
        return ComputePackedPositionBounds(pData, Count, Bounds);
#endif

    return ComputeFloatBounds(Count, Bounds, [=](Uint32 i) {
        return pData + size_t{i} * Stride;
    });
}

template <typename IndexType>
bool ComputeIndexedBounds(const void* pPositions, Uint32 Stride, Uint32 VertexCount, const void* pIndices, Uint32 IndexCount, RadientBounds& Bounds)
{
    return ComputeFloatBounds(IndexCount, Bounds, [=](Uint32 i) -> const Uint8* {
        const Uint32 Vertex = ReadElement<IndexType>(pIndices, sizeof(IndexType), i);
        if (Vertex >= VertexCount)
            return nullptr;

        return static_cast<const Uint8*>(pPositions) + size_t{Vertex} * Stride;
    });
}

template bool ComputeIndexedBounds<Uint8>(const void*, Uint32, Uint32, const void*, Uint32, RadientBounds&);
template bool ComputeIndexedBounds<Uint16>(const void*, Uint32, Uint32, const void*, Uint32, RadientBounds&);
template bool ComputeIndexedBounds<Uint32>(const void*, Uint32, Uint32, const void*, Uint32, RadientBounds&);

} // namespace RadientMeshUtils

} // namespace Diligent
