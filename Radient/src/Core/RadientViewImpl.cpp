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

#include "Core/RadientViewImpl.hpp"
#include "Assets/RadientAssetManagerImpl.hpp"
#include "Assets/RadientTextureAssetManager.hpp"
#include "Math/RadientMath.hpp"
#include "Render/RadientFrameSRBCache.hpp"
#include "Scene/RadientSceneImpl.hpp"
#include "Scene/RadientSceneState.hpp"

#include "PBR_Renderer.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace Diligent
{

namespace
{

constexpr float  IBLClearColor[]         = {0.5f, 0.5f, 0.5f, 0.5f};
constexpr Uint32 MaxSSRDepthHierarchyMip = 6;

bool IsValidDebugVisualization(RADIENT_DEBUG_VISUALIZATION DebugVisualization)
{
    return DebugVisualization < RADIENT_DEBUG_VISUALIZATION_COUNT;
}

bool IsValidClearColor(const RadientFloat4& ClearColor)
{
    return RadientMath::IsFinite(ClearColor);
}

bool IsValidEnvironment(const RadientEnvironmentDesc& Environment)
{
    return (Environment.pEnvironmentMap == nullptr ||
            Environment.pEnvironmentMap->GetType() == RADIENT_ASSET_TYPE_TEXTURE) &&
        RadientMath::IsFiniteNonNegative(Environment.Color) &&
        RadientMath::IsFiniteNonNegative(Environment.Intensity) &&
        RadientMath::IsFinite(Environment.Exposure) &&
        RadientMath::IsFinite(Environment.Yaw);
}

bool IsValidToneMapping(const RadientToneMappingDesc& ToneMapping)
{
    return ToneMapping.Mode < RADIENT_TONE_MAPPING_MODE_COUNT &&
        RadientMath::IsFinitePositive(ToneMapping.AverageLogLum) &&
        RadientMath::IsFinitePositive(ToneMapping.MiddleGray) &&
        RadientMath::IsFinitePositive(ToneMapping.WhitePoint) &&
        RadientMath::IsFiniteNonNegative(ToneMapping.LuminanceSaturation) &&
        RadientMath::IsFiniteNonNegative(ToneMapping.AgX.Saturation) &&
        RadientMath::IsFiniteNonNegative(ToneMapping.AgX.Slope) &&
        RadientMath::IsFiniteNonNegative(ToneMapping.AgX.Power) &&
        RadientMath::IsFinite(ToneMapping.AgX.Offset);
}

bool IsValidBloom(const RadientBloomDesc& Bloom)
{
    return RadientMath::IsFiniteNonNegative(Bloom.Intensity) &&
        RadientMath::IsFiniteNonNegative(Bloom.Threshold) &&
        RadientMath::IsFiniteNonNegative(Bloom.SoftThreshold) &&
        Bloom.SoftThreshold <= 1.f &&
        RadientMath::IsFiniteNonNegative(Bloom.Radius) &&
        Bloom.Radius <= 1.f;
}

bool IsValidTemporalAntiAliasing(const RadientTemporalAntiAliasingDesc& TemporalAntiAliasing)
{
    return RadientMath::IsFiniteNonNegative(TemporalAntiAliasing.TemporalStabilityFactor) &&
        TemporalAntiAliasing.TemporalStabilityFactor <= 1.f &&
        TemporalAntiAliasing.HistoryFilter < RADIENT_TAA_HISTORY_FILTER_COUNT &&
        TemporalAntiAliasing.ClippingNeighborhood < RADIENT_TAA_CLIPPING_NEIGHBORHOOD_COUNT;
}

bool IsValidSSAO(const RadientSSAODesc& SSAO)
{
    return SSAO.Algorithm < RADIENT_SSAO_ALGORITHM_COUNT &&
        RadientMath::IsFiniteNonNegative(SSAO.EffectRadius) &&
        RadientMath::IsFiniteNonNegative(SSAO.EffectFalloffRange) &&
        SSAO.EffectFalloffRange <= 1.f &&
        RadientMath::IsFinitePositive(SSAO.RadiusMultiplier) &&
        RadientMath::IsFiniteNonNegative(SSAO.DepthMIPSamplingOffset) &&
        RadientMath::IsFiniteNonNegative(SSAO.TemporalStabilityFactor) &&
        SSAO.TemporalStabilityFactor <= 1.f &&
        RadientMath::IsFiniteNonNegative(SSAO.SpatialReconstructionRadius) &&
        RadientMath::IsFiniteNonNegative(SSAO.BitmaskThickness) &&
        SSAO.SliceCount >= 2 &&
        SSAO.SliceCount <= 4 &&
        SSAO.SamplesPerSlice >= 2 &&
        SSAO.SamplesPerSlice <= 4;
}

bool IsValidSSR(const RadientSSRDesc& SSR)
{
    return RadientMath::IsFiniteNonNegative(SSR.DepthBufferThickness) &&
        SSR.DepthBufferThickness <= 1.f &&
        RadientMath::IsFiniteNonNegative(SSR.RoughnessThreshold) &&
        SSR.RoughnessThreshold <= 1.f &&
        SSR.MostDetailedMip <= MaxSSRDepthHierarchyMip &&
        SSR.MaxTraversalIntersections > 0 &&
        RadientMath::IsFiniteNonNegative(SSR.GGXImportanceSampleBias) &&
        SSR.GGXImportanceSampleBias <= 1.f &&
        RadientMath::IsFiniteNonNegative(SSR.SpatialReconstructionRadius) &&
        RadientMath::IsFiniteNonNegative(SSR.TemporalRadianceStabilityFactor) &&
        SSR.TemporalRadianceStabilityFactor <= 1.f &&
        RadientMath::IsFiniteNonNegative(SSR.TemporalVarianceStabilityFactor) &&
        SSR.TemporalVarianceStabilityFactor <= 1.f &&
        RadientMath::IsFiniteNonNegative(SSR.BilateralCleanupSpatialSigmaFactor);
}

bool IsValidDepthOfField(const RadientDepthOfFieldDesc& DepthOfField)
{
    return RadientMath::IsFinitePositive(DepthOfField.MaxCircleOfConfusion) &&
        RadientMath::IsFiniteNonNegative(DepthOfField.TemporalStabilityFactor) &&
        DepthOfField.TemporalStabilityFactor <= 1.f &&
        DepthOfField.BokehKernelRingCount >= 2 &&
        DepthOfField.BokehKernelRingCount <= 5 &&
        DepthOfField.BokehKernelRingDensity >= 2 &&
        DepthOfField.BokehKernelRingDensity <= 7;
}

bool IsValidTransmission(const RadientTransmissionDesc& Transmission)
{
    return Transmission.Filter < RADIENT_TRANSMISSION_FILTER_COUNT;
}

bool IsValidGrid(const RadientGridDesc& Grid)
{
    // Even disabled settings must compare equal when resubmitted to SetGrid().
    if (!Grid.Enabled)
    {
        return RadientMath::IsFinite(Grid.MajorLineColor) &&
            RadientMath::IsFinite(Grid.MinorLineColor) &&
            RadientMath::IsFinite(Grid.LineWidth);
    }
    else
    {
        return (Grid.Flags & ~RADIENT_GRID_FLAGS_ALL) == RADIENT_GRID_FLAG_NONE &&
            RadientMath::IsFiniteNonNegative(Grid.MajorLineColor) &&
            RadientMath::IsFiniteNonNegative(Grid.MinorLineColor) &&
            RadientMath::IsFinitePositive(Grid.LineWidth);
    }
}

bool IsValidSelectionOutline(const RadientSelectionOutlineDesc& Outline)
{
    return RadientMath::IsFiniteNonNegative(Outline.Width) &&
        RadientMath::IsFiniteNonNegative(Outline.VisibleColor) &&
        Outline.VisibleColor.w <= 1.f &&
        RadientMath::IsFiniteNonNegative(Outline.OccludedColor) &&
        Outline.OccludedColor.w <= 1.f;
}

} // namespace

struct RadientViewImpl::SelectionCache
{
    SelectedEntitySet              Entities;
    std::optional<RadientRevision> HierarchyRevision;
};

RadientViewImpl::RadientViewImpl(IReferenceCounters*    pRefCounters,
                                 const RadientViewDesc& Desc,
                                 UniqueIdentifier       RendererID) :
    TBase{pRefCounters},
    m_RendererID{RendererID},
    m_Name{Desc.Name != nullptr ? Desc.Name : ""},
    m_Desc{Desc},
    m_pScene{Desc.pScene},
    m_pRenderTarget{Desc.pRenderTarget}
{
    VERIFY_EXPR(m_RendererID != 0);
    m_Desc.Name = m_Name.c_str();
    CopyEnvironment(Desc.Environment);
    CopySkybox(Desc.Skybox);
}

RadientViewImpl::~RadientViewImpl()
{
}

RefCntAutoPtr<IRadientView> RadientViewImpl::Create(const RadientViewDesc& Desc, UniqueIdentifier RendererID)
{
    if (!IsValidClearColor(Desc.ClearColor) ||
        !IsValidDebugVisualization(Desc.DebugVisualization) ||
        !IsValidEnvironment(Desc.Environment) ||
        !IsValidToneMapping(Desc.ToneMapping) ||
        !IsValidBloom(Desc.Bloom) ||
        !IsValidTemporalAntiAliasing(Desc.TemporalAntiAliasing) ||
        !IsValidSSAO(Desc.SSAO) ||
        !IsValidSSR(Desc.SSR) ||
        !IsValidDepthOfField(Desc.DepthOfField) ||
        !IsValidTransmission(Desc.Transmission) ||
        !IsValidGrid(Desc.Grid) ||
        !IsValidSelectionOutline(Desc.SelectionOutline))
        return {};

    return RefCntAutoPtr<RadientViewImpl>{MakeNewRCObj<RadientViewImpl>()(Desc, RendererID)};
}

const RadientViewDesc& RadientViewImpl::GetDesc() const
{
    return m_Desc;
}

RADIENT_STATUS RadientViewImpl::SetScene(IRadientScene* pScene)
{
    if (m_pScene == pScene)
        return RADIENT_STATUS_NO_CHANGE;

    m_pScene           = pScene;
    m_Desc.pScene      = m_pScene;
    m_SelectedEntities = std::vector<RadientEntityID>{};
    m_pSelectionCache.reset();
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetCamera(RadientEntityID Camera)
{
    if (m_Desc.Camera == Camera)
        return RADIENT_STATUS_NO_CHANGE;

    m_Desc.Camera = Camera;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetRenderTarget(IRadientRenderTarget* pRenderTarget)
{
    if (m_pRenderTarget == pRenderTarget)
        return RADIENT_STATUS_NO_CHANGE;

    m_pRenderTarget      = pRenderTarget;
    m_Desc.pRenderTarget = m_pRenderTarget;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetClearColor(const RadientFloat4& ClearColor)
{
    if (!IsValidClearColor(ClearColor))
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (m_Desc.ClearColor == ClearColor)
        return RADIENT_STATUS_NO_CHANGE;

    m_Desc.ClearColor = ClearColor;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetDebugVisualization(RADIENT_DEBUG_VISUALIZATION DebugVisualization)
{
    if (!IsValidDebugVisualization(DebugVisualization))
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (m_Desc.DebugVisualization == DebugVisualization)
        return RADIENT_STATUS_NO_CHANGE;

    m_Desc.DebugVisualization = DebugVisualization;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetIBLEnabled(Bool Enabled)
{
    if (m_Desc.EnableIBL == Enabled)
        return RADIENT_STATUS_NO_CHANGE;

    m_Desc.EnableIBL = Enabled;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetEnvironment(const RadientEnvironmentDesc& Environment)
{
    if (!IsValidEnvironment(Environment))
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (m_Desc.Environment == Environment)
        return RADIENT_STATUS_NO_CHANGE;

    CopyEnvironment(Environment);
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetSkybox(const RadientSkyboxDesc& Skybox)
{
    RadientSkyboxDesc NewSkybox = Skybox;
    NewSkybox.pTexture          = Skybox.pTexture;

    if (m_Desc.Skybox == NewSkybox)
        return RADIENT_STATUS_NO_CHANGE;

    m_pSkyboxTexture   = Skybox.pTexture;
    NewSkybox.pTexture = m_pSkyboxTexture;
    m_Desc.Skybox      = NewSkybox;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetToneMapping(const RadientToneMappingDesc& ToneMapping)
{
    if (!IsValidToneMapping(ToneMapping))
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (m_Desc.ToneMapping == ToneMapping)
        return RADIENT_STATUS_NO_CHANGE;

    m_Desc.ToneMapping = ToneMapping;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetBloom(const RadientBloomDesc& Bloom)
{
    if (!IsValidBloom(Bloom))
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (m_Desc.Bloom == Bloom)
        return RADIENT_STATUS_NO_CHANGE;

    m_Desc.Bloom = Bloom;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetTemporalAntiAliasing(const RadientTemporalAntiAliasingDesc& TemporalAntiAliasing)
{
    if (!IsValidTemporalAntiAliasing(TemporalAntiAliasing))
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (m_Desc.TemporalAntiAliasing == TemporalAntiAliasing)
        return RADIENT_STATUS_NO_CHANGE;

    m_Desc.TemporalAntiAliasing = TemporalAntiAliasing;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetSSAO(const RadientSSAODesc& SSAO)
{
    if (!IsValidSSAO(SSAO))
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (m_Desc.SSAO == SSAO)
        return RADIENT_STATUS_NO_CHANGE;

    m_Desc.SSAO = SSAO;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetSSR(const RadientSSRDesc& SSR)
{
    if (!IsValidSSR(SSR))
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (m_Desc.SSR == SSR)
        return RADIENT_STATUS_NO_CHANGE;

    m_Desc.SSR = SSR;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetDepthOfField(const RadientDepthOfFieldDesc& DepthOfField)
{
    if (!IsValidDepthOfField(DepthOfField))
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (m_Desc.DepthOfField == DepthOfField)
        return RADIENT_STATUS_NO_CHANGE;

    m_Desc.DepthOfField = DepthOfField;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetTransmission(const RadientTransmissionDesc& Transmission)
{
    if (!IsValidTransmission(Transmission))
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (m_Desc.Transmission == Transmission)
        return RADIENT_STATUS_NO_CHANGE;

    m_Desc.Transmission = Transmission;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetGrid(const RadientGridDesc& Grid)
{
    if (!IsValidGrid(Grid))
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (m_Desc.Grid == Grid)
        return RADIENT_STATUS_NO_CHANGE;

    m_Desc.Grid = Grid;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetSelectionOutline(const RadientSelectionOutlineDesc& Outline)
{
    if (!IsValidSelectionOutline(Outline))
        return RADIENT_STATUS_INVALID_ARGUMENT;

    if (m_Desc.SelectionOutline == Outline)
        return RADIENT_STATUS_NO_CHANGE;

    m_Desc.SelectionOutline = Outline;
    // A pending selection rebuild cannot reuse this storage while the outline is inactive.
    if (m_pSelectionCache != nullptr && !m_pSelectionCache->HierarchyRevision && !IsSelectionOutlineActive())
        m_pSelectionCache.reset();
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::SetSelectedEntities(const RadientEntityID* pEntities, Uint32 EntityCount)
{
    std::vector<RadientEntityID> Entities;
    if (EntityCount != 0)
    {
        if (pEntities == nullptr || m_pScene == nullptr)
            return RADIENT_STATUS_INVALID_ARGUMENT;

        Entities.assign(pEntities, pEntities + EntityCount);
        std::sort(Entities.begin(), Entities.end());
        Entities.erase(std::unique(Entities.begin(), Entities.end()), Entities.end());

        for (RadientEntityID Entity : Entities)
        {
            if (m_pScene->IsEntityAlive(Entity) != RADIENT_STATUS_OK)
                return RADIENT_STATUS_INVALID_ARGUMENT;
        }
    }

    if (m_SelectedEntities == Entities)
        return RADIENT_STATUS_NO_CHANGE;

    m_SelectedEntities = std::move(Entities);
    if (m_SelectedEntities.empty() || !IsSelectionOutlineActive())
        m_pSelectionCache.reset();
    else if (m_pSelectionCache != nullptr)
        m_pSelectionCache->HierarchyRevision.reset();
    return RADIENT_STATUS_OK;
}

Uint32 RadientViewImpl::GetSelectedEntityCount() const
{
    return static_cast<Uint32>(m_SelectedEntities.size());
}

RADIENT_STATUS RadientViewImpl::GetSelectedEntities(Uint32 Capacity, RadientEntityID* pEntities, Uint32& NumEntitiesWritten) const
{
    NumEntitiesWritten = 0;
    if (pEntities == nullptr && Capacity != 0)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    NumEntitiesWritten = std::min(Capacity, GetSelectedEntityCount());
    if (NumEntitiesWritten != 0)
        std::copy_n(m_SelectedEntities.begin(), NumEntitiesWritten, pEntities);

    return RADIENT_STATUS_OK;
}

RadientViewImpl::ResolvedSelection RadientViewImpl::ResolveActiveSelection()
{
    const RadientSceneImpl* pScene = m_pScene.RawPtr<const RadientSceneImpl>();
    VERIFY_EXPR(pScene != nullptr);
    const RadientSceneState& State             = pScene->GetState();
    const RadientRevision    HierarchyRevision = State.GetSceneRevisions().Hierarchy;
    if (m_pSelectionCache != nullptr && m_pSelectionCache->HierarchyRevision == HierarchyRevision)
        return {&m_pSelectionCache->Entities, false};

    if (m_pSelectionCache == nullptr)
        m_pSelectionCache = std::make_unique<SelectionCache>();

    m_pSelectionCache->HierarchyRevision.reset();
    SelectedEntitySet& Entities = m_pSelectionCache->Entities;
    // Erase the entries without giving up capacity on ordinary rebuilds.
    Entities.erase(Entities.begin(), Entities.end());

    bool HasMissingRoots = false;
    State.VisitEntitySubtrees(
        m_SelectedEntities,
        [&Entities](RadientEntityID Entity) { return Entities.insert(Entity).second; },
        [&HasMissingRoots](size_t) { HasMissingRoots = true; });

    if (Entities.empty())
    {
        m_SelectedEntities = std::vector<RadientEntityID>{};
        m_pSelectionCache.reset();
        return {nullptr, true};
    }

    constexpr size_t MinCapacityToCompact = 1024;
    constexpr size_t CapacityToSizeRatio  = 8;

    if (HasMissingRoots)
    {
        // Every live root is in the resolved set, including roots visited through a selected ancestor.
        const std::vector<RadientEntityID>::iterator LiveRootsEnd =
            std::remove_if(m_SelectedEntities.begin(), m_SelectedEntities.end(),
                           [&Entities](RadientEntityID Root) { return !Entities.contains(Root); });
        m_SelectedEntities.erase(LiveRootsEnd, m_SelectedEntities.end());

        const size_t RootCapacity = m_SelectedEntities.capacity();
        if (RootCapacity >= MinCapacityToCompact && m_SelectedEntities.size() <= RootCapacity / CapacityToSizeRatio)
            m_SelectedEntities = std::vector<RadientEntityID>{m_SelectedEntities.begin(), m_SelectedEntities.end()};
    }

    // Keep room for ordinary edits and release peak storage after a large shrink.
    const size_t Capacity = Entities.capacity();
    if (Capacity >= MinCapacityToCompact && Entities.size() <= (Capacity - 1) / CapacityToSizeRatio)
        Entities.rehash(0);

    m_pSelectionCache->HierarchyRevision = HierarchyRevision;
    return {&Entities, true};
}

RADIENT_STATUS RadientViewImpl::Prepare(PBR_Renderer&   Renderer,
                                        IDeviceContext* pContext)
{
    if (pContext == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    bool ResourcesCreated = false;
    if (m_pIBLResources == nullptr)
    {
        const RADIENT_STATUS Status = CreateIBLResources(Renderer, pContext);
        if (RADIENT_FAILED(Status))
            return Status;

        ResourcesCreated = true;
    }

    IRadientTextureAsset*      pEnvironmentMap      = m_Desc.Environment.pEnvironmentMap;
    ITextureView*              pDirtyEnvironmentSRV = nullptr;
    RadientTextureSamplingInfo EnvironmentSamplingInfo;

    RefCntAutoPtr<IRadientTextureAsset> pPreparedEnvironmentMap = m_WeakPreparedEnvironmentMap.Lock();
    if (pEnvironmentMap != nullptr &&
        (ResourcesCreated ||
         pPreparedEnvironmentMap != pEnvironmentMap ||
         m_PreparedEnvironmentMapRow0IsNegativeY != m_Desc.Environment.SphereMapRow0IsNegativeY))
    {
        pDirtyEnvironmentSRV = RadientAssetManagerImpl::GetTextureSRV(pEnvironmentMap);
        if (!RadientTextureAssetManager::GetTextureSamplingInfo(pEnvironmentMap, EnvironmentSamplingInfo))
            pDirtyEnvironmentSRV = nullptr;
    }

    // Keep the current IBL unchanged while a replacement environment is unavailable.
    if (pDirtyEnvironmentSRV != nullptr)
    {
        PrecomputeIBLCubemaps(Renderer, pContext, pDirtyEnvironmentSRV, EnvironmentSamplingInfo);
        m_WeakPreparedEnvironmentMap            = pEnvironmentMap;
        m_PreparedEnvironmentMapRow0IsNegativeY = m_Desc.Environment.SphereMapRow0IsNegativeY;
    }
    else if (ResourcesCreated)
    {
        // PrecomputeIBLCubemaps() transitions its outputs after rendering. If
        // the environment is not ready yet, publish the cleared fallback maps
        // in a shader-readable state instead.
        StateTransitionDesc Barriers[] = {
            {GetIrradianceCubeSRV()->GetTexture(), RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_SHADER_RESOURCE, STATE_TRANSITION_FLAG_UPDATE_STATE},
            {GetPrefilteredEnvMapSRV()->GetTexture(), RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_SHADER_RESOURCE, STATE_TRANSITION_FLAG_UPDATE_STATE},
        };
        pContext->TransitionResourceStates(_countof(Barriers), Barriers);

        if (ITextureView* pPrefilteredSheenEnvMapSRV = GetPrefilteredSheenEnvMapSRV())
        {
            StateTransitionDesc Barrier{pPrefilteredSheenEnvMapSRV->GetTexture(), RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_SHADER_RESOURCE, STATE_TRANSITION_FLAG_UPDATE_STATE};
            pContext->TransitionResourceState(Barrier);
        }
    }

    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientViewImpl::CreateIBLResources(PBR_Renderer&   Renderer,
                                                   IDeviceContext* pContext)
{
    RefCntAutoPtr<ITexture> pIrradianceCube =
        Renderer.CreateIrradianceCube(pContext,
                                      "Radient irradiance cube map",
                                      PBR_Renderer::IrradianceCubeFmt,
                                      PBR_Renderer::IrradianceCubeDim,
                                      IBLClearColor);
    RefCntAutoPtr<ITextureView> pIrradianceCubeSRV;
    if (pIrradianceCube != nullptr)
        pIrradianceCubeSRV = pIrradianceCube->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);

    RefCntAutoPtr<ITexture> pPrefilteredEnvMap =
        Renderer.CreatePrefilteredEnvMap(pContext,
                                         "Radient prefiltered environment map",
                                         PBR_Renderer::PrefilteredEnvMapFmt,
                                         PBR_Renderer::PrefilteredEnvMapDim,
                                         IBLClearColor);
    RefCntAutoPtr<ITextureView> pPrefilteredEnvMapSRV;
    if (pPrefilteredEnvMap != nullptr)
        pPrefilteredEnvMapSRV = pPrefilteredEnvMap->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);

    RefCntAutoPtr<ITextureView> pPrefilteredSheenEnvMapSRV;
    if (Renderer.GetSettings().EnableSheen)
    {
        RefCntAutoPtr<ITexture> pPrefilteredSheenEnvMap =
            Renderer.CreatePrefilteredEnvMap(pContext,
                                             "Radient prefiltered sheen environment map",
                                             PBR_Renderer::PrefilteredEnvMapFmt,
                                             PBR_Renderer::PrefilteredEnvMapDim,
                                             IBLClearColor);
        if (pPrefilteredSheenEnvMap != nullptr)
            pPrefilteredSheenEnvMapSRV = pPrefilteredSheenEnvMap->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    }

    if (pIrradianceCubeSRV == nullptr ||
        pPrefilteredEnvMapSRV == nullptr ||
        (Renderer.GetSettings().EnableSheen && pPrefilteredSheenEnvMapSRV == nullptr))
    {
        UNEXPECTED("Failed to create Radient view IBL resources");
        return RADIENT_STATUS_FAILED;
    }

    m_pIBLResources = std::make_unique<RadientIBLResources>(pIrradianceCubeSRV,
                                                            pPrefilteredEnvMapSRV,
                                                            pPrefilteredSheenEnvMapSRV);
    return RADIENT_STATUS_OK;
}

void RadientViewImpl::PrecomputeIBLCubemaps(PBR_Renderer&                     Renderer,
                                            IDeviceContext*                   pContext,
                                            ITextureView*                     pEnvironmentMapSRV,
                                            const RadientTextureSamplingInfo& SamplingInfo)
{
    PBR_Renderer::PrecomputeCubemapsAttribs Attribs;
    Attribs.pEnvironmentMapSRV        = pEnvironmentMapSRV;
    Attribs.EnvironmentMapUVScaleBias = SamplingInfo.UVScaleBias;
    Attribs.EnvironmentMapSlice       = SamplingInfo.TextureSlice;
    Attribs.EnvironmentMapWidth       = SamplingInfo.Width;
    Attribs.EnvironmentMapHeight      = SamplingInfo.Height;
    Attribs.EnvironmentMapMipLevels   = SamplingInfo.MipLevels;
    Attribs.SphereMapRow0IsNegativeY  = m_Desc.Environment.SphereMapRow0IsNegativeY;
    Attribs.pIrradianceCube           = GetIrradianceCubeSRV() != nullptr ? GetIrradianceCubeSRV()->GetTexture() : nullptr;
    Attribs.pPrefilteredEnvMap        = GetPrefilteredEnvMapSRV() != nullptr ? GetPrefilteredEnvMapSRV()->GetTexture() : nullptr;
    Attribs.pPrefilteredSheenEnvMap   = GetPrefilteredSheenEnvMapSRV() != nullptr ? GetPrefilteredSheenEnvMapSRV()->GetTexture() : nullptr;
    Renderer.PrecomputeCubemaps(pContext, Attribs);
}

ITextureView* RadientViewImpl::GetIrradianceCubeSRV() const noexcept
{
    return m_pIBLResources != nullptr ? m_pIBLResources->GetIrradianceCubeSRV() : nullptr;
}

ITextureView* RadientViewImpl::GetPrefilteredEnvMapSRV() const noexcept
{
    return m_pIBLResources != nullptr ? m_pIBLResources->GetPrefilteredEnvMapSRV() : nullptr;
}

ITextureView* RadientViewImpl::GetPrefilteredSheenEnvMapSRV() const noexcept
{
    return m_pIBLResources != nullptr ? m_pIBLResources->GetPrefilteredSheenEnvMapSRV() : nullptr;
}

void RadientViewImpl::CopyEnvironment(const RadientEnvironmentDesc& Environment)
{
    m_pEnvironmentMap                  = Environment.pEnvironmentMap;
    m_Desc.Environment                 = Environment;
    m_Desc.Environment.pEnvironmentMap = m_pEnvironmentMap;
}

void RadientViewImpl::CopySkybox(const RadientSkyboxDesc& Skybox)
{
    m_pSkyboxTexture       = Skybox.pTexture;
    m_Desc.Skybox          = Skybox;
    m_Desc.Skybox.pTexture = m_pSkyboxTexture;
}

} // namespace Diligent
