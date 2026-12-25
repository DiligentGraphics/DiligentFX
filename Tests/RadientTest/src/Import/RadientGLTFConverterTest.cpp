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

#include "TempDirectory.hpp"
#include "TestingEnvironment.hpp"
#include "gtest/gtest.h"

#include "Assets/RadientMaterialAssetManager.hpp"
#include "Assets/RadientAssetManagerImpl.hpp"
#include "Assets/RadientMeshIndexSource.hpp"
#include "Assets/RadientMeshTestHelpers.hpp"
#include "Assets/RadientMeshVertexSource.hpp"
#include "GLTFDocument.hpp"
#include "GLTFBuilder.hpp"
#include "GLTFLoader.hpp"
#include "Import/RadientGLTFConverter.hpp"
#include "Import/RadientSceneInstantiation.hpp"
#include "RadientImportedDocument.hpp"
#include "RadientEngine.h"
#include "RadientMaterialTestHelpers.hpp"
#include "RadientMathTestHelpers.hpp"
#include "RadientStandardMaterialParameters.h"
#include "RadientSkinning.h"
#include "Render/RadientVertexAttributes.hpp"
#include "Scene/RadientSceneImpl.hpp"
#include "Scene/RadientSceneState.hpp"
#include "RadientTestAssetHelpers.hpp"
#include "RadientTestDataHelpers.hpp"

#define TINYGLTF_NO_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE
#include "../../../../../DiligentTools/ThirdParty/tinygltf/tiny_gltf.h"

#include "TinyGltfModelView.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

static constexpr Uint32 TestVertexCount = 3;
static constexpr float  EPSILON         = 1e-5f;

template <typename ValueType>
void SetAnimationSamplerOutputData(GLTF::AnimationSampler&          Sampler,
                                   VALUE_TYPE                       OutputValueType,
                                   Uint32                           OutputComponentCount,
                                   std::initializer_list<ValueType> Values,
                                   bool                             OutputIsNormalized = false)
{
    Sampler.OutputValueType      = OutputValueType;
    Sampler.OutputComponentCount = OutputComponentCount;
    Sampler.OutputIsNormalized   = OutputIsNormalized;
    Sampler.OutputData.resize(Values.size() * sizeof(ValueType));
    if (Values.size() != 0)
        std::memcpy(Sampler.OutputData.data(), Values.begin(), Sampler.OutputData.size());
}

void SetFloatAnimationSamplerOutputData(GLTF::AnimationSampler&        Sampler,
                                        Uint32                         OutputComponentCount,
                                        std::initializer_list<Float32> Values)
{
    SetAnimationSamplerOutputData(Sampler, VT_FLOAT32, OutputComponentCount, Values);
}

RADIENT_STATUS ExtractSingleMorphAnimation(
    Uint32                                     MorphTargetCount,
    GLTF::AnimationSampler::INTERPOLATION_TYPE Interpolation,
    Uint32                                     OutputComponentCount,
    std::initializer_list<Float32>             Outputs,
    RadientImport::ImportedDocument&           Scene,
    std::initializer_list<Float32>             Inputs = {0.f, 1.f})
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    if (pAssetManager == nullptr)
        return RADIENT_STATUS_FAILED;

    RefCntAutoPtr<IRadientMeshAsset> pMesh = MakeTestMeshAsset("mesh://animation-morph");
    if (pMesh == nullptr)
        return RADIENT_STATUS_FAILED;

    GLTF::Model Model;
    Model.Meshes.resize(1);
    Model.Meshes[0].pUserData = RefCntAutoPtr<IObject>{pMesh.RawPtr(), IID_Unknown};
    Model.Meshes[0].Primitives.emplace_back(0u, 0u, 0u, 1u, 0u, float3{}, float3{});
    Model.Meshes[0].Primitives[0].MorphTargets.resize(MorphTargetCount);
    Model.Nodes.emplace_back(0);
    Model.Nodes[0].pMesh = &Model.Meshes[0];

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Samplers.emplace_back(Interpolation);
    Animation.Samplers[0].Inputs.assign(Inputs);
    SetFloatAnimationSamplerOutputData(Animation.Samplers[0], OutputComponentCount, Outputs);
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::WEIGHTS, &Model.Nodes[0], 0);

    return RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager);
}

struct StandardMaterialTextureTestInfo
{
    Uint32      TextureAttribId;
    const char* ParameterName;
};

static constexpr std::array<StandardMaterialTextureTestInfo, 17> StandardMaterialTextureTestInfos{{
    {GLTF::DefaultBaseColorTextureAttribId, "BaseColorTexture"},
    {GLTF::DefaultMetallicRoughnessTextureAttribId, "MetallicRoughnessTexture"},
    {GLTF::DefaultNormalTextureAttribId, "NormalTexture"},
    {GLTF::DefaultOcclusionTextureAttribId, "OcclusionTexture"},
    {GLTF::DefaultEmissiveTextureAttribId, "EmissiveTexture"},
    {GLTF::DefaultClearcoatTextureAttribId, "ClearCoatTexture"},
    {GLTF::DefaultClearcoatRoughnessTextureAttribId, "ClearCoatRoughnessTexture"},
    {GLTF::DefaultClearcoatNormalTextureAttribId, "ClearCoatNormalTexture"},
    {GLTF::DefaultSheenColorTextureAttribId, "SheenColorTexture"},
    {GLTF::DefaultSheenRoughnessTextureAttribId, "SheenRoughnessTexture"},
    {GLTF::DefaultSpecularTextureAttribId, "SpecularTexture"},
    {GLTF::DefaultSpecularColorTextureAttribId, "SpecularColorTexture"},
    {GLTF::DefaultAnisotropyTextureAttribId, "AnisotropyTexture"},
    {GLTF::DefaultIridescenceTextureAttribId, "IridescenceTexture"},
    {GLTF::DefaultIridescenceThicknessTextureAttribId, "IridescenceThicknessTexture"},
    {GLTF::DefaultTransmissionTextureAttribId, "TransmissionTexture"},
    {GLTF::DefaultThicknessTextureAttribId, "ThicknessTexture"},
}};

RefCntAutoPtr<IRadientTextureAsset> GetMaterialTexture(IRadientMaterialAsset& Material,
                                                       const char*            Name)
{
    RefCntAutoPtr<IRadientTextureAsset> pTexture;
    IRadientMaterialDefinitionAsset*    pDefinition = Material.GetDefinition();
    RadientMaterialParameterHandle      Handle;
    EXPECT_NE(pDefinition, nullptr);
    if (pDefinition != nullptr)
    {
        EXPECT_EQ(pDefinition->FindParameter(Name, &Handle), RADIENT_STATUS_OK);
        if (Handle)
            EXPECT_EQ(Material.GetTexture(Handle, 0, pTexture.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    }
    return pTexture;
}

GLTF::Material MakeExtendedGLTFMaterial(bool AddTextures)
{
    GLTF::Material Material;
    Material.Attribs.BaseColorFactor          = float4{0.1f, 0.2f, 0.3f, 0.4f};
    Material.Attribs.EmissiveFactor           = float3{0.5f, 0.6f, 0.7f};
    Material.Attribs.NormalScale              = 0.8f;
    Material.Attribs.AlphaMode                = GLTF::Material::ALPHA_MODE_MASK;
    Material.Attribs.AlphaCutoff              = 0.25f;
    Material.Attribs.MetallicFactor           = 0.35f;
    Material.Attribs.IOR                      = 1.45f;
    Material.Attribs.RoughnessFactor          = 0.45f;
    Material.Attribs.OcclusionFactor          = 0.55f;
    Material.Attribs.ClearcoatFactor          = 0.65f;
    Material.Attribs.ClearcoatRoughnessFactor = 0.75f;
    Material.Attribs.ClearcoatNormalScale     = 0.85f;
    Material.DoubleSided                      = true;
    Material.HasClearcoat                     = true;

    Material.Sheen                  = std::make_unique<GLTF::Material::SheenShaderAttribs>();
    Material.Sheen->ColorFactor     = float3{0.15f, 0.25f, 0.35f};
    Material.Sheen->RoughnessFactor = 0.46f;

    Material.Specular              = std::make_unique<GLTF::Material::SpecularShaderAttribs>();
    Material.Specular->Factor      = 0.57f;
    Material.Specular->ColorFactor = float3{0.26f, 0.36f, 0.46f};

    Material.Anisotropy           = std::make_unique<GLTF::Material::AnisotropyShaderAttribs>();
    Material.Anisotropy->Strength = 0.56f;
    Material.Anisotropy->Rotation = 0.66f;

    Material.Iridescence                   = std::make_unique<GLTF::Material::IridescenceShaderAttribs>();
    Material.Iridescence->Factor           = 0.76f;
    Material.Iridescence->IOR              = 1.4f;
    Material.Iridescence->ThicknessMinimum = 120.f;
    Material.Iridescence->ThicknessMaximum = 360.f;

    Material.Transmission         = std::make_unique<GLTF::Material::TransmissionShaderAttribs>();
    Material.Transmission->Factor = 0.86f;

    Material.Volume                      = std::make_unique<GLTF::Material::VolumeShaderAttribs>();
    Material.Volume->ThicknessFactor     = 0.96f;
    Material.Volume->AttenuationColor    = float3{0.2f, 0.4f, 0.6f};
    Material.Volume->AttenuationDistance = 12.f;

    if (AddTextures)
    {
        GLTF::MaterialBuilder Builder{Material};
        for (Uint32 TextureAttribId = GLTF::DefaultBaseColorTextureAttribId;
             TextureAttribId <= GLTF::DefaultSpecularColorTextureAttribId;
             ++TextureAttribId)
        {
            Builder.SetTextureId(TextureAttribId, 0);
        }
        Builder.Finalize();
    }

    return Material;
}

RefCntAutoPtr<IRadientMaterialAsset> ConvertMaterial(
    const GLTF::Material&                        Material,
    absl::Span<IRadientTextureAsset* const>      Textures,
    RadientStandardMaterialDefinitionCreateInfo& DefinitionCI)
{
    RADIENT_STATUS Status = RadientGLTFConverter::ConvertMaterialDefinition(Material, DefinitionCI);
    EXPECT_EQ(Status, RADIENT_STATUS_OK);
    if (Status != RADIENT_STATUS_OK)
        return {};

    RadientMaterialAssetManagerSharedPtr           pManager = RadientMaterialAssetManager::Create();
    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    Status = pManager->CreateStandardMaterialDefinition(DefinitionCI, pDefinition.GetAddressOfEmpty());
    EXPECT_EQ(Status, RADIENT_STATUS_OK);
    if (Status != RADIENT_STATUS_OK)
        return {};

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    Status = pManager->CreateMaterial({pDefinition}, pMaterial.GetAddressOfEmpty());
    EXPECT_EQ(Status, RADIENT_STATUS_OK);
    if (Status != RADIENT_STATUS_OK)
        return {};

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    Status = pMaterial->CreateWriter(pWriter.GetAddressOfEmpty());
    EXPECT_EQ(Status, RADIENT_STATUS_OK);
    if (Status != RADIENT_STATUS_OK)
        return {};

    Status = RadientGLTFConverter::PopulateMaterial(
        Material, Textures, *pDefinition, *pWriter);
    EXPECT_EQ(Status, RADIENT_STATUS_OK);
    if (Status != RADIENT_STATUS_OK)
        return {};

    Status = pWriter->Commit();
    EXPECT_TRUE(Status == RADIENT_STATUS_OK || Status == RADIENT_STATUS_NO_CHANGE);
    if (Status != RADIENT_STATUS_OK && Status != RADIENT_STATUS_NO_CHANGE)
        return {};
    return pMaterial;
}

const std::array<float, 9> TestPositions{
    -1.f, 2.f, 3.f,
    4.f, -2.f, 6.f,
    0.f, 5.f, -3.f};

const std::array<float, 9> TestNormals{
    0.f, 0.f, 1.f,
    0.f, 1.f, 0.f,
    1.f, 0.f, 0.f};

const std::array<float, 12> TestTangents{
    1.f, 0.f, 0.f, 1.f,
    0.f, 1.f, 0.f, -1.f,
    0.f, 0.f, 1.f, 1.f};

const std::array<float, 6> TestTexCoords0{
    0.25f, 0.5f,
    0.75f, 1.f,
    0.f, 0.125f};

const std::array<float, 6> TestTexCoords1{
    0.125f, 0.25f,
    0.5f, 0.75f,
    1.f, 0.f};

const std::array<Uint8, 12> TestJoints{
    1, 2, 3, 4,
    5, 6, 7, 8,
    0, 127, 128, 255};

const std::array<float, 12> TestWeights{
    1.f, 0.f, 0.f, 0.f,
    0.25f, 0.25f, 0.25f, 0.25f,
    0.f, 0.f, 0.5f, 0.5f};

const std::array<Uint8, 12> TestColors{
    255, 128, 64, 32,
    0, 64, 128, 255,
    16, 32, 48, 64};

Uint32 FindAnimationTargetIndex(const RadientAnimationClipDesc& Clip,
                                const RadientAnimationSchemaID& Schema,
                                RadientAnimationObjectID        Object)
{
    for (Uint32 TargetIndex = 0; TargetIndex < Clip.TargetCount; ++TargetIndex)
    {
        const RadientAnimationTargetDesc& Target = Clip.pTargets[TargetIndex];
        if (Target.Schema == Schema && Target.Object == Object)
            return TargetIndex;
    }

    return InvalidRadientAnimationTargetIndex;
}

const RadientAnimationChannelDesc* FindAnimationChannel(const RadientAnimationClipDesc& Clip,
                                                        Uint32                          TargetIndex,
                                                        const Char*                     Property)
{
    for (Uint32 ChannelIndex = 0; ChannelIndex < Clip.ChannelCount; ++ChannelIndex)
    {
        const RadientAnimationChannelDesc& Channel = Clip.pChannels[ChannelIndex];
        if (Channel.TargetIndex == TargetIndex && Channel.Property != nullptr && std::strcmp(Channel.Property, Property) == 0)
        {
            return &Channel;
        }
    }

    return nullptr;
}

void ExpectAnimationPointerSkippedWithoutDiscardingCoreChannel(
    const char*                                PropertyPath,
    GLTF::AnimationSampler::INTERPOLATION_TYPE PointerInterpolation,
    VALUE_TYPE                                 PointerValueType)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Nodes.emplace_back(0);
    Model.Nodes[0].Name = "AnimatedNode";

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Invalid pointer and transform";
    Animation.Samplers.emplace_back(PointerInterpolation);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    if (PointerValueType == VT_FLOAT32)
    {
        SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 1, {0.f, 1.f});
    }
    else
    {
        ASSERT_EQ(PointerValueType, VT_UINT8);
        SetAnimationSamplerOutputData(
            Animation.Samplers[0], VT_UINT8, 1, std::initializer_list<Uint8>{0, 1});
    }

    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[1].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[1], 3, {0.f, 0.f, 0.f, 1.f, 2.f, 3.f});
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::NODE,
        &Model.Nodes[0],
        PropertyPath,
        0);
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[0], 1);

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Animations.size(), 1u);
    ASSERT_NE(Scene.Animations[0].pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = Scene.Animations[0].pClip->GetDesc();
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    ASSERT_EQ(ClipDesc.SamplerCount, 1u);
    ASSERT_EQ(ClipDesc.ChannelCount, 1u);

    const Uint32 NodeTargetIndex = FindAnimationTargetIndex(
        ClipDesc, RadientNodeAnimationSchemaID, 0u);
    ASSERT_NE(NodeTargetIndex, InvalidRadientAnimationTargetIndex);
    EXPECT_EQ(FindAnimationChannel(
                  ClipDesc, NodeTargetIndex, RadientNodeVisibilityPropertyName),
              nullptr);
    const RadientAnimationChannelDesc* const pTranslationChannel =
        FindAnimationChannel(ClipDesc, NodeTargetIndex, RadientNodeTranslationPropertyName);
    ASSERT_NE(pTranslationChannel, nullptr);
    ASSERT_LT(pTranslationChannel->SamplerIndex, ClipDesc.SamplerCount);
    EXPECT_EQ(ClipDesc.pSamplers[pTranslationChannel->SamplerIndex].Value.Type,
              RADIENT_ANIMATION_VALUE_TYPE_FLOAT3);
}

void ExpectLightAnimationPointerSkippedWithoutDiscardingCoreChannel(
    const char*                    PropertyPath,
    Uint32                         PointerComponentCount,
    std::initializer_list<Float32> PointerValues    = {0.f, 1.f},
    VALUE_TYPE                     PointerValueType = VT_FLOAT32,
    GLTF::Light::TYPE              LightType        = GLTF::Light::TYPE::SPOT,
    Float32                        LightRange       = 1.f)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Lights.resize(1);
    Model.Lights[0].Name  = "AnimatedLight";
    Model.Lights[0].Type  = LightType;
    Model.Lights[0].Range = LightRange;
    Model.Nodes.emplace_back(0);
    Model.Nodes[0].Name   = "AnimatedNode";
    Model.Nodes[0].pLight = &Model.Lights[0];

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Invalid light pointer and transform";
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    if (PointerValueType == VT_FLOAT32)
    {
        SetFloatAnimationSamplerOutputData(
            Animation.Samplers[0], PointerComponentCount, PointerValues);
    }
    else
    {
        ASSERT_EQ(PointerValueType, VT_INT32);
        ASSERT_EQ(PointerValues.size(), 2u);
        SetAnimationSamplerOutputData(
            Animation.Samplers[0], VT_INT32, PointerComponentCount,
            std::initializer_list<Int32>{0, 1});
    }

    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[1].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[1], 3, {0.f, 0.f, 0.f, 1.f, 2.f, 3.f});
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
        &Model.Lights[0],
        PropertyPath,
        0);
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[0], 1);

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Animations.size(), 1u);
    ASSERT_NE(Scene.Animations[0].pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = Scene.Animations[0].pClip->GetDesc();
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    ASSERT_EQ(ClipDesc.SamplerCount, 1u);
    ASSERT_EQ(ClipDesc.ChannelCount, 1u);

    EXPECT_EQ(FindAnimationTargetIndex(ClipDesc, RadientLightAnimationSchemaID, 0u),
              InvalidRadientAnimationTargetIndex);
    const Uint32 NodeTargetIndex = FindAnimationTargetIndex(
        ClipDesc, RadientNodeAnimationSchemaID, 0u);
    ASSERT_NE(NodeTargetIndex, InvalidRadientAnimationTargetIndex);
    const RadientAnimationChannelDesc* const pTranslationChannel =
        FindAnimationChannel(ClipDesc, NodeTargetIndex, RadientNodeTranslationPropertyName);
    ASSERT_NE(pTranslationChannel, nullptr);
    ASSERT_LT(pTranslationChannel->SamplerIndex, ClipDesc.SamplerCount);
    EXPECT_EQ(ClipDesc.pSamplers[pTranslationChannel->SamplerIndex].Value.Type,
              RADIENT_ANIMATION_VALUE_TYPE_FLOAT3);
}

const RadientImport::ImportedAnimationSkinMapping* FindAnimationSkinMapping(
    const RadientImport::ImportedAnimation& Animation,
    Uint32                                  SkinIndex)
{
    for (const RadientImport::ImportedAnimationSkinMapping& SkinMapping : Animation.SkinMappings)
    {
        if (SkinMapping.SkinIndex == SkinIndex)
            return &SkinMapping;
    }

    return nullptr;
}

const RadientAnimationDestinationMappingDesc* FindJointMapping(
    const RadientImport::ImportedAnimationSkinMapping& SkinMapping,
    Uint32                                             ClipTargetIndex)
{
    for (const RadientAnimationDestinationMappingDesc& JointMapping : SkinMapping.JointMappings)
    {
        if (JointMapping.ClipTargetIndex == ClipTargetIndex)
            return &JointMapping;
    }

    return nullptr;
}

// These handles retain the converted descriptors in the same source objects
// used by the asset manager, so packing and document lifetimes remain observable.
template <typename InterfaceType, const INTERFACE_ID& InterfaceID, RADIENT_ASSET_TYPE AssetType, typename SourceType, typename DataType>
class ConvertedMeshData final : public TestRadientAssetBase<InterfaceType, InterfaceID, AssetType>
{
public:
    using TBase = TestRadientAssetBase<InterfaceType, InterfaceID, AssetType>;

    ConvertedMeshData(IReferenceCounters* pRefCounters, const DataType& Data) :
        TBase{pRefCounters, nullptr, 0},
        Source{Data}
    {}

    SourceType Source;
};

using ConvertedVertexData = ConvertedMeshData<IRadientMeshVertexData, IID_RadientMeshVertexData, RADIENT_ASSET_TYPE_MESH_VERTEX_DATA, RadientMeshVertexSource, RadientMeshVertexData>;
using ConvertedIndexData  = ConvertedMeshData<IRadientMeshIndexData, IID_RadientMeshIndexData, RADIENT_ASSET_TYPE_MESH_INDEX_DATA, RadientMeshIndexSource, RadientMeshIndexData>;

class ConverterMeshImportServices final : public ObjectBase<IRadientMeshImportServices>
{
public:
    using TBase = ObjectBase<IRadientMeshImportServices>;
    using TBase::TBase;

    IMPLEMENT_QUERY_INTERFACE_IN_PLACE(IID_RadientMeshImportServices, TBase)

    RADIENT_STATUS DILIGENT_CALL_TYPE CreateMeshVertexData(const RadientMeshVertexData& Data,
                                                           IRadientMeshVertexData**     ppData) override
    {
        ++VertexCallCount;
        *ppData = nullptr;
        if (RADIENT_FAILED(Status))
            return Status;
        const RefCntAutoPtr<ConvertedVertexData> pData{MakeNewRCObj<ConvertedVertexData>()(Data)};
        if (RADIENT_FAILED(pData->Source.GetStatus()))
            return pData->Source.GetStatus();
        pData->QueryInterface(IID_RadientMeshVertexData, ppData);
        return Status;
    }

    RADIENT_STATUS DILIGENT_CALL_TYPE CreateMeshIndexData(const RadientMeshIndexData& Data,
                                                          IRadientMeshIndexData**     ppData) override
    {
        ++IndexCallCount;
        SourceIndexType = Data.IndexType;
        *ppData         = nullptr;
        if (RADIENT_FAILED(Status))
            return Status;
        const RefCntAutoPtr<ConvertedIndexData> pData{MakeNewRCObj<ConvertedIndexData>()(Data)};
        if (RADIENT_FAILED(pData->Source.GetStatus()))
            return pData->Source.GetStatus();
        pData->QueryInterface(IID_RadientMeshIndexData, ppData);
        return Status;
    }

    RADIENT_STATUS DILIGENT_CALL_TYPE CreateMeshMorphTargetData(const RadientMeshMorphTargetData&,
                                                                Uint32,
                                                                IRadientMeshMorphTargetData**) override
    {
        ADD_FAILURE() << "The converter must not create morph data through this helper";
        return RADIENT_STATUS_UNSUPPORTED;
    }

    RADIENT_STATUS DILIGENT_CALL_TYPE CreateMeshView(const RadientMeshViewCreateInfo&,
                                                     IRadientMeshAsset**) override
    {
        ADD_FAILURE() << "The converter must not create mesh views through this helper";
        return RADIENT_STATUS_UNSUPPORTED;
    }

    RADIENT_STATUS     Status          = RADIENT_STATUS_OK;
    Uint32             VertexCallCount = 0;
    Uint32             IndexCallCount  = 0;
    RADIENT_INDEX_TYPE SourceIndexType = RADIENT_INDEX_TYPE_NONE;
};

void ExpectDefaultResult(const RadientGLTFConverter::MeshVertexDataResult& Result)
{
    EXPECT_EQ(Result.Status, RADIENT_STATUS_INVALID_DATA);
    EXPECT_EQ(Result.pVertexData, nullptr);
    EXPECT_EQ(Result.VertexCount, 0u);
    ExpectFloat3Eq(Result.PositionBounds.Min, RadientFloat3{0.f, 0.f, 0.f});
    ExpectFloat3Eq(Result.PositionBounds.Max, RadientFloat3{0.f, 0.f, 0.f});
}

void ExpectDefaultResult(const RadientGLTFConverter::MeshIndexDataResult& Result)
{
    EXPECT_EQ(Result.Status, RADIENT_STATUS_INVALID_DATA);
    EXPECT_EQ(Result.pIndexData, nullptr);
    EXPECT_EQ(Result.IndexCount, 0u);
}

struct AttributeData
{
    std::string        Name;
    int                ComponentType = TINYGLTF_COMPONENT_TYPE_FLOAT;
    const char*        Type          = "VEC3";
    bool               Normalized    = false;
    std::vector<Uint8> Bytes;
};

struct IndexData
{
    int                ComponentType = TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT;
    std::vector<Uint8> Bytes;
};

size_t GetComponentSize(int ComponentType)
{
    switch (ComponentType)
    {
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
        case TINYGLTF_COMPONENT_TYPE_BYTE:
            return 1;

        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
        case TINYGLTF_COMPONENT_TYPE_SHORT:
            return 2;

        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
        case TINYGLTF_COMPONENT_TYPE_INT:
        case TINYGLTF_COMPONENT_TYPE_FLOAT:
            return 4;

        default:
            return 0;
    }
}

size_t GetTypeComponentCount(const char* Type)
{
    if (std::strcmp(Type, "SCALAR") == 0)
        return 1;
    if (std::strcmp(Type, "VEC2") == 0)
        return 2;
    if (std::strcmp(Type, "VEC3") == 0)
        return 3;
    if (std::strcmp(Type, "VEC4") == 0)
        return 4;

    return 0;
}

Uint32 GetElementCount(const AttributeData& Attribute)
{
    const size_t ElementSize = GetComponentSize(Attribute.ComponentType) * GetTypeComponentCount(Attribute.Type);
    EXPECT_NE(ElementSize, 0u);
    EXPECT_EQ(Attribute.Bytes.size() % ElementSize, 0u);
    return ElementSize != 0 ? static_cast<Uint32>(Attribute.Bytes.size() / ElementSize) : 0;
}

Uint32 GetIndexCount(const IndexData& Indices)
{
    const size_t ElementSize = GetComponentSize(Indices.ComponentType);
    EXPECT_NE(ElementSize, 0u);
    EXPECT_EQ(Indices.Bytes.size() % ElementSize, 0u);
    return ElementSize != 0 ? static_cast<Uint32>(Indices.Bytes.size() / ElementSize) : 0;
}

void AlignBuffer(std::vector<Uint8>& Buffer)
{
    while ((Buffer.size() & 3u) != 0u)
        Buffer.push_back(0);
}

std::shared_ptr<GLTF::Document> LoadDocument(const std::string& GLTFPath)
{
    GLTF::DocumentLoadInfo LoadInfo;
    LoadInfo.FileName     = GLTFPath.c_str();
    LoadInfo.DecodeImages = false;
    return std::make_shared<GLTF::Document>(LoadInfo);
}

std::shared_ptr<GLTF::Document> MakePrimitiveDocument(const std::vector<AttributeData>& Attributes,
                                                      const IndexData*                  pIndices = nullptr,
                                                      int                               Mode     = -1)
{
    TempDirectory TempDir{"RadientGLTFConverterTest"};

    std::vector<Uint8> Buffer;
    std::ostringstream BufferViews;
    std::ostringstream Accessors;
    std::ostringstream PrimitiveAttributes;

    bool FirstBufferView = true;
    bool FirstAccessor   = true;
    bool FirstAttribute  = true;

    auto AddComma = [](std::ostringstream& Stream, bool& First) //
    {
        if (!First)
            Stream << ",";
        First = false;
    };

    for (size_t AttributeIndex = 0; AttributeIndex < Attributes.size(); ++AttributeIndex)
    {
        const AttributeData& Attribute  = Attributes[AttributeIndex];
        const size_t         ByteOffset = Buffer.size();

        Buffer.insert(Buffer.end(), Attribute.Bytes.begin(), Attribute.Bytes.end());
        AlignBuffer(Buffer);

        AddComma(BufferViews, FirstBufferView);
        BufferViews << R"({"buffer": 0, "byteOffset": )" << ByteOffset
                    << R"(, "byteLength": )" << Attribute.Bytes.size() << "}";

        AddComma(Accessors, FirstAccessor);
        Accessors << R"({"bufferView": )" << AttributeIndex
                  << R"(, "componentType": )" << Attribute.ComponentType
                  << R"(, "count": )" << GetElementCount(Attribute)
                  << R"(, "type": ")" << Attribute.Type << R"(")";
        if (Attribute.Normalized)
            Accessors << R"(, "normalized": true)";
        if (Attribute.Name == GLTF::PositionAttributeName)
            Accessors << R"(, "min": [-1, -2, -3], "max": [4, 5, 6])";
        Accessors << "}";

        AddComma(PrimitiveAttributes, FirstAttribute);
        PrimitiveAttributes << "\"" << Attribute.Name << "\": " << AttributeIndex;
    }

    int IndexAccessor = -1;
    if (pIndices != nullptr)
    {
        const size_t BufferViewIndex = Attributes.size();
        const size_t ByteOffset      = Buffer.size();

        Buffer.insert(Buffer.end(), pIndices->Bytes.begin(), pIndices->Bytes.end());
        AlignBuffer(Buffer);

        AddComma(BufferViews, FirstBufferView);
        BufferViews << R"({"buffer": 0, "byteOffset": )" << ByteOffset
                    << R"(, "byteLength": )" << pIndices->Bytes.size() << "}";

        IndexAccessor = static_cast<int>(Attributes.size());
        AddComma(Accessors, FirstAccessor);
        Accessors << R"({"bufferView": )" << BufferViewIndex
                  << R"(, "componentType": )" << pIndices->ComponentType
                  << R"(, "count": )" << GetIndexCount(*pIndices)
                  << R"(, "type": "SCALAR"})";
    }

    WriteBinaryFile(TempDir, "mesh.bin", Buffer);

    std::ostringstream GLTF;
    GLTF << R"({
    "asset": {"version": "2.0"},
    "buffers": [{"uri": "mesh.bin", "byteLength": )"
         << Buffer.size() << R"(}],
    "bufferViews": [)"
         << BufferViews.str() << R"(],
    "accessors": [)"
         << Accessors.str() << R"(],
    "meshes": [{"primitives": [{"attributes": {)"
         << PrimitiveAttributes.str() << "}";
    if (IndexAccessor >= 0)
        GLTF << R"(, "indices": )" << IndexAccessor;
    if (Mode >= 0)
        GLTF << R"(, "mode": )" << Mode;
    GLTF << R"(}]}]
})";

    return LoadDocument(WriteTextFile(TempDir, "mesh.gltf", GLTF.str()));
}

AttributeData MakePositionAttribute()
{
    return AttributeData{
        GLTF::PositionAttributeName,
        TINYGLTF_COMPONENT_TYPE_FLOAT,
        "VEC3",
        false,
        MakeBytes(TestPositions)};
}

GLTF::TinyGltfPrimitiveView GetFirstPrimitive(const std::shared_ptr<GLTF::Document>& pDocument)
{
    GLTF::TinyGltfModelView GltfModel{pDocument->GetModel()};
    return GltfModel.GetMesh(0).GetPrimitive(0);
}

const GLTF::VertexAttributeDesc& GetDefaultAttribute(const char* Name)
{
    for (const GLTF::VertexAttributeDesc& Attribute : RadientDefaultVertexAttributes)
    {
        if (std::strcmp(Attribute.Name, Name) == 0)
            return Attribute;
    }

    ADD_FAILURE() << "Unexpected default attribute name: " << (Name != nullptr ? Name : "<null>");
    return RadientDefaultVertexAttributes[0];
}

std::vector<GLTF::VertexAttributeDesc> MakeDestinationLayout(const char* AttributeName)
{
    GLTF::VertexAttributeDesc Position = GetDefaultAttribute(GLTF::PositionAttributeName);
    Position.BufferId                  = 0;
    Position.RelativeOffset            = 0;

    if (std::strcmp(AttributeName, GLTF::PositionAttributeName) == 0)
        return {Position};

    GLTF::VertexAttributeDesc Attribute = GetDefaultAttribute(AttributeName);
    Attribute.BufferId                  = 1;
    Attribute.RelativeOffset            = 0;
    return {Position, Attribute};
}

std::vector<Uint8> PackAttributeBuffer(const RadientMeshVertexSource& Source, Uint32 BufferIndex)
{
    std::vector<Uint8> Buffer(Source.GetVertexBufferDataSize(BufferIndex));
    EXPECT_EQ(Source.PackVertexData(BufferIndex,
                                    RadientMeshVertexSource::PackDestination{
                                        Buffer.data(),
                                        static_cast<Uint32>(Buffer.size())}),
              RADIENT_STATUS_OK);
    return Buffer;
}

template <typename ValidateType>
void ExpectCreateMeshVertexDataPacksAttribute(const AttributeData& Attribute, ValidateType&& Validate)
{
    const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};

    std::vector<AttributeData> Attributes;
    Attributes.emplace_back(MakePositionAttribute());
    if (Attribute.Name != GLTF::PositionAttributeName)
        Attributes.emplace_back(Attribute);
    // Skin attributes must occur together, including when only one is packed below.
    if (Attribute.Name == GLTF::JointsAttributeName)
    {
        Attributes.push_back(AttributeData{
            GLTF::WeightsAttributeName,
            TINYGLTF_COMPONENT_TYPE_FLOAT,
            "VEC4",
            false,
            MakeBytes(TestWeights)});
    }
    else if (Attribute.Name == GLTF::WeightsAttributeName)
    {
        Attributes.push_back(AttributeData{
            GLTF::JointsAttributeName,
            TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE,
            "VEC4",
            false,
            MakeBytes(TestJoints)});
    }

    RadientGLTFConverter::MeshVertexDataResult Result;
    std::weak_ptr<GLTF::Document>              WeakDocument;
    {
        std::shared_ptr<GLTF::Document> pDocument = MakePrimitiveDocument(Attributes);
        WeakDocument                              = pDocument;
        GLTF::TinyGltfModelView GltfModel{pDocument->GetModel()};
        Result = RadientGLTFConverter::CreateMeshVertexData(*pServices, GltfModel, GetFirstPrimitive(pDocument), pDocument);
    }

    ASSERT_EQ(Result.Status, RADIENT_STATUS_OK);
    ASSERT_NE(Result.pVertexData, nullptr);
    EXPECT_FALSE(WeakDocument.expired());
    EXPECT_EQ(Result.VertexCount, TestVertexCount);

    RadientMeshVertexSource&                     Source        = static_cast<ConvertedVertexData*>(Result.pVertexData.RawPtr())->Source;
    const std::vector<GLTF::VertexAttributeDesc> DstAttributes = MakeDestinationLayout(Attribute.Name.c_str());
    ASSERT_EQ(Source.SetVertexAttributes(DstAttributes), RADIENT_STATUS_OK);

    const Uint32             BufferIndex = Attribute.Name == GLTF::PositionAttributeName ? 0u : 1u;
    const std::vector<Uint8> Buffer      = PackAttributeBuffer(Source, BufferIndex);
    Validate(Buffer);

    Result.pVertexData.Release();
    EXPECT_TRUE(WeakDocument.expired());
}

template <typename IndexType, size_t Size>
IndexData MakeIndexData(const std::array<IndexType, Size>& Indices, int ComponentType)
{
    return IndexData{ComponentType, MakeBytes(Indices)};
}

void ExpectCreateMeshIndexDataPacksIndices(const IndexData&              Indices,
                                           std::initializer_list<Uint32> ExpectedIndices,
                                           int                           Mode = -1)
{
    const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};

    RadientGLTFConverter::MeshIndexDataResult Result;
    std::weak_ptr<GLTF::Document>             WeakDocument;
    {
        AttributeData Positions   = MakePositionAttribute();
        const Uint32  VertexCount = (std::max)(TestVertexCount, *std::max_element(ExpectedIndices.begin(), ExpectedIndices.end()) + 1u);
        Positions.Bytes.resize(size_t{VertexCount} * 3 * sizeof(float));
        std::shared_ptr<GLTF::Document> pDocument = MakePrimitiveDocument({Positions}, &Indices, Mode);
        WeakDocument                              = pDocument;
        GLTF::TinyGltfModelView GltfModel{pDocument->GetModel()};
        Result = RadientGLTFConverter::CreateMeshIndexData(*pServices, GltfModel, GetFirstPrimitive(pDocument), pDocument);
    }

    ASSERT_EQ(Result.Status, RADIENT_STATUS_OK);
    ASSERT_NE(Result.pIndexData, nullptr);
    const bool Triangulated = Mode == TINYGLTF_MODE_TRIANGLE_STRIP || Mode == TINYGLTF_MODE_TRIANGLE_FAN;
    EXPECT_EQ(WeakDocument.expired(), Triangulated);
    EXPECT_EQ(Result.IndexCount, ExpectedIndices.size());

    // clang-format off
    const RADIENT_INDEX_TYPE ExpectedType =
        Indices.ComponentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE  ? RADIENT_INDEX_TYPE_UINT8 :
        Indices.ComponentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT ? RADIENT_INDEX_TYPE_UINT16 :
                                                                          RADIENT_INDEX_TYPE_UINT32;
    // clang-format on
    EXPECT_EQ(pServices->SourceIndexType, ExpectedType);
    ExpectPackedIndices(static_cast<ConvertedIndexData*>(Result.pIndexData.RawPtr())->Source, ExpectedIndices);
    Result.pIndexData.Release();
    EXPECT_TRUE(WeakDocument.expired());
}

} // namespace

TEST(RadientGLTFConverterTest, ConvertsExtendedMaterialDefinitionAndValues)
{
    const GLTF::Material Material = MakeExtendedGLTFMaterial(true);

    RefCntAutoPtr<IRadientTextureAsset> pTexture =
        MakeTestTextureAsset("texture://gltf-standard-material");
    IRadientTextureAsset* const Textures[] = {pTexture};

    RadientStandardMaterialDefinitionCreateInfo DefinitionCI{};
    RefCntAutoPtr<IRadientMaterialAsset>        pMaterial =
        ConvertMaterial(Material, Textures, DefinitionCI);
    ASSERT_NE(pMaterial, nullptr);

    EXPECT_EQ(DefinitionCI.ShadingModel, RADIENT_SURFACE_SHADING_MODEL_METALLIC_ROUGHNESS);
    EXPECT_EQ(DefinitionCI.Features, RADIENT_SURFACE_MATERIAL_FEATURE_FLAGS_ALL);

    EXPECT_FLOAT_EQ(GetMaterialParameter<RadientFloat4>(*pMaterial, "BaseColorFactor").w, 0.4f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "MetallicFactor"), 0.35f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "RoughnessFactor"), 0.45f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<RadientFloat3>(*pMaterial, "EmissiveFactor").z, 0.7f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "NormalScale"), 0.8f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "OcclusionStrength"), 0.55f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "ClearCoatFactor"), 0.65f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "ClearCoatRoughnessFactor"), 0.75f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "ClearCoatNormalScale"), 0.85f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<RadientFloat3>(*pMaterial, "SheenColorFactor").y, 0.25f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "SheenRoughnessFactor"), 0.46f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "SpecularWeight"), 0.57f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<RadientFloat3>(*pMaterial, "SpecularColorFactor").z, 0.46f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "AnisotropyStrength"), 0.56f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "AnisotropyRotation"), 0.66f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "IridescenceFactor"), 0.76f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "IridescenceIOR"), 1.4f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "IridescenceThicknessMinimum"), 120.f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "IridescenceThicknessMaximum"), 360.f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "TransmissionFactor"), 0.86f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "IOR"), 1.45f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "ThicknessFactor"), 0.96f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<RadientFloat3>(*pMaterial, "AttenuationColor").y, 0.4f);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "AttenuationDistance"), 12.f);
    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurfaceMaterial{
        pMaterial, IID_RadientSurfaceMaterialAsset};
    ASSERT_NE(pSurfaceMaterial, nullptr);
    EXPECT_EQ(pSurfaceMaterial->GetSurfaceMode(), RADIENT_MATERIAL_SURFACE_MODE_MASKED);
    EXPECT_FLOAT_EQ(pSurfaceMaterial->GetAlphaCutoff(), 0.25f);
    EXPECT_TRUE(pSurfaceMaterial->IsDoubleSided());

    for (const StandardMaterialTextureTestInfo& TextureInfo : StandardMaterialTextureTestInfos)
        EXPECT_EQ(GetMaterialTexture(*pMaterial, TextureInfo.ParameterName), pTexture);
}

TEST(RadientGLTFConverterTest, DeclaresShaderRequiredTextureParameters)
{
    GLTF::Material Material;

    RadientStandardMaterialDefinitionCreateInfo DefinitionCI{};
    RefCntAutoPtr<IRadientMaterialAsset>        pMaterial =
        ConvertMaterial(Material, {}, DefinitionCI);
    ASSERT_NE(pMaterial, nullptr);

    for (size_t TextureIndex = 0; TextureIndex < StandardMaterialTextureTestInfos.size(); ++TextureIndex)
    {
        const StandardMaterialTextureTestInfo& TextureInfo = StandardMaterialTextureTestInfos[TextureIndex];
        RadientMaterialParameterHandle         Handle;
        const RADIENT_STATUS                   FindStatus =
            pMaterial->GetDefinition()->FindParameter(TextureInfo.ParameterName, &Handle);

        if (TextureIndex < 5)
        {
            EXPECT_EQ(FindStatus, RADIENT_STATUS_OK);
            EXPECT_EQ(GetMaterialTexture(*pMaterial, TextureInfo.ParameterName), nullptr);
        }
        else
        {
            EXPECT_EQ(FindStatus, RADIENT_STATUS_NOT_FOUND);
        }
    }
}

TEST(RadientGLTFConverterTest, DeclaresShaderRequiredExtensionTextureParameters)
{
    const GLTF::Material Material = MakeExtendedGLTFMaterial(false);

    RadientStandardMaterialDefinitionCreateInfo DefinitionCI{};
    RefCntAutoPtr<IRadientMaterialAsset>        pMaterial =
        ConvertMaterial(Material, {}, DefinitionCI);
    ASSERT_NE(pMaterial, nullptr);

    for (const StandardMaterialTextureTestInfo& TextureInfo : StandardMaterialTextureTestInfos)
        EXPECT_EQ(GetMaterialTexture(*pMaterial, TextureInfo.ParameterName), nullptr);
}

TEST(RadientGLTFConverterTest, ConvertsTextureBindingParametersForAllSupportedSemantics)
{
    GLTF::Material        Material = MakeExtendedGLTFMaterial(true);
    GLTF::MaterialBuilder Builder{Material};

    for (size_t TextureIndex = 0; TextureIndex < StandardMaterialTextureTestInfos.size(); ++TextureIndex)
    {
        const StandardMaterialTextureTestInfo& TextureInfo    = StandardMaterialTextureTestInfos[TextureIndex];
        GLTF::Material::TextureShaderAttribs&  TextureAttribs = Builder.GetTextureAttrib(TextureInfo.TextureAttribId).ShaderAttribs;

        Builder.SetTextureUVTransform(
            TextureInfo.TextureAttribId,
            float2{1.f + static_cast<float>(TextureIndex), -2.f - static_cast<float>(TextureIndex)},
            7.5f + static_cast<float>(TextureIndex),
            float2{0.01f * static_cast<float>(TextureIndex + 1), 0.02f * static_cast<float>(TextureIndex + 1)});
        TextureAttribs.SetUVSelector(static_cast<int>(TextureIndex % 2));
        TextureAttribs.SetWrapUMode(TextureIndex % 2 == 0 ? TEXTURE_ADDRESS_MIRROR : TEXTURE_ADDRESS_CLAMP);
        TextureAttribs.SetWrapVMode(TextureIndex % 2 == 0 ? TEXTURE_ADDRESS_CLAMP : TEXTURE_ADDRESS_WRAP);
    }
    Builder.Finalize();

    RadientStandardMaterialDefinitionCreateInfo DefinitionCI{};
    RefCntAutoPtr<IRadientMaterialAsset>        pMaterial =
        ConvertMaterial(Material, {}, DefinitionCI);
    ASSERT_NE(pMaterial, nullptr);

    for (const StandardMaterialTextureTestInfo& TextureInfo : StandardMaterialTextureTestInfos)
    {
        const GLTF::Material::TextureAttribs& Expected = Material.GetTextureAttrib(TextureInfo.TextureAttribId);
        const std::string                     Name{TextureInfo.ParameterName};

        EXPECT_EQ(GetMaterialParameter<Int32>(*pMaterial, (Name + "UVSelector").c_str()), Expected.ShaderAttribs.GetUVSelector());

        const RadientFloat2 ActualUVScale =
            GetMaterialParameter<RadientFloat2>(*pMaterial, (Name + "UVScale").c_str());
        EXPECT_FLOAT_EQ(ActualUVScale.x, Expected.UVScale.x);
        EXPECT_FLOAT_EQ(ActualUVScale.y, Expected.UVScale.y);
        EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, (Name + "UVRotation").c_str()), Expected.UVRotation);

        const RadientFloat2 ActualUVBias =
            GetMaterialParameter<RadientFloat2>(*pMaterial, (Name + "UVBias").c_str());
        EXPECT_FLOAT_EQ(ActualUVBias.x, Expected.ShaderAttribs.UBias);
        EXPECT_FLOAT_EQ(ActualUVBias.y, Expected.ShaderAttribs.VBias);
        EXPECT_EQ(GetMaterialParameter<Uint32>(*pMaterial, (Name + "WrapU").c_str()),
                  static_cast<Uint32>(Expected.ShaderAttribs.GetWrapUMode()));
        EXPECT_EQ(GetMaterialParameter<Uint32>(*pMaterial, (Name + "WrapV").c_str()),
                  static_cast<Uint32>(Expected.ShaderAttribs.GetWrapVMode()));
        EXPECT_EQ(GetMaterialTexture(*pMaterial, Name.c_str()), nullptr);
    }
}

TEST(RadientGLTFConverterTest, ConvertsUnlitMaterialDefinitionAndValues)
{
    RefCntAutoPtr<IRadientTextureAsset> pTexture =
        MakeTestTextureAsset("texture://gltf-unlit-material");
    IRadientTextureAsset* const Textures[] = {pTexture};

    GLTF::Material Material;
    Material.Attribs.Workflow        = GLTF::Material::PBR_WORKFLOW_UNLIT;
    Material.Attribs.BaseColorFactor = float4{0.2f, 0.4f, 0.6f, 0.8f};
    Material.Attribs.AlphaMode       = GLTF::Material::ALPHA_MODE_BLEND;
    GLTF::MaterialBuilder Builder{Material};
    Builder.SetTextureId(GLTF::DefaultBaseColorTextureAttribId, 0);
    Builder.Finalize();

    RadientStandardMaterialDefinitionCreateInfo DefinitionCI{};
    RefCntAutoPtr<IRadientMaterialAsset>        pMaterial =
        ConvertMaterial(Material, Textures, DefinitionCI);
    ASSERT_NE(pMaterial, nullptr);

    EXPECT_EQ(DefinitionCI.ShadingModel, RADIENT_SURFACE_SHADING_MODEL_UNLIT);
    EXPECT_EQ(DefinitionCI.Features, RADIENT_SURFACE_MATERIAL_FEATURE_FLAG_NONE);
    EXPECT_FLOAT_EQ(GetMaterialParameter<RadientFloat4>(*pMaterial, "BaseColorFactor").z, 0.6f);
    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurfaceMaterial{
        pMaterial, IID_RadientSurfaceMaterialAsset};
    ASSERT_NE(pSurfaceMaterial, nullptr);
    EXPECT_EQ(pSurfaceMaterial->GetSurfaceMode(), RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT);
    EXPECT_EQ(GetMaterialTexture(*pMaterial, "BaseColorTexture"), pTexture);

    RadientMaterialParameterHandle Handle;
    EXPECT_EQ(pMaterial->GetDefinition()->FindParameter("MetallicFactor", &Handle), RADIENT_STATUS_NOT_FOUND);
    EXPECT_EQ(pMaterial->GetDefinition()->FindParameter("NormalTexture", &Handle), RADIENT_STATUS_NOT_FOUND);
}

TEST(RadientGLTFConverterTest, ConvertsSpecularGlossinessMaterialDefinitionAndValues)
{
    GLTF::Material Material{GLTF::Material::PBR_WORKFLOW_SPEC_GLOSS};
    Material.Attribs.BaseColorFactor  = float4{0.15f, 0.25f, 0.35f, 0.45f};
    Material.Attribs.SpecularFactor   = float3{0.55f, 0.65f, 0.75f};
    Material.Attribs.GlossinessFactor = 0.85f;
    Material.Attribs.EmissiveFactor   = float3{0.12f, 0.23f, 0.34f};
    Material.Attribs.NormalScale      = 0.46f;
    Material.Attribs.OcclusionFactor  = 0.57f;
    Material.Attribs.AlphaMode        = GLTF::Material::ALPHA_MODE_BLEND;
    Material.Attribs.AlphaCutoff      = 0.68f;
    Material.DoubleSided              = true;

    GLTF::MaterialBuilder Builder{Material};
    Builder.SetTextureId(GLTF::DefaultDiffuseTextureAttribId, 0);
    Builder.SetTextureId(GLTF::DefaultSpecularGlossinessTextureAttibId, 1);

    GLTF::Material::TextureShaderAttribs& DiffuseTextureAttribs =
        Builder.GetTextureAttrib(GLTF::DefaultDiffuseTextureAttribId).ShaderAttribs;
    Builder.SetTextureUVTransform(GLTF::DefaultDiffuseTextureAttribId, float2{-2.f, 3.f}, 7.5f, float2{0.11f, 0.22f});
    DiffuseTextureAttribs.SetUVSelector(1);
    DiffuseTextureAttribs.SetWrapUMode(TEXTURE_ADDRESS_CLAMP);
    DiffuseTextureAttribs.SetWrapVMode(TEXTURE_ADDRESS_WRAP);

    GLTF::Material::TextureShaderAttribs& SpecularGlossinessTextureAttribs =
        Builder.GetTextureAttrib(GLTF::DefaultSpecularGlossinessTextureAttibId).ShaderAttribs;
    Builder.SetTextureUVTransform(GLTF::DefaultSpecularGlossinessTextureAttibId, float2{4.f, -5.f}, -8.5f, float2{0.33f, 0.44f});
    SpecularGlossinessTextureAttribs.SetUVSelector(0);
    SpecularGlossinessTextureAttribs.SetWrapUMode(TEXTURE_ADDRESS_WRAP);
    SpecularGlossinessTextureAttribs.SetWrapVMode(TEXTURE_ADDRESS_CLAMP);
    Builder.Finalize();

    RefCntAutoPtr<IRadientTextureAsset> pDiffuseTexture =
        MakeTestTextureAsset("texture://gltf-spec-gloss-diffuse");
    RefCntAutoPtr<IRadientTextureAsset> pSpecularGlossinessTexture =
        MakeTestTextureAsset("texture://gltf-spec-gloss-physical-description");
    IRadientTextureAsset* const Textures[] = {pDiffuseTexture, pSpecularGlossinessTexture};

    RadientStandardMaterialDefinitionCreateInfo DefinitionCI{};
    RefCntAutoPtr<IRadientMaterialAsset>        pMaterial =
        ConvertMaterial(Material, Textures, DefinitionCI);
    ASSERT_NE(pMaterial, nullptr);

    EXPECT_EQ(DefinitionCI.ShadingModel, RADIENT_SURFACE_SHADING_MODEL_SPECULAR_GLOSSINESS);
    EXPECT_EQ(DefinitionCI.Features, RADIENT_SURFACE_MATERIAL_FEATURE_FLAG_NONE);

    const RadientFloat4 DiffuseFactor =
        GetMaterialParameter<RadientFloat4>(*pMaterial, RadientStandardMaterialDiffuseFactorName);
    EXPECT_FLOAT_EQ(DiffuseFactor.x, Material.Attribs.BaseColorFactor.x);
    EXPECT_FLOAT_EQ(DiffuseFactor.y, Material.Attribs.BaseColorFactor.y);
    EXPECT_FLOAT_EQ(DiffuseFactor.z, Material.Attribs.BaseColorFactor.z);
    EXPECT_FLOAT_EQ(DiffuseFactor.w, Material.Attribs.BaseColorFactor.w);

    const RadientFloat3 SpecularFactor =
        GetMaterialParameter<RadientFloat3>(*pMaterial, RadientStandardMaterialSpecularFactorName);
    EXPECT_FLOAT_EQ(SpecularFactor.x, Material.Attribs.SpecularFactor.x);
    EXPECT_FLOAT_EQ(SpecularFactor.y, Material.Attribs.SpecularFactor.y);
    EXPECT_FLOAT_EQ(SpecularFactor.z, Material.Attribs.SpecularFactor.z);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, RadientStandardMaterialGlossinessFactorName), Material.Attribs.GlossinessFactor);

    const RadientFloat3 EmissiveFactor =
        GetMaterialParameter<RadientFloat3>(*pMaterial, RadientStandardMaterialEmissiveFactorName);
    EXPECT_FLOAT_EQ(EmissiveFactor.x, Material.Attribs.EmissiveFactor.x);
    EXPECT_FLOAT_EQ(EmissiveFactor.y, Material.Attribs.EmissiveFactor.y);
    EXPECT_FLOAT_EQ(EmissiveFactor.z, Material.Attribs.EmissiveFactor.z);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, RadientStandardMaterialNormalScaleName),
                    Material.Attribs.NormalScale);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, RadientStandardMaterialOcclusionStrengthName),
                    Material.Attribs.OcclusionFactor);

    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurfaceMaterial{
        pMaterial, IID_RadientSurfaceMaterialAsset};
    ASSERT_NE(pSurfaceMaterial, nullptr);
    EXPECT_EQ(pSurfaceMaterial->GetSurfaceMode(), RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT);
    EXPECT_FLOAT_EQ(pSurfaceMaterial->GetAlphaCutoff(), Material.Attribs.AlphaCutoff);
    EXPECT_TRUE(pSurfaceMaterial->IsDoubleSided());

    EXPECT_EQ(GetMaterialTexture(*pMaterial, RadientStandardMaterialDiffuseTextureName),
              pDiffuseTexture);
    EXPECT_EQ(GetMaterialTexture(*pMaterial, RadientStandardMaterialSpecularGlossinessTextureName),
              pSpecularGlossinessTexture);

    const auto ExpectTextureBinding = [&](const RadientStandardMaterialTextureParameterNames& Names,
                                          const GLTF::Material::TextureAttribs&               Expected) {
        EXPECT_EQ(GetMaterialParameter<Int32>(*pMaterial, Names.UVSelector), Expected.ShaderAttribs.GetUVSelector());

        const RadientFloat2 UVScale = GetMaterialParameter<RadientFloat2>(*pMaterial, Names.UVScale);
        EXPECT_FLOAT_EQ(UVScale.x, Expected.UVScale.x);
        EXPECT_FLOAT_EQ(UVScale.y, Expected.UVScale.y);
        EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, Names.UVRotation), Expected.UVRotation);

        const RadientFloat2 UVBias =
            GetMaterialParameter<RadientFloat2>(*pMaterial, Names.UVBias);
        EXPECT_FLOAT_EQ(UVBias.x, Expected.ShaderAttribs.UBias);
        EXPECT_FLOAT_EQ(UVBias.y, Expected.ShaderAttribs.VBias);
        EXPECT_EQ(GetMaterialParameter<Uint32>(*pMaterial, Names.WrapU),
                  static_cast<Uint32>(Expected.ShaderAttribs.GetWrapUMode()));
        EXPECT_EQ(GetMaterialParameter<Uint32>(*pMaterial, Names.WrapV),
                  static_cast<Uint32>(Expected.ShaderAttribs.GetWrapVMode()));
    };

    ExpectTextureBinding(RadientStandardMaterialDiffuseTextureParameterNames,
                         Material.GetTextureAttrib(GLTF::DefaultDiffuseTextureAttribId));
    ExpectTextureBinding(RadientStandardMaterialSpecularGlossinessTextureParameterNames,
                         Material.GetTextureAttrib(GLTF::DefaultSpecularGlossinessTextureAttibId));

    RadientMaterialParameterHandle Handle;
    EXPECT_EQ(pMaterial->GetDefinition()->FindParameter(RadientStandardMaterialBaseColorFactorName, &Handle),
              RADIENT_STATUS_NOT_FOUND);
    EXPECT_EQ(pMaterial->GetDefinition()->FindParameter(RadientStandardMaterialMetallicRoughnessTextureName, &Handle),
              RADIENT_STATUS_NOT_FOUND);
}

TEST(RadientGLTFConverterTest, CreateMeshVertexDataRejectsInvalidArguments)
{
    const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};

    const AttributeData Normal{
        GLTF::NormalAttributeName,
        TINYGLTF_COMPONENT_TYPE_FLOAT,
        "VEC3",
        false,
        MakeBytes(TestNormals)};

    std::shared_ptr<GLTF::Document> pDocument = MakePrimitiveDocument({Normal});
    GLTF::TinyGltfModelView         GltfModel{pDocument->GetModel()};

    const GLTF::TinyGltfPrimitiveView Primitive = GetFirstPrimitive(pDocument);

    RadientGLTFConverter::MeshVertexDataResult Result =
        RadientGLTFConverter::CreateMeshVertexData(*pServices, GltfModel, Primitive, {});
    EXPECT_EQ(Result.Status, RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(Result.pVertexData, nullptr);

    Result = RadientGLTFConverter::CreateMeshVertexData(*pServices, GltfModel, Primitive, pDocument);
    ExpectDefaultResult(Result);
    EXPECT_EQ(pServices->VertexCallCount, 0u);
}

TEST(RadientGLTFConverterTest, CreateMeshVertexDataReturnsDefaultResultAfterPartialFailure)
{
    const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};

    const std::array<float, 6> ShortNormals{
        0.f, 0.f, 1.f,
        0.f, 1.f, 0.f};

    std::shared_ptr<GLTF::Document> pDocument = MakePrimitiveDocument({
        MakePositionAttribute(),
        AttributeData{
            GLTF::NormalAttributeName,
            TINYGLTF_COMPONENT_TYPE_FLOAT,
            "VEC3",
            false,
            MakeBytes(ShortNormals)},
    });
    GLTF::TinyGltfModelView         GltfModel{pDocument->GetModel()};

    RadientGLTFConverter::MeshVertexDataResult Result =
        RadientGLTFConverter::CreateMeshVertexData(*pServices, GltfModel, GetFirstPrimitive(pDocument), pDocument);

    // A mismatched normal count must leave the result empty even though the
    // position accessor passed validation.
    ExpectDefaultResult(Result);
}

TEST(RadientGLTFConverterTest, CreateMeshVertexDataComputesBoundingBox)
{
    const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};

    RadientGLTFConverter::MeshVertexDataResult Result;
    {
        std::shared_ptr<GLTF::Document> pDocument = MakePrimitiveDocument({MakePositionAttribute()});
        GLTF::TinyGltfModelView         GltfModel{pDocument->GetModel()};
        Result = RadientGLTFConverter::CreateMeshVertexData(*pServices, GltfModel, GetFirstPrimitive(pDocument), pDocument);
    }

    ASSERT_EQ(Result.Status, RADIENT_STATUS_OK);
    ASSERT_NE(Result.pVertexData, nullptr);
    ExpectFloat3Eq(Result.PositionBounds.Min, RadientFloat3{-1.f, -2.f, -3.f});
    ExpectFloat3Eq(Result.PositionBounds.Max, RadientFloat3{4.f, 5.f, 6.f});
}

// Sparse extrema describe the replacement (x = 2). Bounds must match the
// packed vertex even when conversion keeps the base position (x = 100).
TEST(RadientGLTFConverterTest, SparsePositionBoundsMatchPackedVertices)
{
    const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};
    std::array<float, 9>                             Positions = TestPositions;
    Positions[3]                                               = 100.f;
    AttributeData Attribute                                    = MakePositionAttribute();
    Attribute.Bytes                                            = MakeBytes(Positions);

    const std::shared_ptr<GLTF::Document> pDocument = MakePrimitiveDocument({Attribute});
    tinygltf::Model&                      Model     = const_cast<tinygltf::Model&>(pDocument->GetModel());
    Model.bufferViews.resize(3);
    Model.bufferViews[1].buffer     = 0;
    Model.bufferViews[1].byteOffset = AppendBytes(Model.buffers[0].data, std::array<float, 3>{2, -2, 6});
    Model.bufferViews[1].byteLength = sizeof(float3);
    Model.bufferViews[2].buffer     = 0;
    Model.bufferViews[2].byteOffset = AppendBytes(Model.buffers[0].data, std::array<Uint8, 1>{1});
    Model.bufferViews[2].byteLength = sizeof(Uint8);

    tinygltf::Accessor& Accessor          = Model.accessors[0];
    Accessor.maxValues[0]                 = 2;
    Accessor.sparse.isSparse              = true;
    Accessor.sparse.count                 = 1;
    Accessor.sparse.values.bufferView     = 1;
    Accessor.sparse.indices.bufferView    = 2;
    Accessor.sparse.indices.componentType = TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE;

    const GLTF::TinyGltfModelView                    GltfModel{Model};
    const RadientGLTFConverter::MeshVertexDataResult Result =
        RadientGLTFConverter::CreateMeshVertexData(*pServices, GltfModel, GetFirstPrimitive(pDocument), pDocument);
    ASSERT_EQ(Result.Status, RADIENT_STATUS_OK);
    ASSERT_NE(Result.pVertexData, nullptr);
    RadientMeshVertexSource& Source = static_cast<ConvertedVertexData*>(Result.pVertexData.RawPtr())->Source;
    ASSERT_EQ(Source.SetVertexAttributes(MakeDestinationLayout(GLTF::PositionAttributeName)), RADIENT_STATUS_OK);
    const std::vector<Uint8> Packed = PackAttributeBuffer(Source, 0);
    const float3             Vertex = ReadValue<float3>(Packed, sizeof(float3));
    ExpectFloat3Eq(Result.PositionBounds.Min, RadientFloat3{-1, -2, -3});
    ExpectFloat3Eq(Result.PositionBounds.Max, RadientFloat3{Vertex.x, 5, 6});
}

// Finite accessor extrema must not hide non-finite positions in a strided
// stream. Bounds computation must preserve the original bytes, including NaNs.
TEST(RadientGLTFConverterTest, ComputesBoundsFromFinitePositionsWithoutChangingVertices)
{
    const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};
    const float                                      NaN = std::numeric_limits<float>::quiet_NaN();
    for (bool AllInvalid : {false, true})
    {
        SCOPED_TRACE(AllInvalid);
        const std::array<float, 12> Positions{
            NaN, 1, 2, 42,
            5, AllInvalid ? NaN : 4.f, 3, 42,
            6, 8, AllInvalid ? NaN : 7.f, 42};
        AttributeData Attribute                   = MakePositionAttribute();
        Attribute.Bytes                           = MakeBytes(Positions);
        std::shared_ptr<GLTF::Document> pDocument = MakePrimitiveDocument({Attribute});
        tinygltf::Model&                Model     = const_cast<tinygltf::Model&>(pDocument->GetModel());
        Model.accessors[0].count                  = 3;
        Model.bufferViews[0].byteStride           = 4 * sizeof(float);
        const GLTF::TinyGltfModelView                    GltfModel{Model};
        const RadientGLTFConverter::MeshVertexDataResult Result =
            RadientGLTFConverter::CreateMeshVertexData(*pServices, GltfModel, GetFirstPrimitive(pDocument), pDocument);
        if (AllInvalid)
        {
            EXPECT_EQ(Result.Status, RADIENT_STATUS_INVALID_DATA);
            EXPECT_EQ(Result.pVertexData, nullptr);
            continue;
        }

        ASSERT_EQ(Result.Status, RADIENT_STATUS_OK);
        ASSERT_NE(Result.pVertexData, nullptr);
        EXPECT_TRUE(Result.HasNonFinitePositions);
        EXPECT_EQ(Result.PositionBounds, (RadientBounds{{5, 4, 3}, {6, 8, 7}}));
        RadientMeshVertexSource& Source = static_cast<ConvertedVertexData*>(Result.pVertexData.RawPtr())->Source;
        ASSERT_EQ(Source.SetVertexAttributes(MakeDestinationLayout(GLTF::PositionAttributeName)), RADIENT_STATUS_OK);
        const std::vector<Uint8> Packed = PackAttributeBuffer(Source, 0);
        ASSERT_EQ(Packed.size(), 3 * sizeof(float3));
        for (size_t i = 0; i < 3; ++i)
        {
            EXPECT_EQ(std::memcmp(Packed.data() + i * sizeof(float3), Positions.data() + i * 4, sizeof(float3)), 0);
        }
    }
}

TEST(RadientGLTFConverterTest, CreateMeshVertexDataPacksPositionAttribute)
{
    ExpectCreateMeshVertexDataPacksAttribute(
        MakePositionAttribute(),
        [](const std::vector<Uint8>& Buffer) {
            ExpectFloat3Eq(ReadValue<float3>(Buffer, 0), float3{-1.f, 2.f, 3.f});
        });
}

// The three axis normals map to the center and two edges of the octahedral encoding.
TEST(RadientGLTFConverterTest, CreateMeshVertexDataPacksNormalAttribute)
{
    ExpectCreateMeshVertexDataPacksAttribute(
        AttributeData{
            GLTF::NormalAttributeName,
            TINYGLTF_COMPONENT_TYPE_FLOAT,
            "VEC3",
            false,
            MakeBytes(TestNormals)},
        [](const std::vector<Uint8>& Buffer) {
            const std::array<Int16, 6> Expected{0, 0, 0, 32767, 32767, 0};
            EXPECT_EQ(Buffer, MakeBytes(Expected));
        });
}

TEST(RadientGLTFConverterTest, CreateMeshVertexDataPacksTexCoord0Attribute)
{
    ExpectCreateMeshVertexDataPacksAttribute(
        AttributeData{
            GLTF::Texcoord0AttributeName,
            TINYGLTF_COMPONENT_TYPE_FLOAT,
            "VEC2",
            false,
            MakeBytes(TestTexCoords0)},
        [](const std::vector<Uint8>& Buffer) {
            ExpectFloat2Eq(ReadValue<float2>(Buffer, 0), float2{0.25f, 0.5f});
        });
}

TEST(RadientGLTFConverterTest, CreateMeshVertexDataPacksTexCoord1Attribute)
{
    ExpectCreateMeshVertexDataPacksAttribute(
        AttributeData{
            GLTF::Texcoord1AttributeName,
            TINYGLTF_COMPONENT_TYPE_FLOAT,
            "VEC2",
            false,
            MakeBytes(TestTexCoords1)},
        [](const std::vector<Uint8>& Buffer) {
            ExpectFloat2Eq(ReadValue<float2>(Buffer, 0), float2{0.125f, 0.25f});
        });
}

// Widen unsigned byte joint indices without normalizing or sign-extending them.
TEST(RadientGLTFConverterTest, CreateMeshVertexDataPacksJointsAttribute)
{
    ExpectCreateMeshVertexDataPacksAttribute(
        AttributeData{
            GLTF::JointsAttributeName,
            TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE,
            "VEC4",
            false,
            MakeBytes(TestJoints)},
        [](const std::vector<Uint8>& Buffer) {
            const std::array<Uint16, 12> Expected{
                1, 2, 3, 4,
                5, 6, 7, 8,
                0, 127, 128, 255};
            EXPECT_EQ(Buffer, MakeBytes(Expected));
        });
}

// Quantize each floating-point weight independently to the nearest UNORM16 value.
TEST(RadientGLTFConverterTest, CreateMeshVertexDataPacksWeightsAttribute)
{
    ExpectCreateMeshVertexDataPacksAttribute(
        AttributeData{
            GLTF::WeightsAttributeName,
            TINYGLTF_COMPONENT_TYPE_FLOAT,
            "VEC4",
            false,
            MakeBytes(TestWeights)},
        [](const std::vector<Uint8>& Buffer) {
            const std::array<Uint16, 12> Expected{
                65535, 0, 0, 0,
                16384, 16384, 16384, 16384,
                0, 0, 32768, 32768};
            EXPECT_EQ(Buffer, MakeBytes(Expected));
        });
}

// UNORM8 weights expand exactly to UNORM16 by replicating each byte.
TEST(RadientGLTFConverterTest, CreateMeshVertexDataExpandsUNorm8Weights)
{
    const std::array<Uint8, 12> Weights{
        255, 0, 0, 0,
        1, 2, 4, 248,
        0, 0, 128, 127};
    ExpectCreateMeshVertexDataPacksAttribute(
        AttributeData{
            GLTF::WeightsAttributeName,
            TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE,
            "VEC4",
            true,
            MakeBytes(Weights)},
        [](const std::vector<Uint8>& Buffer) {
            const std::array<Uint16, 12> Expected{
                65535, 0, 0, 0,
                257, 514, 1028, 63736,
                0, 0, 32896, 32639};
            EXPECT_EQ(Buffer, MakeBytes(Expected));
        });
}

// Already packed UNORM16 weights must retain all bits.
TEST(RadientGLTFConverterTest, CreateMeshVertexDataPreservesUNorm16Weights)
{
    const std::array<Uint16, 12> Weights{
        65535, 0, 0, 0,
        1, 2, 3, 65529,
        0, 0, 32768, 32767};
    ExpectCreateMeshVertexDataPacksAttribute(
        AttributeData{
            GLTF::WeightsAttributeName,
            TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT,
            "VEC4",
            true,
            MakeBytes(Weights)},
        [&Weights](const std::vector<Uint8>& Buffer) {
            EXPECT_EQ(Buffer, MakeBytes(Weights));
        });
}

// Preserve all channels of a glTF UNORM8 color stream without requantization.
TEST(RadientGLTFConverterTest, CreateMeshVertexDataPacksColorAttribute)
{
    ExpectCreateMeshVertexDataPacksAttribute(
        AttributeData{
            GLTF::VertexColorAttributeName,
            TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE,
            "VEC4",
            true,
            MakeBytes(TestColors)},
        [](const std::vector<Uint8>& Buffer) {
            EXPECT_EQ(Buffer, MakeBytes(TestColors));
        });
}

// Preserve the sign of each glTF tangent when packing the renderer's vertex layout.
TEST(RadientGLTFConverterTest, CreateMeshVertexDataPacksTangentAttribute)
{
    ExpectCreateMeshVertexDataPacksAttribute(
        AttributeData{
            GLTF::TangentAttributeName,
            TINYGLTF_COMPONENT_TYPE_FLOAT,
            "VEC4",
            false,
            MakeBytes(TestTangents)},
        [](const std::vector<Uint8>& Buffer) {
            const std::array<Int16, 12> Expected{
                32767, 0, 0, 32767,
                0, 32767, 0, -32767,
                0, 0, 32767, 32767};
            EXPECT_EQ(Buffer, MakeBytes(Expected));
        });
}

TEST(RadientGLTFConverterTest, CreateMeshIndexDataPacksUint8Indices)
{
    const std::array<Uint8, 3> Indices{2, 1, 0};
    ExpectCreateMeshIndexDataPacksIndices(
        MakeIndexData(Indices, TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE),
        {2, 1, 0});
}

TEST(RadientGLTFConverterTest, CreateMeshIndexDataReturnsDefaultResultOnFailure)
{
    const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};

    std::shared_ptr<GLTF::Document>   pDocument = MakePrimitiveDocument({MakePositionAttribute()});
    GLTF::TinyGltfModelView           GltfModel{pDocument->GetModel()};
    const GLTF::TinyGltfPrimitiveView Primitive = GetFirstPrimitive(pDocument);

    RadientGLTFConverter::MeshIndexDataResult Result =
        RadientGLTFConverter::CreateMeshIndexData(*pServices, GltfModel, Primitive, {});
    EXPECT_EQ(Result.Status, RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(Result.pIndexData, nullptr);

    // No index accessor means there is no index data to convert or create.
    Result = RadientGLTFConverter::CreateMeshIndexData(*pServices, GltfModel, Primitive, pDocument);
    ExpectDefaultResult(Result);
    EXPECT_EQ(pServices->IndexCallCount, 0u);
}

TEST(RadientGLTFConverterTest, CreateMeshIndexDataPacksUint16Indices)
{
    const std::array<Uint16, 3> Indices{0, 2, 1};
    ExpectCreateMeshIndexDataPacksIndices(
        MakeIndexData(Indices, TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT),
        {0, 2, 1});
}

TEST(RadientGLTFConverterTest, CreateMeshIndexDataPacksUint32Indices)
{
    const std::array<Uint32, 3> Indices{1, 0, 2};
    ExpectCreateMeshIndexDataPacksIndices(
        MakeIndexData(Indices, TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT),
        {1, 0, 2});
}

TEST(RadientGLTFConverterTest, CreateMeshIndexDataRespectsIndexedPrimitiveModes)
{
    const std::array<IndexData, 3> IndexSources{
        MakeIndexData(std::array<Uint8, 6>{4, 2, 0, 5, 1, 3}, TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE),
        MakeIndexData(std::array<Uint16, 6>{4, 2, 0, 5, 1, 3}, TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT),
        MakeIndexData(std::array<Uint32, 6>{4, 2, 0, 5, 1, 3}, TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT)};

    for (const IndexData& Indices : IndexSources)
    {
        SCOPED_TRACE(Indices.ComponentType);
        ExpectCreateMeshIndexDataPacksIndices(Indices, {4, 2, 0, 5, 1, 3}, TINYGLTF_MODE_TRIANGLES);
        ExpectCreateMeshIndexDataPacksIndices(
            Indices, {4, 2, 0, 0, 2, 5, 0, 5, 1, 1, 5, 3}, TINYGLTF_MODE_TRIANGLE_STRIP);
        ExpectCreateMeshIndexDataPacksIndices(
            Indices, {4, 2, 0, 4, 0, 5, 4, 5, 1, 4, 1, 3}, TINYGLTF_MODE_TRIANGLE_FAN);
    }
}

TEST(RadientGLTFConverterTest, CreateMeshIndexDataPreservesDegenerateTrianglesAndStripParity)
{
    const IndexData Indices = MakeIndexData(
        std::array<Uint16, 6>{0, 0, 1, 2, 3, 4}, TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT);
    ExpectCreateMeshIndexDataPacksIndices(
        Indices, {0, 0, 1, 1, 0, 2, 1, 2, 3, 3, 2, 4}, TINYGLTF_MODE_TRIANGLE_STRIP);
    ExpectCreateMeshIndexDataPacksIndices(
        Indices, {0, 0, 1, 0, 1, 2, 0, 2, 3, 0, 3, 4}, TINYGLTF_MODE_TRIANGLE_FAN);
}

TEST(RadientGLTFConverterTest, CreateMeshIndexDataGeneratesNonindexedStripsAndFans)
{
    AttributeData Positions = MakePositionAttribute();
    Positions.Bytes.resize(6 * 3 * sizeof(float));
    for (int Mode : {TINYGLTF_MODE_TRIANGLE_STRIP, TINYGLTF_MODE_TRIANGLE_FAN})
    {
        SCOPED_TRACE(Mode);
        const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};
        RadientGLTFConverter::MeshIndexDataResult        Result;
        std::weak_ptr<GLTF::Document>                    WeakDocument;
        {
            std::shared_ptr<GLTF::Document> pDocument = MakePrimitiveDocument({Positions}, nullptr, Mode);
            WeakDocument                              = pDocument;
            const GLTF::TinyGltfModelView GltfModel{pDocument->GetModel()};
            Result = RadientGLTFConverter::CreateMeshIndexData(*pServices, GltfModel, GetFirstPrimitive(pDocument), pDocument);
        }

        ASSERT_EQ(Result.Status, RADIENT_STATUS_OK);
        ASSERT_NE(Result.pIndexData, nullptr);
        EXPECT_TRUE(WeakDocument.expired());
        EXPECT_EQ(Result.IndexCount, 12u);
        EXPECT_EQ(pServices->SourceIndexType, RADIENT_INDEX_TYPE_UINT16);
        const RadientMeshIndexSource& Source = static_cast<ConvertedIndexData*>(Result.pIndexData.RawPtr())->Source;
        if (Mode == TINYGLTF_MODE_TRIANGLE_STRIP)
            ExpectPackedIndices(Source, {0, 1, 2, 2, 1, 3, 2, 3, 4, 4, 3, 5});
        else
            ExpectPackedIndices(Source, {0, 1, 2, 0, 2, 3, 0, 3, 4, 0, 4, 5});
    }
}

TEST(RadientGLTFConverterTest, CreateMeshIndexDataSelectsGeneratedIndexWidthAtUint16Limit)
{
    for (int Mode : {TINYGLTF_MODE_TRIANGLE_STRIP, TINYGLTF_MODE_TRIANGLE_FAN})
    {
        SCOPED_TRACE(Mode);
        for (Uint32 VertexCount : {65536u, 65537u})
        {
            SCOPED_TRACE(VertexCount);
            AttributeData Positions = MakePositionAttribute();
            Positions.Bytes.resize(size_t{VertexCount} * 3 * sizeof(float));
            const std::shared_ptr<GLTF::Document>            pDocument = MakePrimitiveDocument({Positions}, nullptr, Mode);
            const GLTF::TinyGltfModelView                    GltfModel{pDocument->GetModel()};
            const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};
            const RadientGLTFConverter::MeshIndexDataResult  Result =
                RadientGLTFConverter::CreateMeshIndexData(*pServices, GltfModel, GetFirstPrimitive(pDocument), pDocument);

            ASSERT_EQ(Result.Status, RADIENT_STATUS_OK);
            ASSERT_NE(Result.pIndexData, nullptr);
            const RADIENT_INDEX_TYPE ExpectedType = VertexCount == 65536u ? RADIENT_INDEX_TYPE_UINT16 : RADIENT_INDEX_TYPE_UINT32;
            EXPECT_EQ(pServices->SourceIndexType, ExpectedType);
            EXPECT_EQ(Result.IndexCount, (VertexCount - 2) * 3);
            const RadientMeshIndexSource& Source = static_cast<ConvertedIndexData*>(Result.pIndexData.RawPtr())->Source;
            std::vector<Uint8>            PackedIndices(Source.GetIndexDataSize());
            ASSERT_EQ(Source.PackIndexData({PackedIndices.data(), Source.GetIndexDataSize()}), RADIENT_STATUS_OK);

            std::array<Uint32, 3> LastTriangle{VertexCount - 3, VertexCount - 2, VertexCount - 1};
            if (Mode == TINYGLTF_MODE_TRIANGLE_FAN)
                LastTriangle[0] = 0;
            else if ((VertexCount & 1u) == 0)
                std::swap(LastTriangle[0], LastTriangle[1]);
            const size_t IndexSize = ExpectedType == RADIENT_INDEX_TYPE_UINT16 ? sizeof(Uint16) : sizeof(Uint32);
            for (size_t Index = 0; Index < LastTriangle.size(); ++Index)
            {
                const size_t Offset = (Result.IndexCount - 3 + Index) * IndexSize;
                const Uint32 Value  = ExpectedType == RADIENT_INDEX_TYPE_UINT16 ?
                    ReadValue<Uint16>(PackedIndices, Offset) :
                    ReadValue<Uint32>(PackedIndices, Offset);
                EXPECT_EQ(Value, LastTriangle[Index]);
            }
        }
    }
}

TEST(RadientGLTFConverterTest, CreateMeshIndexDataRejectsInsufficientPrimitiveElements)
{
    const IndexData                                  Indices   = MakeIndexData(std::array<Uint16, 3>{0, 1, 2}, TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT);
    const std::shared_ptr<GLTF::Document>            pDocument = MakePrimitiveDocument({MakePositionAttribute()}, &Indices);
    const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};
    for (int Mode : {TINYGLTF_MODE_TRIANGLES, TINYGLTF_MODE_TRIANGLE_STRIP, TINYGLTF_MODE_TRIANGLE_FAN})
    {
        SCOPED_TRACE(Mode);
        for (bool Indexed : {false, true})
        {
            if (!Indexed && Mode == TINYGLTF_MODE_TRIANGLES)
                continue;
            SCOPED_TRACE(Indexed);
            for (size_t Count : {size_t{0}, size_t{1}, size_t{2}})
            {
                SCOPED_TRACE(Count);
                tinygltf::Model Model                  = pDocument->GetModel();
                Model.meshes[0].primitives[0].mode     = Mode;
                Model.meshes[0].primitives[0].indices  = Indexed ? 1 : -1;
                Model.accessors[Indexed ? 1 : 0].count = Count;
                const GLTF::TinyGltfModelView GltfModel{Model};
                ExpectDefaultResult(RadientGLTFConverter::CreateMeshIndexData(
                    *pServices, GltfModel, GltfModel.GetMesh(0).GetPrimitive(0), pDocument));
            }
        }
    }
    EXPECT_EQ(pServices->IndexCallCount, 0u);
}

TEST(RadientGLTFConverterTest, CreateMeshIndexDataRejectsExpandedCountOverflow)
{
    const IndexData                                  Indices   = MakeIndexData(std::array<Uint16, 3>{0, 1, 2}, TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT);
    const std::shared_ptr<GLTF::Document>            pDocument = MakePrimitiveDocument({MakePositionAttribute()}, &Indices);
    const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};
    for (int Mode : {TINYGLTF_MODE_TRIANGLE_STRIP, TINYGLTF_MODE_TRIANGLE_FAN})
    {
        SCOPED_TRACE(Mode);
        for (bool Indexed : {false, true})
        {
            SCOPED_TRACE(Indexed);
            tinygltf::Model Model                 = pDocument->GetModel();
            Model.meshes[0].primitives[0].mode    = Mode;
            Model.meshes[0].primitives[0].indices = Indexed ? 1 : -1;
            // Change metadata only: rejection must not allocate the expanded stream.
            Model.accessors[Indexed ? 1 : 0].count = size_t{(std::numeric_limits<Uint32>::max)()} / 3 + 3;
            const GLTF::TinyGltfModelView GltfModel{Model};
            ExpectDefaultResult(RadientGLTFConverter::CreateMeshIndexData(
                *pServices, GltfModel, GltfModel.GetMesh(0).GetPrimitive(0), pDocument));
        }
    }
    EXPECT_EQ(pServices->IndexCallCount, 0u);
}

TEST(RadientGLTFConverterTest, CreateMeshIndexDataRejectsUnsupportedPrimitiveModes)
{
    const IndexData                                  Indices   = MakeIndexData(std::array<Uint16, 3>{0, 1, 2}, TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT);
    const std::shared_ptr<GLTF::Document>            pDocument = MakePrimitiveDocument({MakePositionAttribute()}, &Indices);
    const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};
    for (int Mode : {TINYGLTF_MODE_POINTS, TINYGLTF_MODE_LINE, TINYGLTF_MODE_LINE_LOOP, TINYGLTF_MODE_LINE_STRIP, 7})
    {
        SCOPED_TRACE(Mode);
        tinygltf::Model Model              = pDocument->GetModel();
        Model.meshes[0].primitives[0].mode = Mode;
        const GLTF::TinyGltfModelView                   GltfModel{Model};
        const RadientGLTFConverter::MeshIndexDataResult Result =
            RadientGLTFConverter::CreateMeshIndexData(*pServices, GltfModel, GltfModel.GetMesh(0).GetPrimitive(0), pDocument);
        EXPECT_EQ(Result.Status, Mode == 7 ? RADIENT_STATUS_INVALID_DATA : RADIENT_STATUS_UNSUPPORTED);
        EXPECT_EQ(Result.pIndexData, nullptr);
        EXPECT_EQ(Result.IndexCount, 0u);
    }
    EXPECT_EQ(pServices->IndexCallCount, 0u);
}

TEST(RadientGLTFConverterTest, CreateMeshIndexDataKeepsCompleteTriangleListPrefix)
{
    const std::array<IndexData, 3> IndexSources{
        MakeIndexData(std::array<Uint8, 8>{0, 1, 2, 2, 0, 1, 1, 2}, TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE),
        MakeIndexData(std::array<Uint16, 8>{0, 1, 2, 2, 0, 1, 1, 2}, TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT),
        MakeIndexData(std::array<Uint32, 8>{0, 1, 2, 2, 0, 1, 1, 2}, TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT)};

    for (const IndexData& Source : IndexSources)
    {
        SCOPED_TRACE(Source.ComponentType);
        for (size_t Count : {size_t{4}, size_t{5}, size_t{7}, size_t{8}})
        {
            SCOPED_TRACE(Count);
            IndexData Indices = Source;
            Indices.Bytes.resize(Count * GetComponentSize(Indices.ComponentType));
            if (Count < 6)
                ExpectCreateMeshIndexDataPacksIndices(Indices, {0, 1, 2}, TINYGLTF_MODE_TRIANGLES);
            else
                ExpectCreateMeshIndexDataPacksIndices(Indices, {0, 1, 2, 2, 0, 1}, TINYGLTF_MODE_TRIANGLES);
        }
    }
}

TEST(RadientGLTFConverterTest, CreateMeshIndexDataValidatesIncompleteTriangleListTailSpan)
{
    const IndexData                                  Indices   = MakeIndexData(std::array<Uint16, 3>{0, 1, 2}, TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT);
    const std::shared_ptr<GLTF::Document>            pDocument = MakePrimitiveDocument({MakePositionAttribute()}, &Indices);
    const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};
    for (size_t Count : {size_t{4}, size_t{5}})
    {
        SCOPED_TRACE(Count);
        tinygltf::Model Model    = pDocument->GetModel();
        Model.accessors[1].count = Count;
        const GLTF::TinyGltfModelView GltfModel{Model};
        ExpectDefaultResult(RadientGLTFConverter::CreateMeshIndexData(
            *pServices, GltfModel, GltfModel.GetMesh(0).GetPrimitive(0), pDocument));
    }
    EXPECT_EQ(pServices->IndexCallCount, 0u);
}

TEST(RadientGLTFConverterTest, MeshDataConversionPreservesServiceStatusAndPendingHandles)
{
    const std::array<Uint16, 3>           Indices{2, 0, 1};
    const IndexData                       IndexSource = MakeIndexData(Indices, TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT);
    const std::shared_ptr<GLTF::Document> pDocument   = MakePrimitiveDocument({MakePositionAttribute()}, &IndexSource);
    const GLTF::TinyGltfModelView         GltfModel{pDocument->GetModel()};
    const GLTF::TinyGltfPrimitiveView     Primitive = GetFirstPrimitive(pDocument);

    for (RADIENT_STATUS Status : {RADIENT_STATUS_PENDING, RADIENT_STATUS_INVALID_ARGUMENT, RADIENT_STATUS_INVALID_OPERATION})
    {
        const RefCntAutoPtr<ConverterMeshImportServices> pServices{MakeNewRCObj<ConverterMeshImportServices>()()};
        pServices->Status = Status;
        const RadientGLTFConverter::MeshVertexDataResult Vertices =
            RadientGLTFConverter::CreateMeshVertexData(*pServices, GltfModel, Primitive, pDocument);
        const RadientGLTFConverter::MeshIndexDataResult IndicesResult =
            RadientGLTFConverter::CreateMeshIndexData(*pServices, GltfModel, Primitive, pDocument);
        const RADIENT_STATUS ExpectedStatus = Status == RADIENT_STATUS_INVALID_ARGUMENT ? RADIENT_STATUS_INVALID_DATA : Status;
        EXPECT_EQ(Vertices.Status, ExpectedStatus);
        EXPECT_EQ(IndicesResult.Status, ExpectedStatus);
        EXPECT_EQ(pServices->VertexCallCount, 1u);
        EXPECT_EQ(pServices->IndexCallCount, 1u);

        if (Status == RADIENT_STATUS_PENDING)
        {
            ASSERT_NE(Vertices.pVertexData, nullptr);
            ASSERT_NE(IndicesResult.pIndexData, nullptr);
            EXPECT_EQ(Vertices.VertexCount, TestVertexCount);
            EXPECT_EQ(IndicesResult.IndexCount, Indices.size());
            ExpectFloat3Eq(Vertices.PositionBounds.Min, RadientFloat3{-1.f, -2.f, -3.f});
            ExpectFloat3Eq(Vertices.PositionBounds.Max, RadientFloat3{4.f, 5.f, 6.f});
            ExpectPackedIndices(static_cast<ConvertedIndexData*>(IndicesResult.pIndexData.RawPtr())->Source, {2, 0, 1});
        }
        else
        {
            EXPECT_EQ(Vertices.pVertexData, nullptr);
            EXPECT_EQ(IndicesResult.pIndexData, nullptr);
            EXPECT_EQ(Vertices.VertexCount, 0u);
            EXPECT_EQ(IndicesResult.IndexCount, 0u);
            ExpectFloat3Eq(Vertices.PositionBounds.Min, RadientFloat3{});
            ExpectFloat3Eq(Vertices.PositionBounds.Max, RadientFloat3{});
        }
    }
}

TEST(RadientGLTFConverterTest, ExtractSceneGraphCopiesScenesNodesMeshesAndTransforms)
{
    RefCntAutoPtr<IRadientMeshAsset> pMesh = MakeTestMeshAsset("mesh://extract-scene-graph", 7);
    ASSERT_NE(pMesh, nullptr);

    GLTF::Model Model;
    Model.DefaultSceneId = 1;

    Model.Meshes.resize(1);
    Model.Meshes[0].Name      = "Triangle";
    Model.Meshes[0].pUserData = RefCntAutoPtr<IObject>{pMesh.RawPtr(), IID_Unknown};

    Model.Nodes.reserve(3);
    Model.Nodes.emplace_back(0);
    Model.Nodes.emplace_back(1);
    Model.Nodes.emplace_back(2);

    Model.Nodes[0].Name        = "Root";
    Model.Nodes[0].Translation = {1.f, 2.f, 3.f};
    Model.Nodes[0].Rotation    = QuaternionF::RotationFromAxisAngle(float3{0.f, 0.f, 1.f}, 0.5f);
    Model.Nodes[0].Scale       = {2.f, 3.f, 4.f};
    Model.Nodes[0].pMesh       = &Model.Meshes[0];
    Model.Nodes[0].Children    = {&Model.Nodes[1], &Model.Nodes[2]};

    Model.Nodes[1].Name        = "ChildA";
    Model.Nodes[1].Parent      = &Model.Nodes[0];
    Model.Nodes[1].Translation = {4.f, 5.f, 6.f};
    Model.Nodes[1].Visible     = false;

    Model.Nodes[2].Name   = "ChildB";
    Model.Nodes[2].Parent = &Model.Nodes[0];
    Model.Nodes[2].Scale  = {0.5f, 0.25f, 0.125f};

    Model.Scenes.resize(2);
    Model.Scenes[0].Name      = "UnusedScene";
    Model.Scenes[0].RootNodes = {&Model.Nodes[2]};
    Model.Scenes[1].Name      = "DefaultScene";
    Model.Scenes[1].RootNodes = {&Model.Nodes[0]};

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene), RADIENT_STATUS_OK);

    EXPECT_EQ(Scene.DefaultSceneId, 1u);

    ASSERT_EQ(Scene.Scenes.size(), 2u);
    EXPECT_EQ(Scene.Scenes[0].Name, "UnusedScene");
    ASSERT_EQ(Scene.Scenes[0].RootNodes.size(), 1u);
    EXPECT_EQ(Scene.Scenes[0].RootNodes[0], 2u);
    EXPECT_EQ(Scene.Scenes[1].Name, "DefaultScene");
    ASSERT_EQ(Scene.Scenes[1].RootNodes.size(), 1u);
    EXPECT_EQ(Scene.Scenes[1].RootNodes[0], 0u);

    ASSERT_EQ(Scene.Nodes.size(), 3u);
    EXPECT_EQ(Scene.Nodes[0].Name, "Root");
    EXPECT_EQ(Scene.Nodes[0].Visible, True);
    EXPECT_EQ(Scene.Nodes[0].pMesh, pMesh);
    ASSERT_EQ(Scene.Nodes[0].Children.size(), 2u);
    EXPECT_EQ(Scene.Nodes[0].Children[0], 1u);
    EXPECT_EQ(Scene.Nodes[0].Children[1], 2u);
    ExpectFloat3Near(Scene.Nodes[0].Transform.Position, {1.f, 2.f, 3.f});
    ExpectQuaternionNear(Scene.Nodes[0].Transform.Rotation,
                         {Model.Nodes[0].Rotation.q.x, Model.Nodes[0].Rotation.q.y, Model.Nodes[0].Rotation.q.z, Model.Nodes[0].Rotation.q.w});
    ExpectFloat3Near(Scene.Nodes[0].Transform.Scale, {2.f, 3.f, 4.f});

    EXPECT_EQ(Scene.Nodes[1].Name, "ChildA");
    EXPECT_EQ(Scene.Nodes[1].Visible, False);
    EXPECT_EQ(Scene.Nodes[1].pMesh, nullptr);
    EXPECT_TRUE(Scene.Nodes[1].Children.empty());
    ExpectFloat3Near(Scene.Nodes[1].Transform.Position, {4.f, 5.f, 6.f});

    EXPECT_EQ(Scene.Nodes[2].Name, "ChildB");
    EXPECT_EQ(Scene.Nodes[2].Visible, True);
    ExpectFloat3Near(Scene.Nodes[2].Transform.Scale, {0.5f, 0.25f, 0.125f});
}

TEST(RadientGLTFConverterTest, ExtractSceneGraphConvertsCameras)
{
    GLTF::Model Model;

    Model.Cameras.resize(2);
    Model.Cameras[0].Name                    = "Perspective";
    Model.Cameras[0].Type                    = GLTF::Camera::Projection::Perspective;
    Model.Cameras[0].Perspective.AspectRatio = 1.5f;
    Model.Cameras[0].Perspective.YFov        = 0.7f;
    Model.Cameras[0].Perspective.ZNear       = 0.2f;
    Model.Cameras[0].Perspective.ZFar        = 250.f;

    Model.Cameras[1].Name               = "Orthographic";
    Model.Cameras[1].Type               = GLTF::Camera::Projection::Orthographic;
    Model.Cameras[1].Orthographic.XMag  = 4.f;
    Model.Cameras[1].Orthographic.YMag  = 3.f;
    Model.Cameras[1].Orthographic.ZNear = 0.5f;
    Model.Cameras[1].Orthographic.ZFar  = 500.f;

    Model.Nodes.reserve(2);
    Model.Nodes.emplace_back(0);
    Model.Nodes.emplace_back(1);
    Model.Nodes[0].Name    = "PerspectiveNode";
    Model.Nodes[0].pCamera = &Model.Cameras[0];
    Model.Nodes[1].Name    = "OrthographicNode";
    Model.Nodes[1].pCamera = &Model.Cameras[1];

    Model.Scenes.resize(1);
    Model.Scenes[0].RootNodes = {&Model.Nodes[0], &Model.Nodes[1]};

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Nodes.size(), 2u);
    ASSERT_TRUE(Scene.Nodes[0].Camera.has_value());
    EXPECT_EQ(Scene.Nodes[0].Camera->Projection, RADIENT_CAMERA_PROJECTION_PERSPECTIVE);
    ExpectFloat2Near(Scene.Nodes[0].Camera->ClippingRange, {0.2f, 250.f});
    EXPECT_NEAR(Scene.Nodes[0].Camera->HorizontalAperture,
                Scene.Nodes[0].Camera->VerticalAperture * 1.5f,
                EPSILON);
    EXPECT_NEAR(Scene.Nodes[0].Camera->FocalLength,
                Scene.Nodes[0].Camera->VerticalAperture / (2.f * std::tan(0.7f * 0.5f)),
                EPSILON);

    ASSERT_TRUE(Scene.Nodes[1].Camera.has_value());
    EXPECT_EQ(Scene.Nodes[1].Camera->Projection, RADIENT_CAMERA_PROJECTION_ORTHOGRAPHIC);
    EXPECT_NEAR(Scene.Nodes[1].Camera->HorizontalAperture, 8.f, EPSILON);
    EXPECT_NEAR(Scene.Nodes[1].Camera->VerticalAperture, 6.f, EPSILON);
    ExpectFloat2Near(Scene.Nodes[1].Camera->ClippingRange, {0.5f, 500.f});
}

TEST(RadientGLTFConverterTest, ExtractSceneGraphConvertsLights)
{
    GLTF::Model Model;

    Model.Lights.resize(3);
    Model.Lights[0].Name      = "Sun";
    Model.Lights[0].Type      = GLTF::Light::TYPE::DIRECTIONAL;
    Model.Lights[0].Color     = {1.f, 0.8f, 0.6f};
    Model.Lights[0].Intensity = 2.f;

    Model.Lights[1].Name      = "Point";
    Model.Lights[1].Type      = GLTF::Light::TYPE::POINT;
    Model.Lights[1].Color     = {0.2f, 0.3f, 1.f};
    Model.Lights[1].Intensity = 3.f;
    Model.Lights[1].Range     = 10.f;

    Model.Lights[2].Name           = "Spot";
    Model.Lights[2].Type           = GLTF::Light::TYPE::SPOT;
    Model.Lights[2].Color          = {1.f, 1.f, 1.f};
    Model.Lights[2].Intensity      = 4.f;
    Model.Lights[2].InnerConeAngle = 0.1f;
    Model.Lights[2].OuterConeAngle = 0.4f;

    Model.Nodes.reserve(3);
    Model.Nodes.emplace_back(0);
    Model.Nodes.emplace_back(1);
    Model.Nodes.emplace_back(2);
    Model.Nodes[0].Name   = "DirectionalNode";
    Model.Nodes[0].pLight = &Model.Lights[0];
    Model.Nodes[1].Name   = "PointNode";
    Model.Nodes[1].pLight = &Model.Lights[1];
    Model.Nodes[2].Name   = "SpotNode";
    Model.Nodes[2].pLight = &Model.Lights[2];

    Model.Scenes.resize(1);
    Model.Scenes[0].RootNodes = {&Model.Nodes[0], &Model.Nodes[1], &Model.Nodes[2]};

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Nodes.size(), 3u);

    ASSERT_TRUE(Scene.Nodes[0].Light.has_value());
    EXPECT_EQ(Scene.Nodes[0].Light->Type, RADIENT_LIGHT_TYPE_DIRECTIONAL);
    ExpectFloat3Near(Scene.Nodes[0].Light->Color, {1.f, 0.8f, 0.6f});
    EXPECT_NEAR(Scene.Nodes[0].Light->Intensity, 2.f, EPSILON);

    ASSERT_TRUE(Scene.Nodes[1].Light.has_value());
    EXPECT_EQ(Scene.Nodes[1].Light->Type, RADIENT_LIGHT_TYPE_POINT);
    ExpectFloat3Near(Scene.Nodes[1].Light->Color, {0.2f, 0.3f, 1.f});
    EXPECT_NEAR(Scene.Nodes[1].Light->Intensity, 3.f, EPSILON);
    EXPECT_NEAR(Scene.Nodes[1].Light->Range, 10.f, EPSILON);

    ASSERT_TRUE(Scene.Nodes[2].Light.has_value());
    EXPECT_EQ(Scene.Nodes[2].Light->Type, RADIENT_LIGHT_TYPE_SPOT);
    ExpectFloat3Near(Scene.Nodes[2].Light->Color, {1.f, 1.f, 1.f});
    EXPECT_NEAR(Scene.Nodes[2].Light->Intensity, 4.f, EPSILON);
    EXPECT_NEAR(Scene.Nodes[2].Light->InnerConeAngle, 0.1f, EPSILON);
    EXPECT_NEAR(Scene.Nodes[2].Light->OuterConeAngle, 0.4f, EPSILON);
}

TEST(RadientGLTFConverterTest, ExtractSceneGraphCreatesSkinWithCompleteJointHierarchy)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    RefCntAutoPtr<IRadientMeshAsset> pMesh = MakeTestMeshAsset("mesh://skinned", 1);
    ASSERT_NE(pMesh, nullptr);

    GLTF::Model Model;
    Model.Meshes.resize(1);
    Model.Meshes[0].pUserData = RefCntAutoPtr<IObject>{pMesh.RawPtr(), IID_Unknown};

    Model.Nodes.reserve(5);
    for (int NodeIndex = 0; NodeIndex < 5; ++NodeIndex)
        Model.Nodes.emplace_back(NodeIndex);

    Model.Nodes[0].Name        = "Root";
    Model.Nodes[0].Translation = {1.f, 0.f, 0.f};
    Model.Nodes[0].Children    = {&Model.Nodes[1]};

    Model.Nodes[1].Name        = "NonJointAncestor";
    Model.Nodes[1].Parent      = &Model.Nodes[0];
    Model.Nodes[1].Translation = {0.f, 2.f, 0.f};
    Model.Nodes[1].Children    = {&Model.Nodes[2]};

    Model.Nodes[2].Name        = "JointA";
    Model.Nodes[2].Parent      = &Model.Nodes[1];
    Model.Nodes[2].Translation = {0.f, 0.f, 3.f};
    Model.Nodes[2].Children    = {&Model.Nodes[3]};

    Model.Nodes[3].Name   = "JointB";
    Model.Nodes[3].Parent = &Model.Nodes[2];
    Model.Nodes[3].Scale  = {2.f, 3.f, 4.f};

    Model.Skins.resize(1);
    Model.Skins[0].Name          = "Character";
    Model.Skins[0].pSkeletonRoot = &Model.Nodes[2];
    Model.Skins[0].Joints        = {&Model.Nodes[2], &Model.Nodes[3]};

    Model.Nodes[4].Name  = "SkinnedMesh";
    Model.Nodes[4].pMesh = &Model.Meshes[0];
    Model.Nodes[4].pSkin = &Model.Skins[0];

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Joint motion";

    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers.back().Inputs = {2.f, 4.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers.back(), 3, {0.f, 0.f, 3.f, 2.f, 0.f, 3.f});

    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::CUBICSPLINE);
    Animation.Samplers.back().Inputs = {2.f, 4.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers.back(), 4, {0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 0.f});

    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::STEP);
    Animation.Samplers.back().Inputs = {2.f, 4.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers.back(), 3, {2.f, 3.f, 4.f, 5.f, 6.f, 7.f});

    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[2], 0);
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::ROTATION, &Model.Nodes[3], 1);
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::SCALE, &Model.Nodes[3], 2);

    Model.Scenes.resize(1);
    Model.Scenes[0].RootNodes = {&Model.Nodes[0], &Model.Nodes[4]};

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Skins.size(), 1u);
    ASSERT_NE(Scene.Skins[0], nullptr);
    EXPECT_EQ(Scene.Nodes[4].SkinIndex, 0u);

    const RadientSkinDesc& SkinDesc = Scene.Skins[0]->GetDesc();
    ASSERT_NE(SkinDesc.pSkeleton, nullptr);
    ASSERT_EQ(SkinDesc.JointCount, 2u);
    EXPECT_EQ(SkinDesc.pJoints[0].SkeletonJointIndex, 2u);
    EXPECT_EQ(SkinDesc.pJoints[1].SkeletonJointIndex, 3u);
    EXPECT_EQ(SkinDesc.pJoints[0].InverseBindMatrix, RadientMatrix4x4{});
    EXPECT_EQ(SkinDesc.pJoints[1].InverseBindMatrix, RadientMatrix4x4{});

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
    ExpectFloat3Near(SkeletonDesc.pJoints[0].LocalRestTransform.Position, {1.f, 0.f, 0.f});
    ExpectFloat3Near(SkeletonDesc.pJoints[1].LocalRestTransform.Position, {0.f, 2.f, 0.f});
    ExpectFloat3Near(SkeletonDesc.pJoints[2].LocalRestTransform.Position, {0.f, 0.f, 3.f});
    ExpectFloat3Near(SkeletonDesc.pJoints[3].LocalRestTransform.Scale, {2.f, 3.f, 4.f});

    ASSERT_EQ(Scene.Animations.size(), 1u);
    const RadientImport::ImportedAnimation& ImportedAnimation = Scene.Animations[0];
    ASSERT_NE(ImportedAnimation.pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = ImportedAnimation.pClip->GetDesc();
    EXPECT_STREQ(ClipDesc.Name, "Joint motion");
    EXPECT_FLOAT_EQ(ClipDesc.Duration, 2.f);
    ASSERT_EQ(ClipDesc.TargetCount, 2u);
    ASSERT_NE(ClipDesc.pTargets, nullptr);
    ASSERT_EQ(ClipDesc.SamplerCount, 3u);
    ASSERT_NE(ClipDesc.pSamplers, nullptr);
    ASSERT_EQ(ClipDesc.ChannelCount, 3u);
    ASSERT_NE(ClipDesc.pChannels, nullptr);

    const Uint32 JointATargetIndex = FindAnimationTargetIndex(ClipDesc, RadientNodeAnimationSchemaID, 2u);
    const Uint32 JointBTargetIndex = FindAnimationTargetIndex(ClipDesc, RadientNodeAnimationSchemaID, 3u);
    ASSERT_NE(JointATargetIndex, InvalidRadientAnimationTargetIndex);
    ASSERT_NE(JointBTargetIndex, InvalidRadientAnimationTargetIndex);
    EXPECT_STREQ(ClipDesc.pTargets[JointATargetIndex].Name, "JointA");
    EXPECT_STREQ(ClipDesc.pTargets[JointBTargetIndex].Name, "JointB");

    const RadientAnimationChannelDesc* const pTranslationChannel =
        FindAnimationChannel(ClipDesc, JointATargetIndex, RadientNodeTranslationPropertyName);
    const RadientAnimationChannelDesc* const pRotationChannel =
        FindAnimationChannel(ClipDesc, JointBTargetIndex, RadientNodeRotationPropertyName);
    const RadientAnimationChannelDesc* const pScaleChannel =
        FindAnimationChannel(ClipDesc, JointBTargetIndex, RadientNodeScalePropertyName);
    ASSERT_NE(pTranslationChannel, nullptr);
    ASSERT_NE(pRotationChannel, nullptr);
    ASSERT_NE(pScaleChannel, nullptr);
    EXPECT_EQ(pTranslationChannel->FirstArrayElement, 0u);
    EXPECT_EQ(pRotationChannel->FirstArrayElement, 0u);
    EXPECT_EQ(pScaleChannel->FirstArrayElement, 0u);
    ASSERT_LT(pTranslationChannel->SamplerIndex, ClipDesc.SamplerCount);
    ASSERT_LT(pRotationChannel->SamplerIndex, ClipDesc.SamplerCount);
    ASSERT_LT(pScaleChannel->SamplerIndex, ClipDesc.SamplerCount);

    const RadientAnimationSamplerDesc& TranslationSampler =
        ClipDesc.pSamplers[pTranslationChannel->SamplerIndex];
    EXPECT_EQ(TranslationSampler.Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT3);
    EXPECT_EQ(TranslationSampler.Value.ArraySize, 1u);
    EXPECT_EQ(TranslationSampler.Interpolation, RADIENT_ANIMATION_INTERPOLATION_LINEAR);
    ASSERT_EQ(TranslationSampler.KeyframeCount, 2u);
    EXPECT_EQ(TranslationSampler.ValueDataSize, sizeof(RadientFloat3) * 2u);
    ASSERT_NE(TranslationSampler.pTimes, nullptr);
    EXPECT_FLOAT_EQ(TranslationSampler.pTimes[0], 0.f);
    EXPECT_FLOAT_EQ(TranslationSampler.pTimes[1], 2.f);
    ASSERT_NE(TranslationSampler.pValues, nullptr);
    const auto* const pTranslations = static_cast<const RadientFloat3*>(TranslationSampler.pValues);
    ExpectFloat3Near(pTranslations[0], {0.f, 0.f, 3.f});
    ExpectFloat3Near(pTranslations[1], {2.f, 0.f, 3.f});

    const RadientAnimationSamplerDesc& RotationSampler =
        ClipDesc.pSamplers[pRotationChannel->SamplerIndex];
    EXPECT_EQ(RotationSampler.Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT4);
    EXPECT_EQ(RotationSampler.Value.ArraySize, 1u);
    EXPECT_EQ(RotationSampler.Interpolation, RADIENT_ANIMATION_INTERPOLATION_CUBIC_SPLINE);
    ASSERT_EQ(RotationSampler.KeyframeCount, 2u);
    EXPECT_EQ(RotationSampler.ValueDataSize, sizeof(RadientQuaternion) * 6u);
    ASSERT_NE(RotationSampler.pTimes, nullptr);
    EXPECT_FLOAT_EQ(RotationSampler.pTimes[0], 0.f);
    EXPECT_FLOAT_EQ(RotationSampler.pTimes[1], 2.f);
    ASSERT_NE(RotationSampler.pValues, nullptr);
    const auto* const pRotations = static_cast<const RadientQuaternion*>(RotationSampler.pValues);
    ExpectQuaternionNear(pRotations[1], {0.f, 0.f, 0.f, 1.f});
    ExpectQuaternionNear(pRotations[4], {0.f, 0.f, 1.f, 0.f});

    const RadientAnimationSamplerDesc& ScaleSampler =
        ClipDesc.pSamplers[pScaleChannel->SamplerIndex];
    EXPECT_EQ(ScaleSampler.Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT3);
    EXPECT_EQ(ScaleSampler.Value.ArraySize, 1u);
    EXPECT_EQ(ScaleSampler.Interpolation, RADIENT_ANIMATION_INTERPOLATION_STEP);
    ASSERT_EQ(ScaleSampler.KeyframeCount, 2u);
    EXPECT_EQ(ScaleSampler.ValueDataSize, sizeof(RadientFloat3) * 2u);
    ASSERT_NE(ScaleSampler.pTimes, nullptr);
    EXPECT_FLOAT_EQ(ScaleSampler.pTimes[0], 0.f);
    EXPECT_FLOAT_EQ(ScaleSampler.pTimes[1], 2.f);
    ASSERT_NE(ScaleSampler.pValues, nullptr);
    const auto* const pScales = static_cast<const RadientFloat3*>(ScaleSampler.pValues);
    ExpectFloat3Near(pScales[0], {2.f, 3.f, 4.f});
    ExpectFloat3Near(pScales[1], {5.f, 6.f, 7.f});

    ASSERT_EQ(ImportedAnimation.SkinMappings.size(), 1u);
    const RadientImport::ImportedAnimationSkinMapping* const pSkinMapping =
        FindAnimationSkinMapping(ImportedAnimation, 0u);
    ASSERT_NE(pSkinMapping, nullptr);
    ASSERT_EQ(pSkinMapping->JointMappings.size(), 2u);
    const RadientAnimationDestinationMappingDesc* const pJointAMapping =
        FindJointMapping(*pSkinMapping, JointATargetIndex);
    const RadientAnimationDestinationMappingDesc* const pJointBMapping =
        FindJointMapping(*pSkinMapping, JointBTargetIndex);
    ASSERT_NE(pJointAMapping, nullptr);
    ASSERT_NE(pJointBMapping, nullptr);
    EXPECT_EQ(pJointAMapping->DestinationElement, 2u);
    EXPECT_EQ(pJointBMapping->DestinationElement, 3u);
}

TEST(RadientGLTFConverterTest, ExtractSceneGraphCreatesGenericAnimationWithoutSkins)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Nodes.emplace_back(0);
    Model.Nodes[0].Name = "AnimatedNode";

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Node motion";
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[0].Inputs = {2.f, 4.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 3, {1.f, 2.f, 3.f, 4.f, 5.f, 6.f});
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::STEP);
    Animation.Samplers[1].Inputs = {3.f, 5.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[1], 3, {1.f, 1.f, 1.f, 2.f, 2.f, 2.f});
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[0], 0);
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::SCALE, &Model.Nodes[0], 1);

    Model.Scenes.resize(1);
    Model.Scenes[0].RootNodes = {&Model.Nodes[0]};

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    EXPECT_TRUE(Scene.Skins.empty());
    ASSERT_EQ(Scene.Animations.size(), 1u);
    const RadientImport::ImportedAnimation& ImportedAnimation = Scene.Animations[0];
    EXPECT_TRUE(ImportedAnimation.SkinMappings.empty());

    ASSERT_NE(ImportedAnimation.pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = ImportedAnimation.pClip->GetDesc();
    EXPECT_STREQ(ClipDesc.Name, "Node motion");
    EXPECT_FLOAT_EQ(ClipDesc.Duration, 3.f);
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    ASSERT_EQ(ClipDesc.SamplerCount, 2u);
    ASSERT_EQ(ClipDesc.ChannelCount, 2u);

    const Uint32 NodeTargetIndex = FindAnimationTargetIndex(ClipDesc, RadientNodeAnimationSchemaID, 0u);
    ASSERT_NE(NodeTargetIndex, InvalidRadientAnimationTargetIndex);
    EXPECT_STREQ(ClipDesc.pTargets[NodeTargetIndex].Name, "AnimatedNode");
    const RadientAnimationChannelDesc* const pTranslationChannel =
        FindAnimationChannel(ClipDesc, NodeTargetIndex, RadientNodeTranslationPropertyName);
    ASSERT_NE(pTranslationChannel, nullptr);
    ASSERT_LT(pTranslationChannel->SamplerIndex, ClipDesc.SamplerCount);

    const RadientAnimationSamplerDesc& Sampler = ClipDesc.pSamplers[pTranslationChannel->SamplerIndex];
    EXPECT_EQ(Sampler.Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT3);
    EXPECT_EQ(Sampler.Value.ArraySize, 1u);
    EXPECT_EQ(Sampler.Interpolation, RADIENT_ANIMATION_INTERPOLATION_LINEAR);
    ASSERT_EQ(Sampler.KeyframeCount, 2u);
    ASSERT_NE(Sampler.pTimes, nullptr);
    EXPECT_FLOAT_EQ(Sampler.pTimes[0], 0.f);
    EXPECT_FLOAT_EQ(Sampler.pTimes[1], 2.f);

    const RadientAnimationChannelDesc* const pScaleChannel =
        FindAnimationChannel(ClipDesc, NodeTargetIndex, RadientNodeScalePropertyName);
    ASSERT_NE(pScaleChannel, nullptr);
    ASSERT_LT(pScaleChannel->SamplerIndex, ClipDesc.SamplerCount);
    const RadientAnimationSamplerDesc& ScaleSampler = ClipDesc.pSamplers[pScaleChannel->SamplerIndex];
    EXPECT_EQ(ScaleSampler.Interpolation, RADIENT_ANIMATION_INTERPOLATION_STEP);
    ASSERT_EQ(ScaleSampler.KeyframeCount, 2u);
    ASSERT_NE(ScaleSampler.pTimes, nullptr);
    EXPECT_FLOAT_EQ(ScaleSampler.pTimes[0], 1.f);
    EXPECT_FLOAT_EQ(ScaleSampler.pTimes[1], 3.f);
}

TEST(RadientGLTFConverterTest, ImportsNodeVisibilityAnimationPointer)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Nodes.emplace_back(0);
    Model.Nodes[0].Name = "AnimatedNode";
    Model.Skins.resize(1);
    Model.Skins[0].pSkeletonRoot = &Model.Nodes[0];
    Model.Skins[0].Joints        = {&Model.Nodes[0]};

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Visibility";
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::STEP);
    Animation.Samplers[0].Inputs = {2.f, 4.f};
    SetAnimationSamplerOutputData(
        Animation.Samplers[0], VT_UINT8, 1, std::initializer_list<Uint8>{0, 7});
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::NODE,
        &Model.Nodes[0],
        "/extensions/KHR_node_visibility/visible",
        0);

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Animations.size(), 1u);
    ASSERT_EQ(Scene.Skins.size(), 1u);
    EXPECT_TRUE(Scene.Animations[0].SkinMappings.empty());
    ASSERT_NE(Scene.Animations[0].pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = Scene.Animations[0].pClip->GetDesc();
    EXPECT_STREQ(ClipDesc.Name, "Visibility");
    EXPECT_FLOAT_EQ(ClipDesc.Duration, 2.f);
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    ASSERT_EQ(ClipDesc.SamplerCount, 1u);
    ASSERT_EQ(ClipDesc.ChannelCount, 1u);

    const Uint32 NodeTargetIndex = FindAnimationTargetIndex(
        ClipDesc, RadientNodeAnimationSchemaID, 0u);
    ASSERT_NE(NodeTargetIndex, InvalidRadientAnimationTargetIndex);
    EXPECT_STREQ(ClipDesc.pTargets[NodeTargetIndex].Name, "AnimatedNode");

    const RadientAnimationChannelDesc* const pVisibilityChannel =
        FindAnimationChannel(ClipDesc, NodeTargetIndex, RadientNodeVisibilityPropertyName);
    ASSERT_NE(pVisibilityChannel, nullptr);
    ASSERT_LT(pVisibilityChannel->SamplerIndex, ClipDesc.SamplerCount);

    const RadientAnimationSamplerDesc& VisibilitySampler =
        ClipDesc.pSamplers[pVisibilityChannel->SamplerIndex];
    EXPECT_EQ(VisibilitySampler.Value.Type, RADIENT_ANIMATION_VALUE_TYPE_BOOL);
    EXPECT_EQ(VisibilitySampler.Value.ArraySize, 1u);
    EXPECT_EQ(VisibilitySampler.Interpolation, RADIENT_ANIMATION_INTERPOLATION_STEP);
    ASSERT_EQ(VisibilitySampler.KeyframeCount, 2u);
    EXPECT_EQ(VisibilitySampler.ValueDataSize, 2u * sizeof(Uint8));
    ASSERT_NE(VisibilitySampler.pTimes, nullptr);
    EXPECT_FLOAT_EQ(VisibilitySampler.pTimes[0], 0.f);
    EXPECT_FLOAT_EQ(VisibilitySampler.pTimes[1], 2.f);
    ASSERT_NE(VisibilitySampler.pValues, nullptr);
    const auto* const pVisibilityValues = static_cast<const Uint8*>(VisibilitySampler.pValues);
    EXPECT_EQ(pVisibilityValues[0], 0u);
    EXPECT_EQ(pVisibilityValues[1], 1u);
}


TEST(RadientGLTFConverterTest, ImportsStandardMaterialAnimationPointerProperties)
{
    struct PropertyCase
    {
        const char*              Path;
        const char*              Property;
        Uint32                   Components;
        Uint32                   MaterialIndex = 0;
        RadientAnimationSchemaID Schema        = RadientMaterialAnimationSchemaID;
    };
    const PropertyCase Cases[] = {
        {"/pbrMetallicRoughness/baseColorFactor", RadientStandardMaterialBaseColorFactorName, 4},
        {"/pbrMetallicRoughness/metallicFactor", RadientStandardMaterialMetallicFactorName, 1},
        {"/pbrMetallicRoughness/roughnessFactor", RadientStandardMaterialRoughnessFactorName, 1},
        {"/emissiveFactor", RadientStandardMaterialEmissiveFactorName, 3},
        {"/normalTexture/scale", RadientStandardMaterialNormalScaleName, 1},
        {"/occlusionTexture/strength", RadientStandardMaterialOcclusionStrengthName, 1},
        {"/alphaCutoff", RadientSurfaceMaterialAlphaCutoffPropertyName, 1, 0, RadientSurfaceMaterialAnimationSchemaID},
        {"/extensions/KHR_materials_clearcoat/clearcoatFactor", RadientStandardMaterialClearCoatFactorName, 1},
        {"/extensions/KHR_materials_clearcoat/clearcoatRoughnessFactor", RadientStandardMaterialClearCoatRoughnessFactorName, 1},
        {"/extensions/KHR_materials_clearcoat/clearcoatNormalTexture/scale", RadientStandardMaterialClearCoatNormalScaleName, 1},
        {"/extensions/KHR_materials_sheen/sheenColorFactor", RadientStandardMaterialSheenColorFactorName, 3},
        {"/extensions/KHR_materials_sheen/sheenRoughnessFactor", RadientStandardMaterialSheenRoughnessFactorName, 1},
        {"/extensions/KHR_materials_specular/specularFactor", RadientStandardMaterialSpecularWeightName, 1},
        {"/extensions/KHR_materials_specular/specularColorFactor", RadientStandardMaterialSpecularColorFactorName, 3},
        {"/extensions/KHR_materials_anisotropy/anisotropyStrength", RadientStandardMaterialAnisotropyStrengthName, 1},
        {"/extensions/KHR_materials_anisotropy/anisotropyRotation", RadientStandardMaterialAnisotropyRotationName, 1},
        {"/extensions/KHR_materials_iridescence/iridescenceFactor", RadientStandardMaterialIridescenceFactorName, 1},
        {"/extensions/KHR_materials_iridescence/iridescenceIor", RadientStandardMaterialIridescenceIORName, 1},
        {"/extensions/KHR_materials_iridescence/iridescenceThicknessMinimum", RadientStandardMaterialIridescenceThicknessMinimumName, 1},
        {"/extensions/KHR_materials_iridescence/iridescenceThicknessMaximum", RadientStandardMaterialIridescenceThicknessMaximumName, 1},
        {"/extensions/KHR_materials_transmission/transmissionFactor", RadientStandardMaterialTransmissionFactorName, 1},
        {"/extensions/KHR_materials_ior/ior", RadientStandardMaterialIORName, 1},
        {"/extensions/KHR_materials_volume/thicknessFactor", RadientStandardMaterialThicknessFactorName, 1},
        {"/extensions/KHR_materials_volume/attenuationColor", RadientStandardMaterialAttenuationColorName, 3},
        {"/extensions/KHR_materials_volume/attenuationDistance", RadientStandardMaterialAttenuationDistanceName, 1},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/diffuseFactor", RadientStandardMaterialDiffuseFactorName, 4, 1},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/specularFactor", RadientStandardMaterialSpecularFactorName, 3, 1},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/glossinessFactor", RadientStandardMaterialGlossinessFactorName, 1, 1},
        {"/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialBaseColorTextureUVBiasName, 2},
        {"/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialBaseColorTextureUVScaleName, 2},
        {"/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialBaseColorTextureUVRotationName, 1},
        {"/pbrMetallicRoughness/metallicRoughnessTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialMetallicRoughnessTextureUVBiasName, 2},
        {"/pbrMetallicRoughness/metallicRoughnessTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialMetallicRoughnessTextureUVScaleName, 2},
        {"/pbrMetallicRoughness/metallicRoughnessTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialMetallicRoughnessTextureUVRotationName, 1},
        {"/normalTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialNormalTextureUVBiasName, 2},
        {"/normalTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialNormalTextureUVScaleName, 2},
        {"/normalTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialNormalTextureUVRotationName, 1},
        {"/occlusionTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialOcclusionTextureUVBiasName, 2},
        {"/occlusionTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialOcclusionTextureUVScaleName, 2},
        {"/occlusionTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialOcclusionTextureUVRotationName, 1},
        {"/emissiveTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialEmissiveTextureUVBiasName, 2},
        {"/emissiveTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialEmissiveTextureUVScaleName, 2},
        {"/emissiveTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialEmissiveTextureUVRotationName, 1},
        {"/extensions/KHR_materials_clearcoat/clearcoatTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialClearCoatTextureUVBiasName, 2},
        {"/extensions/KHR_materials_clearcoat/clearcoatTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialClearCoatTextureUVScaleName, 2},
        {"/extensions/KHR_materials_clearcoat/clearcoatTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialClearCoatTextureUVRotationName, 1},
        {"/extensions/KHR_materials_clearcoat/clearcoatRoughnessTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialClearCoatRoughnessTextureUVBiasName, 2},
        {"/extensions/KHR_materials_clearcoat/clearcoatRoughnessTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialClearCoatRoughnessTextureUVScaleName, 2},
        {"/extensions/KHR_materials_clearcoat/clearcoatRoughnessTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialClearCoatRoughnessTextureUVRotationName, 1},
        {"/extensions/KHR_materials_clearcoat/clearcoatNormalTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialClearCoatNormalTextureUVBiasName, 2},
        {"/extensions/KHR_materials_clearcoat/clearcoatNormalTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialClearCoatNormalTextureUVScaleName, 2},
        {"/extensions/KHR_materials_clearcoat/clearcoatNormalTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialClearCoatNormalTextureUVRotationName, 1},
        {"/extensions/KHR_materials_sheen/sheenColorTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialSheenColorTextureUVBiasName, 2},
        {"/extensions/KHR_materials_sheen/sheenColorTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialSheenColorTextureUVScaleName, 2},
        {"/extensions/KHR_materials_sheen/sheenColorTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialSheenColorTextureUVRotationName, 1},
        {"/extensions/KHR_materials_sheen/sheenRoughnessTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialSheenRoughnessTextureUVBiasName, 2},
        {"/extensions/KHR_materials_sheen/sheenRoughnessTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialSheenRoughnessTextureUVScaleName, 2},
        {"/extensions/KHR_materials_sheen/sheenRoughnessTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialSheenRoughnessTextureUVRotationName, 1},
        {"/extensions/KHR_materials_specular/specularTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialSpecularTextureUVBiasName, 2},
        {"/extensions/KHR_materials_specular/specularTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialSpecularTextureUVScaleName, 2},
        {"/extensions/KHR_materials_specular/specularTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialSpecularTextureUVRotationName, 1},
        {"/extensions/KHR_materials_specular/specularColorTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialSpecularColorTextureUVBiasName, 2},
        {"/extensions/KHR_materials_specular/specularColorTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialSpecularColorTextureUVScaleName, 2},
        {"/extensions/KHR_materials_specular/specularColorTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialSpecularColorTextureUVRotationName, 1},
        {"/extensions/KHR_materials_anisotropy/anisotropyTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialAnisotropyTextureUVBiasName, 2},
        {"/extensions/KHR_materials_anisotropy/anisotropyTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialAnisotropyTextureUVScaleName, 2},
        {"/extensions/KHR_materials_anisotropy/anisotropyTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialAnisotropyTextureUVRotationName, 1},
        {"/extensions/KHR_materials_iridescence/iridescenceTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialIridescenceTextureUVBiasName, 2},
        {"/extensions/KHR_materials_iridescence/iridescenceTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialIridescenceTextureUVScaleName, 2},
        {"/extensions/KHR_materials_iridescence/iridescenceTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialIridescenceTextureUVRotationName, 1},
        {"/extensions/KHR_materials_iridescence/iridescenceThicknessTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialIridescenceThicknessTextureUVBiasName, 2},
        {"/extensions/KHR_materials_iridescence/iridescenceThicknessTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialIridescenceThicknessTextureUVScaleName, 2},
        {"/extensions/KHR_materials_iridescence/iridescenceThicknessTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialIridescenceThicknessTextureUVRotationName, 1},
        {"/extensions/KHR_materials_transmission/transmissionTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialTransmissionTextureUVBiasName, 2},
        {"/extensions/KHR_materials_transmission/transmissionTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialTransmissionTextureUVScaleName, 2},
        {"/extensions/KHR_materials_transmission/transmissionTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialTransmissionTextureUVRotationName, 1},
        {"/extensions/KHR_materials_volume/thicknessTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialThicknessTextureUVBiasName, 2},
        {"/extensions/KHR_materials_volume/thicknessTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialThicknessTextureUVScaleName, 2},
        {"/extensions/KHR_materials_volume/thicknessTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialThicknessTextureUVRotationName, 1},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/diffuseTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialDiffuseTextureUVBiasName, 2, 1},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/diffuseTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialDiffuseTextureUVScaleName, 2, 1},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/diffuseTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialDiffuseTextureUVRotationName, 1, 1},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/specularGlossinessTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialSpecularGlossinessTextureUVBiasName, 2, 1},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/specularGlossinessTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialSpecularGlossinessTextureUVScaleName, 2, 1},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/specularGlossinessTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialSpecularGlossinessTextureUVRotationName, 1, 1},
    };

    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);
    GLTF::Model Model;
    Model.Materials.emplace_back(MakeExtendedGLTFMaterial(true));
    Model.Materials.emplace_back(GLTF::Material::PBR_WORKFLOW_SPEC_GLOSS);
    GLTF::MaterialBuilder Builder{Model.Materials[1]};
    Builder.SetTextureId(GLTF::DefaultDiffuseTextureAttribId, 0);
    Builder.SetTextureId(GLTF::DefaultSpecularGlossinessTextureAttibId, 0);
    Builder.Finalize();

    RefCntAutoPtr<IRadientTextureAsset> pTexture   = MakeTestTextureAsset("texture://material-pointer");
    IRadientTextureAsset* const         Textures[] = {pTexture};
    RadientImport::ImportedDocument     Scene;
    for (const GLTF::Material& Material : Model.Materials)
    {
        RadientStandardMaterialDefinitionCreateInfo DefinitionCI{};
        Scene.Materials.push_back(ConvertMaterial(Material, Textures, DefinitionCI));
        ASSERT_NE(Scene.Materials.back(), nullptr);
    }

    const RADIENT_ANIMATION_VALUE_TYPE ValueTypes[] = {
        RADIENT_ANIMATION_VALUE_TYPE_FLOAT,
        RADIENT_ANIMATION_VALUE_TYPE_FLOAT2,
        RADIENT_ANIMATION_VALUE_TYPE_FLOAT3,
        RADIENT_ANIMATION_VALUE_TYPE_FLOAT4};
    for (const PropertyCase& Case : Cases)
    {
        SCOPED_TRACE(Case.Path);
        Model.Animations.clear();
        Model.Animations.resize(1);
        GLTF::Animation& Animation = Model.Animations[0];
        Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
        GLTF::AnimationSampler& Sampler = Animation.Samplers[0];
        Sampler.Inputs                  = {2.f, 4.f};
        Sampler.OutputValueType         = VT_FLOAT32;
        Sampler.OutputComponentCount    = Case.Components;
        // Keep index-of-refraction keys in their documented range.
        const Float32 First = std::strcmp(Case.Property, RadientStandardMaterialIORName) == 0 ||
                std::strcmp(Case.Property, RadientStandardMaterialIridescenceIORName) == 0 ?
            1.f :
            0.25f;

        std::vector<Float32> Values(2 * Case.Components, First);
        std::fill(Values.begin() + Case.Components, Values.end(), First + 0.5f);
        Sampler.OutputData.resize(Values.size() * sizeof(Float32));
        std::memcpy(Sampler.OutputData.data(), Values.data(), Sampler.OutputData.size());
        Animation.Channels.emplace_back(GLTF::AnimationChannel::OBJECT_TYPE::MATERIAL,
                                        &Model.Materials[Case.MaterialIndex], Case.Path, 0);

        ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);
        ASSERT_EQ(Scene.Animations.size(), 1u);
        ASSERT_NE(Scene.Animations[0].pClip, nullptr);
        const RadientAnimationClipDesc& Clip = Scene.Animations[0].pClip->GetDesc();
        ASSERT_EQ(Clip.TargetCount, 1u);
        ASSERT_EQ(Clip.ChannelCount, 1u);
        ASSERT_EQ(Clip.SamplerCount, 1u);
        EXPECT_EQ(Clip.pTargets[0].Schema, Case.Schema);
        EXPECT_EQ(Clip.pTargets[0].Object, Case.MaterialIndex);
        EXPECT_STREQ(Clip.pChannels[0].Property, Case.Property);
        EXPECT_EQ(Clip.pChannels[0].FirstArrayElement, 0u);
        const RadientAnimationSamplerDesc& ImportedSampler = Clip.pSamplers[0];
        EXPECT_EQ(ImportedSampler.Value.Type, ValueTypes[Case.Components - 1]);
        EXPECT_EQ(ImportedSampler.Value.ArraySize, 1u);
        EXPECT_EQ(ImportedSampler.Interpolation, RADIENT_ANIMATION_INTERPOLATION_LINEAR);
        ASSERT_EQ(ImportedSampler.KeyframeCount, 2u);
        EXPECT_FLOAT_EQ(ImportedSampler.pTimes[0], 0.f);
        EXPECT_FLOAT_EQ(ImportedSampler.pTimes[1], 2.f);
        ASSERT_EQ(ImportedSampler.ValueDataSize, Values.size() * sizeof(Float32));
        ASSERT_NE(ImportedSampler.pValues, nullptr);
        const Float32* pValues = static_cast<const Float32*>(ImportedSampler.pValues);
        for (size_t i = 0; i < Values.size(); ++i)
            EXPECT_FLOAT_EQ(pValues[i], Values[i]);
    }
}

TEST(RadientGLTFConverterTest, TextureTransformPointersAnimateIndependentComponents)
{
    static constexpr Float32 Pi = 3.14159265358979323846f;
    struct TestCase
    {
        bool                                       AnimateScale;
        bool                                       AnimateRotation;
        GLTF::AnimationSampler::INTERPOLATION_TYPE RotationInterpolation;
        Float32                                    ExpectedRotation;
    };
    const TestCase Cases[] = {
        {true, false, GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR, 7.5f},
        {false, true, GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR, Pi},
        {true, true, GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR, Pi},
        {true, true, GLTF::AnimationSampler::INTERPOLATION_TYPE::STEP, 0.f},
        {true, true, GLTF::AnimationSampler::INTERPOLATION_TYPE::CUBICSPLINE, Pi + 0.5f},
    };
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);
    TempDirectory                         TempDir{"RadientGLTFConverterTest"};
    const std::shared_ptr<GLTF::Document> pDocument = LoadDocument(
        WriteGLTFFile(TempDir, "animated-texture-transform.gltf", R"GLTF({
            "asset": {"version": "2.0"},
            "extensionsUsed": ["KHR_texture_transform"],
            "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {
                "index": 0, "extensions": {"KHR_texture_transform": {
                    "scale": [-2, 0], "rotation": 7.5, "offset": [0.125, 0.25]
                }}
            }}}]
        })GLTF"));
    ASSERT_NE(pDocument, nullptr);
    ASSERT_EQ(pDocument->GetMaterialCount(), 1u);
    for (const TestCase& Case : Cases)
    {
        SCOPED_TRACE(Case.AnimateScale);
        SCOPED_TRACE(Case.AnimateRotation);
        SCOPED_TRACE(static_cast<int>(Case.RotationInterpolation));
        GLTF::Model Model;
        Model.Materials.push_back(GLTF::LoadMaterial(*pDocument, 0));
        RadientImport::ImportedDocument             Scene;
        RadientStandardMaterialDefinitionCreateInfo DefinitionCI{};
        Scene.Materials.push_back(ConvertMaterial(Model.Materials[0], {}, DefinitionCI));
        ASSERT_NE(Scene.Materials[0], nullptr);
        IRadientMaterialAsset& Material = *Scene.Materials[0];
        Model.Animations.resize(1);
        GLTF::Animation& Animation = Model.Animations[0];
        if (Case.AnimateScale)
        {
            const Uint32 SamplerIndex = static_cast<Uint32>(Animation.Samplers.size());
            Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
            GLTF::AnimationSampler& Sampler = Animation.Samplers.back();
            Sampler.Inputs                  = {0.f, 1.f, 3.f};
            SetFloatAnimationSamplerOutputData(Sampler, 2, {-2.f, 0.f, 2.f, 4.f, -4.f, 0.f});
            Animation.Channels.emplace_back(GLTF::AnimationChannel::OBJECT_TYPE::MATERIAL,
                                            &Model.Materials[0],
                                            "/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/scale",
                                            SamplerIndex);
        }
        if (Case.AnimateRotation)
        {
            const Uint32 SamplerIndex = static_cast<Uint32>(Animation.Samplers.size());
            Animation.Samplers.emplace_back(Case.RotationInterpolation);
            GLTF::AnimationSampler& Sampler = Animation.Samplers.back();
            // Different key times from scale require independent scalar/vector
            // sampling. A full turn must retain its authored direction and extent.
            Sampler.Inputs = {0.f, 4.f};
            if (Case.RotationInterpolation == GLTF::AnimationSampler::INTERPOLATION_TYPE::CUBICSPLINE)
            {
                // At the midpoint, the outgoing tangent contributes 4 * 1/8.
                SetFloatAnimationSamplerOutputData(Sampler, 1, {0.f, 0.f, 1.f, 0.f, 2.f * Pi, 0.f});
            }
            else
            {
                SetFloatAnimationSamplerOutputData(Sampler, 1, {0.f, 2.f * Pi});
            }
            Animation.Channels.emplace_back(GLTF::AnimationChannel::OBJECT_TYPE::MATERIAL,
                                            &Model.Materials[0],
                                            "/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/rotation",
                                            SamplerIndex);
        }
        ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager, pDocument.get()), RADIENT_STATUS_OK);
        ASSERT_EQ(Scene.Animations.size(), 1u);
        ASSERT_NE(Scene.Animations[0].pClip, nullptr);
        const RadientAnimationClipDesc& Clip = Scene.Animations[0].pClip->GetDesc();
        ASSERT_EQ(Clip.TargetCount, 1u);
        EXPECT_EQ(Clip.ChannelCount, static_cast<Uint32>(Case.AnimateScale) + static_cast<Uint32>(Case.AnimateRotation));
        const Uint32 TargetIndex = FindAnimationTargetIndex(Clip, RadientMaterialAnimationSchemaID, 0);
        ASSERT_NE(TargetIndex, InvalidRadientAnimationTargetIndex);
        RefCntAutoPtr<IRadientAnimationDestination> pDestination{&Material, IID_RadientAnimationDestination};
        ASSERT_NE(pDestination, nullptr);
        RadientAnimationDestinationMappingDesc Mapping{};
        Mapping.ClipTargetIndex    = TargetIndex;
        Mapping.DestinationElement = 0;
        RadientAnimationDestinationDesc Destination{};
        Destination.pDestination = pDestination;
        Destination.pMappings    = &Mapping;
        Destination.MappingCount = 1;
        RadientAnimationBindingDesc BindingDesc{};
        BindingDesc.pDestinations    = &Destination;
        BindingDesc.DestinationCount = 1;
        RefCntAutoPtr<IRadientAnimationBinding> pBinding;
        ASSERT_EQ(Scene.Animations[0].pClip->CreateBinding(BindingDesc, pBinding.GetAddressOfEmpty()), RADIENT_STATUS_OK);
        ASSERT_NE(pBinding, nullptr);
        RadientAnimationEvaluateInfo EvaluateInfo{};
        EvaluateInfo.Time = 2.f;
        ASSERT_EQ(pBinding->Evaluate(EvaluateInfo), RADIENT_STATUS_OK);
        const RadientFloat2 Scale = GetMaterialParameter<RadientFloat2>(Material, RadientStandardMaterialBaseColorTextureUVScaleName);
        EXPECT_FLOAT_EQ(Scale.x, Case.AnimateScale ? -1.f : -2.f);
        EXPECT_FLOAT_EQ(Scale.y, Case.AnimateScale ? 2.f : 0.f);
        EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(Material, RadientStandardMaterialBaseColorTextureUVRotationName), Case.ExpectedRotation);
        const RadientFloat2 Bias = GetMaterialParameter<RadientFloat2>(Material, RadientStandardMaterialBaseColorTextureUVBiasName);
        EXPECT_FLOAT_EQ(Bias.x, 0.125f);
        EXPECT_FLOAT_EQ(Bias.y, 0.25f);
    }
}

TEST(RadientGLTFConverterTest, MaterialPointerPreservesNormalizedCubicValuesAndTangents)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);
    GLTF::Model Model;
    Model.Materials.resize(1);
    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::CUBICSPLINE);
    Animation.Samplers[0].Inputs = {2.f, 4.f};
    SetAnimationSamplerOutputData(Animation.Samplers[0], VT_INT8, 1,
                                  std::initializer_list<Int8>{-128, 0, 127, 0, 127, -127}, true);
    Animation.Channels.emplace_back(GLTF::AnimationChannel::OBJECT_TYPE::MATERIAL,
                                    &Model.Materials[0], "/pbrMetallicRoughness/roughnessFactor", 0);
    RadientImport::ImportedDocument             Scene;
    RadientStandardMaterialDefinitionCreateInfo DefinitionCI{};
    Scene.Materials.push_back(ConvertMaterial(Model.Materials[0], {}, DefinitionCI));
    ASSERT_NE(Scene.Materials[0], nullptr);
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);
    ASSERT_EQ(Scene.Animations.size(), 1u);
    const RadientAnimationClipDesc& Clip = Scene.Animations[0].pClip->GetDesc();
    ASSERT_EQ(Clip.SamplerCount, 1u);
    const RadientAnimationSamplerDesc& Sampler = Clip.pSamplers[0];
    EXPECT_EQ(Sampler.Interpolation, RADIENT_ANIMATION_INTERPOLATION_CUBIC_SPLINE);
    ASSERT_EQ(Sampler.ValueDataSize, 6u * sizeof(Float32));
    const Float32 Expected[] = {-1.f, 0.f, 1.f, 0.f, 1.f, -1.f};
    ASSERT_NE(Sampler.pValues, nullptr);
    const Float32* pValues = static_cast<const Float32*>(Sampler.pValues);
    for (size_t i = 0; i < std::size(Expected); ++i)
        EXPECT_FLOAT_EQ(pValues[i], Expected[i]);
}

TEST(RadientGLTFConverterTest, SharedEmissivePointerSamplerSeparatesAndReusesFixedStrengths)
{
    TempDirectory                         TempDir{"RadientGLTFConverterTest"};
    const std::shared_ptr<GLTF::Document> pDocument = LoadDocument(
        WriteGLTFFile(TempDir, "shared-emissive-sampler.gltf", R"GLTF({
            "asset": {"version": "2.0"},
            "extensionsUsed": ["KHR_materials_emissive_strength"],
            "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{}],
            "materials": [
                {"extensions": {"KHR_materials_emissive_strength": {"emissiveStrength": 2}}},
                {"extensions": {"KHR_materials_emissive_strength": {"emissiveStrength": 3}}},
                {},
                {"extensions": {"KHR_materials_emissive_strength": {"emissiveStrength": 2}}}
            ]
        })GLTF"));
    ASSERT_NE(pDocument, nullptr);
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    const std::array<Float32, 4> Strengths{2.f, 3.f, 1.f, 2.f};
    GLTF::Model                  Model;
    Model.Materials.resize(Strengths.size());
    RadientImport::ImportedDocument Scene;
    for (const GLTF::Material& Material : Model.Materials)
    {
        RadientStandardMaterialDefinitionCreateInfo DefinitionCI{};
        Scene.Materials.push_back(ConvertMaterial(Material, {}, DefinitionCI));
        ASSERT_NE(Scene.Materials.back(), nullptr);
    }

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::CUBICSPLINE);
    GLTF::AnimationSampler& SourceSampler = Animation.Samplers[0];
    SourceSampler.Inputs                  = {2.f, 4.f};
    const std::initializer_list<Float32> SourceValues{
        -1.f, -2.f, -3.f, 0.1f, 0.2f, 0.3f, 1.f, 2.f, 3.f,
        -4.f, -5.f, -6.f, 0.4f, 0.5f, 0.6f, 4.f, 5.f, 6.f};
    SetFloatAnimationSamplerOutputData(SourceSampler, 3, SourceValues);
    for (GLTF::Material& Material : Model.Materials)
        Animation.Channels.emplace_back(GLTF::AnimationChannel::OBJECT_TYPE::MATERIAL,
                                        &Material, "/emissiveFactor", 0);
    // The repeated target/property must not discard the four valid consumers
    // or add a second channel writing the same material property.
    Animation.Channels.emplace_back(GLTF::AnimationChannel::OBJECT_TYPE::MATERIAL,
                                    &Model.Materials[0], "/emissiveFactor", 0);

    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager, pDocument.get()), RADIENT_STATUS_OK);
    ASSERT_EQ(Scene.Animations.size(), 1u);
    ASSERT_NE(Scene.Animations[0].pClip, nullptr);
    const RadientAnimationClipDesc& Clip = Scene.Animations[0].pClip->GetDesc();
    ASSERT_EQ(Clip.TargetCount, Strengths.size());
    ASSERT_EQ(Clip.ChannelCount, Strengths.size());
    ASSERT_EQ(Clip.SamplerCount, 3u);
    std::array<Uint32, 4> SamplerIndices{};
    for (Uint32 MaterialIndex = 0; MaterialIndex < Strengths.size(); ++MaterialIndex)
    {
        SCOPED_TRACE(MaterialIndex);
        const Uint32 TargetIndex = FindAnimationTargetIndex(Clip, RadientMaterialAnimationSchemaID, MaterialIndex);
        ASSERT_NE(TargetIndex, InvalidRadientAnimationTargetIndex);
        const RadientAnimationChannelDesc* pChannel = FindAnimationChannel(Clip, TargetIndex, RadientStandardMaterialEmissiveFactorName);
        ASSERT_NE(pChannel, nullptr);
        ASSERT_LT(pChannel->SamplerIndex, Clip.SamplerCount);
        SamplerIndices[MaterialIndex]              = pChannel->SamplerIndex;
        const RadientAnimationSamplerDesc& Sampler = Clip.pSamplers[pChannel->SamplerIndex];
        EXPECT_EQ(Sampler.Interpolation, RADIENT_ANIMATION_INTERPOLATION_CUBIC_SPLINE);
        EXPECT_EQ(Sampler.Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT3);
        EXPECT_EQ(Sampler.Value.ArraySize, 1u);
        ASSERT_EQ(Sampler.KeyframeCount, 2u);
        ASSERT_EQ(Sampler.ValueDataSize, SourceValues.size() * sizeof(Float32));
        ASSERT_NE(Sampler.pValues, nullptr);
        const Float32* pValues = static_cast<const Float32*>(Sampler.pValues);
        for (size_t i = 0; i < SourceValues.size(); ++i)
            EXPECT_FLOAT_EQ(pValues[i], SourceValues.begin()[i] * Strengths[MaterialIndex]);
    }
    EXPECT_NE(SamplerIndices[0], SamplerIndices[1]);
    EXPECT_NE(SamplerIndices[0], SamplerIndices[2]);
    EXPECT_NE(SamplerIndices[1], SamplerIndices[2]);
    EXPECT_EQ(SamplerIndices[0], SamplerIndices[3]);
}

// Exercise IOR import and animation independently of the transmission extension.
TEST(RadientGLTFConverterTest, IORAnimationPreservesAuthoredCompatibilityMode)
{
    struct TestCase
    {
        const char* IORExtension;
        Float32     InitialIOR;
        Float32     FirstKey;
        bool        AnimateIOR;
    };
    const TestCase Cases[] = {
        {R"({"ior": 0})", 0.f, 1.5f, false},
        {R"({"ior": 0.0})", 0.f, 1.5f, false},
        {R"({"ior": 1.5})", 1.5f, 1.5f, true},
        {R"({"ior": 1.75})", 1.75f, 1.75f, true},
        {"{}", 1.5f, 1.5f, true}, // An omitted IOR uses the default, not compatibility mode.
        {R"({"ior": 1.5})", 1.5f, 0.f, false},
        {R"({"ior": 1.5})", 1.5f, 0.5f, false},
    };
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);
    TempDirectory TempDir{"RadientGLTFConverterTest"};
    for (const TestCase& Case : Cases)
    {
        SCOPED_TRACE(Case.IORExtension);
        SCOPED_TRACE(Case.FirstKey);
        std::ostringstream JSON;
        JSON << R"GLTF({
            "asset": {"version": "2.0"},
            "extensionsUsed": ["KHR_materials_ior"],
            "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{}],
            "materials": [{
                "pbrMetallicRoughness": {},
                "extensions": {
                    "KHR_materials_ior": )GLTF"
             << Case.IORExtension << R"GLTF(}
            }]
        })GLTF";
        const std::shared_ptr<GLTF::Document> pDocument = LoadDocument(
            WriteGLTFFile(TempDir, "ior-animation.gltf", JSON.str().c_str()));
        ASSERT_NE(pDocument, nullptr);

        GLTF::Model Model;
        Model.Materials.push_back(GLTF::LoadMaterial(*pDocument, 0));
        RadientImport::ImportedDocument             Scene;
        RadientStandardMaterialDefinitionCreateInfo DefinitionCI{};
        Scene.Materials.push_back(ConvertMaterial(Model.Materials[0], {}, DefinitionCI));
        ASSERT_NE(Scene.Materials[0], nullptr);
        EXPECT_EQ(DefinitionCI.Features, RADIENT_SURFACE_MATERIAL_FEATURE_FLAG_NONE);
        IRadientMaterialAsset& Material = *Scene.Materials[0];
        EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(Material, RadientStandardMaterialIORName), Case.InitialIOR);

        Model.Animations.resize(1);
        GLTF::Animation& Animation = Model.Animations[0];
        Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
        Animation.Samplers[0].Inputs = {0.f, 1.f};
        SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 1, {Case.FirstKey, 2.f});
        Animation.Channels.emplace_back(GLTF::AnimationChannel::OBJECT_TYPE::MATERIAL,
                                        &Model.Materials[0], "/extensions/KHR_materials_ior/ior", 0);
        Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
        Animation.Samplers[1].Inputs = {0.f, 1.f};
        SetFloatAnimationSamplerOutputData(Animation.Samplers[1], 1, {0.25f, 0.75f});
        Animation.Channels.emplace_back(GLTF::AnimationChannel::OBJECT_TYPE::MATERIAL,
                                        &Model.Materials[0], "/pbrMetallicRoughness/roughnessFactor", 1);

        ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager, pDocument.get()), RADIENT_STATUS_OK);
        ASSERT_EQ(Scene.Animations.size(), 1u);
        ASSERT_NE(Scene.Animations[0].pClip, nullptr);
        const RadientAnimationClipDesc& Clip = Scene.Animations[0].pClip->GetDesc();
        ASSERT_EQ(Clip.TargetCount, 1u);
        EXPECT_EQ(Clip.ChannelCount, Case.AnimateIOR ? 2u : 1u);
        EXPECT_EQ(Clip.SamplerCount, Case.AnimateIOR ? 2u : 1u);
        const Uint32 TargetIndex = FindAnimationTargetIndex(Clip, RadientMaterialAnimationSchemaID, 0);
        ASSERT_NE(TargetIndex, InvalidRadientAnimationTargetIndex);
        EXPECT_EQ(FindAnimationChannel(Clip, TargetIndex, RadientStandardMaterialIORName) != nullptr, Case.AnimateIOR);
        EXPECT_NE(FindAnimationChannel(Clip, TargetIndex, RadientStandardMaterialRoughnessFactorName), nullptr);

        RefCntAutoPtr<IRadientAnimationDestination> pDestination{&Material, IID_RadientAnimationDestination};
        ASSERT_NE(pDestination, nullptr);
        RadientAnimationDestinationMappingDesc Mapping{};
        Mapping.ClipTargetIndex    = TargetIndex;
        Mapping.DestinationElement = 0;
        RadientAnimationDestinationDesc Destination{};
        Destination.pDestination = pDestination;
        Destination.pMappings    = &Mapping;
        Destination.MappingCount = 1;
        RadientAnimationBindingDesc BindingDesc{};
        BindingDesc.pDestinations    = &Destination;
        BindingDesc.DestinationCount = 1;
        RefCntAutoPtr<IRadientAnimationBinding> pBinding;
        ASSERT_EQ(Scene.Animations[0].pClip->CreateBinding(BindingDesc, pBinding.GetAddressOfEmpty()), RADIENT_STATUS_OK);
        ASSERT_NE(pBinding, nullptr);
        RadientAnimationEvaluateInfo EvaluateInfo{};
        EvaluateInfo.Time = 1.f;
        ASSERT_EQ(pBinding->Evaluate(EvaluateInfo), RADIENT_STATUS_OK);
        EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(Material, RadientStandardMaterialIORName), Case.AnimateIOR ? 2.f : Case.InitialIOR);
        EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(Material, RadientStandardMaterialRoughnessFactorName), 0.75f);
    }
}

TEST(RadientGLTFConverterTest, InvalidMaterialPointersRetainValidMaterialAndNodeChannels)
{
    struct InvalidCase
    {
        const char* Path;
        Uint32      Components      = 1;
        Float32     Value           = 0.f;
        bool        ForeignMaterial = false;
        bool        MissingMaterial = false;
    };
    const InvalidCase Cases[] = {
        {"/alphaMode"},
        {"/extensions/KHR_materials_emissive_strength/emissiveStrength"},
        {"/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/rotation"},
        {"/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/scale", 2},
        {"/pbrMetallicRoughness/baseColorFactor", 3},
        {"/pbrMetallicRoughness/baseColorFactor/0"},
        {"/extensions/KHR_materials_clearcoat/clearcoatFactor"}, // Feature absent.
        {"/normalTexture/scale"},                                // Texture absent.
        {"/pbrMetallicRoughness/metallicFactor", 1, -0.1f},
        {"/pbrMetallicRoughness/metallicFactor", 1, 1.1f},
        {"/alphaCutoff", 1, -0.1f},
        {"/pbrMetallicRoughness/metallicFactor", 1, std::numeric_limits<Float32>::quiet_NaN()},
        {"/pbrMetallicRoughness/metallicFactor", 1, 0.f, true},
        {"/pbrMetallicRoughness/metallicFactor", 1, 0.f, false, true},
    };
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);
    TempDirectory TempDir{"RadientGLTFConverterTest"};
    // Preserve the authored objects: normalTexture/scale is undefined when
    // normalTexture is absent, even if the runtime schema has NormalScale.
    const std::shared_ptr<GLTF::Document> pDocument = LoadDocument(
        WriteGLTFFile(TempDir, "material-pointer-parents.gltf", R"GLTF({
            "asset": {"version": "2.0"},
            "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{}],
            "materials": [{"pbrMetallicRoughness": {}}, {"pbrMetallicRoughness": {}}]
        })GLTF"));
    ASSERT_NE(pDocument, nullptr);
    for (const InvalidCase& Case : Cases)
    {
        SCOPED_TRACE(Case.Path);
        GLTF::Model Model;
        Model.Materials.resize(2);
        Model.Nodes.emplace_back(0);
        GLTF::Material ForeignMaterial;
        Model.Animations.resize(1);
        GLTF::Animation& Animation = Model.Animations[0];
        Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
        Animation.Samplers[0].Inputs           = {0.f, 1.f};
        GLTF::AnimationSampler& InvalidSampler = Animation.Samplers[0];
        InvalidSampler.OutputValueType         = VT_FLOAT32;
        InvalidSampler.OutputComponentCount    = Case.Components;
        const std::vector<Float32> Values(2 * Case.Components, Case.Value);
        InvalidSampler.OutputData.resize(Values.size() * sizeof(Float32));
        std::memcpy(InvalidSampler.OutputData.data(), Values.data(), InvalidSampler.OutputData.size());
        Animation.Channels.emplace_back(GLTF::AnimationChannel::OBJECT_TYPE::MATERIAL,
                                        Case.ForeignMaterial ? &ForeignMaterial : &Model.Materials[0], Case.Path, 0);
        Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
        Animation.Samplers[1].Inputs = {0.f, 1.f};
        SetFloatAnimationSamplerOutputData(Animation.Samplers[1], 1, {0.25f, 0.75f});
        Animation.Channels.emplace_back(GLTF::AnimationChannel::OBJECT_TYPE::MATERIAL,
                                        &Model.Materials[1], "/pbrMetallicRoughness/roughnessFactor", 1);
        Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
        Animation.Samplers[2].Inputs = {0.f, 1.f};
        SetFloatAnimationSamplerOutputData(Animation.Samplers[2], 3, {0.f, 0.f, 0.f, 1.f, 2.f, 3.f});
        Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[0], 2);

        RadientImport::ImportedDocument             Scene;
        RadientStandardMaterialDefinitionCreateInfo DefinitionCI{};
        Scene.Materials.push_back(Case.MissingMaterial ? RefCntAutoPtr<IRadientMaterialAsset>{} :
                                                         ConvertMaterial(Model.Materials[0], {}, DefinitionCI));
        Scene.Materials.push_back(ConvertMaterial(Model.Materials[1], {}, DefinitionCI));
        ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager, pDocument.get()), RADIENT_STATUS_OK);
        ASSERT_EQ(Scene.Animations.size(), 1u);
        const RadientAnimationClipDesc& Clip = Scene.Animations[0].pClip->GetDesc();
        ASSERT_EQ(Clip.TargetCount, 2u);
        ASSERT_EQ(Clip.ChannelCount, 2u);
        ASSERT_EQ(Clip.SamplerCount, 2u);
        EXPECT_EQ(FindAnimationTargetIndex(Clip, RadientMaterialAnimationSchemaID, 0), InvalidRadientAnimationTargetIndex);
        EXPECT_EQ(FindAnimationTargetIndex(Clip, RadientSurfaceMaterialAnimationSchemaID, 0), InvalidRadientAnimationTargetIndex);
        const Uint32 MaterialTarget = FindAnimationTargetIndex(Clip, RadientMaterialAnimationSchemaID, 1);
        const Uint32 NodeTarget     = FindAnimationTargetIndex(Clip, RadientNodeAnimationSchemaID, 0);
        ASSERT_NE(MaterialTarget, InvalidRadientAnimationTargetIndex);
        ASSERT_NE(NodeTarget, InvalidRadientAnimationTargetIndex);
        EXPECT_NE(FindAnimationChannel(Clip, MaterialTarget, RadientStandardMaterialRoughnessFactorName), nullptr);
        EXPECT_NE(FindAnimationChannel(Clip, NodeTarget, RadientNodeTranslationPropertyName), nullptr);
    }
}

TEST(RadientGLTFConverterTest, ImportsPunctualLightAnimationPointers)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Lights.resize(1);
    Model.Lights[0].Name  = "AnimatedLight";
    Model.Lights[0].Type  = GLTF::Light::TYPE::SPOT;
    Model.Lights[0].Range = 10.f;
    Model.Nodes.emplace_back(0);
    Model.Nodes[0].pLight = &Model.Lights[0];

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Punctual light properties";

    const auto AddSampler = [&Animation](Uint32                         ComponentCount,
                                         std::initializer_list<Float32> Values) {
        const Uint32 SamplerIndex = static_cast<Uint32>(Animation.Samplers.size());
        Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
        Animation.Samplers.back().Inputs = {2.f, 4.f};
        SetFloatAnimationSamplerOutputData(Animation.Samplers.back(), ComponentCount, Values);
        return SamplerIndex;
    };

    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
        &Model.Lights[0],
        "/color",
        AddSampler(3, {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f}));
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
        &Model.Lights[0],
        "/intensity",
        AddSampler(1, {2.f, 4.f}));
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
        &Model.Lights[0],
        "/range",
        AddSampler(1, {10.f, 20.f}));
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
        &Model.Lights[0],
        "/spot/innerConeAngle",
        AddSampler(1, {0.1f, 0.2f}));
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
        &Model.Lights[0],
        "/spot/outerConeAngle",
        AddSampler(1, {0.4f, 0.6f}));

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Animations.size(), 1u);
    ASSERT_NE(Scene.Animations[0].pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = Scene.Animations[0].pClip->GetDesc();
    EXPECT_STREQ(ClipDesc.Name, "Punctual light properties");
    EXPECT_FLOAT_EQ(ClipDesc.Duration, 2.f);
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    ASSERT_EQ(ClipDesc.SamplerCount, 5u);
    ASSERT_EQ(ClipDesc.ChannelCount, 5u);

    const Uint32 LightTargetIndex = FindAnimationTargetIndex(
        ClipDesc, RadientLightAnimationSchemaID, 0u);
    ASSERT_NE(LightTargetIndex, InvalidRadientAnimationTargetIndex);
    EXPECT_STREQ(ClipDesc.pTargets[LightTargetIndex].Name, "AnimatedLight");

    const auto GetPropertySampler = [&](const Char* Property) {
        const RadientAnimationChannelDesc* const pChannel =
            FindAnimationChannel(ClipDesc, LightTargetIndex, Property);
        EXPECT_NE(pChannel, nullptr);
        if (pChannel == nullptr)
            return static_cast<const RadientAnimationSamplerDesc*>(nullptr);
        EXPECT_EQ(pChannel->FirstArrayElement, 0u);
        EXPECT_LT(pChannel->SamplerIndex, ClipDesc.SamplerCount);
        return pChannel->SamplerIndex < ClipDesc.SamplerCount ?
            &ClipDesc.pSamplers[pChannel->SamplerIndex] :
            nullptr;
    };

    const RadientAnimationSamplerDesc* const pColorSampler =
        GetPropertySampler(RadientLightColorPropertyName);
    ASSERT_NE(pColorSampler, nullptr);
    EXPECT_EQ(pColorSampler->Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT3);
    EXPECT_EQ(pColorSampler->Value.ArraySize, 1u);
    ASSERT_EQ(pColorSampler->KeyframeCount, 2u);
    ASSERT_NE(pColorSampler->pValues, nullptr);
    const auto* const pColors = static_cast<const RadientFloat3*>(pColorSampler->pValues);
    ExpectFloat3Near(pColors[0], {0.1f, 0.2f, 0.3f});
    ExpectFloat3Near(pColors[1], {0.4f, 0.5f, 0.6f});

    struct ScalarPropertyExpectation
    {
        const Char* Property;
        Float32     FirstValue;
        Float32     SecondValue;
    };
    const ScalarPropertyExpectation ScalarProperties[] = {
        {RadientLightIntensityPropertyName, 2.f, 4.f},
        {RadientLightRangePropertyName, 10.f, 20.f},
        {RadientLightInnerConeAnglePropertyName, 0.1f, 0.2f},
        {RadientLightOuterConeAnglePropertyName, 0.4f, 0.6f},
    };
    for (const ScalarPropertyExpectation& Property : ScalarProperties)
    {
        const RadientAnimationSamplerDesc* const pSampler = GetPropertySampler(Property.Property);
        ASSERT_NE(pSampler, nullptr);
        EXPECT_EQ(pSampler->Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT);
        EXPECT_EQ(pSampler->Value.ArraySize, 1u);
        EXPECT_EQ(pSampler->Interpolation, RADIENT_ANIMATION_INTERPOLATION_LINEAR);
        ASSERT_EQ(pSampler->KeyframeCount, 2u);
        ASSERT_NE(pSampler->pTimes, nullptr);
        EXPECT_FLOAT_EQ(pSampler->pTimes[0], 0.f);
        EXPECT_FLOAT_EQ(pSampler->pTimes[1], 2.f);
        ASSERT_NE(pSampler->pValues, nullptr);
        const auto* const pValues = static_cast<const Float32*>(pSampler->pValues);
        EXPECT_FLOAT_EQ(pValues[0], Property.FirstValue);
        EXPECT_FLOAT_EQ(pValues[1], Property.SecondValue);
    }
}

TEST(RadientGLTFConverterTest, SharedPointerSamplerCreatesDistinctBoolAndFloatSamplers)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Lights.resize(1);
    Model.Lights[0].Name = "AnimatedLight";
    Model.Lights[0].Type = GLTF::Light::TYPE::POINT;
    Model.Nodes.emplace_back(0);
    Model.Nodes[0].Name   = "AnimatedNode";
    Model.Nodes[0].pLight = &Model.Lights[0];

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Shared normalized integer sampler";
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::STEP);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    SetAnimationSamplerOutputData(
        Animation.Samplers[0], VT_UINT8, 1,
        std::initializer_list<Uint8>{0, 255}, true);
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::NODE,
        &Model.Nodes[0],
        "/extensions/KHR_node_visibility/visible",
        0);
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
        &Model.Lights[0],
        "/intensity",
        0);

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Animations.size(), 1u);
    ASSERT_NE(Scene.Animations[0].pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = Scene.Animations[0].pClip->GetDesc();
    ASSERT_EQ(ClipDesc.TargetCount, 2u);
    ASSERT_EQ(ClipDesc.SamplerCount, 2u);
    ASSERT_EQ(ClipDesc.ChannelCount, 2u);

    const Uint32 NodeTargetIndex = FindAnimationTargetIndex(
        ClipDesc, RadientNodeAnimationSchemaID, 0u);
    const Uint32 LightTargetIndex = FindAnimationTargetIndex(
        ClipDesc, RadientLightAnimationSchemaID, 0u);
    ASSERT_NE(NodeTargetIndex, InvalidRadientAnimationTargetIndex);
    ASSERT_NE(LightTargetIndex, InvalidRadientAnimationTargetIndex);

    const RadientAnimationChannelDesc* const pVisibilityChannel =
        FindAnimationChannel(ClipDesc, NodeTargetIndex, RadientNodeVisibilityPropertyName);
    const RadientAnimationChannelDesc* const pIntensityChannel =
        FindAnimationChannel(ClipDesc, LightTargetIndex, RadientLightIntensityPropertyName);
    ASSERT_NE(pVisibilityChannel, nullptr);
    ASSERT_NE(pIntensityChannel, nullptr);
    ASSERT_LT(pVisibilityChannel->SamplerIndex, ClipDesc.SamplerCount);
    ASSERT_LT(pIntensityChannel->SamplerIndex, ClipDesc.SamplerCount);
    EXPECT_NE(pVisibilityChannel->SamplerIndex, pIntensityChannel->SamplerIndex);

    const RadientAnimationSamplerDesc& VisibilitySampler =
        ClipDesc.pSamplers[pVisibilityChannel->SamplerIndex];
    EXPECT_EQ(VisibilitySampler.Value.Type, RADIENT_ANIMATION_VALUE_TYPE_BOOL);
    EXPECT_EQ(VisibilitySampler.Value.ArraySize, 1u);
    EXPECT_EQ(VisibilitySampler.Interpolation, RADIENT_ANIMATION_INTERPOLATION_STEP);
    EXPECT_EQ(VisibilitySampler.ValueDataSize, 2u * sizeof(Uint8));
    ASSERT_NE(VisibilitySampler.pValues, nullptr);
    const auto* const pVisibilityValues = static_cast<const Uint8*>(VisibilitySampler.pValues);
    EXPECT_EQ(pVisibilityValues[0], 0u);
    EXPECT_EQ(pVisibilityValues[1], 1u);

    const RadientAnimationSamplerDesc& IntensitySampler =
        ClipDesc.pSamplers[pIntensityChannel->SamplerIndex];
    EXPECT_EQ(IntensitySampler.Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT);
    EXPECT_EQ(IntensitySampler.Value.ArraySize, 1u);
    EXPECT_EQ(IntensitySampler.Interpolation, RADIENT_ANIMATION_INTERPOLATION_STEP);
    EXPECT_EQ(IntensitySampler.ValueDataSize, 2u * sizeof(Float32));
    ASSERT_NE(IntensitySampler.pValues, nullptr);
    const auto* const pIntensityValues = static_cast<const Float32*>(IntensitySampler.pValues);
    EXPECT_FLOAT_EQ(pIntensityValues[0], 0.f);
    EXPECT_FLOAT_EQ(pIntensityValues[1], 1.f);
}

TEST(RadientGLTFConverterTest, SharedScalarPointerSamplerValidatesEveryLightProperty)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Lights.resize(1);
    Model.Lights[0].Name  = "AnimatedLight";
    Model.Lights[0].Type  = GLTF::Light::TYPE::POINT;
    Model.Lights[0].Range = 1.f;
    Model.Nodes.emplace_back(0);
    Model.Nodes[0].pLight = &Model.Lights[0];

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Shared scalar sampler";
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 1, {0.f, 1.f});
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
        &Model.Lights[0],
        "/intensity",
        0);
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
        &Model.Lights[0],
        "/range",
        0);

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Animations.size(), 1u);
    ASSERT_NE(Scene.Animations[0].pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = Scene.Animations[0].pClip->GetDesc();
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    ASSERT_EQ(ClipDesc.SamplerCount, 1u);
    ASSERT_EQ(ClipDesc.ChannelCount, 1u);

    const Uint32 LightTargetIndex = FindAnimationTargetIndex(
        ClipDesc, RadientLightAnimationSchemaID, 0u);
    ASSERT_NE(LightTargetIndex, InvalidRadientAnimationTargetIndex);
    const RadientAnimationChannelDesc* const pIntensityChannel =
        FindAnimationChannel(ClipDesc, LightTargetIndex, RadientLightIntensityPropertyName);
    ASSERT_NE(pIntensityChannel, nullptr);
    EXPECT_EQ(FindAnimationChannel(ClipDesc, LightTargetIndex, RadientLightRangePropertyName),
              nullptr);
    ASSERT_LT(pIntensityChannel->SamplerIndex, ClipDesc.SamplerCount);
    const RadientAnimationSamplerDesc& IntensitySampler =
        ClipDesc.pSamplers[pIntensityChannel->SamplerIndex];
    ASSERT_NE(IntensitySampler.pValues, nullptr);
    const auto* const pIntensityValues = static_cast<const Float32*>(IntensitySampler.pValues);
    EXPECT_FLOAT_EQ(pIntensityValues[0], 0.f);
    EXPECT_FLOAT_EQ(pIntensityValues[1], 1.f);
}

TEST(RadientGLTFConverterTest, InstantiateSceneGraphAnimatesEverySharedPunctualLightInstance)
{
    RefCntAutoPtr<IRadientEngine> pEngine;
    ASSERT_EQ(CreateRadientEngine({}, pEngine.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pEngine, nullptr);

    RefCntAutoPtr<IRadientAssetManager> pAssetManager;
    ASSERT_EQ(pEngine->GetAssetManager(pAssetManager.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Lights.resize(1);
    Model.Lights[0].Name      = "SharedLight";
    Model.Lights[0].Type      = GLTF::Light::TYPE::POINT;
    Model.Lights[0].Intensity = 2.f;
    Model.Nodes.reserve(2);
    Model.Nodes.emplace_back(0);
    Model.Nodes.emplace_back(1);
    Model.Nodes[0].pLight = &Model.Lights[0];
    Model.Nodes[1].pLight = &Model.Lights[0];
    Model.Scenes.resize(1);
    Model.Scenes[0].RootNodes = {&Model.Nodes[0], &Model.Nodes[1]};

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Shared light intensity and node translation";
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 1, {2.f, 8.f});
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[1].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(
        Animation.Samplers[1], 3, {0.f, 0.f, 0.f, 1.f, 2.f, 3.f});
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
        &Model.Lights[0],
        "/intensity",
        0);
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::PATH_TYPE::TRANSLATION,
        &Model.Nodes[0],
        1);

    RadientImport::ImportedDocument ImportedScene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, ImportedScene, pAssetManager),
              RADIENT_STATUS_OK);
    ASSERT_EQ(ImportedScene.Animations.size(), 1u);

    RefCntAutoPtr<IRadientScene> pScene;
    ASSERT_EQ(pEngine->CreateScene({}, pScene.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientSceneWriter> pWriter;
    ASSERT_EQ(pEngine->CreateSceneWriter(pScene, pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientAnimationRegistry> pRegistry;
    ASSERT_EQ(pEngine->CreateAnimationRegistry(pScene, pRegistry.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RadientEntityID RootEntity = InvalidRadientEntityID;
    ASSERT_EQ(pWriter->CreateEntity({}, RootEntity), RADIENT_STATUS_OK);
    ASSERT_EQ(RadientImport::InstantiateSceneGraph(
                  ImportedScene, 0, *pWriter, RootEntity, pRegistry),
              RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    Uint32 ChildCount = 0;
    ASSERT_EQ(pScene->GetChildCount(RootEntity, ChildCount), RADIENT_STATUS_OK);
    ASSERT_EQ(ChildCount, 2u);
    std::array<RadientEntityID, 2> LightEntities{};
    Uint32                         ChildrenRetrieved = 0;
    ASSERT_EQ(pScene->GetChildren(
                  RootEntity, 0, ChildCount, LightEntities.data(), ChildrenRetrieved),
              RADIENT_STATUS_OK);
    ASSERT_EQ(ChildrenRetrieved, ChildCount);

    const RadientAnimationRegistryState& RegistryState = pRegistry->GetState();
    ASSERT_EQ(RegistryState.EntryCount, 1u);
    ASSERT_EQ(RegistryState.pEntries[0].BindingCount, 2u);
    RadientAnimationEvaluateInfo EvaluateInfo{};
    EvaluateInfo.Time = 1.f;
    for (Uint32 BindingIndex = 0;
         BindingIndex < RegistryState.pEntries[0].BindingCount;
         ++BindingIndex)
    {
        IRadientAnimationBinding* const pBinding =
            RegistryState.pEntries[0].ppBindings[BindingIndex];
        ASSERT_NE(pBinding, nullptr);
        ASSERT_EQ(pBinding->Evaluate(EvaluateInfo), RADIENT_STATUS_OK);
    }

    const RadientSceneImpl* const pSceneImpl = ClassPtrCast<RadientSceneImpl>(pScene.RawPtr());
    ASSERT_NE(pSceneImpl, nullptr);
    std::vector<RadientSceneState::RenderableLight> Lights;
    ASSERT_EQ(pSceneImpl->GetState().EnumerateRenderableLights(
                  [&Lights](const RadientSceneState::RenderableLight& Light) {
                      Lights.push_back(Light);
                  }),
              RADIENT_STATUS_OK);
    ASSERT_EQ(Lights.size(), 2u);
    for (RadientEntityID LightEntity : LightEntities)
    {
        const auto LightIt = std::find_if(
            Lights.begin(), Lights.end(),
            [LightEntity](const RadientSceneState::RenderableLight& Light) {
                return Light.Entity == LightEntity;
            });
        ASSERT_NE(LightIt, Lights.end());
        EXPECT_FLOAT_EQ(LightIt->Light.Intensity, 8.f);
    }

    RadientTransform Transform;
    ASSERT_EQ(pScene->GetLocalTransform(LightEntities[0], Transform), RADIENT_STATUS_OK);
    ExpectFloat3Near(Transform.Position, {1.f, 2.f, 3.f});

    // The independently registered node binding remains usable when a light
    // component referenced by the light binding disappears.
    ASSERT_EQ(pWriter->RemoveComponent(LightEntities[1], RADIENT_COMPONENT_TYPE_LIGHT),
              RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    EvaluateInfo.Time             = 0.f;
    Uint32 SuccessfulBindingCount = 0;
    Uint32 MissingBindingCount    = 0;
    for (Uint32 BindingIndex = 0; BindingIndex < RegistryState.pEntries[0].BindingCount; ++BindingIndex)
    {
        const RADIENT_STATUS Status = RegistryState.pEntries[0].ppBindings[BindingIndex]->Evaluate(EvaluateInfo);
        EXPECT_TRUE(Status == RADIENT_STATUS_OK || Status == RADIENT_STATUS_NOT_FOUND);
        SuccessfulBindingCount += Status == RADIENT_STATUS_OK ? 1u : 0u;
        MissingBindingCount += Status == RADIENT_STATUS_NOT_FOUND ? 1u : 0u;
    }
    EXPECT_EQ(SuccessfulBindingCount, 1u);
    EXPECT_EQ(MissingBindingCount, 1u);
    ASSERT_EQ(pScene->GetLocalTransform(LightEntities[0], Transform), RADIENT_STATUS_OK);
    ExpectFloat3Near(Transform.Position, {});
}

TEST(RadientGLTFConverterTest, InstantiateSceneGraphAnimatesNodeVisibilityPointer)
{
    RefCntAutoPtr<IRadientEngine> pEngine;
    ASSERT_EQ(CreateRadientEngine({}, pEngine.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pEngine, nullptr);

    RefCntAutoPtr<IRadientAssetManager> pAssetManager;
    ASSERT_EQ(pEngine->GetAssetManager(pAssetManager.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Nodes.emplace_back(0);
    Model.Nodes[0].Name = "AnimatedNode";
    Model.Scenes.resize(1);
    Model.Scenes[0].RootNodes = {&Model.Nodes[0]};

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Visibility";
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::STEP);
    Animation.Samplers[0].Inputs = {0.f, 1.f, 2.f};
    SetAnimationSamplerOutputData(
        Animation.Samplers[0], VT_UINT8, 1, std::initializer_list<Uint8>{0, 1, 0});
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::NODE,
        &Model.Nodes[0],
        "/extensions/KHR_node_visibility/visible",
        0);

    RadientImport::ImportedDocument ImportedScene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, ImportedScene, pAssetManager),
              RADIENT_STATUS_OK);
    ASSERT_EQ(ImportedScene.Animations.size(), 1u);
    EXPECT_TRUE(ImportedScene.Skins.empty());
    EXPECT_TRUE(ImportedScene.Animations[0].SkinMappings.empty());

    RefCntAutoPtr<IRadientScene> pScene;
    ASSERT_EQ(pEngine->CreateScene({}, pScene.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientSceneWriter> pWriter;
    ASSERT_EQ(pEngine->CreateSceneWriter(pScene, pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientAnimationRegistry> pRegistry;
    ASSERT_EQ(pEngine->CreateAnimationRegistry(pScene, pRegistry.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RadientEntityID RootEntity = InvalidRadientEntityID;
    ASSERT_EQ(pWriter->CreateEntity({}, RootEntity), RADIENT_STATUS_OK);
    ASSERT_EQ(RadientImport::InstantiateSceneGraph(
                  ImportedScene, 0, *pWriter, RootEntity, pRegistry),
              RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->CommitChanges(), RADIENT_STATUS_OK);

    RadientEntityID AnimatedEntity    = InvalidRadientEntityID;
    Uint32          ChildrenRetrieved = 0;
    ASSERT_EQ(pScene->GetChildren(RootEntity, 0, 1, &AnimatedEntity, ChildrenRetrieved),
              RADIENT_STATUS_OK);
    ASSERT_EQ(ChildrenRetrieved, 1u);

    const RadientAnimationRegistryState& RegistryState = pRegistry->GetState();
    ASSERT_EQ(RegistryState.EntryCount, 1u);
    ASSERT_EQ(RegistryState.pEntries[0].BindingCount, 1u);
    IRadientAnimationBinding* const pBinding = RegistryState.pEntries[0].ppBindings[0];
    ASSERT_NE(pBinding, nullptr);

    Bool Visible = False;
    ASSERT_EQ(pScene->GetEntityOwnVisibility(AnimatedEntity, Visible), RADIENT_STATUS_OK);
    EXPECT_EQ(Visible, True);

    RadientAnimationEvaluateInfo EvaluateInfo{};
    EvaluateInfo.Time = 0.5f;
    ASSERT_EQ(pBinding->Evaluate(EvaluateInfo), RADIENT_STATUS_OK);
    ASSERT_EQ(pScene->GetEntityOwnVisibility(AnimatedEntity, Visible), RADIENT_STATUS_OK);
    EXPECT_EQ(Visible, False);

    EvaluateInfo.Time = 1.5f;
    ASSERT_EQ(pBinding->Evaluate(EvaluateInfo), RADIENT_STATUS_OK);
    ASSERT_EQ(pScene->GetEntityOwnVisibility(AnimatedEntity, Visible), RADIENT_STATUS_OK);
    EXPECT_EQ(Visible, True);
}

TEST(RadientGLTFConverterTest, AnimationPointerAndCoreChannelAreRetained)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Nodes.emplace_back(0);
    Model.Nodes[0].Name = "AnimatedNode";

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Pointer and transform";
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::STEP);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    SetAnimationSamplerOutputData(
        Animation.Samplers[0], VT_UINT8, 1, std::initializer_list<Uint8>{1, 0});
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[1].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[1], 3, {0.f, 0.f, 0.f, 1.f, 2.f, 3.f});
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::OBJECT_TYPE::NODE,
        &Model.Nodes[0],
        "/extensions/KHR_node_visibility/visible",
        0);
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[0], 1);

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Animations.size(), 1u);
    ASSERT_NE(Scene.Animations[0].pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = Scene.Animations[0].pClip->GetDesc();
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    ASSERT_EQ(ClipDesc.SamplerCount, 2u);
    ASSERT_EQ(ClipDesc.ChannelCount, 2u);

    const Uint32 NodeTargetIndex = FindAnimationTargetIndex(
        ClipDesc, RadientNodeAnimationSchemaID, 0u);
    ASSERT_NE(NodeTargetIndex, InvalidRadientAnimationTargetIndex);
    const RadientAnimationChannelDesc* const pVisibilityChannel =
        FindAnimationChannel(ClipDesc, NodeTargetIndex, RadientNodeVisibilityPropertyName);
    const RadientAnimationChannelDesc* const pTranslationChannel =
        FindAnimationChannel(ClipDesc, NodeTargetIndex, RadientNodeTranslationPropertyName);
    ASSERT_NE(pVisibilityChannel, nullptr);
    ASSERT_NE(pTranslationChannel, nullptr);
    ASSERT_LT(pVisibilityChannel->SamplerIndex, ClipDesc.SamplerCount);
    ASSERT_LT(pTranslationChannel->SamplerIndex, ClipDesc.SamplerCount);
    EXPECT_EQ(ClipDesc.pSamplers[pVisibilityChannel->SamplerIndex].Value.Type,
              RADIENT_ANIMATION_VALUE_TYPE_BOOL);
    EXPECT_EQ(ClipDesc.pSamplers[pTranslationChannel->SamplerIndex].Value.Type,
              RADIENT_ANIMATION_VALUE_TYPE_FLOAT3);
}

TEST(RadientGLTFConverterTest, UnsupportedAnimationPointerDoesNotDiscardCoreChannel)
{
    ExpectAnimationPointerSkippedWithoutDiscardingCoreChannel(
        "/unsupported",
        GLTF::AnimationSampler::INTERPOLATION_TYPE::STEP,
        VT_UINT8);
}

TEST(RadientGLTFConverterTest, InvalidVisibilityPointerValueTypeDoesNotDiscardCoreChannel)
{
    ExpectAnimationPointerSkippedWithoutDiscardingCoreChannel(
        "/extensions/KHR_node_visibility/visible",
        GLTF::AnimationSampler::INTERPOLATION_TYPE::STEP,
        VT_FLOAT32);
}

TEST(RadientGLTFConverterTest, InvalidVisibilityPointerInterpolationDoesNotDiscardCoreChannel)
{
    ExpectAnimationPointerSkippedWithoutDiscardingCoreChannel(
        "/extensions/KHR_node_visibility/visible",
        GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR,
        VT_UINT8);
}

TEST(RadientGLTFConverterTest, UnsupportedLightAnimationPointerDoesNotDiscardCoreChannel)
{
    ExpectLightAnimationPointerSkippedWithoutDiscardingCoreChannel("/type", 1);
}

TEST(RadientGLTFConverterTest, InvalidLightAnimationPointerValueShapeDoesNotDiscardCoreChannel)
{
    ExpectLightAnimationPointerSkippedWithoutDiscardingCoreChannel("/color", 1);
}

TEST(RadientGLTFConverterTest, InvalidLightAnimationPointerKeyValuesDoNotDiscardCoreChannel)
{
    ExpectLightAnimationPointerSkippedWithoutDiscardingCoreChannel(
        "/color", 3, {1.f, 0.5f, 0.25f, 1.f, -0.1f, 0.5f});
    ExpectLightAnimationPointerSkippedWithoutDiscardingCoreChannel(
        "/color", 3, {1.f, 0.5f, 0.25f, 1.f, 1.1f, 0.5f});
    ExpectLightAnimationPointerSkippedWithoutDiscardingCoreChannel(
        "/intensity", 1, {1.f, -1.f});
    ExpectLightAnimationPointerSkippedWithoutDiscardingCoreChannel(
        "/range", 1, {1.f, 0.f});
    ExpectLightAnimationPointerSkippedWithoutDiscardingCoreChannel(
        "/spot/innerConeAngle", 1, {0.1f, 2.f});
    ExpectLightAnimationPointerSkippedWithoutDiscardingCoreChannel(
        "/spot/outerConeAngle", 1, {0.5f, 0.f});
}

TEST(RadientGLTFConverterTest, InvalidLightAnimationPointerComponentTypeDoesNotDiscardCoreChannel)
{
    ExpectLightAnimationPointerSkippedWithoutDiscardingCoreChannel(
        "/intensity", 1, {0.f, 1.f}, VT_INT32);
}

TEST(RadientGLTFConverterTest, LightAnimationPointerMustAddressPropertyDefinedForTargetLight)
{
    ExpectLightAnimationPointerSkippedWithoutDiscardingCoreChannel(
        "/range", 1, {1.f, 2.f}, VT_FLOAT32, GLTF::Light::TYPE::DIRECTIONAL);
    ExpectLightAnimationPointerSkippedWithoutDiscardingCoreChannel(
        "/range", 1, {1.f, 2.f}, VT_FLOAT32, GLTF::Light::TYPE::POINT, 0.f);
    ExpectLightAnimationPointerSkippedWithoutDiscardingCoreChannel(
        "/spot/innerConeAngle", 1, {0.1f, 0.2f}, VT_FLOAT32, GLTF::Light::TYPE::POINT);
}

TEST(RadientGLTFConverterTest, ExtractSceneGraphCreatesMorphWeightAnimation)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    RefCntAutoPtr<IRadientMeshAsset> pMesh = MakeTestMeshAsset("mesh://animation-morph");
    ASSERT_NE(pMesh, nullptr);

    GLTF::Model Model;
    Model.Meshes.resize(1);
    Model.Meshes[0].pUserData = RefCntAutoPtr<IObject>{pMesh.RawPtr(), IID_Unknown};
    Model.Meshes[0].Primitives.emplace_back(0u, 0u, 0u, 1u, 0u, float3{}, float3{});
    Model.Meshes[0].Primitives[0].MorphTargets.resize(3);
    Model.Nodes.emplace_back(0);
    Model.Nodes[0].Name  = "AnimatedMesh";
    Model.Nodes[0].pMesh = &Model.Meshes[0];

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Expression";
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::CUBICSPLINE);
    Animation.Samplers[0].Inputs                     = {2.f, 4.f};
    const std::initializer_list<Float32> MorphValues = {
        0.f, 0.f, 0.f,
        0.1f, 0.2f, 0.3f,
        1.f, 2.f, 3.f,
        4.f, 5.f, 6.f,
        0.4f, 0.5f, 0.6f,
        0.f, 0.f, 0.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 1, MorphValues);
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[1].Inputs = {2.f, 4.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[1], 3, {0.f, 0.f, 0.f, 1.f, 2.f, 3.f});
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::WEIGHTS, &Model.Nodes[0], 0);
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[0], 1);

    Model.Scenes.resize(1);
    Model.Scenes[0].RootNodes = {&Model.Nodes[0]};

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Animations.size(), 1u);
    const RadientImport::ImportedAnimation& ImportedAnimation = Scene.Animations[0];
    EXPECT_TRUE(ImportedAnimation.SkinMappings.empty());
    ASSERT_NE(ImportedAnimation.pClip, nullptr);

    const RadientAnimationClipDesc& ClipDesc = ImportedAnimation.pClip->GetDesc();
    EXPECT_STREQ(ClipDesc.Name, "Expression");
    EXPECT_FLOAT_EQ(ClipDesc.Duration, 2.f);
    ASSERT_EQ(ClipDesc.TargetCount, 2u);
    ASSERT_EQ(ClipDesc.SamplerCount, 2u);
    ASSERT_EQ(ClipDesc.ChannelCount, 2u);

    const Uint32 MorphTargetIndex = FindAnimationTargetIndex(
        ClipDesc, RadientMorphWeightsAnimationSchemaID, 0u);
    const Uint32 TransformTargetIndex = FindAnimationTargetIndex(
        ClipDesc, RadientNodeAnimationSchemaID, 0u);
    ASSERT_NE(MorphTargetIndex, InvalidRadientAnimationTargetIndex);
    ASSERT_NE(TransformTargetIndex, InvalidRadientAnimationTargetIndex);
    EXPECT_NE(MorphTargetIndex, TransformTargetIndex);
    EXPECT_STREQ(ClipDesc.pTargets[MorphTargetIndex].Name, "AnimatedMesh");
    EXPECT_STREQ(ClipDesc.pTargets[TransformTargetIndex].Name, "AnimatedMesh");

    const RadientAnimationChannelDesc* const pWeightChannel =
        FindAnimationChannel(ClipDesc, MorphTargetIndex, RadientMorphWeightsPropertyName);
    ASSERT_NE(pWeightChannel, nullptr);
    EXPECT_EQ(pWeightChannel->FirstArrayElement, 0u);
    ASSERT_LT(pWeightChannel->SamplerIndex, ClipDesc.SamplerCount);

    const RadientAnimationSamplerDesc& WeightSampler =
        ClipDesc.pSamplers[pWeightChannel->SamplerIndex];
    EXPECT_EQ(WeightSampler.Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT);
    EXPECT_EQ(WeightSampler.Value.ArraySize, 3u);
    EXPECT_EQ(WeightSampler.Interpolation, RADIENT_ANIMATION_INTERPOLATION_CUBIC_SPLINE);
    ASSERT_EQ(WeightSampler.KeyframeCount, 2u);
    EXPECT_EQ(WeightSampler.ValueDataSize, sizeof(Float32) * MorphValues.size());
    ASSERT_NE(WeightSampler.pTimes, nullptr);
    EXPECT_FLOAT_EQ(WeightSampler.pTimes[0], 0.f);
    EXPECT_FLOAT_EQ(WeightSampler.pTimes[1], 2.f);
    ASSERT_NE(WeightSampler.pValues, nullptr);
    const auto* const pWeights = static_cast<const Float32*>(WeightSampler.pValues);
    for (size_t ValueIndex = 0; ValueIndex < MorphValues.size(); ++ValueIndex)
        EXPECT_FLOAT_EQ(pWeights[ValueIndex], MorphValues.begin()[ValueIndex]);

    const RadientAnimationChannelDesc* const pTranslationChannel =
        FindAnimationChannel(ClipDesc, TransformTargetIndex, RadientNodeTranslationPropertyName);
    ASSERT_NE(pTranslationChannel, nullptr);
    ASSERT_LT(pTranslationChannel->SamplerIndex, ClipDesc.SamplerCount);
    const RadientAnimationSamplerDesc& TranslationSampler =
        ClipDesc.pSamplers[pTranslationChannel->SamplerIndex];
    EXPECT_EQ(TranslationSampler.Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT3);
    EXPECT_EQ(TranslationSampler.Value.ArraySize, 1u);
}

TEST(RadientGLTFConverterTest, NonFiniteMorphChannelDoesNotDiscardValidTransformChannel)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    RefCntAutoPtr<IRadientMeshAsset> pMesh = MakeTestMeshAsset("mesh://animation-morph-invalid");
    ASSERT_NE(pMesh, nullptr);

    GLTF::Model Model;
    Model.Meshes.resize(1);
    Model.Meshes[0].pUserData = RefCntAutoPtr<IObject>{pMesh.RawPtr(), IID_Unknown};
    Model.Meshes[0].Primitives.emplace_back(0u, 0u, 0u, 1u, 0u, float3{}, float3{});
    Model.Meshes[0].Primitives[0].MorphTargets.resize(3);
    Model.Nodes.emplace_back(0);
    Model.Nodes[0].Name  = "AnimatedMesh";
    Model.Nodes[0].pMesh = &Model.Meshes[0];

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Valid transform and non-finite morph";
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 1, {0.f, 0.1f, 0.2f, 0.3f, std::numeric_limits<Float32>::quiet_NaN(), 0.5f});
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[1].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[1], 3, {0.f, 0.f, 0.f, 1.f, 2.f, 3.f});

    // Put the malformed channel first to verify that a partial morph-channel
    // attempt does not leave an orphan target or sampler in the resulting clip.
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::WEIGHTS, &Model.Nodes[0], 0);
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[0], 1);

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Animations.size(), 1u);
    ASSERT_NE(Scene.Animations[0].pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = Scene.Animations[0].pClip->GetDesc();
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    ASSERT_EQ(ClipDesc.SamplerCount, 1u);
    ASSERT_EQ(ClipDesc.ChannelCount, 1u);
    EXPECT_EQ(ClipDesc.pTargets[0].Schema, RadientNodeAnimationSchemaID);
    EXPECT_EQ(ClipDesc.pTargets[0].Object, 0u);

    const RadientAnimationChannelDesc& Channel = ClipDesc.pChannels[0];
    EXPECT_EQ(Channel.TargetIndex, 0u);
    EXPECT_STREQ(Channel.Property, RadientNodeTranslationPropertyName);
    EXPECT_EQ(Channel.SamplerIndex, 0u);
    EXPECT_EQ(ClipDesc.pSamplers[0].Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT3);
    EXPECT_EQ(ClipDesc.pSamplers[0].Value.ArraySize, 1u);
}

TEST(RadientGLTFConverterTest, MorphAnimationSkipsNonFiniteWeightValue)
{
    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(ExtractSingleMorphAnimation(
                  2,
                  GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR,
                  1,
                  {0.f, 0.25f,
                   std::numeric_limits<Float32>::quiet_NaN(), 1.f},
                  Scene),
              RADIENT_STATUS_OK);
    EXPECT_TRUE(Scene.Animations.empty());
}

TEST(RadientGLTFConverterTest, MorphAnimationSkipsNonFiniteKeyTime)
{
    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(ExtractSingleMorphAnimation(
                  2,
                  GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR,
                  1,
                  {0.f, 0.25f,
                   0.75f, 1.f},
                  Scene,
                  {0.f, std::numeric_limits<Float32>::infinity()}),
              RADIENT_STATUS_OK);
    EXPECT_TRUE(Scene.Animations.empty());
}

TEST(RadientGLTFConverterTest, MorphAnimationSkipsNonMonotonicKeyTimes)
{
    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(ExtractSingleMorphAnimation(
                  2,
                  GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR,
                  1,
                  {0.f, 0.25f,
                   0.75f, 1.f},
                  Scene,
                  {1.f, 0.f}),
              RADIENT_STATUS_OK);
    EXPECT_TRUE(Scene.Animations.empty());
}

TEST(RadientGLTFConverterTest, MorphAnimationSkipsInvalidLinearWeightValueCount)
{
    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(ExtractSingleMorphAnimation(
                  3,
                  GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR,
                  1,
                  {0.f, 0.1f, 0.2f, 0.3f, 0.4f},
                  Scene),
              RADIENT_STATUS_OK);
    EXPECT_TRUE(Scene.Animations.empty());
}

TEST(RadientGLTFConverterTest, MorphAnimationSkipsInvalidCubicWeightValueCount)
{
    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(ExtractSingleMorphAnimation(
                  3,
                  GLTF::AnimationSampler::INTERPOLATION_TYPE::CUBICSPLINE,
                  1,
                  {0.f, 0.f, 0.f,
                   0.1f, 0.2f, 0.3f,
                   0.f, 0.f, 0.f,
                   0.f, 0.f, 0.f,
                   0.4f, 0.5f, 0.6f,
                   0.f, 0.f},
                  Scene),
              RADIENT_STATUS_OK);
    EXPECT_TRUE(Scene.Animations.empty());
}

TEST(RadientGLTFConverterTest, MorphAnimationSkipsNonScalarOutputAccessor)
{
    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(ExtractSingleMorphAnimation(
                  3,
                  GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR,
                  3,
                  {0.f, 0.1f, 0.2f,
                   0.3f, 0.4f, 0.5f},
                  Scene),
              RADIENT_STATUS_OK);
    EXPECT_TRUE(Scene.Animations.empty());
}

TEST(RadientGLTFConverterTest, MorphAnimationSkipsNodeWithoutMorphTargets)
{
    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(ExtractSingleMorphAnimation(
                  0,
                  GLTF::AnimationSampler::INTERPOLATION_TYPE::STEP,
                  1,
                  {0.f, 1.f},
                  Scene),
              RADIENT_STATUS_OK);
    EXPECT_TRUE(Scene.Animations.empty());
}

TEST(RadientGLTFConverterTest, MorphAnimationSkipsNodeWithoutMesh)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Nodes.emplace_back(0);
    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::STEP);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 1, {0.f, 1.f});
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::WEIGHTS, &Model.Nodes[0], 0);

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);
    EXPECT_TRUE(Scene.Animations.empty());
}

TEST(RadientGLTFConverterTest, MorphAnimationSkipsSharedSamplerWithIncompatibleArraySize)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    RefCntAutoPtr<IRadientMeshAsset> pMesh2 = MakeTestMeshAsset("mesh://animation-morph-two");
    RefCntAutoPtr<IRadientMeshAsset> pMesh3 = MakeTestMeshAsset("mesh://animation-morph-three");
    ASSERT_NE(pMesh2, nullptr);
    ASSERT_NE(pMesh3, nullptr);

    GLTF::Model Model;
    Model.Meshes.resize(2);
    Model.Meshes[0].pUserData = RefCntAutoPtr<IObject>{pMesh2.RawPtr(), IID_Unknown};
    Model.Meshes[1].pUserData = RefCntAutoPtr<IObject>{pMesh3.RawPtr(), IID_Unknown};
    Model.Meshes[0].Primitives.emplace_back(0u, 0u, 0u, 1u, 0u, float3{}, float3{});
    Model.Meshes[1].Primitives.emplace_back(0u, 0u, 0u, 1u, 0u, float3{}, float3{});
    Model.Meshes[0].Primitives[0].MorphTargets.resize(2);
    Model.Meshes[1].Primitives[0].MorphTargets.resize(3);
    Model.Nodes.reserve(2);
    Model.Nodes.emplace_back(0);
    Model.Nodes.emplace_back(1);
    Model.Nodes[0].pMesh = &Model.Meshes[0];
    Model.Nodes[1].pMesh = &Model.Meshes[1];

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 1, {0.f, 0.25f, 0.5f, 0.75f});
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::WEIGHTS, &Model.Nodes[0], 0);
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::WEIGHTS, &Model.Nodes[1], 0);

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);
    ASSERT_EQ(Scene.Animations.size(), 1u);
    ASSERT_NE(Scene.Animations[0].pClip, nullptr);

    const RadientAnimationClipDesc& ClipDesc = Scene.Animations[0].pClip->GetDesc();
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    ASSERT_EQ(ClipDesc.SamplerCount, 1u);
    ASSERT_EQ(ClipDesc.ChannelCount, 1u);
    EXPECT_EQ(ClipDesc.pTargets[0].Schema, RadientMorphWeightsAnimationSchemaID);
    EXPECT_EQ(ClipDesc.pTargets[0].Object, 0u);
    EXPECT_EQ(ClipDesc.pSamplers[0].Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT);
    EXPECT_EQ(ClipDesc.pSamplers[0].Value.ArraySize, 2u);
    EXPECT_EQ(ClipDesc.pChannels[0].TargetIndex, 0u);
    EXPECT_STREQ(ClipDesc.pChannels[0].Property, RadientMorphWeightsPropertyName);
    EXPECT_EQ(ClipDesc.pChannels[0].SamplerIndex, 0u);
}

TEST(RadientGLTFConverterTest, GenericAnimationRetainsTargetsOutsideSkeletonMappings)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Nodes.reserve(3);
    Model.Nodes.emplace_back(0);
    Model.Nodes.emplace_back(1);
    Model.Nodes.emplace_back(2);
    Model.Nodes[0].Name     = "LooseNode";
    Model.Nodes[1].Name     = "SkeletonRoot";
    Model.Nodes[1].Children = {&Model.Nodes[2]};
    Model.Nodes[2].Name     = "Joint";
    Model.Nodes[2].Parent   = &Model.Nodes[1];

    Model.Skins.resize(1);
    Model.Skins[0].pSkeletonRoot = &Model.Nodes[1];
    Model.Skins[0].Joints        = {&Model.Nodes[2]};

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Mixed motion";
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 3, {0.f, 0.f, 0.f, 1.f, 0.f, 0.f});
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::STEP);
    Animation.Samplers[1].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[1], 3, {1.f, 1.f, 1.f, 2.f, 2.f, 2.f});
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[1], 0);
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::SCALE, &Model.Nodes[0], 1);

    Model.Scenes.resize(1);
    Model.Scenes[0].RootNodes = {&Model.Nodes[0], &Model.Nodes[1]};

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Animations.size(), 1u);
    const RadientImport::ImportedAnimation& ImportedAnimation = Scene.Animations[0];
    ASSERT_NE(ImportedAnimation.pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = ImportedAnimation.pClip->GetDesc();
    ASSERT_EQ(ClipDesc.TargetCount, 2u);
    ASSERT_EQ(ClipDesc.SamplerCount, 2u);
    ASSERT_EQ(ClipDesc.ChannelCount, 2u);

    const Uint32 RootTargetIndex  = FindAnimationTargetIndex(ClipDesc, RadientNodeAnimationSchemaID, 1u);
    const Uint32 LooseTargetIndex = FindAnimationTargetIndex(ClipDesc, RadientNodeAnimationSchemaID, 0u);
    ASSERT_NE(RootTargetIndex, InvalidRadientAnimationTargetIndex);
    ASSERT_NE(LooseTargetIndex, InvalidRadientAnimationTargetIndex);
    EXPECT_STREQ(ClipDesc.pTargets[RootTargetIndex].Name, "SkeletonRoot");
    EXPECT_STREQ(ClipDesc.pTargets[LooseTargetIndex].Name, "LooseNode");
    EXPECT_NE(FindAnimationChannel(ClipDesc, RootTargetIndex, RadientNodeTranslationPropertyName), nullptr);
    EXPECT_NE(FindAnimationChannel(ClipDesc, LooseTargetIndex, RadientNodeScalePropertyName), nullptr);

    ASSERT_EQ(ImportedAnimation.SkinMappings.size(), 1u);
    const RadientImport::ImportedAnimationSkinMapping* const pSkinMapping =
        FindAnimationSkinMapping(ImportedAnimation, 0u);
    ASSERT_NE(pSkinMapping, nullptr);
    ASSERT_EQ(pSkinMapping->JointMappings.size(), 1u);
    const RadientAnimationDestinationMappingDesc* const pRootMapping =
        FindJointMapping(*pSkinMapping, RootTargetIndex);
    ASSERT_NE(pRootMapping, nullptr);
    EXPECT_EQ(pRootMapping->DestinationElement, 0u);
    EXPECT_EQ(FindJointMapping(*pSkinMapping, LooseTargetIndex), nullptr);
}

TEST(RadientGLTFConverterTest, GenericAnimationReusesCompatibleSourceSamplerAcrossProperties)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Nodes.emplace_back(0);
    Model.Nodes[0].Name = "AnimatedNode";

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Shared sampler";
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 3, {1.f, 2.f, 3.f, 4.f, 5.f, 6.f});
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[0], 0);
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::SCALE, &Model.Nodes[0], 0);

    Model.Scenes.resize(1);
    Model.Scenes[0].RootNodes = {&Model.Nodes[0]};

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Animations.size(), 1u);
    const RadientImport::ImportedAnimation& ImportedAnimation = Scene.Animations[0];
    ASSERT_NE(ImportedAnimation.pClip, nullptr);
    EXPECT_TRUE(ImportedAnimation.SkinMappings.empty());

    const RadientAnimationClipDesc& ClipDesc = ImportedAnimation.pClip->GetDesc();
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    ASSERT_EQ(ClipDesc.SamplerCount, 1u);
    ASSERT_EQ(ClipDesc.ChannelCount, 2u);
    const Uint32 NodeTargetIndex = FindAnimationTargetIndex(ClipDesc, RadientNodeAnimationSchemaID, 0u);
    ASSERT_NE(NodeTargetIndex, InvalidRadientAnimationTargetIndex);

    const RadientAnimationChannelDesc* const pTranslationChannel =
        FindAnimationChannel(ClipDesc, NodeTargetIndex, RadientNodeTranslationPropertyName);
    const RadientAnimationChannelDesc* const pScaleChannel =
        FindAnimationChannel(ClipDesc, NodeTargetIndex, RadientNodeScalePropertyName);
    ASSERT_NE(pTranslationChannel, nullptr);
    ASSERT_NE(pScaleChannel, nullptr);
    EXPECT_EQ(pTranslationChannel->SamplerIndex, pScaleChannel->SamplerIndex);
    EXPECT_EQ(pTranslationChannel->SamplerIndex, 0u);
    EXPECT_EQ(ClipDesc.pSamplers[0].Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT3);
    EXPECT_EQ(ClipDesc.pSamplers[0].Value.ArraySize, 1u);
}

TEST(RadientGLTFConverterTest, GenericAnimationSkipsChannelWithIncompatibleSharedSamplerType)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Nodes.emplace_back(0);

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 3, {0.f, 0.f, 0.f, 1.f, 1.f, 1.f});
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[0], 0);
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::ROTATION, &Model.Nodes[0], 0);

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Animations.size(), 1u);
    ASSERT_NE(Scene.Animations[0].pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = Scene.Animations[0].pClip->GetDesc();
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    ASSERT_EQ(ClipDesc.SamplerCount, 1u);
    ASSERT_EQ(ClipDesc.ChannelCount, 1u);
    EXPECT_STREQ(ClipDesc.pChannels[0].Property, RadientNodeTranslationPropertyName);
    EXPECT_EQ(ClipDesc.pSamplers[0].Value.Type, RADIENT_ANIMATION_VALUE_TYPE_FLOAT3);
}

TEST(RadientGLTFConverterTest, MalformedTransformOnlyAnimationDoesNotFailSceneConversion)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Nodes.emplace_back(0);

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Malformed transform animation";
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 2, {0.f, 0.f, 1.f, 1.f});
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[0], 0);

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);
    EXPECT_TRUE(Scene.Animations.empty());
}

TEST(RadientGLTFConverterTest, InvalidAnimationTimeRangeDoesNotDiscardFollowingAnimation)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Nodes.emplace_back(0);
    Model.Animations.resize(2);

    const Float32 MaxTime = (std::numeric_limits<Float32>::max)();

    GLTF::Animation& InvalidAnimation = Model.Animations[0];
    InvalidAnimation.Name             = "Overflowing time range";
    InvalidAnimation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    InvalidAnimation.Samplers[0].Inputs = {-MaxTime, -1.f};
    SetFloatAnimationSamplerOutputData(InvalidAnimation.Samplers[0], 3, {0.f, 0.f, 0.f, 1.f, 0.f, 0.f});
    InvalidAnimation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    InvalidAnimation.Samplers[1].Inputs = {1.f, MaxTime};
    SetFloatAnimationSamplerOutputData(InvalidAnimation.Samplers[1], 3, {1.f, 1.f, 1.f, 2.f, 2.f, 2.f});
    InvalidAnimation.Channels.emplace_back(
        GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[0], 0);
    InvalidAnimation.Channels.emplace_back(
        GLTF::AnimationChannel::PATH_TYPE::SCALE, &Model.Nodes[0], 1);

    GLTF::Animation& ValidAnimation = Model.Animations[1];
    ValidAnimation.Name             = "Valid following animation";
    ValidAnimation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    ValidAnimation.Samplers[0].Inputs = {2.f, 4.f};
    SetFloatAnimationSamplerOutputData(ValidAnimation.Samplers[0], 3, {0.f, 0.f, 0.f, 1.f, 2.f, 3.f});
    ValidAnimation.Channels.emplace_back(
        GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[0], 0);

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Animations.size(), 1u);
    ASSERT_NE(Scene.Animations[0].pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = Scene.Animations[0].pClip->GetDesc();
    EXPECT_STREQ(ClipDesc.Name, "Valid following animation");
    EXPECT_FLOAT_EQ(ClipDesc.Duration, 2.f);
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    ASSERT_EQ(ClipDesc.SamplerCount, 1u);
    ASSERT_EQ(ClipDesc.ChannelCount, 1u);
    EXPECT_STREQ(ClipDesc.pChannels[0].Property, RadientNodeTranslationPropertyName);
    ASSERT_EQ(ClipDesc.pSamplers[0].KeyframeCount, 2u);
    ASSERT_NE(ClipDesc.pSamplers[0].pTimes, nullptr);
    EXPECT_FLOAT_EQ(ClipDesc.pSamplers[0].pTimes[0], 0.f);
    EXPECT_FLOAT_EQ(ClipDesc.pSamplers[0].pTimes[1], 2.f);
}

TEST(RadientGLTFConverterTest, StoppedAssetManagerAnimationFailureRemainsFatal)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);
    ASSERT_EQ(pAssetManager->Stop(nullptr), RADIENT_STATUS_OK);

    GLTF::Model Model;
    Model.Nodes.emplace_back(0);
    Model.Animations.resize(1);

    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 3, {0.f, 0.f, 0.f, 1.f, 2.f, 3.f});
    Animation.Channels.emplace_back(
        GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[0], 0);

    RadientImport::ImportedDocument Scene;
    EXPECT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager),
              RADIENT_STATUS_INVALID_OPERATION);
    EXPECT_TRUE(Scene.Animations.empty());
}

TEST(RadientGLTFConverterTest, OneSourceAnimationTargetsEveryAffectedSkeleton)
{
    RefCntAutoPtr<RadientAssetManagerImpl> pAssetManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pAssetManager, nullptr);

    GLTF::Model Model;
    Model.Nodes.reserve(2);
    Model.Nodes.emplace_back(0);
    Model.Nodes.emplace_back(1);
    Model.Nodes[0].Name     = "Root";
    Model.Nodes[0].Children = {&Model.Nodes[1]};
    Model.Nodes[1].Name     = "Joint";
    Model.Nodes[1].Parent   = &Model.Nodes[0];

    Model.Skins.resize(2);
    for (GLTF::Skin& Skin : Model.Skins)
    {
        Skin.pSkeletonRoot = &Model.Nodes[1];
        Skin.Joints        = {&Model.Nodes[1]};
    }

    Model.Animations.resize(1);
    GLTF::Animation& Animation = Model.Animations[0];
    Animation.Name             = "Shared motion";
    Animation.Samplers.emplace_back(GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR);
    Animation.Samplers[0].Inputs = {0.f, 1.f};
    SetFloatAnimationSamplerOutputData(Animation.Samplers[0], 3, {0.f, 0.f, 0.f, 1.f, 0.f, 0.f});
    Animation.Channels.emplace_back(GLTF::AnimationChannel::PATH_TYPE::TRANSLATION, &Model.Nodes[1], 0);

    RadientImport::ImportedDocument Scene;
    ASSERT_EQ(RadientGLTFConverter::ExtractSceneGraph(Model, Scene, pAssetManager), RADIENT_STATUS_OK);

    ASSERT_EQ(Scene.Skins.size(), 2u);
    ASSERT_EQ(Scene.Animations.size(), 1u);

    const RadientImport::ImportedAnimation& ImportedAnimation = Scene.Animations[0];
    ASSERT_NE(ImportedAnimation.pClip, nullptr);
    const RadientAnimationClipDesc& ClipDesc = ImportedAnimation.pClip->GetDesc();
    EXPECT_STREQ(ClipDesc.Name, "Shared motion");
    EXPECT_FLOAT_EQ(ClipDesc.Duration, 1.f);
    ASSERT_EQ(ClipDesc.TargetCount, 1u);
    ASSERT_EQ(ClipDesc.SamplerCount, 1u);
    ASSERT_EQ(ClipDesc.ChannelCount, 1u);

    const Uint32 JointTargetIndex = FindAnimationTargetIndex(ClipDesc, RadientNodeAnimationSchemaID, 1u);
    ASSERT_NE(JointTargetIndex, InvalidRadientAnimationTargetIndex);
    EXPECT_STREQ(ClipDesc.pTargets[JointTargetIndex].Name, "Joint");
    const RadientAnimationChannelDesc* const pTranslationChannel =
        FindAnimationChannel(ClipDesc, JointTargetIndex, RadientNodeTranslationPropertyName);
    ASSERT_NE(pTranslationChannel, nullptr);

    ASSERT_EQ(ImportedAnimation.SkinMappings.size(), 2u);
    for (Uint32 SkinIndex = 0; SkinIndex < 2; ++SkinIndex)
    {
        const RadientImport::ImportedAnimationSkinMapping* const pSkinMapping =
            FindAnimationSkinMapping(ImportedAnimation, SkinIndex);
        ASSERT_NE(pSkinMapping, nullptr);
        ASSERT_EQ(pSkinMapping->JointMappings.size(), 1u);
        const RadientAnimationDestinationMappingDesc* const pJointMapping =
            FindJointMapping(*pSkinMapping, JointTargetIndex);
        ASSERT_NE(pJointMapping, nullptr);
        EXPECT_EQ(pJointMapping->DestinationElement, 1u);
    }

    EXPECT_NE(Scene.Skins[0]->GetDesc().pSkeleton, Scene.Skins[1]->GetDesc().pSkeleton);
}
