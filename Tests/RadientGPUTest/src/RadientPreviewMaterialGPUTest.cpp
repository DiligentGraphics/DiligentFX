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

#include "Radient.h"
#include "RadientGPUTestHelpers.hpp"
#include "RadientMaterialTestHelpers.hpp"

#include "gtest/gtest.h"

#include <array>
#include <chrono>
#include <initializer_list>
#include <vector>

using namespace Diligent;
using namespace Diligent::Testing;
using namespace Diligent::Testing::RadientGPUTest;

namespace
{

class RadientPreviewMaterialGPUTest : public RendererTestBase
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(CreateRenderer(64));
        RadientStandardMaterialDefinitionCreateInfo DefCI;
        DefCI.Features = RADIENT_SURFACE_MATERIAL_FEATURE_FLAG_SHEEN | RADIENT_SURFACE_MATERIAL_FEATURE_FLAG_SPECULAR;
        ASSERT_NO_FATAL_FAILURE(CreateMaterial(DefCI));
    }

    void CreateMaterial(const RadientStandardMaterialDefinitionCreateInfo& DefCI)
    {
        ASSERT_EQ(CreateStandardMaterialAsset(*m_pAssets, DefCI, m_pMaterial.ReleaseAndGetAddressOf()), RADIENT_STATUS_OK);
        ASSERT_EQ(m_pMaterial->CreateWriter(m_pWriter.ReleaseAndGetAddressOf()), RADIENT_STATUS_OK);
    }

    void LoadTexture(RadientTextureDataX& Data)
    {
        Data.SetGenerateMips(False);
        ASSERT_TRUE(IsPendingOrOK(m_pAssets->LoadTexture(MakeTextureDataLoadInfo(Data), m_pTexture.ReleaseAndGetAddressOf())));
        ASSERT_NE(m_pTexture, nullptr);
    }

    void LoadTexture(Uint32 Size, const std::vector<Pixel>& Source, RADIENT_TEXTURE_FORMAT Format = RADIENT_TEXTURE_FORMAT_RGBA8_UNORM)
    {
        RadientTextureDataX Data{Size, Size, Format};
        ASSERT_NO_FATAL_FAILURE(AddMip(Data, Source));
        ASSERT_NO_FATAL_FAILURE(LoadTexture(Data));
    }

    void LoadFloatTexture(std::initializer_list<RadientFloat4> Row)
    {
        RadientTextureDataX Data{static_cast<Uint32>(Row.size()), 1, RADIENT_TEXTURE_FORMAT_RGBA32_FLOAT};
        Data.AddMip(MakeBlob(Row.begin(), Row.size() * sizeof(RadientFloat4)));
        ASSERT_NO_FATAL_FAILURE(LoadTexture(Data));
    }

    void SetTexture(const RadientStandardMaterialTextureParameterNames& Names, Int32 UVSelector = 0, float BiasX = 0.f)
    {
        RadientStandardMaterialTextureParameters Tex{m_pTexture};
        Tex.UVSelector = UVSelector;
        Tex.UVBias.x   = BiasX;
        ASSERT_TRUE(RADIENT_SUCCEEDED(SetStandardMaterialTextureParameters(*m_pMaterial->GetDefinition(), *m_pWriter, Names, Tex)));
    }

    // Triangle 0 lies in the left half in UV1 and collapses in UV0.
    // Triangle 1 lies in the right half in UV0 and collapses in UV1.
    void CreateMesh(bool IncludeUV1 = false)
    {
        struct Vertex
        {
            RadientFloat3 Position;
            RadientFloat2 UV0;
            RadientFloat2 UV1;
        };
        const Vertex Vertices[] = {
            {{0, 0, 0}, {0, 0}, {0, 0}},
            {{1, 0, 0}, {0, 0}, {0.5f, 0}},
            {{0, 1, 0}, {0, 0}, {0, 1}},
            {{1, 0, 0}, {1, 0}, {0, 0}},
            {{1, 1, 0}, {1, 1}, {0, 0}},
            {{0, 1, 0}, {0.5f, 1}, {0, 0}},
        };
        const RefCntAutoPtr<IRadientDataBlob> Buffer = MakeBlob(Vertices, sizeof(Vertices));
        ASSERT_NE(Buffer, nullptr);
        RadientVertexLayoutDescX Layout;
        Layout.AddBuffer(sizeof(Vertex));
        Layout.AddAttribute("POSITION", RADIENT_VERTEX_COMPONENT_TYPE_FLOAT32, 3);
        Layout.AddAttribute("TEXCOORD_0", RADIENT_VERTEX_COMPONENT_TYPE_FLOAT32, 2);
        if (IncludeUV1)
        {
            Layout.AddAttribute("TEXCOORD_1", RADIENT_VERTEX_COMPONENT_TYPE_FLOAT32, 2);
        }
        IRadientDataBlob* const        pBuffer = Buffer;
        RadientMeshPrimitiveCreateInfo Primitives[2];
        Primitives[0].ElementCount = 3;
        Primitives[0].pMaterial    = m_pMaterial;
        Primitives[1]              = Primitives[0];
        Primitives[1].FirstElement = 3;
        RadientMeshCreateInfo MeshCI;
        MeshCI.VertexData     = {Layout, &pBuffer, 6};
        MeshCI.pPrimitives    = Primitives;
        MeshCI.PrimitiveCount = 2;
        ASSERT_TRUE(IsPendingOrOK(m_pAssets->CreateMesh(MeshCI, &m_pMesh)));
    }

    // Retry while dependencies or pipelines are pending, then poll the returned asset.
    void WaitForPreview(const RadientPreviewMaterialCreateInfo& CI, RefCntAutoPtr<IRadientMaterialAsset>& Preview, RADIENT_STATUS Expected = RADIENT_STATUS_OK)
    {
        const std::chrono::steady_clock::time_point Deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
        RADIENT_STATUS                              Status   = RADIENT_STATUS_PENDING;
        while (Status == RADIENT_STATUS_PENDING && std::chrono::steady_clock::now() < Deadline)
        {
            ASSERT_TRUE(IsPendingOrOK(m_pRenderer->BeginFrame({})));
            if (!Preview)
            {
                Status = m_pRenderer->CreatePreviewMaterial(CI, &Preview);
                EXPECT_EQ(Status == RADIENT_STATUS_OK, Preview != nullptr);
                if (Preview)
                {
                    EXPECT_TRUE(Preview->IsReadOnly());
                    EXPECT_EQ(GetRadientAssetLoadStatus(Preview), RADIENT_STATUS_PENDING);
                }
            }
            if (Preview)
            {
                Status = GetRadientAssetLoadStatus(Preview);
            }
            ASSERT_EQ(m_pRenderer->EndFrame(), RADIENT_STATUS_OK);
            m_pContext->Flush();
            m_pContext->FinishFrame();
            m_pDevice->ReleaseStaleResources();
            TestingEnvironment::YieldExecution(1);
        }
        ASSERT_EQ(Status, Expected);
        ASSERT_EQ(Preview != nullptr, Expected == RADIENT_STATUS_OK);
    }

    RefCntAutoPtr<IRadientMaterialAsset>  m_pMaterial;
    RefCntAutoPtr<IRadientMaterialWriter> m_pWriter;
    RefCntAutoPtr<IRadientTextureAsset>   m_pTexture;
    RefCntAutoPtr<IRadientMeshAsset>      m_pMesh;
};

// Invalid arguments take precedence over the frame check. A valid request
// outside a frame should tell the caller how to start one.
TEST_F(RadientPreviewMaterialGPUTest, ReportsInvalidRequests)
{
    RefCntAutoPtr<IRadientMaterialAsset> Preview;
    {
        TestingEnvironment::ErrorScope ExpectedError{"ppMaterial"};
        EXPECT_EQ(m_pRenderer->CreatePreviewMaterial({}, nullptr), RADIENT_STATUS_INVALID_ARGUMENT);
    }
    {
        TestingEnvironment::ErrorScope ExpectedError{"requires a source material (pMaterial) or a mesh (pMesh)"};
        EXPECT_EQ(m_pRenderer->CreatePreviewMaterial({}, &Preview), RADIENT_STATUS_INVALID_ARGUMENT);
    }
    {
        TestingEnvironment::ErrorScope ExpectedError{"PrimitiveIndex to be zero"};
        EXPECT_EQ(m_pRenderer->CreatePreviewMaterial({nullptr, 1, m_pMaterial}, &Preview), RADIENT_STATUS_INVALID_ARGUMENT);
    }
    {
        TestingEnvironment::ErrorScope ExpectedError{"Call BeginFrame() first"};
        EXPECT_EQ(m_pRenderer->CreatePreviewMaterial({nullptr, 0, m_pMaterial}, &Preview), RADIENT_STATUS_INVALID_OPERATION);
    }
    EXPECT_EQ(Preview, nullptr);
}

// Verify UV-specific averaging, read-only access, synchronous copies and cancellation.
TEST_F(RadientPreviewMaterialGPUTest, AveragesTexturesOverPrimitiveUVs)
{
    std::vector<Pixel> Source(16 * 16, {0, 0, 255, 255});
    for (size_t i = 0; i < Source.size(); ++i)
    {
        if (i % 16 < 8)
        {
            Source[i] = {128, 64, 32, 96};
        }
    }
    ASSERT_NO_FATAL_FAILURE(LoadTexture(16, Source));
    for (const RadientStandardMaterialTextureParameterNames& Names : {RadientStandardMaterialBaseColorTextureParameterNames, RadientStandardMaterialMetallicRoughnessTextureParameterNames,
                                                                      RadientStandardMaterialSheenRoughnessTextureParameterNames, RadientStandardMaterialSpecularTextureParameterNames})
    {
        ASSERT_NO_FATAL_FAILURE(SetTexture(Names, 0, 0.5f));
    }
    IRadientMaterialDefinitionAsset& Def = *m_pMaterial->GetDefinition();
    ASSERT_EQ(SetMaterialParameter(Def, *m_pWriter, RadientStandardMaterialSheenRoughnessFactorName, 0.5f), RADIENT_STATUS_OK);
    ASSERT_EQ(SetMaterialParameter(Def, *m_pWriter, RadientStandardMaterialOcclusionStrengthName, 0.25f), RADIENT_STATUS_OK);
    ASSERT_EQ(m_pWriter->Commit(), RADIENT_STATUS_OK);

    // Only the second triangle wraps into the brown half of the map.
    ASSERT_NO_FATAL_FAILURE(CreateMesh());
    const RadientPreviewMaterialCreateInfo CI{m_pMesh, 1, nullptr};
    RefCntAutoPtr<IRadientMaterialAsset>   Preview;
    ASSERT_NO_FATAL_FAILURE(WaitForPreview(CI, Preview));
    EXPECT_TRUE(Preview->IsReadOnly());
    RefCntAutoPtr<IRadientMaterialWriter> pClientWriter;
    EXPECT_EQ(Preview->CreateWriter(&pClientWriter), RADIENT_STATUS_INVALID_OPERATION);
    EXPECT_EQ(pClientWriter, nullptr);
    EXPECT_EQ(Preview->GetDefinition(), &Def);
    const RadientFloat4 Color = GetMaterialParameter<RadientFloat4>(*Preview, RadientStandardMaterialBaseColorFactorName);
    EXPECT_NEAR(Color.x, 0.216f, 0.003f);
    EXPECT_NEAR(Color.z, 0.014f, 0.003f);
    EXPECT_NEAR(GetMaterialParameter<float>(*Preview, RadientStandardMaterialMetallicFactorName), 32.f / 255.f, 0.003f);
    EXPECT_NEAR(GetMaterialParameter<float>(*Preview, RadientStandardMaterialRoughnessFactorName), 64.f / 255.f, 0.003f);
    EXPECT_NEAR(GetMaterialParameter<float>(*Preview, RadientStandardMaterialSheenRoughnessFactorName), 48.f / 255.f, 0.003f);
    EXPECT_NEAR(GetMaterialParameter<float>(*Preview, RadientStandardMaterialSpecularWeightName), 96.f / 255.f, 0.003f);
    EXPECT_EQ(GetMaterialParameter<float>(*Preview, RadientStandardMaterialOcclusionStrengthName), 0.25f);
    EXPECT_EQ(GetMaterialParameter<Int32>(*Preview, RadientStandardMaterialBaseColorTextureUVSelectorName), -1);
    EXPECT_EQ(GetMaterialParameter<Int32>(*m_pMaterial, RadientStandardMaterialBaseColorTextureUVSelectorName), 0);

    // A second snapshot of the texture-free result needs no GPU readback.
    ASSERT_TRUE(IsPendingOrOK(m_pRenderer->BeginFrame({})));
    RefCntAutoPtr<IRadientMaterialAsset> Copy;
    ASSERT_EQ(m_pRenderer->CreatePreviewMaterial({nullptr, 0, Preview}, &Copy), RADIENT_STATUS_OK);
    ASSERT_EQ(GetRadientAssetLoadStatus(Copy), RADIENT_STATUS_OK);
    EXPECT_TRUE(Copy->IsReadOnly());
    EXPECT_NEAR(GetMaterialParameter<RadientFloat4>(*Copy, RadientStandardMaterialBaseColorFactorName).x, 0.216f, 0.003f);

    // Outstanding work is cancelled when the renderer goes away. Neither
    // the cancelled material nor the finished preview needs the renderer.
    RefCntAutoPtr<IRadientMaterialAsset> Pending;
    ASSERT_EQ(m_pRenderer->CreatePreviewMaterial(CI, &Pending), RADIENT_STATUS_OK);
    ASSERT_EQ(GetRadientAssetLoadStatus(Pending), RADIENT_STATUS_PENDING);
    ASSERT_EQ(m_pRenderer->EndFrame(), RADIENT_STATUS_OK);
    m_pContext->Flush();
    m_pRenderer.Release();
    EXPECT_EQ(GetRadientAssetLoadStatus(Pending), RADIENT_STATUS_CANCELLED);
    EXPECT_TRUE(Pending->IsReadOnly());
    EXPECT_EQ(GetRadientAssetLoadStatus(Preview), RADIENT_STATUS_OK);
}

// In the specular-glossiness workflow both color maps contain sRGB data,
// while the glossiness channel in the physical descriptor stays linear.
TEST_F(RadientPreviewMaterialGPUTest, DecodesSpecularGlossinessColors)
{
    RadientStandardMaterialDefinitionCreateInfo DefCI;
    DefCI.ShadingModel = RADIENT_SURFACE_SHADING_MODEL_SPECULAR_GLOSSINESS;
    ASSERT_NO_FATAL_FAILURE(CreateMaterial(DefCI));
    ASSERT_NO_FATAL_FAILURE(LoadTexture(16, std::vector<Pixel>(16 * 16, {128, 64, 32, 96})));
    ASSERT_NO_FATAL_FAILURE(SetTexture(RadientStandardMaterialDiffuseTextureParameterNames));
    ASSERT_NO_FATAL_FAILURE(SetTexture(RadientStandardMaterialSpecularGlossinessTextureParameterNames));
    ASSERT_EQ(m_pWriter->Commit(), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> Preview;
    ASSERT_NO_FATAL_FAILURE(WaitForPreview({nullptr, 0, m_pMaterial}, Preview));
    const RadientFloat4 Diffuse  = GetMaterialParameter<RadientFloat4>(*Preview, RadientStandardMaterialDiffuseFactorName);
    const RadientFloat3 Specular = GetMaterialParameter<RadientFloat3>(*Preview, RadientStandardMaterialSpecularFactorName);
    EXPECT_NEAR(Diffuse.x, 0.216f, 0.003f);
    EXPECT_NEAR(Diffuse.y, 0.051f, 0.003f);
    EXPECT_NEAR(Diffuse.z, 0.014f, 0.003f);
    // RenderPBR uses FastSRGBToLinear (gamma 2.2) for specular RGB.
    EXPECT_NEAR(Specular.x, 0.21952f, 0.001f);
    EXPECT_NEAR(Specular.y, 0.04778f, 0.001f);
    EXPECT_NEAR(Specular.z, 0.01040f, 0.001f);
    EXPECT_NEAR(GetMaterialParameter<float>(*Preview, RadientStandardMaterialGlossinessFactorName), 96.f / 255.f, 0.003f);

    // Float textures have no sRGB view. Red and green have the same encoded
    // average, but decoding each texel before averaging gives different results.
    ASSERT_NO_FATAL_FAILURE(CreateMaterial(DefCI));
    ASSERT_NO_FATAL_FAILURE(LoadFloatTexture({{0.5f, 0.f, 0.25f, 0.75f}, {0.5f, 1.f, 0.25f, 0.75f}}));
    ASSERT_NO_FATAL_FAILURE(SetTexture(RadientStandardMaterialSpecularGlossinessTextureParameterNames));
    ASSERT_EQ(m_pWriter->Commit(), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientMaterialAsset> FloatPreview;
    ASSERT_NO_FATAL_FAILURE(WaitForPreview({nullptr, 0, m_pMaterial}, FloatPreview));
    const RadientFloat3 FloatSpecular = GetMaterialParameter<RadientFloat3>(*FloatPreview, RadientStandardMaterialSpecularFactorName);
    EXPECT_NEAR(FloatSpecular.x, 0.21764f, 0.001f);
    EXPECT_NEAR(FloatSpecular.y, 0.5f, 0.001f);
    EXPECT_NEAR(FloatSpecular.z, 0.04737f, 0.001f);
    EXPECT_NEAR(GetMaterialParameter<float>(*FloatPreview, RadientStandardMaterialGlossinessFactorName), 0.75f, 0.001f);
}

// Passing a context to BeginFrame cannot provide a missing renderer device.
TEST_F(RadientPreviewMaterialGPUTest, RejectsHeadlessRendererWithExplicitContext)
{
    RadientEngineCreateInfo CI;
    CI.WorkerThreadCount = 1;
    RefCntAutoPtr<IRadientEngine> Engine;
    ASSERT_EQ(CreateRadientEngine(CI, &Engine), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientRenderer> Renderer;
    ASSERT_EQ(Engine->CreateRenderer({}, &Renderer), RADIENT_STATUS_OK);
    ASSERT_TRUE(IsPendingOrOK(Renderer->BeginFrame({m_pContext})));
    RefCntAutoPtr<IRadientMaterialAsset> Preview;
    {
        TestingEnvironment::ErrorScope ExpectedError{"RadientEngineCreateInfo.Backend.pDevice"};
        EXPECT_EQ(Renderer->CreatePreviewMaterial({nullptr, 0, m_pMaterial}, &Preview), RADIENT_STATUS_INVALID_OPERATION);
    }
    EXPECT_EQ(Preview, nullptr);
    EXPECT_EQ(Renderer->EndFrame(), RADIENT_STATUS_OK);
}

// An integer SRV must be rejected before a floating-point binding reaches the GPU.
TEST_F(RadientPreviewMaterialGPUTest, RejectsIntegerTextures)
{
    ASSERT_NO_FATAL_FAILURE(LoadTexture(16, std::vector<Pixel>(16 * 16, {255, 0, 0, 255}), RADIENT_TEXTURE_FORMAT_RGBA8_UINT));
    ASSERT_NO_FATAL_FAILURE(SetTexture(RadientStandardMaterialBaseColorTextureParameterNames));
    ASSERT_EQ(m_pWriter->Commit(), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientMaterialAsset> Preview;
    TestingEnvironment::ErrorScope       ExpectedError{"BaseColorTexture uses unsupported view format TEX_FORMAT_RGBA8_UINT"};
    ASSERT_NO_FATAL_FAILURE(WaitForPreview({nullptr, 0, m_pMaterial}, Preview, RADIENT_STATUS_UNSUPPORTED));
}

// Rounding alpha even one ULP below the cutoff would discard the entire
// preview in RenderPBR. Values above the cutoff must retain their average.
TEST_F(RadientPreviewMaterialGPUTest, PreservesMaskedAlphaAtCutoff)
{
    const auto CheckAlpha = [this](float Factor, float Cutoff, float ExpectedAlpha) {
        RefCntAutoPtr<IRadientSurfaceMaterialWriter> Surface{m_pWriter, IID_RadientSurfaceMaterialWriter};
        ASSERT_NE(Surface, nullptr);
        ASSERT_EQ(Surface->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_MASKED), RADIENT_STATUS_OK);
        ASSERT_NO_FATAL_FAILURE(SetTexture(RadientStandardMaterialBaseColorTextureParameterNames));
        const RadientFloat4 Color{1.f, 1.f, 1.f, Factor};
        ASSERT_TRUE(RADIENT_SUCCEEDED(SetMaterialParameter(*m_pMaterial->GetDefinition(), *m_pWriter, RadientStandardMaterialBaseColorFactorName, Color)));
        ASSERT_EQ(Surface->SetAlphaCutoff(Cutoff), RADIENT_STATUS_OK);
        ASSERT_EQ(Surface->Commit(), RADIENT_STATUS_OK);
        RefCntAutoPtr<IRadientMaterialAsset> Preview;
        ASSERT_NO_FATAL_FAILURE(WaitForPreview({nullptr, 0, m_pMaterial}, Preview));
        const float Alpha = GetMaterialParameter<RadientFloat4>(*Preview, RadientStandardMaterialBaseColorFactorName).w;
        EXPECT_GE(Alpha, Cutoff);
        EXPECT_NEAR(Alpha, ExpectedAlpha, 1e-5f);
    };

    ASSERT_NO_FATAL_FAILURE(LoadFloatTexture({{1.f, 1.f, 1.f, 0.7f}}));
    ASSERT_NO_FATAL_FAILURE(CheckAlpha(1.f, 0.7f, 0.7f));
    ASSERT_NO_FATAL_FAILURE(CheckAlpha(1.f, 0.5f, 0.7f));

    ASSERT_NO_FATAL_FAILURE(CreateMaterial({}));
    ASSERT_NO_FATAL_FAILURE(LoadTexture(16, std::vector<Pixel>(16 * 16, {255, 255, 255, 136})));
    ASSERT_NO_FATAL_FAILURE(CheckAlpha(0.9375f, 0.5f, 0.5f));
}

// Covered samples with zero opacity must not be mistaken for missing UV coverage.
TEST_F(RadientPreviewMaterialGPUTest, DistinguishesTransparentFromEmptyCoverage)
{
    ASSERT_NO_FATAL_FAILURE(LoadTexture(16, std::vector<Pixel>(16 * 16, {255, 0, 0, 0})));
    ASSERT_NO_FATAL_FAILURE(SetTexture(RadientStandardMaterialBaseColorTextureParameterNames));
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> Surface{m_pWriter, IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(Surface, nullptr);
    ASSERT_EQ(Surface->SetAlphaCutoff(0.5f), RADIENT_STATUS_OK);
    for (RADIENT_MATERIAL_SURFACE_MODE Mode : {RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT, RADIENT_MATERIAL_SURFACE_MODE_MASKED})
    {
        SCOPED_TRACE(Mode);
        ASSERT_EQ(Surface->SetSurfaceMode(Mode), RADIENT_STATUS_OK);
        ASSERT_EQ(Surface->Commit(), RADIENT_STATUS_OK);
        RefCntAutoPtr<IRadientMaterialAsset> Preview;
        ASSERT_NO_FATAL_FAILURE(WaitForPreview({nullptr, 0, m_pMaterial}, Preview));
        EXPECT_EQ(GetMaterialParameter<RadientFloat4>(*Preview, RadientStandardMaterialBaseColorFactorName).w, 0.f);
    }

    ASSERT_NO_FATAL_FAILURE(CreateMesh());
    RefCntAutoPtr<IRadientMaterialAsset> Empty;
    ASSERT_NO_FATAL_FAILURE(WaitForPreview({m_pMesh, 0, nullptr}, Empty));
    EXPECT_EQ(GetMaterialParameter<RadientFloat4>(*Empty, RadientStandardMaterialBaseColorFactorName).w, 1.f);
}

// Each primitive has coverage on only one of the two requested UV sets.
// The other slot must retain its authored factors.
TEST_F(RadientPreviewMaterialGPUTest, UsesCoverageOfEachTextureUVSet)
{
    // UV0 covers the transparent right half. Its metallic samples must use
    // alpha from UV1 at (0, 0), where the texture is opaque.
    std::vector<Pixel> Source(16 * 16, {255, 0, 0, 255});
    for (size_t i = 0; i < Source.size(); ++i)
    {
        if (i % 16 >= 8)
        {
            Source[i] = {255, 0, 0, 0};
        }
    }
    ASSERT_NO_FATAL_FAILURE(LoadTexture(16, Source));
    ASSERT_NO_FATAL_FAILURE(SetTexture(RadientStandardMaterialBaseColorTextureParameterNames, 1));
    ASSERT_NO_FATAL_FAILURE(SetTexture(RadientStandardMaterialMetallicRoughnessTextureParameterNames, 0));
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> Surface{m_pWriter, IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(Surface, nullptr);
    ASSERT_EQ(Surface->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT), RADIENT_STATUS_OK);
    ASSERT_EQ(m_pWriter->Commit(), RADIENT_STATUS_OK);
    ASSERT_NO_FATAL_FAILURE(CreateMesh(/*IncludeUV1=*/true));

    RefCntAutoPtr<IRadientMaterialAsset> UV1, UV0;
    ASSERT_NO_FATAL_FAILURE(WaitForPreview({m_pMesh, 0, nullptr}, UV1));
    ASSERT_NO_FATAL_FAILURE(WaitForPreview({m_pMesh, 1, nullptr}, UV0));
    EXPECT_EQ(GetMaterialParameter<RadientFloat4>(*UV1, RadientStandardMaterialBaseColorFactorName).y, 0.f);
    EXPECT_EQ(GetMaterialParameter<float>(*UV1, RadientStandardMaterialMetallicFactorName), 1.f);
    EXPECT_EQ(GetMaterialParameter<RadientFloat4>(*UV0, RadientStandardMaterialBaseColorFactorName).y, 1.f);
    EXPECT_EQ(GetMaterialParameter<float>(*UV0, RadientStandardMaterialMetallicFactorName), 0.f);
}

// Each 4 x 4 sample block covers one texel. The final 2 x 2 reduction
// must include each color once and count the transparent texel for opacity.
TEST_F(RadientPreviewMaterialGPUTest, ReducesAllFourPartialSums)
{
    const Pixel        Colors[] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {0, 0, 0, 0}};
    std::vector<Pixel> Source(32 * 32);
    for (size_t i = 0; i < Source.size(); ++i)
    {
        Source[i] = Colors[(i % 2) + 2 * ((i / 32) % 2)];
    }
    ASSERT_NO_FATAL_FAILURE(LoadTexture(32, Source));
    ASSERT_NO_FATAL_FAILURE(SetTexture(RadientStandardMaterialBaseColorTextureParameterNames));
    RefCntAutoPtr<IRadientSurfaceMaterialWriter> Surface{m_pWriter, IID_RadientSurfaceMaterialWriter};
    ASSERT_NE(Surface, nullptr);
    ASSERT_EQ(Surface->SetSurfaceMode(RADIENT_MATERIAL_SURFACE_MODE_TRANSPARENT), RADIENT_STATUS_OK);
    ASSERT_EQ(Surface->Commit(), RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientMaterialAsset> Preview;
    ASSERT_NO_FATAL_FAILURE(WaitForPreview({nullptr, 0, m_pMaterial}, Preview));
    const RadientFloat4 Color = GetMaterialParameter<RadientFloat4>(*Preview, RadientStandardMaterialBaseColorFactorName);
    EXPECT_NEAR(Color.x, 1.f / 3.f, 1e-5f);
    EXPECT_NEAR(Color.y, 1.f / 3.f, 1e-5f);
    EXPECT_NEAR(Color.z, 1.f / 3.f, 1e-5f);
    EXPECT_NEAR(Color.w, 0.75f, 1e-5f);
}

// Red and green encode opposite phases of a one-texel stripe pattern.
// Fixed cell centers select only one phase on the 128x128 sampling grid.
TEST_F(RadientPreviewMaterialGPUTest, AveragesBothStripePhases)
{
    std::vector<Pixel> Source(256 * 256);
    for (size_t i = 0; i < Source.size(); ++i)
    {
        Source[i] = i % 2 == 0 ? Pixel{255, 0, 0, 255} : Pixel{0, 255, 0, 255};
        // Mark the far quadrant to catch repeated or missing blocks along either axis.
        if (i % 256 >= 128 && i / 256 >= 128)
        {
            Source[i][2] = 255;
        }
    }
    ASSERT_NO_FATAL_FAILURE(LoadTexture(256, Source));
    ASSERT_NO_FATAL_FAILURE(SetTexture(RadientStandardMaterialBaseColorTextureParameterNames));
    ASSERT_EQ(m_pWriter->Commit(), RADIENT_STATUS_OK);
    ASSERT_NO_FATAL_FAILURE(CreateMesh());
    for (const RadientPreviewMaterialCreateInfo& CI : {RadientPreviewMaterialCreateInfo{nullptr, 0, m_pMaterial}, RadientPreviewMaterialCreateInfo{m_pMesh, 1, nullptr}})
    {
        RefCntAutoPtr<IRadientMaterialAsset> First, Second;
        ASSERT_NO_FATAL_FAILURE(WaitForPreview(CI, First));
        ASSERT_NO_FATAL_FAILURE(WaitForPreview(CI, Second));
        const RadientFloat4 Color = GetMaterialParameter<RadientFloat4>(*First, RadientStandardMaterialBaseColorFactorName);
        EXPECT_NEAR(Color.x, 0.5f, 0.04f);
        EXPECT_NEAR(Color.y, 0.5f, 0.04f);
        // This quadrant covers a quarter of the unit square and three quarters of primitive 1.
        EXPECT_NEAR(Color.z, CI.pMesh != nullptr ? 0.75f : 0.25f, 0.01f);
        EXPECT_EQ(Color.x, GetMaterialParameter<RadientFloat4>(*Second, RadientStandardMaterialBaseColorFactorName).x);
    }
}

// A burst must stop accepting readbacks, permit constant-only copies, and
// accept the deferred request once subsequent frames retire the pending jobs.
TEST_F(RadientPreviewMaterialGPUTest, BoundsOutstandingReadbacks)
{
    ASSERT_NO_FATAL_FAILURE(LoadTexture(16, std::vector<Pixel>(16 * 16, {255, 0, 0, 255})));
    ASSERT_NO_FATAL_FAILURE(SetTexture(RadientStandardMaterialBaseColorTextureParameterNames));
    ASSERT_EQ(m_pWriter->Commit(), RADIENT_STATUS_OK);
    const RadientPreviewMaterialCreateInfo CI{nullptr, 0, m_pMaterial};
    RefCntAutoPtr<IRadientMaterialAsset>   Ready;
    ASSERT_NO_FATAL_FAILURE(WaitForPreview(CI, Ready));

    ASSERT_TRUE(IsPendingOrOK(m_pRenderer->BeginFrame({})));
    std::array<RefCntAutoPtr<IRadientMaterialAsset>, 32> Batch;
    size_t                                               Accepted = 0;
    for (; Accepted < Batch.size(); ++Accepted)
    {
        const RADIENT_STATUS Status = m_pRenderer->CreatePreviewMaterial(CI, &Batch[Accepted]);
        if (Status == RADIENT_STATUS_PENDING)
        {
            EXPECT_EQ(Batch[Accepted], nullptr);
            break;
        }
        ASSERT_EQ(Status, RADIENT_STATUS_OK);
        ASSERT_NE(Batch[Accepted], nullptr);
    }
    EXPECT_GT(Accepted, 0u);
    EXPECT_LT(Accepted, Batch.size());
    RefCntAutoPtr<IRadientMaterialAsset> Copy;
    ASSERT_EQ(m_pRenderer->CreatePreviewMaterial({nullptr, 0, Ready}, &Copy), RADIENT_STATUS_OK);
    ASSERT_EQ(GetRadientAssetLoadStatus(Copy), RADIENT_STATUS_OK);
    ASSERT_EQ(m_pRenderer->EndFrame(), RADIENT_STATUS_OK);
    m_pContext->Flush();

    RefCntAutoPtr<IRadientMaterialAsset> Retry;
    ASSERT_NO_FATAL_FAILURE(WaitForPreview(CI, Retry));
}

} // namespace
