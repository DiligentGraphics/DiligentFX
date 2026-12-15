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

#pragma once

#include "RadientRenderer.h"
#include "RefCntAutoPtr.hpp"
#include "PipelineState.h"

#include <memory>
#include <vector>

namespace Diligent
{

class RadientAssetManagerImpl;
class RadientPixelReadbackImpl;

/// Builds read-only material previews by folding texture averages into the
/// source material's constant parameters. Render-thread use only.
///
/// Each request uses the same UV and reduction targets. Once the copy to
/// staging is recorded, the next request can reuse these targets. Each job
/// holds its own readback until Poll() returns it to the renderer's pool.
class RadientPreviewMaterialGenerator
{
public:
    RadientPreviewMaterialGenerator();
    ~RadientPreviewMaterialGenerator();

    /// PENDING leaves the output empty. Retry once inputs, pipelines or a
    /// readback slot are available. OK transfers a material to the caller.
    /// Constant-only previews are ready immediately. Textured previews have
    /// a pending load dependency until Poll() commits their averaged factors.
    RADIENT_STATUS Create(RadientAssetManagerImpl&                Manager,
                          IRenderDevice*                          pDevice,
                          IDeviceContext*                         pContext,
                          const RadientPreviewMaterialCreateInfo& CI,
                          bool                                    AsyncCompile,
                          IRadientMaterialAsset**                 ppMaterial);

    /// Called by BeginFrame(). Checks completed readbacks without submitting
    /// commands or waiting for the GPU. Destruction cancels unfinished jobs.
    void Poll();

private:
    struct Request;
    struct Job;

    void           CreatePipelines(IRenderDevice* pDevice, bool AsyncCompile);
    RADIENT_STATUS Prepare(IRenderDevice* pDevice, bool AsyncCompile);
    RADIENT_STATUS RenderTiles(IDeviceContext* pContext, const Request& Input);
    void           ReduceTiles(IDeviceContext* pContext, const RadientRect& Rect);

    RefCntAutoPtr<RadientPixelReadbackImpl> AcquireReadback(IRenderDevice* pDevice, Uint32 Width);

    RefCntAutoPtr<IPipelineState>         m_pUVPass;
    RefCntAutoPtr<IPipelineState>         m_pAveragePass;
    RefCntAutoPtr<IPipelineState>         m_pReducePass;
    RefCntAutoPtr<IShaderResourceBinding> m_pAverageSRB;
    RefCntAutoPtr<IShaderResourceBinding> m_pReduceSRB;
    RefCntAutoPtr<IBuffer>                m_pParams;
    RefCntAutoPtr<ITexture>               m_pUVs;
    RefCntAutoPtr<ITexture>               m_pPartialSums;
    RefCntAutoPtr<IRadientRenderTarget>   m_pSums;
    std::vector<std::unique_ptr<Job>>     m_Jobs;

    std::vector<RefCntAutoPtr<RadientPixelReadbackImpl>> m_IdleReadbacks;
};

} // namespace Diligent
