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

namespace SingleScattering
{
#include <PBRSingleScattering.inc>
}

namespace MultipleScattering
{
#include <PBRMultipleScattering.inc>
}

using IBLShader = decltype(&SingleScattering::EvaluateIBL);

constexpr float Epsilon = 1e-6f;

struct IBLParameters
{
    float3 BaseColor                = {1, 1, 1};
    float  Metallic                 = 0;
    float  Roughness                = 1;
    float  IOR                      = 1.5f;
    float  SpecularWeight           = 1;
    bool   SpecularGlossiness       = false;
    float3 View                     = {0, 0, 1};
    float2 EnvironmentRotation      = {1, 0};
    float  PrefilteredEnvMapLastMip = 0;
    float2 PreintegratedGGX         = {0.30f, 0.01f};
    float3 Environment              = {1, 1, 1};

    float3 Evaluate(IBLShader Shader, ITexture& BRDF, ITexture& IrradianceMap, ITexture& PrefilteredEnvMap) const
    {
        return Shader(BaseColor, Metallic, Roughness, IOR, SpecularWeight, SpecularGlossiness, View,
                      EnvironmentRotation, PrefilteredEnvMapLastMip, {&BRDF}, {&IrradianceMap}, {&PrefilteredEnvMap}, {});
    }

    float3 Evaluate(IBLShader Shader) const
    {
        ConstantTexture BRDF{SLANG_TEXTURE_2D, {PreintegratedGGX.x, PreintegratedGGX.y, 0, 0}};
        ConstantTexture Env{SLANG_TEXTURE_CUBE, {Environment.x, Environment.y, Environment.z, 1}};
        return Evaluate(Shader, BRDF, Env, Env);
    }
};

// An index-matched black dielectric has no reflection, even at grazing angles.
TEST(PBRShading, MatchedIOR)
{
    const float3 View{0.96f, 0, 0.28f};
    const float3 Light{-0.96f, 0, 0.28f};
    const float3 Black{0, 0, 0};

    EXPECT_NEAR(SingleScattering::EvaluateDirect(Black, 0, 1, View, Light).x, 0, Epsilon);
    EXPECT_GT(SingleScattering::EvaluateDirect(Black, 0, 1.5f, View, Light).x, 0);
}

// An opaque index-matched dielectric reflects only the diffuse irradiance times albedo.
TEST(PBRShading, MatchedDielectricIBL)
{
    for (IBLShader Shader : {SingleScattering::EvaluateIBL, MultipleScattering::EvaluateIBL})
    {
        SCOPED_TRACE(Shader == SingleScattering::EvaluateIBL ? "Single scattering" : "Multiple scattering");
        IBLParameters Params;
        Params.IOR       = 1;
        Params.BaseColor = {0.8f, 0.5f, 0.1f};
        Params.View      = {0.8f, 0, 0.6f};
        ExpectNear(Params.Evaluate(Shader), Params.BaseColor);

        Params.Environment = {0.25f, 0.5f, 1};
        ExpectNear(Params.Evaluate(Shader), {0.2f, 0.25f, 0.1f});
    }
}

// Single scattering loses light to masking. Multiple scattering restores white
// for pure dielectrics, pure metals and all mixtures at zero roughness.
void CheckOpaqueWhiteFurnace(const WhiteFurnaceSample& Sample, float IOR)
{
    IBLParameters Params;
    Params.IOR              = IOR;
    Params.Roughness        = Sample.Roughness;
    Params.View             = Sample.View;
    Params.PreintegratedGGX = Sample.PreintegratedGGX;

    const float A   = Sample.PreintegratedGGX.x;
    const float B   = Sample.PreintegratedGGX.y;
    const float Ess = A + B;
    ASSERT_GT(Ess, 0);

    const float R                = (IOR - 1) / (IOR + 1);
    const float F0               = R * R;
    const float F90              = IOR == 1 ? 0.0f : 1.0f;
    const float DielectricSingle = F0 * A + F90 * B;
    for (float Metallic : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f})
    {
        SCOPED_TRACE(Metallic);
        Params.Metallic        = Metallic;
        const float Dielectric = 1 - Metallic;
        const float Specular   = Dielectric * DielectricSingle + Metallic * Ess;
        const float Single     = Specular + Dielectric * (1 - DielectricSingle / Ess);
        ExpectNear(Params.Evaluate(SingleScattering::EvaluateIBL), {Single, Single, Single});

        const float3 Multiple = Params.Evaluate(MultipleScattering::EvaluateIBL);
        if (Sample.Roughness == 0 || Metallic == 0 || Metallic == 1)
        {
            ExpectNear(Multiple, {1, 1, 1});
            continue;
        }

        // Mixing reflectances before summing the specular bounces underestimates
        // rough partial metals. Bound the loss by that approximation and allow
        // a future implementation that conserves all the energy.
        const float DielectricAvg = (20 * F0 + F90) / 21;
        const float MixedAvg      = Dielectric * DielectricAvg + Metallic;
        const float Diffuse       = Dielectric * (1 - DielectricSingle / (1 - (1 - Ess) * DielectricAvg));
        const float LowerBound    = Diffuse + Specular / (1 - (1 - Ess) * MixedAvg);
        for (size_t c = 0; c < 3; ++c)
        {
            EXPECT_GE(Multiple[c], LowerBound - Epsilon);
            EXPECT_LE(Multiple[c], 1 + Epsilon);
        }
    }
}

// Sweep the production GGX LUT from head-on to grazing views in both scattering modes.
TEST(PBRShading, OpaqueWhiteFurnace)
{
    for (const WhiteFurnaceSample& Sample : GetWhiteFurnaceSamples())
    {
        SCOPED_TRACE(Sample.Roughness);
        SCOPED_TRACE(Sample.View.z);
        for (float IOR : {1.0f, 1.5f, 2.0f})
        {
            SCOPED_TRACE(IOR);
            CheckOpaqueWhiteFurnace(Sample, IOR);
        }
    }
}

// Fresnel attenuates the substrate even at grazing angles. With single scattering,
// halving the GGX weights reduces the reflected light but leaves the diffuse term unchanged.
TEST(PBRShading, SingleScatteringDiffuse)
{
    IBLParameters Params;
    Params.BaseColor           = {1, 0.5f, 0};
    Params.View                = {0.96f, 0, 0.28f};
    Params.Roughness           = 0;
    Params.PreintegratedGGX    = {0.8f, 0.2f};
    constexpr float Reflection = 0.04f * 0.8f + 0.2f;
    constexpr float Diffuse    = 1 - Reflection;
    ExpectNear(Params.Evaluate(SingleScattering::EvaluateIBL), {1, Reflection + 0.5f * Diffuse, Reflection});

    Params.Roughness        = 0.8f;
    Params.PreintegratedGGX = {0.4f, 0.1f};
    ExpectNear(Params.Evaluate(SingleScattering::EvaluateIBL), {0.5f * Reflection + Diffuse, 0.5f, 0.5f * Reflection});
}

// Varying the red metallic component must leave green and blue unchanged.
TEST(PBRShading, PartialMetalDirectLighting)
{
    const float3 Normal{0, 0, 1};
    const float3 Gray = SingleScattering::EvaluateDirect({0.2f, 0.2f, 0.2f}, 0.5f, 1.5f, Normal, Normal);
    const float3 Red  = SingleScattering::EvaluateDirect({1.0f, 0.2f, 0.2f}, 0.5f, 1.5f, Normal, Normal);

    EXPECT_GT(Red.x, Gray.x);
    EXPECT_NEAR(Red.y, Gray.y, Epsilon);
    EXPECT_NEAR(Red.z, Gray.z, Epsilon);
}

// Check the same channel independence for both IBL scattering modes.
TEST(PBRShading, PartialMetalIBL)
{
    for (IBLShader Shader : {SingleScattering::EvaluateIBL, MultipleScattering::EvaluateIBL})
    {
        SCOPED_TRACE(Shader == SingleScattering::EvaluateIBL ? "Single scattering" : "Multiple scattering");
        IBLParameters Params;
        Params.Metallic         = 0.5f;
        Params.Roughness        = 0;
        Params.PreintegratedGGX = {1, 0};
        Params.BaseColor        = {0.2f, 0.2f, 0.2f};
        const float3 Gray       = Params.Evaluate(Shader);
        Params.BaseColor.x      = 1;
        const float3 Red        = Params.Evaluate(Shader);

        EXPECT_GT(Red.x, Gray.x);
        EXPECT_NEAR(Red.y, Gray.y, Epsilon);
        EXPECT_NEAR(Red.z, Gray.z, Epsilon);
    }
}

// The LUT already integrates angular Fresnel. With A + B = 1, multiple scattering
// contributes nothing and both variants must return the same reflection.
TEST(PBRShading, SplitSumFresnel)
{
    IBLParameters Params;
    Params.BaseColor        = {0, 0, 0};
    Params.Roughness        = 0;
    Params.View             = {0.96f, 0, 0.28f};
    Params.PreintegratedGGX = {0.8f, 0.2f};
    Params.Environment      = {1, 0.5f, 0.25f};

    const float Reflectance = 0.04f * Params.PreintegratedGGX.x + Params.PreintegratedGGX.y;
    for (IBLShader Shader : {SingleScattering::EvaluateIBL, MultipleScattering::EvaluateIBL})
    {
        SCOPED_TRACE(Shader == SingleScattering::EvaluateIBL ? "Single scattering" : "Multiple scattering");
        const float3 Color = Params.Evaluate(Shader);
        for (size_t i = 0; i < 3; ++i)
        {
            EXPECT_NEAR(Color[i], Reflectance * Params.Environment[i], Epsilon);
        }
    }
}

// The LUT returns its coordinates as (A, B). The black and white metal channels
// isolate B and A + B, respectively.
TEST(PBRShading, GGXLookupCoordinates)
{
    SampleLocationTexture BRDF;
    ConstantTexture       Env{SLANG_TEXTURE_CUBE, {1, 1, 1, 1}};
    IBLParameters         Params;
    Params.Metallic  = 1;
    Params.BaseColor = {0, 0.5f, 1};
    Params.View      = {0.8f, 0, 0.6f};
    Params.Roughness = 0.25f;
    ExpectNear(Params.Evaluate(SingleScattering::EvaluateIBL, BRDF, Env, Env), {0.25f, 0.55f, 0.85f});
}

// An index-matched white dielectric reads only irradiance. A white mirror
// with a unit single-scattering response reads only the prefiltered map.
TEST(PBRShading, EnvironmentMaps)
{
    ConstantTexture BRDF{SLANG_TEXTURE_2D, {1, 0, 0, 0}};
    ConstantTexture Irradiance{SLANG_TEXTURE_CUBE, {1, 0.5f, 0, 1}};
    ConstantTexture Prefiltered{SLANG_TEXTURE_CUBE, {0, 0.25f, 1, 1}};
    for (IBLShader Shader : {SingleScattering::EvaluateIBL, MultipleScattering::EvaluateIBL})
    {
        SCOPED_TRACE(Shader == SingleScattering::EvaluateIBL ? "Single scattering" : "Multiple scattering");
        IBLParameters Params;
        Params.IOR = 1;
        ExpectNear(Params.Evaluate(Shader, BRDF, Irradiance, Prefiltered), {1, 0.5f, 0});
        Params.Metallic = 1;
        ExpectNear(Params.Evaluate(Shader, BRDF, Irradiance, Prefiltered), {0, 0.25f, 1});
    }
}

// A white mirror reads the reflected direction and roughness-scaled mip directly.
TEST(PBRShading, PrefilteredEnvironmentSample)
{
    ConstantTexture       BRDF{SLANG_TEXTURE_2D, {1, 0, 0, 0}};
    SampleLocationTexture Env{SLANG_TEXTURE_CUBE};
    IBLParameters         Params;
    Params.Metallic                 = 1;
    Params.View                     = {-0.8f, 0, 0.6f};
    Params.Roughness                = 0.25f;
    Params.PrefilteredEnvMapLastMip = 6;
    ExpectNear(Params.Evaluate(SingleScattering::EvaluateIBL, BRDF, Env, Env), {0.8f, 0, 1.5f});

    // A quarter turn about Y exposes the reflected Z component in the sampled X coordinate.
    Params.EnvironmentRotation = {0, 1};
    ExpectNear(Params.Evaluate(SingleScattering::EvaluateIBL, BRDF, Env, Env), {0.6f, 0, 1.5f});
}

// At half specular weight, F0 = 0.02 and F90 = 0.5. The first bounce returns
// 0.058 and each subsequent bounce retains half the average Fresnel (3/70).
TEST(PBRShading, SpecularWeightMultipleScattering)
{
    IBLParameters Params;
    Params.BaseColor        = {0, 0, 0};
    Params.SpecularWeight   = 0.5f;
    Params.PreintegratedGGX = {0.4f, 0.1f};

    constexpr float First = 0.058f;
    constexpr float Total = First / (1.0f - 3.0f / 140);
    ExpectNear(Params.Evaluate(SingleScattering::EvaluateIBL), {First, First, First});
    ExpectNear(Params.Evaluate(MultipleScattering::EvaluateIBL), {Total, Total, Total});

    // The diffuse substrate receives the energy left after all specular bounces.
    Params.BaseColor = {1, 0.5f, 0};
    ExpectNear(Params.Evaluate(MultipleScattering::EvaluateIBL), {1, Total + 0.5f * (1 - Total), Total});
}

// Half the energy misses the first bounce. The cosine-averaged Schlick reflectances
// are 6/21, 11/21 and 16/21, so successive bounces retain 6/42, 11/42 and 16/42.
TEST(PBRShading, ColoredMetalMultipleScattering)
{
    IBLParameters Params;
    Params.Metallic         = 1;
    Params.BaseColor        = {0.25f, 0.5f, 0.75f};
    Params.PreintegratedGGX = {0.4f, 0.1f};

    ExpectNear(Params.Evaluate(SingleScattering::EvaluateIBL), {0.2f, 0.3f, 0.4f});
    // Sum each geometric series from its first bounce.
    ExpectNear(Params.Evaluate(MultipleScattering::EvaluateIBL), {7.0f / 30, 63.0f / 155, 42.0f / 65});
}

// A perfect reflector hides its colored substrate. Multiple scattering restores
// the energy lost to masking, while single scattering reflects only A + B.
TEST(PBRShading, RoughPerfectReflector)
{
    for (bool SpecularGlossiness : {false, true})
    {
        SCOPED_TRACE(SpecularGlossiness ? "Specular-glossiness" : "Metallic-roughness");
        IBLParameters Params;
        Params.SpecularGlossiness = SpecularGlossiness;
        Params.IOR                = 0;
        Params.BaseColor          = {1, 0.2f, 0.2f};

        const float3 Single   = Params.Evaluate(SingleScattering::EvaluateIBL);
        const float3 Multiple = Params.Evaluate(MultipleScattering::EvaluateIBL);
        for (size_t i = 0; i < 3; ++i)
        {
            EXPECT_NEAR(Single[i], Params.PreintegratedGGX.x + Params.PreintegratedGGX.y, Epsilon);
            EXPECT_NEAR(Multiple[i], 1.0f, Epsilon);
        }
    }
}

} // namespace
