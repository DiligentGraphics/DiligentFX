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
 *  for loss of goodwill, work stoppage, computer failure or malfunction, and any
 *  and all other commercial damages or losses), even if such Contributor has been
 *  advised of the possibility of such damages.
 */

#include "TempDirectory.hpp"
#include "FileSystem.hpp"
#include "TestingEnvironment.hpp"
#include "gtest/gtest.h"

#include "Assets/RadientAssetManagerImpl.hpp"
#include "Assets/RadientAssetResolver.hpp"
#include "Assets/RadientGLTFLoader.hpp"
#include "Assets/RadientMaterialAssetManager.hpp"
#include "Assets/RadientMeshAssetManager.hpp"
#include "Assets/RadientTextureAssetManager.hpp"
#include "GLTFDocument.hpp"
#include "Import/RadientGLTFSceneAssetImporter.hpp"
#include "RadientMaterialTestHelpers.hpp"
#include "RadientMathTestHelpers.hpp"
#include "RadientMorphTargets.h"
#include "RadientStandardMaterialParameters.h"
#include "RadientAssetTestHelpers.hpp"
#include "RadientTestAssetHelpers.hpp"
#include "RadientTestDataHelpers.hpp"
#include "RadientTypesX.hpp"
#include "ThreadPool.hpp"

#define TINYGLTF_NO_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE
#include "../../../../../DiligentTools/ThirdParty/tinygltf/tiny_gltf.h"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

static constexpr float EPSILON = 1e-5f;

static constexpr const char* TransparentPngBase64 =
    "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAACklEQVR4nGMAAQAABQABDQottAAAAABJRU5ErkJggg==";

const std::array<float, 9> TrianglePositions{
    0.f, 0.f, 0.f,
    1.f, 0.f, 0.f,
    0.f, 1.f, 0.f};

const std::array<float, 9> WideTrianglePositions{
    0.f, 0.f, 0.f,
    2.f, 0.f, 0.f,
    0.f, 2.f, 0.f};

const std::array<Uint16, 3> TriangleIndices{0, 1, 2};
const std::array<Uint16, 3> ReversedTriangleIndices{0, 2, 1};

std::string WriteGLTFMeshFile(const TempDirectory& TempDir, bool WithMaterial, bool Indexed = true, const char* SceneGraph = nullptr)
{
    std::vector<Uint8> Buffer;
    Buffer.reserve(sizeof(float) * TrianglePositions.size() + sizeof(Uint16) * TriangleIndices.size());

    const size_t PositionByteOffset = Buffer.size();
    AppendBytes(Buffer, TrianglePositions);

    const size_t IndexByteOffset = Buffer.size();
    AppendBytes(Buffer, TriangleIndices);

    WriteBinaryFile(TempDir, "mesh.bin", Buffer);

    if (SceneGraph == nullptr)
    {
        SceneGraph = R"GLTF(
    "scene": 0,
    "scenes": [{"name": "MainScene", "nodes": [0]}],
    "nodes": [{"name": "TriangleNode", "mesh": 0, "translation": [1, 2, 3], "scale": [2, 3, 4]}])GLTF";
    }

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},)GLTF"
         << SceneGraph << R"GLTF(,
    "buffers": [{"uri": "mesh.bin", "byteLength": )GLTF"
         << Buffer.size() << R"GLTF(}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": )GLTF"
         << PositionByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(float) * TrianglePositions.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << IndexByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(Uint16) * TriangleIndices.size() << R"GLTF(}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}
    ])GLTF";

    if (WithMaterial)
    {
        GLTF << R"GLTF(,
    "materials": [{
        "name": "MeshMaterial",
        "pbrMetallicRoughness": {
            "baseColorFactor": [1.0, 0.25, 0.5, 1.0]
        }
    }])GLTF";
    }

    GLTF << R"GLTF(,
    "meshes": [{
        "name": "TriangleMesh",
        "primitives": [{
            "attributes": {"POSITION": 0})GLTF";
    if (Indexed)
        GLTF << R"GLTF(,
            "indices": 1)GLTF";
    if (WithMaterial)
        GLTF << R"GLTF(,
            "material": 0)GLTF";
    GLTF << R"GLTF(
        }]
    }]
})GLTF";

    return WriteGLTFFile(TempDir, WithMaterial ? "mesh_with_material.gltf" : (Indexed ? "mesh.gltf" : "nonindexed_mesh.gltf"), GLTF.str().c_str());
}

const std::array<Float32, 15> TopologyPositions{
    0.f, 0.f, 0.f,
    1.f, 0.f, 0.f,
    0.f, 1.f, 0.f,
    1.f, 1.f, 0.f,
    0.f, 2.f, 0.f};

struct TopologyMesh
{
    int    Mode;
    Uint32 PositionAccessor;
    bool   Indexed;
};

std::string WriteGLTFTopologyMeshesFile(const TempDirectory&             TempDir,
                                        const std::vector<TopologyMesh>& Meshes,
                                        Uint32                           ElementCount = 5)
{
    std::array<Float32, 15> OtherPositions = TopologyPositions;
    for (Float32& Component : OtherPositions)
    {
        Component *= 2.f;
    }
    std::array<Uint16, 5> Indices{4, 1, 3, 0, 2};
    if (ElementCount < Indices.size())
    {
        for (Uint32 Index = 0; Index < ElementCount; ++Index)
        {
            Indices[Index] = static_cast<Uint16>(Index);
        }
    }
    std::vector<Uint8> Buffer;
    const size_t       PositionOffset = AppendBytes(Buffer, TopologyPositions);
    const size_t       OtherOffset    = AppendBytes(Buffer, OtherPositions);
    const size_t       IndexOffset    = AppendBytes(Buffer, Indices);
    WriteBinaryFile(TempDir, "topology.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[)GLTF";
    for (size_t MeshIndex = 0; MeshIndex < Meshes.size(); ++MeshIndex)
    {
        if (MeshIndex != 0)
        {
            GLTF << ',';
        }
        GLTF << MeshIndex;
    }
    GLTF << R"GLTF(]}],"nodes":[)GLTF";
    for (size_t MeshIndex = 0; MeshIndex < Meshes.size(); ++MeshIndex)
    {
        if (MeshIndex != 0)
        {
            GLTF << ',';
        }
        GLTF << R"GLTF({"mesh":)GLTF" << MeshIndex << '}';
    }
    GLTF << R"GLTF(],"buffers":[{"uri":"topology.bin","byteLength":)GLTF" << Buffer.size()
         << R"GLTF(}],"bufferViews":[{"buffer":0,"byteOffset":)GLTF" << PositionOffset
         << R"GLTF(,"byteLength":)GLTF" << sizeof(TopologyPositions)
         << R"GLTF(},{"buffer":0,"byteOffset":)GLTF" << OtherOffset
         << R"GLTF(,"byteLength":)GLTF" << sizeof(OtherPositions)
         << R"GLTF(},{"buffer":0,"byteOffset":)GLTF" << IndexOffset
         << R"GLTF(,"byteLength":)GLTF" << sizeof(Indices)
         << R"GLTF(}],"accessors":[
        {"bufferView":0,"componentType":5126,"count":)GLTF"
         << ElementCount
         << R"GLTF(,"type":"VEC3","min":[0,0,0],"max":[1,2,0]},
        {"bufferView":1,"componentType":5126,"count":)GLTF"
         << ElementCount
         << R"GLTF(,"type":"VEC3","min":[0,0,0],"max":[2,4,0]},
        {"bufferView":0,"componentType":5126,"count":)GLTF"
         << ElementCount - 1
         << R"GLTF(,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
        {"bufferView":2,"componentType":5123,"count":)GLTF"
         << ElementCount
         << R"GLTF(,"type":"SCALAR"}],"meshes":[)GLTF";
    for (size_t MeshIndex = 0; MeshIndex < Meshes.size(); ++MeshIndex)
    {
        if (MeshIndex != 0)
        {
            GLTF << ',';
        }
        const TopologyMesh& Mesh = Meshes[MeshIndex];
        GLTF << R"GLTF({"primitives":[{"attributes":{"POSITION":)GLTF" << Mesh.PositionAccessor
             << R"GLTF(},"mode":)GLTF" << Mesh.Mode;
        if (Mesh.Indexed)
        {
            GLTF << R"GLTF(,"indices":3)GLTF";
        }
        GLTF << "}]}";
    }
    GLTF << "]}";
    return WriteGLTFFile(TempDir, "topology.gltf", GLTF.str().c_str());
}

class ScopedTopologyWarningCapture final
{
public:
    ScopedTopologyWarningCapture() :
        m_PreviousCallback{DebugMessageCallback}
    {
        EXPECT_EQ(s_pActive, nullptr);
        s_pActive = this;
        SetDebugMessageCallback(Callback);
    }

    ~ScopedTopologyWarningCapture()
    {
        SetDebugMessageCallback(m_PreviousCallback);
        s_pActive = nullptr;
    }

    Uint32 WarningCount = 0;

private:
    static void DILIGENT_CALL_TYPE Callback(DEBUG_MESSAGE_SEVERITY Severity,
                                            const Char*            Message,
                                            const Char*            Function,
                                            const Char*            File,
                                            int                    Line)
    {
        if (Severity == DEBUG_MESSAGE_SEVERITY_WARNING &&
            (std::strstr(Message, "skipping the primitive") != nullptr ||
             std::strstr(Message, "ignoring the incomplete triangle") != nullptr))
        {
            ++s_pActive->WarningCount;
        }
        if (s_pActive->m_PreviousCallback != nullptr)
        {
            s_pActive->m_PreviousCallback(Severity, Message, Function, File, Line);
        }
    }

    const DebugMessageCallbackType              m_PreviousCallback;
    static inline ScopedTopologyWarningCapture* s_pActive = nullptr;
};

std::string WriteGLTFMixedTopologyFile(const TempDirectory& TempDir, bool WithSupportedPrimitives)
{
    const std::array<Float32, 12> Positions{0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f};
    const std::array<Uint16, 4>   Indices{0, 1, 2, 3};
    std::vector<Uint8>            Buffer;
    AppendBytes(Buffer, Positions);
    AppendBytes(Buffer, Indices);
    WriteBinaryFile(TempDir, "mixed_topology.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"name": "TopologyScene", "nodes": [0]}],
    "nodes": [
        {"name": "SkippedRoot", "mesh": 0, "translation": [1, 2, 3], "children": [1, 2, 3]},
        {"name": "ChildMesh", "mesh": 1, "translation": [4, 5, 6]},
        {"name": "CameraNode", "camera": 0},
        {"name": "SkippedInstance", "mesh": 0, "translation": [7, 8, 9]}
    ],
    "cameras": [{"type": "orthographic", "orthographic": {"xmag": 4, "ymag": 3, "znear": 0.5, "zfar": 100}}],
    "buffers": [{"uri": "mixed_topology.bin", "byteLength": 56}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": 0, "byteLength": 48},
        {"buffer": 0, "byteOffset": 48, "byteLength": 8}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"},
        {"bufferView": 0, "componentType": 5126, "count": 2, "type": "VEC3", "min": [0, 0, 0], "max": [1, 0, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 2, "type": "SCALAR"},
        {"bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 4, "type": "SCALAR"}
    ],
    "meshes": [)GLTF";
    for (Uint32 MeshIndex = 0; MeshIndex < 2; ++MeshIndex)
    {
        if (MeshIndex != 0)
        {
            GLTF << ',';
        }
        GLTF << R"GLTF({"primitives":[)GLTF";
        for (int Mode : {0, 1, 2, 3, -1, 7})
        {
            if (Mode != 0)
            {
                GLTF << ',';
            }
            GLTF << R"GLTF({"attributes":{"POSITION":0},"indices":1,"mode":)GLTF" << Mode << '}';
            if (WithSupportedPrimitives && MeshIndex == 1 && Mode >= 0 && Mode < 3)
            {
                GLTF << R"GLTF(,{"attributes":{"POSITION":0},"indices":1,"mode":)GLTF" << Mode + 4 << '}';
            }
        }
        for (int Mode : {4, 5, 6})
        {
            const Uint32 PositionAccessor = 2;
            const Uint32 IndexAccessor    = 3;
            GLTF << R"GLTF(,{"attributes":{"POSITION":)GLTF" << PositionAccessor
                 << R"GLTF(},"indices":)GLTF" << IndexAccessor << R"GLTF(,"mode":)GLTF" << Mode << '}';
            GLTF << R"GLTF(,{"attributes":{"POSITION":)GLTF" << PositionAccessor
                 << R"GLTF(},"mode":)GLTF" << Mode << '}';
            GLTF << R"GLTF(,{"attributes":{"NORMAL":0},"indices":1,"mode":)GLTF" << Mode << '}';
            GLTF << R"GLTF(,{"attributes":{"NORMAL":0},"mode":)GLTF" << Mode << '}';
        }
        GLTF << "]}";
    }
    GLTF << "]}";
    return WriteGLTFFile(TempDir, "mixed_topology.gltf", GLTF.str().c_str());
}

void ExpectTopologySceneHierarchy(const RadientImport::ImportedDocument& Scene)
{
    EXPECT_EQ(Scene.DefaultSceneId, 0u);
    ASSERT_EQ(Scene.Scenes.size(), 1u);
    EXPECT_EQ(Scene.Scenes[0].Name, "TopologyScene");
    ASSERT_EQ(Scene.Scenes[0].RootNodes.size(), 1u);
    EXPECT_EQ(Scene.Scenes[0].RootNodes[0], 0u);
    ASSERT_EQ(Scene.Nodes.size(), 4u);
    EXPECT_EQ(Scene.Nodes[0].Name, "SkippedRoot");
    EXPECT_EQ(Scene.Nodes[0].pMesh, nullptr);
    ExpectFloat3Near(Scene.Nodes[0].Transform.Position, {1.f, 2.f, 3.f});
    ASSERT_EQ(Scene.Nodes[0].Children.size(), 3u);
    EXPECT_EQ(Scene.Nodes[0].Children[0], 1u);
    EXPECT_EQ(Scene.Nodes[0].Children[1], 2u);
    EXPECT_EQ(Scene.Nodes[0].Children[2], 3u);
    EXPECT_EQ(Scene.Nodes[1].Name, "ChildMesh");
    ExpectFloat3Near(Scene.Nodes[1].Transform.Position, {4.f, 5.f, 6.f});
    EXPECT_EQ(Scene.Nodes[2].Name, "CameraNode");
    ASSERT_TRUE(Scene.Nodes[2].Camera.has_value());
    EXPECT_EQ(Scene.Nodes[2].Camera->Projection, RADIENT_CAMERA_PROJECTION_ORTHOGRAPHIC);
    EXPECT_NEAR(Scene.Nodes[2].Camera->HorizontalAperture, 8.f, EPSILON);
    EXPECT_NEAR(Scene.Nodes[2].Camera->VerticalAperture, 6.f, EPSILON);
    EXPECT_EQ(Scene.Nodes[3].Name, "SkippedInstance");
    EXPECT_EQ(Scene.Nodes[3].pMesh, nullptr);
    ExpectFloat3Near(Scene.Nodes[3].Transform.Position, {7.f, 8.f, 9.f});
}

RADIENT_STATUS CreateExpectedTopologyMesh(RadientAssetManagerImpl&   AssetManager,
                                          const std::vector<Uint16>& Indices,
                                          IRadientMeshAsset**        ppMesh)
{
    const RefCntAutoPtr<IRadientDataBlob> pVertices = MakeTestDataBlob(TopologyPositions.data(), sizeof(TopologyPositions));
    const RefCntAutoPtr<IRadientDataBlob> pIndices  = MakeTestDataBlob(Indices.data(), Indices.size() * sizeof(Uint16));
    RadientVertexLayoutDescX              Layout;
    Layout.AddBuffer().AddAttribute("POSITION", RADIENT_VERTEX_COMPONENT_TYPE_FLOAT32, 3);
    IRadientDataBlob* const        VertexBuffer = pVertices;
    RadientMeshPrimitiveCreateInfo Primitive;
    Primitive.ElementCount = static_cast<Uint32>(Indices.size());
    RadientMeshCreateInfo CI;
    CI.VertexData.VertexLayout    = Layout;
    CI.VertexData.ppVertexBuffers = &VertexBuffer;
    CI.VertexData.VertexCount     = 5;
    CI.IndexData.pIndexBuffer     = pIndices;
    CI.IndexData.IndexType        = RADIENT_INDEX_TYPE_UINT16;
    CI.IndexData.IndexCount       = static_cast<Uint32>(Indices.size());
    CI.pPrimitives                = &Primitive;
    CI.PrimitiveCount             = 1;
    return AssetManager.CreateMesh(CI, ppMesh);
}

void ExpectTopologyMeshDesc(IRadientMeshAsset* pMesh, Uint32 VertexCount, Uint32 IndexCount)
{
    ASSERT_NE(pMesh, nullptr);
    const RadientMeshAssetDesc& Desc = pMesh->GetDesc();
    ASSERT_EQ(Desc.GeometryCount, 1u);
    EXPECT_EQ(Desc.pGeometries[0].VertexCount, VertexCount);
    EXPECT_EQ(Desc.pGeometries[0].IndexCount, IndexCount);
    EXPECT_EQ(Desc.pGeometries[0].IndexType, RADIENT_INDEX_TYPE_UINT16);
    ASSERT_EQ(Desc.PrimitiveCount, 1u);
    EXPECT_EQ(Desc.pPrimitives[0].GeometryIndex, 0u);
    EXPECT_EQ(Desc.pPrimitives[0].FirstElement, 0u);
    EXPECT_EQ(Desc.pPrimitives[0].ElementCount, IndexCount);

    const RadientDrawableMeshResolveResult DrawableMesh = RadientMeshAssetManager::GetDrawableMesh(pMesh, false);
    ASSERT_EQ(DrawableMesh.Status, RADIENT_STATUS_OK);
    ASSERT_NE(DrawableMesh.pMesh, nullptr);
    ASSERT_EQ(DrawableMesh.pMesh->Primitives.size(), 1u);
    EXPECT_TRUE(DrawableMesh.pMesh->Primitives[0].IsIndexed);
    EXPECT_EQ(DrawableMesh.pMesh->Primitives[0].FirstElement, 0u);
    EXPECT_EQ(DrawableMesh.pMesh->Primitives[0].ElementCount, IndexCount);
}

std::string WriteGLTFMeshWithMorphTargetsFile(const TempDirectory&          TempDir,
                                              const std::array<Float32, 9>& PositionDeltas,
                                              const std::array<Float32, 9>& NormalDeltas)
{
    const std::array<Float32, 9> Normals{
        0.f, 0.f, 1.f,
        0.f, 0.f, 1.f,
        0.f, 0.f, 1.f};
    std::vector<Uint8>          Buffer;
    const std::array<size_t, 5> ByteOffsets{
        AppendBytes(Buffer, TrianglePositions),
        AppendBytes(Buffer, Normals),
        AppendBytes(Buffer, PositionDeltas),
        AppendBytes(Buffer, NormalDeltas),
        AppendBytes(Buffer, TriangleIndices)};
    WriteBinaryFile(TempDir, "morph_mesh.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"mesh": 0}],
    "buffers": [{"uri": "morph_mesh.bin", "byteLength": )GLTF"
         << Buffer.size() << R"GLTF(}],
    "bufferViews": [)GLTF";
    for (size_t ViewIndex = 0; ViewIndex < ByteOffsets.size(); ++ViewIndex)
    {
        if (ViewIndex != 0)
            GLTF << ',';
        GLTF << R"GLTF({"buffer": 0, "byteOffset": )GLTF" << ByteOffsets[ViewIndex]
             << R"GLTF(, "byteLength": )GLTF"
             << (ViewIndex < 4 ? sizeof(PositionDeltas) : sizeof(TriangleIndices)) << '}';
    }
    GLTF << R"GLTF(],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"},
        {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC3", "min": [1, 2, 3], "max": [7, 8, 9]},
        {"bufferView": 3, "componentType": 5126, "count": 3, "type": "VEC3"},
        {"bufferView": 4, "componentType": 5123, "count": 3, "type": "SCALAR"}
    ],
    "meshes": [{
        "name": "MorphMesh",
        "weights": [0.25],
        "extras": {"targetNames": ["Smile"]},
        "primitives": [
            {"attributes": {"POSITION": 0, "NORMAL": 1}, "indices": 4, "targets": [{"POSITION": 2, "NORMAL": 3}]},
            {"attributes": {"POSITION": 0, "NORMAL": 1}, "indices": 4, "targets": [{"POSITION": 2}]}
        ]
    }]
})GLTF";
    return WriteGLTFFile(TempDir, "morph_mesh.gltf", GLTF.str().c_str());
}

std::string WriteGLTFSceneGraphFile(const TempDirectory& TempDir)
{
    return WriteGLTFFile(TempDir, "scene_graph.gltf",
                         R"GLTF({
    "asset": {"version": "2.0"},
    "extensionsUsed": ["KHR_lights_punctual"],
    "extensions": {
        "KHR_lights_punctual": {
            "lights": [
                {"name": "PointLight", "type": "point", "color": [0.25, 0.5, 1.0], "intensity": 3.0, "range": 10.0}
            ]
        }
    },
    "scene": 1,
    "scenes": [
        {"name": "UnusedScene", "nodes": [2]},
        {"name": "DefaultScene", "nodes": [0]}
    ],
    "cameras": [
        {"name": "Camera", "type": "orthographic", "orthographic": {"xmag": 4.0, "ymag": 3.0, "znear": 0.5, "zfar": 100.0}}
    ],
    "nodes": [
        {"name": "RootNode", "translation": [1, 2, 3], "children": [1]},
        {"name": "CameraLightNode", "camera": 0, "extensions": {"KHR_lights_punctual": {"light": 0}}},
        {"name": "UnusedNode", "scale": [2, 2, 2]}
    ]
})GLTF");
}

std::string WriteGLTFMeshWithShiftedAccessorsFile(const TempDirectory& TempDir)
{
    std::vector<Uint8> Buffer;
    Buffer.reserve(2 * (sizeof(float) * TrianglePositions.size() + sizeof(Uint16) * TriangleIndices.size()));

    const size_t UnusedPositionByteOffset = Buffer.size();
    AppendBytes(Buffer, TrianglePositions);

    const size_t UnusedIndexByteOffset = Buffer.size();
    AppendBytes(Buffer, TriangleIndices);

    const size_t PositionByteOffset = Buffer.size();
    AppendBytes(Buffer, TrianglePositions);

    const size_t IndexByteOffset = Buffer.size();
    AppendBytes(Buffer, TriangleIndices);

    WriteBinaryFile(TempDir, "mesh_shifted_accessors.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"name": "ShiftedAccessorNode", "mesh": 0}],
    "buffers": [{"uri": "mesh_shifted_accessors.bin", "byteLength": )GLTF"
         << Buffer.size() << R"GLTF(}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": )GLTF"
         << UnusedPositionByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(float) * TrianglePositions.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << UnusedIndexByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(Uint16) * TriangleIndices.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << PositionByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(float) * TrianglePositions.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << IndexByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(Uint16) * TriangleIndices.size() << R"GLTF(}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"},
        {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR"}
    ],
    "meshes": [{
        "name": "ShiftedAccessorMesh",
        "primitives": [{
            "attributes": {"POSITION": 2},
            "indices": 3
        }]
    }]
})GLTF";

    return WriteGLTFFile(TempDir, "mesh_shifted_accessors.gltf", GLTF.str().c_str());
}

std::string WriteGLTFMeshesWithSameGeometryDifferentIndicesFile(const TempDirectory& TempDir)
{
    std::vector<Uint8> Buffer;
    Buffer.reserve(sizeof(float) * TrianglePositions.size() +
                   sizeof(Uint16) * (TriangleIndices.size() + ReversedTriangleIndices.size()));

    const size_t PositionByteOffset = Buffer.size();
    AppendBytes(Buffer, TrianglePositions);

    const size_t IndexAByteOffset = Buffer.size();
    AppendBytes(Buffer, TriangleIndices);

    const size_t IndexBByteOffset = Buffer.size();
    AppendBytes(Buffer, ReversedTriangleIndices);

    WriteBinaryFile(TempDir, "same_geometry_different_indices.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0, 1]}],
    "nodes": [
        {"name": "IndexMeshA", "mesh": 0},
        {"name": "IndexMeshB", "mesh": 1}
    ],
    "buffers": [{"uri": "same_geometry_different_indices.bin", "byteLength": )GLTF"
         << Buffer.size() << R"GLTF(}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": )GLTF"
         << PositionByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(float) * TrianglePositions.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << IndexAByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(Uint16) * TriangleIndices.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << IndexBByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(Uint16) * ReversedTriangleIndices.size() << R"GLTF(}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"},
        {"bufferView": 2, "componentType": 5123, "count": 3, "type": "SCALAR"}
    ],
    "meshes": [
        {"name": "IndexMeshA", "primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]},
        {"name": "IndexMeshB", "primitives": [{"attributes": {"POSITION": 0}, "indices": 2}]}
    ]
})GLTF";

    return WriteGLTFFile(TempDir, "same_geometry_different_indices.gltf", GLTF.str().c_str());
}

std::string WriteGLTFMeshesWithSameIndicesDifferentGeometryFile(const TempDirectory& TempDir)
{
    std::vector<Uint8> Buffer;
    Buffer.reserve(sizeof(float) * (TrianglePositions.size() + WideTrianglePositions.size()) +
                   sizeof(Uint16) * TriangleIndices.size());

    const size_t PositionAByteOffset = Buffer.size();
    AppendBytes(Buffer, TrianglePositions);

    const size_t PositionBByteOffset = Buffer.size();
    AppendBytes(Buffer, WideTrianglePositions);

    const size_t IndexByteOffset = Buffer.size();
    AppendBytes(Buffer, TriangleIndices);

    WriteBinaryFile(TempDir, "same_indices_different_geometry.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0, 1]}],
    "nodes": [
        {"name": "GeometryMeshA", "mesh": 0},
        {"name": "GeometryMeshB", "mesh": 1}
    ],
    "buffers": [{"uri": "same_indices_different_geometry.bin", "byteLength": )GLTF"
         << Buffer.size() << R"GLTF(}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": )GLTF"
         << PositionAByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(float) * TrianglePositions.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << PositionBByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(float) * WideTrianglePositions.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << IndexByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(Uint16) * TriangleIndices.size() << R"GLTF(}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [2, 2, 0]},
        {"bufferView": 2, "componentType": 5123, "count": 3, "type": "SCALAR"}
    ],
    "meshes": [
        {"name": "GeometryMeshA", "primitives": [{"attributes": {"POSITION": 0}, "indices": 2}]},
        {"name": "GeometryMeshB", "primitives": [{"attributes": {"POSITION": 1}, "indices": 2}]}
    ]
})GLTF";

    return WriteGLTFFile(TempDir, "same_indices_different_geometry.gltf", GLTF.str().c_str());
}

std::string WriteGLTFMeshesWithSameGeometryDifferentMaterialsFile(const TempDirectory& TempDir)
{
    std::vector<Uint8> Buffer;
    Buffer.reserve(sizeof(float) * TrianglePositions.size() + sizeof(Uint16) * TriangleIndices.size());

    const size_t PositionByteOffset = Buffer.size();
    AppendBytes(Buffer, TrianglePositions);

    const size_t IndexByteOffset = Buffer.size();
    AppendBytes(Buffer, TriangleIndices);

    WriteBinaryFile(TempDir, "same_geometry_different_materials.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0, 1]}],
    "nodes": [
        {"name": "MaterialMeshA", "mesh": 0},
        {"name": "MaterialMeshB", "mesh": 1}
    ],
    "buffers": [{"uri": "same_geometry_different_materials.bin", "byteLength": )GLTF"
         << Buffer.size() << R"GLTF(}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": )GLTF"
         << PositionByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(float) * TrianglePositions.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << IndexByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(Uint16) * TriangleIndices.size() << R"GLTF(}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}
    ],
    "materials": [
        {"name": "Red", "pbrMetallicRoughness": {"baseColorFactor": [1, 0, 0, 1]}},
        {"name": "Green", "pbrMetallicRoughness": {"baseColorFactor": [0, 1, 0, 1]}}
    ],
    "meshes": [
        {"name": "MaterialMeshA", "primitives": [{"attributes": {"POSITION": 0}, "indices": 1, "material": 0}]},
        {"name": "MaterialMeshB", "primitives": [{"attributes": {"POSITION": 0}, "indices": 1, "material": 1}]}
    ]
})GLTF";

    return WriteGLTFFile(TempDir, "same_geometry_different_materials.gltf", GLTF.str().c_str());
}

std::string WriteGLTFMeshesWithSameGeometryDifferentPrimitiveListsFile(const TempDirectory& TempDir)
{
    std::vector<Uint8> Buffer;
    Buffer.reserve(sizeof(float) * TrianglePositions.size() + sizeof(Uint16) * TriangleIndices.size());

    const size_t PositionByteOffset = Buffer.size();
    AppendBytes(Buffer, TrianglePositions);

    const size_t IndexByteOffset = Buffer.size();
    AppendBytes(Buffer, TriangleIndices);

    WriteBinaryFile(TempDir, "same_geometry_different_primitive_lists.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0, 1]}],
    "nodes": [
        {"name": "PrimitiveListMeshA", "mesh": 0},
        {"name": "PrimitiveListMeshB", "mesh": 1}
    ],
    "buffers": [{"uri": "same_geometry_different_primitive_lists.bin", "byteLength": )GLTF"
         << Buffer.size() << R"GLTF(}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": )GLTF"
         << PositionByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(float) * TrianglePositions.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << IndexByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(Uint16) * TriangleIndices.size() << R"GLTF(}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}
    ],
    "meshes": [
        {"name": "PrimitiveListMeshA", "primitives": [
            {"attributes": {"POSITION": 0}, "indices": 1}
        ]},
        {"name": "PrimitiveListMeshB", "primitives": [
            {"attributes": {"POSITION": 0}, "indices": 1},
            {"attributes": {"POSITION": 0}, "indices": 1}
        ]}
    ]
})GLTF";

    return WriteGLTFFile(TempDir, "same_geometry_different_primitive_lists.gltf", GLTF.str().c_str());
}

std::string WriteGLTFTwoMeshesWithIdenticalPrimitiveDataFile(const TempDirectory& TempDir)
{
    std::vector<Uint8> Buffer;
    Buffer.reserve(2 * (sizeof(float) * TrianglePositions.size() + sizeof(Uint16) * TriangleIndices.size()));

    const size_t Position0ByteOffset = Buffer.size();
    AppendBytes(Buffer, TrianglePositions);

    const size_t Index0ByteOffset = Buffer.size();
    AppendBytes(Buffer, TriangleIndices);

    const size_t Position1ByteOffset = Buffer.size();
    AppendBytes(Buffer, TrianglePositions);

    const size_t Index1ByteOffset = Buffer.size();
    AppendBytes(Buffer, TriangleIndices);

    WriteBinaryFile(TempDir, "two_identical_meshes.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0, 1]}],
    "nodes": [
        {"name": "TriangleNodeA", "mesh": 0},
        {"name": "TriangleNodeB", "mesh": 1}
    ],
    "buffers": [{"uri": "two_identical_meshes.bin", "byteLength": )GLTF"
         << Buffer.size() << R"GLTF(}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": )GLTF"
         << Position0ByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(float) * TrianglePositions.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << Index0ByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(Uint16) * TriangleIndices.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << Position1ByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(float) * TrianglePositions.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << Index1ByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(Uint16) * TriangleIndices.size() << R"GLTF(}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"},
        {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR"}
    ],
    "meshes": [
        {
            "name": "TriangleMeshA",
            "primitives": [{
                "attributes": {"POSITION": 0},
                "indices": 1
            }]
        },
        {
            "name": "TriangleMeshB",
            "primitives": [{
                "attributes": {"POSITION": 2},
                "indices": 3
            }]
        }
    ]
})GLTF";

    return WriteGLTFFile(TempDir, "two_identical_meshes.gltf", GLTF.str().c_str());
}

std::string WriteGLTFMeshWithAlternatingPrimitiveGeometryFile(const TempDirectory& TempDir)
{
    std::vector<Uint8> Buffer;
    Buffer.reserve(sizeof(float) * (TrianglePositions.size() + WideTrianglePositions.size()) +
                   2 * sizeof(Uint16) * TriangleIndices.size());

    const size_t PositionAByteOffset = Buffer.size();
    AppendBytes(Buffer, TrianglePositions);

    const size_t IndexAByteOffset = Buffer.size();
    AppendBytes(Buffer, TriangleIndices);

    const size_t PositionBByteOffset = Buffer.size();
    AppendBytes(Buffer, WideTrianglePositions);

    const size_t IndexBByteOffset = Buffer.size();
    AppendBytes(Buffer, TriangleIndices);

    WriteBinaryFile(TempDir, "alternating_geometry.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"name": "AlternatingNode", "mesh": 0}],
    "buffers": [{"uri": "alternating_geometry.bin", "byteLength": )GLTF"
         << Buffer.size() << R"GLTF(}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": )GLTF"
         << PositionAByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(float) * TrianglePositions.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << IndexAByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(Uint16) * TriangleIndices.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << PositionBByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(float) * WideTrianglePositions.size() << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << IndexBByteOffset << R"GLTF(, "byteLength": )GLTF"
         << sizeof(Uint16) * TriangleIndices.size() << R"GLTF(}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"},
        {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [2, 2, 0]},
        {"bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR"}
    ],
    "meshes": [{
        "name": "AlternatingGeometryMesh",
        "primitives": [
            {"attributes": {"POSITION": 0}, "indices": 1},
            {"attributes": {"POSITION": 2}, "indices": 3},
            {"attributes": {"POSITION": 0}, "indices": 1},
            {"attributes": {"POSITION": 2}, "indices": 3}
        ]
    }]
})GLTF";

    return WriteGLTFFile(TempDir, "alternating_geometry.gltf", GLTF.str().c_str());
}

std::string WriteGLTFDataURITextureFile(const TempDirectory& TempDir)
{
    const std::string Contents =
        std::string{R"GLTF({
    "asset": {"version": "2.0"},
    "images": [{"name": "DataURITexture", "uri": "data:image/png;base64,)GLTF"} +
        TransparentPngBase64 +
        R"GLTF("}],
    "textures": [{"source": 0}]
})GLTF";

    return WriteGLTFFile(TempDir, "data_uri_texture.gltf", Contents.c_str());
}

std::string WriteGLTFExternalTextureFile(const TempDirectory& TempDir)
{
    const std::string ImagePath = TempDir.Get() + "/external.png";
    std::ofstream     ImageFile{ImagePath, std::ios::binary};
    EXPECT_TRUE(ImageFile.is_open());
    ImageFile.write(reinterpret_cast<const char*>(TransparentPng.data()), TransparentPng.size());

    return WriteGLTFFile(TempDir, "external_texture.gltf",
                         R"GLTF({
    "asset": {"version": "2.0"},
    "images": [{"name": "ExternalTexture", "uri": "external.png"}],
    "textures": [{"source": 0}]
})GLTF");
}

std::string WriteGLTFMaterialWithoutTexturesFile(const TempDirectory& TempDir)
{
    return WriteGLTFFile(TempDir, "material_without_textures.gltf",
                         R"GLTF({
    "asset": {"version": "2.0"},
    "materials": [{
        "name": "PlainMaterial",
        "doubleSided": true,
        "pbrMetallicRoughness": {
            "baseColorFactor": [0.25, 0.5, 0.75, 1.0],
            "metallicFactor": 0.125,
            "roughnessFactor": 0.875
        }
    }]
})GLTF");
}

std::string WriteGLTFSpecularGlossinessMaterialFile(const TempDirectory& TempDir)
{
    return WriteGLTFFile(TempDir, "specular_glossiness_material.gltf",
                         R"GLTF({
    "asset": {"version": "2.0"},
    "extensionsUsed": ["KHR_materials_pbrSpecularGlossiness"],
    "materials": [{
        "name": "SpecularGlossinessMaterial",
        "doubleSided": true,
        "extensions": {
            "KHR_materials_pbrSpecularGlossiness": {
                "diffuseFactor": [0.15, 0.25, 0.35, 0.45],
                "specularFactor": [0.55, 0.65, 0.75],
                "glossinessFactor": 0.85
            }
        }
    }]
})GLTF");
}

std::string WriteGLTFMaterialWithTextureDependencyFile(const TempDirectory& TempDir)
{
    const std::string ImagePath = TempDir.Get() + "/external.png";
    std::ofstream     ImageFile{ImagePath, std::ios::binary};
    EXPECT_TRUE(ImageFile.is_open());
    ImageFile.write(reinterpret_cast<const char*>(TransparentPng.data()), TransparentPng.size());

    return WriteGLTFFile(TempDir, "material_with_texture.gltf",
                         R"GLTF({
    "asset": {"version": "2.0"},
    "images": [{"name": "ExternalTexture", "uri": "external.png"}],
    "textures": [{"source": 0}],
    "materials": [{
        "name": "TexturedMaterial",
        "pbrMetallicRoughness": {
            "baseColorTexture": {"index": 0, "texCoord": 1}
        }
    }]
})GLTF");
}

std::string WriteGLTFTextureColorSpaceUsageFile(const TempDirectory& TempDir)
{
    const std::string ImagePath = TempDir.Get() + "/color_space.png";
    std::ofstream     ImageFile{ImagePath, std::ios::binary};
    EXPECT_TRUE(ImageFile.is_open());
    ImageFile.write(reinterpret_cast<const char*>(TransparentPng.data()), TransparentPng.size());

    return WriteGLTFFile(TempDir, "texture_color_space_usage.gltf",
                         R"GLTF({
    "asset": {"version": "2.0"},
    "extensionsUsed": ["KHR_materials_pbrSpecularGlossiness", "KHR_materials_specular"],
    "images": [{"uri": "color_space.png"}],
    "textures": [
        {"source": 0},
        {"source": 0},
        {"source": 0},
        {"source": 0},
        {"source": 0},
        {"source": 0}
    ],
    "materials": [
        {"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}},
        {"normalTexture": {"index": 1}},
        {
            "pbrMetallicRoughness": {"baseColorTexture": {"index": 2}},
            "normalTexture": {"index": 2}
        },
        {
            "extensions": {
                "KHR_materials_pbrSpecularGlossiness": {
                    "specularGlossinessTexture": {"index": 3}
                }
            }
        },
        {
            "extensions": {
                "KHR_materials_specular": {
                    "specularTexture": {"index": 4},
                    "specularColorTexture": {"index": 5}
                }
            }
        }
    ]
})GLTF");
}

std::string WriteGLTFWithMissingAndValidTextureSourcesFile(const TempDirectory& TempDir)
{
    const std::string ImagePath = TempDir.Get() + "/external.png";
    std::ofstream     ImageFile{ImagePath, std::ios::binary};
    EXPECT_TRUE(ImageFile.is_open());
    ImageFile.write(reinterpret_cast<const char*>(TransparentPng.data()), TransparentPng.size());

    return WriteGLTFFile(TempDir, "missing_and_valid_texture_sources.gltf",
                         R"GLTF({
    "asset": {"version": "2.0"},
    "images": [{"name": "ExternalTexture", "uri": "external.png"}],
    "textures": [
        {"source": 99},
        {"source": 0}
    ]
})GLTF");
}

std::string WriteGLTFBufferViewTextureFile(const TempDirectory& TempDir)
{
    const std::string Contents =
        std::string{R"GLTF({
    "asset": {"version": "2.0"},
    "buffers": [{
        "uri": "data:application/octet-stream;base64,)GLTF"} +
        TransparentPngBase64 +
        R"GLTF(",
        "byteLength": )GLTF" +
        std::to_string(TransparentPng.size()) +
        R"GLTF(
    }],
    "bufferViews": [{
        "buffer": 0,
        "byteOffset": 0,
        "byteLength": )GLTF" +
        std::to_string(TransparentPng.size()) +
        R"GLTF(
    }],
    "images": [{
        "name": "BufferViewTexture",
        "bufferView": 0,
        "mimeType": "image/png"
    }],
    "textures": [{"source": 0}]
})GLTF";

    return WriteGLTFFile(TempDir, "buffer_view_texture.gltf", Contents.c_str());
}

std::string WriteGLTFDataURIAndBufferViewTexturesFile(const TempDirectory& TempDir)
{
    const std::string Contents =
        std::string{R"GLTF({
    "asset": {"version": "2.0"},
    "buffers": [{
        "uri": "data:application/octet-stream;base64,)GLTF"} +
        TransparentPngBase64 +
        R"GLTF(",
        "byteLength": )GLTF" +
        std::to_string(TransparentPng.size()) +
        R"GLTF(
    }],
    "bufferViews": [{
        "buffer": 0,
        "byteOffset": 0,
        "byteLength": )GLTF" +
        std::to_string(TransparentPng.size()) +
        R"GLTF(
    }],
    "images": [
        {
            "name": "BufferViewTexture",
            "bufferView": 0,
            "mimeType": "image/png"
        },
        {
            "name": "DataURITexture",
            "uri": "data:image/png;base64,)GLTF" +
        TransparentPngBase64 +
        R"GLTF("
        }
    ],
    "textures": [
        {"source": 0},
        {"source": 1}
    ]
})GLTF";

    return WriteGLTFFile(TempDir, "data_uri_and_buffer_view_textures.gltf", Contents.c_str());
}

std::shared_ptr<GLTF::Document> LoadMetadataOnlyDocument(const std::string& GLTFPath)
{
    GLTF::DocumentLoadInfo LoadInfo;
    LoadInfo.FileName     = GLTFPath.c_str();
    LoadInfo.DecodeImages = false;
    return std::make_shared<GLTF::Document>(LoadInfo);
}

void ProcessQueuedTasks(IThreadPool& ThreadPool)
{
    while (ThreadPool.GetQueueSize() != 0)
        ThreadPool.ProcessTask(0, false);
}

void WaitForAllTasksAndStop(IThreadPool& ThreadPool)
{
    ThreadPool.WaitForAllTasks();
    ThreadPool.StopThreads();
}

RefCntAutoPtr<RadientAssetManagerImpl> CreateLoaderAssetManager(IThreadPool*           pThreadPool,
                                                                IRadientAssetResolver* pResolver = nullptr)
{
    RadientAssetManagerImpl::CreateInfo CI;
    CI.pThreadPool           = pThreadPool;
    CI.Assets.pAssetResolver = pResolver;
    return RadientAssetManagerImpl::Create(CI);
}

RadientImport::TextureAssetList LoadTextures(IRadientAssetManager& AssetManager,
                                             const std::string&    GLTFPath)
{
    return RadientGLTFLoader::LoadTextures(AssetManager, GLTFPath, LoadMetadataOnlyDocument(GLTFPath));
}

RadientImport::MaterialAssetList LoadMaterials(IRadientAssetManager&                  AssetManager,
                                               const std::shared_ptr<GLTF::Document>& pDocument,
                                               const RadientImport::TextureAssetList& Textures)
{
    return RadientGLTFLoader::LoadMaterials(AssetManager, pDocument, Textures);
}

RADIENT_STATUS LoadScene(RadientAssetManagerImpl&                AssetManager,
                         const std::string&                      GLTFPath,
                         const std::shared_ptr<GLTF::Document>&  pDocument,
                         const RadientImport::MaterialAssetList& Materials,
                         RadientImport::ImportedDocument&        Scene,
                         IRadientMaterialAsset*                  pDefaultMaterial = nullptr)
{
    const RefCntAutoPtr<IRadientMeshImportServices> pMeshServices = AssetManager.CreateMeshImportServices();
    return RadientGLTFLoader::LoadScene(*pMeshServices, GLTFPath, pDocument, Materials,
                                        pDefaultMaterial, &AssetManager, Scene);
}


// Deliberately opaque identities: no basename fallback or path normalization.
// Tests use a zero-worker pool, so all calls execute on the test thread.
class DependencyURIResolver final : public ObjectBase<IRadientAssetResolver>
{
public:
    using TBase = ObjectBase<IRadientAssetResolver>;
    explicit DependencyURIResolver(IReferenceCounters* Counters) :
        TBase{Counters},
        Storage{MakeNewRCObj<TestRadientAssetResolver>()()}
    {}
    IMPLEMENT_QUERY_INTERFACE_IN_PLACE(IID_RadientAssetResolver, TBase)

    void Add(const std::string& URI, const std::string& Base, const std::string& Resolved, std::vector<Uint8> Data)
    {
        Bases.emplace(URI, Base);
        Storage->AddAsset(URI, Resolved, std::move(Data));
    }
    RADIENT_STATUS DILIGENT_CALL_TYPE ResolveAssetLocation(const RadientAssetResolveInfo& Info, IRadientAssetLocation** Location) override
    {
        const std::string URI  = Info.URI != nullptr ? Info.URI : "";
        const std::string Base = Info.BaseURI != nullptr ? Info.BaseURI : "";
        Requests.emplace_back(URI, Base);
        auto It = Bases.find(URI);
        if (It == Bases.end() || It->second != Base)
        {
            ADD_FAILURE() << "Unexpected dependency pair: " << URI << " relative to " << Base;
            *Location = nullptr;
            return RADIENT_STATUS_NOT_FOUND;
        }
        return Storage->ResolveAssetLocation(Info, Location);
    }
    RADIENT_STATUS DILIGENT_CALL_TYPE                CheckAsset(IRadientAssetLocation* Location) override { return Storage->CheckAsset(Location); }
    RADIENT_STATUS DILIGENT_CALL_TYPE                OpenAsset(IRadientAssetLocation* Location, IRadientAssetData** Data) override { return Storage->OpenAsset(Location, Data); }
    std::vector<std::pair<std::string, std::string>> Requests;

private:
    std::map<std::string, std::string>      Bases;
    RefCntAutoPtr<TestRadientAssetResolver> Storage;
};

class ConcurrentTextureAssetResolver final : public ObjectBase<IRadientAssetResolver>
{
public:
    using TBase = ObjectBase<IRadientAssetResolver>;

    explicit ConcurrentTextureAssetResolver(IReferenceCounters* pRefCounters) :
        TBase{pRefCounters}
    {
        m_Data[0] = MakeNewRCObj<TestRadientAssetData>()(
            std::vector<Uint8>{TransparentPng.begin(), TransparentPng.end()},
            "memory://textures/transparent.png", std::make_shared<TestRadientAssetResolverStats>());
        m_Data[1] = MakeNewRCObj<TestRadientAssetData>()(
            std::vector<Uint8>{WhitePng.begin(), WhitePng.end()},
            "memory://textures/white.png", std::make_shared<TestRadientAssetResolverStats>());
    }

    IMPLEMENT_QUERY_INTERFACE_IN_PLACE(IID_RadientAssetResolver, TBase)

    RADIENT_STATUS DILIGENT_CALL_TYPE CheckAsset(IRadientAssetLocation* pLocation) override
    {
        return FindSource(pLocation) < m_Data.size() ? RADIENT_STATUS_OK : RADIENT_STATUS_NOT_FOUND;
    }

    RADIENT_STATUS DILIGENT_CALL_TYPE ResolveAssetLocation(const RadientAssetResolveInfo& ResolveInfo,
                                                           IRadientAssetLocation**        ppLocation) override
    {
        if (ppLocation == nullptr || ResolveInfo.URI == nullptr)
            return RADIENT_STATUS_INVALID_ARGUMENT;
        *ppLocation = nullptr;

        const std::string URI      = ResolveInfo.URI;
        const size_t      SlashPos = URI.find_last_of("/\\");
        const std::string FileName = SlashPos != std::string::npos ? URI.substr(SlashPos + 1) : URI;

        // clang-format off
        const Uint32 Index = FileName == "transparent.png" ? 0u :
                             FileName == "white.png"      ?  1u : 
                                                             2u;
        // clang-format on
        if (Index >= m_Data.size())
            return RADIENT_STATUS_NOT_FOUND;

        RefCntAutoPtr<TestRadientAssetLocation> pLocation{
            MakeNewRCObj<TestRadientAssetLocation>()(m_Data[Index]->GetResolvedURI())};
        pLocation->QueryInterface(IID_RadientAssetLocation, ppLocation);
        return RADIENT_STATUS_OK;
    }

    RADIENT_STATUS DILIGENT_CALL_TYPE OpenAsset(IRadientAssetLocation* pLocation, IRadientAssetData** ppData) override
    {
        if (ppData == nullptr)
            return RADIENT_STATUS_INVALID_ARGUMENT;
        *ppData            = nullptr;
        const Uint32 Index = FindSource(pLocation);
        if (Index >= m_Data.size())
            return RADIENT_STATUS_NOT_FOUND;
        OnOpen(Index);
        m_Data[Index]->QueryInterface(IID_RadientAssetData, ppData);
        return RADIENT_STATUS_OK;
    }

    std::function<void(Uint32)> OnOpen;

private:
    Uint32 FindSource(IRadientAssetLocation* pLocation) const
    {
        if (pLocation != nullptr && pLocation->GetLocation() != nullptr)
        {
            for (Uint32 Index = 0; Index < m_Data.size(); ++Index)
            {
                if (std::strcmp(pLocation->GetLocation(), m_Data[Index]->GetResolvedURI()) == 0)
                    return Index;
            }
        }
        return static_cast<Uint32>(m_Data.size());
    }

    std::array<RefCntAutoPtr<TestRadientAssetData>, 2> m_Data;
};

} // namespace

TEST(RadientGLTFLoaderTest, ImporterRecognizesGLTFAndGLBURIs)
{
    const RefCntAutoPtr<IRadientSceneAssetImporter> pImporter = CreateRadientGLTFSceneAssetImporter();
    ASSERT_NE(pImporter, nullptr);
    EXPECT_STREQ(pImporter->GetIdentifier(), "gltf");
    EXPECT_TRUE(pImporter->CanImport("scene.gltf"));
    EXPECT_TRUE(pImporter->CanImport("scene.glb"));
    EXPECT_TRUE(pImporter->CanImport("memory://assets/SCENE.GLTF?revision=2#scene"));
    EXPECT_TRUE(pImporter->CanImport("memory://assets/scene.GlB#node"));
    EXPECT_FALSE(pImporter->CanImport("scene.obj"));
    EXPECT_FALSE(pImporter->CanImport("scene.gltf.backup"));
    EXPECT_FALSE(pImporter->CanImport("download?file=scene.glb"));
}

TEST(RadientGLTFLoaderTest, ImporterUsesSuppliedRootAndPublicAssetServices)
{
    const std::string  Source = R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"name": "Imported triangle", "mesh": 0}],
    "buffers": [{"uri": "mesh.bin", "byteLength": 42}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": 0, "byteLength": 36},
        {"buffer": 0, "byteOffset": 36, "byteLength": 6}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}
    ],
    "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}]
})GLTF";
    std::vector<Uint8> Buffer;
    AppendBytes(Buffer, TrianglePositions);
    AppendBytes(Buffer, TriangleIndices);
    RefCntAutoPtr<TestRadientAssetResolver> pResolver{MakeNewRCObj<TestRadientAssetResolver>()()};
    pResolver->AddAsset("input.gltf", "memory://resolved/input.gltf", {Source.begin(), Source.end()});
    pResolver->AddAsset("mesh.bin", "memory://resolved/mesh.bin", std::move(Buffer));
    RefCntAutoPtr<IRadientAssetData> pRootData;
    ASSERT_EQ(OpenAsset(pResolver, {"input.gltf", nullptr}, &pRootData), RADIENT_STATUS_OK);
    RefCntWeakPtr<IRadientAssetData> WeakRoot{pRootData.RawPtr()};
    EXPECT_EQ(pResolver->GetStats().OpenCount, 1u);

    const RefCntAutoPtr<IThreadPool>             pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    const RefCntAutoPtr<RadientAssetManagerImpl> pManager    = CreateLoaderAssetManager(pThreadPool, pResolver);
    ASSERT_NE(pManager, nullptr);
    const RefCntAutoPtr<IRadientMeshImportServices> pMeshServices = pManager->CreateMeshImportServices();
    RefCntAutoPtr<IRadientMaterialAsset>            pDefaultMaterial;
    ASSERT_EQ(CreateStandardMaterialAsset(static_cast<IRadientAssetManager&>(*pManager), {}, &pDefaultMaterial), RADIENT_STATUS_OK);
    RadientSceneAssetImportContext Context;
    Context.pSourceData                                       = pRootData;
    Context.pAssetResolver                                    = pResolver;
    Context.pAssetManager                                     = pManager;
    Context.pMeshImportServices                               = pMeshServices;
    Context.pDefaultMaterial                                  = pDefaultMaterial;
    const RefCntAutoPtr<IRadientSceneAssetImporter> pImporter = CreateRadientGLTFSceneAssetImporter();
    RadientImport::ImportedDocument                 Scene;
    ASSERT_EQ(pImporter->Import(Context, Scene), RADIENT_STATUS_OK);
    // Only the external buffer is opened during Import; root bytes are reused.
    EXPECT_EQ(pResolver->GetStats().OpenCount, 2u);
    ASSERT_EQ(Scene.Meshes.size(), 1u);
    ASSERT_EQ(Scene.Nodes.size(), 1u);
    EXPECT_EQ(Scene.Nodes[0].Name, "Imported triangle");
    EXPECT_EQ(Scene.Meshes[0]->GetName(), nullptr);
    EXPECT_EQ(Scene.Nodes[0].pMesh, Scene.Meshes[0]);
    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_PENDING);
    Context = {};
    pRootData.Release();

    ASSERT_EQ(Testing::WaitForAssetLoad(Scene.Meshes[0], *pThreadPool), RADIENT_STATUS_OK);
    const RadientMeshAssetDesc& Desc = Scene.Meshes[0]->GetDesc();
    ASSERT_EQ(Desc.GeometryCount, 1u);
    EXPECT_EQ(Desc.pGeometries[0].VertexCount, 3u);
    EXPECT_EQ(Desc.pGeometries[0].IndexType, RADIENT_INDEX_TYPE_UINT16);
    EXPECT_EQ(Desc.pGeometries[0].IndexCount, 3u);
    ASSERT_EQ(Desc.PrimitiveCount, 1u);
    EXPECT_EQ(Desc.pPrimitives[0].FirstElement, 0u);
    EXPECT_EQ(Desc.pPrimitives[0].ElementCount, 3u);
    EXPECT_EQ(Desc.pPrimitives[0].pMaterial, pDefaultMaterial.RawPtr());
    EXPECT_EQ(WeakRoot.Lock(), nullptr);
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, DecodesDependencyPathsAndPreservesResolvedDocumentBase)
{
    TempDirectory                             Directory{"RadientGLTFColonReferences"};
    const std::string                         OpaqueSourceURI = "store:opaque-document?directory=not/a/path#scene.gltf";
    const std::pair<const char*, const char*> References[]    = {
        {"../mesh%20+%2520data.bin", "../mesh +%20data.bin"},
        {"https://cdn.example.com/data/mesh.bin?version=2#part", "https://cdn.example.com/data/mesh.bin?version=2#part"},
        {"/shared/mesh.bin", "/shared/mesh.bin"},
        {"//cdn.example.com/shared/mesh.bin", "//cdn.example.com/shared/mesh.bin"},
        {"package:mesh%2Fdata", "package:mesh/data"},
        {"./unchanged/../mesh.bin", "./unchanged/../mesh.bin"},
        {"image%3Ared.png", "./image:red.png"},
        {"folder%3Ared/image.png", "./folder:red/image.png"},
        {"C%3Adata.bin", "./C:data.bin"},
        {OpaqueSourceURI.c_str(), OpaqueSourceURI.c_str()}};
    for (const auto& Pair : References)
    {
        const char*       Reference = Pair.first;
        const bool        ColonFile = std::strstr(Reference, "%3A") != nullptr;
        const std::string SourceURI = ColonFile ? Directory.Get() + "/document.gltf" : OpaqueSourceURI;
        SCOPED_TRACE(Reference);
        const std::string ImageURI         = std::string{Reference} + ".png";
        const std::string DecodedReference = Pair.second;
        const std::string DecodedImage     = DecodedReference + ".png";
        const std::string Source =
            std::string{R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
            "nodes":[{"mesh":0}],"buffers":[{"uri":")"} +
            Reference + R"(","byteLength":36}],
            "bufferViews":[{"buffer":0,"byteLength":36}],
            "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}],
            "meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],
            "images":[{"uri":")" +
            ImageURI + R"("}],"textures":[{"source":0}]})";
        std::vector<Uint8> Buffer;
        AppendBytes(Buffer, TrianglePositions);
        RefCntAutoPtr<DependencyURIResolver> Resolver{MakeNewRCObj<DependencyURIResolver>()()};
        Resolver->Add("input.gltf", "", SourceURI, {Source.begin(), Source.end()});
        Resolver->Add(DecodedReference, SourceURI, "resolved:buffer", std::move(Buffer));
        Resolver->Add(DecodedImage, SourceURI, "resolved:image", {TransparentPng.begin(), TransparentPng.end()});
        RefCntAutoPtr<IRadientAssetData> Root;
        ASSERT_EQ(OpenAsset(Resolver, {"input.gltf"}, &Root), RADIENT_STATUS_OK);
        auto                                 Pool     = CreateThreadPool(ThreadPoolCreateInfo{0});
        auto                                 Manager  = CreateLoaderAssetManager(Pool, Resolver);
        auto                                 Services = Manager->CreateMeshImportServices();
        RefCntAutoPtr<IRadientMaterialAsset> Material;
        ASSERT_EQ(CreateStandardMaterialAsset(*Manager, {}, &Material), RADIENT_STATUS_OK);
        RadientSceneAssetImportContext Context;
        Context.pSourceData         = Root;
        Context.pAssetResolver      = Resolver;
        Context.pAssetManager       = Manager;
        Context.pMeshImportServices = Services;
        Context.pDefaultMaterial    = Material;
        RadientImport::ImportedDocument Scene;
        ASSERT_EQ(CreateRadientGLTFSceneAssetImporter()->Import(Context, Scene), RADIENT_STATUS_OK);
        ASSERT_EQ(Scene.Meshes.size(), 1u);
        ASSERT_EQ(Scene.Textures.size(), 1u);
        ProcessQueuedTasks(*Pool);
        EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);
        EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Scene.Textures[0]), RADIENT_STATUS_OK);
        EXPECT_EQ(Scene.Meshes[0]->GetDesc().pGeometries[0].VertexCount, 3u);
        EXPECT_EQ(Scene.Textures[0]->GetDesc().Width, 1u);
        if (ColonFile)
        {
            // The importer preserves an explicit relative path. Check the actual
            // filesystem resolver on every platform, including Windows where the
            // colon-containing file cannot be created (it could name an ADS).
            auto Filesystem = CreateDefaultRadientAssetResolver();
            for (const auto& Path : {DecodedReference, DecodedImage})
            {
                RefCntAutoPtr<IRadientAssetLocation> Location;
                ASSERT_EQ(Filesystem->ResolveAssetLocation({Path.c_str(), SourceURI.c_str()}, &Location), RADIENT_STATUS_OK);
                EXPECT_EQ(Location->GetLocation(), FileSystem::SimplifyPath((Directory.Get() + "/" + Path.substr(2)).c_str()));
            }
            EXPECT_STREQ(Scene.Textures[0]->GetReference().URI, DecodedImage.c_str());
        }
        EXPECT_NE(std::find(Resolver->Requests.begin(), Resolver->Requests.end(), std::make_pair(DecodedReference, SourceURI)), Resolver->Requests.end());
        EXPECT_NE(std::find(Resolver->Requests.begin(), Resolver->Requests.end(), std::make_pair(DecodedImage, SourceURI)), Resolver->Requests.end());
        Pool->StopThreads();
    }
}

TEST(RadientGLTFLoaderTest, LoadTexturesCreatesTextureAssetFromExternalImageURI)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory     TempDir{"RadientGLTFLoaderTest"};
    const std::string GLTFPath = WriteGLTFExternalTextureFile(TempDir);

    RadientImport::TextureAssetList Textures = LoadTextures(*pAssetManager, GLTFPath);

    ASSERT_EQ(Textures.size(), 1u);
    ASSERT_NE(Textures[0], nullptr);
    ASSERT_NE(Textures[0]->GetReference().URI, nullptr);

    const std::string TextureURI = Textures[0]->GetReference().URI;
    EXPECT_NE(TextureURI.find("external.png"), std::string::npos);
    EXPECT_EQ(TextureURI.find("#texture:"), std::string::npos);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[0]), RADIENT_STATUS_PENDING);

    ProcessQueuedTasks(*pThreadPool);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientTextureAssetManager::GetGPUResourceStatus(Textures[0]), RADIENT_STATUS_NO_GPU_DATA);
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadTexturesUsesMaterialTextureColorSpace)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory     TempDir{"RadientGLTFLoaderTest"};
    const std::string GLTFPath = WriteGLTFTextureColorSpaceUsageFile(TempDir);

    RadientImport::TextureAssetList Textures = LoadTextures(*pAssetManager, GLTFPath);
    ASSERT_EQ(Textures.size(), 6u);
    ASSERT_NE(Textures[0], nullptr);
    ASSERT_NE(Textures[1], nullptr);
    ASSERT_NE(Textures[2], nullptr);
    ASSERT_NE(Textures[3], nullptr);
    ASSERT_NE(Textures[4], nullptr);
    ASSERT_NE(Textures[5], nullptr);

    ProcessQueuedTasks(*pThreadPool);

    const TexturePayloadImpl* pSRGBPayload   = RadientTextureAssetManager::GetTexturePayload(Textures[0]);
    const TexturePayloadImpl* pLinearPayload = RadientTextureAssetManager::GetTexturePayload(Textures[1]);
    const TexturePayloadImpl* pMixedPayload  = RadientTextureAssetManager::GetTexturePayload(Textures[2]);
    const TexturePayloadImpl* pSpecularGlossinessPayload =
        RadientTextureAssetManager::GetTexturePayload(Textures[3]);
    const TexturePayloadImpl* pSpecularPayload =
        RadientTextureAssetManager::GetTexturePayload(Textures[4]);
    const TexturePayloadImpl* pSpecularColorPayload =
        RadientTextureAssetManager::GetTexturePayload(Textures[5]);
    ASSERT_NE(pSRGBPayload, nullptr);
    ASSERT_NE(pLinearPayload, nullptr);
    ASSERT_NE(pMixedPayload, nullptr);
    ASSERT_NE(pSpecularGlossinessPayload, nullptr);
    ASSERT_NE(pSpecularPayload, nullptr);
    ASSERT_NE(pSpecularColorPayload, nullptr);

    // sRGB affects mip generation and therefore forms a distinct texture payload.
    EXPECT_NE(pSRGBPayload, pLinearPayload);
    // A texture used by both color spaces is deliberately loaded as linear.
    EXPECT_EQ(pMixedPayload, pLinearPayload);
    // Specular RGB is sRGB even though glossiness alpha is sampled linearly.
    EXPECT_EQ(pSpecularGlossinessPayload, pSRGBPayload);
    EXPECT_EQ(pSpecularPayload, pLinearPayload);
    EXPECT_EQ(pSpecularColorPayload, pSRGBPayload);
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadTexturesUsesAssetResolverForExternalImageURI)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    TempDirectory     TempDir{"RadientGLTFLoaderTest"};
    const std::string GLTFPath = WriteGLTFExternalTextureFile(TempDir);

    RefCntAutoPtr<TestRadientAssetResolver> pResolver{MakeNewRCObj<TestRadientAssetResolver>()()};
    pResolver->AddAsset("external.png",
                        "memory://resolved/external.png",
                        std::vector<Uint8>{TransparentPng.begin(), TransparentPng.end()});

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool, pResolver);
    ASSERT_NE(pAssetManager, nullptr);

    RadientImport::TextureAssetList Textures =
        RadientGLTFLoader::LoadTextures(*pAssetManager,
                                        GLTFPath,
                                        LoadMetadataOnlyDocument(GLTFPath));

    EXPECT_EQ(pResolver->GetStats().ResolveLocationCount, 0u);
    EXPECT_EQ(pResolver->GetStats().OpenCount, 0u);

    ASSERT_EQ(Textures.size(), 1u);
    ASSERT_NE(Textures[0], nullptr);
    ASSERT_NE(Textures[0]->GetReference().URI, nullptr);
    EXPECT_NE(std::string{Textures[0]->GetReference().URI}.find("external.png"), std::string::npos);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[0]), RADIENT_STATUS_PENDING);

    ProcessQueuedTasks(*pThreadPool);
    EXPECT_EQ(pResolver->GetStats().ResolveLocationCount, 1u);
    EXPECT_EQ(pResolver->GetStats().OpenCount, 1u);
    EXPECT_EQ(pResolver->GetStats().LastURI, "external.png");
    EXPECT_EQ(pResolver->GetStats().LastBaseURI, GLTFPath);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientTextureAssetManager::GetGPUResourceStatus(Textures[0]), RADIENT_STATUS_NO_GPU_DATA);
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadsDistinctTexturesFromOneDocumentConcurrently)
{
    std::promise<void>             BothEntered;
    std::future<void>              BothEnteredFuture = BothEntered.get_future();
    std::promise<void>             Release;
    const std::shared_future<void> ReleaseFuture = Release.get_future().share();
    std::atomic<Uint32>            OpenCount{0};
    std::atomic<bool>              TimedOut{false};
    std::array<std::thread::id, 2> OpenThreads;

    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{2});
    ASSERT_NE(pThreadPool, nullptr);
    RefCntAutoPtr<ConcurrentTextureAssetResolver> pResolver{MakeNewRCObj<ConcurrentTextureAssetResolver>()()};
    RefCntAutoPtr<RadientAssetManagerImpl>        pAssetManager = CreateLoaderAssetManager(pThreadPool, pResolver);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory     TempDir{"RadientGLTFLoaderTest"};
    const std::string GLTFPath = WriteGLTFFile(TempDir, "concurrent_textures.gltf", R"GLTF({
    "asset": {"version": "2.0"},
    "images": [{"uri": "transparent.png"}, {"uri": "white.png"}],
    "textures": [{"source": 0}, {"source": 1}]
})GLTF");

    // Neither source can finish opening until both distinct texture tasks enter.
    // A sequential implementation times out instead of accidentally passing.
    pResolver->OnOpen = [&](Uint32 Index) {
        OpenThreads[Index] = std::this_thread::get_id();
        if (OpenCount.fetch_add(1) == 1)
            BothEntered.set_value();
        if (ReleaseFuture.wait_for(std::chrono::seconds{10}) != std::future_status::ready)
            TimedOut.store(true);
    };

    RadientImport::TextureAssetList Textures     = LoadTextures(*pAssetManager, GLTFPath);
    const bool                      LoadsOverlap = BothEnteredFuture.wait_for(std::chrono::seconds{5}) == std::future_status::ready;
    if (LoadsOverlap)
    {
        for (const RefCntAutoPtr<IRadientTextureAsset>& pTexture : Textures)
        {
            EXPECT_NE(pTexture, nullptr);
            EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(pTexture), RADIENT_STATUS_PENDING);
        }
    }

    // Always release and drain before fatal assertions or destroying captured state.
    Release.set_value();
    WaitForAllTasksAndStop(*pThreadPool);
    pResolver->OnOpen = {};

    ASSERT_TRUE(LoadsOverlap);
    EXPECT_FALSE(TimedOut.load());
    EXPECT_EQ(OpenCount.load(), 2u);
    EXPECT_NE(OpenThreads[0], std::this_thread::get_id());
    EXPECT_NE(OpenThreads[1], std::this_thread::get_id());
    EXPECT_NE(OpenThreads[0], OpenThreads[1]);
    ASSERT_EQ(Textures.size(), 2u);
    for (const RefCntAutoPtr<IRadientTextureAsset>& pTexture : Textures)
    {
        ASSERT_NE(pTexture, nullptr);
        EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(pTexture), RADIENT_STATUS_OK);
        EXPECT_NE(RadientTextureAssetManager::GetTexturePayload(pTexture), nullptr);
    }
    EXPECT_NE(RadientTextureAssetManager::GetTexturePayload(Textures[0]),
              RadientTextureAssetManager::GetTexturePayload(Textures[1]));
}

TEST(RadientGLTFLoaderTest, LoadTexturesDoesNotResolveExternalImageURITwice)
{
    static constexpr char GLTFPath[] = "Models/Box/Box.gltf";
    const std::string     GLTFData   = R"GLTF({
    "asset": {"version": "2.0"},
    "images": [{"uri": "external.png"}],
    "textures": [{"source": 0}]
})GLTF";

    GLTF::DocumentLoadInfo DocumentLoadInfo;
    DocumentLoadInfo.FileName           = GLTFPath;
    DocumentLoadInfo.DecodeImages       = false;
    DocumentLoadInfo.FileExistsCallback = [](const char* FilePath) {
        return FilePath != nullptr && std::strcmp(FilePath, GLTFPath) == 0;
    };
    DocumentLoadInfo.ReadWholeFileCallback = [GLTFData = std::move(GLTFData)](const char* FilePath, std::vector<unsigned char>& Data, std::string&) {
        if (FilePath == nullptr || std::strcmp(FilePath, GLTFPath) != 0)
            return false;

        Data.assign(GLTFData.begin(), GLTFData.end());
        return true;
    };
    std::shared_ptr<GLTF::Document> pDocument = std::make_shared<GLTF::Document>(DocumentLoadInfo);

    GLTF::TextureSourceInfo Source;
    ASSERT_TRUE(pDocument->GetTextureSourceInfo(0, Source, false));
    EXPECT_EQ(Source.URI, "external.png");

    RefCntAutoPtr<TestRadientAssetResolver> pResolver{MakeNewRCObj<TestRadientAssetResolver>()()};
    pResolver->AddAsset(Source.URI,
                        "memory://resolved/external.png",
                        std::vector<Uint8>{TransparentPng.begin(), TransparentPng.end()});

    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool, pResolver);
    ASSERT_NE(pAssetManager, nullptr);

    RadientImport::TextureAssetList Textures =
        RadientGLTFLoader::LoadTextures(*pAssetManager,
                                        GLTFPath,
                                        pDocument);
    ASSERT_EQ(Textures.size(), 1u);
    ASSERT_NE(Textures[0], nullptr);

    ProcessQueuedTasks(*pThreadPool);

    EXPECT_EQ(pResolver->GetStats().LastURI, Source.URI);
    EXPECT_EQ(pResolver->GetStats().LastBaseURI, GLTFPath);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[0]), RADIENT_STATUS_OK);
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadTexturesContinuesAfterUnresolvedTextureSource)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory     TempDir{"RadientGLTFLoaderTest"};
    const std::string GLTFPath = WriteGLTFWithMissingAndValidTextureSourcesFile(TempDir);

    RadientImport::TextureAssetList Textures;
    {
        TestingEnvironment::ErrorScope ExpectedErrors{"Failed to resolve GLTF texture source 0"};
        Textures = LoadTextures(*pAssetManager, GLTFPath);
    }

    // The first GLTF texture refers to an invalid image source index, so no
    // texture worker is scheduled for that slot.
    ASSERT_EQ(Textures.size(), 2u);
    EXPECT_EQ(Textures[0], nullptr);

    // Later texture slots must preserve their original GLTF indices and still
    // load normally.
    ASSERT_NE(Textures[1], nullptr);
    ASSERT_NE(Textures[1]->GetReference().URI, nullptr);

    const std::string TextureURI = Textures[1]->GetReference().URI;
    EXPECT_NE(TextureURI.find("external.png"), std::string::npos);
    EXPECT_EQ(TextureURI.find("#texture:"), std::string::npos);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[1]), RADIENT_STATUS_PENDING);

    ProcessQueuedTasks(*pThreadPool);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[1]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientTextureAssetManager::GetGPUResourceStatus(Textures[1]), RADIENT_STATUS_NO_GPU_DATA);
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadTexturesCreatesTextureAssetFromDataURIImage)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory     TempDir{"RadientGLTFLoaderTest"};
    const std::string GLTFPath = WriteGLTFDataURITextureFile(TempDir);

    RadientImport::TextureAssetList Textures = LoadTextures(*pAssetManager, GLTFPath);

    ASSERT_EQ(Textures.size(), 1u);
    ASSERT_NE(Textures[0], nullptr);
    ASSERT_NE(Textures[0]->GetReference().URI, nullptr);
    EXPECT_STREQ(Textures[0]->GetReference().URI, (GLTFPath + "#texture:0").c_str());
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[0]), RADIENT_STATUS_PENDING);

    ProcessQueuedTasks(*pThreadPool);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientTextureAssetManager::GetGPUResourceStatus(Textures[0]), RADIENT_STATUS_NO_GPU_DATA);
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadTexturesCreatesTextureAssetFromBufferViewImage)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory     TempDir{"RadientGLTFLoaderTest"};
    const std::string GLTFPath = WriteGLTFBufferViewTextureFile(TempDir);

    RadientImport::TextureAssetList Textures = LoadTextures(*pAssetManager, GLTFPath);

    ASSERT_EQ(Textures.size(), 1u);
    ASSERT_NE(Textures[0], nullptr);
    ASSERT_NE(Textures[0]->GetReference().URI, nullptr);
    EXPECT_STREQ(Textures[0]->GetReference().URI, (GLTFPath + "#texture:0").c_str());
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[0]), RADIENT_STATUS_PENDING);

    ProcessQueuedTasks(*pThreadPool);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientTextureAssetManager::GetGPUResourceStatus(Textures[0]), RADIENT_STATUS_NO_GPU_DATA);
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, IdenticalDataURIAndBufferViewTexturesSharePayload)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{2});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory     TempDir{"RadientGLTFLoaderTest"};
    const std::string GLTFPath = WriteGLTFDataURIAndBufferViewTexturesFile(TempDir);

    RadientImport::TextureAssetList Textures = LoadTextures(*pAssetManager, GLTFPath);

    ASSERT_EQ(Textures.size(), 2u);
    ASSERT_NE(Textures[0], nullptr);
    ASSERT_NE(Textures[1], nullptr);
    ASSERT_NE(Textures[0]->GetReference().URI, nullptr);
    ASSERT_NE(Textures[1]->GetReference().URI, nullptr);
    EXPECT_STREQ(Textures[0]->GetReference().URI, (GLTFPath + "#texture:0").c_str());
    EXPECT_STREQ(Textures[1]->GetReference().URI, (GLTFPath + "#texture:1").c_str());

    WaitForAllTasksAndStop(*pThreadPool);

    const TexturePayloadImpl* pBufferViewPayload = RadientTextureAssetManager::GetTexturePayload(Textures[0]);
    ASSERT_NE(pBufferViewPayload, nullptr);
    EXPECT_EQ(RadientTextureAssetManager::GetTexturePayload(Textures[1]), pBufferViewPayload);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientTextureAssetManager::GetGPUResourceStatus(Textures[0]), RADIENT_STATUS_NO_GPU_DATA);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[1]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientTextureAssetManager::GetGPUResourceStatus(Textures[1]), RADIENT_STATUS_NO_GPU_DATA);
}

TEST(RadientGLTFLoaderTest, IdenticalTexturesFromDifferentGLTFsSharePayload)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{2});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory     TempDir{"RadientGLTFLoaderTest"};
    const std::string BufferViewGLTFPath = WriteGLTFBufferViewTextureFile(TempDir);
    const std::string DataURIGLTFPath    = WriteGLTFDataURITextureFile(TempDir);

    RadientImport::TextureAssetList BufferViewTextures = LoadTextures(*pAssetManager, BufferViewGLTFPath);
    RadientImport::TextureAssetList DataURITextures    = LoadTextures(*pAssetManager, DataURIGLTFPath);

    ASSERT_EQ(BufferViewTextures.size(), 1u);
    ASSERT_EQ(DataURITextures.size(), 1u);
    ASSERT_NE(BufferViewTextures[0], nullptr);
    ASSERT_NE(DataURITextures[0], nullptr);
    ASSERT_NE(BufferViewTextures[0]->GetReference().URI, nullptr);
    ASSERT_NE(DataURITextures[0]->GetReference().URI, nullptr);
    EXPECT_STREQ(BufferViewTextures[0]->GetReference().URI, (BufferViewGLTFPath + "#texture:0").c_str());
    EXPECT_STREQ(DataURITextures[0]->GetReference().URI, (DataURIGLTFPath + "#texture:0").c_str());

    WaitForAllTasksAndStop(*pThreadPool);

    const TexturePayloadImpl* pBufferViewPayload = RadientTextureAssetManager::GetTexturePayload(BufferViewTextures[0]);
    ASSERT_NE(pBufferViewPayload, nullptr);
    EXPECT_EQ(RadientTextureAssetManager::GetTexturePayload(DataURITextures[0]), pBufferViewPayload);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(BufferViewTextures[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientTextureAssetManager::GetGPUResourceStatus(BufferViewTextures[0]), RADIENT_STATUS_NO_GPU_DATA);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(DataURITextures[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientTextureAssetManager::GetGPUResourceStatus(DataURITextures[0]), RADIENT_STATUS_NO_GPU_DATA);
}

TEST(RadientGLTFLoaderTest, LoadMaterialsCreatesMaterialAssetWithoutTextures)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(nullptr);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFMaterialWithoutTexturesFile(TempDir);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    RadientImport::MaterialAssetList Materials = LoadMaterials(*pAssetManager, pDocument, {});

    ASSERT_EQ(Materials.size(), 1u);
    ASSERT_NE(Materials[0], nullptr);
    EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(Materials[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(Materials[0]), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial = Materials[0];
    ASSERT_NE(pMaterial, nullptr);
    const RadientFloat4 BaseColor =
        GetMaterialParameter<RadientFloat4>(*pMaterial, RadientStandardMaterialBaseColorFactorName);
    EXPECT_FLOAT_EQ(BaseColor.x, 0.25f);
    EXPECT_FLOAT_EQ(BaseColor.y, 0.5f);
    EXPECT_FLOAT_EQ(BaseColor.z, 0.75f);
    EXPECT_FLOAT_EQ(BaseColor.w, 1.0f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, RadientStandardMaterialMetallicFactorName), 0.125f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, RadientStandardMaterialRoughnessFactorName), 0.875f);

    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurfaceMaterial{
        pMaterial, IID_RadientSurfaceMaterialAsset};
    ASSERT_NE(pSurfaceMaterial, nullptr);
    EXPECT_TRUE(pSurfaceMaterial->IsDoubleSided());
}

TEST(RadientGLTFLoaderTest, LoadMaterialsPreservesSpecularGlossinessFactors)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(nullptr);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFSpecularGlossinessMaterialFile(TempDir);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    RadientImport::MaterialAssetList Materials = LoadMaterials(*pAssetManager, pDocument, {});

    ASSERT_EQ(Materials.size(), 1u);
    ASSERT_NE(Materials[0], nullptr);
    EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(Materials[0]), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial = Materials[0];
    ASSERT_NE(pMaterial, nullptr);
    IRadientMaterialDefinitionAsset* const pDefinition = pMaterial->GetDefinition();
    ASSERT_NE(pDefinition, nullptr);
    ASSERT_EQ(pDefinition->GetDesc().Type, RADIENT_MATERIAL_DEFINITION_TYPE_SURFACE);
    const auto& SurfaceDesc =
        static_cast<const RadientSurfaceMaterialDefinitionDesc&>(pDefinition->GetDesc());
    EXPECT_EQ(SurfaceDesc.ShadingModel, RADIENT_SURFACE_SHADING_MODEL_SPECULAR_GLOSSINESS);
    EXPECT_EQ(SurfaceDesc.Features, RADIENT_SURFACE_MATERIAL_FEATURE_FLAG_NONE);

    const RadientFloat4 DiffuseFactor =
        GetMaterialParameter<RadientFloat4>(*pMaterial, RadientStandardMaterialDiffuseFactorName);
    EXPECT_FLOAT_EQ(DiffuseFactor.x, 0.15f);
    EXPECT_FLOAT_EQ(DiffuseFactor.y, 0.25f);
    EXPECT_FLOAT_EQ(DiffuseFactor.z, 0.35f);
    EXPECT_FLOAT_EQ(DiffuseFactor.w, 0.45f);

    const RadientFloat3 SpecularFactor =
        GetMaterialParameter<RadientFloat3>(*pMaterial, RadientStandardMaterialSpecularFactorName);
    EXPECT_FLOAT_EQ(SpecularFactor.x, 0.55f);
    EXPECT_FLOAT_EQ(SpecularFactor.y, 0.65f);
    EXPECT_FLOAT_EQ(SpecularFactor.z, 0.75f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(
                        *pMaterial, RadientStandardMaterialGlossinessFactorName),
                    0.85f);

    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurfaceMaterial{
        pMaterial, IID_RadientSurfaceMaterialAsset};
    ASSERT_NE(pSurfaceMaterial, nullptr);
    EXPECT_TRUE(pSurfaceMaterial->IsDoubleSided());
}

TEST(RadientGLTFLoaderTest, LoadMaterialsPreservesTextureTransformComponents)
{
    struct TextureCase
    {
        const char*                                         MaterialPrefix;
        const char*                                         MaterialSuffix;
        const RadientStandardMaterialTextureParameterNames* pNames;
    };
    const TextureCase Textures[] = {
        {R"({"pbrMetallicRoughness":{"baseColorTexture":)", "}}", &RadientStandardMaterialBaseColorTextureParameterNames},
        {R"({"pbrMetallicRoughness":{"metallicRoughnessTexture":)", "}}", &RadientStandardMaterialMetallicRoughnessTextureParameterNames},
        {R"({"normalTexture":)", "}", &RadientStandardMaterialNormalTextureParameterNames},
        {R"({"occlusionTexture":)", "}", &RadientStandardMaterialOcclusionTextureParameterNames},
        {R"({"emissiveTexture":)", "}", &RadientStandardMaterialEmissiveTextureParameterNames},
        {R"({"extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":1,"clearcoatTexture":)", "}}}", &RadientStandardMaterialClearCoatTextureParameterNames},
        {R"({"extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":1,"clearcoatRoughnessTexture":)", "}}}", &RadientStandardMaterialClearCoatRoughnessTextureParameterNames},
        {R"({"extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":1,"clearcoatNormalTexture":)", "}}}", &RadientStandardMaterialClearCoatNormalTextureParameterNames},
        {R"({"extensions":{"KHR_materials_sheen":{"sheenColorTexture":)", "}}}", &RadientStandardMaterialSheenColorTextureParameterNames},
        {R"({"extensions":{"KHR_materials_sheen":{"sheenRoughnessTexture":)", "}}}", &RadientStandardMaterialSheenRoughnessTextureParameterNames},
        {R"({"extensions":{"KHR_materials_specular":{"specularTexture":)", "}}}", &RadientStandardMaterialSpecularTextureParameterNames},
        {R"({"extensions":{"KHR_materials_specular":{"specularColorTexture":)", "}}}", &RadientStandardMaterialSpecularColorTextureParameterNames},
        {R"({"extensions":{"KHR_materials_anisotropy":{"anisotropyTexture":)", "}}}", &RadientStandardMaterialAnisotropyTextureParameterNames},
        {R"({"extensions":{"KHR_materials_iridescence":{"iridescenceTexture":)", "}}}", &RadientStandardMaterialIridescenceTextureParameterNames},
        {R"({"extensions":{"KHR_materials_iridescence":{"iridescenceThicknessTexture":)", "}}}", &RadientStandardMaterialIridescenceThicknessTextureParameterNames},
        {R"({"extensions":{"KHR_materials_transmission":{"transmissionTexture":)", "}}}", &RadientStandardMaterialTransmissionTextureParameterNames},
        {R"({"extensions":{"KHR_materials_volume":{"thicknessTexture":)", "}}}", &RadientStandardMaterialThicknessTextureParameterNames},
        {R"({"extensions":{"KHR_materials_pbrSpecularGlossiness":{"diffuseTexture":)", "}}}", &RadientStandardMaterialDiffuseTextureParameterNames},
        {R"({"extensions":{"KHR_materials_pbrSpecularGlossiness":{"specularGlossinessTexture":)", "}}}", &RadientStandardMaterialSpecularGlossinessTextureParameterNames},
    };
    struct TransformCase
    {
        const char*   Extension;
        RadientFloat2 Scale;
        Float32       Rotation;
    };
    const TransformCase Transforms[] = {
        {"", {1.f, 1.f}, 0.f},
        {R"(,"extensions":{"KHR_texture_transform":{}})", {1.f, 1.f}, 0.f},
        {R"(,"extensions":{"KHR_texture_transform":{"scale":[-2,0]}})", {-2.f, 0.f}, 0.f},
        {R"(,"extensions":{"KHR_texture_transform":{"rotation":7.5}})", {1.f, 1.f}, 7.5f},
        {R"(,"extensions":{"KHR_texture_transform":{"scale":[0,-3],"rotation":-8}})", {0.f, -3.f}, -8.f},
    };
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(nullptr);
    ASSERT_NE(pAssetManager, nullptr);
    TempDirectory TempDir{"RadientGLTFLoaderTest"};
    for (const TextureCase& Texture : Textures)
    {
        SCOPED_TRACE(Texture.pNames->Texture);
        for (const TransformCase& Transform : Transforms)
        {
            SCOPED_TRACE(Transform.Extension);
            std::ostringstream JSON;
            JSON << R"GLTF({"asset":{"version":"2.0"},
                "textures":[{"source":0}],
                "images":[{"uri":"data:image/png;base64,)GLTF"
                 << TransparentPngBase64 << R"GLTF("}],"materials":[)GLTF"
                 << Texture.MaterialPrefix << R"({"index":0)" << Transform.Extension << "}"
                 << Texture.MaterialSuffix << "]}";
            const std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(
                WriteGLTFFile(TempDir, "texture-transform.gltf", JSON.str().c_str()));
            ASSERT_NE(pDocument, nullptr);
            const RadientImport::MaterialAssetList Materials = LoadMaterials(*pAssetManager, pDocument, {});
            ASSERT_EQ(Materials.size(), 1u);
            ASSERT_NE(Materials[0], nullptr);
            // Signed/zero scales and unwrapped angles cannot be recovered reliably
            // from the combined matrix. Preserve the original authored components.
            const RadientFloat2 Scale = GetMaterialParameter<RadientFloat2>(*Materials[0], Texture.pNames->UVScale);
            EXPECT_FLOAT_EQ(Scale.x, Transform.Scale.x);
            EXPECT_FLOAT_EQ(Scale.y, Transform.Scale.y);
            EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*Materials[0], Texture.pNames->UVRotation), Transform.Rotation);
        }
    }
}

TEST(RadientGLTFLoaderTest, LoadSceneAssignsDefaultMaterialToUnassignedPrimitive)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFMeshFile(TempDir, false);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    RadientImport::MaterialAssetList Materials = LoadMaterials(*pAssetManager, pDocument, {});
    EXPECT_TRUE(Materials.empty());

    RefCntAutoPtr<IRadientMaterialAsset> pDefaultMaterial;
    ASSERT_EQ(CreateStandardMaterialAsset(*pAssetManager, {}, pDefaultMaterial.GetAddressOfEmpty()),
              RADIENT_STATUS_OK);
    ASSERT_NE(pDefaultMaterial, nullptr);

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(LoadScene(*pAssetManager,
                        GLTFPath,
                        pDocument,
                        Materials,
                        Scene,
                        pDefaultMaterial),
              RADIENT_STATUS_OK);
    ASSERT_EQ(Scene.Materials.size(), 1u);
    EXPECT_EQ(Scene.Materials[0], pDefaultMaterial);
    ASSERT_EQ(Scene.Meshes.size(), 1u);
    ASSERT_NE(Scene.Meshes[0], nullptr);

    ProcessQueuedTasks(*pThreadPool);

    const RadientDrawableMeshResolveResult DrawableMesh =
        RadientMeshAssetManager::GetDrawableMesh(Scene.Meshes[0], false);
    ASSERT_EQ(DrawableMesh.Status, RADIENT_STATUS_OK);
    ASSERT_NE(DrawableMesh.pMesh, nullptr);
    ASSERT_EQ(DrawableMesh.pMesh->Primitives.size(), 1u);
    EXPECT_EQ(DrawableMesh.pMesh->Primitives[0].pMaterialAsset, pDefaultMaterial.RawPtr());

    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadMaterialsTracksTextureDependencies)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFMaterialWithTextureDependencyFile(TempDir);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    RadientImport::TextureAssetList Textures =
        RadientGLTFLoader::LoadTextures(*pAssetManager, GLTFPath, pDocument);
    RadientImport::MaterialAssetList Materials = LoadMaterials(*pAssetManager, pDocument, Textures);

    ASSERT_EQ(Textures.size(), 1u);
    ASSERT_NE(Textures[0], nullptr);
    ASSERT_EQ(Materials.size(), 1u);
    ASSERT_NE(Materials[0], nullptr);

    // The material keeps the texture asset dependency and remains pending
    // while the texture source load task is still queued.
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[0]), RADIENT_STATUS_PENDING);
    EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(Materials[0]), RADIENT_STATUS_PENDING);
    EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(Materials[0]), RADIENT_STATUS_PENDING);

    ProcessQueuedTasks(*pThreadPool);

    // With no render device, CPU/source loading succeeds but no GPU texture
    // storage is created. The material source status follows the texture source,
    // while GPU status reports the null-device condition.
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientTextureAssetManager::GetGPUResourceStatus(Textures[0]), RADIENT_STATUS_NO_GPU_DATA);
    EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(Materials[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(Materials[0]), RADIENT_STATUS_NO_GPU_DATA);
    const RadientMaterialAssetView MaterialView =
        RadientMaterialAssetManager::GetMaterialView(Materials[0]);
    EXPECT_TRUE(MaterialView);
    EXPECT_NE(MaterialView.pMaterial, nullptr);
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneExtractsSceneGraphComponents)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFSceneGraphFile(TempDir);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);

    EXPECT_TRUE(Scene.Meshes.empty());
    EXPECT_EQ(Scene.DefaultSceneId, 1u);

    ASSERT_EQ(Scene.Scenes.size(), 2u);
    EXPECT_EQ(Scene.Scenes[0].Name, "UnusedScene");
    ASSERT_EQ(Scene.Scenes[0].RootNodes.size(), 1u);
    EXPECT_EQ(Scene.Scenes[1].Name, "DefaultScene");
    ASSERT_EQ(Scene.Scenes[1].RootNodes.size(), 1u);

    ASSERT_EQ(Scene.Nodes.size(), 3u);
    const Uint32 UnusedNodeIndex = Scene.Scenes[0].RootNodes[0];
    ASSERT_LT(UnusedNodeIndex, Scene.Nodes.size());
    EXPECT_EQ(Scene.Nodes[UnusedNodeIndex].Name, "UnusedNode");
    ExpectFloat3Near(Scene.Nodes[UnusedNodeIndex].Transform.Scale, {2.f, 2.f, 2.f});

    const Uint32 RootNodeIndex = Scene.Scenes[1].RootNodes[0];
    ASSERT_LT(RootNodeIndex, Scene.Nodes.size());
    EXPECT_EQ(Scene.Nodes[RootNodeIndex].Name, "RootNode");
    ASSERT_EQ(Scene.Nodes[RootNodeIndex].Children.size(), 1u);
    ExpectFloat3Near(Scene.Nodes[RootNodeIndex].Transform.Position, {1.f, 2.f, 3.f});

    const Uint32 CameraLightNodeIndex = Scene.Nodes[RootNodeIndex].Children[0];
    ASSERT_LT(CameraLightNodeIndex, Scene.Nodes.size());
    EXPECT_EQ(Scene.Nodes[CameraLightNodeIndex].Name, "CameraLightNode");
    ASSERT_TRUE(Scene.Nodes[CameraLightNodeIndex].Camera.has_value());
    EXPECT_EQ(Scene.Nodes[CameraLightNodeIndex].Camera->Projection, RADIENT_CAMERA_PROJECTION_ORTHOGRAPHIC);
    EXPECT_NEAR(Scene.Nodes[CameraLightNodeIndex].Camera->HorizontalAperture, 8.f, EPSILON);
    EXPECT_NEAR(Scene.Nodes[CameraLightNodeIndex].Camera->VerticalAperture, 6.f, EPSILON);
    ExpectFloat2Near(Scene.Nodes[CameraLightNodeIndex].Camera->ClippingRange, {0.5f, 100.f});

    ASSERT_TRUE(Scene.Nodes[CameraLightNodeIndex].Light.has_value());
    EXPECT_EQ(Scene.Nodes[CameraLightNodeIndex].Light->Type, RADIENT_LIGHT_TYPE_POINT);
    ExpectFloat3Near(Scene.Nodes[CameraLightNodeIndex].Light->Color, {0.25f, 0.5f, 1.f});
    EXPECT_NEAR(Scene.Nodes[CameraLightNodeIndex].Light->Intensity, 3.f, EPSILON);
    EXPECT_NEAR(Scene.Nodes[CameraLightNodeIndex].Light->Range, 10.f, EPSILON);

    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneRejectsInvalidSceneRoots)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory TempDir{"RadientGLTFLoaderTest"};
    for (int RootIndex : {-1, 1, 99})
    {
        SCOPED_TRACE(RootIndex);
        // Parsing accepts these root references. Check a non-default scene too,
        // since the importer loads every declared scene, not only the default.
        for (int SceneIndex : {0, 1})
        {
            SCOPED_TRACE(SceneIndex);
            std::ostringstream GLTF;
            GLTF << R"GLTF({
                "asset": {"version": "2.0"},
                "scene": 0,
                "nodes": [{}],
                "scenes": [)GLTF";
            if (SceneIndex == 1)
                GLTF << R"GLTF({"nodes": [0]},)GLTF";
            GLTF << R"GLTF({"nodes": [)GLTF" << RootIndex << "]}]}";
            const std::string                     GLTFPath  = WriteGLTFFile(TempDir, "invalid_scene_root.gltf", GLTF.str().c_str());
            const std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);
            ASSERT_NE(pDocument, nullptr);

            RadientImport::ImportedDocument Scene;
            EXPECT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_INVALID_DATA);
            EXPECT_TRUE(Scene.Nodes.empty());
            EXPECT_TRUE(Scene.Meshes.empty());
        }
    }
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneDoesNotScheduleUnreachableGeometry)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                         TempDir{"RadientGLTFLoaderTest"};
    const std::string                     GLTFPath  = WriteGLTFMeshFile(TempDir, false, true, R"GLTF(
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "Root"}, {"name": "Orphan", "mesh": 0}])GLTF");
    const std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    // The orphan references valid geometry. A zero-worker pool exposes any
    // unnecessary vertex/index tasks even though no mesh is published.
    ProcessQueuedTasks(*pThreadPool);
    ASSERT_EQ(pThreadPool->GetQueueSize(), 0u);
    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);
    EXPECT_EQ(pThreadPool->GetQueueSize(), 0u);
    EXPECT_TRUE(Scene.Meshes.empty());
    ASSERT_EQ(Scene.Nodes.size(), 1u);
    EXPECT_EQ(Scene.Nodes[0].Name, "Root");
    ASSERT_EQ(Scene.Scenes.size(), 1u);
    ASSERT_EQ(Scene.Scenes[0].RootNodes.size(), 1u);
    EXPECT_EQ(Scene.Scenes[0].RootNodes[0], 0u);

    ProcessQueuedTasks(*pThreadPool);
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneSharesRootGeometryAcrossScenes)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                         TempDir{"RadientGLTFLoaderTest"};
    const std::string                     GLTFPath  = WriteGLTFMeshFile(TempDir, false, true, R"GLTF(
        "scene": 1,
        "scenes": [{"name": "First", "nodes": [0]}, {"name": "Second", "nodes": [0]}],
        "nodes": [{"name": "SharedTriangle", "mesh": 0}])GLTF");
    const std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    // Both scenes must use the same imported node and mesh.
    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);
    EXPECT_EQ(Scene.DefaultSceneId, 1u);
    ASSERT_EQ(Scene.Scenes.size(), 2u);
    EXPECT_EQ(Scene.Scenes[0].Name, "First");
    EXPECT_EQ(Scene.Scenes[1].Name, "Second");
    ASSERT_EQ(Scene.Scenes[0].RootNodes.size(), 1u);
    ASSERT_EQ(Scene.Scenes[1].RootNodes.size(), 1u);
    EXPECT_EQ(Scene.Scenes[0].RootNodes[0], 0u);
    EXPECT_EQ(Scene.Scenes[1].RootNodes[0], 0u);
    ASSERT_EQ(Scene.Nodes.size(), 1u);
    ASSERT_EQ(Scene.Meshes.size(), 1u);
    ASSERT_NE(Scene.Meshes[0], nullptr);
    EXPECT_EQ(Scene.Nodes[0].pMesh, Scene.Meshes[0]);

    ProcessQueuedTasks(*pThreadPool);
    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneLoadsNodesWhenScenesAreAbsent)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                         TempDir{"RadientGLTFLoaderTest"};
    const std::string                     GLTFPath  = WriteGLTFMeshFile(TempDir, false, true, R"GLTF(
        "nodes": [{"name": "Triangle", "mesh": 0}])GLTF");
    const std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    // Preserve the existing synthesized scene containing all nodes.
    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);
    ASSERT_EQ(Scene.Scenes.size(), 1u);
    EXPECT_EQ(Scene.DefaultSceneId, 0u);
    ASSERT_EQ(Scene.Scenes[0].RootNodes.size(), 1u);
    EXPECT_EQ(Scene.Scenes[0].RootNodes[0], 0u);
    ASSERT_EQ(Scene.Nodes.size(), 1u);
    EXPECT_EQ(Scene.Nodes[0].Name, "Triangle");
    ASSERT_EQ(Scene.Meshes.size(), 1u);
    ASSERT_NE(Scene.Meshes[0], nullptr);
    EXPECT_EQ(Scene.Nodes[0].pMesh, Scene.Meshes[0]);

    ProcessQueuedTasks(*pThreadPool);
    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneCreatesMeshAsset)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFMeshFile(TempDir, false);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Meshes.size(), 1u);
    ASSERT_NE(Scene.Meshes[0], nullptr);
    EXPECT_EQ(Scene.DefaultSceneId, 0u);
    ASSERT_EQ(Scene.Scenes.size(), 1u);
    EXPECT_EQ(Scene.Scenes[0].Name, "MainScene");
    ASSERT_EQ(Scene.Scenes[0].RootNodes.size(), 1u);
    EXPECT_EQ(Scene.Scenes[0].RootNodes[0], 0u);

    ASSERT_EQ(Scene.Nodes.size(), 1u);
    EXPECT_EQ(Scene.Nodes[0].Name, "TriangleNode");
    EXPECT_EQ(Scene.Nodes[0].pMesh, Scene.Meshes[0]);
    EXPECT_FALSE(Scene.Nodes[0].Camera.has_value());
    EXPECT_FALSE(Scene.Nodes[0].Light.has_value());
    EXPECT_TRUE(Scene.Nodes[0].Children.empty());
    ExpectFloat3Near(Scene.Nodes[0].Transform.Position, {1.f, 2.f, 3.f});
    ExpectFloat3Near(Scene.Nodes[0].Transform.Scale, {2.f, 3.f, 4.f});

    ProcessQueuedTasks(*pThreadPool);

    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMeshAssetManager::GetGPUResourceStatus(Scene.Meshes[0]), RADIENT_STATUS_NO_GPU_DATA);
    EXPECT_NE(RadientMeshAssetManager::GetMeshVertexData(Scene.Meshes[0]), nullptr);
    EXPECT_NE(RadientMeshAssetManager::GetMeshIndexData(Scene.Meshes[0]), nullptr);

    const RadientDrawableMeshResolveResult DrawableMesh =
        RadientMeshAssetManager::GetDrawableMesh(Scene.Meshes[0], false);
    EXPECT_EQ(DrawableMesh.Status, RADIENT_STATUS_OK);
    EXPECT_NE(DrawableMesh.pMesh, nullptr);

    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadScenePreservesNonIndexedPrimitives)
{
    const RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    const RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFMeshFile(TempDir, false, false);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    // Stale but well-formed extrema must not shrink the full non-indexed draw.
    tinygltf::Model& Model          = const_cast<tinygltf::Model&>(pDocument->GetModel());
    Model.accessors[0].maxValues[0] = 0.5;

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);
    ASSERT_EQ(Scene.Meshes.size(), 1u);
    ASSERT_NE(Scene.Meshes[0], nullptr);

    // Vertex blobs retain the document while processing is pending. A primitive
    // without an index accessor must not acquire a generated index-data asset.
    pDocument.reset();
    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_PENDING);
    ProcessQueuedTasks(*pThreadPool);
    ASSERT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);
    EXPECT_NE(RadientMeshAssetManager::GetMeshVertexData(Scene.Meshes[0]), nullptr);
    EXPECT_EQ(RadientMeshAssetManager::GetMeshIndexData(Scene.Meshes[0]), nullptr);
    EXPECT_EQ(RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[0], 0), nullptr);

    const RadientMeshAssetDesc& Desc = Scene.Meshes[0]->GetDesc();
    ASSERT_EQ(Desc.GeometryCount, 1u);
    EXPECT_EQ(Desc.pGeometries[0].VertexCount, 3u);
    EXPECT_EQ(Desc.pGeometries[0].IndexType, RADIENT_INDEX_TYPE_NONE);
    EXPECT_EQ(Desc.pGeometries[0].IndexCount, 0u);
    ASSERT_EQ(Desc.PrimitiveCount, 1u);
    const RadientBounds Expected{{0, 0, 0}, {1, 1, 0}};
    EXPECT_EQ(Desc.LocalBounds, Expected);
    EXPECT_EQ(Desc.pPrimitives[0].LocalBounds, Expected);
    EXPECT_EQ(Desc.pPrimitives[0].FirstElement, 0u);
    EXPECT_EQ(Desc.pPrimitives[0].ElementCount, 3u);

    const RadientDrawableMeshResolveResult DrawableMesh =
        RadientMeshAssetManager::GetDrawableMesh(Scene.Meshes[0], false);
    ASSERT_EQ(DrawableMesh.Status, RADIENT_STATUS_OK);
    ASSERT_NE(DrawableMesh.pMesh, nullptr);
    ASSERT_EQ(DrawableMesh.pMesh->Primitives.size(), 1u);
    EXPECT_FALSE(DrawableMesh.pMesh->Primitives[0].IsIndexed);
    EXPECT_EQ(DrawableMesh.pMesh->Primitives[0].FirstElement, 0u);
    EXPECT_EQ(DrawableMesh.pMesh->Primitives[0].ElementCount, 3u);
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, IndexedStripsAndFansUseModeSpecificIndexData)
{
    const RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    const RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                       TempDir{"RadientGLTFLoaderTest"};
    const std::string                   GLTFPath  = WriteGLTFTopologyMeshesFile(TempDir, {{5, 0, true}, {6, 0, true}, {5, 0, true}, {6, 0, true}});
    std::shared_ptr<GLTF::Document>     pDocument = LoadMetadataOnlyDocument(GLTFPath);
    const std::weak_ptr<GLTF::Document> WeakDocument{pDocument};
    RadientImport::ImportedDocument     Scene;
    ASSERT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);
    ASSERT_EQ(Scene.Meshes.size(), 4u);

    // The same source accessor expands differently for each mode. Queued loads
    // must retain their converted bytes after all importer-local owners leave.
    pDocument.reset();
    EXPECT_FALSE(WeakDocument.expired());
    EXPECT_GT(pThreadPool->GetQueueSize(), 0u);
    ProcessQueuedTasks(*pThreadPool);
    EXPECT_TRUE(WeakDocument.expired());

    std::array<RefCntAutoPtr<IRadientMeshAsset>, 2> ExpectedMeshes;
    ASSERT_EQ(CreateExpectedTopologyMesh(*pAssetManager, {4, 1, 3, 3, 1, 0, 3, 0, 2}, &ExpectedMeshes[0]), RADIENT_STATUS_PENDING);
    ASSERT_EQ(CreateExpectedTopologyMesh(*pAssetManager, {4, 1, 3, 4, 3, 0, 4, 0, 2}, &ExpectedMeshes[1]), RADIENT_STATUS_PENDING);
    ProcessQueuedTasks(*pThreadPool);

    for (Uint32 MeshIndex = 0; MeshIndex < Scene.Meshes.size(); ++MeshIndex)
    {
        SCOPED_TRACE(MeshIndex);
        ASSERT_NE(Scene.Meshes[MeshIndex], nullptr);
        ASSERT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[MeshIndex]), RADIENT_STATUS_OK);
        ExpectTopologyMeshDesc(Scene.Meshes[MeshIndex], 5, 9);
        const MeshIndexDataPayloadImpl* pIndexPayload = RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[MeshIndex], 0);
        ASSERT_NE(pIndexPayload, nullptr);
        ASSERT_EQ(RadientMeshAssetManager::GetLoadStatus(ExpectedMeshes[MeshIndex % 2]), RADIENT_STATUS_OK);
        EXPECT_EQ(pIndexPayload, RadientMeshAssetManager::GetMeshIndexDataPayload(ExpectedMeshes[MeshIndex % 2], 0));
        EXPECT_EQ(RadientMeshAssetManager::GetMeshVertexDataPayload(Scene.Meshes[MeshIndex], 0),
                  RadientMeshAssetManager::GetMeshVertexDataPayload(Scene.Meshes[0], 0));
    }
    EXPECT_NE(RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[0], 0),
              RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[1], 0));
    EXPECT_EQ(RadientMeshAssetManager::GetMeshIndexData(Scene.Meshes[0]),
              RadientMeshAssetManager::GetMeshIndexData(Scene.Meshes[2]));
    EXPECT_EQ(RadientMeshAssetManager::GetMeshIndexData(Scene.Meshes[1]),
              RadientMeshAssetManager::GetMeshIndexData(Scene.Meshes[3]));
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, NonIndexedStripsAndFansShareGeneratedIndicesByModeAndVertexCount)
{
    const RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    const RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFTopologyMeshesFile(TempDir, {{5, 0, false}, {6, 0, false}, {5, 1, false}, {6, 1, false}, {5, 2, false}, {6, 2, false}});
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);
    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);
    ASSERT_EQ(Scene.Meshes.size(), 6u);
    pDocument.reset();
    EXPECT_GT(pThreadPool->GetQueueSize(), 0u);
    ProcessQueuedTasks(*pThreadPool);

    std::array<RefCntAutoPtr<IRadientMeshAsset>, 4> ExpectedMeshes;
    ASSERT_EQ(CreateExpectedTopologyMesh(*pAssetManager, {0, 1, 2, 2, 1, 3, 2, 3, 4}, &ExpectedMeshes[0]), RADIENT_STATUS_PENDING);
    ASSERT_EQ(CreateExpectedTopologyMesh(*pAssetManager, {0, 1, 2, 0, 2, 3, 0, 3, 4}, &ExpectedMeshes[1]), RADIENT_STATUS_PENDING);
    ASSERT_EQ(CreateExpectedTopologyMesh(*pAssetManager, {0, 1, 2, 2, 1, 3}, &ExpectedMeshes[2]), RADIENT_STATUS_PENDING);
    ASSERT_EQ(CreateExpectedTopologyMesh(*pAssetManager, {0, 1, 2, 0, 2, 3}, &ExpectedMeshes[3]), RADIENT_STATUS_PENDING);
    ProcessQueuedTasks(*pThreadPool);

    const std::array<Uint32, 6> ExpectedMeshIndices{0, 1, 0, 1, 2, 3};
    for (Uint32 MeshIndex = 0; MeshIndex < Scene.Meshes.size(); ++MeshIndex)
    {
        SCOPED_TRACE(MeshIndex);
        ASSERT_NE(Scene.Meshes[MeshIndex], nullptr);
        ASSERT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[MeshIndex]), RADIENT_STATUS_OK);
        ExpectTopologyMeshDesc(Scene.Meshes[MeshIndex], MeshIndex < 4 ? 5 : 4, MeshIndex < 4 ? 9 : 6);
        const MeshIndexDataPayloadImpl* pIndexPayload = RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[MeshIndex], 0);
        ASSERT_NE(pIndexPayload, nullptr);
        IRadientMeshAsset* const pExpected = ExpectedMeshes[ExpectedMeshIndices[MeshIndex]];
        ASSERT_EQ(RadientMeshAssetManager::GetLoadStatus(pExpected), RADIENT_STATUS_OK);
        EXPECT_EQ(pIndexPayload, RadientMeshAssetManager::GetMeshIndexDataPayload(pExpected, 0));
    }
    // Different POSITION accessors may share generated indices, while the
    // source mode and vertex count must both distinguish their index streams.
    EXPECT_NE(RadientMeshAssetManager::GetMeshVertexDataPayload(Scene.Meshes[0], 0),
              RadientMeshAssetManager::GetMeshVertexDataPayload(Scene.Meshes[2], 0));
    EXPECT_EQ(RadientMeshAssetManager::GetMeshIndexData(Scene.Meshes[0]),
              RadientMeshAssetManager::GetMeshIndexData(Scene.Meshes[2]));
    EXPECT_EQ(RadientMeshAssetManager::GetMeshIndexData(Scene.Meshes[1]),
              RadientMeshAssetManager::GetMeshIndexData(Scene.Meshes[3]));
    EXPECT_NE(RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[0], 0),
              RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[1], 0));
    EXPECT_NE(RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[0], 0),
              RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[4], 0));
    EXPECT_NE(RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[1], 0),
              RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[5], 0));
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneSkipsUnsupportedAndInvalidModesWithoutSchedulingGeometry)
{
    const RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    const RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);
    TempDirectory TempDir{"RadientGLTFLoaderTest"};
    ProcessQueuedTasks(*pThreadPool);

    for (int Mode : {0, 1, 2, 3, -1, 7})
    {
        SCOPED_TRACE(Mode);
        for (bool Indexed : {false, true})
        {
            SCOPED_TRACE(Indexed);
            const std::string                     GLTFPath  = WriteGLTFTopologyMeshesFile(TempDir, {{Mode, 0, Indexed}});
            const std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);
            RadientImport::ImportedDocument       Scene;
            ScopedTopologyWarningCapture          Warnings;
            ASSERT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);
            EXPECT_EQ(Warnings.WarningCount, 1u);
            EXPECT_TRUE(Scene.Meshes.empty());
            ASSERT_EQ(Scene.Nodes.size(), 1u);
            EXPECT_EQ(Scene.Nodes[0].pMesh, nullptr);
            ASSERT_EQ(Scene.Scenes.size(), 1u);
            ASSERT_EQ(Scene.Scenes[0].RootNodes.size(), 1u);
            EXPECT_EQ(Scene.Scenes[0].RootNodes[0], 0u);
            EXPECT_EQ(pThreadPool->GetQueueSize(), 0u);
        }
    }
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadScenePreservesSupportedPrimitivesBesideSkippedPrimitives)
{
    const RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    const RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);
    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFMixedTopologyFile(TempDir, true);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);
    RadientImport::ImportedDocument Scene;
    ScopedTopologyWarningCapture    Warnings;
    ASSERT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);
    EXPECT_EQ(Warnings.WarningCount, 36u);
    ExpectTopologySceneHierarchy(Scene);
    ASSERT_EQ(Scene.Nodes.size(), 4u);
    IRadientMeshAsset* const pMesh = Scene.Nodes[1].pMesh;
    ASSERT_NE(pMesh, nullptr);

    pDocument.reset();
    ProcessQueuedTasks(*pThreadPool);
    ASSERT_EQ(RadientMeshAssetManager::GetLoadStatus(pMesh), RADIENT_STATUS_OK);
    const RadientMeshAssetDesc& Desc = pMesh->GetDesc();
    ASSERT_EQ(Desc.PrimitiveCount, 3u);
    ASSERT_GT(Desc.GeometryCount, 0u);
    for (Uint32 PrimitiveIndex = 0; PrimitiveIndex < Desc.PrimitiveCount; ++PrimitiveIndex)
    {
        SCOPED_TRACE(PrimitiveIndex);
        EXPECT_EQ(Desc.pPrimitives[PrimitiveIndex].FirstElement, 0u);
        EXPECT_EQ(Desc.pPrimitives[PrimitiveIndex].ElementCount, 3u);
        ASSERT_LT(Desc.pPrimitives[PrimitiveIndex].GeometryIndex, Desc.GeometryCount);
        const RadientMeshGeometryDesc& Geometry = Desc.pGeometries[Desc.pPrimitives[PrimitiveIndex].GeometryIndex];
        EXPECT_EQ(Geometry.VertexCount, 3u);
        EXPECT_EQ(Geometry.IndexCount, 3u);
        EXPECT_EQ(Geometry.IndexType, RADIENT_INDEX_TYPE_UINT16);
    }
    Uint32 MeshAssetCount = 0;
    for (const RefCntAutoPtr<IRadientMeshAsset>& pSceneMesh : Scene.Meshes)
    {
        if (pSceneMesh != nullptr)
        {
            ++MeshAssetCount;
            EXPECT_EQ(pSceneMesh, pMesh);
        }
    }
    EXPECT_EQ(MeshAssetCount, 1u);
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadScenePreservesHierarchyAndCameraWhenAllPrimitivesAreSkipped)
{
    const RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    const RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);
    TempDirectory                         TempDir{"RadientGLTFLoaderTest"};
    const std::string                     GLTFPath  = WriteGLTFMixedTopologyFile(TempDir, false);
    const std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);
    ProcessQueuedTasks(*pThreadPool);
    RadientImport::ImportedDocument Scene;
    ScopedTopologyWarningCapture    Warnings;
    ASSERT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);
    EXPECT_EQ(Warnings.WarningCount, 36u);
    EXPECT_TRUE(Scene.Meshes.empty());
    ExpectTopologySceneHierarchy(Scene);
    ASSERT_EQ(Scene.Nodes.size(), 4u);
    EXPECT_EQ(Scene.Nodes[1].pMesh, nullptr);
    EXPECT_EQ(pThreadPool->GetQueueSize(), 0u);
    pThreadPool->StopThreads();
}

// Shared draws may reuse bounds across meshes and topologies. Changing either
// accessor or the number of source elements drawn must select a different box.
TEST(RadientGLTFLoaderTest, SharedGeometryBoundsRespectAccessorsAndDrawnElementCount)
{
    const RefCntAutoPtr<IThreadPool>             pThreadPool   = CreateThreadPool(ThreadPoolCreateInfo{0});
    const RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    TempDirectory                                TempDir{"RadientGLTFLoaderTest"};

    const std::vector<TopologyMesh> Meshes{
        {TINYGLTF_MODE_TRIANGLES, 0, true},
        {TINYGLTF_MODE_TRIANGLE_STRIP, 0, true},
        {TINYGLTF_MODE_TRIANGLE_FAN, 0, true},
        {TINYGLTF_MODE_TRIANGLES, 1, true},
        {TINYGLTF_MODE_TRIANGLES, 0, true},
        {TINYGLTF_MODE_TRIANGLES, 0, true},
    };
    const std::string                     Path      = WriteGLTFTopologyMeshesFile(TempDir, Meshes);
    const std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(Path);
    tinygltf::Model&                      Model     = const_cast<tinygltf::Model&>(pDocument->GetModel());

    // Lists draw the first triangle. The strip and fan also reach vertex 4.
    // Give mesh 4 a separate index accessor drawing the last three vertices.
    Model.bufferViews[2].byteOffset = AppendBytes(Model.buffers[0].data, std::array<Uint16, 5>{0, 1, 2, 3, 4});
    tinygltf::Accessor Tail         = Model.accessors[3];
    Tail.byteOffset                 = 2 * sizeof(Uint16);
    Tail.count                      = 3;
    Model.accessors.push_back(Tail);
    Model.meshes[4].primitives[0].indices = 4;

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(LoadScene(*pAssetManager, Path, pDocument, {}, Scene), RADIENT_STATUS_OK);
    ProcessQueuedTasks(*pThreadPool);
    const RadientBounds Expected[] = {
        {{0, 0, 0}, {1, 1, 0}}, // List
        {{0, 0, 0}, {1, 2, 0}}, // Strip
        {{0, 0, 0}, {1, 2, 0}}, // Fan
        {{0, 0, 0}, {2, 2, 0}}, // Scaled positions
        {{0, 1, 0}, {1, 2, 0}}, // Shifted indices
        {{0, 0, 0}, {1, 1, 0}}, // Original list
    };
    ASSERT_EQ(Scene.Meshes.size(), std::size(Expected));
    for (size_t i = 0; i < Scene.Meshes.size(); ++i)
    {
        SCOPED_TRACE(i);
        ASSERT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[i]), RADIENT_STATUS_OK);
        const RadientMeshAssetDesc& Desc = Scene.Meshes[i]->GetDesc();
        ASSERT_EQ(Desc.PrimitiveCount, 1u);
        EXPECT_EQ(Desc.pPrimitives[0].LocalBounds, Expected[i]);
        EXPECT_EQ(Desc.LocalBounds, Expected[i]);
    }
    pThreadPool->StopThreads();
}

// With missing or inverted accessor bounds, only primitives drawing the
// bad position should be skipped, regardless of draw order.
TEST(RadientGLTFLoaderTest, KeepsValidDrawsSharingNonFinitePositions)
{
    const RefCntAutoPtr<IThreadPool>             pThreadPool   = CreateThreadPool(ThreadPoolCreateInfo{0});
    const RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    TempDirectory                                TempDir{"RadientGLTFLoaderTest"};
    const std::string                            Path = WriteGLTFTopologyMeshesFile(TempDir, {{TINYGLTF_MODE_TRIANGLES, 0, true}}, 4);

    for (bool InvalidFirst : {false, true})
    {
        SCOPED_TRACE(InvalidFirst);
        std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(Path);
        tinygltf::Model&                Model     = const_cast<tinygltf::Model&>(pDocument->GetModel());
        tinygltf::Accessor&             Positions = Model.accessors[0];
        if (InvalidFirst)
        {
            Positions.minValues.clear();
            Positions.maxValues.clear();
        }
        else
        {
            Positions.minValues[0] = 10;
        }

        // The first triangle and the non-indexed triangle list omit vertex 3.
        // The shifted index range and the full strip both need it.
        const float Bad = InvalidFirst ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
        std::memcpy(Model.buffers[0].data.data() + Model.bufferViews[0].byteOffset + 3 * sizeof(float3), &Bad, sizeof(Bad));
        Model.accessors[3].count   = 3;
        tinygltf::Accessor Shifted = Model.accessors[3];
        Shifted.byteOffset         = sizeof(Uint16);
        Model.accessors.push_back(Shifted);
        const tinygltf::Primitive Indexed        = Model.meshes[0].primitives[0];
        tinygltf::Primitive       InvalidIndexed = Indexed;
        InvalidIndexed.indices                   = 4;
        tinygltf::Primitive NonIndexed           = Indexed;
        NonIndexed.indices                       = -1;
        tinygltf::Primitive Strip                = NonIndexed;
        Strip.mode                               = TINYGLTF_MODE_TRIANGLE_STRIP;
        Model.meshes[0].primitives               = {Indexed, NonIndexed, InvalidIndexed, Strip, InvalidIndexed};
        if (InvalidFirst)
        {
            std::reverse(Model.meshes[0].primitives.begin(), Model.meshes[0].primitives.end());
        }

        RadientImport::ImportedDocument Scene;
        ScopedTopologyWarningCapture    Warnings;
        ASSERT_EQ(LoadScene(*pAssetManager, Path, pDocument, {}, Scene), RADIENT_STATUS_OK);
        // The repeated invalid range must still produce a warning for each draw.
        EXPECT_EQ(Warnings.WarningCount, 4u); // One incomplete triangle and three skipped draws.
        pDocument.reset();
        ProcessQueuedTasks(*pThreadPool);
        ASSERT_EQ(Scene.Meshes.size(), 1u);
        ASSERT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);
        const RadientMeshAssetDesc& Desc = Scene.Meshes[0]->GetDesc();
        ASSERT_EQ(Desc.PrimitiveCount, 2u);
        const RadientBounds Expected{{0, 0, 0}, {1, 1, 0}};
        EXPECT_EQ(Desc.LocalBounds, Expected);
        EXPECT_EQ(Desc.pPrimitives[0].LocalBounds, Expected);
        EXPECT_EQ(Desc.pPrimitives[1].LocalBounds, Expected);
    }
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneIgnoresIncompleteTriangleListTail)
{
    const RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    const RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);
    TempDirectory TempDir{"RadientGLTFLoaderTest"};

    for (Uint32 ElementCount : {4u, 5u})
    {
        SCOPED_TRACE(ElementCount);
        for (bool Indexed : {false, true})
        {
            SCOPED_TRACE(Indexed);
            const std::string                   GLTFPath  = WriteGLTFTopologyMeshesFile(TempDir, {{4, 0, Indexed}}, ElementCount);
            std::shared_ptr<GLTF::Document>     pDocument = LoadMetadataOnlyDocument(GLTFPath);
            const std::weak_ptr<GLTF::Document> WeakDocument{pDocument};
            RadientImport::ImportedDocument     Scene;
            ScopedTopologyWarningCapture        Warnings;
            ASSERT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);
            EXPECT_EQ(Warnings.WarningCount, 1u);
            ASSERT_EQ(Scene.Meshes.size(), 1u);
            ASSERT_NE(Scene.Meshes[0], nullptr);
            ASSERT_EQ(Scene.Nodes.size(), 1u);
            EXPECT_EQ(Scene.Nodes[0].pMesh, Scene.Meshes[0]);

            pDocument.reset();
            EXPECT_FALSE(WeakDocument.expired());
            EXPECT_GT(pThreadPool->GetQueueSize(), 0u);
            ProcessQueuedTasks(*pThreadPool);
            EXPECT_TRUE(WeakDocument.expired());
            ASSERT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);

            const RadientMeshAssetDesc& Desc = Scene.Meshes[0]->GetDesc();
            ASSERT_EQ(Desc.GeometryCount, 1u);
            EXPECT_EQ(Desc.pGeometries[0].VertexCount, ElementCount);
            EXPECT_EQ(Desc.pGeometries[0].IndexType, Indexed ? RADIENT_INDEX_TYPE_UINT16 : RADIENT_INDEX_TYPE_NONE);
            EXPECT_EQ(Desc.pGeometries[0].IndexCount, Indexed ? 3u : 0u);
            ASSERT_EQ(Desc.PrimitiveCount, 1u);
            // Only the indexed five-element case draws vertex 4, at y = 2.
            const RadientBounds ExpectedBounds{{0, 0, 0}, {1.f, Indexed && ElementCount == 5 ? 2.f : 1.f, 0.f}};
            EXPECT_EQ(Desc.pPrimitives[0].LocalBounds, ExpectedBounds);
            EXPECT_EQ(Desc.LocalBounds, ExpectedBounds);
            EXPECT_EQ(Desc.pPrimitives[0].FirstElement, 0u);
            EXPECT_EQ(Desc.pPrimitives[0].ElementCount, 3u);

            const RadientDrawableMeshResolveResult DrawableMesh =
                RadientMeshAssetManager::GetDrawableMesh(Scene.Meshes[0], false);
            ASSERT_EQ(DrawableMesh.Status, RADIENT_STATUS_OK);
            ASSERT_NE(DrawableMesh.pMesh, nullptr);
            ASSERT_EQ(DrawableMesh.pMesh->Primitives.size(), 1u);
            EXPECT_EQ(DrawableMesh.pMesh->Primitives[0].IsIndexed, Indexed);
            EXPECT_EQ(DrawableMesh.pMesh->Primitives[0].FirstElement, 0u);
            EXPECT_EQ(DrawableMesh.pMesh->Primitives[0].ElementCount, 3u);

            if (Indexed)
            {
                // The helper uses different source sequences for four and five
                // elements; only their first complete triangle may be retained.
                const std::vector<Uint16> ExpectedIndices = ElementCount == 4 ?
                    std::vector<Uint16>{0, 1, 2} :
                    std::vector<Uint16>{4, 1, 3};

                RefCntAutoPtr<IRadientMeshAsset> pExpectedMesh;
                ASSERT_EQ(CreateExpectedTopologyMesh(*pAssetManager, ExpectedIndices, &pExpectedMesh), RADIENT_STATUS_PENDING);
                ProcessQueuedTasks(*pThreadPool);
                ASSERT_EQ(RadientMeshAssetManager::GetLoadStatus(pExpectedMesh), RADIENT_STATUS_OK);
                const MeshIndexDataPayloadImpl* pIndexPayload = RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[0], 0);
                ASSERT_NE(pIndexPayload, nullptr);
                EXPECT_EQ(pIndexPayload, RadientMeshAssetManager::GetMeshIndexDataPayload(pExpectedMesh, 0));
            }
            else
            {
                EXPECT_EQ(RadientMeshAssetManager::GetMeshIndexData(Scene.Meshes[0]), nullptr);
                EXPECT_EQ(RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[0], 0), nullptr);
            }
        }
    }
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneSkipsInvalidTopologyCountsWithoutSchedulingGeometry)
{
    const RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    const RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);
    TempDirectory TempDir{"RadientGLTFLoaderTest"};
    ProcessQueuedTasks(*pThreadPool);

    for (int Mode : {4, 5, 6})
    {
        SCOPED_TRACE(Mode);
        for (bool Indexed : {false, true})
        {
            SCOPED_TRACE(Indexed);
            const Uint32                          ElementCount = 2;
            const std::string                     GLTFPath     = WriteGLTFTopologyMeshesFile(TempDir, {{Mode, 0, Indexed}}, ElementCount);
            const std::shared_ptr<GLTF::Document> pDocument    = LoadMetadataOnlyDocument(GLTFPath);
            RadientImport::ImportedDocument       Scene;
            ScopedTopologyWarningCapture          Warnings;
            ASSERT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);
            EXPECT_EQ(Warnings.WarningCount, 1u);
            EXPECT_TRUE(Scene.Meshes.empty());
            ASSERT_EQ(Scene.Nodes.size(), 1u);
            EXPECT_EQ(Scene.Nodes[0].pMesh, nullptr);
            ASSERT_EQ(Scene.Scenes.size(), 1u);
            ASSERT_EQ(Scene.Scenes[0].RootNodes.size(), 1u);
            EXPECT_EQ(Scene.Scenes[0].RootNodes[0], 0u);
            EXPECT_EQ(pThreadPool->GetQueueSize(), 0u);
        }
    }
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneRecoversFromMalformedPrimitiveData)
{
    struct MalformedPrimitiveCase
    {
        const char* Name;
        void (*Corrupt)(tinygltf::Model&, tinygltf::Primitive&);
    };
    const MalformedPrimitiveCase Cases[]{
        {"POSITION accessor out of range", [](tinygltf::Model&, tinygltf::Primitive& Primitive) {
             Primitive.attributes["POSITION"] = 999;
         }},
        {"negative POSITION accessor", [](tinygltf::Model&, tinygltf::Primitive& Primitive) {
             Primitive.attributes["POSITION"] = -2;
         }},
        {"index accessor out of range", [](tinygltf::Model&, tinygltf::Primitive& Primitive) {
             Primitive.indices = 999;
         }},
        {"negative index accessor", [](tinygltf::Model&, tinygltf::Primitive& Primitive) {
             Primitive.indices = -2;
         }},
        {"NORMAL accessor out of range", [](tinygltf::Model&, tinygltf::Primitive& Primitive) {
             Primitive.attributes["NORMAL"] = 999;
         }},
        {"negative NORMAL accessor", [](tinygltf::Model&, tinygltf::Primitive& Primitive) {
             Primitive.attributes["NORMAL"] = -2;
         }},
        {"POSITION buffer view out of range", [](tinygltf::Model& Model, tinygltf::Primitive&) {
             Model.accessors[2].bufferView = 999;
         }},
        {"index buffer view out of range", [](tinygltf::Model& Model, tinygltf::Primitive&) {
             Model.accessors[3].bufferView = 999;
         }},
        {"POSITION buffer out of range", [](tinygltf::Model& Model, tinygltf::Primitive&) {
             Model.bufferViews[2].buffer = 999;
         }},
        {"index buffer out of range", [](tinygltf::Model& Model, tinygltf::Primitive&) {
             Model.bufferViews[3].buffer = 999;
         }},
        {"POSITION accessor offset out of range", [](tinygltf::Model& Model, tinygltf::Primitive&) {
             Model.accessors[2].byteOffset = Model.bufferViews[2].byteLength + 1;
         }},
        {"index accessor offset out of range", [](tinygltf::Model& Model, tinygltf::Primitive&) {
             Model.accessors[3].byteOffset = Model.bufferViews[3].byteLength + 1;
         }},
        {"POSITION buffer view offset out of range", [](tinygltf::Model& Model, tinygltf::Primitive&) {
             Model.bufferViews[2].byteOffset = Model.buffers[0].data.size() + 1;
         }},
        {"index buffer view offset out of range", [](tinygltf::Model& Model, tinygltf::Primitive&) {
             Model.bufferViews[3].byteOffset = Model.buffers[0].data.size() + 1;
         }},
        {"truncated POSITION buffer view", [](tinygltf::Model& Model, tinygltf::Primitive&) {
             Model.bufferViews[2].byteLength = sizeof(Float32);
         }},
        {"mismatched NORMAL count", [](tinygltf::Model& Model, tinygltf::Primitive& Primitive) {
             Primitive.attributes["NORMAL"] = 4;
             Model.accessors[4].count       = 2;
         }},
        {"draw index outside POSITION accessor", [](tinygltf::Model& Model, tinygltf::Primitive&) {
             // Leave the valid sibling's index bytes intact.
             Model.bufferViews[3].byteOffset = AppendBytes(Model.buffers[0].data, std::array<Uint16, 3>{0, 1, 3});
         }},
        {"unsupported index component type", [](tinygltf::Model& Model, tinygltf::Primitive&) {
             Model.accessors[3].componentType = TINYGLTF_COMPONENT_TYPE_SHORT;
         }},
        {"POSITION has two components", [](tinygltf::Model& Model, tinygltf::Primitive&) {
             Model.accessors[2].type = TINYGLTF_TYPE_VEC2;
         }},
        {"POSITION has integer components", [](tinygltf::Model& Model, tinygltf::Primitive&) {
             Model.accessors[2].componentType = TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT;
         }},
    };

    const RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    const RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);
    TempDirectory     TempDir{"RadientGLTFLoaderTest"};
    const std::string GLTFPath = WriteGLTFMeshFile(TempDir, false, true, R"GLTF(
        "scene": 0,
        "scenes": [{"name": "RecoveryScene", "nodes": [0]}],
        "nodes": [
            {"name": "MeshRoot", "mesh": 0, "translation": [1, 2, 3], "children": [1]},
            {"name": "Child", "translation": [4, 5, 6]}
        ])GLTF");

    for (const MalformedPrimitiveCase& Case : Cases)
    {
        SCOPED_TRACE(Case.Name);
        for (bool WithValidPrimitive : {false, true})
        {
            SCOPED_TRACE(WithValidPrimitive);
            std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);
            // Inject malformed references after parsing so parser validation does
            // not prevent exercising the loader's primitive recovery boundary.
            tinygltf::Model&           Model            = const_cast<tinygltf::Model&>(pDocument->GetModel());
            const tinygltf::Primitive  ValidPrimitive   = Model.meshes[0].primitives[0];
            const tinygltf::Accessor   PositionAccessor = Model.accessors[0];
            const tinygltf::Accessor   IndexAccessor    = Model.accessors[1];
            const tinygltf::BufferView PositionView     = Model.bufferViews[0];
            const tinygltf::BufferView IndexView        = Model.bufferViews[1];
            Model.accessors.push_back(PositionAccessor);
            Model.accessors.push_back(IndexAccessor);
            Model.accessors.push_back(PositionAccessor);
            Model.bufferViews.push_back(PositionView);
            Model.bufferViews.push_back(IndexView);
            Model.accessors[2].bufferView             = 2;
            Model.accessors[3].bufferView             = 3;
            tinygltf::Primitive MalformedPrimitive    = ValidPrimitive;
            MalformedPrimitive.attributes["POSITION"] = 2;
            MalformedPrimitive.indices                = 3;
            Case.Corrupt(Model, MalformedPrimitive);
            Model.meshes[0].primitives = {MalformedPrimitive};
            if (WithValidPrimitive)
            {
                Model.meshes[0].primitives.push_back(ValidPrimitive);
            }

            RadientImport::ImportedDocument Scene;
            ScopedTopologyWarningCapture    Warnings;
            ASSERT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);
            EXPECT_EQ(Warnings.WarningCount, 1u);
            ASSERT_EQ(Scene.Nodes.size(), 2u);
            EXPECT_EQ(Scene.Nodes[0].Name, "MeshRoot");
            ExpectFloat3Near(Scene.Nodes[0].Transform.Position, {1.f, 2.f, 3.f});
            ASSERT_EQ(Scene.Nodes[0].Children.size(), 1u);
            EXPECT_EQ(Scene.Nodes[0].Children[0], 1u);
            EXPECT_EQ(Scene.Nodes[1].Name, "Child");
            ExpectFloat3Near(Scene.Nodes[1].Transform.Position, {4.f, 5.f, 6.f});
            ASSERT_EQ(Scene.Scenes.size(), 1u);
            EXPECT_EQ(Scene.Scenes[0].Name, "RecoveryScene");
            ASSERT_EQ(Scene.Scenes[0].RootNodes.size(), 1u);
            EXPECT_EQ(Scene.Scenes[0].RootNodes[0], 0u);

            // Index validation may follow successful vertex scheduling. Those
            // retained source reads must also finish after the document is released.
            pDocument.reset();
            ProcessQueuedTasks(*pThreadPool);
            if (WithValidPrimitive)
            {
                ASSERT_EQ(Scene.Meshes.size(), 1u);
                ASSERT_NE(Scene.Meshes[0], nullptr);
                EXPECT_EQ(Scene.Nodes[0].pMesh, Scene.Meshes[0]);
                ASSERT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);
                ExpectTopologyMeshDesc(Scene.Meshes[0], 3, 3);
            }
            else
            {
                EXPECT_TRUE(Scene.Meshes.empty());
                EXPECT_EQ(Scene.Nodes[0].pMesh, nullptr);
            }
        }
    }
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadScenePropagatesStoppedManagerFailure)
{
    const RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    const RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);
    TempDirectory                         TempDir{"RadientGLTFLoaderTest"};
    const std::string                     GLTFPath  = WriteGLTFMeshFile(TempDir, false);
    const std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);
    ASSERT_EQ(pAssetManager->Stop(nullptr), RADIENT_STATUS_OK);

    RadientImport::ImportedDocument Scene;
    ScopedTopologyWarningCapture    Warnings;
    EXPECT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_INVALID_OPERATION);
    EXPECT_EQ(Warnings.WarningCount, 0u);
    EXPECT_TRUE(Scene.Meshes.empty());
    EXPECT_TRUE(Scene.Nodes.empty());
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, MorphDeltasSurviveDeferredImportAndMissingAttributesAreZero)
{
    const RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);
    const RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    const std::array<Float32, 9>    PositionDeltas{1.f, 2.f, 3.f, 4.f, 5.f, 6.f, 7.f, 8.f, 9.f};
    const std::array<Float32, 9>    NormalDeltas{0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f};
    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFMeshWithMorphTargetsFile(TempDir, PositionDeltas, NormalDeltas);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);
    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);
    ASSERT_EQ(Scene.Meshes.size(), 1u);
    ASSERT_NE(Scene.Meshes[0], nullptr);

    // LoadScene's metadata model and all importer-local blob references are gone.
    // Only retained source reads now own the moved delta vectors and zero buffers.
    pDocument.reset();
    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_PENDING);
    EXPECT_GT(pThreadPool->GetQueueSize(), 0u);
    ProcessQueuedTasks(*pThreadPool);
    ASSERT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);

    const RadientMeshAssetDesc& Desc = Scene.Meshes[0]->GetDesc();
    ASSERT_EQ(Desc.GeometryCount, 2u);
    ASSERT_EQ(Desc.MorphTargetCount, 1u);
    ASSERT_EQ(Desc.pMorphTargets[0].AttributeCount, 2u);
    EXPECT_STREQ(Desc.pMorphTargets[0].Name, "Smile");
    EXPECT_FLOAT_EQ(Desc.pMorphTargets[0].DefaultWeight, 0.25f);

    std::array<RefCntAutoPtr<IRadientMeshAsset>, 2> ExpectedMeshes;
    {
        const RefCntAutoPtr<IRadientDataBlob> pVertices =
            MakeTestDataBlob(TrianglePositions.data(), sizeof(TrianglePositions));
        const RefCntAutoPtr<IRadientDataBlob> pIndices =
            MakeTestDataBlob(TriangleIndices.data(), sizeof(TriangleIndices));
        const RefCntAutoPtr<IRadientDataBlob> pPositions =
            MakeTestDataBlob(PositionDeltas.data(), sizeof(PositionDeltas));
        const RefCntAutoPtr<IRadientDataBlob> pNormals =
            MakeTestDataBlob(NormalDeltas.data(), sizeof(NormalDeltas));
        const RefCntAutoPtr<IRadientDataBlob> pZeros = MakeTestDataBlob(nullptr, sizeof(NormalDeltas));
        RadientVertexLayoutDescX              Layout;
        Layout.AddBuffer().AddAttribute("POSITION", RADIENT_VERTEX_COMPONENT_TYPE_FLOAT32, 3);
        IRadientDataBlob* const        VertexBuffer = pVertices;
        RadientMeshPrimitiveCreateInfo Primitive;
        Primitive.ElementCount = 3;
        std::array<RadientMorphTargetAttributeCreateInfo, 2> AttributeData;
        RadientMorphTargetCreateInfo                         Target;
        Target.Desc           = Desc.pMorphTargets[0];
        Target.pAttributeData = AttributeData.data();
        RadientMeshCreateInfo CI;
        CI.VertexData.VertexLayout    = Layout;
        CI.VertexData.ppVertexBuffers = &VertexBuffer;
        CI.VertexData.VertexCount     = 3;
        CI.IndexData.pIndexBuffer     = pIndices;
        CI.IndexData.IndexType        = RADIENT_INDEX_TYPE_UINT16;
        CI.IndexData.IndexCount       = 3;
        CI.MorphTargetData            = {&Target, 1};
        CI.pPrimitives                = &Primitive;
        CI.PrimitiveCount             = 1;
        for (size_t GeometryIndex = 0; GeometryIndex < ExpectedMeshes.size(); ++GeometryIndex)
        {
            for (size_t AttributeIndex = 0; AttributeIndex < AttributeData.size(); ++AttributeIndex)
            {
                const Char* Semantic = Target.Desc.pAttributes[AttributeIndex].Semantic;
                if (std::strcmp(Semantic, RadientMorphTargetPositionSemantic) == 0)
                {
                    AttributeData[AttributeIndex].pDeltaBuffer = pPositions;
                }
                else
                {
                    ASSERT_STREQ(Semantic, RadientMorphTargetNormalSemantic);
                    AttributeData[AttributeIndex].pDeltaBuffer = GeometryIndex == 0 ? pNormals : pZeros;
                }
            }
            ASSERT_EQ(pAssetManager->CreateMesh(CI, &ExpectedMeshes[GeometryIndex]), RADIENT_STATUS_PENDING);
        }
    }
    ProcessQueuedTasks(*pThreadPool);

    // Cache equality checks the actual imported values against independent,
    // separate-blob inputs, including the second primitive's missing normals.
    for (Uint32 GeometryIndex = 0; GeometryIndex < ExpectedMeshes.size(); ++GeometryIndex)
    {
        ASSERT_EQ(RadientMeshAssetManager::GetLoadStatus(ExpectedMeshes[GeometryIndex]), RADIENT_STATUS_OK);
        const MeshMorphTargetDataPayloadImpl* pImported =
            RadientMeshAssetManager::GetMeshMorphTargetDataPayload(Scene.Meshes[0], GeometryIndex);
        ASSERT_NE(pImported, nullptr);
        EXPECT_EQ(pImported, RadientMeshAssetManager::GetMeshMorphTargetDataPayload(ExpectedMeshes[GeometryIndex], 0));
    }
    EXPECT_NE(RadientMeshAssetManager::GetMeshMorphTargetDataPayload(Scene.Meshes[0], 0),
              RadientMeshAssetManager::GetMeshMorphTargetDataPayload(Scene.Meshes[0], 1));
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneReloadsSameMeshSharesPayload)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory     TempDir{"RadientGLTFLoaderTest"};
    const std::string GLTFPath = WriteGLTFMeshFile(TempDir, false);

    RadientImport::ImportedDocument FirstScene;
    EXPECT_EQ(LoadScene(*pAssetManager, GLTFPath, LoadMetadataOnlyDocument(GLTFPath), {}, FirstScene),
              RADIENT_STATUS_OK);
    ASSERT_EQ(FirstScene.Meshes.size(), 1u);
    ASSERT_NE(FirstScene.Meshes[0], nullptr);

    ProcessQueuedTasks(*pThreadPool);

    const MeshPayloadImpl* pFirstPayload = RadientMeshAssetManager::GetMeshPayload(FirstScene.Meshes[0]);
    ASSERT_NE(pFirstPayload, nullptr);
    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(FirstScene.Meshes[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMeshAssetManager::GetGPUResourceStatus(FirstScene.Meshes[0]), RADIENT_STATUS_NO_GPU_DATA);

    RadientImport::ImportedDocument SecondScene;
    EXPECT_EQ(LoadScene(*pAssetManager, GLTFPath, LoadMetadataOnlyDocument(GLTFPath), {}, SecondScene),
              RADIENT_STATUS_OK);
    ASSERT_EQ(SecondScene.Meshes.size(), 1u);
    ASSERT_NE(SecondScene.Meshes[0], nullptr);

    ProcessQueuedTasks(*pThreadPool);

    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(SecondScene.Meshes[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMeshAssetManager::GetGPUResourceStatus(SecondScene.Meshes[0]), RADIENT_STATUS_NO_GPU_DATA);
    EXPECT_EQ(RadientMeshAssetManager::GetMeshPayload(SecondScene.Meshes[0]), pFirstPayload);

    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneSharesPayloadForIdenticalMeshesFromDifferentGLTFs)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory     TempDir{"RadientGLTFLoaderTest"};
    const std::string GLTFPathA = WriteGLTFMeshFile(TempDir, false);
    const std::string GLTFPathB = WriteGLTFMeshWithShiftedAccessorsFile(TempDir);

    RadientImport::ImportedDocument SceneA;
    EXPECT_EQ(LoadScene(*pAssetManager, GLTFPathA, LoadMetadataOnlyDocument(GLTFPathA), {}, SceneA),
              RADIENT_STATUS_OK);
    ASSERT_EQ(SceneA.Meshes.size(), 1u);
    ASSERT_NE(SceneA.Meshes[0], nullptr);

    ProcessQueuedTasks(*pThreadPool);

    const MeshPayloadImpl* pPayloadA = RadientMeshAssetManager::GetMeshPayload(SceneA.Meshes[0]);
    ASSERT_NE(pPayloadA, nullptr);
    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(SceneA.Meshes[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMeshAssetManager::GetGPUResourceStatus(SceneA.Meshes[0]), RADIENT_STATUS_NO_GPU_DATA);

    RadientImport::ImportedDocument SceneB;
    EXPECT_EQ(LoadScene(*pAssetManager, GLTFPathB, LoadMetadataOnlyDocument(GLTFPathB), {}, SceneB),
              RADIENT_STATUS_OK);
    ASSERT_EQ(SceneB.Meshes.size(), 1u);
    ASSERT_NE(SceneB.Meshes[0], nullptr);

    ProcessQueuedTasks(*pThreadPool);

    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(SceneB.Meshes[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMeshAssetManager::GetGPUResourceStatus(SceneB.Meshes[0]), RADIENT_STATUS_NO_GPU_DATA);

    // The second GLTF uses different accessor ids and buffer views, but the
    // source bytes and resolved mesh view are identical to the first GLTF.
    EXPECT_EQ(RadientMeshAssetManager::GetMeshPayload(SceneB.Meshes[0]), pPayloadA);
    EXPECT_EQ(RadientMeshAssetManager::GetMeshVertexData(SceneB.Meshes[0]),
              RadientMeshAssetManager::GetMeshVertexData(SceneA.Meshes[0]));
    EXPECT_EQ(RadientMeshAssetManager::GetMeshIndexData(SceneB.Meshes[0]),
              RadientMeshAssetManager::GetMeshIndexData(SceneA.Meshes[0]));

    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneSharesVertexPayloadForSameGeometryDifferentIndices)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFMeshesWithSameGeometryDifferentIndicesFile(TempDir);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Meshes.size(), 2u);
    ASSERT_NE(Scene.Meshes[0], nullptr);
    ASSERT_NE(Scene.Meshes[1], nullptr);

    ProcessQueuedTasks(*pThreadPool);

    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[1]), RADIENT_STATUS_OK);

    EXPECT_NE(RadientMeshAssetManager::GetMeshPayload(Scene.Meshes[1]),
              RadientMeshAssetManager::GetMeshPayload(Scene.Meshes[0]));
    EXPECT_EQ(RadientMeshAssetManager::GetMeshVertexDataPayload(Scene.Meshes[1], 0),
              RadientMeshAssetManager::GetMeshVertexDataPayload(Scene.Meshes[0], 0));
    EXPECT_NE(RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[1], 0),
              RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[0], 0));

    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneSharesIndexPayloadForSameIndicesDifferentGeometry)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFMeshesWithSameIndicesDifferentGeometryFile(TempDir);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Meshes.size(), 2u);
    ASSERT_NE(Scene.Meshes[0], nullptr);
    ASSERT_NE(Scene.Meshes[1], nullptr);

    ProcessQueuedTasks(*pThreadPool);

    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[1]), RADIENT_STATUS_OK);

    EXPECT_NE(RadientMeshAssetManager::GetMeshPayload(Scene.Meshes[1]),
              RadientMeshAssetManager::GetMeshPayload(Scene.Meshes[0]));
    EXPECT_NE(RadientMeshAssetManager::GetMeshVertexDataPayload(Scene.Meshes[1], 0),
              RadientMeshAssetManager::GetMeshVertexDataPayload(Scene.Meshes[0], 0));
    EXPECT_EQ(RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[1], 0),
              RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[0], 0));

    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneSameGeometryDifferentMaterialsShareGeometryPayloadsOnly)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFMeshesWithSameGeometryDifferentMaterialsFile(TempDir);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    RadientImport::MaterialAssetList Materials = LoadMaterials(*pAssetManager, pDocument, {});
    ASSERT_EQ(Materials.size(), 2u);
    ASSERT_NE(Materials[0], nullptr);
    ASSERT_NE(Materials[1], nullptr);

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, Materials, Scene), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Meshes.size(), 2u);
    ASSERT_NE(Scene.Meshes[0], nullptr);
    ASSERT_NE(Scene.Meshes[1], nullptr);

    ProcessQueuedTasks(*pThreadPool);

    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[1]), RADIENT_STATUS_OK);

    EXPECT_NE(RadientMeshAssetManager::GetMeshPayload(Scene.Meshes[1]),
              RadientMeshAssetManager::GetMeshPayload(Scene.Meshes[0]));
    EXPECT_EQ(RadientMeshAssetManager::GetMeshVertexDataPayload(Scene.Meshes[1], 0),
              RadientMeshAssetManager::GetMeshVertexDataPayload(Scene.Meshes[0], 0));
    EXPECT_EQ(RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[1], 0),
              RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[0], 0));

    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneSameGeometryDifferentPrimitiveListsShareGeometryPayloadsOnly)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFMeshesWithSameGeometryDifferentPrimitiveListsFile(TempDir);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Meshes.size(), 2u);
    ASSERT_NE(Scene.Meshes[0], nullptr);
    ASSERT_NE(Scene.Meshes[1], nullptr);

    ProcessQueuedTasks(*pThreadPool);

    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[1]), RADIENT_STATUS_OK);

    EXPECT_NE(RadientMeshAssetManager::GetMeshPayload(Scene.Meshes[1]),
              RadientMeshAssetManager::GetMeshPayload(Scene.Meshes[0]));
    EXPECT_EQ(RadientMeshAssetManager::GetMeshVertexDataPayload(Scene.Meshes[1], 0),
              RadientMeshAssetManager::GetMeshVertexDataPayload(Scene.Meshes[0], 0));
    EXPECT_EQ(RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[1], 0),
              RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[0], 0));
    EXPECT_EQ(RadientMeshAssetManager::GetMeshGeometryCount(Scene.Meshes[0]), 1u);
    EXPECT_EQ(RadientMeshAssetManager::GetMeshGeometryCount(Scene.Meshes[1]), 1u);
    EXPECT_EQ(RadientMeshAssetManager::GetMeshVertexDataPayload(Scene.Meshes[0], 1), nullptr);
    EXPECT_EQ(RadientMeshAssetManager::GetMeshIndexDataPayload(Scene.Meshes[0], 1), nullptr);

    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneSharesGPUDataForIdenticalPrimitiveData)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFTwoMeshesWithIdenticalPrimitiveDataFile(TempDir);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Meshes.size(), 2u);
    ASSERT_NE(Scene.Meshes[0], nullptr);
    ASSERT_NE(Scene.Meshes[1], nullptr);

    ProcessQueuedTasks(*pThreadPool);

    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[1]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMeshAssetManager::GetGPUResourceStatus(Scene.Meshes[0]), RADIENT_STATUS_NO_GPU_DATA);
    EXPECT_EQ(RadientMeshAssetManager::GetGPUResourceStatus(Scene.Meshes[1]), RADIENT_STATUS_NO_GPU_DATA);

    const MeshPayloadImpl* pMeshPayload = RadientMeshAssetManager::GetMeshPayload(Scene.Meshes[0]);
    ASSERT_NE(pMeshPayload, nullptr);

    // The GLTF primitives use different accessors and buffer views, but the
    // source bytes are identical. The loader should therefore resolve both
    // meshes to the same cached mesh/GPU-data payload.
    EXPECT_EQ(RadientMeshAssetManager::GetMeshPayload(Scene.Meshes[1]), pMeshPayload);
    EXPECT_EQ(RadientMeshAssetManager::GetMeshVertexData(Scene.Meshes[1]),
              RadientMeshAssetManager::GetMeshVertexData(Scene.Meshes[0]));
    EXPECT_EQ(RadientMeshAssetManager::GetMeshIndexData(Scene.Meshes[1]),
              RadientMeshAssetManager::GetMeshIndexData(Scene.Meshes[0]));

    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneDeduplicatesAlternatingPrimitiveGeometries)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFMeshWithAlternatingPrimitiveGeometryFile(TempDir);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, {}, Scene), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Meshes.size(), 1u);
    ASSERT_NE(Scene.Meshes[0], nullptr);
    ASSERT_EQ(Scene.Nodes.size(), 1u);
    ASSERT_EQ(Scene.Scenes.size(), 1u);
    ASSERT_EQ(Scene.Scenes[0].RootNodes.size(), 1u);
    EXPECT_EQ(Scene.Scenes[0].RootNodes[0], 0u);
    EXPECT_EQ(Scene.Nodes[0].pMesh, Scene.Meshes[0]);

    ProcessQueuedTasks(*pThreadPool);

    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMeshAssetManager::GetGPUResourceStatus(Scene.Meshes[0]), RADIENT_STATUS_NO_GPU_DATA);

    // The GLTF primitive order is A, B, A, B. The loader should group by
    // planned vertex/index data before constructing the mesh view, otherwise
    // a last-geometry check would create four geometry records instead of two.
    EXPECT_EQ(RadientMeshAssetManager::GetMeshGeometryCount(Scene.Meshes[0]), 2u);

    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, LoadSceneCreatesMeshAssetWithMaterial)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);

    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               GLTFPath  = WriteGLTFMeshFile(TempDir, true);
    std::shared_ptr<GLTF::Document> pDocument = LoadMetadataOnlyDocument(GLTFPath);

    RadientImport::MaterialAssetList Materials = LoadMaterials(*pAssetManager, pDocument, {});
    ASSERT_EQ(Materials.size(), 1u);
    ASSERT_NE(Materials[0], nullptr);

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(LoadScene(*pAssetManager, GLTFPath, pDocument, Materials, Scene), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Meshes.size(), 1u);
    ASSERT_NE(Scene.Meshes[0], nullptr);
    ASSERT_EQ(Scene.Nodes.size(), 1u);
    ASSERT_EQ(Scene.Scenes.size(), 1u);
    ASSERT_EQ(Scene.Scenes[0].RootNodes.size(), 1u);
    EXPECT_EQ(Scene.Scenes[0].RootNodes[0], 0u);
    EXPECT_EQ(Scene.Nodes[0].Name, "TriangleNode");
    EXPECT_EQ(Scene.Nodes[0].pMesh, Scene.Meshes[0]);
    ExpectFloat3Near(Scene.Nodes[0].Transform.Position, {1.f, 2.f, 3.f});

    pDocument.reset();
    ProcessQueuedTasks(*pThreadPool);
    EXPECT_STREQ(Scene.Meshes[0]->GetName(), "TriangleMesh");
    EXPECT_STREQ(Materials[0]->GetName(), "MeshMaterial");

    EXPECT_EQ(RadientMeshAssetManager::GetLoadStatus(Scene.Meshes[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMeshAssetManager::GetGPUResourceStatus(Scene.Meshes[0]), RADIENT_STATUS_NO_GPU_DATA);

    const RadientMaterialAssetView MaterialView =
        RadientMaterialAssetManager::GetMaterialView(Materials[0]);
    ASSERT_TRUE(MaterialView);
    EXPECT_NE(MaterialView.pMaterial, nullptr);

    const RadientDrawableMeshResolveResult DrawableMesh =
        RadientMeshAssetManager::GetDrawableMesh(Scene.Meshes[0], false);
    EXPECT_EQ(DrawableMesh.Status, RADIENT_STATUS_OK);
    EXPECT_NE(DrawableMesh.pMesh, nullptr);

    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, EmbeddedTexturesRetainDocumentUntilQueuedLoadsFinish)
{
    RefCntAutoPtr<IThreadPool>             pThreadPool   = CreateThreadPool(ThreadPoolCreateInfo{0});
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);
    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               Path     = WriteGLTFDataURIAndBufferViewTexturesFile(TempDir);
    std::shared_ptr<GLTF::Document> Document = LoadMetadataOnlyDocument(Path);
    std::weak_ptr<GLTF::Document>   WeakDocument{Document};
    RadientImport::TextureAssetList Textures = RadientGLTFLoader::LoadTextures(*pAssetManager, Path, Document);
    ASSERT_EQ(Textures.size(), 2u);
    ASSERT_NE(Textures[0], nullptr);
    ASSERT_NE(Textures[1], nullptr);
    Document.reset();
    EXPECT_FALSE(WeakDocument.expired());
    EXPECT_EQ(pThreadPool->GetQueueSize(), 2u);
    pThreadPool->ProcessTask(0, false);
    EXPECT_FALSE(WeakDocument.expired());
    pThreadPool->ProcessTask(0, false);
    EXPECT_TRUE(WeakDocument.expired());
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[0]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[1]), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientTextureAssetManager::GetTexturePayload(Textures[0]),
              RadientTextureAssetManager::GetTexturePayload(Textures[1]));
    pThreadPool->StopThreads();
}

TEST(RadientGLTFLoaderTest, RejectedTextureLoadsDoNotRetainDocument)
{
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    pThreadPool->StopThreads();
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = CreateLoaderAssetManager(pThreadPool);
    ASSERT_NE(pAssetManager, nullptr);
    TempDirectory                   TempDir{"RadientGLTFLoaderTest"};
    const std::string               Path     = WriteGLTFBufferViewTextureFile(TempDir);
    std::shared_ptr<GLTF::Document> Document = LoadMetadataOnlyDocument(Path);
    std::weak_ptr<GLTF::Document>   WeakDocument{Document};
    RadientImport::TextureAssetList Textures;
    {
        TestingEnvironment::ErrorScope ExpectedErrors{"Enqueue on a stopped ThreadPool"};
        Textures = RadientGLTFLoader::LoadTextures(*pAssetManager, Path, Document);
    }
    Document.reset();
    EXPECT_TRUE(WeakDocument.expired());
    ASSERT_EQ(Textures.size(), 1u);
    ASSERT_NE(Textures[0], nullptr);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Textures[0]), RADIENT_STATUS_INVALID_OPERATION);
}


TEST(RadientGLTFLoaderTest, TextureReferencesRetainDocumentContextBeforeAndAfterLoading)
{
    auto              Pool    = CreateThreadPool(ThreadPoolCreateInfo{0});
    auto              Manager = CreateLoaderAssetManager(Pool);
    TempDirectory     First{"RadientFirstDocument"};
    TempDirectory     Second{"RadientSecondDocument"};
    const std::string FirstURI  = WriteGLTFExternalTextureFile(First);
    const std::string SecondURI = WriteGLTFExternalTextureFile(Second);
    auto              A         = LoadTextures(*Manager, FirstURI);
    auto              B         = LoadTextures(*Manager, SecondURI);
    ASSERT_EQ(A.size(), 1u);
    ASSERT_EQ(B.size(), 1u);
    ASSERT_NE(A[0], nullptr);
    ASSERT_NE(B[0], nullptr);
    for (bool Loaded : {false, true})
    {
        if (Loaded)
            ProcessQueuedTasks(*Pool);
        const auto& RefA = A[0]->GetReference();
        const auto& RefB = B[0]->GetReference();
        EXPECT_STREQ(RefA.URI, "external.png");
        EXPECT_STREQ(RefB.URI, "external.png");
        EXPECT_STREQ(RefA.BaseURI, FirstURI.c_str());
        EXPECT_STREQ(RefB.BaseURI, SecondURI.c_str());
        EXPECT_NE(RefA, RefB);
    }
    // The public reference is a complete reload request, with no filesystem
    // interpretation or document-specific path concatenation by the caller.
    const auto&            Reference = A[0]->GetReference();
    RadientTextureLoadInfo CI;
    CI.URI     = Reference.URI;
    CI.BaseURI = Reference.BaseURI;
    RefCntAutoPtr<IRadientTextureAsset> Reloaded;
    ASSERT_EQ(Manager->LoadTexture(CI, &Reloaded), RADIENT_STATUS_PENDING);
    EXPECT_EQ(Reloaded->GetReference(), Reference);
    ProcessQueuedTasks(*Pool);
    EXPECT_EQ(RadientTextureAssetManager::GetLoadStatus(Reloaded), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientTextureAssetManager::GetTexturePayload(Reloaded), RadientTextureAssetManager::GetTexturePayload(A[0]));
    EXPECT_NE(RadientTextureAssetManager::GetTexturePayload(A[0]), RadientTextureAssetManager::GetTexturePayload(B[0]));
    Pool->StopThreads();
}
