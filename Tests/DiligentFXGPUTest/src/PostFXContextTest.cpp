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
}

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
    RefCntAutoPtr<ITexture> pTexture = Cache.GetTexture(Desc);
    ASSERT_NE(pTexture, nullptr);

    Desc.Name                       = "Second use";
    RefCntAutoPtr<ITexture> pShared = Cache.GetTexture(Desc);
    EXPECT_EQ(pShared, pTexture);
    const RefCntAutoPtr<ITexture> pOther = Cache.GetTexture(Desc, 1);
    ASSERT_NE(pOther, nullptr);
    EXPECT_NE(pOther, pTexture);
    EXPECT_EQ(Cache.GetTexture(Desc, 1), pOther);
    EXPECT_NE(Second.GetTextureCache().GetTexture(Desc), pTexture);
    EXPECT_NE(Second.GetTextureCache().GetVersion(), Version);

    First.PrepareResources(pDevice, {1, 16, 16}, PostFXContext::FEATURE_FLAG_REVERSED_DEPTH, PostFXContext::RESOURCE_CLOSEST_MOTION);
    EXPECT_EQ(Cache.GetVersion(), Version);
    EXPECT_EQ(Cache.GetTexture(Desc), pTexture);

    Desc.MipLevels                          = 0;
    const RefCntAutoPtr<ITexture> pMipChain = Cache.GetTexture(Desc);
    ASSERT_NE(pMipChain, nullptr);
    EXPECT_NE(pMipChain, pTexture);
    EXPECT_EQ(Cache.GetTexture(Desc), pMipChain);

    // Dropping the last owner's reference releases the texture without clearing the cache.
    const RefCntWeakPtr<ITexture> Original{pTexture};
    pTexture.Release();
    EXPECT_TRUE(Original.IsValid());
    pShared.Release();
    EXPECT_FALSE(Original.IsValid());

    Desc.MipLevels = 1;
    pTexture       = Cache.GetTexture(Desc);
    ASSERT_NE(pTexture, nullptr);
    EXPECT_EQ(Cache.GetTexture(Desc), pTexture);
    EXPECT_EQ(Cache.GetTexture(Desc, 1), pOther);
    EXPECT_EQ(Cache.GetVersion(), Version);

    // A resize invalidates the lookup even if a caller still owns the old texture.
    First.PrepareResources(pDevice, {2, 8, 8}, PostFXContext::FEATURE_FLAG_NONE, PostFXContext::RESOURCE_NONE);
    EXPECT_NE(Cache.GetVersion(), Version);
    EXPECT_NE(Cache.GetTexture(Desc), pTexture);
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
    RefCntAutoPtr<ITexture>       pSource = PostFX.GetTextureCache().GetTexture(Desc);
    const RefCntAutoPtr<ITexture> pDest   = PostFX.GetTextureCache().GetTexture(Desc, 1);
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

// SSAO prepares first in Radient. Its full-resolution depth pyramid must also fit SSR's longer mip chain.
TEST(PostFXContextTest, SharedDepthPyramid)
{
    Testing::GPUTestingEnvironment::ScopedReset AutoReset;
    IRenderDevice* const                        pDevice  = Testing::GPUTestingEnvironment::GetInstance()->GetDevice();
    IDeviceContext* const                       pContext = Testing::GPUTestingEnvironment::GetInstance()->GetDeviceContext();
    PostFXContext                               PostFX{pDevice, {}};
    PostFX.PrepareResources(pDevice, {0, 64, 64}, PostFXContext::FEATURE_FLAG_NONE);
    ScreenSpaceAmbientOcclusion SSAO{pDevice, {}};
    ScreenSpaceReflection       SSR{pDevice, {}};
    SSAO.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceAmbientOcclusion::FEATURE_FLAG_NONE);

    TextureDesc Desc{"Shared depth", RESOURCE_DIM_TEX_2D, 64, 64, 1, TEX_FORMAT_R32_FLOAT, 7};
    Desc.BindFlags                      = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    PostFXTextureCache&           Cache = PostFX.GetTextureCache();
    const RefCntWeakPtr<ITexture> Depth{Cache.GetTexture(Desc)};
    ASSERT_TRUE(Depth.IsValid());
    const RefCntWeakPtr<ITexture> Copy{Cache.GetTexture(Desc, 1)};
    EXPECT_EQ(Copy.IsValid(), !PostFX.GetSupportedFeatures().TextureSubresourceViews);

    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);
    SSAO.ReleaseBindings();
    EXPECT_TRUE(Depth.IsValid());
    EXPECT_EQ(Copy.IsValid(), !PostFX.GetSupportedFeatures().TextureSubresourceViews);

    // Half-resolution SSAO still uses full-resolution depth for history convolution.
    SSAO.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceAmbientOcclusion::FEATURE_FLAG_HALF_RESOLUTION);
    SSR.ReleaseBindings();
    EXPECT_TRUE(Depth.IsValid());
    EXPECT_EQ(Copy.IsValid(), !PostFX.GetSupportedFeatures().TextureSubresourceViews);

    // After a same-size cache reset, SSAO must acquire new views even while SSR owns the old pyramid.
    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);
    Cache.Clear();
    SSAO.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceAmbientOcclusion::FEATURE_FLAG_HALF_RESOLUTION);
    const RefCntWeakPtr<ITexture> Replacement{Cache.GetTexture(Desc)};
    EXPECT_TRUE(Replacement.IsValid());
    EXPECT_TRUE(Depth.IsValid());

    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);
    EXPECT_FALSE(Depth.IsValid());
    EXPECT_FALSE(Copy.IsValid());
    SSAO.ReleaseBindings();
    EXPECT_TRUE(Replacement.IsValid());
    SSR.ReleaseBindings();
    EXPECT_FALSE(Replacement.IsValid());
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
    RefCntAutoPtr<ITexture> pFull{Cache.GetTexture(Desc)};
    ASSERT_NE(pFull, nullptr);
    SSR.PrepareResources(pDevice, pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_HALF_RESOLUTION);
    EXPECT_EQ(Cache.GetTexture(Desc), pFull);

    Desc.Width = Desc.Height = 16;
    const RefCntWeakPtr<ITexture> Half{Cache.GetTexture(Desc)};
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

    constexpr PostFXContext::RESOURCE_FLAGS SSR = ScreenSpaceReflection::GetRequiredResources();
    constexpr PostFXContext::RESOURCE_FLAGS TAA = TemporalAntiAliasing::GetRequiredResources(/*UseExternalPreviousDepth=*/true);
    EXPECT_EQ(ScreenSpaceAmbientOcclusion::GetRequiredResources(), SSR | PostFXContext::RESOURCE_CLOSEST_MOTION);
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
    PostFX.EnsureResources(Attribs, SSR | TAA);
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
