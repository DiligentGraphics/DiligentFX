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

#include "absl/types/span.h"

#include "Core/RadientDataBlobReadAccess.hpp"
#include "DebugUtilities.hpp"
#include "GLTFLoader.hpp"
#include "GraphicsTypes.h"
#include "HashUtils.hpp"
#include "RadientAssets.h"

#include "../../../PBR/interface/PBR_Renderer.hpp"

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Diligent
{

/// Retains read access to CPU vertex data and packs it into renderer-selected buffers.
class RadientMeshVertexSource final
{
public:
    struct PackDestination
    {
        void*  pData    = nullptr;
        Uint32 DataSize = 0;
    };

    explicit RadientMeshVertexSource(const RadientMeshVertexData& CI);

    // clang-format off
    RadientMeshVertexSource(const RadientMeshVertexSource&)            = delete;
    RadientMeshVertexSource(RadientMeshVertexSource&&)                 = delete;
    RadientMeshVertexSource& operator=(const RadientMeshVertexSource&) = delete;
    RadientMeshVertexSource& operator=(RadientMeshVertexSource&&)      = delete;
    // clang-format on

    RADIENT_STATUS GetStatus() const
    {
        return m_Status;
    }

    RADIENT_STATUS SetVertexAttributes(absl::Span<const GLTF::VertexAttributeDesc> DestinationAttributes);

    bool HasVertexAttributes() const
    {
        return !m_DstAttributes.empty();
    }

    PBR_Renderer::PSO_FLAGS GetVertexAttribFlags() const
    {
        VerifyVertexAttributesSet();
        return m_VertexAttribFlags;
    }

    Uint32 GetVertexCount() const
    {
        return m_VertexCount;
    }

    const std::optional<RadientBounds>& GetPositionBounds() const
    {
        return m_PositionBounds;
    }

    /// Resolves whole-stream bounds while the borrowed source buffers are readable.
    RADIENT_STATUS ResolvePositionBounds(RadientBounds& Bounds) const;

    Uint32 GetVertexBufferCount() const
    {
        VerifyVertexAttributesSet();
        return static_cast<Uint32>(m_VertexStrides.size());
    }

    /// Returns the stored layout with active buffers numbered densely from zero.
    /// Arrays and semantic strings remain valid until SetVertexAttributes is called
    /// again or this source is destroyed.
    RadientVertexLayoutDesc GetVertexLayout() const
    {
        VerifyVertexAttributesSet();
        return {
            m_StoredLayoutAttributes.data(),
            static_cast<Uint32>(m_StoredLayoutAttributes.size()),
            m_StoredBufferLayouts.data(),
            static_cast<Uint32>(m_StoredBufferLayouts.size()),
        };
    }

    Uint32 GetVertexStride(Uint32 BufferIndex) const
    {
        VerifyVertexAttributesSet();
        VERIFY(BufferIndex < m_VertexStrides.size(), "Invalid vertex buffer index");
        return BufferIndex < m_VertexStrides.size() ? m_VertexStrides[BufferIndex] : 0;
    }

    Uint32 GetVertexBufferDataSize(Uint32 BufferIndex) const
    {
        VerifyVertexAttributesSet();
        VERIFY(BufferIndex < m_VertexBufferDataSizes.size(), "Invalid vertex buffer index");
        return BufferIndex < m_VertexBufferDataSizes.size() ? m_VertexBufferDataSizes[BufferIndex] : 0;
    }

    Uint32 GetActiveVertexBufferMask() const
    {
        VerifyVertexAttributesSet();
        return m_ActiveVertexBufferMask;
    }

    bool IsVertexBufferActive(Uint32 BufferIndex) const
    {
        VerifyVertexAttributesSet();
        return BufferIndex < sizeof(m_ActiveVertexBufferMask) * 8 &&
            (m_ActiveVertexBufferMask & (Uint32{1} << BufferIndex)) != 0;
    }

    RADIENT_STATUS PackVertexData(Uint32 VertexBufferIndex, PackDestination Destination) const noexcept;

    /// Returns a key for vertex attribute data and destination layout, excluding padding.
    std::string MakeCacheKey() const;

private:
    struct SrcAttributeData
    {
        VALUE_TYPE Type          = VT_UNDEFINED;
        Uint8      NumComponents = 0;
        bool       IsNormalized  = false;
        Uint32     ElementSize   = 0;
        Uint32     Stride        = 0;

        const Uint8* pData = nullptr;
    };

    void VerifyVertexAttributesSet() const
    {
        VERIFY(!m_DstAttributes.empty(), "Vertex attributes have not been set");
    }

private:
    RADIENT_STATUS m_Status = RADIENT_STATUS_INVALID_ARGUMENT;

    std::unordered_map<HashMapStringKey, SrcAttributeData, HashMapStringKey::Hasher> m_SrcAttributes;

    PBR_Renderer::PSO_FLAGS m_VertexAttribFlags = PBR_Renderer::PSO_FLAG_NONE;

    Uint32                       m_VertexCount = 0;
    std::optional<RadientBounds> m_PositionBounds;

    static_assert(GLTF::ModelCreateInfo::MaxBuffers <= sizeof(Uint32) * 8,
                  "RadientMeshVertexSource active vertex buffer mask must fit all GLTF vertex buffers.");
    Uint32 m_ActiveVertexBufferMask = 0;

    std::vector<GLTF::VertexAttributeDesc> m_DstAttributes;
    std::vector<std::string>               m_DstAttributeNames;
    std::vector<std::unique_ptr<Uint8[]>>  m_DstAttributeDefaultValues;
    std::vector<Uint32>                    m_VertexStrides;
    std::vector<Uint32>                    m_VertexBufferDataSizes;

    // Reflection includes all attributes in uploaded buffers. Semantic strings
    // use the owned destination names; buffer indices omit inactive buffers.
    std::vector<RadientVertexAttributeDesc>    m_StoredLayoutAttributes;
    std::vector<RadientVertexBufferLayoutDesc> m_StoredBufferLayouts;

    // Public layout metadata is copied and resolved; source bytes stay in the blobs.
    std::vector<RadientVertexAttributeDesc>    m_SrcLayoutAttributes;
    std::vector<std::string>                   m_SrcAttributeNames;
    std::vector<RadientVertexBufferLayoutDesc> m_SrcBufferLayouts;
    std::vector<RadientDataBlobReadAccess>     m_SrcBuffers;

    // One source buffer index per destination buffer; ~0u selects conversion.
    std::vector<Uint32> m_CopySourceBufferIndices;
};

} // namespace Diligent
