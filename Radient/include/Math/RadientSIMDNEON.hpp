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

#include <arm_neon.h>
#include <cstring>

namespace Diligent
{

namespace RadientSIMD
{

using Float4 = float32x4_t;
using Mask4  = uint32x4_t;

inline Float4 LoadFloat3(const void* pData)
{
    // An unaligned position cannot use the aligned lane load on ARMv7.
    Float4 Value{};
    std::memcpy(&Value, pData, 3 * sizeof(float));
    return Value;
}

inline Float4 Splat(float Value)
{
    return vdupq_n_f32(Value);
}

inline Float4 Min(Float4 A, Float4 B)
{
    return vminq_f32(A, B);
}

inline Float4 Max(Float4 A, Float4 B)
{
    return vmaxq_f32(A, B);
}

inline Mask4 IsNonFinite(Float4 Value)
{
    const Mask4 Exponent = vdupq_n_u32(0x7F800000);
    return vceqq_u32(vandq_u32(vreinterpretq_u32_f32(Value), Exponent), Exponent);
}

inline Mask4 Or(Mask4 A, Mask4 B)
{
    return vorrq_u32(A, B);
}

inline bool Any(Mask4 Mask)
{
    const uint32x2_t Bits = vorr_u32(vget_low_u32(Mask), vget_high_u32(Mask));
    return vget_lane_u64(vreinterpret_u64_u32(Bits), 0) != 0;
}

} // namespace RadientSIMD

} // namespace Diligent
