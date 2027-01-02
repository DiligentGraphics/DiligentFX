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

#include "TestingEnvironment.hpp"
#include "gtest/gtest.h"

#include "Assets/RadientAssetManagerImpl.hpp"
#include "Assets/RadientMaterialAssetManager.hpp"
#include "Assets/RadientMorphTargetData.hpp"
#include "Assets/RadientMorphTargetSource.hpp"
#include "Render/Tessera/RadientTesseraDrawableCache.hpp"
#include "Scene/RadientSceneImpl.hpp"
#include "Scene/RadientSceneWriterImpl.hpp"
#include "GLTFLoader.hpp"
#include "Math/RadientMath.hpp"
#include "RadientMaterialTestHelpers.hpp"
#include "RadientMathTestHelpers.hpp"
#include "RadientStandardMaterialParameters.h"
#include "RadientTestAssetHelpers.hpp"
#include "ThreadPool.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

IVertexPool* const TestVertexPool = reinterpret_cast<IVertexPool*>(size_t{1});

std::unique_ptr<RadientTesseraMaterialCache> MakeDrawableMaterialCache(PBR_Renderer::PSO_FLAGS EnabledFlags = PBR_Renderer::PSO_FLAG_NONE);
RADIENT_STATUS                               PrepareDrawableMaterialCache(RadientTesseraMaterialCache& Cache);

RefCntAutoPtr<IRadientMaterialAsset> MakeSurfaceMaterialAsset(
    RadientMaterialAssetManager&  MaterialManager,
    RADIENT_MATERIAL_SURFACE_MODE SurfaceMode = RADIENT_MATERIAL_SURFACE_MODE_OPAQUE,
    Float32                       AlphaCutoff = 0.5f,
    Bool                          DoubleSided = False)
{
    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    const RADIENT_STATUS                 Status = CreateStandardMaterialAsset(
        MaterialManager,
        {},
        [SurfaceMode, AlphaCutoff, DoubleSided](IRadientMaterialDefinitionAsset&,
                                                IRadientMaterialWriter& Writer) -> RADIENT_STATUS {
            RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{
                &Writer, IID_RadientSurfaceMaterialWriter};
            EXPECT_NE(pSurfaceWriter, nullptr);
            if (!pSurfaceWriter)
                return RADIENT_STATUS_INVALID_OPERATION;

            RADIENT_STATUS InitializeStatus = pSurfaceWriter->SetSurfaceMode(SurfaceMode);
            if (RADIENT_SUCCEEDED(InitializeStatus))
                InitializeStatus = pSurfaceWriter->SetAlphaCutoff(AlphaCutoff);
            if (RADIENT_SUCCEEDED(InitializeStatus))
                InitializeStatus = pSurfaceWriter->SetDoubleSided(DoubleSided);
            return InitializeStatus;
        },
        pMaterial.GetAddressOfEmpty());
    EXPECT_EQ(Status, RADIENT_STATUS_OK);
    return Status == RADIENT_STATUS_OK ? pMaterial : RefCntAutoPtr<IRadientMaterialAsset>{};
}

RADIENT_STATUS BuildTestDrawableMeshPrimitives(
    const GLTF::Model&                         Model,
    std::vector<RadientDrawableMeshPrimitive>& DrawablePrimitives)
{
    DrawablePrimitives.clear();
    if (Model.Meshes.empty())
        return RADIENT_STATUS_INVALID_ARGUMENT;

    const std::vector<GLTF::Primitive>& Primitives = Model.Meshes[0].Primitives;
    DrawablePrimitives.reserve(Primitives.size());
    for (const GLTF::Primitive& Primitive : Primitives)
    {
        if (Primitive.MaterialId >= Model.Materials.size())
            continue;

        const bool   IsIndexed    = Primitive.HasIndices();
        const Uint32 FirstElement = IsIndexed ? Primitive.FirstIndex : Primitive.FirstVertex;
        const Uint32 ElementCount = IsIndexed ? Primitive.IndexCount : Primitive.VertexCount;
        DrawablePrimitives.push_back(RadientDrawableMeshPrimitive{
            nullptr,
            0,
            IsIndexed,
            FirstElement,
            ElementCount});
    }

    return RADIENT_STATUS_OK;
}

class TestDrawableMeshProvider final : public IRadientDrawableMeshProvider
{
public:
    struct MeshData
    {
        RadientDrawableMesh                                     Mesh;
        std::vector<RefCntAutoPtr<IRadientMaterialAsset>>       Materials;
        std::vector<RadientTesseraMaterialDataMap::ValueHandle> MaterialData;
        RADIENT_STATUS                                          Status = RADIENT_STATUS_INVALID_OPERATION;
    };

    explicit TestDrawableMeshProvider(PBR_Renderer::PSO_FLAGS EnabledFlags = PBR_Renderer::PSO_FLAG_NONE) :
        m_pThreadPool{CreateThreadPool(ThreadPoolCreateInfo{0})},
        m_pMaterialCache{MakeDrawableMaterialCache(EnabledFlags)}
    {}

    void RegisterMesh(IRadientMeshAsset*      pMesh,
                      GLTF::Model&            Model,
                      RADIENT_STATUS          Status,
                      PBR_Renderer::PSO_FLAGS VertexAttribFlags  = PBR_Renderer::PSO_FLAG_NONE,
                      Uint32                  FirstIndexLocation = 7,
                      Uint32                  BaseVertex         = 3,
                      IVertexPool*            pVertexPool        = TestVertexPool)
    {
        MeshData Data;
        Data.Status = Status;
        Data.Mesh.Geometries.push_back(RadientDrawableMeshGeometry{
            pVertexPool,
            nullptr,
            nullptr,
            VertexAttribFlags,
            1u,
            VT_UINT32,
            FirstIndexLocation,
            BaseVertex});

        const RADIENT_STATUS ConvertStatus =
            BuildTestDrawableMeshPrimitives(Model, Data.Mesh.Primitives);
        if (RADIENT_FAILED(ConvertStatus))
        {
            ADD_FAILURE() << "Registered mesh data must reference a valid model";
            return;
        }

        RadientMaterialAssetManagerSharedPtr pMaterialManager = RadientMaterialAssetManager::Create();
        Data.Materials.reserve(Model.Materials.size());
        for (const GLTF::Material& SourceMaterial : Model.Materials)
        {
            static_assert(static_cast<Uint32>(GLTF::Material::ALPHA_MODE_OPAQUE) == RADIENT_MATERIAL_SURFACE_MODE_OPAQUE);
            static_assert(static_cast<Uint32>(GLTF::Material::ALPHA_MODE_MASK) == RADIENT_MATERIAL_SURFACE_MODE_MASKED);
            static_assert(static_cast<Uint32>(GLTF::Material::ALPHA_MODE_BLEND) == RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT);

            RefCntAutoPtr<IRadientMaterialAsset> pMaterial =
                MakeSurfaceMaterialAsset(
                    *pMaterialManager,
                    static_cast<RADIENT_MATERIAL_SURFACE_MODE>(SourceMaterial.Attribs.AlphaMode),
                    SourceMaterial.Attribs.AlphaCutoff,
                    SourceMaterial.DoubleSided ? True : False);
            if (!pMaterial)
            {
                ADD_FAILURE() << "Registered mesh data must use valid material data";
                return;
            }
            Data.Materials.push_back(std::move(pMaterial));
        }

        size_t DrawablePrimitiveIndex = 0;
        for (const GLTF::Primitive& Primitive : Model.Meshes[0].Primitives)
        {
            if (Primitive.MaterialId >= Data.Materials.size())
                continue;

            ASSERT_LT(DrawablePrimitiveIndex, Data.Mesh.Primitives.size());
            Data.Mesh.Primitives[DrawablePrimitiveIndex++].pMaterialAsset = Data.Materials[Primitive.MaterialId];
        }

        Meshes[pMesh] = std::move(Data);
    }

    RADIENT_STATUS SyncScene(RadientTesseraDrawableCache& DrawableCache,
                             const IRadientScene&         Scene)
    {
        // Previous changes have been inspected by the test. Model the geometry
        // pass acknowledging them before the next synchronization.
        DrawableCache.ClearDrawableChanges();

        for (auto& MeshPair : Meshes)
        {
            MeshData& Data = MeshPair.second;
            if (Data.MaterialData.size() < Data.Materials.size())
                Data.MaterialData.resize(Data.Materials.size());

            for (size_t MaterialIndex = 0; MaterialIndex < Data.Materials.size(); ++MaterialIndex)
            {
                if (Data.MaterialData[MaterialIndex])
                    continue;

                RadientTesseraMaterialResolveResult Result =
                    m_pMaterialCache->Resolve(*m_pThreadPool, Data.Materials[MaterialIndex]);
                Data.MaterialData[MaterialIndex] = std::move(Result.Data);
            }
        }

        while (m_pThreadPool->GetQueueSize() != 0)
        {
            const bool TaskProcessed = m_pThreadPool->ProcessTask(0, false);
            VERIFY_EXPR(TaskProcessed);
        }

        const RADIENT_STATUS PrepareStatus = PrepareDrawableMaterialCache(*m_pMaterialCache);
        if (RADIENT_FAILED(PrepareStatus))
            return PrepareStatus;

        const RadientTesseraMaterialResolveContext MaterialContext{*m_pThreadPool, m_pMaterialCache.get()};
        const RADIENT_STATUS                       SceneStatus = DrawableCache.SyncScene(Scene, MaterialContext);
        if (RADIENT_FAILED(SceneStatus))
            return SceneStatus;
        const RADIENT_STATUS MaterialStatus = DrawableCache.SyncMaterialState(*m_pMaterialCache);
        return MaterialStatus == RADIENT_STATUS_OK ? MaterialStatus : SceneStatus;
    }

    void SetMeshStatus(IRadientMeshAsset* pMesh, RADIENT_STATUS Status)
    {
        auto MeshIt = Meshes.find(pMesh);
        ASSERT_NE(MeshIt, Meshes.end());
        if (MeshIt != Meshes.end())
            MeshIt->second.Status = Status;
    }

    void SetPrimitiveMaterialAsset(IRadientMeshAsset*     pMesh,
                                   size_t                 PrimitiveIndex,
                                   IRadientMaterialAsset* pMaterial)
    {
        auto MeshIt = Meshes.find(pMesh);
        ASSERT_NE(MeshIt, Meshes.end());
        if (MeshIt == Meshes.end())
            return;

        ASSERT_LT(PrimitiveIndex, MeshIt->second.Mesh.Primitives.size());
        if (PrimitiveIndex < MeshIt->second.Mesh.Primitives.size())
            MeshIt->second.Mesh.Primitives[PrimitiveIndex].pMaterialAsset = pMaterial;
    }

    RadientDrawableMeshResolveResult GetDrawableMesh(IRadientMeshAsset* pMesh) override final
    {
        ++NumCalls;
        pLastMesh = pMesh;

        const auto MeshIt = Meshes.find(pMesh);
        if (MeshIt == Meshes.end())
        {
            ADD_FAILURE() << "Mesh asset must be registered with the test mesh provider";
            return {};
        }

        const MeshData& MeshData = MeshIt->second;
        if (MeshData.Status != RADIENT_STATUS_OK)
            return {nullptr, MeshData.Status};

        return {&MeshData.Mesh, RADIENT_STATUS_OK};
    }

    RadientTesseraBufferSuballocator& GetJointBuffer() noexcept
    {
        return m_JointBuffer;
    }

    std::unordered_map<IRadientMeshAsset*, MeshData> Meshes;
    IRadientMeshAsset*                               pLastMesh = nullptr;
    Uint32                                           NumCalls  = 0;

private:
    RadientTesseraBufferSuballocator             m_JointBuffer{GetTesseraJointBufferCreateInfo()};
    RefCntAutoPtr<IThreadPool>                   m_pThreadPool;
    std::unique_ptr<RadientTesseraMaterialCache> m_pMaterialCache;
};

class TestMorphMeshAsset final : public TestRadientAssetBase<IRadientMeshAsset, IID_RadientMeshAsset, RADIENT_ASSET_TYPE_MESH>
{
public:
    using TBase = TestRadientAssetBase<IRadientMeshAsset, IID_RadientMeshAsset, RADIENT_ASSET_TYPE_MESH>;

    TestMorphMeshAsset(IReferenceCounters* pRefCounters, const char* URI, Uint64 Version) :
        TBase{pRefCounters, URI, Version}
    {
        for (Uint32 TargetIndex = 0; TargetIndex < m_Targets.size(); ++TargetIndex)
        {
            m_Attributes[TargetIndex].Semantic       = RadientMorphTargetPositionSemantic;
            m_Attributes[TargetIndex].ComponentCount = 3;
            m_Targets[TargetIndex].Name              = TargetIndex == 0 ? "First" : "Second";
            m_Targets[TargetIndex].pAttributes       = &m_Attributes[TargetIndex];
            m_Targets[TargetIndex].AttributeCount    = 1;
            m_Targets[TargetIndex].DefaultWeight     = TargetIndex == 0 ? 0.25f : -0.5f;
        }

        m_Desc.pMorphTargets    = m_Targets.data();
        m_Desc.MorphTargetCount = static_cast<Uint32>(m_Targets.size());
    }

    virtual const RadientMeshAssetDesc& DILIGENT_CALL_TYPE GetDesc() const override final
    {
        return m_Desc;
    }

    virtual RADIENT_STATUS DILIGENT_CALL_TYPE CreateMorphTargetWeights(IRadientMorphTargetWeights** ppWeights) override final
    {
        return CreateRadientMorphTargetWeights(this, m_Desc, ppWeights);
    }

    std::unique_ptr<RadientMorphTargetData> CreateGeometryData(Uint32 VertexCount) const
    {
        const std::vector<Float32>                  Deltas(size_t{VertexCount} * 3);
        const RefCntAutoPtr<IRadientDataBlob>       pDeltaBlob = MakeTestDataBlob(Deltas.data(), Deltas.size() * sizeof(Float32));
        const RadientMorphTargetAttributeCreateInfo AttributeData{pDeltaBlob};
        std::array<RadientMorphTargetCreateInfo, 2> Targets{};
        for (size_t Index = 0; Index < Targets.size(); ++Index)
        {
            Targets[Index].Desc           = m_Targets[Index];
            Targets[Index].pAttributeData = &AttributeData;
        }
        const RadientMorphTargetSource Source{Targets.data(), static_cast<Uint32>(Targets.size()), VertexCount};
        EXPECT_EQ(Source.GetStatus(), RADIENT_STATUS_OK);
        return std::make_unique<RadientMorphTargetData>(Source);
    }

private:
    std::array<RadientMorphTargetAttributeDesc, 2> m_Attributes{};
    std::array<RadientMorphTargetDesc, 2>          m_Targets{};
    RadientMeshAssetDesc                           m_Desc{};
};

GLTF::Primitive MakePrimitive(Uint32 FirstIndex,
                              Uint32 IndexCount,
                              Uint32 FirstVertex,
                              Uint32 VertexCount,
                              Uint32 MaterialId)
{
    return GLTF::Primitive{
        FirstIndex,
        IndexCount,
        FirstVertex,
        VertexCount,
        MaterialId,
        float3{-1.f, -1.f, -1.f},
        float3{+1.f, +1.f, +1.f}};
}

void InitTestModel(GLTF::Model& Model)
{
    Model.Materials.resize(3);
    Model.Materials[0].Attribs.AlphaMode = GLTF::Material::ALPHA_MODE_OPAQUE;
    Model.Materials[1].Attribs.AlphaMode = GLTF::Material::ALPHA_MODE_MASK;
    Model.Materials[2].Attribs.AlphaMode = GLTF::Material::ALPHA_MODE_BLEND;

    Model.Meshes.resize(1);
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(0, 3, 0, 0, 0));
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(0, 0, 12, 4, 0));
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(3, 6, 0, 0, 1));
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(0, 0, 16, 5, 1));
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(9, 12, 0, 0, 2));
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(0, 0, 21, 6, 2));
}

void InitSinglePrimitiveTestModel(GLTF::Model& Model, Uint32 FirstIndex = 0)
{
    Model.Materials.resize(1);
    Model.Meshes.resize(1);
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(FirstIndex, 3, 0, 0, 0));
}

RefCntAutoPtr<IRadientMaterialAsset> RegisterMeshWithGlassOverride(TestDrawableMeshProvider& MeshProvider, IRadientMeshAsset* pMesh)
{
    GLTF::Model Model;
    InitSinglePrimitiveTestModel(Model);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);

    RadientMaterialAssetManagerSharedPtr        pManager = RadientMaterialAssetManager::Create();
    RadientStandardMaterialDefinitionCreateInfo DefinitionCI;
    DefinitionCI.Features = RADIENT_SURFACE_MATERIAL_FEATURE_FLAG_TRANSMISSION;
    RefCntAutoPtr<IRadientMaterialAsset> pGlass;
    EXPECT_EQ(CreateStandardMaterialAsset(*pManager, DefinitionCI, &pGlass), RADIENT_STATUS_OK);
    MeshProvider.Meshes.at(pMesh).Materials.push_back(pGlass);
    return pGlass;
}

void InitAlternateTestModel(GLTF::Model& Model)
{
    Model.Materials.resize(3);
    Model.Materials[0].Attribs.AlphaMode = GLTF::Material::ALPHA_MODE_OPAQUE;
    Model.Materials[1].Attribs.AlphaMode = GLTF::Material::ALPHA_MODE_MASK;
    Model.Materials[2].Attribs.AlphaMode = GLTF::Material::ALPHA_MODE_BLEND;

    Model.Meshes.resize(1);
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(40, 5, 0, 0, 0));
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(0, 0, 60, 7, 1));
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(45, 8, 0, 0, 2));
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(0, 0, 67, 9, 2));
}

void InitFilteredPrimitiveTestModel(GLTF::Model& Model)
{
    Model.Materials.resize(3);
    Model.Materials[0].Attribs.AlphaMode = GLTF::Material::ALPHA_MODE_OPAQUE;
    Model.Materials[1].Attribs.AlphaMode = GLTF::Material::ALPHA_MODE_MASK;
    Model.Materials[2].Attribs.AlphaMode = GLTF::Material::ALPHA_MODE_BLEND;

    Model.Meshes.resize(1);
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(30, 4, 0, 0, 0));
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(0, 0, 50, 6, 1));
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(34, 0, 0, 0, 2));
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(0, 0, 56, 0, 2));
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(40, 5, 0, 0, 9));
}

RadientEntityID AddRenderableEntity(IRadientSceneWriter& Writer,
                                    IRadientMeshAsset*   pMesh,
                                    RadientEntityID      Parent = InvalidRadientEntityID)
{
    RadientEntityID Entity = InvalidRadientEntityID;

    RadientEntityDesc Desc;
    Desc.Parent = Parent;

    EXPECT_EQ(Writer.CreateEntity(Desc, Entity), RADIENT_STATUS_OK);
    EXPECT_NE(Entity, InvalidRadientEntityID);

    RadientMeshComponent Mesh{};
    Mesh.pMesh = pMesh;
    EXPECT_EQ(Writer.SetMesh(Entity, Mesh), RADIENT_STATUS_OK);
    EXPECT_EQ(Writer.SetMeshRenderer(Entity, {}), RADIENT_STATUS_OK);
    EXPECT_EQ(Writer.CommitChanges(), RADIENT_STATUS_OK);

    return Entity;
}

struct TestSkinningObjects
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager;
    RefCntAutoPtr<IRadientSkeletonAsset>   pSkeleton;
    RefCntAutoPtr<IRadientSkinAsset>       pSkin;
    RefCntAutoPtr<IRadientSkeletonPose>    pPose;
};

TestSkinningObjects CreateTestSkinningObjects()
{
    TestSkinningObjects Objects;
    Objects.pAssetManager = RadientAssetManagerImpl::Create({});
    EXPECT_NE(Objects.pAssetManager, nullptr);
    if (!Objects.pAssetManager)
        return Objects;

    RadientSkeletonJointDesc SkeletonJoint;
    RadientSkeletonDesc      SkeletonDesc;
    SkeletonDesc.Name       = "Drawable cache skeleton";
    SkeletonDesc.pJoints    = &SkeletonJoint;
    SkeletonDesc.JointCount = 1;
    EXPECT_EQ(Objects.pAssetManager->CreateSkeleton(
                  SkeletonDesc, Objects.pSkeleton.GetAddressOfEmpty()),
              RADIENT_STATUS_OK);
    if (!Objects.pSkeleton)
        return Objects;

    RadientSkinJointBindingDesc SkinJoint;
    SkinJoint.SkeletonJointIndex = 0;
    RadientSkinDesc SkinDesc;
    SkinDesc.Name       = "Drawable cache skin";
    SkinDesc.pSkeleton  = Objects.pSkeleton;
    SkinDesc.pJoints    = &SkinJoint;
    SkinDesc.JointCount = 1;
    EXPECT_EQ(Objects.pAssetManager->CreateSkin(
                  SkinDesc, Objects.pSkin.GetAddressOfEmpty()),
              RADIENT_STATUS_OK);
    if (!Objects.pSkin)
        return Objects;

    EXPECT_EQ(Objects.pSkeleton->CreatePose(Objects.pPose.GetAddressOfEmpty()),
              RADIENT_STATUS_OK);
    return Objects;
}

void ExpectDrawableChangeCounts(const RadientTesseraDrawableCache& Cache,
                                size_t                             ExpectedAdded,
                                size_t                             ExpectedRemoved,
                                size_t                             ExpectedUpdated)
{
    size_t Added   = 0;
    size_t Removed = 0;
    size_t Updated = 0;

    for (const RadientDrawableChange& Change : Cache.GetDrawableChanges())
    {
        switch (Change.Type)
        {
            case RadientDrawableChangeType::Added:
                ++Added;
                break;

            case RadientDrawableChangeType::Removed:
                ++Removed;
                break;

            case RadientDrawableChangeType::Updated:
                ++Updated;
                break;
        }
    }

    EXPECT_EQ(Added, ExpectedAdded);
    EXPECT_EQ(Removed, ExpectedRemoved);
    EXPECT_EQ(Updated, ExpectedUpdated);
}

void ExpectLightChangeCounts(const RadientTesseraDrawableCache& Cache,
                             size_t                             ExpectedAdded,
                             size_t                             ExpectedRemoved,
                             size_t                             ExpectedUpdated)
{
    size_t Added   = 0;
    size_t Removed = 0;
    size_t Updated = 0;

    for (const RadientLightChange& Change : Cache.GetLightChanges())
    {
        switch (Change.Change)
        {
            case RadientLightChangeType::Added:
                ++Added;
                break;

            case RadientLightChangeType::Removed:
                ++Removed;
                break;

            case RadientLightChangeType::Updated:
                ++Updated;
                break;
        }
    }

    EXPECT_EQ(Added, ExpectedAdded);
    EXPECT_EQ(Removed, ExpectedRemoved);
    EXPECT_EQ(Updated, ExpectedUpdated);
}

RadientEntityID AddLightEntity(IRadientSceneWriter&         Writer,
                               const RadientLightComponent& Light,
                               RadientEntityID              Parent = InvalidRadientEntityID)
{
    RadientEntityID Entity = InvalidRadientEntityID;

    RadientEntityDesc Desc;
    Desc.Parent = Parent;

    EXPECT_EQ(Writer.CreateEntity(Desc, Entity), RADIENT_STATUS_OK);
    EXPECT_NE(Entity, InvalidRadientEntityID);
    EXPECT_EQ(Writer.SetLight(Entity, Light), RADIENT_STATUS_OK);
    EXPECT_EQ(Writer.CommitChanges(), RADIENT_STATUS_OK);

    return Entity;
}

const RadientLightItem* FindLightItem(const RadientLightList& LightList,
                                      RadientEntityID         Entity)
{
    const RadientLightList::ItemListType& Items = LightList.GetItems();

    const auto It = std::find_if(Items.begin(), Items.end(),
                                 [Entity](const RadientLightItem& Item) {
                                     return Item.Entity == Entity;
                                 });
    return It != Items.end() ? &*It : nullptr;
}

RadientEntityID AddReadyRenderableEntity(TestDrawableMeshProvider&    MeshProvider,
                                         RadientTesseraDrawableCache& DrawableCache,
                                         RadientSceneImpl&            Scene,
                                         IRadientSceneWriter&         Writer,
                                         IRadientMeshAsset*           pMesh,
                                         RadientEntityID              Parent = InvalidRadientEntityID)
{
    const RadientEntityID Entity = AddRenderableEntity(Writer, pMesh, Parent);
    EXPECT_NE(Entity, InvalidRadientEntityID);

    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_OK);
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, Scene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 1u);
    ExpectDrawableChangeCounts(DrawableCache, 6u, 0u, 0u);
    Scene.ClearPendingRenderChanges();

    return Entity;
}

RadientDrawListType GetExpectedDrawListType(GLTF::Material::ALPHA_MODE AlphaMode)
{
    switch (AlphaMode)
    {
        case GLTF::Material::ALPHA_MODE_OPAQUE: return RadientDrawListType::Opaque;
        case GLTF::Material::ALPHA_MODE_MASK: return RadientDrawListType::Masked;
        case GLTF::Material::ALPHA_MODE_BLEND: return RadientDrawListType::Transparent;
        default:
            ADD_FAILURE() << "Unexpected alpha mode";
            return RadientDrawListType::Opaque;
    }
}

bool DrawableSlotMatchesPrimitive(const RadientDrawableSlot& Slot,
                                  const GLTF::Model&         Model,
                                  const GLTF::Primitive&     Primitive,
                                  RadientEntityID            Entity,
                                  GLTF::Material::ALPHA_MODE AlphaMode,
                                  PBR_Renderer::PSO_FLAGS    VertexAttribFlags  = PBR_Renderer::PSO_FLAG_NONE,
                                  Uint32                     FirstIndexLocation = 7,
                                  Uint32                     BaseVertex         = 3)
{
    const bool IsIndexed = Primitive.HasIndices();

    return Slot.Entity == Entity &&
        Slot.IsValid() &&
        Slot.IsInDrawList() &&
        Slot.IsIndexed == IsIndexed &&
        Slot.IndexType == VT_UINT32 &&
        Slot.DrawListType == GetExpectedDrawListType(AlphaMode) &&
        Slot.VertexAttribFlags == VertexAttribFlags &&
        Slot.FirstIndexLocation == FirstIndexLocation &&
        Slot.BaseVertex == BaseVertex &&
        Slot.FirstElement == (IsIndexed ? Primitive.FirstIndex : Primitive.FirstVertex) &&
        Slot.ElementCount == (IsIndexed ? Primitive.IndexCount : Primitive.VertexCount);
}

void ExpectDrawListMatchesPrimitives(const RadientTesseraDrawableCache&  Cache,
                                     const GLTF::Model&                  Model,
                                     const std::vector<RadientEntityID>& Entities,
                                     GLTF::Material::ALPHA_MODE          AlphaMode,
                                     PBR_Renderer::PSO_FLAGS             VertexAttribFlags  = PBR_Renderer::PSO_FLAG_NONE,
                                     Uint32                              FirstIndexLocation = 7,
                                     Uint32                              BaseVertex         = 3)
{
    const RadientDrawList::ItemListType& Items =
        Cache.GetDrawList(GetExpectedDrawListType(AlphaMode)).GetItems();

    struct ExpectedDrawable
    {
        RadientEntityID        Entity     = InvalidRadientEntityID;
        const GLTF::Primitive* pPrimitive = nullptr;
    };

    std::vector<ExpectedDrawable> ExpectedDrawables;
    for (const RadientEntityID Entity : Entities)
    {
        for (const GLTF::Primitive& Primitive : Model.Meshes[0].Primitives)
        {
            if (Primitive.MaterialId >= Model.Materials.size())
                continue;

            const bool   IsIndexed    = Primitive.HasIndices();
            const Uint32 ElementCount = IsIndexed ? Primitive.IndexCount : Primitive.VertexCount;
            if (ElementCount == 0)
                continue;

            const GLTF::Material& Material = Model.Materials[Primitive.MaterialId];
            if (Material.Attribs.AlphaMode != AlphaMode)
                continue;

            ExpectedDrawables.push_back({Entity, &Primitive});
        }
    }

    EXPECT_EQ(Items.size(), ExpectedDrawables.size());

    for (size_t ItemIndex = 0; ItemIndex < Items.size(); ++ItemIndex)
    {
        const RadientDrawableSlot* pSlot = Cache.GetDrawableSlot(Items[ItemIndex].DrawableID);
        ASSERT_NE(pSlot, nullptr);
        EXPECT_EQ(pSlot->DrawListIndex, ItemIndex);

        const auto ExpectedIt = std::find_if(ExpectedDrawables.begin(), ExpectedDrawables.end(),
                                             [&](const ExpectedDrawable& Expected) {
                                                 return Expected.pPrimitive != nullptr &&
                                                     DrawableSlotMatchesPrimitive(*pSlot, Model, *Expected.pPrimitive, Expected.Entity, AlphaMode, VertexAttribFlags, FirstIndexLocation, BaseVertex);
                                             });
        EXPECT_NE(ExpectedIt, ExpectedDrawables.end());
        if (ExpectedIt != ExpectedDrawables.end())
            ExpectedDrawables.erase(ExpectedIt);
    }

    EXPECT_TRUE(ExpectedDrawables.empty());
}

void ExpectDrawListsForEntities(const RadientTesseraDrawableCache&  Cache,
                                const GLTF::Model&                  Model,
                                const std::vector<RadientEntityID>& Entities,
                                PBR_Renderer::PSO_FLAGS             VertexAttribFlags  = PBR_Renderer::PSO_FLAG_NONE,
                                Uint32                              FirstIndexLocation = 7,
                                Uint32                              BaseVertex         = 3)
{
    ExpectDrawListMatchesPrimitives(Cache, Model, Entities, GLTF::Material::ALPHA_MODE_OPAQUE, VertexAttribFlags, FirstIndexLocation, BaseVertex);
    ExpectDrawListMatchesPrimitives(Cache, Model, Entities, GLTF::Material::ALPHA_MODE_MASK, VertexAttribFlags, FirstIndexLocation, BaseVertex);
    ExpectDrawListMatchesPrimitives(Cache, Model, Entities, GLTF::Material::ALPHA_MODE_BLEND, VertexAttribFlags, FirstIndexLocation, BaseVertex);
}

const RadientDrawableSlot* GetFirstDrawableSlot(const RadientTesseraDrawableCache& Cache)
{
    const RadientDrawList::ItemListType& Items =
        Cache.GetDrawList(RadientDrawListType::Opaque).GetItems();
    EXPECT_FALSE(Items.empty());
    if (Items.empty())
        return nullptr;

    return Cache.GetDrawableSlot(Items.front().DrawableID);
}

std::vector<const RadientDrawableSlot*> GetDrawableSlotsForEntity(
    const RadientTesseraDrawableCache& Cache,
    RadientEntityID                    Entity)
{
    std::vector<const RadientDrawableSlot*> Slots;
    for (size_t Index = 0; Index < static_cast<size_t>(RadientDrawListType::Count); ++Index)
    {
        const RadientDrawList::ItemListType& Items = Cache.GetDrawList(static_cast<RadientDrawListType>(Index)).GetItems();
        for (const RadientDrawItem& Item : Items)
        {
            const RadientDrawableSlot* pSlot = Cache.GetDrawableSlot(Item.DrawableID);
            if (pSlot != nullptr && pSlot->Entity == Entity)
                Slots.push_back(pSlot);
        }
    }
    return Slots;
}

// Match consecutive mesh primitives by their original indices and draw ranges
// in the expected materials' alpha draw lists.
void ExpectPrimitiveMaterials(const RadientTesseraDrawableCache&        Cache,
                              const GLTF::Model&                        Model,
                              const TestDrawableMeshProvider::MeshData& Mesh,
                              RadientEntityID                           Entity,
                              std::initializer_list<Uint32>             MaterialIds,
                              Uint32                                    FirstPrimitive = 0)
{
    ASSERT_EQ(GetDrawableSlotsForEntity(Cache, Entity).size(), MaterialIds.size());
    Uint32 PrimitiveIndex = FirstPrimitive;
    for (Uint32 MaterialId : MaterialIds)
    {
        SCOPED_TRACE(PrimitiveIndex);
        const GLTF::Primitive&               Primitive = Model.Meshes[0].Primitives[PrimitiveIndex];
        const GLTF::Material::ALPHA_MODE     AlphaMode = static_cast<GLTF::Material::ALPHA_MODE>(Model.Materials[MaterialId].Attribs.AlphaMode);
        const RadientDrawList::ItemListType& Items =
            Cache.GetDrawList(GetExpectedDrawListType(AlphaMode)).GetItems();
        const auto It = std::find_if(Items.begin(), Items.end(), [&](const RadientDrawItem& Item) {
            const RadientDrawableSlot* pSlot = Cache.GetDrawableSlot(Item.DrawableID);
            return pSlot != nullptr && pSlot->PrimitiveIndex == PrimitiveIndex &&
                DrawableSlotMatchesPrimitive(*pSlot, Model, Primitive, Entity, AlphaMode);
        });
        ASSERT_NE(It, Items.end());
        EXPECT_EQ(Cache.GetDrawableSlot(It->DrawableID)->MaterialData.Get(), Mesh.MaterialData[MaterialId].Get());
        ++PrimitiveIndex;
    }
}

void ExpectCachedSceneReferences(const RadientTesseraDrawableCache& Cache,
                                 const RadientSceneImpl&            Scene)
{
    EXPECT_EQ(Scene.GetState().EnumerateRenderableMeshes(
                  [&](const RadientSceneState::RenderableMesh& Mesh) {
                      const std::vector<const RadientDrawableSlot*> Slots = GetDrawableSlotsForEntity(Cache, Mesh.Entity);
                      ASSERT_FALSE(Slots.empty());
                      for (const RadientDrawableSlot* pSlot : Slots)
                      {
                          EXPECT_EQ(pSlot->pWorldMatrix, &Mesh.WorldMatrix);
                          EXPECT_EQ(pSlot->pEffectiveVisible, &Mesh.EffectiveVisible);
                          EXPECT_EQ(pSlot->pRenderer, &Mesh.Renderer);
                      }
                  }),
              RADIENT_STATUS_OK);
    EXPECT_EQ(Scene.GetState().EnumerateRenderableLights(
                  [&](const RadientSceneState::RenderableLight& Light) {
                      const RadientLightItem* pItem = FindLightItem(Cache.GetLightList(Light.Light.Type), Light.Entity);
                      ASSERT_NE(pItem, nullptr);
                      EXPECT_EQ(pItem->pLight, &Light.Light);
                      EXPECT_EQ(pItem->pWorldMatrix, &Light.WorldMatrix);
                      EXPECT_EQ(pItem->pEffectiveVisible, &Light.EffectiveVisible);
                  }),
              RADIENT_STATUS_OK);
}

const RadientDrawableSlot* FindDrawableSlotByFirstElement(const RadientTesseraDrawableCache& Cache,
                                                          GLTF::Material::ALPHA_MODE         AlphaMode,
                                                          Uint32                             FirstElement)
{
    const RadientDrawList::ItemListType& Items =
        Cache.GetDrawList(GetExpectedDrawListType(AlphaMode)).GetItems();
    for (const RadientDrawItem& Item : Items)
    {
        const RadientDrawableSlot* pSlot = Cache.GetDrawableSlot(Item.DrawableID);
        if (pSlot != nullptr && pSlot->FirstElement == FirstElement)
            return pSlot;
    }

    return nullptr;
}

RadientMaterialTextureSRBSlot MakeMaterialTextureBinding(
    Int32                  ResourceId,
    TEXTURE_FORMAT         ViewFormat = TEX_FORMAT_RGBA8_UNORM,
    RadientTextureViewType ViewType   = RadientTextureViewType::Linear)
{
    RadientMaterialTextureSRBSlot Binding;
    Binding.pTexture        = Testing::MakeTestTextureAsset();
    Binding.ViewType        = ViewType;
    Binding.BindingIdentity = {ResourceId, ViewFormat};
    return Binding;
}

RadientMaterialDefaultTextureBindings MakeMaterialDefaultTextureBindings()
{
    RadientMaterialDefaultTextureBindings Bindings;
    Bindings.WhiteLinear  = MakeMaterialTextureBinding(100);
    Bindings.WhiteSRGB    = MakeMaterialTextureBinding(101, TEX_FORMAT_RGBA8_UNORM_SRGB, RadientTextureViewType::SRGB);
    Bindings.BlackSRGB    = MakeMaterialTextureBinding(102, TEX_FORMAT_RGBA8_UNORM_SRGB, RadientTextureViewType::SRGB);
    Bindings.Normal       = MakeMaterialTextureBinding(103);
    Bindings.PhysicalDesc = MakeMaterialTextureBinding(104);
    return Bindings;
}

std::unique_ptr<RadientTesseraMaterialCache> MakeDrawableMaterialCache(PBR_Renderer::PSO_FLAGS EnabledFlags)
{
    RadientTesseraMaterialCache::CreateInfo CI;
    CI.MaterialTextureSlotCount      = 8;
    CI.EnabledMaterialPSOFlags       = EnabledFlags;
    CI.DefaultTextures               = MakeMaterialDefaultTextureBindings();
    CI.ConstantBufferOffsetAlignment = 256;
    CI.MaxMaterialAttribsSize        = 4096;
    return std::make_unique<RadientTesseraMaterialCache>(CI);
}

RefCntAutoPtr<IRadientMaterialAsset> MakeRenderableMaterialAsset()
{
    RadientMaterialAssetManagerSharedPtr pMaterialManager = RadientMaterialAssetManager::Create();
    EXPECT_NE(pMaterialManager, nullptr);
    return pMaterialManager ? MakeSurfaceMaterialAsset(*pMaterialManager) :
                              RefCntAutoPtr<IRadientMaterialAsset>{};
}

RADIENT_STATUS PrepareDrawableMaterialCache(RadientTesseraMaterialCache& Cache)
{
    // The synthetic SRB makes every CPU material record immediately visible.
    return Cache.Prepare(
        1,
        0,
        ~Uint64{0},
        [](const RadientMaterialTextureSRBSlot& Binding) {
            return RadientMaterialTextureSRVResolveResult{
                RADIENT_STATUS_OK,
                reinterpret_cast<ITextureView*>(static_cast<uintptr_t>(Binding.BindingIdentity.StandaloneResourceId)),
            };
        },
        [](ITextureView* const*, Uint32) {
            return Testing::MakeTestShaderResourceBinding();
        });
}

} // namespace

TEST(RadientTesseraDrawableCacheTest, SyncEmptyScene)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    // Empty scenes have no renderable meshes, so synchronization should not ask
    // the mesh provider for drawable data.
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);

    // The drawable cache should remain completely empty.
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    EXPECT_TRUE(DrawableCache.GetDrawList(RadientDrawListType::Opaque).IsEmpty());
    EXPECT_TRUE(DrawableCache.GetDrawList(RadientDrawListType::Masked).IsEmpty());
    EXPECT_TRUE(DrawableCache.GetDrawList(RadientDrawListType::Transparent).IsEmpty());
    EXPECT_TRUE(DrawableCache.GetLightList().IsEmpty());
    EXPECT_EQ(DrawableCache.PrepareSkinningData(1), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(DrawableCache.PrepareMorphTargetData(1), RADIENT_STATUS_NO_CHANGE);

    // The cache revision marker should match the empty scene.
    EXPECT_EQ(DrawableCache.GetSceneRevisions(), pScene->GetSceneRevisions());

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-test", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_PENDING);
    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    // The first scene sync sees the renderable, but the provider reports that
    // mesh data is still pending. The cache should only queue retry work.
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_GT(MeshProvider.NumCalls, 0u);
    EXPECT_EQ(MeshProvider.pLastMesh, pMesh);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    pScene->ClearPendingRenderChanges();

    // The next sync has no new scene changes, but pending mesh resolution now
    // succeeds and expands the renderable into one drawable per primitive.
    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_OK);
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 1u);
    EXPECT_EQ(DrawableCache.GetDrawableChanges().size(), 6u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Opaque).GetItemCount(), 2u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Masked).GetItemCount(), 2u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Transparent).GetItemCount(), 2u);
    EXPECT_FALSE(DrawableCache.GetDrawLists().IsEmpty());
    EXPECT_EQ(DrawableCache.PrepareMorphTargetData(2), RADIENT_STATUS_NO_CHANGE);
    ExpectDrawListMatchesPrimitives(DrawableCache, Model, {Entity}, GLTF::Material::ALPHA_MODE_OPAQUE);
    ExpectDrawListMatchesPrimitives(DrawableCache, Model, {Entity}, GLTF::Material::ALPHA_MODE_MASK);
    ExpectDrawListMatchesPrimitives(DrawableCache, Model, {Entity}, GLTF::Material::ALPHA_MODE_BLEND);

    for (const RadientDrawableChange& Change : DrawableCache.GetDrawableChanges())
    {
        EXPECT_EQ(Change.Type, RadientDrawableChangeType::Added);

        const RadientDrawableSlot* pSlot = DrawableCache.GetDrawableSlot(Change.DrawableID);
        ASSERT_NE(pSlot, nullptr);
        EXPECT_EQ(pSlot->Entity, Entity);
        EXPECT_TRUE(pSlot->IsValid());
        EXPECT_TRUE(pSlot->IsInDrawList());
    }

    // Removing the scene renderable should remove all drawables from every list.
    EXPECT_EQ(pWriter->DestroyEntity(Entity), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.GetDrawableChanges().size(), 6u);
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    EXPECT_TRUE(DrawableCache.GetDrawList(RadientDrawListType::Opaque).IsEmpty());
    EXPECT_TRUE(DrawableCache.GetDrawList(RadientDrawListType::Masked).IsEmpty());
    EXPECT_TRUE(DrawableCache.GetDrawList(RadientDrawListType::Transparent).IsEmpty());

    for (const RadientDrawableChange& Change : DrawableCache.GetDrawableChanges())
        EXPECT_EQ(Change.Type, RadientDrawableChangeType::Removed);

    pScene->ClearPendingRenderChanges();
}

// Failed frame preparation leaves changes unconsumed. They must survive later
// synchronizations, including removal and reuse of the same drawable slot.
TEST(RadientTesseraDrawableCacheTest, RetainsDrawableChangesUntilConsumed)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();
    ASSERT_NE(pScene, nullptr);

    RefCntAutoPtr<IThreadPool>                   pThreadPool    = CreateThreadPool(ThreadPoolCreateInfo{0});
    std::unique_ptr<RadientTesseraMaterialCache> pMaterialCache = MakeDrawableMaterialCache();
    ASSERT_NE(pThreadPool, nullptr);
    const RadientTesseraMaterialResolveContext MaterialContext{*pThreadPool, pMaterialCache.get()};

    GLTF::Model Model;
    InitSinglePrimitiveTestModel(Model);
    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://unconsumed-drawable-changes", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
    const RadientTesseraMaterialResolveResult Material =
        pMaterialCache->Resolve(*pThreadPool, MeshProvider.Meshes.at(pMesh).Materials[0]);
    ASSERT_TRUE(Material.Data);
    ASSERT_TRUE(pThreadPool->ProcessTask(0, false));
    ASSERT_EQ(PrepareDrawableMaterialCache(*pMaterialCache), RADIENT_STATUS_OK);

    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_NE(Entity, InvalidRadientEntityID);
    ASSERT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    ASSERT_EQ(DrawableCache.GetDrawableChanges().size(), 1u);
    const RadientDrawableID DrawableID = DrawableCache.GetDrawableChanges()[0].DrawableID;
    pScene->ClearPendingRenderChanges();

    // Use the cache directly: the provider's helper acknowledges prior changes.
    EXPECT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_NO_CHANGE);
    ExpectDrawableChangeCounts(DrawableCache, 1u, 0u, 0u);

    ASSERT_EQ(pWriter->DestroyEntity(Entity), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    ExpectDrawableChangeCounts(DrawableCache, 1u, 1u, 0u);
    EXPECT_EQ(DrawableCache.GetDrawableSlot(DrawableID), nullptr);
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    pScene->ClearPendingRenderChanges();

    const RadientEntityID Replacement = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_NE(Replacement, InvalidRadientEntityID);
    ASSERT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    const std::vector<RadientDrawableChange>& Changes = DrawableCache.GetDrawableChanges();
    ASSERT_EQ(Changes.size(), 3u);
    EXPECT_EQ(Changes[0].Type, RadientDrawableChangeType::Added);
    EXPECT_EQ(Changes[1].Type, RadientDrawableChangeType::Removed);
    EXPECT_EQ(Changes[2].Type, RadientDrawableChangeType::Added);
    for (const RadientDrawableChange& Change : Changes)
        EXPECT_EQ(Change.DrawableID, DrawableID);
    const RadientDrawableSlot* pSlot = DrawableCache.GetDrawableSlot(DrawableID);
    ASSERT_NE(pSlot, nullptr);
    EXPECT_EQ(pSlot->Entity, Replacement);
    pScene->ClearPendingRenderChanges();

    DrawableCache.ClearDrawableChanges();
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_NO_CHANGE);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
}

TEST(RadientTesseraDrawableCacheTest, DetectsClearedRenderableMeshChangesBeforeSync)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-cleared-mesh-changes", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);

    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_NO_CHANGE);

    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    // Clearing pending changes before the drawable cache consumes them makes
    // incremental sync unsafe: the scene revision changed, but the delta log is gone.
    pScene->ClearPendingRenderChanges();

    {
        TestingEnvironment::ErrorScope ExpectedErrors{
            "Failed to sync Radient drawable cache: renderable mesh changes were cleared before the cache consumed them"};
        EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_INVALID_OPERATION);
    }
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
}

TEST(RadientTesseraDrawableCacheTest, DetectsClearedRenderableLightChangesBeforeSync)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);

    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_NO_CHANGE);

    RadientLightComponent Light;
    Light.Type      = RADIENT_LIGHT_TYPE_POINT;
    Light.Intensity = 2.f;

    const RadientEntityID Entity = AddLightEntity(*pWriter, Light);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    // Clearing pending changes before the drawable cache consumes them makes
    // incremental light-list sync unsafe.
    pScene->ClearPendingRenderChanges();

    {
        TestingEnvironment::ErrorScope ExpectedErrors{
            "Failed to sync Radient drawable cache: renderable light changes were cleared before the cache consumed them"};
        EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_INVALID_OPERATION);
    }
    EXPECT_TRUE(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT).IsEmpty());
    EXPECT_TRUE(DrawableCache.GetLightChanges().empty());
}

TEST(RadientTesseraDrawableCacheTest, PrimitiveGeometryIndexSelectsDrawableGeometry)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    Model.Materials.resize(1);
    Model.Materials[0].Attribs.AlphaMode = GLTF::Material::ALPHA_MODE_OPAQUE;
    Model.Meshes.resize(1);
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(0, 3, 0, 0, 0));
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(3, 3, 0, 0, 0));

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-geometry-index", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);

    auto MeshIt = MeshProvider.Meshes.find(pMesh.RawPtr());
    ASSERT_NE(MeshIt, MeshProvider.Meshes.end());

    // The same drawable mesh may contain primitives backed by different GPU
    // geometry records. The cache must copy draw-state from the primitive's
    // selected geometry, not from a mesh-wide vertex/index allocation.
    RadientDrawableMesh& Mesh = MeshIt->second.Mesh;
    ASSERT_EQ(Mesh.Geometries.size(), 1u);
    ASSERT_EQ(Mesh.Primitives.size(), 2u);

    IVertexPool* const         Geometry0Pool           = reinterpret_cast<IVertexPool*>(size_t{11});
    IVertexPool* const         Geometry1Pool           = reinterpret_cast<IVertexPool*>(size_t{22});
    IBufferSuballocator* const Geometry0IndexAllocator = reinterpret_cast<IBufferSuballocator*>(size_t{33});
    IBufferSuballocator* const Geometry1IndexAllocator = reinterpret_cast<IBufferSuballocator*>(size_t{44});

    Mesh.Geometries[0] = RadientDrawableMeshGeometry{
        Geometry0Pool,
        Geometry0IndexAllocator,
        nullptr,
        PBR_Renderer::PSO_FLAG_USE_VERTEX_NORMALS,
        1u,
        VT_UINT16,
        17,
        5};
    Mesh.Geometries.push_back(RadientDrawableMeshGeometry{
        Geometry1Pool,
        Geometry1IndexAllocator,
        nullptr,
        PBR_Renderer::PSO_FLAG_USE_VERTEX_COLORS,
        1u | 8u,
        VT_UINT32,
        29,
        8});

    Mesh.Primitives[0].GeometryIndex = 0;
    Mesh.Primitives[1].GeometryIndex = 1;

    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    ExpectDrawableChangeCounts(DrawableCache, 2u, 0u, 0u);
    ASSERT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Opaque).GetItemCount(), 2u);

    const RadientDrawableSlot* pGeometry0Slot =
        FindDrawableSlotByFirstElement(DrawableCache, GLTF::Material::ALPHA_MODE_OPAQUE, 0);
    ASSERT_NE(pGeometry0Slot, nullptr);
    EXPECT_EQ(pGeometry0Slot->Entity, Entity);
    EXPECT_EQ(pGeometry0Slot->pVertexPool, Geometry0Pool);
    EXPECT_EQ(pGeometry0Slot->pIndexAllocator, Geometry0IndexAllocator);
    EXPECT_EQ(pGeometry0Slot->VertexBufferMask, 1u);
    EXPECT_EQ(pGeometry0Slot->VertexAttribFlags, PBR_Renderer::PSO_FLAG_USE_VERTEX_NORMALS);
    EXPECT_EQ(pGeometry0Slot->IndexType, VT_UINT16);
    EXPECT_EQ(pGeometry0Slot->FirstIndexLocation, 17u);
    EXPECT_EQ(pGeometry0Slot->BaseVertex, 5u);
    EXPECT_EQ(pGeometry0Slot->ElementCount, 3u);

    const RadientDrawableSlot* pGeometry1Slot =
        FindDrawableSlotByFirstElement(DrawableCache, GLTF::Material::ALPHA_MODE_OPAQUE, 3);
    ASSERT_NE(pGeometry1Slot, nullptr);
    EXPECT_EQ(pGeometry1Slot->Entity, Entity);
    EXPECT_EQ(pGeometry1Slot->pVertexPool, Geometry1Pool);
    EXPECT_EQ(pGeometry1Slot->pIndexAllocator, Geometry1IndexAllocator);
    EXPECT_EQ(pGeometry1Slot->VertexBufferMask, 1u | 8u);
    EXPECT_EQ(pGeometry1Slot->VertexAttribFlags, PBR_Renderer::PSO_FLAG_USE_VERTEX_COLORS);
    EXPECT_EQ(pGeometry1Slot->IndexType, VT_UINT32);
    EXPECT_EQ(pGeometry1Slot->FirstIndexLocation, 29u);
    EXPECT_EQ(pGeometry1Slot->BaseVertex, 8u);
    EXPECT_EQ(pGeometry1Slot->ElementCount, 3u);
}

TEST(RadientTesseraDrawableCacheTest, PendingRenderableMeshCanFail)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-failed-mesh-test", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_PENDING);
    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    // The first sync sees the renderable, but mesh resolution is still pending.
    // No drawable should be created until the mesh provider returns ready.
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_GT(MeshProvider.NumCalls, 0u);
    EXPECT_EQ(MeshProvider.pLastMesh, pMesh);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    pScene->ClearPendingRenderChanges();

    // The retry reports failure. The cache should drop the pending retry and
    // keep draw lists empty.
    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_INVALID_OPERATION);
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 1u);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    EXPECT_TRUE(DrawableCache.GetDrawList(RadientDrawListType::Opaque).IsEmpty());
    EXPECT_TRUE(DrawableCache.GetDrawList(RadientDrawListType::Masked).IsEmpty());
    EXPECT_TRUE(DrawableCache.GetDrawList(RadientDrawListType::Transparent).IsEmpty());

    // Failed mesh resolution is not retried without a new scene-side change.
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());

    // A later scene-side renderable change should attempt resolution again.
    // If the mesh is ready by then, the renderable expands normally.
    RadientMeshRendererComponent Renderer;
    Renderer.VisibilityMask = 0xA5A5u;
    EXPECT_EQ(pWriter->SetMeshRenderer(Entity, Renderer), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_OK);
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 1u);
    ExpectDrawableChangeCounts(DrawableCache, 6u, 0u, 0u);
    ExpectDrawListsForEntities(DrawableCache, Model, {Entity});

    for (const RadientDrawableChange& Change : DrawableCache.GetDrawableChanges())
    {
        const RadientDrawableSlot* pSlot = DrawableCache.GetDrawableSlot(Change.DrawableID);
        ASSERT_NE(pSlot, nullptr);
        ASSERT_NE(pSlot->pRenderer, nullptr);
        EXPECT_EQ(pSlot->pRenderer->VisibilityMask, Renderer.VisibilityMask);
    }
}

TEST(RadientTesseraDrawableCacheTest, ReadyMeshWaitsForMaterialCache)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene      = RadientSceneImpl::Create();
    RefCntAutoPtr<IThreadPool>      pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pScene, nullptr);
    ASSERT_NE(pThreadPool, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-pending-material-cache-test", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
    ASSERT_NE(AddRenderableEntity(*pWriter, pMesh), InvalidRadientEntityID);

    // The renderer has not created its material cache yet, so the otherwise
    // ready mesh remains pending and is retried by the next synchronization.
    const RadientTesseraMaterialResolveContext MaterialContext{*pThreadPool, nullptr};
    EXPECT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    EXPECT_TRUE(DrawableCache.HasPendingRenderables());
    pScene->ClearPendingRenderChanges();

    MeshProvider.NumCalls = 0;
    EXPECT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 1u);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
}

TEST(RadientTesseraDrawableCacheTest, MaterialProcessingDefersAndSharesDrawables)
{
    TestDrawableMeshProvider                     MeshProvider;
    RadientTesseraDrawableCache                  DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl>              pScene         = RadientSceneImpl::Create();
    RefCntAutoPtr<IThreadPool>                   pThreadPool    = CreateThreadPool(ThreadPoolCreateInfo{0});
    std::unique_ptr<RadientTesseraMaterialCache> pMaterialCache = MakeDrawableMaterialCache();
    const RadientTesseraMaterialResolveContext   MaterialContext{*pThreadPool, pMaterialCache.get()};
    RefCntAutoPtr<IRadientMaterialAsset>         pMaterial = MakeRenderableMaterialAsset();
    RefCntAutoPtr<IRadientMeshAsset>             pMesh     = MakeTestMeshAsset("mesh://drawable-cache-shared-material", 1);
    RefCntAutoPtr<IRadientSceneWriter>           pWriter   = RadientSceneWriterImpl::Create(pScene);

    ASSERT_NE(pScene, nullptr);
    ASSERT_NE(pThreadPool, nullptr);
    ASSERT_NE(pMaterial, nullptr);

    GLTF::Model Model;
    InitSinglePrimitiveTestModel(Model);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
    MeshProvider.SetPrimitiveMaterialAsset(pMesh, 0, pMaterial);

    const RadientEntityID Entity0 = AddRenderableEntity(*pWriter, pMesh);
    const RadientEntityID Entity1 = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_NE(Entity0, InvalidRadientEntityID);
    ASSERT_NE(Entity1, InvalidRadientEntityID);

    // Both entities resolve the same material data, but no drawable becomes
    // visible while its worker task is still queued.
    EXPECT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    EXPECT_EQ(pThreadPool->GetQueueSize(), 1u);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    pScene->ClearPendingRenderChanges();

    ASSERT_TRUE(pThreadPool->ProcessTask(0, false));
    EXPECT_EQ(pThreadPool->GetQueueSize(), 0u);

    // Material processing alone is insufficient: drawable publication waits
    // until the render thread prepares the logical lease's SRB.
    EXPECT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());

    ASSERT_EQ(PrepareDrawableMaterialCache(*pMaterialCache), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    ExpectDrawableChangeCounts(DrawableCache, 2u, 0u, 0u);
    EXPECT_FALSE(DrawableCache.HasPendingRenderables());

    const RadientDrawList::ItemListType& Items =
        DrawableCache.GetDrawList(RadientDrawListType::Opaque).GetItems();
    ASSERT_EQ(Items.size(), 2u);

    const RadientDrawableSlot* pSlot0 = DrawableCache.GetDrawableSlot(Items[0].DrawableID);
    const RadientDrawableSlot* pSlot1 = DrawableCache.GetDrawableSlot(Items[1].DrawableID);
    ASSERT_NE(pSlot0, nullptr);
    ASSERT_NE(pSlot1, nullptr);
    ASSERT_TRUE(pSlot0->MaterialData);
    ASSERT_TRUE(pSlot1->MaterialData);
    EXPECT_EQ(pSlot0->MaterialData.Get(), pSlot1->MaterialData.Get());
}

TEST(RadientTesseraDrawableCacheTest, RetainsFailedMaterialWhileSiblingIsPending)
{
    TestDrawableMeshProvider                     MeshProvider;
    RadientTesseraDrawableCache                  DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl>              pScene         = RadientSceneImpl::Create();
    RefCntAutoPtr<IThreadPool>                   pThreadPool    = CreateThreadPool(ThreadPoolCreateInfo{0});
    std::unique_ptr<RadientTesseraMaterialCache> pMaterialCache = MakeDrawableMaterialCache();
    ASSERT_NE(pScene, nullptr);
    ASSERT_NE(pThreadPool, nullptr);

    const RadientTesseraMaterialResolveContext MaterialContext{*pThreadPool, pMaterialCache.get()};
    RefCntAutoPtr<IRadientMeshAsset>           pMesh   = MakeTestMeshAsset("mesh://drawable-cache-failed-pending-materials", 1);
    RefCntAutoPtr<IRadientSceneWriter>         pWriter = RadientSceneWriterImpl::Create(pScene);

    GLTF::Model Model;
    InitSinglePrimitiveTestModel(Model);
    Model.Materials.resize(2);
    Model.Meshes[0].Primitives.emplace_back(MakePrimitive(3, 3, 0, 0, 1));
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
    ASSERT_NE(AddRenderableEntity(*pWriter, pMesh), InvalidRadientEntityID);

    // Synchronize directly: the provider's convenience helper retains material
    // data itself and would hide a missing pending-renderable reference.
    ASSERT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    ASSERT_EQ(pThreadPool->GetQueueSize(), 2u);
    EXPECT_TRUE(DrawableCache.HasPendingRenderables());
    pScene->ClearPendingRenderChanges();

    // Only one material finishes processing. Its terminal SRB failure must
    // survive while the other material's task remains queued.
    ASSERT_TRUE(pThreadPool->ProcessTask(0, false));
    ASSERT_EQ(pThreadPool->GetQueueSize(), 1u);
    Uint32     ResolveCount          = 0;
    Uint32     CreateCount           = 0;
    const auto PrepareFailedTextures = [&]() {
        return pMaterialCache->Prepare(
            1,
            0,
            ~Uint64{0},
            [&ResolveCount](const RadientMaterialTextureSRBSlot&) {
                ++ResolveCount;
                return RadientMaterialTextureSRVResolveResult{RADIENT_STATUS_NOT_FOUND, nullptr};
            },
            [&CreateCount](ITextureView* const*, Uint32) {
                ++CreateCount;
                return Testing::MakeTestShaderResourceBinding();
            });
    };
    ASSERT_EQ(PrepareFailedTextures(), RADIENT_STATUS_OK);
    ASSERT_GT(ResolveCount, 0u);
    const Uint32 InitialResolveCount = ResolveCount;

    for (Uint32 SyncIndex = 0; SyncIndex < 2; ++SyncIndex)
    {
        ASSERT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
        EXPECT_TRUE(DrawableCache.HasPendingRenderables());
        EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
        ASSERT_EQ(pThreadPool->GetQueueSize(), 1u);
        ASSERT_EQ(PrepareFailedTextures(), RADIENT_STATUS_OK);
        EXPECT_EQ(ResolveCount, InitialResolveCount);
    }

    // The second material uses the same texture recipe and inherits its
    // retained failure. Neither material is published or rescheduled.
    ASSERT_TRUE(pThreadPool->ProcessTask(0, false));
    ASSERT_EQ(PrepareFailedTextures(), RADIENT_STATUS_OK);
    ASSERT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    EXPECT_EQ(pThreadPool->GetQueueSize(), 0u);
    EXPECT_FALSE(DrawableCache.HasPendingRenderables());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_EQ(ResolveCount, InitialResolveCount);
    EXPECT_EQ(CreateCount, 0u);
    EXPECT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_NO_CHANGE);
}

TEST(RadientTesseraDrawableCacheTest, RenderableMayBeRemovedWhileMaterialProcessingIsPending)
{
    TestDrawableMeshProvider                     MeshProvider;
    RadientTesseraDrawableCache                  DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl>              pScene         = RadientSceneImpl::Create();
    RefCntAutoPtr<IThreadPool>                   pThreadPool    = CreateThreadPool(ThreadPoolCreateInfo{0});
    std::unique_ptr<RadientTesseraMaterialCache> pMaterialCache = MakeDrawableMaterialCache();
    const RadientTesseraMaterialResolveContext   MaterialContext{*pThreadPool, pMaterialCache.get()};
    RefCntAutoPtr<IRadientMaterialAsset>         pMaterial = MakeRenderableMaterialAsset();
    RefCntAutoPtr<IRadientMeshAsset>             pMesh     = MakeTestMeshAsset("mesh://drawable-cache-remove-pending-material", 1);
    RefCntAutoPtr<IRadientSceneWriter>           pWriter   = RadientSceneWriterImpl::Create(pScene);

    ASSERT_NE(pScene, nullptr);
    ASSERT_NE(pThreadPool, nullptr);

    GLTF::Model Model;
    InitSinglePrimitiveTestModel(Model);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
    MeshProvider.SetPrimitiveMaterialAsset(pMesh, 0, pMaterial);

    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_NE(Entity, InvalidRadientEntityID);
    EXPECT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    EXPECT_EQ(pThreadPool->GetQueueSize(), 1u);
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    pScene->ClearPendingRenderChanges();

    EXPECT_EQ(pWriter->DestroyEntity(Entity), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());

    // The queued task may finish after its renderable and pending ownership
    // have disappeared without recreating a drawable or accessing stale state.
    ASSERT_TRUE(pThreadPool->ProcessTask(0, false));
    ASSERT_EQ(PrepareDrawableMaterialCache(*pMaterialCache), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_NO_CHANGE);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
}

TEST(RadientTesseraDrawableCacheTest, MeshMayChangeWhileMaterialProcessingIsPending)
{
    TestDrawableMeshProvider                     MeshProvider;
    RadientTesseraDrawableCache                  DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl>              pScene         = RadientSceneImpl::Create();
    RefCntAutoPtr<IThreadPool>                   pThreadPool    = CreateThreadPool(ThreadPoolCreateInfo{0});
    std::unique_ptr<RadientTesseraMaterialCache> pMaterialCache = MakeDrawableMaterialCache();
    const RadientTesseraMaterialResolveContext   MaterialContext{*pThreadPool, pMaterialCache.get()};
    RefCntAutoPtr<IRadientMaterialAsset>         pMaterial0 = MakeRenderableMaterialAsset();
    RefCntAutoPtr<IRadientMaterialAsset>         pMaterial1 = MakeRenderableMaterialAsset();
    RefCntAutoPtr<IRadientMeshAsset>             pMesh0     = MakeTestMeshAsset("mesh://drawable-cache-pending-material-change-0", 1);
    RefCntAutoPtr<IRadientMeshAsset>             pMesh1     = MakeTestMeshAsset("mesh://drawable-cache-pending-material-change-1", 1);
    RefCntAutoPtr<IRadientSceneWriter>           pWriter    = RadientSceneWriterImpl::Create(pScene);

    ASSERT_NE(pScene, nullptr);
    ASSERT_NE(pThreadPool, nullptr);

    GLTF::Model Model0;
    GLTF::Model Model1;
    InitSinglePrimitiveTestModel(Model0, 0);
    InitSinglePrimitiveTestModel(Model1, 12);
    MeshProvider.RegisterMesh(pMesh0, Model0, RADIENT_STATUS_OK);
    MeshProvider.RegisterMesh(pMesh1, Model1, RADIENT_STATUS_OK);
    MeshProvider.SetPrimitiveMaterialAsset(pMesh0, 0, pMaterial0);
    MeshProvider.SetPrimitiveMaterialAsset(pMesh1, 0, pMaterial1);

    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh0);
    ASSERT_NE(Entity, InvalidRadientEntityID);
    EXPECT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    EXPECT_EQ(pThreadPool->GetQueueSize(), 1u);
    pScene->ClearPendingRenderChanges();

    RadientMeshComponent Mesh;
    Mesh.pMesh = pMesh1;
    EXPECT_EQ(pWriter->SetMesh(Entity, Mesh), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    EXPECT_EQ(pThreadPool->GetQueueSize(), 2u);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    pScene->ClearPendingRenderChanges();

    ASSERT_TRUE(pThreadPool->ProcessTask(0, false));
    ASSERT_TRUE(pThreadPool->ProcessTask(0, false));
    ASSERT_EQ(PrepareDrawableMaterialCache(*pMaterialCache), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    ExpectDrawableChangeCounts(DrawableCache, 1u, 0u, 0u);

    const RadientDrawableSlot* pSlot = GetFirstDrawableSlot(DrawableCache);
    ASSERT_NE(pSlot, nullptr);
    ASSERT_TRUE(pSlot->MaterialData);
    EXPECT_EQ(pSlot->MaterialData->GetMaterialView().pMaterial,
              RadientMaterialAssetManager::GetMaterialView(pMaterial1).pMaterial);
    EXPECT_EQ(pSlot->FirstElement, 12u);
}

TEST(RadientTesseraDrawableCacheTest, PendingRenderableMeshCanBeRemoved)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-pending-remove-test", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_PENDING);
    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    // The renderable enters pending mesh resolution and should not produce any
    // drawable slots yet.
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_GT(MeshProvider.NumCalls, 0u);
    EXPECT_EQ(MeshProvider.pLastMesh, pMesh);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    pScene->ClearPendingRenderChanges();

    // Removing the entity while mesh resolution is pending should remove the
    // renderable record and leave no pending work behind.
    EXPECT_EQ(pWriter->DestroyEntity(Entity), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    pScene->ClearPendingRenderChanges();

    // Even if the provider later becomes ready, the removed renderable should
    // not be retried or expanded into drawables.
    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_OK);
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
}

TEST(RadientTesseraDrawableCacheTest, SharedPendingMeshExpandsForMultipleEntities)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-shared-mesh-test", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_PENDING);

    const RadientEntityID Entity0 = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_NE(Entity0, InvalidRadientEntityID);

    // The first entity starts pending mesh resolution.
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_GT(MeshProvider.NumCalls, 0u);
    EXPECT_EQ(MeshProvider.pLastMesh, pMesh);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    pScene->ClearPendingRenderChanges();

    const RadientEntityID Entity1 = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_NE(Entity1, InvalidRadientEntityID);

    // The second entity references the same mesh asset while the first one is
    // still pending. Neither entity should produce drawables yet.
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_GT(MeshProvider.NumCalls, 0u);
    EXPECT_EQ(MeshProvider.pLastMesh, pMesh);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    pScene->ClearPendingRenderChanges();

    // Once the shared mesh becomes ready, both entities expand into drawable
    // slots. Each material alpha mode has two primitives per entity.
    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_OK);
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 2u);
    EXPECT_EQ(DrawableCache.GetDrawableChanges().size(), 12u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Opaque).GetItemCount(), 4u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Masked).GetItemCount(), 4u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Transparent).GetItemCount(), 4u);

    ExpectDrawListMatchesPrimitives(DrawableCache, Model, {Entity0, Entity1}, GLTF::Material::ALPHA_MODE_OPAQUE);
    ExpectDrawListMatchesPrimitives(DrawableCache, Model, {Entity0, Entity1}, GLTF::Material::ALPHA_MODE_MASK);
    ExpectDrawListMatchesPrimitives(DrawableCache, Model, {Entity0, Entity1}, GLTF::Material::ALPHA_MODE_BLEND);

    for (const RadientDrawableChange& Change : DrawableCache.GetDrawableChanges())
        EXPECT_EQ(Change.Type, RadientDrawableChangeType::Added);

    // Removing one entity should remove only its six drawable slots. The other
    // entity keeps two drawables in each draw list.
    EXPECT_EQ(pWriter->DestroyEntity(Entity0), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
    EXPECT_EQ(DrawableCache.GetDrawableChanges().size(), 6u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Opaque).GetItemCount(), 2u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Masked).GetItemCount(), 2u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Transparent).GetItemCount(), 2u);
    ExpectDrawListMatchesPrimitives(DrawableCache, Model, {Entity1}, GLTF::Material::ALPHA_MODE_OPAQUE);
    ExpectDrawListMatchesPrimitives(DrawableCache, Model, {Entity1}, GLTF::Material::ALPHA_MODE_MASK);
    ExpectDrawListMatchesPrimitives(DrawableCache, Model, {Entity1}, GLTF::Material::ALPHA_MODE_BLEND);

    for (const RadientDrawableChange& Change : DrawableCache.GetDrawableChanges())
        EXPECT_EQ(Change.Type, RadientDrawableChangeType::Removed);

    pScene->ClearPendingRenderChanges();

    // Removing the second entity should empty every draw list.
    EXPECT_EQ(pWriter->DestroyEntity(Entity1), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
    EXPECT_EQ(DrawableCache.GetDrawableChanges().size(), 6u);
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    EXPECT_TRUE(DrawableCache.GetDrawList(RadientDrawListType::Opaque).IsEmpty());
    EXPECT_TRUE(DrawableCache.GetDrawList(RadientDrawListType::Masked).IsEmpty());
    EXPECT_TRUE(DrawableCache.GetDrawList(RadientDrawListType::Transparent).IsEmpty());

    for (const RadientDrawableChange& Change : DrawableCache.GetDrawableChanges())
        EXPECT_EQ(Change.Type, RadientDrawableChangeType::Removed);

    pScene->ClearPendingRenderChanges();
}

TEST(RadientTesseraDrawableCacheTest, PendingRenderableMeshUsesLatestRendererWhenReady)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-pending-renderer-change", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_PENDING);

    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    // Initial sync records the renderable, but cannot expand it yet because
    // the mesh data is still pending.
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_GT(MeshProvider.NumCalls, 0u);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    pScene->ClearPendingRenderChanges();

    // Update renderer metadata before the mesh becomes ready. When expansion
    // finally happens, new slots must point at the updated renderer component.
    RadientMeshRendererComponent Renderer;
    Renderer.VisibilityMask = 0x4321u;
    EXPECT_EQ(pWriter->SetMeshRenderer(Entity, Renderer), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_OK);
    MeshProvider.NumCalls  = 0;
    MeshProvider.pLastMesh = nullptr;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 1u);
    EXPECT_EQ(MeshProvider.pLastMesh, pMesh);
    ExpectDrawableChangeCounts(DrawableCache, 6u, 0u, 0u);
    ExpectDrawListsForEntities(DrawableCache, Model, {Entity});

    for (const RadientDrawableChange& Change : DrawableCache.GetDrawableChanges())
    {
        const RadientDrawableSlot* pSlot = DrawableCache.GetDrawableSlot(Change.DrawableID);
        ASSERT_NE(pSlot, nullptr);
        ASSERT_NE(pSlot->pRenderer, nullptr);
        EXPECT_EQ(pSlot->pRenderer->VisibilityMask, Renderer.VisibilityMask);
    }
}

// Two entities share a mesh. Only the entity with overrides should change
// primitive materials and draw lists, including for a primitive with no mesh material.
TEST(RadientTesseraDrawableCacheTest, ExpandsSharedMeshWithPerEntityMaterialBindings)
{
    TestDrawableMeshProvider           MeshProvider;
    RadientTesseraDrawableCache        DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl>    pScene  = RadientSceneImpl::Create();
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-per-entity-bindings", 1);

    GLTF::Model Model;
    InitTestModel(Model);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
    const TestDrawableMeshProvider::MeshData& Mesh = MeshProvider.Meshes.at(pMesh);
    MeshProvider.SetPrimitiveMaterialAsset(pMesh, 5, nullptr);
    const RadientEntityID Original = AddRenderableEntity(*pWriter, pMesh);
    const RadientEntityID Preview  = AddRenderableEntity(*pWriter, pMesh);

    // The final entry for a primitive wins. A null entry restores the mesh
    // material. An override can also supply a material for an unassigned primitive.
    const RadientMaterialBinding Bindings[] = {
        {5, Mesh.Materials[0]}, {1, Mesh.Materials[1]}, {2, Mesh.Materials[2]}, {99, Mesh.Materials[1]}, {1, Mesh.Materials[2]}, {2, nullptr}};
    ASSERT_EQ(pWriter->SetMaterialBindings(Preview, {Bindings, std::size(Bindings)}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);

    ExpectPrimitiveMaterials(DrawableCache, Model, Mesh, Original, {0, 0, 1, 1, 2});
    ExpectPrimitiveMaterials(DrawableCache, Model, Mesh, Preview, {0, 2, 1, 1, 2, 0});
    pScene->ClearPendingRenderChanges();

    // Clearing drops the unassigned primitive. A pending replacement keeps
    // the current drawables until the retry can add that primitive again.
    ASSERT_EQ(pWriter->SetMaterialBindings(Preview, {}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    ExpectPrimitiveMaterials(DrawableCache, Model, Mesh, Preview, {0, 0, 1, 1, 2});
    pScene->ClearPendingRenderChanges();

    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_PENDING);
    ASSERT_EQ(pWriter->SetMaterialBindings(Preview, {Bindings, std::size(Bindings)}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_TRUE(DrawableCache.HasPendingRenderables());
    ExpectPrimitiveMaterials(DrawableCache, Model, Mesh, Preview, {0, 0, 1, 1, 2});
    pScene->ClearPendingRenderChanges();

    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_FALSE(DrawableCache.HasPendingRenderables());
    ExpectPrimitiveMaterials(DrawableCache, Model, Mesh, Preview, {0, 2, 1, 1, 2, 0});
}

// Bind a different material while the mesh is pending. Its first drawables
// should use the new material and the corresponding alpha draw list.
TEST(RadientTesseraDrawableCacheTest, PendingRenderableMeshAcceptsMaterialBindingsBeforeReady)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-pending-bindings-change", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_PENDING);

    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    // Initial sync records the renderable but keeps drawable creation pending.
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_GT(MeshProvider.NumCalls, 0u);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    pScene->ClearPendingRenderChanges();

    // Material bindings can change while the mesh is pending. This should not
    // create drawables early or lose the pending renderable.
    RadientMaterialBinding Binding;
    Binding.PrimitiveIndex = 2;
    Binding.pMaterial      = MeshProvider.Meshes.at(pMesh).Materials[2];

    RadientMaterialBindingsComponent Bindings;
    Bindings.pBindings    = &Binding;
    Bindings.BindingCount = 1;
    EXPECT_EQ(pWriter->SetMaterialBindings(Entity, Bindings), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_OK);
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 1u);
    ExpectDrawableChangeCounts(DrawableCache, 6u, 0u, 0u);
    // The override moves primitive 2 from the masked list to the blend list.
    ExpectPrimitiveMaterials(DrawableCache, Model, MeshProvider.Meshes.at(pMesh), Entity, {0, 0, 2, 1, 2, 2});
}

TEST(RadientTesseraDrawableCacheTest, PendingRenderableMeshChangeExpandsNewMeshOnly)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    GLTF::Model AlternateModel;
    InitAlternateTestModel(AlternateModel);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh0  = MakeTestMeshAsset("mesh://drawable-cache-pending-mesh-change-0", 1);
    RefCntAutoPtr<IRadientMeshAsset>   pMesh1  = MakeTestMeshAsset("mesh://drawable-cache-pending-mesh-change-1", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh0, Model, RADIENT_STATUS_PENDING);

    const PBR_Renderer::PSO_FLAGS NewVertexAttribFlags  = PBR_Renderer::PSO_FLAG_USE_VERTEX_NORMALS | PBR_Renderer::PSO_FLAG_USE_TEXCOORD0;
    const Uint32                  NewFirstIndexLocation = 123;
    const Uint32                  NewBaseVertex         = 29;
    MeshProvider.RegisterMesh(pMesh1,
                              AlternateModel,
                              RADIENT_STATUS_OK,
                              NewVertexAttribFlags,
                              NewFirstIndexLocation,
                              NewBaseVertex);

    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh0);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    // Queue pending resolution for the first mesh, but do not create drawables.
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_GT(MeshProvider.NumCalls, 0u);
    EXPECT_EQ(MeshProvider.pLastMesh, pMesh0);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    pScene->ClearPendingRenderChanges();

    // Swap the renderable to a different mesh while the old mesh is still
    // pending. Expansion must use only the new mesh data; the stale pending
    // queue entry for pMesh0 must not create old drawables.
    RadientMeshComponent Mesh;
    Mesh.pMesh = pMesh1;
    EXPECT_EQ(pWriter->SetMesh(Entity, Mesh), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.NumCalls  = 0;
    MeshProvider.pLastMesh = nullptr;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 1u);
    EXPECT_EQ(MeshProvider.pLastMesh, pMesh1);
    ExpectDrawableChangeCounts(DrawableCache, 4u, 0u, 0u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Opaque).GetItemCount(), 1u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Masked).GetItemCount(), 1u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Transparent).GetItemCount(), 2u);
    ExpectDrawListsForEntities(DrawableCache, AlternateModel, {Entity}, NewVertexAttribFlags, NewFirstIndexLocation, NewBaseVertex);
}

// Replacing a pending mesh must reuse the entity's retry entry. Otherwise every
// replacement adds another resolution attempt to all subsequent synchronizations.
TEST(RadientTesseraDrawableCacheTest, PendingMeshReplacementsDoNotAccumulateRetries)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();
    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);
    GLTF::Model AlternateModel;
    InitAlternateTestModel(AlternateModel);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh0  = MakeTestMeshAsset("mesh://pending-replacement-0", 1);
    RefCntAutoPtr<IRadientMeshAsset>   pMesh1  = MakeTestMeshAsset("mesh://pending-replacement-1", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh0, Model, RADIENT_STATUS_PENDING);
    MeshProvider.RegisterMesh(pMesh1, AlternateModel, RADIENT_STATUS_PENDING);
    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh0);
    ASSERT_NE(Entity, InvalidRadientEntityID);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    ASSERT_TRUE(DrawableCache.HasPendingRenderables());
    pScene->ClearPendingRenderChanges();

    for (Uint32 Replacement = 0; Replacement < 32; ++Replacement)
    {
        SCOPED_TRACE(Replacement);
        RadientMeshComponent Mesh;
        Mesh.pMesh = (Replacement % 2) == 0 ? pMesh1.RawPtr() : pMesh0.RawPtr();
        ASSERT_EQ(pWriter->SetMesh(Entity, Mesh), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

        // Check both the replacement sync and the unchanged retry that follows.
        for (Uint32 Sync = 0; Sync < 2; ++Sync)
        {
            SCOPED_TRACE(Sync);
            MeshProvider.NumCalls = 0;
            ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
            EXPECT_EQ(MeshProvider.NumCalls, 1u);
            EXPECT_EQ(MeshProvider.pLastMesh, Mesh.pMesh);
            EXPECT_TRUE(DrawableCache.HasPendingRenderables());
            EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
            EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
            pScene->ClearPendingRenderChanges();
        }
    }

    // The last replacement selected mesh 0; mesh 1 remains pending.
    MeshProvider.SetMeshStatus(pMesh0, RADIENT_STATUS_OK);
    MeshProvider.NumCalls = 0;
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 1u);
    EXPECT_EQ(MeshProvider.pLastMesh, pMesh0);
    EXPECT_FALSE(DrawableCache.HasPendingRenderables());
    ExpectDrawableChangeCounts(DrawableCache, 6u, 0u, 0u);
    ExpectDrawListsForEntities(DrawableCache, Model, {Entity});

    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
}

TEST(RadientTesseraDrawableCacheTest, MeshChangeRebuildsDrawablePrimitives)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    GLTF::Model AlternateModel;
    InitAlternateTestModel(AlternateModel);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh0  = MakeTestMeshAsset("mesh://drawable-cache-mesh-change-0", 1);
    RefCntAutoPtr<IRadientMeshAsset>   pMesh1  = MakeTestMeshAsset("mesh://drawable-cache-mesh-change-1", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh0, Model, RADIENT_STATUS_OK);
    const RadientEntityID Entity = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh0);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    const PBR_Renderer::PSO_FLAGS NewVertexAttribFlags  = PBR_Renderer::PSO_FLAG_USE_VERTEX_NORMALS | PBR_Renderer::PSO_FLAG_USE_TEXCOORD0;
    const Uint32                  NewFirstIndexLocation = 101;
    const Uint32                  NewBaseVertex         = 17;
    MeshProvider.RegisterMesh(pMesh1,
                              AlternateModel,
                              RADIENT_STATUS_OK,
                              NewVertexAttribFlags,
                              NewFirstIndexLocation,
                              NewBaseVertex);

    // Changing the mesh asset invalidates the existing primitive expansion. The
    // cache should remove the old drawable slots and expand the new mesh once.
    // The new mock mesh deliberately has a different primitive layout and
    // buffer offsets, so stale slots from the old mesh cannot satisfy the test.
    RadientMeshComponent Mesh;
    Mesh.pMesh = pMesh1;
    EXPECT_EQ(pWriter->SetMesh(Entity, Mesh), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.NumCalls  = 0;
    MeshProvider.pLastMesh = nullptr;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 1u);
    EXPECT_EQ(MeshProvider.pLastMesh, pMesh1);
    ExpectDrawableChangeCounts(DrawableCache, 4u, 6u, 0u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Opaque).GetItemCount(), 1u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Masked).GetItemCount(), 1u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Transparent).GetItemCount(), 2u);
    ExpectDrawListsForEntities(DrawableCache, AlternateModel, {Entity}, NewVertexAttribFlags, NewFirstIndexLocation, NewBaseVertex);
}

TEST(RadientTesseraDrawableCacheTest, MeshExpansionSkipsInvalidPrimitives)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitFilteredPrimitiveTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-filtered-primitives", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);

    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    // The model contains two valid primitives, two zero-count primitives, and
    // one primitive with an invalid material index. Only valid primitives should
    // become drawable slots.
    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 1u);
    ExpectDrawableChangeCounts(DrawableCache, 2u, 0u, 0u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Opaque).GetItemCount(), 1u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Masked).GetItemCount(), 1u);
    EXPECT_TRUE(DrawableCache.GetDrawList(RadientDrawListType::Transparent).IsEmpty());
    ExpectDrawListsForEntities(DrawableCache, Model, {Entity});
}

TEST(RadientTesseraDrawableCacheTest, RendererChangeUpdatesExistingDrawableSlots)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-renderer-change", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
    const RadientEntityID Entity = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    // Renderer data is per-renderable metadata. Existing primitive slots should
    // update their renderer reference without asking the mesh provider again.
    RadientMeshRendererComponent Renderer;
    Renderer.VisibilityMask = 0x1234u;
    EXPECT_EQ(pWriter->SetMeshRenderer(Entity, Renderer), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
    ExpectDrawableChangeCounts(DrawableCache, 0u, 0u, 6u);
    ExpectDrawListsForEntities(DrawableCache, Model, {Entity});

    for (const RadientDrawableChange& Change : DrawableCache.GetDrawableChanges())
    {
        const RadientDrawableSlot* pSlot = DrawableCache.GetDrawableSlot(Change.DrawableID);
        ASSERT_NE(pSlot, nullptr);
        ASSERT_NE(pSlot->pRenderer, nullptr);
        EXPECT_EQ(pSlot->pRenderer->VisibilityMask, Renderer.VisibilityMask);
    }
}

// Each renderer selects its own draw range on a shared mesh. Switching the
// preview must preserve mesh-relative material bindings and the other renderer.
TEST(RadientTesseraDrawableCacheTest, PrimitiveSelectionChangesPerRenderer)
{
    TestDrawableMeshProvider           MeshProvider;
    RadientTesseraDrawableCache        DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl>    pScene  = RadientSceneImpl::Create();
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-primitive-selection", 1);
    GLTF::Model                        Model;
    InitTestModel(Model);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
    const TestDrawableMeshProvider::MeshData& Mesh    = MeshProvider.Meshes.at(pMesh);
    const RadientEntityID                     Preview = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
    const RadientEntityID                     Other   = AddRenderableEntity(*pWriter, pMesh);

    RadientMeshRendererComponent Renderer;
    Renderer.PrimitiveIndex = 2;
    ASSERT_EQ(pWriter->SetMeshRenderer(Other, Renderer), RADIENT_STATUS_OK);
    const RadientMaterialBinding Binding{3, Mesh.Materials[2]};
    ASSERT_EQ(pWriter->SetMaterialBindings(Preview, {&Binding, 1}), RADIENT_STATUS_OK);

    const auto Sync = [&]() {
        ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
        ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
        EXPECT_FALSE(DrawableCache.HasPendingRenderables());
        ExpectPrimitiveMaterials(DrawableCache, Model, Mesh, Other, {1}, 2);
        pScene->ClearPendingRenderChanges();
    };

    Renderer.PrimitiveIndex = 3;
    ASSERT_EQ(pWriter->SetMeshRenderer(Preview, Renderer), RADIENT_STATUS_OK);
    Sync();
    ExpectPrimitiveMaterials(DrawableCache, Model, Mesh, Preview, {2}, 3);

    // Removing the override moves the selected primitive from blend to mask.
    ASSERT_EQ(pWriter->RemoveComponent(Preview, RADIENT_COMPONENT_TYPE_MATERIAL_BINDINGS), RADIENT_STATUS_OK);
    Sync();
    ExpectPrimitiveMaterials(DrawableCache, Model, Mesh, Preview, {1}, 3);

    Renderer.PrimitiveIndex = 0;
    ASSERT_EQ(pWriter->SetMeshRenderer(Preview, Renderer), RADIENT_STATUS_OK);
    Sync();
    ExpectPrimitiveMaterials(DrawableCache, Model, Mesh, Preview, {0});

    Renderer.PrimitiveIndex = static_cast<Uint32>(Mesh.Mesh.Primitives.size());
    ASSERT_EQ(pWriter->SetMeshRenderer(Preview, Renderer), RADIENT_STATUS_OK);
    Sync();
    EXPECT_TRUE(GetDrawableSlotsForEntity(DrawableCache, Preview).empty());

    Renderer.PrimitiveIndex = RADIENT_ALL_PRIMITIVES;
    ASSERT_EQ(pWriter->SetMeshRenderer(Preview, Renderer), RADIENT_STATUS_OK);
    Sync();
    ExpectPrimitiveMaterials(DrawableCache, Model, Mesh, Preview, {0, 0, 1, 1, 2, 2});
}

TEST(RadientTesseraDrawableCacheTest, PrimitiveSelectionReusesReadyAndPendingMaterials)
{
    for (bool SwitchBeforeRetry : {false, true})
    {
        SCOPED_TRACE(SwitchBeforeRetry);
        TestDrawableMeshProvider                     MeshProvider;
        RadientTesseraDrawableCache                  DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
        RefCntAutoPtr<RadientSceneImpl>              pScene         = RadientSceneImpl::Create();
        RefCntAutoPtr<IRadientSceneWriter>           pWriter        = RadientSceneWriterImpl::Create(pScene);
        RefCntAutoPtr<IRadientMeshAsset>             pMesh          = MakeTestMeshAsset("mesh://drawable-cache-switch-material", 1);
        RefCntAutoPtr<IThreadPool>                   pThreadPool    = CreateThreadPool(ThreadPoolCreateInfo{0});
        std::unique_ptr<RadientTesseraMaterialCache> pMaterialCache = MakeDrawableMaterialCache();
        const RadientTesseraMaterialResolveContext   MaterialContext{*pThreadPool, pMaterialCache.get()};
        GLTF::Model                                  Model;
        InitTestModel(Model);
        MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
        const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh);

        // Sync directly so the test provider doesn't retain extra material handles.
        ASSERT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
        pScene->ClearPendingRenderChanges();
        ASSERT_EQ(pThreadPool->GetQueueSize(), 3u);
        const auto ProcessTasks = [&]() {
            while (pThreadPool->GetQueueSize() != 0)
                ASSERT_TRUE(pThreadPool->ProcessTask(0, false));
        };
        ProcessTasks();
        ASSERT_EQ(PrepareDrawableMaterialCache(*pMaterialCache), RADIENT_STATUS_OK);

        // Either the pending handles or the expanded drawables are the only owners.
        if (!SwitchBeforeRetry)
        {
            ASSERT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
            ASSERT_EQ(GetDrawableSlotsForEntity(DrawableCache, Entity).size(), 6u);
        }

        // Primitives 0 and 1 share a material but have different draw ranges.
        for (Uint32 Index : {0u, 1u, 0u})
        {
            SCOPED_TRACE(Index);
            RadientMeshRendererComponent Renderer;
            Renderer.PrimitiveIndex = Index;
            ASSERT_EQ(pWriter->SetMeshRenderer(Entity, Renderer), RADIENT_STATUS_OK);
            ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
            ASSERT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
            pScene->ClearPendingRenderChanges();
            EXPECT_EQ(pThreadPool->GetQueueSize(), 0u);
            EXPECT_FALSE(DrawableCache.HasPendingRenderables());
            const auto Slots = GetDrawableSlotsForEntity(DrawableCache, Entity);
            EXPECT_EQ(Slots.size(), 1u);
            if (Slots.empty())
            {
                ProcessTasks();
                break;
            }
            EXPECT_EQ(Slots.front()->PrimitiveIndex, Index);
            EXPECT_TRUE(DrawableSlotMatchesPrimitive(*Slots.front(), Model, Model.Meshes[0].Primitives[Index], Entity, GLTF::Material::ALPHA_MODE_OPAQUE));
        }
    }
}

// When selection changes on a pending mesh, only the latest primitive should
// queue material work and become drawable once that material is ready.
TEST(RadientTesseraDrawableCacheTest, PendingMeshResolvesOnlySelectedPrimitiveMaterial)
{
    TestDrawableMeshProvider                     MeshProvider;
    RadientTesseraDrawableCache                  DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl>              pScene         = RadientSceneImpl::Create();
    RefCntAutoPtr<IRadientSceneWriter>           pWriter        = RadientSceneWriterImpl::Create(pScene);
    RefCntAutoPtr<IRadientMeshAsset>             pMesh          = MakeTestMeshAsset("mesh://drawable-cache-pending-primitive", 1);
    RefCntAutoPtr<IThreadPool>                   pThreadPool    = CreateThreadPool(ThreadPoolCreateInfo{0});
    std::unique_ptr<RadientTesseraMaterialCache> pMaterialCache = MakeDrawableMaterialCache();
    const RadientTesseraMaterialResolveContext   MaterialContext{*pThreadPool, pMaterialCache.get()};
    GLTF::Model                                  Model;
    InitTestModel(Model);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_PENDING);
    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    ASSERT_TRUE(DrawableCache.HasPendingRenderables());
    pScene->ClearPendingRenderChanges();

    RadientMeshRendererComponent Renderer;
    Renderer.PrimitiveIndex = 5;
    ASSERT_EQ(pWriter->SetMeshRenderer(Entity, Renderer), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_OK);
    ASSERT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
    ASSERT_EQ(pThreadPool->GetQueueSize(), 1u);
    pScene->ClearPendingRenderChanges();

    ASSERT_TRUE(pThreadPool->ProcessTask(0, false));
    ASSERT_EQ(PrepareDrawableMaterialCache(*pMaterialCache), RADIENT_STATUS_OK);
    ASSERT_EQ(DrawableCache.SyncScene(*pScene, MaterialContext), RADIENT_STATUS_OK);
    EXPECT_FALSE(DrawableCache.HasPendingRenderables());
    const std::vector<const RadientDrawableSlot*> Slots = GetDrawableSlotsForEntity(DrawableCache, Entity);
    ASSERT_EQ(Slots.size(), 1u);
    EXPECT_EQ(Slots[0]->PrimitiveIndex, 5u);
    EXPECT_TRUE(DrawableSlotMatchesPrimitive(*Slots[0], Model, Model.Meshes[0].Primitives[5], Entity, GLTF::Material::ALPHA_MODE_BLEND));
}

TEST(RadientTesseraDrawableCacheTest, RemovingMiddleRenderableRepairsDrawListIndices)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-middle-removal", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);

    const RadientEntityID Entity0 = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
    const RadientEntityID Entity1 = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
    const RadientEntityID Entity2 = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
    ASSERT_NE(Entity0, InvalidRadientEntityID);
    ASSERT_NE(Entity1, InvalidRadientEntityID);
    ASSERT_NE(Entity2, InvalidRadientEntityID);

    // Removing the middle entity forces draw-list swap-erase to move other
    // items. The primitive matcher also verifies every moved slot's
    // DrawListIndex points back to its new list position.
    EXPECT_EQ(pWriter->DestroyEntity(Entity1), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
    ExpectDrawableChangeCounts(DrawableCache, 0u, 6u, 0u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Opaque).GetItemCount(), 4u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Masked).GetItemCount(), 4u);
    EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Transparent).GetItemCount(), 4u);
    ExpectDrawListsForEntities(DrawableCache, Model, {Entity0, Entity2});
}

// Replace and clear a live override. The edited primitive follows its material's
// alpha mode while the other instance keeps its authored materials.
TEST(RadientTesseraDrawableCacheTest, MaterialBindingsChangeUpdatesExistingDrawableSlots)
{
    TestDrawableMeshProvider           MeshProvider;
    RadientTesseraDrawableCache        DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl>    pScene  = RadientSceneImpl::Create();
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-material-bindings-change", 1);
    GLTF::Model                        Model;
    InitTestModel(Model);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
    const TestDrawableMeshProvider::MeshData& Mesh     = MeshProvider.Meshes.at(pMesh);
    const RadientEntityID                     Original = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
    const RadientEntityID                     Preview  = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);

    for (const Uint32 MaterialId : {2u, 1u, 0u})
    {
        SCOPED_TRACE(MaterialId);
        if (MaterialId == 0)
        {
            ASSERT_EQ(pWriter->RemoveComponent(Preview, RADIENT_COMPONENT_TYPE_MATERIAL_BINDINGS), RADIENT_STATUS_OK);
        }
        else
        {
            const RadientMaterialBinding Binding{1, Mesh.Materials[MaterialId]};
            ASSERT_EQ(pWriter->SetMaterialBindings(Preview, {&Binding, 1}), RADIENT_STATUS_OK);
        }
        ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
        ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
        ExpectDrawableChangeCounts(DrawableCache, 0u, 0u, 6u);
        ExpectPrimitiveMaterials(DrawableCache, Model, Mesh, Preview, {0, MaterialId, 1, 1, 2, 2});
        ExpectPrimitiveMaterials(DrawableCache, Model, Mesh, Original, {0, 0, 1, 1, 2, 2});
        pScene->ClearPendingRenderChanges();
    }
}

TEST(RadientTesseraDrawableCacheTest, ComponentRemovalUpdatesRenderableDrawables)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-component-removal", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);

    const RadientEntityID Entity0 = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
    const RadientEntityID Entity1 = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
    ASSERT_NE(Entity0, InvalidRadientEntityID);
    ASSERT_NE(Entity1, InvalidRadientEntityID);


    // Removing the mesh renderer makes only Entity0 non-renderable.
    EXPECT_EQ(pWriter->RemoveComponent(Entity0, RADIENT_COMPONENT_TYPE_MESH_RENDERER), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
    ExpectDrawableChangeCounts(DrawableCache, 0u, 6u, 0u);
    ExpectDrawListsForEntities(DrawableCache, Model, {Entity1});
    pScene->ClearPendingRenderChanges();

    // Removing the mesh component removes the remaining renderable.
    EXPECT_EQ(pWriter->RemoveComponent(Entity1, RADIENT_COMPONENT_TYPE_MESH), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
    ExpectDrawableChangeCounts(DrawableCache, 0u, 6u, 0u);
    EXPECT_TRUE(DrawableCache.GetDrawLists().IsEmpty());
}

TEST(RadientTesseraDrawableCacheTest, SharesSkinDataAcrossRenderableEntitiesAndPrimitives)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();
    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-skin", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);

    const RadientEntityID Entity = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    RadientSkeletonJointDesc SkeletonJoint;
    RadientSkeletonDesc      SkeletonDesc;
    SkeletonDesc.Name       = "Drawable cache skeleton";
    SkeletonDesc.pJoints    = &SkeletonJoint;
    SkeletonDesc.JointCount = 1;

    RefCntAutoPtr<IRadientSkeletonAsset> pSkeleton;
    ASSERT_EQ(pAssetManager->CreateSkeleton(SkeletonDesc, pSkeleton.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RadientSkinJointBindingDesc SkinJoint;
    SkinJoint.SkeletonJointIndex = 0;
    RadientSkinDesc SkinDesc;
    SkinDesc.Name       = "Drawable cache skin";
    SkinDesc.pSkeleton  = pSkeleton;
    SkinDesc.pJoints    = &SkinJoint;
    SkinDesc.JointCount = 1;

    RefCntAutoPtr<IRadientSkinAsset> pSkin;
    ASSERT_EQ(pAssetManager->CreateSkin(SkinDesc, pSkin.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientSkeletonPose> pPose;
    ASSERT_EQ(pSkeleton->CreatePose(pPose.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetSkin(Entity, {pSkin, pPose}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    ExpectDrawableChangeCounts(DrawableCache, 0u, 0u, 6u);

    std::vector<const RadientDrawableSlot*> Slots = GetDrawableSlotsForEntity(DrawableCache, Entity);
    ASSERT_EQ(Slots.size(), 6u);
    RadientTesseraSkinAttachment* const pFirstAttachment = Slots.front()->pSkinAttachment;
    ASSERT_NE(pFirstAttachment, nullptr);
    RadientTesseraSkinData& SharedSkinData = pFirstAttachment->SkinData;
    EXPECT_EQ(SharedSkinData.GetSkin(), pSkin.RawPtr());
    EXPECT_EQ(SharedSkinData.GetPose(), pPose.RawPtr());
    for (const RadientDrawableSlot* pSlot : Slots)
    {
        EXPECT_EQ(pSlot->pSkinAttachment, pFirstAttachment);
        EXPECT_EQ(&pSlot->pSkinAttachment->SkinData, &SharedSkinData);
        EXPECT_FALSE(pSlot->pSkinAttachment->SkeletonToMeshTransform.has_value());
    }

    EXPECT_EQ(DrawableCache.PrepareSkinningData(1), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareSkinningData(1), RADIENT_STATUS_NO_CHANGE);
    pScene->ClearPendingRenderChanges();

    const RadientEntityID SecondEntity =
        AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
    ASSERT_NE(SecondEntity, InvalidRadientEntityID);

    RadientSkinComponent SecondSkin{pSkin, pPose};
    SecondSkin.SkeletonToMeshTransform =
        RadientMath::TransformToMatrix(MakeTranslation(4.f, 0.f, 0.f));
    ASSERT_EQ(pWriter->SetSkin(SecondEntity, SecondSkin), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);

    // The attachment transform is not part of the palette key. Both entities
    // therefore share one skin/pose allocation while retaining their own
    // skeleton-to-mesh corrections.
    Slots = GetDrawableSlotsForEntity(DrawableCache, Entity);
    ASSERT_EQ(Slots.size(), 6u);
    for (const RadientDrawableSlot* pSlot : Slots)
    {
        EXPECT_EQ(pSlot->pSkinAttachment, pFirstAttachment);
        EXPECT_EQ(&pSlot->pSkinAttachment->SkinData, &SharedSkinData);
        EXPECT_FALSE(pSlot->pSkinAttachment->SkeletonToMeshTransform.has_value());
    }

    std::vector<const RadientDrawableSlot*> SecondSlots =
        GetDrawableSlotsForEntity(DrawableCache, SecondEntity);
    ASSERT_EQ(SecondSlots.size(), 6u);
    RadientTesseraSkinAttachment* const pSecondAttachment = SecondSlots.front()->pSkinAttachment;
    ASSERT_NE(pSecondAttachment, nullptr);
    EXPECT_NE(pSecondAttachment, pFirstAttachment);
    for (const RadientDrawableSlot* pSlot : SecondSlots)
    {
        EXPECT_EQ(pSlot->pSkinAttachment, pSecondAttachment);
        EXPECT_EQ(&pSlot->pSkinAttachment->SkinData, &SharedSkinData);
        ASSERT_TRUE(pSlot->pSkinAttachment->SkeletonToMeshTransform.has_value());
        EXPECT_EQ(*pSlot->pSkinAttachment->SkeletonToMeshTransform, SecondSkin.SkeletonToMeshTransform);
    }

    // Advancing the frame with an unchanged shared pose does not prepare a
    // duplicate palette for the second entity.
    EXPECT_EQ(DrawableCache.PrepareSkinningData(2), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(DrawableCache.PrepareSkinningData(2), RADIENT_STATUS_NO_CHANGE);
    pScene->ClearPendingRenderChanges();

    RefCntAutoPtr<IRadientSkeletonPose> pSecondPose;
    ASSERT_EQ(pSkeleton->CreatePose(pSecondPose.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    SecondSkin.pPose = pSecondPose;
    ASSERT_EQ(pWriter->SetSkin(SecondEntity, SecondSkin), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);

    // Adding another cache key may rehash the table, but heap-owned palette
    // data keeps existing drawable pointers stable.
    Slots = GetDrawableSlotsForEntity(DrawableCache, Entity);
    ASSERT_EQ(Slots.size(), 6u);
    for (const RadientDrawableSlot* pSlot : Slots)
        EXPECT_EQ(&pSlot->pSkinAttachment->SkinData, &SharedSkinData);

    SecondSlots = GetDrawableSlotsForEntity(DrawableCache, SecondEntity);
    ASSERT_EQ(SecondSlots.size(), 6u);
    RadientTesseraSkinAttachment* const pRetargetedSecondAttachment = SecondSlots.front()->pSkinAttachment;
    ASSERT_NE(pRetargetedSecondAttachment, nullptr);
    RadientTesseraSkinData& SecondSkinData = SecondSlots.front()->pSkinAttachment->SkinData;
    EXPECT_NE(&SecondSkinData, &SharedSkinData);
    for (const RadientDrawableSlot* pSlot : SecondSlots)
    {
        EXPECT_EQ(pSlot->pSkinAttachment, pRetargetedSecondAttachment);
        EXPECT_EQ(&pSlot->pSkinAttachment->SkinData, &SecondSkinData);
        ASSERT_TRUE(pSlot->pSkinAttachment->SkeletonToMeshTransform.has_value());
        EXPECT_EQ(*pSlot->pSkinAttachment->SkeletonToMeshTransform, SecondSkin.SkeletonToMeshTransform);
    }

    EXPECT_EQ(DrawableCache.PrepareSkinningData(3), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareSkinningData(3), RADIENT_STATUS_NO_CHANGE);
    pScene->ClearPendingRenderChanges();

    // A changed palette must produce OK even when another renderable remains
    // unchanged.
    RefCntAutoPtr<IRadientSkeletonPoseWriter> pPoseWriter;
    ASSERT_EQ(pPose->CreateWriter(pPoseWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    const RadientTransform UpdatedJointTransform = MakeTranslation(2.f, 0.f, 0.f);
    ASSERT_EQ(pPoseWriter->SetJointLocalTransforms(0, 1, &UpdatedJointTransform), RADIENT_STATUS_OK);
    ASSERT_EQ(pPoseWriter->Commit(True), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareSkinningData(4), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareSkinningData(4), RADIENT_STATUS_NO_CHANGE);
    // The first stationary subsequent frame collapses previous onto current.
    EXPECT_EQ(DrawableCache.PrepareSkinningData(5), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareSkinningData(5), RADIENT_STATUS_NO_CHANGE);

    // Retargeting the first entity to the second pose reuses its existing
    // cache entry rather than allocating a third palette.
    ASSERT_EQ(pWriter->SetSkin(Entity, {pSkin, pSecondPose}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);

    Slots = GetDrawableSlotsForEntity(DrawableCache, Entity);
    ASSERT_EQ(Slots.size(), 6u);
    for (const RadientDrawableSlot* pSlot : Slots)
    {
        ASSERT_NE(pSlot->pSkinAttachment, nullptr);
        EXPECT_EQ(&pSlot->pSkinAttachment->SkinData, &SecondSkinData);
        EXPECT_FALSE(pSlot->pSkinAttachment->SkeletonToMeshTransform.has_value());
    }
    pScene->ClearPendingRenderChanges();

    ASSERT_EQ(pWriter->RemoveComponent(Entity, RADIENT_COMPONENT_TYPE_SKIN), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);

    Slots = GetDrawableSlotsForEntity(DrawableCache, Entity);
    ASSERT_EQ(Slots.size(), 6u);
    for (const RadientDrawableSlot* pSlot : Slots)
        EXPECT_EQ(pSlot->pSkinAttachment, nullptr);

    // Releasing one user must keep the shared palette alive for the other.
    SecondSlots = GetDrawableSlotsForEntity(DrawableCache, SecondEntity);
    ASSERT_EQ(SecondSlots.size(), 6u);
    for (const RadientDrawableSlot* pSlot : SecondSlots)
        EXPECT_EQ(&pSlot->pSkinAttachment->SkinData, &SecondSkinData);

    RefCntAutoPtr<IRadientSkeletonPoseWriter> pSecondPoseWriter;
    ASSERT_EQ(pSecondPose->CreateWriter(pSecondPoseWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    const RadientTransform SecondUpdatedJointTransform = MakeTranslation(3.f, 0.f, 0.f);
    ASSERT_EQ(pSecondPoseWriter->SetJointLocalTransforms(0, 1, &SecondUpdatedJointTransform), RADIENT_STATUS_OK);
    ASSERT_EQ(pSecondPoseWriter->Commit(True), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareSkinningData(5), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareSkinningData(5), RADIENT_STATUS_NO_CHANGE);
    // The first stationary subsequent frame collapses previous onto current.
    EXPECT_EQ(DrawableCache.PrepareSkinningData(6), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareSkinningData(6), RADIENT_STATUS_NO_CHANGE);

    pScene->ClearPendingRenderChanges();
    ASSERT_EQ(pWriter->DestroyEntity(SecondEntity), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareSkinningData(7), RADIENT_STATUS_NO_CHANGE);
}

TEST(RadientTesseraDrawableCacheTest, PreparesOnlyEffectivelyVisibleSharedSkinData)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();
    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-skin-visibility", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);

    RadientEntityID HiddenParent = InvalidRadientEntityID;
    ASSERT_EQ(pWriter->CreateEntity({}, HiddenParent), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    const RadientEntityID HiddenEntity =
        AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh, HiddenParent);
    const RadientEntityID VisibleEntity =
        AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
    ASSERT_NE(HiddenEntity, InvalidRadientEntityID);
    ASSERT_NE(VisibleEntity, InvalidRadientEntityID);

    TestSkinningObjects Skinning = CreateTestSkinningObjects();
    ASSERT_NE(Skinning.pSkin, nullptr);
    ASSERT_NE(Skinning.pPose, nullptr);

    ASSERT_EQ(pWriter->SetSkin(HiddenEntity, {Skinning.pSkin, Skinning.pPose}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetSkin(VisibleEntity, {Skinning.pSkin, Skinning.pPose}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetEntityOwnVisibility(HiddenParent, False), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();

    const std::vector<const RadientDrawableSlot*> HiddenSlots =
        GetDrawableSlotsForEntity(DrawableCache, HiddenEntity);
    const std::vector<const RadientDrawableSlot*> VisibleSlots =
        GetDrawableSlotsForEntity(DrawableCache, VisibleEntity);
    ASSERT_FALSE(HiddenSlots.empty());
    ASSERT_FALSE(VisibleSlots.empty());
    ASSERT_NE(HiddenSlots.front()->pSkinAttachment, nullptr);
    ASSERT_NE(VisibleSlots.front()->pSkinAttachment, nullptr);

    RadientTesseraSkinAttachment* const pHiddenAttachment  = HiddenSlots.front()->pSkinAttachment;
    RadientTesseraSkinAttachment* const pVisibleAttachment = VisibleSlots.front()->pSkinAttachment;
    RadientTesseraSkinData&             SharedSkinData     = pHiddenAttachment->SkinData;
    EXPECT_EQ(&pVisibleAttachment->SkinData, &SharedSkinData);

    // One visible attachment is sufficient to prepare the shared palette.
    ASSERT_EQ(DrawableCache.PrepareSkinningData(1), RADIENT_STATUS_OK);
    const Uint64 PreparedPoseVersion = SharedSkinData.GetPreparedPoseVersion();

    RefCntAutoPtr<IRadientSkeletonPoseWriter> pPoseWriter;
    ASSERT_EQ(Skinning.pPose->CreateWriter(pPoseWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    const RadientTransform UpdatedTransform = MakeTranslation(2.f, 0.f, 0.f);
    ASSERT_EQ(pPoseWriter->SetJointLocalTransforms(0, 1, &UpdatedTransform), RADIENT_STATUS_OK);
    ASSERT_EQ(pPoseWriter->Commit(True), RADIENT_STATUS_OK);
    ASSERT_NE(Skinning.pPose->GetVersion(), PreparedPoseVersion);

    ASSERT_EQ(pWriter->SetEntityOwnVisibility(VisibleEntity, False), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();

    // No attachment is visible, so the changed pose remains unprepared.
    EXPECT_EQ(DrawableCache.PrepareSkinningData(2), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(SharedSkinData.GetPreparedPoseVersion(), PreparedPoseVersion);

    ASSERT_EQ(pWriter->SetEntityOwnVisibility(HiddenParent, True), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();

    // Reappearing after a skipped frame publishes the latest pose without
    // retaining stale motion history from the last visible frame.
    ASSERT_EQ(DrawableCache.PrepareSkinningData(4), RADIENT_STATUS_OK);
    EXPECT_EQ(SharedSkinData.GetPreparedPoseVersion(), Skinning.pPose->GetVersion());
    EXPECT_EQ(SharedSkinData.GetPreviousFirstJoint(), SharedSkinData.GetFirstJoint());

    // Removing a non-last association moves the final attachment into its
    // place without invalidating the shared palette or its visibility data.
    ASSERT_NE(pHiddenAttachment->CacheEntryAttachmentIndex,
              pVisibleAttachment->CacheEntryAttachmentIndex);
    const bool                          RemoveHiddenAttachment = pHiddenAttachment->CacheEntryAttachmentIndex == 0;
    RadientTesseraSkinAttachment* const pRemainingAttachment =
        RemoveHiddenAttachment ? pVisibleAttachment : pHiddenAttachment;
    const RadientEntityID RemovedEntity =
        RemoveHiddenAttachment ? HiddenEntity : VisibleEntity;
    const RadientEntityID RemainingEntity =
        RemoveHiddenAttachment ? VisibleEntity : HiddenEntity;

    ASSERT_EQ(pWriter->DestroyEntity(RemovedEntity), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();
    EXPECT_EQ(pRemainingAttachment->CacheEntryAttachmentIndex, 0u);

    EXPECT_TRUE(RADIENT_SUCCEEDED(pWriter->SetEntityOwnVisibility(RemainingEntity, True)));
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_TRUE(RADIENT_SUCCEEDED(MeshProvider.SyncScene(DrawableCache, *pScene)));
    pScene->ClearPendingRenderChanges();

    const RadientTransform SecondUpdatedTransform = MakeTranslation(3.f, 0.f, 0.f);
    ASSERT_EQ(pPoseWriter->SetJointLocalTransforms(0, 1, &SecondUpdatedTransform), RADIENT_STATUS_OK);
    ASSERT_EQ(pPoseWriter->Commit(True), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareSkinningData(5), RADIENT_STATUS_OK);

    ASSERT_EQ(pWriter->RemoveComponent(RemainingEntity, RADIENT_COMPONENT_TYPE_SKIN), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();
    EXPECT_EQ(DrawableCache.PrepareSkinningData(6), RADIENT_STATUS_NO_CHANGE);
}

TEST(RadientTesseraDrawableCacheTest, SharesAndPreparesVisibleMorphWeights)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider, 1};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();
    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitSinglePrimitiveTestModel(Model);

    RefCntAutoPtr<TestMorphMeshAsset> pMorphMesh{
        MakeNewRCObj<TestMorphMeshAsset>()("mesh://drawable-cache-morph", Uint64{1})};
    RefCntAutoPtr<IRadientMeshAsset> pMesh{pMorphMesh};
    ASSERT_NE(pMesh, nullptr);

    RefCntAutoPtr<IRadientMorphTargetWeights> pWeights;
    ASSERT_EQ(pMesh->CreateMorphTargetWeights(pWeights.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pWeights, nullptr);

    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
    auto pGeometryData                                             = pMorphMesh->CreateGeometryData(3);
    MeshProvider.Meshes[pMesh].Mesh.Geometries[0].pMorphTargetData = pGeometryData.get();
    RefCntAutoPtr<IRadientSceneWriter> pWriter                     = RadientSceneWriterImpl::Create(pScene);
    ASSERT_NE(pWriter, nullptr);

    const RadientEntityID FirstEntity  = AddRenderableEntity(*pWriter, pMesh);
    const RadientEntityID SecondEntity = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_EQ(pWriter->SetMorph(FirstEntity, {pWeights}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetMorph(SecondEntity, {pWeights}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();

    const std::vector<const RadientDrawableSlot*> FirstSlots =
        GetDrawableSlotsForEntity(DrawableCache, FirstEntity);
    const std::vector<const RadientDrawableSlot*> SecondSlots =
        GetDrawableSlotsForEntity(DrawableCache, SecondEntity);
    ASSERT_EQ(FirstSlots.size(), 1u);
    ASSERT_EQ(SecondSlots.size(), 1u);
    ASSERT_NE(FirstSlots.front()->pMorphAttachment, nullptr);
    ASSERT_NE(SecondSlots.front()->pMorphAttachment, nullptr);
    EXPECT_NE(FirstSlots.front()->pMorphAttachment, SecondSlots.front()->pMorphAttachment);

    RadientTesseraMorphData& SharedMorphData = FirstSlots.front()->pMorphAttachment->MorphData;
    EXPECT_EQ(&SecondSlots.front()->pMorphAttachment->MorphData, &SharedMorphData);
    const Uint32 FirstGeometry  = FirstSlots.front()->pMorphAttachment->GeometryIndex;
    const Uint32 SecondGeometry = SecondSlots.front()->pMorphAttachment->GeometryIndex;
    EXPECT_EQ(FirstGeometry, SecondGeometry);
    ASSERT_EQ(DrawableCache.PrepareMorphTargetData(1), RADIENT_STATUS_OK);
    EXPECT_EQ(SharedMorphData.GetShaderAttribs(FirstGeometry, false), SharedMorphData.GetShaderAttribs(SecondGeometry, false));
    EXPECT_EQ(SharedMorphData.GetActiveTargetCount(false), 1u);
    EXPECT_EQ(SharedMorphData.GetPreparedWeightsVersion(), pWeights->GetVersion());

    const std::array<Float32, 2> UpdatedWeights{1.f, 0.f};
    ASSERT_EQ(pWeights->SetWeights(0, 2, UpdatedWeights.data()), RADIENT_STATUS_OK);
    ASSERT_EQ(DrawableCache.PrepareMorphTargetData(2), RADIENT_STATUS_OK);
    EXPECT_EQ(SharedMorphData.GetPreparedWeightsVersion(), pWeights->GetVersion());
    EXPECT_EQ(DrawableCache.PrepareMorphTargetData(2), RADIENT_STATUS_NO_CHANGE);

    // A geometry stays active while any entity using it is visible. Hidden
    // entities reference the same prepared records, not separate stale copies.
    const auto* const pPreviousPalette = SharedMorphData.GetShaderAttribs(FirstGeometry, false);
    ASSERT_EQ(pWriter->SetEntityOwnVisibility(FirstEntity, False), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();
    const std::array<Float32, 2> VisibleWeights{0.f, 0.5f};
    ASSERT_EQ(pWeights->SetWeights(0, 2, VisibleWeights.data()), RADIENT_STATUS_OK);
    ASSERT_EQ(DrawableCache.PrepareMorphTargetData(3), RADIENT_STATUS_OK);
    EXPECT_FLOAT_EQ(pPreviousPalette[0].Weight, 1.f);
    EXPECT_EQ(SharedMorphData.GetPreparationStatus(), RADIENT_STATUS_OK);
    EXPECT_FLOAT_EQ(SharedMorphData.GetShaderAttribs(FirstGeometry, false)[0].Weight, 0.5f);
    EXPECT_EQ(SharedMorphData.GetShaderAttribs(FirstGeometry, false), SharedMorphData.GetShaderAttribs(SecondGeometry, false));

    ASSERT_EQ(pWriter->SetEntityOwnVisibility(FirstEntity, True), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();
    // Showing another entity does not invalidate the shared geometry records.
    ASSERT_EQ(DrawableCache.PrepareMorphTargetData(3), RADIENT_STATUS_NO_CHANGE);
    EXPECT_FLOAT_EQ(SharedMorphData.GetShaderAttribs(FirstGeometry, false)[0].Weight, 0.5f);
    EXPECT_FLOAT_EQ(SharedMorphData.GetShaderAttribs(FirstGeometry, true)[0].Weight, 1.f);
    EXPECT_EQ(DrawableCache.PrepareMorphTargetData(3), RADIENT_STATUS_NO_CHANGE);

    ASSERT_EQ(pWriter->SetEntityOwnVisibility(FirstEntity, False), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetEntityOwnVisibility(SecondEntity, False), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();

    const Uint64                 HiddenPreparedVersion = SharedMorphData.GetPreparedWeightsVersion();
    const std::array<Float32, 2> HiddenWeights{0.f, 0.75f};
    ASSERT_EQ(pWeights->SetWeights(0, 2, HiddenWeights.data()), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareMorphTargetData(3), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(SharedMorphData.GetPreparedWeightsVersion(), HiddenPreparedVersion);

    ASSERT_EQ(pWriter->SetEntityOwnVisibility(SecondEntity, True), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();

    ASSERT_EQ(DrawableCache.PrepareMorphTargetData(5), RADIENT_STATUS_OK);
    EXPECT_EQ(SharedMorphData.GetPreparedWeightsVersion(), pWeights->GetVersion());
    EXPECT_EQ(SharedMorphData.GetActiveTargetCount(true), SharedMorphData.GetActiveTargetCount(false));

    ASSERT_EQ(pWriter->RemoveComponent(SecondEntity, RADIENT_COMPONENT_TYPE_MORPH), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);

    const std::vector<const RadientDrawableSlot*> UpdatedSecondSlots =
        GetDrawableSlotsForEntity(DrawableCache, SecondEntity);
    ASSERT_EQ(UpdatedSecondSlots.size(), 1u);
    EXPECT_EQ(UpdatedSecondSlots.front()->pMorphAttachment, nullptr);
    pScene->ClearPendingRenderChanges();

    RefCntAutoPtr<IRadientMorphTargetWeights> pReplacementWeights;
    ASSERT_EQ(pMesh->CreateMorphTargetWeights(pReplacementWeights.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetMorph(FirstEntity, {pReplacementWeights}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetMorph(SecondEntity, {pReplacementWeights}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();

    const auto ReplacementSlots = GetDrawableSlotsForEntity(DrawableCache, SecondEntity);
    ASSERT_EQ(ReplacementSlots.size(), 1u);
    ASSERT_NE(ReplacementSlots[0]->pMorphAttachment, nullptr);
    EXPECT_EQ(ReplacementSlots[0]->pMorphAttachment->MorphData.GetWeights(), pReplacementWeights);
    ASSERT_EQ(DrawableCache.PrepareMorphTargetData(6), RADIENT_STATUS_OK);

    // Removing the first association moves the second one in the shared cache.
    ASSERT_EQ(pWriter->RemoveComponent(FirstEntity, RADIENT_COMPONENT_TYPE_MORPH), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();
    ASSERT_EQ(pWriter->RemoveComponent(SecondEntity, RADIENT_COMPONENT_TYPE_MORPH), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareMorphTargetData(7), RADIENT_STATUS_NO_CHANGE);
}

TEST(RadientTesseraDrawableCacheTest, GroupsVisibleMorphBindingsByWeightsObject)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider, 1};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();
    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitSinglePrimitiveTestModel(Model);
    RefCntAutoPtr<TestMorphMeshAsset> pMesh{
        MakeNewRCObj<TestMorphMeshAsset>()("mesh://drawable-cache-independent-morph", Uint64{1})};
    auto pGeometryData = pMesh->CreateGeometryData(3);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
    MeshProvider.Meshes[pMesh].Mesh.Geometries[0].pMorphTargetData = pGeometryData.get();

    std::array<RefCntAutoPtr<IRadientMorphTargetWeights>, 2> Weights;
    std::array<Float32, 2>                                   ExpectedWeights{0.5f, -0.75f};
    for (size_t Index = 0; Index < Weights.size(); ++Index)
    {
        ASSERT_EQ(pMesh->CreateMorphTargetWeights(Weights[Index].GetAddressOfEmpty()), RADIENT_STATUS_OK);
        const std::array<Float32, 2> Values{ExpectedWeights[Index], 0.f};
        ASSERT_EQ(Weights[Index]->SetWeights(0, 2, Values.data()), RADIENT_STATUS_OK);
    }

    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    std::array<RadientEntityID, 4>     Entities{};
    for (size_t Index = 0; Index < Entities.size(); ++Index)
    {
        Entities[Index] = AddRenderableEntity(*pWriter, pMesh);
        ASSERT_EQ(pWriter->SetMorph(Entities[Index], {Weights[Index % Weights.size()]}), RADIENT_STATUS_OK);
    }
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();
    ASSERT_EQ(DrawableCache.PrepareMorphTargetData(1), RADIENT_STATUS_OK);

    const auto ExpectWeights = [&] {
        for (size_t Index = 0; Index < Entities.size(); ++Index)
        {
            const auto Slots = GetDrawableSlotsForEntity(DrawableCache, Entities[Index]);
            ASSERT_EQ(Slots.size(), 1u);
            ASSERT_NE(Slots[0]->pMorphAttachment, nullptr);
            const auto& Attachment = *Slots[0]->pMorphAttachment;
            ASSERT_EQ(Attachment.MorphData.GetPreparationStatus(), RADIENT_STATUS_OK);
            EXPECT_EQ(Attachment.MorphData.GetWeights(), Weights[Index % Weights.size()]);
            EXPECT_FLOAT_EQ(Attachment.MorphData.GetShaderAttribs(Attachment.GeometryIndex, false)[0].Weight, ExpectedWeights[Index % Weights.size()]);
        }
    };
    ExpectWeights();
    EXPECT_EQ(DrawableCache.PrepareMorphTargetData(1), RADIENT_STATUS_NO_CHANGE);

    // Each weights object remains visible while at least one entity uses it.
    ASSERT_EQ(pWriter->SetEntityOwnVisibility(Entities[0], False), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetEntityOwnVisibility(Entities[1], False), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareMorphTargetData(2), RADIENT_STATUS_NO_CHANGE);
    ExpectWeights();
    pScene->ClearPendingRenderChanges();

    // Entity 0 is hidden. Removing entity 2's morph leaves their shared weights
    // cached but invisible. Reattaching them should publish the pending edit.
    ASSERT_EQ(pWriter->RemoveComponent(Entities[2], RADIENT_COMPONENT_TYPE_MORPH), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();

    ExpectedWeights[0] = 0.25f;
    ASSERT_EQ(Weights[0]->SetWeights(0, 1, &ExpectedWeights[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareMorphTargetData(3), RADIENT_STATUS_NO_CHANGE);

    ASSERT_EQ(pWriter->SetMorph(Entities[2], {Weights[0]}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(DrawableCache.PrepareMorphTargetData(4), RADIENT_STATUS_OK);
    ExpectWeights();
}

TEST(RadientTesseraDrawableCacheTest, PendingMorphSetupSurvivesUnrelatedComponentRemoval)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider, 1};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();
    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitSinglePrimitiveTestModel(Model);
    RefCntAutoPtr<TestMorphMeshAsset> pMesh{
        MakeNewRCObj<TestMorphMeshAsset>()("mesh://drawable-cache-pending-morph", Uint64{1})};
    auto pGeometryData = pMesh->CreateGeometryData(3);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_PENDING);
    MeshProvider.Meshes[pMesh].Mesh.Geometries[0].pMorphTargetData = pGeometryData.get();

    RefCntAutoPtr<IRadientMorphTargetWeights> pWeights;
    ASSERT_EQ(pMesh->CreateMorphTargetWeights(pWeights.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientSceneWriter> pWriter      = RadientSceneWriterImpl::Create(pScene);
    const RadientEntityID              FirstEntity  = AddRenderableEntity(*pWriter, pMesh);
    const RadientEntityID              SecondEntity = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_EQ(pWriter->SetMorph(FirstEntity, {pWeights}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetMorph(SecondEntity, {pWeights}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_TRUE(DrawableCache.HasPendingRenderables());
    EXPECT_EQ(DrawableCache.PrepareMorphTargetData(1), RADIENT_STATUS_NO_CHANGE);
    pScene->ClearPendingRenderChanges();

    // Removing another component may relocate the second entity's storage.
    // Pending setup must retain weights, not a pointer into that storage.
    ASSERT_EQ(pWriter->RemoveComponent(FirstEntity, RADIENT_COMPONENT_TYPE_MORPH), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();

    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_FALSE(DrawableCache.HasPendingRenderables());
    const auto FirstSlots  = GetDrawableSlotsForEntity(DrawableCache, FirstEntity);
    const auto SecondSlots = GetDrawableSlotsForEntity(DrawableCache, SecondEntity);
    ASSERT_EQ(FirstSlots.size(), 1u);
    ASSERT_EQ(SecondSlots.size(), 1u);
    EXPECT_EQ(FirstSlots[0]->pMorphAttachment, nullptr);
    ASSERT_NE(SecondSlots[0]->pMorphAttachment, nullptr);
    EXPECT_EQ(SecondSlots[0]->pMorphAttachment->MorphData.GetWeights(), pWeights);
    EXPECT_EQ(DrawableCache.PrepareMorphTargetData(1), RADIENT_STATUS_OK);
}

TEST(RadientTesseraDrawableCacheTest, InitializesAllMorphGeometriesAfterMeshBecomesReady)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider, 1};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();
    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitSinglePrimitiveTestModel(Model);
    RefCntAutoPtr<TestMorphMeshAsset> pMesh{
        MakeNewRCObj<TestMorphMeshAsset>()("mesh://drawable-cache-morph-geometries", Uint64{1})};
    auto pFirstGeometry  = pMesh->CreateGeometryData(3);
    auto pSecondGeometry = pMesh->CreateGeometryData(6);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_PENDING);

    RadientDrawableMesh&              Mesh         = MeshProvider.Meshes[pMesh].Mesh;
    const RadientDrawableMeshGeometry BaseGeometry = Mesh.Geometries[0];
    Mesh.Geometries.resize(3, BaseGeometry);
    Mesh.Geometries[0].pMorphTargetData          = pFirstGeometry.get();
    Mesh.Geometries[0].MorphTargetDataOffset     = 64;
    Mesh.Geometries[1].pMorphTargetData          = pSecondGeometry.get();
    Mesh.Geometries[1].MorphTargetDataOffset     = 512;
    const RadientDrawableMeshPrimitive Primitive = Mesh.Primitives[0];
    Mesh.Primitives.resize(4, Primitive);
    Mesh.Primitives[2].GeometryIndex = 1;
    Mesh.Primitives[3].GeometryIndex = 2;

    RefCntAutoPtr<IRadientMorphTargetWeights> pWeights;
    ASSERT_EQ(pMesh->CreateMorphTargetWeights(pWeights.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    const RadientEntityID              Entity  = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_EQ(pWriter->SetMorph(Entity, {pWeights}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_TRUE(DrawableCache.HasPendingRenderables());
    EXPECT_TRUE(GetDrawableSlotsForEntity(DrawableCache, Entity).empty());
    EXPECT_EQ(DrawableCache.PrepareMorphTargetData(1), RADIENT_STATUS_NO_CHANGE);
    pScene->ClearPendingRenderChanges();

    // Pending mesh resolution must use the latest scene component, without
    // creating or preparing palettes for either weights object beforehand.
    RefCntAutoPtr<IRadientMorphTargetWeights> pReplacementWeights;
    ASSERT_EQ(pMesh->CreateMorphTargetWeights(pReplacementWeights.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetMorph(Entity, {pReplacementWeights}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_TRUE(DrawableCache.HasPendingRenderables());
    EXPECT_TRUE(GetDrawableSlotsForEntity(DrawableCache, Entity).empty());
    EXPECT_EQ(DrawableCache.PrepareMorphTargetData(1), RADIENT_STATUS_NO_CHANGE);
    pScene->ClearPendingRenderChanges();
    pWeights = pReplacementWeights;

    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_FALSE(DrawableCache.HasPendingRenderables());
    pScene->ClearPendingRenderChanges();

    const auto Slots = GetDrawableSlotsForEntity(DrawableCache, Entity);
    ASSERT_EQ(Slots.size(), 4u);
    ASSERT_NE(Slots[0]->pMorphAttachment, nullptr);
    ASSERT_NE(Slots[2]->pMorphAttachment, nullptr);
    EXPECT_EQ(Slots[0]->pMorphAttachment, Slots[1]->pMorphAttachment);
    EXPECT_NE(Slots[0]->pMorphAttachment, Slots[2]->pMorphAttachment);
    EXPECT_EQ(&Slots[0]->pMorphAttachment->MorphData, &Slots[2]->pMorphAttachment->MorphData);
    EXPECT_EQ(Slots[0]->pMorphAttachment->MorphData.GetWeights(), pWeights);
    EXPECT_EQ(Slots[3]->pMorphAttachment, nullptr);

    ASSERT_EQ(DrawableCache.PrepareMorphTargetData(1), RADIENT_STATUS_OK);
    const auto ExpectOffsets = [&](const RadientTesseraMorphAttachment& Attachment,
                                   bool Previous, Uint32 TargetIndex, Float32 Weight,
                                   const RadientMorphTargetData& Geometry, Uint32 BaseOffset) {
        ASSERT_EQ(Attachment.MorphData.GetPreparationStatus(), RADIENT_STATUS_OK);
        ASSERT_EQ(Attachment.MorphData.GetActiveTargetCount(Previous), 1u);
        const auto& Attribs = Attachment.MorphData.GetShaderAttribs(Attachment.GeometryIndex, Previous)[0];
        EXPECT_FLOAT_EQ(Attribs.Weight, Weight);
        EXPECT_EQ(Attribs.PositionDeltaOffset,
                  (BaseOffset + Geometry.GetAttributeDataOffset(TargetIndex, 0)) / sizeof(Float32));
    };
    ExpectOffsets(*Slots[0]->pMorphAttachment, false, 1, -0.5f, *pFirstGeometry, 64);
    ExpectOffsets(*Slots[2]->pMorphAttachment, false, 1, -0.5f, *pSecondGeometry, 512);

    const std::array<Float32, 2> UpdatedWeights{1.f, 0.f};
    ASSERT_EQ(pWeights->SetWeights(0, 2, UpdatedWeights.data()), RADIENT_STATUS_OK);
    ASSERT_EQ(DrawableCache.PrepareMorphTargetData(2), RADIENT_STATUS_OK);
    ExpectOffsets(*Slots[0]->pMorphAttachment, false, 0, 1.f, *pFirstGeometry, 64);
    ExpectOffsets(*Slots[2]->pMorphAttachment, false, 0, 1.f, *pSecondGeometry, 512);
    ExpectOffsets(*Slots[0]->pMorphAttachment, true, 1, -0.5f, *pFirstGeometry, 64);
    ExpectOffsets(*Slots[2]->pMorphAttachment, true, 1, -0.5f, *pSecondGeometry, 512);

    // Non-morph changes must preserve the resolved attachments and palette.
    auto* const                  pFirstAttachment  = Slots[0]->pMorphAttachment;
    auto* const                  pSecondAttachment = Slots[2]->pMorphAttachment;
    RadientMeshRendererComponent Renderer;
    Renderer.VisibilityMask = 0x1234u;
    ASSERT_EQ(pWriter->SetMeshRenderer(Entity, Renderer), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(Slots[0]->pMorphAttachment, pFirstAttachment);
    EXPECT_EQ(Slots[2]->pMorphAttachment, pSecondAttachment);
}

TEST(RadientTesseraDrawableCacheTest, WorldMatrixPointerTracksHierarchyWithoutDrawableUpdate)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-world-matrix-change", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
    const RadientEntityID Entity = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    const RadientDrawableSlot* pSlot = GetFirstDrawableSlot(DrawableCache);
    ASSERT_NE(pSlot, nullptr);
    ASSERT_NE(pSlot->pWorldMatrix, nullptr);

    const RadientMatrix4x4* const pWorldMatrix = pSlot->pWorldMatrix;
    ExpectMatrixNear(*pWorldMatrix, RadientMath::TransformToMatrix(MakeTranslation(0.f, 0.f, 0.f)));

    // Reparenting under a transformed parent changes the world matrix contents,
    // but drawable slots keep a stable pointer to the entity's world matrix.
    RadientEntityDesc ParentDesc;
    ParentDesc.Transform = MakeTranslation(10.f, 0.f, 0.f);

    RadientEntityID Parent = InvalidRadientEntityID;
    EXPECT_EQ(pWriter->CreateEntity(ParentDesc, Parent), RADIENT_STATUS_OK);
    ASSERT_NE(Parent, InvalidRadientEntityID);
    EXPECT_EQ(pWriter->SetParent(Entity, Parent, False), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_EQ(pSlot->pWorldMatrix, pWorldMatrix);
    ExpectMatrixNear(*pWorldMatrix, RadientMath::TransformToMatrix(MakeTranslation(10.f, 0.f, 0.f)));

    // Direct transform edits are mutable frame data as well. They must update
    // through the same pointer without causing a renderable-list update.
    EXPECT_EQ(pWriter->SetLocalTransform(Entity, MakeTranslation(2.f, 0.f, 0.f)), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_EQ(pSlot->pWorldMatrix, pWorldMatrix);
    ExpectMatrixNear(*pWorldMatrix, RadientMath::TransformToMatrix(MakeTranslation(12.f, 0.f, 0.f)));
}

TEST(RadientTesseraDrawableCacheTest, VisibilityPointerTracksHierarchyWithoutDrawableUpdate)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);

    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-visibility-change", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
    const RadientEntityID Entity = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
    ASSERT_NE(Entity, InvalidRadientEntityID);

    const RadientDrawableSlot* pSlot = GetFirstDrawableSlot(DrawableCache);
    ASSERT_NE(pSlot, nullptr);
    ASSERT_NE(pSlot->pEffectiveVisible, nullptr);

    const Bool* const pEffectiveVisible = pSlot->pEffectiveVisible;
    EXPECT_TRUE(*pEffectiveVisible);

    // Parenting under a hidden entity changes effective visibility through the
    // cached visibility pointer, without rebuilding drawables.
    RadientEntityDesc HiddenParentDesc;
    HiddenParentDesc.Flags = RADIENT_ENTITY_FLAG_NONE;

    RadientEntityID HiddenParent = InvalidRadientEntityID;
    EXPECT_EQ(pWriter->CreateEntity(HiddenParentDesc, HiddenParent), RADIENT_STATUS_OK);
    ASSERT_NE(HiddenParent, InvalidRadientEntityID);
    EXPECT_EQ(pWriter->SetParent(Entity, HiddenParent, False), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_EQ(pSlot->pEffectiveVisible, pEffectiveVisible);
    EXPECT_FALSE(*pEffectiveVisible);

    // Removing the parent restores effective visibility through the same
    // pointer and still does not require a drawable-list update.
    EXPECT_EQ(pWriter->SetParent(Entity, InvalidRadientEntityID, False), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_EQ(pSlot->pEffectiveVisible, pEffectiveVisible);
    EXPECT_TRUE(*pEffectiveVisible);

    // Own visibility is mutable per-frame state too. Draw lists stay intact and
    // render passes can skip invisible slots by reading the cached pointer.
    EXPECT_EQ(pWriter->SetEntityOwnVisibility(Entity, False), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    MeshProvider.NumCalls = 0;
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.NumCalls, 0u);
    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_EQ(pSlot->pEffectiveVisible, pEffectiveVisible);
    EXPECT_FALSE(*pEffectiveVisible);
    ExpectDrawListsForEntities(DrawableCache, Model, {Entity});
}

TEST(RadientTesseraDrawableCacheTest, UnrelatedEntityDeletionPreservesCachedTransformAndVisibility)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();
    ASSERT_NE(pScene, nullptr);

    GLTF::Model Model;
    InitTestModel(Model);
    RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-unrelated-deletion", 1);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);

    RadientEntityID UnrelatedEntity = InvalidRadientEntityID;
    ASSERT_EQ(pWriter->CreateEntity({}, UnrelatedEntity), RADIENT_STATUS_OK);
    const RadientEntityID Entity = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
    RadientLightComponent Light;
    Light.Type = RADIENT_LIGHT_TYPE_POINT;
    ASSERT_EQ(pWriter->SetLight(Entity, Light), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetLocalTransform(Entity, MakeTranslation(2.f, 3.f, 4.f)), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();

    const RadientDrawableSlot* pSlot = GetFirstDrawableSlot(DrawableCache);
    ASSERT_NE(pSlot, nullptr);
    const RadientMatrix4x4* pWorldMatrix = pSlot->pWorldMatrix;
    const Bool*             pVisibility  = pSlot->pEffectiveVisible;

    // The removed entity has no renderable components. Its deletion must not move
    // the survivor's transform or visibility, even though no cache update is emitted.
    ASSERT_EQ(pWriter->DestroyEntity(UnrelatedEntity), RADIENT_STATUS_OK);
    RadientEntityDesc ReplacementDesc;
    ReplacementDesc.Transform   = MakeTranslation(100.f, 200.f, 300.f);
    ReplacementDesc.Flags       = RADIENT_ENTITY_FLAG_NONE;
    RadientEntityID Replacement = InvalidRadientEntityID;
    ASSERT_EQ(pWriter->CreateEntity(ReplacementDesc, Replacement), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);

    EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    EXPECT_TRUE(DrawableCache.GetLightChanges().empty());
    ExpectCachedSceneReferences(DrawableCache, *pScene);
    EXPECT_EQ(pSlot->pWorldMatrix, pWorldMatrix);
    EXPECT_EQ(pSlot->pEffectiveVisible, pVisibility);
    ExpectMatrixNear(*pSlot->pWorldMatrix, RadientMath::TransformToMatrix(MakeTranslation(2.f, 3.f, 4.f)));
    EXPECT_TRUE(*pSlot->pEffectiveVisible);
    const RadientLightItem* pLightItem = FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT), Entity);
    ASSERT_NE(pLightItem, nullptr);
    EXPECT_EQ(pLightItem->pWorldMatrix, pWorldMatrix);
    EXPECT_EQ(pLightItem->pEffectiveVisible, pVisibility);
}

TEST(RadientTesseraDrawableCacheTest, UnrelatedRemovalPreservesCachedRendererAndLight)
{
    for (bool DestroyEntity : {false, true})
    {
        SCOPED_TRACE(DestroyEntity ? "Destroy entity" : "Remove components");
        TestDrawableMeshProvider        MeshProvider;
        RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
        RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();
        ASSERT_NE(pScene, nullptr);

        GLTF::Model Model;
        InitTestModel(Model);
        RefCntAutoPtr<IRadientMeshAsset>   pMesh   = MakeTestMeshAsset("mesh://drawable-cache-component-stability", 1);
        RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);
        MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);

        RadientEntityID UnrelatedEntity = InvalidRadientEntityID;
        ASSERT_EQ(pWriter->CreateEntity({}, UnrelatedEntity), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriter->SetMeshRenderer(UnrelatedEntity, {}), RADIENT_STATUS_OK);
        RadientLightComponent Light;
        Light.Type = RADIENT_LIGHT_TYPE_POINT;
        ASSERT_EQ(pWriter->SetLight(UnrelatedEntity, Light), RADIENT_STATUS_OK);

        const RadientEntityID        Entity = AddReadyRenderableEntity(MeshProvider, DrawableCache, *pScene, *pWriter, pMesh);
        RadientMeshRendererComponent Renderer;
        Renderer.VisibilityMask = 0x1234u;
        Light.Intensity         = 3.f;
        ASSERT_EQ(pWriter->SetMeshRenderer(Entity, Renderer), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriter->SetLight(Entity, Light), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
        ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
        pScene->ClearPendingRenderChanges();

        const RadientDrawableSlot* pSlot = GetFirstDrawableSlot(DrawableCache);
        ASSERT_NE(pSlot, nullptr);
        const RadientMeshRendererComponent* pRenderer  = pSlot->pRenderer;
        const RadientLightItem*             pLightItem = FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT), Entity);
        ASSERT_NE(pLightItem, nullptr);
        const RadientLightComponent* pLight = pLightItem->pLight;

        // Removing the earlier component must not relocate the survivor. Creating
        // another component then reuses storage and exposes stale cached pointers.
        if (DestroyEntity)
        {
            ASSERT_EQ(pWriter->DestroyEntity(UnrelatedEntity), RADIENT_STATUS_OK);
        }
        else
        {
            ASSERT_EQ(pWriter->RemoveComponent(UnrelatedEntity, RADIENT_COMPONENT_TYPE_MESH_RENDERER), RADIENT_STATUS_OK);
            ASSERT_EQ(pWriter->RemoveComponent(UnrelatedEntity, RADIENT_COMPONENT_TYPE_LIGHT), RADIENT_STATUS_OK);
        }
        RadientEntityID Replacement = InvalidRadientEntityID;
        ASSERT_EQ(pWriter->CreateEntity({}, Replacement), RADIENT_STATUS_OK);
        Renderer.VisibilityMask = 0x5678u;
        Light.Intensity         = 99.f;
        ASSERT_EQ(pWriter->SetMeshRenderer(Replacement, Renderer), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriter->SetLight(Replacement, Light), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
        ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);

        EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
        ExpectLightChangeCounts(DrawableCache, 1u, 1u, 0u);
        ExpectCachedSceneReferences(DrawableCache, *pScene);
        EXPECT_EQ(pSlot->pRenderer, pRenderer);
        EXPECT_EQ(pSlot->pRenderer->VisibilityMask, 0x1234u);
        pLightItem = FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT), Entity);
        ASSERT_NE(pLightItem, nullptr);
        EXPECT_EQ(pLightItem->pLight, pLight);
        EXPECT_EQ(pLightItem->pLight->Intensity, 3.f);
    }
}

TEST(RadientTesseraDrawableCacheTest, RecreatedSameTypeLightRefreshesCachedReferences)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();
    ASSERT_NE(pScene, nullptr);
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);

    RadientLightComponent Light;
    Light.Type                   = RADIENT_LIGHT_TYPE_POINT;
    Light.Intensity              = 2.f;
    const RadientEntityID Entity = AddLightEntity(*pWriter, Light);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();

    // Reusing the removed light's slot before re-adding it makes the cached pointer
    // refer to another entity. The coalesced same-type update must replace it.
    ASSERT_EQ(pWriter->RemoveComponent(Entity, RADIENT_COMPONENT_TYPE_LIGHT), RADIENT_STATUS_OK);
    Light.Intensity                   = 7.f;
    const RadientEntityID OtherEntity = AddLightEntity(*pWriter, Light);
    Light.Intensity                   = 11.f;
    ASSERT_EQ(pWriter->SetLight(Entity, Light), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);

    ExpectLightChangeCounts(DrawableCache, 1u, 0u, 1u);
    ExpectCachedSceneReferences(DrawableCache, *pScene);
    const RadientLightList& LightList = DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT);
    ASSERT_EQ(LightList.GetItemCount(), 2u);
    const RadientLightItem* pOriginal = FindLightItem(LightList, Entity);
    const RadientLightItem* pOther    = FindLightItem(LightList, OtherEntity);
    ASSERT_NE(pOriginal, nullptr);
    ASSERT_NE(pOther, nullptr);
    EXPECT_NE(pOriginal->pLight, pOther->pLight);
    EXPECT_EQ(pOriginal->pLight->Intensity, 11.f);
    EXPECT_EQ(pOther->pLight->Intensity, 7.f);
}

TEST(RadientTesseraDrawableCacheTest, LightListsUpdateIncrementallyByType)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);

    RadientLightComponent DirectionalLight;
    DirectionalLight.Type      = RADIENT_LIGHT_TYPE_DIRECTIONAL;
    DirectionalLight.Intensity = 2.f;

    RadientLightComponent PointLight;
    PointLight.Type      = RADIENT_LIGHT_TYPE_POINT;
    PointLight.Intensity = 3.f;

    RadientLightComponent SpotLight;
    SpotLight.Type      = RADIENT_LIGHT_TYPE_SPOT;
    SpotLight.Intensity = 4.f;

    // Initial sync adds one light to each type-specific list.
    const RadientEntityID DirectionalEntity = AddLightEntity(*pWriter, DirectionalLight);
    const RadientEntityID PointEntity       = AddLightEntity(*pWriter, PointLight);
    const RadientEntityID SpotEntity        = AddLightEntity(*pWriter, SpotLight);

    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    ExpectLightChangeCounts(DrawableCache, 3u, 0u, 0u);
    EXPECT_EQ(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_DIRECTIONAL).GetItemCount(), 1u);
    EXPECT_EQ(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT).GetItemCount(), 1u);
    EXPECT_EQ(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_SPOT).GetItemCount(), 1u);
    EXPECT_NE(FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_DIRECTIONAL), DirectionalEntity), nullptr);
    EXPECT_NE(FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT), PointEntity), nullptr);
    EXPECT_NE(FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_SPOT), SpotEntity), nullptr);
    pScene->ClearPendingRenderChanges();

    // Updating component data without changing type stays in the same list and
    // is reported as an update.
    PointLight.Intensity = 6.f;
    EXPECT_EQ(pWriter->SetLight(PointEntity, PointLight), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    ExpectLightChangeCounts(DrawableCache, 0u, 0u, 1u);
    const RadientLightItem* pUpdatedPoint = FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT), PointEntity);
    ASSERT_NE(pUpdatedPoint, nullptr);
    ASSERT_NE(pUpdatedPoint->pLight, nullptr);
    EXPECT_EQ(pUpdatedPoint->pLight->Intensity, 6.f);
    EXPECT_EQ(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT).GetItemCount(), 1u);
    pScene->ClearPendingRenderChanges();

    // Changing the type moves the light between lists: remove from the old type
    // and add to the new type.
    PointLight.Type = RADIENT_LIGHT_TYPE_SPOT;
    EXPECT_EQ(pWriter->SetLight(PointEntity, PointLight), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    ExpectLightChangeCounts(DrawableCache, 1u, 1u, 0u);
    EXPECT_EQ(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT).GetItemCount(), 0u);
    EXPECT_EQ(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_SPOT).GetItemCount(), 2u);
    EXPECT_NE(FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_SPOT), PointEntity), nullptr);
    EXPECT_NE(FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_SPOT), SpotEntity), nullptr);
    pScene->ClearPendingRenderChanges();

    // Removing a light removes it from the type-specific list that currently
    // owns it.
    EXPECT_EQ(pWriter->RemoveComponent(SpotEntity, RADIENT_COMPONENT_TYPE_LIGHT), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    ExpectLightChangeCounts(DrawableCache, 0u, 1u, 0u);
    EXPECT_EQ(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_SPOT).GetItemCount(), 1u);
    EXPECT_EQ(FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_SPOT), SpotEntity), nullptr);
    EXPECT_NE(FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_SPOT), PointEntity), nullptr);
}

TEST(RadientTesseraDrawableCacheTest, LightWorldMatrixPointerTracksHierarchyWithoutLightUpdate)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);

    RadientEntityDesc RootDesc;

    RadientEntityID Root0 = InvalidRadientEntityID;
    RadientEntityID Root1 = InvalidRadientEntityID;
    EXPECT_EQ(pWriter->CreateEntity(RootDesc, Root0), RADIENT_STATUS_OK);

    RootDesc.Transform = MakeTranslation(10.f, 0.f, 0.f);
    EXPECT_EQ(pWriter->CreateEntity(RootDesc, Root1), RADIENT_STATUS_OK);
    ASSERT_NE(Root0, InvalidRadientEntityID);
    ASSERT_NE(Root1, InvalidRadientEntityID);

    RadientEntityDesc BranchDesc;
    BranchDesc.Parent = Root0;

    RadientEntityID Branch = InvalidRadientEntityID;
    EXPECT_EQ(pWriter->CreateEntity(BranchDesc, Branch), RADIENT_STATUS_OK);
    ASSERT_NE(Branch, InvalidRadientEntityID);

    RadientLightComponent PointLight;
    PointLight.Type = RADIENT_LIGHT_TYPE_POINT;

    const RadientEntityID LightEntity = AddLightEntity(*pWriter, PointLight, Branch);

    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    ExpectLightChangeCounts(DrawableCache, 1u, 0u, 0u);

    const RadientLightItem* pLightItem = FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT), LightEntity);
    ASSERT_NE(pLightItem, nullptr);
    ASSERT_NE(pLightItem->pWorldMatrix, nullptr);

    const RadientMatrix4x4* const pWorldMatrix = pLightItem->pWorldMatrix;
    ExpectMatrixNear(*pWorldMatrix, RadientMath::TransformToMatrix(MakeTranslation(0.f, 0.f, 0.f)));
    pScene->ClearPendingRenderChanges();

    // Reparenting an ancestor changes the light's world matrix through the
    // cached pointer, but does not change the light list.
    EXPECT_EQ(pWriter->SetParent(Branch, Root1, False), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    ExpectLightChangeCounts(DrawableCache, 0u, 0u, 0u);
    EXPECT_EQ(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT).GetItemCount(), 1u);
    pLightItem = FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT), LightEntity);
    ASSERT_NE(pLightItem, nullptr);
    EXPECT_EQ(pLightItem->pWorldMatrix, pWorldMatrix);
    ExpectMatrixNear(*pWorldMatrix, RadientMath::TransformToMatrix(MakeTranslation(10.f, 0.f, 0.f)));
    pScene->ClearPendingRenderChanges();

    // Reparenting the light entity itself is still mutable transform state, so
    // the cache should not emit a light update.
    EXPECT_EQ(pWriter->SetParent(LightEntity, Root0, False), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    ExpectLightChangeCounts(DrawableCache, 0u, 0u, 0u);
    EXPECT_EQ(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT).GetItemCount(), 1u);
    pLightItem = FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT), LightEntity);
    ASSERT_NE(pLightItem, nullptr);
    EXPECT_EQ(pLightItem->pWorldMatrix, pWorldMatrix);
    ExpectMatrixNear(*pWorldMatrix, RadientMath::TransformToMatrix(MakeTranslation(0.f, 0.f, 0.f)));
}

TEST(RadientTesseraDrawableCacheTest, TransmissionDrawListMembership)
{
    TestDrawableMeshProvider           MeshProvider{PBR_Renderer::PSO_FLAG_ENABLE_TRANSMISSION};
    RadientTesseraDrawableCache        Cache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl>    pScene  = RadientSceneImpl::Create();
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);

    RefCntAutoPtr<IRadientMeshAsset>     pMesh  = MakeTestMeshAsset("mesh://transmission", 1);
    RefCntAutoPtr<IRadientMaterialAsset> pGlass = RegisterMeshWithGlassOverride(MeshProvider, pMesh);
    ASSERT_NE(pGlass, nullptr);
    const RadientEntityID Entity = AddRenderableEntity(*pWriter, pMesh);
    ASSERT_EQ(MeshProvider.SyncScene(Cache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();
    ASSERT_EQ(Cache.GetDrawList(RadientDrawListType::Opaque).GetItemCount(), 1u);
    const RadientDrawableID ID = Cache.GetDrawList(RadientDrawListType::Opaque).GetItems().front().DrawableID;

    const auto CheckList = [&](RadientDrawListType Type) {
        EXPECT_EQ(GetDrawableSlotsForEntity(Cache, Entity).size(), 1u);
        ASSERT_EQ(Cache.GetDrawList(Type).GetItemCount(), 1u);
        EXPECT_EQ(Cache.GetDrawList(Type).GetItems().front().DrawableID, ID);
        EXPECT_TRUE(Cache.HasVisibleTransmission());
    };

    // The override changes the render order even though both materials are opaque.
    const RadientMaterialBinding Binding{0, pGlass};
    ASSERT_EQ(pWriter->SetMaterialBindings(Entity, {&Binding, 1}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(Cache, *pScene), RADIENT_STATUS_OK);
    pScene->ClearPendingRenderChanges();
    CheckList(RadientDrawListType::TransmissiveOpaque);

    // Animating the factor through zero must not rebuild geometry batches.
    RefCntAutoPtr<IRadientMaterialWriter> pMaterialWriter;
    ASSERT_EQ(pGlass->CreateWriter(&pMaterialWriter), RADIENT_STATUS_OK);
    for (const float Factor : {1.f, 0.f})
    {
        ASSERT_EQ(SetMaterialParameter(*pGlass->GetDefinition(), *pMaterialWriter, RadientStandardMaterialTransmissionFactorName, Factor), RADIENT_STATUS_OK);
        ASSERT_EQ(pMaterialWriter->Commit(), RADIENT_STATUS_OK);
        EXPECT_EQ(MeshProvider.SyncScene(Cache, *pScene), RADIENT_STATUS_NO_CHANGE);
        EXPECT_TRUE(Cache.GetDrawableChanges().empty());
        CheckList(RadientDrawListType::TransmissiveOpaque);
    }

    RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{pMaterialWriter, IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(pSurfaceWriter, nullptr);
    const auto SetMode = [&](RADIENT_MATERIAL_SURFACE_MODE Mode, RadientDrawListType ExpectedList) {
        ASSERT_EQ(pSurfaceWriter->SetSurfaceMode(Mode), RADIENT_STATUS_OK);
        ASSERT_EQ(pSurfaceWriter->Commit(), RADIENT_STATUS_OK);
        ASSERT_EQ(MeshProvider.SyncScene(Cache, *pScene), RADIENT_STATUS_OK);
        ExpectDrawableChangeCounts(Cache, 0u, 0u, 1u);
        CheckList(ExpectedList);
    };
    SetMode(RADIENT_MATERIAL_SURFACE_MODE_MASKED, RadientDrawListType::TransmissiveMasked);
    SetMode(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT, RadientDrawListType::Transparent);
    SetMode(RADIENT_MATERIAL_SURFACE_MODE_OPAQUE, RadientDrawListType::TransmissiveOpaque);
}

TEST(RadientTesseraDrawableCacheTest, TransmissionBackgroundFollowsVisibleMaterials)
{
    TestDrawableMeshProvider           MeshProvider{PBR_Renderer::PSO_FLAG_ENABLE_TRANSMISSION};
    RadientTesseraDrawableCache        Cache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl>    pScene  = RadientSceneImpl::Create();
    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);

    RefCntAutoPtr<IRadientMeshAsset>     pMesh  = MakeTestMeshAsset("mesh://transmission", 1);
    RefCntAutoPtr<IRadientMaterialAsset> pGlass = RegisterMeshWithGlassOverride(MeshProvider, pMesh);
    ASSERT_NE(pGlass, nullptr);

    const auto Sync = [&]() {
        ASSERT_EQ(MeshProvider.SyncScene(Cache, *pScene), RADIENT_STATUS_OK);
        pScene->ClearPendingRenderChanges();
    };
    const RadientEntityID Parent = AddRenderableEntity(*pWriter, pMesh);
    const RadientEntityID Child  = AddRenderableEntity(*pWriter, pMesh, Parent);
    Sync();
    EXPECT_FALSE(Cache.HasTransmission());
    EXPECT_FALSE(Cache.HasVisibleTransmission());

    const RadientMaterialBinding Binding{0, pGlass};
    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_PENDING);
    ASSERT_EQ(pWriter->SetMaterialBindings(Child, {&Binding, 1}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    Sync();
    EXPECT_FALSE(Cache.HasTransmission());
    EXPECT_FALSE(Cache.HasVisibleTransmission());

    // The pending binding can become ready without another scene edit.
    MeshProvider.SetMeshStatus(pMesh, RADIENT_STATUS_OK);
    Sync();
    EXPECT_EQ(Cache.GetDrawList(RadientDrawListType::TransmissiveOpaque).GetItemCount(), 1u);
    EXPECT_TRUE(Cache.HasTransmission());
    EXPECT_TRUE(Cache.HasVisibleTransmission());

    // Visibility inherited from a parent can change without rebuilding the draw lists.
    for (const Bool Visible : {False, True, False, True})
    {
        ASSERT_EQ(pWriter->SetEntityOwnVisibility(Parent, Visible), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
        Sync();
        EXPECT_TRUE(Cache.HasTransmission());
        EXPECT_EQ(Cache.HasVisibleTransmission(), Visible);
    }

    ASSERT_EQ(pWriter->SetEntityOwnVisibility(Child, False), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    Sync();
    EXPECT_TRUE(Cache.HasTransmission());
    EXPECT_FALSE(Cache.HasVisibleTransmission());

    // Moving the same material to a visible entity preserves the count and visibility revision.
    ASSERT_EQ(pWriter->SetMaterialBindings(Child, {}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetMaterialBindings(Parent, {&Binding, 1}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    Sync();
    EXPECT_TRUE(Cache.HasTransmission());
    EXPECT_TRUE(Cache.HasVisibleTransmission());

    // Removing the visible instance must leave the hidden instance of the same material tracked.
    ASSERT_EQ(pWriter->SetMaterialBindings(Child, {&Binding, 1}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    Sync();
    EXPECT_TRUE(Cache.HasVisibleTransmission());

    ASSERT_EQ(pWriter->SetMaterialBindings(Parent, {}), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    Sync();
    EXPECT_TRUE(Cache.HasTransmission());
    EXPECT_FALSE(Cache.HasVisibleTransmission());

    ASSERT_EQ(pWriter->DestroyEntity(Child), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);
    Sync();
    EXPECT_TRUE(Cache.GetDrawList(RadientDrawListType::TransmissiveOpaque).IsEmpty());
    EXPECT_FALSE(Cache.HasTransmission());
    EXPECT_FALSE(Cache.HasVisibleTransmission());
}


TEST(RadientTesseraDrawableCacheTest, LightVisibilityIsSkippedByGeometryPass)
{
    TestDrawableMeshProvider        MeshProvider;
    RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();

    ASSERT_NE(pScene, nullptr);

    RefCntAutoPtr<IRadientSceneWriter> pWriter = RadientSceneWriterImpl::Create(pScene);

    RadientLightComponent PointLight;
    PointLight.Type = RADIENT_LIGHT_TYPE_POINT;

    RadientEntityDesc ParentDesc;
    RadientEntityID   Parent = InvalidRadientEntityID;
    EXPECT_EQ(pWriter->CreateEntity(ParentDesc, Parent), RADIENT_STATUS_OK);
    ASSERT_NE(Parent, InvalidRadientEntityID);

    // The visible child light is added to the point-light list.
    const RadientEntityID LightEntity = AddLightEntity(*pWriter, PointLight, Parent);
    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    ExpectLightChangeCounts(DrawableCache, 1u, 0u, 0u);
    EXPECT_EQ(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT).GetItemCount(), 1u);
    const RadientLightItem* pVisibleLight = FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT), LightEntity);
    ASSERT_NE(pVisibleLight, nullptr);
    ASSERT_NE(pVisibleLight->pEffectiveVisible, nullptr);
    EXPECT_TRUE(*pVisibleLight->pEffectiveVisible);
    pScene->ClearPendingRenderChanges();

    // Hiding the parent only changes effective visibility. The light component
    // itself is unchanged, so the cache keeps the light in the typed list and
    // lets the geometry pass skip it through the visibility pointer.
    EXPECT_EQ(pWriter->SetEntityOwnVisibility(Parent, False), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    ExpectLightChangeCounts(DrawableCache, 0u, 0u, 0u);
    EXPECT_EQ(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT).GetItemCount(), 1u);
    const RadientLightItem* pHiddenLight = FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT), LightEntity);
    ASSERT_NE(pHiddenLight, nullptr);
    ASSERT_NE(pHiddenLight->pEffectiveVisible, nullptr);
    EXPECT_FALSE(*pHiddenLight->pEffectiveVisible);
    pScene->ClearPendingRenderChanges();

    // Restoring parent visibility flips the same pointer back without emitting
    // a light-list delta.
    EXPECT_EQ(pWriter->SetEntityOwnVisibility(Parent, True), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
    ExpectLightChangeCounts(DrawableCache, 0u, 0u, 0u);
    EXPECT_EQ(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT).GetItemCount(), 1u);
    const RadientLightItem* pShownLight = FindLightItem(DrawableCache.GetLightList(RADIENT_LIGHT_TYPE_POINT), LightEntity);
    ASSERT_NE(pShownLight, nullptr);
    ASSERT_NE(pShownLight->pEffectiveVisible, nullptr);
    EXPECT_TRUE(*pShownLight->pEffectiveVisible);
}


TEST(RadientTesseraDrawableCacheTest, SurfaceEditsUpdateSharedDrawablesAcrossScenes)
{
    TestDrawableMeshProvider           MeshProvider;
    RadientTesseraDrawableCache        CacheA{MeshProvider.GetJointBuffer(), &MeshProvider};
    RadientTesseraDrawableCache        CacheB{MeshProvider.GetJointBuffer(), &MeshProvider};
    RefCntAutoPtr<RadientSceneImpl>    pSceneA  = RadientSceneImpl::Create();
    RefCntAutoPtr<RadientSceneImpl>    pSceneB  = RadientSceneImpl::Create();
    RefCntAutoPtr<IRadientSceneWriter> pWriterA = RadientSceneWriterImpl::Create(pSceneA);
    RefCntAutoPtr<IRadientSceneWriter> pWriterB = RadientSceneWriterImpl::Create(pSceneB);

    GLTF::Model Model;
    InitSinglePrimitiveTestModel(Model);
    RefCntAutoPtr<IRadientMeshAsset> pMesh      = MakeTestMeshAsset("mesh://surface-edits-shared", 1);
    RefCntAutoPtr<IRadientMeshAsset> pOtherMesh = MakeTestMeshAsset("mesh://surface-edits-unchanged", 1);
    MeshProvider.RegisterMesh(pMesh, Model, RADIENT_STATUS_OK);
    MeshProvider.RegisterMesh(pOtherMesh, Model, RADIENT_STATUS_OK);
    const RadientEntityID EntityA0    = AddRenderableEntity(*pWriterA, pMesh);
    const RadientEntityID OtherEntity = AddRenderableEntity(*pWriterA, pOtherMesh);
    const RadientEntityID EntityA1    = AddRenderableEntity(*pWriterA, pMesh);
    const RadientEntityID EntityB     = AddRenderableEntity(*pWriterB, pMesh);
    ASSERT_NE(EntityA0, InvalidRadientEntityID);
    ASSERT_NE(EntityA1, InvalidRadientEntityID);
    ASSERT_NE(EntityB, InvalidRadientEntityID);
    ASSERT_NE(OtherEntity, InvalidRadientEntityID);
    ASSERT_EQ(MeshProvider.SyncScene(CacheA, *pSceneA), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(CacheB, *pSceneB), RADIENT_STATUS_OK);
    pSceneA->ClearPendingRenderChanges();
    pSceneB->ClearPendingRenderChanges();
    const RadientSceneRevisions RevisionsA = pSceneA->GetSceneRevisions();
    const RadientSceneRevisions RevisionsB = pSceneB->GetSceneRevisions();

    IRadientMaterialAsset* const          pMaterial = MeshProvider.Meshes.at(pMesh).Materials[0];
    RefCntAutoPtr<IRadientMaterialWriter> pMaterialWriter;
    ASSERT_EQ(pMaterial->CreateWriter(&pMaterialWriter), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{pMaterialWriter, IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(pSurfaceWriter, nullptr);

    // Preserve identity while changing lists. The third, unrelated drawable
    // stays opaque and must never be included in material-update deltas.
    std::vector<std::pair<RadientDrawableID, Uint32>> Identities;
    for (const RadientDrawItem& Item : CacheA.GetDrawList(RadientDrawListType::Opaque).GetItems())
        Identities.emplace_back(Item.DrawableID, CacheA.GetDrawableSlot(Item.DrawableID)->Generation);
    ASSERT_EQ(Identities.size(), 3u);

    const auto CheckLists = [](const RadientTesseraDrawableCache& Cache) {
        for (RadientDrawListType Type : {RadientDrawListType::Opaque, RadientDrawListType::Masked, RadientDrawListType::Transparent})
        {
            const RadientDrawList::ItemListType& Items = Cache.GetDrawList(Type).GetItems();
            for (size_t Index = 0; Index < Items.size(); ++Index)
            {
                const RadientDrawableSlot* pSlot = Cache.GetDrawableSlot(Items[Index].DrawableID);
                ASSERT_NE(pSlot, nullptr);
                EXPECT_EQ(pSlot->DrawListType, Type);
                EXPECT_EQ(pSlot->DrawListIndex, Index);
            }
        }
    };
    const auto CheckUpdates = [&]() {
        MeshProvider.NumCalls = 0;
        ASSERT_EQ(MeshProvider.SyncScene(CacheA, *pSceneA), RADIENT_STATUS_OK);
        ASSERT_EQ(MeshProvider.SyncScene(CacheB, *pSceneB), RADIENT_STATUS_OK);
        EXPECT_EQ(MeshProvider.NumCalls, 0u);
        EXPECT_EQ(pSceneA->GetSceneRevisions(), RevisionsA);
        EXPECT_EQ(pSceneB->GetSceneRevisions(), RevisionsB);
        ExpectDrawableChangeCounts(CacheA, 0u, 0u, 2u);
        ExpectDrawableChangeCounts(CacheB, 0u, 0u, 1u);
        for (const RadientDrawableChange& Change : CacheA.GetDrawableChanges())
            EXPECT_NE(CacheA.GetDrawableSlot(Change.DrawableID)->Entity, OtherEntity);
        for (const std::pair<RadientDrawableID, Uint32>& Identity : Identities)
            EXPECT_EQ(CacheA.GetDrawableSlot(Identity.first)->Generation, Identity.second);
        CheckLists(CacheA);
        CheckLists(CacheB);
    };

    // Each scene consumes the shared material-cache revision independently.
    for (RADIENT_MATERIAL_SURFACE_MODE Mode : {RADIENT_MATERIAL_SURFACE_MODE_MASKED,
                                               RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT,
                                               RADIENT_MATERIAL_SURFACE_MODE_OPAQUE})
    {
        ASSERT_EQ(pSurfaceWriter->SetSurfaceMode(Mode), RADIENT_STATUS_OK);
        ASSERT_EQ(pSurfaceWriter->Commit(), RADIENT_STATUS_OK);
        CheckUpdates();
        const RadientDrawListType Type = GetExpectedDrawListType(static_cast<GLTF::Material::ALPHA_MODE>(Mode));
        EXPECT_EQ(CacheA.GetDrawList(Type).GetItemCount(), Mode == RADIENT_MATERIAL_SURFACE_MODE_OPAQUE ? 3u : 2u);
        EXPECT_EQ(CacheB.GetDrawList(Type).GetItemCount(), 1u);
        EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
        EXPECT_EQ(MeshProvider.SyncScene(CacheA, *pSceneA), RADIENT_STATUS_NO_CHANGE);
        EXPECT_EQ(MeshProvider.SyncScene(CacheB, *pSceneB), RADIENT_STATUS_NO_CHANGE);
        EXPECT_TRUE(CacheA.GetDrawableChanges().empty());
        EXPECT_TRUE(CacheB.GetDrawableChanges().empty());
    }

    // Culling changes invalidate batches even though draw list membership is unchanged.
    ASSERT_EQ(pSurfaceWriter->SetDoubleSided(True), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->Commit(), RADIENT_STATUS_OK);
    CheckUpdates();
    for (const RadientDrawableChange& Change : CacheA.GetDrawableChanges())
        EXPECT_TRUE(CacheA.GetDrawableSlot(Change.DrawableID)->MaterialData->IsDoubleSided());

    // Shader-only changes and identical assignments do not invalidate any drawable.
    ASSERT_EQ(pSurfaceWriter->SetAlphaCutoff(0.25f), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->Commit(), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.SyncScene(CacheA, *pSceneA), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(MeshProvider.SyncScene(CacheB, *pSceneB), RADIENT_STATUS_NO_CHANGE);
    EXPECT_TRUE(CacheA.GetDrawableChanges().empty());
    EXPECT_TRUE(CacheB.GetDrawableChanges().empty());
    ASSERT_EQ(pSurfaceWriter->SetDoubleSided(True), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->Commit(), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(MeshProvider.SyncScene(CacheA, *pSceneA), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(MeshProvider.SyncScene(CacheB, *pSceneB), RADIENT_STATUS_NO_CHANGE);

    // Removing a dependent repairs both compact lists; later material edits
    // must touch only the surviving drawable, including in the other scene.
    ASSERT_EQ(pWriterA->DestroyEntity(EntityA0), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriterA->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(CacheA, *pSceneA), RADIENT_STATUS_OK);
    ExpectDrawableChangeCounts(CacheA, 0u, 1u, 0u);
    pSceneA->ClearPendingRenderChanges();
    ASSERT_EQ(pSurfaceWriter->SetDoubleSided(False), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->Commit(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(CacheA, *pSceneA), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(CacheB, *pSceneB), RADIENT_STATUS_OK);
    ExpectDrawableChangeCounts(CacheA, 0u, 0u, 1u);
    ExpectDrawableChangeCounts(CacheB, 0u, 0u, 1u);
    CheckLists(CacheA);

    // After the last dependent leaves one scene, edits must not affect it.
    ASSERT_EQ(pWriterA->DestroyEntity(EntityA1), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriterA->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(MeshProvider.SyncScene(CacheA, *pSceneA), RADIENT_STATUS_OK);
    pSceneA->ClearPendingRenderChanges();
    ASSERT_EQ(pSurfaceWriter->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->Commit(), RADIENT_STATUS_OK);
    EXPECT_EQ(MeshProvider.SyncScene(CacheA, *pSceneA), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(MeshProvider.SyncScene(CacheB, *pSceneB), RADIENT_STATUS_OK);
    EXPECT_TRUE(CacheA.GetDrawableChanges().empty());

    // Reused drawable slots attach to the current material state afresh.
    ASSERT_NE(AddRenderableEntity(*pWriterA, pMesh), InvalidRadientEntityID);
    ASSERT_EQ(MeshProvider.SyncScene(CacheA, *pSceneA), RADIENT_STATUS_OK);
    ExpectDrawableChangeCounts(CacheA, 1u, 0u, 0u);
    EXPECT_EQ(CacheA.GetDrawList(RadientDrawListType::Transparent).GetItemCount(), 1u);
    CheckLists(CacheA);
}

TEST(RadientTesseraDrawableCacheTest, RevertedSurfaceEditsDoNotInvalidateDrawablesAfterUnrelatedEdits)
{
    for (bool RevertDoubleSided : {false, true})
    {
        SCOPED_TRACE(RevertDoubleSided);
        TestDrawableMeshProvider        MeshProvider;
        RadientTesseraDrawableCache     DrawableCache{MeshProvider.GetJointBuffer(), &MeshProvider};
        RefCntAutoPtr<RadientSceneImpl> pScene = RadientSceneImpl::Create();
        ASSERT_NE(pScene, nullptr);
        RefCntAutoPtr<IRadientSceneWriter> pSceneWriter = RadientSceneWriterImpl::Create(pScene);
        ASSERT_NE(pSceneWriter, nullptr);

        GLTF::Model Model;
        InitSinglePrimitiveTestModel(Model);
        RefCntAutoPtr<IRadientMeshAsset> pMeshA = MakeTestMeshAsset("mesh://reverted-surface-state", 1);
        RefCntAutoPtr<IRadientMeshAsset> pMeshB = MakeTestMeshAsset("mesh://unrelated-surface-state", 1);
        MeshProvider.RegisterMesh(pMeshA, Model, RADIENT_STATUS_OK);
        MeshProvider.RegisterMesh(pMeshB, Model, RADIENT_STATUS_OK);
        ASSERT_NE(AddRenderableEntity(*pSceneWriter, pMeshA), InvalidRadientEntityID);
        const RadientEntityID EntityB = AddRenderableEntity(*pSceneWriter, pMeshB);
        ASSERT_NE(EntityB, InvalidRadientEntityID);
        ASSERT_NE(AddRenderableEntity(*pSceneWriter, pMeshA), InvalidRadientEntityID);
        ASSERT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
        ExpectDrawableChangeCounts(DrawableCache, 3u, 0u, 0u);
        pScene->ClearPendingRenderChanges();
        const RadientSceneRevisions SceneRevisions = pScene->GetSceneRevisions();

        RefCntAutoPtr<IRadientMaterialWriter> pWriterA;
        RefCntAutoPtr<IRadientMaterialWriter> pWriterB;
        ASSERT_EQ(MeshProvider.Meshes.at(pMeshA).Materials[0]->CreateWriter(&pWriterA), RADIENT_STATUS_OK);
        ASSERT_EQ(MeshProvider.Meshes.at(pMeshB).Materials[0]->CreateWriter(&pWriterB), RADIENT_STATUS_OK);
        RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriterA{pWriterA, IID_RadientSurfaceMaterialWriter};
        RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriterB{pWriterB, IID_RadientSurfaceMaterialWriter};
        ASSERT_NE(pSurfaceWriterA, nullptr);
        ASSERT_NE(pSurfaceWriterB, nullptr);

        // Both commits change the asset, but preparation observes the original
        // state. Neither A drawable needs a new list entry or a new PSO.
        if (RevertDoubleSided)
            ASSERT_EQ(pSurfaceWriterA->SetDoubleSided(True), RADIENT_STATUS_OK);
        else
            ASSERT_EQ(pSurfaceWriterA->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriterA->Commit(), RADIENT_STATUS_OK);
        if (RevertDoubleSided)
            ASSERT_EQ(pSurfaceWriterA->SetDoubleSided(False), RADIENT_STATUS_OK);
        else
            ASSERT_EQ(pSurfaceWriterA->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_OPAQUE), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriterA->Commit(), RADIENT_STATUS_OK);

        MeshProvider.NumCalls = 0;
        EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_NO_CHANGE);
        EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
        EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Opaque).GetItemCount(), 3u);

        // A later effective change to B must not expose A's reverted commits as
        // delayed drawable updates when the shared material revision advances.
        ASSERT_EQ(pSurfaceWriterB->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_MASKED), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriterB->Commit(), RADIENT_STATUS_OK);
        EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_OK);
        ExpectDrawableChangeCounts(DrawableCache, 0u, 0u, 1u);
        for (const RadientDrawableChange& Change : DrawableCache.GetDrawableChanges())
        {
            const RadientDrawableSlot* pSlot = DrawableCache.GetDrawableSlot(Change.DrawableID);
            ASSERT_NE(pSlot, nullptr);
            EXPECT_EQ(Change.Type, RadientDrawableChangeType::Updated);
            EXPECT_EQ(pSlot->Entity, EntityB);
        }
        EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Opaque).GetItemCount(), 2u);
        EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Masked).GetItemCount(), 1u);
        EXPECT_EQ(DrawableCache.GetDrawList(RadientDrawListType::Transparent).GetItemCount(), 0u);
        EXPECT_EQ(MeshProvider.NumCalls, 0u);
        EXPECT_EQ(pScene->GetSceneRevisions(), SceneRevisions);
        EXPECT_EQ(MeshProvider.SyncScene(DrawableCache, *pScene), RADIENT_STATUS_NO_CHANGE);
        EXPECT_TRUE(DrawableCache.GetDrawableChanges().empty());
    }
}
