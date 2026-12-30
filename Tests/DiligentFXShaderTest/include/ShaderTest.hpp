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

#include <cstring>
#include <vector>
#include "BasicMath.hpp"
#include "gtest/gtest.h"

// Share Slang's vector and resource types across all shader variants.
#define SLANG_PRELUDE_NAMESPACE ShaderTest
#ifdef _MSC_VER
#    pragma warning(push)
#endif
#include <slang-cpp-prelude.h>
#ifdef _MSC_VER
#    pragma warning(pop)
#endif

// The generated functions are included in separate namespaces. C linkage
// would give every variant of the same function the same linker symbol.
#undef SLANG_PRELUDE_EXPORT
#define SLANG_PRELUDE_EXPORT inline

namespace ShaderTest
{

inline Matrix<float, 4, 4> ToShaderMatrix(const Diligent::float4x4& Src)
{
    Matrix<float, 4, 4> Result;
    for (size_t Row = 0; Row < 4; ++Row)
    {
        for (size_t Col = 0; Col < 4; ++Col)
        {
            Result[Row][Col] = Src[Row][Col];
        }
    }
    return Result;
}

struct WhiteFurnaceSample
{
    float  Roughness;
    float3 View;
    float2 PreintegratedGGX;
};

std::vector<WhiteFurnaceSample> GetWhiteFurnaceSamples();

inline void ExpectNear(const float3& Actual, const float3& Expected, float Tolerance = 1e-6f)
{
    EXPECT_NEAR(Actual.x, Expected.x, Tolerance);
    EXPECT_NEAR(Actual.y, Expected.y, Tolerance);
    EXPECT_NEAR(Actual.z, Expected.z, Tolerance);
}

inline void WriteTexel(const float4& Value, void* pData, size_t Size)
{
    if (Size != sizeof(Value))
    {
        std::memset(pData, 0, Size);
        FAIL() << "Expected a float4 texture";
    }
    std::memcpy(pData, &Value, Size);
}

// A single float4 texel for every coordinate, cube face and mip level.
class ConstantTexture final : public ITexture
{
public:
    ConstantTexture(uint32_t Shape, const float4& Value) :
        m_Shape{Shape},
        m_Value{Value}
    {}

    TextureDimensions GetDimensions(int) override
    {
        return {m_Shape, 1, 1, 1, 1, 0};
    }

    void Load(const int32_t*, void* pData, size_t Size) override
    {
        WriteTexel(m_Value, pData, Size);
    }

    void Sample(SamplerState, const float*, void* pData, size_t Size) override
    {
        Load(nullptr, pData, Size);
    }

    void SampleLevel(SamplerState, const float*, float, void* pData, size_t Size) override
    {
        Load(nullptr, pData, Size);
    }

private:
    const uint32_t m_Shape;
    const float4   m_Value;
};

// Return the first two texture coordinates and the requested mip level in RGB.
// Use -1 for implicit sampling so it is distinguishable from explicit mip zero.
class SampleLocationTexture final : public ITexture
{
public:
    explicit SampleLocationTexture(uint32_t Shape = SLANG_TEXTURE_2D) :
        m_Shape{Shape}
    {}

    TextureDimensions GetDimensions(int) override
    {
        return {m_Shape, 256, 256, 1, 9, 0};
    }

    void Load(const int32_t*, void* pData, size_t Size) override
    {
        std::memset(pData, 0, Size);
        FAIL() << "Expected Sample or SampleLevel";
    }

    void Sample(SamplerState Sampler, const float* Coords, void* pData, size_t Size) override
    {
        SampleLevel(Sampler, Coords, -1, pData, Size);
    }

    void SampleLevel(SamplerState, const float* Coords, float Level, void* pData, size_t Size) override
    {
        WriteTexel({Coords[0], Coords[1], Level, 1}, pData, Size);
    }

private:
    const uint32_t m_Shape;
};

} // namespace ShaderTest
