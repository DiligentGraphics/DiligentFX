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
#include "PipelineState.h"
#include "RefCntAutoPtr.hpp"
#include "RenderStateCache.hpp"

#include <vector>

namespace Diligent
{

/// Standalone texture draws share no scene or temporal state with the render pipeline.
class RadientTextureRenderer
{
public:
    RadientTextureRenderer(IRenderDevice* pDevice, IRenderStateCache* pStateCache);

    RADIENT_STATUS Render(IDeviceContext*                    pContext,
                          const RadientRenderTextureAttribs& Attribs,
                          bool                               AsyncCompile);

private:
    struct Pipeline
    {
        TEXTURE_FORMAT                Format      = TEX_FORMAT_UNKNOWN;
        Uint8                         SampleCount = 1;
        bool                          Ready       = false;
        RefCntAutoPtr<IPipelineState> pPSO;
    };

    RADIENT_STATUS PreparePipeline(Pipeline& Pass, bool AsyncCompile);

    const RenderDeviceWithCache_N m_Device;

    std::vector<Pipeline>                 m_Pipelines;
    RefCntAutoPtr<IBuffer>                m_pAttribsCB;
    RefCntAutoPtr<IShaderResourceBinding> m_pSRB;
    IShaderResourceVariable*              m_pTextureVar = nullptr; // Owned by m_pSRB.
};

} // namespace Diligent
