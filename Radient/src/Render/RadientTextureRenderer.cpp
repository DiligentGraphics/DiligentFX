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

#include "Render/RadientTextureRenderer.hpp"
#include "Assets/RadientTextureAssetManager.hpp"

#include "Utilities/interface/DiligentFXShaderSourceStreamFactory.hpp"
#include "CommonlyUsedStates.h"
#include "GraphicsAccessories.hpp"
#include "GraphicsUtilities.h"
#include "MapHelper.hpp"

#include <algorithm>
#include <utility>

namespace Diligent
{

namespace
{

// Matches cbRenderTextureAttribs in RenderTexture.psh.
struct alignas(16) TextureAttribs
{
    float4 UVScaleBias;
    float2 FitScale;
    float2 FitBias;
    float  TextureSlice;
    Uint32 MipLevelCount;
    Uint32 Swizzle;
    Uint32 CoversEntireSlice;
};
static_assert(sizeof(TextureAttribs) == 48, "Unexpected texture preview uniform layout");

// Pack one selector per byte. The shader uses indices 0..3 for RGBA and
// 4 and 5 for the constants zero and one.
Uint32 PackSwizzle(const RadientTextureComponentMapping& Mapping)
{
    const auto Index = [](RADIENT_TEXTURE_COMPONENT_SWIZZLE Component, Uint32 Identity) -> Uint32 {
        switch (Component)
        {
            case RADIENT_TEXTURE_COMPONENT_SWIZZLE_IDENTITY: return Identity;
            case RADIENT_TEXTURE_COMPONENT_SWIZZLE_ZERO:     return 4;
            case RADIENT_TEXTURE_COMPONENT_SWIZZLE_ONE:      return 5;
            default:                                         return Component - RADIENT_TEXTURE_COMPONENT_SWIZZLE_R;
        }
    };
    return Index(Mapping.R, 0) | (Index(Mapping.G, 1) << 8) |
        (Index(Mapping.B, 2) << 16) | (Index(Mapping.A, 3) << 24);
}

} // namespace

RadientTextureRenderer::RadientTextureRenderer(IRenderDevice* pDevice, IRenderStateCache* pStateCache) :
    m_Device{pDevice, pStateCache}
{
}

RADIENT_STATUS RadientTextureRenderer::PreparePipeline(Pipeline& Pass, bool AsyncCompile)
{
    if (Pass.Ready)
        return RADIENT_STATUS_OK;

    if (!Pass.pPSO)
    {
        ShaderCreateInfo ShaderCI;
        ShaderCI.SourceLanguage             = SHADER_SOURCE_LANGUAGE_HLSL;
        ShaderCI.pShaderSourceStreamFactory = &DiligentFXShaderSourceStreamFactory::GetInstance();
        if (AsyncCompile && m_Device.GetDeviceInfo().Features.AsyncShaderCompilation)
        {
            ShaderCI.CompileFlags |= SHADER_COMPILE_FLAG_ASYNCHRONOUS;
        }

        ShaderCI.Desc                    = {"Radient texture preview VS", SHADER_TYPE_VERTEX, true};
        ShaderCI.FilePath                = "FullScreenTriangleVS.fx";
        ShaderCI.EntryPoint              = "FullScreenTriangleVS";
        const RefCntAutoPtr<IShader> pVS = m_Device.CreateShader(ShaderCI);

        ShaderCI.Desc                    = {"Radient texture preview PS", SHADER_TYPE_PIXEL, true};
        ShaderCI.FilePath                = "RenderTexture.psh";
        ShaderCI.EntryPoint              = "main";
        const RefCntAutoPtr<IShader> pPS = m_Device.CreateShader(ShaderCI);
        if (!pVS || !pPS)
            return RADIENT_STATUS_FAILED;

        const ShaderResourceVariableDesc Variables[] = {
            {SHADER_TYPE_PIXEL, "cbRenderTextureAttribs", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE},
            {SHADER_TYPE_PIXEL, "g_Texture", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
        };
        const ImmutableSamplerDesc      Sampler{SHADER_TYPE_PIXEL, "g_Texture", Sam_LinearClamp};
        GraphicsPipelineStateCreateInfo CI;
        CI.PSODesc.Name                                       = "Radient texture preview";
        CI.PSODesc.ResourceLayout.Variables                   = Variables;
        CI.PSODesc.ResourceLayout.NumVariables                = _countof(Variables);
        CI.PSODesc.ResourceLayout.ImmutableSamplers           = &Sampler;
        CI.PSODesc.ResourceLayout.NumImmutableSamplers        = 1;
        CI.GraphicsPipeline.NumRenderTargets                  = 1;
        CI.GraphicsPipeline.RTVFormats[0]                     = Pass.Format;
        CI.GraphicsPipeline.SmplDesc.Count                    = Pass.SampleCount;
        CI.GraphicsPipeline.PrimitiveTopology                 = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        CI.GraphicsPipeline.RasterizerDesc.CullMode           = CULL_MODE_NONE;
        CI.GraphicsPipeline.DepthStencilDesc.DepthEnable      = False;
        CI.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = False;
        CI.pVS                                                = pVS;
        CI.pPS                                                = pPS;
        if (ShaderCI.CompileFlags & SHADER_COMPILE_FLAG_ASYNCHRONOUS)
        {
            CI.Flags |= PSO_CREATE_FLAG_ASYNCHRONOUS;
        }
        Pass.pPSO = m_Device.CreateGraphicsPipelineState(CI);
        if (!Pass.pPSO)
            return RADIENT_STATUS_FAILED;
    }

    const PIPELINE_STATE_STATUS Status = Pass.pPSO->GetStatus();
    if (Status == PIPELINE_STATE_STATUS_COMPILING || Status == PIPELINE_STATE_STATUS_UNINITIALIZED)
        return RADIENT_STATUS_PENDING;
    if (Status != PIPELINE_STATE_STATUS_READY)
        return RADIENT_STATUS_FAILED;

    Pass.Ready = true;
    return RADIENT_STATUS_OK;
}

RADIENT_STATUS RadientTextureRenderer::Render(IDeviceContext*                    pContext,
                                              const RadientRenderTextureAttribs& Attribs,
                                              bool                               AsyncCompile)
{
    IRadientRenderTarget& Target = *Attribs.pRenderTarget;
    RadientExtent2D       Size;
    Target.GetSize(Size);
    if (Size.Width == 0 || Size.Height == 0)
        return RADIENT_STATUS_OUT_OF_DATE;

    RadientRect Rect = Attribs.DstRect;
    if (Rect.X == 0 && Rect.Y == 0 && Rect.Width == 0 && Rect.Height == 0)
        Rect = {0, 0, Size.Width, Size.Height};
    if (Rect.Width == 0 || Rect.Height == 0 ||
        Uint64{Rect.X} + Rect.Width > Size.Width || Uint64{Rect.Y} + Rect.Height > Size.Height)
        return RADIENT_STATUS_INVALID_ARGUMENT;

    const RADIENT_STATUS TextureStatus = RadientTextureAssetManager::GetGPUResourceStatus(Attribs.pTexture);
    if (TextureStatus != RADIENT_STATUS_OK)
        return TextureStatus;

    // An atlas can grow between draws. Always resolve the current backing view.
    ITextureView* const pSRV = RadientTextureAssetManager::GetTextureSRV(
        Attribs.pTexture, Attribs.IsSRGB ? RadientTextureViewType::SRGB : RadientTextureViewType::Linear);
    RadientTextureSamplingInfo Info;
    if (!pSRV || !RadientTextureAssetManager::GetTextureSamplingInfo(Attribs.pTexture, Info))
        return RADIENT_STATUS_FAILED;

    // Standalone 2D images use a one-slice array. Only an atlas may expose
    // multiple slices, in which case the allocation selects the slice.
    const TextureViewDesc& View = pSRV->GetDesc();
    if (View.TextureDim != RESOURCE_DIM_TEX_2D_ARRAY ||
        (View.NumArraySlices > 1 && RadientTextureAssetManager::GetTextureBindingIdentity(Attribs.pTexture).StandaloneResourceId != 0) ||
        !m_Device.GetTextureFormatInfoExt(View.Format).Filterable)
        return RADIENT_STATUS_UNSUPPORTED;

    const RadientRenderTargetDesc& Desc    = Target.GetDesc();
    const TEXTURE_FORMAT           Format  = Desc.pColorRTV ? Desc.pColorRTV->GetDesc().Format : Desc.pSwapChain->GetDesc().ColorBufferFormat;
    const Uint8                    Samples = Desc.pColorRTV ? static_cast<Uint8>(Desc.pColorRTV->GetTexture()->GetDesc().SampleCount) : 1;
    const COMPONENT_TYPE           Type    = GetTextureFormatAttribs(Format).ComponentType;
    if (Type != COMPONENT_TYPE_UNORM && Type != COMPONENT_TYPE_UNORM_SRGB && Type != COMPONENT_TYPE_FLOAT)
        return RADIENT_STATUS_UNSUPPORTED;
    if (Desc.pColorRTV && Desc.pColorRTV->GetTexture() == pSRV->GetTexture())
        return RADIENT_STATUS_INVALID_ARGUMENT;

    auto It = std::find_if(m_Pipelines.begin(), m_Pipelines.end(), [Format, Samples](const Pipeline& Pass) {
        return Pass.Format == Format && Pass.SampleCount == Samples;
    });
    if (It == m_Pipelines.end())
    {
        m_Pipelines.push_back({Format, Samples, false, {}});
        It = m_Pipelines.end() - 1;
    }
    Pipeline&            Pass   = *It;
    const RADIENT_STATUS Status = PreparePipeline(Pass, AsyncCompile);
    if (Status != RADIENT_STATUS_OK)
        return Status;

    // All target formats and sample counts use the same resource layout.
    // Whichever pipeline finishes compiling first can initialize the shared SRB.
    if (!m_pSRB)
    {
        RefCntAutoPtr<IShaderResourceBinding> pSRB;
        Pass.pPSO->CreateShaderResourceBinding(&pSRB);
        if (!pSRB)
            return RADIENT_STATUS_FAILED;

        IShaderResourceVariable* const pCB      = pSRB->GetVariableByName(SHADER_TYPE_PIXEL, "cbRenderTextureAttribs");
        IShaderResourceVariable* const pTexture = pSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_Texture");
        if (!pCB || !pTexture)
            return RADIENT_STATUS_FAILED;

        if (!m_pAttribsCB)
        {
            CreateUniformBuffer(m_Device, sizeof(TextureAttribs), "Radient texture preview attributes",
                                m_pAttribsCB.GetAddressOfEmpty(), USAGE_DYNAMIC);
            if (!m_pAttribsCB)
                return RADIENT_STATUS_FAILED;
        }
        pCB->Set(m_pAttribsCB);

        m_pSRB        = std::move(pSRB);
        m_pTextureVar = pTexture;
    }
    VERIFY_EXPR(Pass.pPSO->GetResourceSignature(0)->IsCompatibleWith(m_pSRB->GetPipelineResourceSignature()));

    {
        MapHelper<TextureAttribs> Data{pContext, m_pAttribsCB, MAP_WRITE, MAP_FLAG_DISCARD};
        if (!Data)
            return RADIENT_STATUS_FAILED;

        float2 FitScale{1.f, 1.f};
        float2 FitBias{0.f, 0.f};
        if (Attribs.PreserveAspectRatio)
        {
            // Snap a fitted dimension of one pixel or less to a single pixel center.
            // For even extents, shift half a pixel left or up. In the shader's
            // [-1, 1] image coordinates, half a pixel spans one unit in this case.
            if (Uint64{Rect.Height} * Info.Width <= Info.Height)
            {
                FitScale.x = static_cast<float>(Rect.Width);
                FitBias.x  = Rect.Width % 2 == 0 ? 1.f : 0.f;
            }
            else if (Uint64{Rect.Width} * Info.Height <= Info.Width)
            {
                FitScale.y = static_cast<float>(Rect.Height);
                FitBias.y  = Rect.Height % 2 == 0 ? -1.f : 0.f;
            }
            else
            {
                const float ScaleX = static_cast<float>(Rect.Width) / Info.Width;
                const float ScaleY = static_cast<float>(Rect.Height) / Info.Height;
                FitScale           = {std::max(ScaleX / ScaleY, 1.f), std::max(ScaleY / ScaleX, 1.f)};
            }
        }

        Data->UVScaleBias       = Info.UVScaleBias;
        Data->FitScale          = FitScale;
        Data->FitBias           = FitBias;
        Data->TextureSlice      = Info.TextureSlice;
        Data->MipLevelCount     = Info.MipLevels;
        Data->Swizzle           = PackSwizzle(Attribs.Swizzle);
        Data->CoversEntireSlice = Info.CoversEntireSlice ? 1u : 0u;
    }

    // Delay swap chain acquisition until the texture and pipeline are ready.
    ITextureView* pRTV = Target.GetColorRTV();
    if (pRTV == nullptr)
        return RADIENT_STATUS_OUT_OF_DATE;

    const Viewport VP{
        static_cast<float>(Rect.X),
        static_cast<float>(Rect.Y),
        static_cast<float>(Rect.Width),
        static_cast<float>(Rect.Height),
    };
    pContext->SetRenderTargets(1, &pRTV, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->SetViewports(1, &VP, Size.Width, Size.Height);
    pContext->SetPipelineState(Pass.pPSO);
    m_pTextureVar->Set(pSRV);
    pContext->CommitShaderResources(m_pSRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->Draw({3, DRAW_FLAG_VERIFY_ALL});
    // Avoid retaining the source texture between draws.
    m_pTextureVar->Set(nullptr);
    return RADIENT_STATUS_OK;
}

} // namespace Diligent
