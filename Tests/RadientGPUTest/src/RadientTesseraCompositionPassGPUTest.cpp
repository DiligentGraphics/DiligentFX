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

#include "Render/Tessera/Passes/RadientTesseraCompositionPass.hpp"
#include "Render/RadientRenderTargetImpl.hpp"
#include "PostProcess/ScreenSpaceReflection/interface/ScreenSpaceReflection.hpp"

#include "GPUTestingEnvironment.hpp"
#include "GraphicsUtilities.h"

#include "gtest/gtest.h"

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

class RadientTesseraCompositionPassGPUTest : public ::testing::Test
{
protected:
    using CompositionPass = RadientTesseraCompositionPass;

    void SetUp() override
    {
        RadientRenderTargetDesc TargetDesc;
        TargetDesc.pSwapChain = pEnvironment->GetSwapChain();
        pTarget               = RadientRenderTargetImpl::Create(TargetDesc);
        ASSERT_NE(pTarget, nullptr);
        ASSERT_EQ(Targets.Prepare(pDevice, *pTarget), RADIENT_STATUS_OK);

        CreateUniformBuffer(pDevice, PBR_Renderer::GetPRBFrameAttribsSize(0, 0), "Composition test frame attributes", &pFrameAttribsCB);
        ASSERT_NE(pFrameAttribsCB, nullptr);
        Info.pFrameAttribsCB = pFrameAttribsCB;
        Info.pColorSRV       = Targets.GetSceneColorSRV();
    }

    GPUTestingEnvironment::ScopedReset  AutoReset;
    GPUTestingEnvironment* const        pEnvironment = GPUTestingEnvironment::GetInstance();
    IRenderDevice* const                pDevice      = pEnvironment->GetDevice();
    IDeviceContext* const               pContext     = pEnvironment->GetDeviceContext();
    RefCntAutoPtr<IRadientRenderTarget> pTarget;
    RefCntAutoPtr<IBuffer>              pFrameAttribsCB;
    RadientFrameRenderTargets           Targets;
    RadientViewDesc                     View;
    CompositionPass::PrepareInfo        Info{Targets, View};
    CompositionPass::PSOCache           Cache;
};

// The intermediate HDR target reuses SSR storage, even after a resize between uses.
TEST_F(RadientTesseraCompositionPassGPUTest, SharesSSRIntermediate)
{
    const RadientExtent2D& Size = Targets.GetSize();
    PostFXContext          PostFX{{pDevice}};
    PostFX.PrepareResources({0, Size.Width, Size.Height}, PostFXContext::FEATURE_FLAG_NONE, ScreenSpaceReflection::GetRequiredResources());
    ScreenSpaceReflection SSR{pDevice, {}};
    SSR.PrepareResources(pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);

    ASSERT_NE(SSR.GetSSRRadianceSRV(), nullptr);
    Info.pTextureCache = &PostFX.GetTextureCache();
    CompositionPass Pass{CompositionPass::Output::IntermediateHDR, Cache};
    ASSERT_EQ(Pass.Prepare(pDevice, pContext, Info), RADIENT_STATUS_OK);
    ASSERT_NE(Pass.GetComposedColorSRV(), nullptr);
    ITexture* const pFirst = Pass.GetComposedColorSRV()->GetTexture();
    EXPECT_NE(pFirst, SSR.GetSSRRadianceSRV()->GetTexture());
    EXPECT_NE(pFirst, Info.pColorSRV->GetTexture());
    const RefCntWeakPtr<ITexture> First{pFirst};

    // Only SSR retains the original texture once the cache and composition pass have moved on.
    PostFX.PrepareResources({1, Size.Width + 1, Size.Height}, PostFXContext::FEATURE_FLAG_NONE, ScreenSpaceReflection::GetRequiredResources());
    PostFX.PrepareResources({2, Size.Width, Size.Height}, PostFXContext::FEATURE_FLAG_NONE, ScreenSpaceReflection::GetRequiredResources());
    ASSERT_EQ(Pass.Prepare(pDevice, pContext, Info), RADIENT_STATUS_OK);
    ASSERT_TRUE(First.IsValid());
    ASSERT_NE(Pass.GetComposedColorSRV(), nullptr);
    EXPECT_NE(Pass.GetComposedColorSRV()->GetTexture(), pFirst);

    // Only the pass owns the replacement until SSR refreshes its resources.
    // Switching shader variants and releasing bindings must preserve that texture.
    const RefCntWeakPtr<ITexture> Second{Pass.GetComposedColorSRV()->GetTexture()};
    Info.Surface.pSSRSRV = SSR.GetSSRRadianceSRV();
    ASSERT_EQ(Pass.Prepare(pDevice, pContext, Info), RADIENT_STATUS_OK);
    Pass.ReleaseBindings();
    ASSERT_NE(Pass.GetComposedColorSRV(), nullptr);
    EXPECT_EQ(Pass.GetComposedColorSRV()->GetTexture(), Second.Lock());

    SSR.PrepareResources(pContext, &PostFX, ScreenSpaceReflection::FEATURE_FLAG_NONE);
    EXPECT_FALSE(First.IsValid());
    Pass.ReleaseHDRTarget();
    EXPECT_EQ(Pass.GetComposedColorSRV(), nullptr);
    EXPECT_TRUE(Second.IsValid());
    SSR.ReleaseBindings();
    EXPECT_FALSE(Second.IsValid());
}

// Grid variants survive binding release and are shared by passes with separate view resources.
TEST_F(RadientTesseraCompositionPassGPUTest, ReusesGridVariants)
{
    View.Grid.Enabled = True;
    CompositionPass First{CompositionPass::Output::Final, Cache};
    View.Grid.Flags = RADIENT_GRID_FLAG_PLANE_XY;
    ASSERT_EQ(First.Prepare(pDevice, pContext, Info), RADIENT_STATUS_OK);
    EXPECT_EQ(Cache.GetSize(), 1u);

    View.Grid.Flags = RADIENT_GRID_FLAG_PLANE_XZ;
    ASSERT_EQ(First.Prepare(pDevice, pContext, Info), RADIENT_STATUS_OK);
    EXPECT_EQ(Cache.GetSize(), 2u);

    View.Grid.Flags = RADIENT_GRID_FLAG_PLANE_XY;
    ASSERT_EQ(First.Prepare(pDevice, pContext, Info), RADIENT_STATUS_OK);
    First.ReleaseBindings();

    CompositionPass Second{CompositionPass::Output::Final, Cache};
    View.Grid.LineWidth *= 2.f;
    ASSERT_EQ(Second.Prepare(pDevice, pContext, Info), RADIENT_STATUS_OK);
    EXPECT_EQ(Cache.GetSize(), 2u);
}

} // namespace
