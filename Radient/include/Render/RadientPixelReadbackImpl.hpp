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

#include "RadientBackend.h"
#include "RadientPixelReadback.h"
#include "RadientRenderTarget.h"
#include "ObjectBase.hpp"
#include "RefCntAutoPtr.hpp"

namespace Diligent
{

class RadientPixelReadbackImpl final : public ObjectBase<IRadientPixelReadback>
{
public:
    using TBase = ObjectBase<IRadientPixelReadback>;

    RadientPixelReadbackImpl(IReferenceCounters* pRefCounters, IRenderDevice* pDevice);
    ~RadientPixelReadbackImpl();

    IMPLEMENT_QUERY_INTERFACE_IN_PLACE(IID_RadientPixelReadback, TBase)

    virtual const RadientPixelReadbackDesc& DILIGENT_CALL_TYPE GetDesc() const override final { return m_Desc; }
    virtual RADIENT_STATUS DILIGENT_CALL_TYPE                  Map(RadientMappedPixels& Pixels) override final;
    virtual void DILIGENT_CALL_TYPE                            Unmap() override final;

    RADIENT_STATUS ReadPixels(IRenderDevice* pDevice, IDeviceContext* pContext, IRadientRenderTarget& Target, RadientRect Rect);

private:
    RadientPixelReadbackDesc     m_Desc;
    RefCntAutoPtr<IRenderDevice> m_pDevice;
    RefCntAutoPtr<ITexture>      m_pStaging;
    RefCntAutoPtr<IFence>        m_pFence;
    Uint64                       m_FenceValue = 0;

    // Retain the context from recording through Unmap(). Null when idle.
    RefCntAutoPtr<IDeviceContext> m_pContext;
    bool                          m_Mapped = false;
};

} // namespace Diligent
