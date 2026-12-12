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

#include "Import/RadientGLTFConverter.hpp"

#include "Core/RadientValidation.hpp"
#include "Math/RadientMath.hpp"
#include "Math/RadientMeshUtils.hpp"
#include "RadientAnimation.h"
#include "RadientMorphTargets.h"
#include "RadientSkinning.h"
#include "RadientStandardMaterialParameters.h"

#include "Errors.hpp"
#include "GLTFBuilder.hpp"
#include "GLTFLoader.hpp"
#include "GraphicsAccessories.hpp"

#define TINYGLTF_NO_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE
#include "../../../../DiligentTools/ThirdParty/tinygltf/tiny_gltf.h"

#include "TinyGltfModelView.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Diligent
{

namespace
{

using RadientValidation::CheckedMultiply;
using RadientValidation::IsAddressableArray;

RADIENT_STATUS CreateDocumentDataBlob(const std::shared_ptr<const GLTF::Document>& pDocument,
                                      const void*                                  pData,
                                      Uint64                                       Size,
                                      IRadientDataBlob**                           ppBlob)
{
    std::unique_ptr<std::shared_ptr<const GLTF::Document>> pDocumentOwner =
        std::make_unique<std::shared_ptr<const GLTF::Document>>(pDocument);
    RadientDataBlobCreateInfo BlobCI;
    BlobCI.pData     = pData;
    BlobCI.Size      = Size;
    BlobCI.pUserData = pDocumentOwner.get();
    BlobCI.OnDestroy = [](void* pUserData) {
        delete static_cast<std::shared_ptr<const GLTF::Document>*>(pUserData);
    };
    const RADIENT_STATUS Status = CreateRadientDataBlob(BlobCI, RADIENT_DATA_BLOB_STORAGE_MODE_REFERENCE, ppBlob);
    if (Status == RADIENT_STATUS_OK)
        pDocumentOwner.release();
    return Status;
}

bool HasValidAccessorStorage(const GLTF::TinyGltfModelView& GltfModel, int AccessorId)
{
    // GetGltfDataInfo assumes valid references and adds the two byte offsets.
    // Check the reference chain and its enclosing ranges before calling it.
    const tinygltf::Model& Model = GltfModel.Get();
    if (AccessorId < 0 || static_cast<size_t>(AccessorId) >= Model.accessors.size())
        return false;

    const tinygltf::Accessor& Accessor = Model.accessors[AccessorId];
    if (Accessor.bufferView < 0 || static_cast<size_t>(Accessor.bufferView) >= Model.bufferViews.size())
        return false;

    const tinygltf::BufferView& View = Model.bufferViews[Accessor.bufferView];
    if (View.buffer < 0 || static_cast<size_t>(View.buffer) >= Model.buffers.size())
        return false;

    return Accessor.byteOffset <= View.byteLength &&
        RadientValidation::IsValidSubrange(View.byteOffset, View.byteLength, Model.buffers[View.buffer].data.size());
}

RADIENT_VERTEX_COMPONENT_TYPE ToRadientVertexComponentType(VALUE_TYPE Type)
{
    switch (Type)
    {
        case VT_INT8: return RADIENT_VERTEX_COMPONENT_TYPE_INT8;
        case VT_UINT8: return RADIENT_VERTEX_COMPONENT_TYPE_UINT8;
        case VT_INT16: return RADIENT_VERTEX_COMPONENT_TYPE_INT16;
        case VT_UINT16: return RADIENT_VERTEX_COMPONENT_TYPE_UINT16;
        case VT_INT32: return RADIENT_VERTEX_COMPONENT_TYPE_INT32;
        case VT_UINT32: return RADIENT_VERTEX_COMPONENT_TYPE_UINT32;
        case VT_FLOAT16: return RADIENT_VERTEX_COMPONENT_TYPE_FLOAT16;
        case VT_FLOAT32: return RADIENT_VERTEX_COMPONENT_TYPE_FLOAT32;
        default: return RADIENT_VERTEX_COMPONENT_TYPE_UNKNOWN;
    }
}

RADIENT_INDEX_TYPE ToRadientIndexType(VALUE_TYPE Type)
{
    switch (Type)
    {
        case VT_UINT8: return RADIENT_INDEX_TYPE_UINT8;
        case VT_UINT16: return RADIENT_INDEX_TYPE_UINT16;
        case VT_UINT32: return RADIENT_INDEX_TYPE_UINT32;
        default: return RADIENT_INDEX_TYPE_NONE;
    }
}

template <typename IndexType>
void WriteTriangleListIndices(const void* pSourceIndices,
                              Uint32      SourceCount,
                              int         PrimitiveMode,
                              void*       pOutputIndices)
{
    const Uint8* const pSource = static_cast<const Uint8*>(pSourceIndices);
    Uint8* const       pOutput = static_cast<Uint8*>(pOutputIndices);
    for (Uint32 Triangle = 0; Triangle < SourceCount - 2u; ++Triangle)
    {
        // Keep the source triangle parity even when a triangle is degenerate.
        const Uint32 First  = PrimitiveMode == TINYGLTF_MODE_TRIANGLE_FAN ? 0u : Triangle + (Triangle & 1u);
        const Uint32 Second = PrimitiveMode == TINYGLTF_MODE_TRIANGLE_FAN ? Triangle + 1u : Triangle + 1u - (Triangle & 1u);
        const Uint32 Third  = Triangle + 2u;
        IndexType    Indices[3];
        if (pSource != nullptr)
        {
            std::memcpy(&Indices[0], pSource + size_t{First} * sizeof(IndexType), sizeof(IndexType));
            std::memcpy(&Indices[1], pSource + size_t{Second} * sizeof(IndexType), sizeof(IndexType));
            std::memcpy(&Indices[2], pSource + size_t{Third} * sizeof(IndexType), sizeof(IndexType));
        }
        else
        {
            Indices[0] = static_cast<IndexType>(First);
            Indices[1] = static_cast<IndexType>(Second);
            Indices[2] = static_cast<IndexType>(Third);
        }
        std::memcpy(pOutput + size_t{Triangle} * sizeof(Indices), Indices, sizeof(Indices));
    }
}

RadientTransform ToRadientTransform(const GLTF::Node& Node)
{
    // GLTF nodes define either a matrix or TRS. Keep the common TRS path direct
    // and only decompose a matrix when the node actually uses one.
    if (Node.Matrix != float4x4::Identity())
        return RadientMath::MatrixToTransform(RadientMath::ToRadientMatrix(Node.Matrix));

    RadientTransform Transform{};
    Transform.Position = RadientMath::ToRadientFloat3(Node.Translation);
    Transform.Rotation = RadientMath::ToRadientQuaternion(Node.Rotation);
    Transform.Scale    = RadientMath::ToRadientFloat3(Node.Scale);
    return Transform;
}

RadientCameraComponent ToRadientCamera(const GLTF::Camera& Camera)
{
    RadientCameraComponent Result{};

    if (Camera.Type == GLTF::Camera::Projection::Orthographic)
    {
        Result.Projection         = RADIENT_CAMERA_PROJECTION_ORTHOGRAPHIC;
        Result.HorizontalAperture = 2.f * Camera.Orthographic.XMag;
        Result.VerticalAperture   = 2.f * Camera.Orthographic.YMag;
        Result.ClippingRange      = {Camera.Orthographic.ZNear, Camera.Orthographic.ZFar};
    }
    else if (Camera.Type == GLTF::Camera::Projection::Perspective)
    {
        Result.Projection    = RADIENT_CAMERA_PROJECTION_PERSPECTIVE;
        Result.ClippingRange = {Camera.Perspective.ZNear, Camera.Perspective.ZFar};

        if (Camera.Perspective.AspectRatio > 0.f)
            Result.HorizontalAperture = Result.VerticalAperture * Camera.Perspective.AspectRatio;

        if (Camera.Perspective.YFov > 0.f)
            Result.FocalLength = Result.VerticalAperture / (2.f * std::tan(Camera.Perspective.YFov * 0.5f));
    }

    return Result;
}

RADIENT_LIGHT_TYPE ToRadientLightType(GLTF::Light::TYPE Type)
{
    switch (Type)
    {
        case GLTF::Light::TYPE::DIRECTIONAL:
            return RADIENT_LIGHT_TYPE_DIRECTIONAL;

        case GLTF::Light::TYPE::POINT:
            return RADIENT_LIGHT_TYPE_POINT;

        case GLTF::Light::TYPE::SPOT:
            return RADIENT_LIGHT_TYPE_SPOT;

        default:
            UNEXPECTED("Unexpected GLTF light type");
            return RADIENT_LIGHT_TYPE_DIRECTIONAL;
    }
}

RadientLightComponent ToRadientLight(const GLTF::Light& Light)
{
    RadientLightComponent Result{};
    Result.Type           = ToRadientLightType(Light.Type);
    Result.Color          = RadientMath::ToRadientFloat3(Light.Color);
    Result.Intensity      = Light.Intensity;
    Result.Range          = Light.Range;
    Result.InnerConeAngle = Light.InnerConeAngle;
    Result.OuterConeAngle = Light.OuterConeAngle;
    return Result;
}

bool GetNodeIndex(const GLTF::Model& Model,
                  const GLTF::Node*  pNode,
                  Uint32&            NodeIndex)
{
    if (pNode == nullptr ||
        pNode->Index < 0 ||
        static_cast<size_t>(pNode->Index) >= Model.Nodes.size() ||
        pNode != &Model.Nodes[static_cast<size_t>(pNode->Index)])
    {
        return false;
    }

    NodeIndex = static_cast<Uint32>(pNode->Index);
    return true;
}

bool GetLightIndex(const GLTF::Model& Model,
                   const GLTF::Light* pLight,
                   Uint32&            LightIndex)
{
    if (pLight == nullptr)
        return false;

    for (size_t Index = 0; Index < Model.Lights.size(); ++Index)
    {
        if (&Model.Lights[Index] != pLight)
            continue;
        LightIndex = static_cast<Uint32>(Index);
        return true;
    }

    return false;
}

struct SkinImportContext
{
    std::vector<Uint32> NodeToSkeletonJoint;
};

RADIENT_STATUS CreateImportedSkin(const GLTF::Model&                Model,
                                  Uint32                            SkinIndex,
                                  IRadientAssetManager&             AssetManager,
                                  RefCntAutoPtr<IRadientSkinAsset>& pSkin,
                                  SkinImportContext&                Context)
{
    VERIFY_EXPR(SkinIndex < Model.Skins.size());
    const GLTF::Skin& Skin = Model.Skins[SkinIndex];

    if (Skin.Joints.empty() || Skin.Joints.size() > std::numeric_limits<Uint32>::max())
    {
        LOG_ERROR_MESSAGE("GLTF skin ", SkinIndex, " must contain at least one joint");
        return RADIENT_STATUS_INVALID_DATA;
    }

    if (!Skin.InverseBindMatrices.empty() &&
        Skin.InverseBindMatrices.size() != Skin.Joints.size())
    {
        LOG_ERROR_MESSAGE("GLTF skin ", SkinIndex, " contains ", Skin.Joints.size(),
                          " joints, but ", Skin.InverseBindMatrices.size(), " inverse-bind matrices");
        return RADIENT_STATUS_INVALID_DATA;
    }

    // A glTF skin only lists palette joints. Preserve every ancestor as well,
    // because non-joint nodes may contribute transforms to the joint hierarchy.
    std::vector<Uint8> IncludedNodes(Model.Nodes.size(), 0);
    std::vector<Uint8> PaletteNodes(Model.Nodes.size(), 0);
    for (size_t PaletteIndex = 0; PaletteIndex < Skin.Joints.size(); ++PaletteIndex)
    {
        const GLTF::Node* pJoint = Skin.Joints[PaletteIndex];
        Uint32            JointNodeIndex;
        if (!GetNodeIndex(Model, pJoint, JointNodeIndex))
        {
            LOG_ERROR_MESSAGE("GLTF skin ", SkinIndex, " references an invalid joint node at palette index ", PaletteIndex);
            return RADIENT_STATUS_INVALID_DATA;
        }
        if (PaletteNodes[JointNodeIndex] != 0)
        {
            LOG_ERROR_MESSAGE("GLTF skin ", SkinIndex, " references node ", JointNodeIndex, " more than once");
            return RADIENT_STATUS_INVALID_DATA;
        }
        PaletteNodes[JointNodeIndex] = 1;

        for (const GLTF::Node* pAncestor = pJoint; pAncestor != nullptr; pAncestor = pAncestor->Parent)
        {
            Uint32 AncestorIndex;
            if (!GetNodeIndex(Model, pAncestor, AncestorIndex))
            {
                LOG_ERROR_MESSAGE("GLTF skin ", SkinIndex, " contains an invalid joint ancestor");
                return RADIENT_STATUS_INVALID_DATA;
            }

            if (IncludedNodes[AncestorIndex] != 0)
                break;

            IncludedNodes[AncestorIndex] = 1;
        }
    }

    std::vector<Uint32> NodeToSkeletonJoint(Model.Nodes.size(), InvalidRadientJointIndex);
    Uint32              SkeletonJointCount = 0;
    for (size_t NodeIndex = 0; NodeIndex < IncludedNodes.size(); ++NodeIndex)
    {
        if (IncludedNodes[NodeIndex] != 0)
            NodeToSkeletonJoint[NodeIndex] = SkeletonJointCount++;
    }

    std::vector<RadientSkeletonJointDesc> SkeletonJoints(SkeletonJointCount);
    for (size_t NodeIndex = 0; NodeIndex < IncludedNodes.size(); ++NodeIndex)
    {
        if (IncludedNodes[NodeIndex] == 0)
            continue;

        const GLTF::Node&         Node  = Model.Nodes[NodeIndex];
        RadientSkeletonJointDesc& Joint = SkeletonJoints[NodeToSkeletonJoint[NodeIndex]];
        Joint.Name                      = Node.Name.c_str();
        Joint.LocalRestTransform        = ToRadientTransform(Node);

        if (Node.Parent != nullptr)
        {
            Uint32 ParentNodeIndex;
            if (!GetNodeIndex(Model, Node.Parent, ParentNodeIndex) ||
                NodeToSkeletonJoint[ParentNodeIndex] == InvalidRadientJointIndex)
            {
                LOG_ERROR_MESSAGE("GLTF skin ", SkinIndex, " contains an invalid joint parent");
                return RADIENT_STATUS_INVALID_DATA;
            }
            Joint.ParentJointIndex = NodeToSkeletonJoint[ParentNodeIndex];
        }
    }

    RadientSkeletonDesc SkeletonDesc{};
    SkeletonDesc.Name       = Skin.Name.c_str();
    SkeletonDesc.pJoints    = SkeletonJoints.data();
    SkeletonDesc.JointCount = SkeletonJointCount;

    RefCntAutoPtr<IRadientSkeletonAsset> pSkeleton;
    RADIENT_STATUS                       Status = AssetManager.CreateSkeleton(SkeletonDesc, pSkeleton.GetAddressOfEmpty());
    if (RADIENT_FAILED(Status) || pSkeleton == nullptr)
        return RADIENT_FAILED(Status) ? Status : RADIENT_STATUS_FAILED;

    std::vector<RadientSkinJointBindingDesc> SkinJoints(Skin.Joints.size());
    for (size_t PaletteIndex = 0; PaletteIndex < Skin.Joints.size(); ++PaletteIndex)
    {
        Uint32 JointNodeIndex;
        if (!GetNodeIndex(Model, Skin.Joints[PaletteIndex], JointNodeIndex))
        {
            UNEXPECTED("A validated GLTF skin joint became invalid");
            return RADIENT_STATUS_INVALID_DATA;
        }

        RadientSkinJointBindingDesc& Joint = SkinJoints[PaletteIndex];
        Joint.SkeletonJointIndex           = NodeToSkeletonJoint[JointNodeIndex];
        Joint.InverseBindMatrix            = RadientMath::ToRadientMatrix(
            Skin.InverseBindMatrices.empty() ?
                float4x4::Identity() :
                Skin.InverseBindMatrices[PaletteIndex]);
    }

    RadientSkinDesc SkinDesc{};
    SkinDesc.Name       = Skin.Name.c_str();
    SkinDesc.pSkeleton  = pSkeleton;
    SkinDesc.pJoints    = SkinJoints.data();
    SkinDesc.JointCount = static_cast<Uint32>(SkinJoints.size());

    Status = AssetManager.CreateSkin(SkinDesc, pSkin.GetAddressOfEmpty());
    if (RADIENT_FAILED(Status) || pSkin == nullptr)
        return RADIENT_FAILED(Status) ? Status : RADIENT_STATUS_FAILED;

    Context.NodeToSkeletonJoint = std::move(NodeToSkeletonJoint);
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS ExtractSkins(const GLTF::Model&               Model,
                            IRadientAssetManager*            pAssetManager,
                            RadientImport::ImportedDocument& Scene,
                            std::vector<SkinImportContext>&  Contexts)
{
    Scene.Skins.clear();
    Contexts.clear();
    if (Model.Skins.empty())
        return RADIENT_STATUS_OK;

    if (pAssetManager == nullptr)
    {
        LOG_ERROR_MESSAGE("A Radient asset manager is required to import GLTF skins");
        return RADIENT_STATUS_INVALID_ARGUMENT;
    }
    if (Model.Skins.size() > std::numeric_limits<Uint32>::max())
        return RADIENT_STATUS_INVALID_DATA;

    Scene.Skins.resize(Model.Skins.size());
    Contexts.resize(Model.Skins.size());
    for (Uint32 SkinIndex = 0; SkinIndex < static_cast<Uint32>(Model.Skins.size()); ++SkinIndex)
    {
        const RADIENT_STATUS Status = CreateImportedSkin(Model,
                                                         SkinIndex,
                                                         *pAssetManager,
                                                         Scene.Skins[SkinIndex],
                                                         Contexts[SkinIndex]);
        if (RADIENT_FAILED(Status))
            return Status;
    }

    return RADIENT_STATUS_OK;
}

RADIENT_STATUS ValidateAnimationSamplerTimes(const GLTF::AnimationSampler& Sampler,
                                             Uint32                        AnimationIndex,
                                             Uint32                        SamplerIndex)
{
    for (size_t KeyIndex = 0; KeyIndex < Sampler.Inputs.size(); ++KeyIndex)
    {
        const Float32 Time = Sampler.Inputs[KeyIndex];
        if (!RadientMath::IsFinite(Time))
        {
            LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SamplerIndex,
                                " contains a non-finite keyframe time");
            return RADIENT_STATUS_INVALID_DATA;
        }
        if (KeyIndex != 0 && Time <= Sampler.Inputs[KeyIndex - 1])
        {
            LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SamplerIndex,
                                " keyframe times are not strictly increasing");
            return RADIENT_STATUS_INVALID_DATA;
        }
    }

    if (!Sampler.Inputs.empty() &&
        !RadientMath::IsFiniteNonNegative(Sampler.Inputs.back() - Sampler.Inputs.front()))
    {
        LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SamplerIndex,
                            " has an invalid time range");
        return RADIENT_STATUS_INVALID_DATA;
    }

    return RADIENT_STATUS_OK;
}

RADIENT_STATUS GetRadientAnimationInterpolation(const GLTF::AnimationSampler&    Sampler,
                                                RADIENT_ANIMATION_INTERPOLATION& Interpolation)
{
    switch (Sampler.Interpolation)
    {
        case GLTF::AnimationSampler::INTERPOLATION_TYPE::STEP:
            Interpolation = RADIENT_ANIMATION_INTERPOLATION_STEP;
            return RADIENT_STATUS_OK;

        case GLTF::AnimationSampler::INTERPOLATION_TYPE::LINEAR:
            Interpolation = RADIENT_ANIMATION_INTERPOLATION_LINEAR;
            return RADIENT_STATUS_OK;

        case GLTF::AnimationSampler::INTERPOLATION_TYPE::CUBICSPLINE:
            Interpolation = RADIENT_ANIMATION_INTERPOLATION_CUBIC_SPLINE;
            return RADIENT_STATUS_OK;

        default:
            return RADIENT_STATUS_INVALID_DATA;
    }
}

RADIENT_STATUS GetAnimationSamplerLayout(const GLTF::AnimationSampler&    Sampler,
                                         Uint32                           AnimationIndex,
                                         Uint32                           SamplerIndex,
                                         const char*                      ValueName,
                                         Uint32                           ComponentCount,
                                         Uint32                           ArraySize,
                                         RADIENT_ANIMATION_INTERPOLATION& Interpolation,
                                         size_t&                          ValueCount)
{
    ValueCount = 0;
    if (Sampler.Inputs.empty() || Sampler.Inputs.size() > std::numeric_limits<Uint32>::max())
    {
        LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SamplerIndex,
                            " has an invalid keyframe count");
        return RADIENT_STATUS_INVALID_DATA;
    }

    if (RADIENT_FAILED(GetRadientAnimationInterpolation(Sampler, Interpolation)))
    {
        LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SamplerIndex,
                            " uses an unsupported interpolation mode");
        return RADIENT_STATUS_INVALID_DATA;
    }

    const size_t ValuesPerKey = Interpolation == RADIENT_ANIMATION_INTERPOLATION_CUBIC_SPLINE ? 3u : 1u;
    if (!IsAddressableArray(Sampler.Inputs.size(), ValuesPerKey))
    {
        LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SamplerIndex,
                            " has too many ", ValueName, " values");
        return RADIENT_STATUS_INVALID_DATA;
    }

    ValueCount = Sampler.Inputs.size() * ValuesPerKey;
    if (!IsAddressableArray(ValueCount, ArraySize))
    {
        LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SamplerIndex,
                            " has too many ", ValueName, " values");
        return RADIENT_STATUS_INVALID_DATA;
    }

    const size_t ExpectedOutputElementCount = ValueCount * ArraySize;
    if (Sampler.OutputComponentCount != ComponentCount ||
        Sampler.GetOutputElementCount() != ExpectedOutputElementCount)
    {
        LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SamplerIndex,
                            " has an invalid number of ", ValueName, " values");
        return RADIENT_STATUS_INVALID_DATA;
    }

    return RADIENT_STATUS_OK;
}

static constexpr Uint8 NodeTranslationPropertyMask = 1u << 0u;
static constexpr Uint8 NodeRotationPropertyMask    = 1u << 1u;
static constexpr Uint8 NodeScalePropertyMask       = 1u << 2u;
static constexpr Uint8 NodeVisibilityPropertyMask  = 1u << 3u;
static constexpr Uint8 NodeTransformPropertyMask =
    NodeTranslationPropertyMask | NodeRotationPropertyMask | NodeScalePropertyMask;

static constexpr Uint8 LightColorPropertyMask          = 1u << 0u;
static constexpr Uint8 LightIntensityPropertyMask      = 1u << 1u;
static constexpr Uint8 LightRangePropertyMask          = 1u << 2u;
static constexpr Uint8 LightInnerConeAnglePropertyMask = 1u << 3u;
static constexpr Uint8 LightOuterConeAnglePropertyMask = 1u << 4u;

enum class AnimationPointerValueConstraint : Uint8
{
    None,
    UnitInterval,
    NonNegative,
    Positive,
    IndexOfRefraction,
    InnerConeAngle,
    OuterConeAngle,
};

struct AnimationPointerPropertyDesc
{
    GLTF::AnimationChannel::OBJECT_TYPE ObjectType;
    const char*                         PropertyPath;
    RadientAnimationSchemaID            Schema;
    const Char*                         Property;
    RadientAnimationValueDesc           Value;
    Uint32                              ComponentCount;
    Uint8                               PropertyMask;
    const char*                         ValueName;
    AnimationPointerValueConstraint     ValueConstraint;
};

const AnimationPointerPropertyDesc* FindAnimationPointerProperty(
    const GLTF::AnimationChannel& Channel)
{
    static constexpr AnimationPointerPropertyDesc Properties[] = {
        {
            GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
            "/color",
            RadientLightAnimationSchemaID,
            RadientLightColorPropertyName,
            {RADIENT_ANIMATION_VALUE_TYPE_FLOAT3, 1},
            3,
            LightColorPropertyMask,
            "light color",
            AnimationPointerValueConstraint::UnitInterval,
        },
        {
            GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
            "/intensity",
            RadientLightAnimationSchemaID,
            RadientLightIntensityPropertyName,
            {RADIENT_ANIMATION_VALUE_TYPE_FLOAT, 1},
            1,
            LightIntensityPropertyMask,
            "light intensity",
            AnimationPointerValueConstraint::NonNegative,
        },
        {
            GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
            "/range",
            RadientLightAnimationSchemaID,
            RadientLightRangePropertyName,
            {RADIENT_ANIMATION_VALUE_TYPE_FLOAT, 1},
            1,
            LightRangePropertyMask,
            "light range",
            AnimationPointerValueConstraint::Positive,
        },
        {
            GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
            "/spot/innerConeAngle",
            RadientLightAnimationSchemaID,
            RadientLightInnerConeAnglePropertyName,
            {RADIENT_ANIMATION_VALUE_TYPE_FLOAT, 1},
            1,
            LightInnerConeAnglePropertyMask,
            "light inner-cone angle",
            AnimationPointerValueConstraint::InnerConeAngle,
        },
        {
            GLTF::AnimationChannel::OBJECT_TYPE::LIGHT,
            "/spot/outerConeAngle",
            RadientLightAnimationSchemaID,
            RadientLightOuterConeAnglePropertyName,
            {RADIENT_ANIMATION_VALUE_TYPE_FLOAT, 1},
            1,
            LightOuterConeAnglePropertyMask,
            "light outer-cone angle",
            AnimationPointerValueConstraint::OuterConeAngle,
        },
        {
            GLTF::AnimationChannel::OBJECT_TYPE::NODE,
            "/extensions/KHR_node_visibility/visible",
            RadientNodeAnimationSchemaID,
            RadientNodeVisibilityPropertyName,
            {RADIENT_ANIMATION_VALUE_TYPE_BOOL, 1},
            1,
            NodeVisibilityPropertyMask,
            "visibility",
            AnimationPointerValueConstraint::None,
        },
    };

    for (const AnimationPointerPropertyDesc& Property : Properties)
    {
        if (Property.ObjectType == Channel.ObjectType &&
            Channel.PropertyPath == Property.PropertyPath)
        {
            return &Property;
        }
    }

    return nullptr;
}

// Material animation addresses the same named parameters as ordinary writer edits.
// Resolving the destination definition here also omits properties unavailable in
// the material's shading model or enabled feature set.
bool FindMaterialAnimationPointerProperty(const std::string&            Path,
                                          IRadientMaterialAsset&        Material,
                                          AnimationPointerPropertyDesc& Result)
{
    struct PropertyDesc
    {
        const char*                     Path;
        const char*                     ParameterName;
        Uint32                          ComponentCount;
        AnimationPointerValueConstraint Constraint;
    };
    static const PropertyDesc Properties[] = {
        {"/pbrMetallicRoughness/baseColorFactor", RadientStandardMaterialBaseColorFactorName, 4, AnimationPointerValueConstraint::UnitInterval},
        {"/pbrMetallicRoughness/metallicFactor", RadientStandardMaterialMetallicFactorName, 1, AnimationPointerValueConstraint::UnitInterval},
        {"/pbrMetallicRoughness/roughnessFactor", RadientStandardMaterialRoughnessFactorName, 1, AnimationPointerValueConstraint::UnitInterval},
        {"/emissiveFactor", RadientStandardMaterialEmissiveFactorName, 3, AnimationPointerValueConstraint::UnitInterval},
        {"/normalTexture/scale", RadientStandardMaterialNormalScaleName, 1, AnimationPointerValueConstraint::None},
        {"/occlusionTexture/strength", RadientStandardMaterialOcclusionStrengthName, 1, AnimationPointerValueConstraint::UnitInterval},
        {"/alphaCutoff", nullptr, 1, AnimationPointerValueConstraint::NonNegative},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/diffuseFactor", RadientStandardMaterialDiffuseFactorName, 4, AnimationPointerValueConstraint::UnitInterval},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/specularFactor", RadientStandardMaterialSpecularFactorName, 3, AnimationPointerValueConstraint::UnitInterval},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/glossinessFactor", RadientStandardMaterialGlossinessFactorName, 1, AnimationPointerValueConstraint::UnitInterval},
        {"/extensions/KHR_materials_clearcoat/clearcoatFactor", RadientStandardMaterialClearCoatFactorName, 1, AnimationPointerValueConstraint::UnitInterval},
        {"/extensions/KHR_materials_clearcoat/clearcoatRoughnessFactor", RadientStandardMaterialClearCoatRoughnessFactorName, 1, AnimationPointerValueConstraint::UnitInterval},
        {"/extensions/KHR_materials_clearcoat/clearcoatNormalTexture/scale", RadientStandardMaterialClearCoatNormalScaleName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_sheen/sheenColorFactor", RadientStandardMaterialSheenColorFactorName, 3, AnimationPointerValueConstraint::UnitInterval},
        {"/extensions/KHR_materials_sheen/sheenRoughnessFactor", RadientStandardMaterialSheenRoughnessFactorName, 1, AnimationPointerValueConstraint::UnitInterval},
        {"/extensions/KHR_materials_specular/specularFactor", RadientStandardMaterialSpecularWeightName, 1, AnimationPointerValueConstraint::UnitInterval},
        {"/extensions/KHR_materials_specular/specularColorFactor", RadientStandardMaterialSpecularColorFactorName, 3, AnimationPointerValueConstraint::NonNegative},
        {"/extensions/KHR_materials_anisotropy/anisotropyStrength", RadientStandardMaterialAnisotropyStrengthName, 1, AnimationPointerValueConstraint::UnitInterval},
        {"/extensions/KHR_materials_anisotropy/anisotropyRotation", RadientStandardMaterialAnisotropyRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_iridescence/iridescenceFactor", RadientStandardMaterialIridescenceFactorName, 1, AnimationPointerValueConstraint::UnitInterval},
        {"/extensions/KHR_materials_iridescence/iridescenceIor", RadientStandardMaterialIridescenceIORName, 1, AnimationPointerValueConstraint::IndexOfRefraction},
        {"/extensions/KHR_materials_iridescence/iridescenceThicknessMinimum", RadientStandardMaterialIridescenceThicknessMinimumName, 1, AnimationPointerValueConstraint::NonNegative},
        {"/extensions/KHR_materials_iridescence/iridescenceThicknessMaximum", RadientStandardMaterialIridescenceThicknessMaximumName, 1, AnimationPointerValueConstraint::NonNegative},
        {"/extensions/KHR_materials_transmission/transmissionFactor", RadientStandardMaterialTransmissionFactorName, 1, AnimationPointerValueConstraint::UnitInterval},
        {"/extensions/KHR_materials_ior/ior", RadientStandardMaterialIORName, 1, AnimationPointerValueConstraint::IndexOfRefraction},
        {"/extensions/KHR_materials_volume/thicknessFactor", RadientStandardMaterialThicknessFactorName, 1, AnimationPointerValueConstraint::NonNegative},
        {"/extensions/KHR_materials_volume/attenuationColor", RadientStandardMaterialAttenuationColorName, 3, AnimationPointerValueConstraint::UnitInterval},
        {"/extensions/KHR_materials_volume/attenuationDistance", RadientStandardMaterialAttenuationDistanceName, 1, AnimationPointerValueConstraint::Positive},
        {"/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialBaseColorTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialBaseColorTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialBaseColorTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/pbrMetallicRoughness/metallicRoughnessTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialMetallicRoughnessTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/pbrMetallicRoughness/metallicRoughnessTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialMetallicRoughnessTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/pbrMetallicRoughness/metallicRoughnessTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialMetallicRoughnessTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/normalTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialNormalTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/normalTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialNormalTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/normalTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialNormalTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/occlusionTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialOcclusionTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/occlusionTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialOcclusionTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/occlusionTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialOcclusionTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/emissiveTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialEmissiveTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/emissiveTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialEmissiveTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/emissiveTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialEmissiveTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/diffuseTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialDiffuseTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/diffuseTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialDiffuseTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/diffuseTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialDiffuseTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/specularGlossinessTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialSpecularGlossinessTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/specularGlossinessTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialSpecularGlossinessTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_pbrSpecularGlossiness/specularGlossinessTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialSpecularGlossinessTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_clearcoat/clearcoatTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialClearCoatTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_clearcoat/clearcoatTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialClearCoatTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_clearcoat/clearcoatTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialClearCoatTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_clearcoat/clearcoatRoughnessTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialClearCoatRoughnessTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_clearcoat/clearcoatRoughnessTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialClearCoatRoughnessTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_clearcoat/clearcoatRoughnessTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialClearCoatRoughnessTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_clearcoat/clearcoatNormalTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialClearCoatNormalTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_clearcoat/clearcoatNormalTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialClearCoatNormalTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_clearcoat/clearcoatNormalTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialClearCoatNormalTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_sheen/sheenColorTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialSheenColorTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_sheen/sheenColorTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialSheenColorTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_sheen/sheenColorTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialSheenColorTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_sheen/sheenRoughnessTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialSheenRoughnessTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_sheen/sheenRoughnessTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialSheenRoughnessTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_sheen/sheenRoughnessTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialSheenRoughnessTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_specular/specularTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialSpecularTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_specular/specularTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialSpecularTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_specular/specularTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialSpecularTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_specular/specularColorTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialSpecularColorTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_specular/specularColorTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialSpecularColorTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_specular/specularColorTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialSpecularColorTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_anisotropy/anisotropyTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialAnisotropyTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_anisotropy/anisotropyTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialAnisotropyTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_anisotropy/anisotropyTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialAnisotropyTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_iridescence/iridescenceTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialIridescenceTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_iridescence/iridescenceTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialIridescenceTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_iridescence/iridescenceTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialIridescenceTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_iridescence/iridescenceThicknessTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialIridescenceThicknessTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_iridescence/iridescenceThicknessTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialIridescenceThicknessTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_iridescence/iridescenceThicknessTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialIridescenceThicknessTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_transmission/transmissionTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialTransmissionTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_transmission/transmissionTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialTransmissionTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_transmission/transmissionTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialTransmissionTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_volume/thicknessTexture/extensions/KHR_texture_transform/offset", RadientStandardMaterialThicknessTextureUVBiasName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_volume/thicknessTexture/extensions/KHR_texture_transform/scale", RadientStandardMaterialThicknessTextureUVScaleName, 2, AnimationPointerValueConstraint::None},
        {"/extensions/KHR_materials_volume/thicknessTexture/extensions/KHR_texture_transform/rotation", RadientStandardMaterialThicknessTextureUVRotationName, 1, AnimationPointerValueConstraint::None},
    };

    for (const PropertyDesc& Property : Properties)
    {
        if (Path != Property.Path)
            continue;

        if (Property.ParameterName != nullptr)
        {
            RadientMaterialParameterHandle Handle;
            if (Material.GetDefinition()->FindParameter(Property.ParameterName, &Handle) != RADIENT_STATUS_OK)
                return false;
        }
        else
        {
            RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurface{&Material, IID_RadientSurfaceMaterialAsset};
            if (pSurface == nullptr)
                return false;
        }

        static constexpr RADIENT_ANIMATION_VALUE_TYPE Types[] = {
            RADIENT_ANIMATION_VALUE_TYPE_UNKNOWN,
            RADIENT_ANIMATION_VALUE_TYPE_FLOAT,
            RADIENT_ANIMATION_VALUE_TYPE_FLOAT2,
            RADIENT_ANIMATION_VALUE_TYPE_FLOAT3,
            RADIENT_ANIMATION_VALUE_TYPE_FLOAT4,
        };
        Result = {
            GLTF::AnimationChannel::OBJECT_TYPE::MATERIAL,
            Property.Path,
            Property.ParameterName != nullptr ? RadientMaterialAnimationSchemaID : RadientSurfaceMaterialAnimationSchemaID,
            Property.ParameterName != nullptr ? Property.ParameterName : RadientSurfaceMaterialAlphaCutoffPropertyName,
            {Types[Property.ComponentCount], 1},
            Property.ComponentCount,
            0,
            Property.Path,
            Property.Constraint,
        };
        return true;
    }
    return false;
}

// Extension properties with defaults still require their enclosing object.
// Walk extension-owned JSON directly; core texture-info objects use typed fields.
bool IsMaterialAnimationPointerDefined(const tinygltf::Material& Material,
                                       const std::string&        Path)
{
    const std::string ExtensionPrefix = "/extensions/";
    if (Path.compare(0, ExtensionPrefix.size(), ExtensionPrefix) == 0)
    {
        const size_t NameEnd   = Path.find('/', ExtensionPrefix.size());
        const auto   Extension = Material.extensions.find(Path.substr(ExtensionPrefix.size(), NameEnd - ExtensionPrefix.size()));
        if (Extension == Material.extensions.end())
            return false;
        const tinygltf::Value* pParent        = &Extension->second;
        size_t                 ComponentStart = NameEnd + 1;
        for (size_t ComponentEnd = Path.find('/', ComponentStart); ComponentEnd != std::string::npos;
             ComponentEnd        = Path.find('/', ComponentStart))
        {
            const std::string Component = Path.substr(ComponentStart, ComponentEnd - ComponentStart);
            if (!pParent->IsObject() || !pParent->Has(Component))
                return false;
            pParent        = &pParent->Get(Component);
            ComponentStart = ComponentEnd + 1;
        }
        return pParent->IsObject();
    }

    if (Path == "/normalTexture/scale")
        return Material.normalTexture.index >= 0;
    if (Path == "/occlusionTexture/strength")
        return Material.occlusionTexture.index >= 0;

    const std::string             TextureTransformPath = Path.substr(0, Path.find_last_of('/'));
    const tinygltf::ExtensionMap* pTextureExtensions   = nullptr;
    if (TextureTransformPath == "/pbrMetallicRoughness/baseColorTexture/extensions/KHR_texture_transform")
    {
        if (Material.pbrMetallicRoughness.baseColorTexture.index < 0)
            return false;
        pTextureExtensions = &Material.pbrMetallicRoughness.baseColorTexture.extensions;
    }
    if (TextureTransformPath == "/pbrMetallicRoughness/metallicRoughnessTexture/extensions/KHR_texture_transform")
    {
        if (Material.pbrMetallicRoughness.metallicRoughnessTexture.index < 0)
            return false;
        pTextureExtensions = &Material.pbrMetallicRoughness.metallicRoughnessTexture.extensions;
    }
    if (TextureTransformPath == "/normalTexture/extensions/KHR_texture_transform")
    {
        if (Material.normalTexture.index < 0)
            return false;
        pTextureExtensions = &Material.normalTexture.extensions;
    }
    if (TextureTransformPath == "/occlusionTexture/extensions/KHR_texture_transform")
    {
        if (Material.occlusionTexture.index < 0)
            return false;
        pTextureExtensions = &Material.occlusionTexture.extensions;
    }
    if (TextureTransformPath == "/emissiveTexture/extensions/KHR_texture_transform")
    {
        if (Material.emissiveTexture.index < 0)
            return false;
        pTextureExtensions = &Material.emissiveTexture.extensions;
    }
    if (pTextureExtensions != nullptr)
    {
        const auto Transform = pTextureExtensions->find("KHR_texture_transform");
        return Transform != pTextureExtensions->end() && Transform->second.IsObject();
    }
    return true;
}

bool IsValidGLTFFloatAnimationComponentType(VALUE_TYPE Type, bool IsNormalized) noexcept
{
    switch (Type)
    {
        case VT_INT8:
        case VT_UINT8:
        case VT_INT16:
        case VT_UINT16:
            return true;

        case VT_UINT32:
        case VT_FLOAT32:
            return !IsNormalized;

        default:
            return false;
    }
}

bool IsValidAnimationPointerKeyValue(AnimationPointerValueConstraint Constraint,
                                     Float32                         Value) noexcept
{
    switch (Constraint)
    {
        case AnimationPointerValueConstraint::None:
            return true;

        case AnimationPointerValueConstraint::UnitInterval:
            return RadientMath::IsFiniteNonNegative(Value) && Value <= 1.f;

        case AnimationPointerValueConstraint::NonNegative:
            return RadientMath::IsFiniteNonNegative(Value);

        case AnimationPointerValueConstraint::Positive:
            return RadientMath::IsFinitePositive(Value);

        case AnimationPointerValueConstraint::IndexOfRefraction:
            return RadientMath::IsFinite(Value) && Value >= 1.f;

        case AnimationPointerValueConstraint::InnerConeAngle:
            return RadientMath::IsFiniteNonNegative(Value) && Value < PI_F * 0.5f;

        case AnimationPointerValueConstraint::OuterConeAngle:
            return RadientMath::IsFinitePositive(Value) && Value <= PI_F * 0.5f;

        default:
            UNEXPECTED("Unexpected animation-pointer value constraint");
            return false;
    }
}

bool ValidateAnimationPointerKeyValues(const std::vector<Uint8>&        Values,
                                       RADIENT_ANIMATION_INTERPOLATION  Interpolation,
                                       const RadientAnimationValueDesc& Value,
                                       Uint32                           ComponentCount,
                                       AnimationPointerValueConstraint  Constraint,
                                       Uint32                           AnimationIndex,
                                       Uint32                           SamplerIndex,
                                       const char*                      ValueName)
{
    if (Constraint == AnimationPointerValueConstraint::None)
        return true;

    const size_t ValuesPerKey =
        Interpolation == RADIENT_ANIMATION_INTERPOLATION_CUBIC_SPLINE ? 3u : 1u;
    VERIFY_EXPR(Value.ArraySize != 0);
    const size_t ArraySize = Value.ArraySize;
    VERIFY_EXPR(ArraySize <= std::numeric_limits<size_t>::max() / ValuesPerKey);
    const size_t ElementsPerKey = ValuesPerKey * ArraySize;
    const size_t ElementSize    = static_cast<size_t>(ComponentCount) * sizeof(Float32);
    VERIFY_EXPR(ElementSize != 0 && Values.size() % ElementSize == 0);
    const size_t ElementCount = Values.size() / ElementSize;

    for (size_t ElementIndex = 0; ElementIndex < ElementCount; ++ElementIndex)
    {
        if (ValuesPerKey == 3u)
        {
            const size_t ElementWithinKey = ElementIndex % ElementsPerKey;
            if (ElementWithinKey < ArraySize ||
                ElementWithinKey >= 2u * ArraySize)
            {
                continue;
            }
        }

        for (Uint32 ComponentIndex = 0; ComponentIndex < ComponentCount; ++ComponentIndex)
        {
            const size_t FlatComponentIndex = ElementIndex * ComponentCount + ComponentIndex;
            Float32      Component;
            std::memcpy(&Component,
                        Values.data() + FlatComponentIndex * sizeof(Component),
                        sizeof(Component));
            if (!IsValidAnimationPointerKeyValue(Constraint, Component))
            {
                LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SamplerIndex,
                                    " contains an invalid ", ValueName,
                                    " key value at component index ", FlatComponentIndex);
                return false;
            }
        }
    }

    return true;
}

struct AnimationClipSamplerStorage
{
    Uint32                          SourceSamplerIndex = InvalidRadientAnimationSamplerIndex;
    RadientAnimationValueDesc       Value;
    RADIENT_ANIMATION_INTERPOLATION Interpolation = RADIENT_ANIMATION_INTERPOLATION_LINEAR;
    std::vector<Float32>            Times;
    std::vector<Uint8>              ConvertedValues;
};

struct SourceAnimationSamplerMapping
{
    Uint32                          ClipSamplerIndex = InvalidRadientAnimationSamplerIndex;
    RadientAnimationValueDesc       Value;
    bool                            UsesFloatConversion = false;
    Float32                         OutputScale         = 1.f;
    AnimationPointerValueConstraint Constraint          = AnimationPointerValueConstraint::None;
};

using SourceAnimationSamplerMappings = std::vector<std::vector<SourceAnimationSamplerMapping>>;

RADIENT_STATUS GetOrCreateAnimationClipSampler(const GLTF::Animation&                    Animation,
                                               Uint32                                    AnimationIndex,
                                               Uint32                                    SourceSamplerIndex,
                                               const char*                               ValueName,
                                               const RadientAnimationValueDesc&          Value,
                                               Uint32                                    ComponentCount,
                                               bool                                      AllowFloatConversion,
                                               AnimationPointerValueConstraint           ValueConstraint,
                                               Float32                                   OutputScale,
                                               SourceAnimationSamplerMappings&           SourceMappings,
                                               std::vector<AnimationClipSamplerStorage>& Samplers,
                                               Uint32&                                   ClipSamplerIndex)
{
    VERIFY_EXPR(SourceSamplerIndex < Animation.Samplers.size());
    VERIFY_EXPR(SourceSamplerIndex < SourceMappings.size());

    const GLTF::AnimationSampler&               Sampler  = Animation.Samplers[SourceSamplerIndex];
    std::vector<SourceAnimationSamplerMapping>& Mappings = SourceMappings[SourceSamplerIndex];
    for (const SourceAnimationSamplerMapping& Mapping : Mappings)
    {
        if (Mapping.Value.Type == Value.Type &&
            Mapping.Value.ArraySize == Value.ArraySize &&
            (AllowFloatConversion || !Mapping.UsesFloatConversion) &&
            Mapping.OutputScale == OutputScale &&
            (OutputScale == 1.f || Mapping.Constraint == ValueConstraint))
        {
            VERIFY_EXPR(Mapping.ClipSamplerIndex < Samplers.size());
            const AnimationClipSamplerStorage& Storage = Samplers[Mapping.ClipSamplerIndex];
            const std::vector<Uint8>&          Values  = Storage.ConvertedValues.empty() ?
                Sampler.OutputData :
                Storage.ConvertedValues;
            if (OutputScale == 1.f &&
                !ValidateAnimationPointerKeyValues(
                    Values, Storage.Interpolation, Value, ComponentCount, ValueConstraint,
                    AnimationIndex, SourceSamplerIndex, ValueName))
            {
                return RADIENT_STATUS_INVALID_DATA;
            }

            ClipSamplerIndex = Mapping.ClipSamplerIndex;
            return RADIENT_STATUS_OK;
        }
    }

    if (Samplers.size() >= std::numeric_limits<Uint32>::max())
        return RADIENT_STATUS_INVALID_DATA;

    RADIENT_ANIMATION_INTERPOLATION Interpolation;
    size_t                          ValueCount   = 0;
    const RADIENT_STATUS            LayoutStatus = GetAnimationSamplerLayout(
        Sampler,
        AnimationIndex,
        SourceSamplerIndex,
        ValueName,
        ComponentCount,
        Value.ArraySize,
        Interpolation,
        ValueCount);
    if (RADIENT_FAILED(LayoutStatus))
        return LayoutStatus;
    VERIFY_EXPR(ValueCount != 0);

    std::vector<Uint8> ConvertedValues;
    bool               UsesFloatConversion = false;
    if (Value.Type == RADIENT_ANIMATION_VALUE_TYPE_BOOL)
    {
        if (Sampler.OutputValueType != VT_UINT8)
        {
            LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SourceSamplerIndex,
                                " has an incompatible ", ValueName, " output component type");
            return RADIENT_STATUS_INVALID_DATA;
        }
        if (Interpolation != RADIENT_ANIMATION_INTERPOLATION_STEP)
        {
            LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SourceSamplerIndex,
                                " must use STEP interpolation for ", ValueName);
            return RADIENT_STATUS_INVALID_DATA;
        }

        ConvertedValues.resize(Sampler.OutputData.size());
        std::transform(Sampler.OutputData.begin(), Sampler.OutputData.end(),
                       ConvertedValues.begin(),
                       [](Uint8 SourceValue) { return SourceValue != 0 ? Uint8{1} : Uint8{0}; });
    }
    else
    {
        if (AllowFloatConversion &&
            !IsValidGLTFFloatAnimationComponentType(
                Sampler.OutputValueType, Sampler.OutputIsNormalized))
        {
            LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SourceSamplerIndex,
                                " has an incompatible ", ValueName, " output component type");
            return RADIENT_STATUS_INVALID_DATA;
        }

        const bool UseSourceValues =
            Sampler.OutputValueType == VT_FLOAT32 && !Sampler.OutputIsNormalized;
        if (!UseSourceValues)
        {
            if (!AllowFloatConversion || Sampler.OutputValueType == VT_FLOAT32)
            {
                LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SourceSamplerIndex,
                                    " has an incompatible ", ValueName, " output component type");
                return RADIENT_STATUS_INVALID_DATA;
            }

            Uint64 ConvertedComponentCount = 0;
            Uint64 ConvertedValueDataSize  = 0;
            if (!CheckedMultiply(static_cast<Uint64>(Sampler.GetOutputElementCount()),
                                 ComponentCount, ConvertedComponentCount) ||
                !CheckedMultiply(ConvertedComponentCount, sizeof(Float32), ConvertedValueDataSize) ||
                !RadientValidation::IsAddressableSize(ConvertedValueDataSize))
            {
                LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SourceSamplerIndex,
                                    " has too many ", ValueName, " values to convert");
                return RADIENT_STATUS_INVALID_DATA;
            }

            ConvertedValues.resize(static_cast<size_t>(ConvertedValueDataSize));
            if (!Sampler.ConvertOutputData(
                    VT_FLOAT32, ConvertedValues.data(), ConvertedValues.size()))
            {
                LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SourceSamplerIndex,
                                    " has an incompatible ", ValueName, " output component type");
                return RADIENT_STATUS_INVALID_DATA;
            }
            UsesFloatConversion = true;
        }

        const std::vector<Uint8>& FloatValues         = UseSourceValues ? Sampler.OutputData : ConvertedValues;
        const size_t              ComponentValueCount = FloatValues.size() / sizeof(Float32);
        for (size_t ComponentIndex = 0; ComponentIndex < ComponentValueCount; ++ComponentIndex)
        {
            Float32 Component;
            std::memcpy(&Component,
                        FloatValues.data() + ComponentIndex * sizeof(Component),
                        sizeof(Component));
            if (!RadientMath::IsFinite(Component))
            {
                LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " sampler ", SourceSamplerIndex,
                                    " contains a non-finite ", ValueName, " component at index ",
                                    ComponentIndex);
                return RADIENT_STATUS_INVALID_DATA;
            }
        }

        if (!ValidateAnimationPointerKeyValues(
                FloatValues, Interpolation, Value, ComponentCount, ValueConstraint,
                AnimationIndex, SourceSamplerIndex, ValueName))
        {
            return RADIENT_STATUS_INVALID_DATA;
        }
    }

    if (OutputScale != 1.f)
    {
        // Emission stores factor * strength. A fixed strength scales both values
        // and cubic tangents without changing the interpolated curve.
        if (ConvertedValues.empty())
            ConvertedValues = Sampler.OutputData;
        for (size_t Offset = 0; Offset < ConvertedValues.size(); Offset += sizeof(Float32))
        {
            Float32 Component;
            std::memcpy(&Component, ConvertedValues.data() + Offset, sizeof(Component));
            Component *= OutputScale;
            if (!RadientMath::IsFinite(Component))
            {
                LOG_WARNING_MESSAGE("Skipping non-finite scaled emission in GLTF animation ", AnimationIndex);
                return RADIENT_STATUS_INVALID_DATA;
            }
            std::memcpy(ConvertedValues.data() + Offset, &Component, sizeof(Component));
        }
    }

    const RADIENT_STATUS TimeStatus = ValidateAnimationSamplerTimes(
        Sampler, AnimationIndex, SourceSamplerIndex);
    if (RADIENT_FAILED(TimeStatus))
        return TimeStatus;

    ClipSamplerIndex                     = static_cast<Uint32>(Samplers.size());
    AnimationClipSamplerStorage& Storage = Samplers.emplace_back();
    Storage.SourceSamplerIndex           = SourceSamplerIndex;
    Storage.Value                        = Value;
    Storage.Interpolation                = Interpolation;
    Storage.Times                        = Sampler.Inputs;
    Storage.ConvertedValues              = std::move(ConvertedValues);

    Mappings.push_back({ClipSamplerIndex, Value, UsesFloatConversion, OutputScale, ValueConstraint});
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS CreateImportedAnimationClip(
    const GLTF::Model&                                        Model,
    const GLTF::Animation&                                    Animation,
    Uint32                                                    AnimationIndex,
    const std::vector<SkinImportContext>&                     SkinContexts,
    const RadientImport::MaterialAssetList&                   Materials,
    const GLTF::Document*                                     pDocument,
    IRadientAssetManager&                                     AssetManager,
    RefCntAutoPtr<IRadientAnimationClipAsset>&                pResult,
    std::vector<RadientImport::ImportedAnimationSkinMapping>& SkinMappings)
{
    pResult.Release();
    SkinMappings.clear();

    std::vector<Uint32>                      NodeToTarget(Model.Nodes.size(), InvalidRadientAnimationTargetIndex);
    std::vector<Uint32>                      NodeToMorphTarget(Model.Nodes.size(), InvalidRadientAnimationTargetIndex);
    std::vector<Uint32>                      LightToTarget(Model.Lights.size(), InvalidRadientAnimationTargetIndex);
    std::vector<Uint32>                      MaterialToTarget(Model.Materials.size(), InvalidRadientAnimationTargetIndex);
    std::vector<Uint32>                      SurfaceMaterialToTarget(Model.Materials.size(), InvalidRadientAnimationTargetIndex);
    std::vector<RadientAnimationTargetDesc>  Targets;
    std::vector<Uint8>                       TargetPropertyMasks;
    std::vector<AnimationClipSamplerStorage> SamplerStorage;
    std::vector<RadientAnimationChannelDesc> Channels;
    SourceAnimationSamplerMappings           SourceSamplerMappings(Animation.Samplers.size());

    // Clip target indices distinguish the parameter and surface schemas. Compare
    // property names by content rather than by their string addresses.
    std::set<std::pair<Uint32, std::string_view>> MaterialProperties;
    Targets.reserve(Animation.Channels.size());
    TargetPropertyMasks.reserve(Animation.Channels.size());
    SamplerStorage.reserve(Animation.Samplers.size());
    Channels.reserve(Animation.Channels.size());

    for (const GLTF::AnimationChannel& Channel : Animation.Channels)
    {
        if (Channel.SamplerIndex >= Animation.Samplers.size())
        {
            LOG_WARNING_MESSAGE("Skipping GLTF animation ", AnimationIndex,
                                " channel that references invalid sampler ", Channel.SamplerIndex);
            continue;
        }

        if (Channel.PathType == GLTF::AnimationChannel::PATH_TYPE::UNKNOWN)
        {
            LOG_WARNING_MESSAGE("Skipping unsupported channel path in GLTF animation ", AnimationIndex);
            continue;
        }

        AnimationPointerPropertyDesc        MaterialProperty{};
        const AnimationPointerPropertyDesc* pPointerProperty = nullptr;
        Uint32                              MaterialIndex    = ~0u;
        Float32                             OutputScale      = 1.f;
        if (Channel.PathType == GLTF::AnimationChannel::PATH_TYPE::POINTER)
        {
            if (Channel.ObjectType == GLTF::AnimationChannel::OBJECT_TYPE::MATERIAL)
            {
                for (size_t Index = 0; Index < Model.Materials.size(); ++Index)
                {
                    if (&Model.Materials[Index] == Channel.pObject && Index < Materials.size())
                    {
                        MaterialIndex = static_cast<Uint32>(Index);
                        break;
                    }
                }
                if (MaterialIndex == ~0u || Materials[MaterialIndex] == nullptr ||
                    !FindMaterialAnimationPointerProperty(Channel.PropertyPath, *Materials[MaterialIndex], MaterialProperty))
                {
                    LOG_WARNING_MESSAGE("Skipping unsupported material animation-pointer target '",
                                        Channel.PropertyPath, "' in GLTF animation ", AnimationIndex);
                    continue;
                }
                if (pDocument != nullptr)
                {
                    if (MaterialIndex >= pDocument->GetModel().materials.size())
                    {
                        LOG_WARNING_MESSAGE("Skipping GLTF animation ", AnimationIndex, " channel with an invalid source material");
                        continue;
                    }
                    const tinygltf::Material& SourceMaterial = pDocument->GetModel().materials[MaterialIndex];
                    if (!IsMaterialAnimationPointerDefined(SourceMaterial, Channel.PropertyPath))
                    {
                        LOG_WARNING_MESSAGE("Skipping undefined material animation-pointer target '",
                                            Channel.PropertyPath, "' in GLTF animation ", AnimationIndex);
                        continue;
                    }
                    if (Channel.PropertyPath == "/extensions/KHR_materials_ior/ior")
                    {
                        const auto IOR = SourceMaterial.extensions.find("KHR_materials_ior");
                        if (IOR != SourceMaterial.extensions.end() && IOR->second.IsObject() &&
                            IOR->second.Has("ior") && IOR->second.Get("ior").IsNumber() &&
                            IOR->second.Get("ior").GetNumberAsDouble() == 0.0)
                        {
                            // Authored zero permanently selects compatibility mode;
                            // KHR_materials_ior requires object-model updates to be ignored.
                            LOG_WARNING_MESSAGE("Skipping IOR animation for a GLTF material authored with ior: 0 in animation ", AnimationIndex);
                            continue;
                        }
                    }
                    if (Channel.PropertyPath == "/emissiveFactor")
                    {
                        const auto Strength = SourceMaterial.extensions.find("KHR_materials_emissive_strength");
                        if (Strength != SourceMaterial.extensions.end() && Strength->second.IsObject() &&
                            Strength->second.Has("emissiveStrength") && Strength->second.Get("emissiveStrength").IsNumber())
                            OutputScale = static_cast<Float32>(Strength->second.Get("emissiveStrength").GetNumberAsDouble());
                    }
                }
                pPointerProperty = &MaterialProperty;
            }
            else
            {
                pPointerProperty = FindAnimationPointerProperty(Channel);
            }
            if (pPointerProperty == nullptr)
            {
                LOG_WARNING_MESSAGE("Skipping unsupported animation-pointer target '",
                                    Channel.PropertyPath, "' in GLTF animation ", AnimationIndex);
                continue;
            }
        }

        RadientAnimationSchemaID  Schema;
        const Char*               Property;
        RadientAnimationValueDesc Value;
        Uint32                    ComponentCount;
        Uint8                     PropertyMask;
        const char*               ValueName;
        Uint32                    ObjectIndex;
        const char*               ObjectName;
        std::vector<Uint32>*      pObjectToTarget;
        const GLTF::Node*         pNode = nullptr;
        if (pPointerProperty != nullptr)
        {
            Schema         = pPointerProperty->Schema;
            Property       = pPointerProperty->Property;
            Value          = pPointerProperty->Value;
            ComponentCount = pPointerProperty->ComponentCount;
            PropertyMask   = pPointerProperty->PropertyMask;
            ValueName      = pPointerProperty->ValueName;

            switch (pPointerProperty->ObjectType)
            {
                case GLTF::AnimationChannel::OBJECT_TYPE::NODE:
                    pNode = Channel.GetNode();
                    if (!GetNodeIndex(Model, pNode, ObjectIndex))
                    {
                        LOG_WARNING_MESSAGE("Skipping GLTF animation ", AnimationIndex,
                                            " channel that references an invalid target node");
                        continue;
                    }
                    ObjectName      = Model.Nodes[ObjectIndex].Name.c_str();
                    pObjectToTarget = &NodeToTarget;
                    break;

                case GLTF::AnimationChannel::OBJECT_TYPE::LIGHT:
                {
                    const GLTF::Light* const pLight =
                        static_cast<const GLTF::Light*>(Channel.pObject);
                    if (!GetLightIndex(Model, pLight, ObjectIndex))
                    {
                        LOG_WARNING_MESSAGE("Skipping GLTF animation ", AnimationIndex,
                                            " channel that references an invalid target light");
                        continue;
                    }
                    if ((std::strcmp(Property, RadientLightRangePropertyName) == 0 &&
                         ((pLight->Type != GLTF::Light::TYPE::POINT &&
                           pLight->Type != GLTF::Light::TYPE::SPOT) ||
                          !RadientMath::IsFinitePositive(pLight->Range))) ||
                        ((std::strcmp(Property, RadientLightInnerConeAnglePropertyName) == 0 ||
                          std::strcmp(Property, RadientLightOuterConeAnglePropertyName) == 0) &&
                         pLight->Type != GLTF::Light::TYPE::SPOT))
                    {
                        LOG_WARNING_MESSAGE("Skipping GLTF animation ", AnimationIndex, ' ',
                                            ValueName, " channel because the property is not defined for the target light");
                        continue;
                    }
                    ObjectName      = Model.Lights[ObjectIndex].Name.c_str();
                    pObjectToTarget = &LightToTarget;
                    break;
                }

                case GLTF::AnimationChannel::OBJECT_TYPE::MATERIAL:
                    ObjectIndex     = MaterialIndex;
                    ObjectName      = pDocument != nullptr ? pDocument->GetModel().materials[ObjectIndex].name.c_str() : "";
                    pObjectToTarget = Schema == RadientMaterialAnimationSchemaID ? &MaterialToTarget : &SurfaceMaterialToTarget;
                    break;

                default:
                    UNEXPECTED("Unsupported animation-pointer object type");
                    continue;
            }
        }
        else
        {
            pNode = Channel.GetNode();
            if (!GetNodeIndex(Model, pNode, ObjectIndex))
            {
                LOG_WARNING_MESSAGE("Skipping GLTF animation ", AnimationIndex,
                                    " channel that references an invalid target node");
                continue;
            }
            ObjectName = Model.Nodes[ObjectIndex].Name.c_str();

            switch (Channel.PathType)
            {
                case GLTF::AnimationChannel::PATH_TYPE::TRANSLATION:
                    Schema          = RadientNodeAnimationSchemaID;
                    Property        = RadientNodeTranslationPropertyName;
                    Value.Type      = RADIENT_ANIMATION_VALUE_TYPE_FLOAT3;
                    Value.ArraySize = 1;
                    ComponentCount  = 3;
                    PropertyMask    = NodeTranslationPropertyMask;
                    ValueName       = "translation";
                    pObjectToTarget = &NodeToTarget;
                    break;

                case GLTF::AnimationChannel::PATH_TYPE::ROTATION:
                    Schema          = RadientNodeAnimationSchemaID;
                    Property        = RadientNodeRotationPropertyName;
                    Value.Type      = RADIENT_ANIMATION_VALUE_TYPE_FLOAT4;
                    Value.ArraySize = 1;
                    ComponentCount  = 4;
                    PropertyMask    = NodeRotationPropertyMask;
                    ValueName       = "rotation";
                    pObjectToTarget = &NodeToTarget;
                    break;

                case GLTF::AnimationChannel::PATH_TYPE::SCALE:
                    Schema          = RadientNodeAnimationSchemaID;
                    Property        = RadientNodeScalePropertyName;
                    Value.Type      = RADIENT_ANIMATION_VALUE_TYPE_FLOAT3;
                    Value.ArraySize = 1;
                    ComponentCount  = 3;
                    PropertyMask    = NodeScalePropertyMask;
                    ValueName       = "scale";
                    pObjectToTarget = &NodeToTarget;
                    break;

                case GLTF::AnimationChannel::PATH_TYPE::WEIGHTS:
                {
                    if (pNode->pMesh == nullptr)
                    {
                        LOG_WARNING_MESSAGE("Skipping GLTF animation ", AnimationIndex,
                                            " morph-weight channel for a node without a mesh");
                        continue;
                    }

                    const size_t MorphTargetCount = pNode->pMesh->GetMorphTargetCount();
                    if (MorphTargetCount == 0 || MorphTargetCount > std::numeric_limits<Uint32>::max())
                    {
                        LOG_WARNING_MESSAGE("Skipping GLTF animation ", AnimationIndex,
                                            " morph-weight channel for a node without addressable morph targets");
                        continue;
                    }

                    Schema          = RadientMorphWeightsAnimationSchemaID;
                    Property        = RadientMorphWeightsPropertyName;
                    Value.Type      = RADIENT_ANIMATION_VALUE_TYPE_FLOAT;
                    Value.ArraySize = static_cast<Uint32>(MorphTargetCount);
                    ComponentCount  = 1;
                    PropertyMask    = 1u;
                    ValueName       = "morph-weight";
                    pObjectToTarget = &NodeToMorphTarget;
                    break;
                }

                default:
                    LOG_WARNING_MESSAGE("Skipping unsupported channel path in GLTF animation ", AnimationIndex);
                    continue;
            }
        }

        Uint32 ClipTargetIndex = (*pObjectToTarget)[ObjectIndex];
        if (ClipTargetIndex != InvalidRadientAnimationTargetIndex &&
            ((TargetPropertyMasks[ClipTargetIndex] & PropertyMask) != 0 ||
             MaterialProperties.count({ClipTargetIndex, Property}) != 0))
        {
            LOG_WARNING_MESSAGE("Skipping duplicate ", ValueName, " channel in GLTF animation ",
                                AnimationIndex);
            continue;
        }

        if ((ClipTargetIndex == InvalidRadientAnimationTargetIndex &&
             Targets.size() >= std::numeric_limits<Uint32>::max()) ||
            Channels.size() >= std::numeric_limits<Uint32>::max())
        {
            LOG_WARNING_MESSAGE("Skipping GLTF animation ", AnimationIndex,
                                " because its target or channel table is too large");
            return RADIENT_STATUS_NO_CHANGE;
        }

        Uint32               ClipSamplerIndex = InvalidRadientAnimationSamplerIndex;
        const RADIENT_STATUS SamplerStatus    = GetOrCreateAnimationClipSampler(
            Animation,
            AnimationIndex,
            Channel.SamplerIndex,
            ValueName,
            Value,
            ComponentCount,
            pPointerProperty != nullptr,
            pPointerProperty != nullptr ?
                pPointerProperty->ValueConstraint :
                AnimationPointerValueConstraint::None,
            OutputScale,
            SourceSamplerMappings,
            SamplerStorage,
            ClipSamplerIndex);
        if (RADIENT_FAILED(SamplerStatus))
            continue;

        if (ClipTargetIndex == InvalidRadientAnimationTargetIndex)
        {
            ClipTargetIndex                    = static_cast<Uint32>(Targets.size());
            (*pObjectToTarget)[ObjectIndex]    = ClipTargetIndex;
            RadientAnimationTargetDesc& Target = Targets.emplace_back();
            Target.Schema                      = Schema;
            Target.Object                      = static_cast<RadientAnimationObjectID>(ObjectIndex);
            Target.Name                        = ObjectName;
            TargetPropertyMasks.push_back(0);
        }

        TargetPropertyMasks[ClipTargetIndex] = static_cast<Uint8>(
            TargetPropertyMasks[ClipTargetIndex] | PropertyMask);

        if (Schema == RadientMaterialAnimationSchemaID || Schema == RadientSurfaceMaterialAnimationSchemaID)
            MaterialProperties.emplace(ClipTargetIndex, Property);

        RadientAnimationChannelDesc& ChannelDesc = Channels.emplace_back();
        ChannelDesc.TargetIndex                  = ClipTargetIndex;
        ChannelDesc.Property                     = Property;
        ChannelDesc.FirstArrayElement            = 0;
        ChannelDesc.SamplerIndex                 = ClipSamplerIndex;
    }

    if (Channels.empty())
    {
        if (!Animation.Channels.empty())
        {
            LOG_WARNING_MESSAGE("GLTF animation '", Animation.Name,
                                "' does not contain usable channels and was not imported");
        }
        return RADIENT_STATUS_NO_CHANGE;
    }

    Float32 AnimationStart = +(std::numeric_limits<Float32>::max)();
    Float32 AnimationEnd   = -(std::numeric_limits<Float32>::max)();
    for (AnimationClipSamplerStorage& Storage : SamplerStorage)
    {
        VERIFY_EXPR(!Storage.Times.empty());
        AnimationStart = std::min(AnimationStart, Storage.Times.front());
        AnimationEnd   = std::max(AnimationEnd, Storage.Times.back());
    }

    const Float32 Duration = AnimationEnd - AnimationStart;
    if (!RadientMath::IsFiniteNonNegative(Duration))
    {
        LOG_WARNING_MESSAGE("GLTF animation ", AnimationIndex, " has an invalid time range");
        return RADIENT_STATUS_NO_CHANGE;
    }

    for (AnimationClipSamplerStorage& Storage : SamplerStorage)
    {
        std::transform(Storage.Times.begin(), Storage.Times.end(), Storage.Times.begin(),
                       [AnimationStart](Float32 Time) { return Time - AnimationStart; });
    }

    std::vector<RadientAnimationSamplerDesc> Samplers(SamplerStorage.size());
    for (Uint32 SamplerIndex = 0; SamplerIndex < static_cast<Uint32>(SamplerStorage.size()); ++SamplerIndex)
    {
        const AnimationClipSamplerStorage& Storage = SamplerStorage[SamplerIndex];
        const GLTF::AnimationSampler&      Source  = Animation.Samplers[Storage.SourceSamplerIndex];
        const std::vector<Uint8>&          Values  = Storage.ConvertedValues.empty() ?
            Source.OutputData :
            Storage.ConvertedValues;

        RadientAnimationSamplerDesc& Desc = Samplers[SamplerIndex];
        Desc.Value                        = Storage.Value;
        Desc.Interpolation                = Storage.Interpolation;
        Desc.pTimes                       = Storage.Times.data();
        Desc.pValues                      = Values.data();
        Desc.ValueDataSize                = static_cast<Uint64>(Values.size());
        Desc.KeyframeCount                = static_cast<Uint32>(Storage.Times.size());
    }

    RadientAnimationClipDesc ClipDesc{};
    ClipDesc.Name         = Animation.Name.c_str();
    ClipDesc.Duration     = Duration;
    ClipDesc.pTargets     = Targets.data();
    ClipDesc.TargetCount  = static_cast<Uint32>(Targets.size());
    ClipDesc.pSamplers    = Samplers.data();
    ClipDesc.SamplerCount = static_cast<Uint32>(Samplers.size());
    ClipDesc.pChannels    = Channels.data();
    ClipDesc.ChannelCount = static_cast<Uint32>(Channels.size());

    const RADIENT_STATUS ClipStatus = AssetManager.CreateAnimationClip(ClipDesc, pResult.GetAddressOfEmpty());
    if (ClipStatus == RADIENT_STATUS_INVALID_ARGUMENT)
    {
        LOG_WARNING_MESSAGE("Skipping GLTF animation '", Animation.Name,
                            "' because its clip description is invalid");
        return RADIENT_STATUS_NO_CHANGE;
    }
    if (ClipStatus != RADIENT_STATUS_OK || pResult == nullptr)
        return RADIENT_FAILED(ClipStatus) ? ClipStatus : RADIENT_STATUS_FAILED;

    std::vector<RadientImport::ImportedAnimationSkinMapping> PendingSkinMappings;
    PendingSkinMappings.reserve(SkinContexts.size());
    for (Uint32 SkinIndex = 0; SkinIndex < static_cast<Uint32>(SkinContexts.size()); ++SkinIndex)
    {
        const SkinImportContext&                    SkinContext = SkinContexts[SkinIndex];
        RadientImport::ImportedAnimationSkinMapping Mapping;
        Mapping.SkinIndex = SkinIndex;
        Mapping.JointMappings.reserve(Targets.size());
        for (Uint32 ClipTargetIndex = 0; ClipTargetIndex < static_cast<Uint32>(Targets.size()); ++ClipTargetIndex)
        {
            const RadientAnimationTargetDesc& Target = Targets[ClipTargetIndex];
            if (Target.Schema != RadientNodeAnimationSchemaID ||
                (TargetPropertyMasks[ClipTargetIndex] & NodeTransformPropertyMask) == 0)
                continue;

            const Uint32 NodeIndex  = static_cast<Uint32>(Target.Object);
            const Uint32 JointIndex = SkinContext.NodeToSkeletonJoint[NodeIndex];
            if (JointIndex == InvalidRadientJointIndex)
                continue;

            RadientAnimationDestinationMappingDesc& JointMapping = Mapping.JointMappings.emplace_back();
            JointMapping.ClipTargetIndex                         = ClipTargetIndex;
            JointMapping.DestinationElement                      = JointIndex;
        }

        if (!Mapping.JointMappings.empty())
            PendingSkinMappings.emplace_back(std::move(Mapping));
    }

    SkinMappings = std::move(PendingSkinMappings);

    return RADIENT_STATUS_OK;
}

RADIENT_STATUS ExtractAnimations(const GLTF::Model&                    Model,
                                 IRadientAssetManager*                 pAssetManager,
                                 const std::vector<SkinImportContext>& SkinContexts,
                                 RadientImport::ImportedDocument&      Scene,
                                 const GLTF::Document*                 pDocument)
{
    Scene.Animations.clear();
    if (Model.Animations.empty())
        return RADIENT_STATUS_OK;
    if (pAssetManager == nullptr || SkinContexts.size() != Model.Skins.size() || Scene.Skins.size() != Model.Skins.size())
        return RADIENT_STATUS_INVALID_ARGUMENT;
    if (Model.Animations.size() > std::numeric_limits<Uint32>::max())
    {
        LOG_WARNING_MESSAGE("Skipping GLTF animations because the animation table is too large");
        return RADIENT_STATUS_OK;
    }

    for (const SkinImportContext& SkinContext : SkinContexts)
    {
        if (SkinContext.NodeToSkeletonJoint.size() != Model.Nodes.size())
            return RADIENT_STATUS_INVALID_DATA;
    }

    Scene.Animations.reserve(Model.Animations.size());
    for (Uint32 AnimationIndex = 0; AnimationIndex < static_cast<Uint32>(Model.Animations.size()); ++AnimationIndex)
    {
        const GLTF::Animation& Animation = Model.Animations[AnimationIndex];

        RadientImport::ImportedAnimation ImportedAnimation;

        const RADIENT_STATUS ClipStatus = CreateImportedAnimationClip(
            Model,
            Animation,
            AnimationIndex,
            SkinContexts,
            Scene.Materials,
            pDocument,
            *pAssetManager,
            ImportedAnimation.pClip,
            ImportedAnimation.SkinMappings);
        if (ClipStatus == RADIENT_STATUS_NO_CHANGE)
            continue;
        if (RADIENT_FAILED(ClipStatus))
            return ClipStatus;
        VERIFY_EXPR(ImportedAnimation.pClip != nullptr);
        Scene.Animations.emplace_back(std::move(ImportedAnimation));
    }

    return RADIENT_STATUS_OK;
}

Uint32 FindSkinIndex(const GLTF::Model& Model, const GLTF::Skin* pSkin)
{
    for (size_t SkinIndex = 0; SkinIndex < Model.Skins.size(); ++SkinIndex)
    {
        if (&Model.Skins[SkinIndex] == pSkin)
            return static_cast<Uint32>(SkinIndex);
    }

    return RadientImport::InvalidImportedSkinIndex;
}

Uint32 GetDefaultSceneIndex(const GLTF::Model& Model)
{
    return Model.DefaultSceneId >= 0 && static_cast<size_t>(Model.DefaultSceneId) < Model.Scenes.size() ?
        static_cast<Uint32>(Model.DefaultSceneId) :
        0;
}

RefCntAutoPtr<IRadientMeshAsset> GetRadientMeshAsset(const GLTF::Mesh& Mesh)
{
    return RefCntAutoPtr<IRadientMeshAsset>{Mesh.pUserData.RawPtr(), IID_RadientMeshAsset};
}

// A shared accessor may contain unused vertices. Only finite positions contribute
// to its box. Each primitive's own range is checked separately by the loader.
bool ComputeAccessorPositionBounds(const void*    pPositions,
                                   Uint32         Stride,
                                   Uint32         Count,
                                   RadientBounds& Bounds,
                                   bool&          HasNonFinitePositions)
{
    HasNonFinitePositions = false;
    if (RadientMeshUtils::ComputePositionBounds(pPositions, Stride, Count, Bounds))
        return true;

    // Recover the finite subset only when the full accessor scan fails.
    BoundBox Box = BoundBox::Invalid();
    for (Uint32 i = 0; i < Count; ++i)
    {
        const float3 Position = RadientMeshUtils::ReadElement<float3>(pPositions, Stride, i);
        if (RadientMath::IsFinite(RadientMath::ToRadientFloat3(Position)))
        {
            Box = Box.Enclose(Position);
        }
        else
        {
            HasNonFinitePositions = true;
        }
    }
    if (!Box.IsValid())
        return false;

    Bounds = RadientMeshUtils::ToRadientBounds(Box);
    return true;
}

} // namespace

namespace RadientGLTFConverter
{

MeshVertexDataResult CreateMeshVertexData(IRadientMeshImportServices&                  MeshImportServices,
                                          const GLTF::TinyGltfModelView&               GltfModel,
                                          const GLTF::TinyGltfPrimitiveView&           GltfPrimitive,
                                          const std::shared_ptr<const GLTF::Document>& pDocument)
{
    if (pDocument == nullptr)
    {
        MeshVertexDataResult Result;
        Result.Status = RADIENT_STATUS_INVALID_ARGUMENT;
        return Result;
    }

    const int* pPositionAccessor = GltfPrimitive.GetAttribute(GLTF::PositionAttributeName);
    if (pPositionAccessor == nullptr || !HasValidAccessorStorage(GltfModel, *pPositionAccessor))
        return {};

    const GLTF::TinyGltfAccessorView PositionAccessor = GltfModel.GetAccessor(*pPositionAccessor);
    if (PositionAccessor.Accessor.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT ||
        PositionAccessor.GetNumComponents() != 3)
    {
        return {};
    }

    const auto PositionData = GLTF::GetGltfDataInfo(GltfModel, *pPositionAccessor);
    if (PositionData.pData == nullptr ||
        PositionData.ByteStride <= 0 ||
        PositionData.Count == 0 ||
        PositionData.Count > (std::numeric_limits<Uint32>::max)())
    {
        return {};
    }

    std::array<RadientVertexAttributeDesc, GLTF::DefaultVertexAttributes.size()>      SourceAttributes;
    std::array<RadientVertexBufferLayoutDesc, GLTF::DefaultVertexAttributes.size()>   SourceBufferLayouts;
    std::array<RefCntAutoPtr<IRadientDataBlob>, GLTF::DefaultVertexAttributes.size()> SourceBlobs;
    std::array<IRadientDataBlob*, GLTF::DefaultVertexAttributes.size()>               SourceBuffers{};
    Uint32                                                                            AttributeCount = 0;

    const Uint32 VertexCount = static_cast<Uint32>(PositionData.Count);

    for (size_t AttribIndex = 0; AttribIndex < GLTF::DefaultVertexAttributes.size(); ++AttribIndex)
    {
        const GLTF::VertexAttributeDesc& DstAttrib = GLTF::DefaultVertexAttributes[AttribIndex];
        const int*                       pAccessor = GltfPrimitive.GetAttribute(DstAttrib.Name);
        if (pAccessor == nullptr)
            continue;

        if (!HasValidAccessorStorage(GltfModel, *pAccessor))
            return {};

        const auto GltfData = GLTF::GetGltfDataInfo(GltfModel, *pAccessor);
        if (GltfData.pData == nullptr ||
            GltfData.ByteStride <= 0 ||
            GltfData.Count != VertexCount)
        {
            return {};
        }

        const RADIENT_VERTEX_COMPONENT_TYPE ComponentType = ToRadientVertexComponentType(GltfData.Accessor.GetComponentType());
        const int                           NumComponents = GltfData.Accessor.GetNumComponents();
        const Uint32                        ComponentSize = GetRadientVertexComponentSize(ComponentType);
        if (ComponentSize == 0 || NumComponents < 1 || NumComponents > 4)
            return {};

        const Uint64 ElementSize = Uint64{ComponentSize} * static_cast<Uint32>(NumComponents);
        Uint64       DataSize    = 0;
        if (static_cast<Uint64>(GltfData.ByteStride) < ElementSize ||
            !CheckedMultiply(VertexCount - 1u, static_cast<Uint64>(GltfData.ByteStride), DataSize) ||
            DataSize > (std::numeric_limits<Uint64>::max)() - ElementSize)
        {
            return {};
        }
        DataSize += ElementSize;

        const GLTF::TinyGltfBufferViewView View = GltfModel.GetBufferView(GltfData.Accessor.GetBufferViewId());
        if (!RadientValidation::IsValidSubrange(GltfData.Accessor.GetByteOffset(), DataSize, View.View.byteLength))
        {
            return {};
        }

        RefCntAutoPtr<IRadientDataBlob> pBlob;
        const RADIENT_STATUS            BlobStatus = CreateDocumentDataBlob(pDocument, GltfData.pData, DataSize, &pBlob);
        if (RADIENT_FAILED(BlobStatus))
        {
            MeshVertexDataResult Result;
            Result.Status = BlobStatus;
            return Result;
        }

        const Uint32 BufferIndex         = AttributeCount;
        SourceAttributes[AttributeCount] = {
            DstAttrib.Name,
            BufferIndex,
            0,
            ComponentType,
            static_cast<Uint32>(NumComponents),
            GltfData.Accessor.IsNormalized(),
        };
        SourceBufferLayouts[BufferIndex].ByteStride = static_cast<Uint32>(GltfData.ByteStride);
        SourceBlobs[BufferIndex]                    = std::move(pBlob);
        SourceBuffers[BufferIndex]                  = SourceBlobs[BufferIndex];
        ++AttributeCount;
    }

    if (AttributeCount == 0)
        return {};

    // Scan the same bytes used for vertex packing. Accessor extrema may be stale
    // or describe sparse replacements that packing does not apply.
    RadientBounds PositionBounds;
    bool          HasNonFinitePositions = false;
    if (!ComputeAccessorPositionBounds(PositionData.pData, static_cast<Uint32>(PositionData.ByteStride), VertexCount, PositionBounds, HasNonFinitePositions))
        return {};

    RadientMeshVertexData VertexCI;
    VertexCI.VertexLayout    = {SourceAttributes.data(), AttributeCount, SourceBufferLayouts.data(), AttributeCount};
    VertexCI.ppVertexBuffers = SourceBuffers.data();
    VertexCI.VertexCount     = VertexCount;
    VertexCI.pPositionBounds = &PositionBounds;

    MeshVertexDataResult Result;
    Result.Status = MeshImportServices.CreateMeshVertexData(VertexCI, &Result.pVertexData);
    if (RADIENT_FAILED(Result.Status))
    {
        Result.pVertexData.Release();
        if (Result.Status == RADIENT_STATUS_INVALID_ARGUMENT)
            Result.Status = RADIENT_STATUS_INVALID_DATA;
        return Result;
    }

    Result.VertexCount           = VertexCount;
    Result.PositionBounds        = PositionBounds;
    Result.HasNonFinitePositions = HasNonFinitePositions;
    return Result;
}

MeshIndexDataResult CreateMeshIndexData(IRadientMeshImportServices&                  MeshImportServices,
                                        const GLTF::TinyGltfModelView&               GltfModel,
                                        const GLTF::TinyGltfPrimitiveView&           GltfPrimitive,
                                        const std::shared_ptr<const GLTF::Document>& pDocument)
{
    if (pDocument == nullptr)
    {
        MeshIndexDataResult Result;
        Result.Status = RADIENT_STATUS_INVALID_ARGUMENT;
        return Result;
    }

    const int PrimitiveMode = GltfPrimitive.GetMode();
    switch (PrimitiveMode)
    {
        case TINYGLTF_MODE_TRIANGLES:
        case TINYGLTF_MODE_TRIANGLE_STRIP:
        case TINYGLTF_MODE_TRIANGLE_FAN:
            break;

        case TINYGLTF_MODE_POINTS:
        case TINYGLTF_MODE_LINE:
        case TINYGLTF_MODE_LINE_LOOP:
        case TINYGLTF_MODE_LINE_STRIP:
        {
            MeshIndexDataResult Result;
            Result.Status = RADIENT_STATUS_UNSUPPORTED;
            return Result;
        }

        default:
            return {};
    }

    const int IndexAccessor = GltfPrimitive.GetIndicesId();
    if (IndexAccessor < -1 || (IndexAccessor < 0 && PrimitiveMode == TINYGLTF_MODE_TRIANGLES))
        return {};

    RefCntAutoPtr<IRadientDataBlob> pIndexBlob;
    RadientMeshIndexData            IndexCI;
    const void*                     pSourceIndices = nullptr;
    Uint32                          SourceCount    = 0;
    Uint32                          IndexValueSize = 0;
    if (IndexAccessor >= 0)
    {
        if (!HasValidAccessorStorage(GltfModel, IndexAccessor))
            return {};

        const auto GltfIndexData = GLTF::GetGltfDataInfo(GltfModel, IndexAccessor);
        if (GltfIndexData.pData == nullptr ||
            GltfIndexData.ByteStride <= 0 ||
            GltfIndexData.Count < 3 ||
            GltfIndexData.Count > (std::numeric_limits<Uint32>::max)())
        {
            return {};
        }

        const VALUE_TYPE IndexType       = GltfIndexData.Accessor.GetComponentType();
        const Uint32     IndexByteStride = static_cast<Uint32>(GltfIndexData.ByteStride);
        IndexValueSize                   = GetValueSize(IndexType);
        IndexCI.IndexType                = ToRadientIndexType(IndexType);
        if (IndexCI.IndexType == RADIENT_INDEX_TYPE_NONE ||
            IndexValueSize == 0 ||
            IndexByteStride != IndexValueSize)
        {
            return {};
        }

        const Uint64                       DataSize = Uint64{GltfIndexData.Count} * IndexValueSize;
        const GLTF::TinyGltfBufferViewView View     = GltfModel.GetBufferView(GltfIndexData.Accessor.GetBufferViewId());
        if (!RadientValidation::IsValidSubrange(GltfIndexData.Accessor.GetByteOffset(), DataSize, View.View.byteLength))
        {
            return {};
        }

        SourceCount    = static_cast<Uint32>(GltfIndexData.Count);
        pSourceIndices = GltfIndexData.pData;
        if (PrimitiveMode == TINYGLTF_MODE_TRIANGLES)
        {
            // Retain only complete triangles; the trailing one or two indices
            // do not contribute to the uploaded data or its cache identity.
            SourceCount -= SourceCount % 3;
            const RADIENT_STATUS BlobStatus = CreateDocumentDataBlob(pDocument, pSourceIndices, Uint64{SourceCount} * IndexValueSize, &pIndexBlob);
            if (RADIENT_FAILED(BlobStatus))
            {
                MeshIndexDataResult Result;
                Result.Status = BlobStatus;
                return Result;
            }
            IndexCI.IndexCount = SourceCount;
        }
    }
    else
    {
        const int* pPositionAccessor = GltfPrimitive.GetAttribute(GLTF::PositionAttributeName);
        if (pPositionAccessor == nullptr || *pPositionAccessor < 0 ||
            static_cast<size_t>(*pPositionAccessor) >= GltfModel.GetAccessorCount())
        {
            return {};
        }

        const GLTF::TinyGltfAccessorView PositionAccessor = GltfModel.GetAccessor(*pPositionAccessor);
        if (PositionAccessor.GetCount() < 3 ||
            PositionAccessor.GetCount() > (std::numeric_limits<Uint32>::max)())
        {
            return {};
        }

        SourceCount = static_cast<Uint32>(PositionAccessor.GetCount());
        if (SourceCount - 1u <= (std::numeric_limits<Uint16>::max)())
        {
            IndexCI.IndexType = RADIENT_INDEX_TYPE_UINT16;
            IndexValueSize    = sizeof(Uint16);
        }
        else
        {
            IndexCI.IndexType = RADIENT_INDEX_TYPE_UINT32;
            IndexValueSize    = sizeof(Uint32);
        }
    }

    if (PrimitiveMode != TINYGLTF_MODE_TRIANGLES)
    {
        const Uint64 IndexCount = Uint64{SourceCount - 2u} * 3u;
        const Uint64 DataSize   = IndexCount * IndexValueSize;
        // The index source widens uint8 indices to uint16 for GPU storage.
        const Uint64 GPUDataSize = IndexCount * (IndexCI.IndexType == RADIENT_INDEX_TYPE_UINT8 ? sizeof(Uint16) : IndexValueSize);
        if (IndexCount > (std::numeric_limits<Uint32>::max)() ||
            GPUDataSize > (std::numeric_limits<Uint32>::max)() ||
            DataSize > std::vector<Uint8>{}.max_size())
        {
            return {};
        }

        RadientDataBlobCreateInfo BlobCI;
        BlobCI.Size = DataSize;
        RefCntAutoPtr<IRadientMutableDataBlob> pMutableIndexBlob;
        MeshIndexDataResult                    Result;
        Result.Status = CreateRadientMutableDataBlob(BlobCI, &pMutableIndexBlob);
        if (RADIENT_FAILED(Result.Status))
            return Result;

        void* pOutputIndices = nullptr;
        Result.Status        = pMutableIndexBlob->BeginWrite(&pOutputIndices);
        if (RADIENT_FAILED(Result.Status))
            return Result;

        switch (IndexCI.IndexType)
        {
            case RADIENT_INDEX_TYPE_UINT8:
                WriteTriangleListIndices<Uint8>(pSourceIndices, SourceCount, PrimitiveMode, pOutputIndices);
                break;

            case RADIENT_INDEX_TYPE_UINT16:
                WriteTriangleListIndices<Uint16>(pSourceIndices, SourceCount, PrimitiveMode, pOutputIndices);
                break;

            case RADIENT_INDEX_TYPE_UINT32:
                WriteTriangleListIndices<Uint32>(pSourceIndices, SourceCount, PrimitiveMode, pOutputIndices);
                break;

            default:
                UNEXPECTED("Unexpected GLTF index type");
                break;
        }
        Result.Status = pMutableIndexBlob->EndWrite();
        if (RADIENT_FAILED(Result.Status))
            return Result;

        pIndexBlob         = pMutableIndexBlob;
        IndexCI.IndexCount = static_cast<Uint32>(IndexCount);
    }
    IndexCI.pIndexBuffer = pIndexBlob;

    MeshIndexDataResult Result;
    Result.Status = MeshImportServices.CreateMeshIndexData(IndexCI, &Result.pIndexData);
    if (RADIENT_FAILED(Result.Status))
    {
        Result.pIndexData.Release();
        if (Result.Status == RADIENT_STATUS_INVALID_ARGUMENT)
            Result.Status = RADIENT_STATUS_INVALID_DATA;
        return Result;
    }

    Result.IndexCount = IndexCI.IndexCount;
    return Result;
}

RADIENT_STATUS ExtractSceneGraph(const GLTF::Model&               GLTFModel,
                                 RadientImport::ImportedDocument& Scene,
                                 IRadientAssetManager*            pAssetManager,
                                 const GLTF::Document*            pDocument)
{
    std::vector<SkinImportContext> SkinContexts;
    RADIENT_STATUS                 Status = ExtractSkins(GLTFModel, pAssetManager, Scene, SkinContexts);
    if (RADIENT_FAILED(Status))
        return Status;

    Status = ExtractAnimations(GLTFModel, pAssetManager, SkinContexts, Scene, pDocument);
    if (RADIENT_FAILED(Status))
        return Status;

    Scene.DefaultSceneId = GetDefaultSceneIndex(GLTFModel);

    Scene.Nodes.clear();
    Scene.Nodes.resize(GLTFModel.Nodes.size());
    for (const GLTF::Node& SrcNode : GLTFModel.Nodes)
    {
        if (SrcNode.Index < 0 || static_cast<size_t>(SrcNode.Index) >= Scene.Nodes.size())
            return RADIENT_STATUS_INVALID_DATA;

        RadientImport::ImportedNode& DstNode = Scene.Nodes[static_cast<size_t>(SrcNode.Index)];
        DstNode.Name                         = SrcNode.Name;
        DstNode.Transform                    = ToRadientTransform(SrcNode);
        DstNode.Visible                      = SrcNode.Visible ? True : False;

        if (SrcNode.pMesh != nullptr)
        {
            DstNode.pMesh = GetRadientMeshAsset(*SrcNode.pMesh);
            if (DstNode.pMesh == nullptr)
                return RADIENT_STATUS_INVALID_DATA;

            DstNode.MorphWeights = SrcNode.Weights;
        }

        if (SrcNode.pSkin != nullptr)
        {
            if (SrcNode.pMesh == nullptr)
            {
                LOG_ERROR_MESSAGE("GLTF node ", SrcNode.Index, " references a skin without a mesh");
                return RADIENT_STATUS_INVALID_DATA;
            }

            DstNode.SkinIndex = FindSkinIndex(GLTFModel, SrcNode.pSkin);
            if (DstNode.SkinIndex == RadientImport::InvalidImportedSkinIndex)
            {
                LOG_ERROR_MESSAGE("GLTF node ", SrcNode.Index, " references an invalid skin");
                return RADIENT_STATUS_INVALID_DATA;
            }
        }

        if (SrcNode.pCamera != nullptr)
        {
            DstNode.Camera = ToRadientCamera(*SrcNode.pCamera);
        }

        if (SrcNode.pLight != nullptr)
        {
            Uint32 LightIndex;
            if (GetLightIndex(GLTFModel, SrcNode.pLight, LightIndex))
            {
                DstNode.Light      = ToRadientLight(*SrcNode.pLight);
                DstNode.LightIndex = LightIndex;
            }
            else
            {
                LOG_WARNING_MESSAGE("GLTF node ", SrcNode.Index,
                                    " references an invalid light; ignoring the light");
            }
        }

        DstNode.Children.reserve(SrcNode.Children.size());
        for (const GLTF::Node* pChild : SrcNode.Children)
        {
            if (pChild == nullptr ||
                pChild->Index < 0 ||
                static_cast<size_t>(pChild->Index) >= Scene.Nodes.size())
            {
                return RADIENT_STATUS_INVALID_DATA;
            }

            DstNode.Children.push_back(static_cast<Uint32>(pChild->Index));
        }
    }

    Scene.Scenes.clear();
    Scene.Scenes.resize(GLTFModel.Scenes.size());
    for (size_t SceneIndex = 0; SceneIndex < GLTFModel.Scenes.size(); ++SceneIndex)
    {
        const GLTF::Scene&            SrcScene = GLTFModel.Scenes[SceneIndex];
        RadientImport::ImportedScene& DstScene = Scene.Scenes[SceneIndex];
        DstScene.Name                          = SrcScene.Name;
        DstScene.RootNodes.reserve(SrcScene.RootNodes.size());

        for (const GLTF::Node* pRootNode : SrcScene.RootNodes)
        {
            if (pRootNode == nullptr ||
                pRootNode->Index < 0 ||
                static_cast<size_t>(pRootNode->Index) >= Scene.Nodes.size())
            {
                return RADIENT_STATUS_INVALID_DATA;
            }

            DstScene.RootNodes.push_back(static_cast<Uint32>(pRootNode->Index));
        }
    }

    return RADIENT_STATUS_OK;
}

} // namespace RadientGLTFConverter

} // namespace Diligent
