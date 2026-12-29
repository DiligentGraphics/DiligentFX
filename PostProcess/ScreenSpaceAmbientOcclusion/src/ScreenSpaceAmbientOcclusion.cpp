/*
 *  Copyright 2024-2026 Diligent Graphics LLC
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

#include "ScreenSpaceAmbientOcclusion.hpp"
#include "PostProcess/Common/include/PostFXMipGenerator.hpp"
#include "CommonlyUsedStates.h"
#include "RenderStateCache.hpp"
#include "GraphicsUtilities.h"
#include "MapHelper.hpp"
#include "ScopedDebugGroup.hpp"
#include "GraphicsTypesX.hpp"
#include "imgui.h"
#include "ImGuiUtils.hpp"
#include "ShaderMacroHelper.hpp"

#include <algorithm>

namespace Diligent
{

namespace HLSL
{
#include "Shaders/Common/public/ShaderDefinitions.fxh"
#include "Shaders/PostProcess/ScreenSpaceAmbientOcclusion/public/ScreenSpaceAmbientOcclusionStructures.fxh"
} // namespace HLSL

static constexpr float  OcclusionClearColor[4] = {1.0f, 0.0f, 0.0f, 0.0f};
static constexpr Uint32 MinSliceCount          = 2;
static constexpr Uint32 MaxSliceCount          = 4;
static constexpr Uint32 MinSamplesPerSlice     = 2;
static constexpr Uint32 MaxSamplesPerSlice     = 4;

// Approximate a sharp cutoff without dividing by zero in depth prefiltering and AO sampling.
static constexpr float MinEffectFalloffRange = 0.001f;

// Keep the coarsest history texel at 16x16 screen pixels in both resolution modes.
static constexpr Uint32 GetHistoryMaxMip(bool HalfResolution)
{
    return SSAO_DEPTH_HISTORY_CONVOLUTED_MAX_MIP - (HalfResolution ? 1u : 0u);
}

ScreenSpaceAmbientOcclusion::ScreenSpaceAmbientOcclusion(IRenderDevice* pDevice, const CreateInfo& CI) :
    m_SSAOAttribs{std::make_unique<HLSL::ScreenSpaceAmbientOcclusionAttribs>()},
    m_Settings{CI}
{
    DEV_CHECK_ERR(pDevice != nullptr, "pDevice must not be null");

    RefCntAutoPtr<IBuffer> pBuffer;
    CreateUniformBuffer(pDevice, sizeof(HLSL::ScreenSpaceAmbientOcclusionAttribs), "ScreenSpaceAmbientOcclusion::ConstantBuffer", &pBuffer, USAGE_DEFAULT, BIND_UNIFORM_BUFFER, CPU_ACCESS_NONE, m_SSAOAttribs.get());
    m_Resources.Insert(RESOURCE_IDENTIFIER_CONSTANT_BUFFER, pBuffer);
}

ScreenSpaceAmbientOcclusion::~ScreenSpaceAmbientOcclusion() = default;

void ScreenSpaceAmbientOcclusion::ApplyQualitySettings(POST_FX_QUALITY_PROFILE                   Profile,
                                                       HLSL::ScreenSpaceAmbientOcclusionAttribs& Attribs,
                                                       FEATURE_FLAGS&                            FeatureFlags)
{
    const auto Apply = [&](FEATURE_FLAGS Resolution, Uint32 SliceCount, Uint32 SamplesPerSlice) {
        FeatureFlags            = (FeatureFlags & ~FEATURE_FLAG_HALF_RESOLUTION) | Resolution;
        Attribs.SliceCount      = SliceCount;
        Attribs.SamplesPerSlice = SamplesPerSlice;
    };

    switch (Profile)
    {
        case POST_FX_QUALITY_PROFILE::MAX_PERFORMANCE: return Apply(FEATURE_FLAG_HALF_RESOLUTION, 2, 2);
        case POST_FX_QUALITY_PROFILE::PERFORMANCE: return Apply(FEATURE_FLAG_HALF_RESOLUTION, 2, 3);
        case POST_FX_QUALITY_PROFILE::BALANCED: return Apply(FEATURE_FLAG_HALF_RESOLUTION, 3, 3);
        case POST_FX_QUALITY_PROFILE::QUALITY: return Apply(FEATURE_FLAG_NONE, 2, 3);
        case POST_FX_QUALITY_PROFILE::ULTRA: return Apply(FEATURE_FLAG_NONE, 4, 4);
        case POST_FX_QUALITY_PROFILE::HIGH_QUALITY:
        default: return Apply(FEATURE_FLAG_NONE, 3, 3);
    }
}

void ScreenSpaceAmbientOcclusion::ReleaseShaderBindings()
{
    for (auto& Entry : m_RenderTech)
    {
        Entry.second.pDepthMip   = nullptr;
        Entry.second.pHistoryMip = nullptr;
        Entry.second.SRB.Release();
    }
}

void ScreenSpaceAmbientOcclusion::ReleaseBindings()
{
    ReleaseShaderBindings();
    m_Resources[RESOURCE_IDENTIFIER_OCCLUSION].Release();
    m_pDepthPyramid.reset();
    m_TextureCacheVersion  = 0;
    m_MipChainCacheVersion = 0;
}

void ScreenSpaceAmbientOcclusion::PrepareResources(IRenderDevice* pDevice, IDeviceContext* pDeviceContext, PostFXContext* pPostFXContext, FEATURE_FLAGS FeatureFlags)
{
    DEV_CHECK_ERR(pDevice != nullptr, "pDevice must not be null");
    DEV_CHECK_ERR(pPostFXContext != nullptr, "pPostFXContext must not be null");

    const PostFXContext::FrameDesc&               FrameDesc          = pPostFXContext->GetFrameDesc();
    const PostFXContext::SupportedDeviceFeatures& SupportedFeatures  = pPostFXContext->GetSupportedFeatures();
    const PostFXContext::FEATURE_FLAGS            PostFXFeatureFlags = pPostFXContext->GetFeatureFlags();

    m_CurrentFrameIdx = FrameDesc.Index;

    constexpr FEATURE_FLAGS TargetFlags      = FEATURE_FLAG_HALF_PRECISION_DEPTH | FEATURE_FLAG_HALF_RESOLUTION;
    const bool              FrameSizeChanged = m_BackBufferWidth != FrameDesc.Width || m_BackBufferHeight != FrameDesc.Height;
    const bool              RecreateTargets  = FrameSizeChanged || (m_FeatureFlags & TargetFlags) != (FeatureFlags & TargetFlags);
    m_FeatureFlags                           = FeatureFlags;
    m_UseReverseDepth                        = (PostFXFeatureFlags & PostFXContext::FEATURE_FLAG_REVERSED_DEPTH) != 0;

    PostFXTextureCache&  TextureCache    = pPostFXContext->GetTextureCache();
    PostFXMipChainCache& MipChainCache   = pPostFXContext->GetMipChainCache();
    const bool           UpdateOcclusion = RecreateTargets || m_TextureCacheVersion != TextureCache.GetVersion();
    const bool           UpdateDepth     = RecreateTargets || m_MipChainCacheVersion != MipChainCache.GetVersion();
    if (!UpdateOcclusion && !UpdateDepth)
        return;

    ReleaseShaderBindings();

    const bool   HalfResolution = (FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION) != 0;
    const Uint32 Width          = HalfResolution ? (FrameDesc.Width + 1) / 2 : FrameDesc.Width;
    const Uint32 Height         = HalfResolution ? (FrameDesc.Height + 1) / 2 : FrameDesc.Height;
    const Uint32 HistoryMips    = GetHistoryMaxMip(HalfResolution) + 1;

    if (UpdateOcclusion)
    {
        TextureDesc Desc{"ScreenSpaceAmbientOcclusion::Occlusion", RESOURCE_DIM_TEX_2D,
                         Width, Height, 1, m_BackBufferFormats.Occlusion};
        Desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        Desc.ClearValue.SetColor(Desc.Format, OcclusionClearColor);
        m_Resources.Insert(RESOURCE_IDENTIFIER_OCCLUSION, TextureCache.Get(Desc));
        m_TextureCacheVersion = TextureCache.GetVersion();
    }

    if (UpdateDepth)
    {
        // Keep the R32_FLOAT fallback on devices without filterable R16_UNORM.
        const TextureFormatInfoExt& Unorm16          = pDevice->GetTextureFormatInfoExt(TEX_FORMAT_R16_UNORM);
        const bool                  Unorm16Supported = (Unorm16.BindFlags & BIND_RENDER_TARGET) != 0 && Unorm16.Filterable;
        m_BackBufferFormats.DepthPyramid             = (FeatureFlags & FEATURE_FLAG_HALF_PRECISION_DEPTH) && Unorm16Supported ? TEX_FORMAT_R16_UNORM : TEX_FORMAT_R32_FLOAT;

        // History convolution reuses the occluder pyramid after AO evaluation.
        const TextureDesc Desc{"ScreenSpaceAmbientOcclusion::DepthPyramid", RESOURCE_DIM_TEX_2D,
                               Width, Height, 1, m_BackBufferFormats.DepthPyramid};
        m_pDepthPyramid        = MipChainCache.Get(Desc, std::max(SSAO_DEPTH_PREFILTERED_MAX_MIP + 1u, HistoryMips));
        m_MipChainCacheVersion = MipChainCache.GetVersion();
    }

    if (!m_pDepthPyramid || !m_Resources[RESOURCE_IDENTIFIER_OCCLUSION])
    {
        ReleaseBindings();
        m_BackBufferWidth = m_BackBufferHeight = 0;
        return;
    }

    if (!RecreateTargets)
        return;

    m_LastFrameIdx     = ~0u;
    m_BackBufferWidth  = FrameDesc.Width;
    m_BackBufferHeight = FrameDesc.Height;

    RenderDeviceWithCache_N Device{pDevice};
    {
        TextureDesc Desc;
        Desc.Name      = "ScreenSpaceAmbientOcclusion::OcclusionHistoryConvoluted";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Width     = Width;
        Desc.Height    = Height;
        Desc.Format    = m_BackBufferFormats.Occlusion;
        Desc.MipLevels = std::min(ComputeMipLevelsCount(Desc.Width, Desc.Height), HistoryMips);
        Desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        Desc.ClearValue.SetColor(Desc.Format, OcclusionClearColor);

        const RefCntAutoPtr<ITexture> pHistory = Device.CreateTexture(Desc);
        RefCntAutoPtr<ITexture>       pIntermediate;
        if (!SupportedFeatures.TextureSubresourceViews)
        {
            Desc.Name     = "ScreenSpaceAmbientOcclusion::OcclusionConvolutedIntermediate";
            pIntermediate = Device.CreateTexture(Desc);
        }
        m_pConvolutedHistory = std::make_unique<PostFXMipChain>(pHistory, pIntermediate, HistoryMips);
    }

    m_Resources[RESOURCE_IDENTIFIER_DEPTH_HALF_RES].Release();
    m_Resources[RESOURCE_IDENTIFIER_OCCLUSION_UPSAMPLED].Release();
    if (HalfResolution)
    {
        TextureDesc Desc{"ScreenSpaceAmbientOcclusion::HalfResDepth", RESOURCE_DIM_TEX_2D,
                         Width, Height, 1, m_BackBufferFormats.HalfResDepth};
        Desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        m_Resources.Insert(RESOURCE_IDENTIFIER_DEPTH_HALF_RES, Device.CreateTexture(Desc));

        // The final result must survive other effects reusing the cached occlusion texture.
        Desc.Name   = "ScreenSpaceAmbientOcclusion::OcclusionUpsampled";
        Desc.Width  = m_BackBufferWidth;
        Desc.Height = m_BackBufferHeight;
        Desc.Format = m_BackBufferFormats.Occlusion;
        Desc.ClearValue.SetColor(Desc.Format, OcclusionClearColor);
        m_Resources.Insert(RESOURCE_IDENTIFIER_OCCLUSION_UPSAMPLED, Device.CreateTexture(Desc));
    }

    const auto CreateHistoryTexture = [&](RESOURCE_IDENTIFIER Id, const char* Name, TEXTURE_FORMAT Format) {
        TextureDesc Desc{Name, RESOURCE_DIM_TEX_2D, Width, Height, 1, Format};
        Desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        Desc.ClearValue.SetColor(Format, OcclusionClearColor);

        RefCntAutoPtr<ITexture> pTexture = Device.CreateTexture(Desc);
        pPostFXContext->ClearRenderTarget({pDevice, nullptr, pDeviceContext}, pTexture, Desc.ClearValue.Color);
        m_Resources.Insert(Id, pTexture);
    };

    CreateHistoryTexture(RESOURCE_IDENTIFIER_OCCLUSION_HISTORY_LENGTH0, "ScreenSpaceAmbientOcclusion::OcclusionHistoryLength0", m_BackBufferFormats.HistoryLength);
    CreateHistoryTexture(RESOURCE_IDENTIFIER_OCCLUSION_HISTORY_LENGTH1, "ScreenSpaceAmbientOcclusion::OcclusionHistoryLength1", m_BackBufferFormats.HistoryLength);
    CreateHistoryTexture(RESOURCE_IDENTIFIER_OCCLUSION_HISTORY_RESOLVED, "ScreenSpaceAmbientOcclusion::OcclusionHistoryResolved", m_BackBufferFormats.Occlusion);
}

POST_FX_EXECUTION_STATUS ScreenSpaceAmbientOcclusion::Execute(const RenderAttributes& RenderAttribs)
{
    DEV_CHECK_ERR(RenderAttribs.pDevice != nullptr, "RenderAttribs.pDevice must not be null");
    DEV_CHECK_ERR(RenderAttribs.pDeviceContext != nullptr, "RenderAttribs.pDeviceContext must not be null");
    DEV_CHECK_ERR(RenderAttribs.pPostFXContext != nullptr, "RenderAttribs.pPostFXContext must not be null");

    DEV_CHECK_ERR(RenderAttribs.pDepthBufferSRV != nullptr, "RenderAttribs.pDepthBufferSRV must not be null");
    DEV_CHECK_ERR(RenderAttribs.pNormalBufferSRV != nullptr, "RenderAttribs.pNormalBufferSRV must not be null");
    DEV_CHECK_ERR(RenderAttribs.pSSAOAttribs != nullptr, "RenderAttribs.pSSAOAttribs must not be null");

    if (!m_pDepthPyramid)
        return POST_FX_EXECUTION_STATUS_FAILED;

    ScopedDebugGroup DebugGroupGlobal{RenderAttribs.pDeviceContext, "ScreenSpaceAmbientOcclusion"};

    const HLSL::ScreenSpaceAmbientOcclusionAttribs& Attribs = *RenderAttribs.pSSAOAttribs;
    if (Attribs.EffectRadius * Attribs.RadiusMultiplier == 0.f)
    {
        ComputePlaceholderTexture(RenderAttribs);
        return POST_FX_EXECUTION_STATUS_READY;
    }

    m_Algorithm       = static_cast<ALGORITHM_TYPE>(Attribs.Algorithm);
    m_SliceCount      = std::clamp(Attribs.SliceCount, MinSliceCount, MaxSliceCount);
    m_SamplesPerSlice = std::clamp(Attribs.SamplesPerSlice, MinSamplesPerSlice, MaxSamplesPerSlice);

    const bool AllPSOsReady = PrepareShadersAndPSO(RenderAttribs) && RenderAttribs.pPostFXContext->IsPSOsReady();
    UpdateConstantBuffer(RenderAttribs, !AllPSOsReady);

    if (AllPSOsReady)
    {
        ITextureView* pHalfResDepthSRV = nullptr;
        if (m_FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION)
        {
            ComputeDownsampledDepth(RenderAttribs);
            pHalfResDepthSRV = m_Resources[RESOURCE_IDENTIFIER_DEPTH_HALF_RES].GetTextureSRV();
        }

        ComputePrefilteredDepth(RenderAttribs);
        ComputeAmbientOcclusion(RenderAttribs, pHalfResDepthSRV);
        ComputeTemporalAccumulation(RenderAttribs);
        ComputeConvolutedDepthHistory(RenderAttribs, pHalfResDepthSRV);
        ComputeResampledHistory(RenderAttribs);
        ComputeSpatialReconstruction(RenderAttribs, pHalfResDepthSRV != nullptr ? pHalfResDepthSRV : RenderAttribs.pDepthBufferSRV);
        if (m_FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION)
        {
            ComputeBilateralUpsampling(RenderAttribs);
        }
        m_LastFrameIdx = m_CurrentFrameIdx;
    }
    else
    {
        ComputePlaceholderTexture(RenderAttribs);
    }

    return AllPSOsReady ?
        POST_FX_EXECUTION_STATUS_READY :
        POST_FX_EXECUTION_STATUS_PENDING;
}

bool ScreenSpaceAmbientOcclusion::UpdateUI(HLSL::ScreenSpaceAmbientOcclusionAttribs& SSAOAttribs, FEATURE_FLAGS& FeatureFlags)
{
    const char* AlgorithmTypeNames[] = {"GTAO", "HBAO", "VBAO"};

    int  AlgorithmType             = SSAOAttribs.Algorithm;
    bool FeatureHalfResolution     = (FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION) != 0;
    bool FeatureHalfPrecisionDepth = (FeatureFlags & FEATURE_FLAG_HALF_PRECISION_DEPTH) != 0;

    bool AttribsChanged = false;

    if (ImGui::Combo("Algorithm", &AlgorithmType, AlgorithmTypeNames, _countof(AlgorithmTypeNames)))
        AttribsChanged = true;
    ImGui::HelpMarker("GTAO uses a cosine-weighted sum to calculate AO. HBAO weights the contribution from all directions uniformly. "
                      "VBAO (Visibility Bitmask) encodes the occlusion of 32 hemisphere sectors per slice, accounting for a constant "
                      "occluder thickness so that light can pass behind thin geometry such as fences and foliage");
    SSAOAttribs.Algorithm = AlgorithmType;

    if (ImGui::SliderScalar("Slice Count", ImGuiDataType_U32, &SSAOAttribs.SliceCount, &MinSliceCount, &MaxSliceCount, nullptr, ImGuiSliderFlags_AlwaysClamp))
    {
        AttribsChanged = true;
    }
    ImGui::HelpMarker("More angular slices reduce noise at the cost of additional depth samples");

    if (ImGui::SliderScalar("Samples per Slice", ImGuiDataType_U32, &SSAOAttribs.SamplesPerSlice, &MinSamplesPerSlice, &MaxSamplesPerSlice, nullptr, ImGuiSliderFlags_AlwaysClamp))
    {
        AttribsChanged = true;
    }
    ImGui::HelpMarker("Each radial step samples depth on both sides of the slice");

    if (AlgorithmType == static_cast<int>(ALGORITHM_TYPE_VBAO))
    {
        if (ImGui::SliderFloat("Bitmask Thickness", &SSAOAttribs.BitmaskThickness, 0.05f, 2.0f))
            AttribsChanged = true;
        ImGui::HelpMarker("View-space occluder thickness used by VBAO. Larger values let more light pass behind thin surfaces");
    }

    if (ImGui::SliderFloat("Effect Radius", &SSAOAttribs.EffectRadius, 0.0f, 10.0f))
        AttribsChanged = true;
    ImGui::HelpMarker("World-space radius of ambient occlusion. Zero disables occlusion.");

    if (ImGui::SliderFloat("Effect Falloff Range", &SSAOAttribs.EffectFalloffRange, 0.0f, 1.0f))
        AttribsChanged = true;
    ImGui::HelpMarker("Fraction of the radius over which occlusion fades. Zero gives a nearly sharp cutoff.");

    if (ImGui::SliderFloat("Radius Multiplier", &SSAOAttribs.RadiusMultiplier, 0.3f, 3.0f))
        AttribsChanged = true;
    ImGui::HelpMarker("The value allows using different value as compared to the ground truth radius to counter inherent screen space biases");

    if (ImGui::SliderFloat("Depth MIP Sampling Offset", &SSAOAttribs.DepthMIPSamplingOffset, 2.0, 6.0))
        AttribsChanged = true;
    ImGui::HelpMarker("Defines the main trade-off between the performance (memory bandwidth) and quality (temporal stability is affected first, followed by thin objects)");

    if (ImGui::SliderFloat("Temporal Stability Factor", &SSAOAttribs.TemporalStabilityFactor, 0.0, 1.0))
        AttribsChanged = true;
    ImGui::HelpMarker("Limits the weight of previous frames in the temporal blend. Zero uses only the current frame.");

    if (ImGui::SliderFloat("Spatial Reconstruction", &SSAOAttribs.SpatialReconstructionRadius, 0.0, 8.0))
        AttribsChanged = true;
    ImGui::HelpMarker("Controls the kernel size in the spatial reconstruction step. Increasing the value increases the deviation from the ground truth but reduces the noise");

    if (ImGui::Checkbox("Enable Half Resolution", &FeatureHalfResolution))
        AttribsChanged = true;
    ImGui::HelpMarker("Calculate ambient occlusion at half resolution");

    if (ImGui::Checkbox("Enable Half Precision Depth", &FeatureHalfPrecisionDepth))
        AttribsChanged = true;
    ImGui::HelpMarker("Use 16-bit depth to compute ambient occlusion");


    auto ResetStateFeatureMask = [](FEATURE_FLAGS& FeatureFlags, FEATURE_FLAGS Flag, bool State) {
        if (State)
            FeatureFlags |= Flag;
        else
            FeatureFlags &= ~Flag;
    };

    ResetStateFeatureMask(FeatureFlags, FEATURE_FLAG_HALF_RESOLUTION, FeatureHalfResolution);
    ResetStateFeatureMask(FeatureFlags, FEATURE_FLAG_HALF_PRECISION_DEPTH, FeatureHalfPrecisionDepth);

    return AttribsChanged;
}

ITextureView* ScreenSpaceAmbientOcclusion::GetAmbientOcclusionSRV() const
{
    if (!m_pDepthPyramid)
        return nullptr;

    const RESOURCE_IDENTIFIER Output = (m_FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION) ?
        RESOURCE_IDENTIFIER_OCCLUSION_UPSAMPLED :
        RESOURCE_IDENTIFIER_OCCLUSION_HISTORY_RESOLVED;
    return m_Resources[Output].GetTextureSRV();
}

bool ScreenSpaceAmbientOcclusion::PrepareShadersAndPSO(const RenderAttributes& RenderAttribs)
{
    const PostFXContext::SupportedDeviceFeatures& SupportedFeatures = RenderAttribs.pPostFXContext->GetSupportedFeatures();
    const SHADER_COMPILE_FLAGS                    ShaderFlags       = RenderAttribs.pPostFXContext->GetShaderCompileFlags(m_Settings.EnableAsyncCreation);
    const PSO_CREATE_FLAGS                        PSOFlags          = m_Settings.EnableAsyncCreation ? PSO_CREATE_FLAG_ASYNCHRONOUS : PSO_CREATE_FLAG_NONE;

    const bool        HalfResolution = (m_FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION) != 0;
    ShaderMacroHelper Macros;
    Macros.Add("SSAO_OPTION_INVERTED_DEPTH", m_UseReverseDepth);
    Macros.Add("SUPPORTED_SHADER_SRV", SupportedFeatures.TextureSubresourceViews);
    Macros.Add("SSAO_OPTION_HALF_RESOLUTION", HalfResolution);
    Macros.Add("SSAO_HISTORY_MAX_MIP", GetHistoryMaxMip(HalfResolution));
    Macros.Add("POSTFX_OPTION_OCTAHEDRAL_NORMALS", (m_FeatureFlags & FEATURE_FLAG_OCTAHEDRAL_NORMALS) != 0);
    Macros.Add("SSAO_OPTION_HALF_PRECISION_DEPTH", m_BackBufferFormats.DepthPyramid == TEX_FORMAT_R16_UNORM);

    bool AllPSOsReady = true;

    if (HalfResolution)
    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_DOWNSAMPLED_DEPTH_BUFFER);

        if (!RenderTech.IsInitializedPSO())
        {
            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, {}, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "SSAO_ComputeDownsampledDepth.fx", "ComputeDownsampledDepthPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "cbCameraAttribs", SHADER_RESOURCE_VARIABLE_TYPE_STATIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU);

            RenderTech.InitializePSO(RenderAttribs.pDevice,
                                     nullptr, "ScreenSpaceAmbientOcclusion::ComputeDownsampledDepth",
                                     VS, PS, ResourceLayout,
                                     {
                                         m_BackBufferFormats.HalfResDepth,
                                         m_BackBufferFormats.DepthPyramid,
                                     },
                                     TEX_FORMAT_UNKNOWN,
                                     DSS_DisableDepth, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_PREFILTERED_DEPTH_BUFFER);
        if (!RenderTech.IsInitializedPSO())
        {
            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, {}, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "SSAO_ComputePrefilteredDepthBuffer.fx", "ComputePrefilteredDepthBufferPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "cbCameraAttribs", SHADER_RESOURCE_VARIABLE_TYPE_STATIC);
            ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "cbScreenSpaceAmbientOcclusionAttribs", SHADER_RESOURCE_VARIABLE_TYPE_STATIC);

            ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_SourceDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU);
            if (!SupportedFeatures.TextureSubresourceViews)
            {
                // WebGL requires an immutable sampler for the full mip chain.
                ResourceLayout.AddImmutableSampler(SHADER_TYPE_PIXEL, "g_SourceDepth", Sam_PointWrap);
            }

            RenderTech.InitializePSO(RenderAttribs.pDevice,
                                     RenderAttribs.pStateCache, "ScreenSpaceAmbientOcclusion::ComputePrefilteredDepthBuffer",
                                     VS, PS, ResourceLayout,
                                     {
                                         m_BackBufferFormats.DepthPyramid,
                                     },
                                     TEX_FORMAT_UNKNOWN,
                                     DSS_DisableDepth, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_AMBIENT_OCCLUSION);
        if (!RenderTech.IsInitializedPSO())
        {
            ShaderMacroHelper AmbientOcclusionMacros = Macros;
            AmbientOcclusionMacros.Add("SSAO_ALGORITHM", static_cast<int>(m_Algorithm));
            AmbientOcclusionMacros.Add("SSAO_SLICE_COUNT", static_cast<int>(m_SliceCount));
            AmbientOcclusionMacros.Add("SSAO_SAMPLES_PER_SLICE", static_cast<int>(m_SamplesPerSlice));

            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, {}, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "SSAO_ComputeAmbientOcclusion.fx", "ComputeAmbientOcclusionPS",
                SHADER_TYPE_PIXEL, AmbientOcclusionMacros, ShaderFlags);

            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "cbCameraAttribs", SHADER_RESOURCE_VARIABLE_TYPE_STATIC)
                .AddVariable(SHADER_TYPE_PIXEL, "cbScreenSpaceAmbientOcclusionAttribs", SHADER_RESOURCE_VARIABLE_TYPE_STATIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TexturePrefilteredDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureNormal", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureBlueNoise", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddImmutableSampler(SHADER_TYPE_PIXEL, "g_TexturePrefilteredDepth", Sam_PointClamp);

            if (HalfResolution)
            {
                ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_TextureHalfDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU);
            }

            RenderTech.InitializePSO(RenderAttribs.pDevice,
                                     RenderAttribs.pStateCache, "ScreenSpaceAmbientOcclusion::ComputeAmbientOcclusion",
                                     VS, PS, ResourceLayout,
                                     {m_BackBufferFormats.Occlusion},
                                     TEX_FORMAT_UNKNOWN,
                                     DSS_DisableDepth, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    if (HalfResolution)
    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_BILATERAL_UPSAMPLING);
        if (!RenderTech.IsInitializedPSO())
        {
            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, {}, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "SSAO_ComputeBilateralUpsampling.fx", "ComputeBilateralUpsamplingPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "cbCameraAttribs", SHADER_RESOURCE_VARIABLE_TYPE_STATIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureHalfDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureOcclusion", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);

            RenderTech.InitializePSO(RenderAttribs.pDevice,
                                     RenderAttribs.pStateCache, "ScreenSpaceAmbientOcclusion::ComputeBilateralUpsampling",
                                     VS, PS, ResourceLayout,
                                     {
                                         m_BackBufferFormats.Occlusion,
                                     },
                                     TEX_FORMAT_UNKNOWN,
                                     DSS_DisableDepth, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_TEMPORAL_ACCUMULATION);
        if (!RenderTech.IsInitializedPSO())
        {
            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, {}, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "SSAO_ComputeTemporalAccumulation.fx", "ComputeTemporalAccumulationPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "cbCameraAttribs", SHADER_RESOURCE_VARIABLE_TYPE_STATIC)
                .AddVariable(SHADER_TYPE_PIXEL, "cbScreenSpaceAmbientOcclusionAttribs", SHADER_RESOURCE_VARIABLE_TYPE_STATIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureCurrOcclusion", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TexturePrevOcclusion", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureHistory", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureCurrDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TexturePrevDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureMotion", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddImmutableSampler(SHADER_TYPE_PIXEL, "g_TextureCurrOcclusion", Sam_LinearClamp);

            RenderTech.InitializePSO(RenderAttribs.pDevice,
                                     RenderAttribs.pStateCache, "ScreenSpaceAmbientOcclusion::ComputeTemporalAccumulation",
                                     VS, PS, ResourceLayout,
                                     {
                                         m_BackBufferFormats.Occlusion,
                                         m_BackBufferFormats.HistoryLength,
                                     },
                                     TEX_FORMAT_UNKNOWN,
                                     DSS_DisableDepth, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_CONVOLUTED_DEPTH_HISTORY);
        if (!RenderTech.IsInitializedPSO())
        {
            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, {}, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "SSAO_ComputeConvolutedDepthHistory.fx", "ComputeConvolutedDepthHistoryPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_SourceHistory", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);
            ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_SourceDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU);
            if (!SupportedFeatures.TextureSubresourceViews)
            {
                // WebGL requires immutable samplers for the full mip chains.
                ResourceLayout.AddImmutableSampler(SHADER_TYPE_PIXEL, "g_SourceHistory", Sam_PointWrap);
                ResourceLayout.AddImmutableSampler(SHADER_TYPE_PIXEL, "g_SourceDepth", Sam_PointWrap);
            }

            RenderTech.InitializePSO(RenderAttribs.pDevice,
                                     RenderAttribs.pStateCache, "ScreenSpaceAmbientOcclusion::ComputeConvolutedDepthHistory",
                                     VS, PS, ResourceLayout,
                                     {
                                         m_BackBufferFormats.Occlusion,
                                         m_BackBufferFormats.DepthPyramid,
                                     },
                                     TEX_FORMAT_UNKNOWN,
                                     DSS_DisableDepth, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_RESAMPLED_HISTORY);
        if (!RenderTech.IsInitializedPSO())
        {
            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, {}, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "SSAO_ComputeResampledHistory.fx", "ComputeResampledHistoryPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "cbCameraAttribs", SHADER_RESOURCE_VARIABLE_TYPE_STATIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureOcclusion", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureHistory", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureNormal", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU);

            if (RenderAttribs.pDevice->GetDeviceInfo().IsGLDevice())
            {
                // OpenGL requires a mipmapped minification filter for texelFetch above the base level.
                ResourceLayout.AddImmutableSampler(SHADER_TYPE_PIXEL, "g_TextureOcclusion", Sam_PointClamp);
                ResourceLayout.AddImmutableSampler(SHADER_TYPE_PIXEL, "g_TextureDepth", Sam_PointClamp);
            }

            RenderTech.InitializePSO(RenderAttribs.pDevice,
                                     RenderAttribs.pStateCache, "ScreenSpaceAmbientOcclusion::ComputeResampledHistory",
                                     VS, PS, ResourceLayout,
                                     {
                                         m_BackBufferFormats.Occlusion,
                                     },
                                     TEX_FORMAT_UNKNOWN,
                                     DSS_DisableDepth, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_SPATIAL_RECONSTRUCTION);
        if (!RenderTech.IsInitializedPSO())
        {
            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, {}, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "SSAO_ComputeSpatialReconstruction.fx", "ComputeSpatialReconstructionPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "cbCameraAttribs", SHADER_RESOURCE_VARIABLE_TYPE_STATIC)
                .AddVariable(SHADER_TYPE_PIXEL, "cbScreenSpaceAmbientOcclusionAttribs", SHADER_RESOURCE_VARIABLE_TYPE_STATIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureOcclusion", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureNormal", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureHistory", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);

            RenderTech.InitializePSO(RenderAttribs.pDevice,
                                     RenderAttribs.pStateCache, "ScreenSpaceAmbientOcclusion::ComputeSpatialReconstruction",
                                     VS, PS, ResourceLayout,
                                     {
                                         m_BackBufferFormats.Occlusion,
                                     },
                                     TEX_FORMAT_UNKNOWN,
                                     DSS_DisableDepth, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    return AllPSOsReady;
}

void ScreenSpaceAmbientOcclusion::UpdateConstantBuffer(const RenderAttributes& RenderAttribs, bool ResetTimer)
{
    if (ResetTimer)
        m_FrameTimer.Restart();

    HLSL::ScreenSpaceAmbientOcclusionAttribs Attribs = *RenderAttribs.pSSAOAttribs;
    Attribs.SliceCount                               = m_SliceCount;
    Attribs.SamplesPerSlice                          = m_SamplesPerSlice;
    Attribs.EffectFalloffRange                       = std::max(Attribs.EffectFalloffRange, MinEffectFalloffRange);
    Attribs.AlphaInterpolation                       = RenderAttribs.pPostFXContext->GetTransitionAlpha(m_FrameTimer.GetElapsedTimef());
    Attribs.ResetAccumulation =
        m_LastFrameIdx == ~0u ||                               // No history on the first frame
        m_CurrentFrameIdx != m_LastFrameIdx + 1 ||             // Reset history if frames were skipped
        m_SSAOAttribs->SliceCount != m_SliceCount ||           // The angular sampling pattern changed
        m_SSAOAttribs->SamplesPerSlice != m_SamplesPerSlice || // The radial sampling pattern changed
        Attribs.ResetAccumulation != 0;                        // Reset history if requested

    if (memcmp(&Attribs, m_SSAOAttribs.get(), sizeof(Attribs)) != 0)
    {
        *m_SSAOAttribs = Attribs;
        RenderAttribs.pDeviceContext->UpdateBuffer(m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER].AsBuffer(), 0, sizeof(Attribs), m_SSAOAttribs.get(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    }
}

void ScreenSpaceAmbientOcclusion::ComputeDownsampledDepth(const RenderAttributes& RenderAttribs)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_DOWNSAMPLED_DEPTH_BUFFER);

    if (!RenderTech.IsInitializedSRB())
    {
        ShaderResourceVariableX{RenderTech.PSO, SHADER_TYPE_PIXEL, "cbCameraAttribs"}.Set(RenderAttribs.pPostFXContext->GetCameraAttribsCB(), SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
        RenderTech.InitializeSRB(true);
    }

    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureDepth"}.Set(RenderAttribs.pDepthBufferSRV);

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeDownsampledDepth"};

    ITextureView* pRTVs[] = {
        m_Resources[RESOURCE_IDENTIFIER_DEPTH_HALF_RES].GetTextureRTV(),
        m_pDepthPyramid->RTVs[0],
    };

    RenderAttribs.pDeviceContext->SetRenderTargets(_countof(pRTVs), pRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    RenderAttribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    RenderAttribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void ScreenSpaceAmbientOcclusion::ComputePrefilteredDepth(const RenderAttributes& RenderAttribs)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_PREFILTERED_DEPTH_BUFFER);

    if (!RenderTech.IsInitializedSRB())
    {
        ShaderResourceVariableX{RenderTech.PSO, SHADER_TYPE_PIXEL, "cbCameraAttribs"}.Set(RenderAttribs.pPostFXContext->GetCameraAttribsCB(), SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
        ShaderResourceVariableX{RenderTech.PSO, SHADER_TYPE_PIXEL, "cbScreenSpaceAmbientOcclusionAttribs"}.Set(m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER]);
        RenderTech.InitializeSRB(true);
        RenderTech.pDepthMip = RenderTech.SRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_SourceDepth");
    }

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeHierarchicalDepthBuffer"};

    if (m_FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION)
    {
        // Downsampling wrote occluder depth directly to mip zero. GenerateMips
        // also initializes the sampling copy on devices without per-mip views.
        const PostFX::MipTarget Targets[] = {{*m_pDepthPyramid, RenderTech.pDepthMip}};
        PostFX::GenerateMips(RenderAttribs.pDeviceContext, RenderAttribs.pPostFXContext->GetSupportedFeatures(),
                             RenderTech, SSAO_DEPTH_PREFILTERED_MAX_MIP + 1, Targets);
        return;
    }

    RenderAttribs.pPostFXContext->BuildDepthPyramid(
        {RenderAttribs.pDevice, RenderAttribs.pStateCache, RenderAttribs.pDeviceContext},
        RenderAttribs.pDepthBufferSRV, RenderTech, SSAO_DEPTH_PREFILTERED_MAX_MIP + 1,
        {*m_pDepthPyramid, RenderTech.pDepthMip});
}

void ScreenSpaceAmbientOcclusion::ComputeAmbientOcclusion(const RenderAttributes& RenderAttribs, ITextureView* pHalfResDepthSRV)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_AMBIENT_OCCLUSION);

    if (!RenderTech.IsInitializedSRB())
    {
        ShaderResourceVariableX{RenderTech.PSO, SHADER_TYPE_PIXEL, "cbCameraAttribs"}.Set(RenderAttribs.pPostFXContext->GetCameraAttribsCB(), SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
        ShaderResourceVariableX{RenderTech.PSO, SHADER_TYPE_PIXEL, "cbScreenSpaceAmbientOcclusionAttribs"}.Set(m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER]);
        RenderTech.InitializeSRB(true);
    }

    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TexturePrefilteredDepth"}.Set(m_pDepthPyramid->GetSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureNormal"}.Set(RenderAttribs.pNormalBufferSRV);
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureBlueNoise"}.Set(RenderAttribs.pPostFXContext->Get2DBlueNoiseSRV(PostFXContext::BLUE_NOISE_DIMENSION_ZW));
    if (pHalfResDepthSRV != nullptr)
    {
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureHalfDepth"}.Set(pHalfResDepthSRV);
    }

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeAmbientOcclusion"};

    ITextureView* pRTV = m_Resources[RESOURCE_IDENTIFIER_OCCLUSION].GetTextureRTV();

    RenderAttribs.pDeviceContext->SetRenderTargets(1, &pRTV, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->ClearRenderTarget(pRTV, OcclusionClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    RenderAttribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    RenderAttribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void ScreenSpaceAmbientOcclusion::ComputeBilateralUpsampling(const RenderAttributes& RenderAttribs)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_BILATERAL_UPSAMPLING);

    if (!RenderTech.IsInitializedSRB())
    {
        ShaderResourceVariableX{RenderTech.PSO, SHADER_TYPE_PIXEL, "cbCameraAttribs"}.Set(RenderAttribs.pPostFXContext->GetCameraAttribsCB(), SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
        RenderTech.InitializeSRB(true);
    }

    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureDepth"}.Set(RenderAttribs.pDepthBufferSRV);
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureHalfDepth"}.Set(m_Resources[RESOURCE_IDENTIFIER_DEPTH_HALF_RES].GetTextureSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureOcclusion"}.Set(m_Resources[RESOURCE_IDENTIFIER_OCCLUSION_HISTORY_RESOLVED].GetTextureSRV());

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeBilateralUpsampling"};

    ITextureView* pRTVs[] = {
        m_Resources[RESOURCE_IDENTIFIER_OCCLUSION_UPSAMPLED].GetTextureRTV(),
    };

    RenderAttribs.pDeviceContext->SetRenderTargets(1, pRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    RenderAttribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    RenderAttribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void ScreenSpaceAmbientOcclusion::ComputePlaceholderTexture(const RenderAttributes& RenderAttribs)
{
    PostFXContext::TextureOperationAttribs CopyAttribs;
    CopyAttribs.pDevice        = RenderAttribs.pDevice;
    CopyAttribs.pDeviceContext = RenderAttribs.pDeviceContext;

    float ClearColor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    RenderAttribs.pPostFXContext->ClearRenderTarget(CopyAttribs, GetAmbientOcclusionSRV()->GetTexture(), ClearColor);

    // No new history was produced for this frame.
    m_LastFrameIdx = ~0u;
}

void ScreenSpaceAmbientOcclusion::ComputeTemporalAccumulation(const RenderAttributes& RenderAttribs)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_TEMPORAL_ACCUMULATION);

    if (!RenderTech.IsInitializedSRB())
    {
        ShaderResourceVariableX{RenderTech.PSO, SHADER_TYPE_PIXEL, "cbCameraAttribs"}.Set(RenderAttribs.pPostFXContext->GetCameraAttribsCB(), SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
        ShaderResourceVariableX{RenderTech.PSO, SHADER_TYPE_PIXEL, "cbScreenSpaceAmbientOcclusionAttribs"}.Set(m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER]);
        RenderTech.InitializeSRB(true);
    }

    const Uint32 FrameIndex   = RenderAttribs.pPostFXContext->GetFrameDesc().Index;
    const Uint32 CurrFrameIdx = (FrameIndex + 0) & 0x01;
    const Uint32 PrevFrameIdx = (FrameIndex + 1) & 0x01;

    // Spatial reconstruction overwrites the previous frame's resolved AO only after this pass has read it.
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureCurrOcclusion"}.Set(m_Resources[RESOURCE_IDENTIFIER_OCCLUSION].GetTextureSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TexturePrevOcclusion"}.Set(m_Resources[RESOURCE_IDENTIFIER_OCCLUSION_HISTORY_RESOLVED].GetTextureSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureHistory"}.Set(m_Resources[RESOURCE_IDENTIFIER_OCCLUSION_HISTORY_LENGTH0 + PrevFrameIdx].GetTextureSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureCurrDepth"}.Set(RenderAttribs.pPostFXContext->GetReprojectedDepth());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TexturePrevDepth"}.Set(RenderAttribs.pPostFXContext->GetPreviousDepth());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureMotion"}.Set(RenderAttribs.pPostFXContext->GetClosestMotionVectors());

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeTemporalAccumulation"};

    // Write accumulated AO directly to the first mip of the history pyramid.
    ITextureView* pRTVs[] = {
        m_pConvolutedHistory->RTVs[0],
        m_Resources[RESOURCE_IDENTIFIER_OCCLUSION_HISTORY_LENGTH0 + CurrFrameIdx].GetTextureRTV(),
    };

    RenderAttribs.pDeviceContext->SetRenderTargets(_countof(pRTVs), pRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    RenderAttribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    RenderAttribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void ScreenSpaceAmbientOcclusion::ComputeConvolutedDepthHistory(const RenderAttributes& RenderAttribs, ITextureView* pHalfResDepthSRV)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_CONVOLUTED_DEPTH_HISTORY);

    if (!RenderTech.IsInitializedSRB())
    {
        RenderTech.InitializeSRB(false);
        RenderTech.pHistoryMip = RenderTech.SRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_SourceHistory");
        RenderTech.pDepthMip   = RenderTech.SRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_SourceDepth");
    }

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeConvolutedDepthHistory"};

    // Restore receiver depth for half-resolution history. At full resolution
    // the prefilter pass already populated mip zero with the scene depth.
    const PostFXDepthPyramidBuilder::Target History{*m_pConvolutedHistory, RenderTech.pHistoryMip};
    RenderAttribs.pPostFXContext->BuildDepthPyramid(
        {RenderAttribs.pDevice, RenderAttribs.pStateCache, RenderAttribs.pDeviceContext},
        pHalfResDepthSRV, RenderTech, static_cast<Uint32>(m_pConvolutedHistory->RTVs.size()),
        {*m_pDepthPyramid, RenderTech.pDepthMip}, &History);
}

void ScreenSpaceAmbientOcclusion::ComputeResampledHistory(const RenderAttributes& RenderAttribs)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_RESAMPLED_HISTORY);

    if (!RenderTech.IsInitializedSRB())
    {
        ShaderResourceVariableX{RenderTech.PSO, SHADER_TYPE_PIXEL, "cbCameraAttribs"}.Set(RenderAttribs.pPostFXContext->GetCameraAttribsCB(), SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
        RenderTech.InitializeSRB(true);
    }

    const Uint32 FrameIndex   = RenderAttribs.pPostFXContext->GetFrameDesc().Index;
    const Uint32 CurrFrameIdx = (FrameIndex + 0) & 0x01;

    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureOcclusion"}.Set(m_pConvolutedHistory->GetSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureDepth"}.Set(m_pDepthPyramid->GetSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureHistory"}.Set(m_Resources[RESOURCE_IDENTIFIER_OCCLUSION_HISTORY_LENGTH0 + CurrFrameIdx].GetTextureSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureNormal"}.Set(RenderAttribs.pNormalBufferSRV);

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeResampledHistory"};

    // Temporal accumulation has finished reading the current occlusion.
    ITextureView* pRTVs[] = {
        m_Resources[RESOURCE_IDENTIFIER_OCCLUSION].GetTextureRTV(),
    };

    RenderAttribs.pDeviceContext->SetRenderTargets(1, pRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    RenderAttribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    RenderAttribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void ScreenSpaceAmbientOcclusion::ComputeSpatialReconstruction(const RenderAttributes& RenderAttribs, ITextureView* pDepthSRV)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_SPATIAL_RECONSTRUCTION);

    if (!RenderTech.IsInitializedSRB())
    {
        ShaderResourceVariableX{RenderTech.PSO, SHADER_TYPE_PIXEL, "cbCameraAttribs"}.Set(RenderAttribs.pPostFXContext->GetCameraAttribsCB(), SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
        ShaderResourceVariableX{RenderTech.PSO, SHADER_TYPE_PIXEL, "cbScreenSpaceAmbientOcclusionAttribs"}.Set(m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER]);
        RenderTech.InitializeSRB(true);
    }

    const Uint32 FrameIndex   = RenderAttribs.pPostFXContext->GetFrameDesc().Index;
    const Uint32 CurrFrameIdx = (FrameIndex + 0) & 0x01;

    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureDepth"}.Set(pDepthSRV);
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureOcclusion"}.Set(m_Resources[RESOURCE_IDENTIFIER_OCCLUSION].GetTextureSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureNormal"}.Set(RenderAttribs.pNormalBufferSRV);
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureHistory"}.Set(m_Resources[RESOURCE_IDENTIFIER_OCCLUSION_HISTORY_LENGTH0 + CurrFrameIdx].GetTextureSRV());

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeSpatialReconstruction"};

    ITextureView* pRTVs[] = {
        m_Resources[RESOURCE_IDENTIFIER_OCCLUSION_HISTORY_RESOLVED].GetTextureRTV(),
    };

    RenderAttribs.pDeviceContext->SetRenderTargets(1, pRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    RenderAttribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    RenderAttribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

ScreenSpaceAmbientOcclusion::RenderTechnique& ScreenSpaceAmbientOcclusion::GetRenderTechnique(RENDER_TECH RenderTech)
{
    // Only the ambient occlusion pass depends on the algorithm and sampling pattern.
    const bool           ComputeAO       = RenderTech == RENDER_TECH_COMPUTE_AMBIENT_OCCLUSION;
    const ALGORITHM_TYPE Algorithm       = ComputeAO ? m_Algorithm : ALGORITHM_TYPE_GTAO;
    const Uint32         SliceCount      = ComputeAO ? m_SliceCount : 0u;
    const Uint32         SamplesPerSlice = ComputeAO ? m_SamplesPerSlice : 0u;
    return m_RenderTech[{RenderTech, m_FeatureFlags, Algorithm, SliceCount, SamplesPerSlice, m_UseReverseDepth}];
}

} // namespace Diligent
