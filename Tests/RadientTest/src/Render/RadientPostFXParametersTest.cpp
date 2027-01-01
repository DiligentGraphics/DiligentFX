/*
 *  Copyright 2026-2027 Diligent Graphics LLC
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

#include "Render/RadientPostFXParameters.hpp"
#include "ScreenSpaceAmbientOcclusion.hpp"
#include "ScreenSpaceReflection.hpp"

#include "gtest/gtest.h"

#include <array>
#include <cmath>

namespace Diligent
{

TEST(RadientPostFXParametersTest, ConvertsToneMappingParameters)
{
    struct ModeMapping
    {
        RADIENT_TONE_MAPPING_MODE RadientMode;
        Int32                     PostFXMode;
    };

    constexpr std::array ModeMappings{
        ModeMapping{RADIENT_TONE_MAPPING_MODE_NONE, TONE_MAPPING_MODE_NONE},
        ModeMapping{RADIENT_TONE_MAPPING_MODE_EXP, TONE_MAPPING_MODE_EXP},
        ModeMapping{RADIENT_TONE_MAPPING_MODE_REINHARD, TONE_MAPPING_MODE_REINHARD},
        ModeMapping{RADIENT_TONE_MAPPING_MODE_REINHARD_MOD, TONE_MAPPING_MODE_REINHARD_MOD},
        ModeMapping{RADIENT_TONE_MAPPING_MODE_UNCHARTED2, TONE_MAPPING_MODE_UNCHARTED2},
        ModeMapping{RADIENT_TONE_MAPPING_MODE_FILMIC_ALU, TONE_MAPPING_MODE_FILMIC_ALU},
        ModeMapping{RADIENT_TONE_MAPPING_MODE_LOGARITHMIC, TONE_MAPPING_MODE_LOGARITHMIC},
        ModeMapping{RADIENT_TONE_MAPPING_MODE_ADAPTIVE_LOG, TONE_MAPPING_MODE_ADAPTIVE_LOG},
        ModeMapping{RADIENT_TONE_MAPPING_MODE_AGX, TONE_MAPPING_MODE_AGX},
        ModeMapping{RADIENT_TONE_MAPPING_MODE_AGX_CUSTOM, TONE_MAPPING_MODE_AGX_CUSTOM},
        ModeMapping{RADIENT_TONE_MAPPING_MODE_PBR_NEUTRAL, TONE_MAPPING_MODE_PBR_NEUTRAL},
        ModeMapping{RADIENT_TONE_MAPPING_MODE_COMMERCE, TONE_MAPPING_MODE_COMMERCE},
    };

    for (const ModeMapping& Mapping : ModeMappings)
    {
        RadientToneMappingDesc Desc;
        Desc.Mode = Mapping.RadientMode;
        EXPECT_EQ(RadientPostFX::MakeToneMappingAttribs(Desc).iToneMappingMode, Mapping.PostFXMode);
    }

    RadientToneMappingDesc Desc;
    Desc.Mode                = RADIENT_TONE_MAPPING_MODE_AGX_CUSTOM;
    Desc.AutoExposure        = False;
    Desc.MiddleGray          = 0.25f;
    Desc.LightAdaptation     = False;
    Desc.WhitePoint          = 4.f;
    Desc.LuminanceSaturation = 0.75f;
    Desc.AgX                 = {0.8f, 1.1f, 1.2f, -0.1f};

    const HLSL::ToneMappingAttribs Attribs = RadientPostFX::MakeToneMappingAttribs(Desc);
    EXPECT_EQ(Attribs.iToneMappingMode, TONE_MAPPING_MODE_AGX_CUSTOM);
    EXPECT_EQ(Attribs.bAutoExposure, FALSE);
    EXPECT_FLOAT_EQ(Attribs.fMiddleGray, Desc.MiddleGray);
    EXPECT_EQ(Attribs.bLightAdaptation, FALSE);
    EXPECT_FLOAT_EQ(Attribs.fWhitePoint, Desc.WhitePoint);
    EXPECT_FLOAT_EQ(Attribs.fLuminanceSaturation, Desc.LuminanceSaturation);
    EXPECT_FLOAT_EQ(Attribs.AgX.Saturation, Desc.AgX.Saturation);
    EXPECT_FLOAT_EQ(Attribs.AgX.Slope, Desc.AgX.Slope);
    EXPECT_FLOAT_EQ(Attribs.AgX.Power, Desc.AgX.Power);
    EXPECT_FLOAT_EQ(Attribs.AgX.Offset, Desc.AgX.Offset);
    EXPECT_EQ(Attribs.Padding0, 0u);
    EXPECT_EQ(Attribs.Padding1, 0u);
}

TEST(RadientPostFXParametersTest, ConvertsBloomParameters)
{
    RadientBloomDesc Desc;
    Desc.Enabled       = True;
    Desc.Intensity     = 0.35f;
    Desc.Threshold     = 1.25f;
    Desc.SoftThreshold = 0.4f;
    Desc.Radius        = 0.9f;

    const HLSL::BloomAttribs Attribs = RadientPostFX::MakeBloomAttribs(Desc);
    EXPECT_FLOAT_EQ(Attribs.Intensity, Desc.Intensity);
    EXPECT_FLOAT_EQ(Attribs.Threshold, Desc.Threshold);
    EXPECT_FLOAT_EQ(Attribs.SoftTreshold, Desc.SoftThreshold);
    EXPECT_FLOAT_EQ(Attribs.Radius, Desc.Radius);
    EXPECT_FLOAT_EQ(Attribs.AlphaInterpolation, 1.f);
    EXPECT_FLOAT_EQ(Attribs.Padding0, 0.f);
    EXPECT_FLOAT_EQ(Attribs.Padding1, 0.f);
    EXPECT_FLOAT_EQ(Attribs.Padding2, 0.f);
}

TEST(RadientPostFXParametersTest, ConvertsTemporalAntiAliasingParameters)
{
    RadientTemporalAntiAliasingDesc Desc;
    Desc.Enabled                 = True;
    Desc.TemporalStabilityFactor = 0.8f;

    const HLSL::TemporalAntiAliasingAttribs Attribs = RadientPostFX::MakeTemporalAntiAliasingAttribs(Desc);
    EXPECT_FLOAT_EQ(Attribs.TemporalStabilityFactor, Desc.TemporalStabilityFactor);
    EXPECT_EQ(Attribs.ResetAccumulation, FALSE);
    EXPECT_EQ(Attribs.SkipRejection, FALSE);
    EXPECT_FLOAT_EQ(Attribs.Padding0, 0.f);
}

TEST(RadientPostFXParametersTest, AppliesTAAQualityProfiles)
{
    using TAA = TemporalAntiAliasing;

    constexpr TAA::FEATURE_FLAGS OtherFlags = TAA::FEATURE_FLAG_GAUSSIAN_WEIGHTING | TAA::FEATURE_FLAG_YCOCG_COLOR_SPACE;
    TAA::FEATURE_FLAGS           Flags      = OtherFlags;

    RadientTemporalAntiAliasingDesc Desc;
    Desc.Enabled                 = True;
    Desc.TemporalStabilityFactor = 0.8f;

    const RadientTemporalAntiAliasingDesc Original = Desc;
    for (const auto Profile : {RADIENT_QUALITY_PROFILE_PERFORMANCE, RADIENT_QUALITY_PROFILE_BALANCED,
                               RADIENT_QUALITY_PROFILE_QUALITY, RADIENT_QUALITY_PROFILE_ULTRA})
    {
        TAA::ApplyQualitySettings(static_cast<POST_FX_QUALITY_PROFILE>(Profile), Flags);
        ASSERT_EQ(ApplyRadientTAAQualitySettings(Profile, Desc), RADIENT_STATUS_OK);
        EXPECT_EQ(Flags, OtherFlags | RadientPostFX::GetTemporalAntiAliasingFeatureFlags(Desc));
        EXPECT_EQ(Desc.Enabled, Original.Enabled);
        EXPECT_EQ(Desc.TemporalStabilityFactor, Original.TemporalStabilityFactor);
    }
}

TEST(RadientPostFXParametersTest, AppliesQualityToTAADesc)
{
    RadientTemporalAntiAliasingDesc Desc;
    const auto                      Original = Desc;
    ASSERT_EQ(ApplyRadientTAAQualitySettings(RADIENT_QUALITY_PROFILE_PERFORMANCE, Desc), RADIENT_STATUS_OK);
    EXPECT_EQ(Desc.HistoryFilter, RADIENT_TAA_HISTORY_FILTER_BILINEAR);
    EXPECT_EQ(Desc.ClippingNeighborhood, RADIENT_TAA_CLIPPING_NEIGHBORHOOD_CROSS);

    const auto Performance = Desc;
    EXPECT_EQ(ApplyRadientTAAQualitySettings(RADIENT_QUALITY_PROFILE_COUNT, Desc), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(Desc, Performance);

    ASSERT_EQ(ApplyRadientTAAQualitySettings(RADIENT_QUALITY_PROFILE_BALANCED, Desc), RADIENT_STATUS_OK);
    EXPECT_EQ(Desc.HistoryFilter, Original.HistoryFilter);
    EXPECT_EQ(Desc.ClippingNeighborhood, Performance.ClippingNeighborhood);

    ASSERT_EQ(ApplyRadientTAAQualitySettings(RADIENT_QUALITY_PROFILE_QUALITY, Desc), RADIENT_STATUS_OK);
    EXPECT_EQ(Desc, Original);
}

TEST(RadientPostFXParametersTest, ConvertsSSAOParameters)
{
    struct AlgorithmMapping
    {
        RADIENT_SSAO_ALGORITHM RadientAlgorithm;
        Uint32                 PostFXAlgorithm;
    };

    constexpr std::array AlgorithmMappings{
        AlgorithmMapping{RADIENT_SSAO_ALGORITHM_GTAO, SSAO_ALGORITHM_GTAO},
        AlgorithmMapping{RADIENT_SSAO_ALGORITHM_HBAO, SSAO_ALGORITHM_HBAO},
        AlgorithmMapping{RADIENT_SSAO_ALGORITHM_VBAO, SSAO_ALGORITHM_VBAO},
    };

    for (const AlgorithmMapping& Mapping : AlgorithmMappings)
    {
        RadientSSAODesc Desc;
        Desc.Algorithm = Mapping.RadientAlgorithm;
        EXPECT_EQ(RadientPostFX::MakeSSAOAttribs(Desc).Algorithm, Mapping.PostFXAlgorithm);
    }

    RadientSSAODesc Desc;
    Desc.Enabled                     = True;
    Desc.Algorithm                   = RADIENT_SSAO_ALGORITHM_VBAO;
    Desc.EffectRadius                = 2.f;
    Desc.EffectFalloffRange          = 0.7f;
    Desc.RadiusMultiplier            = 1.2f;
    Desc.DepthMIPSamplingOffset      = 2.5f;
    Desc.TemporalStabilityFactor     = 0.85f;
    Desc.SpatialReconstructionRadius = 3.f;
    Desc.BitmaskThickness            = 0.6f;
    Desc.SliceCount                  = 2;
    Desc.SamplesPerSlice             = 4;

    const HLSL::ScreenSpaceAmbientOcclusionAttribs Attribs = RadientPostFX::MakeSSAOAttribs(Desc);
    EXPECT_FLOAT_EQ(Attribs.EffectRadius, Desc.EffectRadius);
    EXPECT_FLOAT_EQ(Attribs.EffectFalloffRange, Desc.EffectFalloffRange);
    EXPECT_FLOAT_EQ(Attribs.RadiusMultiplier, Desc.RadiusMultiplier);
    EXPECT_FLOAT_EQ(Attribs.DepthMIPSamplingOffset, Desc.DepthMIPSamplingOffset);
    EXPECT_FLOAT_EQ(Attribs.TemporalStabilityFactor, Desc.TemporalStabilityFactor);
    EXPECT_FLOAT_EQ(Attribs.SpatialReconstructionRadius, Desc.SpatialReconstructionRadius);
    EXPECT_FLOAT_EQ(Attribs.BitmaskThickness, Desc.BitmaskThickness);
    EXPECT_EQ(Attribs.Algorithm, SSAO_ALGORITHM_VBAO);
    EXPECT_EQ(Attribs.SliceCount, Desc.SliceCount);
    EXPECT_EQ(Attribs.SamplesPerSlice, Desc.SamplesPerSlice);
    EXPECT_EQ(Attribs.ResetAccumulation, FALSE);
    EXPECT_FLOAT_EQ(Attribs.AlphaInterpolation, 1.f);
}

// Switch to half resolution and back to the defaults without losing the view's other settings.
TEST(RadientPostFXParametersTest, AppliesSSAOQualityProfiles)
{
    using SSAO = ScreenSpaceAmbientOcclusion;

    RadientSSAODesc Desc;
    Desc.Algorithm       = RADIENT_SSAO_ALGORITHM_VBAO;
    Desc.EffectRadius    = 2.f;
    Desc.SliceCount      = 4;
    Desc.SamplesPerSlice = 4;

    constexpr SSAO::FEATURE_FLAGS            OtherFlags   = SSAO::FEATURE_FLAG_HALF_PRECISION_DEPTH | SSAO::FEATURE_FLAG_OCTAHEDRAL_NORMALS;
    SSAO::FEATURE_FLAGS                      FeatureFlags = OtherFlags;
    HLSL::ScreenSpaceAmbientOcclusionAttribs Attribs      = RadientPostFX::MakeSSAOAttribs(Desc);

    SSAO::ApplyQualitySettings(POST_FX_QUALITY_PROFILE::PERFORMANCE, Attribs, FeatureFlags);
    EXPECT_EQ(FeatureFlags, OtherFlags | SSAO::FEATURE_FLAG_HALF_RESOLUTION);

    const HLSL::ScreenSpaceAmbientOcclusionAttribs Defaults{};
    SSAO::ApplyQualitySettings(POST_FX_QUALITY_PROFILE::QUALITY, Attribs, FeatureFlags);
    EXPECT_EQ(FeatureFlags, OtherFlags);
    EXPECT_EQ(Attribs.SliceCount, Defaults.SliceCount);
    EXPECT_EQ(Attribs.SamplesPerSlice, Defaults.SamplesPerSlice);
    EXPECT_EQ(Attribs.Algorithm, SSAO_ALGORITHM_VBAO);
    EXPECT_FLOAT_EQ(Attribs.EffectRadius, Desc.EffectRadius);
}

// Applying a preset restores sampling settings without changing the view's other SSAO controls.
TEST(RadientPostFXParametersTest, AppliesQualityToSSAODesc)
{
    RadientSSAODesc Desc;
    Desc.Enabled      = True;
    Desc.Algorithm    = RADIENT_SSAO_ALGORITHM_HBAO;
    Desc.EffectRadius = 2.f;

    const RadientSSAODesc Original = Desc;
    ASSERT_EQ(ApplyRadientSSAOQualitySettings(RADIENT_QUALITY_PROFILE_ULTRA, Desc), RADIENT_STATUS_OK);
    const RadientSSAODesc Ultra = Desc;

    ASSERT_EQ(ApplyRadientSSAOQualitySettings(RADIENT_QUALITY_PROFILE_PERFORMANCE, Desc), RADIENT_STATUS_OK);
    EXPECT_TRUE(Desc.HalfResolution);
    EXPECT_LT(Desc.SliceCount, Ultra.SliceCount);
    EXPECT_LT(Desc.SamplesPerSlice, Ultra.SamplesPerSlice);

    const RadientSSAODesc Performance = Desc;
    EXPECT_EQ(ApplyRadientSSAOQualitySettings(RADIENT_QUALITY_PROFILE_COUNT, Desc), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(Desc, Performance);

    ASSERT_EQ(ApplyRadientSSAOQualitySettings(RADIENT_QUALITY_PROFILE_QUALITY, Desc), RADIENT_STATUS_OK);
    EXPECT_EQ(Desc, Original);
}

// Verify that the cutoff and the next float fall on opposite sides of every UNORM8 boundary.
TEST(RadientPostFXParametersTest, SSRRoughnessCutoff)
{
    for (Uint32 Code = 0; Code < 255; ++Code)
    {
        const float Threshold = static_cast<float>(Code) / 255.f;
        const float Cutoff    = RadientPostFX::GetSSRRoughnessCutoff(Threshold);
        const float Next      = std::nextafter(Cutoff, 1.f);
        EXPECT_EQ(std::nearbyint(Cutoff * 255.f), static_cast<float>(Code));
        EXPECT_EQ(std::nearbyint(Next * 255.f), static_cast<float>(Code + 1));
    }

    EXPECT_GE(RadientPostFX::GetSSRRoughnessCutoff(0.3f), 0.3f);
    EXPECT_LT(RadientPostFX::GetSSRRoughnessCutoff(0.5f), 0.5f);
    EXPECT_GE(RadientPostFX::GetSSRRoughnessCutoff(0.7f), 0.7f);
    EXPECT_EQ(RadientPostFX::GetSSRRoughnessCutoff(1.f), 1.f);
}

TEST(RadientPostFXParametersTest, ConvertsSSRParameters)
{
    RadientSSRDesc Desc;
    Desc.Enabled                            = True;
    Desc.DepthBufferThickness               = 0.05f;
    Desc.RoughnessThreshold                 = 0.4f;
    Desc.MostDetailedMip                    = 3;
    Desc.MaxTraversalIntersections          = 64;
    Desc.GGXImportanceSampleBias            = 0.45f;
    Desc.SpatialReconstructionRadius        = 5.f;
    Desc.TemporalRadianceStabilityFactor    = 0.8f;
    Desc.TemporalVarianceStabilityFactor    = 0.7f;
    Desc.BilateralCleanupSpatialSigmaFactor = 1.1f;

    const HLSL::ScreenSpaceReflectionAttribs Attribs = RadientPostFX::MakeSSRAttribs(Desc);
    EXPECT_FLOAT_EQ(Attribs.DepthBufferThickness, Desc.DepthBufferThickness);
    EXPECT_FLOAT_EQ(Attribs.RoughnessThreshold, Desc.RoughnessThreshold);
    EXPECT_EQ(Attribs.MostDetailedMip, Desc.MostDetailedMip);
    EXPECT_EQ(Attribs.MaxTraversalIntersections, Desc.MaxTraversalIntersections);
    EXPECT_FLOAT_EQ(Attribs.GGXImportanceSampleBias, Desc.GGXImportanceSampleBias);
    EXPECT_FLOAT_EQ(Attribs.SpatialReconstructionRadius, Desc.SpatialReconstructionRadius);
    EXPECT_FLOAT_EQ(Attribs.TemporalRadianceStabilityFactor, Desc.TemporalRadianceStabilityFactor);
    EXPECT_FLOAT_EQ(Attribs.TemporalVarianceStabilityFactor, Desc.TemporalVarianceStabilityFactor);
    EXPECT_FLOAT_EQ(Attribs.BilateralCleanupSpatialSigmaFactor, Desc.BilateralCleanupSpatialSigmaFactor);
    EXPECT_EQ(Attribs.IsRoughnessPerceptual, TRUE);
    EXPECT_EQ(Attribs.RoughnessChannel, 3u);
    EXPECT_FLOAT_EQ(Attribs.AlphaInterpolation, 1.f);
}

TEST(RadientPostFXParametersTest, AppliesSSRQualityProfiles)
{
    using SSR = ScreenSpaceReflection;

    constexpr SSR::FEATURE_FLAGS OtherFlags = SSR::FEATURE_FLAG_PREVIOUS_FRAME | SSR::FEATURE_FLAG_OCTAHEDRAL_NORMALS;
    SSR::FEATURE_FLAGS           Flags      = OtherFlags;

    HLSL::ScreenSpaceReflectionAttribs Attribs;
    Attribs.RoughnessChannel = 3;
    Attribs.MostDetailedMip  = 1;

    SSR::ApplyQualitySettings(POST_FX_QUALITY_PROFILE::BALANCED, Attribs, Flags);
    EXPECT_EQ(Flags, OtherFlags | SSR::FEATURE_FLAG_HALF_RESOLUTION);

    SSR::ApplyQualitySettings(POST_FX_QUALITY_PROFILE::QUALITY, Attribs, Flags);
    EXPECT_EQ(Flags, OtherFlags);
    EXPECT_EQ(Attribs.RoughnessChannel, 3u);
    EXPECT_EQ(Attribs.MostDetailedMip, 1u);
}

TEST(RadientPostFXParametersTest, AppliesQualityToSSRDesc)
{
    RadientSSRDesc Desc;
    Desc.RoughnessThreshold          = 0.5f;
    Desc.SpatialReconstructionRadius = 5.f;

    const RadientSSRDesc Original = Desc;
    ASSERT_EQ(ApplyRadientSSRQualitySettings(RADIENT_QUALITY_PROFILE_ULTRA, Desc), RADIENT_STATUS_OK);
    EXPECT_FALSE(Desc.HalfResolution);
    EXPECT_GT(Desc.MaxTraversalIntersections, Original.MaxTraversalIntersections);

    ASSERT_EQ(ApplyRadientSSRQualitySettings(RADIENT_QUALITY_PROFILE_PERFORMANCE, Desc), RADIENT_STATUS_OK);
    EXPECT_TRUE(Desc.HalfResolution);
    EXPECT_LT(Desc.MaxTraversalIntersections, Original.MaxTraversalIntersections);

    const RadientSSRDesc Performance = Desc;
    EXPECT_EQ(ApplyRadientSSRQualitySettings(RADIENT_QUALITY_PROFILE_COUNT, Desc), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(Desc, Performance);

    ASSERT_EQ(ApplyRadientSSRQualitySettings(RADIENT_QUALITY_PROFILE_QUALITY, Desc), RADIENT_STATUS_OK);
    EXPECT_EQ(Desc, Original);
}

TEST(RadientPostFXParametersTest, ConvertsDepthOfFieldParametersAndFlags)
{
    RadientDepthOfFieldDesc Desc;
    Desc.Enabled                 = True;
    Desc.MaxCircleOfConfusion    = 0.02f;
    Desc.TemporalStabilityFactor = 0.8f;
    Desc.BokehKernelRingCount    = 4;
    Desc.BokehKernelRingDensity  = 6;

    const HLSL::DepthOfFieldAttribs Attribs = RadientPostFX::MakeDepthOfFieldAttribs(Desc);
    EXPECT_FLOAT_EQ(Attribs.MaxCircleOfConfusion, Desc.MaxCircleOfConfusion);
    EXPECT_FLOAT_EQ(Attribs.TemporalStabilityFactor, Desc.TemporalStabilityFactor);
    EXPECT_EQ(Attribs.BokehKernelRingCount, static_cast<Int32>(Desc.BokehKernelRingCount));
    EXPECT_EQ(Attribs.BokehKernelRingDensity, static_cast<Int32>(Desc.BokehKernelRingDensity));
    EXPECT_FLOAT_EQ(Attribs.AlphaInterpolation, 1.f);
    EXPECT_FLOAT_EQ(Attribs.Padding0, 0.f);
    EXPECT_FLOAT_EQ(Attribs.Padding1, 0.f);
    EXPECT_FLOAT_EQ(Attribs.Padding2, 0.f);

    Desc.TemporalSmoothing = False;
    Desc.KarisInverse      = False;
    EXPECT_EQ(RadientPostFX::GetDepthOfFieldFeatureFlags(Desc), DepthOfField::FEATURE_FLAG_NONE);

    Desc.TemporalSmoothing = True;
    EXPECT_EQ(RadientPostFX::GetDepthOfFieldFeatureFlags(Desc), DepthOfField::FEATURE_FLAG_ENABLE_TEMPORAL_SMOOTHING);

    Desc.TemporalSmoothing = False;
    Desc.KarisInverse      = True;
    EXPECT_EQ(RadientPostFX::GetDepthOfFieldFeatureFlags(Desc), DepthOfField::FEATURE_FLAG_ENABLE_KARIS_INVERSE);

    Desc.TemporalSmoothing = True;
    EXPECT_EQ(RadientPostFX::GetDepthOfFieldFeatureFlags(Desc),
              DepthOfField::FEATURE_FLAG_ENABLE_TEMPORAL_SMOOTHING |
                  DepthOfField::FEATURE_FLAG_ENABLE_KARIS_INVERSE);
}

} // namespace Diligent
