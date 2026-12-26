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

// Skip closest motion and depth history after a resize. Their cached bindings
// must release the old inputs even if the passes do not run again.
TEST(PostFXContextTest, ReleasesSkippedPassInputsOnResize)
{
    Testing::GPUTestingEnvironment::ScopedReset AutoReset;
    IRenderDevice* const                        pDevice  = Testing::GPUTestingEnvironment::GetInstance()->GetDevice();
    IDeviceContext* const                       pContext = Testing::GPUTestingEnvironment::GetInstance()->GetDeviceContext();
    PostFXContext                               PostFX{pDevice, {}};

    const auto CreateInput = [pDevice](TEXTURE_FORMAT Format, Uint32 Size) {
        TextureDesc Desc{"PostFX test input", RESOURCE_DIM_TEX_2D, Size, Size, 1, Format};
        Desc.BindFlags = BIND_SHADER_RESOURCE;
        RefCntAutoPtr<ITexture> pTexture;
        pDevice->CreateTexture(Desc, nullptr, &pTexture);
        return pTexture;
    };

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

    RefCntAutoPtr<ITexture> pDepth   = CreateInput(TEX_FORMAT_R32_FLOAT, 16);
    RefCntAutoPtr<ITexture> pHistory = CreateInput(TEX_FORMAT_R32_FLOAT, 16);
    RefCntAutoPtr<ITexture> pMotion  = CreateInput(TEX_FORMAT_RG16_FLOAT, 16);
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
    pDepth = CreateInput(TEX_FORMAT_R32_FLOAT, 8);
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
    pMotion = CreateInput(TEX_FORMAT_RG16_FLOAT, 8);
    ASSERT_NE(pMotion, nullptr);
    Attribs.pPrevDepthBufferSRV = Attribs.pCurrDepthBufferSRV;
    Attribs.pMotionVectorsSRV   = pMotion->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    EXPECT_EQ(RenderFrame(8), AllPasses);
}

} // namespace
} // namespace Diligent
