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

#include "TestingEnvironment.hpp"
#include "TempDirectory.hpp"
#include "gtest/gtest.h"

#include "RadientEngine.h"
#include "RadientSkinning.h"
#include "Assets/RadientAssetManagerImpl.hpp"
#include "Assets/RadientMeshAssetManager.hpp"
#include "Assets/RadientMorphTargetData.hpp"
#include "Math/RadientMath.hpp"
#include "RadientMathTestHelpers.hpp"
#include "RadientMaterialTestHelpers.hpp"
#include "RadientTestAssetHelpers.hpp"
#include "RadientAssetTestHelpers.hpp"
#include "Scene/RadientSceneImpl.hpp"
#include "Scene/RadientSceneState.hpp"
#include "RadientTestDataHelpers.hpp"

#include "Cast.hpp"
#include "ThreadPool.hpp"
#include "ThreadSignal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

static constexpr float EPSILON = 1e-5f;

IRadientAnimationClipAsset* GetOnlyAnimationClip(const IRadientSceneAsset& Scene)
{
    EXPECT_EQ(Scene.GetDesc().AnimationClipCount, 1u);
    IRadientAnimationClipAsset* pClip           = nullptr;
    Uint32                      NumClipsWritten = 0;
    EXPECT_EQ(Scene.GetAnimationClips(0, 1, &pClip, NumClipsWritten), RADIENT_STATUS_OK);
    EXPECT_EQ(NumClipsWritten, 1u);
    return pClip;
}

std::string WriteGLTFNodeAnimationFile(const TempDirectory& TempDir, bool AddSecondClip = false)
{
    const std::array<Float32, 2> AnimationTimes{2.f, 4.f};
    const std::array<Float32, 6> AnimationTranslations{
        1.f, 2.f, 3.f,
        5.f, 6.f, 7.f};

    std::vector<Uint8> Buffer;
    const size_t       AnimationTimeOffset        = AppendBytes(Buffer, AnimationTimes);
    const size_t       AnimationTranslationOffset = AppendBytes(Buffer, AnimationTranslations);
    WriteBinaryFile(TempDir, "node-animation.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"name": "Animated node"}],
    "animations": [)GLTF";
    auto WriteClip = [&](const char* Name) {
        GLTF << R"GLTF({
        "name": ")GLTF"
             << Name << R"GLTF(",
        "samplers": [{"input": 0, "output": 1, "interpolation": "LINEAR"}],
        "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}}]
    })GLTF";
    };
    WriteClip("Node motion");
    if (AddSecondClip)
    {
        GLTF << ',';
        WriteClip("Second clip");
    }
    GLTF << R"GLTF(],
    "buffers": [{"uri": "node-animation.bin", "byteLength": )GLTF"
         << Buffer.size() << R"GLTF(}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": )GLTF"
         << AnimationTimeOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(AnimationTimes) << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << AnimationTranslationOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(AnimationTranslations) << R"GLTF(}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [2], "max": [4]},
        {"bufferView": 1, "componentType": 5126, "count": 2, "type": "VEC3"}
    ]
})GLTF";

    return WriteGLTFFile(TempDir, "node-animation.gltf", GLTF.str().c_str());
}

std::string WriteGLTFSkinFile(const TempDirectory& TempDir)
{
    const std::array<Float32, 9> Positions{
        -0.5f, 0.f, 0.f,
        +0.5f, 0.f, 0.f,
        0.f, 1.f, 0.f};
    const std::array<Uint16, 12> Joints{
        0, 1, 0, 0,
        0, 1, 0, 0,
        0, 1, 0, 0};
    const std::array<Float32, 12> Weights{
        1.f, 0.f, 0.f, 0.f,
        0.5f, 0.5f, 0.f, 0.f,
        0.f, 1.f, 0.f, 0.f};
    const std::array<Float32, 32> InverseBindMatrices{
        1.f, 0.f, 0.f, 0.f,
        0.f, 1.f, 0.f, 0.f,
        0.f, 0.f, 1.f, 0.f,
        0.f, 0.f, 0.f, 1.f,
        2.f, 0.f, 0.f, 0.f,
        0.f, 3.f, 0.f, 0.f,
        0.f, 0.f, 4.f, 0.f,
        0.f, 0.f, 0.f, 1.f};
    const std::array<Uint16, 3>  Indices{0, 1, 2};
    const std::array<Float32, 2> AnimationTimes{1.f, 3.f};
    const std::array<Float32, 6> AnimationTranslations{
        0.f, 0.f, 3.f,
        2.f, 0.f, 3.f};

    std::vector<Uint8> Buffer;
    const size_t       PositionOffset             = AppendBytes(Buffer, Positions);
    const size_t       JointsOffset               = AppendBytes(Buffer, Joints);
    const size_t       WeightsOffset              = AppendBytes(Buffer, Weights);
    const size_t       InverseBindOffset          = AppendBytes(Buffer, InverseBindMatrices);
    const size_t       IndexOffset                = AppendBytes(Buffer, Indices);
    const size_t       AnimationTimeOffset        = AppendBytes(Buffer, AnimationTimes);
    const size_t       AnimationTranslationOffset = AppendBytes(Buffer, AnimationTranslations);
    WriteBinaryFile(TempDir, "skin.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0, 6, 5]}],
    "nodes": [
        {"name": "Root", "translation": [1, 0, 0], "children": [1]},
        {"name": "NonJointAncestor", "translation": [0, 2, 0], "children": [2]},
        {"name": "JointA", "translation": [0, 0, 3], "children": [3]},
        {"name": "JointB", "scale": [2, 3, 4]},
        {"name": "SkinnedMeshA", "mesh": 0, "skin": 0, "translation": [-1, 0, 0]},
        {"name": "SkinnedMeshB", "mesh": 0, "skin": 0},
        {"name": "SkinnedMeshParent", "translation": [0, 4, 0], "children": [4]}
    ],
    "skins": [{"name": "Character", "skeleton": 2, "joints": [2, 3], "inverseBindMatrices": 3}],
    "animations": [{
        "name": "Joint motion",
        "samplers": [{"input": 5, "output": 6, "interpolation": "LINEAR"}],
        "channels": [{"sampler": 0, "target": {"node": 2, "path": "translation"}}]
    }],
    "meshes": [{"primitives": [{
        "attributes": {"POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2},
        "indices": 4
    }]}],
    "buffers": [{"uri": "skin.bin", "byteLength": )GLTF"
         << Buffer.size() << R"GLTF(}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": )GLTF"
         << PositionOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(Positions) << R"GLTF(, "target": 34962},
        {"buffer": 0, "byteOffset": )GLTF"
         << JointsOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(Joints) << R"GLTF(, "target": 34962},
        {"buffer": 0, "byteOffset": )GLTF"
         << WeightsOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(Weights) << R"GLTF(, "target": 34962},
        {"buffer": 0, "byteOffset": )GLTF"
         << InverseBindOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(InverseBindMatrices) << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << IndexOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(Indices) << R"GLTF(, "target": 34963},
        {"buffer": 0, "byteOffset": )GLTF"
         << AnimationTimeOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(AnimationTimes) << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << AnimationTranslationOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(AnimationTranslations) << R"GLTF(}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [-0.5, 0, 0], "max": [0.5, 1, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "VEC4"},
        {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4"},
        {"bufferView": 3, "componentType": 5126, "count": 2, "type": "MAT4"},
        {"bufferView": 4, "componentType": 5123, "count": 3, "type": "SCALAR"},
        {"bufferView": 5, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [1], "max": [3]},
        {"bufferView": 6, "componentType": 5126, "count": 2, "type": "VEC3"}
    ]
})GLTF";

    return WriteGLTFFile(TempDir, "skin.gltf", GLTF.str().c_str());
}

std::string WriteGLTFMorphFile(const TempDirectory& TempDir)
{
    const std::array<Float32, 9> PositionsA{
        -1.f, 0.f, 0.f,
        0.f, 1.f, 0.f,
        1.f, 0.f, 0.f};
    const std::array<Float32, 9> PositionsB{
        -1.f, 0.f, 1.f,
        0.f, 1.f, 1.f,
        1.f, 0.f, 1.f};
    const std::array<Float32, 9> Target0A{
        0.1f, 0.f, 0.f,
        0.2f, 0.f, 0.f,
        0.3f, 0.f, 0.f};
    const std::array<Float32, 9> Target1A{
        0.f, 0.4f, 0.f,
        0.f, 0.5f, 0.f,
        0.f, 0.6f, 0.f};
    const std::array<Float32, 9> Target0B{
        1.1f, 0.f, 0.f,
        1.2f, 0.f, 0.f,
        1.3f, 0.f, 0.f};
    const std::array<Float32, 9> Target1B{
        0.f, 1.4f, 0.f,
        0.f, 1.5f, 0.f,
        0.f, 1.6f, 0.f};
    const std::array<Uint16, 3>   Indices{0, 1, 2};
    const std::array<Float32, 2>  AnimationTimes{1.f, 3.f};
    const std::array<Float32, 12> AnimationWeights{
        0.f, 0.f,
        0.f, 1.f,
        0.f, 0.f,
        0.f, 0.f,
        1.f, 0.f,
        0.f, 0.f};

    std::vector<Uint8> Buffer;
    const size_t       PositionsAOffset      = AppendBytes(Buffer, PositionsA);
    const size_t       PositionsBOffset      = AppendBytes(Buffer, PositionsB);
    const size_t       Target0AOffset        = AppendBytes(Buffer, Target0A);
    const size_t       Target1AOffset        = AppendBytes(Buffer, Target1A);
    const size_t       Target0BOffset        = AppendBytes(Buffer, Target0B);
    const size_t       Target1BOffset        = AppendBytes(Buffer, Target1B);
    const size_t       AnimationTimeOffset   = AppendBytes(Buffer, AnimationTimes);
    const size_t       AnimationWeightOffset = AppendBytes(Buffer, AnimationWeights);
    const size_t       IndicesOffset         = AppendBytes(Buffer, Indices);
    WriteBinaryFile(TempDir, "morph.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0, 1]}],
    "nodes": [
        {"name": "Mesh defaults", "mesh": 0},
        {"name": "Node overrides", "mesh": 0, "weights": [0.8, 0.2]}
    ],
    "animations": [{
        "name": "Morph weights",
        "samplers": [{"input": 7, "output": 8, "interpolation": "CUBICSPLINE"}],
        "channels": [{"sampler": 0, "target": {"node": 1, "path": "weights"}}]
    }],
    "meshes": [{
        "weights": [0.25, 0.75],
        "extras": {"targetNames": ["Smile", "Blink"]},
        "primitives": [
            {
                "attributes": {"POSITION": 0},
                "indices": 6,
                "targets": [{"POSITION": 2}, {"POSITION": 3}]
            },
            {
                "attributes": {"POSITION": 1},
                "indices": 6,
                "targets": [{"POSITION": 4}, {"POSITION": 5}]
            }
        ]
    }],
    "buffers": [{"uri": "morph.bin", "byteLength": )GLTF"
         << Buffer.size() << R"GLTF(}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": )GLTF"
         << PositionsAOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(PositionsA) << R"GLTF(, "target": 34962},
        {"buffer": 0, "byteOffset": )GLTF"
         << PositionsBOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(PositionsB) << R"GLTF(, "target": 34962},
        {"buffer": 0, "byteOffset": )GLTF"
         << Target0AOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(Target0A) << R"GLTF(, "target": 34962},
        {"buffer": 0, "byteOffset": )GLTF"
         << Target1AOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(Target1A) << R"GLTF(, "target": 34962},
        {"buffer": 0, "byteOffset": )GLTF"
         << Target0BOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(Target0B) << R"GLTF(, "target": 34962},
        {"buffer": 0, "byteOffset": )GLTF"
         << Target1BOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(Target1B) << R"GLTF(, "target": 34962},
        {"buffer": 0, "byteOffset": )GLTF"
         << IndicesOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(Indices) << R"GLTF(, "target": 34963},
        {"buffer": 0, "byteOffset": )GLTF"
         << AnimationTimeOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(AnimationTimes) << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << AnimationWeightOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(AnimationWeights) << R"GLTF(}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [-1, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3", "min": [-1, 0, 1], "max": [1, 1, 1]},
        {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC3"},
        {"bufferView": 3, "componentType": 5126, "count": 3, "type": "VEC3"},
        {"bufferView": 4, "componentType": 5126, "count": 3, "type": "VEC3"},
        {"bufferView": 5, "componentType": 5126, "count": 3, "type": "VEC3"},
        {"bufferView": 6, "componentType": 5123, "count": 3, "type": "SCALAR"},
        {"bufferView": 7, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [1], "max": [3]},
        {"bufferView": 8, "componentType": 5126, "count": 12, "type": "SCALAR"}
    ]
})GLTF";

    return WriteGLTFFile(TempDir, "morph.gltf", GLTF.str().c_str());
}

std::string WriteGLTFMalformedMorphAnimationFile(const TempDirectory& TempDir)
{
    const std::array<Float32, 9> Positions{
        0.f, 0.f, 0.f,
        1.f, 0.f, 0.f,
        0.f, 1.f, 0.f};
    const std::array<Float32, 2> AnimationTimes{0.f, 1.f};
    const std::array<Float32, 2> AnimationWeights{0.f, 1.f};
    const std::array<Uint16, 3>  Indices{0, 1, 2};

    std::vector<Uint8> Buffer;
    const size_t       PositionOffset        = AppendBytes(Buffer, Positions);
    const size_t       AnimationTimeOffset   = AppendBytes(Buffer, AnimationTimes);
    const size_t       AnimationWeightOffset = AppendBytes(Buffer, AnimationWeights);
    const size_t       IndexOffset           = AppendBytes(Buffer, Indices);
    WriteBinaryFile(TempDir, "malformed-morph-animation.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"name": "Static mesh", "mesh": 0, "translation": [2, 3, 4]}],
    "animations": [{
        "name": "Invalid morph animation",
        "samplers": [{"input": 2, "output": 3, "interpolation": "LINEAR"}],
        "channels": [{"sampler": 0, "target": {"node": 0, "path": "weights"}}]
    }],
    "meshes": [{
        "name": "Static triangle",
        "primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]
    }],
    "buffers": [{"uri": "malformed-morph-animation.bin", "byteLength": )GLTF"
         << Buffer.size() << R"GLTF(}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": )GLTF"
         << PositionOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(Positions) << R"GLTF(, "target": 34962},
        {"buffer": 0, "byteOffset": )GLTF"
         << IndexOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(Indices) << R"GLTF(, "target": 34963},
        {"buffer": 0, "byteOffset": )GLTF"
         << AnimationTimeOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(AnimationTimes) << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << AnimationWeightOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(AnimationWeights) << R"GLTF(}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"},
        {"bufferView": 2, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [0], "max": [1]},
        {"bufferView": 3, "componentType": 5126, "count": 2, "type": "SCALAR"}
    ]
})GLTF";

    return WriteGLTFFile(TempDir, "malformed-morph-animation.gltf", GLTF.str().c_str());
}

struct ImportFixture
{
    RefCntAutoPtr<IRadientEngine>            pEngine;
    RefCntAutoPtr<IRadientAssetManager>      pAssetManager;
    RefCntAutoPtr<IRadientScene>             pScene;
    RefCntAutoPtr<IRadientSceneWriter>       pWriter;
    RefCntAutoPtr<IRadientSceneImporter>     pImporter;
    RefCntAutoPtr<IRadientAnimationRegistry> pAnimationRegistry;
    RefCntAutoPtr<IThreadPool>               pThreadPool;
};

ImportFixture CreateImportFixture(IThreadPool* pThreadPool = nullptr)
{
    ImportFixture Fixture;

    RadientEngineCreateInfo EngineCI{};
    Fixture.pThreadPool  = pThreadPool != nullptr ? pThreadPool : CreateThreadPool(ThreadPoolCreateInfo{0});
    EngineCI.pThreadPool = Fixture.pThreadPool;
    EXPECT_EQ(CreateRadientEngine(EngineCI, &Fixture.pEngine), RADIENT_STATUS_OK);
    EXPECT_NE(Fixture.pEngine, nullptr);

    if (Fixture.pEngine != nullptr)
    {
        EXPECT_EQ(Fixture.pEngine->GetAssetManager(&Fixture.pAssetManager), RADIENT_STATUS_OK);
        EXPECT_NE(Fixture.pAssetManager, nullptr);

        EXPECT_EQ(Fixture.pEngine->CreateScene({}, &Fixture.pScene), RADIENT_STATUS_OK);
        EXPECT_NE(Fixture.pScene, nullptr);

        EXPECT_EQ(Fixture.pEngine->CreateAnimationRegistry(
                      Fixture.pScene, Fixture.pAnimationRegistry.GetAddressOfEmpty()),
                  RADIENT_STATUS_OK);
        EXPECT_NE(Fixture.pAnimationRegistry, nullptr);

        EXPECT_EQ(Fixture.pEngine->CreateSceneWriter(Fixture.pScene, &Fixture.pWriter), RADIENT_STATUS_OK);
        EXPECT_NE(Fixture.pWriter, nullptr);

        EXPECT_EQ(Fixture.pEngine->CreateSceneImporter(Fixture.pWriter, &Fixture.pImporter), RADIENT_STATUS_OK);
        EXPECT_NE(Fixture.pImporter, nullptr);
    }

    return Fixture;
}

RADIENT_STATUS ProcessSceneLoad(ImportFixture& Fixture, IRadientSceneAsset* pModel)
{
    if (Fixture.pAssetManager == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    return WaitForAssetLoad(pModel, *Fixture.pThreadPool);
}

RADIENT_STATUS FinishPendingSceneImports(ImportFixture& Fixture, IRadientSceneAsset* pModel)
{
    const RADIENT_STATUS LoadStatus = ProcessSceneLoad(Fixture, pModel);
    if (RADIENT_FAILED(LoadStatus) || LoadStatus == RADIENT_STATUS_PENDING)
        return LoadStatus;

    return Fixture.pImporter != nullptr ? Fixture.pImporter->ProcessPendingImports() : RADIENT_STATUS_INVALID_OPERATION;
}

struct ImportSceneResult
{
    RADIENT_STATUS                    Status = RADIENT_STATUS_INVALID_OPERATION;
    RefCntAutoPtr<IRadientSceneAsset> pModel;
    RadientEntityID                   RootEntity = InvalidRadientEntityID;
};

ImportSceneResult ImportSceneAndFinishPending(ImportFixture&                     Fixture,
                                              const RadientSceneLoadInfo&        LoadInfo,
                                              const RadientSceneInstantiateInfo& InstantiateInfo,
                                              IRadientSceneInstantiation**       ppInstantiation = nullptr)
{
    ImportSceneResult Result;
    Result.Status = Fixture.pImporter->ImportScene(LoadInfo, InstantiateInfo, &Result.pModel, Result.RootEntity, ppInstantiation);
    if (Result.Status == RADIENT_STATUS_PENDING)
        Result.Status = FinishPendingSceneImports(Fixture, Result.pModel);

    return Result;
}

std::vector<RadientEntityID> GetChildren(IRadientScene& Scene, RadientEntityID Entity)
{
    Uint32 ChildCount = 0;
    EXPECT_EQ(Scene.GetChildCount(Entity, ChildCount), RADIENT_STATUS_OK);

    std::vector<RadientEntityID> Children(ChildCount, InvalidRadientEntityID);
    if (ChildCount != 0)
    {
        Uint32 NumChildrenWritten = 0;
        EXPECT_EQ(Scene.GetChildren(Entity, 0, ChildCount, Children.data(), NumChildrenWritten), RADIENT_STATUS_OK);
        EXPECT_EQ(NumChildrenWritten, ChildCount);
    }

    return Children;
}

using AnimationEntityPairs = std::multiset<std::pair<RadientAnimationObjectID, RadientEntityID>>;

void ExpectAnimationEntityMap(const RadientSceneInstantiationState& State,
                              const RadientAnimationSchemaID&       Schema,
                              const AnimationEntityPairs&           Expected)
{
    ASSERT_NE(State.pAnimationEntityMaps, nullptr);
    for (Uint32 i = 0; i < State.AnimationEntityMapCount; ++i)
    {
        const RadientAnimationEntityMap& Map = State.pAnimationEntityMaps[i];
        if (Map.Schema != Schema)
            continue;

        ASSERT_EQ(Map.MappingCount, Expected.size());
        ASSERT_NE(Map.pObjects, nullptr);
        ASSERT_NE(Map.pEntities, nullptr);
        AnimationEntityPairs Actual;
        for (Uint32 j = 0; j < Map.MappingCount; ++j)
            Actual.emplace(Map.pObjects[j], Map.pEntities[j]);
        EXPECT_EQ(Actual, Expected);
        return;
    }
    FAIL() << "Missing animation entity map";
}

struct CapturedRenderableLight
{
    RadientEntityID       Entity = InvalidRadientEntityID;
    RadientLightComponent Light;
    Bool                  EffectiveVisible = False;
};

const CapturedRenderableLight* FindLight(const std::vector<CapturedRenderableLight>& Lights, RadientEntityID Entity)
{
    const std::vector<CapturedRenderableLight>::const_iterator It =
        std::find_if(Lights.begin(), Lights.end(),
                     [Entity](const CapturedRenderableLight& Light) {
                         return Light.Entity == Entity;
                     });

    return It != Lights.end() ? &*It : nullptr;
}

const RadientAnimationRegistryEntry* FindAnimationRegistryEntry(
    const RadientAnimationRegistryState& State,
    IRadientAnimationClipAsset*          pClip)
{
    for (Uint32 EntryIndex = 0; EntryIndex < State.EntryCount; ++EntryIndex)
    {
        if (State.pEntries[EntryIndex].pClip == pClip)
            return &State.pEntries[EntryIndex];
    }

    return nullptr;
}

TEST(RadientSceneImporterTest, ImportsNodeHierarchy)
{
    // Imports a small glTF hierarchy and verifies that Radient creates the
    // matching parent/child structure with local transforms preserved.
    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFFile(TempDir, "hierarchy.gltf",
                                               R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [
        {"name": "RootNode", "translation": [1, 2, 3], "children": [1, 2]},
        {"name": "ChildA", "translation": [4, 5, 6]},
        {"name": "ChildB", "scale": [2, 3, 4]}
    ]
})GLTF");

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pScene, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RadientSceneInstantiateInfo InstantiateInfo{};
    InstantiateInfo.Name = "Imported hierarchy";

    const ImportSceneResult ImportResult = ImportSceneAndFinishPending(Fixture, LoadInfo, InstantiateInfo);
    EXPECT_EQ(ImportResult.Status, RADIENT_STATUS_OK);
    EXPECT_NE(ImportResult.RootEntity, InvalidRadientEntityID);

    // The importer creates an explicit Radient root, with the glTF scene root
    // as its only child.
    const std::vector<RadientEntityID> RootChildren = GetChildren(*Fixture.pScene, ImportResult.RootEntity);
    ASSERT_EQ(RootChildren.size(), 1u);

    RadientEntityID Parent = InvalidRadientEntityID;
    EXPECT_EQ(Fixture.pScene->GetParent(RootChildren[0], Parent), RADIENT_STATUS_OK);
    EXPECT_EQ(Parent, ImportResult.RootEntity);

    RadientTransform Transform{};
    EXPECT_EQ(Fixture.pScene->GetLocalTransform(RootChildren[0], Transform), RADIENT_STATUS_OK);
    ExpectFloat3Near(Transform.Position, {1.f, 2.f, 3.f});
    ExpectFloat3Near(Transform.Scale, {1.f, 1.f, 1.f});

    const std::vector<RadientEntityID> Children = GetChildren(*Fixture.pScene, RootChildren[0]);
    ASSERT_EQ(Children.size(), 2u);

    // Both glTF child nodes should be attached below the imported scene root.
    EXPECT_EQ(Fixture.pScene->GetParent(Children[0], Parent), RADIENT_STATUS_OK);
    EXPECT_EQ(Parent, RootChildren[0]);
    EXPECT_EQ(Fixture.pScene->GetParent(Children[1], Parent), RADIENT_STATUS_OK);
    EXPECT_EQ(Parent, RootChildren[0]);

    EXPECT_EQ(Fixture.pScene->GetLocalTransform(Children[0], Transform), RADIENT_STATUS_OK);
    ExpectFloat3Near(Transform.Position, {4.f, 5.f, 6.f});

    EXPECT_EQ(Fixture.pScene->GetLocalTransform(Children[1], Transform), RADIENT_STATUS_OK);
    ExpectFloat3Near(Transform.Scale, {2.f, 3.f, 4.f});
}

TEST(RadientSceneImporterTest, GetAnimationClips)
{
    TempDirectory        TempDir{"RadientSceneImporterTest"};
    const std::string    GLTFPath = WriteGLTFNodeAnimationFile(TempDir, true);
    auto                 pPool    = CreateThreadPool(ThreadPoolCreateInfo{0});
    ImportFixture        Fixture  = CreateImportFixture(pPool);
    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();
    RefCntAutoPtr<IRadientSceneAsset> pModel;
    ASSERT_EQ(Fixture.pAssetManager->LoadScene(LoadInfo, &pModel), RADIENT_STATUS_PENDING);
    IRadientAnimationClipAsset* Clips[2]{};
    Uint32                      Written = 42;
    EXPECT_EQ(pModel->GetDesc().AnimationClipCount, 0u);
    EXPECT_EQ(pModel->GetAnimationClips(0, 2, Clips, Written), RADIENT_STATUS_PENDING);
    EXPECT_EQ(Written, 0u);
    ASSERT_EQ(ProcessSceneLoad(Fixture, pModel), RADIENT_STATUS_OK);
    ASSERT_EQ(pModel->GetDesc().AnimationClipCount, 2u);

    ASSERT_EQ(pModel->GetAnimationClips(0, 2, Clips, Written), RADIENT_STATUS_OK);
    ASSERT_EQ(Written, 2u);
    ASSERT_NE(Clips[0], nullptr);
    ASSERT_NE(Clips[1], nullptr);
    EXPECT_STREQ(Clips[0]->GetName(), "Node motion");
    EXPECT_STREQ(Clips[1]->GetName(), "Second clip");

    IRadientAnimationClipAsset* Page[2]{};
    ASSERT_EQ(pModel->GetAnimationClips(0, 1, Page, Written), RADIENT_STATUS_OK);
    EXPECT_EQ(Written, 1u);
    EXPECT_EQ(Page[0], Clips[0]);
    EXPECT_EQ(Page[1], nullptr);
    ASSERT_EQ(pModel->GetAnimationClips(1, 2, Page, Written), RADIENT_STATUS_OK);
    EXPECT_EQ(Written, 1u);
    EXPECT_EQ(Page[0], Clips[1]);
    EXPECT_EQ(Page[1], nullptr);
    EXPECT_EQ(pModel->GetAnimationClips(~0u, 2, Page, Written), RADIENT_STATUS_OK);
    EXPECT_EQ(Written, 0u);
    EXPECT_EQ(Page[0], Clips[1]);
    EXPECT_EQ(pModel->GetAnimationClips(0, 0, nullptr, Written), RADIENT_STATUS_OK);
    EXPECT_EQ(Written, 0u);
    Written = 42;
    EXPECT_EQ(pModel->GetAnimationClips(0, 1, nullptr, Written), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(Written, 0u);
    pPool->StopThreads();
}

TEST(RadientSceneImporterTest, ExposesUnskinnedAnimationClip)
{
    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFNodeAnimationFile(TempDir);

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    const ImportSceneResult ImportResult = ImportSceneAndFinishPending(Fixture, LoadInfo, {});
    ASSERT_EQ(ImportResult.Status, RADIENT_STATUS_OK);
    ASSERT_NE(ImportResult.pModel, nullptr);

    IRadientAnimationClipAsset* pClip = GetOnlyAnimationClip(*ImportResult.pModel);
    ASSERT_NE(pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = pClip->GetDesc();
    EXPECT_STREQ(ClipDesc.Name, "Node motion");
    EXPECT_FLOAT_EQ(ClipDesc.Duration, 2.f);
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    EXPECT_EQ(ClipDesc.pTargets[0].Schema, RadientNodeAnimationSchemaID);
    EXPECT_EQ(ClipDesc.pTargets[0].Object, 0u);
    ASSERT_EQ(ClipDesc.ChannelCount, 1u);
    EXPECT_STREQ(ClipDesc.pChannels[0].Property, RadientNodeTranslationPropertyName);
}

TEST(RadientSceneImporterTest, MapsSharedAnimationTargetsOncePerSceneInstance)
{
    TempDirectory        TempDir{"RadientSceneImporterTest"};
    const std::string    GLTFPath = WriteGLTFNodeAnimationFile(TempDir, true);
    ImportFixture        Fixture  = CreateImportFixture();
    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    // Both clips target the same node. The mapping is independent of clip registration.
    RadientSceneInstantiateInfo InstantiateInfo{};
    InstantiateInfo.pAnimationRegistry = Fixture.pAnimationRegistry;
    RefCntAutoPtr<IRadientSceneInstantiation> pFirst;
    const ImportSceneResult                   First = ImportSceneAndFinishPending(Fixture, LoadInfo, InstantiateInfo, &pFirst);
    ASSERT_EQ(First.Status, RADIENT_STATUS_OK);
    ASSERT_NE(pFirst, nullptr);
    ASSERT_EQ(Fixture.pAnimationRegistry->GetState().EntryCount, 2u);
    const auto FirstNodes = GetChildren(*Fixture.pScene, First.RootEntity);
    ASSERT_EQ(FirstNodes.size(), 1u);
    RadientSceneInstantiationState FirstState;
    ASSERT_EQ(pFirst->GetState(FirstState), RADIENT_STATUS_OK);
    EXPECT_EQ(FirstState.RootEntity, First.RootEntity);
    ASSERT_EQ(FirstState.AnimationEntityMapCount, 1u);

    RefCntAutoPtr<IRadientSceneInstantiation> pSecond;
    RadientEntityID                           SecondRoot = InvalidRadientEntityID;
    ASSERT_EQ(Fixture.pImporter->InstantiateScene(First.pModel, {}, SecondRoot, &pSecond), RADIENT_STATUS_OK);
    ASSERT_NE(pSecond, nullptr);
    const auto SecondNodes = GetChildren(*Fixture.pScene, SecondRoot);
    ASSERT_EQ(SecondNodes.size(), 1u);
    ASSERT_NE(FirstNodes[0], SecondNodes[0]);

    // A completed snapshot outlives the importer and retains the original IDs after edits.
    Fixture.pImporter.Release();
    ASSERT_EQ(Fixture.pWriter->DestroyEntity(SecondRoot), RADIENT_STATUS_OK);
    RadientSceneInstantiationState SecondState;
    ASSERT_EQ(pSecond->GetState(SecondState), RADIENT_STATUS_OK);
    EXPECT_EQ(SecondState.RootEntity, SecondRoot);
    ASSERT_EQ(SecondState.AnimationEntityMapCount, 1u);
    ExpectAnimationEntityMap(SecondState, RadientNodeAnimationSchemaID, {{0, SecondNodes[0]}});
    ExpectAnimationEntityMap(FirstState, RadientNodeAnimationSchemaID, {{0, FirstNodes[0]}});
}

TEST(RadientSceneImporterTest, RegistersAndEvaluatesUnskinnedRootNodeAnimation)
{
    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFNodeAnimationFile(TempDir);

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pScene, nullptr);
    ASSERT_NE(Fixture.pWriter, nullptr);
    ASSERT_NE(Fixture.pAnimationRegistry, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RadientSceneInstantiateInfo InstantiateInfo{};
    InstantiateInfo.Name                     = "Animated scene instance";
    InstantiateInfo.RootTransform.Position.x = 10.f;
    InstantiateInfo.pAnimationRegistry       = Fixture.pAnimationRegistry;

    const ImportSceneResult ImportResult = ImportSceneAndFinishPending(Fixture, LoadInfo, InstantiateInfo);
    ASSERT_EQ(ImportResult.Status, RADIENT_STATUS_OK);
    ASSERT_NE(ImportResult.pModel, nullptr);
    ASSERT_NE(ImportResult.RootEntity, InvalidRadientEntityID);
    ASSERT_EQ(Fixture.pWriter->CommitChanges(), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientAnimationClipAsset> pClip{GetOnlyAnimationClip(*ImportResult.pModel)};
    ASSERT_NE(pClip, nullptr);

    const std::vector<RadientEntityID> Nodes = GetChildren(*Fixture.pScene, ImportResult.RootEntity);
    ASSERT_EQ(Nodes.size(), 1u);
    const RadientEntityID AnimatedNode = Nodes[0];

    RadientTransform Transform{};
    ASSERT_EQ(Fixture.pScene->GetLocalTransform(ImportResult.RootEntity, Transform), RADIENT_STATUS_OK);
    ExpectFloat3Near(Transform.Position, {10.f, 0.f, 0.f});
    ASSERT_EQ(Fixture.pScene->GetLocalTransform(AnimatedNode, Transform), RADIENT_STATUS_OK);
    ExpectFloat3Near(Transform.Position, {0.f, 0.f, 0.f});

    const RadientAnimationRegistryEntry* pRegistryEntry = FindAnimationRegistryEntry(
        Fixture.pAnimationRegistry->GetState(), pClip);
    ASSERT_NE(pRegistryEntry, nullptr);
    ASSERT_EQ(pRegistryEntry->BindingCount, 1u);
    ASSERT_NE(pRegistryEntry->ppBindings, nullptr);
    ASSERT_NE(pRegistryEntry->ppBindings[0], nullptr);
    EXPECT_EQ(pRegistryEntry->ppBindings[0]->GetClip(), pClip);

    RadientAnimationEvaluateInfo EvaluateInfo{};
    EvaluateInfo.Time = 1.f;
    ASSERT_EQ(pRegistryEntry->ppBindings[0]->Evaluate(EvaluateInfo), RADIENT_STATUS_OK);

    // The clip targets source node zero, which is the child below Radient's
    // synthetic instance root. The instance transform must remain independent.
    ASSERT_EQ(Fixture.pScene->GetLocalTransform(ImportResult.RootEntity, Transform), RADIENT_STATUS_OK);
    ExpectFloat3Near(Transform.Position, {10.f, 0.f, 0.f});
    ASSERT_EQ(Fixture.pScene->GetLocalTransform(AnimatedNode, Transform), RADIENT_STATUS_OK);
    ExpectFloat3Near(Transform.Position, {3.f, 4.f, 5.f});
    ExpectQuaternionNear(Transform.Rotation, RadientQuaternion{});
    ExpectFloat3Near(Transform.Scale, {1.f, 1.f, 1.f});

    RadientTransform ExpectedWorldTransform{};
    ExpectedWorldTransform.Position = {13.f, 4.f, 5.f};
    RadientMatrix4x4 WorldMatrix;
    ASSERT_EQ(Fixture.pScene->GetCachedWorldMatrix(AnimatedNode, WorldMatrix), RADIENT_STATUS_OK);
    ExpectMatrixNear(WorldMatrix, RadientMath::TransformToMatrix(ExpectedWorldTransform));
}

TEST(RadientSceneImporterTest, ImportsMorphTargetsAndNodeWeights)
{
    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFMorphFile(TempDir);

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pScene, nullptr);
    ASSERT_NE(Fixture.pWriter, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RadientSceneInstantiateInfo InstantiateInfo{};
    InstantiateInfo.Name = "Imported morph targets";

    RefCntAutoPtr<IRadientSceneInstantiation> pInstantiation;
    const ImportSceneResult                   ImportResult = ImportSceneAndFinishPending(Fixture, LoadInfo, InstantiateInfo, &pInstantiation);
    ASSERT_EQ(ImportResult.Status, RADIENT_STATUS_OK);
    ASSERT_EQ(Fixture.pWriter->CommitChanges(), RADIENT_STATUS_OK);

    const std::vector<RadientEntityID> Nodes = GetChildren(*Fixture.pScene, ImportResult.RootEntity);
    ASSERT_EQ(Nodes.size(), 2u);

    // Only node 1 is animated, but both nodes have their own morph weights.
    ASSERT_NE(pInstantiation, nullptr);
    RadientSceneInstantiationState State;
    ASSERT_EQ(pInstantiation->GetState(State), RADIENT_STATUS_OK);
    ASSERT_EQ(State.AnimationEntityMapCount, 2u);
    ExpectAnimationEntityMap(State, RadientNodeAnimationSchemaID, {{0, Nodes[0]}, {1, Nodes[1]}});
    ExpectAnimationEntityMap(State, RadientMorphWeightsAnimationSchemaID, {{0, Nodes[0]}, {1, Nodes[1]}});

    RadientMorphComponent DefaultMorph{};
    RadientMorphComponent OverrideMorph{};
    ASSERT_EQ(Fixture.pScene->GetMorph(Nodes[0], DefaultMorph), RADIENT_STATUS_OK);
    ASSERT_EQ(Fixture.pScene->GetMorph(Nodes[1], OverrideMorph), RADIENT_STATUS_OK);
    ASSERT_NE(DefaultMorph.pWeights, nullptr);
    ASSERT_NE(OverrideMorph.pWeights, nullptr);
    EXPECT_NE(DefaultMorph.pWeights, OverrideMorph.pWeights);
    ASSERT_EQ(DefaultMorph.pWeights->GetWeightCount(), 2u);
    ASSERT_EQ(OverrideMorph.pWeights->GetWeightCount(), 2u);
    ASSERT_NE(DefaultMorph.pWeights->GetWeights(), nullptr);
    ASSERT_NE(OverrideMorph.pWeights->GetWeights(), nullptr);
    EXPECT_FLOAT_EQ(DefaultMorph.pWeights->GetWeights()[0], 0.25f);
    EXPECT_FLOAT_EQ(DefaultMorph.pWeights->GetWeights()[1], 0.75f);
    EXPECT_FLOAT_EQ(OverrideMorph.pWeights->GetWeights()[0], 0.8f);
    EXPECT_FLOAT_EQ(OverrideMorph.pWeights->GetWeights()[1], 0.2f);

    IRadientMeshAsset* const pMesh = DefaultMorph.pWeights->GetMesh();
    ASSERT_NE(pMesh, nullptr);
    EXPECT_EQ(OverrideMorph.pWeights->GetMesh(), pMesh);

    const RadientMeshAssetDesc& MeshDesc = pMesh->GetDesc();
    ASSERT_EQ(MeshDesc.MorphTargetCount, 2u);
    ASSERT_NE(MeshDesc.pMorphTargets, nullptr);
    EXPECT_STREQ(MeshDesc.pMorphTargets[0].Name, "Smile");
    EXPECT_STREQ(MeshDesc.pMorphTargets[1].Name, "Blink");
    EXPECT_FLOAT_EQ(MeshDesc.pMorphTargets[0].DefaultWeight, 0.25f);
    EXPECT_FLOAT_EQ(MeshDesc.pMorphTargets[1].DefaultWeight, 0.75f);

    const RadientDrawableMeshResolveResult DrawableResult =
        RadientMeshAssetManager::GetDrawableMesh(pMesh, false);
    ASSERT_EQ(DrawableResult.Status, RADIENT_STATUS_OK);
    ASSERT_NE(DrawableResult.pMesh, nullptr);
    ASSERT_EQ(DrawableResult.pMesh->Geometries.size(), 2u);
    for (const RadientDrawableMeshGeometry& Geometry : DrawableResult.pMesh->Geometries)
    {
        ASSERT_NE(Geometry.pMorphTargetData, nullptr);
        EXPECT_EQ(Geometry.pMorphTargetData->GetVertexCount(), 3u);
        EXPECT_EQ(Geometry.pMorphTargetData->GetDataSize(), 2u * 3u * 3u * sizeof(Float32));
    }
    EXPECT_NE(DrawableResult.pMesh->Geometries[0].pMorphTargetData,
              DrawableResult.pMesh->Geometries[1].pMorphTargetData);

    for (Uint32 TargetIndex = 0; TargetIndex < MeshDesc.MorphTargetCount; ++TargetIndex)
    {
        const RadientMorphTargetDesc& Target = MeshDesc.pMorphTargets[TargetIndex];
        ASSERT_EQ(Target.AttributeCount, 1u);
        ASSERT_NE(Target.pAttributes, nullptr);
        EXPECT_STREQ(Target.pAttributes[0].Semantic, RadientMorphTargetPositionSemantic);
        EXPECT_EQ(Target.pAttributes[0].ComponentCount, 3u);
    }
}

TEST(RadientSceneImporterTest, RegistersAndEvaluatesMorphAnimationPerSceneInstance)
{
    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFMorphFile(TempDir);

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pScene, nullptr);
    ASSERT_NE(Fixture.pWriter, nullptr);
    ASSERT_NE(Fixture.pAnimationRegistry, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RadientSceneInstantiateInfo FirstInstantiateInfo{};
    FirstInstantiateInfo.Name               = "First morph instance";
    FirstInstantiateInfo.pAnimationRegistry = Fixture.pAnimationRegistry;

    const ImportSceneResult FirstImport = ImportSceneAndFinishPending(Fixture, LoadInfo, FirstInstantiateInfo);
    ASSERT_EQ(FirstImport.Status, RADIENT_STATUS_OK);
    ASSERT_NE(FirstImport.pModel, nullptr);
    ASSERT_NE(FirstImport.RootEntity, InvalidRadientEntityID);
    ASSERT_EQ(Fixture.pWriter->CommitChanges(), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientAnimationClipAsset> pClip{GetOnlyAnimationClip(*FirstImport.pModel)};
    ASSERT_NE(pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = pClip->GetDesc();
    ASSERT_EQ(ClipDesc.SamplerCount, 1u);
    EXPECT_EQ(ClipDesc.pSamplers[0].Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT);
    EXPECT_EQ(ClipDesc.pSamplers[0].Value.ArraySize, 2u);
    EXPECT_EQ(ClipDesc.pSamplers[0].Interpolation, RADIENT_ANIMATION_INTERPOLATION_CUBIC_SPLINE);

    const std::vector<RadientEntityID> FirstNodes = GetChildren(*Fixture.pScene, FirstImport.RootEntity);
    ASSERT_EQ(FirstNodes.size(), 2u);

    RadientMorphComponent FirstMorph{};
    ASSERT_EQ(Fixture.pScene->GetMorph(FirstNodes[1], FirstMorph), RADIENT_STATUS_OK);
    ASSERT_NE(FirstMorph.pWeights, nullptr);
    ASSERT_EQ(FirstMorph.pWeights->GetWeightCount(), 2u);
    ASSERT_NE(FirstMorph.pWeights->GetWeights(), nullptr);
    EXPECT_FLOAT_EQ(FirstMorph.pWeights->GetWeights()[0], 0.8f);
    EXPECT_FLOAT_EQ(FirstMorph.pWeights->GetWeights()[1], 0.2f);

    const RadientAnimationRegistryEntry* pRegistryEntry = FindAnimationRegistryEntry(
        Fixture.pAnimationRegistry->GetState(), pClip);
    ASSERT_NE(pRegistryEntry, nullptr);
    ASSERT_EQ(pRegistryEntry->BindingCount, 1u);
    ASSERT_NE(pRegistryEntry->ppBindings[0], nullptr);

    const Uint64                 FirstVersion = FirstMorph.pWeights->GetVersion();
    RadientAnimationEvaluateInfo EvaluateInfo{};
    EvaluateInfo.Time = 1.f;
    ASSERT_EQ(pRegistryEntry->ppBindings[0]->Evaluate(EvaluateInfo), RADIENT_STATUS_OK);
    EXPECT_FLOAT_EQ(FirstMorph.pWeights->GetWeights()[0], 0.5f);
    EXPECT_FLOAT_EQ(FirstMorph.pWeights->GetWeights()[1], 0.5f);
    EXPECT_EQ(FirstMorph.pWeights->GetVersion(), FirstVersion + 1u);

    RadientSceneInstantiateInfo SecondInstantiateInfo{};
    SecondInstantiateInfo.Name               = "Second morph instance";
    SecondInstantiateInfo.pAnimationRegistry = Fixture.pAnimationRegistry;
    RadientEntityID SecondRoot               = InvalidRadientEntityID;
    ASSERT_EQ(Fixture.pImporter->InstantiateScene(FirstImport.pModel, SecondInstantiateInfo, SecondRoot),
              RADIENT_STATUS_OK);
    ASSERT_NE(SecondRoot, InvalidRadientEntityID);
    ASSERT_EQ(Fixture.pWriter->CommitChanges(), RADIENT_STATUS_OK);

    const std::vector<RadientEntityID> SecondNodes = GetChildren(*Fixture.pScene, SecondRoot);
    ASSERT_EQ(SecondNodes.size(), 2u);

    RadientMorphComponent SecondMorph{};
    ASSERT_EQ(Fixture.pScene->GetMorph(SecondNodes[1], SecondMorph), RADIENT_STATUS_OK);
    ASSERT_NE(SecondMorph.pWeights, nullptr);
    EXPECT_NE(SecondMorph.pWeights, FirstMorph.pWeights);
    ASSERT_EQ(SecondMorph.pWeights->GetWeightCount(), 2u);
    ASSERT_NE(SecondMorph.pWeights->GetWeights(), nullptr);
    EXPECT_FLOAT_EQ(SecondMorph.pWeights->GetWeights()[0], 0.8f);
    EXPECT_FLOAT_EQ(SecondMorph.pWeights->GetWeights()[1], 0.2f);

    pRegistryEntry = FindAnimationRegistryEntry(Fixture.pAnimationRegistry->GetState(), pClip);
    ASSERT_NE(pRegistryEntry, nullptr);
    ASSERT_EQ(pRegistryEntry->BindingCount, 2u);
    ASSERT_NE(pRegistryEntry->ppBindings[0], nullptr);
    ASSERT_NE(pRegistryEntry->ppBindings[1], nullptr);
    EXPECT_NE(pRegistryEntry->ppBindings[0], pRegistryEntry->ppBindings[1]);

    EvaluateInfo.Time = 2.f;
    for (Uint32 BindingIndex = 0; BindingIndex < pRegistryEntry->BindingCount; ++BindingIndex)
    {
        ASSERT_EQ(pRegistryEntry->ppBindings[BindingIndex]->Evaluate(EvaluateInfo), RADIENT_STATUS_OK);
    }

    EXPECT_FLOAT_EQ(FirstMorph.pWeights->GetWeights()[0], 1.f);
    EXPECT_FLOAT_EQ(FirstMorph.pWeights->GetWeights()[1], 0.f);
    EXPECT_FLOAT_EQ(SecondMorph.pWeights->GetWeights()[0], 1.f);
    EXPECT_FLOAT_EQ(SecondMorph.pWeights->GetWeights()[1], 0.f);
}

TEST(RadientSceneImporterTest, MalformedMorphAnimationLeavesSceneStatic)
{
    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFMalformedMorphAnimationFile(TempDir);

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pScene, nullptr);
    ASSERT_NE(Fixture.pWriter, nullptr);
    ASSERT_NE(Fixture.pAnimationRegistry, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RadientSceneInstantiateInfo InstantiateInfo{};
    InstantiateInfo.Name               = "Static fallback";
    InstantiateInfo.pAnimationRegistry = Fixture.pAnimationRegistry;

    const ImportSceneResult ImportResult = ImportSceneAndFinishPending(Fixture, LoadInfo, InstantiateInfo);
    ASSERT_EQ(ImportResult.Status, RADIENT_STATUS_OK);
    ASSERT_NE(ImportResult.pModel, nullptr);
    ASSERT_NE(ImportResult.RootEntity, InvalidRadientEntityID);
    EXPECT_EQ(ImportResult.pModel->GetDesc().AnimationClipCount, 0u);
    ASSERT_EQ(Fixture.pWriter->CommitChanges(), RADIENT_STATUS_OK);

    const std::vector<RadientEntityID> Nodes = GetChildren(*Fixture.pScene, ImportResult.RootEntity);
    ASSERT_EQ(Nodes.size(), 1u);

    RadientTransform Transform{};
    ASSERT_EQ(Fixture.pScene->GetLocalTransform(Nodes[0], Transform), RADIENT_STATUS_OK);
    ExpectFloat3Near(Transform.Position, {2.f, 3.f, 4.f});

    Bool HasComponent = False;
    ASSERT_EQ(Fixture.pScene->HasComponent(Nodes[0], RADIENT_COMPONENT_TYPE_MESH, HasComponent),
              RADIENT_STATUS_OK);
    EXPECT_EQ(HasComponent, True);
    ASSERT_EQ(Fixture.pScene->HasComponent(Nodes[0], RADIENT_COMPONENT_TYPE_MESH_RENDERER, HasComponent),
              RADIENT_STATUS_OK);
    EXPECT_EQ(HasComponent, True);
    ASSERT_EQ(Fixture.pScene->HasComponent(Nodes[0], RADIENT_COMPONENT_TYPE_MORPH, HasComponent),
              RADIENT_STATUS_OK);
    EXPECT_EQ(HasComponent, False);

    const RadientAnimationRegistryState& RegistryState = Fixture.pAnimationRegistry->GetState();
    EXPECT_EQ(RegistryState.EntryCount, 0u);
}

TEST(RadientSceneImporterTest, UsesExplicitSceneIndex)
{
    // Verifies that import uses glTF's default scene unless the caller
    // explicitly requests a scene index.
    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFFile(TempDir, "scene_index.gltf",
                                               R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 1,
    "scenes": [
        {"nodes": [0]},
        {"nodes": [1]},
        {}
    ],
    "nodes": [
        {"name": "Scene0Node", "translation": [1, 0, 0]},
        {"name": "DefaultSceneNode", "translation": [2, 0, 0]}
    ]
})GLTF");

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pScene, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RadientSceneInstantiateInfo InstantiateInfo{};
    InstantiateInfo.Name = "Default scene";

    RefCntAutoPtr<IRadientSceneInstantiation> pDefault;
    const ImportSceneResult                   DefaultImport = ImportSceneAndFinishPending(Fixture, LoadInfo, InstantiateInfo, &pDefault);
    EXPECT_EQ(DefaultImport.Status, RADIENT_STATUS_OK);

    std::vector<RadientEntityID> RootChildren = GetChildren(*Fixture.pScene, DefaultImport.RootEntity);
    ASSERT_EQ(RootChildren.size(), 1u);
    ASSERT_NE(pDefault, nullptr);
    RadientSceneInstantiationState State;
    ASSERT_EQ(pDefault->GetState(State), RADIENT_STATUS_OK);
    EXPECT_EQ(State.SceneIndex, 1u);
    ASSERT_EQ(State.AnimationEntityMapCount, 1u);
    ExpectAnimationEntityMap(State, RadientNodeAnimationSchemaID, {{1, RootChildren[0]}});

    RadientTransform Transform{};
    EXPECT_EQ(Fixture.pScene->GetLocalTransform(RootChildren[0], Transform), RADIENT_STATUS_OK);
    // No explicit index means the glTF default scene, scene 1, is imported.
    ExpectFloat3Near(Transform.Position, {2.f, 0.f, 0.f});

    InstantiateInfo.Name       = "Explicit scene 0";
    InstantiateInfo.SceneIndex = 0;

    RefCntAutoPtr<IRadientSceneInstantiation> pExplicit;
    const ImportSceneResult                   ExplicitImport = ImportSceneAndFinishPending(Fixture, LoadInfo, InstantiateInfo, &pExplicit);
    EXPECT_EQ(ExplicitImport.Status, RADIENT_STATUS_OK);

    RootChildren = GetChildren(*Fixture.pScene, ExplicitImport.RootEntity);
    ASSERT_EQ(RootChildren.size(), 1u);
    ASSERT_NE(pExplicit, nullptr);
    ASSERT_EQ(pExplicit->GetState(State), RADIENT_STATUS_OK);
    EXPECT_EQ(State.SceneIndex, 0u);
    ASSERT_EQ(State.AnimationEntityMapCount, 1u);
    ExpectAnimationEntityMap(State, RadientNodeAnimationSchemaID, {{0, RootChildren[0]}});

    EXPECT_EQ(Fixture.pScene->GetLocalTransform(RootChildren[0], Transform), RADIENT_STATUS_OK);
    // Requesting scene 0 should instantiate the alternate root node.
    ExpectFloat3Near(Transform.Position, {1.f, 0.f, 0.f});

    // An empty scene has a root and a resolved index, but no authored objects.
    InstantiateInfo.Name       = "Empty scene";
    InstantiateInfo.SceneIndex = 2;
    RefCntAutoPtr<IRadientSceneInstantiation> pEmpty;
    RadientEntityID                           EmptyRoot = InvalidRadientEntityID;
    ASSERT_EQ(Fixture.pImporter->InstantiateScene(DefaultImport.pModel, InstantiateInfo, EmptyRoot, &pEmpty), RADIENT_STATUS_OK);
    ASSERT_NE(pEmpty, nullptr);
    ASSERT_EQ(pEmpty->GetState(State), RADIENT_STATUS_OK);
    EXPECT_EQ(State.RootEntity, EmptyRoot);
    EXPECT_EQ(State.SceneIndex, 2u);
    EXPECT_EQ(State.AnimationEntityMapCount, 0u);
    EXPECT_EQ(State.pAnimationEntityMaps, nullptr);

    InstantiateInfo.Name         = "Invalid scene";
    InstantiateInfo.SceneIndex   = 3;
    RadientEntityID ImportedRoot = InvalidRadientEntityID;

    // Immediate failure must not publish a root or an instantiation object.
    RefCntAutoPtr<IRadientSceneInstantiation> pInvalidInstantiation;
    EXPECT_EQ(Fixture.pImporter->InstantiateScene(DefaultImport.pModel, InstantiateInfo, ImportedRoot, &pInvalidInstantiation),
              RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(ImportedRoot, InvalidRadientEntityID);
    EXPECT_EQ(pInvalidInstantiation, nullptr);
}

TEST(RadientSceneImporterTest, InstantiateSceneUsesCachedModel)
{
    // Loads a glTF once, removes the file, then instantiates from the cached
    // in-memory model to prove instantiation does not re-read the source URI.
    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFFile(TempDir, "cached_model.gltf",
                                               R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"name": "CachedNode"}]
})GLTF");

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pAssetManager, nullptr);
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pScene, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RefCntAutoPtr<IRadientSceneAsset> pModel;
    const RADIENT_STATUS              LoadStatus = Fixture.pAssetManager->LoadScene(LoadInfo, &pModel);
    ASSERT_TRUE(LoadStatus == RADIENT_STATUS_OK || LoadStatus == RADIENT_STATUS_PENDING);
    ASSERT_NE(pModel, nullptr);
    ASSERT_NE(pModel->GetReference().URI, nullptr);
    ASSERT_EQ(ProcessSceneLoad(Fixture, pModel), RADIENT_STATUS_OK);

    EXPECT_EQ(std::remove(GLTFPath.c_str()), 0);

    // The cached model should still be available after the source file is gone.
    RadientEntityID RootEntity = InvalidRadientEntityID;
    EXPECT_EQ(Fixture.pImporter->InstantiateScene(pModel, {}, RootEntity), RADIENT_STATUS_OK);
    ASSERT_NE(RootEntity, InvalidRadientEntityID);

    const std::vector<RadientEntityID> RootChildren = GetChildren(*Fixture.pScene, RootEntity);
    ASSERT_EQ(RootChildren.size(), 1u);
}

void ExpectUnpopulatedInstantiation(IRadientSceneInstantiation& Instantiation,
                                    RADIENT_STATUS              Status,
                                    RadientEntityID             RootEntity = InvalidRadientEntityID)
{
    // Reusing caller storage must not leave fields from a previous snapshot.
    RadientAnimationEntityMap      PreviousMap{};
    RadientSceneInstantiationState State{42, 3, &PreviousMap, 1};
    EXPECT_EQ(Instantiation.GetState(State), Status);
    EXPECT_EQ(State.RootEntity, RootEntity);
    EXPECT_EQ(State.SceneIndex, InvalidRadientSceneIndex);
    EXPECT_EQ(State.pAnimationEntityMaps, nullptr);
    EXPECT_EQ(State.AnimationEntityMapCount, 0u);
}

TEST(RadientSceneImporterTest, InstantiateSceneReportsPendingWhileModelLoads)
{
    // Uses a stopped thread pool so LoadScene can enter the pending state and
    // InstantiateScene can create a placeholder root without blocking.
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFFile(TempDir, "pending.gltf",
                                               R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"name": "Pending Child"}]
})GLTF");

    ImportFixture Fixture = CreateImportFixture(pThreadPool);
    ASSERT_NE(Fixture.pAssetManager, nullptr);
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pScene, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RefCntAutoPtr<IRadientSceneAsset> pModel;
    EXPECT_EQ(Fixture.pAssetManager->LoadScene(LoadInfo, &pModel), RADIENT_STATUS_PENDING);
    ASSERT_NE(pModel, nullptr);
    ASSERT_NE(pModel->GetReference().URI, nullptr);

    RefCntAutoPtr<IRadientSceneInstantiation> pInstantiation;
    RadientEntityID                           RootEntity = InvalidRadientEntityID;
    ASSERT_EQ(Fixture.pImporter->InstantiateScene(pModel, {}, RootEntity, &pInstantiation), RADIENT_STATUS_PENDING);
    ASSERT_NE(RootEntity, InvalidRadientEntityID);
    ASSERT_NE(pInstantiation, nullptr);
    ExpectUnpopulatedInstantiation(*pInstantiation, RADIENT_STATUS_PENDING, RootEntity);

    // Pending imports should expose an empty root until the model load completes.
    std::vector<RadientEntityID> RootChildren = GetChildren(*Fixture.pScene, RootEntity);
    EXPECT_TRUE(RootChildren.empty());

    // Loading the asset alone must not publish the maps. Poll from another
    // thread while the writer populates the scene and publishes the result.
    ASSERT_EQ(ProcessSceneLoad(Fixture, pModel), RADIENT_STATUS_OK);
    ExpectUnpopulatedInstantiation(*pInstantiation, RADIENT_STATUS_PENDING, RootEntity);
    Threading::Signal              ReaderStarted;
    Threading::Signal              Processed;
    RadientSceneInstantiationState State{};
    RADIENT_STATUS                 Status = RADIENT_STATUS_PENDING;
    std::thread                    Reader{[&] {
        ReaderStarted.Trigger();
        for (;;)
        {
            const bool FinalRead = Processed.IsTriggered();
            Status               = pInstantiation->GetState(State);
            if (FinalRead || Status != RADIENT_STATUS_PENDING ||
                State.RootEntity != RootEntity || State.SceneIndex != InvalidRadientSceneIndex ||
                State.pAnimationEntityMaps != nullptr || State.AnimationEntityMapCount != 0)
                break;
        }
    }};
    ReaderStarted.Wait();
    EXPECT_EQ(Fixture.pImporter->ProcessPendingImports(), RADIENT_STATUS_OK);
    Processed.Trigger();
    Reader.join();

    RootChildren = GetChildren(*Fixture.pScene, RootEntity);
    ASSERT_EQ(RootChildren.size(), 1u);
    ASSERT_EQ(Status, RADIENT_STATUS_OK);
    EXPECT_EQ(State.RootEntity, RootEntity);
    EXPECT_EQ(State.SceneIndex, 0u);
    ASSERT_EQ(State.AnimationEntityMapCount, 1u);
    ExpectAnimationEntityMap(State, RadientNodeAnimationSchemaID, {{0, RootChildren[0]}});

    pThreadPool->StopThreads();
}

TEST(RadientSceneImporterTest, PendingGLTFImportDestroysRootWhenSceneIndexIsInvalid)
{
    // If a pending import later resolves to an invalid scene index, the
    // placeholder root must be removed instead of leaving a dead import shell.
    RefCntAutoPtr<IThreadPool> pThreadPool = CreateThreadPool(ThreadPoolCreateInfo{0});
    ASSERT_NE(pThreadPool, nullptr);

    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFFile(TempDir, "pending_invalid_scene.gltf",
                                               R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"name": "Pending Child"}]
})GLTF");

    ImportFixture Fixture = CreateImportFixture(pThreadPool);
    ASSERT_NE(Fixture.pAssetManager, nullptr);
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pScene, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RefCntAutoPtr<IRadientSceneAsset> pModel;
    EXPECT_EQ(Fixture.pAssetManager->LoadScene(LoadInfo, &pModel), RADIENT_STATUS_PENDING);
    ASSERT_NE(pModel, nullptr);
    ASSERT_NE(pModel->GetReference().URI, nullptr);

    RadientSceneInstantiateInfo InstantiateInfo{};
    InstantiateInfo.SceneIndex = 1;

    RefCntAutoPtr<IRadientSceneInstantiation> pInstantiation;
    RadientEntityID                           RootEntity = InvalidRadientEntityID;
    ASSERT_EQ(Fixture.pImporter->InstantiateScene(pModel, InstantiateInfo, RootEntity, &pInstantiation), RADIENT_STATUS_PENDING);
    ASSERT_NE(pInstantiation, nullptr);
    ASSERT_NE(RootEntity, InvalidRadientEntityID);
    EXPECT_EQ(Fixture.pScene->IsEntityAlive(RootEntity), RADIENT_STATUS_OK);

    // The same load also serves a valid request. Its snapshot must report its
    // own outcome even though ProcessPendingImports reports the first error.
    RefCntAutoPtr<IRadientSceneInstantiation> pValid;
    RadientEntityID                           ValidRoot = InvalidRadientEntityID;
    ASSERT_EQ(Fixture.pImporter->InstantiateScene(pModel, {}, ValidRoot, &pValid), RADIENT_STATUS_PENDING);
    ASSERT_NE(pValid, nullptr);

    ASSERT_EQ(ProcessSceneLoad(Fixture, pModel), RADIENT_STATUS_OK);
    EXPECT_EQ(Fixture.pImporter->ProcessPendingImports(), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(Fixture.pScene->IsEntityAlive(RootEntity), RADIENT_STATUS_NOT_FOUND);
    ExpectUnpopulatedInstantiation(*pInstantiation, RADIENT_STATUS_INVALID_ARGUMENT);

    RadientSceneInstantiationState State;
    ASSERT_EQ(pValid->GetState(State), RADIENT_STATUS_OK);
    EXPECT_EQ(State.RootEntity, ValidRoot);
    const auto Nodes = GetChildren(*Fixture.pScene, ValidRoot);
    ASSERT_EQ(Nodes.size(), 1u);
    ExpectAnimationEntityMap(State, RadientNodeAnimationSchemaID, {{0, Nodes[0]}});

    pThreadPool->StopThreads();
}

TEST(RadientSceneImporterTest, DestroyingImporterCancelsPendingInstantiation)
{
    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFNodeAnimationFile(TempDir);
    ImportFixture     Fixture  = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);

    RefCntAutoPtr<IRadientSceneAsset>         pModel;
    RefCntAutoPtr<IRadientSceneInstantiation> pInstantiation;
    RadientEntityID                           RootEntity = InvalidRadientEntityID;
    ASSERT_EQ(Fixture.pImporter->ImportScene({GLTFPath.c_str()}, {}, &pModel, RootEntity, &pInstantiation),
              RADIENT_STATUS_PENDING);
    ASSERT_NE(pModel, nullptr);
    ASSERT_NE(pInstantiation, nullptr);
    ASSERT_NE(RootEntity, InvalidRadientEntityID);
    ExpectUnpopulatedInstantiation(*pInstantiation, RADIENT_STATUS_PENDING, RootEntity);

    Fixture.pImporter.Release();
    ExpectUnpopulatedInstantiation(*pInstantiation, RADIENT_STATUS_CANCELLED);
    ASSERT_EQ(ProcessSceneLoad(Fixture, pModel), RADIENT_STATUS_OK);
    ExpectUnpopulatedInstantiation(*pInstantiation, RADIENT_STATUS_CANCELLED);
}

TEST(RadientSceneImporterTest, ImportsCameras)
{
    // Imports perspective and orthographic glTF cameras and verifies their
    // Radient camera parameters are converted correctly.
    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFFile(TempDir, "camera.gltf",
                                               R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0, 1]}],
    "cameras": [
        {"name": "Perspective", "type": "perspective", "perspective": {"aspectRatio": 1.5, "yfov": 0.7, "znear": 0.2, "zfar": 250.0}},
        {"name": "Orthographic", "type": "orthographic", "orthographic": {"xmag": 4.0, "ymag": 3.0, "znear": 0.5, "zfar": 500.0}}
    ],
    "nodes": [
        {"name": "PerspectiveNode", "camera": 0},
        {"name": "OrthographicNode", "camera": 1}
    ]
})GLTF");

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pScene, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RadientSceneInstantiateInfo InstantiateInfo{};
    InstantiateInfo.Name = "Imported cameras";

    const ImportSceneResult ImportResult = ImportSceneAndFinishPending(Fixture, LoadInfo, InstantiateInfo);
    EXPECT_EQ(ImportResult.Status, RADIENT_STATUS_OK);

    const std::vector<RadientEntityID> CameraNodes = GetChildren(*Fixture.pScene, ImportResult.RootEntity);
    ASSERT_EQ(CameraNodes.size(), 2u);

    RadientCameraComponent Camera{};
    // Perspective yfov/aspect should be converted into Radient aperture and
    // focal-length values while preserving clipping range.
    EXPECT_EQ(Fixture.pScene->GetCamera(CameraNodes[0], Camera), RADIENT_STATUS_OK);
    EXPECT_EQ(Camera.Projection, RADIENT_CAMERA_PROJECTION_PERSPECTIVE);
    ExpectFloat2Near(Camera.ClippingRange, {0.2f, 250.f});
    EXPECT_NEAR(Camera.HorizontalAperture, Camera.VerticalAperture * 1.5f, EPSILON);
    EXPECT_NEAR(Camera.FocalLength, Camera.VerticalAperture / (2.f * std::tan(0.7f * 0.5f)), EPSILON);

    // Orthographic xmag/ymag are glTF half-extents; Radient stores full view size.
    EXPECT_EQ(Fixture.pScene->GetCamera(CameraNodes[1], Camera), RADIENT_STATUS_OK);
    EXPECT_EQ(Camera.Projection, RADIENT_CAMERA_PROJECTION_ORTHOGRAPHIC);
    EXPECT_NEAR(Camera.HorizontalAperture, 8.f, EPSILON);
    EXPECT_NEAR(Camera.VerticalAperture, 6.f, EPSILON);
    ExpectFloat2Near(Camera.ClippingRange, {0.5f, 500.f});
}

TEST(RadientSceneImporterTest, ImportsMeshNodeMetadataWithoutDevice)
{
    // Imports mesh nodes without creating GPU resources. The scene should still
    // get Radient mesh references and mesh-renderer components for each glTF node.
    TempDirectory TempDir{"RadientSceneImporterTest"};

    const float  Positions[] = {0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f};
    const Uint16 Indices[]   = {0u, 1u, 2u};

    std::vector<Uint8> Buffer(sizeof(Positions) + sizeof(Indices));
    std::memcpy(Buffer.data(), Positions, sizeof(Positions));
    std::memcpy(Buffer.data() + sizeof(Positions), Indices, sizeof(Indices));
    WriteBinaryFile(TempDir, "mesh.bin", Buffer);

    const std::string GLTFPath = WriteGLTFFile(TempDir, "mesh_node.gltf",
                                               R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0, 1]}],
    "buffers": [{"uri": "mesh.bin", "byteLength": 42}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": 0, "byteLength": 36},
        {"buffer": 0, "byteOffset": 36, "byteLength": 6}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}
    ],
    "meshes": [{"name": "Triangle", "primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}],
    "nodes": [
        {"name": "MeshNodeA", "mesh": 0},
        {"name": "MeshNodeB", "mesh": 0, "translation": [1, 0, 0]}
    ]
})GLTF");

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pScene, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RadientSceneInstantiateInfo InstantiateInfo{};
    InstantiateInfo.Name = "Imported mesh metadata";

    const ImportSceneResult ImportResult = ImportSceneAndFinishPending(Fixture, LoadInfo, InstantiateInfo);
    EXPECT_EQ(ImportResult.Status, RADIENT_STATUS_OK);
    ASSERT_NE(ImportResult.pModel, nullptr);

    const std::vector<RadientEntityID> RootChildren = GetChildren(*Fixture.pScene, ImportResult.RootEntity);
    ASSERT_EQ(RootChildren.size(), 2u);

    // The synthetic import root is only a grouping node and should not be renderable.
    Bool HasComponent = True;
    EXPECT_EQ(Fixture.pScene->HasComponent(ImportResult.RootEntity, RADIENT_COMPONENT_TYPE_MESH, HasComponent), RADIENT_STATUS_OK);
    EXPECT_EQ(HasComponent, False);
    EXPECT_EQ(Fixture.pScene->HasComponent(ImportResult.RootEntity, RADIENT_COMPONENT_TYPE_MESH_RENDERER, HasComponent), RADIENT_STATUS_OK);
    EXPECT_EQ(HasComponent, False);

    for (const RadientEntityID MeshNode : RootChildren)
    {
        // Each glTF mesh node should receive both mesh data and a renderer component.
        EXPECT_EQ(Fixture.pScene->HasComponent(MeshNode, RADIENT_COMPONENT_TYPE_MESH, HasComponent), RADIENT_STATUS_OK);
        EXPECT_EQ(HasComponent, True);
        EXPECT_EQ(Fixture.pScene->HasComponent(MeshNode, RADIENT_COMPONENT_TYPE_MESH_RENDERER, HasComponent), RADIENT_STATUS_OK);
        EXPECT_EQ(HasComponent, True);
    }

    ASSERT_NE(Fixture.pWriter, nullptr);
    EXPECT_EQ(Fixture.pWriter->CommitChanges(), RADIENT_STATUS_OK);

    const RadientSceneImpl* pSceneImpl = ClassPtrCast<RadientSceneImpl>(Fixture.pScene.RawPtr());
    ASSERT_NE(pSceneImpl, nullptr);

    std::vector<RadientEntityID>    RenderableEntities;
    std::vector<IRadientMeshAsset*> RenderableMeshes;
    // Renderable enumeration should expose the imported mesh nodes, not the
    // grouping root.
    EXPECT_EQ(pSceneImpl->GetState().EnumerateRenderableMeshes(
                  [&RenderableEntities, &RenderableMeshes](const RadientSceneState::RenderableMesh& Mesh) {
                      RenderableEntities.push_back(Mesh.Entity);
                      RenderableMeshes.push_back(Mesh.Mesh.pMesh);
                  }),
              RADIENT_STATUS_OK);
    ASSERT_EQ(RenderableEntities.size(), 2u);
    EXPECT_NE(std::find(RenderableEntities.begin(), RenderableEntities.end(), RootChildren[0]), RenderableEntities.end());
    EXPECT_NE(std::find(RenderableEntities.begin(), RenderableEntities.end(), RootChildren[1]), RenderableEntities.end());
    ASSERT_NE(RenderableMeshes[0], nullptr);
    ASSERT_NE(RenderableMeshes[0]->GetReference().URI, nullptr);
    EXPECT_NE(std::string{RenderableMeshes[0]->GetReference().URI}, std::string{ImportResult.pModel->GetReference().URI});
    // Both nodes reference the same converted Radient mesh asset.
    EXPECT_EQ(RenderableMeshes[0], RenderableMeshes[1]);

    IRadientMaterialAsset* pCatalogMaterial = nullptr;
    Uint32                 Written          = 0;
    ASSERT_EQ(ImportResult.pModel->GetDesc().MaterialCount, 1u);
    ASSERT_EQ(ImportResult.pModel->GetMaterials(0, 1, &pCatalogMaterial, Written), RADIENT_STATUS_OK);
    ASSERT_EQ(Written, 1u);
    ASSERT_NE(pCatalogMaterial, nullptr);
    EXPECT_TRUE(pCatalogMaterial->IsReadOnly());
    EXPECT_STREQ(pCatalogMaterial->GetName(), "Default Material");

    for (IRadientMeshAsset* pMesh : RenderableMeshes)
    {
        // The asset manager should expose mesh metadata even without a GPU
        // device. GPU buffer fields stay empty until a GPU-backed manager is
        // used.
        const RadientDrawableMeshResolveResult Result =
            RadientAssetManagerImpl::GetDrawableMesh(pMesh, false);
        EXPECT_EQ(Result.Status, RADIENT_STATUS_OK);
        ASSERT_NE(Result.pMesh, nullptr);
        ASSERT_EQ(Result.pMesh->Geometries.size(), 1u);
        EXPECT_EQ(Result.pMesh->Geometries[0].pVertexPool, nullptr);
        EXPECT_EQ(Result.pMesh->Geometries[0].VertexAttribFlags, PBR_Renderer::PSO_FLAG_NONE);
        EXPECT_EQ(Result.pMesh->Geometries[0].FirstIndexLocation, 0u);
        EXPECT_EQ(Result.pMesh->Geometries[0].BaseVertex, 0u);

        ASSERT_EQ(Result.pMesh->Primitives.size(), 1u);
        const RadientDrawableMeshPrimitive& ResolvedPrimitive = Result.pMesh->Primitives[0];
        EXPECT_EQ(ResolvedPrimitive.pMaterialAsset, pCatalogMaterial);
        EXPECT_EQ(ResolvedPrimitive.GeometryIndex, 0u);
        EXPECT_EQ(ResolvedPrimitive.IsIndexed, true);
        EXPECT_EQ(ResolvedPrimitive.FirstElement, 0u);
        EXPECT_EQ(ResolvedPrimitive.ElementCount, 3u);
    }
}

TEST(RadientSceneImporterTest, ImportsLights)
{
    // Imports KHR_lights_punctual lights and verifies that Radient light
    // components preserve type, color, intensity, range, and cone angles.
    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFFile(TempDir, "lights.gltf",
                                               R"GLTF({
    "asset": {"version": "2.0"},
    "extensionsUsed": ["KHR_lights_punctual"],
    "extensions": {
        "KHR_lights_punctual": {
            "lights": [
                {"name": "Sun", "type": "directional", "color": [1.0, 0.8, 0.6], "intensity": 2.0},
                {"name": "Point", "type": "point", "color": [0.2, 0.3, 1.0], "intensity": 3.0, "range": 10.0},
                {"name": "Spot", "type": "spot", "color": [1.0, 1.0, 1.0], "intensity": 4.0,
                 "spot": {"innerConeAngle": 0.1, "outerConeAngle": 0.4}}
            ]
        }
    },
    "scene": 0,
    "scenes": [{"nodes": [0, 1, 2]}],
    "nodes": [
        {"name": "DirectionalNode", "extensions": {"KHR_lights_punctual": {"light": 0}}},
        {"name": "PointNode", "extensions": {"KHR_lights_punctual": {"light": 1}}},
        {"name": "SpotNode", "extensions": {"KHR_lights_punctual": {"light": 2}}}
    ]
})GLTF");

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pScene, nullptr);
    ASSERT_NE(Fixture.pWriter, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RadientSceneInstantiateInfo InstantiateInfo{};
    InstantiateInfo.Name = "Imported lights";

    const ImportSceneResult ImportResult = ImportSceneAndFinishPending(Fixture, LoadInfo, InstantiateInfo);
    EXPECT_EQ(ImportResult.Status, RADIENT_STATUS_OK);
    EXPECT_EQ(Fixture.pWriter->CommitChanges(), RADIENT_STATUS_OK);

    const std::vector<RadientEntityID> LightNodes = GetChildren(*Fixture.pScene, ImportResult.RootEntity);
    ASSERT_EQ(LightNodes.size(), 3u);

    const RadientSceneImpl* pSceneImpl = ClassPtrCast<RadientSceneImpl>(Fixture.pScene.RawPtr());
    ASSERT_NE(pSceneImpl, nullptr);

    std::vector<CapturedRenderableLight> Lights;
    EXPECT_EQ(pSceneImpl->GetState().EnumerateRenderableLights(
                  [&Lights](const RadientSceneState::RenderableLight& Light) {
                      Lights.push_back({Light.Entity, Light.Light, Light.EffectiveVisible});
                  }),
              RADIENT_STATUS_OK);
    ASSERT_EQ(Lights.size(), 3u);

    // Directional lights should keep color/intensity and become visible render lights.
    const CapturedRenderableLight* pDirectional = FindLight(Lights, LightNodes[0]);
    ASSERT_NE(pDirectional, nullptr);
    EXPECT_EQ(pDirectional->Light.Type, RADIENT_LIGHT_TYPE_DIRECTIONAL);
    ExpectFloat3Near(pDirectional->Light.Color, {1.f, 0.8f, 0.6f});
    EXPECT_NEAR(pDirectional->Light.Intensity, 2.f, EPSILON);
    EXPECT_EQ(pDirectional->EffectiveVisible, True);

    // Point lights should also carry the glTF range value.
    const CapturedRenderableLight* pPoint = FindLight(Lights, LightNodes[1]);
    ASSERT_NE(pPoint, nullptr);
    EXPECT_EQ(pPoint->Light.Type, RADIENT_LIGHT_TYPE_POINT);
    ExpectFloat3Near(pPoint->Light.Color, {0.2f, 0.3f, 1.f});
    EXPECT_NEAR(pPoint->Light.Intensity, 3.f, EPSILON);
    EXPECT_NEAR(pPoint->Light.Range, 10.f, EPSILON);
    EXPECT_EQ(pPoint->EffectiveVisible, True);

    // Spot light cone angles use glTF radians and should be copied directly.
    const CapturedRenderableLight* pSpot = FindLight(Lights, LightNodes[2]);
    ASSERT_NE(pSpot, nullptr);
    EXPECT_EQ(pSpot->Light.Type, RADIENT_LIGHT_TYPE_SPOT);
    ExpectFloat3Near(pSpot->Light.Color, {1.f, 1.f, 1.f});
    EXPECT_NEAR(pSpot->Light.Intensity, 4.f, EPSILON);
    EXPECT_NEAR(pSpot->Light.InnerConeAngle, 0.1f, EPSILON);
    EXPECT_NEAR(pSpot->Light.OuterConeAngle, 0.4f, EPSILON);
    EXPECT_EQ(pSpot->EffectiveVisible, True);
}

TEST(RadientSceneImporterTest, AnimatesEveryInstanceOfRemappedSharedPunctualLight)
{
    TempDirectory TempDir{"RadientSceneImporterTest"};

    const std::array<Float32, 2> AnimationTimes{0.f, 1.f};
    const std::array<Float32, 2> AnimationIntensities{2.f, 8.f};
    std::vector<Uint8>           Buffer;
    const size_t                 AnimationTimeOffset      = AppendBytes(Buffer, AnimationTimes);
    const size_t                 AnimationIntensityOffset = AppendBytes(Buffer, AnimationIntensities);
    WriteBinaryFile(TempDir, "shared-light-animation.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
    "asset": {"version": "2.0"},
    "extensionsUsed": ["KHR_lights_punctual", "KHR_animation_pointer"],
    "extensions": {
        "KHR_lights_punctual": {
            "lights": [
                {"name": "Unused", "type": "directional"},
                {"name": "Shared", "type": "point", "intensity": 2.0}
            ]
        }
    },
    "scene": 0,
    "scenes": [{"nodes": [0, 1]}],
    "nodes": [
        {"name": "First light instance", "extensions": {"KHR_lights_punctual": {"light": 1}}},
        {"name": "Second light instance", "extensions": {"KHR_lights_punctual": {"light": 1}}}
    ],
    "animations": [{
        "name": "Shared light intensity",
        "samplers": [{"input": 0, "output": 1, "interpolation": "LINEAR"}],
        "channels": [{
            "sampler": 0,
            "target": {
                "path": "pointer",
                "extensions": {
                    "KHR_animation_pointer": {
                        "pointer": "/extensions/KHR_lights_punctual/lights/1/intensity"
                    }
                }
            }
        }]
    }],
    "buffers": [{"uri": "shared-light-animation.bin", "byteLength": )GLTF"
         << Buffer.size() << R"GLTF(}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": )GLTF"
         << AnimationTimeOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(AnimationTimes) << R"GLTF(},
        {"buffer": 0, "byteOffset": )GLTF"
         << AnimationIntensityOffset << R"GLTF(, "byteLength": )GLTF" << sizeof(AnimationIntensities) << R"GLTF(}
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [0], "max": [1]},
        {"bufferView": 1, "componentType": 5126, "count": 2, "type": "SCALAR"}
    ]
})GLTF";
    const std::string GLTFPath = WriteGLTFFile(
        TempDir, "shared-light-animation.gltf", GLTF.str().c_str());

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pScene, nullptr);
    ASSERT_NE(Fixture.pWriter, nullptr);
    ASSERT_NE(Fixture.pAnimationRegistry, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RadientSceneInstantiateInfo InstantiateInfo{};
    InstantiateInfo.Name               = "Animated shared light";
    InstantiateInfo.pAnimationRegistry = Fixture.pAnimationRegistry;

    RefCntAutoPtr<IRadientSceneInstantiation> pInstantiation;
    const ImportSceneResult                   ImportResult = ImportSceneAndFinishPending(Fixture, LoadInfo, InstantiateInfo, &pInstantiation);
    ASSERT_EQ(ImportResult.Status, RADIENT_STATUS_OK);
    ASSERT_NE(ImportResult.pModel, nullptr);
    ASSERT_NE(ImportResult.RootEntity, InvalidRadientEntityID);
    ASSERT_EQ(Fixture.pWriter->CommitChanges(), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientAnimationClipAsset> pClip{GetOnlyAnimationClip(*ImportResult.pModel)};
    ASSERT_NE(pClip, nullptr);

    const RadientAnimationClipDesc& ClipDesc = pClip->GetDesc();
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    ASSERT_NE(ClipDesc.pTargets, nullptr);
    EXPECT_EQ(ClipDesc.pTargets[0].Schema, RadientLightAnimationSchemaID);
    EXPECT_EQ(ClipDesc.pTargets[0].Object, 0u);
    EXPECT_STREQ(ClipDesc.pTargets[0].Name, "Shared");

    const std::vector<RadientEntityID> LightNodes = GetChildren(*Fixture.pScene, ImportResult.RootEntity);
    ASSERT_EQ(LightNodes.size(), 2u);
    ASSERT_NE(pInstantiation, nullptr);
    RadientSceneInstantiationState State;
    ASSERT_EQ(pInstantiation->GetState(State), RADIENT_STATUS_OK);
    ASSERT_EQ(State.AnimationEntityMapCount, 2u);
    const auto& Target = ClipDesc.pTargets[0];
    ExpectAnimationEntityMap(State, Target.Schema, {{Target.Object, LightNodes[0]}, {Target.Object, LightNodes[1]}});
    ExpectAnimationEntityMap(State, RadientNodeAnimationSchemaID, {{0, LightNodes[0]}, {1, LightNodes[1]}});

    const RadientAnimationRegistryEntry* pRegistryEntry = FindAnimationRegistryEntry(
        Fixture.pAnimationRegistry->GetState(), pClip);
    ASSERT_NE(pRegistryEntry, nullptr);
    ASSERT_EQ(pRegistryEntry->BindingCount, 1u);
    ASSERT_NE(pRegistryEntry->ppBindings, nullptr);
    ASSERT_NE(pRegistryEntry->ppBindings[0], nullptr);

    RadientAnimationEvaluateInfo EvaluateInfo{};
    EvaluateInfo.Time = 1.f;
    ASSERT_EQ(pRegistryEntry->ppBindings[0]->Evaluate(EvaluateInfo), RADIENT_STATUS_OK);

    const RadientSceneImpl* pSceneImpl = ClassPtrCast<RadientSceneImpl>(Fixture.pScene.RawPtr());
    ASSERT_NE(pSceneImpl, nullptr);
    std::vector<CapturedRenderableLight> Lights;
    ASSERT_EQ(pSceneImpl->GetState().EnumerateRenderableLights(
                  [&Lights](const RadientSceneState::RenderableLight& Light) {
                      Lights.push_back({Light.Entity, Light.Light, Light.EffectiveVisible});
                  }),
              RADIENT_STATUS_OK);
    ASSERT_EQ(Lights.size(), 2u);
    for (RadientEntityID LightNode : LightNodes)
    {
        const CapturedRenderableLight* pLight = FindLight(Lights, LightNode);
        ASSERT_NE(pLight, nullptr);
        EXPECT_EQ(pLight->Light.Type, RADIENT_LIGHT_TYPE_POINT);
        EXPECT_FLOAT_EQ(pLight->Light.Intensity, 8.f);
    }
}


TEST(RadientSceneImporterTest, LoadsAndEvaluatesSharedMaterialAnimationPointers)
{
    TempDirectory TempDir{"RadientSceneImporterTest"};
    WriteBinaryFile(TempDir, "white.png", {WhitePng.begin(), WhitePng.end()});
    std::vector<Uint8> Buffer;
    std::ostringstream BufferViews;
    std::ostringstream Accessors;
    Uint32             AccessorCount = 0;

    const auto AddAccessor = [&](const auto& Values, const char* Type, Uint32 Count,
                                 Uint32 ComponentType = 5126, bool Normalized = false) {
        Buffer.resize((Buffer.size() + 3) & ~size_t{3});
        const size_t Offset = AppendBytes(Buffer, Values);
        if (AccessorCount != 0)
        {
            BufferViews << ',';
            Accessors << ',';
        }
        BufferViews << "{\"buffer\":0,\"byteOffset\":" << Offset
                    << ",\"byteLength\":" << sizeof(Values) << '}';
        Accessors << "{\"bufferView\":" << AccessorCount
                  << ",\"componentType\":" << ComponentType
                  << ",\"count\":" << Count << ",\"type\":\"" << Type << '"';
        if (Normalized)
            Accessors << ",\"normalized\":true";
        Accessors << '}';
        return AccessorCount++;
    };
    // clang-format off
    const Uint32 PositionAccessor    = AddAccessor(std::array<Float32, 9>{0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f}, "VEC3", 3);
    const Uint32 TimeAccessor        = AddAccessor(std::array<Float32, 2>{2.f, 4.f}, "SCALAR", 2);
    const Uint32 ColorAccessor       = AddAccessor(std::array<Uint8, 8>{0, 51, 102, 255, 102, 153, 204, 255}, "VEC4", 2, 5121, true);
    const Uint32 RoughnessAccessor   = AddAccessor(std::array<Float32, 2>{0.25f, 0.75f}, "SCALAR", 2);
    const Uint32 EmissiveAccessor    = AddAccessor(std::array<Float32, 18>{0.f, 0.f, 0.f, 0.1f, 0.2f, 0.3f, 0.2f, 0.f, 0.f,
                                                                           0.f, 0.f, 0.f, 0.5f, 0.6f, 0.7f, 0.f, 0.f, 0.f},
                                                   "VEC3", 6);
    const Uint32 OffsetAccessor      = AddAccessor(std::array<Float32, 4>{0.f, 0.f, 0.5f, 0.25f}, "VEC2", 2);
    const Uint32 CutoffAccessor      = AddAccessor(std::array<Float32, 2>{0.2f, 0.8f}, "SCALAR", 2);
    const Uint32 TranslationAccessor = AddAccessor(std::array<Float32, 6>{0.f, 0.f, 0.f, 2.f, 4.f, 6.f}, "VEC3", 2);
    // clang-format on
    WriteBinaryFile(TempDir, "material-animation.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"GLTF({
        "asset": {"version": "2.0"},
        "extensionsUsed": ["KHR_animation_pointer", "KHR_texture_transform", "KHR_materials_emissive_strength"],
        "scene": 0, "scenes": [{"nodes": [0, 1]}],
        "nodes": [{"name": "Animated node", "mesh": 0}, {"name": "Shared material node", "mesh": 0}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": )GLTF"
         << PositionAccessor << R"GLTF(}, "material": 1}]}],
        "images": [{"uri": "white.png"}], "textures": [{"source": 0}],
        "materials": [
            {"name": "Unused material"},
            {"name": "Animated material", "alphaMode": "MASK", "alphaCutoff": 0.4,
             "pbrMetallicRoughness": {"roughnessFactor": 0.9,
                 "baseColorTexture": {"index": 0, "extensions": {"KHR_texture_transform": {"offset": [0.1, 0.2]}}}},
             "emissiveFactor": [0.1, 0.1, 0.1],
             "extensions": {"KHR_materials_emissive_strength": {"emissiveStrength": 3}}}
        ],
        "animations": [{"name": "Material and node", "samplers": [
            {"input": )GLTF"
         << TimeAccessor << ", \"output\": " << ColorAccessor << R"GLTF(, "interpolation": "LINEAR"},
            {"input": )GLTF"
         << TimeAccessor << ", \"output\": " << RoughnessAccessor << R"GLTF(, "interpolation": "LINEAR"},
            {"input": )GLTF"
         << TimeAccessor << ", \"output\": " << EmissiveAccessor << R"GLTF(, "interpolation": "CUBICSPLINE"},
            {"input": )GLTF"
         << TimeAccessor << ", \"output\": " << OffsetAccessor << R"GLTF(, "interpolation": "LINEAR"},
            {"input": )GLTF"
         << TimeAccessor << ", \"output\": " << CutoffAccessor << R"GLTF(, "interpolation": "LINEAR"},
            {"input": )GLTF"
         << TimeAccessor << ", \"output\": " << TranslationAccessor << R"GLTF(, "interpolation": "LINEAR"}
        ], "channels": [
            {"sampler": 1, "target": {"path": "pointer", "extensions": {"KHR_animation_pointer": {"pointer": "/materials/1/extensions/KHR_materials_emissive_strength/emissiveStrength"}}}},
            {"sampler": 0, "target": {"path": "pointer", "extensions": {"KHR_animation_pointer": {"pointer": "/materials/1/pbrMetallicRoughness/baseColorFactor"}}}},
            {"sampler": 1, "target": {"path": "pointer", "extensions": {"KHR_animation_pointer": {"pointer": "/materials/1/pbrMetallicRoughness/roughnessFactor"}}}},
            {"sampler": 2, "target": {"path": "pointer", "extensions": {"KHR_animation_pointer": {"pointer": "/materials/1/emissiveFactor"}}}},
            {"sampler": 3, "target": {"path": "pointer", "extensions": {"KHR_animation_pointer": {"pointer": "/materials/1/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/offset"}}}},
            {"sampler": 4, "target": {"path": "pointer", "extensions": {"KHR_animation_pointer": {"pointer": "/materials/1/alphaCutoff"}}}},
            {"sampler": 5, "target": {"node": 0, "path": "translation"}}
        ]}],
        "buffers": [{"uri": "material-animation.bin", "byteLength": )GLTF"
         << Buffer.size() << "}],"
         << "\"bufferViews\":[" << BufferViews.str() << "],\"accessors\":[" << Accessors.str() << "]}";
    const std::string GLTFPath = WriteGLTFFile(TempDir, "material-animation.gltf", GLTF.str().c_str());

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pAnimationRegistry, nullptr);
    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();
    RadientSceneInstantiateInfo InstantiateInfo{};
    InstantiateInfo.pAnimationRegistry  = Fixture.pAnimationRegistry;
    const ImportSceneResult FirstImport = ImportSceneAndFinishPending(Fixture, LoadInfo, InstantiateInfo);
    ASSERT_EQ(FirstImport.Status, RADIENT_STATUS_OK);
    ASSERT_NE(FirstImport.pModel, nullptr);
    ASSERT_EQ(Fixture.pWriter->CommitChanges(), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientAnimationClipAsset> pClip{GetOnlyAnimationClip(*FirstImport.pModel)};
    ASSERT_NE(pClip, nullptr);
    const RadientAnimationClipDesc& Clip = pClip->GetDesc();
    ASSERT_EQ(Clip.TargetCount, 3u);
    ASSERT_EQ(Clip.ChannelCount, 6u);
    const RadientAnimationTargetDesc* pMaterialTarget = std::find_if(Clip.pTargets, Clip.pTargets + Clip.TargetCount,
                                                                     [](const RadientAnimationTargetDesc& Target) { return Target.Schema == RadientMaterialAnimationSchemaID; });
    ASSERT_NE(pMaterialTarget, Clip.pTargets + Clip.TargetCount);
    EXPECT_EQ(pMaterialTarget->Object, 1u);
    EXPECT_STREQ(pMaterialTarget->Name, "Animated material");
    const RadientAnimationTargetDesc* pSurfaceTarget = std::find_if(Clip.pTargets, Clip.pTargets + Clip.TargetCount,
                                                                    [](const RadientAnimationTargetDesc& Target) { return Target.Schema == RadientSurfaceMaterialAnimationSchemaID; });
    ASSERT_NE(pSurfaceTarget, Clip.pTargets + Clip.TargetCount);
    EXPECT_EQ(pSurfaceTarget->Object, pMaterialTarget->Object);
    EXPECT_STREQ(pSurfaceTarget->Name, "Animated material");

    const RadientSceneImpl*             pSceneImpl = ClassPtrCast<RadientSceneImpl>(Fixture.pScene.RawPtr());
    std::vector<IRadientMaterialAsset*> Materials;
    const auto                          CaptureMaterials = [&]() {
        Materials.clear();
        return pSceneImpl->GetState().EnumerateRenderableMeshes(
            [&](const RadientSceneState::RenderableMesh& Mesh) {
                const RadientMeshAssetDesc& Desc = Mesh.Mesh.pMesh->GetDesc();
                if (Desc.PrimitiveCount == 1)
                    Materials.push_back(Desc.pPrimitives[0].pMaterial);
            });
    };
    ASSERT_EQ(CaptureMaterials(), RADIENT_STATUS_OK);
    ASSERT_EQ(Materials.size(), 2u);
    ASSERT_NE(Materials[0], nullptr);
    EXPECT_EQ(Materials[0], Materials[1]);

    IRadientMaterialAsset* Catalog[2]{};
    Uint32                 Written = 0;
    ASSERT_EQ(FirstImport.pModel->GetDesc().MaterialCount, 2u);
    ASSERT_EQ(FirstImport.pModel->GetMaterials(0, 2, Catalog, Written), RADIENT_STATUS_OK);
    ASSERT_EQ(Written, 2u);
    ASSERT_NE(Catalog[0], nullptr);
    EXPECT_STREQ(Catalog[0]->GetName(), "Unused material");
    EXPECT_EQ(Catalog[1], Materials[0]);

    RefCntAutoPtr<IRadientMaterialAsset>        pMaterial{Materials[0]};
    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurface{pMaterial, IID_RadientSurfaceMaterialAsset};
    ASSERT_NE(pSurface, nullptr);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "RoughnessFactor"), 0.9f);
    ExpectFloat3Near(GetMaterialParameter<RadientFloat3>(*pMaterial, "EmissiveFactor"), {0.3f, 0.3f, 0.3f});

    const std::vector<RadientEntityID> FirstNodes = GetChildren(*Fixture.pScene, FirstImport.RootEntity);
    ASSERT_EQ(FirstNodes.size(), 2u);
    const RadientAnimationRegistryEntry* pEntry = FindAnimationRegistryEntry(Fixture.pAnimationRegistry->GetState(), pClip);
    ASSERT_NE(pEntry, nullptr);
    ASSERT_EQ(pEntry->BindingCount, 2u);
    // Retain the first instance's bindings so later evaluations cannot silently
    // pass by writing through the second instance's newly registered bindings.
    std::vector<RefCntAutoPtr<IRadientAnimationBinding>> FirstBindings;
    for (Uint32 i = 0; i < pEntry->BindingCount; ++i)
        FirstBindings.emplace_back(pEntry->ppBindings[i]);
    RadientAnimationEvaluateInfo EvaluateInfo{};
    EvaluateInfo.Time = 1.f;
    for (const RefCntAutoPtr<IRadientAnimationBinding>& pBinding : FirstBindings)
        ASSERT_EQ(pBinding->Evaluate(EvaluateInfo), RADIENT_STATUS_OK);
    const RadientFloat4 Color = GetMaterialParameter<RadientFloat4>(*pMaterial, "BaseColorFactor");
    EXPECT_NEAR(Color.x, 0.2f, EPSILON);
    EXPECT_NEAR(Color.y, 0.4f, EPSILON);
    EXPECT_NEAR(Color.z, 0.6f, EPSILON);
    EXPECT_FLOAT_EQ(Color.w, 1.f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "RoughnessFactor"), 0.5f);
    // Hermite interpolation includes the outgoing tangent before multiplying
    // both key values and tangents by the static emissive strength of three.
    ExpectFloat3Near(GetMaterialParameter<RadientFloat3>(*pMaterial, "EmissiveFactor"), {1.05f, 1.2f, 1.5f});
    const RadientFloat2 Offset = GetMaterialParameter<RadientFloat2>(*pMaterial, "BaseColorTextureUVBias");
    EXPECT_FLOAT_EQ(Offset.x, 0.25f);
    EXPECT_FLOAT_EQ(Offset.y, 0.125f);
    EXPECT_FLOAT_EQ(pSurface->GetAlphaCutoff(), 0.5f);
    RadientTransform Transform{};
    ASSERT_EQ(Fixture.pScene->GetLocalTransform(FirstNodes[0], Transform), RADIENT_STATUS_OK);
    ExpectFloat3Near(Transform.Position, {1.f, 2.f, 3.f});

    RadientEntityID SecondRoot = InvalidRadientEntityID;
    ASSERT_EQ(Fixture.pImporter->InstantiateScene(FirstImport.pModel, InstantiateInfo, SecondRoot), RADIENT_STATUS_OK);
    ASSERT_EQ(Fixture.pWriter->CommitChanges(), RADIENT_STATUS_OK);
    ASSERT_EQ(CaptureMaterials(), RADIENT_STATUS_OK);
    ASSERT_EQ(Materials.size(), 4u);
    for (IRadientMaterialAsset* pSharedMaterial : Materials)
        EXPECT_EQ(pSharedMaterial, pMaterial);
    pEntry = FindAnimationRegistryEntry(Fixture.pAnimationRegistry->GetState(), pClip);
    ASSERT_NE(pEntry, nullptr);
    EXPECT_EQ(pEntry->BindingCount, 4u);
    EvaluateInfo.Time = 2.f;
    for (const RefCntAutoPtr<IRadientAnimationBinding>& pBinding : FirstBindings)
        ASSERT_EQ(pBinding->Evaluate(EvaluateInfo), RADIENT_STATUS_OK);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "RoughnessFactor"), 0.75f);
    ExpectFloat3Near(GetMaterialParameter<RadientFloat3>(*pMaterial, "EmissiveFactor"), {1.5f, 1.8f, 2.1f});
    const std::vector<RadientEntityID> SecondNodes = GetChildren(*Fixture.pScene, SecondRoot);
    ASSERT_EQ(SecondNodes.size(), 2u);
    ASSERT_EQ(Fixture.pScene->GetLocalTransform(SecondNodes[0], Transform), RADIENT_STATUS_OK);
    ExpectFloat3Near(Transform.Position, {});

    // Material bindings use the instance root as a lifetime tag. Removing one
    // instance keeps the other instance's material and node bindings usable.
    ASSERT_EQ(Fixture.pAnimationRegistry->RemoveEntity(FirstImport.RootEntity), RADIENT_STATUS_OK);
    pEntry = FindAnimationRegistryEntry(Fixture.pAnimationRegistry->GetState(), pClip);
    ASSERT_NE(pEntry, nullptr);
    ASSERT_EQ(pEntry->BindingCount, 2u);
    EvaluateInfo.Time = 0.f;
    for (Uint32 i = 0; i < pEntry->BindingCount; ++i)
        ASSERT_EQ(pEntry->ppBindings[i]->Evaluate(EvaluateInfo), RADIENT_STATUS_OK);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "RoughnessFactor"), 0.25f);
    ASSERT_EQ(Fixture.pAnimationRegistry->RemoveEntity(SecondRoot), RADIENT_STATUS_OK);
    EXPECT_EQ(FindAnimationRegistryEntry(Fixture.pAnimationRegistry->GetState(), pClip), nullptr);
}

TEST(RadientSceneImporterTest, RejectsAnimationRegistryForAnotherScene)
{
    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFFile(TempDir, "empty.gltf",
                                               R"GLTF({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": []}]
})GLTF");

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);

    RefCntAutoPtr<IRadientScene> pOtherScene;
    ASSERT_EQ(Fixture.pEngine->CreateScene({}, pOtherScene.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pOtherScene, nullptr);

    RefCntAutoPtr<IRadientAnimationRegistry> pOtherRegistry;
    ASSERT_EQ(Fixture.pEngine->CreateAnimationRegistry(
                  pOtherScene, pOtherRegistry.GetAddressOfEmpty()),
              RADIENT_STATUS_OK);
    ASSERT_NE(pOtherRegistry, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RadientSceneInstantiateInfo InstantiateInfo{};
    InstantiateInfo.pAnimationRegistry = pOtherRegistry;

    TestingEnvironment::ErrorScope ExpectedError{
        "The animation registry and scene writer must reference the same scene"};
    const ImportSceneResult ImportResult = ImportSceneAndFinishPending(Fixture, LoadInfo, InstantiateInfo);
    EXPECT_EQ(ImportResult.Status, RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(ImportResult.pModel, nullptr);
    EXPECT_EQ(ImportResult.RootEntity, InvalidRadientEntityID);
}

TEST(RadientSceneImporterTest, RegistersSkinnedSceneInstancesForAnimation)
{
    TempDirectory     TempDir{"RadientSceneImporterTest"};
    const std::string GLTFPath = WriteGLTFSkinFile(TempDir);

    ImportFixture Fixture = CreateImportFixture();
    ASSERT_NE(Fixture.pImporter, nullptr);
    ASSERT_NE(Fixture.pScene, nullptr);
    ASSERT_NE(Fixture.pWriter, nullptr);

    RadientSceneLoadInfo LoadInfo{};
    LoadInfo.URI = GLTFPath.c_str();

    RadientSceneInstantiateInfo InstantiateInfo{};
    InstantiateInfo.Name                     = "First skinned instance";
    InstantiateInfo.RootTransform.Position.x = 10.f;
    InstantiateInfo.pAnimationRegistry       = Fixture.pAnimationRegistry;

    const ImportSceneResult ImportResult = ImportSceneAndFinishPending(Fixture, LoadInfo, InstantiateInfo);
    ASSERT_EQ(ImportResult.Status, RADIENT_STATUS_OK);
    ASSERT_NE(ImportResult.pModel, nullptr);

    RefCntAutoPtr<IRadientAnimationClipAsset> pImportedAnimation{GetOnlyAnimationClip(*ImportResult.pModel)};
    ASSERT_NE(pImportedAnimation, nullptr);
    const RadientAnimationClipDesc& AnimationDesc = pImportedAnimation->GetDesc();
    EXPECT_STREQ(AnimationDesc.Name, "Joint motion");
    EXPECT_FLOAT_EQ(AnimationDesc.Duration, 2.f);

    ASSERT_EQ(Fixture.pWriter->CommitChanges(), RADIENT_STATUS_OK);

    struct CapturedSkin
    {
        RefCntAutoPtr<IRadientSkinAsset>    pSkin;
        RefCntAutoPtr<IRadientSkeletonPose> pPose;
        RadientMatrix4x4                    SkeletonToMeshTransform;
        RadientEntityID                     Entity = InvalidRadientEntityID;
    };

    const auto CaptureSkins = [&Fixture](RadientEntityID RootEntity) {
        std::vector<CapturedSkin>    Skins;
        std::vector<RadientEntityID> PendingEntities{RootEntity};
        while (!PendingEntities.empty())
        {
            const RadientEntityID Entity = PendingEntities.back();
            PendingEntities.pop_back();

            Bool HasSkin = False;
            EXPECT_EQ(Fixture.pScene->HasComponent(Entity, RADIENT_COMPONENT_TYPE_SKIN, HasSkin), RADIENT_STATUS_OK);
            if (HasSkin)
            {
                RadientSkinComponent SkinComponent{};
                EXPECT_EQ(Fixture.pScene->GetSkin(Entity, SkinComponent), RADIENT_STATUS_OK);
                if (SkinComponent.pSkin != nullptr && SkinComponent.pPose != nullptr)
                {
                    CapturedSkin& Skin           = Skins.emplace_back();
                    Skin.pSkin                   = SkinComponent.pSkin;
                    Skin.pPose                   = SkinComponent.pPose;
                    Skin.SkeletonToMeshTransform = SkinComponent.SkeletonToMeshTransform;
                    Skin.Entity                  = Entity;
                }
            }

            const std::vector<RadientEntityID> Children = GetChildren(*Fixture.pScene, Entity);
            PendingEntities.insert(PendingEntities.end(), Children.begin(), Children.end());
        }
        return Skins;
    };

    const auto FindAnimatedSceneJoint = [&Fixture](RadientEntityID RootEntity) {
        for (const RadientEntityID SourceRoot : GetChildren(*Fixture.pScene, RootEntity))
        {
            const std::vector<RadientEntityID> SourceRootChildren = GetChildren(*Fixture.pScene, SourceRoot);
            if (SourceRootChildren.size() != 1u)
                continue;

            const std::vector<RadientEntityID> AncestorChildren =
                GetChildren(*Fixture.pScene, SourceRootChildren[0]);
            if (AncestorChildren.size() != 1u)
                continue;

            if (!GetChildren(*Fixture.pScene, AncestorChildren[0]).empty())
                return AncestorChildren[0];
        }
        return InvalidRadientEntityID;
    };

    const RadientAnimationRegistryEntry* pRegistryEntry = FindAnimationRegistryEntry(
        Fixture.pAnimationRegistry->GetState(), pImportedAnimation);
    ASSERT_NE(pRegistryEntry, nullptr);
    ASSERT_EQ(pRegistryEntry->BindingCount, 2u);

    std::vector<CapturedSkin> Skins = CaptureSkins(ImportResult.RootEntity);
    ASSERT_EQ(Skins.size(), 2u);
    ASSERT_NE(Skins[0].pSkin, nullptr);
    ASSERT_NE(Skins[0].pPose, nullptr);
    EXPECT_EQ(Skins[1].pSkin, Skins[0].pSkin);
    EXPECT_EQ(Skins[1].pPose, Skins[0].pPose);
    ASSERT_NE(pRegistryEntry->ppBindings[0], nullptr);
    EXPECT_EQ(pRegistryEntry->ppBindings[0]->GetClip(), pImportedAnimation);

    std::array<Float32, 2> SkeletonToMeshTranslations{
        Skins[0].SkeletonToMeshTransform.Data[12],
        Skins[1].SkeletonToMeshTransform.Data[12],
    };
    std::sort(SkeletonToMeshTranslations.begin(), SkeletonToMeshTranslations.end());
    EXPECT_FLOAT_EQ(SkeletonToMeshTranslations[0], 0.f);
    EXPECT_FLOAT_EQ(SkeletonToMeshTranslations[1], +1.f);

    bool FoundIdentityAttachment = false;
    for (const CapturedSkin& Skin : Skins)
    {
        if (Skin.SkeletonToMeshTransform.Data[12] == 0.f)
        {
            EXPECT_TRUE(Skin.SkeletonToMeshTransform == RadientMatrix4x4{});
            FoundIdentityAttachment = true;
        }
    }
    EXPECT_TRUE(FoundIdentityAttachment);

    // The per-attachment conversion cancels each mesh node's document-space
    // transform, while the external instance-root transform remains applied.
    // Skinning matrices remain reusable skeleton-space palette data; Tessera
    // composes the attachment correction into the mesh world transform.
    for (const CapturedSkin& Skin : Skins)
    {
        std::array<RadientMatrix4x4, 2> SkinningMatrices{};
        ASSERT_EQ(Skin.pPose->ComputeSkinningMatrices(
                      Skin.pSkin,
                      SkinningMatrices.data(),
                      False,
                      True),
                  RADIENT_STATUS_OK);

        RadientMatrix4x4 MeshWorldMatrix;
        ASSERT_EQ(Fixture.pScene->GetWorldMatrix(Skin.Entity, MeshWorldMatrix), RADIENT_STATUS_OK);
        const RadientMatrix4x4 CorrectedMeshWorldMatrix = RadientMath::MultiplyMatrices(
            Skin.SkeletonToMeshTransform,
            MeshWorldMatrix);

        RadientTransform ExpectedJointWorldTransform;
        ExpectedJointWorldTransform.Position = {11.f, 2.f, 3.f};
        ExpectMatrixNear(
            RadientMath::MultiplyMatrices(SkinningMatrices[0], CorrectedMeshWorldMatrix),
            RadientMath::TransformToMatrix(ExpectedJointWorldTransform));
    }

    const RadientSkinDesc& SkinDesc = Skins[0].pSkin->GetDesc();
    ASSERT_NE(SkinDesc.pSkeleton, nullptr);
    ASSERT_EQ(SkinDesc.JointCount, 2u);
    EXPECT_EQ(SkinDesc.pJoints[0].SkeletonJointIndex, 2u);
    EXPECT_EQ(SkinDesc.pJoints[1].SkeletonJointIndex, 3u);
    EXPECT_EQ(SkinDesc.pJoints[0].InverseBindMatrix, RadientMatrix4x4{});
    const RadientMatrix4x4 ScaledInverseBind{
        2.f, 0.f, 0.f, 0.f,
        0.f, 3.f, 0.f, 0.f,
        0.f, 0.f, 4.f, 0.f,
        0.f, 0.f, 0.f, 1.f};
    EXPECT_EQ(SkinDesc.pJoints[1].InverseBindMatrix, ScaledInverseBind);

    const RadientSkeletonDesc& SkeletonDesc = SkinDesc.pSkeleton->GetDesc();
    ASSERT_EQ(SkeletonDesc.JointCount, 4u);
    EXPECT_STREQ(SkeletonDesc.pJoints[0].Name, "Root");
    EXPECT_EQ(SkeletonDesc.pJoints[0].ParentJointIndex, InvalidRadientJointIndex);
    EXPECT_STREQ(SkeletonDesc.pJoints[1].Name, "NonJointAncestor");
    EXPECT_EQ(SkeletonDesc.pJoints[1].ParentJointIndex, 0u);
    EXPECT_STREQ(SkeletonDesc.pJoints[2].Name, "JointA");
    EXPECT_EQ(SkeletonDesc.pJoints[2].ParentJointIndex, 1u);
    EXPECT_STREQ(SkeletonDesc.pJoints[3].Name, "JointB");
    EXPECT_EQ(SkeletonDesc.pJoints[3].ParentJointIndex, 2u);

    std::array<RadientTransform, 4> LocalTransforms{};
    ASSERT_EQ(Skins[0].pPose->GetJointLocalTransforms(0, 4, LocalTransforms.data()), RADIENT_STATUS_OK);
    ExpectFloat3Near(LocalTransforms[0].Position, {1.f, 0.f, 0.f});
    ExpectFloat3Near(LocalTransforms[1].Position, {0.f, 2.f, 0.f});
    ExpectFloat3Near(LocalTransforms[2].Position, {0.f, 0.f, 3.f});
    ExpectFloat3Near(LocalTransforms[3].Scale, {2.f, 3.f, 4.f});

    const RadientEntityID FirstAnimatedSceneJoint = FindAnimatedSceneJoint(ImportResult.RootEntity);
    ASSERT_NE(FirstAnimatedSceneJoint, InvalidRadientEntityID);
    RadientTransform SceneJointTransform{};
    ASSERT_EQ(Fixture.pScene->GetLocalTransform(FirstAnimatedSceneJoint, SceneJointTransform), RADIENT_STATUS_OK);
    ExpectFloat3Near(SceneJointTransform.Position, {0.f, 0.f, 3.f});

    RefCntAutoPtr<IRadientSkeletonPose> pFirstInstancePose = Skins[0].pPose;
    RadientAnimationEvaluateInfo        EvaluateInfo{};
    EvaluateInfo.Time = 1.f;
    for (Uint32 BindingIndex = 0; BindingIndex < pRegistryEntry->BindingCount; ++BindingIndex)
    {
        ASSERT_NE(pRegistryEntry->ppBindings[BindingIndex], nullptr);
        ASSERT_EQ(pRegistryEntry->ppBindings[BindingIndex]->Evaluate(EvaluateInfo), RADIENT_STATUS_OK);
    }
    ASSERT_EQ(Skins[0].pPose->GetJointLocalTransforms(0, 4, LocalTransforms.data()), RADIENT_STATUS_OK);
    ExpectFloat3Near(LocalTransforms[2].Position, {1.f, 0.f, 3.f});
    ASSERT_EQ(Fixture.pScene->GetLocalTransform(FirstAnimatedSceneJoint, SceneJointTransform), RADIENT_STATUS_OK);
    ExpectFloat3Near(SceneJointTransform.Position, {1.f, 0.f, 3.f});

    RadientSceneInstantiateInfo SecondInstantiateInfo{};
    SecondInstantiateInfo.Name               = "Second skinned instance";
    SecondInstantiateInfo.pAnimationRegistry = Fixture.pAnimationRegistry;
    RadientEntityID SecondRoot               = InvalidRadientEntityID;
    ASSERT_EQ(Fixture.pImporter->InstantiateScene(ImportResult.pModel, SecondInstantiateInfo, SecondRoot),
              RADIENT_STATUS_OK);
    ASSERT_NE(SecondRoot, InvalidRadientEntityID);
    ASSERT_EQ(Fixture.pWriter->CommitChanges(), RADIENT_STATUS_OK);

    const RadientEntityID SecondAnimatedSceneJoint = FindAnimatedSceneJoint(SecondRoot);
    ASSERT_NE(SecondAnimatedSceneJoint, InvalidRadientEntityID);
    ASSERT_EQ(Fixture.pScene->GetLocalTransform(SecondAnimatedSceneJoint, SceneJointTransform), RADIENT_STATUS_OK);
    ExpectFloat3Near(SceneJointTransform.Position, {0.f, 0.f, 3.f});

    pRegistryEntry = FindAnimationRegistryEntry(
        Fixture.pAnimationRegistry->GetState(), pImportedAnimation);
    ASSERT_NE(pRegistryEntry, nullptr);
    ASSERT_EQ(pRegistryEntry->BindingCount, 4u);
    Skins                                         = CaptureSkins(ImportResult.RootEntity);
    std::vector<CapturedSkin> SecondInstanceSkins = CaptureSkins(SecondRoot);
    Skins.insert(Skins.end(), SecondInstanceSkins.begin(), SecondInstanceSkins.end());
    ASSERT_EQ(Skins.size(), 4u);

    IRadientSkeletonPose* pSecondPose        = nullptr;
    Uint32                FirstPoseUseCount  = 0;
    Uint32                SecondPoseUseCount = 0;
    for (const CapturedSkin& Skin : Skins)
    {
        EXPECT_EQ(Skin.pSkin, Skins[0].pSkin);
        if (Skin.pPose == pFirstInstancePose)
        {
            ++FirstPoseUseCount;
        }
        else
        {
            if (pSecondPose == nullptr)
                pSecondPose = Skin.pPose;
            EXPECT_EQ(Skin.pPose, pSecondPose);
            ++SecondPoseUseCount;
        }
    }

    EXPECT_NE(pSecondPose, nullptr);
    EXPECT_NE(pSecondPose, pFirstInstancePose);
    EXPECT_EQ(FirstPoseUseCount, 2u);
    EXPECT_EQ(SecondPoseUseCount, 2u);

    for (Uint32 BindingIndex = 0; BindingIndex < pRegistryEntry->BindingCount; ++BindingIndex)
    {
        IRadientAnimationBinding* const pBinding = pRegistryEntry->ppBindings[BindingIndex];
        ASSERT_NE(pBinding, nullptr);
        EXPECT_EQ(pBinding->GetClip(), pImportedAnimation);
        ASSERT_EQ(pBinding->Evaluate(EvaluateInfo), RADIENT_STATUS_OK);
    }

    ASSERT_EQ(pSecondPose->GetJointLocalTransforms(0, 4, LocalTransforms.data()), RADIENT_STATUS_OK);
    ExpectFloat3Near(LocalTransforms[2].Position, {1.f, 0.f, 3.f});
    ASSERT_EQ(Fixture.pScene->GetLocalTransform(SecondAnimatedSceneJoint, SceneJointTransform), RADIENT_STATUS_OK);
    ExpectFloat3Near(SceneJointTransform.Position, {1.f, 0.f, 3.f});
}

} // namespace
