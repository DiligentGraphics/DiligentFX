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

#pragma once

/// \file
/// Defines Diligent::ScreenSpaceReflection class implementing screen-space reflection post-process effect.

#include <unordered_map>
#include <memory>
#include <optional>

#include "../../../../DiligentCore/Common/interface/Timer.hpp"
#include "../../../../DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h"
#include "../../../../DiligentCore/Graphics/GraphicsTools/interface/ResourceRegistry.hpp"
#include "../../../../DiligentCore/Common/interface/RefCntAutoPtr.hpp"
#include "../../../../DiligentCore/Common/interface/BasicMath.hpp"

#include "PostProcess/Common/interface/PostFXContext.hpp"
#include "PostProcess/Common/interface/PostFXQualityProfile.hpp"
#include "PostProcess/Common/interface/PostFXRenderTechnique.hpp"

namespace Diligent
{

namespace HLSL
{
struct ScreenSpaceReflectionAttribs;
}


// TODO: Implement SPD for depth buffer

/// Implements [screen-space reflection post-process effect](https://github.com/DiligentGraphics/DiligentFX/tree/master/PostProcess/ScreenSpaceReflection).

/// \include{doc} DiligentFX/PostProcess/ScreenSpaceReflection/README.md
class ScreenSpaceReflection
{
public:
    /// Feature flags that control the behavior of the effect.
    enum FEATURE_FLAGS : Uint32
    {
        /// No feature flags are set.
        FEATURE_FLAG_NONE = 0u,

        // When using this flag, you only need to pass the color buffer of the previous frame.
        // We find the intersection using the depth buffer of the current frame, and when an intersection is found,
        // we make the corresponding offset by the velocity vector at the intersection point, for sampling from the color buffer.
        FEATURE_FLAG_PREVIOUS_FRAME = 1u << 0u,

        /// Trace and denoise at half resolution, then upsample to the full-resolution output.
        FEATURE_FLAG_HALF_RESOLUTION = 1u << 1u,

        /// The normal buffer stores world-space normals encoded by EncodeOctahedralNormal in RG.
        FEATURE_FLAG_OCTAHEDRAL_NORMALS = 1u << 2u
    };

    /// Updates only MaxTraversalIntersections and FEATURE_FLAG_HALF_RESOLUTION.
    /// Apply the profile before calling GetRequiredResources() and PrepareResources().
    static void ApplyQualitySettings(POST_FX_QUALITY_PROFILE             Profile,
                                     HLSL::ScreenSpaceReflectionAttribs& Attribs,
                                     FEATURE_FLAGS&                      FeatureFlags);

    /// Shared inputs to request from PostFXContext for the flags passed to PrepareResources().
    static constexpr PostFXContext::RESOURCE_FLAGS GetRequiredResources(FEATURE_FLAGS FeatureFlags = FEATURE_FLAG_NONE)
    {
        // Half-resolution SSR stores the previous receiver depth in its guide.
        return PostFXContext::RESOURCE_BLUE_NOISE |
            PostFXContext::RESOURCE_REPROJECTED_DEPTH |
            PostFXContext::RESOURCE_DEPTH_PYRAMID |
            ((FeatureFlags & FEATURE_FLAG_HALF_RESOLUTION) ? PostFXContext::RESOURCE_NONE : PostFXContext::RESOURCE_PREVIOUS_DEPTH);
    }

    /// Render attributes.
    struct RenderAttributes
    {
        /// Device context that will record the rendering commands.
        IDeviceContext* pDeviceContext = nullptr;

        /// Shared context that supplies the render device and optional state cache.
        PostFXContext* pPostFXContext = nullptr;

        /// Shader resource view of the source color
        ITextureView* pColorBufferSRV = nullptr;

        /// Shader resource view of the source depth.
        ITextureView* pDepthBufferSRV = nullptr;

        /// Shader resource view of the source normal buffer
        ITextureView* pNormalBufferSRV = nullptr;

        /// Shader resource view of the source roughness buffer
        ITextureView* pMaterialBufferSRV = nullptr;

        /// Shader resource view of the source motion buffer
        ITextureView* pMotionVectorsSRV = nullptr;

        /// SSR settings
        const HLSL::ScreenSpaceReflectionAttribs* pSSRAttribs = nullptr;
    };

    /// Create info.
    struct CreateInfo
    {
        /// Whether to enable asynchronous shader and pipeline state creation.

        /// If enabled, the shaders and pipeline state objects will be created using
        /// the engine's asynchronous creation mechanism. While shaders are being
        /// compiled, the effect will do nothing and return a black texture.
        bool EnableAsyncCreation = false;
    };

public:
    /// Creates a new instance of the ScreenSpaceReflection class.
    ScreenSpaceReflection(IRenderDevice* pDevice, const CreateInfo& CI);

    ~ScreenSpaceReflection();

    /// Drops bindings and shared intermediates when disabled. Prepare resources before using the effect again.
    void ReleaseBindings();

    /// Start fresh on the next rendered frame, for example after a camera cut or scene change.
    void ResetHistory() noexcept { m_HistoryFrameIndex.reset(); }

    /// Prepares resources for the effect.
    void PrepareResources(IDeviceContext* pDeviceContext, PostFXContext* pPostFXContext, FEATURE_FLAGS FeatureFlags);

    /// Executes the screen-space reflection effect.
    POST_FX_EXECUTION_STATUS Execute(const RenderAttributes& RenderAttribs);

    /// Adds the ImGui controls to the UI.
    static bool UpdateUI(HLSL::ScreenSpaceReflectionAttribs& SSRAttribs, FEATURE_FLAGS& FeatureFlags, Uint32& DisplayMode);

    /// Returns the shader resource view of the screen-space reflection texture.
    ITextureView* GetSSRRadianceSRV() const;

private:
    struct RenderTechnique : PostFXRenderTechnique
    {
        // Mip inputs belong to this technique's SRB and are resolved when it is created.
        IShaderResourceVariable* pDepthMip = nullptr;
    };

    using ResourceInternal = RefCntAutoPtr<IDeviceObject>;

    enum RENDER_TECH : Uint32
    {
        RENDER_TECH_COMPUTE_HIERARCHICAL_DEPTH_BUFFER = 0,
        RENDER_TECH_COMPUTE_STENCIL_MASK_AND_EXTRACT_ROUGHNESS,
        RENDER_TECH_COMPUTE_DOWNSAMPLED_STENCIL_MASK,
        RENDER_TECH_COMPUTE_INTERSECTION,
        RENDER_TECH_COMPUTE_SPATIAL_RECONSTRUCTION,
        RENDER_TECH_COMPUTE_TEMPORAL_ACCUMULATION,
        RENDER_TECH_COMPUTE_BILATERAL_CLEANUP,
        RENDER_TECH_COUNT
    };

    enum RESOURCE_IDENTIFIER : Uint32
    {
        RESOURCE_IDENTIFIER_CONSTANT_BUFFER = 0,
        RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK,
        RESOURCE_IDENTIFIER_DEPTH_STENCIL_MASK_HALF_RES,
        RESOURCE_IDENTIFIER_ROUGHNESS,
        RESOURCE_IDENTIFIER_RADIANCE,
        RESOURCE_IDENTIFIER_RAY_DIRECTION_PDF,
        RESOURCE_IDENTIFIER_RESOLVED_RADIANCE,
        RESOURCE_IDENTIFIER_RESOLVED_VARIANCE,
        RESOURCE_IDENTIFIER_RESOLVED_DEPTH,
        RESOURCE_IDENTIFIER_RADIANCE_HISTORY0,
        RESOURCE_IDENTIFIER_RADIANCE_HISTORY1,
        RESOURCE_IDENTIFIER_VARIANCE_HISTORY0,
        RESOURCE_IDENTIFIER_VARIANCE_HISTORY1,
        RESOURCE_IDENTIFIER_GUIDE0,
        RESOURCE_IDENTIFIER_GUIDE1,
        RESOURCE_IDENTIFIER_OUTPUT,
        RESOURCE_IDENTIFIER_COUNT
    };

    bool PrepareShadersAndPSO(const PostFXContext& PostFX);

    void ReleaseShaderBindings();
    void UpdateConstantBuffer(const RenderAttributes& RenderAttribs, bool ResetAccumulation);

    ITextureView* GetReflectionMaskDSV() const;

    void ComputeHierarchicalDepthBuffer(const RenderAttributes& RenderAttribs);

    void ComputeStencilMaskAndExtractRoughness(const RenderAttributes& RenderAttribs);

    void ComputeDownsampledStencilMask(const RenderAttributes& RenderAttribs);

    void ComputeIntersection(const RenderAttributes& RenderAttribs);

    void ComputeSpatialReconstruction(const RenderAttributes& RenderAttribs);

    void ComputeTemporalAccumulation(const RenderAttributes& RenderAttribs);

    void ComputeBilateralCleanup(const RenderAttributes& RenderAttribs);

    void ComputePlaceholderTexture(const RenderAttributes& RenderAttribs);

    RenderTechnique& GetRenderTechnique(RENDER_TECH RenderTech);

private:
    struct RenderTechniqueKey
    {
        const RENDER_TECH   RenderTech;
        const FEATURE_FLAGS FeatureFlags;
        const bool          UseReverseDepth;

        RenderTechniqueKey(RENDER_TECH _RenderTech, FEATURE_FLAGS _FeatureFlags, bool _UseReverseDepth) :
            RenderTech{_RenderTech},
            FeatureFlags{_FeatureFlags},
            UseReverseDepth{_UseReverseDepth}
        {}

        constexpr bool operator==(const RenderTechniqueKey& RHS) const
        {
            return RenderTech == RHS.RenderTech &&
                FeatureFlags == RHS.FeatureFlags &&
                UseReverseDepth == RHS.UseReverseDepth;
        }

        struct Hasher
        {
            size_t operator()(const RenderTechniqueKey& Key) const
            {
                return ComputeHash(Key.FeatureFlags, Key.FeatureFlags, Key.UseReverseDepth);
            }
        };
    };

    std::unordered_map<RenderTechniqueKey, RenderTechnique, RenderTechniqueKey::Hasher> m_RenderTech;

    struct ShaderConstants;
    std::unique_ptr<ShaderConstants> m_pShaderConstants;

    ResourceRegistry m_Resources{RESOURCE_IDENTIFIER_COUNT};

    std::shared_ptr<PostFXMipChain> m_pDepthPyramid;
    RefCntAutoPtr<ITextureView>     m_DepthStencilMaskDSVReadOnly;
    RefCntAutoPtr<ITextureView>     m_DepthStencilMaskDSVReadOnlyHalfRes;

    UniqueIdentifier m_TextureCacheVersion  = 0;
    UniqueIdentifier m_MipChainCacheVersion = 0;
    Uint32           m_BackBufferWidth      = 0;
    Uint32           m_BackBufferHeight     = 0;

    std::optional<Uint32> m_HistoryFrameIndex;

    FEATURE_FLAGS m_FeatureFlags    = FEATURE_FLAG_NONE;
    bool          m_UseReverseDepth = false;
    CreateInfo    m_Settings;

    Timer m_FrameTimer;
};

DEFINE_FLAG_ENUM_OPERATORS(ScreenSpaceReflection::FEATURE_FLAGS)

} // namespace Diligent
