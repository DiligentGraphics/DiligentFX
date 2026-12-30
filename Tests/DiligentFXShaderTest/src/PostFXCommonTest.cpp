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
#include <array>
#include <cmath>

#include "BasicMath.hpp"
#include "Float16.hpp"
#include "ShaderTest.hpp"

namespace
{

using namespace ShaderTest;

namespace PostFX
{
#include <PostFXCommon.inc>
}

namespace SSAO
{
#include <SSAODepth.inc>
}

namespace SSAO16
{
#include <SSAODepthUNorm16.inc>
}

namespace GTAO
{
#include <GTAO.inc>
}

namespace GTAO2x2
{
#include <GTAO2x2.inc>
}

namespace GTAO2x3
{
#include <GTAO2x3.inc>
}

namespace GTAO2x4
{
#include <GTAO2x4.inc>
}

namespace GTAO3x2
{
#include <GTAO3x2.inc>
}

namespace GTAO3x3
{
#include <GTAO3x3.inc>
}

namespace GTAO3x4
{
#include <GTAO3x4.inc>
}

namespace GTAO4x2
{
#include <GTAO4x2.inc>
}

namespace GTAO4x3
{
#include <GTAO4x3.inc>
}

namespace GTAO4x4
{
#include <GTAO4x4.inc>
}

namespace HBAO
{
#include <HBAO.inc>
}

namespace VBAO
{
#include <VBAO.inc>
}

namespace GTAOFullRes
{
#include <GTAOFullResReversedDepth.inc>
}

namespace HBAOFullRes
{
#include <HBAOFullResReversedDepth.inc>
}

namespace VBAOFullRes
{
#include <VBAOFullResReversedDepth.inc>
}

namespace VBAO16
{
#include <VBAOUNorm16.inc>
}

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

Matrix<float, 4, 4> ToShaderMatrix(const Diligent::float4x4& Src)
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

// Changing the orthographic clip planes must preserve recesses and averaging on gentle slopes.
TEST(SSAODepth, OrthographicDownsampling)
{
    for (float FarZ : {10.f, 100.f})
    {
        const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 1, FarZ, false));
        EXPECT_NEAR(SSAO::DownsampleViewZ(2.f, 2.5f, Proj), 2.5f, 1e-5f);
        EXPECT_NEAR(SSAO::DownsampleViewZ(2.f, 2.01f, Proj), 2.005f, 1e-5f);
    }
}

// Reject offscreen history before bilinear clamping, but keep valid subpixel positions at the edges.
TEST(SSAODepth, TemporalReprojectionBounds)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 1, 10, false));
    for (const float2& Location : {float2{-0.25f, 0.5f}, float2{2.f, 0.5f}, float2{0.5f, -0.25f}, float2{0.5f, 2.f}})
    {
        const float2 Result = SSAO::TemporalOcclusion(Location, 0.5f, 0.5f, false, Proj, 0.9f, 3.f);
        EXPECT_FLOAT_EQ(Result.x, 0.25f);
        EXPECT_FLOAT_EQ(Result.y, 1.f);
    }
    for (const float2& Location : {float2{0.25f, 0.25f}, float2{1.75f, 1.75f}})
    {
        const float2 Result = SSAO::TemporalOcclusion(Location, 0.5f, 0.5f, false, Proj, 0.9f, 3.f);
        EXPECT_FLOAT_EQ(Result.x, 0.4375f);
        EXPECT_FLOAT_EQ(Result.y, 4.f);
    }
}

// A change in clip planes must not discard current occlusion, even on a history reset.
TEST(SSAODepth, TemporalReprojectionDepth)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 1, 10, false));
    for (float Depth : {-0.0001f, 0.f, 1.f, 1.0001f, 1.5f})
    {
        for (bool Reset : {false, true})
        {
            const float2 Result = SSAO::TemporalOcclusion({0.5f, 0.5f}, Depth, std::clamp(Depth, 0.0001f, 0.9999f), Reset, Proj, 0.9f, 3.f);
            EXPECT_FLOAT_EQ(Result.x, 0.25f);
            EXPECT_FLOAT_EQ(Result.y, 1.f);
        }
    }
    const float2 Reset = SSAO::TemporalOcclusion({0.5f, 0.5f}, 0.5f, 0.5f, true, Proj, 0.9f, 3.f);
    EXPECT_FLOAT_EQ(Reset.x, 0.25f);
    EXPECT_FLOAT_EQ(Reset.y, 1.f);
}

// Fractional motion gives the four taps weights (15, 5, 9, 3) / 32. Only matching
// depths should contribute to the normalized AO and the incremented history length.
TEST(SSAODepth, TemporalHistoryTaps)
{
    const Matrix<float, 4, 4> Proj    = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 1, 10, false));
    const float4              History = {1, 3, 7, 15};
    // Keep every tap inside the variance bounds so clipping cannot mask a sampling error.
    const float4 AO    = {0.375f, 0.4375f, 0.5f, 0.5625f};
    const auto   Check = [&](float4 Depth, float ExpectedAO, float ExpectedHistory) {
        const float2 Result = SSAO::ReprojectHistory({0.75f, 0.875f}, Depth, History, AO, {0.25f, 0.75f}, Proj);
        EXPECT_NEAR(Result.y, ExpectedHistory, 1e-5f);
        EXPECT_NEAR(Result.x, ExpectedAO + (0.25f - ExpectedAO) / ExpectedHistory, 1e-6f);
    };

    Check({0.5f, 0.5f, 0.5f, 0.5f}, 0.4375f, (15 * 2 + 5 * 4 + 9 * 8 + 3 * 16) / 32.f);
    Check({0.5f, 0.8f, 0.8f, 0.5f}, (15 * AO.x + 3 * AO.w) / 18, (15 * 2 + 3 * 16) / 18.f);
    Check({0.8f, 0.5f, 0.5f, 0.8f}, (5 * AO.y + 9 * AO.z) / 14, (5 * 4 + 9 * 8) / 14.f);
    Check({0.5f, 0.5f, 0.8f, 0.8f}, (15 * AO.x + 5 * AO.y) / 20, 2.5f);
    Check({0.8f, 0.8f, 0.8f, 0.8f}, 0.25f, 1.f);
}

// Accumulate a dark receiver to the history limit, then remove the occluder and
// reproject across a depth edge. Feed the stored R8 visibility into each next frame.
TEST(SSAODepth, TemporalOccluderRemoval)
{
    const Matrix<float, 4, 4> Proj       = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 1, 10, false));
    float                     Visibility = 0.f;
    float                     History    = 0.f;
    const auto                Advance    = [&](float Current, float Motion) {
        const float2 Result = SSAO::ReprojectHistory({0.5f + Motion, 0.5f}, {0.5f, 0.8f, 0.5f, 0.8f},
                                                     {History, 16, History, 16}, {Visibility, 0, Visibility, 0},
                                                     {Current, Current}, Proj);
        Visibility          = std::round(Result.x * 255.f) / 255.f;
        History             = Result.y;
    };

    for (int Frame = 0; Frame < 16; ++Frame)
        Advance(0.f, 0.f);
    EXPECT_EQ(History, 16.f);
    EXPECT_EQ(Visibility, 0.f);

    Advance(1.f, 1.f / 512.f);
    // Cap the incremented history at 16 before applying the motion factor of 0.9.
    EXPECT_NEAR(History, 14.4f, 1e-5f);
    EXPECT_GT(Visibility, 0.f);
    EXPECT_LT(Visibility, 1.f);
    for (int Frame = 1; Frame < 8; ++Frame)
        Advance(1.f, 1.f / 512.f);
    EXPECT_EQ(Visibility, 1.f);
}

// Keep a darker neighbor across a depth edge while the receiver recovers from stale R8 history.
TEST(SSAODepth, TemporalRecoveryAtDepthEdge)
{
    const Matrix<float, 4, 4> Proj       = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 1, 10, false));
    float                     Visibility = 0.f;
    float                     History    = 16.f;
    for (int Frame = 0; Frame < 64; ++Frame)
    {
        const float2 Result = SSAO::ReprojectHistory({0.5f + 1.f / 512.f, 0.5f}, {0.5f, 0.8f, 0.8f, 0.5f},
                                                     {History, 16, 16, History}, {Visibility, 0, 0, Visibility},
                                                     {1.f, 0.5f}, Proj);
        const float  Next   = std::round(Result.x * 255.f) / 255.f;
        EXPECT_GE(Next, Visibility);
        Visibility = Next;
        History    = Result.y;
    }

    // At a 1/16 update rate, a residual of up to eight R8 levels can round away.
    EXPECT_NEAR(Visibility, 1.f, 8.f / 255.f);
}

// Cap the contribution of previous AO (0.5) to current AO (0.25) without shortening the history.
TEST(SSAODepth, TemporalStabilityFactor)
{
    const Matrix<float, 4, 4> Proj  = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 1, 10, false));
    const auto                Check = [&](float StabilityFactor, float PrevHistory, float ExpectedAO) {
        const float2 Result = SSAO::TemporalOcclusion({0.5f, 0.5f}, 0.5f, 0.5f, false, Proj, StabilityFactor, PrevHistory);
        EXPECT_FLOAT_EQ(Result.x, ExpectedAO);
        EXPECT_FLOAT_EQ(Result.y, PrevHistory + 1.f);
    };
    Check(0.f, 15.f, 0.25f);
    Check(0.5f, 15.f, 0.375f);
    Check(0.9f, 15.f, 0.475f);
    Check(15.f / 16.f, 15.f, 0.484375f);
    Check(1.f, 15.f, 0.484375f);
    Check(0.9f, 3.f, 0.4375f);
}

// A stationary receiver must recover from stale R8 history even at maximum history length.
TEST(SSAODepth, TemporalHistoryClipping)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 1, 10, false));

    // Half the outlier survives clipping and contributes with the usual 15/16 weight.
    const float2 Lit      = SSAO::UniformTemporalOcclusion(1.f, 0.5f, Proj);
    const float2 Occluded = SSAO::UniformTemporalOcclusion(0.f, 0.5f, Proj);
    EXPECT_FLOAT_EQ(Lit.x, 1.f - 0.25f * 15.f / 16.f);
    EXPECT_FLOAT_EQ(Occluded.x, 0.25f * 15.f / 16.f);
    EXPECT_FLOAT_EQ(Lit.y, 16.f);
    EXPECT_FLOAT_EQ(Occluded.y, 16.f);

    float Visibility = 247.f;
    for (int Frame = 0; Frame < 4; ++Frame)
    {
        Visibility = std::round(SSAO::UniformTemporalOcclusion(1.f, Visibility / 255.f, Proj).x * 255.f);
    }
    EXPECT_EQ(Visibility, 255.f);
}

// A 9x9 viewport yields 5x5 AO and a 2x2 first mip. Clamp the bilinear footprint at all four edges.
TEST(SSAODepth, ResampleOddHistoryMip)
{
    const Matrix<float, 4, 4> Proj      = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 1, 10, false));
    float                     Mip1[]    = {0.f, 0.25f, 0.75f, 1.f};
    constexpr float           Weights[] = {0.f, 0.1f, 0.5f, 0.9f, 1.f};
    for (int y = 0; y < 5; ++y)
    {
        for (int x = 0; x < 5; ++x)
        {
            const float Expected = 0.25f * Weights[x] + 0.75f * Weights[y];
            EXPECT_NEAR(SSAO::ResampleHistory({x, y}, {9, 9}, 3.f, Proj, {2, 2, 1}, Mip1), Expected, 1e-6f) << x << ", " << y;
        }
    }
}

// A new history may request a coarser mip than a small viewport contains.
TEST(SSAODepth, ResampleShortHistoryChain)
{
    const Matrix<float, 4, 4> Proj    = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 1, 10, false));
    float                     LastMip = 0.75f;
    EXPECT_FLOAT_EQ(SSAO::ResampleHistory({4, 0}, {9, 1}, 1.f, Proj, {1, 1, 2}, &LastMip), LastMip);
    EXPECT_FLOAT_EQ(SSAO::ResampleHistory({0, 0}, {1, 1}, 1.f, Proj, {1, 1, 0}, &LastMip), LastMip);
}

// Widening the viewport at fixed pixel density must preserve both the sampling footprint and depth mip selection.
TEST(SSAODepth, SamplingRadiusAspectRatio)
{
    for (bool Perspective : {false, true})
    {
        // Odd half-resolution dimensions put a pixel center at UV (0.5, 0.5).
        const auto GetExtent = [Perspective](float Width) {
            constexpr float Height = 258.f;
            const float     Aspect = Width / Height;

            const Diligent::float4x4 Proj = Perspective ?
                Diligent::float4x4::Projection(Diligent::PI_F / 2, Aspect, 1, 10, false) :
                Diligent::float4x4::Ortho(4 * Aspect, 4, 1, 10, false);

            float3 Extent{};
            GTAO::SamplingExtent({Width, Height}, ToShaderMatrix(Proj), &Extent);
            return float3{Extent.x * Width, Extent.y * Height, Extent.z};
        };
        const float3 Square = GetExtent(258.f);
        EXPECT_GT(Square.x, 0.f);
        EXPECT_GT(Square.y, 0.f);
        EXPECT_GT(Square.z, 0.f);
        ExpectNear(GetExtent(130.f), Square, 5e-5f);
        ExpectNear(GetExtent(514.f), Square, 5e-5f);
    }
}

// Nearly parallel samples can round the horizon cosine one ULP outside [-1, 1].
TEST(SSAODepth, HorizonAngleRounding)
{
    const float Cosine = std::nextafter(1.f, 2.f);
    EXPECT_FLOAT_EQ(GTAO::HorizonAngle(+Cosine), 0.f);
    EXPECT_FLOAT_EQ(GTAO::HorizonAngle(-Cosine), Diligent::PI_F);
}

struct VisibilityShader
{
    decltype(&GTAO::SlopeVisibility) Slope;
    decltype(&GTAO::ConeVisibility)  Cone;
    decltype(&GTAO::StepVisibility)  Step;
};

struct VisibilityReference
{
    float Cone;
    float Step;
    float PerspectiveStep;
    float DistantStep;
    float SharpCutoff;
};

// Step references use independent view-space reconstruction and numerical integration
// with exact acos. Allow for the shader's FastACos approximation and surface offset.
void CheckVisibility(const VisibilityShader& HalfRes, const VisibilityShader& FullRes, const VisibilityReference& Expected)
{
    for (bool Reversed : {false, true})
    {
        SCOPED_TRACE(Reversed ? "Full resolution, reversed depth" : "Half resolution, conventional depth");
        const VisibilityShader&   Shader = Reversed ? FullRes : HalfRes;
        const float               NearZ  = Reversed ? 4.125f : 0.125f;
        const float               FarZ   = Reversed ? 0.125f : 4.125f;
        const Matrix<float, 4, 4> Ortho  = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, NearZ, FarZ, false));
        const Matrix<float, 4, 4> Persp  = ToShaderMatrix(Diligent::float4x4::Projection(Diligent::PI_F / 2, 1.f, NearZ, FarZ, false));

        // A flat plane and an inclined receiver sampling its own texel remain unoccluded.
        EXPECT_FLOAT_EQ(Shader.Cone(Ortho, 0.f), 1.f);
        EXPECT_NEAR(Shader.Slope(0.5f, 0.5f, Ortho), 1.f, 0.005f);
        if (!Reversed)
        {
            // Half-resolution depth may also contain a thin foreground occluder in this texel.
            EXPECT_LT(Shader.Slope(0.5f, 0.495f, Ortho), 0.1f);
        }

        // A 60-degree horizon in every direction, then a one-sided step at Z = 1.5.
        EXPECT_NEAR(Shader.Cone(Ortho, 1.f / std::sqrt(3.f)), Expected.Cone, 0.01f);
        EXPECT_NEAR(Shader.Step(Ortho, 256.5f, 1.5f, 0.615f), Expected.Step, 0.005f);
        EXPECT_NEAR(Shader.Step(Persp, 64.5f, 1.5f, 0.615f), Expected.PerspectiveStep, 0.005f);

        // The host maps zero falloff to 0.001. A step 1.75 units away is outside the 1.457 radius.
        EXPECT_NEAR(Shader.Step(Ortho, 256.5f, 0.8f, 0.615f), Expected.DistantStep, 0.005f);
        EXPECT_NEAR(Shader.Step(Ortho, 256.5f, 0.8f, 0.001f), Expected.SharpCutoff, 0.005f);
        EXPECT_FLOAT_EQ(Shader.Step(Ortho, 256.5f, 0.25f, 0.001f), 1.f);
    }
}

// Cosine weighting gives sin(60 degrees) squared for the cone.
TEST(SSAOVisibility, GTAO)
{
    CheckVisibility({GTAO::SlopeVisibility, GTAO::ConeVisibility, GTAO::StepVisibility},
                    {GTAOFullRes::SlopeVisibility, GTAOFullRes::ConeVisibility, GTAOFullRes::StepVisibility},
                    {0.75f, 0.56768f, 0.83807f, 0.96479f, 0.51329f});
}

// Uniform integration gives 1 - cos(60 degrees) for the cone.
TEST(SSAOVisibility, HBAO)
{
    CheckVisibility({HBAO::SlopeVisibility, HBAO::ConeVisibility, HBAO::StepVisibility},
                    {HBAOFullRes::SlopeVisibility, HBAOFullRes::ConeVisibility, HBAOFullRes::StepVisibility},
                    {0.5f, 0.53559f, 0.74452f, 0.86749f, 0.50671f});
}

// The cone masks six sectors on each side. VBAO uses a binary distance cutoff.
TEST(SSAOVisibility, VBAO)
{
    CheckVisibility({VBAO::SlopeVisibility, VBAO::ConeVisibility, VBAO::StepVisibility},
                    {VBAOFullRes::SlopeVisibility, VBAOFullRes::ConeVisibility, VBAOFullRes::StepVisibility},
                    {20.f / 32, 58.f / 96, 71.f / 96, 81.f / 96, 81.f / 96});
}

using SampleStepFn = decltype(&GTAO2x2::SampleStep);

// Rows select the number of slices, columns the number of radial samples.
constexpr SampleStepFn SamplingShaders[3][3] = {
    {GTAO2x2::SampleStep, GTAO2x3::SampleStep, GTAO2x4::SampleStep},
    {GTAO3x2::SampleStep, GTAO3x3::SampleStep, GTAO3x4::SampleStep},
    {GTAO4x2::SampleStep, GTAO4x3::SampleStep, GTAO4x4::SampleStep},
};

struct VisibilityStats
{
    float Mean;
    float StdDev;
};

// Average each noise coordinate over time, then measure spatial variation in R8 levels.
// Use an arithmetic mean to isolate the sampler from temporal clipping and denoising.
VisibilityStats MeasureVisibility(SampleStepFn SampleStep, uint32_t FirstFrame, uint32_t FrameCount)
{
    constexpr uint32_t        Size = 16;
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 0.125f, 4.125f, false));

    float Sum   = 0;
    float SumSq = 0;
    for (uint32_t y = 0; y < Size; ++y)
    {
        for (uint32_t x = 0; x < Size; ++x)
        {
            float Visibility = 0;
            for (uint32_t Frame = 0; Frame < FrameCount; ++Frame)
            {
                Visibility += SampleStep(Proj, {x, y}, FirstFrame + Frame);
            }
            Visibility /= static_cast<float>(FrameCount);
            Sum += Visibility;
            SumSq += Visibility * Visibility;
        }
    }
    const float Mean = Sum / (Size * Size);
    return {Mean, std::sqrt(std::max(0.f, SumSq / (Size * Size) - Mean * Mean))};
}

// Correlated angular and radial offsets used to leave stationary speckles at 4x4.
TEST(SSAOSampling, TemporalConvergence)
{
    for (int Slices = 2; Slices <= 4; ++Slices)
    {
        for (int Samples = 2; Samples <= 4; ++Samples)
        {
            SCOPED_TRACE(::testing::Message() << Slices << "x" << Samples);
            const SampleStepFn    Shader      = SamplingShaders[Slices - 2][Samples - 2];
            const VisibilityStats Initial     = MeasureVisibility(Shader, 0, 1);
            const VisibilityStats Accumulated = MeasureVisibility(Shader, 0, 32);
            // A one-sided step leaves at least half the hemisphere visible.
            EXPECT_GT(Accumulated.Mean, 0.5f * 255.f);
            EXPECT_LT(Accumulated.Mean, 0.75f * 255.f);
            EXPECT_GT(Initial.StdDev, 1.f);
            EXPECT_LT(Accumulated.StdDev, Initial.StdDev / 8.f);
        }
    }
}

// Changing angular resolution should preserve the average visibility of the step.
TEST(SSAOSampling, SliceCountConsistency)
{
    for (int Samples = 2; Samples <= 4; ++Samples)
    {
        SCOPED_TRACE(Samples);
        const float Two   = MeasureVisibility(SamplingShaders[0][Samples - 2], 0, 32).Mean;
        const float Three = MeasureVisibility(SamplingShaders[1][Samples - 2], 0, 32).Mean;
        const float Four  = MeasureVisibility(SamplingShaders[2][Samples - 2], 0, 32).Mean;
        EXPECT_LT(std::max({Two, Three, Four}) - std::min({Two, Three, Four}), 0.5f);
    }
}

// Exercise the former 128-frame wrap and frame indices beyond consecutive float integers.
TEST(SSAOSampling, TemporalSequenceStability)
{
    const VisibilityStats Baseline = MeasureVisibility(GTAO4x4::SampleStep, 0, 32);
    EXPECT_LT(Baseline.StdDev, 1.f);
    for (uint32_t FirstFrame : {112u, 1u << 24})
    {
        SCOPED_TRACE(FirstFrame);
        const VisibilityStats Stats = MeasureVisibility(GTAO4x4::SampleStep, FirstFrame, 32);
        EXPECT_GT(MeasureVisibility(GTAO4x4::SampleStep, FirstFrame, 1).StdDev, 1.f);
        EXPECT_NEAR(Stats.Mean, Baseline.Mean, 0.5f);
        EXPECT_LT(Stats.StdDev, 1.f);
    }
}

// A coplanar sample must never mask a sector, even at oblique view angles.
TEST(SSAOVisibility, VBAOFlatPerspectivePlane)
{
    const Matrix<float, 4, 4> Proj     = ToShaderMatrix(Diligent::float4x4::Projection(Diligent::PI_F / 2, 1.f, 0.125f, 4.125f, false));
    const Matrix<float, 4, 4> Reversed = ToShaderMatrix(Diligent::float4x4::Projection(Diligent::PI_F / 2, 1.f, 4.125f, 0.125f, false));
    for (float X = 0.5f; X < 513.f; X += 1.f)
    {
        ASSERT_FLOAT_EQ(VBAO::StepVisibility(Proj, X, 2.f, 0.615f), 1.f) << X;
        ASSERT_FLOAT_EQ(VBAOFullRes::StepVisibility(Reversed, X, 2.f, 0.615f), 1.f) << X;
    }
}

// Keep the receiver at full precision for upsampling. Only the occluder target stores UNORM16.
TEST(SSAODepth, QuantizedOccluder)
{
    const Matrix<float, 4, 4> Proj     = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 0.125f, 4.125f, false));
    float                     Depth[4] = {0.25f, 0.25f, 0.25f, 0.25f};

    const float2 Sample = SSAO16::DownsampleDepth({0, 0}, {2, 2}, Depth, 0, Proj);
    EXPECT_FLOAT_EQ(Sample.x, 0.25f);
    EXPECT_FLOAT_EQ(Sample.y, 16384.f / 65535.f);
    EXPECT_FLOAT_EQ(VBAO16::SlopeVisibility(Sample.x, Sample.y, Proj), 1.f);

    // A one-ULP difference on readback represents the same code. The next closer code does not.
    EXPECT_FLOAT_EQ(VBAO16::SlopeVisibility(Sample.x, std::nextafter(Sample.y, 1.f), Proj), 1.f);
    EXPECT_LT(VBAO16::SlopeVisibility(Sample.x, 16383.f / 65535.f, Proj), 1.f);
}

// A one-pixel rail must be sampled equally on either side of a block. Adjacent
// blocks along the rail alternate coverage without moving the receiver.
TEST(SSAODepth, ThinOccluders)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 1, 100, false));
    for (bool Vertical : {false, true})
    {
        for (int Rail : {2, 3})
        {
            float Depth[36];
            std::fill_n(Depth, 36, 0.4f);
            for (int i = 0; i < 6; ++i)
            {
                Depth[Vertical ? 6 * i + Rail : 6 * Rail + i] = 0.2f;
            }

            const int2 Neighbor = Vertical ? int2{1, 0} : int2{0, 1};
            int        Hits     = 0;
            for (uint32_t Frame = 0; Frame < 4; ++Frame)
            {
                const float2 A = SSAO::DownsampleDepth({1, 1}, {6, 6}, Depth, Frame, Proj);
                const float2 B = SSAO::DownsampleDepth(Neighbor, {6, 6}, Depth, Frame, Proj);
                EXPECT_FLOAT_EQ(A.x, Rail == 3 ? 0.2f : 0.4f);
                EXPECT_FLOAT_EQ(B.x, A.x);
                EXPECT_FLOAT_EQ(B.y, A.y == 0.2f ? 0.4f : 0.2f);
                Hits += A.y == 0.2f;
            }
            EXPECT_EQ(Hits, 2);
        }
    }
}

// A sloped floor must keep its receiver depth. A one-pixel rail above it
// must contribute in two of the four phases regardless of row parity.
TEST(SSAODepth, ThinOccludersOnSlopes)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Projection(Diligent::PI_F / 2, 1, 1, 10, false));
    for (int RailRow : {-1, 2, 3})
    {
        float Depth[12];
        for (int Row = 0; Row < 6; ++Row)
        {
            const float FloorDepth = 0.8f - 0.01f * static_cast<float>(Row);
            Depth[2 * Row] = Depth[2 * Row + 1] = Row == RailRow ? 0.7f : FloorDepth;
        }

        int RailHits = 0;
        for (uint32_t Frame = 0; Frame < 4; ++Frame)
        {
            const float2 Sample = SSAO::DownsampleDepth({0, 1}, {2, 6}, Depth, Frame, Proj);
            EXPECT_FLOAT_EQ(Sample.x, Depth[2 * 3]);
            if (RailRow < 0)
            {
                EXPECT_FLOAT_EQ(Sample.y, Sample.x);
            }
            RailHits += Sample.y == 0.7f;
        }
        EXPECT_EQ(RailHits, RailRow < 0 ? 0 : 2);
    }
}

// Each corner gets one phase. An incomplete block at an odd viewport edge
// duplicates the last row or column without sampling a neighboring block.
TEST(SSAODepth, OccluderCoverage)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 1, 100, false));
    for (int Y : {2, 3, 4})
    {
        for (int X : {2, 3, 4})
        {
            float Depth[25];
            std::fill_n(Depth, 25, 0.4f);
            Depth[5 * Y + X] = 0.2f;

            int Hits = 0;
            for (uint32_t Frame = 0; Frame < 4; ++Frame)
            {
                const float2 Sample = SSAO::DownsampleDepth({X / 2, Y / 2}, {5, 5}, Depth, Frame, Proj);
                EXPECT_FLOAT_EQ(Sample.x, X >= 3 && Y >= 3 ? 0.2f : 0.4f);
                Hits += Sample.y == 0.2f;
            }
            EXPECT_EQ(Hits, (X == 4 ? 2 : 1) * (Y == 4 ? 2 : 1));
        }
    }
}

// Keep the stable receiver depth on a broad silhouette and inside a thin recess.
TEST(SSAODepth, StableDepthEdges)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 1, 100, false));
    for (float Right : {0.4f, 0.2f})
    {
        float Depth[12] = {0.2f, 0.2f, 0.2f, 0.4f, Right, Right,
                           0.2f, 0.2f, 0.2f, 0.4f, Right, Right};
        for (uint32_t Frame = 0; Frame < 4; ++Frame)
        {
            const float2 Sample = SSAO::DownsampleDepth({1, 0}, {6, 2}, Depth, Frame, Proj);
            EXPECT_FLOAT_EQ(Sample.x, 0.4f);
            EXPECT_FLOAT_EQ(Sample.y, 0.4f);
        }
    }
}

// A projected plane is linear in device depth. Its slope here rejects all bilateral
// taps between samples, so missing rows, columns and diagonals must be interpolated.
TEST(SSAODepth, GrazingPlane)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Projection(Diligent::PI_F / 2, 1, 1, 10, false));
    float                     Depth[36];
    for (int Y = 0; Y < 6; ++Y)
    {
        for (int X = 0; X < 6; ++X)
        {
            Depth[6 * Y + X] = 0.04f + 0.04f * static_cast<float>(X) + 0.14f * static_cast<float>(Y);
        }
    }

    float AO[9] = {0.125f, 0.25f, 0,
                   0.5f, 0.75f, 0,
                   0, 0, 0};
    EXPECT_FLOAT_EQ(SSAO::UpsampleOcclusion({3, 2}, Depth, AO, Proj), 0.5f);
    EXPECT_FLOAT_EQ(SSAO::UpsampleOcclusion({2, 3}, Depth, AO, Proj), 0.625f);
    EXPECT_FLOAT_EQ(SSAO::UpsampleOcclusion({2, 2}, Depth, AO, Proj), 0.4375f);
    EXPECT_FLOAT_EQ(SSAO::UpsampleOcclusion({3, 3}, Depth, AO, Proj), 0.75f);

    // Move the top-left tap off the plane. Only the other diagonal still spans it.
    Depth[6 + 1] = 0.85f;
    EXPECT_FLOAT_EQ(SSAO::UpsampleOcclusion({2, 2}, Depth, AO, Proj), 0.375f);
}

// A slope may continue on only one side of a silhouette. An isolated foreground
// row has no continuation and must not inherit the background's occlusion.
TEST(SSAODepth, SlopeAtSilhouette)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 1, 100, false));

    float AO[9] = {0.25f, 0.25f, 0.25f,
                   0.75f, 0.75f, 0.75f,
                   0.75f, 0.75f, 0.75f};

    const auto UpsampleRow = [&](const std::array<float, 6>& Rows) {
        float Depth[36];
        for (size_t Y = 0; Y < Rows.size(); ++Y)
        {
            std::fill_n(Depth + 6 * Y, 6, Rows[Y]);
        }
        return SSAO::UpsampleOcclusion({3, 2}, Depth, AO, Proj);
    };
    EXPECT_FLOAT_EQ(UpsampleRow({0.2f, 0.3f, 0.4f, 0.8f, 0.8f, 0.8f}), 0.25f);
    EXPECT_FLOAT_EQ(UpsampleRow({0.8f, 0.8f, 0.4f, 0.5f, 0.6f, 0.7f}), 0.75f);
    EXPECT_FLOAT_EQ(UpsampleRow({0.8f, 0.8f, 0.4f, 0.8f, 0.8f, 0.8f}), 1.0f);
}

// The fallback filter reads mip 3 to produce mip 4, even when one axis is already a single texel.
TEST(PostFXCommon, NarrowMipDimensions)
{
    const int2 Tall = PostFX::MipDimensions({4, 64}, 3);
    EXPECT_EQ(Tall.x, 1);
    EXPECT_EQ(Tall.y, 8);

    const int2 Wide = PostFX::MipDimensions({65, 4}, 3);
    EXPECT_EQ(Wide.x, 8);
    EXPECT_EQ(Wide.y, 1);
}

// The G-buffer uses all four corners for -Z, including the corner reserved for zero vertex normals.
TEST(PostFXCommon, OctahedralNormals)
{
    const float2 Packed = PostFX::PackNormal({1, -2, -1});
    EXPECT_EQ(Packed.x, 0.5f);
    EXPECT_EQ(Packed.y, -0.75f);
    ExpectNear(PostFX::ReadNormalDirection(Packed), {0.25f, -0.5f, -0.25f});
    ExpectNear(PostFX::ReadNormal({-1, -1}), {0, 0, -1});
    ExpectNear(PostFX::ReadNormal(PostFX::PackNormal({0, 0, 0})), {0, 0, 1});
}

// Round-trip both hemispheres, axes and fold boundaries through both G-buffer formats.
TEST(PostFXCommon, OctahedralNormalPrecision)
{
    constexpr float Components[] = {-1.f, -0.6f, -0.1f, 0.f, 0.1f, 0.6f, 1.f};
    for (float X : Components)
    {
        for (float Y : Components)
        {
            for (float Z : Components)
            {
                const float Length = std::sqrt(X * X + Y * Y + Z * Z);
                if (Length == 0.f)
                {
                    continue;
                }

                const float3 Normal  = {X / Length, Y / Length, Z / Length};
                const float2 Packed  = PostFX::PackNormal(Normal);
                const float2 SNorm16 = {std::round(Packed.x * 32767.f) / 32767.f,
                                        std::round(Packed.y * 32767.f) / 32767.f};
                const float2 Float16 = {static_cast<float>(Diligent::Float16{Packed.x}),
                                        static_cast<float>(Diligent::Float16{Packed.y})};
                ExpectNear(PostFX::ReadNormal(SNorm16), Normal, 6e-5f);
                ExpectNear(PostFX::ReadNormal(Float16), Normal, 1.1e-3f);
            }
        }
    }
}

// Changing depth along an orthographic ray must leave view-space XY unchanged.
TEST(PostFXCommon, OrthographicViewPosition)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Ortho(8, 4, 1, 9, false));
    ExpectNear(PostFX::ReconstructViewPosition({0.75f, 0.25f, 0.25f}, Proj), {2, 1, 3});
    ExpectNear(PostFX::ReconstructViewPosition({0.75f, 0.25f, 0.75f}, Proj), {2, 1, 7});
}

// Undo the orthographic projection offset even with reversed depth.
TEST(PostFXCommon, OffCenterOrthographicViewPosition)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::OrthoOffCenter(-3, 5, -2.5f, 1.5f, 9, 1, false));
    ExpectNear(PostFX::ReconstructViewPosition({0.75f, 0.25f, 0.75f}, Proj), {3, 0.5f, 3});
}

// Perspective rays diverge, so XY must scale with view-space Z.
TEST(PostFXCommon, PerspectiveViewPosition)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Projection(Diligent::PI_F / 2, 2, 1, 2, false));
    ExpectNear(PostFX::ReconstructViewPosition({0.75f, 0.25f, 0}, Proj), {1, 0.5f, 1});
    ExpectNear(PostFX::ReconstructViewPosition({0.75f, 0.25f, 1}, Proj), {2, 1, 2});
}

// A subpixel projection offset shifts the same screen position at every perspective depth.
TEST(PostFXCommon, JitteredPerspectiveViewPosition)
{
    for (bool Reversed : {false, true})
    {
        Diligent::float4x4 Proj = Diligent::float4x4::Projection(Diligent::PI_F / 2, 2, Reversed ? 2.f : 1.f, Reversed ? 1.f : 2.f, false);
        Proj.m20                = 0.5f / 1920;
        Proj.m21                = -0.75f / 1080;

        const float U = 0.75f + 0.5f * Proj.m20;
        const float V = 0.25f - 0.5f * Proj.m21;
        ExpectNear(PostFX::ReconstructViewPosition({U, V, Reversed ? 1.f : 0.f}, ToShaderMatrix(Proj)), {1, 0.5f, 1});
        ExpectNear(PostFX::ReconstructViewPosition({U, V, Reversed ? 0.f : 1.f}, ToShaderMatrix(Proj)), {2, 1, 2});
    }
}

// Orthographic rays point toward the camera along -Z at every depth and screen position.
TEST(PostFXCommon, OrthographicViewDirection)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Ortho(4, 4, 0, 8, false));
    for (float ViewZ : {0.5f, 1.f, 4.f})
    {
        ExpectNear(PostFX::ReconstructViewDirection({0.75f, 0.5f, ViewZ / 8}, Proj), {0, 0, -1});
        ExpectNear(PostFX::ReconstructViewDirection({0.25f, 0.75f, ViewZ / 8}, Proj), {0, 0, -1});
    }
}

// An off-axis perspective ray points back toward the view-space origin.
TEST(PostFXCommon, PerspectiveViewDirection)
{
    const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Projection(Diligent::PI_F / 2, 2, 1, 2, false));
    ExpectNear(PostFX::ReconstructViewDirection({0.75f, 0.25f, 1}, Proj), {-2.f / 3, -1.f / 3, -2.f / 3});
}

// Compare against a short step in front of the camera even when a unit step crosses the camera plane.
TEST(PostFXCommon, PerspectiveRayDirection)
{
    for (bool Reversed : {false, true})
    {
        const Matrix<float, 4, 4> Proj = ToShaderMatrix(Diligent::float4x4::Projection(Diligent::PI_F / 2, 2, Reversed ? 10.f : 0.1f, Reversed ? 0.1f : 10.f, false));
        for (float ViewZ : {0.5f, 0.8f, 2.f})
        {
            float3       ShortStepDirection{};
            const float3 Direction = PostFX::ProjectRayDirection({0.1f, 0.125f, ViewZ}, {0.6f, 0, -0.8f}, Proj, &ShortStepDirection);
            ExpectNear(Direction, ShortStepDirection, 1e-5f);
        }
    }
}

// A camera looking along +X has parallel -X view directions only in orthographic projection.
TEST(PostFXCommon, WorldSpaceViewDirection)
{
    const float3 CameraPos = {2, 3, 4};

    const Matrix<float, 4, 4> ViewInv = ToShaderMatrix(Diligent::float4x4::RotationY(Diligent::PI_F / 2) *
                                                       Diligent::float4x4::Translation(CameraPos.x, CameraPos.y, CameraPos.z));

    const Matrix<float, 4, 4> Ortho       = ToShaderMatrix(Diligent::float4x4::Ortho(16, 8, 1, 10, false));
    const Matrix<float, 4, 4> Perspective = ToShaderMatrix(Diligent::float4x4::Projection(Diligent::PI_F / 2, 2, 1, 10, false));

    ExpectNear(PostFX::WorldSpaceViewDirection({6, 6, 4}, CameraPos, ViewInv, Ortho), {-1, 0, 0});
    ExpectNear(PostFX::WorldSpaceViewDirection({10, 3, -2}, CameraPos, ViewInv, Ortho), {-1, 0, 0});
    ExpectNear(PostFX::WorldSpaceViewDirection({6, 6, 4}, CameraPos, ViewInv, Perspective), {-0.8f, -0.6f, 0});
    ExpectNear(PostFX::WorldSpaceViewDirection({10, 3, -2}, CameraPos, ViewInv, Perspective), {-0.8f, 0, 0.6f});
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
        const float3             Result       = SSRReprojection::ReprojectReflection(
            {1439, 180}, Depth, 0.5f, ToShaderMatrix(Proj), ToShaderMatrix(Proj.Inverse()), ToShaderMatrix(PrevViewProj));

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

        // The surface is at Z = 3. Only the axial component of the ray length increases Z.
        const float X    = (1439.5f / 960 - 1) / Proj.m00;
        const float Y    = (1 - 180.5f / 540) / Proj.m11;
        const float RayZ = 1 / std::sqrt(X * X + Y * Y + 1);
        for (float HitDistance : {0.f, 0.5f})
        {
            const float3 Result = SSRReprojection::ReprojectReflection(
                {1439, 180}, Depth, HitDistance, ToShaderMatrix(Proj), ToShaderMatrix(Proj.Inverse()), ToShaderMatrix(PrevViewProj));
            const float HitZ = 3 + HitDistance * RayZ;
            EXPECT_NEAR(Result.x, 1439.5f + 960 * Proj.m00 * Translation / HitZ, 1e-3f);
            EXPECT_NEAR(Result.y, 180.5f, 1e-3f);
            EXPECT_NEAR(Result.z, Proj.m22 + Proj.m32 / HitZ, 1e-6f);
        }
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
