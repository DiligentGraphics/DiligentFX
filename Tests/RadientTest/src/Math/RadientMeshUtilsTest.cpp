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

#include "gtest/gtest.h"

#include <array>
#include <cstring>
#include <limits>
#include <memory>
#include <random>
#include <vector>

using namespace Diligent;

namespace
{

constexpr Uint32 Count     = 19; // Four complete SIMD blocks and a three-vertex tail.
constexpr Uint32 Strides[] = {12, 13, 16, 17};

// End each allocation immediately after the last XYZ so ASan catches a fourth component read.
template <typename ComputeType>
void CheckPositionLayouts(const float3* Positions, Uint32 VertexCount, const BoundBox& Expected, ComputeType Compute)
{
    SCOPED_TRACE(VertexCount);
    for (Uint32 Stride : Strides)
    {
        for (Uint32 Offset = 0; Offset < 16; ++Offset)
        {
            SCOPED_TRACE(::testing::Message{} << "Stride " << Stride << ", position offset " << Offset);
            const size_t Size  = Offset + (VertexCount - 1) * Stride + sizeof(float3);
            const auto   Bytes = std::make_unique<Uint8[]>(Size);
            std::memset(Bytes.get(), 0xff, Size);
            for (Uint32 i = 0; i < VertexCount; ++i)
            {
                std::memcpy(Bytes.get() + Offset + i * Stride, &Positions[i], sizeof(float3));
            }

            RadientBounds Bounds;
            ASSERT_TRUE(Compute(Bytes.get() + Offset, Stride, Bounds));
            EXPECT_EQ(Bounds, RadientMeshUtils::ToRadientBounds(Expected));
        }
    }
}

// Every prefix changes the extrema. Check all start offsets within a SIMD vector and every tail length.
TEST(RadientMeshUtilsTest, PackedAndInterleavedPositionBounds)
{
    RadientBounds Bounds;
    EXPECT_FALSE(RadientMeshUtils::ComputePositionBounds(nullptr, sizeof(float3), 0, Bounds));

    float3   Positions[Count];
    BoundBox Expected = BoundBox::Invalid();
    for (Uint32 i = 0; i < Count; ++i)
    {
        const float X = static_cast<float>(i + 1);
        Positions[i]  = {X, -2 * X, (i % 2 == 0 ? 3 : -3) * X};
        Expected      = Expected.Enclose(Positions[i]);

        CheckPositionLayouts(Positions, i + 1, Expected, [&](const void* pData, Uint32 Stride, RadientBounds& Result) {
            return RadientMeshUtils::ComputePositionBounds(pData, Stride, i + 1, Result);
        });
    }
}

template <typename IndexType>
void CheckIndexedAlignment()
{
    SCOPED_TRACE(sizeof(IndexType));
    constexpr Uint32 VertexCount            = 7;
    const float3     Positions[VertexCount] = {
        {1000, 1000, 1000}, // Unreferenced outlier.
        {1, 3, 9},
        {-2, 5, -4},
        {8, -1, 5},
        {-3, 4, 2},
        {2, -6, 0},
        {-30, 40, -50}};

    RadientBounds Bounds;
    EXPECT_FALSE(RadientMeshUtils::ComputeIndexedBounds<IndexType>(Positions, sizeof(float3), VertexCount, nullptr, 0, Bounds));
    const IndexType Zero = 0;
    EXPECT_FALSE(RadientMeshUtils::ComputeIndexedBounds<IndexType>(nullptr, sizeof(float3), 0, &Zero, 1, Bounds));

    std::mt19937 Random{123};
    for (Uint32 IndexCount = 1; IndexCount <= Count; ++IndexCount)
    {
        SCOPED_TRACE(IndexCount);
        IndexType Indices[Count];
        BoundBox  Expected = BoundBox::Invalid();
        for (Uint32 i = 0; i < IndexCount; ++i)
        {
            // The final index always selects the last physical vertex and supplies unique extrema.
            Indices[i] = static_cast<IndexType>(i + 1 == IndexCount ? VertexCount - 1 : 1 + Random() % (VertexCount - 2));
            Expected   = Expected.Enclose(Positions[Indices[i]]);
        }

        for (Uint32 IndexOffset = 0; IndexOffset < sizeof(Uint32); ++IndexOffset)
        {
            SCOPED_TRACE(IndexOffset);
            const size_t IndexBytes = IndexCount * sizeof(IndexType);
            const auto   Bytes      = std::make_unique<Uint8[]>(IndexOffset + IndexBytes);
            std::memcpy(Bytes.get() + IndexOffset, Indices, IndexBytes);
            CheckPositionLayouts(Positions, VertexCount, Expected, [&](const void* pData, Uint32 Stride, RadientBounds& Result) {
                return RadientMeshUtils::ComputeIndexedBounds<IndexType>(
                    pData, Stride, VertexCount, Bytes.get() + IndexOffset, IndexCount, Result);
            });
        }
    }
}

// Vary position and index alignment independently, with index counts shorter and longer than the vertex stream.
TEST(RadientMeshUtilsTest, IndexedBoundsWithUnalignedStreamsAndPartialBlocks)
{
    CheckIndexedAlignment<Uint8>();
    CheckIndexedAlignment<Uint16>();
    CheckIndexedAlignment<Uint32>();
}

// A non-finite component anywhere in the stream must invalidate both direct and reverse-indexed scans.
TEST(RadientMeshUtilsTest, RejectsNonFinitePositions)
{
    constexpr float              Infinity = std::numeric_limits<float>::infinity();
    std::array<float, 3 * Count> Positions{};
    Uint32                       Indices[Count];
    for (Uint32 i = 0; i < Count; ++i)
    {
        Indices[i] = Count - 1 - i;
    }

    RadientBounds Bounds;
    for (float Invalid : {std::numeric_limits<float>::quiet_NaN(), Infinity, -Infinity})
    {
        for (size_t i = 0; i < Positions.size(); ++i)
        {
            SCOPED_TRACE(::testing::Message{} << "Component " << i << ", value " << Invalid);
            Positions[i] = Invalid;
            EXPECT_FALSE(RadientMeshUtils::ComputePositionBounds(Positions.data(), sizeof(float3), Count, Bounds));
            EXPECT_FALSE(RadientMeshUtils::ComputeIndexedBounds<Uint32>(Positions.data(), sizeof(float3), Count, Indices, Count, Bounds));
            Positions[i] = 0;
        }
    }
}

// Identical vertices form a point. One extreme vertex in the tail expands only two axes.
TEST(RadientMeshUtilsTest, DegenerateAndExtremeFiniteBounds)
{
    constexpr float       Limit = std::numeric_limits<float>::max();
    std::array<float3, 7> Positions;
    Positions.fill({Limit, -Limit, 1});
    RadientBounds Bounds;
    ASSERT_TRUE(RadientMeshUtils::ComputePositionBounds(Positions.data(), sizeof(float3), 7, Bounds));
    EXPECT_EQ(Bounds, (RadientBounds{{Limit, -Limit, 1}, {Limit, -Limit, 1}}));

    Positions.back() = {-Limit, Limit, 1};
    ASSERT_TRUE(RadientMeshUtils::ComputePositionBounds(Positions.data(), sizeof(float3), 7, Bounds));
    EXPECT_EQ(Bounds, (RadientBounds{{-Limit, -Limit, 1}, {Limit, Limit, 1}}));
}

template <typename IndexType>
void CheckIndexWidth(IndexType LastIndex)
{
    const Uint32        VertexCount = Uint32{LastIndex} + 1;
    std::vector<float3> Positions(VertexCount, float3{0, 0, 0});
    Positions.back() = {4, -2, 7};

    const IndexType Indices[] = {0, LastIndex, 0, 1, 0};
    RadientBounds   Bounds;
    ASSERT_TRUE(RadientMeshUtils::ComputeIndexedBounds<IndexType>(Positions.data(), sizeof(float3), VertexCount, Indices, 5, Bounds));
    EXPECT_EQ(Bounds, (RadientBounds{{0, -2, 0}, {4, 0, 7}}));
}

// Truncating an index or treating it as signed would lose the only nonzero vertex.
TEST(RadientMeshUtilsTest, PreservesFullIndexWidth)
{
    CheckIndexWidth<Uint8>(255);
    CheckIndexWidth<Uint16>(32768);
    CheckIndexWidth<Uint32>(65536);
}

template <typename IndexType>
void CheckIndexedBounds()
{
    SCOPED_TRACE(sizeof(IndexType));
    constexpr Uint32 VertexCount            = 7;
    constexpr float  NaN                    = std::numeric_limits<float>::quiet_NaN();
    const float4     Positions[VertexCount] = {
        {NaN, 0, 0, NaN},
        {-4, -2, -3, NaN},
        {1, 11, 3, NaN},
        {0, 0, 9, NaN},
        {-2, 5, -12, NaN},
        {7, -8, 4, NaN},
        {10, 4, 2, NaN}};
    IndexType Indices[Count] = {2, 3, 1, 3, 1, 2, 2, 1, 3, 3, 1, 1, 3, 2, 3, 2, 4, 5, 6};

    alignas(Uint32) Uint8 Bytes[sizeof(Indices) + 1];
    RadientBounds         Bounds;
    const auto            Compute = [&]() {
        std::memcpy(Bytes + 1, Indices, sizeof(Indices));
        return RadientMeshUtils::ComputeIndexedBounds<IndexType>(
            Positions, sizeof(float4), VertexCount, Bytes + 1, Count, Bounds);
    };

    ASSERT_TRUE(Compute());
    EXPECT_EQ(Bounds, (RadientBounds{{-4, -8, -12}, {10, 11, 9}}));

    for (Uint32 i = 0; i < Count; ++i)
    {
        SCOPED_TRACE(i);
        const IndexType Saved = Indices[i];
        Indices[i]            = 0;
        EXPECT_FALSE(Compute());
        Indices[i] = VertexCount;
        EXPECT_FALSE(Compute());
        Indices[i] = std::numeric_limits<IndexType>::max();
        EXPECT_FALSE(Compute());
        Indices[i] = Saved;
    }
}

// Unaligned indices select only the referenced vertices. Every lane and tail entry must be checked.
TEST(RadientMeshUtilsTest, IndexedBoundsValidateReferencedVertices)
{
    CheckIndexedBounds<Uint8>();
    CheckIndexedBounds<Uint16>();
    CheckIndexedBounds<Uint32>();
}

} // namespace
