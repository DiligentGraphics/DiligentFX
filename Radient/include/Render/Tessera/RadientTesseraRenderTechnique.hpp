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

#pragma once

#include "Render/Tessera/Passes/RadientTesseraGeometryPass.hpp"
#include "Render/Tessera/Passes/RadientTesseraOITAttenuationPass.hpp"
#include "Render/Tessera/Passes/RadientTesseraSkyboxPass.hpp"
#include "Render/Tessera/Passes/RadientTesseraTransmissionBackgroundPass.hpp"
#include "Render/RadientRenderTechnique.hpp"
#include "Render/Tessera/RadientTesseraDrawableCache.hpp"
#include "Render/Tessera/RadientTesseraGeometryRenderer.hpp"
#include "Render/Tessera/RadientTesseraPostFX.hpp"

#include "RefCntAutoPtr.hpp"
#include "ThreadPool.h"

#include <memory>
#include <vector>

namespace Diligent
{

class RadientAssetManagerImpl;
class RadientViewImpl;

/// Rasterization-based Radient render technique.
class RadientTesseraRenderTechnique final : public IRadientRenderTechnique
{
public:
    RadientTesseraRenderTechnique(IThreadPool*               pThreadPool,
                                  RadientAssetManagerImpl*   pAssetManager,
                                  const RadientRendererDesc& Desc);

    virtual RADIENT_STATUS BeginFrame(const RadientFrameContext& Context) override final;
    virtual RADIENT_STATUS SyncScene(const IRadientScene& Scene) override final;
    virtual RADIENT_STATUS PrepareFrame(const RadientRenderContext& Context) override final;
    virtual RADIENT_STATUS BeginView(const RadientRenderContext& Context) override final;
    virtual RADIENT_STATUS Render(const RadientRenderContext& Context) override final;
    virtual RADIENT_STATUS EndView(const RadientRenderContext& Context) override final;

private:
    struct SceneRenderState
    {
        SceneRenderState(IRadientScene*                    pScene,
                         bool                              EnableAsyncPipelineCompilation,
                         RadientTesseraBufferSuballocator& JointBuffer,
                         Uint32                            MaxActiveMorphTargetCount) :
            WeakScene{pScene},
            DrawableCache{JointBuffer, nullptr, MaxActiveMorphTargetCount},
            GeometryPass{EnableAsyncPipelineCompilation},
            OITLayersPass{EnableAsyncPipelineCompilation, PBR_Renderer::PSO_FLAG_NONE, PBR_Renderer::RenderPassType::OITLayers}
        {}

        RefCntWeakPtr<IRadientScene> WeakScene;

        // Drawable IDs and the geometry-pass batches indexed by them belong to
        // the same scene-specific identity domain.
        RadientTesseraDrawableCache DrawableCache;
        RadientTesseraGeometryPass  GeometryPass;
        RadientTesseraGeometryPass  OITLayersPass;
        bool                        UseOIT = false;

        // Deformation data is prepared lazily by the first view that uses this
        // scene during a renderer frame. Later views reuse the same snapshot.
        RadientFrameID DeformationPreparationFrameID = InvalidRadientFrameID;
        RADIENT_STATUS SkinningPreparationStatus     = RADIENT_STATUS_NO_CHANGE;
        RADIENT_STATUS MorphPreparationStatus        = RADIENT_STATUS_NO_CHANGE;
    };

    struct ViewRenderState
    {
        ViewRenderState(IRadientView* pView, RadientTesseraCompositionPass::PSOCache& CompositionPSOs) :
            WeakView{pView},
            PostFX{CompositionPSOs}
        {}

        RefCntWeakPtr<IRadientView> WeakView;
        RadientFrameRenderTargets   FrameTargets;
        RadientTesseraFrameHistory  FrameHistory;
        RadientTesseraPostFX        PostFX;
        bool                        CaptureTransmissionBackground = false;
    };

    SceneRenderState* FindSceneRenderState(const IRadientScene* pScene);
    SceneRenderState& GetOrCreateSceneRenderState(const IRadientScene& Scene);

    ViewRenderState* FindViewRenderState(IRadientView* pView);
    ViewRenderState& GetOrCreateViewRenderState(IRadientView* pView);

    RADIENT_STATUS RenderSkybox(IDeviceContext*                  pContext,
                                const RadientViewImpl&           View,
                                const RadientFrameRenderTargets& Targets);

    RADIENT_STATUS ValidateActiveViewContext(const RadientRenderContext& Context,
                                             const Char*                 Operation) const;

private:
    RefCntAutoPtr<IThreadPool>             m_pThreadPool;
    RefCntAutoPtr<RadientAssetManagerImpl> m_pAssetManager;

    RadientTesseraGeometryRenderer           m_GeometryRenderer;
    RadientTesseraSkyboxPass                 m_SkyboxPass;
    RadientTesseraOITAttenuationPass         m_OITAttenuationPass;
    RadientTesseraTransmissionBackgroundPass m_TransmissionBackgroundPass;
    RadientTesseraCompositionPass::PSOCache  m_CompositionPSOs;

    bool  m_EnableAsyncPipelineCompilation = true;
    float m_PostFXTransitionDuration       = 1.f;

    // Per-scene renderer state is retained without extending scene lifetime.
    // Expired entries are removed at the start of each frame.
    std::vector<std::unique_ptr<SceneRenderState>> m_SceneRenderStates;

    // Per-view render targets and PostFX state are retained weakly with the
    // view so independent views never share renderer-specific frame history.
    // Expired entries are removed at the start of each frame.
    std::vector<std::unique_ptr<ViewRenderState>> m_ViewRenderStates;

    RefCntAutoPtr<IShaderResourceBinding> m_pFrameSRB;
    RefCntAutoPtr<IShaderResourceBinding> m_pTransparentFrameSRB;
    ViewRenderState*                      m_pActiveViewState  = nullptr;
    SceneRenderState*                     m_pActiveSceneState = nullptr;
    bool                                  m_ViewActive        = false;
};

} // namespace Diligent
