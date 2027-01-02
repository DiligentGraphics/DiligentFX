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

#include "Radient/interface/RadientView.h"

void RadientViewHeader_C_TestMacros(IRadientView* pView)
{
    const RadientViewDesc*          pDesc                = IRadientView_GetDesc(pView);
    RadientFloat4                   ClearColor           = {0};
    RadientEnvironmentDesc          Environment          = {0};
    RadientTransmissionDesc         Transmission         = {RADIENT_TRANSMISSION_FILTER_HIGH_QUALITY};
    RadientToneMappingDesc          ToneMapping          = {0};
    RadientBloomDesc                Bloom                = {0};
    RadientTemporalAntiAliasingDesc TemporalAntiAliasing = {0};
    RadientSSAODesc                 SSAO                 = {0};
    RadientSSRDesc                  SSR                  = {0};
    RadientDepthOfFieldDesc         DepthOfField         = {0};
    RadientGridDesc                 Grid                 = {0};
    RADIENT_STATUS                  Status               = RADIENT_STATUS_OK;

    Status = IRadientView_SetScene(pView, 0);
    Status = IRadientView_SetCamera(pView, InvalidRadientEntityID);
    Status = IRadientView_SetRenderTarget(pView, 0);
    Status = IRadientView_SetClearColor(pView, &ClearColor);
    Status = IRadientView_SetDebugVisualization(pView, RADIENT_DEBUG_VISUALIZATION_BASE_COLOR);
    Status = IRadientView_SetIBLEnabled(pView, True);
    Status = IRadientView_SetEnvironment(pView, &Environment);
    Status = IRadientView_SetTransmission(pView, &Transmission);
    Status = IRadientView_SetToneMapping(pView, &ToneMapping);
    Status = IRadientView_SetBloom(pView, &Bloom);
    Status = Diligent_ApplyRadientTAAQualitySettings(RADIENT_QUALITY_PROFILE_BALANCED, &TemporalAntiAliasing);
    Status = IRadientView_SetTemporalAntiAliasing(pView, &TemporalAntiAliasing);
    Status = Diligent_ApplyRadientSSAOQualitySettings(RADIENT_QUALITY_PROFILE_BALANCED, &SSAO);
    Status = IRadientView_SetSSAO(pView, &SSAO);
    Status = Diligent_ApplyRadientSSRQualitySettings(RADIENT_QUALITY_PROFILE_BALANCED, &SSR);
    Status = IRadientView_SetSSR(pView, &SSR);
    Status = IRadientView_SetDepthOfField(pView, &DepthOfField);
    Status = IRadientView_SetGrid(pView, &Grid);

    (void)pDesc;
    (void)Status;
}
