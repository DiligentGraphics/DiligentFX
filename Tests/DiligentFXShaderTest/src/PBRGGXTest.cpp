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

namespace GGX
{
#include <PBRGGX.inc>
}

constexpr float Epsilon = 1e-6f;

// Check the peak and tail of the GGX lobe at moderate and unit roughness.
TEST(PBRGGX, NormalDistribution)
{
    EXPECT_NEAR(GGX::Distribution(1, 0.5f), 4 / PI_F, Epsilon);
    EXPECT_NEAR(GGX::Distribution(0, 0.5f), 0.25f / PI_F, Epsilon);
    EXPECT_NEAR(GGX::Distribution(0.6f, 1), 1 / PI_F, Epsilon);
}

// The peak grows as 1 / (pi * alphaT * alphaB) until each axis reaches the roughness floor.
TEST(PBRGGX, SmoothPeak)
{
    constexpr float MinAlpha = 0.001f;
    const float3    N{0, 0, 1};
    for (float Alpha : {0.01f, 0.004f, 0.002f, MinAlpha})
    {
        SCOPED_TRACE(Alpha);
        const float Peak = 1 / (PI_F * Alpha * Alpha);
        EXPECT_NEAR(GGX::Distribution(1, Alpha), Peak, Epsilon * Peak);

        const float AnisotropicPeak = 1 / (PI_F * Alpha * MinAlpha);
        EXPECT_NEAR(GGX::DistributionAnisotropic(N, {Alpha, 0}), AnisotropicPeak, Epsilon * AnisotropicPeak);
        EXPECT_NEAR(GGX::DistributionAnisotropic(N, {0, Alpha}), AnisotropicPeak, Epsilon * AnisotropicPeak);
    }
    EXPECT_FLOAT_EQ(GGX::Distribution(1, 0), GGX::Distribution(1, MinAlpha));
    EXPECT_FLOAT_EQ(GGX::Distribution(1 + Epsilon, MinAlpha), GGX::Distribution(1, MinAlpha));
}

// The projected area of all microfacets must integrate to one.
// Integrate 2 pi D(mu) mu over mu = cos(theta) using midpoint quadrature.
TEST(PBRGGX, ProjectedArea)
{
    constexpr int Steps = 2048;
    for (float Alpha : {0.25f, 0.5f, 1.0f})
    {
        SCOPED_TRACE(Alpha);
        float Sum = 0;
        for (int i = 0; i < Steps; ++i)
        {
            const float Mu = (static_cast<float>(i) + 0.5f) / Steps;
            Sum += GGX::Distribution(Mu, Alpha) * Mu;
        }
        EXPECT_NEAR(2 * PI_F * Sum / Steps, 1, 1e-4f);
    }
}

// At unit roughness and equal angles, height-correlated G2 equals the cosine.
TEST(PBRGGX, CorrelatedVisibility)
{
    EXPECT_NEAR(GGX::Masking(0.5f, 1), 2.0f / 3.0f, Epsilon);
    EXPECT_NEAR(GGX::ShadowMasking(0.5f, 0.5f, 1), 0.5f, Epsilon);
    EXPECT_NEAR(GGX::ShadowMasking(0.2f, 0.8f, 0), 1, Epsilon);
    EXPECT_NEAR(GGX::Visibility(0, 0.5f, 0.25f), 4, Epsilon);

    for (float Alpha : {0.0f, 0.4f, 1.0f})
    {
        SCOPED_TRACE(Alpha);
        EXPECT_NEAR(GGX::Visibility(1, 1, Alpha), 0.25f, Epsilon);
        EXPECT_NEAR(GGX::Visibility(0.3f, 0.8f, Alpha), GGX::Visibility(0.8f, 0.3f, Alpha), Epsilon);
        EXPECT_NEAR(GGX::Masking(0, Alpha), 0, Epsilon);
        // A light at the zenith introduces no additional shadowing.
        EXPECT_NEAR(GGX::ShadowMasking(1, 0.3f, Alpha), GGX::Masking(0.3f, Alpha), Epsilon);
    }
}

// Equal roughness along both tangent axes recovers isotropic GGX, including
// the narrow peak of a smooth surface and the finite limit at zero roughness.
TEST(PBRGGX, IsotropicLimit)
{
    constexpr float NearNormalZ = 0.99999f;
    const float3    N{0, 0, 1};
    const float3    NearNormal{std::sqrt(1.0f - NearNormalZ * NearNormalZ), 0, NearNormalZ};
    const float3    L{0.48f, 0.64f, 0.6f};
    const float3    V{-0.6f, 0, 0.8f};
    for (float Alpha : {0.0f, 0.001f, 0.004f, 0.01f, 0.02f, 0.04f, 0.25f, 0.5f, 1.0f})
    {
        SCOPED_TRACE(Alpha);
        for (const float3& H : {N, NearNormal, L})
        {
            SCOPED_TRACE(H.z);
            const float Isotropic = GGX::Distribution(H.z, Alpha);
            EXPECT_NEAR(GGX::DistributionAnisotropic(H, {Alpha, Alpha}), Isotropic, 2e-5f * Isotropic);
        }
        EXPECT_NEAR(GGX::VisibilityAnisotropic(L, V, {Alpha, Alpha}), GGX::Visibility(L.z, V.z, Alpha), Epsilon);
    }
}

// The rougher axis has a broader lobe and greater masking off normal.
TEST(PBRGGX, AnisotropicAxes)
{
    const float3 X{0.8f, 0, 0.6f};
    const float3 Y{0, 0.8f, 0.6f};
    const float3 N{0, 0, 1};
    const float2 Alpha{0.75f, 0.25f};
    const float2 Swapped{Alpha.y, Alpha.x};

    EXPECT_GT(GGX::DistributionAnisotropic(X, Alpha), GGX::DistributionAnisotropic(Y, Alpha));
    EXPECT_NEAR(GGX::DistributionAnisotropic(X, Alpha), GGX::DistributionAnisotropic(Y, Swapped), Epsilon);
    EXPECT_LT(GGX::VisibilityAnisotropic(X, N, Alpha), GGX::VisibilityAnisotropic(Y, N, Alpha));
    EXPECT_NEAR(GGX::VisibilityAnisotropic(X, N, Alpha), GGX::VisibilityAnisotropic(N, Y, Swapped), Epsilon);
}

// Both sampling methods must generate unit normals visible from the given view.
TEST(PBRGGX, VisibleNormals)
{
    using Sampler = decltype(&GGX::SampleVisibleNormal);
    for (Sampler Sample : {GGX::SampleVisibleNormal, GGX::SampleVisibleNormalSC})
    {
        SCOPED_TRACE(Sample == GGX::SampleVisibleNormal ? "Projected disk" : "Spherical cap");
        const float3    View{0.96f, 0, 0.28f};
        constexpr float Coordinates[]    = {0.125f, 0.375f, 0.625f, 0.875f};
        float           SumSquaredCosine = 0;
        int             SampleCount      = 0;
        for (float U : Coordinates)
        {
            for (float V : Coordinates)
            {
                const float3 H = Sample(View, {0.7f, 0.3f}, {U, V});
                EXPECT_NEAR(H.x * H.x + H.y * H.y + H.z * H.z, 1, Epsilon);
                EXPECT_GE(H.z, 0);
                EXPECT_GT(H.x * View.x + H.z * View.z, 0);

                // At normal incidence and unit roughness, cos^2(theta) is uniform.
                const float3 Isotropic = Sample({0, 0, 1}, {1, 1}, {U, V});
                SumSquaredCosine += Isotropic.z * Isotropic.z;
                ++SampleCount;
            }
        }
        EXPECT_NEAR(SumSquaredCosine / static_cast<float>(SampleCount), 0.5f, Epsilon);
    }
}

// Stretching the view (2, 2, 1) by (0.75, 0.25, 1) gives the direction (3, 1, 2).
// Each sampled slope then scales by its own axis roughness.
TEST(PBRGGX, AnisotropicVisibleNormals)
{
    const float3 View{2.0f / 3, 2.0f / 3, 1.0f / 3};
    const float  Length = std::sqrt(14.0f);
    const float3 StretchedView{3 / Length, 1 / Length, 2 / Length};
    const float2 Alpha{0.75f, 0.25f};
    const float2 UV{0.125f, 0.375f};
    using Sampler = decltype(&GGX::SampleVisibleNormal);
    for (Sampler Sample : {GGX::SampleVisibleNormal, GGX::SampleVisibleNormalSC})
    {
        SCOPED_TRACE(Sample == GGX::SampleVisibleNormal ? "Projected disk" : "Spherical cap");
        const float3 Isotropic   = Sample(StretchedView, {1, 1}, UV);
        const float3 Anisotropic = Sample(View, Alpha, UV);
        EXPECT_NEAR(Anisotropic.x / Anisotropic.z, Alpha.x * Isotropic.x / Isotropic.z, Epsilon);
        EXPECT_NEAR(Anisotropic.y / Anisotropic.z, Alpha.y * Isotropic.y / Isotropic.z, Epsilon);
    }
}

// Reflected directions are uniform at normal incidence and unit roughness.
// At intermediate roughness the density depends on the half-vector.
TEST(PBRGGX, DirectionPDF)
{
    const float3 N{0, 0, 1};
    const float3 Above{0.8f, 0, 0.6f};
    const float3 Below{0.8f, 0, -0.6f};

    EXPECT_NEAR(GGX::DirectionPDF(N, N, 1), 1 / (4 * PI_F), Epsilon);
    EXPECT_NEAR(GGX::DirectionPDF(N, Above, 1), 1 / (4 * PI_F), Epsilon);
    EXPECT_NEAR(GGX::DirectionPDF(Above, N, 1), 1 / (3.2f * PI_F), Epsilon);
    // With V = N and NdotL = 0.6, NdotH squared is 0.8 and the PDF is D(H) / 4.
    EXPECT_NEAR(GGX::DirectionPDF(N, Above, 0.5f), 25 / (64 * PI_F), Epsilon);
    EXPECT_EQ(GGX::DirectionPDF(N, Below, 1), 0);
    EXPECT_EQ(GGX::DirectionPDF(Below, N, 1), 0);
}

} // namespace
