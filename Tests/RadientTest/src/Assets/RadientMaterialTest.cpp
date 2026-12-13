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

#include "RadientMaterials.h"
#include "Assets/RadientMaterialAssetManager.hpp"
#include "Assets/RadientMaterialDefinitionImpl.hpp"
#include "RadientMaterialTestHelpers.hpp"
#include "RadientTestAssetHelpers.hpp"

#include "GLTFLoader.hpp"
#include "RefCntAutoPtr.hpp"
#include "TestingEnvironment.hpp"
#include "ThreadSignal.hpp"
#include "gtest/gtest.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <thread>
#include <vector>

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

void ExpectInvalidHandle(const RadientMaterialParameterHandle& Handle)
{
    EXPECT_EQ(Handle.Definition, InvalidRadientHandle);
    EXPECT_EQ(Handle.Index, ~Uint32{0});
    EXPECT_EQ(Handle.Reserved, 0u);
    EXPECT_FALSE(Handle);
}

RADIENT_STATUS CreateDefinition(const RadientMaterialDefinitionDesc& DefinitionDesc,
                                IRadientMaterialDefinitionAsset**    ppDefinition)
{
    return RadientMaterialAssetManager::CreateDefinition(DefinitionDesc, ppDefinition);
}

RADIENT_STATUS CreateDefinition(const RadientMaterialDefinitionDesc&       DefinitionDesc,
                                const RadientMaterialShaderDataLayoutDesc& ShaderDataLayout,
                                IRadientMaterialDefinitionAsset**          ppDefinition)
{
    return RadientMaterialAssetManager::CreateDefinition(DefinitionDesc, ShaderDataLayout, ppDefinition);
}

RADIENT_STATUS CreateMaterial(IRadientMaterialDefinitionAsset* pDefinition,
                              IRadientMaterialAsset**          ppMaterial)
{
    static const RadientMaterialAssetManagerSharedPtr pMaterialManager =
        RadientMaterialAssetManager::Create();
    return pMaterialManager->CreateMaterial({pDefinition}, ppMaterial);
}

RefCntAutoPtr<IRadientMaterialDefinitionAsset> CreateDefinition(
    const RadientMaterialParameterDesc* pParameters,
    Uint32                              ParameterCount,
    const char*                         Name = "Test material definition")
{
    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Name           = Name;
    DefinitionDesc.Reference      = {"material-definition://test", 7};
    DefinitionDesc.pParameters    = pParameters;
    DefinitionDesc.ParameterCount = ParameterCount;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    EXPECT_EQ(CreateDefinition(DefinitionDesc, pDefinition.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    return pDefinition;
}

void ExpectInvalidDefinition(const RadientMaterialDefinitionDesc& DefinitionDesc,
                             const char*                          ExpectedError)
{
    TestingEnvironment::ErrorScope                 ExpectedErrors{ExpectedError};
    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    EXPECT_EQ(CreateDefinition(DefinitionDesc, pDefinition.GetAddressOfEmpty()),
              RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pDefinition, nullptr);
}

void ExpectInvalidShaderDataLayout(const RadientMaterialDefinitionDesc&       DefinitionDesc,
                                   const RadientMaterialShaderDataLayoutDesc& ShaderDataLayout,
                                   const char*                                ExpectedError)
{
    TestingEnvironment::ErrorScope                 ExpectedErrors{ExpectedError};
    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    EXPECT_EQ(CreateDefinition(DefinitionDesc, ShaderDataLayout, pDefinition.GetAddressOfEmpty()),
              RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pDefinition, nullptr);
}

struct ShaderParameterPackingTestParam
{
    RADIENT_MATERIAL_PARAMETER_TYPE Type;
    Uint32                          Size;
    const char*                     Name;
};

class RadientMaterialShaderParameterPackingTest :
    public testing::TestWithParam<ShaderParameterPackingTestParam>
{};

TEST(RadientMaterialTest, DefinitionCopiesSchemaAndDefaults)
{
    char          DefinitionName[] = "Copied definition";
    char          ParameterName[]  = "BaseColor";
    char          ReferenceURI[]   = "material-definition://copied";
    char          ReferenceBase[]  = "opaque:source/document";
    RadientFloat4 DefaultColor{0.1f, 0.2f, 0.3f, 0.4f};

    RadientMaterialParameterDesc Parameter{};
    Parameter.Name          = ParameterName;
    Parameter.Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4;
    Parameter.pDefaultValue = &DefaultColor;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Name           = DefinitionName;
    DefinitionDesc.Reference      = {ReferenceURI, 11, ReferenceBase};
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, pDefinition.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pDefinition, nullptr);

    DefinitionName[0] = 'X';
    ParameterName[0]  = 'X';
    ReferenceURI[0]   = 'X';
    ReferenceBase[0]  = 'X';
    DefaultColor      = {};

    const RadientMaterialDefinitionDesc& StoredDesc = pDefinition->GetDesc();
    EXPECT_STREQ(StoredDesc.Name, "Copied definition");
    EXPECT_EQ(StoredDesc.Type, RADIENT_MATERIAL_DEFINITION_TYPE_COMPUTE);
    EXPECT_STREQ(StoredDesc.Reference.URI, "material-definition://copied");
    EXPECT_EQ(StoredDesc.Reference.Version, 11u);
    EXPECT_STREQ(StoredDesc.Reference.BaseURI, "opaque:source/document");
    ASSERT_EQ(StoredDesc.ParameterCount, 1u);
    ASSERT_NE(StoredDesc.pParameters, nullptr);
    EXPECT_STREQ(pDefinition->GetReference().URI, "material-definition://copied");
    EXPECT_EQ(pDefinition->GetReference().Version, 11u);
    EXPECT_EQ(pDefinition->GetType(), RADIENT_ASSET_TYPE_MATERIAL_DEFINITION);
    EXPECT_EQ(pDefinition->GetStatus(), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->GetParameterCount(), 1u);

    const RadientMaterialParameterDesc& StoredParameter = pDefinition->GetParameterDesc(0);
    EXPECT_EQ(&StoredParameter, &StoredDesc.pParameters[0]);
    EXPECT_STREQ(StoredParameter.Name, "BaseColor");
    EXPECT_EQ(StoredParameter.Type, RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4);
    ASSERT_NE(StoredParameter.pDefaultValue, nullptr);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(StoredParameter.pDefaultValue) % alignof(Float32), 0u);

    RadientFloat4 StoredDefault{};
    std::memcpy(&StoredDefault, StoredParameter.pDefaultValue, sizeof(StoredDefault));
    EXPECT_FLOAT_EQ(StoredDefault.x, 0.1f);
    EXPECT_FLOAT_EQ(StoredDefault.y, 0.2f);
    EXPECT_FLOAT_EQ(StoredDefault.z, 0.3f);
    EXPECT_FLOAT_EQ(StoredDefault.w, 0.4f);

    RadientMaterialParameterHandle ByIndex;
    RadientMaterialParameterHandle ByName;
    EXPECT_EQ(pDefinition->GetParameterHandle(0, &ByIndex), RADIENT_STATUS_OK);
    EXPECT_EQ(pDefinition->FindParameter("BaseColor", &ByName), RADIENT_STATUS_OK);
    EXPECT_EQ(ByIndex, ByName);
    EXPECT_TRUE(ByIndex);
    EXPECT_EQ(pDefinition->FindParameter("Missing", &ByName), RADIENT_STATUS_NOT_FOUND);
    EXPECT_FALSE(ByName);
}

TEST(RadientMaterialTest, DefinitionPreservesConcreteSurfaceDescription)
{
    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Name         = "Surface definition";
    DefinitionDesc.ShadingModel = RADIENT_SURFACE_SHADING_MODEL_UNLIT;
    DefinitionDesc.Features     = RADIENT_SURFACE_MATERIAL_FEATURE_FLAG_NONE;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, pDefinition.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pDefinition, nullptr);

    const RadientMaterialDefinitionDesc& StoredBaseDesc = pDefinition->GetDesc();
    ASSERT_EQ(StoredBaseDesc.Type, RADIENT_MATERIAL_DEFINITION_TYPE_SURFACE);
    const auto& StoredSurfaceDesc =
        static_cast<const RadientSurfaceMaterialDefinitionDesc&>(StoredBaseDesc);
    EXPECT_EQ(StoredSurfaceDesc.ShadingModel, RADIENT_SURFACE_SHADING_MODEL_UNLIT);
    EXPECT_EQ(StoredSurfaceDesc.Features, RADIENT_SURFACE_MATERIAL_FEATURE_FLAG_NONE);
}

TEST(RadientMaterialTest, SurfaceStateIsMutableAndPacked)
{
    struct ShaderSurfaceState
    {
        Uint32  SurfaceMode = ~Uint32{0};
        Float32 AlphaCutoff = -1.f;
    };

    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Name = "Surface state definition";

    RadientSurfaceMaterialShaderParameterPacking SurfacePacking{};
    SurfacePacking.SurfaceModeOffset = offsetof(ShaderSurfaceState, SurfaceMode);
    SurfacePacking.AlphaCutoffOffset = offsetof(ShaderSurfaceState, AlphaCutoff);

    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{};
    ShaderDataLayout.Size            = sizeof(ShaderSurfaceState);
    ShaderDataLayout.pSurfacePacking = &SurfacePacking;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, ShaderDataLayout, pDefinition.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pDefinition, nullptr);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);

    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurfaceMaterial{
        pMaterial, IID_RadientSurfaceMaterialAsset};
    ASSERT_NE(pSurfaceMaterial, nullptr);
    EXPECT_EQ(pSurfaceMaterial->GetSurfaceMode(), RADIENT_MATERIAL_SURFACE_MODE_OPAQUE);
    EXPECT_FLOAT_EQ(pSurfaceMaterial->GetAlphaCutoff(), 0.5f);
    EXPECT_FALSE(pSurfaceMaterial->IsDoubleSided());

    const Uint64                          InitialVersion = pMaterial->GetVersion();
    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{
        pWriter, IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(pSurfaceWriter, nullptr);

    EXPECT_EQ(pSurfaceWriter->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_COUNT),
              RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pSurfaceWriter->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT),
              RADIENT_STATUS_OK);
    EXPECT_EQ(pSurfaceWriter->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT),
              RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(pSurfaceWriter->SetAlphaCutoff(0.25f), RADIENT_STATUS_OK);
    EXPECT_EQ(pSurfaceWriter->SetAlphaCutoff(0.25f), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(pSurfaceWriter->SetDoubleSided(True), RADIENT_STATUS_OK);
    EXPECT_EQ(pSurfaceWriter->SetDoubleSided(True), RADIENT_STATUS_NO_CHANGE);
    ASSERT_EQ(pSurfaceWriter->Commit(), RADIENT_STATUS_OK);

    EXPECT_EQ(pMaterial->GetVersion(), InitialVersion + 1);
    EXPECT_EQ(pSurfaceMaterial->GetSurfaceMode(), RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT);
    EXPECT_FLOAT_EQ(pSurfaceMaterial->GetAlphaCutoff(), 0.25f);
    EXPECT_TRUE(pSurfaceMaterial->IsDoubleSided());

    ShaderSurfaceState ShaderState;
    static_cast<RadientMaterialDefinitionImpl&>(*pDefinition)
        .WriteShaderData(*pMaterial, &ShaderState);
    EXPECT_EQ(ShaderState.SurfaceMode, static_cast<Uint32>(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT));
    EXPECT_FLOAT_EQ(ShaderState.AlphaCutoff, 0.25f);
}

TEST(RadientMaterialTest, ParameterAndSurfaceChangesCommitAsOneTransaction)
{
    const Float32 DefaultValue = 0.f;
    const Float32 UpdatedValue = 1.f;

    RadientMaterialParameterDesc Parameter{};
    Parameter.Name          = "Value";
    Parameter.Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameter.pDefaultValue = &DefaultValue;

    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Name           = "Combined material transaction definition";
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, pDefinition.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle ValueHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &ValueHandle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);

    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurfaceMaterial{
        pMaterial, IID_RadientSurfaceMaterialAsset};
    ASSERT_NE(pSurfaceMaterial, nullptr);

    ASSERT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);

    const Uint64                          InitialVersion = pMaterial->GetVersion();
    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{
        pWriter, IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(pSurfaceWriter, nullptr);

    ASSERT_EQ(pWriter->SetParameter(ValueHandle, UpdatedValue), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->SetAlphaCutoff(0.25f), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->SetDoubleSided(True), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);

    EXPECT_EQ(pMaterial->GetVersion(), InitialVersion + 1);
    EXPECT_FLOAT_EQ(GetParameter<Float32>(*pMaterial, ValueHandle), UpdatedValue);
    EXPECT_EQ(pSurfaceMaterial->GetSurfaceMode(), RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT);
    EXPECT_FLOAT_EQ(pSurfaceMaterial->GetAlphaCutoff(), 0.25f);
    EXPECT_TRUE(pSurfaceMaterial->IsDoubleSided());
}

TEST(RadientMaterialTest, RuntimeCommitsRejectTextureChangesWithoutPartialApplication)
{
    struct ShaderData
    {
        Float32 Value;
        Uint32  SurfaceMode;
        Float32 AlphaCutoff;
    };
    std::array<RadientMaterialParameterDesc, 2> Parameters{};
    Parameters[0].Name = "Value";
    Parameters[0].Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[1].Name = "Texture";
    Parameters[1].Type = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = Parameters.data();
    DefinitionDesc.ParameterCount = static_cast<Uint32>(Parameters.size());
    const RadientMaterialShaderParameterPacking  Mapping{0, offsetof(ShaderData, Value)};
    RadientSurfaceMaterialShaderParameterPacking SurfacePacking{};
    SurfacePacking.SurfaceModeOffset = offsetof(ShaderData, SurfaceMode);
    SurfacePacking.AlphaCutoffOffset = offsetof(ShaderData, AlphaCutoff);
    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{};
    ShaderDataLayout.Size            = sizeof(ShaderData);
    ShaderDataLayout.pMappings       = &Mapping;
    ShaderDataLayout.MappingCount    = 1;
    ShaderDataLayout.pSurfacePacking = &SurfacePacking;
    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, ShaderDataLayout, &pDefinition), RADIENT_STATUS_OK);
    RadientMaterialDefinitionImpl& DefinitionImpl = static_cast<RadientMaterialDefinitionImpl&>(*pDefinition);
    RadientMaterialParameterHandle ValueHandle;
    RadientMaterialParameterHandle TextureHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &ValueHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->GetParameterHandle(1, &TextureHandle), RADIENT_STATUS_OK);
    const RefCntAutoPtr<IRadientTextureAsset> pTexture{MakeNewRCObj<TestTextureAsset>()("texture://runtime", Uint64{1})};

    enum class InitializationQuery
    {
        LoadStatus,
        GPUStatus,
        RenderView
    };
    for (InitializationQuery Query : {InitializationQuery::LoadStatus, InitializationQuery::GPUStatus, InitializationQuery::RenderView})
    {
        SCOPED_TRACE(static_cast<int>(Query));
        RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
        ASSERT_EQ(CreateMaterial(pDefinition, &pMaterial), RADIENT_STATUS_OK);
        RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurface{pMaterial, IID_RadientSurfaceMaterialAsset};
        ASSERT_NE(pSurface, nullptr);
        switch (Query)
        {
            case InitializationQuery::LoadStatus:
                ASSERT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
                break;
            case InitializationQuery::GPUStatus:
                ASSERT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_OK);
                break;
            case InitializationQuery::RenderView:
                ASSERT_EQ(RadientMaterialAssetManager::GetMaterialView(pMaterial).pMaterial, pMaterial.RawPtr());
                break;
        }
        ShaderData                            Packed{};
        const Uint64                          PackedVersion   = DefinitionImpl.WriteShaderData(*pMaterial, &Packed);
        const Uint64                          MaterialVersion = pMaterial->GetVersion();
        RefCntAutoPtr<IRadientMaterialWriter> pWriter;
        ASSERT_EQ(pMaterial->CreateWriter(&pWriter), RADIENT_STATUS_OK);
        RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{pWriter, IID_RadientSurfaceMaterialWriter};
        ASSERT_NE(pSurfaceWriter, nullptr);
        ASSERT_EQ(pWriter->SetParameter(ValueHandle, 0.75f), RADIENT_STATUS_OK);
        ASSERT_EQ(pSurfaceWriter->SetAlphaCutoff(0.25f), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriter->SetTexture(TextureHandle, 0, pTexture), RADIENT_STATUS_OK);
        ASSERT_EQ(pSurfaceWriter->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT), RADIENT_STATUS_OK);
        ASSERT_EQ(pSurfaceWriter->SetDoubleSided(True), RADIENT_STATUS_OK);

        EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_INVALID_OPERATION);
        EXPECT_EQ(pMaterial->GetVersion(), MaterialVersion);
        EXPECT_FLOAT_EQ(GetParameter<Float32>(*pMaterial, ValueHandle), 0.f);
        EXPECT_FLOAT_EQ(pSurface->GetAlphaCutoff(), 0.5f);
        EXPECT_EQ(pSurface->GetSurfaceMode(), RADIENT_MATERIAL_SURFACE_MODE_OPAQUE);
        EXPECT_FALSE(pSurface->IsDoubleSided());
        RefCntAutoPtr<IRadientTextureAsset> pStoredTexture;
        EXPECT_EQ(pMaterial->GetTexture(TextureHandle, 0, &pStoredTexture), RADIENT_STATUS_OK);
        EXPECT_EQ(pStoredTexture, nullptr);
        EXPECT_EQ(DefinitionImpl.UpdateShaderData(*pMaterial, PackedVersion, &Packed), PackedVersion);
        EXPECT_FLOAT_EQ(Packed.Value, 0.f);
        EXPECT_FLOAT_EQ(Packed.AlphaCutoff, 0.5f);

        // Failed commits retain all assignments. Correct only the unsupported
        // texture assignment; parameter and surface changes must still apply.
        EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_INVALID_OPERATION);
        ASSERT_EQ(pWriter->SetTexture(TextureHandle, 0, nullptr), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);
        EXPECT_EQ(pMaterial->GetVersion(), MaterialVersion + 1);
        EXPECT_FLOAT_EQ(GetParameter<Float32>(*pMaterial, ValueHandle), 0.75f);
        EXPECT_FLOAT_EQ(pSurface->GetAlphaCutoff(), 0.25f);
        EXPECT_EQ(pSurface->GetSurfaceMode(), RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT);
        EXPECT_TRUE(pSurface->IsDoubleSided());
        EXPECT_EQ(DefinitionImpl.UpdateShaderData(*pMaterial, PackedVersion, &Packed), PackedVersion + 1);
        EXPECT_FLOAT_EQ(Packed.Value, 0.75f);
        EXPECT_FLOAT_EQ(Packed.AlphaCutoff, 0.25f);
        EXPECT_EQ(Packed.SurfaceMode, static_cast<Uint32>(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT));
        EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
        EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_OK);
    }
}

TEST(RadientMaterialTest, RevertedSurfaceChangesDoNotAdvanceVersion)
{
    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Name = "Reverted surface transaction definition";

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, pDefinition.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pDefinition, nullptr);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);

    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurfaceMaterial{
        pMaterial, IID_RadientSurfaceMaterialAsset};
    ASSERT_NE(pSurfaceMaterial, nullptr);

    ASSERT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);

    const Uint64                          InitialVersion = pMaterial->GetVersion();
    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{
        pWriter, IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(pSurfaceWriter, nullptr);

    ASSERT_EQ(pSurfaceWriter->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_OPAQUE), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->SetAlphaCutoff(0.25f), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->SetAlphaCutoff(0.5f), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->SetDoubleSided(True), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->SetDoubleSided(False), RADIENT_STATUS_OK);

    EXPECT_EQ(pSurfaceWriter->Commit(), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(pMaterial->GetVersion(), InitialVersion);
    EXPECT_EQ(pSurfaceMaterial->GetSurfaceMode(), RADIENT_MATERIAL_SURFACE_MODE_OPAQUE);
    EXPECT_FLOAT_EQ(pSurfaceMaterial->GetAlphaCutoff(), 0.5f);
    EXPECT_FALSE(pSurfaceMaterial->IsDoubleSided());
}

TEST(RadientMaterialTest, MaterialAndSurfaceInterfacesShareObjectIdentity)
{
    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Name = "Surface material identity definition";

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, pDefinition.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurfaceMaterial{
        pMaterial, IID_RadientSurfaceMaterialAsset};
    ASSERT_NE(pSurfaceMaterial, nullptr);

    RefCntAutoPtr<IObject> pMaterialUnknown{pMaterial, IID_Unknown};
    RefCntAutoPtr<IObject> pSurfaceUnknown{pSurfaceMaterial, IID_Unknown};
    ASSERT_NE(pMaterialUnknown, nullptr);
    ASSERT_NE(pSurfaceUnknown, nullptr);
    EXPECT_EQ(pMaterialUnknown, pSurfaceUnknown);
    EXPECT_EQ(pMaterialUnknown->GetReferenceCounters(),
              pSurfaceUnknown->GetReferenceCounters());

    RefCntAutoPtr<IRadientAsset> pAssetFromMaterial{pMaterial, IID_RadientAsset};
    RefCntAutoPtr<IRadientAsset> pAssetFromSurface{pSurfaceMaterial, IID_RadientAsset};
    ASSERT_NE(pAssetFromMaterial, nullptr);
    ASSERT_NE(pAssetFromSurface, nullptr);
    EXPECT_EQ(pAssetFromMaterial, pAssetFromSurface);
    EXPECT_EQ(pAssetFromMaterial->GetReferenceCounters(),
              pAssetFromSurface->GetReferenceCounters());
    EXPECT_EQ(pAssetFromMaterial->GetReferenceCounters(),
              pMaterialUnknown->GetReferenceCounters());
}

TEST(RadientMaterialTest, NonSurfaceMaterialsDoNotExposeSurfaceInterfaces)
{
    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition = CreateDefinition(nullptr, 0);
    ASSERT_NE(pDefinition, nullptr);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);
    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurfaceMaterial{
        pMaterial, IID_RadientSurfaceMaterialAsset};
    EXPECT_EQ(pSurfaceMaterial, nullptr);

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{
        pWriter, IID_RadientSurfaceMaterialWriter};
    EXPECT_EQ(pSurfaceWriter, nullptr);
}

TEST(RadientMaterialTest, GenericWriterRetainsItsMaterial)
{
    const Float32 DefaultValue = 0.f;
    const Float32 UpdatedValue = 1.f;

    RadientMaterialParameterDesc Parameter{};
    Parameter.Name          = "Value";
    Parameter.Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameter.pDefaultValue = &DefaultValue;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition = CreateDefinition(&Parameter, 1);
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle Handle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &Handle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);
    RefCntWeakPtr<IRadientMaterialAsset> WeakMaterial{pMaterial};

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pWriter, nullptr);

    pMaterial.Release();
    EXPECT_NE(WeakMaterial.Lock(), nullptr);

    ASSERT_EQ(pWriter->SetParameter(Handle, UpdatedValue), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);

    {
        RefCntAutoPtr<IRadientMaterialAsset> pRetainedMaterial = WeakMaterial.Lock();
        ASSERT_NE(pRetainedMaterial, nullptr);
        EXPECT_FLOAT_EQ(GetParameter<Float32>(*pRetainedMaterial, Handle), UpdatedValue);
    }

    pWriter.Release();
    EXPECT_EQ(WeakMaterial.Lock(), nullptr);
}

TEST(RadientMaterialTest, SurfaceWriterRetainsItsMaterial)
{
    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Name = "Retained surface material definition";

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, pDefinition.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pDefinition, nullptr);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);
    RefCntWeakPtr<IRadientMaterialAsset> WeakMaterial{pMaterial};

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{
        pWriter, IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(pSurfaceWriter, nullptr);
    pWriter.Release();

    pMaterial.Release();
    EXPECT_NE(WeakMaterial.Lock(), nullptr);

    ASSERT_EQ(pSurfaceWriter->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->SetAlphaCutoff(0.25f), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->SetDoubleSided(True), RADIENT_STATUS_OK);
    ASSERT_EQ(pSurfaceWriter->Commit(), RADIENT_STATUS_OK);

    {
        RefCntAutoPtr<IRadientMaterialAsset> pRetainedMaterial = WeakMaterial.Lock();
        ASSERT_NE(pRetainedMaterial, nullptr);
        RefCntAutoPtr<IRadientSurfaceMaterialAsset> pRetainedSurfaceMaterial{
            pRetainedMaterial, IID_RadientSurfaceMaterialAsset};
        ASSERT_NE(pRetainedSurfaceMaterial, nullptr);
        EXPECT_EQ(pRetainedSurfaceMaterial->GetSurfaceMode(), RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT);
        EXPECT_FLOAT_EQ(pRetainedSurfaceMaterial->GetAlphaCutoff(), 0.25f);
        EXPECT_TRUE(pRetainedSurfaceMaterial->IsDoubleSided());
    }

    pSurfaceWriter.Release();
    EXPECT_EQ(WeakMaterial.Lock(), nullptr);
}

TEST(RadientMaterialTest, DefinitionPacksMaterialShaderData)
{
    const RadientFloat4          DefaultColor{0.1f, 0.2f, 0.3f, 0.4f};
    const std::array<Float32, 2> DefaultWeights{0.5f, 0.75f};
    const Uint32                 DefaultMode = 7;

    std::array<RadientMaterialParameterDesc, 3> Parameters{};
    Parameters[0].Name          = "Color";
    Parameters[0].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4;
    Parameters[0].pDefaultValue = &DefaultColor;
    Parameters[1].Name          = "Weights";
    Parameters[1].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[1].ArraySize     = static_cast<Uint32>(DefaultWeights.size());
    Parameters[1].pDefaultValue = DefaultWeights.data();
    Parameters[2].Name          = "Mode";
    Parameters[2].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;
    Parameters[2].pDefaultValue = &DefaultMode;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Name           = "Packed material definition";
    DefinitionDesc.pParameters    = Parameters.data();
    DefinitionDesc.ParameterCount = static_cast<Uint32>(Parameters.size());

    std::array<RadientMaterialShaderParameterPacking, 3> Mappings{{
        {1, 4},
        {0, 16},
        {2, 40},
    }};
    RadientMaterialShaderDataLayoutDesc                  ShaderDataLayout{};
    ShaderDataLayout.Size         = 48;
    ShaderDataLayout.pMappings    = Mappings.data();
    ShaderDataLayout.MappingCount = static_cast<Uint32>(Mappings.size());

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, ShaderDataLayout, pDefinition.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pDefinition, nullptr);

    // The definition owns the mappings independently of their source array.
    Mappings = {};

    auto& DefinitionImpl = static_cast<RadientMaterialDefinitionImpl&>(*pDefinition);
    EXPECT_EQ(DefinitionImpl.GetShaderDataSize(), ShaderDataLayout.Size);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);

    std::array<Uint8, 48> ShaderData;
    ShaderData.fill(0xcd);
    DefinitionImpl.WriteShaderData(*pMaterial, ShaderData.data());

    std::array<Uint8, 48> Expected{};
    std::memcpy(Expected.data() + 4, DefaultWeights.data(), sizeof(DefaultWeights));
    std::memcpy(Expected.data() + 16, &DefaultColor, sizeof(DefaultColor));
    std::memcpy(Expected.data() + 40, &DefaultMode, sizeof(DefaultMode));
    EXPECT_EQ(ShaderData, Expected);

    const RadientFloat4            UpdatedColor{0.9f, 0.8f, 0.7f, 0.6f};
    RadientMaterialParameterHandle ColorHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &ColorHandle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(ColorHandle, UpdatedColor), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);

    DefinitionImpl.WriteShaderData(*pMaterial, ShaderData.data());
    std::memcpy(Expected.data() + 16, &UpdatedColor, sizeof(UpdatedColor));
    EXPECT_EQ(ShaderData, Expected);
}

TEST(RadientMaterialTest, IncrementalPackingPreservesUnchangedDataAndUpdatesEveryMapping)
{
    const RadientFloat4                         DefaultColor{0.1f, 0.2f, 0.3f, 0.4f};
    const std::array<Float32, 2>                DefaultWeights{0.5f, 0.75f};
    const Uint32                                FixedValue = 0x12345678u;
    std::array<RadientMaterialParameterDesc, 2> Parameters{};
    Parameters[0].Name          = "Color";
    Parameters[0].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4;
    Parameters[0].pDefaultValue = &DefaultColor;
    Parameters[1].Name          = "Weights";
    Parameters[1].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[1].ArraySize     = static_cast<Uint32>(DefaultWeights.size());
    Parameters[1].pDefaultValue = DefaultWeights.data();

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = Parameters.data();
    DefinitionDesc.ParameterCount = static_cast<Uint32>(Parameters.size());
    const std::array<RadientMaterialShaderParameterPacking, 3> Mappings{{
        {0, 0},
        {1, 24},
        {0, 32},
    }};
    const RadientMaterialShaderDataInitialization              Initialization{&FixedValue, sizeof(FixedValue), 16};
    RadientMaterialShaderDataLayoutDesc                        ShaderDataLayout{};
    ShaderDataLayout.Size                = 64;
    ShaderDataLayout.pMappings           = Mappings.data();
    ShaderDataLayout.MappingCount        = static_cast<Uint32>(Mappings.size());
    ShaderDataLayout.pInitializations    = &Initialization;
    ShaderDataLayout.InitializationCount = 1;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, ShaderDataLayout, &pDefinition), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, &pMaterial), RADIENT_STATUS_OK);
    ASSERT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);

    RadientMaterialDefinitionImpl& DefinitionImpl = static_cast<RadientMaterialDefinitionImpl&>(*pDefinition);
    std::array<Uint8, 64>          ShaderData{};
    Uint64                         PackedVersion = DefinitionImpl.WriteShaderData(*pMaterial, ShaderData.data());
    std::array<Uint8, 64>          Expected{};
    std::memcpy(Expected.data(), &DefaultColor, sizeof(DefaultColor));
    std::memcpy(Expected.data() + 16, &FixedValue, sizeof(FixedValue));
    std::memcpy(Expected.data() + 24, DefaultWeights.data(), sizeof(DefaultWeights));
    std::memcpy(Expected.data() + 32, &DefaultColor, sizeof(DefaultColor));
    ASSERT_EQ(ShaderData, Expected);

    // Updates must leave bytes outside the changed mappings intact, including
    // renderer-owned data stored in otherwise unused space.
    ShaderData[63] = Expected[63]                  = 0xab;
    std::array<Uint8, 64>          OlderShaderData = ShaderData;
    const Uint64                   InitialVersion  = PackedVersion;
    RadientMaterialParameterHandle ColorHandle;
    RadientMaterialParameterHandle WeightsHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &ColorHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->GetParameterHandle(1, &WeightsHandle), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(&pWriter), RADIENT_STATUS_OK);

    const RadientFloat4 UpdatedColor{0.9f, 0.8f, 0.7f, 0.6f};
    ASSERT_EQ(pWriter->SetParameter(ColorHandle, UpdatedColor), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);
    EXPECT_EQ(DefinitionImpl.UpdateShaderData(*pMaterial, PackedVersion, ShaderData.data()), PackedVersion + 1);
    ++PackedVersion;
    std::memcpy(Expected.data(), &UpdatedColor, sizeof(UpdatedColor));
    std::memcpy(Expected.data() + 32, &UpdatedColor, sizeof(UpdatedColor));
    EXPECT_EQ(ShaderData, Expected);

    const std::array<Float32, 2> UpdatedWeights{0.25f, 1.f};
    ASSERT_EQ(pWriter->SetParameter(WeightsHandle, UpdatedWeights.data(), sizeof(UpdatedWeights)), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);
    EXPECT_EQ(DefinitionImpl.UpdateShaderData(*pMaterial, PackedVersion, ShaderData.data()), PackedVersion + 1);
    ++PackedVersion;
    std::memcpy(Expected.data() + 24, UpdatedWeights.data(), sizeof(UpdatedWeights));
    EXPECT_EQ(ShaderData, Expected);

    // A second renderer can catch up from an older version in one update.
    EXPECT_EQ(DefinitionImpl.UpdateShaderData(*pMaterial, InitialVersion, OlderShaderData.data()), PackedVersion);
    EXPECT_EQ(OlderShaderData, Expected);
    EXPECT_EQ(DefinitionImpl.UpdateShaderData(*pMaterial, PackedVersion, ShaderData.data()), PackedVersion);
    EXPECT_EQ(ShaderData, Expected);
    ASSERT_EQ(pWriter->SetParameter(ColorHandle, UpdatedColor), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(DefinitionImpl.UpdateShaderData(*pMaterial, PackedVersion, ShaderData.data()), PackedVersion);
    EXPECT_EQ(ShaderData, Expected);
}

TEST(RadientMaterialTest, InitialPackingReadsOneCommittedVersionDuringRuntimeEdits)
{
    struct ShaderValues
    {
        Uint32  Sequence;
        Uint32  Complement;
        Float32 AlphaCutoff;
    };
    struct PackedSnapshot
    {
        ShaderValues Values{};
        Uint64       Version = 0;
    };
    const Uint32                                DefaultComplement = ~Uint32{0};
    std::array<RadientMaterialParameterDesc, 2> Parameters{};
    Parameters[0].Name          = "Sequence";
    Parameters[0].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;
    Parameters[1].Name          = "Complement";
    Parameters[1].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;
    Parameters[1].pDefaultValue = &DefaultComplement;
    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = Parameters.data();
    DefinitionDesc.ParameterCount = static_cast<Uint32>(Parameters.size());
    const std::array<RadientMaterialShaderParameterPacking, 2> Mappings{{
        {0, offsetof(ShaderValues, Sequence)},
        {1, offsetof(ShaderValues, Complement)},
    }};
    RadientSurfaceMaterialShaderParameterPacking               SurfacePacking{};
    SurfacePacking.AlphaCutoffOffset = offsetof(ShaderValues, AlphaCutoff);
    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{sizeof(ShaderValues), Mappings.data(), static_cast<Uint32>(Mappings.size())};
    ShaderDataLayout.pSurfacePacking = &SurfacePacking;
    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, ShaderDataLayout, &pDefinition), RADIENT_STATUS_OK);
    RadientMaterialDefinitionImpl&       DefinitionImpl = static_cast<RadientMaterialDefinitionImpl&>(*pDefinition);
    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, &pMaterial), RADIENT_STATUS_OK);
    ASSERT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
    RadientMaterialParameterHandle SequenceHandle;
    RadientMaterialParameterHandle ComplementHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &SequenceHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->GetParameterHandle(1, &ComplementHandle), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(&pWriter), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{
        pWriter, IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(pSurfaceWriter, nullptr);

    // Only initial packing runs on the worker. Public edits stay on this thread,
    // and the worker owns every destination buffer until it has been joined.
    // Generic parameters, surface state, and their version must be read together.
    std::vector<PackedSnapshot> Snapshots;
    std::atomic<bool>           Stop{false};
    Threading::Signal           StartSignal;
    std::thread                 Worker{[&] {
        StartSignal.Wait();
        do
        {
            PackedSnapshot Snapshot;
            Snapshot.Version = DefinitionImpl.WriteShaderData(*pMaterial, &Snapshot.Values);
            Snapshots.push_back(Snapshot);
        } while (!Stop.load(std::memory_order_acquire));
    }};
    StartSignal.Trigger();
    constexpr Uint32 CommitCount = 256;
    for (Uint32 Sequence = 1; Sequence <= CommitCount; ++Sequence)
    {
        EXPECT_EQ(pWriter->SetParameter(SequenceHandle, Sequence), RADIENT_STATUS_OK);
        EXPECT_EQ(pWriter->SetParameter(ComplementHandle, ~Sequence), RADIENT_STATUS_OK);
        EXPECT_EQ(pSurfaceWriter->SetAlphaCutoff(0.5f + static_cast<Float32>(Sequence) / 1024.f), RADIENT_STATUS_OK);
        EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);
    }
    Stop.store(true, std::memory_order_release);
    Worker.join();

    ASSERT_FALSE(Snapshots.empty());
    for (const PackedSnapshot& Snapshot : Snapshots)
    {
        EXPECT_EQ(Snapshot.Values.Complement, ~Snapshot.Values.Sequence);
        EXPECT_FLOAT_EQ(Snapshot.Values.AlphaCutoff, 0.5f + static_cast<Float32>(Snapshot.Values.Sequence) / 1024.f);
        EXPECT_EQ(Snapshot.Version, Uint64{Snapshot.Values.Sequence} + 1);
        EXPECT_LE(Snapshot.Values.Sequence, CommitCount);
    }
    ShaderValues FinalValues{};
    EXPECT_EQ(DefinitionImpl.WriteShaderData(*pMaterial, &FinalValues), Uint64{CommitCount} + 1);
    EXPECT_EQ(FinalValues.Sequence, CommitCount);
    EXPECT_EQ(FinalValues.Complement, ~CommitCount);
    EXPECT_FLOAT_EQ(FinalValues.AlphaCutoff, 0.5f + static_cast<Float32>(CommitCount) / 1024.f);
}

TEST(RadientMaterialTest, DefinitionOwnsAndAppliesShaderDataInitializations)
{
    const Uint32 DefaultValue = 0x12345678u;

    RadientMaterialParameterDesc Parameter{};
    Parameter.Name          = "Value";
    Parameter.Type          = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;
    Parameter.pDefaultValue = &DefaultValue;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Name           = "Shader data initialization test";
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;

    std::array<Uint8, 4>                                   FixedBytes{0x11, 0x22, 0x33, 0x44};
    std::array<Uint8, 2>                                   OverlappingBytes{0xaa, 0xbb};
    Uint32                                                 OverriddenValue = 0xffffffffu;
    std::array<RadientMaterialShaderDataInitialization, 3> Initializations{{
        {FixedBytes.data(), static_cast<Uint32>(FixedBytes.size()), 2},
        {OverlappingBytes.data(), static_cast<Uint32>(OverlappingBytes.size()), 4},
        {&OverriddenValue, static_cast<Uint32>(sizeof(OverriddenValue)), 8},
    }};
    const RadientMaterialShaderParameterPacking            Mapping{0, 8};

    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{};
    ShaderDataLayout.Size                = 16;
    ShaderDataLayout.pMappings           = &Mapping;
    ShaderDataLayout.MappingCount        = 1;
    ShaderDataLayout.pInitializations    = Initializations.data();
    ShaderDataLayout.InitializationCount = static_cast<Uint32>(Initializations.size());

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, ShaderDataLayout, pDefinition.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pDefinition, nullptr);

    // The definition owns initialization bytes independently of their sources.
    FixedBytes.fill(0);
    OverlappingBytes.fill(0);
    OverriddenValue = 0;
    Initializations = {};

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);

    std::array<Uint8, 16> ShaderData;
    ShaderData.fill(0xcd);
    static_cast<RadientMaterialDefinitionImpl&>(*pDefinition).WriteShaderData(*pMaterial, ShaderData.data());

    std::array<Uint8, 16> Expected{};
    Expected[2] = 0x11;
    Expected[3] = 0x22;
    Expected[4] = 0xaa;
    Expected[5] = 0xbb;
    std::memcpy(Expected.data() + Mapping.Offset, &DefaultValue, sizeof(DefaultValue));
    EXPECT_EQ(ShaderData, Expected);
}

TEST(RadientMaterialTest, DefinitionPacksShaderInitializationsAfterStrings)
{
    // A texture parameter has no default-value bytes to provide spare alignment
    // padding. Null name/URI and parameter name "ab" exposed the original overrun.
    RadientMaterialParameterDesc Parameter{};
    Parameter.Name = "ab";
    Parameter.Type = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;

    // Exercise every string-length remainder modulo the initialization alignment,
    // including the distinct handling of null and empty strings.
    const std::array<const char*, 5> Strings{nullptr, "", "a", "ab", "abc"};
    for (const char* Name : Strings)
    {
        for (const char* URI : Strings)
        {
            SCOPED_TRACE(testing::Message() << "Name: " << (Name != nullptr ? Name : "<null>")
                                            << "; URI: " << (URI != nullptr ? URI : "<null>"));

            RadientComputeMaterialDefinitionDesc DefinitionDesc{};
            DefinitionDesc.Name           = Name;
            DefinitionDesc.Reference.URI  = URI;
            DefinitionDesc.pParameters    = &Parameter;
            DefinitionDesc.ParameterCount = 1;

            constexpr Uint32                              ExpectedValue = 0x12345678u;
            Uint32                                        InitialValue  = ExpectedValue;
            const RadientMaterialShaderDataInitialization Initialization{&InitialValue, sizeof(InitialValue), 0};
            RadientMaterialShaderDataLayoutDesc           ShaderDataLayout{};
            ShaderDataLayout.Size                = sizeof(InitialValue);
            ShaderDataLayout.pInitializations    = &Initialization;
            ShaderDataLayout.InitializationCount = 1;

            RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
            ASSERT_EQ(CreateDefinition(DefinitionDesc, ShaderDataLayout, &pDefinition), RADIENT_STATUS_OK);
            ASSERT_NE(pDefinition, nullptr);
            EXPECT_STREQ(pDefinition->GetDesc().Name, Name != nullptr ? Name : "");
            EXPECT_STREQ(pDefinition->GetReference().URI, URI);
            EXPECT_STREQ(pDefinition->GetParameterDesc(0).Name, "ab");

            InitialValue = 0;
            RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
            ASSERT_EQ(CreateMaterial(pDefinition, &pMaterial), RADIENT_STATUS_OK);
            ASSERT_NE(pMaterial, nullptr);

            Uint32 ShaderData = 0;
            static_cast<RadientMaterialDefinitionImpl&>(*pDefinition).WriteShaderData(*pMaterial, &ShaderData);
            EXPECT_EQ(ShaderData, ExpectedValue);
        }
    }
}

TEST(RadientMaterialTest, DefinitionPacksTextureShaderData)
{
    const Int32                                 DefaultUVSelector = 0;
    const std::array<Float32, 4>                DefaultUVTransform{1.f, 0.f, 0.f, 1.f};
    const RadientFloat2                         DefaultUVBias{0.25f, 0.5f};
    const RADIENT_MATERIAL_TEXTURE_ADDRESS_MODE DefaultWrap = RADIENT_MATERIAL_TEXTURE_ADDRESS_MODE_WRAP;

    std::array<RadientMaterialParameterDesc, 6> Parameters{};
    Parameters[0].Name          = "Texture";
    Parameters[0].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameters[1].Name          = "UVSelector";
    Parameters[1].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_INT;
    Parameters[1].pDefaultValue = &DefaultUVSelector;
    Parameters[2].Name          = "UVTransform";
    Parameters[2].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT2X2;
    Parameters[2].pDefaultValue = DefaultUVTransform.data();
    Parameters[3].Name          = "UVBias";
    Parameters[3].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT2;
    Parameters[3].pDefaultValue = &DefaultUVBias;
    Parameters[4].Name          = "WrapU";
    Parameters[4].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;
    Parameters[4].pDefaultValue = &DefaultWrap;
    Parameters[5].Name          = "WrapV";
    Parameters[5].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;
    Parameters[5].pDefaultValue = &DefaultWrap;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Name           = "Texture shader packing test";
    DefinitionDesc.pParameters    = Parameters.data();
    DefinitionDesc.ParameterCount = static_cast<Uint32>(Parameters.size());

    static constexpr Uint32                                    TextureOffset = 16;
    const std::array<RadientMaterialShaderParameterPacking, 2> Mappings{{
        {2, TextureOffset + offsetof(GLTF::Material::TextureShaderAttribs, UVScaleAndRotation)},
        {3, TextureOffset + offsetof(GLTF::Material::TextureShaderAttribs, UBias)},
    }};
    const RadientMaterialShaderTexturePacking                  TexturePacking{0, 1, 4, 5, TextureOffset};

    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{};
    ShaderDataLayout.Size =
        TextureOffset + static_cast<Uint32>(sizeof(GLTF::Material::TextureShaderAttribs)) + 16;
    ShaderDataLayout.pMappings           = Mappings.data();
    ShaderDataLayout.MappingCount        = static_cast<Uint32>(Mappings.size());
    ShaderDataLayout.pTexturePackings    = &TexturePacking;
    ShaderDataLayout.TexturePackingCount = 1;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, ShaderDataLayout, pDefinition.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pDefinition, nullptr);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);

    RadientMaterialDefinitionImpl& DefinitionImpl = static_cast<RadientMaterialDefinitionImpl&>(*pDefinition);
    std::vector<Uint8>             ShaderData(ShaderDataLayout.Size, 0xcd);

    GLTF::Material::TextureShaderAttribs Expected{};
    Expected.SetUVSelector(DefaultUVSelector);
    Expected.SetWrapUMode(TEXTURE_ADDRESS_WRAP);
    Expected.SetWrapVMode(TEXTURE_ADDRESS_WRAP);
    Expected.UBias = DefaultUVBias.x;
    Expected.VBias = DefaultUVBias.y;
    std::memcpy(&Expected.UVScaleAndRotation, DefaultUVTransform.data(), sizeof(Expected.UVScaleAndRotation));
    Expected.AtlasUVScaleAndBias = float4{};

    Uint64 PackedVersion = DefinitionImpl.WriteShaderData(*pMaterial, ShaderData.data());
    EXPECT_EQ(std::memcmp(ShaderData.data() + TextureOffset, &Expected, sizeof(Expected)), 0);

    // The texture bindings and atlas allocation do not change when editing UVs.
    // Seed their packed data so an accidental full rewrite would be detected.
    Expected.SetMipLevelCount(3);
    Expected.AtlasUVScaleAndBias = float4{0.25f, 0.5f, 0.125f, 0.25f};
    Expected.TextureSlice        = 2.f;
    std::memcpy(ShaderData.data() + TextureOffset, &Expected, sizeof(Expected));
    ASSERT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);

    RadientMaterialParameterHandle UVSelectorHandle;
    RadientMaterialParameterHandle WrapUHandle;
    RadientMaterialParameterHandle WrapVHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(1, &UVSelectorHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->GetParameterHandle(4, &WrapUHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->GetParameterHandle(5, &WrapVHandle), RADIENT_STATUS_OK);

    const Int32                                 UpdatedUVSelector = 1;
    const RADIENT_MATERIAL_TEXTURE_ADDRESS_MODE UpdatedWrapU      = RADIENT_MATERIAL_TEXTURE_ADDRESS_MODE_CLAMP;
    RefCntAutoPtr<IRadientMaterialWriter>       pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(UVSelectorHandle, UpdatedUVSelector), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(WrapUHandle, UpdatedWrapU), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);

    Expected.SetUVSelector(UpdatedUVSelector);
    Expected.SetWrapUMode(TEXTURE_ADDRESS_CLAMP);
    EXPECT_EQ(DefinitionImpl.UpdateShaderData(*pMaterial, PackedVersion, ShaderData.data()), PackedVersion + 1);
    ++PackedVersion;
    EXPECT_EQ(std::memcmp(ShaderData.data() + TextureOffset, &Expected, sizeof(Expected)), 0);

    const RADIENT_MATERIAL_TEXTURE_ADDRESS_MODE RestoredWrapU = RADIENT_MATERIAL_TEXTURE_ADDRESS_MODE_WRAP;
    const RADIENT_MATERIAL_TEXTURE_ADDRESS_MODE UpdatedWrapV  = RADIENT_MATERIAL_TEXTURE_ADDRESS_MODE_CLAMP;
    pWriter.Release();
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(WrapUHandle, RestoredWrapU), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(WrapVHandle, UpdatedWrapV), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);

    Expected.SetWrapUMode(TEXTURE_ADDRESS_WRAP);
    Expected.SetWrapVMode(TEXTURE_ADDRESS_CLAMP);
    EXPECT_EQ(DefinitionImpl.UpdateShaderData(*pMaterial, PackedVersion, ShaderData.data()), PackedVersion + 1);
    ++PackedVersion;
    EXPECT_EQ(std::memcmp(ShaderData.data() + TextureOffset, &Expected, sizeof(Expected)), 0);

    RadientMaterialParameterHandle UVTransformHandle;
    RadientMaterialParameterHandle UVBiasHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(2, &UVTransformHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->GetParameterHandle(3, &UVBiasHandle), RADIENT_STATUS_OK);
    const std::array<Float32, 4> UpdatedUVTransform{0.f, -2.f, 3.f, 0.f};
    const RadientFloat2          UpdatedUVBias{-0.5f, 0.75f};
    ASSERT_EQ(pWriter->SetParameter(UVTransformHandle, UpdatedUVTransform.data(), sizeof(UpdatedUVTransform)), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(UVBiasHandle, UpdatedUVBias), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);
    EXPECT_EQ(DefinitionImpl.UpdateShaderData(*pMaterial, PackedVersion, ShaderData.data()), PackedVersion + 1);
    std::memcpy(&Expected.UVScaleAndRotation, UpdatedUVTransform.data(), sizeof(Expected.UVScaleAndRotation));
    Expected.UBias = UpdatedUVBias.x;
    Expected.VBias = UpdatedUVBias.y;
    EXPECT_EQ(std::memcmp(ShaderData.data() + TextureOffset, &Expected, sizeof(Expected)), 0);
}

TEST_P(RadientMaterialShaderParameterPackingTest, PacksParameter)
{
    const ShaderParameterPackingTestParam& Param = GetParam();

    std::vector<Uint8> DefaultData(Param.Size, 0);
    std::vector<Uint8> UpdatedData(Param.Size, 0);
    if (Param.Type == RADIENT_MATERIAL_PARAMETER_TYPE_BOOL)
    {
        UpdatedData[0] = 1;
    }
    else
    {
        static constexpr Uint32 ComponentSize = static_cast<Uint32>(sizeof(Uint32));
        ASSERT_EQ(Param.Size % ComponentSize, 0u);
        for (Uint32 Component = 0; Component < Param.Size / ComponentSize; ++Component)
        {
            const Uint32 DefaultValue = 0x3e800000u + Component;
            const Uint32 UpdatedValue = 0x3f000000u + Component;
            std::memcpy(DefaultData.data() + Component * ComponentSize, &DefaultValue, sizeof(DefaultValue));
            std::memcpy(UpdatedData.data() + Component * ComponentSize, &UpdatedValue, sizeof(UpdatedValue));
        }
    }

    RadientMaterialParameterDesc Parameter{};
    Parameter.Name          = "Value";
    Parameter.Type          = Param.Type;
    Parameter.pDefaultValue = DefaultData.data();

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Name           = "Parameter packing test";
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;

    static constexpr Uint32                        DestinationOffset = 4;
    const RadientMaterialShaderParameterPacking    Packing{0, DestinationOffset};
    const RadientMaterialShaderDataLayoutDesc      ShaderDataLayout{DestinationOffset + Param.Size + 4, &Packing, 1};
    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, ShaderDataLayout, pDefinition.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pDefinition, nullptr);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);

    auto& DefinitionImpl = static_cast<RadientMaterialDefinitionImpl&>(*pDefinition);
    EXPECT_EQ(DefinitionImpl.GetShaderDataSize(), ShaderDataLayout.Size);

    std::vector<Uint8> ShaderData(ShaderDataLayout.Size, 0xcd);
    std::vector<Uint8> Expected(ShaderDataLayout.Size, 0);
    std::memcpy(Expected.data() + DestinationOffset, DefaultData.data(), DefaultData.size());
    const Uint64 PackedVersion = DefinitionImpl.WriteShaderData(*pMaterial, ShaderData.data());
    EXPECT_EQ(ShaderData, Expected);

    RadientMaterialParameterHandle Handle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &Handle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(Handle, UpdatedData.data(), Param.Size), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);

    std::memcpy(Expected.data() + DestinationOffset, UpdatedData.data(), UpdatedData.size());
    EXPECT_EQ(DefinitionImpl.UpdateShaderData(*pMaterial, PackedVersion, ShaderData.data()), PackedVersion + 1);
    EXPECT_EQ(ShaderData, Expected);
}

INSTANTIATE_TEST_SUITE_P(
    ParameterTypes,
    RadientMaterialShaderParameterPackingTest,
    testing::Values(
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_BOOL, static_cast<Uint32>(sizeof(Bool)), "Bool"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_INT, static_cast<Uint32>(sizeof(Int32)), "Int"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_INT2, static_cast<Uint32>(sizeof(Int32) * 2), "Int2"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_INT3, static_cast<Uint32>(sizeof(Int32) * 3), "Int3"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_INT4, static_cast<Uint32>(sizeof(Int32) * 4), "Int4"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_UINT, static_cast<Uint32>(sizeof(Uint32)), "Uint"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_UINT2, static_cast<Uint32>(sizeof(Uint32) * 2), "Uint2"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_UINT3, static_cast<Uint32>(sizeof(Uint32) * 3), "Uint3"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_UINT4, static_cast<Uint32>(sizeof(Uint32) * 4), "Uint4"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT, static_cast<Uint32>(sizeof(Float32)), "Float"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT2, static_cast<Uint32>(sizeof(Float32) * 2), "Float2"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT3, static_cast<Uint32>(sizeof(Float32) * 3), "Float3"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4, static_cast<Uint32>(sizeof(Float32) * 4), "Float4"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT2X2, static_cast<Uint32>(sizeof(Float32) * 4), "Float2x2"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT3X3, static_cast<Uint32>(sizeof(Float32) * 9), "Float3x3"},
        ShaderParameterPackingTestParam{RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4X4, static_cast<Uint32>(sizeof(Float32) * 16), "Float4x4"}),
    [](const testing::TestParamInfo<ShaderParameterPackingTestParam>& Info) {
        return Info.param.Name;
    });

TEST(RadientMaterialTest, EmptyShaderDataLayoutWritesNoData)
{
    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition = CreateDefinition(nullptr, 0);
    ASSERT_NE(pDefinition, nullptr);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    auto& DefinitionImpl = static_cast<RadientMaterialDefinitionImpl&>(*pDefinition);
    EXPECT_EQ(DefinitionImpl.GetShaderDataSize(), 0u);
    DefinitionImpl.WriteShaderData(*pMaterial, nullptr);
}

TEST(RadientMaterialTest, RejectsMissingShaderDataMappings)
{
    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    ExpectInvalidShaderDataLayout(DefinitionDesc, {4, nullptr, 1}, "mappings, but pMappings is null");
}

TEST(RadientMaterialTest, RejectsMissingShaderTexturePackings)
{
    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    RadientMaterialShaderDataLayoutDesc  ShaderDataLayout{};
    ShaderDataLayout.Size                = static_cast<Uint32>(sizeof(GLTF::Material::TextureShaderAttribs));
    ShaderDataLayout.TexturePackingCount = 1;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout, "texture packings, but pTexturePackings is null");
}

TEST(RadientMaterialTest, RejectsInvalidShaderDataParameterIndex)
{
    RadientComputeMaterialDefinitionDesc        DefinitionDesc{};
    const RadientMaterialShaderParameterPacking Mapping{0, 0};
    ExpectInvalidShaderDataLayout(DefinitionDesc, {4, &Mapping, 1}, "references parameter index 0");
}

TEST(RadientMaterialTest, RejectsTextureShaderDataMapping)
{
    RadientMaterialParameterDesc Parameter{};
    Parameter.Name = "Texture";
    Parameter.Type = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;

    const RadientMaterialShaderParameterPacking Mapping{0, 0};
    ExpectInvalidShaderDataLayout(DefinitionDesc, {4, &Mapping, 1}, "references texture parameter 'Texture'");
}

TEST(RadientMaterialTest, RejectsIncompatibleShaderTexturePackingParameters)
{
    std::array<RadientMaterialParameterDesc, 4> Parameters{};
    Parameters[0].Name = "Texture";
    Parameters[0].Type = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameters[1].Name = "UVSelector";
    Parameters[1].Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[2].Name = "WrapU";
    Parameters[2].Type = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;
    Parameters[3].Name = "WrapV";
    Parameters[3].Type = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = Parameters.data();
    DefinitionDesc.ParameterCount = static_cast<Uint32>(Parameters.size());

    const RadientMaterialShaderTexturePacking TexturePacking{0, 1, 2, 3, 0};
    RadientMaterialShaderDataLayoutDesc       ShaderDataLayout{};
    ShaderDataLayout.Size                = static_cast<Uint32>(sizeof(GLTF::Material::TextureShaderAttribs));
    ShaderDataLayout.pTexturePackings    = &TexturePacking;
    ShaderDataLayout.TexturePackingCount = 1;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "UV selector parameter 'UVSelector' has an incompatible type or array size");
}

TEST(RadientMaterialTest, RejectsMissingShaderDataInitializations)
{
    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    RadientMaterialShaderDataLayoutDesc  ShaderDataLayout{};
    ShaderDataLayout.Size                = 4;
    ShaderDataLayout.InitializationCount = 1;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "initializations, but pInitializations is null");
}

TEST(RadientMaterialTest, RejectsNullShaderDataInitialization)
{
    const RadientMaterialShaderDataInitialization Initialization{nullptr, 4, 0};

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    RadientMaterialShaderDataLayoutDesc  ShaderDataLayout{};
    ShaderDataLayout.Size                = 4;
    ShaderDataLayout.pInitializations    = &Initialization;
    ShaderDataLayout.InitializationCount = 1;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "initialization 0 has null data");
}

TEST(RadientMaterialTest, RejectsZeroSizeShaderDataInitialization)
{
    const Uint32                                  Value = 1;
    const RadientMaterialShaderDataInitialization Initialization{&Value, 0, 0};

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    RadientMaterialShaderDataLayoutDesc  ShaderDataLayout{};
    ShaderDataLayout.Size                = 4;
    ShaderDataLayout.pInitializations    = &Initialization;
    ShaderDataLayout.InitializationCount = 1;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "initialization 0 has zero size");
}

TEST(RadientMaterialTest, RejectsOutOfBoundsShaderDataInitialization)
{
    const Uint32                                  Value = 1;
    const RadientMaterialShaderDataInitialization Initialization{&Value, 4, 2};

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    RadientMaterialShaderDataLayoutDesc  ShaderDataLayout{};
    ShaderDataLayout.Size                = 4;
    ShaderDataLayout.pInitializations    = &Initialization;
    ShaderDataLayout.InitializationCount = 1;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "exceeds the shader data size 4");
}

TEST(RadientMaterialTest, RejectsOutOfBoundsShaderTexturePacking)
{
    std::array<RadientMaterialParameterDesc, 4> Parameters{};
    Parameters[0].Name = "Texture";
    Parameters[0].Type = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameters[1].Name = "UVSelector";
    Parameters[1].Type = RADIENT_MATERIAL_PARAMETER_TYPE_INT;
    Parameters[2].Name = "WrapU";
    Parameters[2].Type = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;
    Parameters[3].Name = "WrapV";
    Parameters[3].Type = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = Parameters.data();
    DefinitionDesc.ParameterCount = static_cast<Uint32>(Parameters.size());

    const RadientMaterialShaderTexturePacking TexturePacking{0, 1, 2, 3, 4};
    RadientMaterialShaderDataLayoutDesc       ShaderDataLayout{};
    ShaderDataLayout.Size                = static_cast<Uint32>(sizeof(GLTF::Material::TextureShaderAttribs));
    ShaderDataLayout.pTexturePackings    = &TexturePacking;
    ShaderDataLayout.TexturePackingCount = 1;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "exceeds the shader data size");
}

TEST(RadientMaterialTest, RejectsOutOfBoundsShaderDataMapping)
{
    RadientMaterialParameterDesc Parameter{};
    Parameter.Name = "Value";
    Parameter.Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;

    const RadientMaterialShaderParameterPacking Mapping{0, 4};
    ExpectInvalidShaderDataLayout(DefinitionDesc, {16, &Mapping, 1}, "exceeds the shader data size 16");
}

TEST(RadientMaterialTest, RejectsOverlappingShaderDataMappings)
{
    std::array<RadientMaterialParameterDesc, 2> Parameters{};
    Parameters[0].Name = "First";
    Parameters[0].Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4;
    Parameters[1].Name = "Second";
    Parameters[1].Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT2;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = Parameters.data();
    DefinitionDesc.ParameterCount = static_cast<Uint32>(Parameters.size());

    const std::array<RadientMaterialShaderParameterPacking, 2> Mappings{{
        {0, 0},
        {1, 12},
    }};
    ExpectInvalidShaderDataLayout(DefinitionDesc, {20, Mappings.data(), static_cast<Uint32>(Mappings.size())},
                                  "parameter 'First' and parameter 'Second' overlap");
}

TEST(RadientMaterialTest, RejectsShaderParameterOverlappingTextureAtlasData)
{
    std::array<RadientMaterialParameterDesc, 5> Parameters{};
    Parameters[0].Name = "Texture";
    Parameters[0].Type = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameters[1].Name = "UVSelector";
    Parameters[1].Type = RADIENT_MATERIAL_PARAMETER_TYPE_INT;
    Parameters[2].Name = "WrapU";
    Parameters[2].Type = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;
    Parameters[3].Name = "WrapV";
    Parameters[3].Type = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;
    Parameters[4].Name = "Value";
    Parameters[4].Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = Parameters.data();
    DefinitionDesc.ParameterCount = static_cast<Uint32>(Parameters.size());

    const RadientMaterialShaderParameterPacking Mapping{
        4,
        static_cast<Uint32>(offsetof(GLTF::Material::TextureShaderAttribs, AtlasUVScaleAndBias))};
    const RadientMaterialShaderTexturePacking TexturePacking{0, 1, 2, 3, 0};

    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{};
    ShaderDataLayout.Size                = static_cast<Uint32>(sizeof(GLTF::Material::TextureShaderAttribs));
    ShaderDataLayout.pMappings           = &Mapping;
    ShaderDataLayout.MappingCount        = 1;
    ShaderDataLayout.pTexturePackings    = &TexturePacking;
    ShaderDataLayout.TexturePackingCount = 1;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "parameter 'Value' and texture parameter 'Texture' atlas data overlap");
}

TEST(RadientMaterialTest, ValidatesTextureTransformPacking)
{
    std::array<RadientMaterialParameterDesc, 6> Parameters{};
    Parameters[0].Name = "Texture";
    Parameters[0].Type = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameters[1].Name = "UVSelector";
    Parameters[1].Type = RADIENT_MATERIAL_PARAMETER_TYPE_INT;
    Parameters[2].Name = "Wrap";
    Parameters[2].Type = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;
    Parameters[3].Name = "UVScale";
    Parameters[3].Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT2;
    Parameters[4].Name = "UVRotation";
    Parameters[4].Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[5].Name = "UVMatrix";
    Parameters[5].Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT2X2;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = Parameters.data();
    DefinitionDesc.ParameterCount = static_cast<Uint32>(Parameters.size());

    RadientMaterialShaderTexturePacking TexturePacking{0, 1, 2, 2, 0, 3, 4};
    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{};
    ShaderDataLayout.Size                = static_cast<Uint32>(sizeof(GLTF::Material::TextureShaderAttribs));
    ShaderDataLayout.pTexturePackings    = &TexturePacking;
    ShaderDataLayout.TexturePackingCount = 1;
    EXPECT_EQ(RadientMaterialDetail::ValidateMaterialShaderDataLayout(DefinitionDesc, ShaderDataLayout), RADIENT_STATUS_OK);

    // Both components must be present and have their declared scalar/vector types.
    TexturePacking.UVRotationParameterIndex = ~Uint32{0};
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout, "references UV rotation parameter index");
    TexturePacking.UVRotationParameterIndex = 4;
    TexturePacking.UVScaleParameterIndex    = ~Uint32{0};
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout, "references UV scale parameter index");
    TexturePacking.UVScaleParameterIndex = 3;

    Parameters[3].Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout, "UV scale parameter 'UVScale' has an incompatible type");
    Parameters[3].Type      = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT2;
    Parameters[4].ArraySize = 2;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout, "UV rotation parameter 'UVRotation' has an incompatible type or array size");
    Parameters[4].ArraySize = 1;

    // A derived transform and a directly packed matrix cannot own the same bytes.
    const RadientMaterialShaderParameterPacking Mapping{
        5, static_cast<Uint32>(offsetof(GLTF::Material::TextureShaderAttribs, UVScaleAndRotation))};
    ShaderDataLayout.pMappings    = &Mapping;
    ShaderDataLayout.MappingCount = 1;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "parameter 'UVMatrix' and texture parameter 'Texture' UV transform overlap");

    // Custom definitions can continue to pack a matrix when component packing is absent.
    TexturePacking.UVScaleParameterIndex    = ~Uint32{0};
    TexturePacking.UVRotationParameterIndex = ~Uint32{0};
    EXPECT_EQ(RadientMaterialDetail::ValidateMaterialShaderDataLayout(DefinitionDesc, ShaderDataLayout), RADIENT_STATUS_OK);
}

TEST(RadientMaterialTest, RejectsOverlappingShaderTexturePackings)
{
    std::array<RadientMaterialParameterDesc, 5> Parameters{};
    Parameters[0].Name = "TextureA";
    Parameters[0].Type = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameters[1].Name = "TextureB";
    Parameters[1].Type = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameters[2].Name = "UVSelector";
    Parameters[2].Type = RADIENT_MATERIAL_PARAMETER_TYPE_INT;
    Parameters[3].Name = "WrapU";
    Parameters[3].Type = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;
    Parameters[4].Name = "WrapV";
    Parameters[4].Type = RADIENT_MATERIAL_PARAMETER_TYPE_UINT;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = Parameters.data();
    DefinitionDesc.ParameterCount = static_cast<Uint32>(Parameters.size());

    const std::array<RadientMaterialShaderTexturePacking, 2> TexturePackings{{
        {0, 2, 3, 4, 0},
        {1, 2, 3, 4, 0},
    }};

    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{};
    ShaderDataLayout.Size                = static_cast<Uint32>(sizeof(GLTF::Material::TextureShaderAttribs));
    ShaderDataLayout.pTexturePackings    = TexturePackings.data();
    ShaderDataLayout.TexturePackingCount = static_cast<Uint32>(TexturePackings.size());
    ExpectInvalidShaderDataLayout(
        DefinitionDesc,
        ShaderDataLayout,
        "texture parameter 'TextureA' packed properties and texture parameter 'TextureB' packed properties overlap");
}

TEST(RadientMaterialTest, DefinitionAssetReportsLoadedStatus)
{
    RadientComputeMaterialDefinitionDesc           DefinitionDesc{};
    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, pDefinition.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pDefinition, nullptr);
    EXPECT_EQ(GetRadientAssetLoadStatus(pDefinition), RADIENT_STATUS_OK);
}

TEST(RadientMaterialTest, EmptyDefinitionSupportsMaterialLifecycleAndIdentity)
{
    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition = CreateDefinition(nullptr, 0);
    ASSERT_NE(pDefinition, nullptr);
    EXPECT_EQ(pDefinition->GetParameterCount(), 0u);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);
    EXPECT_GT(pMaterial->GetVersion(), 0u);

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pWriter, nullptr);
    EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_NO_CHANGE);

    RefCntAutoPtr<IRadientMaterialAsset> pSecondMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pSecondMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pSecondMaterial, nullptr);
    EXPECT_NE(pSecondMaterial, pMaterial);
    EXPECT_EQ(pSecondMaterial->GetDefinition(), pDefinition);
    EXPECT_GT(pSecondMaterial->GetVersion(), 0u);

    pWriter.Release();
    ASSERT_EQ(pSecondMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pWriter, nullptr);
    EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_NO_CHANGE);
}

TEST(RadientMaterialTest, FindsParametersByNameRegardlessOfDeclarationOrder)
{
    std::array<RadientMaterialParameterDesc, 3> Parameters{};
    Parameters[0].Name = "Zeta";
    Parameters[0].Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[1].Name = "Alpha";
    Parameters[1].Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[2].Name = "Middle";
    Parameters[2].Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateDefinition(Parameters.data(), static_cast<Uint32>(Parameters.size()));
    ASSERT_NE(pDefinition, nullptr);

    for (Uint32 Index = 0; Index < static_cast<Uint32>(Parameters.size()); ++Index)
    {
        RadientMaterialParameterHandle Handle;
        EXPECT_EQ(pDefinition->FindParameter(Parameters[Index].Name, &Handle), RADIENT_STATUS_OK);
        EXPECT_EQ(Handle.Index, Index);
    }

    RadientMaterialParameterHandle MissingHandle;
    EXPECT_EQ(pDefinition->FindParameter("Missing", &MissingHandle), RADIENT_STATUS_NOT_FOUND);
    EXPECT_FALSE(MissingHandle);
}

TEST(RadientMaterialTest, WriterUpdatesSharedMaterial)
{
    const RadientFloat4                 DefaultColor{1.f, 1.f, 1.f, 1.f};
    RefCntAutoPtr<IRadientTextureAsset> pDefaultTexture = MakeTestTextureAsset("texture://default");
    RefCntAutoPtr<IRadientTextureAsset> pUpdatedTexture = MakeTestTextureAsset("texture://updated");

    std::array<RadientMaterialParameterDesc, 2> Parameters{};
    Parameters[0].Name            = "BaseColor";
    Parameters[0].Type            = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4;
    Parameters[0].pDefaultValue   = &DefaultColor;
    Parameters[1].Name            = "BaseColorTexture";
    Parameters[1].Type            = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameters[1].pDefaultTexture = pDefaultTexture;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateDefinition(Parameters.data(), static_cast<Uint32>(Parameters.size()));
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle ColorHandle;
    RadientMaterialParameterHandle TextureHandle;
    ASSERT_EQ(pDefinition->FindParameter("BaseColor", &ColorHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->FindParameter("BaseColorTexture", &TextureHandle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);
    EXPECT_EQ(pMaterial->GetDefinition(), pDefinition);

    RefCntAutoPtr<IRadientMaterialAsset> pSharedMaterial = pMaterial;
    const Uint64                         InitialVersion  = pMaterial->GetVersion();

    const RadientFloat4 InitialColor = GetParameter<RadientFloat4>(*pMaterial, ColorHandle);
    EXPECT_FLOAT_EQ(InitialColor.x, 1.f);
    EXPECT_FLOAT_EQ(InitialColor.y, 1.f);
    EXPECT_FLOAT_EQ(InitialColor.z, 1.f);
    EXPECT_FLOAT_EQ(InitialColor.w, 1.f);

    RefCntAutoPtr<IRadientTextureAsset> pDefaultMaterialTexture;
    ASSERT_EQ(pMaterial->GetTexture(TextureHandle, 0, pDefaultMaterialTexture.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    EXPECT_EQ(pDefaultMaterialTexture, pDefaultTexture);

    const RadientFloat4                   UpdatedColor{0.25f, 0.5f, 0.75f, 1.f};
    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(ColorHandle, UpdatedColor), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetTexture(TextureHandle, 0, pUpdatedTexture), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);

    EXPECT_GT(pMaterial->GetVersion(), InitialVersion);
    EXPECT_EQ(pSharedMaterial->GetVersion(), pMaterial->GetVersion());

    const RadientFloat4 CommittedColor = GetParameter<RadientFloat4>(*pSharedMaterial, ColorHandle);
    EXPECT_FLOAT_EQ(CommittedColor.x, UpdatedColor.x);
    EXPECT_FLOAT_EQ(CommittedColor.y, UpdatedColor.y);
    EXPECT_FLOAT_EQ(CommittedColor.z, UpdatedColor.z);
    EXPECT_FLOAT_EQ(CommittedColor.w, UpdatedColor.w);
    RefCntAutoPtr<IRadientTextureAsset> pUpdatedMaterialTexture;
    ASSERT_EQ(pSharedMaterial->GetTexture(TextureHandle, 0, pUpdatedMaterialTexture.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    EXPECT_EQ(pUpdatedMaterialTexture, pUpdatedTexture);

    EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_NO_CHANGE);

    const RadientFloat4 SecondColor{0.75f, 0.5f, 0.25f, 1.f};
    ASSERT_EQ(pWriter->SetParameter(ColorHandle, SecondColor), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);
    EXPECT_EQ(pMaterial->GetVersion(), InitialVersion + 2);

    const RadientFloat4 SecondCommittedColor = GetParameter<RadientFloat4>(*pSharedMaterial, ColorHandle);
    EXPECT_FLOAT_EQ(SecondCommittedColor.x, SecondColor.x);
    EXPECT_FLOAT_EQ(SecondCommittedColor.y, SecondColor.y);
    EXPECT_FLOAT_EQ(SecondCommittedColor.z, SecondColor.z);
    EXPECT_FLOAT_EQ(SecondCommittedColor.w, SecondColor.w);
}

TEST(RadientMaterialTest, WriterSetParameterInfersValueSize)
{
    static constexpr Uint32 ParameterCount = 4;

    std::array<RadientMaterialParameterDesc, ParameterCount> Parameters{};
    Parameters[0].Name      = "Enabled";
    Parameters[0].Type      = RADIENT_MATERIAL_PARAMETER_TYPE_BOOL;
    Parameters[1].Name      = "Direction";
    Parameters[1].Type      = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT3;
    Parameters[2].Name      = "Transform";
    Parameters[2].Type      = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT2X2;
    Parameters[3].Name      = "Weights";
    Parameters[3].Type      = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[3].ArraySize = 3;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateDefinition(Parameters.data(), static_cast<Uint32>(Parameters.size()));
    ASSERT_NE(pDefinition, nullptr);

    std::array<RadientMaterialParameterHandle, ParameterCount> Handles{};
    for (Uint32 Index = 0; Index < static_cast<Uint32>(Handles.size()); ++Index)
        ASSERT_EQ(pDefinition->GetParameterHandle(Index, &Handles[Index]), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    const Bool                   UpdatedEnabled = True;
    const RadientFloat3          UpdatedDirection{1.f, 2.f, 3.f};
    const Float32                UpdatedTransform[4]{1.f, 2.f, 3.f, 4.f};
    const std::array<Float32, 3> UpdatedWeights{0.25f, 0.5f, 0.75f};

    EXPECT_EQ(pWriter->SetParameter(Handles[0], UpdatedEnabled), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->SetParameter(Handles[1], UpdatedDirection), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->SetParameter(Handles[2], UpdatedTransform), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->SetParameter(Handles[3], UpdatedWeights), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);

    EXPECT_EQ(GetParameter<Bool>(*pMaterial, Handles[0]), UpdatedEnabled);
    EXPECT_EQ(GetParameter<RadientFloat3>(*pMaterial, Handles[1]), UpdatedDirection);

    const std::array<Float32, 4> StoredTransform =
        GetParameter<std::array<Float32, 4>>(*pMaterial, Handles[2]);
    EXPECT_TRUE(std::equal(StoredTransform.begin(), StoredTransform.end(), UpdatedTransform));
    EXPECT_EQ((GetParameter<std::array<Float32, 3>>(*pMaterial, Handles[3])), UpdatedWeights);
}

TEST(RadientMaterialTest, MaterialSupportsValueAndTextureArrays)
{
    const std::array<Float32, 3> DefaultValues{0.25f, 0.5f, 0.75f};
    const std::array<Float32, 3> UpdatedValues{1.f, 2.f, 3.f};

    std::array<RadientMaterialParameterDesc, 2> Parameters{};
    Parameters[0].Name          = "Values";
    Parameters[0].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[0].ArraySize     = static_cast<Uint32>(DefaultValues.size());
    Parameters[0].pDefaultValue = DefaultValues.data();
    Parameters[1].Name          = "Textures";
    Parameters[1].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameters[1].ArraySize     = 2;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateDefinition(Parameters.data(), static_cast<Uint32>(Parameters.size()));
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle ValuesHandle;
    RadientMaterialParameterHandle TexturesHandle;
    ASSERT_EQ(pDefinition->FindParameter("Values", &ValuesHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->FindParameter("Textures", &TexturesHandle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    const std::array<Float32, 3> InitialValues =
        GetParameter<std::array<Float32, 3>>(*pMaterial, ValuesHandle);
    EXPECT_EQ(InitialValues, DefaultValues);

    for (Uint32 Index = 0; Index < Parameters[1].ArraySize; ++Index)
    {
        RefCntAutoPtr<IRadientTextureAsset> pTexture;
        EXPECT_EQ(pMaterial->GetTexture(TexturesHandle, Index, pTexture.GetAddressOfEmpty()), RADIENT_STATUS_OK);
        EXPECT_EQ(pTexture, nullptr);
    }

    RefCntAutoPtr<IRadientTextureAsset>   pTexture0 = MakeTestTextureAsset("texture://array-0");
    RefCntAutoPtr<IRadientTextureAsset>   pTexture1 = MakeTestTextureAsset("texture://array-1");
    RefCntAutoPtr<IRadientMaterialWriter> pFirstWriter;
    RefCntAutoPtr<IRadientMaterialWriter> pSecondWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pFirstWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pMaterial->CreateWriter(pSecondWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pFirstWriter->SetParameter(ValuesHandle, UpdatedValues), RADIENT_STATUS_OK);
    ASSERT_EQ(pFirstWriter->SetTexture(TexturesHandle, 0, pTexture0), RADIENT_STATUS_OK);
    ASSERT_EQ(pSecondWriter->SetTexture(TexturesHandle, 1, pTexture1), RADIENT_STATUS_OK);

    // Texture elements are independent changes even when both writers prepare
    // their updates before either commit.
    ASSERT_EQ(pFirstWriter->Commit(), RADIENT_STATUS_OK);
    ASSERT_EQ(pSecondWriter->Commit(), RADIENT_STATUS_OK);

    const std::array<Float32, 3> StoredValues =
        GetParameter<std::array<Float32, 3>>(*pMaterial, ValuesHandle);
    EXPECT_EQ(StoredValues, UpdatedValues);
    RefCntAutoPtr<IRadientTextureAsset> pStoredTexture0;
    RefCntAutoPtr<IRadientTextureAsset> pStoredTexture1;
    ASSERT_EQ(pMaterial->GetTexture(TexturesHandle, 0, pStoredTexture0.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pMaterial->GetTexture(TexturesHandle, 1, pStoredTexture1.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    EXPECT_EQ(pStoredTexture0, pTexture0);
    EXPECT_EQ(pStoredTexture1, pTexture1);
}

TEST(RadientMaterialTest, SupportsEveryValueParameterType)
{
    struct TypeInfo
    {
        RADIENT_MATERIAL_PARAMETER_TYPE Type;
        Uint32                          ElementSize;
    };

    static constexpr std::array TypeInfos{
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_BOOL, sizeof(Bool)},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_INT, sizeof(Int32)},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_INT2, sizeof(Int32) * 2},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_INT3, sizeof(Int32) * 3},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_INT4, sizeof(Int32) * 4},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_UINT, sizeof(Uint32)},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_UINT2, sizeof(Uint32) * 2},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_UINT3, sizeof(Uint32) * 3},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_UINT4, sizeof(Uint32) * 4},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT, sizeof(Float32)},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT2, sizeof(Float32) * 2},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT3, sizeof(Float32) * 3},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4, sizeof(Float32) * 4},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT2X2, sizeof(Float32) * 4},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT3X3, sizeof(Float32) * 9},
        TypeInfo{RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4X4, sizeof(Float32) * 16},
    };

    static constexpr Uint32 ArraySize   = 2;
    static constexpr Uint32 MaxDataSize = sizeof(Float32) * 16 * ArraySize;

    std::array<std::string, TypeInfos.size()>                    Names;
    std::array<RadientMaterialParameterDesc, TypeInfos.size()>   Parameters{};
    std::array<std::array<Uint8, MaxDataSize>, TypeInfos.size()> DefaultData{};
    std::array<std::array<Uint8, MaxDataSize>, TypeInfos.size()> UpdatedData{};
    for (size_t TypeIndex = 0; TypeIndex < TypeInfos.size(); ++TypeIndex)
    {
        const Uint32 DataSize = TypeInfos[TypeIndex].ElementSize * ArraySize;
        Names[TypeIndex]      = "Type" + std::to_string(TypeIndex);
        for (Uint32 Byte = 0; Byte < DataSize; ++Byte)
        {
            DefaultData[TypeIndex][Byte] = static_cast<Uint8>((TypeIndex * 17 + Byte + 1) & 0xFFu);
            UpdatedData[TypeIndex][Byte] = DefaultData[TypeIndex][Byte] ^ Uint8 { 0xA5u };
        }

        Parameters[TypeIndex].Name          = Names[TypeIndex].c_str();
        Parameters[TypeIndex].Type          = TypeInfos[TypeIndex].Type;
        Parameters[TypeIndex].ArraySize     = ArraySize;
        Parameters[TypeIndex].pDefaultValue = DefaultData[TypeIndex].data();
    }

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateDefinition(Parameters.data(), static_cast<Uint32>(Parameters.size()));
    ASSERT_NE(pDefinition, nullptr);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pWriter, nullptr);

    std::array<Uint8, MaxDataSize + 1> ReadData{};
    for (Uint32 TypeIndex = 0; TypeIndex < static_cast<Uint32>(TypeInfos.size()); ++TypeIndex)
    {
        const Uint32                        DataSize   = TypeInfos[TypeIndex].ElementSize * ArraySize;
        const RadientMaterialParameterDesc& StoredDesc = pDefinition->GetParameterDesc(TypeIndex);
        EXPECT_EQ(StoredDesc.Type, TypeInfos[TypeIndex].Type);
        EXPECT_EQ(StoredDesc.ArraySize, ArraySize);
        ASSERT_NE(StoredDesc.pDefaultValue, nullptr);
        EXPECT_EQ(std::memcmp(StoredDesc.pDefaultValue, DefaultData[TypeIndex].data(), DataSize), 0);

        RadientMaterialParameterHandle Handle;
        ASSERT_EQ(pDefinition->GetParameterHandle(TypeIndex, &Handle), RADIENT_STATUS_OK);
        ASSERT_EQ(pMaterial->GetParameter(Handle, ReadData.data(), DataSize), RADIENT_STATUS_OK);
        EXPECT_EQ(std::memcmp(ReadData.data(), DefaultData[TypeIndex].data(), DataSize), 0);
        EXPECT_EQ(pMaterial->GetParameter(Handle, ReadData.data(), DataSize - 1), RADIENT_STATUS_INVALID_ARGUMENT);
        EXPECT_EQ(pMaterial->GetParameter(Handle, ReadData.data(), DataSize + 1), RADIENT_STATUS_INVALID_ARGUMENT);

        EXPECT_EQ(pWriter->SetParameter(Handle, UpdatedData[TypeIndex].data(), DataSize - 1), RADIENT_STATUS_INVALID_ARGUMENT);
        EXPECT_EQ(pWriter->SetParameter(Handle, UpdatedData[TypeIndex].data(), DataSize + 1), RADIENT_STATUS_INVALID_ARGUMENT);
        ASSERT_EQ(pWriter->SetParameter(Handle, UpdatedData[TypeIndex].data(), DataSize), RADIENT_STATUS_OK);
    }

    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);
    for (Uint32 TypeIndex = 0; TypeIndex < static_cast<Uint32>(TypeInfos.size()); ++TypeIndex)
    {
        const Uint32                   DataSize = TypeInfos[TypeIndex].ElementSize * ArraySize;
        RadientMaterialParameterHandle Handle;
        ASSERT_EQ(pDefinition->GetParameterHandle(TypeIndex, &Handle), RADIENT_STATUS_OK);
        ASSERT_EQ(pMaterial->GetParameter(Handle, ReadData.data(), DataSize), RADIENT_STATUS_OK);
        EXPECT_EQ(std::memcmp(ReadData.data(), UpdatedData[TypeIndex].data(), DataSize), 0);
    }
}

TEST(RadientMaterialTest, NullValueDefaultIsZeroInitialized)
{
    RadientMaterialParameterDesc Parameter{};
    Parameter.Name      = "Matrices";
    Parameter.Type      = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT3X3;
    Parameter.ArraySize = 2;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition = CreateDefinition(&Parameter, 1);
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle Handle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &Handle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);

    std::array<Uint8, sizeof(Float32) * 9 * 2> Data;
    Data.fill(0xFFu);
    ASSERT_EQ(pMaterial->GetParameter(Handle, Data.data(), static_cast<Uint32>(Data.size())), RADIENT_STATUS_OK);
    EXPECT_TRUE(std::all_of(Data.begin(), Data.end(), [](Uint8 Byte) { return Byte == 0; }));
}

TEST(RadientMaterialTest, UnchangedWriterDoesNotAdvanceVersion)
{
    const Float32 DefaultRoughness = 0.5f;

    RadientMaterialParameterDesc Parameter{};
    Parameter.Name          = "Roughness";
    Parameter.Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameter.pDefaultValue = &DefaultRoughness;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition = CreateDefinition(&Parameter, 1);
    ASSERT_NE(pDefinition, nullptr);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    const Uint64 InitialVersion = pMaterial->GetVersion();

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(pMaterial->GetVersion(), InitialVersion);

    EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(pMaterial->GetVersion(), InitialVersion);
}

TEST(RadientMaterialTest, WriterReversionDoesNotAdvanceVersion)
{
    const Float32 DefaultValue = 0.f;
    const Float32 UpdatedValue = 1.f;

    std::array<RadientMaterialParameterDesc, 2> Parameters{};
    Parameters[0].Name          = "Value";
    Parameters[0].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[0].pDefaultValue = &DefaultValue;
    Parameters[1].Name          = "Texture";
    Parameters[1].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateDefinition(Parameters.data(), static_cast<Uint32>(Parameters.size()));
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle ValueHandle;
    RadientMaterialParameterHandle TextureHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &ValueHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->GetParameterHandle(1, &TextureHandle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    const Uint64 InitialVersion = pMaterial->GetVersion();

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pWriter, nullptr);

    EXPECT_EQ(pWriter->SetParameter(ValueHandle, DefaultValue), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_NO_CHANGE);

    EXPECT_EQ(pWriter->SetParameter(ValueHandle, UpdatedValue), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->SetParameter(ValueHandle, DefaultValue), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_NO_CHANGE);

    EXPECT_EQ(pWriter->SetTexture(TextureHandle, 0, nullptr), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_NO_CHANGE);

    RefCntAutoPtr<IRadientTextureAsset> pTexture = MakeTestTextureAsset("texture://writer-reversion");
    ASSERT_EQ(pWriter->SetTexture(TextureHandle, 0, pTexture), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetTexture(TextureHandle, 0, nullptr), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(pMaterial->GetVersion(), InitialVersion);

    ASSERT_EQ(pWriter->SetTexture(TextureHandle, 0, pTexture), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);
    const Uint64 TextureVersion = pMaterial->GetVersion();

    EXPECT_EQ(pWriter->SetTexture(TextureHandle, 0, pTexture), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(pMaterial->GetVersion(), TextureVersion);
}

TEST(RadientMaterialTest, WriterRetainsExplicitAssignmentsUntilCommit)
{
    const Float32 DefaultValue = 0.f;
    const Float32 UpdatedValue = 1.f;

    std::array<RadientMaterialParameterDesc, 2> Parameters{};
    Parameters[0].Name          = "Value";
    Parameters[0].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[0].pDefaultValue = &DefaultValue;
    Parameters[1].Name          = "Texture";
    Parameters[1].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;

    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Name           = "Explicit assignment definition";
    DefinitionDesc.pParameters    = Parameters.data();
    DefinitionDesc.ParameterCount = static_cast<Uint32>(Parameters.size());

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(CreateDefinition(DefinitionDesc, pDefinition.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle ValueHandle;
    RadientMaterialParameterHandle TextureHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &ValueHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->GetParameterHandle(1, &TextureHandle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);

    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurfaceMaterial{
        pMaterial, IID_RadientSurfaceMaterialAsset};
    ASSERT_NE(pSurfaceMaterial, nullptr);

    RefCntAutoPtr<IRadientMaterialWriter> pRestoreWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pRestoreWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> pRestoreSurfaceWriter{
        pRestoreWriter, IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(pRestoreSurfaceWriter, nullptr);

    EXPECT_EQ(pRestoreWriter->SetParameter(ValueHandle, DefaultValue), RADIENT_STATUS_OK);
    EXPECT_EQ(pRestoreWriter->SetTexture(TextureHandle, 0, nullptr), RADIENT_STATUS_OK);
    EXPECT_EQ(pRestoreSurfaceWriter->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_OPAQUE), RADIENT_STATUS_OK);
    EXPECT_EQ(pRestoreSurfaceWriter->SetAlphaCutoff(0.5f), RADIENT_STATUS_OK);
    EXPECT_EQ(pRestoreSurfaceWriter->SetDoubleSided(False), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientTextureAsset>   pTexture = MakeTestTextureAsset("texture://explicit-assignment");
    RefCntAutoPtr<IRadientMaterialWriter> pUpdateWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pUpdateWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> pUpdateSurfaceWriter{
        pUpdateWriter, IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(pUpdateSurfaceWriter, nullptr);

    ASSERT_EQ(pUpdateWriter->SetParameter(ValueHandle, UpdatedValue), RADIENT_STATUS_OK);
    ASSERT_EQ(pUpdateWriter->SetTexture(TextureHandle, 0, pTexture), RADIENT_STATUS_OK);
    ASSERT_EQ(pUpdateSurfaceWriter->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT), RADIENT_STATUS_OK);
    ASSERT_EQ(pUpdateSurfaceWriter->SetAlphaCutoff(0.25f), RADIENT_STATUS_OK);
    ASSERT_EQ(pUpdateSurfaceWriter->SetDoubleSided(True), RADIENT_STATUS_OK);

    const Uint64 InitialVersion = pMaterial->GetVersion();
    ASSERT_EQ(pUpdateWriter->Commit(), RADIENT_STATUS_OK);
    ASSERT_EQ(pRestoreWriter->Commit(), RADIENT_STATUS_OK);

    EXPECT_EQ(pMaterial->GetVersion(), InitialVersion + 2);
    EXPECT_FLOAT_EQ(GetParameter<Float32>(*pMaterial, ValueHandle), DefaultValue);

    RefCntAutoPtr<IRadientTextureAsset> pStoredTexture;
    EXPECT_EQ(pMaterial->GetTexture(TextureHandle, 0, pStoredTexture.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    EXPECT_EQ(pStoredTexture, nullptr);
    EXPECT_EQ(pSurfaceMaterial->GetSurfaceMode(), RADIENT_MATERIAL_SURFACE_MODE_OPAQUE);
    EXPECT_FLOAT_EQ(pSurfaceMaterial->GetAlphaCutoff(), 0.5f);
    EXPECT_FALSE(pSurfaceMaterial->IsDoubleSided());
}

TEST(RadientMaterialTest, WriterOverwritesPendingParameterValues)
{
    const Float32 DefaultValue = 0.f;
    const Float32 FirstValue   = 1.f;
    const Float32 SecondValue  = 2.f;
    const Float32 FinalValue   = 3.f;

    std::array<RadientMaterialParameterDesc, 2> Parameters{};
    Parameters[0].Name          = "Value";
    Parameters[0].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[0].pDefaultValue = &DefaultValue;
    Parameters[1].Name          = "Textures";
    Parameters[1].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameters[1].ArraySize     = 2;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateDefinition(Parameters.data(), static_cast<Uint32>(Parameters.size()));
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle ValueHandle;
    RadientMaterialParameterHandle TexturesHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &ValueHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->GetParameterHandle(1, &TexturesHandle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    const Uint64 InitialVersion = pMaterial->GetVersion();

    RefCntAutoPtr<IRadientTextureAsset> pTextureA = MakeTestTextureAsset("texture://writer-overwritten");
    RefCntAutoPtr<IRadientTextureAsset> pTextureB = MakeTestTextureAsset("texture://writer-final-0");
    RefCntAutoPtr<IRadientTextureAsset> pTextureC = MakeTestTextureAsset("texture://writer-final-1");
    RefCntWeakPtr<IRadientTextureAsset> WeakTextureA{pTextureA};

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(ValueHandle, FirstValue), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(ValueHandle, SecondValue), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(ValueHandle, FinalValue), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(ValueHandle, FinalValue), RADIENT_STATUS_NO_CHANGE);

    ASSERT_EQ(pWriter->SetTexture(TexturesHandle, 0, pTextureA), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetTexture(TexturesHandle, 0, pTextureB), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetTexture(TexturesHandle, 1, pTextureC), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetTexture(TexturesHandle, 1, pTextureC), RADIENT_STATUS_NO_CHANGE);
    pTextureA.Release();
    EXPECT_EQ(WeakTextureA.Lock(), nullptr);

    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);
    EXPECT_EQ(pMaterial->GetVersion(), InitialVersion + 1);
    EXPECT_FLOAT_EQ(GetParameter<Float32>(*pMaterial, ValueHandle), FinalValue);

    RefCntAutoPtr<IRadientTextureAsset> pStoredTexture;
    ASSERT_EQ(pMaterial->GetTexture(TexturesHandle, 0, pStoredTexture.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    EXPECT_EQ(pStoredTexture, pTextureB);
    pStoredTexture.Release();
    ASSERT_EQ(pMaterial->GetTexture(TexturesHandle, 1, pStoredTexture.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    EXPECT_EQ(pStoredTexture, pTextureC);
}

TEST(RadientMaterialTest, WritersResolveOverlappingChangesAtCommit)
{
    const Float32 DefaultValue = 0.f;
    const Float32 FirstValue   = 1.f;
    const Float32 SecondValue  = 2.f;
    const Float32 ThirdValue   = 3.f;
    const Float32 FourthValue  = 4.f;

    RadientMaterialParameterDesc Parameter{};
    Parameter.Name          = "Value";
    Parameter.Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameter.pDefaultValue = &DefaultValue;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition = CreateDefinition(&Parameter, 1);
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle Handle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &Handle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    const Uint64 InitialVersion = pMaterial->GetVersion();

    RefCntAutoPtr<IRadientMaterialWriter> pWriterA;
    RefCntAutoPtr<IRadientMaterialWriter> pWriterB;
    ASSERT_EQ(pMaterial->CreateWriter(pWriterA.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pMaterial->CreateWriter(pWriterB.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriterA->SetParameter(Handle, FirstValue), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriterB->SetParameter(Handle, FirstValue), RADIENT_STATUS_OK);

    EXPECT_EQ(pWriterA->Commit(), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriterB->Commit(), RADIENT_STATUS_NO_CHANGE);
    EXPECT_EQ(pMaterial->GetVersion(), InitialVersion + 1);

    RefCntAutoPtr<IRadientMaterialWriter> pWriterC;
    ASSERT_EQ(pMaterial->CreateWriter(pWriterC.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriterC->SetParameter(Handle, SecondValue), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriterC->Commit(), RADIENT_STATUS_OK);

    EXPECT_EQ(pWriterB->Commit(), RADIENT_STATUS_NO_CHANGE);
    EXPECT_FLOAT_EQ(GetParameter<Float32>(*pMaterial, Handle), SecondValue);

    RefCntAutoPtr<IRadientMaterialWriter> pWriterD;
    RefCntAutoPtr<IRadientMaterialWriter> pWriterE;
    ASSERT_EQ(pMaterial->CreateWriter(pWriterD.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pMaterial->CreateWriter(pWriterE.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriterD->SetParameter(Handle, ThirdValue), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriterE->SetParameter(Handle, FourthValue), RADIENT_STATUS_OK);

    EXPECT_EQ(pWriterD->Commit(), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriterE->Commit(), RADIENT_STATUS_OK);
    EXPECT_FLOAT_EQ(GetParameter<Float32>(*pMaterial, Handle), FourthValue);
}

TEST(RadientMaterialTest, WritersResolveOverlappingTextureChangesAtCommit)
{
    RadientMaterialParameterDesc Parameter{};
    Parameter.Name = "Texture";
    Parameter.Type = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition = CreateDefinition(&Parameter, 1);
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle Handle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &Handle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientTextureAsset> pFirstTexture  = MakeTestTextureAsset("texture://writer-first");
    RefCntAutoPtr<IRadientTextureAsset> pSecondTexture = MakeTestTextureAsset("texture://writer-second");

    RefCntAutoPtr<IRadientMaterialWriter> pFirstWriter;
    RefCntAutoPtr<IRadientMaterialWriter> pSecondWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pFirstWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pMaterial->CreateWriter(pSecondWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pFirstWriter->SetTexture(Handle, 0, pFirstTexture), RADIENT_STATUS_OK);
    ASSERT_EQ(pSecondWriter->SetTexture(Handle, 0, pSecondTexture), RADIENT_STATUS_OK);

    ASSERT_EQ(pFirstWriter->Commit(), RADIENT_STATUS_OK);
    ASSERT_EQ(pSecondWriter->Commit(), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientTextureAsset> pStoredTexture;
    ASSERT_EQ(pMaterial->GetTexture(Handle, 0, pStoredTexture.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    EXPECT_EQ(pStoredTexture, pSecondTexture);
}

TEST(RadientMaterialTest, WriterUpdatesSparseParameters)
{
    static constexpr Uint32 ParameterCount = 66;

    const Float32                                            DefaultValue = 0.f;
    std::array<std::string, ParameterCount>                  Names;
    std::array<RadientMaterialParameterDesc, ParameterCount> Parameters{};
    for (Uint32 Index = 0; Index < ParameterCount; ++Index)
    {
        Names[Index]                    = "Value" + std::to_string(Index);
        Parameters[Index].Name          = Names[Index].c_str();
        Parameters[Index].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
        Parameters[Index].pDefaultValue = &DefaultValue;
    }

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateDefinition(Parameters.data(), ParameterCount);
    ASSERT_NE(pDefinition, nullptr);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    const std::array<Uint32, 4> ChangedIndices{0, 63, 64, 65};
    const Float32               UpdatedValue = 1.f;
    for (Uint32 Index : ChangedIndices)
    {
        RadientMaterialParameterHandle Handle;
        ASSERT_EQ(pDefinition->GetParameterHandle(Index, &Handle), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriter->SetParameter(Handle, UpdatedValue), RADIENT_STATUS_OK);
    }

    RadientMaterialParameterHandle RevertedHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(ChangedIndices.back(), &RevertedHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(RevertedHandle, DefaultValue), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);

    for (Uint32 Index : ChangedIndices)
    {
        RadientMaterialParameterHandle Handle;
        ASSERT_EQ(pDefinition->GetParameterHandle(Index, &Handle), RADIENT_STATUS_OK);
        EXPECT_FLOAT_EQ(GetParameter<Float32>(*pMaterial, Handle),
                        Index == ChangedIndices.back() ? DefaultValue : UpdatedValue);
    }
}

TEST(RadientMaterialTest, DefinitionSpecificHandlesAreRejected)
{
    const Float32 DefaultValue = 1.f;

    RadientMaterialParameterDesc Parameter{};
    Parameter.Name          = "Value";
    Parameter.Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameter.pDefaultValue = &DefaultValue;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition0 = CreateDefinition(&Parameter, 1, "Definition 0");
    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition1 = CreateDefinition(&Parameter, 1, "Definition 1");
    ASSERT_NE(pDefinition0, nullptr);
    ASSERT_NE(pDefinition1, nullptr);

    RadientMaterialParameterHandle Handle0;
    RadientMaterialParameterHandle Handle1;
    ASSERT_EQ(pDefinition0->GetParameterHandle(0, &Handle0), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition1->GetParameterHandle(0, &Handle1), RADIENT_STATUS_OK);
    EXPECT_NE(Handle0, Handle1);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition0, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->SetParameter(Handle1, &DefaultValue, static_cast<Uint32>(sizeof(DefaultValue))),
              RADIENT_STATUS_INVALID_ARGUMENT);
}

TEST(RadientMaterialTest, RejectsNonZeroReservedHandles)
{
    const Float32 DefaultValue = 1.f;

    std::array<RadientMaterialParameterDesc, 2> Parameters{};
    Parameters[0].Name          = "Value";
    Parameters[0].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[0].pDefaultValue = &DefaultValue;
    Parameters[1].Name          = "Texture";
    Parameters[1].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateDefinition(Parameters.data(), static_cast<Uint32>(Parameters.size()));
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle ValueHandle;
    RadientMaterialParameterHandle TextureHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &ValueHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->GetParameterHandle(1, &TextureHandle), RADIENT_STATUS_OK);
    EXPECT_EQ(ValueHandle.Reserved, 0u);
    EXPECT_EQ(TextureHandle.Reserved, 0u);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pWriter, nullptr);

    ValueHandle.Reserved   = 1;
    TextureHandle.Reserved = 1;

    Float32 Value = 0.f;
    EXPECT_EQ(pMaterial->GetParameter(ValueHandle, &Value, static_cast<Uint32>(sizeof(Value))), RADIENT_STATUS_INVALID_ARGUMENT);

    RefCntAutoPtr<IRadientTextureAsset> pTexture;
    EXPECT_EQ(pMaterial->GetTexture(TextureHandle, 0, pTexture.GetAddressOfEmpty()), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pTexture, nullptr);

    EXPECT_EQ(pWriter->SetParameter(ValueHandle, &Value, static_cast<Uint32>(sizeof(Value))), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pWriter->SetTexture(TextureHandle, 0, nullptr), RADIENT_STATUS_INVALID_ARGUMENT);
}

TEST(RadientMaterialTest, PublicAPIRejectsInvalidArgumentsAndClearsOutputs)
{
    const Float32 DefaultValue = 1.f;

    std::array<RadientMaterialParameterDesc, 2> Parameters{};
    Parameters[0].Name          = "Value";
    Parameters[0].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[0].pDefaultValue = &DefaultValue;
    Parameters[1].Name          = "Textures";
    Parameters[1].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameters[1].ArraySize     = 2;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateDefinition(Parameters.data(), static_cast<Uint32>(Parameters.size()), "Definition 0");
    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pForeignDefinition =
        CreateDefinition(Parameters.data(), static_cast<Uint32>(Parameters.size()), "Definition 1");
    ASSERT_NE(pDefinition, nullptr);
    ASSERT_NE(pForeignDefinition, nullptr);

    RadientMaterialParameterHandle ValueHandle;
    RadientMaterialParameterHandle TextureHandle;
    RadientMaterialParameterHandle ForeignValueHandle;
    RadientMaterialParameterHandle ForeignTextureHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &ValueHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->GetParameterHandle(1, &TextureHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pForeignDefinition->GetParameterHandle(0, &ForeignValueHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pForeignDefinition->GetParameterHandle(1, &ForeignTextureHandle), RADIENT_STATUS_OK);

    EXPECT_EQ(pDefinition->GetParameterHandle(0, nullptr), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pDefinition->FindParameter("Value", nullptr), RADIENT_STATUS_INVALID_ARGUMENT);

    RadientMaterialParameterHandle ResetHandle = ValueHandle;
    EXPECT_EQ(pDefinition->GetParameterHandle(2, &ResetHandle), RADIENT_STATUS_INVALID_ARGUMENT);
    ExpectInvalidHandle(ResetHandle);

    ResetHandle = ValueHandle;
    EXPECT_EQ(pDefinition->FindParameter(nullptr, &ResetHandle), RADIENT_STATUS_INVALID_ARGUMENT);
    ExpectInvalidHandle(ResetHandle);

    ResetHandle = ValueHandle;
    EXPECT_EQ(pDefinition->FindParameter("value", &ResetHandle), RADIENT_STATUS_NOT_FOUND);
    ExpectInvalidHandle(ResetHandle);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);
    EXPECT_EQ(CreateMaterial(pDefinition, nullptr), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pMaterial->CreateWriter(nullptr), RADIENT_STATUS_INVALID_ARGUMENT);

    RadientMaterialParameterHandle OutOfRangeValueHandle   = ValueHandle;
    OutOfRangeValueHandle.Index                            = 2;
    RadientMaterialParameterHandle OutOfRangeTextureHandle = TextureHandle;
    OutOfRangeTextureHandle.Index                          = 2;

    Float32 Value = 0.f;
    EXPECT_EQ(pMaterial->GetParameter({}, &Value, static_cast<Uint32>(sizeof(Value))), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pMaterial->GetParameter(ForeignValueHandle, &Value, static_cast<Uint32>(sizeof(Value))), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pMaterial->GetParameter(OutOfRangeValueHandle, &Value, static_cast<Uint32>(sizeof(Value))), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pMaterial->GetParameter(TextureHandle, &Value, static_cast<Uint32>(sizeof(Value))), RADIENT_STATUS_INVALID_OPERATION);
    EXPECT_EQ(pMaterial->GetParameter(ValueHandle, nullptr, static_cast<Uint32>(sizeof(Value))), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pMaterial->GetParameter(ValueHandle, &Value, static_cast<Uint32>(sizeof(Value) - 1)), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pMaterial->GetParameter(ValueHandle, &Value, static_cast<Uint32>(sizeof(Value) + 1)), RADIENT_STATUS_INVALID_ARGUMENT);

    EXPECT_EQ(pMaterial->GetTexture(TextureHandle, 0, nullptr), RADIENT_STATUS_INVALID_ARGUMENT);
    RefCntAutoPtr<IRadientTextureAsset> pSentinelTexture = MakeTestTextureAsset("texture://sentinel");
    ASSERT_NE(pSentinelTexture, nullptr);
    const auto ExpectGetTextureFailure = [&](RadientMaterialParameterHandle Handle,
                                             Uint32                         ArrayIndex,
                                             RADIENT_STATUS                 ExpectedStatus) {
        IRadientTextureAsset* pOutput = pSentinelTexture;
        EXPECT_EQ(pMaterial->GetTexture(Handle, ArrayIndex, &pOutput), ExpectedStatus);
        EXPECT_EQ(pOutput, nullptr);
    };
    ExpectGetTextureFailure({}, 0, RADIENT_STATUS_INVALID_ARGUMENT);
    ExpectGetTextureFailure(ForeignTextureHandle, 0, RADIENT_STATUS_INVALID_ARGUMENT);
    ExpectGetTextureFailure(OutOfRangeTextureHandle, 0, RADIENT_STATUS_INVALID_ARGUMENT);
    ExpectGetTextureFailure(ValueHandle, 0, RADIENT_STATUS_INVALID_OPERATION);
    ExpectGetTextureFailure(TextureHandle, 2, RADIENT_STATUS_INVALID_ARGUMENT);

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pWriter, nullptr);

    EXPECT_EQ(pWriter->SetParameter({}, &Value, static_cast<Uint32>(sizeof(Value))), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pWriter->SetParameter(ForeignValueHandle, &Value, static_cast<Uint32>(sizeof(Value))), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pWriter->SetParameter(OutOfRangeValueHandle, &Value, static_cast<Uint32>(sizeof(Value))), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pWriter->SetParameter(TextureHandle, &Value, static_cast<Uint32>(sizeof(Value))), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pWriter->SetParameter(ValueHandle, nullptr, static_cast<Uint32>(sizeof(Value))), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pWriter->SetParameter(ValueHandle, &Value, static_cast<Uint32>(sizeof(Value) - 1)), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pWriter->SetParameter(ValueHandle, &Value, static_cast<Uint32>(sizeof(Value) + 1)), RADIENT_STATUS_INVALID_ARGUMENT);

    EXPECT_EQ(pWriter->SetTexture({}, 0, nullptr), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pWriter->SetTexture(ForeignTextureHandle, 0, nullptr), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pWriter->SetTexture(OutOfRangeTextureHandle, 0, nullptr), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pWriter->SetTexture(ValueHandle, 0, nullptr), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pWriter->SetTexture(TextureHandle, 2, nullptr), RADIENT_STATUS_INVALID_ARGUMENT);

    EXPECT_EQ(CreateDefinition(pDefinition->GetDesc(), nullptr), RADIENT_STATUS_INVALID_ARGUMENT);

    RadientComputeMaterialDefinitionDesc InvalidDefinitionDesc{};
    InvalidDefinitionDesc.Type                         = RADIENT_MATERIAL_DEFINITION_TYPE_COUNT;
    IRadientMaterialDefinitionAsset* pDefinitionOutput = pDefinition;
    {
        TestingEnvironment::ErrorScope ExpectedErrors{"Invalid material definition type"};
        EXPECT_EQ(CreateDefinition(InvalidDefinitionDesc, &pDefinitionOutput), RADIENT_STATUS_INVALID_ARGUMENT);
    }
    EXPECT_EQ(pDefinitionOutput, nullptr);
}

TEST(RadientMaterialTest, MaterialsFromOneDefinitionHaveIndependentStateAndIdentity)
{
    const std::array<Float32, 2> DefaultValues{1.f, 2.f};
    const std::array<Float32, 2> FirstValues{3.f, 4.f};
    const std::array<Float32, 2> SecondValues{5.f, 6.f};

    std::array<RadientMaterialParameterDesc, 2> Parameters{};
    Parameters[0].Name          = "Values";
    Parameters[0].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[0].ArraySize     = static_cast<Uint32>(DefaultValues.size());
    Parameters[0].pDefaultValue = DefaultValues.data();
    Parameters[1].Name          = "Texture";
    Parameters[1].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateDefinition(Parameters.data(), static_cast<Uint32>(Parameters.size()));
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle ValuesHandle;
    RadientMaterialParameterHandle TextureHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &ValuesHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->GetParameterHandle(1, &TextureHandle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pFirstMaterial;
    RefCntAutoPtr<IRadientMaterialAsset> pSecondMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pFirstMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(CreateMaterial(pDefinition, pSecondMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_NE(pFirstMaterial, nullptr);
    ASSERT_NE(pSecondMaterial, nullptr);
    EXPECT_NE(pFirstMaterial, pSecondMaterial);
    EXPECT_EQ(pFirstMaterial->GetDefinition(), pDefinition);
    EXPECT_EQ(pSecondMaterial->GetDefinition(), pDefinition);
    EXPECT_EQ((GetParameter<std::array<Float32, 2>>(*pFirstMaterial, ValuesHandle)), DefaultValues);
    EXPECT_EQ((GetParameter<std::array<Float32, 2>>(*pSecondMaterial, ValuesHandle)), DefaultValues);

    RefCntAutoPtr<IRadientTextureAsset> pFirstTexture  = MakeTestTextureAsset("texture://first");
    RefCntAutoPtr<IRadientTextureAsset> pSecondTexture = MakeTestTextureAsset("texture://second");

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pFirstMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(ValuesHandle, FirstValues), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetTexture(TextureHandle, 0, pFirstTexture), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);

    EXPECT_EQ((GetParameter<std::array<Float32, 2>>(*pFirstMaterial, ValuesHandle)), FirstValues);
    EXPECT_EQ((GetParameter<std::array<Float32, 2>>(*pSecondMaterial, ValuesHandle)), DefaultValues);

    pWriter.Release();
    ASSERT_EQ(pSecondMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetParameter(ValuesHandle, SecondValues), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetTexture(TextureHandle, 0, pSecondTexture), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);

    EXPECT_EQ((GetParameter<std::array<Float32, 2>>(*pFirstMaterial, ValuesHandle)), FirstValues);
    EXPECT_EQ((GetParameter<std::array<Float32, 2>>(*pSecondMaterial, ValuesHandle)), SecondValues);

    RefCntAutoPtr<IRadientTextureAsset> pStoredTexture;
    ASSERT_EQ(pFirstMaterial->GetTexture(TextureHandle, 0, pStoredTexture.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    EXPECT_EQ(pStoredTexture, pFirstTexture);
    pStoredTexture.Release();
    ASSERT_EQ(pSecondMaterial->GetTexture(TextureHandle, 0, pStoredTexture.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    EXPECT_EQ(pStoredTexture, pSecondTexture);
}

TEST(RadientMaterialTest, WritersApplyIndependentChanges)
{
    const Float32 DefaultValue = 0.f;
    const Float32 FirstValue   = 1.f;
    const Float32 SecondValue  = 2.f;

    std::array<RadientMaterialParameterDesc, 2> Parameters{};
    Parameters[0].Name          = "First";
    Parameters[0].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[0].pDefaultValue = &DefaultValue;
    Parameters[1].Name          = "Second";
    Parameters[1].Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[1].pDefaultValue = &DefaultValue;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateDefinition(Parameters.data(), static_cast<Uint32>(Parameters.size()));
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle FirstHandle;
    RadientMaterialParameterHandle SecondHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &FirstHandle), RADIENT_STATUS_OK);
    ASSERT_EQ(pDefinition->GetParameterHandle(1, &SecondHandle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    const Uint64 InitialVersion = pMaterial->GetVersion();

    RefCntAutoPtr<IRadientMaterialWriter> pFirstWriter;
    RefCntAutoPtr<IRadientMaterialWriter> pSecondWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pFirstWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pMaterial->CreateWriter(pSecondWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pFirstWriter->SetParameter(FirstHandle, FirstValue), RADIENT_STATUS_OK);
    ASSERT_EQ(pSecondWriter->SetParameter(SecondHandle, SecondValue), RADIENT_STATUS_OK);

    ASSERT_EQ(pFirstWriter->Commit(), RADIENT_STATUS_OK);
    ASSERT_EQ(pSecondWriter->Commit(), RADIENT_STATUS_OK);

    EXPECT_EQ(pMaterial->GetVersion(), InitialVersion + 2);
    EXPECT_FLOAT_EQ(GetParameter<Float32>(*pMaterial, FirstHandle), FirstValue);
    EXPECT_FLOAT_EQ(GetParameter<Float32>(*pMaterial, SecondHandle), SecondValue);
}

TEST(RadientMaterialTest, DefinitionRetainsDefaultTexture)
{
    RefCntAutoPtr<IRadientTextureAsset> pTexture = MakeTestTextureAsset("texture://definition-default");
    RefCntWeakPtr<IRadientTextureAsset> WeakTexture{pTexture};

    RadientMaterialParameterDesc Parameter{};
    Parameter.Name            = "Texture";
    Parameter.Type            = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameter.pDefaultTexture = pTexture;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition = CreateDefinition(&Parameter, 1);
    ASSERT_NE(pDefinition, nullptr);

    pTexture.Release();
    EXPECT_NE(WeakTexture.Lock(), nullptr);

    pDefinition.Release();
    EXPECT_EQ(WeakTexture.Lock(), nullptr);
}

TEST(RadientMaterialTest, MaterialRetainsAssignedTexture)
{
    RadientMaterialParameterDesc Parameter{};
    Parameter.Name = "Texture";
    Parameter.Type = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition = CreateDefinition(&Parameter, 1);
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle TextureHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &TextureHandle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientTextureAsset> pTexture = MakeTestTextureAsset("texture://material-assigned");
    RefCntWeakPtr<IRadientTextureAsset> WeakTexture{pTexture};

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetTexture(TextureHandle, 0, pTexture), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);

    pTexture.Release();
    pWriter.Release();
    EXPECT_NE(WeakTexture.Lock(), nullptr);

    pMaterial.Release();
    EXPECT_EQ(WeakTexture.Lock(), nullptr);
}

TEST(RadientMaterialTest, WriterRetainsUncommittedTexture)
{
    RadientMaterialParameterDesc Parameter{};
    Parameter.Name = "Texture";
    Parameter.Type = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition = CreateDefinition(&Parameter, 1);
    ASSERT_NE(pDefinition, nullptr);

    RadientMaterialParameterHandle TextureHandle;
    ASSERT_EQ(pDefinition->GetParameterHandle(0, &TextureHandle), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(CreateMaterial(pDefinition, pMaterial.GetAddressOfEmpty()), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientTextureAsset> pTexture = MakeTestTextureAsset("texture://writer-uncommitted");
    RefCntWeakPtr<IRadientTextureAsset> WeakTexture{pTexture};

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetTexture(TextureHandle, 0, pTexture), RADIENT_STATUS_OK);

    pTexture.Release();
    EXPECT_NE(WeakTexture.Lock(), nullptr);

    pWriter.Release();
    EXPECT_EQ(WeakTexture.Lock(), nullptr);
}

TEST(RadientMaterialTest, RejectsInvalidDefinitionType)
{
    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Type = RADIENT_MATERIAL_DEFINITION_TYPE_COUNT;
    ExpectInvalidDefinition(DefinitionDesc, "Invalid material definition type");
}

TEST(RadientMaterialTest, RejectsInvalidSurfaceShadingModel)
{
    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.ShadingModel = RADIENT_SURFACE_SHADING_MODEL_COUNT;
    ExpectInvalidDefinition(DefinitionDesc, "Invalid surface shading model");
}

TEST(RadientMaterialTest, RejectsUnsupportedSurfaceFeatures)
{
    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Features = static_cast<RADIENT_SURFACE_MATERIAL_FEATURE_FLAGS>(
        static_cast<Uint32>(RADIENT_SURFACE_MATERIAL_FEATURE_FLAGS_ALL) + 1u);
    ExpectInvalidDefinition(DefinitionDesc, "Surface material feature flags contain unsupported bits");
}

TEST(RadientMaterialTest, RejectsFeaturesForUnlitSurface)
{
    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.ShadingModel = RADIENT_SURFACE_SHADING_MODEL_UNLIT;
    DefinitionDesc.Features     = RADIENT_SURFACE_MATERIAL_FEATURE_FLAG_CLEAR_COAT;
    ExpectInvalidDefinition(DefinitionDesc,
                            "Unlit surface materials do not support optional material features");
}

TEST(RadientMaterialTest, RejectsVolumeSurfaceWithoutTransmission)
{
    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Features = RADIENT_SURFACE_MATERIAL_FEATURE_FLAG_VOLUME;
    ExpectInvalidDefinition(DefinitionDesc,
                            "The volume surface feature requires the transmission surface feature");
}

TEST(RadientMaterialTest, RejectsSurfaceModePackingForNonSurfaceDefinition)
{
    RadientComputeMaterialDefinitionDesc         DefinitionDesc{};
    RadientSurfaceMaterialShaderParameterPacking SurfacePacking{};
    SurfacePacking.SurfaceModeOffset = 0;
    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{};
    ShaderDataLayout.Size            = static_cast<Uint32>(sizeof(Uint32));
    ShaderDataLayout.pSurfacePacking = &SurfacePacking;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "Only surface material definitions may pack a surface mode");
}

TEST(RadientMaterialTest, RejectsOutOfBoundsSurfaceModePacking)
{
    RadientSurfaceMaterialDefinitionDesc         DefinitionDesc{};
    RadientSurfaceMaterialShaderParameterPacking SurfacePacking{};
    SurfacePacking.SurfaceModeOffset = 0;
    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{};
    ShaderDataLayout.Size            = static_cast<Uint32>(sizeof(Uint32) - 1);
    ShaderDataLayout.pSurfacePacking = &SurfacePacking;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "surface mode byte range exceeds the shader data size");
}

TEST(RadientMaterialTest, RejectsAlphaCutoffPackingForNonSurfaceDefinition)
{
    RadientComputeMaterialDefinitionDesc         DefinitionDesc{};
    RadientSurfaceMaterialShaderParameterPacking SurfacePacking{};
    SurfacePacking.AlphaCutoffOffset = 0;
    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{};
    ShaderDataLayout.Size            = static_cast<Uint32>(sizeof(Float32));
    ShaderDataLayout.pSurfacePacking = &SurfacePacking;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "Only surface material definitions may pack an alpha cutoff");
}

TEST(RadientMaterialTest, RejectsOutOfBoundsAlphaCutoffPacking)
{
    RadientSurfaceMaterialDefinitionDesc         DefinitionDesc{};
    RadientSurfaceMaterialShaderParameterPacking SurfacePacking{};
    SurfacePacking.AlphaCutoffOffset = 0;
    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{};
    ShaderDataLayout.Size            = static_cast<Uint32>(sizeof(Float32) - 1);
    ShaderDataLayout.pSurfacePacking = &SurfacePacking;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "alpha cutoff byte range exceeds the shader data size");
}

TEST(RadientMaterialTest, RejectsOverlappingSurfaceStatePacking)
{
    RadientSurfaceMaterialDefinitionDesc         DefinitionDesc{};
    RadientSurfaceMaterialShaderParameterPacking SurfacePacking{};
    SurfacePacking.SurfaceModeOffset = 0;
    SurfacePacking.AlphaCutoffOffset = 0;
    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{};
    ShaderDataLayout.Size            = static_cast<Uint32>(sizeof(Uint32));
    ShaderDataLayout.pSurfacePacking = &SurfacePacking;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "surface mode and alpha cutoff overlap");
}

TEST(RadientMaterialTest, RejectsShaderParameterOverlappingSurfaceMode)
{
    const Float32 DefaultValue = 1.f;

    RadientMaterialParameterDesc Parameter{};
    Parameter.Name          = "Value";
    Parameter.Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameter.pDefaultValue = &DefaultValue;

    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;

    const RadientMaterialShaderParameterPacking  Mapping{0, 0};
    RadientSurfaceMaterialShaderParameterPacking SurfacePacking{};
    SurfacePacking.SurfaceModeOffset = 0;
    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{};
    ShaderDataLayout.Size            = static_cast<Uint32>(sizeof(Uint32));
    ShaderDataLayout.pMappings       = &Mapping;
    ShaderDataLayout.MappingCount    = 1;
    ShaderDataLayout.pSurfacePacking = &SurfacePacking;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "surface mode and parameter 'Value' overlap");
}

TEST(RadientMaterialTest, RejectsShaderParameterOverlappingAlphaCutoff)
{
    const Float32 DefaultValue = 1.f;

    RadientMaterialParameterDesc Parameter{};
    Parameter.Name          = "Value";
    Parameter.Type          = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameter.pDefaultValue = &DefaultValue;

    RadientSurfaceMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;

    const RadientMaterialShaderParameterPacking  Mapping{0, 0};
    RadientSurfaceMaterialShaderParameterPacking SurfacePacking{};
    SurfacePacking.AlphaCutoffOffset = 0;
    RadientMaterialShaderDataLayoutDesc ShaderDataLayout{};
    ShaderDataLayout.Size            = static_cast<Uint32>(sizeof(Float32));
    ShaderDataLayout.pMappings       = &Mapping;
    ShaderDataLayout.MappingCount    = 1;
    ShaderDataLayout.pSurfacePacking = &SurfacePacking;
    ExpectInvalidShaderDataLayout(DefinitionDesc, ShaderDataLayout,
                                  "alpha cutoff and parameter 'Value' overlap");
}

TEST(RadientMaterialTest, RejectsMissingDefinitionParameterArray)
{
    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.ParameterCount = 1;
    ExpectInvalidDefinition(DefinitionDesc, "parameters, but pParameters is null");
}

TEST(RadientMaterialTest, RejectsNullMaterialParameterName)
{
    RadientMaterialParameterDesc Parameter{};
    Parameter.Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;
    ExpectInvalidDefinition(DefinitionDesc, "Material parameter 0 name must not be null");
}

TEST(RadientMaterialTest, RejectsEmptyMaterialParameterName)
{
    RadientMaterialParameterDesc Parameter{};
    Parameter.Name = "";
    Parameter.Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;
    ExpectInvalidDefinition(DefinitionDesc, "Material parameter 0 name must not be empty");
}

TEST(RadientMaterialTest, RejectsInvalidMaterialParameterType)
{
    RadientMaterialParameterDesc Parameter{};
    Parameter.Name = "InvalidType";

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;

    Parameter.Type = RADIENT_MATERIAL_PARAMETER_TYPE_UNKNOWN;
    ExpectInvalidDefinition(DefinitionDesc, "Material parameter 'InvalidType' has invalid type");

    Parameter.Type = RADIENT_MATERIAL_PARAMETER_TYPE_COUNT;
    ExpectInvalidDefinition(DefinitionDesc, "Material parameter 'InvalidType' has invalid type");
}

TEST(RadientMaterialTest, RejectsZeroMaterialParameterArraySize)
{
    RadientMaterialParameterDesc Parameter{};
    Parameter.Name      = "ZeroArraySize";
    Parameter.Type      = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameter.ArraySize = 0;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;
    ExpectInvalidDefinition(DefinitionDesc, "Material parameter 'ZeroArraySize' array size must not be zero");
}

TEST(RadientMaterialTest, RejectsMaterialParameterDataSizeOverflow)
{
    RadientMaterialParameterDesc Parameter{};
    Parameter.Name      = "OversizedArray";
    Parameter.Type      = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT4X4;
    Parameter.ArraySize = std::numeric_limits<Uint32>::max();

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;
    ExpectInvalidDefinition(DefinitionDesc, "Material parameter 'OversizedArray' data size exceeds the supported limit");
}

TEST(RadientMaterialTest, RejectsTextureMaterialParameterDefaultValue)
{
    const Float32 DefaultValue = 1.f;

    RadientMaterialParameterDesc Parameter{};
    Parameter.Name          = "Texture";
    Parameter.Type          = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameter.pDefaultValue = &DefaultValue;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;
    ExpectInvalidDefinition(DefinitionDesc, "Texture material parameter 'Texture' must use pDefaultTexture instead of pDefaultValue");
}

TEST(RadientMaterialTest, RejectsTextureArrayDefaultTexture)
{
    RefCntAutoPtr<IRadientTextureAsset> pTexture = MakeTestTextureAsset("texture://invalid-array-default");

    RadientMaterialParameterDesc Parameter{};
    Parameter.Name            = "TextureArray";
    Parameter.Type            = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameter.ArraySize       = 2;
    Parameter.pDefaultTexture = pTexture;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;
    ExpectInvalidDefinition(DefinitionDesc, "Texture array material parameter 'TextureArray' must not specify pDefaultTexture");
}

TEST(RadientMaterialTest, RejectsNonTextureMaterialParameterDefaultTexture)
{
    RefCntAutoPtr<IRadientTextureAsset> pTexture = MakeTestTextureAsset("texture://invalid-value-default");

    RadientMaterialParameterDesc Parameter{};
    Parameter.Name            = "Value";
    Parameter.Type            = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameter.pDefaultTexture = pTexture;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = &Parameter;
    DefinitionDesc.ParameterCount = 1;
    ExpectInvalidDefinition(DefinitionDesc, "Non-texture material parameter 'Value' must not specify pDefaultTexture");
}

TEST(RadientMaterialTest, RejectsDuplicateMaterialParameterNames)
{
    std::array<RadientMaterialParameterDesc, 2> Parameters{};
    Parameters[0].Name = "Duplicate";
    Parameters[0].Type = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[1]      = Parameters[0];

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.pParameters    = Parameters.data();
    DefinitionDesc.ParameterCount = static_cast<Uint32>(Parameters.size());
    ExpectInvalidDefinition(DefinitionDesc, "Material parameter 1 name 'Duplicate' duplicates parameter 0");
}


} // namespace
