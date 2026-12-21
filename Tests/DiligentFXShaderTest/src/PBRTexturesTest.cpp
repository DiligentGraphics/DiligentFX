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

#include "ShaderTest.hpp"

namespace
{

using namespace ShaderTest;

namespace Textures
{
#include <PBRTextures.inc>
}

// A one-level mip bias doubles or halves both gradients and the smooth UV.
TEST(PBRTextures, AtlasMipBias)
{
    // Material textures apply the region scale (1/2, 1/8) before the bias.
    ExpectNear(Textures::AtlasGradients(+1, false, {}, {}), {0.125f, 0.0625f, 0.75f});
    ExpectNear(Textures::AtlasGradients(-1, false, {}, {}), {0.03125f, 0.015625f, 0.1875f});

    // Normal textures receive gradients already scaled to the atlas region.
    ExpectNear(Textures::AtlasGradients(+1, true, {}, {}), {0.25f, 0.5f, 1.5f});
    ExpectNear(Textures::AtlasGradients(-1, true, {}, {}), {0.0625f, 0.125f, 0.375f});
}

} // namespace
