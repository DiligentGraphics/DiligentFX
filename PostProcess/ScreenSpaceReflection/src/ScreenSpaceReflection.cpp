/*
 *  Copyright 2023-2026 Diligent Graphics LLC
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

#include "ScreenSpaceReflection.hpp"
#include "RenderStateCache.hpp"
#include "CommonlyUsedStates.h"
#include "GraphicsUtilities.h"
#include "ScopedDebugGroup.hpp"
#include "ShaderMacroHelper.hpp"
#include "GraphicsTypesX.hpp"

#include "imgui.h"
#include "ImGuiUtils.hpp"

#include <algorithm>

namespace Diligent
{

namespace HLSL
{
#include "Shaders/Common/public/ShaderDefinitions.fxh"
#include "Shaders/PostProcess/ScreenSpaceReflection/public/ScreenSpaceReflectionStructures.fxh"
#include "Shaders/PostProcess/ScreenSpaceReflection/private/SSR_InternalAttribs.fxh"
} // namespace HLSL

static DILIGENT_CONSTEXPR DepthStencilStateDesc DSS_WriteAlways{
    True,                  // DepthEnable
    True,                  // DepthWriteEnable
    COMPARISON_FUNC_ALWAYS // DepthFunc
};

static constexpr float RoughnessClearColor[4] = {1.0f, 0.0f, 0.0f, 0.0f};

// Negative variance marks pixels outside the reflection mask, including on coplanar surfaces.
static constexpr float VarianceHistoryClearColor[4] = {-1.0f, 0.0f, 0.0f, 0.0f};

struct ScreenSpaceReflection::ShaderConstants
{
    HLSL::ScreenSpaceReflectionAttribs Attribs;
    HLSL::SSRInternalAttribs           InternalAttribs{};
};

ScreenSpaceReflection::ScreenSpaceReflection(IRenderDevice* pDevice, const CreateInfo& CI) :
    m_pShaderConstants{std::make_unique<ShaderConstants>()},
    m_Settings{CI}
{
    DEV_CHECK_ERR(pDevice != nullptr, "pDevice must not be null");

    RefCntAutoPtr<IBuffer> pBuffer;
    CreateUniformBuffer(pDevice, sizeof(ShaderConstants), "ScreenSpaceReflection::ConstantBuffer", &pBuffer,
                        USAGE_DEFAULT, BIND_UNIFORM_BUFFER, CPU_ACCESS_NONE, m_pShaderConstants.get());
    m_Resources.Insert(RESOURCE_IDENTIFIER_CONSTANT_BUFFER, pBuffer);
}

ScreenSpaceReflection::~ScreenSpaceReflection() = default;

void ScreenSpaceReflection::ApplyQualitySettings(POST_FX_QUALITY_PROFILE             Profile,
                                                 HLSL::ScreenSpaceReflectionAttribs& Attribs,
                                                 FEATURE_FLAGS&                      FeatureFlags)
{
    const auto Apply = [&](FEATURE_FLAGS Resolution, Uint32 MaxTraversalIntersections) {
        FeatureFlags                      = (FeatureFlags & ~FEATURE_FLAG_HALF_RESOLUTION) | Resolution;
        Attribs.MaxTraversalIntersections = MaxTraversalIntersections;
    };

    switch (Profile)
    {
        case POST_FX_QUALITY_PROFILE::PERFORMANCE: return Apply(FEATURE_FLAG_HALF_RESOLUTION, 96);
        case POST_FX_QUALITY_PROFILE::BALANCED: return Apply(FEATURE_FLAG_HALF_RESOLUTION, 128);
        case POST_FX_QUALITY_PROFILE::ULTRA: return Apply(FEATURE_FLAG_NONE, 256);
        case POST_FX_QUALITY_PROFILE::QUALITY:
        default: return Apply(FEATURE_FLAG_NONE, 128);
    }
}

void ScreenSpaceReflection::ReleaseShaderBindings()
{
    for (auto& Entry : m_RenderTech)
    {
        Entry.second.pDepthMip = nullptr;
        Entry.second.SRB.Release();
    }
}

void ScreenSpaceReflection::ReleaseBindings()
{
    ResetHistory();
    ReleaseShaderBindings();
    m_pDepthPyramid.reset();
    m_Resources[RESOURCE_IDENTIFIER_RAY_DIRECTION_PDF].Release();
    m_Resources[RESOURCE_IDENTIFIER_ROUGHNESS].Release();
    m_TextureCacheVersion  = 0;
    m_MipChainCacheVersion = 0;
}

void ScreenSpaceReflection::PrepareResources(IDeviceContext* pDeviceContext, PostFXContext* pPostFXContext, FEATURE_FLAGS FeatureFlags)
{
    const PostFXContext::FrameDesc&    FrameDesc          = pPostFXContext->GetFrameDesc();
    const PostFXContext::FEATURE_FLAGS PostFXFeatureFlags = pPostFXContext->GetFeatureFlags();

    const bool FrameSizeChanged  = m_BackBufferWidth != FrameDesc.Width || m_BackBufferHeight != FrameDesc.Height;
    const bool ResolutionChanged = (m_FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION) != (FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION);
    const bool UseReverseDepth   = (PostFXFeatureFlags & PostFXContext::FEATURE_FLAG_REVERSED_DEPTH) != 0;
    if (FrameSizeChanged || m_FeatureFlags != FeatureFlags || m_UseReverseDepth != UseReverseDepth)
        ResetHistory();

    m_FeatureFlags    = FeatureFlags;
    m_UseReverseDepth = UseReverseDepth;

    PostFXTextureCache&  TextureCache    = pPostFXContext->GetTextureCache();
    PostFXMipChainCache& MipChainCache   = pPostFXContext->GetMipChainCache();
    const bool           RecreateTargets = ResolutionChanged || FrameSizeChanged;
    const bool           UpdateTextures  = RecreateTargets || m_TextureCacheVersion != TextureCache.GetVersion();
    const bool           UpdateDepth     = FrameSizeChanged || m_MipChainCacheVersion != MipChainCache.GetVersion();
    if (!UpdateTextures && !UpdateDepth)
        return;

    ReleaseShaderBindings();

    const bool   HalfResolution   = (FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION) != 0;
    const Uint32 ReflectionWidth  = HalfResolution ? (FrameDesc.Width + 1) / 2 : FrameDesc.Width;
    const Uint32 ReflectionHeight = HalfResolution ? (FrameDesc.Height + 1) / 2 : FrameDesc.Height;

    if (UpdateTextures)
    {
        m_Resources[RESOURCE_IDENTIFIER_RAY_DIRECTION_PDF].Release();
        TextureDesc RayDesc{"ScreenSpaceReflection::RayDirectionPDF", RESOURCE_DIM_TEX_2D,
                            ReflectionWidth, ReflectionHeight, 1, TEX_FORMAT_RGBA16_FLOAT};
        RayDesc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        // Intersection clears this texture. Other passes can reuse it after spatial reconstruction.
        m_Resources.Insert(RESOURCE_IDENTIFIER_RAY_DIRECTION_PDF, TextureCache.Get(RayDesc));

        TextureDesc RoughnessDesc{"ScreenSpaceReflection::Roughness", RESOURCE_DIM_TEX_2D,
                                  FrameDesc.Width, FrameDesc.Height, 1, TEX_FORMAT_R8_UNORM};
        RoughnessDesc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        RoughnessDesc.ClearValue.SetColor(RoughnessDesc.Format, RoughnessClearColor);
        m_Resources.Insert(RESOURCE_IDENTIFIER_ROUGHNESS, TextureCache.Get(RoughnessDesc));
        m_TextureCacheVersion = TextureCache.GetVersion();
    }

    if (UpdateDepth)
    {
        m_pDepthPyramid.reset();
        const TextureDesc DepthDesc{"ScreenSpaceReflection::DepthHierarchy", RESOURCE_DIM_TEX_2D,
                                    FrameDesc.Width, FrameDesc.Height, 1, TEX_FORMAT_R32_FLOAT};
        m_pDepthPyramid        = MipChainCache.Get(DepthDesc, SSR_DEPTH_HIERARCHY_MAX_MIP + 1);
        m_MipChainCacheVersion = MipChainCache.GetVersion();
    }

    if (!m_pDepthPyramid || m_pDepthPyramid->RTVs.empty() ||
        !m_Resources[RESOURCE_IDENTIFIER_RAY_DIRECTION_PDF] || !m_Resources[RESOURCE_IDENTIFIER_ROUGHNESS])
    {
        ReleaseBindings();
        m_BackBufferWidth = m_BackBufferHeight = 0;
        return;
    }

    if (!RecreateTargets)
        return;

    m_BackBufferWidth  = FrameDesc.Width;
    m_BackBufferHeight = FrameDesc.Height;

    const RenderDeviceWithCache_N Device{pPostFXContext->GetDevice()};

    constexpr TEXTURE_FORMAT DepthStencilFormat = TEX_FORMAT_D16_UNORM;

    {
        m_DepthStencilMaskDSVReadOnly.Release();

        TextureDesc Desc;
        Desc.Name      = "ScreenSpaceReflection::DepthStencilMask";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Width     = m_BackBufferWidth;
        Desc.Height    = m_BackBufferHeight;
        Desc.Format    = DepthStencilFormat;
        Desc.BindFlags = BIND_DEPTH_STENCIL | BIND_SHADER_RESOURCE;
        m_Resources.Insert(RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK, Device.CreateTexture(Desc));

        TextureViewDesc ViewDesc;
        ViewDesc.ViewType = TEXTURE_VIEW_READ_ONLY_DEPTH_STENCIL;
        m_Resources[RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK].AsTexture()->CreateView(ViewDesc, &m_DepthStencilMaskDSVReadOnly);
    }

    m_DepthStencilMaskDSVReadOnlyHalfRes.Release();
    m_Resources[RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK_HALF_RES].Release();

    m_Resources[RESOURCE_IDENTIFIER_GUIDE0].Release();
    m_Resources[RESOURCE_IDENTIFIER_GUIDE1].Release();

    if (HalfResolution)
    {
        TextureDesc Desc;
        Desc.Name      = "ScreenSpaceReflection::DepthStencilMaskHalfRes";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Width     = ReflectionWidth;
        Desc.Height    = ReflectionHeight;
        Desc.Format    = DepthStencilFormat;
        Desc.BindFlags = BIND_DEPTH_STENCIL | BIND_SHADER_RESOURCE;
        m_Resources.Insert(RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK_HALF_RES, Device.CreateTexture(Desc));

        TextureViewDesc ViewDesc;
        ViewDesc.ViewType = TEXTURE_VIEW_READ_ONLY_DEPTH_STENCIL;
        m_Resources[RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK_HALF_RES].AsTexture()->CreateView(ViewDesc, &m_DepthStencilMaskDSVReadOnlyHalfRes);

        // Keep the previous frame's representative depth for temporal rejection.
        TextureDesc GuideDesc{"ScreenSpaceReflection::Guide", RESOURCE_DIM_TEX_2D,
                              ReflectionWidth, ReflectionHeight, 1, TEX_FORMAT_RGBA16_FLOAT};
        GuideDesc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        for (Uint32 Idx = RESOURCE_IDENTIFIER_GUIDE0; Idx <= RESOURCE_IDENTIFIER_GUIDE1; ++Idx)
        {
            m_Resources.Insert(Idx, Device.CreateTexture(GuideDesc));
            float Zero[4] = {};
            pPostFXContext->ClearRenderTarget(pDeviceContext, m_Resources[Idx], Zero);
        }
    }

    {
        TextureDesc Desc;
        Desc.Name      = "ScreenSpaceReflection::Radiance";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Width     = ReflectionWidth;
        Desc.Height    = ReflectionHeight;
        Desc.Format    = TEX_FORMAT_RGBA16_FLOAT;
        Desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        m_Resources.Insert(RESOURCE_IDENTIFIER_RADIANCE, Device.CreateTexture(Desc));
    }

    {
        TextureDesc Desc;
        Desc.Name      = "ScreenSpaceReflection::ResolvedRadiance";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Width     = ReflectionWidth;
        Desc.Height    = ReflectionHeight;
        Desc.Format    = TEX_FORMAT_RGBA16_FLOAT;
        Desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        m_Resources.Insert(RESOURCE_IDENTIFIER_RESOLVED_RADIANCE, Device.CreateTexture(Desc));
    }

    {
        TextureDesc Desc;
        Desc.Name      = "ScreenSpaceReflection::ResolvedVariance";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Width     = ReflectionWidth;
        Desc.Height    = ReflectionHeight;
        Desc.Format    = TEX_FORMAT_R16_FLOAT;
        Desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        m_Resources.Insert(RESOURCE_IDENTIFIER_RESOLVED_VARIANCE, Device.CreateTexture(Desc));
    }

    {
        TextureDesc Desc;
        Desc.Name      = "ScreenSpaceReflection::ResolvedDepth";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Width     = ReflectionWidth;
        Desc.Height    = ReflectionHeight;
        Desc.Format    = TEX_FORMAT_R16_FLOAT;
        Desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        m_Resources.Insert(RESOURCE_IDENTIFIER_RESOLVED_DEPTH, Device.CreateTexture(Desc));
    }

    float ClearColor[4] = {};
    for (Uint32 TextureIdx = RESOURCE_IDENTIFIER_RADIANCE_HISTORY0; TextureIdx <= RESOURCE_IDENTIFIER_RADIANCE_HISTORY1; TextureIdx++)
    {
        TextureDesc Desc;
        Desc.Name      = "ScreenSpaceReflection::RadianceHistory";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Width     = ReflectionWidth;
        Desc.Height    = ReflectionHeight;
        Desc.Format    = TEX_FORMAT_RGBA16_FLOAT;
        Desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;

        m_Resources.Insert(TextureIdx, Device.CreateTexture(Desc));

        // Initialize once so zero-weight history taps cannot read uninitialized NaNs.
        pPostFXContext->ClearRenderTarget(pDeviceContext, m_Resources[TextureIdx], ClearColor);
    }

    for (Uint32 TextureIdx = RESOURCE_IDENTIFIER_VARIANCE_HISTORY0; TextureIdx <= RESOURCE_IDENTIFIER_VARIANCE_HISTORY1; TextureIdx++)
    {
        TextureDesc Desc;
        Desc.Name      = "ScreenSpaceReflection::VarianceHistory";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Width     = ReflectionWidth;
        Desc.Height    = ReflectionHeight;
        Desc.Format    = TEX_FORMAT_R16_FLOAT;
        Desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        Desc.ClearValue.SetColor(Desc.Format, VarianceHistoryClearColor);

        m_Resources.Insert(TextureIdx, Device.CreateTexture(Desc));
    }

    // Spatial reconstruction consumes the intersection radiance before bilateral cleanup
    // clears and writes the full-resolution output. Half-resolution rays need a separate target.
    if (HalfResolution)
    {
        TextureDesc Desc;
        Desc.Name      = "ScreenSpaceReflection::Output";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Width     = m_BackBufferWidth;
        Desc.Height    = m_BackBufferHeight;
        Desc.Format    = TEX_FORMAT_RGBA16_FLOAT;
        Desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        m_Resources.Insert(RESOURCE_IDENTIFIER_OUTPUT, Device.CreateTexture(Desc));
    }
    else
    {
        m_Resources.Insert(RESOURCE_IDENTIFIER_OUTPUT, m_Resources[RESOURCE_IDENTIFIER_RADIANCE].AsTexture());
    }

    pPostFXContext->ClearRenderTarget(pDeviceContext, m_Resources[RESOURCE_IDENTIFIER_OUTPUT], ClearColor);
}

POST_FX_EXECUTION_STATUS ScreenSpaceReflection::Execute(const RenderAttributes& RenderAttribs)
{
    DEV_CHECK_ERR(RenderAttribs.pDeviceContext != nullptr, "RenderAttribs.pDeviceContext must not be null");
    DEV_CHECK_ERR(RenderAttribs.pPostFXContext != nullptr, "RenderAttribs.pPostFXContext must not be null");

    DEV_CHECK_ERR(RenderAttribs.pColorBufferSRV != nullptr, "RenderAttribs.pColorBufferSRV must not be null");
    DEV_CHECK_ERR(RenderAttribs.pDepthBufferSRV != nullptr, "RenderAttribs.pDepthBufferSRV must not be null");
    DEV_CHECK_ERR(RenderAttribs.pNormalBufferSRV != nullptr, "RenderAttribs.pNormalBufferSRV must not be null");
    DEV_CHECK_ERR(RenderAttribs.pMaterialBufferSRV != nullptr, "RenderAttribs.pMaterialBufferSRV must not be null");
    DEV_CHECK_ERR(RenderAttribs.pMotionVectorsSRV != nullptr, "RenderAttribs.pMotionBufferSRV must not be null");
    DEV_CHECK_ERR(RenderAttribs.pSSRAttribs != nullptr, "RenderAttribs.pSSRAttribs must not be null");

    if (!m_Resources[RESOURCE_IDENTIFIER_RAY_DIRECTION_PDF])
        return POST_FX_EXECUTION_STATUS_FAILED;

    ScopedDebugGroup DebugGroupGlobal{RenderAttribs.pDeviceContext, "ScreenSpaceReflection"};

    const bool AllPSOsReady = PrepareShadersAndPSO(*RenderAttribs.pPostFXContext) && RenderAttribs.pPostFXContext->IsPSOsReady();
    if (AllPSOsReady)
    {
        const Uint32 FrameIndex = RenderAttribs.pPostFXContext->GetFrameDesc().Index;
        UpdateConstantBuffer(RenderAttribs, !m_HistoryFrameIndex || FrameIndex != *m_HistoryFrameIndex + 1);

        ComputeHierarchicalDepthBuffer(RenderAttribs);
        ComputeStencilMaskAndExtractRoughness(RenderAttribs);
        ComputeDownsampledStencilMask(RenderAttribs);
        ComputeIntersection(RenderAttribs);
        ComputeSpatialReconstruction(RenderAttribs);
        ComputeTemporalAccumulation(RenderAttribs);
        ComputeBilateralCleanup(RenderAttribs);
        m_HistoryFrameIndex = FrameIndex;
    }
    else
    {
        ResetHistory();
        m_FrameTimer.Restart();
        ComputePlaceholderTexture(RenderAttribs);
    }

    return AllPSOsReady ?
        POST_FX_EXECUTION_STATUS_READY :
        POST_FX_EXECUTION_STATUS_PENDING;
}

bool ScreenSpaceReflection::UpdateUI(HLSL::ScreenSpaceReflectionAttribs& SSRAttribs, FEATURE_FLAGS& FeatureFlags, Uint32& DisplayMode)
{
    bool FeatureHalfResolution = FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION;

    const char* RenderMode[] = {
        "Standard",
        "Advanced",
    };

    bool AttribsChanged = false;

    if (ImGui::BeginCombo("DisplayMode", RenderMode[DisplayMode]))
    {
        for (Uint32 RenderModeIdx = 0; RenderModeIdx < _countof(RenderMode); RenderModeIdx++)
        {
            const bool IsSelected = (DisplayMode == RenderModeIdx);
            if (ImGui::Selectable(RenderMode[RenderModeIdx], IsSelected))
            {
                DisplayMode    = RenderModeIdx;
                AttribsChanged = true;
            }

            if (IsSelected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    if (DisplayMode == 0)
    {
        if (ImGui::SliderFloat("Roughness Threshold", &SSRAttribs.RoughnessThreshold, 0.0f, 1.0f))
            AttribsChanged = true;
        ImGui::HelpMarker("Regions with a roughness value greater than this threshold won't spawn rays");

        if (ImGui::SliderFloat("Depth Buffer Thickness", &SSRAttribs.DepthBufferThickness, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_Logarithmic))
            AttribsChanged = true;
        ImGui::HelpMarker("A bias for accepting hits. Larger values may cause streaks, lower values may cause holes");

        if (ImGui::SliderFloat("Temporal Stability Radiance Factor", &SSRAttribs.TemporalRadianceStabilityFactor, 0.0f, 1.0f))
            AttribsChanged = true;
        ImGui::HelpMarker("Controls the accmulation of history values of radiance buffer. Higher values reduce noise, but are more likely to exhibit ghosting artefacts");

        if (ImGui::SliderInt("Max Traversal Iterations", reinterpret_cast<Int32*>(&SSRAttribs.MaxTraversalIntersections), 0, 256))
            AttribsChanged = true;
        ImGui::HelpMarker("Caps the maximum number of lookups that are performed from the depth buffer hierarchy. Most rays should terminate after approximately 20 lookups");

        if (ImGui::Checkbox("Enable Half Resolution", &FeatureHalfResolution))
            AttribsChanged = true;
        ImGui::HelpMarker("Calculate reflections at half resolution");
    }
    else if (DisplayMode == 1)
    {
        ImGui::Spacing();
        ImGui::TextDisabled("Ray Marching");
        if (ImGui::SliderFloat("Depth Buffer Thickness", &SSRAttribs.DepthBufferThickness, 0.0f, 1.0f))
            AttribsChanged = true;
        ImGui::HelpMarker("A bias for accepting hits. Larger values may cause streaks, lower values may cause holes");

        if (ImGui::SliderFloat("Roughness Threshold", &SSRAttribs.RoughnessThreshold, 0.0f, 1.0f))
            AttribsChanged = true;
        ImGui::HelpMarker("Regions with a roughness value greater than this threshold won't spawn rays");

        if (ImGui::SliderInt("Max Traversal Iterations", reinterpret_cast<Int32*>(&SSRAttribs.MaxTraversalIntersections), 0, 256))
            AttribsChanged = true;
        ImGui::HelpMarker("Caps the maximum number of lookups that are performed from the depth buffer hierarchy. Most rays should terminate after approximately 20 lookups");

        if (ImGui::SliderInt("Most Detailed Mip", reinterpret_cast<Int32*>(&SSRAttribs.MostDetailedMip), 0, SSR_DEPTH_HIERARCHY_MAX_MIP))
            AttribsChanged = true;
        ImGui::HelpMarker("The most detailed MIP map level in the depth hierarchy. Perfect mirrors always use 0 as the most detailed level");

        if (ImGui::SliderFloat("GGX Importance Sample Bias", &SSRAttribs.GGXImportanceSampleBias, 0.0f, 1.0f))
            AttribsChanged = true;
        ImGui::HelpMarker("This parameter is aimed at reducing noise by modifying sampling in the ray tracing stage. Increasing the value increases the deviation from the ground truth but reduces the noise");

        ImGui::Spacing();
        ImGui::TextDisabled("Spatial Reconstruction");
        if (ImGui::SliderFloat("Reconstruction Radius", &SSRAttribs.SpatialReconstructionRadius, 2.0f, 8.0f))
            AttribsChanged = true;
        ImGui::HelpMarker("Controls the kernel size in the spatial reconstruction step. Increasing the value increases the deviation from the ground truth but reduces the noise");

        ImGui::Spacing();
        ImGui::TextDisabled("Temporal Accumulation");
        if (ImGui::SliderFloat("Radiance Factor", &SSRAttribs.TemporalRadianceStabilityFactor, 0.0f, 1.0f))
            AttribsChanged = true;
        ImGui::HelpMarker("Controls the accmulation of history values of radiance buffer. Higher values reduce noise, but are more likely to exhibit ghosting artefacts");

        if (!FeatureHalfResolution)
        {
            if (ImGui::SliderFloat("Variance Factor", &SSRAttribs.TemporalVarianceStabilityFactor, 0.0f, 1.0f))
                AttribsChanged = true;
            ImGui::HelpMarker("Controls how much variance history contributes to bilateral filtering");

            ImGui::Spacing();
            ImGui::TextDisabled("Bilateral Cleanup");
            if (ImGui::SliderFloat("Spatial Sigma Factor", &SSRAttribs.BilateralCleanupSpatialSigmaFactor, 0.0f, 4.0f))
                AttribsChanged = true;
            ImGui::HelpMarker("The standard deviation in the Gaussian kernel, which forms the spatial component of the bilateral filter");
        }

        ImGui::Spacing();
        if (ImGui::Checkbox("Enable Half Resolution", &FeatureHalfResolution))
            AttribsChanged = true;
        ImGui::HelpMarker("Calculate reflections at half resolution");
    }
    else
    {
        DEV_ERROR("Unexpected RenderMode");
    }

    auto ResetStateFeatureMask = [](FEATURE_FLAGS& FeatureFlags, FEATURE_FLAGS Flag, bool State) {
        if (State)
            FeatureFlags |= Flag;
        else
            FeatureFlags &= ~Flag;
    };

    ResetStateFeatureMask(FeatureFlags, FEATURE_FLAG_HALF_RESOLUTION, FeatureHalfResolution);
    return AttribsChanged;
}

ITextureView* ScreenSpaceReflection::GetSSRRadianceSRV() const
{
    return m_Resources[RESOURCE_IDENTIFIER_RAY_DIRECTION_PDF] ? m_Resources[RESOURCE_IDENTIFIER_OUTPUT].GetTextureSRV() : nullptr;
}

bool ScreenSpaceReflection::PrepareShadersAndPSO(const PostFXContext& PostFX)
{
    IRenderDevice* const     pDevice     = PostFX.GetDevice();
    IRenderStateCache* const pStateCache = PostFX.GetStateCache();

    const PostFXContext::SupportedDeviceFeatures& SupportedFeatures = PostFX.GetSupportedFeatures();
    const SHADER_COMPILE_FLAGS                    ShaderFlags       = PostFX.GetShaderCompileFlags(m_Settings.EnableAsyncCreation);
    const PSO_CREATE_FLAGS                        PSOFlags          = m_Settings.EnableAsyncCreation ? PSO_CREATE_FLAG_ASYNCHRONOUS : PSO_CREATE_FLAG_NONE;

    const bool HalfResolution = (m_FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION) != 0;

    ShaderMacroHelper Macros;
    Macros.Add("SUPPORTED_SHADER_SRV", SupportedFeatures.TextureSubresourceViews);
    Macros.Add("SSR_OPTION_INVERTED_DEPTH", m_UseReverseDepth);
    Macros.Add("SSR_OPTION_PREVIOUS_FRAME", (m_FeatureFlags & FEATURE_FLAG_PREVIOUS_FRAME) != 0);
    Macros.Add("SSR_OPTION_HALF_RESOLUTION", HalfResolution);
    Macros.Add("POSTFX_OPTION_OCTAHEDRAL_NORMALS", (m_FeatureFlags & FEATURE_FLAG_OCTAHEDRAL_NORMALS) != 0);

    // We clear depth to 0.0 and then write 1.0 to mask pixels with reflection.
    const ShaderMacroHelper TriangleDepth05{{ShaderMacro{"TRIANGLE_DEPTH", "0.5"}}};
    const ShaderMacroHelper TriangleDepth10{{ShaderMacro{"TRIANGLE_DEPTH", "1.0"}}};

    bool AllPSOsReady = true;

    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_HIERARCHICAL_DEPTH_BUFFER);

        if (!RenderTech.IsInitializedPSO())
        {
            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                pDevice, pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, {}, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                pDevice, pStateCache,
                "SSR_ComputeHierarchicalDepthBuffer.fx", "ComputeHierarchicalDepthBufferPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_SourceDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU);
            if (!SupportedFeatures.TextureSubresourceViews)
            {
                // WebGL requires an immutable sampler for the full mip chain.
                ResourceLayout.AddImmutableSampler(SHADER_TYPE_PIXEL, "g_SourceDepth", Sam_PointWrap);
            }

            RenderTech.InitializePSO(pDevice, pStateCache, "ScreenSpaceReflection::ComputeHierarchicalDepthBuffer",
                                     VS, PS, ResourceLayout,
                                     {
                                         m_pDepthPyramid->GetFormat(),
                                     },
                                     TEX_FORMAT_UNKNOWN,
                                     DSS_DisableDepth, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_STENCIL_MASK_AND_EXTRACT_ROUGHNESS);
        if (!RenderTech.IsInitializedPSO())
        {
            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "cbScreenSpaceReflectionAttribs", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureMaterialParameters", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);

            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                pDevice, pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, TriangleDepth10, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                pDevice, pStateCache,
                "SSR_ComputeStencilMaskAndExtractRoughness.fx", "ComputeStencilMaskAndExtractRoughnessPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            RenderTech.InitializePSO(pDevice, pStateCache, "ScreenSpaceReflection::ComputeStencilMaskAndExtractRoughness",
                                     VS, PS, ResourceLayout,
                                     {
                                         m_Resources[RESOURCE_IDENTIFIER_ROUGHNESS].AsTexture()->GetDesc().Format,
                                     },
                                     m_Resources[RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK].AsTexture()->GetDesc().Format,
                                     DSS_WriteAlways, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    if (HalfResolution)
    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_DOWNSAMPLED_STENCIL_MASK);
        if (!RenderTech.IsInitializedPSO())
        {
            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "cbCameraAttribs", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE)
                .AddVariable(SHADER_TYPE_PIXEL, "cbScreenSpaceReflectionAttribs", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureNormal", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureRoughness", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);

            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                pDevice, pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, TriangleDepth10, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                pDevice, pStateCache,
                "SSR_ComputeDownsampledStencilMask.fx", "ComputeDownsampledStencilMaskPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            RenderTech.InitializePSO(pDevice, pStateCache, "ScreenSpaceReflection::ComputeDownsampledStencilMask",
                                     VS, PS, ResourceLayout,
                                     {m_Resources[RESOURCE_IDENTIFIER_GUIDE0].AsTexture()->GetDesc().Format},
                                     m_Resources[RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK_HALF_RES].AsTexture()->GetDesc().Format,
                                     DSS_WriteAlways, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_INTERSECTION);
        if (!RenderTech.IsInitializedPSO())
        {
            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "cbCameraAttribs", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE)
                .AddVariable(SHADER_TYPE_PIXEL, "cbScreenSpaceReflectionAttribs", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureRadiance", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureNormal", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureBlueNoise", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureDepthHierarchy", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU);

            if (m_FeatureFlags & FEATURE_FLAG_PREVIOUS_FRAME)
                ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_TextureMotion", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);

            // OpenGL requires a mipmapped minification filter for texelFetch above the base level.
            if (pDevice->GetDeviceInfo().IsGLDevice())
                ResourceLayout.AddImmutableSampler(SHADER_TYPE_PIXEL, "g_TextureDepthHierarchy", Sam_PointClamp);

            if (HalfResolution)
                ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_TextureGuide", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);
            else
                ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_TextureRoughness", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);

            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                pDevice, pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, TriangleDepth05, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                pDevice, pStateCache,
                "SSR_ComputeIntersection.fx", "ComputeIntersectionPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            RenderTech.InitializePSO(pDevice, pStateCache, "ScreenSpaceReflection::ComputeIntersection",
                                     VS, PS, ResourceLayout,
                                     {
                                         m_Resources[RESOURCE_IDENTIFIER_RADIANCE].AsTexture()->GetDesc().Format,
                                         m_Resources[RESOURCE_IDENTIFIER_RAY_DIRECTION_PDF].AsTexture()->GetDesc().Format,
                                     },
                                     m_Resources[RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK].AsTexture()->GetDesc().Format,
                                     DSS_EnableDepthNoWrites, BS_Default, true, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_SPATIAL_RECONSTRUCTION);
        if (!RenderTech.IsInitializedPSO())
        {
            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "cbCameraAttribs", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE)
                .AddVariable(SHADER_TYPE_PIXEL, "cbScreenSpaceReflectionAttribs", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureRayDirectionPDF", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureIntersectSpecular", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);

            if (HalfResolution)
                ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_TextureGuide", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);
            else
            {
                ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_TextureRoughness", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);
                ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_TextureNormal", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU);
            }

            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                pDevice, pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, TriangleDepth05, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                pDevice, pStateCache,
                "SSR_ComputeSpatialReconstruction.fx", "ComputeSpatialReconstructionPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            RenderTech.InitializePSO(pDevice, pStateCache, "ScreenSpaceReflection::ComputeSpatialReconstruction",
                                     VS, PS, ResourceLayout,
                                     {
                                         m_Resources[RESOURCE_IDENTIFIER_RESOLVED_RADIANCE].AsTexture()->GetDesc().Format,
                                         m_Resources[RESOURCE_IDENTIFIER_RESOLVED_VARIANCE].AsTexture()->GetDesc().Format,
                                         m_Resources[RESOURCE_IDENTIFIER_RESOLVED_DEPTH].AsTexture()->GetDesc().Format,
                                     },
                                     m_Resources[RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK].AsTexture()->GetDesc().Format,
                                     DSS_EnableDepthNoWrites, BS_Default, true, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_TEMPORAL_ACCUMULATION);
        if (!RenderTech.IsInitializedPSO())
        {
            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "cbCameraAttribs", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE)
                .AddVariable(SHADER_TYPE_PIXEL, "cbScreenSpaceReflectionAttribs", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureMotion", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureCurrRadiance", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureCurrDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureCurrVariance", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TexturePrevRadiance", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TexturePrevVariance", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureHitDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddImmutableSampler(SHADER_TYPE_PIXEL, "g_TexturePrevRadiance", Sam_LinearClamp);

            if (HalfResolution)
            {
                ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_TextureGuide", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);
                ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_TexturePrevGuide", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);
            }
            else
                ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_TexturePrevDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU);

            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                pDevice, pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, TriangleDepth05, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                pDevice, pStateCache,
                "SSR_ComputeTemporalAccumulation.fx", "ComputeTemporalAccumulationPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            RenderTech.InitializePSO(pDevice, pStateCache, "ScreenSpaceReflection::ComputeTemporalAccumulation",
                                     VS, PS, ResourceLayout,
                                     {
                                         m_Resources[RESOURCE_IDENTIFIER_RADIANCE_HISTORY0].AsTexture()->GetDesc().Format,
                                         m_Resources[RESOURCE_IDENTIFIER_VARIANCE_HISTORY0].AsTexture()->GetDesc().Format,
                                     },
                                     m_Resources[RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK].AsTexture()->GetDesc().Format,
                                     DSS_EnableDepthNoWrites, BS_Default, true, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_BILATERAL_CLEANUP);

        if (!RenderTech.IsInitializedPSO())
        {
            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "cbCameraAttribs", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE)
                .AddVariable(SHADER_TYPE_PIXEL, "cbScreenSpaceReflectionAttribs", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureNormal", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureRoughness", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureRadiance", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureVariance", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);

            if (HalfResolution)
                ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_TextureGuide", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);

            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                pDevice, pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, TriangleDepth05, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                pDevice, pStateCache,
                "SSR_ComputeBilateralCleanup.fx", "ComputeBilateralCleanupPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            RenderTech.InitializePSO(pDevice, pStateCache, "ScreenSpaceReflection::ComputeBilateralCleanup",
                                     VS, PS, ResourceLayout,
                                     {
                                         m_Resources[RESOURCE_IDENTIFIER_OUTPUT].AsTexture()->GetDesc().Format,
                                     },
                                     m_Resources[RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK].AsTexture()->GetDesc().Format,
                                     DSS_EnableDepthNoWrites, BS_Default, true, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    return AllPSOsReady;
}

void ScreenSpaceReflection::UpdateConstantBuffer(const RenderAttributes& RenderAttribs, bool ResetAccumulation)
{
    // Small views may have fewer mips, while a shared pyramid may have more than SSR needs.
    const Uint32 LastMip         = static_cast<Uint32>(m_pDepthPyramid->RTVs.size() - 1);
    const Uint32 MaxHierarchyMip = std::min(Uint32{SSR_DEPTH_HIERARCHY_MAX_MIP}, LastMip);

    ShaderConstants Constants{*RenderAttribs.pSSRAttribs};
    Constants.InternalAttribs.MaxHierarchyMip   = MaxHierarchyMip;
    Constants.InternalAttribs.ResetAccumulation = ResetAccumulation;
    Constants.Attribs.MostDetailedMip           = std::min(Constants.Attribs.MostDetailedMip, MaxHierarchyMip);
    Constants.Attribs.AlphaInterpolation        = RenderAttribs.pPostFXContext->GetTransitionAlpha(m_FrameTimer.GetElapsedTimef());

    if (memcmp(&Constants, m_pShaderConstants.get(), sizeof(Constants)) != 0)
    {
        *m_pShaderConstants = Constants;
        RenderAttribs.pDeviceContext->UpdateBuffer(m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER], 0, sizeof(Constants),
                                                   m_pShaderConstants.get(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    }
}

void ScreenSpaceReflection::ComputeHierarchicalDepthBuffer(const RenderAttributes& RenderAttribs)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_HIERARCHICAL_DEPTH_BUFFER);
    if (!RenderTech.IsInitializedSRB())
    {
        RenderTech.InitializeSRB();
        RenderTech.pDepthMip = RenderTech.SRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_SourceDepth");
    }

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeHierarchicalDepthBuffer"};

    RenderAttribs.pPostFXContext->BuildDepthPyramid({
        RenderAttribs.pDeviceContext,
        RenderAttribs.pDepthBufferSRV,
        RenderTech,
        m_pShaderConstants->InternalAttribs.MaxHierarchyMip + 1,
        {*m_pDepthPyramid, RenderTech.pDepthMip},
    });
}

void ScreenSpaceReflection::ComputeStencilMaskAndExtractRoughness(const RenderAttributes& RenderAttribs)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_STENCIL_MASK_AND_EXTRACT_ROUGHNESS);

    if (!RenderTech.IsInitializedSRB())
    {
        RenderTech.InitializeSRB();
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "cbScreenSpaceReflectionAttribs"}.Set(m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER]);
    }

    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureDepth"}.Set(RenderAttribs.pDepthBufferSRV);
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureMaterialParameters"}.Set(RenderAttribs.pMaterialBufferSRV);

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeStencilMaskAndExtractRoughness"};

    ITextureView* pRTVs[] = {
        m_Resources[RESOURCE_IDENTIFIER_ROUGHNESS].GetTextureRTV(),
    };

    ITextureView* pDSV = m_Resources[RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK].GetTextureDSV();

    RenderAttribs.pDeviceContext->SetRenderTargets(_countof(pRTVs), pRTVs, pDSV, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    // Downsampling and bilateral cleanup read discarded pixels. Mark them fully rough every frame.
    RenderAttribs.pDeviceContext->ClearRenderTarget(pRTVs[0], RoughnessClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    // Clear depth to 0.0. Pixels that are not discarded write 1.0.
    RenderAttribs.pDeviceContext->ClearDepthStencil(pDSV, CLEAR_DEPTH_FLAG, 0.0, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    RenderAttribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    RenderAttribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void ScreenSpaceReflection::ComputeDownsampledStencilMask(const RenderAttributes& RenderAttribs)
{
    if (!(m_FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION))
        return;

    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_DOWNSAMPLED_STENCIL_MASK);

    if (!RenderTech.IsInitializedSRB())
    {
        RenderTech.InitializeSRB();
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "cbCameraAttribs"}.Set(RenderAttribs.pPostFXContext->GetCameraAttribsCB());
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "cbScreenSpaceReflectionAttribs"}.Set(m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER]);
    }

    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureNormal"}.Set(RenderAttribs.pNormalBufferSRV);
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureRoughness"}.Set(m_Resources[RESOURCE_IDENTIFIER_ROUGHNESS].GetTextureSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureDepth"}.Set(RenderAttribs.pDepthBufferSRV);

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeDownsampledStencilMask"};

    const Uint32  CurrFrameIdx = RenderAttribs.pPostFXContext->GetFrameDesc().Index & 1u;
    ITextureView* pRTV         = m_Resources[RESOURCE_IDENTIFIER_GUIDE0 + CurrFrameIdx].GetTextureRTV();
    ITextureView* pDSV         = m_Resources[RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK_HALF_RES].GetTextureDSV();

    RenderAttribs.pDeviceContext->SetRenderTargets(1, &pRTV, pDSV, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    // Clear depth to 0.0. Pixels that are not discarded write 1.0.
    RenderAttribs.pDeviceContext->ClearDepthStencil(pDSV, CLEAR_DEPTH_FLAG, 0.0, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    RenderAttribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    RenderAttribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

ITextureView* ScreenSpaceReflection::GetReflectionMaskDSV() const
{
    return m_FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION ? m_DepthStencilMaskDSVReadOnlyHalfRes : m_DepthStencilMaskDSVReadOnly;
}

void ScreenSpaceReflection::ComputeIntersection(const RenderAttributes& RenderAttribs)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_INTERSECTION);

    if (!RenderTech.IsInitializedSRB())
    {
        RenderTech.InitializeSRB();
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "cbCameraAttribs"}.Set(RenderAttribs.pPostFXContext->GetCameraAttribsCB());
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "cbScreenSpaceReflectionAttribs"}.Set(m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER]);
    }

    if (m_FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION)
    {
        const Uint32 CurrFrameIdx = RenderAttribs.pPostFXContext->GetFrameDesc().Index & 1u;
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureGuide"}.Set(m_Resources[RESOURCE_IDENTIFIER_GUIDE0 + CurrFrameIdx].GetTextureSRV());
    }
    else
    {
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureRoughness"}.Set(m_Resources[RESOURCE_IDENTIFIER_ROUGHNESS].GetTextureSRV());
    }

    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureRadiance"}.Set(RenderAttribs.pColorBufferSRV);
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureNormal"}.Set(RenderAttribs.pNormalBufferSRV);
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureBlueNoise"}.Set(RenderAttribs.pPostFXContext->Get2DBlueNoiseSRV(PostFXContext::BLUE_NOISE_DIMENSION_XY));
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureDepthHierarchy"}.Set(m_pDepthPyramid->GetSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureMotion"}.Set(RenderAttribs.pMotionVectorsSRV);

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeIntersection"};

    ITextureView* pRTVs[] = {
        m_Resources[RESOURCE_IDENTIFIER_RADIANCE].GetTextureRTV(),
        m_Resources[RESOURCE_IDENTIFIER_RAY_DIRECTION_PDF].GetTextureRTV(),
    };

    constexpr float4 RTVClearColor = float4(0.0, 0.0, 0.0, 0.0);

    RenderAttribs.pDeviceContext->SetRenderTargets(_countof(pRTVs), pRTVs, GetReflectionMaskDSV(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->ClearRenderTarget(pRTVs[0], RTVClearColor.Data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->ClearRenderTarget(pRTVs[1], RTVClearColor.Data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    RenderAttribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    RenderAttribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void ScreenSpaceReflection::ComputeSpatialReconstruction(const RenderAttributes& RenderAttribs)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_SPATIAL_RECONSTRUCTION);

    if (!RenderTech.IsInitializedSRB())
    {
        RenderTech.InitializeSRB();
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "cbCameraAttribs"}.Set(RenderAttribs.pPostFXContext->GetCameraAttribsCB());
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "cbScreenSpaceReflectionAttribs"}.Set(m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER]);
    }

    if (m_FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION)
    {
        const Uint32 CurrFrameIdx = RenderAttribs.pPostFXContext->GetFrameDesc().Index & 1u;
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureGuide"}.Set(m_Resources[RESOURCE_IDENTIFIER_GUIDE0 + CurrFrameIdx].GetTextureSRV());
    }
    else
    {
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureRoughness"}.Set(m_Resources[RESOURCE_IDENTIFIER_ROUGHNESS].GetTextureSRV());
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureNormal"}.Set(RenderAttribs.pNormalBufferSRV);
    }

    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureDepth"}.Set(RenderAttribs.pDepthBufferSRV);
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureRayDirectionPDF"}.Set(m_Resources[RESOURCE_IDENTIFIER_RAY_DIRECTION_PDF].GetTextureSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureIntersectSpecular"}.Set(m_Resources[RESOURCE_IDENTIFIER_RADIANCE].GetTextureSRV());

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "SpatialReconstruction"};

    ITextureView* pRTVs[] = {
        m_Resources[RESOURCE_IDENTIFIER_RESOLVED_RADIANCE].GetTextureRTV(),
        m_Resources[RESOURCE_IDENTIFIER_RESOLVED_VARIANCE].GetTextureRTV(),
        m_Resources[RESOURCE_IDENTIFIER_RESOLVED_DEPTH].GetTextureRTV(),
    };

    // Only radiance is sampled outside the current mask by the temporal neighborhood filter.
    constexpr float RadianceClearColor[4] = {};
    RenderAttribs.pDeviceContext->SetRenderTargets(_countof(pRTVs), pRTVs, GetReflectionMaskDSV(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->ClearRenderTarget(pRTVs[0], RadianceClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    RenderAttribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    RenderAttribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void ScreenSpaceReflection::ComputeTemporalAccumulation(const RenderAttributes& RenderAttribs)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_TEMPORAL_ACCUMULATION);

    if (!RenderTech.IsInitializedSRB())
    {
        RenderTech.InitializeSRB();
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "cbCameraAttribs"}.Set(RenderAttribs.pPostFXContext->GetCameraAttribsCB());
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "cbScreenSpaceReflectionAttribs"}.Set(m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER]);
    }

    const Uint32 FrameIndex   = RenderAttribs.pPostFXContext->GetFrameDesc().Index;
    const Uint32 CurrFrameIdx = (FrameIndex + 0) & 0x01;
    const Uint32 PrevFrameIdx = (FrameIndex + 1) & 0x01;

    if (m_FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION)
    {
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureGuide"}.Set(m_Resources[RESOURCE_IDENTIFIER_GUIDE0 + CurrFrameIdx].GetTextureSRV());
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TexturePrevGuide"}.Set(m_Resources[RESOURCE_IDENTIFIER_GUIDE0 + PrevFrameIdx].GetTextureSRV());
    }
    else
    {
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TexturePrevDepth"}.Set(RenderAttribs.pPostFXContext->GetPreviousDepth());
    }

    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureMotion"}.Set(RenderAttribs.pMotionVectorsSRV);
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureHitDepth"}.Set(m_Resources[RESOURCE_IDENTIFIER_RESOLVED_DEPTH].GetTextureSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureCurrDepth"}.Set(RenderAttribs.pPostFXContext->GetReprojectedDepth());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureCurrRadiance"}.Set(m_Resources[RESOURCE_IDENTIFIER_RESOLVED_RADIANCE].GetTextureSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureCurrVariance"}.Set(m_Resources[RESOURCE_IDENTIFIER_RESOLVED_VARIANCE].GetTextureSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TexturePrevRadiance"}.Set(m_Resources[RESOURCE_IDENTIFIER_RADIANCE_HISTORY0 + PrevFrameIdx].GetTextureSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TexturePrevVariance"}.Set(m_Resources[RESOURCE_IDENTIFIER_VARIANCE_HISTORY0 + PrevFrameIdx].GetTextureSRV());

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeTemporalAccumulation"};

    ITextureView* pRTVs[] = {
        m_Resources[RESOURCE_IDENTIFIER_RADIANCE_HISTORY0 + CurrFrameIdx].GetTextureRTV(),
        m_Resources[RESOURCE_IDENTIFIER_VARIANCE_HISTORY0 + CurrFrameIdx].GetTextureRTV(),
    };

    RenderAttribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->SetRenderTargets(_countof(pRTVs), pRTVs, GetReflectionMaskDSV(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    // The half-resolution Catmull-Rom filter can also read outside the validated bilinear footprint.
    if (m_FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION)
    {
        constexpr float Zero[4] = {};
        RenderAttribs.pDeviceContext->ClearRenderTarget(pRTVs[0], Zero, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    }
    RenderAttribs.pDeviceContext->ClearRenderTarget(pRTVs[1], VarianceHistoryClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    RenderAttribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    RenderAttribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void ScreenSpaceReflection::ComputeBilateralCleanup(const RenderAttributes& RenderAttribs)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_BILATERAL_CLEANUP);

    if (!RenderTech.IsInitializedSRB())
    {
        RenderTech.InitializeSRB();
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "cbCameraAttribs"}.Set(RenderAttribs.pPostFXContext->GetCameraAttribsCB());
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "cbScreenSpaceReflectionAttribs"}.Set(m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER]);
    }

    const Uint32 CurrFrameIdx = RenderAttribs.pPostFXContext->GetFrameDesc().Index & 0x1u;

    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureRadiance"}.Set(m_Resources[RESOURCE_IDENTIFIER_RADIANCE_HISTORY0 + CurrFrameIdx].GetTextureSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureVariance"}.Set(m_Resources[RESOURCE_IDENTIFIER_VARIANCE_HISTORY0 + CurrFrameIdx].GetTextureSRV());
    if (m_FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION)
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureGuide"}.Set(m_Resources[RESOURCE_IDENTIFIER_GUIDE0 + CurrFrameIdx].GetTextureSRV());

    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureRoughness"}.Set(m_Resources[RESOURCE_IDENTIFIER_ROUGHNESS].GetTextureSRV());
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureNormal"}.Set(RenderAttribs.pNormalBufferSRV);
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureDepth"}.Set(RenderAttribs.pDepthBufferSRV);

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeBilateralCleanup"};

    ITextureView* pRTVs[] = {
        m_Resources[RESOURCE_IDENTIFIER_OUTPUT].GetTextureRTV(),
    };

    constexpr float4 RTVClearColor = float4(0.0, 0.0, 0.0, 0.0);

    RenderAttribs.pDeviceContext->SetRenderTargets(_countof(pRTVs), pRTVs, m_DepthStencilMaskDSVReadOnly, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->ClearRenderTarget(pRTVs[0], RTVClearColor.Data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    RenderAttribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    RenderAttribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void ScreenSpaceReflection::ComputePlaceholderTexture(const RenderAttributes& RenderAttribs)
{
    float ClearColor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    RenderAttribs.pPostFXContext->ClearRenderTarget(RenderAttribs.pDeviceContext, m_Resources[RESOURCE_IDENTIFIER_OUTPUT], ClearColor);
}

ScreenSpaceReflection::RenderTechnique& ScreenSpaceReflection::GetRenderTechnique(RENDER_TECH RenderTech)
{
    return m_RenderTech[{RenderTech, m_FeatureFlags, m_UseReverseDepth}];
}

} // namespace Diligent
