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

#pragma once

#include "Render/RadientFrameRenderTargets.hpp"
#include "Render/RadientLightList.hpp"
#include "Render/RadientPBRRenderer.hpp"
#include "Render/Tessera/RadientTesseraFrameHistory.hpp"
#include "Render/Tessera/RadientTesseraBufferSuballocator.hpp"
#include "Render/Tessera/RadientTesseraMaterialCache.hpp"
#include "Assets/RadientMaterialAssetManager.hpp"
#include "RadientView.h"

#include "GLTFLoader.hpp"

#include <array>
#include <memory>

namespace Diligent
{

/// View-independent inputs used to populate Tessera PBR frame attributes.
struct RadientTesseraGeometryFrameAttribs
{
    const RadientEnvironmentDesc& Environment;
    IRadientScene*                pScene                = nullptr;
    RadientEntityID               Camera                = InvalidRadientEntityID;
    ITextureView*                 pPrefilteredEnvMapSRV = nullptr;
    float2                        CameraJitter;
    PBR_Renderer::DebugViewType   DebugView = PBR_Renderer::DebugViewType::None;
};

/// Shared Tessera renderer state used by geometry passes.
class RadientTesseraGeometryRenderer
{
public:
    // Each G-buffer semantic has its own bit in the pixel shader's PSO key.
    static constexpr PBR_Renderer::PSO_FLAGS GetOutputFlag(RadientFrameRenderTargets::GBufferTarget Target) noexcept;

    static const PBR_Renderer::PSO_FLAGS AllOutputFlags;

    // Attenuation and transparent shading must operate on the same G-buffer outputs.
    static constexpr std::array<RadientFrameRenderTargets::GBufferTarget, 4> OITBlendTargets = {
        RadientFrameRenderTargets::GBUFFER_TARGET_SCENE_COLOR,
        RadientFrameRenderTargets::GBUFFER_TARGET_BASE_COLOR,
        RadientFrameRenderTargets::GBUFFER_TARGET_MATERIAL,
        RadientFrameRenderTargets::GBUFFER_TARGET_IBL,
    };

    static const PBR_Renderer::PSO_FLAGS OITOutputFlags;

    RadientTesseraGeometryRenderer(Uint32                                MaterialTextureSlotCount,
                                   const RadientMaterialDefaultTextures& DefaultTextures,
                                   Uint32                                MultiDrawBatchSize        = 16,
                                   Uint32                                MaxActiveMorphTargetCount = 4,
                                   Uint32                                OITLayerCount             = 0);

    /// Initializes renderer-global resources and retries dependencies that may
    /// have become ready since the previous frame.
    RADIENT_STATUS BeginFrame(IRenderDevice*  pDevice,
                              IDeviceContext* pContext);

    /// Publishes shared buffer and material data produced after BeginFrame().
    RADIENT_STATUS Prepare(IRenderDevice*         pDevice,
                           IDeviceContext*        pContext,
                           GLTF::ResourceManager* pResourceManager = nullptr);

    RADIENT_STATUS BeginView(IRenderDevice*                            pDevice,
                             IDeviceContext*                           pContext,
                             const RadientLightLists&                  LightList,
                             GLTF::ResourceManager*                    pResourceManager,
                             const RadientTesseraGeometryFrameAttribs& FrameAttribs,
                             const RadientFrameRenderTargets&          Targets,
                             RadientTesseraFrameHistory&               FrameHistory);

    void EndView(RadientTesseraFrameHistory& FrameHistory);

    RadientPBRRenderer*     GetRenderer() const { return m_pRenderer.get(); }
    PBR_Renderer::PSO_FLAGS GetBaseRenderFlags() const { return m_BaseRenderFlags; }

    RadientTesseraMaterialCache* GetMaterialCache() const noexcept
    {
        return m_pMaterialCache.get();
    }

    RadientTesseraBufferSuballocator& GetJointBuffer() noexcept
    {
        return m_JointBuffer;
    }

    Uint32 GetMaxActiveMorphTargetCount() const noexcept
    {
        return m_MaxActiveMorphTargetCount;
    }

private:
    RADIENT_STATUS CreateRenderer(IRenderDevice* pDevice, IDeviceContext* pContext);

    void PrepareDefaultMaterialTextureBindings();
    void CreateMaterialCache(IRenderDevice* pDevice);

    RADIENT_STATUS PrepareMaterialSRBs(IRenderDevice*  pDevice,
                                       IDeviceContext* pContext,
                                       Uint32          TextureVersion);

private:
    RadientTesseraBufferSuballocator m_JointBuffer;

    std::unique_ptr<RadientPBRRenderer>          m_pRenderer;
    std::unique_ptr<RadientTesseraMaterialCache> m_pMaterialCache;

    RadientMaterialDefaultTextures        m_DefaultMaterialTextures;
    RadientMaterialDefaultTextureBindings m_DefaultMaterialTextureBindings;
    Uint32                                m_MaterialTextureSlotCount  = 8;
    Uint32                                m_MultiDrawBatchSize        = 16;
    Uint32                                m_MaxActiveMorphTargetCount = 4;
    const Uint32                          m_OITLayerCount;
    bool                                  m_DefaultMaterialTextureBindingsReady = false;

    PBR_Renderer::PSO_FLAGS m_BaseRenderFlags = PBR_Renderer::PSO_FLAG_NONE;
};

constexpr PBR_Renderer::PSO_FLAGS RadientTesseraGeometryRenderer::GetOutputFlag(RadientFrameRenderTargets::GBufferTarget Target) noexcept
{
    using Targets = RadientFrameRenderTargets;
    static_assert((Targets::GBUFFER_TARGET_SCENE_COLOR == 0 &&
                   Targets::GBUFFER_TARGET_MOTION_VECTOR == 1 &&
                   Targets::GBUFFER_TARGET_NORMAL == 2 &&
                   Targets::GBUFFER_TARGET_BASE_COLOR == 3 &&
                   Targets::GBUFFER_TARGET_MATERIAL == 4 &&
                   Targets::GBUFFER_TARGET_IBL == 5 &&
                   Targets::GBUFFER_TARGET_COUNT == 6),
                  "Update the Tessera G-buffer output mapping");

    constexpr Uint64 FirstBit = PBR_Renderer::PSO_FLAG_FIRST_USER_DEFINED;
    static_assert(FirstBit > PBR_Renderer::PSO_FLAG_ALL && (FirstBit & (FirstBit - 1)) == 0,
                  "The first output flag must be a single bit above the built-in PBR flags");
    static_assert(static_cast<PBR_Renderer::PSO_FLAGS>(FirstBit << (Targets::GBUFFER_TARGET_COUNT - 1)) != 0,
                  "The G-buffer outputs must fit in the user-defined PBR flags");
    return static_cast<PBR_Renderer::PSO_FLAGS>(FirstBit << Target);
}

inline constexpr PBR_Renderer::PSO_FLAGS RadientTesseraGeometryRenderer::AllOutputFlags =
    GetOutputFlag(RadientFrameRenderTargets::GBUFFER_TARGET_SCENE_COLOR) |
    GetOutputFlag(RadientFrameRenderTargets::GBUFFER_TARGET_MOTION_VECTOR) |
    GetOutputFlag(RadientFrameRenderTargets::GBUFFER_TARGET_NORMAL) |
    GetOutputFlag(RadientFrameRenderTargets::GBUFFER_TARGET_BASE_COLOR) |
    GetOutputFlag(RadientFrameRenderTargets::GBUFFER_TARGET_MATERIAL) |
    GetOutputFlag(RadientFrameRenderTargets::GBUFFER_TARGET_IBL);

inline constexpr PBR_Renderer::PSO_FLAGS RadientTesseraGeometryRenderer::OITOutputFlags = []() {
    PBR_Renderer::PSO_FLAGS Flags = PBR_Renderer::PSO_FLAG_NONE;
    for (RadientFrameRenderTargets::GBufferTarget Target : OITBlendTargets)
    {
        Flags = Flags | GetOutputFlag(Target);
    }
    return Flags;
}();

} // namespace Diligent
