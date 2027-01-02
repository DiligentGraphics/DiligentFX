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

#include "Render/Tessera/RadientTesseraDrawableCache.hpp"

#include "Assets/RadientAssetManagerImpl.hpp"
#include "Assets/RadientAssetStatus.hpp"
#include "Assets/RadientMaterialAssetManager.hpp"
#include "Scene/RadientSceneImpl.hpp"
#include "Utilities/RadientAbseilInlinedVector.hpp"

#include "Cast.hpp"
#include "DebugUtilities.hpp"
#include "HashUtils.hpp"

#include <algorithm>

namespace Diligent
{

size_t RadientTesseraDrawableCache::SkinDataKey::Hasher::operator()(const SkinDataKey& Key) const noexcept
{
    return ComputeHash(Key.pSkin, Key.pPose);
}

namespace
{

bool UsesTransmission(const RadientTesseraMaterialData& Material) noexcept
{
    return (Material.GetMaterialPSOFlags() & PBR_Renderer::PSO_FLAG_ENABLE_TRANSMISSION) != 0;
}

RadientDrawListType GetDrawListType(const RadientTesseraMaterialData& Material) noexcept
{
    switch (Material.GetSurfaceMode())
    {
        case RADIENT_MATERIAL_SURFACE_MODE_OPAQUE:
            return UsesTransmission(Material) ? RadientDrawListType::TransmissiveOpaque : RadientDrawListType::Opaque;
        case RADIENT_MATERIAL_SURFACE_MODE_MASKED:
            return UsesTransmission(Material) ? RadientDrawListType::TransmissiveMasked : RadientDrawListType::Masked;
        case RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT:
            return RadientDrawListType::Transparent;
        default:
            UNEXPECTED("Unexpected Radient material surface mode");
            return RadientDrawListType::Opaque;
    }
}

class RadientAssetDrawableMeshProvider final : public IRadientDrawableMeshProvider
{
public:
    RadientDrawableMeshResolveResult GetDrawableMesh(IRadientMeshAsset* pMeshAsset) override final
    {
        if (pMeshAsset == nullptr)
            return {};

        const RadientDrawableMeshResolveResult Result =
            RadientAssetManagerImpl::GetDrawableMesh(pMeshAsset, true);
        return {Result.Status == RADIENT_STATUS_OK ? Result.pMesh : nullptr, Result.Status};
    }
};

IRadientDrawableMeshProvider& GetDefaultDrawableMeshProvider()
{
    static RadientAssetDrawableMeshProvider Provider;
    return Provider;
}

using MaterialOverrides = absl::InlinedVector<IRadientMaterialAsset*, 8>;

MaterialOverrides BuildMaterialOverrides(const RadientMaterialBindingsComponent* pBindings, size_t FirstPrimitive, size_t PrimitiveCount)
{
    if (pBindings == nullptr || pBindings->BindingCount == 0)
        return {};

    MaterialOverrides Overrides(PrimitiveCount, nullptr);
    for (Uint32 Index = 0; Index < pBindings->BindingCount; ++Index)
    {
        const RadientMaterialBinding& Binding = pBindings->pBindings[Index];
        if (Binding.PrimitiveIndex >= FirstPrimitive && Binding.PrimitiveIndex < FirstPrimitive + PrimitiveCount)
        {
            Overrides[Binding.PrimitiveIndex - FirstPrimitive] = Binding.pMaterial;
        }
    }
    return Overrides;
}

// Only pending materials delay expansion. Empty handles and failed materials
// are skipped when the remaining primitives are added to their draw lists.
RADIENT_STATUS ResolvePrimitiveMaterials(const RadientDrawableMesh&                               Mesh,
                                         size_t                                                   FirstPrimitive,
                                         const RadientMaterialBindingsComponent*                  pBindings,
                                         const RadientTesseraMaterialResolveContext&              Context,
                                         std::vector<RadientTesseraMaterialDataMap::ValueHandle>& MaterialData)
{
    const MaterialOverrides Overrides = BuildMaterialOverrides(pBindings, FirstPrimitive, MaterialData.size());
    RADIENT_STATUS          Status    = RADIENT_STATUS_OK;
    for (size_t Index = 0; Index < MaterialData.size(); ++Index)
    {
        const RadientDrawableMeshPrimitive& Primitive = Mesh.Primitives[FirstPrimitive + Index];
        IRadientMaterialAsset* const        pOverride = Overrides.empty() ? nullptr : Overrides[Index];
        IRadientMaterialAsset* const        pMaterial = pOverride != nullptr ? pOverride : Primitive.pMaterialAsset;
        if (Primitive.ElementCount == 0 || pMaterial == nullptr)
        {
            continue;
        }

        // Mesh readiness covers the authored materials. An override can still
        // be waiting for its own textures when the geometry becomes available.
        RADIENT_STATUS MaterialStatus = pOverride != nullptr ?
            RadientMaterialAssetManager::GetGPUResourceStatus(pOverride) :
            RADIENT_STATUS_OK;
        if (MaterialStatus == RADIENT_STATUS_OK)
        {
            RadientTesseraMaterialResolveResult Result = Context.pMaterialCache->Resolve(Context.ThreadPool, pMaterial);
            MaterialStatus                             = Result.Data ? Result.Data->GetGPUResourceStatus() : Result.Status;
            MaterialData[Index]                        = std::move(Result.Data);
        }
        if (MaterialStatus == RADIENT_STATUS_PENDING)
        {
            Status = RADIENT_STATUS_PENDING;
        }
    }
    return Status;
}

} // namespace

RadientTesseraDrawableCache::RadientTesseraDrawableCache(
    RadientTesseraBufferSuballocator& JointBuffer,
    IRadientDrawableMeshProvider*     pMeshProvider,
    Uint32                            MaxActiveMorphTargetCount) :
    m_MeshProvider{pMeshProvider != nullptr ? *pMeshProvider : GetDefaultDrawableMeshProvider()},
    m_JointBuffer{JointBuffer},
    m_MaxActiveMorphTargetCount{MaxActiveMorphTargetCount}
{
}

RADIENT_STATUS RadientTesseraDrawableCache::SyncScene(
    const IRadientScene&                        Scene,
    const RadientTesseraMaterialResolveContext& MaterialResolveContext)
{
    m_LightChanges.clear();

    const RadientSceneRevisions& SceneRevisions = Scene.GetSceneRevisions();
    if (m_SceneRevisions == SceneRevisions && m_PendingRenderableEntities.empty())
        return RADIENT_STATUS_NO_CHANGE;

    const bool UpdateRenderables = (m_SceneRevisions.Drawables != SceneRevisions.Drawables);
    const bool UpdateLights      = (m_SceneRevisions.Lights != SceneRevisions.Lights);

    const RadientSceneImpl*                            pSceneImpl     = ClassPtrCast<const RadientSceneImpl>(&Scene);
    const RadientSceneState&                           State          = pSceneImpl->GetState();
    const RadientSceneState::RenderableChangeLogState& ChangeLogState = State.GetRenderableChangeLogState();

    // Scene state keeps renderable mesh/light changes as delta logs. Clearing a log
    // moves its base revision forward to the current scene revision. If this cache
    // is older than that base, the changes it needs have already been discarded and
    // an incremental sync would silently miss updates.
    if (UpdateRenderables && m_SceneRevisions.Drawables < ChangeLogState.MeshesBaseRevision)
    {
        LOG_ERROR_MESSAGE("Failed to sync Radient drawable cache: renderable mesh changes were cleared before the cache consumed them. "
                          "Cache drawable revision: ",
                          m_SceneRevisions.Drawables,
                          ", change log base revision: ",
                          ChangeLogState.MeshesBaseRevision,
                          ", scene drawable revision: ",
                          SceneRevisions.Drawables);
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    if (UpdateLights && m_SceneRevisions.Lights < ChangeLogState.LightsBaseRevision)
    {
        LOG_ERROR_MESSAGE("Failed to sync Radient drawable cache: renderable light changes were cleared before the cache consumed them. "
                          "Cache light revision: ",
                          m_SceneRevisions.Lights,
                          ", change log base revision: ",
                          ChangeLogState.LightsBaseRevision,
                          ", scene light revision: ",
                          SceneRevisions.Lights);
        return RADIENT_STATUS_INVALID_OPERATION;
    }

    if (UpdateRenderables)
    {
        State.EnumerateRenderableMeshChanges(
            [this, &MaterialResolveContext](const RadientSceneState::RenderableMeshChange& Change,
                                            const RadientSceneState::RenderableMesh*       pMesh) {
                if (pMesh != nullptr)
                {
                    ProcessRenderableMeshAddedOrUpdated(*pMesh, MaterialResolveContext);
                }
                else
                {
                    ProcessRenderableMeshRemoved(Change.Entity);
                }
            });
    }

    ResolvePendingRenderableMeshes(State, MaterialResolveContext);

    if (UpdateLights)
    {
        State.EnumerateRenderableLightChanges(
            [this](const RadientSceneState::RenderableLightChange& Change,
                   const RadientSceneState::RenderableLight*       pLight) {
                if (pLight != nullptr)
                {
                    ProcessRenderableLightAddedOrUpdated(*pLight);
                }
                else
                {
                    ProcessRenderableLightRemoved(Change.Entity);
                }
            });
    }

    // Pending meshes can become drawable without a scene edit.
    const bool VisibilityChanged = m_SceneRevisions.Visibility != SceneRevisions.Visibility;
    if (m_DeformationAttachmentsChanged || VisibilityChanged)
    {
        RebuildVisibleDeformationDataLists();
        m_DeformationAttachmentsChanged = false;
    }
    if (m_TransmissionMembershipChanged || VisibilityChanged)
    {
        m_HasVisibleTransmission        = HasTransmission() && FindVisibleTransmission();
        m_TransmissionMembershipChanged = false;
    }

    m_SceneRevisions = SceneRevisions;

    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientTesseraDrawableCache::SyncMaterialState(const RadientTesseraMaterialCache& MaterialCache)
{
    const Uint64 Revision = MaterialCache.GetRenderStateRevision();
    if (m_MaterialRenderStateRevision == Revision)
        return RADIENT_STATUS_NO_CHANGE;

    bool Changed = false;
    for (MaterialDrawablesMap::value_type& Entry : m_MaterialDrawables)
    {
        const RadientTesseraMaterialData& Material   = *Entry.first;
        MaterialDrawables&                Dependents = Entry.second;
        if (Dependents.RenderStateRevision == Material.GetRenderStateRevision())
            continue;

        const RadientDrawListType Type = GetDrawListType(Material);
        for (const RadientDrawableID DrawableID : Dependents.DrawableIDs)
        {
            UpdateDrawListMembership(DrawableID, Type);
            // Double-sided changes keep the draw list but still select a new PSO.
            RecordDrawableChange(DrawableID, RadientDrawableChangeType::Updated);
        }
        Dependents.RenderStateRevision = Material.GetRenderStateRevision();
        Changed                        = true;
    }
    m_MaterialRenderStateRevision = Revision;
    return Changed ? RADIENT_STATUS_OK : RADIENT_STATUS_NO_CHANGE;
}

RADIENT_STATUS RadientTesseraDrawableCache::PrepareSkinningData(RadientFrameID RenderFrameID, bool PackMatrixRowMajor)
{
    RADIENT_STATUS Status     = RADIENT_STATUS_OK;
    bool           HasChanges = false;
    for (RadientTesseraSkinData* pSkinData : m_VisibleSkinData)
    {
        VERIFY(pSkinData != nullptr, "Visible skin data list contains a null entry");
        if (pSkinData == nullptr)
            continue;

        const RADIENT_STATUS SkinStatus = pSkinData->Prepare(RenderFrameID, PackMatrixRowMajor);
        if (SkinStatus == RADIENT_STATUS_OK)
            HasChanges = true;
        else if (SkinStatus != RADIENT_STATUS_NO_CHANGE)
            Status = CombineDependencyStatus(Status, SkinStatus);
    }
    return Status == RADIENT_STATUS_OK && !HasChanges ? RADIENT_STATUS_NO_CHANGE : Status;
}

RADIENT_STATUS RadientTesseraDrawableCache::PrepareMorphTargetData(RadientFrameID RenderFrameID)
{
    RADIENT_STATUS Status     = RADIENT_STATUS_OK;
    bool           HasChanges = false;
    for (RadientTesseraMorphData* pMorphData : m_VisibleMorphData)
    {
        const RADIENT_STATUS MorphStatus = pMorphData->Prepare(RenderFrameID);
        if (MorphStatus == RADIENT_STATUS_OK)
            HasChanges = true;
        else if (MorphStatus != RADIENT_STATUS_NO_CHANGE)
            Status = CombineDependencyStatus(Status, MorphStatus);
    }
    return Status == RADIENT_STATUS_OK && !HasChanges ? RADIENT_STATUS_NO_CHANGE : Status;
}

void RadientTesseraDrawableCache::ProcessRenderableMeshAddedOrUpdated(
    const RadientSceneState::RenderableMesh&    Mesh,
    const RadientTesseraMaterialResolveContext& MaterialResolveContext)
{
    auto record_it = m_Renderables.find(Mesh.Entity);

    const bool IsNewRecord = (record_it == m_Renderables.end());
    if (IsNewRecord)
    {
        record_it = m_Renderables.emplace(Mesh.Entity, RenderableRecord{}).first;
    }
    RenderableRecord& Record = record_it->second;
    if (IsNewRecord || Record.pMesh != Mesh.Mesh.pMesh)
    {
        RemoveRenderableDrawables(Record);
        m_PendingMaterialData.erase(Mesh.Entity);

        // A queued retry belongs to the entity. It will use the latest mesh and primitive.
        Record.pMesh          = Mesh.Mesh.pMesh;
        Record.PrimitiveIndex = Mesh.Renderer.PrimitiveIndex;
    }

    Record.pRenderer         = &Mesh.Renderer;
    Record.pWorldMatrix      = &Mesh.WorldMatrix;
    Record.pEffectiveVisible = &Mesh.EffectiveVisible;
    Record.pMorphWeights     = m_MaxActiveMorphTargetCount != 0 && Mesh.pMorph != nullptr ? Mesh.pMorph->pWeights : nullptr;

    UpdateRenderableSkin(Record, Mesh.pSkin);
    // A different weights object replaces the per-geometry attachments.
    const bool MorphChanged = Record.pMorphWeights != nullptr ?
        Record.pMorphState == nullptr || !Record.pMorphState->MorphData.Matches(Record.pMorphWeights) :
        Record.pMorphState != nullptr;
    if (MorphChanged)
    {
        RemoveRenderableDrawables(Record);
        RemoveRenderableMorph(Record);
    }
    if (Record.pMorphState != nullptr)
        Record.pMorphState->pEffectiveVisible = Record.pEffectiveVisible;

    const bool PrimitiveChanged     = Record.PrimitiveIndex != Mesh.Renderer.PrimitiveIndex;
    const bool BindingsChanged      = Record.MaterialBindingsRevision != Mesh.MaterialBindingsRevision;
    Record.MaterialBindingsRevision = Mesh.MaterialBindingsRevision;
    if (PrimitiveChanged && Record.PendingResolution)
        return; // The queued retry will replace the old drawables in this sync.

    if ((PrimitiveChanged || BindingsChanged || Record.DrawableIDs.empty()) && !Record.PendingResolution)
    {
        if (TryExpandRenderable(Mesh.Entity, Record, Mesh.pMaterialBindings, MaterialResolveContext))
            return;
    }

    for (const RadientDrawableID DrawableID : Record.DrawableIDs)
    {
        RefreshDrawableSceneReferences(DrawableID, Record);
        RecordDrawableChange(DrawableID, RadientDrawableChangeType::Updated);
    }
}

void RadientTesseraDrawableCache::ProcessRenderableMeshRemoved(RadientEntityID Entity)
{
    RenderableMap::iterator It = m_Renderables.find(Entity);
    if (It == m_Renderables.end())
        return;

    RemoveRenderableDrawables(It->second);
    m_PendingMaterialData.erase(Entity);
    RemoveRenderableSkin(It->second);
    RemoveRenderableMorph(It->second);
    m_Renderables.erase(It);
}

void RadientTesseraDrawableCache::UpdateRenderableSkin(RenderableRecord&           Record,
                                                       const RadientSkinComponent* pSkin)
{
    if (pSkin == nullptr)
    {
        RemoveRenderableSkin(Record);
        return;
    }

    RadientTesseraSkinData* const pCurrentSkinData =
        Record.pSkinAttachment != nullptr ? &Record.pSkinAttachment->SkinData : nullptr;

    if (pCurrentSkinData == nullptr || !pCurrentSkinData->Matches(pSkin->pSkin, pSkin->pPose))
    {
        RemoveRenderableSkin(Record);

        const SkinDataKey Key{pSkin->pSkin, pSkin->pPose};
        auto [It, Inserted]       = m_SkinDataCache.try_emplace(Key);
        SkinDataCacheEntry& Entry = It->second;
        if (Inserted)
        {
            Entry.pSkinData = std::make_unique<RadientTesseraSkinData>(
                pSkin->pSkin,
                pSkin->pPose,
                m_JointBuffer);
        }

        VERIFY(Entry.pSkinData != nullptr, "Skin data cache contains a null entry");
        Record.pSkinAttachment = std::make_unique<RadientTesseraSkinAttachment>(
            RadientTesseraSkinAttachment{*Entry.pSkinData});
        Record.pSkinAttachment->CacheEntryAttachmentIndex = Entry.Attachments.size();
        Entry.Attachments.push_back(Record.pSkinAttachment.get());
        m_DeformationAttachmentsChanged = true;
    }

    Record.pSkinAttachment->pEffectiveVisible = Record.pEffectiveVisible;

    Record.pSkinAttachment->SkeletonToMeshTransform =
        pSkin->SkeletonToMeshTransform != RadientMatrix4x4{} ?
        std::optional<RadientMatrix4x4>{pSkin->SkeletonToMeshTransform} :
        std::optional<RadientMatrix4x4>{};
}

void RadientTesseraDrawableCache::RemoveRenderableSkin(RenderableRecord& Record)
{
    if (Record.pSkinAttachment == nullptr)
        return;

    m_DeformationAttachmentsChanged          = true;
    RadientTesseraSkinAttachment& Attachment = *Record.pSkinAttachment;
    RadientTesseraSkinData&       SkinData   = Attachment.SkinData;
    const SkinDataKey             Key{SkinData.GetSkin(), SkinData.GetPose()};
    const auto                    It = m_SkinDataCache.find(Key);
    if (It == m_SkinDataCache.end() || It->second.pSkinData.get() != &SkinData)
    {
        UNEXPECTED("Renderable references skin data missing from the cache");
        Record.pSkinAttachment.reset();
        return;
    }

    SkinDataCacheEntry& Entry           = It->second;
    size_t              AttachmentIndex = Attachment.CacheEntryAttachmentIndex;
    if (AttachmentIndex >= Entry.Attachments.size() ||
        Entry.Attachments[AttachmentIndex] != &Attachment)
    {
        UNEXPECTED("Skin attachment has an invalid cache entry index");

        const auto AttachmentIt = std::find(Entry.Attachments.begin(), Entry.Attachments.end(), &Attachment);
        if (AttachmentIt == Entry.Attachments.end())
        {
            Record.pSkinAttachment.reset();
            return;
        }
        AttachmentIndex = static_cast<size_t>(AttachmentIt - Entry.Attachments.begin());
    }

    RadientTesseraSkinAttachment* const pMovedAttachment = Entry.Attachments.back();
    VERIFY(pMovedAttachment != nullptr, "Skin data cache contains a null attachment");
    Entry.Attachments[AttachmentIndex]          = pMovedAttachment;
    pMovedAttachment->CacheEntryAttachmentIndex = AttachmentIndex;
    Entry.Attachments.pop_back();

    if (Entry.Attachments.empty())
        m_SkinDataCache.erase(It);

    Record.pSkinAttachment.reset();
}

void RadientTesseraDrawableCache::InitializeRenderableMorph(RenderableRecord&          Record,
                                                            const RadientDrawableMesh& Mesh)
{
    if (Record.pMorphWeights == nullptr)
        return;
    if (Record.pMorphState == nullptr)
    {
        auto [It, Inserted]        = m_MorphDataCache.try_emplace(Record.pMorphWeights.RawPtr());
        MorphDataCacheEntry& Entry = It->second;
        if (Inserted)
        {
            Entry.pMorphData = std::make_unique<RadientTesseraMorphData>(
                Record.pMorphWeights,
                Mesh,
                m_MaxActiveMorphTargetCount);
        }

        VERIFY(Entry.pMorphData != nullptr, "Morph data cache contains a null entry");
        Record.pMorphState = std::make_unique<RenderableMorphState>(
            RenderableMorphState{*Entry.pMorphData});
        Record.pMorphState->CacheEntryIndex = Entry.Renderables.size();
        Entry.Renderables.push_back(Record.pMorphState.get());
        m_DeformationAttachmentsChanged = true;
    }

    Record.pMorphState->pEffectiveVisible = Record.pEffectiveVisible;
}

void RadientTesseraDrawableCache::RemoveRenderableMorph(RenderableRecord& Record)
{
    if (Record.pMorphState == nullptr)
        return;

    m_DeformationAttachmentsChanged    = true;
    RenderableMorphState&    State     = *Record.pMorphState;
    RadientTesseraMorphData& MorphData = State.MorphData;
    const auto               It        = m_MorphDataCache.find(MorphData.GetWeights());
    if (It == m_MorphDataCache.end() || It->second.pMorphData.get() != &MorphData)
    {
        UNEXPECTED("Renderable references morph data missing from the cache");
        Record.pMorphState.reset();
        return;
    }

    MorphDataCacheEntry& Entry = It->second;
    size_t               Index = State.CacheEntryIndex;
    if (Index >= Entry.Renderables.size() || Entry.Renderables[Index] != &State)
    {
        UNEXPECTED("Morph renderable has an invalid cache entry index");

        const auto RenderableIt = std::find(Entry.Renderables.begin(), Entry.Renderables.end(), &State);
        if (RenderableIt == Entry.Renderables.end())
        {
            Record.pMorphState.reset();
            return;
        }
        Index = static_cast<size_t>(RenderableIt - Entry.Renderables.begin());
    }

    RenderableMorphState* const pMovedState = Entry.Renderables.back();
    VERIFY(pMovedState != nullptr, "Morph data cache contains a null renderable");
    Entry.Renderables[Index]     = pMovedState;
    pMovedState->CacheEntryIndex = Index;
    Entry.Renderables.pop_back();

    Record.pMorphState.reset();
    if (Entry.Renderables.empty())
        m_MorphDataCache.erase(It);
}

void RadientTesseraDrawableCache::RebuildVisibleDeformationDataLists()
{
    m_VisibleSkinData.clear();
    m_VisibleSkinData.reserve(m_SkinDataCache.size());

    for (const auto& CacheItem : m_SkinDataCache)
    {
        const SkinDataCacheEntry& Entry = CacheItem.second;
        VERIFY(Entry.pSkinData != nullptr, "Skin data cache contains a null entry");
        if (Entry.pSkinData == nullptr)
            continue;

        for (const RadientTesseraSkinAttachment* pAttachment : Entry.Attachments)
        {
            VERIFY(pAttachment != nullptr, "Skin data cache contains a null attachment");
            if (pAttachment != nullptr &&
                pAttachment->pEffectiveVisible != nullptr &&
                *pAttachment->pEffectiveVisible)
            {
                m_VisibleSkinData.push_back(Entry.pSkinData.get());
                break;
            }
        }
    }

    m_VisibleMorphData.clear();
    m_VisibleMorphData.reserve(m_MorphDataCache.size());

    for (const auto& CacheItem : m_MorphDataCache)
    {
        const MorphDataCacheEntry& Entry = CacheItem.second;
        VERIFY(Entry.pMorphData != nullptr, "Morph data cache contains a null entry");
        if (Entry.pMorphData == nullptr)
            continue;

        for (const RenderableMorphState* pState : Entry.Renderables)
        {
            VERIFY(pState != nullptr, "Morph data cache contains a null renderable");
            if (pState != nullptr &&
                pState->pEffectiveVisible != nullptr &&
                *pState->pEffectiveVisible)
            {
                m_VisibleMorphData.push_back(Entry.pMorphData.get());
                break;
            }
        }
    }
}

void RadientTesseraDrawableCache::ProcessRenderableLightAddedOrUpdated(const RadientSceneState::RenderableLight& Light)
{
    LightMap::iterator It = m_Lights.find(Light.Entity);

    const bool IsNewRecord = (It == m_Lights.end());
    const bool TypeChanged = !IsNewRecord && (It->second.Type != Light.Light.Type);
    const bool NeedsAdd    = IsNewRecord || TypeChanged;

    if (TypeChanged)
        RemoveLightFromList(Light.Entity, It->second);

    if (NeedsAdd)
    {
        const size_t            ListIndex = m_LightLists.Add(Light.Light.Type, Light.Entity, Light.Light, Light.WorldMatrix, Light.EffectiveVisible);
        const LightListLocation Location{Light.Light.Type, ListIndex};
        if (IsNewRecord)
            m_Lights.emplace(Light.Entity, Location);
        else
            It->second = Location;

        RecordLightChange(Light.Entity, Light.Light.Type, RadientLightChangeType::Added);
    }
    else
    {
        // Removing and re-adding a light before synchronization is coalesced into
        // an update. The new component may occupy a different storage slot.
        m_LightLists.UpdateAt(It->second.Type, It->second.Index,
                              {Light.Entity, Light.Light, Light.WorldMatrix, Light.EffectiveVisible});
        RecordLightChange(Light.Entity, It->second.Type, RadientLightChangeType::Updated);
    }
}

void RadientTesseraDrawableCache::ProcessRenderableLightRemoved(RadientEntityID Entity)
{
    LightMap::iterator It = m_Lights.find(Entity);
    if (It == m_Lights.end())
        return;

    RemoveLightFromList(Entity, It->second);
    m_Lights.erase(It);
}

void RadientTesseraDrawableCache::ResolvePendingRenderableMeshes(
    const RadientSceneState&                    State,
    const RadientTesseraMaterialResolveContext& MaterialResolveContext)
{
    m_PendingRenderableEntitiesScratch.clear();
    m_PendingRenderableEntitiesScratch.swap(m_PendingRenderableEntities);

    for (const RadientEntityID Entity : m_PendingRenderableEntitiesScratch)
    {
        RenderableMap::iterator It = m_Renderables.find(Entity);
        if (It == m_Renderables.end())
        {
            // Pending renderable was removed.
            continue;
        }

        RenderableRecord& Record = It->second;
        if (!Record.PendingResolution)
            continue;

        Record.PendingResolution = false;
        // The scene may have replaced or removed the bindings since the last attempt.
        RadientMaterialBindingsComponent Bindings;
        State.GetMaterialBindings(Entity, Bindings);
        TryExpandRenderable(Entity, Record, &Bindings, MaterialResolveContext);
    }
    m_PendingRenderableEntitiesScratch.clear();
}

bool RadientTesseraDrawableCache::TryExpandRenderable(
    RadientEntityID                             Entity,
    RenderableRecord&                           Record,
    const RadientMaterialBindingsComponent*     pBindings,
    const RadientTesseraMaterialResolveContext& MaterialResolveContext)
{
    const bool PrimitiveChanged = Record.PrimitiveIndex != Record.pRenderer->PrimitiveIndex;
    Record.PrimitiveIndex       = Record.pRenderer->PrimitiveIndex;

    const auto DeferExpansion = [&]() {
        // A pending binding change can keep the old geometry, a primitive switch cannot.
        if (PrimitiveChanged)
            RemoveRenderableDrawables(Record);
        AddPendingResolution(Entity, Record);
        return false;
    };

    const RadientDrawableMeshResolveResult ResolveResult = m_MeshProvider.GetDrawableMesh(Record.pMesh);
    if (ResolveResult.Status == RADIENT_STATUS_PENDING)
        return DeferExpansion();

    VERIFY(ResolveResult.Status != RADIENT_STATUS_OK || ResolveResult.pMesh != nullptr,
           "Drawable mesh provider returned ready status with null mesh data");
    if (ResolveResult.Status != RADIENT_STATUS_OK || ResolveResult.pMesh == nullptr)
    {
        m_PendingMaterialData.erase(Entity);
        RemoveRenderableDrawables(Record);
        return false;
    }

    const RadientDrawableMesh& Mesh      = *ResolveResult.pMesh;
    const bool                 RenderAll = Record.PrimitiveIndex == RADIENT_ALL_PRIMITIVES;
    if (!RenderAll && Record.PrimitiveIndex >= Mesh.Primitives.size())
    {
        m_PendingMaterialData.erase(Entity);
        RemoveRenderableDrawables(Record);
        return true;
    }

    if (MaterialResolveContext.pMaterialCache == nullptr)
        return DeferExpansion();

    // Store only the selected materials. Drawable slots retain the original mesh indices.
    const size_t FirstPrimitive = RenderAll ? 0 : Record.PrimitiveIndex;
    const size_t PrimitiveCount = RenderAll ? Mesh.Primitives.size() : 1;

    // Resolve before releasing the old slots or pending handles. They may be
    // the last owners of a material shared by both selections.
    std::vector<RadientTesseraMaterialDataMap::ValueHandle> MaterialData(PrimitiveCount);
    if (ResolvePrimitiveMaterials(Mesh, FirstPrimitive, pBindings, MaterialResolveContext, MaterialData) == RADIENT_STATUS_PENDING)
    {
        // The material cache stores weak values. Retain all resolved handles,
        // including failures, while other materials are pending. Otherwise a
        // failed material would be discarded and processed again on each retry.
        m_PendingMaterialData[Entity] = std::move(MaterialData);
        return DeferExpansion();
    }

    Record.PendingResolution = false;
    m_PendingMaterialData.erase(Entity);
    if (PrimitiveChanged)
        RemoveRenderableDrawables(Record);
    else
        UpdateExistingPrimitiveMaterials(Record, FirstPrimitive, MaterialData);

    InitializeRenderableMorph(Record, Mesh);
    if (Record.pMorphState != nullptr)
        Record.pMorphState->GeometryAttachments.resize(Mesh.Geometries.size());

    Record.DrawableIDs.reserve(PrimitiveCount);
    for (size_t Index = 0; Index < PrimitiveCount; ++Index)
    {
        const size_t                        PrimitiveIndex = FirstPrimitive + Index;
        const RadientDrawableMeshPrimitive& Primitive      = Mesh.Primitives[PrimitiveIndex];
        if (Primitive.ElementCount == 0)
            continue;

        if (!MaterialData[Index] ||
            MaterialData[Index]->GetGPUResourceStatus() != RADIENT_STATUS_OK)
            continue;

        if (Primitive.GeometryIndex >= Mesh.Geometries.size())
            continue;

        const RadientDrawableMeshGeometry& Geometry = Mesh.Geometries[Primitive.GeometryIndex];
        if (Geometry.pVertexPool == nullptr)
            continue;

        const RadientDrawableID DrawableID = AllocateDrawableID();
        RadientDrawableSlot&    Slot       = m_DrawableSlots[DrawableID];

        if (Record.pMorphState != nullptr && Geometry.pMorphTargetData != nullptr)
        {
            auto& Attachment = Record.pMorphState->GeometryAttachments[Primitive.GeometryIndex];
            if (!Attachment)
            {
                Attachment.emplace(RadientTesseraMorphAttachment{Record.pMorphState->MorphData, Primitive.GeometryIndex});
            }
            Slot.pMorphAttachment = &*Attachment;
        }

        RefreshDrawableSceneReferences(DrawableID, Record);
        Slot.Entity             = Entity;
        Slot.PrimitiveIndex     = static_cast<Uint32>(PrimitiveIndex);
        Slot.IsIndexed          = Primitive.IsIndexed;
        Slot.MaterialData       = std::move(MaterialData[Index]);
        Slot.pVertexPool        = Geometry.pVertexPool;
        Slot.pIndexAllocator    = Primitive.IsIndexed ? Geometry.pIndexAllocator : nullptr;
        Slot.VertexBufferMask   = Geometry.VertexBufferMask;
        Slot.VertexAttribFlags  = Geometry.VertexAttribFlags;
        Slot.IndexType          = Geometry.IndexType;
        Slot.FirstIndexLocation = Geometry.FirstIndexLocation;
        Slot.BaseVertex         = Geometry.BaseVertex;
        Slot.FirstElement       = Primitive.FirstElement;
        Slot.ElementCount       = Primitive.ElementCount;
        Slot.DrawListType       = GetDrawListType(*Slot.MaterialData);

        Slot.DrawListIndex = m_DrawLists.Add(Slot.DrawListType, DrawableID);
        AttachDrawableMaterial(DrawableID);
        Record.DrawableIDs.push_back(DrawableID);
        RecordDrawableChange(DrawableID, RadientDrawableChangeType::Added);
    }

    return true;
}

RadientDrawableID RadientTesseraDrawableCache::AllocateDrawableID()
{
    RadientDrawableID DrawableID = InvalidRadientDrawableID;
    if (!m_FreeDrawableIDs.empty())
    {
        DrawableID = m_FreeDrawableIDs.back();
        m_FreeDrawableIDs.pop_back();
    }
    else
    {
        DrawableID = static_cast<RadientDrawableID>(m_DrawableSlots.size());
        m_DrawableSlots.emplace_back();
    }

    RadientDrawableSlot& Slot       = m_DrawableSlots[DrawableID];
    const Uint32         Generation = Slot.Generation + 1u;
    Slot                            = {};
    Slot.Generation                 = Generation;

    return DrawableID;
}

void RadientTesseraDrawableCache::FreeDrawableID(RadientDrawableID DrawableID)
{
    if (DrawableID >= m_DrawableSlots.size())
    {
        UNEXPECTED("Trying to free an invalid drawable ID");
        return;
    }

    RadientDrawableSlot& Slot = m_DrawableSlots[DrawableID];
    VERIFY(Slot.IsValid(), "Trying to free an invalid drawable slot");
    VERIFY(Slot.IsInDrawList(), "Trying to free a drawable slot that is not in a draw list");

    RemoveDrawableFromDrawList(DrawableID);
    DetachDrawableMaterial(DrawableID);

    const Uint32 Generation = Slot.Generation + 1u;
    Slot                    = {};
    Slot.Generation         = Generation;

    RecordDrawableChange(DrawableID, RadientDrawableChangeType::Removed);
    m_FreeDrawableIDs.push_back(DrawableID);
}

void RadientTesseraDrawableCache::RefreshDrawableSceneReferences(RadientDrawableID DrawableID, const RenderableRecord& Record)
{
    RadientDrawableSlot& Slot = m_DrawableSlots[DrawableID];
    Slot.pRenderer            = Record.pRenderer;
    Slot.pWorldMatrix         = Record.pWorldMatrix;
    Slot.pEffectiveVisible    = Record.pEffectiveVisible;
    Slot.pSkinAttachment      = Record.pSkinAttachment.get();
}

// Consume handles for existing primitives so the expansion loop only allocates
// slots for primitives that became drawable through the new bindings.
void RadientTesseraDrawableCache::UpdateExistingPrimitiveMaterials(
    RenderableRecord&                                        Record,
    size_t                                                   FirstPrimitive,
    std::vector<RadientTesseraMaterialDataMap::ValueHandle>& MaterialData)
{
    size_t Count = 0;
    for (const RadientDrawableID DrawableID : Record.DrawableIDs)
    {
        RadientDrawableSlot&                       Slot     = m_DrawableSlots[DrawableID];
        RadientTesseraMaterialDataMap::ValueHandle Material = std::move(MaterialData[Slot.PrimitiveIndex - FirstPrimitive]);
        if (!Material || Material->GetGPUResourceStatus() != RADIENT_STATUS_OK)
        {
            FreeDrawableID(DrawableID);
            continue;
        }
        if (Material.Get() != Slot.MaterialData.Get())
        {
            DetachDrawableMaterial(DrawableID);
            Slot.MaterialData = std::move(Material);
            AttachDrawableMaterial(DrawableID);
            UpdateDrawListMembership(DrawableID, GetDrawListType(*Slot.MaterialData));
        }
        RefreshDrawableSceneReferences(DrawableID, Record);
        RecordDrawableChange(DrawableID, RadientDrawableChangeType::Updated);
        Record.DrawableIDs[Count++] = DrawableID;
    }
    Record.DrawableIDs.resize(Count);
}

void RadientTesseraDrawableCache::UpdateDrawListMembership(RadientDrawableID DrawableID, RadientDrawListType Type)
{
    RadientDrawableSlot& Slot = m_DrawableSlots[DrawableID];
    if (Slot.DrawListType == Type)
        return;

    RemoveDrawableFromDrawList(DrawableID);
    Slot.DrawListType  = Type;
    Slot.DrawListIndex = m_DrawLists.Add(Type, DrawableID);
}

void RadientTesseraDrawableCache::RemoveDrawableFromDrawList(RadientDrawableID DrawableID)
{
    RadientDrawableSlot& Slot = m_DrawableSlots[DrawableID];
    // Remove the drawable from its draw list.
    const RadientDrawableID MovedDrawableID = m_DrawLists.RemoveAt(Slot.DrawListType, Slot.DrawListIndex);
    if (MovedDrawableID != InvalidRadientDrawableID && MovedDrawableID != DrawableID)
    {
        VERIFY(MovedDrawableID < m_DrawableSlots.size(), "Draw list returned invalid moved drawable ID");
        RadientDrawableSlot& MovedSlot = m_DrawableSlots[MovedDrawableID];
        VERIFY(MovedSlot.IsInDrawList() && MovedSlot.DrawListType == Slot.DrawListType,
               "Moved drawable slot does not match the draw list it was moved inside");
        MovedSlot.DrawListIndex = Slot.DrawListIndex;
    }

    Slot.DrawListIndex = RadientDrawableSlot::InvalidDrawListIndex;
}

bool RadientTesseraDrawableCache::FindVisibleTransmission() const noexcept
{
    return std::any_of(m_TransmissiveDrawables.begin(), m_TransmissiveDrawables.end(), [](const RadientDrawableSlot* pSlot) {
        return pSlot->pWorldMatrix != nullptr && pSlot->pEffectiveVisible != nullptr && *pSlot->pEffectiveVisible && pSlot->ElementCount != 0;
    });
}

void RadientTesseraDrawableCache::AttachDrawableMaterial(RadientDrawableID DrawableID)
{
    RadientDrawableSlot& Slot       = m_DrawableSlots[DrawableID];
    MaterialDrawables&   Dependents = m_MaterialDrawables[Slot.MaterialData.Get()];
    if (Dependents.DrawableIDs.empty())
        Dependents.RenderStateRevision = Slot.MaterialData->GetRenderStateRevision();
    Slot.MaterialDrawableIndex = Dependents.DrawableIDs.size();
    Dependents.DrawableIDs.push_back(DrawableID);

    if (UsesTransmission(*Slot.MaterialData))
    {
        m_TransmissiveDrawables.insert(&Slot);
        m_TransmissionMembershipChanged = true;
    }
}

void RadientTesseraDrawableCache::DetachDrawableMaterial(RadientDrawableID DrawableID)
{
    RadientDrawableSlot& Slot = m_DrawableSlots[DrawableID];
    if (UsesTransmission(*Slot.MaterialData))
    {
        m_TransmissiveDrawables.erase(&Slot);
        m_TransmissionMembershipChanged = true;
    }

    const auto Entry = m_MaterialDrawables.find(Slot.MaterialData.Get());
    VERIFY_EXPR(Entry != m_MaterialDrawables.end());
    std::vector<RadientDrawableID>& DrawableIDs = Entry->second.DrawableIDs;
    VERIFY_EXPR(Slot.MaterialDrawableIndex < DrawableIDs.size());
    VERIFY_EXPR(DrawableIDs[Slot.MaterialDrawableIndex] == DrawableID);
    const RadientDrawableID MovedDrawableID                = DrawableIDs.back();
    DrawableIDs[Slot.MaterialDrawableIndex]                = MovedDrawableID;
    m_DrawableSlots[MovedDrawableID].MaterialDrawableIndex = Slot.MaterialDrawableIndex;
    DrawableIDs.pop_back();
    if (DrawableIDs.empty())
        m_MaterialDrawables.erase(Entry);
    Slot.MaterialDrawableIndex = ~size_t{0};
}

void RadientTesseraDrawableCache::RemoveRenderableDrawables(RenderableRecord& Record)
{
    for (const RadientDrawableID DrawableID : Record.DrawableIDs)
        FreeDrawableID(DrawableID);
    Record.DrawableIDs.clear();
    if (Record.pMorphState != nullptr)
        Record.pMorphState->GeometryAttachments.clear();
}

void RadientTesseraDrawableCache::AddPendingResolution(RadientEntityID Entity, RenderableRecord& Record)
{
    if (Record.PendingResolution)
        return;

    Record.PendingResolution = true;
    m_PendingRenderableEntities.push_back(Entity);
}

void RadientTesseraDrawableCache::RecordDrawableChange(RadientDrawableID DrawableID, RadientDrawableChangeType Type)
{
    if (DrawableID == InvalidRadientDrawableID)
        return;

    m_DrawableChanges.push_back({DrawableID, Type});
}

void RadientTesseraDrawableCache::RemoveLightFromList(RadientEntityID Entity, const LightListLocation& Location)
{
    const RADIENT_LIGHT_TYPE RemovedType = Location.Type;
    const RadientEntityID    MovedEntity = m_LightLists.RemoveAt(RemovedType, Location.Index);
    if (MovedEntity != InvalidRadientEntityID && MovedEntity != Entity)
    {
        LightMap::iterator MovedIt = m_Lights.find(MovedEntity);
        VERIFY(MovedIt != m_Lights.end(), "Light list returned moved entity that is missing from the light records");
        if (MovedIt != m_Lights.end())
            MovedIt->second.Index = Location.Index;
    }

    RecordLightChange(Entity, RemovedType, RadientLightChangeType::Removed);
}

void RadientTesseraDrawableCache::RecordLightChange(RadientEntityID Entity, RADIENT_LIGHT_TYPE Type, RadientLightChangeType Change)
{
    if (Entity == InvalidRadientEntityID)
    {
        UNEXPECTED("Trying to record a light change for an invalid entity");
        return;
    }

    m_LightChanges.push_back({Entity, Type, Change});
}

} // namespace Diligent
