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

#include <cmath>
#include "ShaderTest.hpp"

namespace
{

using namespace ShaderTest;

namespace Textures
{
#include <PBRTextures.inc>
}

namespace Occlusion
{
#include <PBROcclusion.inc>
}

namespace NormalMaps
{
#include <PBRNormalMaps.inc>
}

// RG and RGB maps encode the same unit normal. Scaling XY must preserve
// the original Z until the tangent-to-world transform normalizes the result.
TEST(PBRTextures, NormalScale)
{
    for (float Scale : {0.f, 0.5f, 1.f, 2.f})
    {
        SCOPED_TRACE(Scale);
        const float XY     = 0.8f * Scale;
        const float Length = std::sqrt(XY * XY + 0.6f * 0.6f);
        for (float Blue : {0.f, 0.8f}) // Missing blue or encoded Z = 0.6.
        {
            SCOPED_TRACE(Blue);
            ConstantTexture BaseMap{SLANG_TEXTURE_2D_ARRAY, {0.9f, 0.5f, Blue, 1}};
            ConstantTexture ClearcoatMap{SLANG_TEXTURE_2D_ARRAY, {0.5f, 0.9f, Blue, 1}};
            float3          Clearcoat;
            const float3    Base = NormalMaps::ReadNormals({&BaseMap}, {&ClearcoatMap}, {}, Scale, Scale, &Clearcoat);
            ExpectNear(Base, {XY / Length, 0, 0.6f / Length});
            ExpectNear(Clearcoat, {0, XY / Length, 0.6f / Length});
        }
    }
}

// Even a tangent normal with Z = 0 must become flat at zero scale.
TEST(PBRTextures, ZeroNormalScale)
{
    ConstantTexture Tangent{SLANG_TEXTURE_2D_ARRAY, {1, 0.5f, 0, 1}};
    float3          Clearcoat;
    ExpectNear(NormalMaps::ReadNormals({&Tangent}, {&Tangent}, {}, 0, 1, &Clearcoat), {0, 0, 1});
    ExpectNear(Clearcoat, {1, 0, 0});
    ExpectNear(NormalMaps::ReadNormals({&Tangent}, {&Tangent}, {}, 1, 0, &Clearcoat), {1, 0, 0});
    ExpectNear(Clearcoat, {0, 0, 1});
}

// Strength blends from full visibility to the red channel of the AO map.
TEST(PBRTextures, OcclusionStrength)
{
    ConstantTexture Map{SLANG_TEXTURE_2D_ARRAY, {0.4f, 0.2f, 0.8f, 1}};
    EXPECT_NEAR(Occlusion::Visibility(0, 1, true, {&Map}, {}), 1.f, 1e-6f);
    EXPECT_NEAR(Occlusion::Visibility(0.5f, 1, true, {&Map}, {}), 0.7f, 1e-6f);
    EXPECT_NEAR(Occlusion::Visibility(1, 1, true, {&Map}, {}), 0.4f, 1e-6f);

    // The frame control scales the amount of occlusion left by the material.
    EXPECT_NEAR(Occlusion::Visibility(0.5f, 0.5f, true, {&Map}, {}), 0.85f, 1e-6f);
    EXPECT_NEAR(Occlusion::Visibility(1, 0, true, {&Map}, {}), 1.f, 1e-6f);
}

// White and missing maps leave indirect lighting unchanged at every strength.
TEST(PBRTextures, NeutralOcclusion)
{
    ConstantTexture White{SLANG_TEXTURE_2D_ARRAY, {1, 1, 1, 1}};
    ConstantTexture Black{SLANG_TEXTURE_2D_ARRAY, {0, 0, 0, 1}};
    for (float Strength : {0.f, 0.5f, 1.f})
    {
        SCOPED_TRACE(Strength);
        EXPECT_FLOAT_EQ(Occlusion::Visibility(Strength, 1, true, {&White}, {}), 1.f);
        EXPECT_FLOAT_EQ(Occlusion::Visibility(Strength, 1, true, {&Black}, {}), 1.f - Strength);
        EXPECT_FLOAT_EQ(Occlusion::Visibility(Strength, 1, false, {&Black}, {}), 1.f);
        EXPECT_FLOAT_EQ(Textures::OcclusionWithoutMap(Strength), 1.f);
    }
}

// A one-level mip bias doubles or halves both gradients and the smooth UV.
TEST(PBRTextures, AtlasMipBias)
{
    // Material textures apply the region scale (1/2, 1/8) before the bias.
    ExpectNear(Textures::AtlasGradients(+1, false, {}, {}), {0.125f, 0.0625f, 0.75f});
    ExpectNear(Textures::AtlasGradients(-1, false, {}, {}), {0.03125f, 0.015625f, 0.1875f});

    // Normal textures receive gradients already scaled to the atlas region.
    ExpectNear(Textures::AtlasGradients(+1, true, {}, {}), {0.25f, 0.5f, 1.5f});
    ExpectNear(Textures::AtlasGradients(-1, true, {}, {}), {0.0625f, 0.125f, 0.375f});
}

} // namespace
