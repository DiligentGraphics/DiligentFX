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
#include "BasicMath.hpp"
#include "ShaderTest.hpp"

namespace
{

using namespace ShaderTest;
using Diligent::PI_F;

namespace Lighting
{
#include <PBRLighting.inc>
}

using Lighting::BRDF;

const float3 Normal{0, 0, 1};
const float3 White{1, 1, 1};

// At normal incidence a matched dielectric is purely Lambertian, and a metal
// has a specular peak of F0 / (4 pi roughness^4).
TEST(PBRLighting, NormalIncidence)
{
    const float3 Color{1, 0.5f, 0.25f};
    const BRDF   Diffuse = Lighting::EvaluateBRDF(Color, 0, 0.5f, 1, Normal, Normal);
    ExpectNear(Diffuse.Diffuse, {1 / PI_F, 0.5f / PI_F, 0.25f / PI_F});
    ExpectNear(Diffuse.Specular, {0, 0, 0});

    const BRDF Metal = Lighting::EvaluateBRDF(Color, 1, 0.5f, 1.5f, Normal, Normal);
    ExpectNear(Metal.Diffuse, {0, 0, 0});
    ExpectNear(Metal.Specular, {4 / PI_F, 2 / PI_F, 1 / PI_F});
}

// At IOR 1.5 the dielectric reflects 4% head-on and 7% at 60 degrees.
// Only the dielectric fraction contributes diffuse light at either angle.
TEST(PBRLighting, DielectricDiffuse)
{
    const float3 View{0.8660254f, 0, 0.5f};
    const float3 Light{-0.8660254f, 0, 0.5f};
    for (float Metallic : {0.0f, 0.5f})
    {
        SCOPED_TRACE(Metallic);
        const BRDF  HeadOn  = Lighting::EvaluateBRDF(White, Metallic, 0.5f, 1.5f, Normal, Normal);
        const BRDF  Oblique = Lighting::EvaluateBRDF(White, Metallic, 0.5f, 1.5f, View, Light);
        const float Scale   = (1 - Metallic) / PI_F;
        EXPECT_NEAR(HeadOn.Diffuse.x, 0.96f * Scale, 1e-6f);
        EXPECT_NEAR(Oblique.Diffuse.x, 0.93f * Scale, 1e-6f);
    }
}

// Swapping the two directions preserves the BRDF but changes the light cosine.
TEST(PBRLighting, Reciprocity)
{
    const float3 View{0.8f, 0, 0.6f};
    const float3 Light{0, -0.6f, 0.8f};
    for (float Metallic : {0.0f, 0.5f, 1.0f})
    {
        SCOPED_TRACE(Metallic);
        const BRDF A = Lighting::EvaluateBRDF(White, Metallic, 0.6f, 1.5f, View, Light);
        const BRDF B = Lighting::EvaluateBRDF(White, Metallic, 0.6f, 1.5f, Light, View);
        ExpectNear(A.Diffuse, B.Diffuse);
        ExpectNear(A.Specular, B.Specular);
        EXPECT_NEAR(A.NdotL, Light.z, 1e-6f);
        EXPECT_NEAR(B.NdotL, View.z, 1e-6f);
    }
}

// Skip a light behind the surface, but keep front lighting when the shading normal faces away from the viewer.
TEST(PBRLighting, BackFacingLight)
{
    const float3 Behind{0.8f, 0, -0.6f};
    const BRDF   Back = Lighting::EvaluateBRDF(White, 0, 0.5f, 1.5f, Normal, Behind);
    EXPECT_FLOAT_EQ(Back.NdotL, 0);
    ExpectNear(Back.Diffuse, {0, 0, 0});
    ExpectNear(Back.Specular, {0, 0, 0});

    const BRDF Front = Lighting::EvaluateBRDF(White, 0, 0.5f, 1.5f, Behind, Normal);
    EXPECT_FLOAT_EQ(Front.NdotL, 1);
    EXPECT_GT(Front.Diffuse.x, 0);
    EXPECT_GT(Front.Specular.x, 0);
}

// With both cosines zero, the BRDF must avoid the singular GGX visibility term.
TEST(PBRLighting, GrazingDirections)
{
    const BRDF Grazing = Lighting::EvaluateBRDF(White, 0, 0, 1.5f, {1, 0, 0}, {0, 1, 0});
    ExpectNear(Grazing.Diffuse, {0, 0, 0});
    ExpectNear(Grazing.Specular, {0, 0, 0});
    EXPECT_FLOAT_EQ(Grazing.NdotL, 0);
}

// Integrate the direct BRDF on a regular grid in cos(theta) and azimuth.
// This uses neither the GGX importance sampler nor the split-sum approximation.
float3 IntegrateDirectSpecular(float3 Color, float Roughness, float3 View)
{
    constexpr int CosineSteps  = 64;
    constexpr int AzimuthSteps = 128;
    double        Sum[3]       = {};
    for (int i = 0; i < CosineSteps; ++i)
    {
        const float Z      = (static_cast<float>(i) + 0.5f) / CosineSteps;
        const float Radius = std::sqrt(1 - Z * Z);
        for (int j = 0; j < AzimuthSteps; ++j)
        {
            const float  Phi = 2 * PI_F * (static_cast<float>(j) + 0.5f) / AzimuthSteps;
            const float3 Light{Radius * std::cos(Phi), Radius * std::sin(Phi), Z};
            const BRDF   Value = Lighting::EvaluateBRDF(Color, 1, Roughness, 1.5f, View, Light);
            for (size_t c = 0; c < 3; ++c)
            {
                Sum[c] += static_cast<double>(Value.Specular[c] * Z);
            }
        }
    }
    constexpr double SolidAngle = 2.0 * Diligent::PI / (CosineSteps * AzimuthSteps);
    return {static_cast<float>(Sum[0] * SolidAngle),
            static_cast<float>(Sum[1] * SolidAngle),
            static_cast<float>(Sum[2] * SolidAngle)};
}

// The three channels isolate the LUT bias, a mixed response, and the sum of both weights.
TEST(PBRLighting, IntegratedSingleScattering)
{
    const float3 Color{0, 0.5f, 1};
    for (float3 View : {Normal, float3{0.8f, 0, 0.6f}})
    {
        SCOPED_TRACE(View.z);
        for (float Roughness : {0.5f, 0.75f, 1.0f})
        {
            SCOPED_TRACE(Roughness);
            float3       Multiple;
            const float3 Single = Lighting::IntegrateMetalIBL(Color, Roughness, View.z, 4096, &Multiple);
            const float3 Direct = IntegrateDirectSpecular(Color, Roughness, View);
            // Both the midpoint grid and finite Hammersley sequence have integration error.
            ExpectNear(Single, Direct, 0.002f);
            EXPECT_NEAR(Single.z + Multiple.z, 1, 1e-5f);
        }
    }
}

// A perfectly smooth surface reflects a single direction, so Schlick is exact for the LUT.
TEST(PBRLighting, SmoothMirror)
{
    float3       Multiple;
    const float3 Single = Lighting::IntegrateMetalIBL({0, 0.04f, 1}, 0, 0.5f, 512, &Multiple);
    ExpectNear(Single, {0.03125f, 0.07f, 1});
    ExpectNear(Multiple, {0, 0, 0});
}

// For unit roughness the white mirror integral reduces to the integral of x/(x + NdotV)
// over [0, 1]. Multiple scattering must return exactly the missing energy.
TEST(PBRLighting, RoughMirror)
{
    for (float NdotV : {0.25f, 0.5f, 1.0f})
    {
        SCOPED_TRACE(NdotV);
        float3       Multiple;
        const float3 Single   = Lighting::IntegrateMetalIBL(White, 1, NdotV, 4096, &Multiple);
        const float  Expected = 1 - NdotV * std::log(1 + 1 / NdotV);
        ExpectNear(Single, {Expected, Expected, Expected}, 0.001f);
        ExpectNear(Single + Multiple, White, 1e-5f);
    }
}

// Scale the diffuse response by the light cosine and reject light from behind the surface.
TEST(PBRLighting, DirectionalLightCosine)
{
    constexpr int Directional = 1;
    ExpectNear(Lighting::Punctual(Directional, {}, {-0.8f, 0, -0.6f}, 0), {0.6f, 0.3f, 0.15f});
    ExpectNear(Lighting::Punctual(Directional, {}, {-0.8f, 0, 0.6f}, 0), {0, 0, 0});
}

// Directional lights are independent of position. Point lights obey inverse square and range falloff.
TEST(PBRLighting, DistanceAndRange)
{
    constexpr int Directional = 1;
    constexpr int Point       = 2;
    const float3  Down{0, 0, -1};
    ExpectNear(Lighting::Punctual(Directional, {0, 0, 10}, Down, 1), {1, 0.5f, 0.25f});
    ExpectNear(Lighting::Punctual(Point, {0, 0, 2}, Down, 0), {0.25f, 0.125f, 0.0625f});
    ExpectNear(Lighting::Punctual(Point, {0, 0, 1}, Down, 16), {0.9375f, 0.46875f, 0.234375f});
    ExpectNear(Lighting::Punctual(Point, {0, 0, 2}, Down, 16), {0, 0, 0});
}

// Tilting the spot axis affects only cone attenuation. The light remains directly overhead.
TEST(PBRLighting, SpotCone)
{
    constexpr int Spot = 3;
    ExpectNear(Lighting::Punctual(Spot, Normal, {0, 0, -1}, 0), {1, 0.5f, 0.25f});
    ExpectNear(Lighting::Punctual(Spot, Normal, {0.6f, 0, -0.8f}, 0), {0.5f, 0.25f, 0.125f});
    ExpectNear(Lighting::Punctual(Spot, Normal, {0.8f, 0, -0.6f}, 0), {0, 0, 0});
}

} // namespace

// Integrate each LUT entry once per sweep and reuse it across all materials.
std::vector<ShaderTest::WhiteFurnaceSample> ShaderTest::GetWhiteFurnaceSamples()
{
    std::vector<WhiteFurnaceSample> Samples;
    for (float Roughness : {0.0f, 0.1f, 0.25f, 0.5f, 0.75f, 1.0f})
    {
        // A perfect mirror samples the same half-vector every time.
        const uint32_t SampleCount = Roughness == 0 ? 1u : 4096u;
        for (float NdotV : {1.0f, 0.75f, 0.5f, 0.25f, 0.1f})
        {
            const float3 View{std::sqrt(1 - NdotV * NdotV), 0, NdotV};
            Samples.push_back({Roughness, View, Lighting::IntegrateGGX(Roughness, NdotV, SampleCount)});
        }
    }
    return Samples;
}
