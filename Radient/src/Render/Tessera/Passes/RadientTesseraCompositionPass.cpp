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

#include "Render/RadientPostFXParameters.hpp"
#include "Math/RadientMath.hpp"

#include "Utilities/interface/DiligentFXShaderSourceStreamFactory.hpp"

#include "GraphicsUtilities.h"
#include "MapHelper.hpp"
#include "ShaderMacroHelper.hpp"
#include "CommonlyUsedStates.h"

#include <vector>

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

RADIENT_STATUS RadientTesseraCompositionPass::Prepare(IRenderDevice* pDevice, IDeviceContext* pContext, const PrepareInfo& Info)
{
    if (Info.pColorSRV == nullptr || Info.pFrameAttribsCB == nullptr)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    PipelineDesc Desc;
    Desc.pFrameAttribsCB = Info.pFrameAttribsCB;
    Desc.SSAOEnabled     = Info.Surface.pSSAOSRV != nullptr;
    Desc.SSREnabled      = Info.Surface.pSSRSRV != nullptr;
    if (Desc.SSREnabled)
    {
        Desc.pPreintegratedGGXSRV = Info.Surface.pPreintegratedGGXSRV;
        if (Desc.pPreintegratedGGXSRV == nullptr)
            return RADIENT_STATUS_INVALID_OPERATION;
    }

    if (m_Output == Output::IntermediateHDR)
    {
        Desc.OutputFormat           = GetTextureViewFormat(Info.pColorSRV);
        Desc.ToneMappingMode        = TONE_MAPPING_MODE_NONE;
        const RADIENT_STATUS Status = PrepareHDRTarget(pDevice, Info.Targets, Desc.OutputFormat);
        if (RADIENT_FAILED(Status))
            return Status;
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
        const RADIENT_STATUS Status = CreatePipelineState(pDevice, Desc);
        if (RADIENT_FAILED(Status))
            return Status;
    }
    return PrepareBindings(Info);
}

RADIENT_STATUS RadientTesseraCompositionPass::PrepareHDRTarget(IRenderDevice* pDevice, const RadientFrameRenderTargets& Targets, TEXTURE_FORMAT Format)
{
    if (Format == TEX_FORMAT_UNKNOWN)
        return RADIENT_STATUS_INVALID_ARGUMENT;
    if (m_pComposedColor != nullptr && m_ComposedColorVersion == Targets.GetVersion())
        return RADIENT_STATUS_OK;

    TextureDesc Desc;
    Desc.Name      = "Radient composed HDR color";
    Desc.Type      = RESOURCE_DIM_TEX_2D;
    Desc.Width     = Targets.GetSize().Width;
    Desc.Height    = Targets.GetSize().Height;
    Desc.Format    = Format;
    Desc.BindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;

    RefCntAutoPtr<ITexture> pComposedColor;
    pDevice->CreateTexture(Desc, nullptr, pComposedColor.GetAddressOfEmpty());
    if (pComposedColor == nullptr ||
        pComposedColor->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) == nullptr ||
        pComposedColor->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET) == nullptr)
    {
        return RADIENT_STATUS_FAILED;
    }

    m_pComposedColor       = std::move(pComposedColor);
    m_ComposedColorVersion = Targets.GetVersion();
    return RADIENT_STATUS_OK;
}

ITextureView* RadientTesseraCompositionPass::GetComposedColorSRV() const
{
    return m_pComposedColor != nullptr ? m_pComposedColor->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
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
    if (Desc.ToneMappingMode <= TONE_MAPPING_MODE_NONE && Desc.GridFlags == RADIENT_GRID_FLAG_NONE)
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
    const RadientFrameRenderTargets& Targets = Info.Targets;
    if (m_pSRB == nullptr ||
        m_TargetVersion != Targets.GetVersion() ||
        m_pBoundColorSRV != Info.pColorSRV ||
        m_pBoundSSRSRV != Info.Surface.pSSRSRV ||
        m_pBoundSSAOSRV != Info.Surface.pSSAOSRV)
    {
        RefCntAutoPtr<IShaderResourceBinding> pSRB;
        m_pPSO->CreateShaderResourceBinding(pSRB.GetAddressOfEmpty(), true);
        if (pSRB == nullptr)
            return RADIENT_STATUS_FAILED;

        IShaderResourceVariable* const pColorVar =
            pSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_ColorBuffer");
        if (pColorVar == nullptr)
            return RADIENT_STATUS_INVALID_OPERATION;
        pColorVar->Set(Info.pColorSRV);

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

        m_pSRB           = std::move(pSRB);
        m_TargetVersion  = Targets.GetVersion();
        m_pBoundColorSRV = Info.pColorSRV;
        m_pBoundSSRSRV   = Info.Surface.pSSRSRV;
        m_pBoundSSAOSRV  = Info.Surface.pSSAOSRV;
    }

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

RADIENT_STATUS RadientTesseraCompositionPass::CreatePipelineState(IRenderDevice* pDevice, const PipelineDesc& Desc)
{
    ReleaseBindings();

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

    RefCntAutoPtr<IShader> pVS;
    ShaderCI.Desc       = {"Radient full-screen triangle VS", SHADER_TYPE_VERTEX, true};
    ShaderCI.EntryPoint = "FullScreenTriangleVS";
    ShaderCI.FilePath   = "FullScreenTriangleVS.fx";
    ShaderCI.Macros     = {};
    pDevice->CreateShader(ShaderCI, pVS.GetAddressOfEmpty());

    RefCntAutoPtr<IShader> pPS;
    ShaderCI.Desc       = {"Radient composition PS", SHADER_TYPE_PIXEL, true};
    ShaderCI.EntryPoint = "main";
    ShaderCI.FilePath   = "RadientToneMapping.psh";
    ShaderCI.Macros     = Macros;
    pDevice->CreateShader(ShaderCI, pPS.GetAddressOfEmpty());
    if (pVS == nullptr || pPS == nullptr)
        return RADIENT_STATUS_FAILED;

    const bool                              PostProcessAttribsRequired = Desc.ToneMappingMode > TONE_MAPPING_MODE_NONE || GridEnabled;
    const bool                              FrameAttribsRequired       = PostProcessAttribsRequired || Desc.SSREnabled;
    std::vector<ShaderResourceVariableDesc> Variables;
    Variables.push_back({SHADER_TYPE_PIXEL, "g_ColorBuffer", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE});
    if (Desc.SSAOEnabled)
    {
        Variables.push_back({SHADER_TYPE_PIXEL, "g_SSAO", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE});
    }
    if (Desc.SSREnabled)
    {
        Variables.push_back({SHADER_TYPE_PIXEL, "g_SSR", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE});
        Variables.push_back({SHADER_TYPE_PIXEL, "g_SpecularIBL", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE});
        Variables.push_back({SHADER_TYPE_PIXEL, "g_Normal", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE});
        Variables.push_back({SHADER_TYPE_PIXEL, "g_MaterialData", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE});
        Variables.push_back({SHADER_TYPE_PIXEL, "g_BaseColor", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE});
        Variables.push_back({SHADER_TYPE_PIXEL, "g_PreintegratedGGX", SHADER_RESOURCE_VARIABLE_TYPE_STATIC});
    }
    if (GridEnabled)
    {
        Variables.push_back({SHADER_TYPE_PIXEL, "g_GridDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU});
    }
    if (PostProcessAttribsRequired)
    {
        Variables.push_back({SHADER_TYPE_PIXEL, "cbRadientPostProcessAttribs", SHADER_RESOURCE_VARIABLE_TYPE_STATIC});
    }
    if (FrameAttribsRequired)
    {
        Variables.push_back({SHADER_TYPE_PIXEL, "cbFrameAttribs", SHADER_RESOURCE_VARIABLE_TYPE_STATIC});
    }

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
    PSOCI.PSODesc.ResourceLayout.Variables                   = Variables.data();
    PSOCI.PSODesc.ResourceLayout.NumVariables                = static_cast<Uint32>(Variables.size());
    PSOCI.PSODesc.ResourceLayout.ImmutableSamplers           = Desc.SSREnabled ? &PreintegratedGGXSampler : nullptr;
    PSOCI.PSODesc.ResourceLayout.NumImmutableSamplers        = Desc.SSREnabled ? 1u : 0u;
    PSOCI.GraphicsPipeline.NumRenderTargets                  = 1;
    PSOCI.GraphicsPipeline.RTVFormats[0]                     = Desc.OutputFormat;
    PSOCI.GraphicsPipeline.PrimitiveTopology                 = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    PSOCI.GraphicsPipeline.RasterizerDesc.CullMode           = CULL_MODE_NONE;
    PSOCI.GraphicsPipeline.DepthStencilDesc.DepthEnable      = False;
    PSOCI.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = False;
    PSOCI.pVS                                                = pVS;
    PSOCI.pPS                                                = pPS;
    RefCntAutoPtr<IPipelineState> pPSO;
    pDevice->CreateGraphicsPipelineState(PSOCI, pPSO.GetAddressOfEmpty());
    if (pPSO == nullptr)
        return RADIENT_STATUS_FAILED;

    if (FrameAttribsRequired)
    {
        IShaderResourceVariable* const pFrameAttribsVar =
            pPSO->GetStaticVariableByName(SHADER_TYPE_PIXEL, "cbFrameAttribs");
        if (pFrameAttribsVar == nullptr)
            return RADIENT_STATUS_INVALID_OPERATION;
        pFrameAttribsVar->Set(Desc.pFrameAttribsCB);
    }

    if (PostProcessAttribsRequired)
    {
        IShaderResourceVariable* const pPostProcessAttribsVar =
            pPSO->GetStaticVariableByName(SHADER_TYPE_PIXEL, "cbRadientPostProcessAttribs");
        if (pPostProcessAttribsVar == nullptr || m_pPostProcessAttribsCB == nullptr)
            return RADIENT_STATUS_INVALID_OPERATION;
        pPostProcessAttribsVar->Set(m_pPostProcessAttribsCB);
    }

    if (Desc.SSREnabled)
    {
        IShaderResourceVariable* const pPreintegratedGGXVar =
            pPSO->GetStaticVariableByName(SHADER_TYPE_PIXEL, "g_PreintegratedGGX");
        if (pPreintegratedGGXVar == nullptr || Desc.pPreintegratedGGXSRV == nullptr)
            return RADIENT_STATUS_INVALID_OPERATION;
        pPreintegratedGGXVar->Set(Desc.pPreintegratedGGXSRV);
    }

    m_pPSO     = std::move(pPSO);
    m_Pipeline = Desc;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientTesseraCompositionPass::Execute(IDeviceContext* pContext, const RadientFrameRenderTargets& Targets, ITextureView* pColorSRV) const
{
    if (pContext == nullptr)
        return RADIENT_STATUS_OK;

    if (m_pPSO == nullptr || m_pSRB == nullptr ||
        m_TargetVersion != Targets.GetVersion() || m_pBoundColorSRV != pColorSRV)
    {
        return RADIENT_STATUS_OUT_OF_DATE;
    }

    ITextureView* pOutputRTV = m_Output == Output::Final ?
        Targets.GetOutputColorRTV() :
        m_pComposedColor->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    if (pOutputRTV == nullptr)
        return RADIENT_STATUS_OUT_OF_DATE;

    pContext->SetRenderTargets(1, &pOutputRTV, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->SetPipelineState(m_pPSO);
    pContext->CommitShaderResources(m_pSRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->Draw(DrawAttribs{3, DRAW_FLAG_VERIFY_ALL});
    return RADIENT_STATUS_OK;
}

} // namespace Diligent
