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

#include "PostFXMipChain.hpp"
#include "PostFXRenderTechnique.hpp"

namespace Diligent
{

class PostFXContext;

/// Builds a depth pyramid using the caller's filter. Only scene depth at mip zero
/// can be shared between filters. The other levels are generated on every build.
class PostFXDepthPyramidBuilder
{
public:
    struct Target
    {
        const PostFXMipChain&    Chain;
        IShaderResourceVariable* pSource = nullptr;
    };

    void Invalidate() { m_Base = {}; }

    /// Copies scene depth into the shared pyramid only when mip zero needs updating.
    void PrepareMipZero(PostFXContext& PostFX, IDeviceContext* pContext, ITextureView* pDepthSRV);

    /// Always runs Draw once. If the supplied RTV is non-null, Draw must also
    /// write the current scene depth to it as an additional output.
    template <typename DrawType>
    void PrepareMipZero(PostFXContext& PostFX, IDeviceContext* pContext, ITextureView* pDepthSRV, const DrawType& Draw)
    {
        ITextureView* const pMipZeroRTV = GetPendingMipZeroRTV(PostFX, pContext, pDepthSRV);
        Draw(pMipZeroRTV);
        if (pMipZeroRTV != nullptr)
        {
            MarkMipZeroReady(pContext, pDepthSRV, pMipZeroRTV);
        }
    }

    /// If provided, pFirstTarget must have mip zero initialized. The filter writes
    /// this target in render slot zero and depth in slot one.
    /// Pass null for pDepthSRV to reuse mip zero from an earlier build of the same chain.
    void Build(PostFXContext&               PostFX,
               IRenderDevice*               pDevice,
               IDeviceContext*              pContext,
               ITextureView*                pDepthSRV,
               const PostFXRenderTechnique& Filter,
               Uint32                       MipCount,
               const Target&                Depth,
               const Target*                pFirstTarget = nullptr);

private:
    ITextureView* GetPendingMipZeroRTV(PostFXContext& PostFX, IDeviceContext* pContext, ITextureView* pDepthSRV) const;

    bool IsMipZeroReady(IDeviceContext* pContext, ITextureView* pDepthSRV, ITextureView* pMipZeroRTV) const;

    void MarkMipZeroReady(IDeviceContext* pContext, ITextureView* pDepthSRV, ITextureView* pMipZeroRTV);

    // Either view can change within a frame, even when the depth resource was already requested.
    struct DepthBase
    {
        IDeviceContext* pContext      = nullptr;
        Int32           SourceViewId  = 0;
        Int32           MipZeroViewId = 0;
    };

    DepthBase m_Base;
};

} // namespace Diligent
