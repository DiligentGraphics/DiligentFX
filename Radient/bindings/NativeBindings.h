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

#pragma once

// Private entry points shared by the generated language bindings.
#include "../interface/RadientEngine.h"

DILIGENT_BEGIN_NAMESPACE(Diligent)

/// Calls IRadientAssetManager::UpdateGPUResources() with the engine's immediate
/// context. If FlushContext is true, a successful update submits all commands
/// recorded on that context without waiting for GPU completion. Otherwise the
/// caller must arrange a later submission. CPU-only engines ignore FlushContext.
RADIENT_STATUS DILIGENT_GLOBAL_FUNCTION(UpdateRadientGPUResources)(IRadientEngine* pEngine,
                                                                   Bool            FlushContext);

#if DILIGENT_CPP_INTERFACE
namespace RadientBindings
{
/// Bindings pass descriptors by value. Return an updated copy and preserve the input.
RADIENT_STATUS ApplyRadientSSAOQualitySettings(RADIENT_QUALITY_PROFILE Profile,
                                               const RadientSSAODesc&  Input,
                                               RadientSSAODesc&        SSAO);

RADIENT_STATUS ApplyRadientSSRQualitySettings(RADIENT_QUALITY_PROFILE Profile,
                                              const RadientSSRDesc&   Input,
                                              RadientSSRDesc&         SSR);

RADIENT_STATUS ApplyRadientTAAQualitySettings(RADIENT_QUALITY_PROFILE                Profile,
                                              const RadientTemporalAntiAliasingDesc& Input,
                                              RadientTemporalAntiAliasingDesc&       TAA);
} // namespace RadientBindings
#endif

DILIGENT_END_NAMESPACE
