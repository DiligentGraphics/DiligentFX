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

#include "Assets/RadientGLTFLoader.hpp"

#include "Core/RadientValidation.hpp"
#include "Errors.hpp"
#include "GLTFBuilder.hpp"
#include "GLTFDocument.hpp"
#include "GLTFLoader.hpp"
#include "HashUtils.hpp"
#include "Import/RadientGLTFConverter.hpp"
#include "Math/RadientMeshUtils.hpp"
#include "RadientDataBlob.h"
#include "RadientMeshImportServices.h"
#include "Utilities/RadientAbseilFlatHashMap.hpp"

#define TINYGLTF_NO_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE
#include "../../../../DiligentTools/ThirdParty/tinygltf/tiny_gltf.h"

#include "TinyGltfModelView.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Diligent
{

namespace
{

using MaterialAssetList = RadientImport::MaterialAssetList;
using MeshAssetList     = RadientImport::MeshAssetList;

std::string MakeEmbeddedGLTFTextureURI(const std::string& SourceURI, Uint32 TextureIndex)
{
    return SourceURI + "#texture:" + std::to_string(TextureIndex);
}

struct TextureColorSpaceUsage
{
    bool Linear = false;
    bool SRGB   = false;
};

bool IsGLTFMaterialTextureSRGB(const GLTF::Material& Material,
                               Uint32                TextureAttribId) noexcept
{
    const bool IsSRGB =
        TextureAttribId == GLTF::DefaultBaseColorTextureAttribId ||
        TextureAttribId == GLTF::DefaultEmissiveTextureAttribId ||
        TextureAttribId == GLTF::DefaultSheenColorTextureAttribId ||
        TextureAttribId == GLTF::DefaultSpecularColorTextureAttribId ||
        (Material.Attribs.Workflow == GLTF::Material::PBR_WORKFLOW_SPEC_GLOSS &&
         TextureAttribId == GLTF::DefaultSpecularGlossinessTextureAttibId);

    return IsSRGB;
}

std::vector<TextureColorSpaceUsage> GetTextureColorSpaceUsages(const GLTF::Document& Document)
{
    std::vector<TextureColorSpaceUsage> TextureUsages(Document.GetTextureCount());

    for (Uint32 MaterialIndex = 0; MaterialIndex < Document.GetMaterialCount(); ++MaterialIndex)
    {
        const GLTF::Material Material = GLTF::LoadMaterial(Document, MaterialIndex);
        Material.ProcessActiveTextureAttibs(
            [&](Uint32 TextureAttribId, const GLTF::Material::TextureAttribs&, int TextureIndex) {
                if (TextureIndex >= 0 && static_cast<size_t>(TextureIndex) < TextureUsages.size())
                {
                    TextureColorSpaceUsage& Usage = TextureUsages[TextureIndex];
                    if (IsGLTFMaterialTextureSRGB(Material, TextureAttribId))
                        Usage.SRGB = true;
                    else
                        Usage.Linear = true;
                }
                return true;
            });
    }

    return TextureUsages;
}

struct PrimitiveVertexKey
{
    std::vector<int> AttributeAccessors;

    explicit PrimitiveVertexKey(const GLTF::TinyGltfPrimitiveView& GltfPrimitive)
    {
        AttributeAccessors.reserve(GLTF::DefaultVertexAttributes.size());

        for (size_t AttribIndex = 0; AttribIndex < GLTF::DefaultVertexAttributes.size(); ++AttribIndex)
        {
            const GLTF::VertexAttributeDesc& DstAttrib = GLTF::DefaultVertexAttributes[AttribIndex];
            const int*                       pAccessor = GltfPrimitive.GetAttribute(DstAttrib.Name);
            AttributeAccessors.push_back(pAccessor != nullptr ? *pAccessor : -1);
        }
    }

    bool operator==(const PrimitiveVertexKey& Rhs) const noexcept
    {
        return AttributeAccessors == Rhs.AttributeAccessors;
    }

    struct Hasher
    {
        size_t operator()(const PrimitiveVertexKey& Key) const noexcept
        {
            size_t Hash = ComputeHash(Key.AttributeAccessors.size());
            for (int Accessor : Key.AttributeAccessors)
                HashCombine(Hash, Accessor);
            return Hash;
        }
    };
};

struct PrimitiveIndexKey
{
    int    Accessor;
    int    Mode;
    Uint32 VertexCount; // Only used for generated indices of non-indexed primitives.

    bool operator==(const PrimitiveIndexKey& Rhs) const noexcept
    {
        return Accessor == Rhs.Accessor && Mode == Rhs.Mode && VertexCount == Rhs.VertexCount;
    }

    struct Hasher
    {
        size_t operator()(const PrimitiveIndexKey& Key) const noexcept
        {
            return ComputeHash(Key.Accessor, Key.Mode, Key.VertexCount);
        }
    };
};

using PlannedVertexData = RadientGLTFConverter::MeshVertexDataResult;

struct PlannedIndexData
{
    RefCntAutoPtr<IRadientMeshIndexData> pIndexData;

    Uint32 IndexCount = 0;
};

struct PlannedPrimitive
{
    Uint32        VertexDataIndex      = ~0u;
    Uint32        IndexDataIndex       = ~0u;
    Uint32        SourcePrimitiveIndex = ~0u;
    int           MaterialId           = -1;
    RadientBounds LocalBounds;
};

struct PlannedMesh
{
    std::string                   Name;
    std::vector<PlannedPrimitive> Primitives;
};

using PrimitiveBoundsKey = std::tuple<int, int, Uint32>; // POSITION accessor, index accessor, drawn element count.

struct CachedPrimitiveBounds
{
    RadientBounds Bounds{};
    bool          Valid = false;
};

// The vertex and index accessors have already been validated by the converter.
bool ComputePrimitiveBounds(const GLTF::TinyGltfModelView& Model, const PrimitiveBoundsKey& Key, RadientBounds& Bounds)
{
    const auto& [PositionAccessor, IndexAccessor, ElementCount] = Key;

    const auto   Positions = GLTF::GetGltfDataInfo(Model, PositionAccessor);
    const Uint32 Stride    = static_cast<Uint32>(Positions.ByteStride);
    if (IndexAccessor < 0)
        return RadientMeshUtils::ComputePositionBounds(Positions.pData, Stride, ElementCount, Bounds);

    const auto   Indices     = GLTF::GetGltfDataInfo(Model, IndexAccessor);
    const Uint32 VertexCount = static_cast<Uint32>(Positions.Count);
    switch (Indices.Accessor.GetComponentType())
    {
        case VT_UINT8: return RadientMeshUtils::ComputeIndexedBounds<Uint8>(Positions.pData, Stride, VertexCount, Indices.pData, ElementCount, Bounds);
        case VT_UINT16: return RadientMeshUtils::ComputeIndexedBounds<Uint16>(Positions.pData, Stride, VertexCount, Indices.pData, ElementCount, Bounds);
        case VT_UINT32: return RadientMeshUtils::ComputeIndexedBounds<Uint32>(Positions.pData, Stride, VertexCount, Indices.pData, ElementCount, Bounds);
        default: return false;
    }
}

class RadientGLTFGeometryPlan
{
public:
    RadientGLTFGeometryPlan(const GLTF::TinyGltfModelView&        GltfModel,
                            IRadientMeshImportServices&           MeshImportServices,
                            std::shared_ptr<const GLTF::Document> pDocument) :
        m_GltfModel{GltfModel},
        m_MeshImportServices{MeshImportServices},
        m_pDocument{std::move(pDocument)}
    {
    }

    RADIENT_STATUS Build(int SceneIndex)
    {
        m_VertexData.clear();
        m_VertexDataMap.clear();
        m_IndexData.clear();
        m_IndexDataMap.clear();
        m_PrimitiveBounds.clear();
        m_Meshes.clear();
        m_ScannedMeshes.clear();

        m_Meshes.resize(m_GltfModel.GetMeshCount());
        m_ScannedMeshes.resize(m_GltfModel.GetMeshCount(), false);

        std::unordered_set<int> VisitedNodes;

        if (m_GltfModel.GetSceneCount() == 0)
        {
            for (size_t NodeIndex = 0; NodeIndex < m_GltfModel.GetNodeCount(); ++NodeIndex)
            {
                const RADIENT_STATUS Status = ScanNode(static_cast<int>(NodeIndex), VisitedNodes);
                if (RADIENT_FAILED(Status))
                    return Status;
            }
        }
        else if (SceneIndex >= static_cast<int>(m_GltfModel.GetSceneCount()))
        {
            return RADIENT_STATUS_INVALID_ARGUMENT;
        }
        else
        {
            // Match the metadata builder: import every scene when SceneIndex is
            // negative, but only visit nodes reachable from the scene roots.
            // The roots themselves must pass through ScanNode's bounds check.
            const int FirstScene = SceneIndex >= 0 ? SceneIndex : 0;
            const int EndScene   = SceneIndex >= 0 ? SceneIndex + 1 : static_cast<int>(m_GltfModel.GetSceneCount());
            for (int SceneId = FirstScene; SceneId < EndScene; ++SceneId)
            {
                const GLTF::TinyGltfSceneView GltfScene = m_GltfModel.GetScene(SceneId);
                for (size_t NodeIndex = 0; NodeIndex < GltfScene.GetNodeCount(); ++NodeIndex)
                {
                    const RADIENT_STATUS Status = ScanNode(GltfScene.GetNodeId(NodeIndex), VisitedNodes);
                    if (RADIENT_FAILED(Status))
                        return Status;
                }
            }
        }

        return RADIENT_STATUS_OK;
    }

    const PlannedMesh* GetMesh(int GltfMeshIndex) const
    {
        return GltfMeshIndex >= 0 && static_cast<size_t>(GltfMeshIndex) < m_Meshes.size() ?
            &m_Meshes[static_cast<size_t>(GltfMeshIndex)] :
            nullptr;
    }

    const PlannedVertexData* GetVertexData(Uint32 VertexDataIndex) const
    {
        return VertexDataIndex < m_VertexData.size() ? &m_VertexData[VertexDataIndex] : nullptr;
    }

    const PlannedIndexData* GetIndexData(Uint32 IndexDataIndex) const
    {
        return IndexDataIndex < m_IndexData.size() ? &m_IndexData[IndexDataIndex] : nullptr;
    }

private:
    RADIENT_STATUS ScanNode(int                      NodeIndex,
                            std::unordered_set<int>& VisitedNodes)
    {
        if (NodeIndex < 0 || static_cast<size_t>(NodeIndex) >= m_GltfModel.GetNodeCount())
            return RADIENT_STATUS_INVALID_DATA;

        if (!VisitedNodes.emplace(NodeIndex).second)
            return RADIENT_STATUS_OK;

        const auto GltfNode  = m_GltfModel.GetNode(NodeIndex);
        const int  MeshIndex = GltfNode.GetMeshId();
        if (MeshIndex >= 0)
        {
            const RADIENT_STATUS Status = ScanMesh(MeshIndex);
            if (RADIENT_FAILED(Status))
                return Status;
        }

        for (int ChildNodeIndex : GltfNode.GetChildrenIds())
        {
            const RADIENT_STATUS Status = ScanNode(ChildNodeIndex, VisitedNodes);
            if (RADIENT_FAILED(Status))
                return Status;
        }

        return RADIENT_STATUS_OK;
    }

    RADIENT_STATUS ScanMesh(int MeshIndex)
    {
        if (MeshIndex < 0 || static_cast<size_t>(MeshIndex) >= m_Meshes.size())
            return RADIENT_STATUS_INVALID_DATA;

        if (m_ScannedMeshes[static_cast<size_t>(MeshIndex)])
            return RADIENT_STATUS_OK;

        m_ScannedMeshes[static_cast<size_t>(MeshIndex)] = true;

        const auto   GltfMesh = m_GltfModel.GetMesh(MeshIndex);
        PlannedMesh& Mesh     = m_Meshes[static_cast<size_t>(MeshIndex)];
        Mesh.Name             = GltfMesh.GetName();
        Mesh.Primitives.reserve(GltfMesh.GetPrimitiveCount());

        for (size_t PrimitiveIndex = 0; PrimitiveIndex < GltfMesh.GetPrimitiveCount(); ++PrimitiveIndex)
        {
            const GLTF::TinyGltfPrimitiveView GltfPrimitive = GltfMesh.GetPrimitive(PrimitiveIndex);
            const int                         Mode          = GltfPrimitive.GetMode();
            switch (Mode)
            {
                case TINYGLTF_MODE_TRIANGLES:
                case TINYGLTF_MODE_TRIANGLE_STRIP:
                case TINYGLTF_MODE_TRIANGLE_FAN:
                    break;

                case TINYGLTF_MODE_POINTS:
                case TINYGLTF_MODE_LINE:
                case TINYGLTF_MODE_LINE_LOOP:
                case TINYGLTF_MODE_LINE_STRIP:
                    LOG_WARNING_MESSAGE("GLTF mesh '", Mesh.Name, "' primitive ", PrimitiveIndex,
                                        " uses unsupported primitive mode ", Mode, "; skipping the primitive");
                    continue;

                default:
                    LOG_WARNING_MESSAGE("GLTF mesh '", Mesh.Name, "' primitive ", PrimitiveIndex,
                                        " uses invalid primitive mode ", Mode, "; skipping the primitive");
                    continue;
            }

            const int* pPositionAccessor = GltfPrimitive.GetAttribute(GLTF::PositionAttributeName);
            if (pPositionAccessor == nullptr)
            {
                LOG_WARNING_MESSAGE("GLTF mesh '", Mesh.Name, "' primitive ", PrimitiveIndex,
                                    " has no POSITION attribute; skipping the primitive");
                continue;
            }

            // Validate topology before scheduling vertex or index processing.
            // Non-indexed primitives assemble their vertices in accessor order.
            const int ElementAccessor = GltfPrimitive.GetIndicesId() != -1 ? GltfPrimitive.GetIndicesId() : *pPositionAccessor;
            if (ElementAccessor < 0 || static_cast<size_t>(ElementAccessor) >= m_GltfModel.GetAccessorCount())
            {
                LOG_WARNING_MESSAGE("GLTF mesh '", Mesh.Name, "' primitive ", PrimitiveIndex,
                                    " references invalid element accessor ", ElementAccessor, "; skipping the primitive");
                continue;
            }

            const size_t ElementCount = m_GltfModel.GetAccessor(ElementAccessor).GetCount();
            if (ElementCount < 3)
            {
                LOG_WARNING_MESSAGE("GLTF mesh '", Mesh.Name, "' primitive ", PrimitiveIndex,
                                    " has invalid element count ", ElementCount, " for primitive mode ", Mode,
                                    "; skipping the primitive");
                continue;
            }

            if (Mode == TINYGLTF_MODE_TRIANGLES && ElementCount % 3 != 0)
            {
                LOG_WARNING_MESSAGE("GLTF mesh '", Mesh.Name, "' primitive ", PrimitiveIndex,
                                    " has ", ElementCount % 3, " trailing elements; ignoring the incomplete triangle");
            }

            Uint32 VertexDataIndex = ~0u;

            // Malformed or unsupported geometry affects only this primitive.
            // Operational failures, such as cancellation, still abort the import.
            RADIENT_STATUS Status = GetOrCreateVertexData(GltfPrimitive, VertexDataIndex);
            if (RADIENT_FAILED(Status))
            {
                if (Status != RADIENT_STATUS_INVALID_DATA && Status != RADIENT_STATUS_UNSUPPORTED)
                    return Status;

                LOG_WARNING_MESSAGE("GLTF mesh '", Mesh.Name, "' primitive ", PrimitiveIndex,
                                    " has invalid or unsupported vertex data; skipping the primitive");
                continue;
            }

            Uint32 IndexDataIndex = ~0u;
            if (GltfPrimitive.GetIndicesId() >= 0 || Mode != TINYGLTF_MODE_TRIANGLES)
            {
                Status = GetOrCreateIndexData(GltfPrimitive, m_VertexData[VertexDataIndex].VertexCount, IndexDataIndex);
                if (RADIENT_FAILED(Status))
                {
                    if (Status != RADIENT_STATUS_INVALID_DATA && Status != RADIENT_STATUS_UNSUPPORTED)
                        return Status;

                    LOG_WARNING_MESSAGE("GLTF mesh '", Mesh.Name, "' primitive ", PrimitiveIndex,
                                        " has invalid or unsupported index data; skipping the primitive");
                    continue;
                }
            }

            // Strip and fan expansion reuses the same source elements. In a triangle
            // list only complete triangles contribute to the primitive's bounds.
            const Uint32  DrawnElements = static_cast<Uint32>(Mode == TINYGLTF_MODE_TRIANGLES ? ElementCount - ElementCount % 3 : ElementCount);
            RadientBounds Bounds;
            if (!GetPrimitiveBounds(*pPositionAccessor, GltfPrimitive.GetIndicesId(), DrawnElements, m_VertexData[VertexDataIndex], Bounds))
            {
                LOG_WARNING_MESSAGE("GLTF mesh '", Mesh.Name, "' primitive ", PrimitiveIndex,
                                    " has invalid positions or indices; skipping the primitive");
                continue;
            }

            PlannedPrimitive& Primitive    = Mesh.Primitives.emplace_back();
            Primitive.LocalBounds          = Bounds;
            Primitive.VertexDataIndex      = VertexDataIndex;
            Primitive.IndexDataIndex       = IndexDataIndex;
            Primitive.SourcePrimitiveIndex = static_cast<Uint32>(PrimitiveIndex);
            Primitive.MaterialId           = GltfPrimitive.GetMaterialId();
        }

        return RADIENT_STATUS_OK;
    }

    bool GetPrimitiveBounds(int                      PositionAccessor,
                            int                      IndexAccessor,
                            Uint32                   ElementCount,
                            const PlannedVertexData& VertexData,
                            RadientBounds&           Bounds)
    {
        if (IndexAccessor < 0 && ElementCount == VertexData.VertexCount)
        {
            Bounds = VertexData.PositionBounds;
            return !VertexData.HasNonFinitePositions;
        }

        // Only the referenced positions affect bounds. Cache invalid ranges too
        // so each primitive can report its own warning without repeating the scan.
        const PrimitiveBoundsKey Key{PositionAccessor, IndexAccessor, ElementCount};
        auto [It, Inserted]          = m_PrimitiveBounds.try_emplace(Key);
        CachedPrimitiveBounds& Entry = It->second;
        if (Inserted)
        {
            Entry.Valid = ComputePrimitiveBounds(m_GltfModel, Key, Entry.Bounds);
        }
        Bounds = Entry.Bounds;
        return Entry.Valid;
    }

    RADIENT_STATUS GetOrCreateVertexData(const GLTF::TinyGltfPrimitiveView& GltfPrimitive,
                                         Uint32&                            VertexDataIndex)
    {
        const PrimitiveVertexKey Key{GltfPrimitive};

        auto VertexDataIt = m_VertexDataMap.find(Key);
        if (VertexDataIt != m_VertexDataMap.end())
        {
            VertexDataIndex = VertexDataIt->second;
            return RADIENT_STATUS_OK;
        }

        RadientGLTFConverter::MeshVertexDataResult Result =
            RadientGLTFConverter::CreateMeshVertexData(m_MeshImportServices, m_GltfModel, GltfPrimitive, m_pDocument);
        if (RADIENT_FAILED(Result.Status) || Result.pVertexData == nullptr)
            return RADIENT_FAILED(Result.Status) ? Result.Status : RADIENT_STATUS_FAILED;

        VertexDataIndex = static_cast<Uint32>(m_VertexData.size());
        m_VertexData.emplace_back(std::move(Result));
        m_VertexDataMap.emplace(Key, VertexDataIndex);
        return RADIENT_STATUS_OK;
    }

    RADIENT_STATUS GetOrCreateIndexData(const GLTF::TinyGltfPrimitiveView& GltfPrimitive,
                                        Uint32                             VertexCount,
                                        Uint32&                            IndexDataIndex)
    {
        const int IndexAccessor = GltfPrimitive.GetIndicesId();
        // Topology affects the expanded index sequence. Without an accessor,
        // the sequence depends only on the mode and the number of vertices.
        const PrimitiveIndexKey Key{IndexAccessor, GltfPrimitive.GetMode(), IndexAccessor < 0 ? VertexCount : 0};

        auto IndexDataIt = m_IndexDataMap.find(Key);
        if (IndexDataIt != m_IndexDataMap.end())
        {
            IndexDataIndex = IndexDataIt->second;
            return RADIENT_STATUS_OK;
        }

        RadientGLTFConverter::MeshIndexDataResult Result =
            RadientGLTFConverter::CreateMeshIndexData(m_MeshImportServices, m_GltfModel, GltfPrimitive, m_pDocument);
        if (RADIENT_FAILED(Result.Status) || Result.pIndexData == nullptr)
            return RADIENT_FAILED(Result.Status) ? Result.Status : RADIENT_STATUS_FAILED;

        PlannedIndexData IndexData;
        IndexData.pIndexData = std::move(Result.pIndexData);
        IndexData.IndexCount = Result.IndexCount;

        IndexDataIndex = static_cast<Uint32>(m_IndexData.size());
        m_IndexData.emplace_back(std::move(IndexData));
        m_IndexDataMap.emplace(Key, IndexDataIndex);
        return RADIENT_STATUS_OK;
    }

private:
    const GLTF::TinyGltfModelView&        m_GltfModel;
    IRadientMeshImportServices&           m_MeshImportServices;
    std::shared_ptr<const GLTF::Document> m_pDocument;

    std::vector<PlannedVertexData>                                             m_VertexData;
    std::unordered_map<PrimitiveVertexKey, Uint32, PrimitiveVertexKey::Hasher> m_VertexDataMap;
    std::vector<PlannedIndexData>                                              m_IndexData;
    std::unordered_map<PrimitiveIndexKey, Uint32, PrimitiveIndexKey::Hasher>   m_IndexDataMap;
    absl::flat_hash_map<PrimitiveBoundsKey, CachedPrimitiveBounds>             m_PrimitiveBounds;
    std::vector<PlannedMesh>                                                   m_Meshes;
    std::vector<bool>                                                          m_ScannedMeshes;
};

struct MorphTargetAttributeSchema
{
    std::string Semantic;
    Uint32      ComponentCount = 0;
};

struct MorphTargetSchema
{
    std::string                             Name;
    Float32                                 DefaultWeight = 0.f;
    std::vector<MorphTargetAttributeSchema> Attributes;
};

RADIENT_STATUS CreateMorphTargetDeltaBuffer(std::vector<Float32>& Values,
                                            IRadientDataBlob**    ppDeltaBuffer)
{
    // The metadata model is temporary. Transfer its values to the blob so
    // asynchronous morph-data creation can keep reading them after import.
    std::unique_ptr<std::vector<Float32>> pValues =
        std::make_unique<std::vector<Float32>>(std::move(Values));
    RadientDataBlobCreateInfo BlobCI;
    BlobCI.Size      = Uint64{pValues->size()} * sizeof(Float32);
    BlobCI.pData     = pValues->data();
    BlobCI.pUserData = pValues.get();
    BlobCI.OnDestroy = [](void* pUserData) {
        delete static_cast<std::vector<Float32>*>(pUserData);
    };

    const RADIENT_STATUS Status =
        CreateRadientDataBlob(BlobCI, RADIENT_DATA_BLOB_STORAGE_MODE_REFERENCE, ppDeltaBuffer);
    if (Status == RADIENT_STATUS_OK)
        pValues.release();
    return Status;
}

RADIENT_STATUS CreateMorphTargetDataAssets(GLTF::Mesh&                                              Mesh,
                                           IRadientMeshImportServices&                              MeshImportServices,
                                           std::vector<RefCntAutoPtr<IRadientMeshMorphTargetData>>& MorphTargetDataAssets)
{
    if (Mesh.Primitives.empty())
        return RADIENT_STATUS_OK;

    const size_t TargetCount = Mesh.Primitives.front().MorphTargets.size();
    for (size_t PrimitiveIndex = 0; PrimitiveIndex < Mesh.Primitives.size(); ++PrimitiveIndex)
    {
        const GLTF::Primitive& Primitive = Mesh.Primitives[PrimitiveIndex];
        if (Primitive.MorphTargets.size() != TargetCount)
        {
            LOG_WARNING_MESSAGE("Ignoring morph targets for GLTF mesh '", Mesh.Name,
                                "' because primitive ", PrimitiveIndex, " has ", Primitive.MorphTargets.size(),
                                " targets, while primitive 0 has ", TargetCount);
            return RADIENT_STATUS_OK;
        }
    }
    if (TargetCount == 0)
        return RADIENT_STATUS_OK;
    if (TargetCount > (std::numeric_limits<Uint32>::max)())
    {
        LOG_WARNING_MESSAGE("Ignoring morph targets for GLTF mesh '", Mesh.Name,
                            "' because the target count exceeds the supported range");
        return RADIENT_STATUS_OK;
    }

    if (!Mesh.Weights.empty() && Mesh.Weights.size() != TargetCount)
    {
        LOG_WARNING_MESSAGE("GLTF mesh '", Mesh.Name, "' provides ", Mesh.Weights.size(),
                            " default morph weights for ", TargetCount,
                            " targets; missing defaults will be zero and extra defaults will be ignored");
    }

    try
    {
        std::vector<MorphTargetSchema> TargetSchemas(TargetCount);
        for (size_t TargetIndex = 0; TargetIndex < TargetCount; ++TargetIndex)
        {
            MorphTargetSchema& Target = TargetSchemas[TargetIndex];
            if (TargetIndex < Mesh.MorphTargetNames.size())
                Target.Name = Mesh.MorphTargetNames[TargetIndex];
            if (TargetIndex < Mesh.Weights.size())
            {
                if (!RadientMath::IsFinite(Mesh.Weights[TargetIndex]))
                {
                    LOG_WARNING_MESSAGE("Ignoring morph targets for GLTF mesh '", Mesh.Name,
                                        "' because default weight ", TargetIndex, " is not finite");
                    return RADIENT_STATUS_OK;
                }
                Target.DefaultWeight = Mesh.Weights[TargetIndex];
            }

            for (const GLTF::Primitive& Primitive : Mesh.Primitives)
            {
                for (const GLTF::MorphTargetAttribute& SourceAttribute : Primitive.MorphTargets[TargetIndex].Attributes)
                {
                    const auto ExistingAttribute = std::find_if(
                        Target.Attributes.begin(), Target.Attributes.end(),
                        [&SourceAttribute](const MorphTargetAttributeSchema& Attribute) {
                            return Attribute.Semantic == SourceAttribute.Semantic;
                        });
                    if (ExistingAttribute != Target.Attributes.end())
                    {
                        if (ExistingAttribute->ComponentCount != SourceAttribute.NumComponents)
                        {
                            LOG_WARNING_MESSAGE("Ignoring morph targets for GLTF mesh '", Mesh.Name,
                                                "' because target ", TargetIndex, " attribute '",
                                                SourceAttribute.Semantic,
                                                "' has inconsistent component counts between primitives");
                            return RADIENT_STATUS_OK;
                        }
                        continue;
                    }

                    const bool IsStandardSemantic =
                        SourceAttribute.Semantic == RadientMorphTargetPositionSemantic ||
                        SourceAttribute.Semantic == RadientMorphTargetNormalSemantic ||
                        SourceAttribute.Semantic == RadientMorphTargetTangentSemantic;
                    if (SourceAttribute.NumComponents == 0 || SourceAttribute.NumComponents > 4 ||
                        (IsStandardSemantic && SourceAttribute.NumComponents != 3))
                    {
                        LOG_WARNING_MESSAGE("Ignoring morph targets for GLTF mesh '", Mesh.Name,
                                            "' because target ", TargetIndex, " attribute '",
                                            SourceAttribute.Semantic, "' has an unsupported size");
                        return RADIENT_STATUS_OK;
                    }

                    MorphTargetAttributeSchema& Attribute = Target.Attributes.emplace_back();
                    Attribute.Semantic                    = SourceAttribute.Semantic;
                    Attribute.ComponentCount              = SourceAttribute.NumComponents;
                }
            }
        }

        std::vector<RefCntAutoPtr<IRadientMeshMorphTargetData>> Assets;
        Assets.reserve(Mesh.Primitives.size());
        for (size_t PrimitiveIndex = 0; PrimitiveIndex < Mesh.Primitives.size(); ++PrimitiveIndex)
        {
            GLTF::Primitive& Primitive = Mesh.Primitives[PrimitiveIndex];
            if (Primitive.VertexCount == 0)
                return RADIENT_STATUS_OK;

            std::vector<std::vector<RadientMorphTargetAttributeDesc>>       AttributeDescs(TargetCount);
            std::vector<std::vector<RadientMorphTargetAttributeCreateInfo>> AttributeCreateInfos(TargetCount);
            std::vector<RadientMorphTargetCreateInfo>                       TargetCreateInfos(TargetCount);
            std::vector<RefCntAutoPtr<IRadientDataBlob>>                    DeltaBuffers(TargetCount);
            std::array<RefCntAutoPtr<IRadientDataBlob>, 5>                  ZeroDeltaBuffers;

            for (size_t TargetIndex = 0; TargetIndex < TargetCount; ++TargetIndex)
            {
                const MorphTargetSchema& Target           = TargetSchemas[TargetIndex];
                GLTF::MorphTarget&       SourceTarget     = Primitive.MorphTargets[TargetIndex];
                const size_t             SourceValueCount = SourceTarget.Values.size();
                if (SourceValueCount != 0)
                {
                    const RADIENT_STATUS Status =
                        CreateMorphTargetDeltaBuffer(SourceTarget.Values, &DeltaBuffers[TargetIndex]);
                    if (Status != RADIENT_STATUS_OK)
                        return Status;
                }

                AttributeDescs[TargetIndex].resize(Target.Attributes.size());
                AttributeCreateInfos[TargetIndex].resize(Target.Attributes.size());

                for (size_t AttributeIndex = 0; AttributeIndex < Target.Attributes.size(); ++AttributeIndex)
                {
                    const MorphTargetAttributeSchema& Attribute                = Target.Attributes[AttributeIndex];
                    AttributeDescs[TargetIndex][AttributeIndex].Semantic       = Attribute.Semantic.c_str();
                    AttributeDescs[TargetIndex][AttributeIndex].ComponentCount = Attribute.ComponentCount;

                    if (!RadientValidation::IsAddressableArray(Primitive.VertexCount, Attribute.ComponentCount))
                    {
                        LOG_WARNING_MESSAGE("Ignoring morph targets for GLTF mesh '", Mesh.Name,
                                            "' because primitive ", PrimitiveIndex, " target ", TargetIndex,
                                            " attribute '", Attribute.Semantic, "' exceeds the supported size");
                        return RADIENT_STATUS_OK;
                    }
                    const size_t ValueCount = size_t{Primitive.VertexCount} * Attribute.ComponentCount;

                    const GLTF::MorphTargetAttribute* const pSourceAttribute =
                        SourceTarget.FindAttribute(Attribute.Semantic.c_str());
                    if (pSourceAttribute != nullptr)
                    {
                        if (!RadientValidation::IsValidSubrange(pSourceAttribute->FirstValue,
                                                                ValueCount,
                                                                SourceValueCount))
                        {
                            LOG_WARNING_MESSAGE("Ignoring morph targets for GLTF mesh '", Mesh.Name,
                                                "' because primitive ", PrimitiveIndex, " target ", TargetIndex,
                                                " attribute '", Attribute.Semantic, "' has an invalid value range");
                            return RADIENT_STATUS_OK;
                        }
                        AttributeCreateInfos[TargetIndex][AttributeIndex].pDeltaBuffer = DeltaBuffers[TargetIndex];
                        AttributeCreateInfos[TargetIndex][AttributeIndex].ByteOffset =
                            Uint64{pSourceAttribute->FirstValue} * sizeof(Float32);
                    }
                    else
                    {
                        RefCntAutoPtr<IRadientDataBlob>& pZeroDeltas = ZeroDeltaBuffers[Attribute.ComponentCount];
                        if (pZeroDeltas == nullptr)
                        {
                            RadientDataBlobCreateInfo BlobCI;
                            BlobCI.Size = Uint64{ValueCount} * sizeof(Float32);
                            const RADIENT_STATUS Status =
                                CreateRadientDataBlob(BlobCI, RADIENT_DATA_BLOB_STORAGE_MODE_COPY, &pZeroDeltas);
                            if (Status != RADIENT_STATUS_OK)
                                return Status;
                        }
                        AttributeCreateInfos[TargetIndex][AttributeIndex].pDeltaBuffer = pZeroDeltas;
                    }
                }

                RadientMorphTargetCreateInfo& TargetCI = TargetCreateInfos[TargetIndex];
                TargetCI.Desc.Name                     = Target.Name.c_str();
                TargetCI.Desc.pAttributes              = AttributeDescs[TargetIndex].empty() ? nullptr : AttributeDescs[TargetIndex].data();
                TargetCI.Desc.AttributeCount           = static_cast<Uint32>(AttributeDescs[TargetIndex].size());
                TargetCI.Desc.DefaultWeight            = Target.DefaultWeight;
                TargetCI.pAttributeData                = AttributeCreateInfos[TargetIndex].empty() ? nullptr : AttributeCreateInfos[TargetIndex].data();
            }

            const RadientMeshMorphTargetData MorphTargetData{
                TargetCreateInfos.data(), static_cast<Uint32>(TargetCreateInfos.size())};
            RefCntAutoPtr<IRadientMeshMorphTargetData> pMorphTargetData;
            const RADIENT_STATUS                       Status = MeshImportServices.CreateMeshMorphTargetData(
                MorphTargetData, Primitive.VertexCount, &pMorphTargetData);
            if (Status == RADIENT_STATUS_INVALID_ARGUMENT && pMorphTargetData == nullptr)
            {
                LOG_WARNING_MESSAGE("Ignoring morph targets for GLTF mesh '", Mesh.Name,
                                    "' because primitive ", PrimitiveIndex, " could not be packed");
                return RADIENT_STATUS_OK;
            }
            if (RADIENT_FAILED(Status) || pMorphTargetData == nullptr)
                return RADIENT_FAILED(Status) ? Status : RADIENT_STATUS_FAILED;

            Assets.emplace_back(std::move(pMorphTargetData));
        }

        MorphTargetDataAssets = std::move(Assets);
        return RADIENT_STATUS_OK;
    }
    catch (const std::exception& Error)
    {
        LOG_WARNING_MESSAGE("Ignoring morph targets for GLTF mesh '", Mesh.Name,
                            "' because their data could not be packed: ", Error.what());
        return RADIENT_STATUS_OK;
    }
}

class RadientMeshLoader
{
public:
    RadientMeshLoader(IRadientMeshImportServices&    MeshImportServices,
                      GLTF::Model&                   Model,
                      const RadientGLTFGeometryPlan& GeometryPlan,
                      const MaterialAssetList&       Materials,
                      IRadientMaterialAsset*         pDefaultMaterial,
                      MeshAssetList&                 Meshes) :
        m_MeshImportServices{MeshImportServices},
        m_Model{Model},
        m_GeometryPlan{GeometryPlan},
        m_Materials{Materials},
        m_pDefaultMaterial{pDefaultMaterial},
        m_Meshes{Meshes}
    {
    }

    RADIENT_STATUS GetStatus() const
    {
        return m_Status;
    }

    bool UsesDefaultMaterial() const
    {
        return m_UsesDefaultMaterial;
    }

    GLTF::Mesh* GetLoadedMesh(int LoadedMeshId)
    {
        return LoadedMeshId >= 0 && static_cast<size_t>(LoadedMeshId) < m_Model.Meshes.size() ?
            &m_Model.Meshes[static_cast<size_t>(LoadedMeshId)] :
            nullptr;
    }

    GLTF::Mesh* LoadMesh(const GLTF::TinyGltfModelView& GltfModel,
                         int                            GltfMeshIndex,
                         int                            LoadedMeshId)
    {
        GLTF::Mesh* pNewMesh = GetLoadedMesh(LoadedMeshId);
        if (pNewMesh == nullptr)
        {
            m_Status = RADIENT_STATUS_FAILED;
            return nullptr;
        }

        const auto GltfMesh = GltfModel.GetMesh(GltfMeshIndex);
        pNewMesh->Name      = GltfMesh.GetName();

        const PlannedMesh* pPlannedMesh = m_GeometryPlan.GetMesh(GltfMeshIndex);
        if (pPlannedMesh == nullptr || GltfMesh.GetPrimitiveCount() == 0)
        {
            m_Status = RADIENT_STATUS_INVALID_DATA;
            return pNewMesh;
        }
        // Preserve the node metadata when every primitive was skipped, but do
        // not create an empty Radient mesh asset.
        if (pPlannedMesh->Primitives.empty())
            return pNewMesh;

        std::vector<RadientMeshPrimitiveCreateInfo> Primitives;
        std::vector<Uint32>                         GeometryIndices;
        std::vector<RadientMeshGeometryData>        MeshGeometryData;

        Primitives.reserve(pPlannedMesh->Primitives.size());
        GeometryIndices.reserve(pPlannedMesh->Primitives.size());
        pNewMesh->Primitives.reserve(pPlannedMesh->Primitives.size());
        bool HasMorphTargets    = false;
        bool MorphTargetsLoaded = true;

        for (const PlannedPrimitive& PlannedPrimitive : pPlannedMesh->Primitives)
        {
            if (GltfMesh.GetPrimitive(PlannedPrimitive.SourcePrimitiveIndex).GetMorphTargetCount() != 0)
            {
                HasMorphTargets = true;
                break;
            }
        }

        std::vector<const PlannedPrimitive*> SortedPrimitives;
        SortedPrimitives.reserve(pPlannedMesh->Primitives.size());
        for (const PlannedPrimitive& PlannedPrimitive : pPlannedMesh->Primitives)
            SortedPrimitives.push_back(&PlannedPrimitive);

        // Group primitives that use the same vertex/index data so the mesh
        // view references each unique geometry only once.
        std::stable_sort(SortedPrimitives.begin(),
                         SortedPrimitives.end(),
                         [](const PlannedPrimitive* pLhs, const PlannedPrimitive* pRhs) {
                             VERIFY_EXPR(pLhs != nullptr && pRhs != nullptr);
                             if (pLhs->VertexDataIndex != pRhs->VertexDataIndex)
                                 return pLhs->VertexDataIndex < pRhs->VertexDataIndex;
                             return pLhs->IndexDataIndex < pRhs->IndexDataIndex;
                         });

        for (const PlannedPrimitive* pSortedPrimitive : SortedPrimitives)
        {
            VERIFY_EXPR(pSortedPrimitive != nullptr);
            const PlannedPrimitive& PlannedPrimitive = *pSortedPrimitive;

            const PlannedVertexData* pVertexData = m_GeometryPlan.GetVertexData(PlannedPrimitive.VertexDataIndex);
            const PlannedIndexData*  pIndexData  = m_GeometryPlan.GetIndexData(PlannedPrimitive.IndexDataIndex);
            if (pVertexData == nullptr ||
                pVertexData->pVertexData == nullptr ||
                (PlannedPrimitive.IndexDataIndex != ~0u && (pIndexData == nullptr || pIndexData->pIndexData == nullptr)))
            {
                m_Status = RADIENT_STATUS_FAILED;
                return pNewMesh;
            }

            IRadientMeshIndexData* pIndexAsset = pIndexData != nullptr ? pIndexData->pIndexData.RawPtr() : nullptr;
            const Uint32           IndexCount  = pIndexData != nullptr ? pIndexData->IndexCount : 0;

            Uint32 LocalGeometryIndex = ~0u;
            if (!HasMorphTargets && !MeshGeometryData.empty())
            {
                const RadientMeshGeometryData& LastGeometry = MeshGeometryData.back();
                if (LastGeometry.pVertexData == pVertexData->pVertexData &&
                    LastGeometry.pIndexData == pIndexAsset)
                {
                    LocalGeometryIndex = static_cast<Uint32>(MeshGeometryData.size() - 1);
                }
            }

            if (LocalGeometryIndex == ~0u)
            {
                LocalGeometryIndex = static_cast<Uint32>(MeshGeometryData.size());
                MeshGeometryData.push_back(RadientMeshGeometryData{pVertexData->pVertexData, pIndexAsset});
            }

            const Uint32 MaterialSlot = PlannedPrimitive.MaterialId >= 0 ?
                static_cast<Uint32>(PlannedPrimitive.MaterialId) :
                0u;

            GLTF::Primitive& NewPrimitive = pNewMesh->Primitives.emplace_back(0u,
                                                                              IndexCount,
                                                                              0u,
                                                                              pVertexData->VertexCount,
                                                                              MaterialSlot,
                                                                              RadientMath::ToFloat3(PlannedPrimitive.LocalBounds.Min),
                                                                              RadientMath::ToFloat3(PlannedPrimitive.LocalBounds.Max));

            const auto GltfPrimitive = GltfMesh.GetPrimitive(PlannedPrimitive.SourcePrimitiveIndex);
            if (!GLTF::LoadMorphTargets(GltfModel, GltfPrimitive, pVertexData->VertexCount, NewPrimitive))
            {
                LOG_WARNING_MESSAGE("Failed to load morph targets for GLTF mesh '", pNewMesh->Name,
                                    "' primitive ", PlannedPrimitive.SourcePrimitiveIndex,
                                    "; loading the mesh without morph targets");
                MorphTargetsLoaded = false;
            }

            RadientMeshPrimitiveCreateInfo& Primitive = Primitives.emplace_back();
            Primitive.FirstElement                    = 0;
            Primitive.pLocalBounds                    = &PlannedPrimitive.LocalBounds;
            // Indexed counts already exclude incomplete triangles. Keep the
            // full non-indexed vertex data, but draw only complete triangles.
            Primitive.ElementCount = pIndexData != nullptr ? IndexCount : pVertexData->VertexCount - pVertexData->VertexCount % 3;
            if (PlannedPrimitive.MaterialId >= 0 && static_cast<size_t>(PlannedPrimitive.MaterialId) < m_Materials.size())
                Primitive.pMaterial = m_Materials[static_cast<size_t>(PlannedPrimitive.MaterialId)];
            else if (PlannedPrimitive.MaterialId < 0 && m_pDefaultMaterial != nullptr)
            {
                Primitive.pMaterial = m_pDefaultMaterial;
                m_UsesDefaultMaterial = true;
            }

            GeometryIndices.push_back(LocalGeometryIndex);
        }

        pNewMesh->UpdateBoundingBox();

        // MeshGeometryData stores borrowed pointers. Retain the assets until
        // CreateMeshView has captured its own strong references. Attach morph
        // data only when every primitive has the complete common target schema.
        std::vector<RefCntAutoPtr<IRadientMeshMorphTargetData>> MorphTargetDataAssets;
        if (MorphTargetsLoaded && HasMorphTargets)
        {
            const RADIENT_STATUS Status = CreateMorphTargetDataAssets(*pNewMesh, m_MeshImportServices, MorphTargetDataAssets);
            if (RADIENT_FAILED(Status))
            {
                m_Status = Status;
                return pNewMesh;
            }
            MorphTargetsLoaded = MorphTargetDataAssets.size() == pNewMesh->Primitives.size();
        }

        if (MorphTargetsLoaded && HasMorphTargets)
        {
            VERIFY_EXPR(MorphTargetDataAssets.size() == MeshGeometryData.size());
            for (size_t GeometryIndex = 0; GeometryIndex < MorphTargetDataAssets.size(); ++GeometryIndex)
                MeshGeometryData[GeometryIndex].pMorphTargetData = MorphTargetDataAssets[GeometryIndex];
        }
        else if (!MorphTargetsLoaded)
        {
            for (GLTF::Primitive& Primitive : pNewMesh->Primitives)
                Primitive.MorphTargets.clear();
        }

        RadientMeshViewCreateInfo ViewCI;
        ViewCI.pPrimitives      = Primitives.data();
        ViewCI.PrimitiveCount   = static_cast<Uint32>(Primitives.size());
        ViewCI.pGeometryIndices = GeometryIndices.data();
        ViewCI.pGeometryData    = MeshGeometryData.data();
        ViewCI.GeometryCount    = static_cast<Uint32>(MeshGeometryData.size());
        ViewCI.Name             = pNewMesh->Name.c_str();

        RefCntAutoPtr<IRadientMeshAsset> pMeshAsset;

        const RADIENT_STATUS Status = m_MeshImportServices.CreateMeshView(ViewCI, pMeshAsset.GetAddressOfEmpty());
        if (RADIENT_FAILED(Status) || pMeshAsset == nullptr)
        {
            m_Status = RADIENT_FAILED(Status) ? Status : RADIENT_STATUS_FAILED;
            return pNewMesh;
        }

        if (m_Meshes.size() <= static_cast<size_t>(LoadedMeshId))
            m_Meshes.resize(static_cast<size_t>(LoadedMeshId) + 1);
        m_Meshes[static_cast<size_t>(LoadedMeshId)] = pMeshAsset;

        pNewMesh->pUserData = RefCntAutoPtr<IObject>{pMeshAsset.RawPtr(), IID_Unknown};
        return pNewMesh;
    }

private:
    IRadientMeshImportServices&    m_MeshImportServices;
    GLTF::Model&                   m_Model;
    const RadientGLTFGeometryPlan& m_GeometryPlan;
    const MaterialAssetList&       m_Materials;
    IRadientMaterialAsset*         m_pDefaultMaterial = nullptr;
    MeshAssetList&                 m_Meshes;
    bool                           m_UsesDefaultMaterial = false;
    RADIENT_STATUS                 m_Status = RADIENT_STATUS_OK;
};

} // namespace

namespace RadientGLTFLoader
{

RadientImport::TextureAssetList LoadTextures(IRadientAssetManager&                  AssetManager,
                                             const std::string&                     SourceURI,
                                             const std::shared_ptr<GLTF::Document>& pDocument)
{
    VERIFY_EXPR(pDocument != nullptr);
    if (pDocument == nullptr)
        return {};

    const Uint32                              TextureCount  = pDocument->GetTextureCount();
    const std::vector<TextureColorSpaceUsage> TextureUsages = GetTextureColorSpaceUsages(*pDocument);
    RadientImport::TextureAssetList           Textures(TextureCount);

    for (Uint32 TextureIndex = 0; TextureIndex < TextureCount; ++TextureIndex)
    {
        GLTF::TextureSourceInfo Source;
        if (!pDocument->GetTextureSourceInfo(TextureIndex, Source, false))
        {
            LOG_ERROR_MESSAGE("Failed to resolve GLTF texture source ", TextureIndex, " in '", SourceURI, "'");
            continue;
        }

        const std::string TextureURI =
            !Source.URI.empty() ?
            Source.URI :
            MakeEmbeddedGLTFTextureURI(SourceURI, TextureIndex);

        RadientTextureLoadInfo LoadInfo;
        LoadInfo.URI = TextureURI.c_str();
        // GLTF escaping is decoded once by Document. Leave the path relative
        // and let the resolver anchor it to the referring asset.
        LoadInfo.BaseURI = !Source.URI.empty() ? SourceURI.c_str() : nullptr;

        const TextureColorSpaceUsage& Usage = TextureUsages[TextureIndex];
        if (Usage.SRGB && Usage.Linear)
        {
            LOG_WARNING_MESSAGE("GLTF texture ", TextureIndex, " in '", SourceURI,
                                "' is used by both sRGB and linear material attributes; loading it as linear");
        }
        LoadInfo.EncodedTextureIsSRGB = Usage.SRGB && !Usage.Linear;

        RefCntAutoPtr<IRadientDataBlob> pDataBlob;
        if (Source.pData != nullptr)
        {
            // Retain the document while queued loads or decoders reference its image bytes.
            auto                      pDocumentOwner = std::make_unique<std::shared_ptr<const GLTF::Document>>(pDocument);
            RadientDataBlobCreateInfo BlobCI;
            BlobCI.pData     = Source.pData;
            BlobCI.Size      = Source.DataSize;
            BlobCI.pUserData = pDocumentOwner.get();
            BlobCI.OnDestroy = [](void* pUserData) {
                delete static_cast<std::shared_ptr<const GLTF::Document>*>(pUserData);
            };
            if (CreateRadientDataBlob(BlobCI, RADIENT_DATA_BLOB_STORAGE_MODE_REFERENCE, &pDataBlob) != RADIENT_STATUS_OK)
            {
                LOG_ERROR_MESSAGE("Failed to create data blob for GLTF texture ", TextureIndex, " in '", SourceURI, "'");
                continue;
            }
            pDocumentOwner.release();
            LoadInfo.pDataBlob = pDataBlob;
        }

        AssetManager.LoadTexture(LoadInfo, Textures[TextureIndex].GetAddressOfEmpty());
        if (Textures[TextureIndex] == nullptr)
        {
            LOG_ERROR_MESSAGE("Failed to create Radient texture asset for GLTF texture ", TextureIndex, " in '", SourceURI, "'");
            continue;
        }
    }

    return Textures;
}

RADIENT_STATUS CreateImportedMaterial(IRadientAssetManager&                   AssetManager,
                                      const Char*                             Name,
                                      const GLTF::Material&                   Material,
                                      absl::Span<IRadientTextureAsset* const> Textures,
                                      IRadientMaterialAsset**                 ppMaterial)
{
    if (ppMaterial == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    *ppMaterial = nullptr;

    RadientStandardMaterialDefinitionCreateInfo DefinitionCI{};
    RADIENT_STATUS                              Status =
        RadientGLTFConverter::ConvertMaterialDefinition(Material, DefinitionCI);
    if (Status != RADIENT_STATUS_OK)
        return Status;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    Status = AssetManager.CreateStandardMaterialDefinition(
        DefinitionCI, pDefinition.GetAddressOfEmpty());
    if (Status != RADIENT_STATUS_OK)
        return Status;

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    Status = AssetManager.CreateMaterial({pDefinition, Name}, pMaterial.GetAddressOfEmpty());
    if (Status != RADIENT_STATUS_OK)
        return Status;

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    Status = pMaterial->CreateWriter(pWriter.GetAddressOfEmpty());
    if (Status != RADIENT_STATUS_OK)
        return Status;

    Status = RadientGLTFConverter::PopulateMaterial(
        Material, Textures, *pDefinition, *pWriter);
    if (Status != RADIENT_STATUS_OK)
        return Status;

    Status = pWriter->Commit();
    if (Status != RADIENT_STATUS_OK && Status != RADIENT_STATUS_NO_CHANGE)
        return Status;

    *ppMaterial = pMaterial.Detach();
    return RADIENT_STATUS_OK;
}

RadientImport::MaterialAssetList LoadMaterials(IRadientAssetManager&                  AssetManager,
                                               const std::shared_ptr<GLTF::Document>& pDocument,
                                               const RadientImport::TextureAssetList& Textures)
{
    VERIFY_EXPR(pDocument != nullptr);
    if (pDocument == nullptr)
        return {};

    std::vector<IRadientTextureAsset*> RawTextures(Textures.size());
    for (size_t TextureIndex = 0; TextureIndex < Textures.size(); ++TextureIndex)
        RawTextures[TextureIndex] = Textures[TextureIndex];

    const Uint32                     MaterialCount = pDocument->GetMaterialCount();
    RadientImport::MaterialAssetList Materials(MaterialCount);

    for (Uint32 MaterialIndex = 0; MaterialIndex < MaterialCount; ++MaterialIndex)
    {
        const GLTF::Material Material = GLTF::LoadMaterial(*pDocument, MaterialIndex);

        const RADIENT_STATUS Status =
            CreateImportedMaterial(AssetManager,
                                   pDocument->GetModel().materials[MaterialIndex].name.c_str(),
                                   Material,
                                   RawTextures,
                                   Materials[MaterialIndex].GetAddressOfEmpty());
        if (RADIENT_FAILED(Status) || Materials[MaterialIndex] == nullptr)
        {
            LOG_ERROR_MESSAGE("Failed to create Radient material asset for GLTF material ", MaterialIndex);
            Materials[MaterialIndex].Release();
        }
    }

    return Materials;
}

RADIENT_STATUS LoadScene(IRadientMeshImportServices&             MeshImportServices,
                         const std::string&                      SourceURI,
                         const std::shared_ptr<GLTF::Document>&  pDocument,
                         const RadientImport::MaterialAssetList& Materials,
                         IRadientMaterialAsset*                  pDefaultMaterial,
                         IRadientAssetManager*                   pAssetManager,
                         RadientImport::ImportedDocument&        Scene)
{
    VERIFY_EXPR(pDocument != nullptr);
    if (pDocument == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    GLTF::ModelCreateInfo   ModelCI{SourceURI.c_str()};
    GLTF::Model             MetadataModel{ModelCI};
    GLTF::TinyGltfModelView GltfModel{pDocument->GetModel()};

    RadientGLTFGeometryPlan GeometryPlan{GltfModel, MeshImportServices, pDocument};
    RADIENT_STATUS          Status = GeometryPlan.Build(-1);
    if (RADIENT_FAILED(Status))
        return Status;

    RadientMeshLoader MeshLoader{MeshImportServices,
                                 MetadataModel,
                                 GeometryPlan,
                                 Materials,
                                 pDefaultMaterial,
                                 Scene.Meshes};

    // The metadata builder resolves material animation pointers against this
    // identity table. Material assets have already been loaded separately.
    MetadataModel.Materials.resize(Materials.size());

    GLTF::ModelBuilder Builder{ModelCI, MetadataModel};
    Builder.BuildModel(GltfModel, -1, MeshLoader);

    const RADIENT_STATUS MeshStatus = MeshLoader.GetStatus();
    if (RADIENT_FAILED(MeshStatus))
        return MeshStatus;

    // The metadata builder retains meshes even when all their primitives were
    // skipped. Keep their nodes, but omit mesh-specific state from the import.
    for (GLTF::Node& Node : MetadataModel.Nodes)
    {
        if (Node.pMesh != nullptr && Node.pMesh->Primitives.empty())
        {
            Node.pMesh = nullptr;
            Node.pSkin = nullptr;
            Node.Weights.clear();
        }
    }

    Status = RadientGLTFConverter::ExtractSceneGraph(MetadataModel, Scene, pAssetManager, pDocument.get());
    // Append the shared fallback once, after resolving authored material indices.
    if (Status == RADIENT_STATUS_OK && MeshLoader.UsesDefaultMaterial())
        Scene.Materials.emplace_back(pDefaultMaterial);
    return Status;
}

} // namespace RadientGLTFLoader

} // namespace Diligent
