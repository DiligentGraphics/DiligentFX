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

#include <emmintrin.h>
#include <cstring>

namespace Diligent
{

namespace RadientSIMD
{

using Float4 = __m128;
using Mask4  = __m128i;

// Read exactly 12 bytes. Older GCC versions assume _mm_load_ss is float-aligned.
// Copy Z as integer bits to avoid a stack spill on MSVC.
inline Float4 LoadFloat3(const void* pData)
{
    int ZBits;
    std::memcpy(&ZBits, static_cast<const unsigned char*>(pData) + 8, sizeof(ZBits));
    const Float4 XY = _mm_castsi128_ps(_mm_loadl_epi64(static_cast<const __m128i*>(pData)));
    const Float4 Z  = _mm_castsi128_ps(_mm_cvtsi32_si128(ZBits));
    return _mm_movelh_ps(XY, Z);
}

inline Float4 Splat(float Value)
{
    return _mm_set1_ps(Value);
}

inline Float4 Min(Float4 A, Float4 B)
{
    return _mm_min_ps(A, B);
}

inline Float4 Max(Float4 A, Float4 B)
{
    return _mm_max_ps(A, B);
}

inline Mask4 IsNonFinite(Float4 Value)
{
    const Mask4 Exponent = _mm_set1_epi32(0x7F800000);
    return _mm_cmpeq_epi32(_mm_and_si128(_mm_castps_si128(Value), Exponent), Exponent);
}

inline Mask4 Or(Mask4 A, Mask4 B)
{
    return _mm_or_si128(A, B);
}

inline bool Any(Mask4 Mask)
{
    return _mm_movemask_epi8(Mask) != 0;
}

} // namespace RadientSIMD

} // namespace Diligent
