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

#include "Render/Tessera/Passes/RadientTesseraCompositionPass.hpp"
#include "Render/RadientRenderTargetImpl.hpp"

#include "GPUTestingEnvironment.hpp"
#include "GraphicsUtilities.h"

#include "gtest/gtest.h"

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

// Grid variants survive binding release and are shared by passes with separate view resources.
TEST(RadientTesseraCompositionPassGPUTest, ReusesGridVariants)
{
    GPUTestingEnvironment::ScopedReset AutoReset;
    GPUTestingEnvironment* const       pEnvironment = GPUTestingEnvironment::GetInstance();
    IRenderDevice* const               pDevice      = pEnvironment->GetDevice();
    IDeviceContext* const              pContext     = pEnvironment->GetDeviceContext();

    RadientRenderTargetDesc TargetDesc;
    TargetDesc.pSwapChain                       = pEnvironment->GetSwapChain();
    RefCntAutoPtr<IRadientRenderTarget> pTarget = RadientRenderTargetImpl::Create(TargetDesc);
    ASSERT_NE(pTarget, nullptr);
    RadientFrameRenderTargets Targets;
    ASSERT_EQ(Targets.Prepare(pDevice, *pTarget), RADIENT_STATUS_OK);

    RefCntAutoPtr<IBuffer> pFrameAttribsCB;
    CreateUniformBuffer(pDevice, PBR_Renderer::GetPRBFrameAttribsSize(0, 0), "Composition test frame attributes", &pFrameAttribsCB);
    ASSERT_NE(pFrameAttribsCB, nullptr);

    using CompositionPass = RadientTesseraCompositionPass;
    RadientViewDesc View;
    View.Grid.Enabled = True;
    CompositionPass::PrepareInfo Info{Targets, View};
    Info.pFrameAttribsCB = pFrameAttribsCB;
    Info.pColorSRV       = Targets.GetSceneColorSRV();

    CompositionPass::PSOCache Cache;
    CompositionPass           First{CompositionPass::Output::Final, Cache};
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
