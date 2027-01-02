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

#include "RadientRenderTarget.h"
#include "RadientView.h"
#include "ObjectBase.hpp"
#include "RefCntAutoPtr.hpp"
#include "UniqueIdentifier.hpp"

#include "Utilities/RadientAbseilFlatHashSet.hpp"

#include <memory>
#include <string>
#include <vector>

namespace Diligent
{

struct IDeviceContext;
struct RadientTextureSamplingInfo;

class PBR_Renderer;
class RadientIBLResources;

class RadientViewImpl final : public ObjectBase<IRadientView>
{
public:
    using TBase = ObjectBase<IRadientView>;

    RadientViewImpl(IReferenceCounters*    pRefCounters,
                    const RadientViewDesc& Desc,
                    UniqueIdentifier       RendererID);
    ~RadientViewImpl();

    IMPLEMENT_QUERY_INTERFACE_IN_PLACE(IID_RadientView, TBase)

    static RefCntAutoPtr<IRadientView> Create(const RadientViewDesc& Desc, UniqueIdentifier RendererID);

    UniqueIdentifier GetRendererID() const noexcept { return m_RendererID; }

    virtual const RadientViewDesc& DILIGENT_CALL_TYPE GetDesc() const override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetScene(IRadientScene* pScene) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetCamera(RadientEntityID Camera) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetRenderTarget(IRadientRenderTarget* pRenderTarget) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetClearColor(const RadientFloat4& ClearColor) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetDebugVisualization(RADIENT_DEBUG_VISUALIZATION DebugVisualization) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetIBLEnabled(Bool Enabled) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetEnvironment(const RadientEnvironmentDesc& Environment) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetSkybox(const RadientSkyboxDesc& Skybox) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetToneMapping(const RadientToneMappingDesc& ToneMapping) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetBloom(const RadientBloomDesc& Bloom) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetTemporalAntiAliasing(const RadientTemporalAntiAliasingDesc& TemporalAntiAliasing) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetSSAO(const RadientSSAODesc& SSAO) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetSSR(const RadientSSRDesc& SSR) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetDepthOfField(const RadientDepthOfFieldDesc& DepthOfField) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetTransmission(const RadientTransmissionDesc& Transmission) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetGrid(const RadientGridDesc& Grid) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetSelectionOutline(const RadientSelectionOutlineDesc& Outline) override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE SetSelectedEntities(const RadientEntityID* pEntities, Uint32 EntityCount) override final;

    virtual Uint32 DILIGENT_CALL_TYPE GetSelectedEntityCount() const override final;

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE GetSelectedEntities(Uint32           Capacity,
                                                                  RadientEntityID* pEntities,
                                                                  Uint32&          NumEntitiesWritten) const override final;

    using SelectedEntitySet = absl::flat_hash_set<RadientEntityID>;
    struct ResolvedSelection
    {
        // Borrowed until the next rebuild, selection change, or scene change.
        const SelectedEntitySet* pEntities = nullptr;

        // True if this call rebuilt the resolved selection, even if the result was empty.
        // False on a cache hit or when resolution was skipped.
        bool Rebuilt = false;
    };

    ResolvedSelection ResolveSelection()
    {
        if (m_SelectedEntities.empty() || !IsSelectionOutlineActive())
            return {};

        return ResolveActiveSelection();
    }

    // Lazily creates the view-owned IBL cubemaps and refreshes their contents
    // when the environment changes.
    RADIENT_STATUS Prepare(PBR_Renderer&   Renderer,
                           IDeviceContext* pContext);

    RadientIBLResources* GetIBLResources() const noexcept { return m_pIBLResources.get(); }
    ITextureView*        GetIrradianceCubeSRV() const noexcept;
    ITextureView*        GetPrefilteredEnvMapSRV() const noexcept;
    ITextureView*        GetPrefilteredSheenEnvMapSRV() const noexcept;

private:
    struct SelectionCache;

    bool IsSelectionOutlineActive() const noexcept
    {
        const RadientSelectionOutlineDesc& Outline = m_Desc.SelectionOutline;
        return Outline.Enabled && Outline.Width != 0 &&
            (Outline.VisibleColor.w != 0 || Outline.OccludedColor.w != 0);
    }

    ResolvedSelection ResolveActiveSelection();

    RADIENT_STATUS CreateIBLResources(PBR_Renderer&   Renderer,
                                      IDeviceContext* pContext);

    void PrecomputeIBLCubemaps(PBR_Renderer&                     Renderer,
                               IDeviceContext*                   pContext,
                               ITextureView*                     pEnvironmentMapSRV,
                               const RadientTextureSamplingInfo& SamplingInfo);

    void CopyEnvironment(const RadientEnvironmentDesc& Environment);
    void CopySkybox(const RadientSkyboxDesc& Skybox);

private:
    // Preserve creator identity without retaining the renderer or depending on
    // its address, which may be reused while this view is still alive.
    const UniqueIdentifier m_RendererID;

    std::string m_Name;

    RadientViewDesc m_Desc;

    RefCntAutoPtr<IRadientScene>        m_pScene;
    RefCntAutoPtr<IRadientRenderTarget> m_pRenderTarget;
    RefCntAutoPtr<IRadientTextureAsset> m_pEnvironmentMap;
    RefCntAutoPtr<IRadientTextureAsset> m_pSkyboxTexture;

    std::unique_ptr<RadientIBLResources> m_pIBLResources;

    RefCntWeakPtr<IRadientTextureAsset> m_WeakPreparedEnvironmentMap;
    Bool                                m_PreparedEnvironmentMapRow0IsNegativeY = False;

    std::vector<RadientEntityID>    m_SelectedEntities;
    std::unique_ptr<SelectionCache> m_pSelectionCache;
};

} // namespace Diligent
