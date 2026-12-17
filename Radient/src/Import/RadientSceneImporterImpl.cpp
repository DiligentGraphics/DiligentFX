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

#include "Import/RadientSceneImporterImpl.hpp"

#include "Assets/RadientAssetManagerImpl.hpp"
#include "Import/RadientSceneInstantiation.hpp"

#include "Errors.hpp"

#include <array>
#include <atomic>
#include <exception>
#include <utility>

namespace Diligent
{

class RadientSceneInstantiationImpl final : public ObjectBase<IRadientSceneInstantiation>
{
public:
    using TBase = ObjectBase<IRadientSceneInstantiation>;

    RadientSceneInstantiationImpl(IReferenceCounters* pRefCounters, RadientEntityID RootEntity) :
        TBase{pRefCounters},
        m_RootEntity{RootEntity}
    {}

    IMPLEMENT_QUERY_INTERFACE_IN_PLACE(IID_RadientSceneInstantiation, TBase)

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE GetState(RadientSceneInstantiationState& State) const override final
    {
        State = {};

        // Only the immutable root is readable while the importer builds the maps.
        const RADIENT_STATUS Status = m_Status.load(std::memory_order_acquire);
        if (Status == RADIENT_STATUS_PENDING || Status == RADIENT_STATUS_OK)
            State.RootEntity = m_RootEntity;

        if (Status == RADIENT_STATUS_OK)
        {
            State.SceneIndex              = m_Data.SceneIndex;
            State.pAnimationEntityMaps    = m_MapCount != 0 ? m_Maps.data() : nullptr;
            State.AnimationEntityMapCount = m_MapCount;
        }
        return Status;
    }

    RadientImport::SceneInstantiationData& GetPendingData()
    {
        VERIFY_EXPR(m_Status.load(std::memory_order_relaxed) == RADIENT_STATUS_PENDING);
        return m_Data;
    }

    void Complete(RADIENT_STATUS Status)
    {
        VERIFY_EXPR(m_Status.load(std::memory_order_relaxed) == RADIENT_STATUS_PENDING);
        VERIFY_EXPR(Status == RADIENT_STATUS_OK || RADIENT_FAILED(Status));
        if (Status == RADIENT_STATUS_OK)
        {
            AddMap(RadientNodeAnimationSchemaID, m_Data.Nodes);
            AddMap(RadientMorphWeightsAnimationSchemaID, m_Data.MorphWeights);
            AddMap(RadientLightAnimationSchemaID, m_Data.Lights);
        }
        else
        {
            m_Data = {};
        }

        // Publish the descriptors and their backing storage together, exactly once.
        m_Status.store(Status, std::memory_order_release);
    }

private:
    void AddMap(const RadientAnimationSchemaID& Schema, const RadientImport::SceneInstantiationData::EntityMap& Map)
    {
        VERIFY_EXPR(Map.Objects.size() == Map.Entities.size());
        if (!Map.Objects.empty())
            m_Maps[m_MapCount++] = {Schema, Map.Objects.data(), Map.Entities.data(), static_cast<Uint32>(Map.Objects.size())};
    }

    const RadientEntityID                    m_RootEntity;
    std::atomic<RADIENT_STATUS>              m_Status{RADIENT_STATUS_PENDING};
    RadientImport::SceneInstantiationData    m_Data;
    std::array<RadientAnimationEntityMap, 3> m_Maps     = {};
    Uint32                                   m_MapCount = 0;
};

RadientSceneImporterImpl::RadientSceneImporterImpl(IReferenceCounters*   pRefCounters,
                                                   IRadientAssetManager* pAssetManager,
                                                   IRadientSceneWriter*  pWriter) :
    TBase{pRefCounters},
    m_pAssetManager{pAssetManager},
    m_pWriter{pWriter}
{
}

RadientSceneImporterImpl::~RadientSceneImporterImpl()
{
    for (const auto& Pending : m_PendingSceneInstantiations)
    {
        if (Pending.pInstantiation)
            Pending.pInstantiation->Complete(RADIENT_STATUS_CANCELLED);
    }
}

RefCntAutoPtr<IRadientSceneImporter> RadientSceneImporterImpl::Create(IRadientAssetManager* pAssetManager,
                                                                      IRadientSceneWriter*  pWriter)
{
    return RefCntAutoPtr<RadientSceneImporterImpl>{MakeNewRCObj<RadientSceneImporterImpl>()(pAssetManager, pWriter)};
}

RADIENT_STATUS RadientSceneImporterImpl::ImportScene(const RadientSceneLoadInfo&        LoadInfo,
                                                     const RadientSceneInstantiateInfo& InstantiateInfo,
                                                     IRadientSceneAsset**               ppScene,
                                                     RadientEntityID&                   RootEntity,
                                                     IRadientSceneInstantiation**       ppInstantiation)
{
    RootEntity = InvalidRadientEntityID;

    if (ppInstantiation != nullptr)
    {
        DEV_CHECK_ERR(*ppInstantiation == nullptr, "Output scene instantiation pointer must be null. Overwriting a non-null output pointer may result in memory leaks.");
        *ppInstantiation = nullptr;
    }

    if (ppScene == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;
    DEV_CHECK_ERR(*ppScene == nullptr, "Output scene pointer must be null. Overwriting a non-null output pointer may result in memory leaks.");
    *ppScene = nullptr;

    if (m_pAssetManager == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    const RADIENT_STATUS RegistryStatus = ValidateAnimationRegistry(InstantiateInfo.pAnimationRegistry);
    if (RADIENT_FAILED(RegistryStatus))
        return RegistryStatus;

    RefCntAutoPtr<IRadientSceneAsset> pScene;
    const RADIENT_STATUS              LoadStatus = m_pAssetManager->LoadScene(LoadInfo, &pScene);
    if (RADIENT_FAILED(LoadStatus))
        return LoadStatus;

    const RADIENT_STATUS Status = InstantiateScene(pScene, InstantiateInfo, RootEntity, ppInstantiation);
    *ppScene                    = pScene.Detach();
    return Status;
}

RADIENT_STATUS RadientSceneImporterImpl::InstantiateScene(IRadientSceneAsset*                pModel,
                                                          const RadientSceneInstantiateInfo& InstantiateInfo,
                                                          RadientEntityID&                   RootEntity,
                                                          IRadientSceneInstantiation**       ppInstantiation)
{
    RootEntity = InvalidRadientEntityID;

    if (ppInstantiation != nullptr)
    {
        DEV_CHECK_ERR(*ppInstantiation == nullptr, "Output scene instantiation pointer must be null. Overwriting a non-null output pointer may result in memory leaks.");
        *ppInstantiation = nullptr;
    }

    if (m_pWriter == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    if (pModel == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    const RADIENT_STATUS RegistryStatus = ValidateAnimationRegistry(InstantiateInfo.pAnimationRegistry);
    if (RADIENT_FAILED(RegistryStatus))
        return RegistryStatus;

    const RADIENT_STATUS LoadStatus = RadientAssetManagerImpl::GetSceneLoadStatus(pModel);
    if (RADIENT_FAILED(LoadStatus))
        return LoadStatus;

    RADIENT_STATUS Status = CreateSceneRoot(pModel, InstantiateInfo, RootEntity);
    if (RADIENT_FAILED(Status))
        return Status;

    RefCntAutoPtr<RadientSceneInstantiationImpl> pInstantiation;
    try
    {
        if (ppInstantiation != nullptr)
            pInstantiation = MakeNewRCObj<RadientSceneInstantiationImpl>()(RootEntity);

        if (LoadStatus == RADIENT_STATUS_PENDING)
        {
            // Acquire references before insertion because AddRef() may reenter the importer.
            PendingSceneInstantiation Pending;
            Pending.pModel             = pModel;
            Pending.pAnimationRegistry = InstantiateInfo.pAnimationRegistry;
            Pending.pInstantiation     = pInstantiation;
            Pending.SceneIndex         = InstantiateInfo.SceneIndex;
            Pending.RootEntity         = RootEntity;

            m_PendingSceneInstantiations.emplace_back(std::move(Pending));
            Status = RADIENT_STATUS_PENDING;
        }
        else
        {
            Status = PopulateSceneRoot(pModel, InstantiateInfo.SceneIndex, RootEntity,
                                       InstantiateInfo.pAnimationRegistry, pInstantiation);
        }
    }
    catch (const std::exception& Error)
    {
        LOG_ERROR_MESSAGE("Failed to instantiate scene: ", Error.what());
        Status = RADIENT_STATUS_FAILED;
    }

    if (RADIENT_FAILED(Status))
    {
        m_pWriter->DestroyEntity(RootEntity);
        RootEntity = InvalidRadientEntityID;
    }
    else if (ppInstantiation != nullptr)
    {
        if (Status != RADIENT_STATUS_PENDING)
            pInstantiation->Complete(Status);
        *ppInstantiation = pInstantiation.Detach();
    }

    return Status;
}

RADIENT_STATUS RadientSceneImporterImpl::ProcessPendingImports()
{
    if (m_PendingSceneInstantiations.empty())
        return RADIENT_STATUS_OK;

    if (m_pWriter == nullptr || m_pAssetManager == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    RADIENT_STATUS Result = RADIENT_STATUS_OK;

    for (size_t Index = 0; Index < m_PendingSceneInstantiations.size();)
    {
        const RADIENT_STATUS LoadStatus = RadientAssetManagerImpl::GetSceneLoadStatus(m_PendingSceneInstantiations[Index].pModel);
        if (LoadStatus == RADIENT_STATUS_PENDING)
        {
            Result = Result == RADIENT_STATUS_OK ? RADIENT_STATUS_PENDING : Result;
            ++Index;
            continue;
        }

        // Registration can call application code that queues another import.
        // Keep this request alive independently of the pending vector.
        PendingSceneInstantiation Pending = std::move(m_PendingSceneInstantiations[Index]);
        if (Index + 1 < m_PendingSceneInstantiations.size())
            m_PendingSceneInstantiations[Index] = std::move(m_PendingSceneInstantiations.back());
        m_PendingSceneInstantiations.pop_back();

        RADIENT_STATUS Status = LoadStatus;
        if (!RADIENT_FAILED(Status))
            Status = PopulateSceneRoot(Pending.pModel, Pending.SceneIndex, Pending.RootEntity,
                                       Pending.pAnimationRegistry, Pending.pInstantiation);

        if (RADIENT_FAILED(Status))
            m_pWriter->DestroyEntity(Pending.RootEntity);

        if (Pending.pInstantiation)
            Pending.pInstantiation->Complete(Status);

        if (RADIENT_FAILED(Status) && !RADIENT_FAILED(Result))
            Result = Status;
    }

    return Result;
}

RADIENT_STATUS RadientSceneImporterImpl::ValidateAnimationRegistry(IRadientAnimationRegistry* pAnimationRegistry) const
{
    if (pAnimationRegistry == nullptr)
        return RADIENT_STATUS_OK;

    if (m_pWriter == nullptr || pAnimationRegistry->GetScene() != m_pWriter->GetScene())
    {
        LOG_ERROR_MESSAGE("The animation registry and scene writer must reference the same scene");
        return RADIENT_STATUS_INVALID_ARGUMENT;
    }

    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientSceneImporterImpl::CreateSceneRoot(IRadientSceneAsset*                pModel,
                                                         const RadientSceneInstantiateInfo& InstantiateInfo,
                                                         RadientEntityID&                   RootEntity)
{
    RootEntity = InvalidRadientEntityID;

    if (m_pWriter == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    RadientEntityDesc RootDesc{};
    RootDesc.Name      = InstantiateInfo.Name != nullptr ? InstantiateInfo.Name : pModel->GetReference().URI;
    RootDesc.Parent    = InstantiateInfo.Parent;
    RootDesc.Flags     = InstantiateInfo.RootFlags;
    RootDesc.Transform = InstantiateInfo.RootTransform;

    return m_pWriter->CreateEntity(RootDesc, RootEntity);
}

RADIENT_STATUS RadientSceneImporterImpl::PopulateSceneRoot(IRadientSceneAsset*            pModel,
                                                           Uint32                         SceneIndex,
                                                           RadientEntityID                RootEntity,
                                                           IRadientAnimationRegistry*     pAnimationRegistry,
                                                           RadientSceneInstantiationImpl* pInstantiation)
{
    if (m_pWriter == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    const RadientImport::ImportedDocument* pImportedScene = RadientAssetManagerImpl::GetImportedScene(pModel);
    if (pImportedScene == nullptr)
        return RADIENT_STATUS_FAILED;

    try
    {
        return RadientImport::InstantiateSceneGraph(*pImportedScene, SceneIndex, *m_pWriter, RootEntity,
                                                    pAnimationRegistry, pInstantiation != nullptr ? &pInstantiation->GetPendingData() : nullptr);
    }
    catch (const std::exception& Error)
    {
        LOG_ERROR_MESSAGE("Failed to populate scene root: ", Error.what());
        return RADIENT_STATUS_FAILED;
    }
}

} // namespace Diligent
