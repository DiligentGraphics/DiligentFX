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

#include "GPUTestingEnvironment.hpp"
#include "RefCntAutoPtr.hpp"
#include "RenderStateCache.h"
#include "gtest/gtest.h"

namespace Diligent
{

namespace Testing
{

// Give each test engine its own cache. Builds without the archiver still exercise
// the same renderer paths directly on the device.
inline RefCntAutoPtr<IRenderStateCache> CreateRadientTestStateCache()
{
    RefCntAutoPtr<IRenderStateCache> pCache;
#if ARCHIVER_SUPPORTED && DILIGENT_RENDER_STATE_CACHE_SUPPORTED
    GPUTestingEnvironment* const     pEnv = GPUTestingEnvironment::GetInstance();
    const RenderStateCacheCreateInfo CI{pEnv->GetDevice(), pEnv->GetArchiverFactory(), RENDER_STATE_CACHE_LOG_LEVEL_DISABLED};
    CreateRenderStateCache(CI, &pCache);
    EXPECT_NE(pCache, nullptr);
#endif
    return pCache;
}

} // namespace Testing

} // namespace Diligent
