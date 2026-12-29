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
#pragma once

/// \file
/// Defines Diligent::ScreenSpaceAmbientOcclusion class implementing screen-space ambient occlusion post-process effect.

#include <unordered_map>
#include <memory>

#include "../../../../DiligentCore/Common/interface/Timer.hpp"
#include "../../../../DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h"
#include "../../../../DiligentCore/Graphics/GraphicsTools/interface/RenderStateCache.h"
#include "../../../../DiligentCore/Common/interface/RefCntAutoPtr.hpp"
#include "../../../../DiligentCore/Common/interface/BasicMath.hpp"

#include "PostProcess/Common/interface/PostFXRenderTechnique.hpp"
#include "PostProcess/Common/interface/PostFXContext.hpp"
#include "PostProcess/Common/interface/PostFXQualityProfile.hpp"

namespace Diligent
{

namespace HLSL
{
struct ScreenSpaceAmbientOcclusionAttribs;
}

/// Implements [screen-space ambient occlusion post-process effect](https://github.com/DiligentGraphics/DiligentFX/tree/master/PostProcess/ScreenSpaceAmbientOcclusion).

/// \include{doc} DiligentFX/PostProcess/ScreenSpaceAmbientOcclusion/README.md
class ScreenSpaceAmbientOcclusion
{
public:
    /// Feature flags that control the behavior of the effect.
    enum FEATURE_FLAGS : Uint32
    {
        /// No feature flags are set.
        FEATURE_FLAG_NONE = 0u,

        /// Use half-precision depth buffer.
        FEATURE_FLAG_HALF_PRECISION_DEPTH = 1u << 0u,

        /// Compute and denoise at half resolution, then upsample to the full viewport.
        FEATURE_FLAG_HALF_RESOLUTION = 1u << 1u,

        /// The normal buffer stores world-space normals encoded by EncodeOctahedralNormal in RG.
        FEATURE_FLAG_OCTAHEDRAL_NORMALS = 1u << 2u
    };

    /// Ambient occlusion algorithm.
    enum ALGORITHM_TYPE : Uint32
    {
        /// Ground-Truth Ambient Occlusion (cosine-weighted horizon integration).
        ALGORITHM_TYPE_GTAO = 0,

        /// Horizon-Based Ambient Occlusion (uniformly weighted horizon integration).
        ALGORITHM_TYPE_HBAO = 1,

        /// Visibility Bitmask Ambient Occlusion (partial occlusion via a per-sector bit field).
        ALGORITHM_TYPE_VBAO = 2
    };

    /// Updates only SliceCount, SamplesPerSlice and FEATURE_FLAG_HALF_RESOLUTION.
    /// Apply the profile before calling GetRequiredResources() and PrepareResources().
    static void ApplyQualitySettings(POST_FX_QUALITY_PROFILE                   Profile,
                                     HLSL::ScreenSpaceAmbientOcclusionAttribs& Attribs,
                                     FEATURE_FLAGS&                            FeatureFlags);

    /// Shared inputs to request from PostFXContext for the flags passed to PrepareResources().
    static constexpr PostFXContext::RESOURCE_FLAGS GetRequiredResources(FEATURE_FLAGS FeatureFlags = FEATURE_FLAG_NONE)
    {
        // Half-resolution SSAO builds its pyramid from downsampled depth.
        return PostFXContext::RESOURCE_BLUE_NOISE |
            PostFXContext::RESOURCE_REPROJECTED_DEPTH |
            PostFXContext::RESOURCE_CLOSEST_MOTION |
            PostFXContext::RESOURCE_PREVIOUS_DEPTH |
            ((FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION) ? PostFXContext::RESOURCE_NONE : PostFXContext::RESOURCE_DEPTH_PYRAMID);
    }

    /// Render attributes.
    struct RenderAttributes
    {
        /// Render device that may be used to create new objects needed for this frame, if any.
        IRenderDevice* pDevice = nullptr;

        /// Optional render state cache to optimize state loading.
        IRenderStateCache* pStateCache = nullptr;

        /// Device context that will record the rendering commands.
        IDeviceContext* pDeviceContext = nullptr;

        /// PostFX context
        PostFXContext* pPostFXContext = nullptr;

        /// Shader resource view of the source depth.
        ITextureView* pDepthBufferSRV = nullptr;

        /// Shader resource view of the source normal buffer
        ITextureView* pNormalBufferSRV = nullptr;

        /// SSAO settings
        const HLSL::ScreenSpaceAmbientOcclusionAttribs* pSSAOAttribs = nullptr;
    };

    /// Create info.
    struct CreateInfo
    {
        /// Whether to enable asynchronous shader and pipeline state creation.

        /// If enabled, the shaders and pipeline state objects will be created using
        /// the engine's asynchronous creation mechanism. While shaders are being
        /// compiled, the effect will do nothing.
        bool EnableAsyncCreation = false;
    };

public:
    /// Creates a new instance of the ScreenSpaceAmbientOcclusion class.
    ScreenSpaceAmbientOcclusion(IRenderDevice* pDevice, const CreateInfo& CI);

    ~ScreenSpaceAmbientOcclusion();

    /// Drops bindings and shared intermediates when disabled. Prepare resources before using the effect again.
    void ReleaseBindings();

    /// Prepares the effect for rendering.
    void PrepareResources(IRenderDevice* pDevice, IDeviceContext* pDeviceContext, PostFXContext* pPostFXContext, FEATURE_FLAGS FeatureFlags);

    /// Executes the effect. Returns POST_FX_EXECUTION_STATUS_PENDING after
    /// writing the placeholder texture while asynchronous pipeline creation is pending.
    POST_FX_EXECUTION_STATUS Execute(const RenderAttributes& RenderAttribs);

    /// Adds the ImGui controls to the UI.
    static bool UpdateUI(HLSL::ScreenSpaceAmbientOcclusionAttribs& SSRAttribs, FEATURE_FLAGS& FeatureFlags);

    /// Returns the shader resource view of the full-resolution occlusion texture.
    ITextureView* GetAmbientOcclusionSRV() const;

private:
    struct RenderTechnique : PostFXRenderTechnique
    {
        // Mip inputs belong to this technique's SRB and are resolved when it is created.
        IShaderResourceVariable* pDepthMip   = nullptr;
        IShaderResourceVariable* pHistoryMip = nullptr;
    };

    using ResourceInternal = RefCntAutoPtr<IDeviceObject>;

    enum RENDER_TECH : Uint32
    {
        RENDER_TECH_COMPUTE_DOWNSAMPLED_DEPTH_BUFFER = 0,
        RENDER_TECH_COMPUTE_PREFILTERED_DEPTH_BUFFER,
        RENDER_TECH_COMPUTE_AMBIENT_OCCLUSION,
        RENDER_TECH_COMPUTE_TEMPORAL_ACCUMULATION,
        RENDER_TECH_COMPUTE_CONVOLUTED_DEPTH_HISTORY,
        RENDER_TECH_COMPUTE_RESAMPLED_HISTORY,
        RENDER_TECH_COMPUTE_SPATIAL_RECONSTRUCTION,
        RENDER_TECH_COMPUTE_BILATERAL_UPSAMPLING,
        RENDER_TECH_COUNT
    };

    enum RESOURCE_IDENTIFIER : Uint32
    {
        RESOURCE_IDENTIFIER_CONSTANT_BUFFER = 0,
        RESOURCE_IDENTIFIER_DEPTH_HALF_RES,
        RESOURCE_IDENTIFIER_OCCLUSION_UPSAMPLED,
        RESOURCE_IDENTIFIER_OCCLUSION,
        RESOURCE_IDENTIFIER_OCCLUSION_HISTORY_LENGTH0,
        RESOURCE_IDENTIFIER_OCCLUSION_HISTORY_LENGTH1,
        RESOURCE_IDENTIFIER_OCCLUSION_HISTORY_RESOLVED,
        RESOURCE_IDENTIFIER_COUNT
    };

    bool PrepareShadersAndPSO(const RenderAttributes& RenderAttribs);

    void ReleaseShaderBindings();
    void UpdateConstantBuffer(const RenderAttributes& RenderAttribs, bool ResetTimer);

    void ComputeDownsampledDepth(const RenderAttributes& RenderAttribs);

    void ComputePrefilteredDepth(const RenderAttributes& RenderAttribs);

    void ComputeAmbientOcclusion(const RenderAttributes& RenderAttribs, ITextureView* pHalfResDepthSRV);

    void ComputeTemporalAccumulation(const RenderAttributes& RenderAttribs);

    void ComputeConvolutedDepthHistory(const RenderAttributes& RenderAttribs, ITextureView* pHalfResDepthSRV);

    void ComputeResampledHistory(const RenderAttributes& RenderAttribs);

    void ComputeSpatialReconstruction(const RenderAttributes& RenderAttribs, ITextureView* pDepthSRV);

    void ComputeBilateralUpsampling(const RenderAttributes& RenderAttribs);

    void ComputePlaceholderTexture(const RenderAttributes& RenderAttribs);

    RenderTechnique& GetRenderTechnique(RENDER_TECH RenderTech);

private:
    struct RenderTechniqueKey
    {
        const RENDER_TECH    RenderTech;
        const FEATURE_FLAGS  FeatureFlags;
        const ALGORITHM_TYPE Algorithm;
        const Uint32         SliceCount;
        const Uint32         SamplesPerSlice;
        const bool           UseReverseDepth;

        RenderTechniqueKey(RENDER_TECH    _RenderTech,
                           FEATURE_FLAGS  _FeatureFlags,
                           ALGORITHM_TYPE _Algorithm,
                           Uint32         _SliceCount,
                           Uint32         _SamplesPerSlice,
                           bool           _UseReverseDepth) :
            RenderTech{_RenderTech},
            FeatureFlags{_FeatureFlags},
            Algorithm{_Algorithm},
            SliceCount{_SliceCount},
            SamplesPerSlice{_SamplesPerSlice},
            UseReverseDepth{_UseReverseDepth}
        {}

        constexpr bool operator==(const RenderTechniqueKey& RHS) const
        {
            return RenderTech == RHS.RenderTech &&
                FeatureFlags == RHS.FeatureFlags &&
                Algorithm == RHS.Algorithm &&
                SliceCount == RHS.SliceCount &&
                SamplesPerSlice == RHS.SamplesPerSlice &&
                UseReverseDepth == RHS.UseReverseDepth;
        }

        struct Hasher
        {
            size_t operator()(const RenderTechniqueKey& Key) const
            {
                return ComputeHash(Key.RenderTech, Key.FeatureFlags, Key.Algorithm, Key.SliceCount, Key.SamplesPerSlice, Key.UseReverseDepth);
            }
        };
    };

    std::unordered_map<RenderTechniqueKey, RenderTechnique, RenderTechniqueKey::Hasher> m_RenderTech;

    ResourceRegistry m_Resources{RESOURCE_IDENTIFIER_COUNT};

    std::unique_ptr<HLSL::ScreenSpaceAmbientOcclusionAttribs> m_SSAOAttribs;

    std::shared_ptr<PostFXMipChain> m_pDepthPyramid;
    std::unique_ptr<PostFXMipChain> m_pConvolutedHistory;

    struct
    {
        TEXTURE_FORMAT DepthPyramid  = TEX_FORMAT_R32_FLOAT;
        TEXTURE_FORMAT HalfResDepth  = TEX_FORMAT_R32_FLOAT;
        TEXTURE_FORMAT Occlusion     = TEX_FORMAT_R8_UNORM;
        TEXTURE_FORMAT HistoryLength = TEX_FORMAT_R16_FLOAT;

    } m_BackBufferFormats;

    UniqueIdentifier m_TextureCacheVersion  = 0;
    UniqueIdentifier m_MipChainCacheVersion = 0;
    Uint32           m_BackBufferWidth      = 0;
    Uint32           m_BackBufferHeight     = 0;
    Uint32           m_CurrentFrameIdx      = 0;
    Uint32           m_LastFrameIdx         = ~0u;

    FEATURE_FLAGS  m_FeatureFlags    = FEATURE_FLAG_NONE;
    ALGORITHM_TYPE m_Algorithm       = ALGORITHM_TYPE_GTAO;
    Uint32         m_SliceCount      = 3;
    Uint32         m_SamplesPerSlice = 3;
    bool           m_UseReverseDepth = false;
    CreateInfo     m_Settings;

    Timer m_FrameTimer;
};

DEFINE_FLAG_ENUM_OPERATORS(ScreenSpaceAmbientOcclusion::FEATURE_FLAGS)

} // namespace Diligent
