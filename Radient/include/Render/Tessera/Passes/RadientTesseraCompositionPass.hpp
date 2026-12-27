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

#include "Render/RadientFrameRenderTargets.hpp"
#include "Utilities/RadientAbseilFlatHashMap.hpp"
#include "RadientView.h"

#include "RefCntAutoPtr.hpp"
#include "UniqueIdentifier.hpp"

namespace Diligent
{

class PostFXTextureCache;

/// Composes surface effects into an intermediate HDR image or directly into the final output.
class RadientTesseraCompositionPass
{
public:
    enum class Output
    {
        IntermediateHDR,
        Final
    };

    class PSOCache;

    RadientTesseraCompositionPass(Output Destination, PSOCache& Cache) noexcept :
        m_Output{Destination},
        m_PSOCache{Cache}
    {}

    struct SurfaceInputs
    {
        ITextureView* pSSRSRV              = nullptr;
        ITextureView* pSSAOSRV             = nullptr;
        ITextureView* pPreintegratedGGXSRV = nullptr;
    };

    struct PrepareInfo
    {
        PrepareInfo(const RadientFrameRenderTargets& RenderTargets,
                    const RadientViewDesc&           ViewDesc) :
            Targets{RenderTargets},
            View{ViewDesc}
        {}

        const RadientFrameRenderTargets& Targets;
        const RadientViewDesc&           View;
        IBuffer*                         pFrameAttribsCB = nullptr;
        ITextureView*                    pColorSRV       = nullptr;
        PostFXTextureCache*              pTextureCache   = nullptr;
        SurfaceInputs                    Surface;
    };

    RADIENT_STATUS Prepare(IRenderDevice* pDevice, IDeviceContext* pContext, const PrepareInfo& Info);
    RADIENT_STATUS Execute(IDeviceContext* pContext, const RadientFrameRenderTargets& Targets, ITextureView* pColorSRV) const;

    ITextureView* GetComposedColorSRV() const;
    ITextureView* GetComposedColorRTV() const;

    /// Release inactive inputs and the shared HDR target.
    void ReleaseBindings()
    {
        m_pColorVar = nullptr;
        m_pSRB.Release();
        m_pPSO.Release();
        m_pComposedColor.Release();
    }

private:
    struct PipelineDesc
    {
        TEXTURE_FORMAT     OutputFormat        = TEX_FORMAT_UNKNOWN;
        Int32              ToneMappingMode     = -1;
        RADIENT_GRID_FLAGS GridFlags           = RADIENT_GRID_FLAG_NONE;
        bool               ConvertOutputToSRGB = false;
        bool               SSAOEnabled         = false;
        bool               SSREnabled          = false;

        bool UsesPostProcessAttribs() const noexcept;
        bool UsesFrameAttribs() const noexcept { return UsesPostProcessAttribs() || SSREnabled; }

        bool operator==(const PipelineDesc& Rhs) const noexcept
        {
            return OutputFormat == Rhs.OutputFormat &&
                ToneMappingMode == Rhs.ToneMappingMode &&
                GridFlags == Rhs.GridFlags &&
                ConvertOutputToSRGB == Rhs.ConvertOutputToSRGB &&
                SSAOEnabled == Rhs.SSAOEnabled &&
                SSREnabled == Rhs.SSREnabled;
        }

        bool operator!=(const PipelineDesc& Rhs) const noexcept
        {
            return !(*this == Rhs);
        }

        struct Hasher
        {
            size_t operator()(const PipelineDesc& Desc) const noexcept;
        };
    };

    RADIENT_STATUS PrepareHDRTarget(const PrepareInfo& Info, TEXTURE_FORMAT Format);
    RADIENT_STATUS PrepareOutputAttribs(IRenderDevice* pDevice, IDeviceContext* pContext, const RadientViewDesc& View, PipelineDesc& Desc);
    RADIENT_STATUS PrepareBindings(const PrepareInfo& Info);

    const Output m_Output;
    PSOCache&    m_PSOCache;

    RefCntAutoPtr<IBuffer>  m_pPostProcessAttribsCB;
    RefCntAutoPtr<ITexture> m_pComposedColor;
    UniqueIdentifier        m_TextureCacheVersion = 0;

    PipelineDesc                          m_Pipeline;
    RefCntAutoPtr<IPipelineState>         m_pPSO;
    RefCntAutoPtr<IShaderResourceBinding> m_pSRB;
    IShaderResourceVariable*              m_pColorVar                 = nullptr; // Owned by m_pSRB.
    Uint32                                m_TargetVersion             = ~Uint32{0};
    IBuffer*                              m_pBoundFrameAttribsCB      = nullptr;
    ITextureView*                         m_pBoundPreintegratedGGXSRV = nullptr;
    ITextureView*                         m_pBoundSSRSRV              = nullptr;
    ITextureView*                         m_pBoundSSAOSRV             = nullptr;
};

/// Shared by all composition passes and views of one Tessera renderer.
class RadientTesseraCompositionPass::PSOCache
{
public:
    size_t GetSize() const noexcept { return m_PSOs.size(); }

private:
    friend class RadientTesseraCompositionPass;

    IPipelineState*               GetOrCreate(IRenderDevice* pDevice, const PipelineDesc& Desc);
    RefCntAutoPtr<IPipelineState> CreatePipelineState(IRenderDevice* pDevice, const PipelineDesc& Desc);

    RefCntAutoPtr<IShader> m_pVS;

    absl::flat_hash_map<PipelineDesc, RefCntAutoPtr<IPipelineState>, PipelineDesc::Hasher> m_PSOs;
};

} // namespace Diligent
