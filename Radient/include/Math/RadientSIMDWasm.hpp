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

#include <wasm_simd128.h>

namespace Diligent
{

namespace RadientSIMD
{

using Float4 = v128_t;
using Mask4  = v128_t;

inline Float4 LoadFloat3(const void* pData)
{
    return wasm_v128_load32_lane(static_cast<const unsigned char*>(pData) + 8, wasm_v128_load64_zero(pData), 2);
}

inline Float4 Splat(float Value)
{
    return wasm_f32x4_splat(Value);
}

// The caller checks non-finite inputs separately, so pseudo-min/max suffice.
inline Float4 Min(Float4 A, Float4 B)
{
    return wasm_f32x4_pmin(A, B);
}

inline Float4 Max(Float4 A, Float4 B)
{
    return wasm_f32x4_pmax(A, B);
}

inline Mask4 IsNonFinite(Float4 Value)
{
    const Mask4 Exponent = wasm_i32x4_splat(0x7F800000);
    return wasm_i32x4_eq(wasm_v128_and(Value, Exponent), Exponent);
}

inline Mask4 Or(Mask4 A, Mask4 B)
{
    return wasm_v128_or(A, B);
}

inline bool Any(Mask4 Mask)
{
    return wasm_v128_any_true(Mask);
}

} // namespace RadientSIMD

} // namespace Diligent
