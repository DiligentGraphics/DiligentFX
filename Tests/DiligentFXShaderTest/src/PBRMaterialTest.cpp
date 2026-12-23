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

#include "ShaderTest.hpp"

namespace
{

using namespace ShaderTest;

namespace Material
{
#include <PBRMaterial.inc>
}

using Material::Reflectance;

// Dielectrics use the material IOR, while metals use the base color regardless of specular weight.
TEST(PBRMaterial, MetallicRoughness)
{
    const float3      BaseColor{0.8f, 0.4f, 0.2f};
    const float3      White{1, 1, 1};
    const Reflectance Dielectric = Material::MetallicRoughness(BaseColor, 0, 0.6f, 1.5f, White, 1);
    ExpectNear(Dielectric.F0, {0.04f, 0.04f, 0.04f});
    ExpectNear(Dielectric.F90, White);
    EXPECT_FLOAT_EQ(Dielectric.Roughness, 0.6f);

    const Reflectance Metal = Material::MetallicRoughness(BaseColor, 1, 0.3f, 1.5f, White, 0);
    ExpectNear(Metal.F0, BaseColor);
    ExpectNear(Metal.F90, White);
    ExpectNear(Metal.DiffuseColor, {0, 0, 0});
}

// Thin-film evaluation needs the weighted dielectric F0 before the metallic blend.
TEST(PBRMaterial, PartialMetalSpecularFactors)
{
    const Reflectance Srf = Material::MetallicRoughness({0.8f, 0.4f, 0.2f}, 0.5f, 0.4f, 2, {0.36f, 0.72f, 0.18f}, 0.5f);
    ExpectNear(Srf.DielectricF0, {0.02f, 0.04f, 0.01f});
    ExpectNear(Srf.DiffuseColor, {0.4f, 0.2f, 0.1f});
    ExpectNear(Srf.F0, {0.41f, 0.22f, 0.105f});
    ExpectNear(Srf.F90, {0.75f, 0.75f, 0.75f});
}

// Zero specular weight leaves only the metallic reflection and the non-metallic diffuse color.
TEST(PBRMaterial, ZeroSpecularWeight)
{
    const Reflectance Srf = Material::MetallicRoughness({0.8f, 0.4f, 0.2f}, 0.25f, 1, 1.5f, {1, 1, 1}, 0);
    ExpectNear(Srf.DielectricF0, {0, 0, 0});
    ExpectNear(Srf.F0, {0.2f, 0.1f, 0.05f});
    ExpectNear(Srf.F90, {0.25f, 0.25f, 0.25f});
    ExpectNear(Srf.DiffuseColor, {0.6f, 0.3f, 0.15f});
}

// Matching the exterior IOR suppresses dielectric reflection. IOR zero means infinite IOR.
TEST(PBRMaterial, DielectricIORLimits)
{
    const float3      BaseColor{0.8f, 0.4f, 0.2f};
    const float3      White{1, 1, 1};
    const Reflectance Matched = Material::MetallicRoughness(BaseColor, 0, 0.5f, 1, White, 1);
    ExpectNear(Matched.F0, {0, 0, 0});
    ExpectNear(Matched.F90, {0, 0, 0});
    ExpectNear(Matched.DiffuseColor, BaseColor);

    const Reflectance Partial = Material::MetallicRoughness(BaseColor, 0.5f, 0.5f, 1, White, 1);
    ExpectNear(Partial.F0, {0.4f, 0.2f, 0.1f});
    ExpectNear(Partial.F90, {0.5f, 0.5f, 0.5f});

    const Reflectance Infinite = Material::MetallicRoughness(BaseColor, 0, 0.5f, 0, White, 1);
    ExpectNear(Infinite.F0, White);
    ExpectNear(Infinite.F90, White);
}

// Weak specular colors reduce grazing reflectance uniformly and imply a dielectric.
TEST(PBRMaterial, SpecularGlossiness)
{
    const float3      Specular{0.005f, 0.01f, 0};
    float             Metallic = 0;
    const Reflectance Srf      = Material::SpecularGlossiness({1, 1, 1}, Specular, 0.75f, &Metallic);
    ExpectNear(Srf.DiffuseColor, {1, 1, 1});
    ExpectNear(Srf.F0, Specular);
    ExpectNear(Srf.F90, {0.5f, 0.5f, 0.5f});
    EXPECT_FLOAT_EQ(Srf.Roughness, 0.25f);
    EXPECT_FLOAT_EQ(Metallic, 0);
    EXPECT_FLOAT_EQ(Material::SpecularGlossiness({1, 1, 1}, Specular, 0, &Metallic).Roughness, 1);
    EXPECT_FLOAT_EQ(Material::SpecularGlossiness({1, 1, 1}, Specular, 1, &Metallic).Roughness, 0);
}

// For a white base color, specular F0 spans 0.04 to 1 linearly with metallic.
TEST(PBRMaterial, SolveMetallic)
{
    for (float Expected : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f})
    {
        SCOPED_TRACE(Expected);
        const float       F0       = 0.04f + 0.96f * Expected;
        float             Metallic = 0;
        const Reflectance Srf      = Material::SpecularGlossiness({1, 1, 1}, {F0, F0, F0}, 1, &Metallic);
        EXPECT_NEAR(Metallic, Expected, 1e-6f);
        ExpectNear(Srf.F90, {1, 1, 1});
    }

    // With no diffuse contribution, a bright colored reflection implies a pure metal.
    float Metallic = 0;
    Material::SpecularGlossiness({0, 0, 0}, {0.8f, 0.4f, 0.2f}, 0, &Metallic);
    EXPECT_NEAR(Metallic, 1, 1e-6f);
}

// SSR must preserve the default material response even for dark partial metals.
TEST(PBRMaterial, ReconstructSurfaceReflectance)
{
    for (float3 BaseColor : {float3{0, 0, 0}, float3{0.8f, 0.4f, 0.2f}})
    {
        SCOPED_TRACE(BaseColor.x);
        for (float Metallic : {0.0f, 0.75f, 1.0f})
        {
            SCOPED_TRACE(Metallic);
            const Reflectance Forward       = Material::MetallicRoughness(BaseColor, Metallic, 0.3f, 1.5f, {1, 1, 1}, 1);
            const Reflectance Reconstructed = Material::Reconstruct(BaseColor, Metallic, 0.3f);
            ExpectNear(Reconstructed.F0, Forward.F0);
            ExpectNear(Reconstructed.F90, Forward.F90);
            ExpectNear(Reconstructed.DiffuseColor, Forward.DiffuseColor);
            EXPECT_FLOAT_EQ(Reconstructed.Roughness, Forward.Roughness);
        }
    }
}

// The clear coat is a purely specular layer with its own roughness and IOR.
TEST(PBRMaterial, ClearCoat)
{
    const Reflectance Coat = Material::ClearCoat(0.3f, 3);
    ExpectNear(Coat.DiffuseColor, {0, 0, 0});
    ExpectNear(Coat.F0, {0.25f, 0.25f, 0.25f});
    ExpectNear(Coat.F90, {1, 1, 1});
    EXPECT_FLOAT_EQ(Coat.Roughness, 0.3f);
}

} // namespace
