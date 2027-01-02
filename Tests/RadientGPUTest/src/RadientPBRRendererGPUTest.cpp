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

#include "RadientEngine.h"
#include "Render/RadientPBRRenderer.hpp"
#include "Core/RadientViewImpl.hpp"

#include "Cast.hpp"
#include "GPUTestingEnvironment.hpp"
#include "RenderStateCache.h"

#include "gtest/gtest.h"

#include <limits>
#include <memory>
#include <stdexcept>

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

bool HasResource(const PipelineResourceSignatureDesc& Desc, const char* Name)
{
    for (Uint32 ResourceIndex = 0; ResourceIndex < Desc.NumResources; ++ResourceIndex)
    {
        if (SafeStrEqual(Desc.Resources[ResourceIndex].Name, Name))
            return true;
    }
    return false;
}

TEST(RadientPBRRendererGPUTest, ValidatesActiveMorphTargetLimit)
{
    GPUTestingEnvironment::ScopedReset AutoReset;

    GPUTestingEnvironment* pEnv     = GPUTestingEnvironment::GetInstance();
    IRenderDevice*         pDevice  = pEnv->GetDevice();
    IDeviceContext*        pContext = pEnv->GetDeviceContext();
    ASSERT_NE(pDevice, nullptr);
    ASSERT_NE(pContext, nullptr);

    PBR_Renderer::CreateInfo RendererCI{};
    RendererCI.EnableIBL                      = false;
    RendererCI.EnableSheen                    = false;
    RendererCI.CreateDefaultTextures          = false;
    RendererCI.CreateDefaultJointsBuffer      = false;
    RendererCI.CreateDefaultMorphTargetBuffer = false;
    RendererCI.MaxJointCount                  = 0;

    // Direct PBR clients must also reject excessive limits before allocating
    // primitive buffers. The large values previously wrapped the buffer size.
    const Uint32 InvalidCounts[] = {PBR_Renderer::MaxSupportedActiveMorphTargetCount + 1, 1u << 27, (std::numeric_limits<Uint32>::max)()};
    for (Uint32 Count : InvalidCounts)
    {
        SCOPED_TRACE(Count);
        RendererCI.MaxActiveMorphTargetCount = Count;
        TestingEnvironment::ErrorScope ExpectedError{"active morph target count"};
        EXPECT_THROW(PBR_Renderer(pDevice, nullptr, pContext, RendererCI, false), std::runtime_error);
    }

    // Verify that disabling morphs contributes no data and that the maximum
    // supported palette fits completely, including the previous-frame palette.
    const Uint32 ValidCounts[] = {0, PBR_Renderer::MaxSupportedActiveMorphTargetCount};
    for (Uint32 Count : ValidCounts)
    {
        const RenderDeviceInfo& DeviceInfo = pDevice->GetDeviceInfo();
        if (Count != 0 && DeviceInfo.Type == RENDER_DEVICE_TYPE_GLES && DeviceInfo.APIVersion < Version{3, 1})
            continue; // Morph targets require shader storage buffers.

        SCOPED_TRACE(Count);
        RendererCI.MaxActiveMorphTargetCount = Count;
        PBR_Renderer Renderer{pDevice, nullptr, pContext, RendererCI, false};
        EXPECT_EQ(Renderer.GetSettings().MaxActiveMorphTargetCount, Count);

        const size_t PaletteSize = Count != 0 ? sizeof(float4) + Count * sizeof(PBR_Renderer::MorphTargetShaderAttribs) : 0;
        EXPECT_EQ(Renderer.GetPBRPrimitiveAttribsSize(PBR_Renderer::PSO_FLAG_USE_MORPH_TARGETS),
                  Renderer.GetPBRPrimitiveAttribsSize(PBR_Renderer::PSO_FLAG_NONE) + PaletteSize);

        const size_t MotionPaletteSize = Count != 0 ? PaletteSize + Count * sizeof(PBR_Renderer::MorphTargetShaderAttribs) : 0;
        EXPECT_EQ(Renderer.GetPBRPrimitiveAttribsSize(PBR_Renderer::PSO_FLAG_USE_MORPH_TARGETS | PBR_Renderer::PSO_FLAG_COMPUTE_MOTION_VECTORS),
                  Renderer.GetPBRPrimitiveAttribsSize(PBR_Renderer::PSO_FLAG_COMPUTE_MOTION_VECTORS) + MotionPaletteSize);
    }
}

#if ARCHIVER_SUPPORTED && DILIGENT_RENDER_STATE_CACHE_SUPPORTED
// Keep the pipeline alive past renderer teardown. Both pending compilation and
// cache reload must still be able to read the generated vertex and pixel includes.
TEST(RadientPBRRendererGPUTest, CachedShaderSourcesSurviveRenderer)
{
    GPUTestingEnvironment::ScopedReset AutoReset;

    GPUTestingEnvironment* const pEnv    = GPUTestingEnvironment::GetInstance();
    IRenderDevice* const         pDevice = pEnv->GetDevice();

    for (bool AsyncCompile : {false, true})
    {
        SCOPED_TRACE(AsyncCompile);
        if (AsyncCompile && !pDevice->GetDeviceInfo().Features.AsyncShaderCompilation)
        {
            continue;
        }

        RenderStateCacheCreateInfo CacheCI{pDevice, pEnv->GetArchiverFactory()};
        CacheCI.EnableHotReload = !AsyncCompile;
        RefCntAutoPtr<IRenderStateCache> pCache;
        CreateRenderStateCache(CacheCI, &pCache);
        ASSERT_NE(pCache, nullptr);

        RefCntAutoPtr<IPipelineState> pPSO;
        {
            const LayoutElement      Position{0, 0, 3, VT_FLOAT32, False};
            PBR_Renderer::CreateInfo RendererCI;
            RendererCI.InputLayout           = {&Position, 1};
            RendererCI.EnableIBL             = false;
            RendererCI.CreateDefaultTextures = false;
            RadientPBRRenderer Renderer{pDevice, pCache, pEnv->GetDeviceContext(), RendererCI};

            GraphicsPipelineDesc GraphicsDesc;
            GraphicsDesc.NumRenderTargets             = 1;
            GraphicsDesc.RTVFormats[0]                = TEX_FORMAT_RGBA8_UNORM;
            GraphicsDesc.DepthStencilDesc.DepthEnable = False;

            using Accessor = PBR_Renderer::PsoCacheAccessor;
            const PBR_Renderer::PSOKey Key{PBR_Renderer::RenderPassType::Main, PBR_Renderer::PSO_FLAG_NONE, CULL_MODE_BACK};
            const Accessor::GET_FLAGS  Flags = Accessor::GET_FLAG_CREATE_IF_NULL |
                (AsyncCompile ? Accessor::GET_FLAG_ASYNC_COMPILE : Accessor::GET_FLAG_NONE);
            pPSO = Renderer.GetPsoCacheAccessor(GraphicsDesc).Get(Key, Flags);
        }
        ASSERT_NE(pPSO, nullptr);
        ASSERT_EQ(pPSO->GetStatus(true), PIPELINE_STATE_STATUS_READY);

        if (CacheCI.EnableHotReload)
        {
            const ReloadGraphicsPipelineCallbackType Visit = [](const char*, GraphicsPipelineDesc&, void* pData) {
                *static_cast<bool*>(pData) = true;
            };
            bool Visited = false;
            EXPECT_EQ(pCache->Reload(Visit, &Visited), 0u);
            EXPECT_TRUE(Visited);
            EXPECT_EQ(pPSO->GetStatus(true), PIPELINE_STATE_STATUS_READY);
        }
    }
}

// Keep the pipeline layout identical so only the generated pixel shader footer
// distinguishes these two SceneDepth variants in the name-based cache.
TEST(RadientPBRRendererGPUTest, NameBasedCacheDistinguishesGeneratedPixelShaders)
{
    GPUTestingEnvironment::ScopedReset AutoReset;

    GPUTestingEnvironment* const pEnv = GPUTestingEnvironment::GetInstance();
    RenderStateCacheCreateInfo   CacheCI{pEnv->GetDevice(), pEnv->GetArchiverFactory()};
    CacheCI.FileHashMode = RENDER_STATE_CACHE_FILE_HASH_MODE_BY_NAME;
    RefCntAutoPtr<IRenderStateCache> pCache;
    CreateRenderStateCache(CacheCI, &pCache);
    ASSERT_NE(pCache, nullptr);

    const LayoutElement      Position{0, 0, 3, VT_FLOAT32, False};
    PBR_Renderer::CreateInfo RendererCI;
    RendererCI.InputLayout           = {&Position, 1};
    RendererCI.EnableIBL             = false;
    RendererCI.CreateDefaultTextures = false;
    RendererCI.GetPSMainSource       = [](PBR_Renderer::PSO_FLAGS Flags) {
        PBR_Renderer::CreateInfo::PSMainSourceInfo Source;
        Source.OutputStruct = "struct PSOutput { float4 Color : SV_Target0; };\n";
        Source.Footer       = (Flags & PBR_Renderer::PSO_FLAG_FIRST_USER_DEFINED) != 0 ?
            "PSOutput PSOut; PSOut.Color = 1.0 - OutColor; return PSOut;\n" :
            "PSOutput PSOut; PSOut.Color = OutColor; return PSOut;\n";
        return Source;
    };
    RadientPBRRenderer Renderer{pEnv->GetDevice(), pCache, pEnv->GetDeviceContext(), RendererCI};

    GraphicsPipelineDesc GraphicsDesc;
    GraphicsDesc.NumRenderTargets             = 1;
    GraphicsDesc.RTVFormats[0]                = TEX_FORMAT_RGBA8_UNORM;
    GraphicsDesc.DepthStencilDesc.DepthEnable = False;

    using Accessor = PBR_Renderer::PsoCacheAccessor;

    const Accessor             Pipelines = Renderer.GetPsoCacheAccessor(GraphicsDesc);
    const PBR_Renderer::PSOKey DepthKey{PBR_Renderer::RenderPassType::Main, PBR_Renderer::PSO_FLAG_NONE, CULL_MODE_BACK, PBR_Renderer::DebugViewType::SceneDepth};
    const PBR_Renderer::PSOKey InvertedKey{PBR_Renderer::PSO_FLAG_FIRST_USER_DEFINED, DepthKey};
    IPipelineState* const      pDepth    = Pipelines.Get(DepthKey, Accessor::GET_FLAG_CREATE_IF_NULL);
    IPipelineState* const      pInverted = Pipelines.Get(InvertedKey, Accessor::GET_FLAG_CREATE_IF_NULL);
    ASSERT_NE(pDepth, nullptr);
    ASSERT_NE(pInverted, nullptr);
    EXPECT_NE(pDepth, pInverted);
}
#endif

TEST(RadientPBRRendererGPUTest, SeparatesFrameAndMaterialResources)
{
    GPUTestingEnvironment::ScopedReset AutoReset;

    GPUTestingEnvironment* pEnv     = GPUTestingEnvironment::GetInstance();
    IRenderDevice*         pDevice  = pEnv->GetDevice();
    IDeviceContext*        pContext = pEnv->GetDeviceContext();
    ASSERT_NE(pDevice, nullptr);
    ASSERT_NE(pContext, nullptr);

    PBR_Renderer::CreateInfo RendererCI{};
    RendererCI.EnableIBL             = false;
    RendererCI.EnableSheen           = true;
    RendererCI.EnableSpecular        = true;
    RendererCI.EnableShadows         = true;
    RendererCI.CreateDefaultTextures = false;
    RendererCI.NumBRDFSamples        = 16;

    RadientPBRRenderer Renderer{pDevice, nullptr, pContext, RendererCI};

    ITextureView* const pPreintegratedSheen = Renderer.GetPreintegratedSheen_SRV();
    ASSERT_NE(pPreintegratedSheen, nullptr);
    EXPECT_EQ(pPreintegratedSheen->GetDesc().Format, TEX_FORMAT_R16_FLOAT);

    RefCntAutoPtr<IShaderResourceBinding> pFrameSRB;
    RefCntAutoPtr<IShaderResourceBinding> pMaterialSRB;
    Renderer.CreateResourceBinding(pFrameSRB.GetAddressOfEmpty(), 0);
    Renderer.CreateResourceBinding(pMaterialSRB.GetAddressOfEmpty(), 1);
    ASSERT_NE(pFrameSRB, nullptr);
    ASSERT_NE(pMaterialSRB, nullptr);

    // Sheen must also be bound on a frame SRB when IBL is disabled.
    IShaderResourceVariable* const pSheen = pFrameSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_PreintegratedSheen");
    ASSERT_NE(pSheen, nullptr);
    EXPECT_EQ(pSheen->GetType(), SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE);
    EXPECT_EQ(pSheen->Get(), pPreintegratedSheen);

    const PipelineResourceSignatureDesc& FrameDesc = pFrameSRB->GetPipelineResourceSignature()->GetDesc();
    EXPECT_EQ(FrameDesc.BindingIndex, 0);
    EXPECT_TRUE(HasResource(FrameDesc, "cbFrameAttribs"));
    EXPECT_TRUE(HasResource(FrameDesc, "cbJointTransforms"));
    EXPECT_TRUE(HasResource(FrameDesc, "g_MorphTargetDeltas"));
    EXPECT_TRUE(HasResource(FrameDesc, "g_ShadowMap"));
    EXPECT_TRUE(HasResource(FrameDesc, "g_PreintegratedSheen"));
    EXPECT_FALSE(HasResource(FrameDesc, "cbPrimitiveAttribs"));
    EXPECT_FALSE(HasResource(FrameDesc, "cbMaterialAttribs"));
    EXPECT_FALSE(HasResource(FrameDesc, "g_BaseColorMap"));

    const PipelineResourceSignatureDesc& MaterialDesc = pMaterialSRB->GetPipelineResourceSignature()->GetDesc();
    EXPECT_EQ(MaterialDesc.BindingIndex, 1);
    EXPECT_FALSE(HasResource(MaterialDesc, "cbFrameAttribs"));
    EXPECT_FALSE(HasResource(MaterialDesc, "cbJointTransforms"));
    EXPECT_FALSE(HasResource(MaterialDesc, "g_MorphTargetDeltas"));
    EXPECT_FALSE(HasResource(MaterialDesc, "g_ShadowMap"));
    EXPECT_FALSE(HasResource(MaterialDesc, "g_PreintegratedSheen"));
    EXPECT_TRUE(HasResource(MaterialDesc, "cbPrimitiveAttribs"));
    EXPECT_TRUE(HasResource(MaterialDesc, "cbMaterialAttribs"));
    EXPECT_TRUE(HasResource(MaterialDesc, "g_BaseColorMap"));
    EXPECT_TRUE(HasResource(MaterialDesc, "g_SpecularMap"));
    EXPECT_TRUE(HasResource(MaterialDesc, "g_SpecularColorMap"));

    EXPECT_EQ(Renderer.GetPBRMaterialAttribsSize(PBR_Renderer::PSO_FLAG_ENABLE_SPECULAR),
              Renderer.GetPBRMaterialAttribsSize(PBR_Renderer::PSO_FLAG_NONE) + sizeof(float4));
}

TEST(RadientPBRRendererGPUTest, RefreshesFrameSRBWhenRendererBuffersChange)
{
    GPUTestingEnvironment::ScopedReset AutoReset;

    GPUTestingEnvironment* pEnv     = GPUTestingEnvironment::GetInstance();
    IRenderDevice*         pDevice  = pEnv->GetDevice();
    IDeviceContext*        pContext = pEnv->GetDeviceContext();
    ASSERT_NE(pDevice, nullptr);
    ASSERT_NE(pContext, nullptr);

    const auto CreateStructuredBuffer = [pDevice](const char* Name, Uint32 ElementByteStride) {
        BufferDesc Desc;
        Desc.Name              = Name;
        Desc.Size              = 2 * ElementByteStride;
        Desc.Usage             = USAGE_DEFAULT;
        Desc.BindFlags         = BIND_SHADER_RESOURCE;
        Desc.Mode              = BUFFER_MODE_STRUCTURED;
        Desc.ElementByteStride = ElementByteStride;

        RefCntAutoPtr<IBuffer> pBuffer;
        pDevice->CreateBuffer(Desc, nullptr, pBuffer.GetAddressOfEmpty());
        return pBuffer;
    };

    RefCntAutoPtr<IBuffer> pFirstJointBuffer =
        CreateStructuredBuffer("First Radient test joint buffer", sizeof(float4x4));
    RefCntAutoPtr<IBuffer> pSecondJointBuffer =
        CreateStructuredBuffer("Second Radient test joint buffer", sizeof(float4x4));
    RefCntAutoPtr<IBuffer> pFirstMorphTargetBuffer =
        CreateStructuredBuffer("First Radient test morph target buffer", sizeof(Float32));
    RefCntAutoPtr<IBuffer> pSecondMorphTargetBuffer =
        CreateStructuredBuffer("Second Radient test morph target buffer", sizeof(Float32));
    ASSERT_NE(pFirstJointBuffer, nullptr);
    ASSERT_NE(pSecondJointBuffer, nullptr);
    ASSERT_NE(pFirstMorphTargetBuffer, nullptr);
    ASSERT_NE(pSecondMorphTargetBuffer, nullptr);

    PBR_Renderer::CreateInfo RendererCI{};
    RendererCI.EnableIBL                 = false;
    RendererCI.CreateDefaultTextures     = false;
    RendererCI.CreateDefaultJointsBuffer = false;
    RendererCI.MaxJointCount             = 1;
    RendererCI.JointsBufferMode          = PBR_Renderer::JOINTS_BUFFER_MODE_STRUCTURED;

    RadientPBRRenderer  Renderer{pDevice, nullptr, pContext, RendererCI};
    RadientIBLResources Resources{nullptr, nullptr, nullptr};
    EXPECT_EQ(Renderer.GetJointsBuffer(), nullptr);

    const RadientPBRFrameResources FirstResources{
        pFirstJointBuffer,
        1,
        pFirstMorphTargetBuffer,
        1,
    };
    RefCntAutoPtr<IShaderResourceBinding> pFirstSRB =
        Renderer.GetOrCreateFrameSRB(&Resources, FirstResources);
    ASSERT_NE(pFirstSRB, nullptr);
    EXPECT_EQ(Renderer.GetOrCreateFrameSRB(&Resources, FirstResources).RawPtr(), pFirstSRB.RawPtr());

    IShaderResourceVariable* const pFirstJointsVar =
        pFirstSRB->GetVariableByName(SHADER_TYPE_VERTEX, "g_JointTransforms");
    ASSERT_NE(pFirstJointsVar, nullptr);
    EXPECT_EQ(pFirstJointsVar->Get(), pFirstJointBuffer->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));

    IShaderResourceVariable* const pFirstMorphTargetsVar =
        pFirstSRB->GetVariableByName(SHADER_TYPE_VERTEX, "g_MorphTargetDeltas");
    ASSERT_NE(pFirstMorphTargetsVar, nullptr);
    EXPECT_EQ(pFirstMorphTargetsVar->Get(), pFirstMorphTargetBuffer->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));

    const RadientPBRFrameResources SecondResources{
        pSecondJointBuffer,
        2,
        pSecondMorphTargetBuffer,
        2,
    };
    RefCntAutoPtr<IShaderResourceBinding> pSecondSRB =
        Renderer.GetOrCreateFrameSRB(&Resources, SecondResources);
    ASSERT_NE(pSecondSRB, nullptr);
    EXPECT_NE(pSecondSRB, pFirstSRB);

    IShaderResourceVariable* const pSecondJointsVar =
        pSecondSRB->GetVariableByName(SHADER_TYPE_VERTEX, "g_JointTransforms");
    ASSERT_NE(pSecondJointsVar, nullptr);
    EXPECT_EQ(pSecondJointsVar->Get(), pSecondJointBuffer->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));

    IShaderResourceVariable* const pSecondMorphTargetsVar =
        pSecondSRB->GetVariableByName(SHADER_TYPE_VERTEX, "g_MorphTargetDeltas");
    ASSERT_NE(pSecondMorphTargetsVar, nullptr);
    EXPECT_EQ(pSecondMorphTargetsVar->Get(), pSecondMorphTargetBuffer->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
}

class RadientPBRRendererOITGPUTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        GPUTestingEnvironment* const pEnv = GPUTestingEnvironment::GetInstance();
        pDevice                           = pEnv->GetDevice();
        ASSERT_NE(pDevice, nullptr);
        if (!pDevice->GetDeviceInfo().Features.ComputeShaders)
        {
            GTEST_SKIP() << "OIT requires compute shaders.";
        }

        PBR_Renderer::CreateInfo CI{};
        CI.EnableIBL                 = false;
        CI.EnableSheen               = false;
        CI.CreateDefaultTextures     = false;
        CI.MaxJointCount             = 1;
        CI.JointsBufferMode          = PBR_Renderer::JOINTS_BUFFER_MODE_STRUCTURED;
        CI.MaxActiveMorphTargetCount = 1;
        CI.OITLayerCount             = 4;
        pRenderer                    = std::make_unique<RadientPBRRenderer>(pDevice, nullptr, pEnv->GetDeviceContext(), CI);

        Frame.pJointsBuffer      = pRenderer->GetJointsBuffer();
        Frame.pMorphTargetBuffer = pRenderer->GetMorphTargetBuffer();
        ASSERT_NE(Frame.pJointsBuffer, nullptr);
        ASSERT_NE(Frame.pMorphTargetBuffer, nullptr);
        OIT = pRenderer->CreateOITResources(4, 4);
        ASSERT_TRUE(OIT);
    }

    RefCntAutoPtr<IShaderResourceBinding> GetRegularSRB()
    {
        return pRenderer->GetOrCreateFrameSRB(&IBL, Frame);
    }

    RefCntAutoPtr<IShaderResourceBinding> GetTransparentSRB()
    {
        return pRenderer->GetOrCreateTransparentFrameSRB(&IBL, Frame, OIT);
    }

    static IDeviceObject* GetBinding(IShaderResourceBinding* pSRB, SHADER_TYPE Stage, const char* Name)
    {
        IShaderResourceVariable* const pVar = pSRB->GetVariableByName(Stage, Name);
        EXPECT_NE(pVar, nullptr) << Name;
        return pVar != nullptr ? pVar->Get() : nullptr;
    }

    void CheckTransparentSRB(IShaderResourceBinding* pSRB)
    {
        ASSERT_NE(pSRB, nullptr);
        EXPECT_EQ(GetBinding(pSRB, SHADER_TYPE_PIXEL, "g_OITLayers"), OIT.Layers->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
        EXPECT_EQ(GetBinding(pSRB, SHADER_TYPE_PIXEL, "g_OITTail"), OIT.Tail->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
        EXPECT_EQ(GetTransparentSRB().RawPtr(), pSRB);
    }

    GPUTestingEnvironment::ScopedReset  AutoReset;
    IRenderDevice*                      pDevice = nullptr;
    std::unique_ptr<RadientPBRRenderer> pRenderer;
    RadientIBLResources                 IBL{nullptr, nullptr, nullptr};
    RadientPBRFrameResources            Frame;
    PBR_Renderer::OITResources          OIT;
};

TEST_F(RadientPBRRendererOITGPUTest, CachesRegularAndTransparentFrameSRBs)
{
    const RefCntAutoPtr<IShaderResourceBinding> pRegular = GetRegularSRB();
    ASSERT_NE(pRegular, nullptr);
    EXPECT_EQ(pRenderer->GetOrCreateTransparentFrameSRB(&IBL, Frame, {}), nullptr);

    const RefCntAutoPtr<IShaderResourceBinding> pTransparent = GetTransparentSRB();
    CheckTransparentSRB(pTransparent);
    EXPECT_NE(pRegular, pTransparent);
    EXPECT_EQ(GetRegularSRB(), pRegular);

    // Layer collection needs populated bindings that do not alias its write targets.
    IDeviceObject* const pLayers = GetBinding(pRegular, SHADER_TYPE_PIXEL, "g_OITLayers");
    IDeviceObject* const pTail   = GetBinding(pRegular, SHADER_TYPE_PIXEL, "g_OITTail");
    ASSERT_NE(pLayers, nullptr);
    ASSERT_NE(pTail, nullptr);
    EXPECT_NE(pLayers, OIT.Layers->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
    EXPECT_NE(pTail, OIT.Tail->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
}

TEST_F(RadientPBRRendererOITGPUTest, RefreshesTransparentFrameSRBWhenOITResourcesChange)
{
    const RefCntAutoPtr<IShaderResourceBinding> pInitial = GetTransparentSRB();
    const RefCntAutoPtr<IShaderResourceBinding> pRegular = GetRegularSRB();
    ASSERT_NE(pRegular, nullptr);
    CheckTransparentSRB(pInitial);

    const PBR_Renderer::OITResources Replacement = pRenderer->CreateOITResources(4, 4);
    ASSERT_TRUE(Replacement);
    OIT.Layers                                             = Replacement.Layers;
    const RefCntAutoPtr<IShaderResourceBinding> pNewLayers = GetTransparentSRB();
    EXPECT_NE(pNewLayers, pInitial);
    CheckTransparentSRB(pNewLayers);
    EXPECT_EQ(GetRegularSRB(), pRegular);

    OIT.Tail                                             = Replacement.Tail;
    const RefCntAutoPtr<IShaderResourceBinding> pNewTail = GetTransparentSRB();
    EXPECT_NE(pNewTail, pNewLayers);
    CheckTransparentSRB(pNewTail);
    EXPECT_EQ(GetRegularSRB(), pRegular);
}

TEST_F(RadientPBRRendererOITGPUTest, RefreshesBothFrameSRBsWhenRendererBuffersChange)
{
    const RefCntAutoPtr<IShaderResourceBinding> pRegular     = GetRegularSRB();
    const RefCntAutoPtr<IShaderResourceBinding> pTransparent = GetTransparentSRB();
    ASSERT_NE(pRegular, nullptr);
    ASSERT_NE(pTransparent, nullptr);

    const auto CheckBuffers = [this](IShaderResourceBinding* pSRB) {
        ASSERT_NE(pSRB, nullptr);
        EXPECT_EQ(GetBinding(pSRB, SHADER_TYPE_VERTEX, "g_JointTransforms"), Frame.pJointsBuffer->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
        EXPECT_EQ(GetBinding(pSRB, SHADER_TYPE_VERTEX, "g_MorphTargetDeltas"), Frame.pMorphTargetBuffer->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
    };

    // Either pass may be the first to encounter a new shared buffer version.
    RefCntAutoPtr<IBuffer> pJoints;
    pDevice->CreateBuffer(Frame.pJointsBuffer->GetDesc(), nullptr, &pJoints);
    ASSERT_NE(pJoints, nullptr);
    Frame.pJointsBuffer = pJoints;
    ++Frame.JointsBufferVersion;
    const RefCntAutoPtr<IShaderResourceBinding> pRegularWithJoints     = GetRegularSRB();
    const RefCntAutoPtr<IShaderResourceBinding> pTransparentWithJoints = GetTransparentSRB();
    EXPECT_NE(pRegularWithJoints, pRegular);
    EXPECT_NE(pTransparentWithJoints, pTransparent);
    CheckBuffers(pRegularWithJoints);
    CheckBuffers(pTransparentWithJoints);

    RefCntAutoPtr<IBuffer> pMorphTargets;
    pDevice->CreateBuffer(Frame.pMorphTargetBuffer->GetDesc(), nullptr, &pMorphTargets);
    ASSERT_NE(pMorphTargets, nullptr);
    Frame.pMorphTargetBuffer = pMorphTargets;
    ++Frame.MorphTargetBufferVersion;
    const RefCntAutoPtr<IShaderResourceBinding> pTransparentWithMorphs = GetTransparentSRB();
    const RefCntAutoPtr<IShaderResourceBinding> pRegularWithMorphs     = GetRegularSRB();
    EXPECT_NE(pTransparentWithMorphs, pTransparentWithJoints);
    EXPECT_NE(pRegularWithMorphs, pRegularWithJoints);
    CheckBuffers(pTransparentWithMorphs);
    CheckBuffers(pRegularWithMorphs);
}

TEST_F(RadientPBRRendererOITGPUTest, RemovesBothFrameSRBsForOneView)
{
    RadientIBLResources                         OtherView{nullptr, nullptr, nullptr};
    const RefCntAutoPtr<IShaderResourceBinding> pOther = pRenderer->GetOrCreateTransparentFrameSRB(&OtherView, Frame, OIT);
    ASSERT_NE(pOther, nullptr);

    // Only the cache should own these bindings when the view starts resizing.
    RefCntWeakPtr<IShaderResourceBinding> WeakRegular{GetRegularSRB()};
    RefCntWeakPtr<IShaderResourceBinding> WeakTransparent{GetTransparentSRB()};
    ASSERT_NE(WeakRegular.Lock(), nullptr);
    ASSERT_NE(WeakTransparent.Lock(), nullptr);
    pRenderer->RemoveFrameSRBs(&IBL);
    EXPECT_EQ(WeakRegular.Lock(), nullptr);
    EXPECT_EQ(WeakTransparent.Lock(), nullptr);
    EXPECT_EQ(pRenderer->GetOrCreateTransparentFrameSRB(&OtherView, Frame, OIT), pOther);

    OIT = pRenderer->CreateOITResources(8, 8);
    ASSERT_TRUE(OIT);
    const RefCntAutoPtr<IShaderResourceBinding> pRegular = GetRegularSRB();
    ASSERT_NE(pRegular, nullptr);
    CheckTransparentSRB(GetTransparentSRB());
    EXPECT_EQ(GetRegularSRB(), pRegular);
}

TEST(RadientPBRRendererGPUTest, ViewsOwnIndependentIBLResources)
{
    GPUTestingEnvironment::ScopedReset AutoReset;

    GPUTestingEnvironment* pEnv     = GPUTestingEnvironment::GetInstance();
    IRenderDevice*         pDevice  = pEnv->GetDevice();
    IDeviceContext*        pContext = pEnv->GetDeviceContext();
    ASSERT_NE(pDevice, nullptr);
    ASSERT_NE(pContext, nullptr);

    PBR_Renderer::CreateInfo RendererCI{};
    RendererCI.EnableIBL      = true;
    RendererCI.EnableSheen    = true;
    RendererCI.NumBRDFSamples = 16;

    RadientPBRRenderer Renderer{pDevice, nullptr, pContext, RendererCI};

    ASSERT_NE(Renderer.GetFrameAttribsCB(), nullptr);

    RadientEngineCreateInfo EngineCI;
    EngineCI.WorkerThreadCount = 1;
    RefCntAutoPtr<IRadientEngine> pEngine;
    ASSERT_EQ(CreateRadientEngine(EngineCI, &pEngine), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientRenderer> pViewRenderer;
    ASSERT_EQ(pEngine->CreateRenderer({}, &pViewRenderer), RADIENT_STATUS_OK);
    RefCntAutoPtr<IRadientView> pFirstView;
    RefCntAutoPtr<IRadientView> pSecondView;
    ASSERT_EQ(pViewRenderer->CreateView({}, &pFirstView), RADIENT_STATUS_OK);
    ASSERT_EQ(pViewRenderer->CreateView({}, &pSecondView), RADIENT_STATUS_OK);
    ASSERT_NE(pFirstView, nullptr);
    ASSERT_NE(pSecondView, nullptr);

    RadientViewImpl* pFirstViewImpl  = ClassPtrCast<RadientViewImpl>(pFirstView.RawPtr());
    RadientViewImpl* pSecondViewImpl = ClassPtrCast<RadientViewImpl>(pSecondView.RawPtr());
    ASSERT_NE(pFirstViewImpl, nullptr);
    ASSERT_NE(pSecondViewImpl, nullptr);

    ASSERT_EQ(pFirstViewImpl->Prepare(Renderer, pContext), RADIENT_STATUS_OK);
    ASSERT_EQ(pSecondViewImpl->Prepare(Renderer, pContext), RADIENT_STATUS_OK);

    RefCntAutoPtr<IShaderResourceBinding> pFirstFrameSRB =
        Renderer.GetOrCreateFrameSRB(pFirstViewImpl->GetIBLResources());
    RefCntAutoPtr<IShaderResourceBinding> pSecondFrameSRB =
        Renderer.GetOrCreateFrameSRB(pSecondViewImpl->GetIBLResources());

    ITextureView* const pFirstIrradiance       = pFirstViewImpl->GetIrradianceCubeSRV();
    ITextureView* const pFirstPrefiltered      = pFirstViewImpl->GetPrefilteredEnvMapSRV();
    ITextureView* const pFirstPrefilteredSheen = pFirstViewImpl->GetPrefilteredSheenEnvMapSRV();
    ASSERT_NE(pFirstIrradiance, nullptr);
    ASSERT_NE(pFirstPrefiltered, nullptr);
    ASSERT_NE(pFirstPrefilteredSheen, nullptr);
    if (pDevice->GetDeviceInfo().IsD3DDevice() || pDevice->GetDeviceInfo().IsVulkanDevice())
    {
        EXPECT_EQ(pFirstIrradiance->GetTexture()->GetState(), RESOURCE_STATE_SHADER_RESOURCE);
        EXPECT_EQ(pFirstPrefiltered->GetTexture()->GetState(), RESOURCE_STATE_SHADER_RESOURCE);
        EXPECT_EQ(pFirstPrefilteredSheen->GetTexture()->GetState(), RESOURCE_STATE_SHADER_RESOURCE);
    }

    EXPECT_NE(pFirstIrradiance, pSecondViewImpl->GetIrradianceCubeSRV());
    EXPECT_NE(pFirstPrefiltered, pSecondViewImpl->GetPrefilteredEnvMapSRV());
    EXPECT_NE(pFirstPrefilteredSheen, pSecondViewImpl->GetPrefilteredSheenEnvMapSRV());

    ASSERT_NE(pFirstFrameSRB, nullptr);
    ASSERT_NE(pSecondFrameSRB, nullptr);
    EXPECT_NE(pFirstFrameSRB, pSecondFrameSRB);

    // The renderer's lookup textures must be populated on each view's own frame SRB.
    for (IShaderResourceBinding* pFrameSRB : {pFirstFrameSRB.RawPtr(), pSecondFrameSRB.RawPtr()})
    {
        IShaderResourceVariable* const pGGX   = pFrameSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_PreintegratedGGX");
        IShaderResourceVariable* const pSheen = pFrameSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_PreintegratedSheen");
        ASSERT_NE(pGGX, nullptr);
        ASSERT_NE(pSheen, nullptr);
        EXPECT_EQ(pGGX->GetType(), SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE);
        EXPECT_EQ(pSheen->GetType(), SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE);
        EXPECT_EQ(pGGX->Get(), Renderer.GetPreintegratedGGX_SRV());
        EXPECT_EQ(pSheen->Get(), Renderer.GetPreintegratedSheen_SRV());
    }

    IShaderResourceVariable* const pFirstIrradianceVar =
        pFirstFrameSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_IrradianceMap");
    IShaderResourceVariable* const pFirstPrefilteredVar =
        pFirstFrameSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_PrefilteredEnvMap");
    IShaderResourceVariable* const pFirstPrefilteredSheenVar =
        pFirstFrameSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_PrefilteredSheenEnvMap");
    ASSERT_NE(pFirstIrradianceVar, nullptr);
    ASSERT_NE(pFirstPrefilteredVar, nullptr);
    ASSERT_NE(pFirstPrefilteredSheenVar, nullptr);
    EXPECT_EQ(pFirstIrradianceVar->Get(), pFirstIrradiance);
    EXPECT_EQ(pFirstPrefilteredVar->Get(), pFirstPrefiltered);
    EXPECT_EQ(pFirstPrefilteredSheenVar->Get(), pFirstPrefilteredSheen);

    ASSERT_EQ(pFirstViewImpl->Prepare(Renderer, pContext), RADIENT_STATUS_OK);
    EXPECT_EQ(Renderer.GetOrCreateFrameSRB(pFirstViewImpl->GetIBLResources()).RawPtr(),
              pFirstFrameSRB.RawPtr());
    EXPECT_EQ(pFirstViewImpl->GetIrradianceCubeSRV(), pFirstIrradiance);
    EXPECT_EQ(pFirstViewImpl->GetPrefilteredEnvMapSRV(), pFirstPrefiltered);
    EXPECT_EQ(pFirstViewImpl->GetPrefilteredSheenEnvMapSRV(), pFirstPrefilteredSheen);
}

} // namespace
