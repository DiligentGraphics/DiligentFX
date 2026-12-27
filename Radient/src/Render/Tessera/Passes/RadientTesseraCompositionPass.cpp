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

#include "Render/Tessera/Passes/RadientTesseraCompositionPass.hpp"

#include "PostProcess/Common/interface/PostFXTextureCache.hpp"
#include "Render/RadientPostFXParameters.hpp"
#include "Math/RadientMath.hpp"

#include "Utilities/interface/DiligentFXShaderSourceStreamFactory.hpp"

#include "GraphicsUtilities.h"
#include "HashUtils.hpp"
#include "MapHelper.hpp"
#include "ShaderMacroHelper.hpp"
#include "CommonlyUsedStates.h"

#include <utility>

namespace Diligent
{

namespace HLSL
{
#include "Shaders/Common/public/ShaderDefinitions.fxh"
#include "Shaders/Common/public/CoordinateGridStructures.fxh"
#include "Shaders/Radient/public/RadientPostProcessStructures.fxh"
} // namespace HLSL

namespace
{

TEXTURE_FORMAT GetTextureViewFormat(ITextureView* pView)
{
    if (pView == nullptr)
        return TEX_FORMAT_UNKNOWN;

    const TextureViewDesc& ViewDesc = pView->GetDesc();
    if (ViewDesc.Format != TEX_FORMAT_UNKNOWN)
        return ViewDesc.Format;

    ITexture* pTexture = pView->GetTexture();
    return pTexture != nullptr ? pTexture->GetDesc().Format : TEX_FORMAT_UNKNOWN;
}

bool RequiresOutputSRGBConversion(TEXTURE_FORMAT Format)
{
    return Format == TEX_FORMAT_RGBA8_UNORM ||
        Format == TEX_FORMAT_BGRA8_UNORM;
}

} // namespace

bool RadientTesseraCompositionPass::PipelineDesc::UsesPostProcessAttribs() const noexcept
{
    return ToneMappingMode > TONE_MAPPING_MODE_NONE || GridFlags != RADIENT_GRID_FLAG_NONE;
}

size_t RadientTesseraCompositionPass::PipelineDesc::Hasher::operator()(const PipelineDesc& Desc) const noexcept
{
    return ComputeHash(Desc.OutputFormat, Desc.ToneMappingMode, Desc.GridFlags, Desc.ConvertOutputToSRGB, Desc.SSAOEnabled, Desc.SSREnabled);
}

RADIENT_STATUS RadientTesseraCompositionPass::Prepare(IRenderDevice* pDevice, IDeviceContext* pContext, const PrepareInfo& Info)
{
    if (Info.pColorSRV == nullptr || Info.pFrameAttribsCB == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    PipelineDesc Desc;
    Desc.SSAOEnabled = Info.Surface.pSSAOSRV != nullptr;
    Desc.SSREnabled  = Info.Surface.pSSRSRV != nullptr;
    if (Desc.SSREnabled && Info.Surface.pPreintegratedGGXSRV == nullptr)
        return RADIENT_STATUS_INVALID_OPERATION;

    if (m_Output == Output::IntermediateHDR)
    {
        Desc.OutputFormat    = GetTextureViewFormat(Info.pColorSRV);
        Desc.ToneMappingMode = TONE_MAPPING_MODE_NONE;
        if (Info.pTextureCache == nullptr || Desc.OutputFormat == TEX_FORMAT_UNKNOWN)
            return RADIENT_STATUS_INVALID_ARGUMENT;
    }
    else
    {
        Desc.OutputFormat = GetTextureViewFormat(Info.Targets.GetOutputColorRTV());
        if (Desc.OutputFormat == TEX_FORMAT_UNKNOWN)
            return RADIENT_STATUS_INVALID_ARGUMENT;

        Desc.ConvertOutputToSRGB    = RequiresOutputSRGBConversion(Desc.OutputFormat);
        const RADIENT_STATUS Status = PrepareOutputAttribs(pDevice, pContext, Info.View, Desc);
        if (RADIENT_FAILED(Status))
            return Status;
    }

    if (m_pPSO == nullptr || m_Pipeline != Desc)
    {
        ReleaseBindings();
        m_pPSO = m_PSOCache.GetOrCreate(pDevice, Desc);
        if (m_pPSO == nullptr)
            return RADIENT_STATUS_FAILED;

        m_Pipeline = Desc;
    }

    if (m_Output == Output::IntermediateHDR)
    {
        const RADIENT_STATUS Status = PrepareHDRTarget(Info, Desc.OutputFormat);
        if (RADIENT_FAILED(Status))
            return Status;
    }
    return PrepareBindings(Info);
}

RADIENT_STATUS RadientTesseraCompositionPass::PrepareHDRTarget(const PrepareInfo& Info, TEXTURE_FORMAT Format)
{
    if (m_pComposedColor && m_TargetVersion == Info.Targets.GetVersion() &&
        m_TextureCacheVersion == Info.pTextureCache->GetVersion())
        return RADIENT_STATUS_OK;

    TextureDesc Desc;
    Desc.Name      = "Radient composed HDR color";
    Desc.Type      = RESOURCE_DIM_TEX_2D;
    Desc.Width     = Info.Targets.GetSize().Width;
    Desc.Height    = Info.Targets.GetSize().Height;
    Desc.Format    = Format;
    Desc.BindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;

    // Composition runs after surface effects and keeps this texture through transparency and image processing.
    RefCntAutoPtr<ITexture> pComposedColor = Info.pTextureCache->GetTexture(Desc);
    if (pComposedColor == nullptr ||
        pComposedColor->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) == nullptr ||
        pComposedColor->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET) == nullptr)
    {
        return RADIENT_STATUS_FAILED;
    }

    m_pComposedColor      = std::move(pComposedColor);
    m_TextureCacheVersion = Info.pTextureCache->GetVersion();
    return RADIENT_STATUS_OK;
}

ITextureView* RadientTesseraCompositionPass::GetComposedColorSRV() const
{
    return m_pComposedColor != nullptr ? m_pComposedColor->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

ITextureView* RadientTesseraCompositionPass::GetComposedColorRTV() const
{
    return m_pComposedColor != nullptr ? m_pComposedColor->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET) : nullptr;
}

RADIENT_STATUS RadientTesseraCompositionPass::PrepareOutputAttribs(IRenderDevice* pDevice, IDeviceContext* pContext, const RadientViewDesc& View, PipelineDesc& Desc)
{
    // Debug views still require output conversion, but bypass tone mapping and the grid.
    Desc.ToneMappingMode = TONE_MAPPING_MODE_NONE;
    if (View.DebugVisualization != RADIENT_DEBUG_VISUALIZATION_NONE)
        return RADIENT_STATUS_OK;

    const HLSL::ToneMappingAttribs ToneMappingAttribs = RadientPostFX::MakeToneMappingAttribs(View.ToneMapping);
    Desc.ToneMappingMode                              = ToneMappingAttribs.iToneMappingMode;
    Desc.GridFlags                                    = View.Grid.Enabled ? View.Grid.Flags : RADIENT_GRID_FLAG_NONE;
    if (!Desc.UsesPostProcessAttribs())
        return RADIENT_STATUS_OK;

    if (m_pPostProcessAttribsCB == nullptr)
    {
        CreateUniformBuffer(pDevice,
                            sizeof(HLSL::RadientPostProcessAttribs),
                            "Radient post-process attribs buffer",
                            m_pPostProcessAttribsCB.GetAddressOfEmpty(),
                            USAGE_DYNAMIC);
        if (m_pPostProcessAttribsCB == nullptr)
            return RADIENT_STATUS_FAILED;
    }

    MapHelper<HLSL::RadientPostProcessAttribs> Attribs{pContext,
                                                       m_pPostProcessAttribsCB,
                                                       MAP_WRITE,
                                                       MAP_FLAG_DISCARD};
    if (!Attribs)
        return RADIENT_STATUS_FAILED;

    Attribs->ToneMapping   = ToneMappingAttribs;
    Attribs->AverageLogLum = View.ToneMapping.AverageLogLum;
    if (Desc.GridFlags != RADIENT_GRID_FLAG_NONE)
    {
        const RadientGridDesc& Grid = View.Grid;

        Attribs->Grid                = HLSL::CoordinateGridAttribs{};
        Attribs->Grid.GridMajorColor = float4{RadientMath::ToFloat3(Grid.MajorLineColor), 1.f};
        Attribs->Grid.GridMinorColor = float4{RadientMath::ToFloat3(Grid.MinorLineColor), 1.f};
        Attribs->Grid.GridLineWidth  = Grid.LineWidth;
    }
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientTesseraCompositionPass::PrepareBindings(const PrepareInfo& Info)
{
    const RadientFrameRenderTargets& Targets              = Info.Targets;
    IBuffer* const                   pFrameAttribsCB      = m_Pipeline.UsesFrameAttribs() ? Info.pFrameAttribsCB : nullptr;
    ITextureView* const              pPreintegratedGGXSRV = m_Pipeline.SSREnabled ? Info.Surface.pPreintegratedGGXSRV : nullptr;
    if (m_pSRB == nullptr ||
        m_TargetVersion != Targets.GetVersion() ||
        m_pBoundFrameAttribsCB != pFrameAttribsCB ||
        m_pBoundPreintegratedGGXSRV != pPreintegratedGGXSRV ||
        m_pBoundSSRSRV != Info.Surface.pSSRSRV ||
        m_pBoundSSAOSRV != Info.Surface.pSSAOSRV)
    {
        RefCntAutoPtr<IShaderResourceBinding> pSRB;
        m_pPSO->CreateShaderResourceBinding(pSRB.GetAddressOfEmpty());
        if (pSRB == nullptr)
            return RADIENT_STATUS_FAILED;

        // Keep view resources in the SRB so cached PSOs can be shared across views.
        if (m_Pipeline.UsesPostProcessAttribs())
        {
            IShaderResourceVariable* const pPostProcessAttribsVar =
                pSRB->GetVariableByName(SHADER_TYPE_PIXEL, "cbRadientPostProcessAttribs");
            if (pPostProcessAttribsVar == nullptr || m_pPostProcessAttribsCB == nullptr)
                return RADIENT_STATUS_INVALID_OPERATION;
            pPostProcessAttribsVar->Set(m_pPostProcessAttribsCB);
        }

        if (pFrameAttribsCB != nullptr)
        {
            IShaderResourceVariable* const pFrameAttribsVar =
                pSRB->GetVariableByName(SHADER_TYPE_PIXEL, "cbFrameAttribs");
            if (pFrameAttribsVar == nullptr)
                return RADIENT_STATUS_INVALID_OPERATION;
            pFrameAttribsVar->Set(pFrameAttribsCB);
        }

        if (m_Pipeline.SSAOEnabled)
        {
            IShaderResourceVariable* const pSSAOVar =
                pSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_SSAO");
            if (pSSAOVar == nullptr || Info.Surface.pSSAOSRV == nullptr)
                return RADIENT_STATUS_INVALID_OPERATION;
            pSSAOVar->Set(Info.Surface.pSSAOSRV);
        }

        if (m_Pipeline.SSREnabled)
        {
            struct TextureBinding
            {
                const Char*   Name;
                ITextureView* pView;
            };
            const TextureBinding TextureBindings[] = {
                {"g_SSR", Info.Surface.pSSRSRV},
                {"g_PreintegratedGGX", pPreintegratedGGXSRV},
                {"g_SpecularIBL", Targets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_IBL)},
                {"g_Normal", Targets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_NORMAL)},
                {"g_MaterialData", Targets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_MATERIAL)},
                {"g_BaseColor", Targets.GetGBufferSRV(RadientFrameRenderTargets::GBUFFER_TARGET_BASE_COLOR)},
            };
            for (const TextureBinding& Binding : TextureBindings)
            {
                IShaderResourceVariable* const pVariable =
                    pSRB->GetVariableByName(SHADER_TYPE_PIXEL, Binding.Name);
                if (pVariable == nullptr || Binding.pView == nullptr)
                    return RADIENT_STATUS_INVALID_OPERATION;
                pVariable->Set(Binding.pView);
            }
        }

        IShaderResourceVariable* const pColorVar = pSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_ColorBuffer");
        if (pColorVar == nullptr)
            return RADIENT_STATUS_INVALID_OPERATION;

        m_pSRB                      = std::move(pSRB);
        m_pColorVar                 = pColorVar;
        m_TargetVersion             = Targets.GetVersion();
        m_pBoundFrameAttribsCB      = pFrameAttribsCB;
        m_pBoundPreintegratedGGXSRV = pPreintegratedGGXSRV;
        m_pBoundSSRSRV              = Info.Surface.pSSRSRV;
        m_pBoundSSAOSRV             = Info.Surface.pSSAOSRV;
    }

    // TAA alternates between two history textures when it is the last image effect.
    m_pColorVar->Set(Info.pColorSRV);

    if (m_Pipeline.GridFlags != RADIENT_GRID_FLAG_NONE)
    {
        // Depth alternates each frame even when the targets keep the same size and version.
        IShaderResourceVariable* pDepthVar = m_pSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_GridDepth");
        if (pDepthVar == nullptr || Targets.GetDepthSRV() == nullptr)
            return RADIENT_STATUS_INVALID_OPERATION;
        pDepthVar->Set(Targets.GetDepthSRV());
    }

    return RADIENT_STATUS_OK;
}

IPipelineState* RadientTesseraCompositionPass::PSOCache::GetOrCreate(IRenderDevice* pDevice, const PipelineDesc& Desc)
{
    const auto It = m_PSOs.find(Desc);
    if (It != m_PSOs.end())
        return It->second;

    RefCntAutoPtr<IPipelineState> pPSO = CreatePipelineState(pDevice, Desc);
    if (pPSO == nullptr)
        return nullptr;

    return m_PSOs.emplace(Desc, std::move(pPSO)).first->second;
}

RefCntAutoPtr<IPipelineState> RadientTesseraCompositionPass::PSOCache::CreatePipelineState(IRenderDevice* pDevice, const PipelineDesc& Desc)
{
    ShaderMacroHelper Macros;
    Macros.Add("TONE_MAPPING_MODE", Desc.ToneMappingMode);
    Macros.Add("CONVERT_OUTPUT_TO_SRGB", Desc.ConvertOutputToSRGB);
    Macros.Add("ENABLE_SSAO", Desc.SSAOEnabled);
    Macros.Add("ENABLE_SSR", Desc.SSREnabled);
    const bool GridEnabled = Desc.GridFlags != RADIENT_GRID_FLAG_NONE;
    Macros.Add("ENABLE_GRID", GridEnabled);
    if (GridEnabled)
    {
        Macros.Add("COORDINATE_GRID_PLANE_XY", (Desc.GridFlags & RADIENT_GRID_FLAG_PLANE_XY) != 0);
        Macros.Add("COORDINATE_GRID_PLANE_XZ", (Desc.GridFlags & RADIENT_GRID_FLAG_PLANE_XZ) != 0);
        Macros.Add("COORDINATE_GRID_PLANE_YZ", (Desc.GridFlags & RADIENT_GRID_FLAG_PLANE_YZ) != 0);
        Macros.Add("COORDINATE_GRID_AXIS_X", (Desc.GridFlags & RADIENT_GRID_FLAG_AXIS_X) != 0);
        Macros.Add("COORDINATE_GRID_AXIS_Y", (Desc.GridFlags & RADIENT_GRID_FLAG_AXIS_Y) != 0);
        Macros.Add("COORDINATE_GRID_AXIS_Z", (Desc.GridFlags & RADIENT_GRID_FLAG_AXIS_Z) != 0);
    }

    ShaderCreateInfo ShaderCI;
    ShaderCI.SourceLanguage             = SHADER_SOURCE_LANGUAGE_HLSL;
    ShaderCI.CompileFlags               = SHADER_COMPILE_FLAG_PACK_MATRIX_ROW_MAJOR;
    ShaderCI.pShaderSourceStreamFactory = &DiligentFXShaderSourceStreamFactory::GetInstance();

    if (m_pVS == nullptr)
    {
        ShaderCI.Desc       = {"Radient full-screen triangle VS", SHADER_TYPE_VERTEX, true};
        ShaderCI.EntryPoint = "FullScreenTriangleVS";
        ShaderCI.FilePath   = "FullScreenTriangleVS.fx";
        pDevice->CreateShader(ShaderCI, m_pVS.GetAddressOfEmpty());
        if (m_pVS == nullptr)
            return {};
    }

    RefCntAutoPtr<IShader> pPS;
    ShaderCI.Desc       = {"Radient composition PS", SHADER_TYPE_PIXEL, true};
    ShaderCI.EntryPoint = "main";
    ShaderCI.FilePath   = "RadientToneMapping.psh";
    ShaderCI.Macros     = Macros;
    pDevice->CreateShader(ShaderCI, pPS.GetAddressOfEmpty());
    if (pPS == nullptr)
        return {};

    const ShaderResourceVariableDesc DynamicVars[] = {
        {SHADER_TYPE_PIXEL, "g_ColorBuffer", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
        {SHADER_TYPE_PIXEL, "g_GridDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU},
    };

    ImmutableSamplerDesc PreintegratedGGXSampler;
    if (Desc.SSREnabled)
    {
        PreintegratedGGXSampler.ShaderStages         = SHADER_TYPE_PIXEL;
        PreintegratedGGXSampler.SamplerOrTextureName = "g_PreintegratedGGX";
        PreintegratedGGXSampler.Desc                 = Sam_LinearClamp;
    }

    GraphicsPipelineStateCreateInfo PSOCI;
    PSOCI.PSODesc.Name                                       = "Radient composition PSO";
    PSOCI.PSODesc.PipelineType                               = PIPELINE_TYPE_GRAPHICS;
    PSOCI.PSODesc.ResourceLayout.DefaultVariableType         = SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
    PSOCI.PSODesc.ResourceLayout.Variables                   = DynamicVars;
    PSOCI.PSODesc.ResourceLayout.NumVariables                = GridEnabled ? 2u : 1u;
    PSOCI.PSODesc.ResourceLayout.ImmutableSamplers           = Desc.SSREnabled ? &PreintegratedGGXSampler : nullptr;
    PSOCI.PSODesc.ResourceLayout.NumImmutableSamplers        = Desc.SSREnabled ? 1u : 0u;
    PSOCI.GraphicsPipeline.NumRenderTargets                  = 1;
    PSOCI.GraphicsPipeline.RTVFormats[0]                     = Desc.OutputFormat;
    PSOCI.GraphicsPipeline.PrimitiveTopology                 = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    PSOCI.GraphicsPipeline.RasterizerDesc.CullMode           = CULL_MODE_NONE;
    PSOCI.GraphicsPipeline.DepthStencilDesc.DepthEnable      = False;
    PSOCI.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = False;
    PSOCI.pVS                                                = m_pVS;
    PSOCI.pPS                                                = pPS;
    RefCntAutoPtr<IPipelineState> pPSO;
    pDevice->CreateGraphicsPipelineState(PSOCI, pPSO.GetAddressOfEmpty());
    return pPSO;
}

RADIENT_STATUS RadientTesseraCompositionPass::Execute(IDeviceContext* pContext, const RadientFrameRenderTargets& Targets, ITextureView* pColorSRV) const
{
    if (pContext == nullptr)
        return RADIENT_STATUS_OK;

    if (m_pPSO == nullptr || m_pSRB == nullptr ||
        m_TargetVersion != Targets.GetVersion() || m_pColorVar->Get() != pColorSRV)
    {
        return RADIENT_STATUS_OUT_OF_DATE;
    }

    ITextureView* pOutputRTV = m_Output == Output::Final ?
        Targets.GetOutputColorRTV() :
        GetComposedColorRTV();
    if (pOutputRTV == nullptr)
        return RADIENT_STATUS_OUT_OF_DATE;

    pContext->SetRenderTargets(1, &pOutputRTV, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->SetPipelineState(m_pPSO);
    pContext->CommitShaderResources(m_pSRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->Draw(DrawAttribs{3, DRAW_FLAG_VERIFY_ALL});
    return RADIENT_STATUS_OK;
}

} // namespace Diligent
