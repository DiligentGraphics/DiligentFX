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
#include "ObjectBase.hpp"
#include "RefCntAutoPtr.hpp"

#include <string>

namespace Diligent
{

class RadientBackendImpl final : public ObjectBase<IRadientBackend>
{
public:
    using TBase = ObjectBase<IRadientBackend>;

    RadientBackendImpl(IReferenceCounters* pRefCounters, const RadientBackendCreateInfo& CreateInfo);
    ~RadientBackendImpl();

    IMPLEMENT_QUERY_INTERFACE_IN_PLACE(IID_RadientBackend, TBase)

    static RefCntAutoPtr<RadientBackendImpl> Create(const RadientBackendCreateInfo& CreateInfo);

    virtual const RadientBackendDesc& DILIGENT_CALL_TYPE GetDesc() const override final;

    virtual IRenderDevice* DILIGENT_CALL_TYPE GetNativeDevice() override final;

    virtual IDeviceContext* DILIGENT_CALL_TYPE GetNativeImmediateContext() override final;

    virtual ISwapChain* DILIGENT_CALL_TYPE GetNativeSwapChain() override final;

    virtual IRenderStateCache* DILIGENT_CALL_TYPE GetNativeRenderStateCache() override final;

private:
    std::string m_Name;
    std::string m_RemoteEndpoint;

    RadientBackendDesc m_Desc;

    RefCntAutoPtr<IRenderDevice>     m_pDevice;
    RefCntAutoPtr<IDeviceContext>    m_pImmediateContext;
    RefCntAutoPtr<ISwapChain>        m_pSwapChain;
    RefCntAutoPtr<IRenderStateCache> m_pStateCache;
};

} // namespace Diligent
