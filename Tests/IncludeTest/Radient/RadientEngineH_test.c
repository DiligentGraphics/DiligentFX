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

#include "Radient/interface/RadientEngine.h"

void RadientEngine_C_TestMacros(IRadientEngine* pEngine)
{
    RadientSceneCreateInfo     SceneCI            = {0};
    RadientRendererDesc        RendererDesc       = {0};
    RadientRenderTargetDesc    TargetDesc         = {0};
    IRadientBackend*           pBackend           = 0;
    IRadientAssetManager*      pAssetManager      = 0;
    IRadientScene*             pScene             = 0;
    IRadientSceneWriter*       pWriter            = 0;
    IRadientSceneImporter*     pImporter          = 0;
    IRadientAnimationRegistry* pAnimationRegistry = 0;
    IRadientRenderer*          pRenderer          = 0;
    IRadientRenderTarget*      pTarget            = 0;
    IRadientPixelReadback*     pReadback          = 0;
    RADIENT_STATUS             Status             = RADIENT_STATUS_OK;

    RendererDesc.MultiDrawBatchSize        = 16;
    RendererDesc.MaxActiveMorphTargetCount = 4;
    RendererDesc.OITLayerCount             = 4;

    Status = IRadientEngine_GetBackend(pEngine, &pBackend);
    Status = IRadientEngine_GetAssetManager(pEngine, &pAssetManager);
    Status = IRadientEngine_CreateScene(pEngine, &SceneCI, &pScene);
    Status = IRadientEngine_CreateSceneWriter(pEngine, pScene, &pWriter);
    Status = IRadientEngine_CreateSceneImporter(pEngine, pWriter, &pImporter);
    Status = IRadientEngine_CreateAnimationRegistry(pEngine, pScene, &pAnimationRegistry);
    Status = IRadientEngine_CreateRenderer(pEngine, &RendererDesc, &pRenderer);
    Status = IRadientEngine_CreateRenderTarget(pEngine, &TargetDesc, &pTarget);
    Status = IRadientEngine_CreatePixelReadback(pEngine, &pReadback);

    (void)pBackend;
    (void)pAssetManager;
    (void)pScene;
    (void)pWriter;
    (void)pImporter;
    (void)pAnimationRegistry;
    (void)pRenderer;
    (void)pTarget;
    (void)pReadback;
    (void)Status;
}

void RadientEngine_C_TestCreateFunction(void)
{
    RadientEngineCreateInfo EngineCI             = {0};
    EngineCI.Resources.IndexBufferSize           = 4u * 1024u * 1024u;
    EngineCI.Resources.MaxIndexBufferSize        = 256ull * 1024ull * 1024ull;
    EngineCI.Resources.MorphTargetBufferSize     = 1024u * 1024u;
    EngineCI.Resources.MaxMorphTargetBufferSize  = 256ull * 1024ull * 1024ull;
    EngineCI.Resources.VertexPoolSize            = 64u * 1024u;
    EngineCI.Resources.TextureAtlasSize          = 2048;
    EngineCI.Resources.TextureAtlasMipLevel0Size = 16ull * 1024ull * 1024ull;
    EngineCI.Resources.TextureAtlasSlices        = 1;
    EngineCI.Resources.TextureAtlasMaxSlices     = 2048;
    IRadientEngine* pEngine                      = 0;
    RADIENT_STATUS  Status                       = Diligent_CreateRadientEngine(&EngineCI, &pEngine);

    (void)pEngine;
    (void)Status;
}
