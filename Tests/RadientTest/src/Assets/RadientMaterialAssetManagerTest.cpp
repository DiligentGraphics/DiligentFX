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

#include "Assets/RadientAssetManagerImpl.hpp"
#include "Assets/RadientAssetStatus.hpp"
#include "Assets/RadientMaterialAssetManager.hpp"
#include "Assets/RadientMaterialStorage.hpp"
#include "Assets/RadientTextureAssetManager.hpp"

#include "RadientAnimation.h"
#include "RadientMaterialTestHelpers.hpp"
#include "RadientStandardMaterialParameters.h"
#include "RadientTestAssetHelpers.hpp"
#include "RadientTypesX.hpp"
#include "ObjectBase.hpp"
#include "TestingEnvironment.hpp"
#include "ThreadPool.hpp"
#include "ThreadSignal.hpp"

#include "gtest/gtest.h"

#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace Diligent;
using Diligent::Testing::GetMaterialParameter;

namespace
{

struct TestMaterialValues
{
    RadientFloat4 BaseColorFactor{1.f, 1.f, 1.f, 1.f};
    Float32       MetallicFactor  = 1.f;
    Float32       RoughnessFactor = 1.f;
    RadientFloat3 EmissiveFactor{};
    Float32       AlphaCutoff = 0.5f;
    Bool          DoubleSided = False;

    IRadientTextureAsset* pBaseColorTexture         = nullptr;
    IRadientTextureAsset* pMetallicRoughnessTexture = nullptr;
    IRadientTextureAsset* pNormalTexture            = nullptr;
    IRadientTextureAsset* pOcclusionTexture         = nullptr;
    IRadientTextureAsset* pEmissiveTexture          = nullptr;
};

TestMaterialValues MakeTestMaterialValues()
{
    TestMaterialValues Values;
    Values.BaseColorFactor = {0.25f, 0.5f, 0.75f, 0.8f};
    Values.MetallicFactor  = 0.2f;
    Values.RoughnessFactor = 0.7f;
    Values.EmissiveFactor  = {1.f, 2.f, 3.f};
    Values.AlphaCutoff     = 0.33f;
    Values.DoubleSided     = True;
    return Values;
}

template <typename ValueType>
RADIENT_STATUS SetMaterialParameter(IRadientMaterialDefinitionAsset& Definition,
                                    IRadientMaterialWriter&          Writer,
                                    const char*                      Name,
                                    const ValueType&                 Value)
{
    RadientMaterialParameterHandle Handle;
    const RADIENT_STATUS           Status = Definition.FindParameter(Name, &Handle);
    return Status == RADIENT_STATUS_OK ?
        Writer.SetParameter(Handle, Value) :
        Status;
}

RefCntAutoPtr<IRadientMaterialAsset> CreateTestMaterial(
    RadientMaterialAssetManager& MaterialManager,
    const TestMaterialValues&    Values = {})
{
    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    const RADIENT_STATUS                 Status = Testing::CreateStandardMaterialAsset(
        MaterialManager,
        {},
        [&Values](IRadientMaterialDefinitionAsset& Definition,
                  IRadientMaterialWriter&          Writer) -> RADIENT_STATUS {
            RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{
                &Writer, IID_RadientSurfaceMaterialWriter};
            EXPECT_NE(pSurfaceWriter, nullptr);
            if (!pSurfaceWriter)
                return RADIENT_STATUS_INVALID_OPERATION;

            RADIENT_STATUS InitializeStatus = pSurfaceWriter->SetAlphaCutoff(Values.AlphaCutoff);
            if (RADIENT_SUCCEEDED(InitializeStatus))
                InitializeStatus = pSurfaceWriter->SetDoubleSided(Values.DoubleSided);
            if (RADIENT_SUCCEEDED(InitializeStatus))
                InitializeStatus = SetMaterialParameter(Definition, Writer, RadientStandardMaterialBaseColorFactorName, Values.BaseColorFactor);
            if (RADIENT_SUCCEEDED(InitializeStatus))
                InitializeStatus = SetMaterialParameter(Definition, Writer, RadientStandardMaterialMetallicFactorName, Values.MetallicFactor);
            if (RADIENT_SUCCEEDED(InitializeStatus))
                InitializeStatus = SetMaterialParameter(Definition, Writer, RadientStandardMaterialRoughnessFactorName, Values.RoughnessFactor);
            if (RADIENT_SUCCEEDED(InitializeStatus))
                InitializeStatus = SetMaterialParameter(Definition, Writer, RadientStandardMaterialEmissiveFactorName, Values.EmissiveFactor);

            struct TextureValue
            {
                const RadientStandardMaterialTextureParameterNames* pNames;
                IRadientTextureAsset*                               pTexture;
            };
            const TextureValue Textures[] = {
                {&RadientStandardMaterialBaseColorTextureParameterNames, Values.pBaseColorTexture},
                {&RadientStandardMaterialMetallicRoughnessTextureParameterNames, Values.pMetallicRoughnessTexture},
                {&RadientStandardMaterialNormalTextureParameterNames, Values.pNormalTexture},
                {&RadientStandardMaterialOcclusionTextureParameterNames, Values.pOcclusionTexture},
                {&RadientStandardMaterialEmissiveTextureParameterNames, Values.pEmissiveTexture},
            };
            for (const TextureValue& Texture : Textures)
            {
                if (RADIENT_FAILED(InitializeStatus) || Texture.pTexture == nullptr)
                    continue;

                InitializeStatus = SetStandardMaterialTextureParameters(
                    Definition,
                    Writer,
                    *Texture.pNames,
                    RadientStandardMaterialTextureParameters{Texture.pTexture});
            }

            return InitializeStatus;
        },
        pMaterial.GetAddressOfEmpty());
    EXPECT_TRUE(RADIENT_SUCCEEDED(Status));
    return RADIENT_SUCCEEDED(Status) ? pMaterial : RefCntAutoPtr<IRadientMaterialAsset>{};
}

RefCntAutoPtr<IRadientMaterialAsset> CreateUninitializedTestMaterial(
    RadientMaterialAssetManager& MaterialManager)
{
    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    EXPECT_EQ(Testing::CreateStandardMaterialAsset(
                  MaterialManager,
                  {},
                  pMaterial.GetAddressOfEmpty()),
              RADIENT_STATUS_OK);
    return pMaterial;
}

const RadientMaterialDetail::MaterialStorage* GetMaterialStorage(
    IRadientMaterialAsset* pMaterial)
{
    const RadientMaterialDetail::MaterialStorage* const pStorage =
        RadientMaterialDetail::TryGetMaterialStorage(pMaterial);
    EXPECT_NE(pStorage, nullptr);
    return pStorage;
}

void VerifyTestMaterial(IRadientMaterialAsset*    pMaterial,
                        const TestMaterialValues& Values)
{
    ASSERT_NE(pMaterial, nullptr);

    const RadientFloat4 BaseColorFactor =
        GetMaterialParameter<RadientFloat4>(*pMaterial, RadientStandardMaterialBaseColorFactorName);
    EXPECT_FLOAT_EQ(BaseColorFactor.x, Values.BaseColorFactor.x);
    EXPECT_FLOAT_EQ(BaseColorFactor.y, Values.BaseColorFactor.y);
    EXPECT_FLOAT_EQ(BaseColorFactor.z, Values.BaseColorFactor.z);
    EXPECT_FLOAT_EQ(BaseColorFactor.w, Values.BaseColorFactor.w);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, RadientStandardMaterialMetallicFactorName),
                    Values.MetallicFactor);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, RadientStandardMaterialRoughnessFactorName),
                    Values.RoughnessFactor);

    const RadientFloat3 EmissiveFactor =
        GetMaterialParameter<RadientFloat3>(*pMaterial, RadientStandardMaterialEmissiveFactorName);
    EXPECT_FLOAT_EQ(EmissiveFactor.x, Values.EmissiveFactor.x);
    EXPECT_FLOAT_EQ(EmissiveFactor.y, Values.EmissiveFactor.y);
    EXPECT_FLOAT_EQ(EmissiveFactor.z, Values.EmissiveFactor.z);

    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurfaceMaterial{
        pMaterial, IID_RadientSurfaceMaterialAsset};
    ASSERT_NE(pSurfaceMaterial, nullptr);
    EXPECT_EQ(pSurfaceMaterial->GetSurfaceMode(), RADIENT_MATERIAL_SURFACE_MODE_OPAQUE);
    EXPECT_FLOAT_EQ(pSurfaceMaterial->GetAlphaCutoff(), Values.AlphaCutoff);
    EXPECT_EQ(pSurfaceMaterial->IsDoubleSided(), Values.DoubleSided);

    IRadientMaterialDefinitionAsset* const pDefinition = pMaterial->GetDefinition();
    ASSERT_NE(pDefinition, nullptr);
    const auto VerifyTexture = [&](const Char*           TextureName,
                                   const Char*           UVSelectorName,
                                   IRadientTextureAsset* pExpectedTexture) {
        RadientMaterialParameterHandle TextureHandle;
        ASSERT_EQ(pDefinition->FindParameter(TextureName, &TextureHandle), RADIENT_STATUS_OK)
            << TextureName;

        RefCntAutoPtr<IRadientTextureAsset> pTexture;
        ASSERT_EQ(pMaterial->GetTexture(TextureHandle, 0, pTexture.GetAddressOfEmpty()), RADIENT_STATUS_OK)
            << TextureName;
        EXPECT_EQ(pTexture.RawPtr(), pExpectedTexture) << TextureName;
        EXPECT_EQ(GetMaterialParameter<Int32>(*pMaterial, UVSelectorName),
                  pExpectedTexture != nullptr ? 0 : -1)
            << UVSelectorName;
    };

    VerifyTexture(RadientStandardMaterialBaseColorTextureName,
                  RadientStandardMaterialBaseColorTextureUVSelectorName,
                  Values.pBaseColorTexture);
    VerifyTexture(RadientStandardMaterialMetallicRoughnessTextureName,
                  RadientStandardMaterialMetallicRoughnessTextureUVSelectorName,
                  Values.pMetallicRoughnessTexture);
    VerifyTexture(RadientStandardMaterialNormalTextureName,
                  RadientStandardMaterialNormalTextureUVSelectorName,
                  Values.pNormalTexture);
    VerifyTexture(RadientStandardMaterialOcclusionTextureName,
                  RadientStandardMaterialOcclusionTextureUVSelectorName,
                  Values.pOcclusionTexture);
    VerifyTexture(RadientStandardMaterialEmissiveTextureName,
                  RadientStandardMaterialEmissiveTextureUVSelectorName,
                  Values.pEmissiveTexture);
}

TEST(RadientMaterialAssetManagerTest, CreateMaterial)
{
    // Creating a material should allocate a stable asset reference and retain
    // the definition used by renderers.
    RadientMaterialAssetManagerSharedPtr pMaterialManager = RadientMaterialAssetManager::Create();
    ASSERT_NE(pMaterialManager, nullptr);

    const TestMaterialValues             Values = MakeTestMaterialValues();
    RefCntAutoPtr<IRadientMaterialAsset> pMaterial =
        CreateTestMaterial(*pMaterialManager, Values);
    ASSERT_NE(pMaterial, nullptr);
    EXPECT_NE(pMaterial->GetReference().URI, nullptr);
    EXPECT_NE(pMaterial->GetReference().Version, 0u);

    const RadientMaterialAssetView MaterialView = RadientMaterialAssetManager::GetMaterialView(pMaterial);
    ASSERT_TRUE(MaterialView);
    EXPECT_EQ(MaterialView.pMaterial, pMaterial);
    VerifyTestMaterial(pMaterial, Values);

    RadientMaterialParameterHandle TextureHandle;
    ASSERT_EQ(pMaterial->GetDefinition()->FindParameter("BaseColorTexture", &TextureHandle),
              RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientTextureAsset> pTexture;
    EXPECT_EQ(pMaterial->GetTexture(TextureHandle, 0, pTexture.GetAddressOfEmpty()),
              RADIENT_STATUS_OK);
    EXPECT_EQ(pTexture, nullptr);
    const RadientMaterialTextureEntry* pTextureEntry = MaterialView.GetTexture(TextureHandle.Index);
    ASSERT_NE(pTextureEntry, nullptr);
    ASSERT_NE(MaterialView.pTextureIndexByParameter, nullptr);
    EXPECT_EQ(MaterialView.ParameterCount, pMaterial->GetDefinition()->GetParameterCount());
    ASSERT_NE(MaterialView.pTextureIndexByParameter[TextureHandle.Index],
              RadientMaterialAssetView::InvalidTextureIndex);
    EXPECT_EQ(&MaterialView.pTextures[MaterialView.pTextureIndexByParameter[TextureHandle.Index]],
              pTextureEntry);
    EXPECT_EQ(pTextureEntry->ParameterIndex, TextureHandle.Index);
    EXPECT_EQ(pTextureEntry->ArrayIndex, 0u);
    EXPECT_EQ(pTextureEntry->pTexture, nullptr);

    RadientMaterialParameterHandle BaseColorFactorHandle;
    ASSERT_EQ(pMaterial->GetDefinition()->FindParameter("BaseColorFactor", &BaseColorFactorHandle),
              RADIENT_STATUS_OK);
    EXPECT_EQ(MaterialView.pTextureIndexByParameter[BaseColorFactorHandle.Index],
              RadientMaterialAssetView::InvalidTextureIndex);

    RefCntAutoPtr<IRadientMaterialAsset> pSecondMaterial =
        CreateTestMaterial(*pMaterialManager, Values);
    ASSERT_NE(pSecondMaterial, nullptr);
    EXPECT_NE(pSecondMaterial, pMaterial);
    EXPECT_EQ(pSecondMaterial->GetDefinition(), pMaterial->GetDefinition());
}

TEST(RadientMaterialAssetManagerTest, MaterialOwnsItsNameIndependentlyOfDefinition)
{
    auto Manager = RadientMaterialAssetManager::Create();
    ASSERT_NE(Manager, nullptr);
    auto Unnamed = CreateTestMaterial(*Manager);
    ASSERT_NE(Unnamed, nullptr);
    EXPECT_EQ(Unnamed->GetName(), nullptr);

    RefCntAutoPtr<IRadientMaterialAsset> Named;
    char                                 Name[] = "Brushed steel";
    ASSERT_EQ(Manager->CreateMaterial({Unnamed->GetDefinition(), Name}, &Named), RADIENT_STATUS_OK);
    Name[0] = 'X';
    ASSERT_NE(Named, nullptr);
    EXPECT_STREQ(Named->GetName(), "Brushed steel");
    EXPECT_EQ(Named->GetDefinition(), Unnamed->GetDefinition());
    EXPECT_EQ(Unnamed->GetName(), nullptr);
}

TEST(RadientMaterialAssetManagerTest, MaterialsFromCachedDefinitionHaveDistinctIdentity)
{
    RadientMaterialAssetManagerSharedPtr pMaterialManager = RadientMaterialAssetManager::Create();
    ASSERT_NE(pMaterialManager, nullptr);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterialA =
        CreateTestMaterial(*pMaterialManager);
    RefCntAutoPtr<IRadientMaterialAsset> pMaterialB =
        CreateTestMaterial(*pMaterialManager);
    ASSERT_NE(pMaterialA, nullptr);
    ASSERT_NE(pMaterialB, nullptr);
    EXPECT_NE(pMaterialA, pMaterialB);
    EXPECT_NE(pMaterialA->GetReference(), pMaterialB->GetReference());
    EXPECT_EQ(pMaterialA->GetDefinition(), pMaterialB->GetDefinition());

    const RadientMaterialAssetView ViewA =
        RadientMaterialAssetManager::GetMaterialView(pMaterialA);
    const RadientMaterialAssetView ViewB =
        RadientMaterialAssetManager::GetMaterialView(pMaterialB);
    ASSERT_TRUE(ViewA);
    ASSERT_TRUE(ViewB);

    EXPECT_EQ(ViewA.pMaterial, pMaterialA);
    EXPECT_EQ(ViewB.pMaterial, pMaterialB);
    EXPECT_EQ(ViewA.TextureCount, ViewB.TextureCount);
    EXPECT_EQ(ViewA.ParameterCount, ViewB.ParameterCount);
}

TEST(RadientMaterialAssetManagerTest, TracksEffectiveMaterialChanges)
{
    RadientMaterialAssetManagerSharedPtr pMaterialManager = RadientMaterialAssetManager::Create();
    ASSERT_NE(pMaterialManager, nullptr);
    EXPECT_EQ(pMaterialManager->GetMaterialChangeRevision(), 0u);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial =
        CreateUninitializedTestMaterial(*pMaterialManager);
    ASSERT_NE(pMaterial, nullptr);
    const RadientMaterialDetail::MaterialStorage* const pStorage =
        GetMaterialStorage(pMaterial);
    ASSERT_NE(pStorage, nullptr);

    const auto ExpectVersions =
        [&](Uint64 Version,
            Uint64 ShaderDataVersion,
            Uint64 TextureBindingsVersion,
            Uint64 RenderStateVersion) {
            const RadientMaterialDetail::MaterialChangeVersions& Versions =
                pStorage->GetChangeVersions();
            EXPECT_EQ(Versions.Version, Version);
            EXPECT_EQ(Versions.ShaderDataVersion, ShaderDataVersion);
            EXPECT_EQ(Versions.TextureBindingsVersion, TextureBindingsVersion);
            EXPECT_EQ(Versions.RenderStateVersion, RenderStateVersion);
            EXPECT_EQ(pMaterial->GetVersion(), Version);
        };

    ExpectVersions(1, 1, 1, 1);
    EXPECT_NE(pStorage->GetIdentity().ID, RadientMaterialDetail::InvalidMaterialID);
    EXPECT_NE(pStorage->GetIdentity().pChangeTracker, nullptr);
    EXPECT_EQ(pMaterialManager->GetMaterialChangeRevision(), 0u);

    RadientMaterialParameterHandle BaseColorHandle;
    ASSERT_EQ(pMaterial->GetDefinition()->FindParameter(
                  RadientStandardMaterialBaseColorFactorName,
                  &BaseColorHandle),
              RADIENT_STATUS_OK);

    const RadientFloat4 BaseColor{0.25f, 0.5f, 0.75f, 1.f};
    {
        RefCntAutoPtr<IRadientMaterialWriter> pWriter;
        ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriter->SetParameter(BaseColorHandle, BaseColor), RADIENT_STATUS_OK);
        EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);
    }
    ExpectVersions(2, 2, 1, 1);
    EXPECT_EQ(pMaterialManager->GetMaterialChangeRevision(), 1u);

    // A fresh writer records the assignment, but Commit() detects that it does
    // not effectively change the material.
    {
        RefCntAutoPtr<IRadientMaterialWriter> pWriter;
        ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriter->SetParameter(BaseColorHandle, BaseColor), RADIENT_STATUS_OK);
        EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_NO_CHANGE);
    }
    ExpectVersions(2, 2, 1, 1);
    EXPECT_EQ(pMaterialManager->GetMaterialChangeRevision(), 1u);

    {
        RefCntAutoPtr<IRadientMaterialWriter> pWriter;
        ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
        RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{
            pWriter.RawPtr(), IID_RadientSurfaceMaterialWriter};
        ASSERT_NE(pSurfaceWriter, nullptr);
        ASSERT_EQ(pSurfaceWriter->SetAlphaCutoff(0.25f), RADIENT_STATUS_OK);
        EXPECT_EQ(pSurfaceWriter->Commit(), RADIENT_STATUS_OK);
    }
    ExpectVersions(3, 3, 1, 1);
    EXPECT_EQ(pMaterialManager->GetMaterialChangeRevision(), 2u);

    {
        RefCntAutoPtr<IRadientMaterialWriter> pWriter;
        ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
        RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{
            pWriter.RawPtr(), IID_RadientSurfaceMaterialWriter};
        ASSERT_NE(pSurfaceWriter, nullptr);
        ASSERT_EQ(pSurfaceWriter->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT),
                  RADIENT_STATUS_OK);
        const RadientFloat4 UpdatedBaseColor{0.5f, 0.25f, 0.75f, 1.f};
        ASSERT_EQ(pSurfaceWriter->SetParameter(BaseColorHandle, UpdatedBaseColor), RADIENT_STATUS_OK);
        EXPECT_EQ(pSurfaceWriter->Commit(), RADIENT_STATUS_OK);
    }
    ExpectVersions(4, 4, 1, 2);
    EXPECT_EQ(pMaterialManager->GetMaterialChangeRevision(), 3u);

    {
        RefCntAutoPtr<IRadientMaterialWriter> pWriter;
        ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
        RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{
            pWriter.RawPtr(), IID_RadientSurfaceMaterialWriter};
        ASSERT_NE(pSurfaceWriter, nullptr);
        ASSERT_EQ(pSurfaceWriter->SetDoubleSided(True), RADIENT_STATUS_OK);
        EXPECT_EQ(pSurfaceWriter->Commit(), RADIENT_STATUS_OK);
    }
    ExpectVersions(5, 4, 1, 3);
    EXPECT_EQ(pMaterialManager->GetMaterialChangeRevision(), 4u);

    RadientMaterialParameterHandle TextureHandle;
    ASSERT_EQ(pMaterial->GetDefinition()->FindParameter(
                  RadientStandardMaterialBaseColorTextureName,
                  &TextureHandle),
              RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientTextureAsset> pTexture =
        Testing::MakeTestTextureAsset("texture://change-tracking");
    {
        RefCntAutoPtr<IRadientMaterialWriter> pWriter;
        ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriter->SetTexture(TextureHandle, 0, pTexture), RADIENT_STATUS_OK);
        EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);
    }
    ExpectVersions(6, 5, 2, 3);
    EXPECT_EQ(pMaterialManager->GetMaterialChangeRevision(), 5u);
}

TEST(RadientMaterialAssetManagerTest, TracksRuntimeSurfaceChangesWithoutReloading)
{
    RadientMaterialAssetManagerSharedPtr pMaterialManager = RadientMaterialAssetManager::Create();
    ASSERT_NE(pMaterialManager, nullptr);
    RefCntAutoPtr<IRadientMaterialAsset> pMaterial = CreateUninitializedTestMaterial(*pMaterialManager);
    ASSERT_NE(pMaterial, nullptr);
    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurface{pMaterial, IID_RadientSurfaceMaterialAsset};
    ASSERT_NE(pSurface, nullptr);
    const RadientMaterialDetail::MaterialStorage* const pStorage = GetMaterialStorage(pMaterial);
    ASSERT_NE(pStorage, nullptr);

    // Seal initialization before editing render state. These changes must retain
    // ready material status and publish only the versions they actually affect.
    ASSERT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
    ASSERT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(&pWriter), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{pWriter, IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(pSurfaceWriter, nullptr);

    struct Update
    {
        RADIENT_MATERIAL_SURFACE_MODE SurfaceMode;
        Bool                          DoubleSided;
        Uint64                        ShaderDataVersion;
    };
    const Update Updates[] = {
        {RADIENT_MATERIAL_SURFACE_MODE_MASKED, False, 2},
        {RADIENT_MATERIAL_SURFACE_MODE_MASKED, True, 2},
        {RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT, True, 3},
        {RADIENT_MATERIAL_SURFACE_MODE_OPAQUE, False, 4},
    };
    Uint64 Revision = 0;
    for (const Update& State : Updates)
    {
        SCOPED_TRACE(Revision);
        ASSERT_EQ(pSurfaceWriter->SetSurfaceMode(State.SurfaceMode), RADIENT_STATUS_OK);
        ASSERT_EQ(pSurfaceWriter->SetDoubleSided(State.DoubleSided), RADIENT_STATUS_OK);
        ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);
        ++Revision;

        const RadientMaterialDetail::MaterialChangeVersions& Versions = pStorage->GetChangeVersions();
        EXPECT_EQ(Versions.Version, Revision + 1);
        EXPECT_EQ(Versions.ShaderDataVersion, State.ShaderDataVersion);
        EXPECT_EQ(Versions.RenderStateVersion, Revision + 1);
        EXPECT_EQ(Versions.TextureBindingsVersion, 1u);
        EXPECT_EQ(pMaterial->GetVersion(), Revision + 1);
        EXPECT_EQ(pMaterialManager->GetMaterialChangeRevision(), Revision);
        EXPECT_EQ(pSurface->GetSurfaceMode(), State.SurfaceMode);
        EXPECT_EQ(pSurface->IsDoubleSided(), State.DoubleSided);
        EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
        EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_OK);

        // Repeating assignments through the reusable writer must not invalidate
        // shader data, render state, or the manager's unchanged-frame fast path.
        ASSERT_EQ(pSurfaceWriter->SetSurfaceMode(State.SurfaceMode), RADIENT_STATUS_OK);
        ASSERT_EQ(pSurfaceWriter->SetDoubleSided(State.DoubleSided), RADIENT_STATUS_OK);
        EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_NO_CHANGE);
        EXPECT_EQ(Versions.Version, Revision + 1);
        EXPECT_EQ(Versions.ShaderDataVersion, State.ShaderDataVersion);
        EXPECT_EQ(Versions.RenderStateVersion, Revision + 1);
        EXPECT_EQ(Versions.TextureBindingsVersion, 1u);
        EXPECT_EQ(pMaterialManager->GetMaterialChangeRevision(), Revision);
    }
}

TEST(RadientMaterialAssetManagerTest, MaterialChangeIdentitiesAreManagerScoped)
{
    RadientMaterialAssetManagerSharedPtr pFirstManager = RadientMaterialAssetManager::Create();
    ASSERT_NE(pFirstManager, nullptr);
    RefCntAutoPtr<IRadientMaterialAsset> pFirstMaterial =
        CreateUninitializedTestMaterial(*pFirstManager);
    RefCntAutoPtr<IRadientMaterialAsset> pSecondMaterial =
        CreateUninitializedTestMaterial(*pFirstManager);
    ASSERT_NE(pFirstMaterial, nullptr);
    ASSERT_NE(pSecondMaterial, nullptr);

    const RadientMaterialDetail::MaterialStorage* const pFirstStorage =
        GetMaterialStorage(pFirstMaterial);
    const RadientMaterialDetail::MaterialStorage* const pSecondStorage =
        GetMaterialStorage(pSecondMaterial);
    ASSERT_NE(pFirstStorage, nullptr);
    ASSERT_NE(pSecondStorage, nullptr);
    EXPECT_EQ(pFirstStorage->GetIdentity().pChangeTracker,
              pSecondStorage->GetIdentity().pChangeTracker);
    EXPECT_NE(pFirstStorage->GetIdentity().ID,
              pSecondStorage->GetIdentity().ID);

    RadientMaterialAssetManagerSharedPtr pOtherManager = RadientMaterialAssetManager::Create();
    ASSERT_NE(pOtherManager, nullptr);
    RefCntAutoPtr<IRadientMaterialAsset> pOtherMaterial =
        CreateUninitializedTestMaterial(*pOtherManager);
    ASSERT_NE(pOtherMaterial, nullptr);
    const RadientMaterialDetail::MaterialStorage* const pOtherStorage =
        GetMaterialStorage(pOtherMaterial);
    ASSERT_NE(pOtherStorage, nullptr);
    EXPECT_NE(pFirstStorage->GetIdentity().pChangeTracker,
              pOtherStorage->GetIdentity().pChangeTracker);
}

TEST(RadientMaterialAssetManagerTest, MaterialChangeTrackerOutlivesManager)
{
    RefCntAutoPtr<IRadientMaterialAsset>                        pMaterial;
    std::weak_ptr<RadientMaterialDetail::MaterialChangeTracker> WeakTracker;
    {
        RadientMaterialAssetManagerSharedPtr pMaterialManager = RadientMaterialAssetManager::Create();
        ASSERT_NE(pMaterialManager, nullptr);
        pMaterial = CreateUninitializedTestMaterial(*pMaterialManager);
        ASSERT_NE(pMaterial, nullptr);

        const RadientMaterialDetail::MaterialStorage* const pStorage =
            GetMaterialStorage(pMaterial);
        ASSERT_NE(pStorage, nullptr);
        WeakTracker = pStorage->GetIdentity().pChangeTracker;
    }

    std::shared_ptr<RadientMaterialDetail::MaterialChangeTracker> pTracker = WeakTracker.lock();
    ASSERT_NE(pTracker, nullptr);
    EXPECT_EQ(pTracker->GetRevision(), 0u);

    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    ASSERT_EQ(pMaterial->CreateWriter(pWriter.GetAddressOfEmpty()), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> pSurfaceWriter{
        pWriter.RawPtr(), IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(pSurfaceWriter, nullptr);
    ASSERT_EQ(pSurfaceWriter->SetDoubleSided(True), RADIENT_STATUS_OK);
    EXPECT_EQ(pSurfaceWriter->Commit(), RADIENT_STATUS_OK);
    EXPECT_EQ(pTracker->GetRevision(), 1u);

    pSurfaceWriter.Release();
    pWriter.Release();
    pMaterial.Release();
    pTracker.reset();
    EXPECT_TRUE(WeakTracker.expired());
}

TEST(RadientMaterialAssetManagerTest, CreateMaterialPreservesGenericTextureLayout)
{
    std::array<RadientMaterialParameterDesc, 4> Parameters{};
    Parameters[0].Name      = "LeadingValue";
    Parameters[0].Type      = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT;
    Parameters[1].Name      = "TextureArray";
    Parameters[1].Type      = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
    Parameters[1].ArraySize = 2;
    Parameters[2].Name      = "MiddleValue";
    Parameters[2].Type      = RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT3;
    Parameters[3].Name      = "SingleTexture";
    Parameters[3].Type      = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;

    RadientComputeMaterialDefinitionDesc DefinitionDesc{};
    DefinitionDesc.Name           = "Generic material asset test definition";
    DefinitionDesc.Reference      = {"material-definition://generic-asset-test", 1};
    DefinitionDesc.pParameters    = Parameters.data();
    DefinitionDesc.ParameterCount = static_cast<Uint32>(Parameters.size());

    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    ASSERT_EQ(RadientMaterialAssetManager::CreateDefinition(
                  DefinitionDesc, pDefinition.GetAddressOfEmpty()),
              RADIENT_STATUS_OK);

    RadientMaterialAssetManagerSharedPtr pMaterialManager = RadientMaterialAssetManager::Create();
    ASSERT_NE(pMaterialManager, nullptr);
    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(pMaterialManager->CreateMaterial({pDefinition}, pMaterial.GetAddressOfEmpty()),
              RADIENT_STATUS_OK);

    EXPECT_EQ(pMaterial->GetDefinition(), pDefinition);
    const RadientMaterialAssetView MaterialView =
        RadientMaterialAssetManager::GetMaterialView(pMaterial);
    ASSERT_TRUE(MaterialView);
    EXPECT_EQ(MaterialView.pMaterial, pMaterial);
    ASSERT_EQ(MaterialView.ParameterCount, Parameters.size());
    ASSERT_EQ(MaterialView.TextureCount, 3u);
    ASSERT_NE(MaterialView.pTextureIndexByParameter, nullptr);
    EXPECT_EQ(MaterialView.pTextureIndexByParameter[0], RadientMaterialAssetView::InvalidTextureIndex);
    EXPECT_EQ(MaterialView.pTextureIndexByParameter[1], 0u);
    EXPECT_EQ(MaterialView.pTextureIndexByParameter[2], RadientMaterialAssetView::InvalidTextureIndex);
    EXPECT_EQ(MaterialView.pTextureIndexByParameter[3], 2u);

    const RadientMaterialTextureEntry* pArrayEntry0 = MaterialView.GetTexture(1, 0);
    const RadientMaterialTextureEntry* pArrayEntry1 = MaterialView.GetTexture(1, 1);
    const RadientMaterialTextureEntry* pSingleEntry = MaterialView.GetTexture(3, 0);
    ASSERT_NE(pArrayEntry0, nullptr);
    ASSERT_NE(pArrayEntry1, nullptr);
    ASSERT_NE(pSingleEntry, nullptr);
    EXPECT_EQ(pArrayEntry0->pTexture, nullptr);
    EXPECT_EQ(pArrayEntry1->pTexture, nullptr);
    EXPECT_EQ(pSingleEntry->pTexture, nullptr);
}

TEST(RadientMaterialAssetManagerTest, CreateMaterialStoresUsedTextures)
{
    RadientMaterialAssetManagerSharedPtr pMaterialManager = RadientMaterialAssetManager::Create();
    ASSERT_NE(pMaterialManager, nullptr);

    RefCntAutoPtr<IRadientTextureAsset> pBaseColorTexture =
        Testing::MakeTestTextureAsset("texture://base-color");

    TestMaterialValues Values;
    Values.pBaseColorTexture = pBaseColorTexture;
    RefCntAutoPtr<IRadientMaterialAsset> pMaterial =
        CreateTestMaterial(*pMaterialManager, Values);
    ASSERT_NE(pMaterial, nullptr);

    RadientMaterialParameterHandle BaseColorTextureHandle;
    ASSERT_EQ(pMaterial->GetDefinition()->FindParameter("BaseColorTexture", &BaseColorTextureHandle),
              RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientTextureAsset> pStoredTexture;
    ASSERT_EQ(pMaterial->GetTexture(BaseColorTextureHandle, 0, pStoredTexture.GetAddressOfEmpty()),
              RADIENT_STATUS_OK);
    EXPECT_EQ(pStoredTexture, pBaseColorTexture);

    RadientMaterialParameterHandle NormalTextureHandle;
    ASSERT_EQ(pMaterial->GetDefinition()->FindParameter("NormalTexture", &NormalTextureHandle),
              RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientTextureAsset> pNormalTexture;
    EXPECT_EQ(pMaterial->GetTexture(NormalTextureHandle, 0, pNormalTexture.GetAddressOfEmpty()),
              RADIENT_STATUS_OK);
    EXPECT_EQ(pNormalTexture, nullptr);
    EXPECT_EQ(GetMaterialParameter<Int32>(*pMaterial, RadientStandardMaterialNormalTextureUVSelectorName), -1);

    EXPECT_EQ(GetMaterialParameter<Int32>(*pMaterial, RadientStandardMaterialBaseColorTextureUVSelectorName), 0);

    RefCntAutoPtr<IRadientMaterialAsset> pMaterialWithoutTextures =
        CreateTestMaterial(*pMaterialManager);
    ASSERT_NE(pMaterialWithoutTextures, nullptr);
    EXPECT_EQ(pMaterialWithoutTextures->GetDefinition(), pMaterial->GetDefinition());
    EXPECT_EQ(GetMaterialParameter<Int32>(*pMaterialWithoutTextures, RadientStandardMaterialBaseColorTextureUVSelectorName), -1);
    EXPECT_EQ(GetMaterialParameter<Int32>(*pMaterialWithoutTextures, RadientStandardMaterialMetallicRoughnessTextureUVSelectorName), -1);
    EXPECT_EQ(GetMaterialParameter<Int32>(*pMaterialWithoutTextures, RadientStandardMaterialNormalTextureUVSelectorName), -1);
    EXPECT_EQ(GetMaterialParameter<Int32>(*pMaterialWithoutTextures, RadientStandardMaterialOcclusionTextureUVSelectorName), -1);
    EXPECT_EQ(GetMaterialParameter<Int32>(*pMaterialWithoutTextures, RadientStandardMaterialEmissiveTextureUVSelectorName), -1);
}

// Invalid creation arguments must leave the material and any requested writer empty.
TEST(RadientMaterialAssetManagerTest, CreateMaterialRejectsInvalidArguments)
{
    RadientMaterialAssetManagerSharedPtr pMaterialManager = RadientMaterialAssetManager::Create();
    ASSERT_NE(pMaterialManager, nullptr);

    RefCntAutoPtr<IRadientMaterialAsset> pExistingMaterial =
        CreateTestMaterial(*pMaterialManager, MakeTestMaterialValues());
    ASSERT_NE(pExistingMaterial, nullptr);
    IRadientMaterialDefinitionAsset* const pDefinition = pExistingMaterial->GetDefinition();
    ASSERT_NE(pDefinition, nullptr);
    EXPECT_EQ(pMaterialManager->CreateMaterial({pDefinition}, nullptr), RADIENT_STATUS_INVALID_ARGUMENT);
    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    EXPECT_EQ(pMaterialManager->CreateMaterial({}, &pMaterial), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pMaterial, nullptr);

    RefCntAutoPtr<IRadientMaterialWriter> pInitialWriter;
    EXPECT_EQ(pMaterialManager->CreateMaterial({pDefinition}, nullptr, nullptr, &pInitialWriter, /*ReadOnly=*/true),
              RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pInitialWriter, nullptr);
    EXPECT_EQ(pMaterialManager->CreateMaterial({}, &pMaterial, nullptr, &pInitialWriter, /*ReadOnly=*/true),
              RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pMaterial, nullptr);
    EXPECT_EQ(pInitialWriter, nullptr);
}

TEST(RadientMaterialAssetManagerTest, MaterialHandleMayOutliveManager)
{
    const TestMaterialValues Values = MakeTestMaterialValues();

    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    {
        RadientMaterialAssetManagerSharedPtr pMaterialManager = RadientMaterialAssetManager::Create();
        ASSERT_NE(pMaterialManager, nullptr);

        pMaterial =
            CreateTestMaterial(*pMaterialManager, Values);
        ASSERT_NE(pMaterial, nullptr);
    }

    // The asset owns its payload, so the material must remain readable after
    // the manager that created it has been destroyed.
    EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_OK);

    VerifyTestMaterial(pMaterial, Values);

    const RadientMaterialAssetView MaterialView = RadientMaterialAssetManager::GetMaterialView(pMaterial);
    ASSERT_TRUE(MaterialView);
    EXPECT_EQ(MaterialView.pMaterial, pMaterial);
}

struct TestMaterialDependency final : ObjectBase<IRadientAssetDependency>
{
    using TBase = ObjectBase<IRadientAssetDependency>;
    using TBase::TBase;
    IMPLEMENT_QUERY_INTERFACE_IN_PLACE(IID_RadientAssetDependency, TBase)

    std::atomic<RADIENT_STATUS> InputStatus{RADIENT_STATUS_OK};
    std::atomic<RADIENT_STATUS> ProducerStatus{RADIENT_STATUS_PENDING};
    mutable std::atomic<Uint32> Queries{0};

    RADIENT_STATUS DILIGENT_CALL_TYPE GetStatus() const noexcept override
    {
        ++Queries;
        return CombineDependencyStatus(InputStatus.load(), ProducerStatus.load());
    }
};

template <typename DefinitionDescType>
RefCntAutoPtr<IRadientMaterialDefinitionAsset> CreateSingleParameterDefinition(const RadientMaterialParameterDesc& Parameter)
{
    DefinitionDescType Desc;
    Desc.pParameters    = &Parameter;
    Desc.ParameterCount = 1;
    RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
    EXPECT_EQ(RadientMaterialAssetManager::CreateDefinition(Desc, &pDefinition), RADIENT_STATUS_OK);
    return pDefinition;
}

void ExpectMaterialEditAccess(IRadientMaterialAsset& Material, bool Editable)
{
    EXPECT_EQ(Material.IsReadOnly(), !Editable);
    RefCntAutoPtr<IRadientMaterialWriter> pWriter;
    EXPECT_EQ(Material.CreateWriter(&pWriter), Editable ? RADIENT_STATUS_OK : RADIENT_STATUS_INVALID_OPERATION);
    EXPECT_EQ(pWriter != nullptr, Editable);
    RefCntAutoPtr<IRadientAnimationDestination> pDestination{&Material, IID_RadientAnimationDestination};
    EXPECT_EQ(pDestination != nullptr, Editable);
}

// An untextured material stays editable while it waits, then caches the producer's result.
TEST(RadientMaterialAssetManagerTest, ExternalDependencyGatesUntexturedMaterial)
{
    const RefCntAutoPtr<RadientAssetManagerImpl> pManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pManager, nullptr);
    const RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateSingleParameterDefinition<RadientComputeMaterialDefinitionDesc>({"Value", RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT});
    ASSERT_NE(pDefinition, nullptr);

    for (const RADIENT_STATUS Result : {RADIENT_STATUS_OK, RADIENT_STATUS_FAILED, RADIENT_STATUS_CANCELLED, RADIENT_STATUS_NOT_FOUND})
    {
        SCOPED_TRACE(Result);
        RefCntAutoPtr<TestMaterialDependency> pDependency{MakeNewRCObj<TestMaterialDependency>()()};
        RefCntAutoPtr<IRadientMaterialAsset>  pMaterial;
        pDependency->InputStatus = RADIENT_STATUS_PENDING;
        ASSERT_EQ(pManager->CreateMaterial({pDefinition}, &pMaterial, pDependency), RADIENT_STATUS_OK);
        ASSERT_NE(pMaterial, nullptr);
        ExpectMaterialEditAccess(*pMaterial, true);
        EXPECT_EQ(pDependency->Queries.load(), 0u);
        EXPECT_EQ(pDependency->GetReferenceCounters()->GetNumStrongRefs(), 2);
        EXPECT_EQ(GetRadientAssetLoadStatus(pMaterial), RADIENT_STATUS_PENDING);
        EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_PENDING);
        EXPECT_FALSE(RadientMaterialAssetManager::GetMaterialView(pMaterial));

        // Both inputs must complete before the material becomes available.
        pDependency->ProducerStatus = RADIENT_STATUS_OK;
        ASSERT_EQ(GetRadientAssetLoadStatus(pMaterial), RADIENT_STATUS_PENDING);
        ExpectMaterialEditAccess(*pMaterial, true);
        pDependency->InputStatus = Result;
        ASSERT_EQ(GetRadientAssetLoadStatus(pMaterial), Result);
        const Uint32 Queries = pDependency->Queries.load();
        EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), Result);
        EXPECT_EQ(static_cast<bool>(RadientMaterialAssetManager::GetMaterialView(pMaterial)), Result == RADIENT_STATUS_OK);
        EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), Result);
        ExpectMaterialEditAccess(*pMaterial, true);
        EXPECT_EQ(pDependency->Queries.load(), Queries);
        EXPECT_EQ(pDependency->GetReferenceCounters()->GetNumStrongRefs(), 1);
    }
}

// A producer can populate a read-only material after polling starts without enabling client edits.
TEST(RadientMaterialAssetManagerTest, InitialWriterPopulatesReadOnlyMaterial)
{
    const RefCntAutoPtr<RadientAssetManagerImpl> pManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pManager, nullptr);
    const RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateSingleParameterDefinition<RadientComputeMaterialDefinitionDesc>({"Value", RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT});
    ASSERT_NE(pDefinition, nullptr);

    RefCntAutoPtr<TestMaterialDependency> pDependency{MakeNewRCObj<TestMaterialDependency>()()};
    RefCntAutoPtr<IRadientMaterialAsset>  pMaterial;
    RefCntAutoPtr<IRadientMaterialWriter> pInitialWriter;
    ASSERT_EQ(pManager->CreateMaterial({pDefinition}, &pMaterial, pDependency, &pInitialWriter, /*ReadOnly=*/true),
              RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);
    ASSERT_NE(pInitialWriter, nullptr);
    ExpectMaterialEditAccess(*pMaterial, false);
    EXPECT_EQ(pDependency->Queries.load(), 0u);
    ASSERT_EQ(GetRadientAssetLoadStatus(pMaterial), RADIENT_STATUS_PENDING);

    const Uint64 Version = pMaterial->GetVersion();
    ASSERT_EQ(SetMaterialParameter(*pDefinition, *pInitialWriter, "Value", 0.75f), RADIENT_STATUS_OK);
    ASSERT_EQ(pInitialWriter->Commit(), RADIENT_STATUS_OK);
    EXPECT_EQ(pMaterial->GetVersion(), Version + 1);
    const RefCntWeakPtr<IRadientMaterialWriter> WeakWriter{pInitialWriter};
    pInitialWriter.Release();
    EXPECT_FALSE(WeakWriter.IsValid());
    EXPECT_EQ(GetRadientAssetLoadStatus(pMaterial), RADIENT_STATUS_PENDING);
    EXPECT_FALSE(RadientMaterialAssetManager::GetMaterialView(pMaterial));

    pDependency->ProducerStatus = RADIENT_STATUS_OK;
    ASSERT_EQ(GetRadientAssetLoadStatus(pMaterial), RADIENT_STATUS_OK);
    ASSERT_TRUE(RadientMaterialAssetManager::GetMaterialView(pMaterial));
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "Value"), 0.75f);
    ExpectMaterialEditAccess(*pMaterial, false);
}

// A synchronous producer may also request an initial writer without restricting client edits.
TEST(RadientMaterialAssetManagerTest, InitialWriterPreservesEditableAccess)
{
    const RadientMaterialAssetManagerSharedPtr pManager = RadientMaterialAssetManager::Create();
    ASSERT_NE(pManager, nullptr);
    const RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateSingleParameterDefinition<RadientPostProcessMaterialDefinitionDesc>({"Value", RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT});
    ASSERT_NE(pDefinition, nullptr);

    RefCntAutoPtr<IRadientMaterialAsset>  pMaterial;
    RefCntAutoPtr<IRadientMaterialWriter> pInitialWriter;
    ASSERT_EQ(pManager->CreateMaterial({pDefinition}, &pMaterial, nullptr, &pInitialWriter),
              RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);
    ASSERT_NE(pInitialWriter, nullptr);
    ASSERT_EQ(SetMaterialParameter(*pDefinition, *pInitialWriter, "Value", 0.5f), RADIENT_STATUS_OK);
    ASSERT_EQ(pInitialWriter->Commit(), RADIENT_STATUS_OK);
    pInitialWriter.Release();
    EXPECT_EQ(GetRadientAssetLoadStatus(pMaterial), RADIENT_STATUS_OK);
    EXPECT_FLOAT_EQ(GetMaterialParameter<Float32>(*pMaterial, "Value"), 0.5f);
    ExpectMaterialEditAccess(*pMaterial, true);
}

// Destroying a material or rejecting its creation must leave no outstanding dependency reference.
TEST(RadientMaterialAssetManagerTest, PendingDependencyLifetime)
{
    const RefCntAutoPtr<RadientAssetManagerImpl> pManager = RadientAssetManagerImpl::Create({});
    ASSERT_NE(pManager, nullptr);
    const RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateSingleParameterDefinition<RadientComputeMaterialDefinitionDesc>({"Value", RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT});
    ASSERT_NE(pDefinition, nullptr);

    RefCntAutoPtr<TestMaterialDependency> pPending{MakeNewRCObj<TestMaterialDependency>()()};
    RefCntAutoPtr<IRadientMaterialAsset>  pMaterial;
    ASSERT_EQ(pManager->CreateMaterial({pDefinition}, &pMaterial, pPending), RADIENT_STATUS_OK);
    const RefCntWeakPtr<TestMaterialDependency> WeakPending{pPending};
    pPending.Release();
    EXPECT_TRUE(WeakPending.IsValid());
    pMaterial.Release();
    EXPECT_FALSE(WeakPending.IsValid());

    ASSERT_EQ(pManager->Stop(nullptr), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientAssetDependency> pRejectedDependency{MakeNewRCObj<TestMaterialDependency>()()};
    RefCntAutoPtr<IRadientMaterialWriter>  pInitialWriter;
    EXPECT_EQ(pManager->CreateMaterial({pDefinition}, &pMaterial, pRejectedDependency, &pInitialWriter, /*ReadOnly=*/true),
              RADIENT_STATUS_INVALID_OPERATION);
    EXPECT_EQ(pMaterial, nullptr);
    EXPECT_EQ(pInitialWriter, nullptr);
    EXPECT_EQ(pRejectedDependency->GetReferenceCounters()->GetNumStrongRefs(), 1);
}

// Concurrent status and view queries must return promptly while one thread polls the dependency.
TEST(RadientMaterialAssetManagerTest, ConcurrentLoadQueriesShareOneExternalPoll)
{
    struct Dependency final : ObjectBase<IRadientAssetDependency>
    {
        using TBase = ObjectBase<IRadientAssetDependency>;
        using TBase::TBase;
        IMPLEMENT_QUERY_INTERFACE_IN_PLACE(IID_RadientAssetDependency, TBase)

        mutable std::promise<void>  Started;
        mutable std::promise<void>  Resume;
        mutable std::atomic<Uint32> Queries{0};

        RADIENT_STATUS DILIGENT_CALL_TYPE GetStatus() const noexcept override
        {
            if (++Queries != 1)
                return RADIENT_STATUS_OK;

            // Bound the pause so a query waiting on the scanner cannot deadlock the test.
            const std::future<void> ResumeFuture = Resume.get_future();
            Started.set_value();
            return ResumeFuture.wait_for(std::chrono::seconds{5}) == std::future_status::ready ?
                RADIENT_STATUS_OK :
                RADIENT_STATUS_FAILED;
        }
    };

    const RadientMaterialAssetManagerSharedPtr pManager = RadientMaterialAssetManager::Create();
    ASSERT_NE(pManager, nullptr);
    const RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateSingleParameterDefinition<RadientComputeMaterialDefinitionDesc>({"Value", RADIENT_MATERIAL_PARAMETER_TYPE_FLOAT});
    ASSERT_NE(pDefinition, nullptr);

    RefCntAutoPtr<Dependency>            pDependency{MakeNewRCObj<Dependency>()()};
    RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
    ASSERT_EQ(pManager->CreateMaterial({pDefinition}, &pMaterial, pDependency, nullptr, /*ReadOnly=*/true), RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);

    const std::future<void>     Started = pDependency->Started.get_future();
    std::future<RADIENT_STATUS> Worker  = std::async(std::launch::async, [&pMaterial]() {
        return RadientMaterialAssetManager::GetLoadStatus(pMaterial);
    });
    ASSERT_EQ(Started.wait_for(std::chrono::seconds{5}), std::future_status::ready)
        << "The worker never entered the dependency poll";
    EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_PENDING);
    EXPECT_FALSE(RadientMaterialAssetManager::GetMaterialView(pMaterial));
    ExpectMaterialEditAccess(*pMaterial, false);
    pDependency->Resume.set_value();
    EXPECT_EQ(Worker.get(), RADIENT_STATUS_OK) << "The dependency timed out waiting for concurrent queries to return";
    ExpectMaterialEditAccess(*pMaterial, false);
    EXPECT_EQ(pDependency->Queries.load(), 1u);
    const RefCntWeakPtr<Dependency> WeakDependency{pDependency};
    pDependency.Release();
    EXPECT_FALSE(WeakDependency.IsValid());
    EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
}

class RadientMaterialTextureSelectionTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        m_pThreadPool      = CreateThreadPool(ThreadPoolCreateInfo{0});
        m_pTextureManager  = RadientTextureAssetManager::Create({});
        m_pMaterialManager = RadientMaterialAssetManager::Create();
        ASSERT_NE(m_pThreadPool, nullptr);
        ASSERT_NE(m_pTextureManager, nullptr);
        ASSERT_NE(m_pMaterialManager, nullptr);
    }

    RefCntAutoPtr<IRadientTextureAsset> LoadTexture(bool Fail = false)
    {
        const std::array<Uint8, 4>            Pixels{255, 255, 255, 255};
        const RefCntAutoPtr<IRadientDataBlob> pBlob = Testing::MakeTestDataBlob(Pixels.data(), Pixels.size());
        RadientTextureDataX                   TextureData{1, 1, RADIENT_TEXTURE_FORMAT_RGBA8_UNORM};
        TextureData.AddMip(pBlob);
        RadientTextureLoadInfoX LoadInfo;
        LoadInfo.SetTextureData(TextureData);

        RefCntAutoPtr<IRadientTextureAsset> pTexture;
        if (Fail)
        {
            RefCntAutoPtr<IThreadPool> pStoppedPool = CreateThreadPool(ThreadPoolCreateInfo{0});
            pStoppedPool->StopThreads();
            Testing::TestingEnvironment::ErrorScope ExpectedError{"Enqueue on a stopped ThreadPool"};
            EXPECT_EQ(m_pTextureManager->LoadTexture(*pStoppedPool, LoadInfo, &pTexture), RADIENT_STATUS_INVALID_OPERATION);
        }
        else
        {
            EXPECT_EQ(m_pTextureManager->LoadTexture(*m_pThreadPool, LoadInfo, &pTexture), RADIENT_STATUS_PENDING);
        }
        return pTexture;
    }

    RefCntAutoPtr<IRadientMaterialAsset> CreateMaterial(IRadientTextureAsset*    pRequested,
                                                        IRadientTextureAsset*    pFallback    = nullptr,
                                                        Uint32                   TextureCount = 1,
                                                        IRadientAssetDependency* pDependency  = nullptr)
    {
        std::vector<std::string>                  Names(TextureCount);
        std::vector<RadientMaterialParameterDesc> Parameters(TextureCount);
        for (Uint32 Index = 0; Index < TextureCount; ++Index)
        {
            Names[Index]                      = Index == 0 ? "Textures" : "Textures" + std::to_string(Index);
            Parameters[Index].Name            = Names[Index].c_str();
            Parameters[Index].Type            = RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE;
            Parameters[Index].pDefaultTexture = pFallback;
        }
        RadientComputeMaterialDefinitionDesc DefinitionDesc;
        DefinitionDesc.Name           = "Texture selection test";
        DefinitionDesc.pParameters    = Parameters.data();
        DefinitionDesc.ParameterCount = TextureCount;
        RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition;
        EXPECT_EQ(RadientMaterialAssetManager::CreateDefinition(DefinitionDesc, &pDefinition), RADIENT_STATUS_OK);
        if (!pDefinition)
            return {};

        RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
        EXPECT_EQ(m_pMaterialManager->CreateMaterial({pDefinition}, &pMaterial, pDependency), RADIENT_STATUS_OK);
        if (!pMaterial)
            return {};
        RefCntAutoPtr<IRadientMaterialWriter> pWriter;
        EXPECT_EQ(pMaterial->CreateWriter(&pWriter), RADIENT_STATUS_OK);
        if (!pWriter)
            return {};
        for (Uint32 Index = 0; Index < TextureCount; ++Index)
        {
            RadientMaterialParameterHandle Handle;
            EXPECT_EQ(pDefinition->FindParameter(Names[Index].c_str(), &Handle), RADIENT_STATUS_OK);
            EXPECT_EQ(pWriter->SetTexture(Handle, 0, pRequested), RADIENT_STATUS_OK);
        }
        EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);
        return pMaterial;
    }

    RefCntAutoPtr<IThreadPool>           m_pThreadPool;
    RadientTextureAssetManagerSharedPtr  m_pTextureManager;
    RadientMaterialAssetManagerSharedPtr m_pMaterialManager;
};

TEST_F(RadientMaterialTextureSelectionTest, RetriesPendingSelectionAndPublishesTextureOwnership)
{
    const RefCntAutoPtr<IRadientTextureAsset> pTexture = LoadTexture();
    ASSERT_NE(pTexture, nullptr);
    const RefCntAutoPtr<IRadientMaterialAsset> pMaterial = CreateMaterial(pTexture);
    ASSERT_NE(pMaterial, nullptr);

    // A pending scan must release its claim so later queries can retry after
    // the texture worker finishes. View queries must not publish a partial view.
    for (Uint32 Attempt = 0; Attempt < 3; ++Attempt)
    {
        EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_PENDING);
        EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_PENDING);
        EXPECT_FALSE(RadientMaterialAssetManager::GetMaterialView(pMaterial));
    }
    ASSERT_TRUE(m_pThreadPool->ProcessTask(0, false));
    ASSERT_EQ(RadientTextureAssetManager::GetLoadStatus(pTexture), RADIENT_STATUS_OK);

    // The immutable selection owns each texture before CPU readiness is
    // published, without waiting for render-thread view finalization.
    const Int32 ReferenceCount = pTexture->GetReferenceCounters()->GetNumStrongRefs();
    EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
    EXPECT_EQ(pTexture->GetReferenceCounters()->GetNumStrongRefs(), ReferenceCount + 1);
    EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_NO_GPU_DATA);
    const RadientMaterialAssetView View = RadientMaterialAssetManager::GetMaterialView(pMaterial);
    ASSERT_TRUE(View);
    ASSERT_EQ(View.TextureCount, 1u);
    EXPECT_EQ(View.pTextures[0].pTexture, pTexture);
    EXPECT_EQ(pTexture->GetReferenceCounters()->GetNumStrongRefs(), ReferenceCount + 1);
}

// The initial surface writer obeys the same texture freeze as a regular writer.
TEST_F(RadientMaterialTextureSelectionTest, InitialSurfaceWriterRespectsTextureFreeze)
{
    const RefCntAutoPtr<IRadientTextureAsset> pTexture = LoadTexture();
    ASSERT_NE(pTexture, nullptr);
    ASSERT_TRUE(m_pThreadPool->ProcessTask(0, false));
    const RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateSingleParameterDefinition<RadientSurfaceMaterialDefinitionDesc>({"Texture", RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE});
    ASSERT_NE(pDefinition, nullptr);
    RadientMaterialParameterHandle Handle;
    ASSERT_EQ(pDefinition->FindParameter("Texture", &Handle), RADIENT_STATUS_OK);

    RefCntAutoPtr<TestMaterialDependency> pDependency{MakeNewRCObj<TestMaterialDependency>()()};
    RefCntAutoPtr<IRadientMaterialAsset>  pMaterial;
    RefCntAutoPtr<IRadientMaterialWriter> pInitialWriter;
    ASSERT_EQ(m_pMaterialManager->CreateMaterial({pDefinition}, &pMaterial, pDependency, &pInitialWriter, /*ReadOnly=*/true),
              RADIENT_STATUS_OK);
    ASSERT_NE(pMaterial, nullptr);
    ASSERT_NE(pInitialWriter, nullptr);
    ExpectMaterialEditAccess(*pMaterial, false);
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> pWriter{pInitialWriter, IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(pWriter, nullptr);
    pInitialWriter.Release();

    ASSERT_EQ(pWriter->SetTexture(Handle, 0, pTexture), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);
    EXPECT_FALSE(RadientMaterialAssetManager::GetMaterialView(pMaterial));
    ASSERT_EQ(pWriter->SetAlphaCutoff(0.25f), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->Commit(), RADIENT_STATUS_OK);

    // A rejected texture reassignment must leave the entire commit unapplied.
    ASSERT_EQ(pWriter->SetTexture(Handle, 0, nullptr), RADIENT_STATUS_OK);
    ASSERT_EQ(pWriter->SetAlphaCutoff(0.75f), RADIENT_STATUS_OK);
    EXPECT_EQ(pWriter->Commit(), RADIENT_STATUS_INVALID_OPERATION);
    pWriter.Release();
    pDependency->ProducerStatus = RADIENT_STATUS_OK;

    const RadientMaterialAssetView View = RadientMaterialAssetManager::GetMaterialView(pMaterial);
    ASSERT_TRUE(View);
    EXPECT_EQ(View.GetTextureAsset(0), pTexture);
    RefCntAutoPtr<IRadientSurfaceMaterialAsset> pSurface{pMaterial, IID_RadientSurfaceMaterialAsset};
    ASSERT_NE(pSurface, nullptr);
    EXPECT_FLOAT_EQ(pSurface->GetAlphaCutoff(), 0.25f);
    ExpectMaterialEditAccess(*pMaterial, false);
}

// Complete the texture and producer in either order and verify each dependency's lifetime.
TEST_F(RadientMaterialTextureSelectionTest, ExternalDependencyAndTextureMustBothFinish)
{
    for (const bool TextureFirst : {false, true})
    {
        SCOPED_TRACE(TextureFirst);
        const RefCntAutoPtr<IRadientTextureAsset> pTexture = LoadTexture();
        ASSERT_NE(pTexture, nullptr);
        RadientMaterialParameterDesc Parameter{"Texture", RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE};
        Parameter.pDefaultTexture = pTexture;
        const RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
            CreateSingleParameterDefinition<RadientSurfaceMaterialDefinitionDesc>(Parameter);
        ASSERT_NE(pDefinition, nullptr);

        RefCntAutoPtr<TestMaterialDependency> pDependency{MakeNewRCObj<TestMaterialDependency>()()};
        RefCntAutoPtr<IRadientMaterialAsset>  pMaterial;
        ASSERT_EQ(m_pMaterialManager->CreateMaterial({pDefinition}, &pMaterial, pDependency), RADIENT_STATUS_OK);
        ASSERT_NE(pMaterial, nullptr);
        ExpectMaterialEditAccess(*pMaterial, true);

        if (TextureFirst)
        {
            ASSERT_TRUE(m_pThreadPool->ProcessTask(0, false));
        }
        else
        {
            pDependency->ProducerStatus = RADIENT_STATUS_OK;
        }

        EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_PENDING);
        const Uint32 Queries = pDependency->Queries.load();
        EXPECT_EQ(Queries, 1u);
        EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_PENDING);
        EXPECT_FALSE(RadientMaterialAssetManager::GetMaterialView(pMaterial));
        ExpectMaterialEditAccess(*pMaterial, true);

        const RefCntWeakPtr<TestMaterialDependency> WeakDependency{pDependency};
        if (TextureFirst)
        {
            // The producer may release its result before the material polls again.
            pDependency->ProducerStatus = RADIENT_STATUS_OK;
            pDependency.Release();
            ASSERT_TRUE(WeakDependency.IsValid());
        }
        else
        {
            EXPECT_EQ(pDependency->Queries.load(), Queries);
            pDependency.Release();
            EXPECT_FALSE(WeakDependency.IsValid());
            ASSERT_TRUE(m_pThreadPool->ProcessTask(0, false));
        }

        ASSERT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
        EXPECT_FALSE(WeakDependency.IsValid());
        EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_NO_GPU_DATA);
        const RadientMaterialAssetView View = RadientMaterialAssetManager::GetMaterialView(pMaterial);
        ASSERT_TRUE(View);
        EXPECT_EQ(View.GetTextureAsset(0), pTexture);
        ExpectMaterialEditAccess(*pMaterial, true);
    }
}

// Repeated polls must leave ready textures unselected until the producer finishes.
TEST_F(RadientMaterialTextureSelectionTest, ReadyTexturesWaitForExternalDependency)
{
    const RefCntAutoPtr<IRadientTextureAsset> pTexture = LoadTexture();
    ASSERT_NE(pTexture, nullptr);
    ASSERT_TRUE(m_pThreadPool->ProcessTask(0, false));
    ASSERT_EQ(RadientTextureAssetManager::GetLoadStatus(pTexture), RADIENT_STATUS_OK);

    constexpr Uint32                           TextureCount = 16;
    RefCntAutoPtr<TestMaterialDependency>      pDependency{MakeNewRCObj<TestMaterialDependency>()()};
    const RefCntAutoPtr<IRadientMaterialAsset> pMaterial = CreateMaterial(pTexture, nullptr, TextureCount, pDependency);
    ASSERT_NE(pMaterial, nullptr);
    EXPECT_FALSE(pMaterial->IsReadOnly());

    const Int32      ReferenceCount = pTexture->GetReferenceCounters()->GetNumStrongRefs();
    constexpr Uint32 PollCount      = 100;
    for (Uint32 Attempt = 0; Attempt < PollCount; ++Attempt)
    {
        ASSERT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_PENDING);
    }
    EXPECT_EQ(pDependency->Queries.load(), PollCount);
    EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_PENDING);
    EXPECT_FALSE(RadientMaterialAssetManager::GetMaterialView(pMaterial));
    EXPECT_EQ(pTexture->GetReferenceCounters()->GetNumStrongRefs(), ReferenceCount);

    pDependency->ProducerStatus = RADIENT_STATUS_OK;
    ASSERT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
    const RadientMaterialAssetView View = RadientMaterialAssetManager::GetMaterialView(pMaterial);
    ASSERT_TRUE(View);
    ASSERT_EQ(View.TextureCount, TextureCount);
    for (Uint32 Index = 0; Index < TextureCount; ++Index)
    {
        EXPECT_EQ(View.GetTextureAsset(Index), pTexture);
    }
    EXPECT_EQ(pTexture->GetReferenceCounters()->GetNumStrongRefs(), ReferenceCount + static_cast<Int32>(TextureCount));
}

// A specific texture failure overrides a pending, cancelled, or failed producer and releases it.
TEST_F(RadientMaterialTextureSelectionTest, TextureFailureTakesPriorityOverPendingOrGenericFailure)
{
    const RefCntAutoPtr<IRadientTextureAsset> pTexture = LoadTexture(true);
    ASSERT_NE(pTexture, nullptr);
    RadientMaterialParameterDesc Parameter{"Texture", RADIENT_MATERIAL_PARAMETER_TYPE_TEXTURE};
    Parameter.pDefaultTexture = pTexture;
    const RefCntAutoPtr<IRadientMaterialDefinitionAsset> pDefinition =
        CreateSingleParameterDefinition<RadientComputeMaterialDefinitionDesc>(Parameter);
    ASSERT_NE(pDefinition, nullptr);

    for (const RADIENT_STATUS ProducerStatus : {RADIENT_STATUS_PENDING, RADIENT_STATUS_CANCELLED, RADIENT_STATUS_FAILED})
    {
        SCOPED_TRACE(ProducerStatus);
        RefCntAutoPtr<TestMaterialDependency> pDependency{MakeNewRCObj<TestMaterialDependency>()()};
        pDependency->ProducerStatus = ProducerStatus;
        RefCntAutoPtr<IRadientMaterialAsset> pMaterial;
        ASSERT_EQ(m_pMaterialManager->CreateMaterial({pDefinition}, &pMaterial, pDependency), RADIENT_STATUS_OK);
        ASSERT_NE(pMaterial, nullptr);

        const RefCntWeakPtr<TestMaterialDependency> WeakDependency{pDependency};
        pDependency.Release();
        EXPECT_TRUE(WeakDependency.IsValid());
        EXPECT_EQ(GetRadientAssetLoadStatus(pMaterial), RADIENT_STATUS_INVALID_OPERATION);
        EXPECT_FALSE(WeakDependency.IsValid());
        EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_INVALID_OPERATION);
        EXPECT_FALSE(RadientMaterialAssetManager::GetMaterialView(pMaterial));
    }
}

TEST_F(RadientMaterialTextureSelectionTest, PendingRequestLeavesReadyFallbackOwnedByDefinition)
{
    const RefCntAutoPtr<IRadientTextureAsset> pFallback = LoadTexture();
    ASSERT_NE(pFallback, nullptr);
    ASSERT_TRUE(m_pThreadPool->ProcessTask(0, false));
    ASSERT_EQ(RadientTextureAssetManager::GetLoadStatus(pFallback), RADIENT_STATUS_OK);
    const Int32 ReferenceCount = pFallback->GetReferenceCounters()->GetNumStrongRefs();

    const RefCntAutoPtr<IRadientTextureAsset> pRequested = LoadTexture();
    ASSERT_NE(pRequested, nullptr);
    const RefCntAutoPtr<IRadientMaterialAsset> pMaterial = CreateMaterial(pRequested, pFallback);
    ASSERT_NE(pMaterial, nullptr);

    // Only the definition retains the default while the requested texture loads.
    EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_PENDING);
    EXPECT_FALSE(RadientMaterialAssetManager::GetMaterialView(pMaterial));
    EXPECT_EQ(pFallback->GetReferenceCounters()->GetNumStrongRefs(), ReferenceCount + 1);

    ASSERT_TRUE(m_pThreadPool->ProcessTask(0, false));
    const RadientMaterialAssetView View = RadientMaterialAssetManager::GetMaterialView(pMaterial);
    ASSERT_TRUE(View);
    EXPECT_EQ(View.GetTextureAsset(0), pRequested);
    EXPECT_EQ(pFallback->GetReferenceCounters()->GetNumStrongRefs(), ReferenceCount + 1);
}

TEST_F(RadientMaterialTextureSelectionTest, RetainsFallbackBeforeFinalizationAndReleasesFailedRequest)
{
    const RefCntAutoPtr<IRadientTextureAsset> pFallback = LoadTexture();
    ASSERT_NE(pFallback, nullptr);
    ASSERT_TRUE(m_pThreadPool->ProcessTask(0, false));
    RefCntAutoPtr<IRadientTextureAsset> pRequested = LoadTexture(true);
    ASSERT_NE(pRequested, nullptr);
    const RefCntAutoPtr<IRadientMaterialAsset> pMaterial = CreateMaterial(pRequested, pFallback);
    ASSERT_NE(pMaterial, nullptr);

    RefCntWeakPtr<IRadientTextureAsset> WeakRequested{pRequested};
    pRequested.Release();
    ASSERT_TRUE(WeakRequested.IsValid());
    const Int32  FallbackReferenceCount = pFallback->GetReferenceCounters()->GetNumStrongRefs();
    const Uint64 MaterialVersion        = pMaterial->GetVersion();
    EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
    EXPECT_EQ(pFallback->GetReferenceCounters()->GetNumStrongRefs(), FallbackReferenceCount + 1);
    EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_NO_GPU_DATA);
    EXPECT_TRUE(WeakRequested.IsValid());
    EXPECT_EQ(pMaterial->GetVersion(), MaterialVersion);

    // Status queries freeze the renderer's selection but leave the caller's
    // parameter untouched until render-thread finalization replaces it.
    RadientMaterialParameterHandle Handle;
    ASSERT_EQ(pMaterial->GetDefinition()->FindParameter("Textures", &Handle), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientTextureAsset> pStored;
    ASSERT_EQ(pMaterial->GetTexture(Handle, 0, &pStored), RADIENT_STATUS_OK);
    EXPECT_EQ(pStored.RawPtr(), WeakRequested.UnsafeRawPtr());
    pStored.Release();
    const RadientMaterialAssetView View = RadientMaterialAssetManager::GetMaterialView(pMaterial);
    ASSERT_TRUE(View);
    ASSERT_EQ(View.TextureCount, 1u);
    EXPECT_EQ(View.pTextures[0].pTexture, pFallback);
    EXPECT_FALSE(WeakRequested.IsValid());
    EXPECT_EQ(pFallback->GetReferenceCounters()->GetNumStrongRefs(), FallbackReferenceCount + 2);
    EXPECT_EQ(pMaterial->GetVersion(), MaterialVersion + 1);

    const RadientMaterialAssetView RepeatedView = RadientMaterialAssetManager::GetMaterialView(pMaterial);
    EXPECT_EQ(RepeatedView.pTextures, View.pTextures);
    EXPECT_EQ(pFallback->GetReferenceCounters()->GetNumStrongRefs(), FallbackReferenceCount + 2);
    EXPECT_EQ(pMaterial->GetVersion(), MaterialVersion + 1);
}

TEST_F(RadientMaterialTextureSelectionTest, ConcurrentQueriesPublishOneSelection)
{
    const RefCntAutoPtr<IRadientTextureAsset> pTexture = LoadTexture();
    ASSERT_NE(pTexture, nullptr);
    ASSERT_TRUE(m_pThreadPool->ProcessTask(0, false));
    static constexpr Uint32                    TextureCount = 64;
    const RefCntAutoPtr<IRadientMaterialAsset> pMaterial    = CreateMaterial(pTexture, nullptr, TextureCount);
    ASSERT_NE(pMaterial, nullptr);
    const Int32 ReferenceCount = pTexture->GetReferenceCounters()->GetNumStrongRefs();

    // Start status scans and render-thread view acquisition together. A query
    // may observe PENDING while another caller owns the one-time selection.
    Threading::Signal          Start;
    std::atomic<Uint32>        UnexpectedStatuses{0};
    std::array<std::thread, 4> Workers;
    for (std::thread& Worker : Workers)
    {
        Worker = std::thread{[&]() {
            Start.Wait();
            for (Uint32 Iteration = 0; Iteration < 32; ++Iteration)
            {
                const RADIENT_STATUS LoadStatus = RadientMaterialAssetManager::GetLoadStatus(pMaterial);
                const RADIENT_STATUS GPUStatus  = RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial);
                if ((LoadStatus != RADIENT_STATUS_OK && LoadStatus != RADIENT_STATUS_PENDING) ||
                    (GPUStatus != RADIENT_STATUS_NO_GPU_DATA && GPUStatus != RADIENT_STATUS_PENDING))
                    ++UnexpectedStatuses;
            }
        }};
    }
    Start.Trigger(true);
    const RadientMaterialAssetView InitialView = RadientMaterialAssetManager::GetMaterialView(pMaterial);
    for (std::thread& Worker : Workers)
    {
        Worker.join();
    }
    EXPECT_EQ(UnexpectedStatuses.load(), 0u);
    EXPECT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
    EXPECT_EQ(RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial), RADIENT_STATUS_NO_GPU_DATA);
    const RadientMaterialAssetView View = RadientMaterialAssetManager::GetMaterialView(pMaterial);
    ASSERT_TRUE(View);
    ASSERT_EQ(View.TextureCount, TextureCount);
    if (InitialView)
        EXPECT_EQ(InitialView.pTextures, View.pTextures);
    for (Uint32 Index = 0; Index < TextureCount; ++Index)
    {
        EXPECT_EQ(View.pTextures[Index].pTexture, pTexture);
    }
    EXPECT_EQ(pTexture->GetReferenceCounters()->GetNumStrongRefs(), ReferenceCount + static_cast<Int32>(TextureCount));
}

TEST_F(RadientMaterialTextureSelectionTest, GPUStatusQueriesRemainValidDuringFallbackFinalization)
{
    const RefCntAutoPtr<IRadientTextureAsset> pFallback = LoadTexture();
    ASSERT_NE(pFallback, nullptr);
    ASSERT_TRUE(m_pThreadPool->ProcessTask(0, false));
    RefCntAutoPtr<IRadientTextureAsset> pRequested = LoadTexture(true);
    ASSERT_NE(pRequested, nullptr);
    static constexpr Uint32                    TextureCount = 512;
    const RefCntAutoPtr<IRadientMaterialAsset> pMaterial    = CreateMaterial(pRequested, pFallback, TextureCount);
    ASSERT_NE(pMaterial, nullptr);
    ASSERT_EQ(RadientMaterialAssetManager::GetLoadStatus(pMaterial), RADIENT_STATUS_OK);
    RefCntWeakPtr<IRadientTextureAsset> WeakRequested{pRequested};
    pRequested.Release();

    // GPU scans must use the immutable selection even while finalization
    // replaces every requested parameter and releases the last failed handle.
    Threading::Signal          Start;
    std::atomic<Uint32>        UnexpectedStatuses{0};
    std::array<std::thread, 4> Workers;
    for (std::thread& Worker : Workers)
    {
        Worker = std::thread{[&]() {
            Start.Wait();
            for (Uint32 Iteration = 0; Iteration < 32; ++Iteration)
            {
                if (RadientMaterialAssetManager::GetGPUResourceStatus(pMaterial) != RADIENT_STATUS_NO_GPU_DATA)
                    ++UnexpectedStatuses;
            }
        }};
    }
    Start.Trigger(true);
    const RadientMaterialAssetView View = RadientMaterialAssetManager::GetMaterialView(pMaterial);
    for (std::thread& Worker : Workers)
    {
        Worker.join();
    }
    EXPECT_EQ(UnexpectedStatuses.load(), 0u);
    EXPECT_FALSE(WeakRequested.IsValid());
    ASSERT_TRUE(View);
    ASSERT_EQ(View.TextureCount, TextureCount);
    for (Uint32 Index = 0; Index < TextureCount; ++Index)
    {
        EXPECT_EQ(View.pTextures[Index].pTexture, pFallback);
    }
}

} // namespace
