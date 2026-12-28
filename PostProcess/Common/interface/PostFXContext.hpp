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

#include <array>
#include <unordered_map>

#include "../../../../DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h"
#include "../../../../DiligentCore/Graphics/GraphicsTools/interface/RenderStateCache.h"
#include "../../../../DiligentCore/Graphics/GraphicsTools/interface/ResourceRegistry.hpp"
#include "../../../../DiligentCore/Common/interface/RefCntAutoPtr.hpp"
#include "../../../../DiligentCore/Common/interface/BasicMath.hpp"

#include "PostFXDepthPyramidBuilder.hpp"
#include "PostFXRenderTechnique.hpp"
#include "PostFXTextureCache.hpp"

namespace Diligent
{

namespace HLSL
{
struct CameraAttribs;
}

class PostFXContext
{
public:
    enum FEATURE_FLAGS : Uint32
    {
        FEATURE_FLAG_NONE                 = 0u,
        FEATURE_FLAG_REVERSED_DEPTH       = 1u << 0u,
        FEATURE_FLAG_HALF_PRECISION_DEPTH = 1u << 1u,
        FEATURE_FLAG_TEMPORAL_UPSCALING   = 1u << 2u,
    };

    /// Shared inputs consumed by post-processing effects.
    enum RESOURCE_FLAGS : Uint32
    {
        RESOURCE_NONE              = 0u,
        RESOURCE_BLUE_NOISE        = 1u << 0u,
        RESOURCE_REPROJECTED_DEPTH = 1u << 1u,
        RESOURCE_CLOSEST_MOTION    = 1u << 2u,
        RESOURCE_PREVIOUS_DEPTH    = 1u << 3u,

        /// Populate mip zero of an existing full-resolution R32_FLOAT depth pyramid.
        /// The effect builds the remaining mips using its own filter.
        RESOURCE_DEPTH_PYRAMID = 1u << 4u,

        RESOURCE_ALL = (RESOURCE_BLUE_NOISE |
                        RESOURCE_REPROJECTED_DEPTH |
                        RESOURCE_CLOSEST_MOTION |
                        RESOURCE_PREVIOUS_DEPTH |
                        RESOURCE_DEPTH_PYRAMID)
    };

    struct FrameDesc
    {
        Uint32 Index        = 0;
        Uint32 Width        = 0;
        Uint32 Height       = 0;
        Uint32 OutputWidth  = 0;
        Uint32 OutputHeight = 0;
    };

    struct RenderAttributes
    {
        /// Render device that may be used to create new objects needed for this frame, if any.
        IRenderDevice* pDevice = nullptr;

        /// Optional render state cache to optimize state loading.
        IRenderStateCache* pStateCache = nullptr;

        /// Device context that will record the rendering commands.
        IDeviceContext* pDeviceContext = nullptr;

        /// Current depth buffer for reprojection, the depth pyramid and closest motion.
        ITextureView* pCurrDepthBufferSRV = nullptr;

        /// Previous depth buffer. Pass null to retain the depth saved by StoreDepthHistory().
        ITextureView* pPrevDepthBufferSRV = nullptr;

        /// Motion vectors. Pass null to skip computing closest motion.
        ITextureView* pMotionVectorsSRV = nullptr;

        /// Current camera settings
        const HLSL::CameraAttribs* pCurrCamera = nullptr;

        /// Previous camera settings
        const HLSL::CameraAttribs* pPrevCamera = nullptr;

        /// If this parameter is null, the effect will use its own buffer.
        IBuffer* pCameraAttribsCB = nullptr;
    };

    struct TextureOperationAttribs
    {
        IRenderDevice* pDevice = nullptr;

        IRenderStateCache* pStateCache = nullptr;

        IDeviceContext* pDeviceContext = nullptr;
    };

    enum BLUE_NOISE_DIMENSION : Uint32
    {
        BLUE_NOISE_DIMENSION_XY = 0,
        BLUE_NOISE_DIMENSION_ZW,
        BLUE_NOISE_DIMENSION_COUNT
    };

    struct SupportedDeviceFeatures
    {
        bool TransitionSubresources  = false;
        bool TextureSubresourceViews = false;
        bool CopyDepthToColor        = false;
        bool ShaderBaseVertexOffset  = false; /// Indicates whether the Base Vertex is added to the VertexID in the vertex shader.
    };

    struct CreateInfo
    {
        bool EnableAsyncCreation = false;
        bool PackMatrixRowMajor  = false;

        /// Duration, in seconds, over which newly ready effects fade in.
        /// Zero applies the effect immediately.
        float TransitionDuration = 1.0f;
    };

public:
    PostFXContext(IRenderDevice* pDevice, const CreateInfo& CI);

    PostFXContext(const PostFXContext&) = delete;
    PostFXContext& operator=(const PostFXContext&) = delete;

    PostFXContext(PostFXContext&&) = default;
    PostFXContext& operator=(PostFXContext&&) = default;

    ~PostFXContext();

    /// Request the union of inputs needed by all stages of this frame.
    void PrepareResources(IRenderDevice* pDevice, const FrameDesc& Desc, FEATURE_FLAGS FeatureFlags, RESOURCE_FLAGS RequiredResources = RESOURCE_ALL);

    /// Runs all requested passes in one stage. For multiple stages, use BeginFrame() and EnsureResources().
    void Execute(const RenderAttributes& RenderAttribs);

    /// Updates the camera and prepares the requested pipelines without drawing.
    /// Call after PrepareResources() and before EnsureResources() or StoreDepthHistory() each frame.
    /// Execute() calls BeginFrame() automatically.
    void BeginFrame(const RenderAttributes& RenderAttribs);

    /// Computes only the requested inputs that have not yet been produced this frame.
    void EnsureResources(const RenderAttributes& RenderAttribs, RESOURCE_FLAGS Resources);

    /// Invalidates inputs affected by subsequent rendering, e.g. changes to depth or motion.
    /// Invalidate RESOURCE_REPROJECTED_DEPTH and RESOURCE_CLOSEST_MOTION after writing to
    /// scene depth in place. This also invalidates the base of the shared depth pyramid.
    void InvalidateResources(RESOURCE_FLAGS Resources);

    /// Saves depth for subsequent temporal passes. Call before modifying the source depth buffer.
    void StoreDepthHistory(IDeviceContext* pContext, ITextureView* pDepthSRV);

    /// Returns false after a configuration change until BeginFrame() confirms the requested pipelines are ready.
    bool IsPSOsReady() const;

    SHADER_COMPILE_FLAGS GetShaderCompileFlags(bool CompileAsynchronously) const;

    float GetTransitionAlpha(float ElapsedTime) const;

    ITextureView* Get2DBlueNoiseSRV(BLUE_NOISE_DIMENSION Dimension) const;

    ITextureView* GetReprojectedDepth() const;

    ITextureView* GetPreviousDepth() const;

    ITextureView* GetClosestMotionVectors() const;

    IBuffer* GetCameraAttribsCB() const;

    const SupportedDeviceFeatures& GetSupportedFeatures() const
    {
        return m_SupportedFeatures;
    }

    FEATURE_FLAGS GetFeatureFlags() const
    {
        return m_FeatureFlags;
    }

    const FrameDesc& GetFrameDesc() const
    {
        return m_FrameDesc;
    }

    /// Request intermediate resources after PrepareResources().
    PostFXTextureCache&  GetTextureCache() { return m_TextureCache; }
    PostFXMipChainCache& GetMipChainCache() { return m_MipChainCache; }

    void ClearRenderTarget(const TextureOperationAttribs& Attribs, ITexture* pTexture, float ClearColor[]);

    void CopyTextureDepth(const TextureOperationAttribs& Attribs, ITextureView* pSRV, ITextureView* pRTV);

    void CopyTextureColor(const TextureOperationAttribs& attribs, ITextureView* pSRV, ITextureView* pRTV);

    /// Build a filtered depth pyramid, optionally filtering another target alongside it.
    /// Pass null for pDepthSRV to reuse mip zero from an earlier build of the same chain.
    void BuildDepthPyramid(const TextureOperationAttribs&           Attribs,
                           ITextureView*                            pDepthSRV,
                           const PostFXRenderTechnique&             Filter,
                           Uint32                                   MipCount,
                           const PostFXDepthPyramidBuilder::Target& Depth,
                           const PostFXDepthPyramidBuilder::Target* pFirstTarget = nullptr)
    {
        m_DepthPyramidBuilder.Build(*this, Attribs.pDevice, Attribs.pDeviceContext, pDepthSRV, Filter, MipCount, Depth, pFirstTarget);
    }

private:
    using RenderTechnique  = PostFXRenderTechnique;
    using ResourceInternal = RefCntAutoPtr<IDeviceObject>;

    enum RENDER_TECH : Uint32
    {
        RENDER_TECH_COMPUTE_BLUE_NOISE_TEXTURE = 0,
        RENDER_TECH_COMPUTE_REPROJECTED_DEPTH,
        RENDER_TECH_COMPUTE_CLOSEST_MOTION,
        RENDER_TECH_COMPUTE_PREVIOUS_DEPTH,
        RENDER_TECH_INTERNAL_LAST = RENDER_TECH_COMPUTE_PREVIOUS_DEPTH,
        RENDER_TECH_COPY_DEPTH,
        RENDER_TECH_COPY_COLOR,
        RENDER_TECH_COUNT
    };

    enum RESOURCE_IDENTIFIER : Uint32
    {
        RESOURCE_IDENTIFIER_CONSTANT_BUFFER = 0,
        RESOURCE_IDENTIFIER_INDEX_BUFFER_INTERMEDIATE,
        RESOURCE_IDENTIFIER_SOBOL_BUFFER,
        RESOURCE_IDENTIFIER_SCRAMBLING_TILE_BUFFER,
        RESOURCE_IDENTIFIER_BLUE_NOISE_TEXTURE_XY,
        RESOURCE_IDENTIFIER_BLUE_NOISE_TEXTURE_ZW,
        RESOURCE_IDENTIFIER_REPROJECTED_DEPTH,
        RESOURCE_IDENTIFIER_PREVIOUS_DEPTH,
        RESOURCE_IDENTIFIER_CLOSEST_MOTION,
        RESOURCE_IDENTIFIER_COUNT
    };

    void PrepareBlueNoiseResources(IRenderDevice* pDevice);

    bool PrepareShadersAndPSO(const RenderAttributes& RenderAttribs, FEATURE_FLAGS FeatureFlags);

    void ComputeBlueNoiseTexture(const RenderAttributes& RenderAttribs);
    void ComputeReprojectedDepth(IDeviceContext* pContext, ITextureView* pDepthSRV, ITextureView* pMipZeroRTV);
    void ComputeClosestMotion(IDeviceContext* pContext, ITextureView* pDepthSRV, ITextureView* pMotionVectorsSRV);

    RenderTechnique& GetRenderTechnique(RENDER_TECH RenderTech, FEATURE_FLAGS FeatureFlags, TEXTURE_FORMAT TextureFormat);

private:
    struct RenderTechniqueKey
    {
        const RENDER_TECH    RenderTech;
        const FEATURE_FLAGS  FeatureFlags;
        const TEXTURE_FORMAT TextureFormat;

        RenderTechniqueKey(RENDER_TECH _RenderTech, FEATURE_FLAGS _FeatureFlags, TEXTURE_FORMAT _TextureFormat) :
            RenderTech{_RenderTech},
            FeatureFlags{_FeatureFlags},
            TextureFormat{_TextureFormat}
        {}

        constexpr bool operator==(const RenderTechniqueKey& RHS) const
        {
            return RenderTech == RHS.RenderTech &&
                FeatureFlags == RHS.FeatureFlags &&
                TextureFormat == RHS.TextureFormat;
        }

        struct Hasher
        {
            size_t operator()(const RenderTechniqueKey& Key) const
            {
                return ComputeHash(Key.FeatureFlags, Key.FeatureFlags, Key.TextureFormat);
            }
        };
    };

    std::unordered_map<RenderTechniqueKey, RenderTechnique, RenderTechniqueKey::Hasher> m_RenderTech;

    ResourceRegistry          m_Resources{RESOURCE_IDENTIFIER_COUNT};
    PostFXTextureCache        m_TextureCache;
    PostFXMipChainCache       m_MipChainCache;
    PostFXDepthPyramidBuilder m_DepthPyramidBuilder;

    FrameDesc               m_FrameDesc         = {};
    SupportedDeviceFeatures m_SupportedFeatures = {};
    bool                    m_PSOsReady         = false;

    RefCntAutoPtr<IShader> m_pVSCopyTexture;
    RefCntAutoPtr<IShader> m_pPSCopyTexture;

    FEATURE_FLAGS  m_FeatureFlags      = FEATURE_FLAG_NONE;
    RESOURCE_FLAGS m_RequiredResources = RESOURCE_NONE;
    RESOURCE_FLAGS m_ValidResources    = RESOURCE_NONE;
    CreateInfo     m_Settings;
};

DEFINE_FLAG_ENUM_OPERATORS(PostFXContext::FEATURE_FLAGS)
DEFINE_FLAG_ENUM_OPERATORS(PostFXContext::RESOURCE_FLAGS)

} // namespace Diligent
