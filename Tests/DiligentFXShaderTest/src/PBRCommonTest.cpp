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

namespace Common
{
#include <PBRCommon.inc>
}

constexpr float Epsilon = 1e-6f;

// Saturate the final dot product, including for non-unit vectors.
TEST(PBRCommon, SaturatedDotProduct)
{
    EXPECT_FLOAT_EQ(Common::DotSat({1, 0, 0}, {-1, 0, 0}), 0);
    EXPECT_FLOAT_EQ(Common::DotSat({1, 1, 0}, {1, -1, 0}), 0);
    EXPECT_FLOAT_EQ(Common::DotSat({1, 1, 1}, {1, -1, 0.25f}), 0.25f);
    EXPECT_FLOAT_EQ(Common::DotSat({0, 2, 0}, {0, 3, 0}), 1);
}

// The fifth power preserves sign and acts independently on each channel.
TEST(PBRCommon, FifthPower)
{
    EXPECT_FLOAT_EQ(Common::Pow5Scalar(0), 0);
    EXPECT_FLOAT_EQ(Common::Pow5Scalar(1), 1);
    EXPECT_FLOAT_EQ(Common::Pow5Scalar(-2), -32);
    EXPECT_FLOAT_EQ(Common::Pow5Scalar(0.5f), 0.03125f);
    ExpectNear(Common::Pow5RGB({-2, 0, 0.5f}), {-32, 0, 0.03125f});
}

// The cosine-weighted hemisphere integral of a constant BRDF is pi times its value.
TEST(PBRCommon, LambertianNormalization)
{
    constexpr float InvPi = 0.31830988618f;
    ExpectNear(Common::Lambertian({0, 0.5f, 1}), {0, 0.5f * InvPi, InvPi});
}

// Check both endpoints, out-of-range cosines and the Schlick weight of 1/32 at 60 degrees.
TEST(PBRCommon, SchlickReflection)
{
    EXPECT_NEAR(Common::SchlickScalar(1, 0.04f, 1), 0.04f, Epsilon);
    EXPECT_NEAR(Common::SchlickScalar(0, 0.04f, 1), 1, Epsilon);
    EXPECT_NEAR(Common::SchlickScalar(0.5f, 0.04f, 1), 0.07f, Epsilon);
    EXPECT_NEAR(Common::SchlickScalar(1.1f, 0.2f, 0.8f), 0.2f, Epsilon);
    EXPECT_NEAR(Common::SchlickScalar(-0.1f, 0.2f, 0.8f), 0.8f, Epsilon);

    const float3 F0{0, 0.04f, 0.5f};
    const float3 F90{0.8f, 1, 0.5f};
    ExpectNear(Common::SchlickRGB(1, F0, F90), F0);
    ExpectNear(Common::SchlickRGB(0, F0, F90), F90);
    ExpectNear(Common::SchlickRGB(0.5f, F0, F90), {0.025f, 0.07f, 0.5f});
}

// Zero represents infinite IOR. For finite IOR >= 1, reflectance increases from zero.
TEST(PBRCommon, BaseDielectricF0)
{
    EXPECT_FLOAT_EQ(Common::BaseDielectricF0(0), 1);
    EXPECT_FLOAT_EQ(Common::BaseDielectricF0(1), 0);
    EXPECT_NEAR(Common::BaseDielectricF0(1.5f), 0.04f, Epsilon);
    EXPECT_NEAR(Common::BaseDielectricF0(2), 1.0f / 9.0f, Epsilon);

    float Previous = 0;
    for (float IOR : {1.01f, 1.33f, 1.5f, 2.0f, 2.42f, 10.0f, 1000.0f})
    {
        SCOPED_TRACE(IOR);
        const float F0 = Common::BaseDielectricF0(IOR);
        EXPECT_GT(F0, Previous);
        EXPECT_LT(F0, 1);
        Previous = F0;
    }
}

// The strongest channel determines the scalar loss, independently of its position.
TEST(PBRCommon, UnreflectedEnergy)
{
    EXPECT_FLOAT_EQ(Common::UnreflectedEnergy({0, 0, 0}, 1), 1);
    EXPECT_FLOAT_EQ(Common::UnreflectedEnergy({1, 1, 1}, 1), 0);
    EXPECT_FLOAT_EQ(Common::UnreflectedEnergy({1, 1, 1}, 0), 1);
    EXPECT_NEAR(Common::UnreflectedEnergy({0.8f, 0.2f, 0.1f}, 0.5f), 0.6f, Epsilon);
    EXPECT_NEAR(Common::UnreflectedEnergy({0.1f, 0.8f, 0.2f}, 0.5f), 0.6f, Epsilon);
    EXPECT_NEAR(Common::UnreflectedEnergy({0.2f, 0.1f, 0.8f}, 0.5f), 0.6f, Epsilon);
}

// Normalize light and view independently before bisecting their angle.
TEST(PBRCommon, AngularInfo)
{
    const Common::Angles A = Common::EvaluateAngles({24, 0, 7}, {0, 0, 3}, {0, 0, 2});
    ExpectNear(A.N, {0, 0, 1});
    ExpectNear(A.V, {0, 0, 1});
    ExpectNear(A.L, {0.96f, 0, 0.28f});
    ExpectNear(A.H, {0.6f, 0, 0.8f});
    EXPECT_NEAR(A.NdotL, 0.28f, Epsilon);
    EXPECT_NEAR(A.NdotV, 1, Epsilon);
    EXPECT_NEAR(A.NdotH, 0.8f, Epsilon);
    EXPECT_NEAR(A.LdotH, 0.8f, Epsilon);
    EXPECT_NEAR(A.VdotH, 0.8f, Epsilon);

    const Common::Angles Swapped = Common::EvaluateAngles(A.V, A.N, A.L);
    ExpectNear(Swapped.H, A.H);
    EXPECT_NEAR(Swapped.NdotL, A.NdotV, Epsilon);
    EXPECT_NEAR(Swapped.NdotV, A.NdotL, Epsilon);
}

// Back-facing vectors keep their orientation while their normal cosines clamp to zero.
TEST(PBRCommon, BackFacingAngles)
{
    const Common::Angles A = Common::EvaluateAngles({0, -3, -4}, {0, 0, 1}, {0, 3, -4});
    ExpectNear(A.H, {0, 0, -1});
    EXPECT_FLOAT_EQ(A.NdotL, 0);
    EXPECT_FLOAT_EQ(A.NdotV, 0);
    EXPECT_FLOAT_EQ(A.NdotH, 0);
    EXPECT_NEAR(A.LdotH, 0.8f, Epsilon);
    EXPECT_NEAR(A.VdotH, 0.8f, Epsilon);
}

} // namespace
