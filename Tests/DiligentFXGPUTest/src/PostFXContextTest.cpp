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

#include "PostProcess/Common/interface/PostFXContext.hpp"
#include "PostProcess/Bloom/interface/Bloom.hpp"
#include "PostProcess/DepthOfField/interface/DepthOfField.hpp"
#include "PostProcess/ScreenSpaceAmbientOcclusion/interface/ScreenSpaceAmbientOcclusion.hpp"
#include "PostProcess/ScreenSpaceReflection/interface/ScreenSpaceReflection.hpp"
#include "PostProcess/TemporalAntiAliasing/interface/TemporalAntiAliasing.hpp"

#include "GPUTestingEnvironment.hpp"
#include "gtest/gtest.h"

namespace Diligent
{
namespace HLSL
{
#include "Shaders/Common/public/BasicStructures.fxh"
#include "Shaders/PostProcess/ScreenSpaceAmbientOcclusion/public/ScreenSpaceAmbientOcclusionStructures.fxh"
#include "Shaders/PostProcess/ScreenSpaceReflection/public/ScreenSpaceReflectionStructures.fxh"
} // namespace HLSL

namespace
{

RefCntAutoPtr<ITexture> CreateInput(IRenderDevice* pDevice, TEXTURE_FORMAT Format, Uint32 Size)
{
    TextureDesc Desc{"PostFX test input", RESOURCE_DIM_TEX_2D, Size, Size, 1, Format};
    Desc.BindFlags = BIND_SHADER_RESOURCE;
    RefCntAutoPtr<ITexture> pTexture;
    pDevice->CreateTexture(Desc, nullptr, &pTexture);
    return pTexture;
}

// Reuse matching requests across frames, keeping simultaneous targets and different views independent.
TEST(PostFXContextTest, IntermediateTextures)
{
    Testing::GPUTestingEnvironment::ScopedReset AutoReset;
    IRenderDevice* const                        pDevice = Testing::GPUTestingEnvironment::GetInstance()->GetDevice();
    PostFXContext                               First{pDevice, {}};
    PostFXContext                               Second{pDevice, {}};
    First.PrepareResources(pDevice, {0, 16, 16}, PostFXContext::FEATURE_FLAG_NONE, PostFXContext::RESOURCE_NONE);
    Second.PrepareResources(pDevice, {0, 16, 16}, PostFXContext::FEATURE_FLAG_NONE, PostFXContext::RESOURCE_NONE);

    TextureDesc Desc{"First use", RESOURCE_DIM_TEX_2D, 16, 16, 1, TEX_FORMAT_RGBA16_FLOAT};
    Desc.BindFlags                   = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    PostFXTextureCache&     Cache    = First.GetTextureCache();
    const UniqueIdentifier  Version  = Cache.GetVersion();
    RefCntAutoPtr<ITexture> pTexture = Cache.Get(Desc);
    ASSERT_NE(pTexture, nullptr);

    Desc.Name                       = "Second use";
    RefCntAutoPtr<ITexture> pShared = Cache.Get(Desc);
    EXPECT_EQ(pShared, pTexture);
    const RefCntAutoPtr<ITexture> pOther = Cache.Get(Desc, 1);
    ASSERT_NE(pOther, nullptr);
    EXPECT_NE(pOther, pTexture);
    EXPECT_EQ(Cache.Get(Desc, 1), pOther);
    EXPECT_NE(Second.GetTextureCache().Get(Desc), pTexture);
    EXPECT_NE(Second.GetTextureCache().GetVersion(), Version);

    First.PrepareResources(pDevice, {1, 16, 16}, PostFXContext::FEATURE_FLAG_REVERSED_DEPTH, PostFXContext::RESOURCE_CLOSEST_MOTION);
    EXPECT_EQ(Cache.GetVersion(), Version);
    EXPECT_EQ(Cache.Get(Desc), pTexture);

    Desc.MipLevels                                  = 0;
    const RefCntAutoPtr<ITexture> pMipmappedTexture = Cache.Get(Desc);
    ASSERT_NE(pMipmappedTexture, nullptr);
    EXPECT_NE(pMipmappedTexture, pTexture);
    EXPECT_EQ(Cache.Get(Desc), pMipmappedTexture);

    // Dropping the last owner's reference releases the texture without clearing the cache.
    const RefCntWeakPtr<ITexture> Original{pTexture};
    pTexture.Release();
    EXPECT_TRUE(Original.IsValid());
    pShared.Release();
    EXPECT_FALSE(Original.IsValid());

    Desc.MipLevels = 1;
    pTexture       = Cache.Get(Desc);
    ASSERT_NE(pTexture, nullptr);
    EXPECT_EQ(Cache.Get(Desc), pTexture);
    EXPECT_EQ(Cache.Get(Desc, 1), pOther);
    EXPECT_EQ(Cache.GetVersion(), Version);

    // A resize invalidates the lookup even if a caller still owns the old texture.
    First.PrepareResources(pDevice, {2, 8, 8}, PostFXContext::FEATURE_FLAG_NONE, PostFXContext::RESOURCE_NONE);
    EXPECT_NE(Cache.GetVersion(), Version);
    EXPECT_NE(Cache.Get(Desc), pTexture);
}

// A one-time color copy, e.g. on the first TAA frame, must not keep the source alive in the cached SRB.
TEST(PostFXContextTest, ReleasesColorCopySource)
{
    Testing::GPUTestingEnvironment::ScopedReset AutoReset;
    IRenderDevice* const                        pDevice  = Testing::GPUTestingEnvironment::GetInstance()->GetDevice();
    IDeviceContext* const                       pContext = Testing::GPUTestingEnvironment::GetInstance()->GetDeviceContext();
    PostFXContext                               PostFX{pDevice, {}};
    PostFX.PrepareResources(pDevice, {0, 16, 16}, PostFXContext::FEATURE_FLAG_NONE, PostFXContext::RESOURCE_NONE);

    TextureDesc Desc{"Shared HDR", RESOURCE_DIM_TEX_2D, 16, 16, 1, TEX_FORMAT_RGBA16_FLOAT};
    Desc.BindFlags                        = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    RefCntAutoPtr<ITexture>       pSource = PostFX.GetTextureCache().Get(Desc);
    const RefCntAutoPtr<ITexture> pDest   = PostFX.GetTextureCache().Get(Desc, 1);
    ASSERT_NE(pSource, nullptr);
    ASSERT_NE(pDest, nullptr);

    const PostFXContext::TextureOperationAttribs Attribs{pDevice, nullptr, pContext};
    PostFX.CopyTextureColor(Attribs, pSource->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE), pDest->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET));

    const RefCntWeakPtr<ITexture> Source{pSource};
    pSource.Release();
    pContext->Flush();
    pContext->WaitForIdle();
    pContext->InvalidateState();
    EXPECT_FALSE(Source.IsValid());
}

// HDR chains share views by descriptor, regardless of how many levels each user filters.
TEST(PostFXContextTest, MipChainResources)
{
    Testing::GPUTestingEnvironment::ScopedReset AutoReset;
    IRenderDevice* const                        pDevice = Testing::GPUTestingEnvironment::GetInstance()->GetDevice();
    PostFXMipChainCache                         Cache{pDevice};
    TextureDesc                                 Desc{"HDR", RESOURCE_DIM_TEX_2D, 128, 64, 1, TEX_FORMAT_RGBA16_FLOAT};

    EXPECT_EQ(Cache.Find(Desc), nullptr);
    std::shared_ptr<PostFXMipChain> pChain = Cache.Get(Desc, 3);
    ASSERT_NE(pChain, nullptr);
    EXPECT_EQ(pChain->pTexture->GetDesc().MipLevels, 8u);
    ASSERT_EQ(pChain->RTVs.size(), 3u);
    const bool PerMipSRVs = pDevice->GetDeviceInfo().Features.TextureSubresourceViews;
    EXPECT_EQ(pChain->SRVs.size(), PerMipSRVs ? 3u : 0u);
    EXPECT_EQ(pChain->pIntermediate == nullptr, PerMipSRVs);

    const RefCntWeakPtr<ITextureView> FirstView{pChain->RTVs[0]};
    Desc.Name = "Another pass";
    EXPECT_EQ(Cache.Find(Desc), pChain);
    EXPECT_EQ(Cache.Find(Desc, 1), nullptr);
    EXPECT_EQ(Cache.Get(Desc, 6), pChain);
    ASSERT_EQ(pChain->RTVs.size(), 6u);
    EXPECT_EQ(FirstView.Lock(), pChain->RTVs[0]);
    EXPECT_EQ(Cache.Get(Desc, 2), pChain);
    EXPECT_EQ(pChain->RTVs.size(), 6u);

    const std::shared_ptr<PostFXMipChain> pOther = Cache.Get(Desc, 12, 1);
    ASSERT_NE(pOther, nullptr);
    EXPECT_NE(pOther->pTexture, pChain->pTexture);
    EXPECT_EQ(pOther->RTVs.size(), 8u);

    TextureDesc DepthDesc                        = Desc;
    DepthDesc.Format                             = TEX_FORMAT_R32_FLOAT;
    const std::shared_ptr<PostFXMipChain> pDepth = Cache.Get(DepthDesc, 3);
    ASSERT_NE(pDepth, nullptr);
    EXPECT_NE(pDepth->pTexture, pChain->pTexture);

    pChain.reset();
    EXPECT_FALSE(FirstView.IsValid());
    EXPECT_EQ(Cache.Find(Desc), nullptr);
}

// Matching descriptors and indices must not alias standalone textures and mip chains.
TEST(PostFXContextTest, IndependentTextureAndMipChainCaches)
{
    Testing::GPUTestingEnvironment::ScopedReset AutoReset;
    IRenderDevice* const                        pDevice = Testing::GPUTestingEnvironment::GetInstance()->GetDevice();
    PostFXContext                               PostFX{pDevice, {}};
    PostFXTextureCache&                         TextureCache  = PostFX.GetTextureCache();
    PostFXMipChainCache&                        MipChainCache = PostFX.GetMipChainCache();
    TextureDesc                                 Desc{"HDR", RESOURCE_DIM_TEX_2D, 64, 64, 1, TEX_FORMAT_RGBA16_FLOAT, 0};
    Desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;

    const RefCntAutoPtr<ITexture>   pTexture = TextureCache.Get(Desc);
    std::shared_ptr<PostFXMipChain> pChain   = MipChainCache.Get(Desc, 3);
    ASSERT_NE(pTexture, nullptr);
    ASSERT_NE(pChain, nullptr);
    EXPECT_NE(pChain->pTexture, pTexture);
    EXPECT_EQ(TextureCache.Get(Desc), pTexture);
    EXPECT_EQ(MipChainCache.Get(Desc, 3), pChain);

    // Keeping the texture alive must not keep the chain or its views cached.
    const RefCntAutoPtr<ITexture> pOldTexture = pChain->pTexture;
    ASSERT_FALSE(pChain->RTVs.empty());
    const RefCntWeakPtr<ITextureView> FirstView{pChain->RTVs[0]};
    pChain.reset();
    EXPECT_FALSE(FirstView.IsValid());
    pChain = MipChainCache.Get(Desc, 3);
    ASSERT_NE(pChain, nullptr);
    EXPECT_NE(pChain->pTexture, pOldTexture);
    EXPECT_EQ(TextureCache.Get(Desc), pTexture);

    TextureCache.Clear();
    const RefCntAutoPtr<ITexture> pNewTexture = TextureCache.Get(Desc);
    ASSERT_NE(pNewTexture, nullptr);
    EXPECT_NE(pNewTexture, pTexture);
    EXPECT_EQ(MipChainCache.Get(Desc, 3), pChain);

    MipChainCache.Clear();
    EXPECT_NE(MipChainCache.Get(Desc, 3), pChain);
    EXPECT_EQ(TextureCache.Get(Desc), pNewTexture);
}

// SSAO prepares first in Radient. Its full-resolution depth pyramid must also fit SSR's longer mip chain.
TEST(PostFXContextTest, SharedDepthPyramid)
{
    Testing::GPUTestingEnvironment::ScopedReset AutoReset;
    IRenderDevice* const                        pDevice  = Testing::GPUTestingEnvironment::GetInstance()->GetDevice();
    IDeviceContext* const                       pContext = Testing::GPUTestingEnvironment::GetInstance()->GetDeviceContext();
    PostFXContext                               PostFX{pDevice, {}};
    PostFX.PrepareResources(pDevice, {0, 128, 128}, PostFXContext::FEATURE_FLAG_NONE);
    ScreenSpaceAmbientOcclusion SSAO{pDevice, {}};
    ScreenSpaceReflection       SSR{pDevice, {}};
    SSAO.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceAmbientOcclusion::FEATURE_FLAG_NONE);

    TextureDesc Desc{"Shared depth", RESOURCE_DIM_TEX_2D, 128, 128, 1, TEX_FORMAT_R32_FLOAT, 0};
    Desc.BindFlags                            = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    PostFXMipChainCache&                Cache = PostFX.GetMipChainCache();
    const std::weak_ptr<PostFXMipChain> Depth = Cache.Find(Desc);
    ASSERT_FALSE(Depth.expired());
    const RefCntWeakPtr<ITexture> DepthTexture{Depth.lock()->pTexture};
    const RefCntWeakPtr<ITexture> Copy{Depth.lock()->pIntermediate};
    EXPECT_EQ(Copy.IsValid(), !PostFX.GetSupportedFeatures().TextureSubresourceViews);

    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);
    SSAO.ReleaseBindings();
    EXPECT_FALSE(Depth.expired());
    EXPECT_EQ(Copy.IsValid(), !PostFX.GetSupportedFeatures().TextureSubresourceViews);

    SSAO.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceAmbientOcclusion::FEATURE_FLAG_NONE);
    SSR.ReleaseBindings();
    EXPECT_FALSE(Depth.expired());
    EXPECT_EQ(Copy.IsValid(), !PostFX.GetSupportedFeatures().TextureSubresourceViews);

    // After a same-size cache reset, SSAO must acquire new views even while SSR owns the old pyramid.
    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);
    Cache.Clear();
    SSAO.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceAmbientOcclusion::FEATURE_FLAG_NONE);
    const std::weak_ptr<PostFXMipChain> Replacement = Cache.Find(Desc);
    EXPECT_FALSE(Replacement.expired());
    EXPECT_FALSE(Depth.expired());

    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);
    EXPECT_TRUE(Depth.expired());
    EXPECT_FALSE(DepthTexture.IsValid());
    EXPECT_FALSE(Copy.IsValid());

    // At half resolution, neither the AO estimate nor its history needs the full-resolution pyramid.
    SSAO.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceAmbientOcclusion::FEATURE_FLAG_HALF_RESOLUTION);
    EXPECT_FALSE(Replacement.expired());
    SSR.ReleaseBindings();
    EXPECT_TRUE(Replacement.expired());
}

// Full-resolution occlusion can reuse SSR roughness at either ray resolution.
TEST(PostFXContextTest, SharedRoughnessAndOcclusion)
{
    Testing::GPUTestingEnvironment::ScopedReset AutoReset;
    Testing::GPUTestingEnvironment* const       pEnvironment = Testing::GPUTestingEnvironment::GetInstance();
    IRenderDevice* const                        pDevice      = pEnvironment->GetDevice();
    IDeviceContext* const                       pContext     = pEnvironment->GetDeviceContext();
    PostFXContext                               PostFX{pDevice, {}};
    PostFX.PrepareResources(pDevice, {0, 128, 128}, PostFXContext::FEATURE_FLAG_NONE);
    ScreenSpaceReflection       SSR{pDevice, {}};
    ScreenSpaceAmbientOcclusion SSAO{pDevice, {}};

    PostFXTextureCache& Cache = PostFX.GetTextureCache();
    TextureDesc         Desc{"Full-resolution intermediate", RESOURCE_DIM_TEX_2D, 128, 128, 1, TEX_FORMAT_R8_UNORM};
    Desc.BindFlags                = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    constexpr float ClearColor[4] = {1.f, 0.f, 0.f, 0.f};
    Desc.ClearValue.SetColor(Desc.Format, ClearColor);

    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);
    const RefCntWeakPtr<ITexture> Original{Cache.Get(Desc)};
    ASSERT_TRUE(Original.IsValid());
    SSAO.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceAmbientOcclusion::FEATURE_FLAG_NONE);
    SSR.ReleaseBindings();
    EXPECT_TRUE(Original.IsValid());

    // Neither a depth cache reset nor a change in ray resolution affects the shared texture.
    PostFX.GetMipChainCache().Clear();
    SSAO.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceAmbientOcclusion::FEATURE_FLAG_NONE);
    EXPECT_TRUE(Original.IsValid());
    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_HALF_RESOLUTION);

    // The old texture stays alive only until both effects have switched to the new cache version.
    Cache.Clear();
    SSAO.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceAmbientOcclusion::FEATURE_FLAG_NONE);
    const RefCntWeakPtr<ITexture> Replacement{Cache.Get(Desc)};
    ASSERT_TRUE(Replacement.IsValid());
    EXPECT_TRUE(Original.IsValid());
    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_HALF_RESOLUTION);
    EXPECT_FALSE(Original.IsValid());

    // The upsampled result must remain available independently of SSR's scratch texture.
    SSAO.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceAmbientOcclusion::FEATURE_FLAG_HALF_RESOLUTION);
    EXPECT_TRUE(Replacement.IsValid());
    SSR.ReleaseBindings();
    EXPECT_FALSE(Replacement.IsValid());
}

// The opaque pass writes both depths in one draw. A later TAA refresh must leave opaque mip zero intact.
TEST(PostFXContextTest, FusedDepthReprojection)
{
    Testing::GPUTestingEnvironment::ScopedReset AutoReset;
    IRenderDevice* const                        pDevice  = Testing::GPUTestingEnvironment::GetInstance()->GetDevice();
    IDeviceContext* const                       pContext = Testing::GPUTestingEnvironment::GetInstance()->GetDeviceContext();
    PostFXContext                               PostFX{pDevice, {}};
    if (!PostFX.GetSupportedFeatures().TextureSubresourceViews)
    {
        GTEST_SKIP() << "Fused reprojection requires per-mip views";
    }

    constexpr PostFXContext::RESOURCE_FLAGS Resources = PostFXContext::RESOURCE_REPROJECTED_DEPTH | PostFXContext::RESOURCE_DEPTH_PYRAMID;
    PostFX.PrepareResources(pDevice, {0, 16, 16}, PostFXContext::FEATURE_FLAG_NONE, Resources);

    TextureDesc Desc{"Opaque depth", RESOURCE_DIM_TEX_2D, 16, 16, 1, TEX_FORMAT_R32_FLOAT};
    Desc.BindFlags                               = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    const std::shared_ptr<PostFXMipChain> pChain = PostFX.GetMipChainCache().Get(Desc, 1);
    ASSERT_NE(pChain, nullptr);
    RefCntAutoPtr<ITexture> pDepth;
    pDevice->CreateTexture(Desc, nullptr, &pDepth);
    ASSERT_NE(pDepth, nullptr);

    Desc.Name           = "Depth readback";
    Desc.BindFlags      = BIND_NONE;
    Desc.Usage          = USAGE_STAGING;
    Desc.CPUAccessFlags = CPU_ACCESS_READ;
    RefCntAutoPtr<ITexture> pReadback;
    pDevice->CreateTexture(Desc, nullptr, &pReadback);
    ASSERT_NE(pReadback, nullptr);
    const RenderDeviceInfo& DeviceInfo  = pDevice->GetDeviceInfo();
    const auto              ExpectDepth = [&](ITexture* pSource, float Expected) {
        pContext->CopyTexture({pSource, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, pReadback, RESOURCE_STATE_TRANSITION_MODE_TRANSITION});
        pContext->WaitForIdle();
        const MAP_FLAGS          Flags = DeviceInfo.Type == RENDER_DEVICE_TYPE_D3D11 || DeviceInfo.IsGLDevice() ? MAP_FLAG_NONE : MAP_FLAG_DO_NOT_WAIT;
        MappedTextureSubresource Mapped;
        pContext->MapTextureSubresource(pReadback, 0, 0, MAP_READ, Flags, nullptr, Mapped);
        ASSERT_NE(Mapped.pData, nullptr);
        EXPECT_FLOAT_EQ(*static_cast<const float*>(Mapped.pData), Expected);
        pContext->UnmapTextureSubresource(pReadback, 0, 0);
    };

    // Scale NDC Z by half to distinguish the two outputs on both [0, 1] and [-1, 1] backends.
    HLSL::CameraAttribs Camera{};
    Camera.mViewProjInv   = float4x4::Identity();
    Camera.f4ViewportSize = {16.f, 16.f, 1.f / 16.f, 1.f / 16.f};
    HLSL::CameraAttribs PrevCamera{};
    PrevCamera.mViewProj     = float4x4::Identity();
    PrevCamera.mViewProj._33 = 0.5f;
    const float Bias         = 0.5f * DeviceInfo.NDC.GetZtoDepthBias();

    PostFXContext::RenderAttributes Frame{pDevice, nullptr, pContext};
    Frame.pCurrCamera         = &Camera;
    Frame.pPrevCamera         = &PrevCamera;
    Frame.pCurrDepthBufferSRV = pDepth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    const PostFXContext::TextureOperationAttribs CopyAttribs{pDevice, nullptr, pContext};
    float                                        OpaqueDepth[4] = {0.25f};
    PostFX.ClearRenderTarget(CopyAttribs, pDepth, OpaqueDepth);
    PostFX.BeginFrame(Frame);
    ASSERT_TRUE(PostFX.IsPSOsReady());
    const DeviceContextCommandCounters Before = pContext->GetStats().CommandCounters;
    PostFX.EnsureResources(Frame, Resources);
    EXPECT_EQ(pContext->GetStats().CommandCounters.Draw, Before.Draw + 1u);
    EXPECT_EQ(pContext->GetStats().CommandCounters.CopyTexture, Before.CopyTexture);
    ASSERT_NE(PostFX.GetReprojectedDepth(), nullptr);
    ExpectDepth(PostFX.GetReprojectedDepth()->GetTexture(), 0.125f + Bias);
    ExpectDepth(pChain->pTexture, 0.25f);

    float TransparentDepth[4] = {0.75f};
    PostFX.ClearRenderTarget(CopyAttribs, pDepth, TransparentDepth);
    PostFX.InvalidateResources(PostFXContext::RESOURCE_REPROJECTED_DEPTH);
    PostFX.EnsureResources(Frame, PostFXContext::RESOURCE_REPROJECTED_DEPTH);
    ExpectDepth(PostFX.GetReprojectedDepth()->GetTexture(), 0.375f + Bias);
    ExpectDepth(pChain->pTexture, 0.25f);

    // A separate pyramid request must refresh mip zero even if reprojection is already valid.
    Frame.pDevice = nullptr; // Staged execution supplies the device at BeginFrame().
    PostFX.EnsureResources(Frame, PostFXContext::RESOURCE_DEPTH_PYRAMID);
    ExpectDepth(pChain->pTexture, 0.75f);

    // A replacement chain needs its own copy even when the source and frame have not changed.
    PostFX.GetMipChainCache().Clear();
    const TextureDesc                     DepthDesc{"Replacement depth", RESOURCE_DIM_TEX_2D, 16, 16, 1, TEX_FORMAT_R32_FLOAT};
    const std::shared_ptr<PostFXMipChain> pReplacement = PostFX.GetMipChainCache().Get(DepthDesc, 1);
    ASSERT_NE(pReplacement, nullptr);
    ASSERT_NE(pReplacement, pChain);
    PostFX.EnsureResources(Frame, Resources);
    ExpectDepth(pReplacement->pTexture, 0.75f);

    // Preparing mip zero first must not suppress a later reprojection draw.
    Frame.pDevice = pDevice;
    PostFX.ClearRenderTarget(CopyAttribs, pDepth, OpaqueDepth);
    PostFX.BeginFrame(Frame);
    PostFX.EnsureResources(Frame, PostFXContext::RESOURCE_DEPTH_PYRAMID);
    ExpectDepth(pReplacement->pTexture, 0.25f);
    const DeviceContextCommandCounters BeforeReprojection = pContext->GetStats().CommandCounters;
    PostFX.EnsureResources(Frame, Resources);
    EXPECT_EQ(pContext->GetStats().CommandCounters.Draw, BeforeReprojection.Draw + 1u);
    EXPECT_EQ(pContext->GetStats().CommandCounters.CopyTexture, BeforeReprojection.CopyTexture);
    ExpectDepth(PostFX.GetReprojectedDepth()->GetTexture(), 0.125f + Bias);

    // Standalone mip-zero initialization must honor the source view's component mapping.
    if (DeviceInfo.Features.TextureComponentSwizzle)
    {
        TextureViewDesc ViewDesc = Frame.pCurrDepthBufferSRV->GetDesc();
        ViewDesc.Swizzle.R       = TEXTURE_COMPONENT_SWIZZLE_ONE;
        RefCntAutoPtr<ITextureView> pSwizzledDepth;
        pDepth->CreateView(ViewDesc, &pSwizzledDepth);
        ASSERT_NE(pSwizzledDepth, nullptr);
        Frame.pCurrDepthBufferSRV = pSwizzledDepth;
        PostFX.EnsureResources(Frame, PostFXContext::RESOURCE_DEPTH_PYRAMID);
        ExpectDepth(pReplacement->pTexture, 1.f);
    }

    // Neither cached reprojection variant may keep the depth input alive between frames.
    const RefCntWeakPtr<ITexture> OldDepth{pDepth};
    Frame.pCurrDepthBufferSRV = nullptr;
    pDepth.Release();
    pContext->InvalidateState();
    EXPECT_FALSE(OldDepth.IsValid());
}

// Reprojection or SSR can supply full-resolution depth to SSAO. Half-resolution SSAO supplies its own.
TEST(PostFXContextTest, ReuseDepthMipZero)
{
    // An odd viewport must retain its full extent after upsampling.
    constexpr Uint32 Size   = 65;
    constexpr float  Extent = static_cast<float>(Size);

    Testing::GPUTestingEnvironment::ScopedReset AutoReset;
    Testing::GPUTestingEnvironment* const       pEnvironment = Testing::GPUTestingEnvironment::GetInstance();
    IRenderDevice* const                        pDevice      = pEnvironment->GetDevice();
    IDeviceContext* const                       pContext     = pEnvironment->GetDeviceContext();
    PostFXContext                               PostFX{pDevice, {}};

    const PostFXContext::TextureOperationAttribs CopyAttribs{pDevice, nullptr, pContext};
    const auto                                   CreateBuffer = [&](TEXTURE_FORMAT Format, float4 Value) {
        TextureDesc Desc{"Surface input", RESOURCE_DIM_TEX_2D, Size, Size, 1, Format};
        Desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        RefCntAutoPtr<ITexture> pTexture;
        pDevice->CreateTexture(Desc, nullptr, &pTexture);
        PostFX.ClearRenderTarget(CopyAttribs, pTexture, Value.Data());
        return pTexture;
    };
    const RefCntAutoPtr<ITexture> pDepth      = CreateBuffer(TEX_FORMAT_R32_FLOAT, float4{0.5f});
    const RefCntAutoPtr<ITexture> pOtherDepth = CreateBuffer(TEX_FORMAT_R32_FLOAT, float4{0.25f});
    const RefCntAutoPtr<ITexture> pMotion     = CreateBuffer(TEX_FORMAT_RG16_FLOAT, float4{0.f});
    const RefCntAutoPtr<ITexture> pSurface    = CreateBuffer(TEX_FORMAT_RGBA16_FLOAT, float4{0.f, 0.f, -1.f, 1.f});

    // Reprojection, SSR and SSAO must all use the same explicit view to share mip zero.
    ITextureView* const         pDefaultDepthSRV = pDepth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    RefCntAutoPtr<ITextureView> pDepthSRV;
    pDepth->CreateView(pDefaultDepthSRV->GetDesc(), &pDepthSRV);
    ASSERT_NE(pDepthSRV, nullptr);
    ASSERT_NE(pDepthSRV->GetUniqueID(), pDefaultDepthSRV->GetUniqueID());

    HLSL::CameraAttribs Camera{};
    Camera.mView = Camera.mProj = Camera.mViewProj = float4x4::Identity();
    Camera.mViewInv = Camera.mProjInv = Camera.mViewProjInv = float4x4::Identity();
    Camera.f4ViewportSize                                   = {Extent, Extent, 1.f / Extent, 1.f / Extent};
    Camera.fFarPlaneZ = Camera.fFarPlaneDepth = 1.f;
    PostFXContext::RenderAttributes Frame{pDevice, nullptr, pContext};
    Frame.pCurrCamera = Frame.pPrevCamera = &Camera;
    Frame.pCurrDepthBufferSRV             = pDepthSRV;
    Frame.pPrevDepthBufferSRV             = pDefaultDepthSRV;
    Frame.pMotionVectorsSRV               = pMotion->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);

    ScreenSpaceReflection                   SSR{pDevice, {}};
    HLSL::ScreenSpaceReflectionAttribs      SSRSettings{};
    ScreenSpaceReflection::RenderAttributes Reflection{pDevice, nullptr, pContext, &PostFX};
    Reflection.pSSRAttribs       = &SSRSettings;
    Reflection.pDepthBufferSRV   = Frame.pCurrDepthBufferSRV;
    Reflection.pMotionVectorsSRV = Frame.pMotionVectorsSRV;
    Reflection.pColorBufferSRV = Reflection.pNormalBufferSRV = Reflection.pMaterialBufferSRV = pSurface->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);

    ScreenSpaceAmbientOcclusion                   SSAO{pDevice, {}};
    HLSL::ScreenSpaceAmbientOcclusionAttribs      SSAOSettings{};
    ScreenSpaceAmbientOcclusion::RenderAttributes Occlusion{pDevice, nullptr, pContext, &PostFX};
    Occlusion.pSSAOAttribs     = &SSAOSettings;
    Occlusion.pNormalBufferSRV = Reflection.pNormalBufferSRV;

    struct PassCounts
    {
        Uint32 Draws  = 0;
        Uint32 Copies = 0;

        bool operator==(const PassCounts& Rhs) const
        {
            return Draws == Rhs.Draws && Copies == Rhs.Copies;
        }
    };
    const auto RunSSAO = [&](ITextureView* pDepthSRV) {
        Occlusion.pDepthBufferSRV                 = pDepthSRV;
        const DeviceContextCommandCounters Before = pContext->GetStats().CommandCounters;
        EXPECT_EQ(SSAO.Execute(Occlusion), POST_FX_EXECUTION_STATUS_READY);
        const DeviceContextCommandCounters& After = pContext->GetStats().CommandCounters;
        return PassCounts{After.Draw - Before.Draw, After.CopyTexture - Before.CopyTexture};
    };

    // Reusing R32_FLOAT depth skips a native copy or a shader draw, plus the
    // sampling copy on devices without per-mip views.
    const PostFXContext::SupportedDeviceFeatures& Features       = PostFX.GetSupportedFeatures();
    const Uint32                                  SavedDraws     = Features.CopyDepthToColor ? 0u : 1u;
    const Uint32                                  SavedCopies    = (Features.CopyDepthToColor ? 1u : 0u) + (Features.TextureSubresourceViews ? 0u : 1u);
    ITextureView* const                           pOtherDepthSRV = pOtherDepth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    for (ScreenSpaceAmbientOcclusion::FEATURE_FLAGS Flags : {ScreenSpaceAmbientOcclusion::FEATURE_FLAG_NONE,
                                                             ScreenSpaceAmbientOcclusion::FEATURE_FLAG_HALF_RESOLUTION,
                                                             ScreenSpaceAmbientOcclusion::FEATURE_FLAG_HALF_RESOLUTION | ScreenSpaceAmbientOcclusion::FEATURE_FLAG_HALF_PRECISION_DEPTH,
                                                             ScreenSpaceAmbientOcclusion::FEATURE_FLAG_HALF_PRECISION_DEPTH})
    {
        const PostFXContext::RESOURCE_FLAGS Resources = ScreenSpaceAmbientOcclusion::GetRequiredResources(Flags);
        PostFX.PrepareResources(pDevice, {0, Size, Size}, PostFXContext::FEATURE_FLAG_NONE, Resources);
        SSAO.PrepareResources(pDevice, pContext, &PostFX, Flags);
        PostFX.Execute(Frame);

        // Zero radius must skip all SSAO draws and copies, leaving the reprojected depth available for reuse.
        SSAOSettings.EffectRadius = 0.f;
        EXPECT_EQ(RunSSAO(pOtherDepthSRV), PassCounts{});
        SSAOSettings.EffectRadius = 1.f;

        const PassCounts AfterReprojection = RunSSAO(Frame.pCurrDepthBufferSRV);
        const PassCounts Standalone        = RunSSAO(pOtherDepthSRV);

        if (Flags & ScreenSpaceAmbientOcclusion::FEATURE_FLAG_HALF_RESOLUTION)
        {
            // Upsampling is the only full-resolution pass. It reads the original depth directly.
            ASSERT_NE(SSAO.GetAmbientOcclusionSRV(), nullptr);
            const TextureDesc& Output = SSAO.GetAmbientOcclusionSRV()->GetTexture()->GetDesc();
            EXPECT_EQ(Output.Width, Size);
            EXPECT_EQ(Output.Height, Size);
            EXPECT_EQ(AfterReprojection, Standalone);
            EXPECT_EQ(RunSSAO(pOtherDepthSRV), Standalone);
            continue;
        }

        // R16_UNORM needs a separate conversion. The R32_FLOAT fallback can reuse mip zero.
        const TextureDesc HalfDepth{"Half-precision depth", RESOURCE_DIM_TEX_2D, Size, Size, 1, TEX_FORMAT_R16_UNORM};
        if (PostFX.GetMipChainCache().Find(HalfDepth))
        {
            EXPECT_EQ(AfterReprojection, Standalone);
            EXPECT_EQ(Standalone.Draws, RunSSAO(pOtherDepthSRV).Draws + 1u);
            continue;
        }

        SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);
        ASSERT_EQ(SSR.Execute(Reflection), POST_FX_EXECUTION_STATUS_READY);
        const PassCounts Shared = RunSSAO(Frame.pCurrDepthBufferSRV);
        EXPECT_EQ(AfterReprojection, Features.TextureSubresourceViews ? Shared : Standalone);
        EXPECT_EQ(Shared.Draws + SavedDraws, Standalone.Draws);
        EXPECT_EQ(Shared.Copies + SavedCopies, Standalone.Copies);

        // Full-resolution SSAO can use both depth and AO history in place with per-mip views.
        if (Features.TextureSubresourceViews && Flags == ScreenSpaceAmbientOcclusion::FEATURE_FLAG_NONE)
        {
            EXPECT_EQ(Shared.Copies, 0u);
        }

        // A different view of the same texture may select a different subresource.
        EXPECT_EQ(RunSSAO(pDefaultDepthSRV), Standalone);
        EXPECT_EQ(RunSSAO(pOtherDepthSRV), Standalone);

        // Rewriting the same depth texture in place invalidates the shared copy.
        float ClearDepth[4] = {0.75f};
        PostFX.ClearRenderTarget(CopyAttribs, pOtherDepth, ClearDepth);
        PostFX.InvalidateResources(PostFXContext::RESOURCE_REPROJECTED_DEPTH | PostFXContext::RESOURCE_CLOSEST_MOTION);
        PostFX.EnsureResources(Frame, Resources);
        EXPECT_EQ(RunSSAO(pOtherDepthSRV), Standalone);

        // Reusing the same views on a new frame must still refresh mip zero.
        PostFX.Execute(Frame);
        EXPECT_EQ(RunSSAO(pOtherDepthSRV), Standalone);
        EXPECT_EQ(RunSSAO(pOtherDepthSRV), Shared);

        // Replacing the cached pyramid changes the destination even if the source is unchanged.
        PostFX.GetMipChainCache().Clear();
        SSAO.PrepareResources(pDevice, pContext, &PostFX, Flags);
        EXPECT_EQ(RunSSAO(pOtherDepthSRV), Standalone);
        SSR.ReleaseBindings();
    }
}

// SSR must refresh only the resource whose cache was cleared at the same resolution.
TEST(PostFXContextTest, SSRIndependentCacheReset)
{
    Testing::GPUTestingEnvironment::ScopedReset AutoReset;
    Testing::GPUTestingEnvironment* const       pEnvironment = Testing::GPUTestingEnvironment::GetInstance();
    IRenderDevice* const                        pDevice      = pEnvironment->GetDevice();
    IDeviceContext* const                       pContext     = pEnvironment->GetDeviceContext();
    PostFXContext                               PostFX{pDevice, {}};
    PostFX.PrepareResources(pDevice, {0, 32, 32}, PostFXContext::FEATURE_FLAG_NONE, ScreenSpaceReflection::GetRequiredResources());
    ScreenSpaceReflection SSR{pDevice, {}};
    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);

    PostFXTextureCache&  TextureCache  = PostFX.GetTextureCache();
    PostFXMipChainCache& MipChainCache = PostFX.GetMipChainCache();
    TextureDesc          RayDesc{"Ray direction", RESOURCE_DIM_TEX_2D, 32, 32, 1, TEX_FORMAT_RGBA16_FLOAT};
    RayDesc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    const TextureDesc                   DepthDesc{"Depth", RESOURCE_DIM_TEX_2D, 32, 32, 1, TEX_FORMAT_R32_FLOAT};
    const RefCntWeakPtr<ITexture>       Ray{TextureCache.Get(RayDesc)};
    const std::weak_ptr<PostFXMipChain> Depth = MipChainCache.Get(DepthDesc, 1);
    ASSERT_TRUE(Ray.IsValid());
    ASSERT_FALSE(Depth.expired());

    TextureCache.Clear();
    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);
    EXPECT_FALSE(Ray.IsValid());
    EXPECT_FALSE(Depth.expired());
    const RefCntWeakPtr<ITexture> NewRay{TextureCache.Get(RayDesc)};
    ASSERT_TRUE(NewRay.IsValid());

    MipChainCache.Clear();
    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);
    EXPECT_TRUE(NewRay.IsValid());
    EXPECT_TRUE(Depth.expired());
    const std::weak_ptr<PostFXMipChain> NewDepth = MipChainCache.Get(DepthDesc, 1);
    EXPECT_FALSE(NewDepth.expired());
}

// Changing ray-tracing resolution frees unused textures but preserves storage held by another pass.
TEST(PostFXContextTest, SSRResolutionChange)
{
    Testing::GPUTestingEnvironment::ScopedReset AutoReset;
    Testing::GPUTestingEnvironment* const       pEnvironment = Testing::GPUTestingEnvironment::GetInstance();
    IRenderDevice* const                        pDevice      = pEnvironment->GetDevice();
    IDeviceContext* const                       pContext     = pEnvironment->GetDeviceContext();
    PostFXContext                               PostFX{pDevice, {}};
    PostFX.PrepareResources(pDevice, {0, 32, 32}, PostFXContext::FEATURE_FLAG_NONE, ScreenSpaceReflection::GetRequiredResources());
    ScreenSpaceReflection SSR{pDevice, {}};
    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);

    TextureDesc Desc{"Shared HDR", RESOURCE_DIM_TEX_2D, 32, 32, 1, TEX_FORMAT_RGBA16_FLOAT};
    Desc.BindFlags                = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    PostFXTextureCache&     Cache = PostFX.GetTextureCache();
    RefCntAutoPtr<ITexture> pFull{Cache.Get(Desc)};
    ASSERT_NE(pFull, nullptr);
    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_HALF_RESOLUTION);
    EXPECT_EQ(Cache.Get(Desc), pFull);

    Desc.Width = Desc.Height = 16;
    const RefCntWeakPtr<ITexture> Half{Cache.Get(Desc)};
    ASSERT_TRUE(Half.IsValid());
    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);
    EXPECT_FALSE(Half.IsValid());

    const RefCntWeakPtr<ITexture> Full{pFull};
    pFull.Release();
    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_HALF_RESOLUTION);
    EXPECT_FALSE(Full.IsValid());
}

// Switch from bloom to SSR and then add TAA at the same resolution.
// Shared inputs should be computed once until the underlying geometry changes.
TEST(PostFXContextTest, DemandDrivenResources)
{
    Testing::GPUTestingEnvironment::ScopedReset AutoReset;
    IRenderDevice* const                        pDevice  = Testing::GPUTestingEnvironment::GetInstance()->GetDevice();
    IDeviceContext* const                       pContext = Testing::GPUTestingEnvironment::GetInstance()->GetDeviceContext();
    PostFXContext                               PostFX{pDevice, {}};

    HLSL::CameraAttribs Camera{};
    Camera.mViewProj = Camera.mViewProjInv = float4x4::Identity();
    Camera.f4ViewportSize                  = {16.f, 16.f, 1.f / 16.f, 1.f / 16.f};
    PostFXContext::RenderAttributes Attribs;
    Attribs.pDevice        = pDevice;
    Attribs.pDeviceContext = pContext;
    Attribs.pCurrCamera = Attribs.pPrevCamera = &Camera;

    // Blue noise uses DrawIndexed on D3D and Draw on other backends.
    const auto DrawCount = [pContext]() {
        const DeviceContextCommandCounters& Counters = pContext->GetStats().CommandCounters;
        return Counters.Draw + Counters.DrawIndexed;
    };

    const Uint32 Before = DrawCount();
    PostFX.PrepareResources(pDevice, {0, 16, 16}, PostFXContext::FEATURE_FLAG_NONE, Bloom::GetRequiredResources());
    PostFX.Execute(Attribs);
    EXPECT_TRUE(PostFX.IsPSOsReady());
    EXPECT_EQ(DrawCount(), Before);
    EXPECT_EQ(PostFX.Get2DBlueNoiseSRV(PostFXContext::BLUE_NOISE_DIMENSION_XY), nullptr);
    EXPECT_EQ(PostFX.GetReprojectedDepth(), nullptr);
    EXPECT_EQ(PostFX.GetPreviousDepth(), nullptr);
    EXPECT_EQ(PostFX.GetClosestMotionVectors(), nullptr);

    constexpr PostFXContext::RESOURCE_FLAGS SSR  = ScreenSpaceReflection::GetRequiredResources();
    constexpr PostFXContext::RESOURCE_FLAGS SSAO = ScreenSpaceAmbientOcclusion::GetRequiredResources();
    constexpr PostFXContext::RESOURCE_FLAGS TAA  = TemporalAntiAliasing::GetRequiredResources(/*UseExternalPreviousDepth=*/true);
    EXPECT_TRUE(SSR & PostFXContext::RESOURCE_DEPTH_PYRAMID);
    EXPECT_FALSE(TAA & PostFXContext::RESOURCE_DEPTH_PYRAMID);
    EXPECT_EQ(SSAO, SSR | PostFXContext::RESOURCE_CLOSEST_MOTION);
    EXPECT_EQ(ScreenSpaceAmbientOcclusion::GetRequiredResources(ScreenSpaceAmbientOcclusion::FEATURE_FLAG_HALF_RESOLUTION),
              SSAO & ~PostFXContext::RESOURCE_DEPTH_PYRAMID);
    EXPECT_EQ(TemporalAntiAliasing::GetRequiredResources(), TAA | PostFXContext::RESOURCE_PREVIOUS_DEPTH);

    RefCntAutoPtr<ITexture> pDepth  = CreateInput(pDevice, TEX_FORMAT_R32_FLOAT, 16);
    RefCntAutoPtr<ITexture> pMotion = CreateInput(pDevice, TEX_FORMAT_RG16_FLOAT, 16);
    ASSERT_NE(pDepth, nullptr);
    ASSERT_NE(pMotion, nullptr);
    Attribs.pCurrDepthBufferSRV = pDepth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    Attribs.pPrevDepthBufferSRV = Attribs.pCurrDepthBufferSRV;
    Attribs.pMotionVectorsSRV   = pMotion->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    PostFX.PrepareResources(pDevice, {1, 16, 16}, PostFXContext::FEATURE_FLAG_NONE, SSR);
    // The bloom-only frame did not prepare a depth history pipeline.
    ASSERT_FALSE(PostFX.IsPSOsReady());
    PostFX.StoreDepthHistory(pContext, Attribs.pPrevDepthBufferSRV);
    EXPECT_EQ(DrawCount(), Before);
    PostFX.Execute(Attribs);
    EXPECT_EQ(DrawCount(), Before + 3u);
    EXPECT_EQ(PostFX.GetClosestMotionVectors(), nullptr);
    RefCntAutoPtr<ITextureView> pHistory{PostFX.GetPreviousDepth()};
    ASSERT_NE(pHistory, nullptr);

    Attribs.pPrevDepthBufferSRV = nullptr;
    PostFX.PrepareResources(pDevice, {2, 16, 16}, PostFXContext::FEATURE_FLAG_NONE, SSR | TAA);
    EXPECT_EQ(PostFX.GetPreviousDepth(), pHistory.RawPtr());
    ASSERT_NE(PostFX.GetClosestMotionVectors(), nullptr);
    const Uint32 FrameStart = DrawCount();
    PostFX.BeginFrame(Attribs);
    EXPECT_EQ(DrawCount(), FrameStart);
    PostFX.EnsureResources(Attribs, SSR);
    EXPECT_EQ(DrawCount(), FrameStart + 2u);
    PostFX.EnsureResources(Attribs, TAA);
    EXPECT_EQ(DrawCount(), FrameStart + 3u);
    PostFX.EnsureResources(Attribs, SSR | TAA);
    EXPECT_EQ(DrawCount(), FrameStart + 3u);

    // Transparency changes depth and motion, while noise and opaque history stay valid.
    PostFX.InvalidateResources(PostFXContext::RESOURCE_REPROJECTED_DEPTH | PostFXContext::RESOURCE_CLOSEST_MOTION);
    PostFX.EnsureResources(Attribs, TAA);
    EXPECT_EQ(DrawCount(), FrameStart + 5u);

    // TAA supplies its own previous depth and does not need blue noise.
    PostFX.PrepareResources(pDevice, {3, 16, 16}, PostFXContext::FEATURE_FLAG_NONE, TAA);
    EXPECT_EQ(PostFX.GetPreviousDepth(), nullptr);
    EXPECT_EQ(PostFX.Get2DBlueNoiseSRV(PostFXContext::BLUE_NOISE_DIMENSION_XY), nullptr);
    PostFX.Execute(Attribs);
    EXPECT_EQ(DrawCount(), FrameStart + 7u);

    // The closest-motion shader also depends on the depth convention.
    PostFX.PrepareResources(pDevice, {3, 16, 16}, PostFXContext::FEATURE_FLAG_REVERSED_DEPTH, TAA);
    EXPECT_FALSE(PostFX.IsPSOsReady());

    // Only temporal DoF needs motion. Neither variant needs reprojection.
    PostFX.PrepareResources(pDevice, {4, 16, 16}, PostFXContext::FEATURE_FLAG_NONE, DepthOfField::GetRequiredResources(DepthOfField::FEATURE_FLAG_ENABLE_TEMPORAL_SMOOTHING));
    PostFX.Execute(Attribs);
    EXPECT_EQ(PostFX.GetReprojectedDepth(), nullptr);
    EXPECT_NE(PostFX.GetClosestMotionVectors(), nullptr);
    EXPECT_EQ(DrawCount(), FrameStart + 8u);
    PostFX.PrepareResources(pDevice, {5, 16, 16}, PostFXContext::FEATURE_FLAG_NONE, DepthOfField::GetRequiredResources(DepthOfField::FEATURE_FLAG_NONE));
    PostFX.Execute(Attribs);
    EXPECT_EQ(PostFX.GetClosestMotionVectors(), nullptr);
    EXPECT_EQ(DrawCount(), FrameStart + 8u);
}

// Skip closest motion and depth history after a resize. Their cached bindings
// must release the old inputs even if the passes do not run again.
TEST(PostFXContextTest, ReleasesSkippedPassInputsOnResize)
{
    Testing::GPUTestingEnvironment::ScopedReset AutoReset;
    IRenderDevice* const                        pDevice  = Testing::GPUTestingEnvironment::GetInstance()->GetDevice();
    IDeviceContext* const                       pContext = Testing::GPUTestingEnvironment::GetInstance()->GetDeviceContext();
    PostFXContext                               PostFX{pDevice, {}};

    HLSL::CameraAttribs Camera{};
    Camera.mViewProj = Camera.mViewProjInv = float4x4::Identity();
    PostFXContext::RenderAttributes Attribs;
    Attribs.pDevice        = pDevice;
    Attribs.pDeviceContext = pContext;
    Attribs.pCurrCamera = Attribs.pPrevCamera = &Camera;

    Uint32     FrameIndex  = 0;
    const auto RenderFrame = [&](Uint32 Size, PostFXContext::FEATURE_FLAGS Flags = PostFXContext::FEATURE_FLAG_NONE) {
        const float Extent    = static_cast<float>(Size);
        Camera.f4ViewportSize = {Extent, Extent, 1.f / Extent, 1.f / Extent};
        PostFX.PrepareResources(pDevice, {FrameIndex++, Size, Size}, Flags);
        const Uint32 Before = pContext->GetStats().CommandCounters.Draw;
        PostFX.Execute(Attribs);
        EXPECT_TRUE(PostFX.IsPSOsReady());
        return pContext->GetStats().CommandCounters.Draw - Before;
    };

    RefCntAutoPtr<ITexture> pDepth   = CreateInput(pDevice, TEX_FORMAT_R32_FLOAT, 16);
    RefCntAutoPtr<ITexture> pHistory = CreateInput(pDevice, TEX_FORMAT_R32_FLOAT, 16);
    RefCntAutoPtr<ITexture> pMotion  = CreateInput(pDevice, TEX_FORMAT_RG16_FLOAT, 16);
    ASSERT_NE(pDepth, nullptr);
    ASSERT_NE(pHistory, nullptr);
    ASSERT_NE(pMotion, nullptr);
    Attribs.pCurrDepthBufferSRV = pDepth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    Attribs.pPrevDepthBufferSRV = pHistory->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    Attribs.pMotionVectorsSRV   = pMotion->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    // Both the inactive reversed-depth variant and the active variant must release their bindings.
    RenderFrame(16, PostFXContext::FEATURE_FLAG_REVERSED_DEPTH);
    const Uint32 AllPasses = RenderFrame(16);

    const RefCntWeakPtr<ITexture> OldDepth{pDepth};
    const RefCntWeakPtr<ITexture> OldHistory{pHistory};
    const RefCntWeakPtr<ITexture> OldMotion{pMotion};
    pDepth = CreateInput(pDevice, TEX_FORMAT_R32_FLOAT, 8);
    ASSERT_NE(pDepth, nullptr);
    pHistory.Release();
    pMotion.Release();
    Attribs.pCurrDepthBufferSRV = pDepth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    Attribs.pPrevDepthBufferSRV = nullptr;
    Attribs.pMotionVectorsSRV   = nullptr;
    EXPECT_EQ(RenderFrame(8) + 2u, AllPasses);
    pContext->Flush();
    pContext->WaitForIdle();
    pContext->InvalidateState();
    EXPECT_FALSE(OldDepth.IsValid());
    EXPECT_FALSE(OldHistory.IsValid());
    EXPECT_FALSE(OldMotion.IsValid());

    // Resume both passes with the resized inputs.
    pMotion = CreateInput(pDevice, TEX_FORMAT_RG16_FLOAT, 8);
    ASSERT_NE(pMotion, nullptr);
    Attribs.pPrevDepthBufferSRV = Attribs.pCurrDepthBufferSRV;
    Attribs.pMotionVectorsSRV   = pMotion->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    EXPECT_EQ(RenderFrame(8), AllPasses);
}

} // namespace
} // namespace Diligent
