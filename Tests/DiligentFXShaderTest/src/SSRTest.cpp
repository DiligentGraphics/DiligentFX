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

#include <algorithm>
#include <cmath>

#include "BasicMath.hpp"
#include "ShaderTest.hpp"

namespace Diligent::HLSL
{
#include "../../../Shaders/Common/public/ShaderDefinitions.fxh"
#include "../../../Shaders/PostProcess/ScreenSpaceReflection/public/ScreenSpaceReflectionStructures.fxh"
} // namespace Diligent::HLSL

namespace
{

using namespace ShaderTest;

namespace SSR
{
#include <SSRIntersection.inc>
}

namespace SSRReversedDepth
{
#include <SSRIntersectionReversedDepth.inc>
}

namespace SSRReprojection
{
#include <SSRReprojection.inc>
}

namespace SSRReprojectionReversedDepth
{
#include <SSRReprojectionReversedDepth.inc>
}

namespace SSRHalfResolution
{
#include <SSRHalfResolution.inc>
}

TEST(SSRHalfResolution, ReceiverDepth)
{
    // On a continuous slope, use the depth at the cell center with the original precision.
    EXPECT_NEAR(SSRHalfResolution::ResolveReceiverDepth({0.5f, 0.501f, 0.502f, 0.503f}), 0.5015f, 1e-6f);
    // At a depth discontinuity, select a real surface instead of creating an intermediate one.
    EXPECT_NEAR(SSRHalfResolution::ResolveReceiverDepth({0.5f, 0.75f, 0.5f, 0.75f}), 0.5f, 1e-6f);
}

TEST(SSRHalfResolution, FrontFacingReceiver)
{
    using SSRHalfResolution::ReflectorConfidence;
    for (int Receiver = 0; Receiver < 4; ++Receiver)
    {
        EXPECT_EQ(ReflectorConfidence(Receiver, 0.f), 1);
        // All taps of the wider reconstruction kernel see the same hit.
        EXPECT_NEAR(ReflectorConfidence(Receiver, 0.2f), 1.f, 1e-6f);
    }
    EXPECT_EQ(ReflectorConfidence(-1, 0.f), 0);
    EXPECT_EQ(ReflectorConfidence(0, 0.5f), 0); // All pixels exceed the roughness threshold.
}

TEST(SSRHalfResolution, PerspectiveReceiver)
{
    EXPECT_EQ(SSRHalfResolution::PerspectiveReceiver(0.f), 1.5f);
    EXPECT_EQ(SSRHalfResolution::PerspectiveReceiver(0.6f), -1.f);
    EXPECT_EQ(SSRHalfResolution::PerspectiveReceiver(-0.6f), 0.5f);
}

TEST(SSRHalfResolution, GrazingReceiver)
{
    EXPECT_GE(SSRHalfResolution::GrazingReceiverVariance(0.02f), 0);
    // The averaged normal faces the camera until its octahedral coordinates round to (0.5, 0.5).
    EXPECT_GE(SSRHalfResolution::GrazingReceiverVariance(-0.0005f), 0);
}

TEST(SSRHalfResolution, GrazingCorner)
{
    for (int FirstUsable = 0; FirstUsable < 4; ++FirstUsable)
    {
        SCOPED_TRACE(FirstUsable);
        EXPECT_GE(SSRHalfResolution::GrazingCornerVariance(FirstUsable), 0);
    }
    EXPECT_LT(SSRHalfResolution::GrazingCornerVariance(4), 0);
}

TEST(SSRHalfResolution, BackFacingHistory)
{
    // The two diagonal normals remain front-facing in both cases.
    for (float2 Position : {float2{1.5f, 0.5f}, float2{0.5f, 1.5f}})
    {
        EXPECT_TRUE(SSRHalfResolution::HasReceiverHistory(Position, Position, 0.25f, -1, 0, 0));
        EXPECT_FALSE(SSRHalfResolution::HasReceiverHistory(Position, Position, 0.25f, 1, 0, 0));
    }
}

TEST(SSRHalfResolution, DepthDiscontinuityHistory)
{
    // The newly visible surface is at 0.25. The previous receiver at the top left
    // cannot supply history across a depth step, even if the diagonal is flat.
    for (float2 Position : {float2{1.5f, 0.5f}, float2{0.5f, 1.5f}, float2{1.5f, 1.5f}})
    {
        EXPECT_TRUE(SSRHalfResolution::HasReceiverHistory(Position, Position, 0.251f, -1, 0, 0));
        EXPECT_FALSE(SSRHalfResolution::HasReceiverHistory(Position, Position, 0.125f, -1, 0, 0));
        EXPECT_FALSE(SSRHalfResolution::HasReceiverHistory(Position, Position, 0.255f, -1, 0, 0));
        EXPECT_FALSE(SSRHalfResolution::HasReceiverHistory(Position, Position, 0.5f, -1, 0, 0));
    }
}

TEST(SSRHalfResolution, SlopedReceiverHistory)
{
    EXPECT_TRUE(SSRHalfResolution::HasSlopedReceiverHistory(0.255f));
    EXPECT_FALSE(SSRHalfResolution::HasSlopedReceiverHistory(0.5f));
}

TEST(SSRHalfResolution, NeighboringHistory)
{
    // Motion puts the previous pixel between history samples. Only its own cell
    // can establish coverage, even when every neighboring cell is reflective.
    const auto Check = [](float2 Current, float2 Previous) {
        EXPECT_TRUE(SSRHalfResolution::HasReceiverHistory(Current, Previous, 0.25f, -1, 0, 0));
        EXPECT_FALSE(SSRHalfResolution::HasReceiverHistory(Current, Previous, 0.25f, -1, 1, 0));
        EXPECT_FALSE(SSRHalfResolution::HasReceiverHistory(Current, Previous, 0.25f, -1, 0, -1));
    };
    Check({0.5f, 0.5f}, {1.5f, 0.5f});
    Check({3.5f, 0.5f}, {2.5f, 0.5f});
    Check({0.5f, 3.5f}, {1.5f, 2.5f});
    Check({3.5f, 3.5f}, {2.5f, 2.5f});
}

TEST(SSRHalfResolution, ThinReflector)
{
    using SSRHalfResolution::ReprojectThinReflector;
    for (int Receiver = 0; Receiver < 4; ++Receiver)
    {
        SCOPED_TRACE(Receiver);
        const float2 Stationary = ReprojectThinReflector(Receiver, Receiver, 0.25f, {}, 0);
        EXPECT_NEAR(Stationary.x, 0.5f, 1e-6f); // Plane depth plus hit distance.
        EXPECT_NEAR(Stationary.y, 0.25f, 1e-6f);
        EXPECT_EQ(ReprojectThinReflector(Receiver, Receiver, 0.75f, {}, 0).y, 0);

        // Changing the reflective pixel without moving the surface must reject history.
        for (int Prev = 0; Prev < 4; ++Prev)
        {
            if (Prev != Receiver)
                EXPECT_EQ(ReprojectThinReflector(Receiver, Prev, 0.25f, {}, 0).y, 0);
        }

        // One pixel of motion reaches the adjacent receiver. Two reach the next cell.
        const float DX = (Receiver & 1) ? -1.f : 1.f;
        const float DY = (Receiver & 2) ? -1.f : 1.f;
        EXPECT_NEAR(ReprojectThinReflector(Receiver, Receiver ^ 1, 0.25f, {DX, 0}, 0).y, 0.25f, 1e-6f);
        EXPECT_NEAR(ReprojectThinReflector(Receiver, Receiver ^ 2, 0.25f, {0, DY}, 0).y, 0.25f, 1e-6f);
        EXPECT_EQ(ReprojectThinReflector(Receiver, Receiver, 0.25f, {DX, 0}, 0).y, 0);
        EXPECT_NEAR(ReprojectThinReflector(Receiver, Receiver, 0.25f, {2, 0}, 0).y, 1, 1e-6f);

        // A continuous previous surface supports bilinear interpolation between cells.
        EXPECT_NEAR(ReprojectThinReflector(Receiver, -1, 0.25f, {1, 0}, 0).y, 0.625f, 1e-6f);
    }
}

TEST(SSRHalfResolution, ViewportEdges)
{
    using SSRHalfResolution::ReprojectThinReflector;
    // The rightmost pixel is valid even though its mapped history coordinate is 2.0.
    EXPECT_EQ(ReprojectThinReflector(0, 1, 0.25f, {1, 0}, 1).y, 1);
    EXPECT_EQ(ReprojectThinReflector(0, 1, 0.25f, {2, 0}, 1).y, 0);
    EXPECT_EQ(ReprojectThinReflector(1, 0, 0.25f, {-1, 0}, 0).y, 0.25f);
    EXPECT_EQ(ReprojectThinReflector(1, 0, 0.25f, {-2, 0}, 0).y, 0);
}

TEST(SSRHalfResolution, OrthographicDepthPrecision)
{
    const auto Check = [](float Z, float Near, float Far) {
        SCOPED_TRACE(Z);
        const float2 Result = SSRHalfResolution::OrthographicGuide(Z, Near, Far);
        EXPECT_EQ(Result.x, 1); // Upsampling
        EXPECT_EQ(Result.y, 1); // Reprojection
    };
    for (float Z : {0.25f, 0.248f, 1.f, 100000.f})
        Check(Z, 0.1f, 1.e6f);
    for (float Z : {-0.1f, 0.f, 0.1f})
        Check(Z, -1000.f, 1000.f);
}

TEST(SSRHalfResolution, BilinearUpsampling)
{
    // Check all four pixel positions between the hits. The miss reduces confidence
    // while the three hits determine the reflected color.
    const auto Check = [](float2 Position, float3 Color, float Confidence) {
        const float4 Result = SSRHalfResolution::UpsampleReflectionTile(Position);
        ExpectNear({Result.x, Result.y, Result.z}, Color);
        EXPECT_NEAR(Result.w, Confidence, 1e-6f);
    };
    Check({1.5f, 1.5f}, {9.f / 15, 3.f / 15, 3.f / 15}, 15.f / 16);
    Check({2.5f, 1.5f}, {3.f / 13, 9.f / 13, 1.f / 13}, 13.f / 16);
    Check({1.5f, 2.5f}, {3.f / 13, 1.f / 13, 9.f / 13}, 13.f / 16);
    Check({2.5f, 2.5f}, {1.f / 7, 3.f / 7, 3.f / 7}, 7.f / 16);
}

TEST(SSRHalfResolution, EdgeAwareUpsampling)
{
    const float3 Normal = {0, 0, -1};
    // The last pixel has 1/4 red and 3/4 green coverage. Red has half the confidence.
    const float4 Mixed = SSRHalfResolution::UpsampleReflection(0.25f, Normal, 0, 0);
    ExpectNear({Mixed.x, Mixed.y, Mixed.z}, {1.f / 7, 6.f / 7, 0});
    EXPECT_NEAR(Mixed.w, 0.875f, 1e-6f);

    // Reject the red tap across a depth, normal or roughness edge, or if it was masked.
    const auto CheckGreen = [](float4 Result) {
        ExpectNear({Result.x, Result.y, Result.z}, {0, 1, 0});
        EXPECT_NEAR(Result.w, 1, 1e-6f);
    };
    CheckGreen(SSRHalfResolution::UpsampleReflection(0.75f, Normal, 0, 0));
    CheckGreen(SSRHalfResolution::UpsampleReflection(0.25f, {0.6f, 0, -0.8f}, 0, 0));
    CheckGreen(SSRHalfResolution::UpsampleReflection(0.25f, Normal, 0.2f, 0));
    CheckGreen(SSRHalfResolution::UpsampleReflection(0.25f, Normal, 0, -1));
}

TEST(SSRReconstruction, PartialReflection)
{
    const float3 Color = {4, 2, 1};
    const float4 Hit   = SSR::TraceReflectionHit(Color);
    ASSERT_GT(Hit.w, 0);
    ASSERT_LT(Hit.w, 1);

    // A long miss lowers confidence without dimming the hit or shifting its virtual depth.
    float        Distance = 0;
    const float4 Resolved = SSRReprojection::ReconstructReflection(Hit, {}, {0.125f, 0.75f}, {0, 0, -1}, &Distance);
    EXPECT_NEAR(Distance, 0.125f, 1e-6f);
    const float4 History = SSRReprojection::AccumulateReflection({}, Resolved, {}, 0);
    const float4 Result  = SSRReprojection::CleanupReflection(History, {}, 0, 1);
    EXPECT_GT(Result.w, 0);
    EXPECT_LT(Result.w, Hit.w);
    ExpectNear({Result.x, Result.y, Result.z}, Color);

    // A miss in the next frame and the startup fade should only change alpha.
    const float4 Accumulated = SSRReprojection::AccumulateReflection(History, {}, Resolved, 0.75f);
    const float4 Faded       = SSRReprojection::CleanupReflection(Accumulated, {}, 0, 0.5f);
    EXPECT_NEAR(Faded.w, Result.w * 0.75f * 0.5f, 1e-6f);
    ExpectNear({Faded.x, Faded.y, Faded.z}, Color);

    // Bilateral filtering with a missing neighbor follows the same rule.
    const float4 Filtered = SSRReprojection::CleanupReflection(Accumulated, {}, 1, 0.5f);
    EXPECT_GT(Filtered.w, 0);
    EXPECT_LT(Filtered.w, Faded.w);
    ExpectNear({Filtered.x, Filtered.y, Filtered.z}, Color);
}

TEST(SSRReconstruction, BilateralCleanup)
{
    // On a 2x1 plane, negative offsets clamp to the left pixel and positive ones to the right.
    // The vertical Gaussian weights cancel during normalization.
    for (float Sigma : {0.9f, 1.f})
    {
        const float4 Result = SSRReprojection::CleanupReflectionWithSigma({1, 0, 0, 1}, {0, 1, 0, 1}, 1, 1, Sigma, 0.25f);
        float        Weight = std::exp(-0.5f / (Sigma * Sigma));
        if (Sigma == 1.f)
            Weight += std::exp(-2.f); // The 5x5 kernel also samples two pixels away.

        const float Right = Weight / (1 + 2 * Weight);
        ExpectNear({Result.x, Result.y, Result.z}, {1 - Right, Right, 0});
        EXPECT_NEAR(Result.w, 1, 1e-6f);

        // A silhouette inside the derivative quad must not expand the filter across the depth step.
        const float4 Edge = SSRReprojection::CleanupReflectionWithSigma({1, 0, 0, 1}, {0, 1, 0, 1}, 1, 1, Sigma, 0.3f);
        // The Gaussian tail can still contribute a small amount at the outer taps.
        ExpectNear({Edge.x, Edge.y, Edge.z}, {1, 0, 0}, 1e-3f);
    }
}

float4 GrayReflection(float Radiance, float Confidence)
{
    return {Radiance, Radiance, Radiance, Confidence};
}

TEST(SSRReconstruction, TemporalClipping)
{
    // Keep the same reflected radiance across two frames with changing confidence.
    const auto Check = [](float PrevConfidence, float4 Current, float4 Neighbor, float ExpectedConfidence) {
        float4 History = {PrevConfidence, PrevConfidence, PrevConfidence, PrevConfidence};
        for (int Frame = 0; Frame < 2; ++Frame)
        {
            History             = SSRReprojection::AccumulateReflection(History, Current, Neighbor, 1);
            const float4 Result = SSRReprojection::CleanupReflection(History, {}, 0, 1);
            EXPECT_NEAR(Result.w, ExpectedConfidence, 1e-6f);
            ExpectNear({Result.x, Result.y, Result.z}, {1, 1, 1});
        }
    };

    Check(0.25f, GrayReflection(1, 1), GrayReflection(0, 1), 1);
    Check(1, GrayReflection(1, 0.125f), GrayReflection(4, 0.125f), 0.125f);

    // Both taps have identical premultiplied RGB, but their radiance differs.
    Check(1.f / 1024, GrayReflection(4, 0.25f), GrayReflection(1, 1), 1.f / 1024);
}

TEST(SSRReconstruction, ConfidenceWeightedClipping)
{
    // Six black taps and three bright taps at 1/8 confidence give a 16:1 weight ratio.
    // The mean is 1 and the standard deviation is 4, so the upper bound is 1 + 2.5 * 4.
    const float4 History = SSRReprojection::AccumulateReflection(
        GrayReflection(16, 1), GrayReflection(0, 1), GrayReflection(17, 0.125f), 1);
    ExpectNear({History.x, History.y, History.z}, {11, 11, 11}, 1e-5f);
    EXPECT_EQ(History.w, 1);
}

TEST(SSRReconstruction, IsolatedReflection)
{
    // Clipping should preserve matching history even when all eight neighbors disagree.
    const float Stability = Diligent::HLSL::ScreenSpaceReflectionAttribs{}.TemporalRadianceStabilityFactor;
    const auto  Check     = [Stability](float4 Current, float4 Neighbor) {
        const float4 Expected = GrayReflection(Current.x * Current.w, Current.w);
        float4       History  = Expected;
        for (int Frame = 0; Frame < 64; ++Frame)
        {
            History = SSRReprojection::AccumulateIsolatedReflection(History, Current, Neighbor, Stability);
            ASSERT_FLOAT_EQ(History.x, Expected.x);
            ASSERT_FLOAT_EQ(History.w, Expected.w);
        }
    };

    const float4 White = GrayReflection(1, 1);
    const float4 Black = GrayReflection(0, 1);
    Check(Black, White);
    Check(White, Black);
    Check(GrayReflection(0, 0.25f), White);
    Check({}, White);
}

TEST(SSRReconstruction, EmptyHistory)
{
    // At full temporal stability, a neighbor's color can persist indefinitely.
    const auto Check = [](float4 Current, float4 Neighbor) {
        float4 History{};
        for (int Frame = 0; Frame < 64; ++Frame)
        {
            History = SSRReprojection::AccumulateReflection(History, Current, Neighbor, 1);
            ASSERT_FLOAT_EQ(History.w, Current.w);
            ASSERT_FLOAT_EQ(History.x, Current.x * Current.w);
        }
    };

    Check(GrayReflection(0, 1), GrayReflection(3, 1));
    Check(GrayReflection(3, 0.5f), GrayReflection(0, 0.5f));
}

TEST(SSRReconstruction, TemporalConvergence)
{
    // At a reflection edge, clipping alone can accept the old value indefinitely.
    const float Stability = Diligent::HLSL::ScreenSpaceReflectionAttribs{}.TemporalRadianceStabilityFactor;
    const auto  Check     = [Stability](float4 History, float4 Current, float4 Neighbor) {
        for (int Frame = 0; Frame < 64; ++Frame)
            History = SSRReprojection::AccumulateReflection(History, Current, Neighbor, Stability);

        EXPECT_NEAR(History.x, Current.x * Current.w, 0.02f);
        EXPECT_NEAR(History.w, Current.w, 0.02f);
    };

    const float4 White = GrayReflection(1, 1);
    const float4 Black = GrayReflection(0, 1);
    Check(White, Black, White);
    Check({}, White, {});
    Check(White, {}, White);
}

TEST(SSRReconstruction, ResetHistory)
{
    // Matching depths and a bright neighbor allow the old reflection to survive clipping.
    const float4 Previous = GrayReflection(1, 1);
    const float4 Current  = GrayReflection(0.5f, 0.25f);
    float        Variance = 0;
    const float4 Reused   = SSRReprojection::AccumulateReflectionWithVariance(Previous, Current, Previous, 1, false, 0, &Variance);
    EXPECT_FLOAT_EQ(Reused.x, 1.f);
    EXPECT_FLOAT_EQ(Reused.w, 1.f);
    EXPECT_FLOAT_EQ(Variance, 0.25f);

    const float4 Reset = SSRReprojection::AccumulateReflectionWithVariance(Previous, Current, Previous, 1, true, 0, &Variance);
    ExpectNear({Reset.x, Reset.y, Reset.z}, {0.125f, 0.125f, 0.125f});
    EXPECT_FLOAT_EQ(Reset.w, 0.25f);
    EXPECT_FLOAT_EQ(Variance, 1.f);
}

TEST(SSRReconstruction, ZeroConfidence)
{
    const float4 Hit   = {2, 1, 0.5f, 1};
    const float4 First = SSRReprojection::AccumulateReflection({}, Hit, Hit, 1);
    ExpectNear({First.x, First.y, First.z}, {2, 1, 0.5f});
    EXPECT_EQ(First.w, 1);

    const float4 Miss = SSRReprojection::AccumulateReflection(First, {}, {}, 1);
    ExpectNear({Miss.x, Miss.y, Miss.z}, {0, 0, 0});
    EXPECT_EQ(Miss.w, 0);

    // A zero-confidence sample must stay black in history, even beside bright hits.
    const float4 Empty = SSRReprojection::AccumulateReflection(Miss, GrayReflection(4, 0.25f), GrayReflection(1, 1), 1);
    ExpectNear({Empty.x, Empty.y, Empty.z}, {0, 0, 0});
    EXPECT_EQ(Empty.w, 0);
}

TEST(SSRReconstruction, HitDistance)
{
    // A dark hit still contributes. The white hit's share of the radiance gives
    // its fraction of the total hit weight, independent of the sample pattern.
    float        Distance = 0;
    const float4 Result   = SSRReprojection::ReconstructReflection({0, 0, 0, 0.25f}, {1, 1, 1, 1}, {0.125f, 0.5f}, {0, 0, -1}, &Distance);
    EXPECT_GT(Result.x, 0);
    EXPECT_LT(Result.x, 1);
    EXPECT_NEAR(Distance, 0.125f + Result.x * 0.375f, 1e-6f);
}

TEST(SSRReconstruction, NoHits)
{
    float        Distance = 0;
    const float4 Resolved = SSRReprojection::ReconstructReflection({}, {}, {0.125f, 0.75f}, {0, 0, -1}, &Distance);
    const float4 History  = SSRReprojection::AccumulateReflection({}, Resolved, {}, 0);
    const float4 Result   = SSRReprojection::CleanupReflection(History, {}, 0, 1);
    EXPECT_EQ(Distance, 0);
    EXPECT_EQ(Result.w, 0);
    ExpectNear({Result.x, Result.y, Result.z}, {0, 0, 0});
}

TEST(SSRReconstruction, ThinReflectors)
{
    for (bool HalfResolution : {false, true})
    {
        SCOPED_TRACE(HalfResolution);
        const auto Reconstruct = HalfResolution ? SSRHalfResolution::ReconstructThinReflector : SSRReprojection::ReconstructThinReflector;
        // Exercise every rotation of the Bayer kernel.
        for (uint32_t Frame = 0; Frame < 16; ++Frame)
        {
            SCOPED_TRACE(Frame);
            const auto Check = [&](bool Horizontal, bool Vertical) {
                SCOPED_TRACE(Horizontal ? "Horizontal strip" : Vertical ? "Vertical strip" : "Isolated hit");
                const float4 Result = Reconstruct(Frame, Horizontal, Vertical);
                EXPECT_FLOAT_EQ(Result.w, 1.f);
                ExpectNear({Result.x, Result.y, Result.z}, {1, 0.5f, 0.25f});
            };
            Check(false, false);
            Check(true, false);
            Check(false, true);
        }
    }
}

TEST(SSRReconstruction, ReceiverDepth)
{
    for (bool HalfResolution : {false, true})
    {
        SCOPED_TRACE(HalfResolution);
        const auto Reconstruct = HalfResolution ? SSRHalfResolution::ReconstructDepthStrip : SSRReprojection::ReconstructDepthStrip;
        for (bool Vertical : {false, true})
        {
            SCOPED_TRACE(Vertical);
            float TrimNeighborWeight = 0;
            for (uint32_t Frame = 0; Frame < 16; ++Frame)
            {
                SCOPED_TRACE(Frame);
                // A continuous slope should preserve all neighbors even when the shading normal stays flat.
                constexpr float Slope = -1.f / 64.f;
                const float4    Flat  = Reconstruct(Frame, Vertical, 0, {}, 0);
                const float4    Plane = Reconstruct(Frame, Vertical, Slope, {}, 0);
                EXPECT_GT(Flat.y, 0);
                EXPECT_GT(Flat.z, 0);
                ExpectNear({Plane.x, Plane.y, Plane.z}, {Flat.x, Flat.y, Flat.z});

                // The step cancels the slope three pixels away. That sample has the center depth
                // but belongs to the other surface. Only the green side should still contribute.
                constexpr float Step = -3 * Slope;
                const float4    Edge = Reconstruct(Frame, Vertical, Slope, {0, Step}, 0);
                EXPECT_GT(Edge.y, 0);
                EXPECT_EQ(Edge.z, 0);
                EXPECT_FLOAT_EQ(Edge.w, 1);

                // A thin reflector has a depth discontinuity on both sides.
                const float4 Strip = Reconstruct(Frame, Vertical, Slope, {Step, Step}, 0);
                ExpectNear({Strip.x, Strip.y, Strip.z}, {1, 0, 0});
                EXPECT_FLOAT_EQ(Strip.w, 1);

                // The surfaces on opposite sides of a three-pixel trim suggest a false slope.
                const float4 Trim = Reconstruct(Frame, Vertical, Slope, {-Step, Step}, 1);
                EXPECT_EQ(Trim.z, 0);
                EXPECT_FLOAT_EQ(Trim.w, 1);
                TrimNeighborWeight += Trim.y;
            }
            EXPECT_GT(TrimNeighborWeight, 0);
        }
    }
}

TEST(SSRReconstruction, SingleTexel)
{
    const float3 Normal   = {0, 0, -1};
    const float4 Hit      = {1, 0.5f, 0.25f, 0.25f};
    const float4 Neighbor = GrayReflection(32, 1);

    // At the default reconstruction radius these cover a mirror and a half-pixel footprint.
    for (float Roughness : {0.f, 0.025f})
    {
        const auto Check = [&](float4 Sample, float SignedDistance, float4 Expected, float ExpectedDistance) {
            float        Distance = 0;
            float        Variance = 0;
            const float4 Result   = SSRReprojection::ReconstructReflectionWithVariance(Sample, Neighbor, {SignedDistance, 0.5f}, Normal, Roughness, &Distance, &Variance);
            ExpectNear({Result.x, Result.y, Result.z}, {Expected.x, Expected.y, Expected.z});
            EXPECT_FLOAT_EQ(Result.w, Expected.w);
            EXPECT_FLOAT_EQ(Distance, ExpectedDistance);
            EXPECT_NEAR(Variance, 0, 1e-6f);
        };

        Check(Hit, 0.125f, {4, 2, 1, 0.25f}, 0.125f);

        // Neither a miss nor a ray below the surface can borrow the neighboring reflection.
        Check({}, 0.125f, {}, 0);
        Check(Hit, -0.125f, {}, 0);
    }
}

TEST(SSRReconstruction, NonFacingNormals)
{
    // Both the previous frame and a neighboring pixel have a bright reflection.
    const float4 Hit       = GrayReflection(1, 1);
    const float  Stability = Diligent::HLSL::ScreenSpaceReflectionAttribs{}.TemporalRadianceStabilityFactor;
    for (float NormalZ : {0.f, 0.1f})
    {
        float        Distance = 0;
        float        Variance = 0;
        const float4 Resolved = SSRReprojection::ReconstructReflectionWithVariance({}, Hit, {0, 0.5f}, {1, 0, NormalZ}, 0.2f, &Distance, &Variance);
        EXPECT_EQ(Distance, 0);
        EXPECT_EQ(Resolved.w, 0);
        ExpectNear({Resolved.x, Resolved.y, Resolved.z}, {0, 0, 0});

        for (bool Reset : {false, true})
        {
            float        HistoryVariance = 0;
            const float4 History         = SSRReprojection::AccumulateReflectionWithVariance(Hit, Resolved, Hit, Stability, Reset, Variance, &HistoryVariance);
            EXPECT_LT(HistoryVariance, 0);
            EXPECT_EQ(History.w, 0);
            const float4 Result = SSRReprojection::CleanupReflection(History, Hit, HistoryVariance, 1);
            EXPECT_EQ(Result.w, 0);
            ExpectNear({Result.x, Result.y, Result.z}, {0, 0, 0});
        }
    }
}

TEST(SSRReconstruction, BelowSurfaceRays)
{
    const float3 Normal   = {0, 0, -1};
    const float4 Bright   = GrayReflection(1024, 1);
    float        Distance = 0;
    float        Variance = 0;

    // Even a tiny nonzero weight would normalize to full confidence here.
    const float4 Empty = SSRReprojection::ReconstructReflectionWithVariance(Bright, Bright, {-0.25f, -0.5f}, Normal, 0.2f, &Distance, &Variance);
    EXPECT_EQ(Empty.w, 0);
    ExpectNear({Empty.x, Empty.y, Empty.z}, {0, 0, 0});
    EXPECT_EQ(Distance, 0);
    EXPECT_EQ(Variance, 0);

    // The first tap is invalid. Only the valid hit should contribute to the running variance and depth.
    const float4 Hit   = GrayReflection(1, 0.5f);
    const float4 Mixed = SSRReprojection::ReconstructReflectionWithVariance(Bright, Hit, {-0.25f, 0.5f}, Normal, 0.2f, &Distance, &Variance);
    EXPECT_FLOAT_EQ(Mixed.w, 0.5f);
    ExpectNear({Mixed.x, Mixed.y, Mixed.z}, {2, 2, 2});
    EXPECT_FLOAT_EQ(Distance, 0.5f);
    EXPECT_EQ(Variance, 0);
}

TEST(SSRReprojection, Disocclusion)
{
    const float2 Center = {0.5f, 0.5f};
    const auto   Check  = [&](float Depth, float PrevDepth, float ExpectedRadiance, float ExpectedVariance) {
        const float2 Result = SSRReprojection::ReprojectHistory(Center, Center, Depth, {PrevDepth, PrevDepth, PrevDepth, PrevDepth});
        EXPECT_NEAR(Result.x, ExpectedRadiance, 1e-6f);
        EXPECT_NEAR(Result.y, ExpectedVariance, 1e-6f);
    };

    // Both depths are in the previous projection, even after the camera's depth range changes.
    Check(0.25f, 0.25f, 0.125f, 0.75f);
    Check(0.25f, 0.27f, 0.125f, 0.75f);
    Check(0.25f, 0.30f, 0, 1);
    Check(0.25f, 0.75f, 0, 1);
    Check(0.75f, 0.25f, 0, 1);
    Check(0.99f, 1.f, 0, 1);
    Check(1.f, 0.99f, 0, 1);
    Check(0.f, 0.f, 0, 1);
}

TEST(SSRReprojection, BilinearDepthRejection)
{
    // The four taps have weights 15, 5, 9 and 3 out of 32. Use the same
    // surviving taps for both radiance and variance.
    const float2 Pos   = {0.75f, 0.875f};
    const auto   Check = [&](float4 Depth, float ExpectedRadiance, float ExpectedVariance) {
        const float2 Result = SSRReprojection::ReprojectHistory(Pos, Pos, 0.25f, Depth);
        EXPECT_NEAR(Result.x, ExpectedRadiance, 1e-6f);
        EXPECT_NEAR(Result.y, ExpectedVariance, 1e-6f);
    };
    Check({0.25f, 0.25f, 0.25f, 0.25f}, 0.375f, 0.5f);
    Check({0.25f, 0.75f, 0.75f, 0.25f}, 0.25f, 0.625f);
    Check({0.75f, 0.25f, 0.75f, 0.75f}, 0.375f, 0.5f);
}

TEST(SSRReprojection, MaskedHistory)
{
    // A material can stop reflecting without any change in depth.
    const float4 Depth = {0.25f, 0.25f, 0.25f, 0.25f};
    const auto   Check = [&](float2 Incident, float2 Reflection, float4 Variance, float Radiance, float ExpectedVariance) {
        const float2 Result = SSRReprojection::ReprojectHistoryWithVariance(Incident, Reflection, 0.25f, Depth, Variance);
        EXPECT_NEAR(Result.x, Radiance, 1e-6f);
        EXPECT_NEAR(Result.y, ExpectedVariance, 1e-6f);
    };

    const float2 Pos = {0.75f, 0.875f};
    Check(Pos, Pos, {-1, -1, -1, -1}, 0, 1);
    Check(Pos, Pos, {0.75f, 0.5f, -1, -1}, 0.1875f, 0.6875f);
    // The two surviving corners have a 5:1 weight ratio. Zero variance is valid.
    Check(Pos, Pos, {0.75f, -1, -1, 0}, 0.25f, 0.625f);
    // The masked virtual hit would otherwise win the luminance comparison.
    Check({0.5f, 0.5f}, {1.5f, 0.5f}, {0.75f, -1, 0.25f, 0}, 0.125f, 0.75f);
}

TEST(SSRReprojection, SelectValidHistory)
{
    const float2 Left    = {0.5f, 0.5f};
    const float2 Right   = {1.5f, 0.5f};
    const float2 Outside = {2.f, 0.5f};
    const float4 Depth   = {0.25f, 0.25f, 0.25f, 0.25f};
    const float4 Edge    = {0.25f, 0.75f, 0.25f, 0.75f};

    // The right tap is closer to the neighborhood mean but must also pass depth and bounds checks.
    EXPECT_NEAR(SSRReprojection::ReprojectHistory(Left, Right, 0.25f, Depth).x, 0.375f, 1e-6f);
    EXPECT_NEAR(SSRReprojection::ReprojectHistory(Left, Right, 0.25f, Edge).x, 0.125f, 1e-6f);
    EXPECT_NEAR(SSRReprojection::ReprojectHistory(Right, Left, 0.25f, Edge).x, 0.125f, 1e-6f);
    EXPECT_NEAR(SSRReprojection::ReprojectHistory(Left, Outside, 0.25f, Depth).x, 0.125f, 1e-6f);
    EXPECT_NEAR(SSRReprojection::ReprojectHistory(Outside, Left, 0.25f, Depth).x, 0.125f, 1e-6f);
    EXPECT_NEAR(SSRReprojection::ReprojectHistory(Outside, Outside, 0.25f, Depth).x, 0.f, 1e-6f);
}

TEST(SSRReprojection, NegligibleHistoryWeight)
{
    // Only the top row matches. Moving the virtual hit one ULP toward it must
    // not let the top-right texel override a fully supported incident sample.
    const float4 Depth = {0.25f, 0.25f, 0.75f, 0.75f};
    for (float Y : {1.5f, std::nextafter(1.5f, 0.f)})
    {
        const float2 Result = SSRReprojection::ReprojectHistory({0.5f, 0.5f}, {1.5f, Y}, 0.25f, Depth);
        EXPECT_NEAR(Result.x, 0.125f, 1e-6f);
        EXPECT_NEAR(Result.y, 0.75f, 1e-6f);
    }

    // When both footprints barely overlap the top row, use the current frame.
    const float2 Reset = SSRReprojection::ReprojectHistory({0.5f, 1.499f}, {1.5f, 1.499f}, 0.25f, Depth);
    EXPECT_FLOAT_EQ(Reset.x, 0.f);
    EXPECT_FLOAT_EQ(Reset.y, 1.f);
}

auto GetReprojectionShader(bool Reversed)
{
    return Reversed ? SSRReprojectionReversedDepth::ReprojectReflection : SSRReprojection::ReprojectReflection;
}

TEST(SSRReprojection, BehindPreviousCamera)
{
    // Dividing by a negative clip W would put the virtual hit back on screen.
    const auto   Proj     = Diligent::float4x4::Projection(Diligent::PI_F / 2, 2, 1, 9, false);
    const auto   PrevView = Diligent::float4x4::RotationY(Diligent::PI_F);
    const float3 Result   = SSRReprojection::ReprojectReflection(
        {960, 540}, 0.75f, 0.5f, ToShaderMatrix(Proj), ToShaderMatrix(Proj.Inverse()), ToShaderMatrix(PrevView * Proj), false);
    EXPECT_TRUE(Result.x < 0 || Result.x >= 1920 || Result.y < 0 || Result.y >= 1080);
}

// A 2-degree camera rotation makes an incorrect virtual depth visible as a horizontal pixel shift.
TEST(SSRReprojection, OrthographicCameraRotation)
{
    const float              Angle    = 2 * Diligent::PI_F / 180;
    const Diligent::float4x4 PrevView = Diligent::float4x4::RotationY(Angle);
    for (bool Reversed : {false, true})
    {
        const Diligent::float4x4 Proj         = Diligent::float4x4::Ortho(4, 2.25f, Reversed ? 8.25f : 0.25f, Reversed ? 0.25f : 8.25f, false);
        const Diligent::float4x4 PrevViewProj = PrevView * Proj;
        const float              Depth        = Reversed ? 0.9375f : 0.0625f;
        const auto               Reproject    = GetReprojectionShader(Reversed);
        const float3             Result       = Reproject(
            {1439, 180}, Depth, 0.5f, ToShaderMatrix(Proj), ToShaderMatrix(Proj.Inverse()), ToShaderMatrix(PrevViewProj), false);

        // The virtual point keeps its X and moves from Z = 0.75 to 1.25 before rotation.
        const float PixelsPerUnit = 1920.f / 4;
        const float X             = (1439.5f - 960) / PixelsPerUnit;
        const float PrevX         = X * std::cos(Angle) + 1.25f * std::sin(Angle);
        EXPECT_NEAR(Result.x, 960 + PrevX * PixelsPerUnit, 1e-3f);
        EXPECT_NEAR(Result.y, 180.5f, 1e-3f);
        EXPECT_NEAR(Result.z, Reversed ? 0.875f : 0.125f, 1e-6f);
    }
}

// A horizontal camera translation exposes an incorrect virtual depth through off-axis parallax.
TEST(SSRReprojection, PerspectiveCameraTranslation)
{
    const float              Translation = 0.1f;
    const Diligent::float4x4 PrevView    = Diligent::float4x4::Translation(Translation, 0, 0);
    for (bool Reversed : {false, true})
    {
        const Diligent::float4x4 Proj         = Diligent::float4x4::Projection(Diligent::PI_F / 2, 2, Reversed ? 9.f : 1.f, Reversed ? 1.f : 9.f, false);
        const Diligent::float4x4 PrevViewProj = PrevView * Proj;
        const float              Depth        = Reversed ? 0.25f : 0.75f;
        const auto               Reproject    = GetReprojectionShader(Reversed);

        // The surface is at Z = 3. Only the axial component of the ray length increases Z.
        const float X    = (1439.5f / 960 - 1) / Proj.m00;
        const float Y    = (1 - 180.5f / 540) / Proj.m11;
        const float RayZ = 1 / std::sqrt(X * X + Y * Y + 1);
        for (float HitDistance : {0.f, 0.5f})
        {
            const float3 Result = Reproject(
                {1439, 180}, Depth, HitDistance, ToShaderMatrix(Proj), ToShaderMatrix(Proj.Inverse()), ToShaderMatrix(PrevViewProj), false);
            const float HitZ = 3 + HitDistance * RayZ;
            EXPECT_NEAR(Result.x, 1439.5f + 960 * Proj.m00 * Translation / HitZ, 1e-3f);
            EXPECT_NEAR(Result.y, 180.5f, 1e-3f);
            EXPECT_NEAR(Result.z, Proj.m22 + Proj.m32 / HitZ, 1e-6f);
        }
    }
}

TEST(SSRReprojection, HalfPrecisionHitDepth)
{
    // Round the intermediate render target to R16F with a wide clipping range.
    using Diligent::float4x4;
    for (bool Reversed : {false, true})
    {
        const float Near      = Reversed ? 1000.f : 0.1f;
        const float Far       = Reversed ? 0.1f : 1000.f;
        const auto  Reproject = GetReprojectionShader(Reversed);
        const auto  Check     = [Reproject](const float4x4& Proj, const float4x4& PrevView, float Depth) {
            const auto   Projection    = ToShaderMatrix(Proj);
            const auto   InvProjection = ToShaderMatrix(Proj.Inverse());
            const auto   PrevViewProj  = ToShaderMatrix(PrevView * Proj);
            const float3 Reference     = Reproject({1439, 180}, Depth, 0.5f, Projection, InvProjection, PrevViewProj, false);
            const float3 Result        = Reproject({1439, 180}, Depth, 0.5f, Projection, InvProjection, PrevViewProj, true);
            EXPECT_NEAR(Result.x, Reference.x, 0.05f);
            EXPECT_NEAR(Result.y, Reference.y, 0.05f);
        };

        const auto Ortho = float4x4::Ortho(4, 2.25f, Near, Far, false);
        Check(Ortho, float4x4::RotationY(2 * Diligent::PI_F / 180), Ortho.m22 * 0.75f + Ortho.m32);
        const auto Perspective = float4x4::Projection(Diligent::PI_F / 2, 2, Near, Far, false);
        Check(Perspective, float4x4::Translation(1, 0, 0), Perspective.m22 + Perspective.m32 / 10.f);
    }
}

using MirrorShader = decltype(&SSR::TraceMirror);

void CheckMirrorMiss(MirrorShader Trace, const Diligent::float4x4& Proj, float Tilt = 0)
{
    float4   Specular{};
    float4   DirectionPDF{};
    uint32_t DepthReads = 0;
    Trace(ToShaderMatrix(Proj), {Tilt, 0, -1}, {55.5f, 216.5f}, 0.5f, &Specular, &DirectionPDF, &DepthReads);

    EXPECT_EQ(DepthReads, 1u); // Only the ray origin.
    for (size_t i = 0; i < 4; ++i)
    {
        EXPECT_EQ(Specular[i], 0);
        EXPECT_EQ(DirectionPDF[i], 0);
    }
}

TEST(SSRIntersection, NonFacingNormals)
{
    const auto Proj = ToShaderMatrix(Diligent::float4x4::Ortho(4, 2, 0, 100, false));
    for (float NormalZ : {0.f, 0.1f})
    {
        for (float Roughness : {0.f, 0.1f})
        {
            float4   Specular{};
            float4   DirectionPDF{};
            uint32_t DepthReads = 0;
            SSR::TraceReflection(Proj, {1, 0, NormalZ}, {55.5f, 216.5f}, 0.5f, Roughness, {0.2f, 0.3f}, &Specular, &DirectionPDF, &DepthReads);
            EXPECT_EQ(DepthReads, 1u);
            for (size_t i = 0; i < 4; ++i)
            {
                EXPECT_EQ(Specular[i], 0);
                EXPECT_EQ(DirectionPDF[i], 0);
            }
        }
    }
}

TEST(SSRIntersection, BlueNoiseEndpoint)
{
    // RG8_UNORM can round the last sample to exactly one. Use zero sampling bias.
    const auto Proj  = ToShaderMatrix(Diligent::float4x4::Ortho(4, 2, 0, 100, false));
    const auto Trace = [&](float3 Normal, float Roughness, float NoiseY) {
        float4   Specular{};
        float4   DirectionPDF{};
        uint32_t DepthReads = 0;
        SSR::TraceReflection(Proj, Normal, {55.5f, 216.5f}, 0.5f, Roughness, {0.2f, NoiseY}, &Specular, &DirectionPDF, &DepthReads);
        for (size_t i = 0; i < 4; ++i)
            EXPECT_TRUE(std::isfinite(DirectionPDF[i]));
        return DirectionPDF;
    };

    const float3 Normal   = {0.6f, 0, -0.8f};
    const float4 Mirror   = Trace(Normal, 0, 0);
    const float4 Endpoint = Trace(Normal, 0, 1);
    EXPECT_GT(Mirror.w, 0);
    for (size_t i = 0; i < 4; ++i)
        EXPECT_FLOAT_EQ(Mirror[i], Endpoint[i]);

    Trace({0, 0, -1}, 0.1f, 1);
}

// Reject stationary and subpixel reflections before traversal for both depth conventions.
TEST(SSRIntersection, OrthographicMirror)
{
    for (float Tilt : {0.f, 1e-7f})
    {
        CheckMirrorMiss(SSR::TraceMirror, Diligent::float4x4::Ortho(4, 2, 0, 100, false), Tilt);
        CheckMirrorMiss(SSRReversedDepth::TraceMirror, Diligent::float4x4::Ortho(4, 2, 100, 0, false), Tilt);
    }
}

// A long depth range magnifies any spurious XY motion from reprojecting a jittered position.
TEST(SSRIntersection, JitteredOrthographicMirror)
{
    Diligent::float4x4 Proj = Diligent::float4x4::Ortho(4, 2, 0, 1e6f, false);
    Proj.m30                = 0.00037f;
    Proj.m31                = -0.000213f;
    CheckMirrorMiss(SSR::TraceMirror, Proj);
}

// Slightly tilted mirrors can pass the initial motion test but reach the near plane
// in less than five pixels. Keep the miss distance within the 50 units to that plane.
TEST(SSRIntersection, NearPlaneExit)
{
    for (bool Reversed : {false, true})
    {
        const MirrorShader        Trace = Reversed ? SSRReversedDepth::TraceMirror : SSR::TraceMirror;
        const Matrix<float, 4, 4> Proj  = ToShaderMatrix(Diligent::float4x4::Ortho(4, 2, Reversed ? 100.f : 0.f, Reversed ? 0.f : 100.f, false));
        for (float Tilt : {0.000061f, 0.0001f})
        {
            float4   Specular{};
            float4   DirectionPDF{};
            uint32_t DepthReads = 0;
            Trace(Proj, {Tilt, 0, -1}, {55.5f, 216.5f}, 0.5f, &Specular, &DirectionPDF, &DepthReads);
            EXPECT_GT(DepthReads, 1u);
            EXPECT_LE(DepthReads, 6u);
            EXPECT_EQ(Specular.w, 0);
            EXPECT_GE(DirectionPDF.z, -50);
            EXPECT_LT(DirectionPDF.z, 0);
            EXPECT_GT(DirectionPDF.w, 0);
        }
    }
}

// From the last pixel, the ray reaches the screen edge after about 5 units.
// Starting 1 unit from the near plane crosses that plane first. Both misses need a direction for reconstruction.
TEST(SSRIntersection, ImmediateExit)
{
    for (bool Reversed : {false, true})
    {
        const MirrorShader        Trace = Reversed ? SSRReversedDepth::TraceMirror : SSR::TraceMirror;
        const Matrix<float, 4, 4> Proj  = ToShaderMatrix(Diligent::float4x4::Ortho(4, 2, Reversed ? 100.f : 0.f, Reversed ? 0.f : 100.f, false));
        for (float ViewZ : {50.f, 1.f})
        {
            const float Depth = Reversed ? 1 - ViewZ / 100 : ViewZ / 100;
            float4      Specular{};
            float4      DirectionPDF{};
            uint32_t    DepthReads = 0;
            Trace(Proj, {0.0001f, 0, -1}, {1919.5f, 216.5f}, Depth, &Specular, &DirectionPDF, &DepthReads);

            EXPECT_EQ(DepthReads, 1u);
            EXPECT_EQ(Specular.w, 0);
            EXPECT_GT(DirectionPDF.x, 0);
            EXPECT_LE(DirectionPDF.x, 0.5f * 4 / 1920);
            EXPECT_GE(DirectionPDF.z, -ViewZ);
            EXPECT_LT(DirectionPDF.z, -1e-6f);
            EXPECT_GT(DirectionPDF.w, 0);
        }
    }
}

// This ray reaches the depth plane at mip 1 and confirms the hit at mip 0 on the third step.
TEST(SSRIntersection, TraversalLimit)
{
    const float3 Origin    = {0.25f, 0.5f, 0.25f};
    const float3 Direction = {0.5f, 0, 0.5f};
    EXPECT_FALSE(SSR::TraceDepthPlane(Origin, Direction, 2));
    EXPECT_TRUE(SSR::TraceDepthPlane(Origin, Direction, 3));
}

TEST(SSRIntersection, TraversalAlongWall)
{
    // The wall in column 1 overlaps the ray in column 0 at every coarse mip.
    // Revisiting the same parent after each pixel exhausts the default 128 steps.
    for (auto Trace : {SSR::TraceOccluder, SSRReversedDepth::TraceOccluder})
    {
        EXPECT_TRUE(Trace({128, 128}, {0, 24}, {0, 100}, {0, 1}, 1));
        EXPECT_TRUE(Trace({128, 128}, {0, 100}, {0, 24}, {0, -1}, 1));
    }
}

TEST(SSRIntersection, DiagonalTraversal)
{
    // This ray crosses pixel corners. Rounding can put one boundary slightly
    // ahead of the other even though the step crosses both.
    for (auto Trace : {SSR::TraceOccluder, SSRReversedDepth::TraceOccluder})
        EXPECT_TRUE(Trace({2048, 1024}, {983, 18}, {144, 857}, {-0.596486807f, 1.19297361f}, 0));
}

TEST(SSRIntersection, CoarseRayOrigin)
{
    // Moving a neighbor in the same mip-one texel should leave the receiver's reflection unchanged.
    const float Confidence = SSR::TraceCoarseReflection(0.5f);
    ASSERT_GT(Confidence, 0.f);
    EXPECT_FLOAT_EQ(SSR::TraceCoarseReflection(0.25f), Confidence);
}

TEST(SSRIntersection, DepthPyramidReduction)
{
    // A single occluder must affect exactly one parent, including in the unpaired row or column.
    for (const int2 Size : {int2{6, 4}, int2{7, 4}, int2{6, 5}, int2{7, 5}, int2{1, 5}, int2{7, 1}})
    {
        const int2 MipSize{std::max(Size.x / 2, 1), std::max(Size.y / 2, 1)};
        for (int Src = 0; Src < Size.x * Size.y; ++Src)
        {
            const int2 Occluder{Src % Size.x, Src / Size.x};
            const int2 Parent{std::min(Occluder.x / 2, MipSize.x - 1), std::min(Occluder.y / 2, MipSize.y - 1)};
            for (int Dst = 0; Dst < MipSize.x * MipSize.y; ++Dst)
            {
                const int2 Texel{Dst % MipSize.x, Dst / MipSize.x};
                SCOPED_TRACE(::testing::Message() << Size.x << "x" << Size.y << " source (" << Occluder.x << ", " << Occluder.y
                                                  << ") destination (" << Texel.x << ", " << Texel.y << ")");
                const bool Covered = Texel.x == Parent.x && Texel.y == Parent.y;
                EXPECT_EQ(SSR::ReduceDepth(Size, Occluder, Texel), Covered ? 0.5f : 1.f);
                EXPECT_EQ(SSRReversedDepth::ReduceDepth(Size, Occluder, Texel), Covered ? 0.5f : 0.f);
            }
        }
    }
}

// Rays along the bottom and right edges must find the occluder without reading past any mip.
TEST(SSRIntersection, DepthPyramidEdges)
{
    using TraceShader = decltype(&SSR::TraceEdgeOccluder);
    for (TraceShader Trace : {SSR::TraceEdgeOccluder, SSRReversedDepth::TraceEdgeOccluder})
    {
        uint32_t InvalidReads = 0;
        EXPECT_TRUE(Trace({1920, 1080}, {220, 1079}, {1, 0}, 0, 6, &InvalidReads));
        EXPECT_TRUE(Trace({1081, 1920}, {1080, 220}, {0, 1}, 2, 6, &InvalidReads));
        EXPECT_TRUE(Trace({512, 3}, {220, 2}, {1, 0}, 0, 6, &InvalidReads));
        // The diagonal ray exits this small viewport before reaching the occluder.
        EXPECT_FALSE(Trace({48, 48}, {120, 124}, {1, 1}, 0, 5, &InvalidReads));
        EXPECT_EQ(InvalidReads, 0u);
    }
}

// Each ray moves along one axis and leaves the screen after 4.5 pixels.
TEST(SSRIntersection, SingleAxisMotion)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Ortho(4, 2, 0, 100, false));
    for (const float3& Normal : {float3{0.6f, 0, -0.8f}, float3{0, 0.6f, -0.8f}})
    {
        float4   Specular{};
        float4   DirectionPDF{};
        uint32_t DepthReads = 0;
        SSR::TraceMirror(Proj, Normal, {1915.5f, 4.5f}, 0.5f, &Specular, &DirectionPDF, &DepthReads);
        EXPECT_GT(DepthReads, 1u);
        EXPECT_LE(DepthReads, 6u);
        EXPECT_EQ(Specular.w, 0);
        EXPECT_GT(DirectionPDF.w, 0);
    }
}

} // namespace
