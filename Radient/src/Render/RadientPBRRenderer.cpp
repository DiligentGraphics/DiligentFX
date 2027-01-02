/*
 *  Copyright 2026-2027 Diligent Graphics LLC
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

#include "Render/RadientPBRRenderer.hpp"

#include "GraphicsUtilities.h"

#include <algorithm>
#include <unordered_set>

namespace Diligent
{

PBR_Renderer::DebugViewType RadientPBRRenderer::GetDebugViewType(RADIENT_DEBUG_VISUALIZATION DebugVisualization) noexcept
{
#define VERIFY_DEBUG_VISUALIZATION_VALUE(RadientMode, PBRMode)                                              \
    static_assert(static_cast<Uint8>(RADIENT_DEBUG_VISUALIZATION_##RadientMode) == static_cast<Uint8>(DebugViewType::PBRMode), \
                  "Radient and PBR debug visualizations must have matching values")

    VERIFY_DEBUG_VISUALIZATION_VALUE(NONE, None);
    VERIFY_DEBUG_VISUALIZATION_VALUE(TEXCOORD0, Texcoord0);
    VERIFY_DEBUG_VISUALIZATION_VALUE(TEXCOORD1, Texcoord1);
    VERIFY_DEBUG_VISUALIZATION_VALUE(BASE_COLOR, BaseColor);
    VERIFY_DEBUG_VISUALIZATION_VALUE(TRANSPARENCY, Transparency);
    VERIFY_DEBUG_VISUALIZATION_VALUE(OCCLUSION, Occlusion);
    VERIFY_DEBUG_VISUALIZATION_VALUE(EMISSIVE, Emissive);
    VERIFY_DEBUG_VISUALIZATION_VALUE(METALLIC, Metallic);
    VERIFY_DEBUG_VISUALIZATION_VALUE(ROUGHNESS, Roughness);
    VERIFY_DEBUG_VISUALIZATION_VALUE(DIFFUSE_COLOR, DiffuseColor);
    VERIFY_DEBUG_VISUALIZATION_VALUE(SPECULAR_COLOR, SpecularColor);
    VERIFY_DEBUG_VISUALIZATION_VALUE(REFLECTANCE90, Reflectance90);
    VERIFY_DEBUG_VISUALIZATION_VALUE(MESH_NORMAL, MeshNormal);
    VERIFY_DEBUG_VISUALIZATION_VALUE(SHADING_NORMAL, ShadingNormal);
    VERIFY_DEBUG_VISUALIZATION_VALUE(MOTION_VECTORS, MotionVectors);
    VERIFY_DEBUG_VISUALIZATION_VALUE(N_DOT_V, NdotV);
    VERIFY_DEBUG_VISUALIZATION_VALUE(PUNCTUAL_LIGHTING, PunctualLighting);
    VERIFY_DEBUG_VISUALIZATION_VALUE(DIFFUSE_IBL, DiffuseIBL);
    VERIFY_DEBUG_VISUALIZATION_VALUE(SPECULAR_IBL, SpecularIBL);
    VERIFY_DEBUG_VISUALIZATION_VALUE(WHITE_BASE_COLOR, WhiteBaseColor);
    VERIFY_DEBUG_VISUALIZATION_VALUE(CLEAR_COAT, ClearCoat);
    VERIFY_DEBUG_VISUALIZATION_VALUE(CLEAR_COAT_FACTOR, ClearCoatFactor);
    VERIFY_DEBUG_VISUALIZATION_VALUE(CLEAR_COAT_ROUGHNESS, ClearCoatRoughness);
    VERIFY_DEBUG_VISUALIZATION_VALUE(CLEAR_COAT_NORMAL, ClearCoatNormal);
    VERIFY_DEBUG_VISUALIZATION_VALUE(SHEEN, Sheen);
    VERIFY_DEBUG_VISUALIZATION_VALUE(SHEEN_COLOR, SheenColor);
    VERIFY_DEBUG_VISUALIZATION_VALUE(SHEEN_ROUGHNESS, SheenRoughness);
    VERIFY_DEBUG_VISUALIZATION_VALUE(SPECULAR_FACTOR, SpecularFactor);
    VERIFY_DEBUG_VISUALIZATION_VALUE(SPECULAR_COLOR_FACTOR, SpecularColorFactor);
    VERIFY_DEBUG_VISUALIZATION_VALUE(ANISOTROPY_STRENGTH, AnisotropyStrength);
    VERIFY_DEBUG_VISUALIZATION_VALUE(ANISOTROPY_DIRECTION, AnisotropyDirection);
    VERIFY_DEBUG_VISUALIZATION_VALUE(IRIDESCENCE, Iridescence);
    VERIFY_DEBUG_VISUALIZATION_VALUE(IRIDESCENCE_FACTOR, IridescenceFactor);
    VERIFY_DEBUG_VISUALIZATION_VALUE(IRIDESCENCE_THICKNESS, IridescenceThickness);
    VERIFY_DEBUG_VISUALIZATION_VALUE(TRANSMISSION, Transmission);
    VERIFY_DEBUG_VISUALIZATION_VALUE(THICKNESS, Thickness);
    VERIFY_DEBUG_VISUALIZATION_VALUE(SCENE_DEPTH, SceneDepth);
    VERIFY_DEBUG_VISUALIZATION_VALUE(COUNT, NumDebugViews);

#undef VERIFY_DEBUG_VISUALIZATION_VALUE

    if (DebugVisualization >= RADIENT_DEBUG_VISUALIZATION_COUNT)
    {
        UNEXPECTED("Unexpected Radient debug visualization");
        return DebugViewType::None;
    }

    return static_cast<DebugViewType>(DebugVisualization);
}

RadientPBRRenderer::RadientPBRRenderer(IRenderDevice*     pDevice,
                                       IRenderStateCache* pStateCache,
                                       IDeviceContext*    pContext,
                                       const CreateInfo&  CI) :
    PBR_Renderer{pDevice, pStateCache, pContext, CI, false}
{
    CreateSignature();

    CreateUniformBuffer(pDevice,
                        GetPRBFrameAttribsSize(),
                        "Radient PBR frame attribs buffer",
                        &m_pFrameAttribsCB);

    if (GetSettings().OITLayerCount > 0)
    {
        // WebGPU requires every frame binding to be populated, even during layer
        // collection when the actual OIT buffer and tail texture are write targets.
        m_DummyOITResources = CreateOITResources(1, 1);
        if (!m_DummyOITResources ||
            m_DummyOITResources.Layers->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE) == nullptr ||
            m_DummyOITResources.Tail->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) == nullptr)
        {
            LOG_ERROR_AND_THROW("Failed to create dummy OIT resources for the Radient frame SRB");
        }
    }
}

void RadientPBRRenderer::InitMaterialSRBVars(IShaderResourceBinding* pSRB,
                                             IBuffer*                pMaterialAttribsBuffer,
                                             Uint32                  MaterialAttribsRange) const
{
    if (pSRB == nullptr || pMaterialAttribsBuffer == nullptr || MaterialAttribsRange == 0)
    {
        UNEXPECTED("Material SRB and shared material attributes buffer must be initialized");
        return;
    }

    InitCommonSRBVarsAttribs Attribs;
    Attribs.BindPrimitiveAttribsBuffer = false;
    Attribs.BindMaterialAttribsBuffer  = false;
    InitCommonSRBVars(pSRB, Attribs);

    IShaderResourceVariable* const pPrimitiveAttribs = pSRB->GetVariableByName(SHADER_TYPE_PIXEL, "cbPrimitiveAttribs");
    if (pPrimitiveAttribs == nullptr || GetPBRPrimitiveAttribsCB() == nullptr)
    {
        UNEXPECTED("PBR primitive attributes buffer variable is not initialized");
        return;
    }

    if (pPrimitiveAttribs->Get() == nullptr)
    {
        const Uint32 PrimitiveArraySize = std::max(GetSettings().PrimitiveArraySize, 1u);
        pPrimitiveAttribs->SetBufferRange(GetPBRPrimitiveAttribsCB(),
                                          0,
                                          GetPBRPrimitiveAttribsSize(PSO_FLAG_ALL) * PrimitiveArraySize);
    }

    IShaderResourceVariable* const pMaterialAttribs = pSRB->GetVariableByName(SHADER_TYPE_PIXEL, "cbMaterialAttribs");
    if (pMaterialAttribs == nullptr)
    {
        UNEXPECTED("PBR material attributes buffer variable is not initialized");
        return;
    }
    if (pMaterialAttribs->Get() == nullptr)
        pMaterialAttribs->SetBufferRange(pMaterialAttribsBuffer, 0, MaterialAttribsRange);
}

RefCntAutoPtr<IShaderResourceBinding> RadientPBRRenderer::GetOrCreateFrameSRB(
    RadientIBLResources*            pIBLResources,
    const RadientPBRFrameResources& FrameResources)
{
    return GetOrCreateFrameSRBImpl(pIBLResources, FrameResources, nullptr);
}

RefCntAutoPtr<IShaderResourceBinding> RadientPBRRenderer::GetOrCreateTransparentFrameSRB(
    RadientIBLResources*            pIBLResources,
    const RadientPBRFrameResources& FrameResources,
    const OITResources&             OITResources)
{
    if (GetSettings().OITLayerCount == 0 || !OITResources)
        return {};

    return GetOrCreateFrameSRBImpl(pIBLResources, FrameResources, &OITResources);
}

void RadientPBRRenderer::RemoveFrameSRBs(const RadientIBLResources* pIBLResources) noexcept
{
    m_FrameSRBCache.Remove(pIBLResources);
}

RefCntAutoPtr<IShaderResourceBinding> RadientPBRRenderer::GetOrCreateFrameSRBImpl(
    RadientIBLResources*            pIBLResources,
    const RadientPBRFrameResources& FrameResources,
    const OITResources*             pOITResources)
{
    if (pIBLResources == nullptr || m_pFrameAttribsCB == nullptr)
        return {};

    const RadientFrameSRBResourceVersions ResourceVersions{
        FrameResources.JointsBufferVersion,
        FrameResources.MorphTargetBufferVersion,
        FrameResources.pTransmissionBackgroundSRV,
    };
    RadientFrameSRBOITKey OITKey;
    if (pOITResources != nullptr)
    {
        OITKey = {pOITResources->Layers, pOITResources->Tail};
    }
    if (RefCntAutoPtr<IShaderResourceBinding> pCachedSRB = m_FrameSRBCache.Get(pIBLResources, ResourceVersions, OITKey))
        return pCachedSRB;

    if (GetSettings().MaxJointCount > 0 &&
        GetSettings().JointsBufferMode == JOINTS_BUFFER_MODE_STRUCTURED &&
        FrameResources.pJointsBuffer == nullptr)
    {
        UNEXPECTED("Structured joint buffer is not initialized");
        return {};
    }

    RefCntAutoPtr<IShaderResourceBinding> pFrameSRB;
    CreateResourceBinding(pFrameSRB.GetAddressOfEmpty(), 0);
    if (pFrameSRB == nullptr)
        return {};

    InitCommonSRBVarsAttribs Attribs;
    Attribs.pFrameAttribs              = m_pFrameAttribsCB;
    Attribs.pJointsBuffer              = FrameResources.pJointsBuffer;
    Attribs.pMorphTargetDeltas         = FrameResources.pMorphTargetBuffer;
    Attribs.BindPrimitiveAttribsBuffer = false;
    Attribs.BindMaterialAttribsBuffer  = false;
    InitCommonSRBVars(pFrameSRB, Attribs);
    SetIBLResourceViews(pFrameSRB,
                        pIBLResources->GetIrradianceCubeSRV(),
                        pIBLResources->GetPrefilteredEnvMapSRV(),
                        pIBLResources->GetPrefilteredSheenEnvMapSRV());
    // Layer collection writes the real OIT resources, so the regular frame SRB must not read them.
    SetOITResources(pFrameSRB, pOITResources != nullptr ? *pOITResources : m_DummyOITResources);
    if (m_Settings.EnableTransmission)
    {
        // WebGPU requires a populated binding even for variants that never sample it.
        // Reuse Tessera's 2D BRDF lookup texture until this view needs a snapshot.
        ITextureView* const            pBackground = FrameResources.pTransmissionBackgroundSRV != nullptr ? FrameResources.pTransmissionBackgroundSRV : GetPreintegratedGGX_SRV();
        IShaderResourceVariable* const pVariable   = pFrameSRB->GetVariableByName(SHADER_TYPE_PIXEL, "g_TransmissionBuffer");
        if (pVariable == nullptr || pBackground == nullptr)
        {
            UNEXPECTED("Transmission background binding is not initialized");
            return {};
        }
        pVariable->Set(pBackground);
    }

    m_FrameSRBCache.Add(pIBLResources, pFrameSRB, ResourceVersions, OITKey);
    return pFrameSRB;
}

void RadientPBRRenderer::CreateCustomSignature(PipelineResourceSignatureDescX&& SignatureDesc)
{
    PipelineResourceSignatureDescX FrameSignatureDesc;

    std::unordered_set<HashMapStringKey> FrameResources;
    FrameResources.emplace("cbFrameAttribs");
    FrameResources.emplace("g_PreintegratedGGX");
    FrameResources.emplace("g_IrradianceMap");
    FrameResources.emplace("g_PrefilteredEnvMap");
    FrameResources.emplace("g_PrefilteredSheenEnvMap");
    FrameResources.emplace("g_PreintegratedSheen");
    FrameResources.emplace("g_TransmissionBuffer");
    FrameResources.emplace("g_ShadowMap");
    FrameResources.emplace("g_ShadowMap_sampler");
    if (m_Settings.MaxJointCount > 0)
        FrameResources.emplace(GetJointTransformsVarName());
    if (m_Settings.MaxActiveMorphTargetCount > 0)
        FrameResources.emplace(GetMorphTargetDeltasVarName());
    // Only move separate samplers to the frame signature. Combined GL samplers
    // must remain in the same signature as their material textures.
    FrameResources.emplace("g_LinearClampSampler");
    FrameResources.emplace("g_BaseColorMap_sampler");
    FrameResources.emplace("g_NormalMap_sampler");
    FrameResources.emplace("g_MetallicMap_sampler");
    FrameResources.emplace("g_RoughnessMap_sampler");
    FrameResources.emplace("g_PhysicalDescriptorMap_sampler");
    FrameResources.emplace("g_OcclusionMap_sampler");
    FrameResources.emplace("g_EmissiveMap_sampler");
    FrameResources.emplace("g_ClearCoat_sampler");
    FrameResources.emplace("g_Sheen_sampler");
    FrameResources.emplace("g_Specular_sampler");
    FrameResources.emplace("g_AnisotropyMap_sampler");
    FrameResources.emplace("g_Iridescence_sampler");
    FrameResources.emplace("g_TransmissionMap_sampler");
    FrameResources.emplace("g_ThicknessMap_sampler");
    static_assert(TEXTURE_ATTRIB_ID_COUNT == 19, "Did you add a new texture? Don't forget to update the sampler list above");

    FrameResources.emplace("g_OITLayers");
    FrameResources.emplace("g_OITTail");

    for (Uint32 ResourceIndex = 0; ResourceIndex < SignatureDesc.NumResources;)
    {
        const PipelineResourceDesc& Resource = SignatureDesc.GetResource(ResourceIndex);
        if (FrameResources.find(Resource.Name) != FrameResources.end())
        {
            FrameSignatureDesc.AddResource(Resource);
            SignatureDesc.RemoveResource(ResourceIndex);
        }
        else
        {
            ++ResourceIndex;
        }
    }

    for (Uint32 SamplerIndex = 0; SamplerIndex < SignatureDesc.NumImmutableSamplers;)
    {
        const ImmutableSamplerDesc& Sampler = SignatureDesc.GetImmutableSampler(SamplerIndex);
        if (FrameResources.find(Sampler.SamplerOrTextureName) != FrameResources.end())
        {
            FrameSignatureDesc.AddImmutableSampler(Sampler);
            SignatureDesc.RemoveImmutableSampler(SamplerIndex);
        }
        else
        {
            ++SamplerIndex;
        }
    }

    SignatureDesc.SetBindingIndex(1);

    RefCntAutoPtr<IPipelineResourceSignature> pFrameSignature = m_Device.CreatePipelineResourceSignature(FrameSignatureDesc);
    if (pFrameSignature == nullptr)
        LOG_ERROR_AND_THROW("Failed to create Radient frame resource signature");

    RefCntAutoPtr<IPipelineResourceSignature> pMaterialSignature = m_Device.CreatePipelineResourceSignature(SignatureDesc);
    if (pMaterialSignature == nullptr)
        LOG_ERROR_AND_THROW("Failed to create Radient material resource signature");

    m_ResourceSignatures = {std::move(pFrameSignature), std::move(pMaterialSignature)};
}

} // namespace Diligent
