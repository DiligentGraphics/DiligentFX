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

namespace TAA
{
#include <TAA.inc>
}

namespace TAABalanced
{
#include <TAABalanced.inc>
}

namespace TAAPerformance
{
#include <TAAPerformance.inc>
}

TEST(TAA, ClipHistoryAlongColorSegment)
{
    // Red enters the box at 1/3 of the segment and green at 2/3. Blue is constant.
    ExpectNear(TAA::ClipHistory({1, 0.125f, 0.5f}, {0.25f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}, {0.25f, 0.125f, 0}),
               {0.5f, 0.375f, 0.5f});

    // With signed chroma, luminance reaches its upper bound last, at 3/4 of the segment.
    ExpectNear(TAA::ClipHistory({0.75f, -0.25f, 0}, {0.25f, 0.25f, 0.25f}, {0.25f, 0, 0}, {0.125f, 0.125f, 0.25f}),
               {0.375f, 0.125f, 0.1875f});
}

TEST(TAA, PreserveValidHistory)
{
    // History at 0.5 maps to 1/3 before blending with black at 15/16 history weight.
    const float Expected = 5.f / 11.f;
    ExpectNear(TAA::Resolve({0, 0, 0}, {1, 1, 1}, {0.5f, 0.5f, 0.5f}), {Expected, Expected, Expected});
}

TEST(TAA, RejectStaleColor)
{
    // Green and blue have zero variance. History reaches both bounds only at the black center.
    ExpectNear(TAA::Resolve({0, 0, 0}, {0.125f, 0, 0}, {0.25f, 0.5f, 0.75f}), {0, 0, 0});
}

TEST(TAA, PreserveIsolatedHighlight)
{
    // A single bright texel can lie outside the neighborhood variance bounds.
    const float3 Highlight{4, 2, 1};
    ExpectNear(TAA::Resolve(Highlight, {0, 0, 0}, Highlight), Highlight, 1e-5f);
    ExpectNear(TAA::Resolve(Highlight, {0, 0, 0}, {4, 2, 9}), Highlight, 1e-5f);
}

TEST(TAA, ColorClippingNeighborhood)
{
    // A single white texel lets gray history survive at adjacent black pixels.
    // Only the full neighborhood also sees that texel from the corners.
    const float3 White{1, 1, 1};
    const float3 Black{0, 0, 0};
    const float3 History{0.5f, 0.5f, 0.5f};
    for (float Y : {0.5f, 1.5f, 2.5f})
    {
        for (float X : {0.5f, 1.5f, 2.5f})
        {
            if (X == 1.5f && Y == 1.5f)
                continue;
            SCOPED_TRACE(::testing::Message() << "Position (" << X << ", " << Y << ")");
            const float Cross = (X == 1.5f || Y == 1.5f) ? 5.f / 11.f : 0.f;
            EXPECT_NEAR(TAA::ResolveAt({X, Y}, White, Black, History).x, 5.f / 11.f, 1e-6f);
            EXPECT_NEAR(TAABalanced::ResolveAt({X, Y}, White, Black, History).x, Cross, 1e-6f);
            EXPECT_NEAR(TAAPerformance::ResolveAt({X, Y}, White, Black, History).x, Cross, 1e-6f);
        }
    }
}

TEST(TAA, ReprojectedDepthNeighborhood)
{
    // At depth 0.5, a 10% difference passes the exponential threshold, but 12% fails.
    // Only the image center matches. Move the footprint so each tap is the sole match in turn.
    const auto Check = [](auto DepthMatch) {
        for (float Y : {0.5f, 1.5f, 2.5f})
        {
            for (float X : {0.5f, 1.5f, 2.5f})
                EXPECT_EQ(DepthMatch({X, Y}, 0.45f, 0.44f), 1.f) << "Position (" << X << ", " << Y << ")";
        }
        EXPECT_EQ(DepthMatch({1.5f, 1.5f}, 0.44f, 0.45f), 1.f);
        EXPECT_EQ(DepthMatch({1.5f, 1.5f}, 0.44f, 0.44f), 0.f);
    };
    Check(TAA::DepthMatch);
    Check(TAABalanced::DepthMatch);
    Check(TAAPerformance::DepthMatch);
}

TEST(TAA, NearPlaneChange)
{
    for (bool Reversed : {false, true})
    {
        SCOPED_TRACE(Reversed);
        const auto Projection = [Reversed](float NearZ) {
            return ToShaderMatrix(Diligent::float4x4::Projection(Diligent::PI_F / 2, 1, Reversed ? 1000.f : NearZ, Reversed ? NearZ : 1000.f, false));
        };
        const auto CurrProj = Projection(0.12f);
        const auto PrevProj = Projection(0.10f);

        // Using the current projection to decode the reprojected 5 m surface places it near 6 m.
        EXPECT_EQ(TAA::ReprojectedDepthMatch(CurrProj, PrevProj, 5.f, 5.f), 1.f);
        EXPECT_EQ(TAA::ReprojectedDepthMatch(CurrProj, PrevProj, 5.f, 6.f), 0.f);
    }
}

TEST(TAA, ReprojectedHistoryFilter)
{
    // At a half-pixel offset, a white texel has weight 9/16 with Catmull-Rom and 1/2 with bilinear filtering.
    EXPECT_FLOAT_EQ(TAA::SampleHistory({1.5f, 1.5f}), 1.f);
    EXPECT_FLOAT_EQ(TAA::SampleHistory({0.5f, 1.5f}), 0.f);
    for (float2 Position : {float2{1.f, 1.5f}, float2{1.5f, 2.f}})
    {
        EXPECT_NEAR(TAA::SampleHistory(Position), 9.f / 16.f, 1e-6f);
        EXPECT_NEAR(TAABalanced::SampleHistory(Position), 9.f / 16.f, 1e-6f);
        EXPECT_NEAR(TAAPerformance::SampleHistory(Position), 0.5f, 1e-6f);
    }
}

TEST(TAA, FastMotionRejection)
{
    const float4 Current = TAA::ResolveFastMotion(false);
    ExpectNear({Current.x, Current.y, Current.z}, {4, 2, 1}, 1e-5f);
    EXPECT_FLOAT_EQ(Current.w, 0.25f);

    // With rejection disabled, black history still contributes half the color in SDR.
    const float4 Blended = TAA::ResolveFastMotion(true);
    ExpectNear({Blended.x, Blended.y, Blended.z}, {2.f / 3.f, 0.5f, 1.f / 3.f});
    EXPECT_FLOAT_EQ(Blended.w, 0.25f);
}

} // namespace
