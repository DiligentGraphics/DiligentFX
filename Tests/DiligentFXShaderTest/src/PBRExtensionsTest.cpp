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
#include <limits>
#include "BasicMath.hpp"
#include "ShaderTest.hpp"

namespace
{

using namespace ShaderTest;

namespace WithIBL
{
#include <PBRExtensionsIBL.inc>
}

namespace WithoutIBL
{
#include <PBRExtensionsNoIBL.inc>
}

constexpr float Epsilon = 1e-6f;
const float3    White{1, 1, 1};
const float3    Normal{0, 0, 1};

using TransmissionShader = decltype(&WithIBL::TransmissionWeight);

struct GlassLighting
{
    float  Weight    = 0;
    float3 Reflected = {};
};

struct Glass
{
    float  IOR              = 1.5f;
    float3 Specular         = White;
    float3 BaseColor        = White;
    float  Metallic         = 0;
    float  Roughness        = 1;
    float  Transmission     = 1;
    float3 View             = Normal;
    float3 SheenColor       = {};
    float  SheenRoughness   = 0.5f;
    float  SheenAlbedo      = 0;
    float2 PreintegratedGGX = {1, 0};

    GlassLighting Evaluate(TransmissionShader Shader) const
    {
        ConstantTexture GGX{SLANG_TEXTURE_2D, {PreintegratedGGX.x, PreintegratedGGX.y, 0, 0}};
        ConstantTexture Sheen{SLANG_TEXTURE_2D, {SheenAlbedo, 0, 0, 0}};
        ConstantTexture Environment{SLANG_TEXTURE_CUBE, {1, 1, 1, 1}};
        GlassLighting   Result;
        Result.Weight = Shader(IOR, Specular, BaseColor, Metallic, Roughness, Transmission, View, SheenColor, SheenRoughness,
                               {&GGX}, {&Sheen}, {&Environment}, {}, &Result.Reflected);
        return Result;
    }
};

// With a white background and environment, replacing diffuse light with
// transmission must preserve both the specular reflection and the total energy.
TEST(PBRTransmission, WhiteFurnace)
{
    Glass Material;
    for (const WhiteFurnaceSample& Sample : GetWhiteFurnaceSamples())
    {
        SCOPED_TRACE(Sample.Roughness);
        SCOPED_TRACE(Sample.View.z);
        Material.Roughness        = Sample.Roughness;
        Material.View             = Sample.View;
        Material.PreintegratedGGX = Sample.PreintegratedGGX;
        for (float IOR : {1.0f, 1.5f, 2.0f})
        {
            SCOPED_TRACE(IOR);
            Material.IOR                    = IOR;
            Material.Transmission           = 1;
            const GlassLighting GlassResult = Material.Evaluate(WithIBL::TransmissionWeight);
            EXPECT_GT(GlassResult.Weight, 0);
            if (IOR == 1)
            {
                EXPECT_FLOAT_EQ(GlassResult.Weight, 1);
            }
            else
            {
                EXPECT_LT(GlassResult.Weight, 1);
            }

            Material.Transmission    = 0.5f;
            const GlassLighting Half = Material.Evaluate(WithIBL::TransmissionWeight);
            EXPECT_NEAR(Half.Weight, 0.5f * GlassResult.Weight, Epsilon);
            for (size_t c = 0; c < 3; ++c)
            {
                EXPECT_NEAR(GlassResult.Reflected[c] + GlassResult.Weight, 1, Epsilon);
                EXPECT_NEAR(Half.Reflected[c] + Half.Weight, 1, Epsilon);
            }
        }
    }
}

// Red reflection removes the same amount of transmitted light from every channel.
TEST(PBRTransmission, ColoredSpecular)
{
    Glass Material;
    Material.IOR               = 2;
    Material.Specular          = {1, 0, 0};
    const GlassLighting Result = Material.Evaluate(WithIBL::TransmissionWeight);
    ExpectNear(Result.Reflected, {1.0f / 9.0f, 0, 0});
    EXPECT_NEAR(Result.Weight, 8.0f / 9.0f, Epsilon);
    EXPECT_NEAR(Material.Evaluate(WithoutIBL::TransmissionWeight).Weight, Result.Weight, Epsilon);
}

// Half white metal and half red-specular dielectric leave 0.5 * (1 - 1/9)
// for diffuse or transmitted light, equally in all three channels.
TEST(PBRTransmission, PartialMetalColoredSpecular)
{
    Glass Material;
    Material.IOR                    = 2;
    Material.Specular               = {1, 0, 0};
    Material.Metallic               = 0.5f;
    const GlassLighting GlassResult = Material.Evaluate(WithIBL::TransmissionWeight);
    ExpectNear(GlassResult.Reflected, {5.0f / 9.0f, 0.5f, 0.5f});
    EXPECT_NEAR(GlassResult.Weight, 4.0f / 9.0f, Epsilon);
    EXPECT_NEAR(Material.Evaluate(WithoutIBL::TransmissionWeight).Weight, GlassResult.Weight, Epsilon);

    Material.Transmission = 0;
    const float3 Diffuse  = Material.Evaluate(WithIBL::TransmissionWeight).Reflected - GlassResult.Reflected;
    ExpectNear(Diffuse, {4.0f / 9.0f, 4.0f / 9.0f, 4.0f / 9.0f});
}

// At 60 degrees Schlick reflection is 7% for glass and zero for matched indices.
TEST(PBRTransmission, AnalyticalFresnel)
{
    Glass Material;
    Material.View = {0.8660254f, 0, 0.5f};
    EXPECT_NEAR(Material.Evaluate(WithoutIBL::TransmissionWeight).Weight, 0.93f, Epsilon);
    Material.IOR = 1;
    EXPECT_NEAR(Material.Evaluate(WithoutIBL::TransmissionWeight).Weight, 1, Epsilon);
}

// Black base color and matched IOR isolate the two material factors at normal incidence.
TEST(PBRTransmission, DielectricFraction)
{
    for (TransmissionShader Shader : {WithIBL::TransmissionWeight, WithoutIBL::TransmissionWeight})
    {
        SCOPED_TRACE(Shader == WithIBL::TransmissionWeight ? "IBL" : "Analytical");
        Glass Material;
        Material.BaseColor    = {0, 0, 0};
        Material.IOR          = 1;
        Material.Transmission = 0.5f;
        Material.Metallic     = 0.25f;
        EXPECT_NEAR(Material.Evaluate(Shader).Weight, 0.375f, Epsilon);
        Material.Metallic = 1;
        EXPECT_FLOAT_EQ(Material.Evaluate(Shader).Weight, 0);
        Material.Metallic     = 0;
        Material.Transmission = 0;
        EXPECT_FLOAT_EQ(Material.Evaluate(Shader).Weight, 0);
    }
}

// With transmission enabled, only the nontransmitted fraction reflects diffuse IBL.
TEST(PBRTransmission, DiffuseIBL)
{
    Glass Material;
    Material.IOR          = 1;
    Material.BaseColor    = {0.8f, 0.5f, 0.2f};
    Material.Transmission = 0;
    ExpectNear(Material.Evaluate(WithIBL::TransmissionWeight).Reflected, Material.BaseColor);
    Material.Transmission = 0.5f;
    ExpectNear(Material.Evaluate(WithIBL::TransmissionWeight).Reflected, {0.4f, 0.25f, 0.1f});
    Material.Transmission = 1;
    ExpectNear(Material.Evaluate(WithIBL::TransmissionWeight).Reflected, {0, 0, 0});
}

// An index-matched dielectric under a normal light of intensity pi returns
// its diffuse albedo scaled by the fraction that does not transmit.
TEST(PBRTransmission, PunctualDiffuse)
{
    ConstantTexture LUT{SLANG_TEXTURE_2D, {0, 0, 0, 0}};
    ExpectNear(WithIBL::PunctualDiffuse(0, {&LUT}, {}), {0.8f, 0.5f, 0.2f});
    ExpectNear(WithIBL::PunctualDiffuse(0.5f, {&LUT}, {}), {0.4f, 0.25f, 0.1f});
    ExpectNear(WithIBL::PunctualDiffuse(1, {&LUT}, {}), {0, 0, 0});
}

// The analytical path must clamp excess thin-film reflection before transmission.
TEST(PBRTransmission, IridescentReflection)
{
    const float3 Film{0.3f, 1.2f, 0.1f};
    EXPECT_NEAR(WithoutIBL::IridescentTransmission(Film, 0.5f), 0.4f, Epsilon);
    EXPECT_FLOAT_EQ(WithoutIBL::IridescentTransmission(Film, 1), 0);
}

// At normal incidence a white metal under unit illumination reflects D / 4.
// Check the smooth highlight for equal and unequal axis roughness.
TEST(PBRAnisotropy, SmoothHighlight)
{
    ConstantTexture LUT{SLANG_TEXTURE_2D, {0, 0, 0, 0}};
    float3          Sheen;
    constexpr float AlphaB = 0.01f;
    for (float AlphaT : {0.01f, 0.04f})
    {
        SCOPED_TRACE(AlphaT);
        const float Peak = 1.0f / (4 * Diligent::PI_F * AlphaT * AlphaB);
        ExpectNear(WithIBL::Punctual(Normal, {AlphaT, AlphaB}, 0, 0, {&LUT}, {}, &Sheen), {Peak, Peak, Peak}, Epsilon * Peak);
    }
}

// Exchanging the tangent and bitangent roughness rotates the specular highlight.
TEST(PBRAnisotropy, Punctual)
{
    ConstantTexture LUT{SLANG_TEXTURE_2D, {0, 0, 0, 0}};
    float3          Sheen;
    const float3    X{0.8f, 0, 0.6f};
    const float3    Y{0, 0.8f, 0.6f};
    const float3    AlongX = WithIBL::Punctual(X, {0.75f, 0.25f}, 0, 0, {&LUT}, {}, &Sheen);
    const float3    AlongY = WithIBL::Punctual(Y, {0.75f, 0.25f}, 0, 0, {&LUT}, {}, &Sheen);
    EXPECT_GT(AlongX.x, AlongY.x);
    ExpectNear(WithIBL::Punctual(Y, {0.25f, 0.75f}, 0, 0, {&LUT}, {}, &Sheen), AlongX);

    // With L = -V the half-vector is undefined and the light contributes nothing.
    ExpectNear(WithIBL::Punctual({0, 0, -1}, {0, 0}, 0, 0, {&LUT}, {}, &Sheen), {0, 0, 0});
}

// For direct lighting the larger of the light and view albedos controls the loss.
TEST(PBRSheen, Punctual)
{
    ConstantTexture LUT{SLANG_TEXTURE_2D, {0.5f, 0, 0, 0}};
    const float3    L{0.8f, 0, 0.6f};
    const float2    Alpha{0.25f, 0.25f};
    float3          Sheen;
    const float3    Base = WithIBL::Punctual(L, Alpha, 0, 0, {&LUT}, {}, &Sheen);
    ExpectNear(Sheen, {0, 0, 0});
    const float3 LightDominates = WithIBL::Punctual(L, Alpha, 0.8f, 0.25f, {&LUT}, {}, &Sheen);
    EXPECT_GT(Sheen.x, 0);
    EXPECT_FLOAT_EQ(Sheen.y, 0);
    EXPECT_FLOAT_EQ(Sheen.z, 0);
    const float3 ViewDominates = WithIBL::Punctual(L, Alpha, 0.8f, 0.75f, {&LUT}, {}, &Sheen);

    // Either directional albedo can exceed one at grazing angles. Red sheen
    // of strength 0.8 must still leave 20% of the base lighting.
    ConstantTexture GrazingLUT{SLANG_TEXTURE_2D, {1.4f, 0, 0, 0}};
    const float3    GrazingLight = WithIBL::Punctual(L, Alpha, 0.8f, 0.25f, {&GrazingLUT}, {}, &Sheen);
    const float3    GrazingView  = WithIBL::Punctual(L, Alpha, 0.8f, 1.4f, {&LUT}, {}, &Sheen);
    EXPECT_GT(Base.x, 0);
    for (size_t c = 0; c < 3; ++c)
    {
        EXPECT_NEAR(LightDominates[c], 0.6f * Base[c], Epsilon);
        EXPECT_NEAR(ViewDominates[c], 0.4f * Base[c], Epsilon);
        EXPECT_NEAR(GrazingLight[c], 0.2f * Base[c], Epsilon);
        EXPECT_NEAR(GrazingView[c], 0.2f * Base[c], Epsilon);
    }
}

// Sheen covers the same fraction of transmitted light with or without IBL.
// The lookup may exceed one and must be skipped entirely at zero roughness.
TEST(PBRSheen, Transmission)
{
    for (TransmissionShader Shader : {WithIBL::TransmissionWeight, WithoutIBL::TransmissionWeight})
    {
        SCOPED_TRACE(Shader == WithIBL::TransmissionWeight ? "IBL" : "Analytical");
        Glass Material;
        Material.IOR         = 1;
        Material.SheenColor  = {0.8f, 0, 0};
        Material.SheenAlbedo = 0.5f;
        EXPECT_NEAR(Material.Evaluate(Shader).Weight, 0.6f, Epsilon);
        Material.SheenAlbedo = 1.2f;
        EXPECT_NEAR(Material.Evaluate(Shader).Weight, 0.2f, Epsilon);
        Material.SheenRoughness = 0;
        EXPECT_NEAR(Material.Evaluate(Shader).Weight, 1, Epsilon);
    }
}

// Red sheen over a perfect mirror restores red but attenuates green and blue.
TEST(PBRSheen, BaseLayerIBL)
{
    Glass Material;
    Material.Metallic    = 1;
    Material.SheenColor  = {0.8f, 0, 0};
    Material.SheenAlbedo = 0.5f;
    for (float2 LUT : {float2{1, 0}, float2{0.3f, 0.01f}})
    {
        SCOPED_TRACE(LUT.x);
        Material.PreintegratedGGX = LUT;
        ExpectNear(Material.Evaluate(WithIBL::TransmissionWeight).Reflected, {1, 0.6f, 0.6f});
    }
}

// A Charlie LUT value above one must not make red sheen reflect more than
// the energy it removes from the white mirror underneath.
TEST(PBRSheen, ReflectedAlbedoClamping)
{
    Glass Material;
    Material.Metallic    = 1;
    Material.SheenColor  = {0.8f, 0, 0};
    Material.SheenAlbedo = 1.2f;
    ExpectNear(Material.Evaluate(WithIBL::TransmissionWeight).Reflected, {1, 0.2f, 0.2f});
}

// Equal effective F0 must give the same thin-film response even when the
// underlying specular weights (and hence grazing reflectances) differ.
TEST(PBRIridescence, EquivalentDielectrics)
{
    float3       FilmA;
    float3       FilmB;
    float2       Weights;
    const float3 A = WithIBL::IridescentIBL(0, 0.36f, 1, 400, &FilmA, &Weights);
    const float3 B = WithIBL::IridescentIBL(0, 1, 0.36f, 400, &FilmB, &Weights);
    ExpectNear(FilmA, FilmB);
    ExpectNear(A, B);

    // Double-precision reference for the shader's two-order spectral fit at NdotV = 0.6.
    // The 400 nm film has IOR 1.3 and the substrate has effective IOR 1.5.
    ExpectNear(FilmA, {0.02044045f, 0.00912706f, 0.04331618f});

    // The LUT passes 70% of the film response on the first bounce. For F0 = 0.04
    // the average Fresnel is 3/35, so each later bounce retains 0.3 * 3/35.
    constexpr float FilmScale = 0.7f / (1.0f - 0.3f * (3.0f / 35.0f));
    EXPECT_NEAR(Weights.x, 1 - FilmB.z, Epsilon);
    EXPECT_NEAR(Weights.y, 1 - FilmScale * FilmB.z, Epsilon);
    for (size_t c = 0; c < 3; ++c)
    {
        EXPECT_NEAR(A[c], FilmScale * FilmA[c], Epsilon);
    }

    float3 Thinner;
    WithIBL::IridescentIBL(0, 0.36f, 1, 200, &Thinner, &Weights);
    EXPECT_GT(std::abs(Thinner.x - FilmA.x), 1e-4f);
}

// The reflected light mixes both film responses, but only the dielectric film
// attenuates the underlying layer for direct lighting and IBL.
TEST(PBRIridescence, PartialMetal)
{
    float3 Dielectric;
    float3 Metal;
    float3 Partial;
    float2 DielectricWeights;
    float2 Weights;
    WithIBL::IridescentIBL(0, 1, 1, 400, &Dielectric, &DielectricWeights);
    WithIBL::IridescentIBL(1, 1, 1, 400, &Metal, &Weights);
    WithIBL::IridescentIBL(0.25f, 1, 1, 400, &Partial, &Weights);
    EXPECT_NEAR(Weights.x, DielectricWeights.x, Epsilon);
    EXPECT_NEAR(Weights.y, DielectricWeights.y, Epsilon);
    EXPECT_GT(std::abs(Metal.x - Dielectric.x), 0.1f);
    for (size_t c = 0; c < 3; ++c)
    {
        EXPECT_NEAR(Partial[c], 0.75f * Dielectric[c] + 0.25f * Metal[c], Epsilon);
    }
}

// The base and clearcoat GGX response is independent of environment radiance,
// even when the environment has no green light.
TEST(PBRLighting, SpecularIBLResponse)
{
    ConstantTexture GGX{SLANG_TEXTURE_2D, {0.75f, 0.25f, 0, 0}};
    ConstantTexture Environment{SLANG_TEXTURE_CUBE, {2, 0, 0.5f, 1}};
    for (float CoatFactor : {0.f, 0.5f})
    {
        SCOPED_TRACE(CoatFactor);
        float3       Remaining;
        const float3 Response = WithIBL::SpecularIBLResponse(CoatFactor, {&GGX}, {&Environment}, {}, &Remaining);

        // The LUT maps F0 to 0.75 * F0 + 0.25. Sheen passes 75% of the
        // base reflection, and material occlusion halves both reflections.
        const float  UnderCoat = 1 - 0.04f * CoatFactor;
        const float3 BaseGGX{0.37f, 0.31f, 0.25f};
        for (size_t c = 0; c < 3; ++c)
        {
            EXPECT_NEAR(Response[c], 0.5f * (UnderCoat * 0.75f * BaseGGX[c] + CoatFactor * 0.28f), Epsilon);
        }

        // Scaled, occluded environment radiance is (4, 0, 0.25). Red sheen
        // reflects 25%, green emission is independent of it and blue diffuse
        // receives 63% of the light that passes through the sheen.
        ExpectNear(Remaining, {UnderCoat, UnderCoat * 0.5f, UnderCoat * 0.25f * 0.75f * 0.63f});
    }
}

// At normal incidence a half-strength coat covers 2% of every underlying layer.
// At 60 degrees a full coat covers 7% and adds its entire lighting contribution.
TEST(PBRClearCoat, LayerComposition)
{
    ExpectNear(WithIBL::ResolveClearCoat(0, Normal), White);
    ExpectNear(WithIBL::ResolveClearCoat(0.5f, Normal), {1.18f, 1.08f, 1.03f});
    ExpectNear(WithIBL::ResolveClearCoat(1, {0.8660254f, 0, 0.5f}), {1.33f, 1.13f, 1.03f});
}

// Object X maps to world Y and object Y to world X. A diagonal through the
// object XY unit square has length sqrt(13) after scaling and swapping axes.
TEST(PBRVolume, WorldThickness)
{
    const float3 Scale{2, 3, 4};
    EXPECT_NEAR(WithIBL::WorldThickness(1, {1, 0, 0}, Scale), 3, Epsilon);
    EXPECT_NEAR(WithIBL::WorldThickness(1, {0, 1, 0}, Scale), 2, Epsilon);
    EXPECT_NEAR(WithIBL::WorldThickness(0.5f, Normal, Scale), 2, Epsilon);
    const float Diagonal = std::sqrt(13.0f);
    EXPECT_NEAR(WithIBL::WorldThickness(std::sqrt(2.0f), {3 / Diagonal, 2 / Diagonal, 0}, Scale), Diagonal, Epsilon);
    EXPECT_FLOAT_EQ(WithIBL::WorldThickness(1, Normal, {0, 0, 0}), 0);
    EXPECT_FLOAT_EQ(WithIBL::WorldThickness(0, Normal, Scale), 0);
}

// Each attenuation distance multiplies the background by the attenuation color.
TEST(PBRVolume, Absorption)
{
    ConstantTexture Background{SLANG_TEXTURE_2D, {1, 1, 1, 1}};
    ExpectNear(WithIBL::Transmitted(1, 0, 2, Normal, 0, 0, {&Background}, {}), White);
    ExpectNear(WithIBL::Transmitted(1, 2, 2, Normal, 0, 0, {&Background}, {}), {0.5f, 0.25f, 1});
    ExpectNear(WithIBL::Transmitted(1, 4, 2, Normal, 0, 0, {&Background}, {}), {0.25f, 0.0625f, 1});
    ExpectNear(WithIBL::Transmitted(1, 4, std::numeric_limits<float>::max(), Normal, 0, 0, {&Background}, {}), White);
}

// Check refraction and the fallback to the entry pixel when the exit is outside
// the clip volume. Only four of the texture's nine mip levels are precomputed.
TEST(PBRVolume, TransmissionSample)
{
    SampleLocationTexture Buffer;
    const float3          View{0.6f, 0, 0.8f};
    const float           Infinite = std::numeric_limits<float>::max();
    const float           Lod      = 1.5f / std::sqrt(2.0f);

    ExpectNear(WithIBL::Transmitted(1, 0.5f, Infinite, View, 0.5f, 3, {&Buffer}, {}), {0.5f, 0.5f, 0});
    ExpectNear(WithIBL::Transmitted(2, 0, Infinite, View, 0.5f, 3, {&Buffer}, {}), {0.5f, 0.5f, Lod});
    // The refracted ray moves -0.15 along world X, or -0.075 in texture space.
    ExpectNear(WithIBL::Transmitted(2, 0.5f, Infinite, View, 0.5f, 3, {&Buffer}, {}), {0.425f, 0.5f, Lod});
    // HLSL texture coordinates point down along Y.
    ExpectNear(WithIBL::Transmitted(2, 0.5f, Infinite, {0, 0.6f, 0.8f}, 0.5f, 3, {&Buffer}, {}), {0.5f, 0.575f, Lod});
    ExpectNear(WithIBL::Transmitted(2, 2, Infinite, View, 0.5f, 3, {&Buffer}, {}), {0.5f, 0.5f, Lod});
    ExpectNear(WithIBL::Transmitted(0, 0, Infinite, View, 1, 3, {&Buffer}, {}), {0.5f, 0.5f, 3});
}

} // namespace
