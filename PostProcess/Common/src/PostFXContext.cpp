/*
 *  Copyright 2024-2026 Diligent Graphics LLC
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

#include "PostFXContext.hpp"

#include "CommonlyUsedStates.h"
#include "GraphicsTypesX.hpp"
#include "GraphicsUtilities.h"
#include "MapHelper.hpp"
#include "RenderStateCache.hpp"
#include "ScopedDebugGroup.hpp"
#include "ShaderMacroHelper.hpp"

namespace Diligent
{

namespace HLSL
{

#include "Shaders/Common/public/BasicStructures.fxh"

}

namespace NoiseBuffers
{

#include "SamplerBlueNoiseErrorDistribution_128x128_OptimizedFor_2d2d2d2d_1spp.cpp"

}

namespace HLSL
{

static constexpr char ScreenTriangleVS[] = R"(
struct VSOutput
{
    float4 Position : SV_POSITION;
    float2 Texcoord : TEXCOORD;
};

void main(uint VertexId : SV_VertexID, out VSOutput VSOut)
{
    float2 PosXY[3];
    PosXY[0] = float2(-1.0, -1.0);
    PosXY[1] = float2(-1.0, +3.0);
    PosXY[2] = float2(+3.0, -1.0);

    float2 f2XY = PosXY[VertexId % 3u];

    VSOut.Texcoord = float2(0.5, 0.5) + float2(0.5, -0.5) * f2XY;
    VSOut.Position = float4(f2XY, 0.0, 1.0);
}
)";

static constexpr char CopyTexturePS[] = R"(
struct PSInput
{
    float4 Position : SV_POSITION;
    float2 Texcoord : TEXCOORD;
};

Texture2D    g_Texture;
SamplerState g_Texture_sampler;

float4 main(in PSInput PSIn) : SV_Target
{
    return g_Texture.Sample(g_Texture_sampler, PSIn.Texcoord);
}
)";

} // namespace HLSL

namespace GLSL
{

static constexpr char ScreenTriangleVS[] = R"(
out vec2 VSOut_Texcoord;

#ifndef GL_ES
out gl_PerVertex
{
    vec4 gl_Position;
};
#endif

void main()
{
    vec2 PosXY[3];
    PosXY[0] = vec2(-1.0, -1.0);
    PosXY[1] = vec2(-1.0, +3.0);
    PosXY[2] = vec2(+3.0, -1.0);

    vec2 f2XY = PosXY[gl_VertexID % 3];

    VSOut_Texcoord = vec2(0.5,0.5) + vec2(0.5,0.5) * f2XY;
    gl_Position = vec4(f2XY, -1.0, 1.0);
}
)";

static constexpr char CopyTexturePS[] = R"(
uniform sampler2D g_Texture;

in vec2 VSOut_Texcoord;

layout(location = 0) out vec4 PSOut_Color;

void main()
{
    PSOut_Color = texture(g_Texture, VSOut_Texcoord);
}
)";

} // namespace GLSL


PostFXContext::PostFXContext(IRenderDevice* pDevice, const CreateInfo& CI) :
    m_TextureCache{pDevice},
    m_MipChainCache{pDevice},
    m_Settings{CI}
{
    DEV_CHECK_ERR(pDevice != nullptr, "pDevice must not be null");
    const RenderDeviceInfo& DeviceInfo = pDevice->GetDeviceInfo();

    m_SupportedFeatures.TransitionSubresources  = DeviceInfo.Type == RENDER_DEVICE_TYPE_D3D12 || DeviceInfo.Type == RENDER_DEVICE_TYPE_VULKAN;
    m_SupportedFeatures.TextureSubresourceViews = DeviceInfo.Features.TextureSubresourceViews;
    m_SupportedFeatures.CopyDepthToColor        = DeviceInfo.IsD3DDevice();
    m_SupportedFeatures.ShaderBaseVertexOffset  = !DeviceInfo.IsD3DDevice();

    bool IsGL = DeviceInfo.IsGLDevice();

    {
        ShaderCreateInfo ShaderCI;
        ShaderCI.SourceLanguage = IsGL ? SHADER_SOURCE_LANGUAGE_GLSL : SHADER_SOURCE_LANGUAGE_HLSL;
        ShaderCI.Desc           = {"CopyTextureVS", SHADER_TYPE_VERTEX, /*UseCombinedTextureSamplers = */ true};
        ShaderCI.Source         = IsGL ? GLSL::ScreenTriangleVS : HLSL::ScreenTriangleVS;

        m_pVSCopyTexture = RenderDeviceWithCache<false>{pDevice, nullptr}.CreateShader(ShaderCI);
    }

    {
        ShaderCreateInfo ShaderCI;
        ShaderCI.SourceLanguage = IsGL ? SHADER_SOURCE_LANGUAGE_GLSL : SHADER_SOURCE_LANGUAGE_HLSL;
        ShaderCI.Desc           = {"CopyTexturePS", SHADER_TYPE_PIXEL, /*UseCombinedTextureSamplers = */ true};
        ShaderCI.Source         = IsGL ? GLSL::CopyTexturePS : HLSL::CopyTexturePS;

        m_pPSCopyTexture = RenderDeviceWithCache<false>{pDevice, nullptr}.CreateShader(ShaderCI);
    }
}

PostFXContext::~PostFXContext() = default;

void PostFXContext::PrepareBlueNoiseResources(IRenderDevice* pDevice)
{
    RenderDeviceWithCache_N Device{pDevice};
    {
        TextureDesc Desc;
        Desc.Name      = "PostFXContext::SobolBuffer";
        Desc.Type      = RESOURCE_DIM_TEX_2D; // We use RESOURCE_DIM_TEX_2D, because WebGL doesn't support glTexStorage1D()
        Desc.Width     = 256;
        Desc.Height    = 1;
        Desc.Format    = TEX_FORMAT_R8_UINT;
        Desc.MipLevels = 1;
        Desc.BindFlags = BIND_SHADER_RESOURCE;

        TextureSubResData SubResData;
        SubResData.pData  = NoiseBuffers::Sobol_256d;
        SubResData.Stride = Desc.Width;

        TextureData Data;
        Data.pContext        = nullptr;
        Data.NumSubresources = 1;
        Data.pSubResources   = &SubResData;
        m_Resources.Insert(RESOURCE_IDENTIFIER_SOBOL_BUFFER, Device.CreateTexture(Desc, &Data));
    }

    {
        TextureDesc Desc;
        Desc.Name      = "PostFXContext::ScramblingTileBuffer";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Width     = 128 * 4;
        Desc.Height    = 128 * 2;
        Desc.Format    = TEX_FORMAT_R8_UINT;
        Desc.MipLevels = 1;
        Desc.BindFlags = BIND_SHADER_RESOURCE;

        TextureSubResData SubResData;
        SubResData.pData  = NoiseBuffers::ScramblingTile;
        SubResData.Stride = Desc.Width;

        TextureData Data;
        Data.pContext        = nullptr;
        Data.NumSubresources = 1;
        Data.pSubResources   = &SubResData;
        m_Resources.Insert(RESOURCE_IDENTIFIER_SCRAMBLING_TILE_BUFFER, Device.CreateTexture(Desc, &Data));
    }

    if (!m_SupportedFeatures.ShaderBaseVertexOffset)
    {
        BufferDesc Desc;
        Desc.Name           = "PostFXContext::IndexBufferIntermediate";
        Desc.BindFlags      = BIND_INDEX_BUFFER;
        Desc.Size           = 3 * sizeof(Uint32);
        Desc.CPUAccessFlags = CPU_ACCESS_WRITE;
        Desc.Usage          = USAGE_DYNAMIC;
        m_Resources.Insert(RESOURCE_IDENTIFIER_INDEX_BUFFER_INTERMEDIATE, Device.CreateBuffer(Desc, nullptr));
    }
}

void PostFXContext::PrepareResources(IRenderDevice* pDevice, const FrameDesc& Desc, FEATURE_FLAGS FeatureFlags, RESOURCE_FLAGS RequiredResources)
{
    m_DepthPyramidBuilder.Invalidate();
    const bool Resized = m_FrameDesc.Width != Desc.Width || m_FrameDesc.Height != Desc.Height;
    m_FrameDesc        = Desc;
    if (!Resized && m_FeatureFlags == FeatureFlags && m_RequiredResources == RequiredResources)
        return;

    if (Resized)
    {
        m_TextureCache.Clear();
        m_MipChainCache.Clear();
    }

    m_FeatureFlags      = FeatureFlags;
    m_RequiredResources = RequiredResources;
    m_PSOsReady         = false;
    m_ValidResources    = RESOURCE_NONE;

    // Skipped passes and inactive variants can otherwise retain obsolete inputs.
    for (auto& Entry : m_RenderTech)
    {
        Entry.second.SRB.Release();
    }

    // The noise tables are reused across resolutions.
    if ((RequiredResources & RESOURCE_BLUE_NOISE) && !m_Resources[RESOURCE_IDENTIFIER_SOBOL_BUFFER])
    {
        PrepareBlueNoiseResources(pDevice);
    }

    RenderDeviceWithCache_N Device{pDevice};
    const auto              PrepareTexture = [&](RESOURCE_FLAGS Resource, RESOURCE_IDENTIFIER Id, const char* Name, TEXTURE_FORMAT Format, Uint32 Width, Uint32 Height) {
        if (!(RequiredResources & Resource))
        {
            m_Resources[Id].Release();
            return;
        }

        // Preserve depth history when another effect changes its requirements.
        if (m_Resources[Id])
        {
            const TextureDesc& Existing = m_Resources[Id].AsTexture()->GetDesc();
            if (Existing.Width == Width && Existing.Height == Height && Existing.Format == Format)
                return;
        }

        TextureDesc TexDesc{Name, RESOURCE_DIM_TEX_2D, Width, Height, 1, Format};
        TexDesc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
        m_Resources.Insert(Id, Device.CreateTexture(TexDesc));
    };

    const TEXTURE_FORMAT DepthFormat = (FeatureFlags & FEATURE_FLAG_HALF_PRECISION_DEPTH) ? TEX_FORMAT_R16_UNORM : TEX_FORMAT_R32_FLOAT;
    PrepareTexture(RESOURCE_BLUE_NOISE, RESOURCE_IDENTIFIER_BLUE_NOISE_TEXTURE_XY, "PostFXContext::BlueNoiseTextureXY", TEX_FORMAT_RG8_UNORM, 128, 128);
    PrepareTexture(RESOURCE_BLUE_NOISE, RESOURCE_IDENTIFIER_BLUE_NOISE_TEXTURE_ZW, "PostFXContext::BlueNoiseTextureZW", TEX_FORMAT_RG8_UNORM, 128, 128);
    PrepareTexture(RESOURCE_REPROJECTED_DEPTH, RESOURCE_IDENTIFIER_REPROJECTED_DEPTH, "PostFXContext::ReprojectedDepth", DepthFormat, Desc.Width, Desc.Height);
    PrepareTexture(RESOURCE_PREVIOUS_DEPTH, RESOURCE_IDENTIFIER_PREVIOUS_DEPTH, "PostFXContext::PreviousDepth", DepthFormat, Desc.Width, Desc.Height);
    PrepareTexture(RESOURCE_CLOSEST_MOTION, RESOURCE_IDENTIFIER_CLOSEST_MOTION, "PostFXContext::ClosestMotion", TEX_FORMAT_RG16_FLOAT, Desc.Width, Desc.Height);
}

void PostFXContext::Execute(const RenderAttributes& RenderAttribs)
{
    BeginFrame(RenderAttribs);
    EnsureResources(RenderAttribs, m_RequiredResources);
}

void PostFXContext::BeginFrame(const RenderAttributes& RenderAttribs)
{
    DEV_CHECK_ERR(RenderAttribs.pDevice != nullptr, "RenderAttribs.pDevice must not be null");
    DEV_CHECK_ERR(RenderAttribs.pDeviceContext != nullptr, "RenderAttribs.pDeviceContext must not be null");

    m_ValidResources = RESOURCE_NONE;
    m_DepthPyramidBuilder.Invalidate();
    if (RenderAttribs.pCameraAttribsCB == nullptr)
    {
        DEV_CHECK_ERR(RenderAttribs.pCurrCamera != nullptr, "RenderAttribs.pCurrCamera must not be null");
        DEV_CHECK_ERR(RenderAttribs.pPrevCamera != nullptr, "RenderAttribs.pPrevCamera must not be null");

        if (!m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER])
        {
            RefCntAutoPtr<IBuffer> pBuffer;
            CreateUniformBuffer(RenderAttribs.pDevice, 2 * sizeof(HLSL::CameraAttribs), "PostFXContext::CameraAttibsConstantBuffer", &pBuffer);
            m_Resources.Insert(RESOURCE_IDENTIFIER_CONSTANT_BUFFER, pBuffer);
        }

        if (MapHelper<HLSL::CameraAttribs> CameraAttibs{RenderAttribs.pDeviceContext, m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER], MAP_WRITE, MAP_FLAG_DISCARD})
        {
            CameraAttibs[0] = *RenderAttribs.pCurrCamera;
            CameraAttibs[1] = *RenderAttribs.pPrevCamera;
        }
    }
    else
    {
        m_Resources.Insert(RESOURCE_IDENTIFIER_CONSTANT_BUFFER, RenderAttribs.pCameraAttribsCB);
    }

    m_PSOsReady = PrepareShadersAndPSO(RenderAttribs, m_FeatureFlags);
}

void PostFXContext::EnsureResources(const RenderAttributes& RenderAttribs, RESOURCE_FLAGS Resources)
{
    DEV_CHECK_ERR((Resources & ~m_RequiredResources) == 0, "Resources must be requested in PrepareResources()");
    Resources &= ~m_ValidResources;
    if (!m_PSOsReady || Resources == RESOURCE_NONE)
        return;

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "PreparePostFX"};
    if (Resources & RESOURCE_BLUE_NOISE)
    {
        ComputeBlueNoiseTexture(RenderAttribs);
        m_ValidResources |= RESOURCE_BLUE_NOISE;
    }
    if (Resources & (RESOURCE_REPROJECTED_DEPTH | RESOURCE_DEPTH_PYRAMID))
    {
        IDeviceContext* const pContext  = RenderAttribs.pDeviceContext;
        ITextureView* const   pDepthSRV = RenderAttribs.pCurrDepthBufferSRV;
        DEV_CHECK_ERR(pDepthSRV != nullptr, "Reprojection and depth pyramid initialization require current depth");

        const auto Reproject = [&](ITextureView* pMipZeroRTV) {
            ComputeReprojectedDepth(pContext, pDepthSRV, pMipZeroRTV);
            m_ValidResources |= RESOURCE_REPROJECTED_DEPTH;
        };
        if ((Resources & RESOURCE_DEPTH_PYRAMID) == 0)
        {
            Reproject(nullptr);
        }
        else if (Resources & RESOURCE_REPROJECTED_DEPTH)
        {
            m_DepthPyramidBuilder.PrepareMipZero(*this, pContext, pDepthSRV, Reproject);
        }
        else
        {
            m_DepthPyramidBuilder.PrepareMipZero(*this, pContext, pDepthSRV);
        }
    }
    if ((Resources & RESOURCE_CLOSEST_MOTION) && RenderAttribs.pMotionVectorsSRV != nullptr)
    {
        DEV_CHECK_ERR(RenderAttribs.pCurrDepthBufferSRV != nullptr, "Closest motion requires current depth");
        ComputeClosestMotion(RenderAttribs.pDeviceContext, RenderAttribs.pCurrDepthBufferSRV, RenderAttribs.pMotionVectorsSRV);
        m_ValidResources |= RESOURCE_CLOSEST_MOTION;
    }
    if ((Resources & RESOURCE_PREVIOUS_DEPTH) && RenderAttribs.pPrevDepthBufferSRV != nullptr)
    {
        StoreDepthHistory(RenderAttribs.pDeviceContext, RenderAttribs.pPrevDepthBufferSRV);
    }
}

void PostFXContext::InvalidateResources(RESOURCE_FLAGS Resources)
{
    m_ValidResources &= ~Resources;
    if (Resources & (RESOURCE_REPROJECTED_DEPTH | RESOURCE_CLOSEST_MOTION | RESOURCE_DEPTH_PYRAMID))
    {
        m_DepthPyramidBuilder.Invalidate();
    }
}

bool PostFXContext::IsPSOsReady() const
{
    return m_PSOsReady;
}

SHADER_COMPILE_FLAGS PostFXContext::GetShaderCompileFlags(bool CompileAsynchronously) const
{
    SHADER_COMPILE_FLAGS Flags = SHADER_COMPILE_FLAG_NONE;
    if (m_Settings.PackMatrixRowMajor)
        Flags |= SHADER_COMPILE_FLAG_PACK_MATRIX_ROW_MAJOR;
    if (CompileAsynchronously)
        Flags |= SHADER_COMPILE_FLAG_ASYNCHRONOUS;
    return Flags;
}

float PostFXContext::GetTransitionAlpha(float ElapsedTime) const
{
    if (m_Settings.TransitionDuration <= 0.0f)
        return 1.0f;

    return std::min(std::max(ElapsedTime / m_Settings.TransitionDuration, 0.0f), 1.0f);
}

ITextureView* PostFXContext::Get2DBlueNoiseSRV(BLUE_NOISE_DIMENSION Dimension) const
{
    return m_Resources[RESOURCE_IDENTIFIER_BLUE_NOISE_TEXTURE_XY + Dimension].GetTextureSRV();
}

IBuffer* PostFXContext::GetCameraAttribsCB() const
{
    return m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER];
}

void PostFXContext::ClearRenderTarget(const TextureOperationAttribs& Attribs, ITexture* pTexture, float ClearColor[])
{
    ITextureView* pRTV = pTexture->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    Attribs.pDeviceContext->SetRenderTargets(1, &pRTV, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Attribs.pDeviceContext->ClearRenderTarget(pRTV, ClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Attribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
}

void PostFXContext::CopyTextureDepth(const TextureOperationAttribs& Attribs, ITextureView* pSRV, ITextureView* pRTV)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COPY_DEPTH, FEATURE_FLAG_NONE, pRTV->GetDesc().Format);
    if (!RenderTech.IsInitializedPSO())
    {
        PipelineResourceLayoutDescX ResourceLayout;
        ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_Texture", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU);
        ResourceLayout.AddImmutableSampler(SHADER_TYPE_PIXEL, "g_Texture", Sam_PointClamp);

        RenderTech.InitializePSO(Attribs.pDevice,
                                 nullptr, "PostFXContext::CopyTextureDepth",
                                 m_pVSCopyTexture, m_pPSCopyTexture, ResourceLayout,
                                 {
                                     pRTV->GetDesc().Format,
                                 },
                                 TEX_FORMAT_UNKNOWN,
                                 DSS_DisableDepth, BS_Default, false);
    }

    if (!RenderTech.IsInitializedSRB())
    {
        RenderTech.InitializeSRB();
    }

    ShaderResourceVariableX TextureSV{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_Texture"};
    TextureSV.Set(pSRV);

    Attribs.pDeviceContext->SetRenderTargets(1, &pRTV, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Attribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    Attribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Attribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    Attribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);

    // The last copy may be a downsampled depth texture that is no longer needed.
    TextureSV.Set(nullptr);
}

void PostFXContext::CopyTextureColor(const TextureOperationAttribs& Attribs, ITextureView* pSRV, ITextureView* pRTV)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COPY_COLOR, FEATURE_FLAG_NONE, pRTV->GetDesc().Format);
    if (!RenderTech.IsInitializedPSO())
    {
        PipelineResourceLayoutDescX ResourceLayout;
        ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_Texture", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC);
        ResourceLayout.AddImmutableSampler(SHADER_TYPE_PIXEL, "g_Texture", Sam_LinearClamp);

        RenderTech.InitializePSO(Attribs.pDevice,
                                 nullptr, "PostFXContext::CopyTextureColor",
                                 m_pVSCopyTexture, m_pPSCopyTexture, ResourceLayout,
                                 {
                                     pRTV->GetDesc().Format,
                                 },
                                 TEX_FORMAT_UNKNOWN,
                                 DSS_DisableDepth, BS_Default, false);
    }

    if (!RenderTech.IsInitializedSRB())
    {
        RenderTech.InitializeSRB();
    }

    ShaderResourceVariableX TextureSV{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_Texture"};
    TextureSV.Set(pSRV);

    Attribs.pDeviceContext->SetRenderTargets(1, &pRTV, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Attribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    Attribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Attribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    Attribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);

    // A fallback copy may run only once. Avoid retaining its source in the cached SRB.
    TextureSV.Set(nullptr);
}

bool PostFXContext::PrepareShadersAndPSO(const RenderAttributes& RenderAttribs, FEATURE_FLAGS FeatureFlags)
{
    bool AllPSOsReady = true;

    const SHADER_COMPILE_FLAGS ShaderFlags = GetShaderCompileFlags(m_Settings.EnableAsyncCreation);
    const PSO_CREATE_FLAGS     PSOFlags    = m_Settings.EnableAsyncCreation ? PSO_CREATE_FLAG_ASYNCHRONOUS : PSO_CREATE_FLAG_NONE;

    if (m_RequiredResources & RESOURCE_BLUE_NOISE)
    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_BLUE_NOISE_TEXTURE, FeatureFlags, TEX_FORMAT_UNKNOWN);
        if (!RenderTech.IsInitializedPSO())
        {
            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "g_SobolBuffer", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE)
                .AddVariable(SHADER_TYPE_PIXEL, "g_ScramblingTileBuffer", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE);

            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, {}, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "ComputeBlueNoiseTexture.fx", "ComputeBlueNoiseTexturePS",
                SHADER_TYPE_PIXEL, {}, ShaderFlags);

            RenderTech.InitializePSO(RenderAttribs.pDevice,
                                     RenderAttribs.pStateCache, "PreparePostFX::ComputeBlueNoiseTexture",
                                     VS, PS, ResourceLayout,
                                     {
                                         m_Resources[RESOURCE_IDENTIFIER_BLUE_NOISE_TEXTURE_XY].AsTexture()->GetDesc().Format,
                                         m_Resources[RESOURCE_IDENTIFIER_BLUE_NOISE_TEXTURE_ZW].AsTexture()->GetDesc().Format,
                                     },
                                     TEX_FORMAT_UNKNOWN,
                                     DSS_DisableDepth, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    const auto PrepareReprojection = [&](TEXTURE_FORMAT MipZeroFormat) {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_REPROJECTED_DEPTH, FeatureFlags, MipZeroFormat);
        if (!RenderTech.IsInitializedPSO())
        {
            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "cbCameraAttribs", SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU);

            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, {}, ShaderFlags);

            const bool             WriteMipZero = MipZeroFormat != TEX_FORMAT_UNKNOWN;
            RefCntAutoPtr<IShader> PS           = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "ComputeReprojectedDepth.fx", WriteMipZero ? "ComputeReprojectedDepthAndMipZeroPS" : "ComputeReprojectedDepthPS",
                SHADER_TYPE_PIXEL, {}, ShaderFlags);

            std::vector<TEXTURE_FORMAT> Formats{m_Resources[RESOURCE_IDENTIFIER_REPROJECTED_DEPTH].AsTexture()->GetDesc().Format};
            if (WriteMipZero)
            {
                Formats.push_back(MipZeroFormat);
            }

            RenderTech.InitializePSO(RenderAttribs.pDevice,
                                     RenderAttribs.pStateCache, "PreparePostFX::ComputeReprojectedDepth",
                                     VS, PS, ResourceLayout, Formats,
                                     TEX_FORMAT_UNKNOWN,
                                     DSS_DisableDepth, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    };

    if (m_RequiredResources & RESOURCE_REPROJECTED_DEPTH)
    {
        // The image stage may need reprojection again after transparency, without a depth pyramid.
        PrepareReprojection(TEX_FORMAT_UNKNOWN);
        if ((m_RequiredResources & RESOURCE_DEPTH_PYRAMID) && m_SupportedFeatures.TextureSubresourceViews)
        {
            PrepareReprojection(TEX_FORMAT_R32_FLOAT);
        }
    }

    if (m_RequiredResources & RESOURCE_CLOSEST_MOTION)
    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_CLOSEST_MOTION, FeatureFlags, TEX_FORMAT_UNKNOWN);
        if (!RenderTech.IsInitializedPSO())
        {
            ShaderMacroHelper Macros;
            Macros.Add("POSTFX_OPTION_INVERTED_DEPTH", (FeatureFlags & FEATURE_FLAG_REVERSED_DEPTH) != 0);

            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout
                .AddVariable(SHADER_TYPE_PIXEL, "cbCameraAttribs", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureMotion", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU)
                .AddVariable(SHADER_TYPE_PIXEL, "g_TextureDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU);

            RefCntAutoPtr<IShader> VS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "FullScreenTriangleVS.fx", "FullScreenTriangleVS",
                SHADER_TYPE_VERTEX, {}, ShaderFlags);

            RefCntAutoPtr<IShader> PS = PostFXRenderTechnique::CreateShader(
                RenderAttribs.pDevice, RenderAttribs.pStateCache,
                "ComputeClosestMotion.fx", "ComputeClosestMotionPS",
                SHADER_TYPE_PIXEL, Macros, ShaderFlags);

            RenderTech.InitializePSO(RenderAttribs.pDevice,
                                     RenderAttribs.pStateCache, "PreparePostFX::ComputeClosestMotion",
                                     VS, PS, ResourceLayout,
                                     {m_Resources[RESOURCE_IDENTIFIER_CLOSEST_MOTION].AsTexture()->GetDesc().Format},
                                     TEX_FORMAT_UNKNOWN,
                                     DSS_DisableDepth, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    if (m_RequiredResources & RESOURCE_PREVIOUS_DEPTH)
    {
        RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_PREVIOUS_DEPTH, FeatureFlags, TEX_FORMAT_UNKNOWN);
        if (!RenderTech.IsInitializedPSO())
        {
            PipelineResourceLayoutDescX ResourceLayout;
            ResourceLayout.AddVariable(SHADER_TYPE_PIXEL, "g_Texture", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC, SHADER_VARIABLE_FLAG_UNFILTERABLE_FLOAT_TEXTURE_WEBGPU);
            ResourceLayout.AddImmutableSampler(SHADER_TYPE_PIXEL, "g_Texture", Sam_PointClamp);

            RenderTech.InitializePSO(RenderAttribs.pDevice,
                                     nullptr, "PostFXContext::ComputePreviousDepth",
                                     m_pVSCopyTexture, m_pPSCopyTexture, ResourceLayout,
                                     {
                                         m_Resources[RESOURCE_IDENTIFIER_PREVIOUS_DEPTH].AsTexture()->GetDesc().Format,
                                     },
                                     TEX_FORMAT_UNKNOWN,
                                     DSS_DisableDepth, BS_Default, false, PSOFlags);
        }
        if (AllPSOsReady && !RenderTech.IsReady())
            AllPSOsReady = false;
    }

    return AllPSOsReady;
}

void PostFXContext::ComputeBlueNoiseTexture(const RenderAttributes& RenderAttribs)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_BLUE_NOISE_TEXTURE, m_FeatureFlags, TEX_FORMAT_UNKNOWN);
    if (!RenderTech.IsInitializedSRB())
    {
        RenderTech.InitializeSRB();
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_SobolBuffer"}.Set(m_Resources[RESOURCE_IDENTIFIER_SOBOL_BUFFER].GetTextureSRV());
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_ScramblingTileBuffer"}.Set(m_Resources[RESOURCE_IDENTIFIER_SCRAMBLING_TILE_BUFFER].GetTextureSRV());
    }

    ScopedDebugGroup DebugGroup{RenderAttribs.pDeviceContext, "ComputeBlueNoiseTexture"};

    ITextureView* pRTVs[] = {
        m_Resources[RESOURCE_IDENTIFIER_BLUE_NOISE_TEXTURE_XY].GetTextureRTV(),
        m_Resources[RESOURCE_IDENTIFIER_BLUE_NOISE_TEXTURE_ZW].GetTextureRTV(),
    };

    RenderAttribs.pDeviceContext->SetRenderTargets(_countof(pRTVs), pRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    RenderAttribs.pDeviceContext->SetPipelineState(RenderTech.PSO);
    RenderAttribs.pDeviceContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

    // We pass the frame number to the shader through StartVertexLocation in Vulkan and OpenGL (we do not use a separate
    // constant buffer because in WebGL, the glMapBuffer function has a significant impact on CPU-side performance).
    // For D3D11 and D3D12, we pass the frame number using a index buffer. Unfortunately, in DXIL / DXBC, the indexing of
    // SV_VertexID always starts from zero regardless of StartVertexLocation, unlike SPIRV / GLSL.
    const Uint32 StartVertexLocation = m_SupportedFeatures.ShaderBaseVertexOffset ? 3u * m_FrameDesc.Index : 0u;
    if (m_SupportedFeatures.ShaderBaseVertexOffset)
    {
        RenderAttribs.pDeviceContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1, StartVertexLocation});
    }
    else
    {
        if (MapHelper<Uint32> IndexBuffer{RenderAttribs.pDeviceContext, m_Resources[RESOURCE_IDENTIFIER_INDEX_BUFFER_INTERMEDIATE], MAP_WRITE, MAP_FLAG_DISCARD})
        {
            IndexBuffer[0] = 3 * m_FrameDesc.Index + 0;
            IndexBuffer[1] = 3 * m_FrameDesc.Index + 1;
            IndexBuffer[2] = 3 * m_FrameDesc.Index + 2;
        }
        RenderAttribs.pDeviceContext->SetIndexBuffer(m_Resources[RESOURCE_IDENTIFIER_INDEX_BUFFER_INTERMEDIATE].AsBuffer(), 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        RenderAttribs.pDeviceContext->DrawIndexed({3, VT_UINT32, DRAW_FLAG_VERIFY_ALL, 1});
    }
    RenderAttribs.pDeviceContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void PostFXContext::ComputeReprojectedDepth(IDeviceContext* pContext, ITextureView* pDepthSRV, ITextureView* pMipZeroRTV)
{
    const TEXTURE_FORMAT MipZeroFormat = pMipZeroRTV != nullptr ? pMipZeroRTV->GetDesc().Format : TEX_FORMAT_UNKNOWN;
    RenderTechnique&     RenderTech    = GetRenderTechnique(RENDER_TECH_COMPUTE_REPROJECTED_DEPTH, m_FeatureFlags, MipZeroFormat);
    if (!RenderTech.IsInitializedSRB())
    {
        RenderTech.InitializeSRB();
        ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "cbCameraAttribs"}.Set(m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER]);
    }

    ScopedDebugGroup DebugGroup{pContext, "ComputeReprojectedDepth"};

    ShaderResourceVariableX DepthSV{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureDepth"};
    DepthSV.Set(pDepthSRV);

    ITextureView* pRTVs[] = {
        m_Resources[RESOURCE_IDENTIFIER_REPROJECTED_DEPTH].GetTextureRTV(),
        pMipZeroRTV,
    };

    pContext->SetRenderTargets(pMipZeroRTV != nullptr ? 2 : 1, pRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->SetPipelineState(RenderTech.PSO);
    pContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);

    // Avoid retaining the old depth texture when switching reprojection variants.
    DepthSV.Set(nullptr);
}

void PostFXContext::ComputeClosestMotion(IDeviceContext* pContext, ITextureView* pDepthSRV, ITextureView* pMotionVectorsSRV)
{
    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_CLOSEST_MOTION, m_FeatureFlags, TEX_FORMAT_UNKNOWN);
    if (!RenderTech.IsInitializedSRB())
    {
        RenderTech.InitializeSRB();
    }

    ScopedDebugGroup DebugGroup{pContext, "ComputeClosestMotion"};

    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "cbCameraAttribs"}.Set(m_Resources[RESOURCE_IDENTIFIER_CONSTANT_BUFFER]);
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureDepth"}.Set(pDepthSRV);
    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_TextureMotion"}.Set(pMotionVectorsSRV);

    ITextureView* pRTVs[] = {
        m_Resources[RESOURCE_IDENTIFIER_CLOSEST_MOTION].GetTextureRTV(),
    };

    pContext->SetRenderTargets(_countof(pRTVs), pRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->SetPipelineState(RenderTech.PSO);
    pContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void PostFXContext::StoreDepthHistory(IDeviceContext* pContext, ITextureView* pDepthSRV)
{
    DEV_CHECK_ERR(m_RequiredResources & RESOURCE_PREVIOUS_DEPTH, "Depth history was not requested");
    if (!m_PSOsReady)
        return;

    RenderTechnique& RenderTech = GetRenderTechnique(RENDER_TECH_COMPUTE_PREVIOUS_DEPTH, m_FeatureFlags, TEX_FORMAT_UNKNOWN);
    if (!RenderTech.IsInitializedSRB())
    {
        RenderTech.InitializeSRB();
    }

    ScopedDebugGroup DebugGroup{pContext, "StoreDepthHistory"};

    ShaderResourceVariableX{RenderTech.SRB, SHADER_TYPE_PIXEL, "g_Texture"}.Set(pDepthSRV);

    ITextureView* pRTVs[] = {
        m_Resources[RESOURCE_IDENTIFIER_PREVIOUS_DEPTH].GetTextureRTV(),
    };

    pContext->SetRenderTargets(_countof(pRTVs), pRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->SetPipelineState(RenderTech.PSO);
    pContext->CommitShaderResources(RenderTech.SRB, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->Draw({3, DRAW_FLAG_VERIFY_ALL, 1});
    pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    m_ValidResources |= RESOURCE_PREVIOUS_DEPTH;
}

PostFXContext::RenderTechnique& PostFXContext::GetRenderTechnique(RENDER_TECH RenderTech, FEATURE_FLAGS FeatureFlags, TEXTURE_FORMAT TextureFormat)
{
    auto Iter = m_RenderTech.find({RenderTech, FeatureFlags, TextureFormat});
    if (Iter != m_RenderTech.end())
        return Iter->second;

    auto Condition = m_RenderTech.emplace(RenderTechniqueKey{RenderTech, FeatureFlags, TextureFormat}, RenderTechnique{});
    return Condition.first->second;
}

ITextureView* PostFXContext::GetReprojectedDepth() const
{
    return m_Resources[RESOURCE_IDENTIFIER_REPROJECTED_DEPTH].GetTextureSRV();
}

ITextureView* PostFXContext::GetClosestMotionVectors() const
{
    return m_Resources[RESOURCE_IDENTIFIER_CLOSEST_MOTION].GetTextureSRV();
}

ITextureView* PostFXContext::GetPreviousDepth() const
{
    return m_Resources[RESOURCE_IDENTIFIER_PREVIOUS_DEPTH].GetTextureSRV();
}

} // namespace Diligent
