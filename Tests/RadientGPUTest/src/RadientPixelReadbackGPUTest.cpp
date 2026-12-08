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

#include "Radient.h"
#include "GPUTestingEnvironment.hpp"
#include "ObjectBase.hpp"
#include "RefCntAutoPtr.hpp"

#include "gtest/gtest.h"

#include <array>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

using Pixel = std::array<Uint8, 4>;

// The test framework uses a copyable texture for its back buffer but does not
// advertise COPY_SOURCE. Expose that capability without changing the shared fixture.
class ReadbackSwapChain final : public ObjectBase<ISwapChain>
{
public:
    ReadbackSwapChain(IReferenceCounters* pRefCounters, ISwapChain* pSwapChain) :
        ObjectBase<ISwapChain>{pRefCounters},
        m_SwapChain{*pSwapChain},
        m_Desc{pSwapChain->GetDesc()}
    {
        m_Desc.Usage |= SWAP_CHAIN_USAGE_COPY_SOURCE;
    }

    IMPLEMENT_QUERY_INTERFACE_IN_PLACE(IID_SwapChain, ObjectBase<ISwapChain>)

    const SwapChainDesc& DILIGENT_CALL_TYPE GetDesc() const override { return m_Desc; }
    ITextureView* DILIGENT_CALL_TYPE        GetCurrentBackBufferRTV() override { return m_SwapChain.GetCurrentBackBufferRTV(); }
    ITextureView* DILIGENT_CALL_TYPE        GetDepthBufferDSV() override { return nullptr; }
    void DILIGENT_CALL_TYPE                 Present(Uint32) override { ADD_FAILURE() << "ReadPixels must not present"; }
    void DILIGENT_CALL_TYPE                 Resize(Uint32, Uint32, SURFACE_TRANSFORM) override {}
    void DILIGENT_CALL_TYPE                 SetFullscreenMode(const DisplayModeAttribs&) override {}
    void DILIGENT_CALL_TYPE                 SetWindowedMode() override {}
    void DILIGENT_CALL_TYPE                 SetMaximumFrameLatency(Uint32) override {}

private:
    ISwapChain&   m_SwapChain;
    SwapChainDesc m_Desc;
};

class RadientPixelReadbackGPUTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        RadientEngineCreateInfo CI;
        CI.Backend.pDevice           = pDevice;
        CI.Backend.pImmediateContext = pContext;
        CI.WorkerThreadCount         = 1;
        ASSERT_EQ(CreateRadientEngine(CI, &pEngine), RADIENT_STATUS_OK);
        ASSERT_EQ(pEngine->CreateRenderer({}, &pRenderer), RADIENT_STATUS_OK);
        ASSERT_EQ(pEngine->CreatePixelReadback(&pReadback), RADIENT_STATUS_OK);
        Attribs.pReadback = pReadback;
    }

    void TearDown() override
    {
        RefCntAutoPtr<IRadientAssetManager> pAssets;
        if (pEngine && pEngine->GetAssetManager(&pAssets) == RADIENT_STATUS_OK)
            pAssets->Stop(pContext);
    }

    static Pixel Color(Uint32 X, Uint32 Y)
    {
        return {static_cast<Uint8>(X + 1), static_cast<Uint8>(Y + 2), 37, 219};
    }

    // Supply exact stored bytes, including alpha. Use asymmetric dimensions
    // and an off-center crop to distinguish row order from source-box origin.
    void CreateTarget(TEXTURE_FORMAT Format = TEX_FORMAT_RGBA8_UNORM, Uint32 Mip = 0)
    {
        TextureDesc Desc;
        Desc.Name      = "Readback source";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Format    = Format;
        Desc.Width     = Width << Mip;
        Desc.Height    = Height << Mip;
        Desc.MipLevels = Mip + 1;
        Desc.BindFlags = BIND_RENDER_TARGET;
        std::vector<Pixel> Pixels(Width * Height);
        for (Uint32 Y = 0; Y < Height; ++Y)
        {
            const Uint32 Row = pDevice->GetDeviceInfo().IsGLDevice() ? Height - 1 - Y : Y;
            for (Uint32 X = 0; X < Width; ++X)
                Pixels[Row * Width + X] = Color(X, Y);
        }
        RefCntAutoPtr<ITexture> pTexture;
        pDevice->CreateTexture(Desc, nullptr, &pTexture);
        ASSERT_NE(pTexture, nullptr);
        pContext->UpdateTexture(pTexture, Mip, 0, Box{0, Width, 0, Height},
                                TextureSubResData{Pixels.data(), Width * sizeof(Pixel)},
                                RESOURCE_STATE_TRANSITION_MODE_TRANSITION, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

        TextureViewDesc View;
        View.ViewType        = TEXTURE_VIEW_RENDER_TARGET;
        View.MostDetailedMip = Mip;
        RefCntAutoPtr<ITextureView> pRTV;
        pTexture->CreateView(View, &pRTV);
        ASSERT_NE(pRTV, nullptr);
        RadientRenderTargetDesc TargetDesc;
        TargetDesc.pColorRTV = pRTV;
        pTarget.Release();
        ASSERT_EQ(pEngine->CreateRenderTarget(TargetDesc, &pTarget), RADIENT_STATUS_OK);
        Attribs.pRenderTarget = pTarget;
    }

    void MapReady(IRadientPixelReadback& Readback, RadientMappedPixels& Mapped)
    {
#if PLATFORM_WEB
        // Let the test runner yield to browser callbacks.
        pContext->WaitForIdle();
#endif
        const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        for (;;)
        {
            const RADIENT_STATUS Status = Readback.Map(Mapped);
            if (Status != RADIENT_STATUS_PENDING)
            {
                ASSERT_EQ(Status, RADIENT_STATUS_OK);
                ASSERT_NE(Mapped.pData, nullptr);
                return;
            }
            ASSERT_LT(std::chrono::steady_clock::now(), Deadline);
            // Native WebGPU dispatches asynchronous map callbacks during Flush().
            if (pDevice->GetDeviceInfo().IsWebGPUDevice())
                pContext->Flush();
            std::this_thread::yield();
        }
    }

    void CheckPixels(IRadientPixelReadback& Readback,
                     RadientRect            Rect,
                     RADIENT_TEXTURE_FORMAT Format         = RADIENT_TEXTURE_FORMAT_RGBA8_UNORM,
                     const Pixel*           pExpectedColor = nullptr)
    {
        const auto& Desc = Readback.GetDesc();
        ASSERT_EQ(Desc.Width, Rect.Width);
        ASSERT_EQ(Desc.Height, Rect.Height);
        ASSERT_EQ(Desc.Format, Format);

        RadientMappedPixels Mapped;
        ASSERT_NO_FATAL_FAILURE(MapReady(Readback, Mapped));
        const Int64 MinStride = static_cast<Int64>(Rect.Width * sizeof(Pixel));
        ASSERT_TRUE(Mapped.RowStride >= MinStride || Mapped.RowStride <= -MinStride);
        for (Uint32 Y = 0; Y < Rect.Height; ++Y)
        {
            const auto* Row = static_cast<const Uint8*>(Mapped.pData) + Mapped.RowStride * Y;
            for (Uint32 X = 0; X < Rect.Width; ++X)
            {
                Pixel Actual;
                std::memcpy(Actual.data(), Row + X * sizeof(Pixel), sizeof(Pixel));
                const Pixel Expected = pExpectedColor ? *pExpectedColor : Color(Rect.X + X, Rect.Y + Y);
                EXPECT_EQ(Actual, Expected) << X << ", " << Y;
            }
        }
        Readback.Unmap();
    }

    static constexpr Uint32 Width  = 13;
    static constexpr Uint32 Height = 9;

    GPUTestingEnvironment::ScopedReset   AutoReset;
    GPUTestingEnvironment*               pEnv     = GPUTestingEnvironment::GetInstance();
    IRenderDevice*                       pDevice  = pEnv->GetDevice();
    IDeviceContext*                      pContext = pEnv->GetDeviceContext();
    RefCntAutoPtr<IRadientEngine>        pEngine;
    RefCntAutoPtr<IRadientRenderer>      pRenderer;
    RefCntAutoPtr<IRadientRenderTarget>  pTarget;
    RefCntAutoPtr<IRadientPixelReadback> pReadback;
    RadientReadPixelsAttribs             Attribs;
};

// Reuse one readback across different crop origins, sizes, formats, and mip levels.
// Each result must match the requested dimensions, format, and source pixels,
// even when the target is released before the final copy is submitted.
TEST_F(RadientPixelReadbackGPUTest, ReuseAndReallocate)
{
    ASSERT_NO_FATAL_FAILURE(CreateTarget());
    for (const RadientRect Rect : {RadientRect{0, 0, Width, Height}, RadientRect{2, 1, 5, 3}, RadientRect{8, 6, 5, 3}})
    {
        Attribs.SrcRect = Rect;
        ASSERT_EQ(pRenderer->ReadPixels(Attribs), RADIENT_STATUS_OK);
        pContext->Flush();
        ASSERT_NO_FATAL_FAILURE(CheckPixels(*pReadback, Rect));
    }

    // Change format at the same size, then read the entire selected mip.
    ASSERT_NO_FATAL_FAILURE(CreateTarget(TEX_FORMAT_RGBA8_UNORM_SRGB, 1));
    ASSERT_EQ(pRenderer->ReadPixels(Attribs), RADIENT_STATUS_OK);
    pContext->Flush();
    ASSERT_NO_FATAL_FAILURE(CheckPixels(*pReadback, Attribs.SrcRect, RADIENT_TEXTURE_FORMAT_RGBA8_UNORM_SRGB));
    Attribs.SrcRect = {};
    ASSERT_EQ(pRenderer->ReadPixels(Attribs), RADIENT_STATUS_OK);
    pTarget.Release();
    pContext->Flush();
    ASSERT_NO_FATAL_FAILURE(CheckPixels(*pReadback, {0, 0, Width, Height}, RADIENT_TEXTURE_FORMAT_RGBA8_UNORM_SRGB));
}

// Record a full read inside a frame and a one-pixel read outside it with a second
// renderer. Both results must remain correct when mapped in reverse order after
// the second renderer is released.
TEST_F(RadientPixelReadbackGPUTest, ConcurrentRequestsInsideAndOutsideFrame)
{
    ASSERT_NO_FATAL_FAILURE(CreateTarget());
    RefCntAutoPtr<IRadientPixelReadback> pOther;
    ASSERT_EQ(pEngine->CreatePixelReadback(&pOther), RADIENT_STATUS_OK);

    RadientFrameAttribs Frame;
    Frame.pDeviceContext = pContext;
    ASSERT_GE(pRenderer->BeginFrame(Frame), RADIENT_STATUS_OK);
    const auto Status = pRenderer->ReadPixels(Attribs);
    ASSERT_EQ(pRenderer->EndFrame(), RADIENT_STATUS_OK);
    ASSERT_EQ(Status, RADIENT_STATUS_OK);

    RefCntAutoPtr<IRadientRenderer> pOtherRenderer;
    ASSERT_EQ(pEngine->CreateRenderer({}, &pOtherRenderer), RADIENT_STATUS_OK);
    Attribs.pDeviceContext = pContext;
    Attribs.pReadback      = pOther;
    Attribs.SrcRect        = {3, 5, 1, 1};
    ASSERT_EQ(pOtherRenderer->ReadPixels(Attribs), RADIENT_STATUS_OK);
    pOtherRenderer.Release();
    pContext->Flush();
    ASSERT_NO_FATAL_FAILURE(CheckPixels(*pOther, Attribs.SrcRect));
    ASSERT_NO_FATAL_FAILURE(CheckPixels(*pReadback, {0, 0, Width, Height}));
}

// Reject null arguments and invalid rectangles. A pending or mapped readback
// must reject another request, and Map() must reject idle or already mapped objects.
// On Vulkan and WebGPU, Map() must return PENDING before submission.
TEST_F(RadientPixelReadbackGPUTest, InvalidRequestsAndMappingLifetime)
{
    EXPECT_EQ(pEngine->CreatePixelReadback(nullptr), RADIENT_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(pReadback->GetDesc().Format, RADIENT_TEXTURE_FORMAT_UNKNOWN);
    EXPECT_EQ(pReadback->GetDesc().Width, 0u);
    EXPECT_EQ(pReadback->GetDesc().Height, 0u);
    RadientMappedPixels Pixels{this, 123};
    EXPECT_EQ(pReadback->Map(Pixels), RADIENT_STATUS_INVALID_OPERATION);
    EXPECT_EQ(Pixels.pData, nullptr);
    EXPECT_EQ(Pixels.RowStride, 0);
    EXPECT_EQ(pRenderer->ReadPixels(Attribs), RADIENT_STATUS_INVALID_ARGUMENT);
    ASSERT_NO_FATAL_FAILURE(CreateTarget());
    Attribs.pReadback = nullptr;
    EXPECT_EQ(pRenderer->ReadPixels(Attribs), RADIENT_STATUS_INVALID_ARGUMENT);
    Attribs.pReadback = pReadback;
    for (const RadientRect Rect : {RadientRect{1, 0, 0, 0}, RadientRect{0, 0, Width, 0}, RadientRect{0, Height, 1, 1}, RadientRect{~0u, 0, 2, 1}})
    {
        Attribs.SrcRect = Rect;
        EXPECT_EQ(pRenderer->ReadPixels(Attribs), RADIENT_STATUS_INVALID_ARGUMENT);
    }

    Attribs.SrcRect = {};
    ASSERT_EQ(pRenderer->ReadPixels(Attribs), RADIENT_STATUS_OK);
    EXPECT_EQ(pRenderer->ReadPixels(Attribs), RADIENT_STATUS_INVALID_OPERATION);
    if (pDevice->GetDeviceInfo().IsWebGPUDevice() || pDevice->GetDeviceInfo().IsVulkanDevice())
    {
        EXPECT_EQ(pReadback->Map(Pixels), RADIENT_STATUS_PENDING);
        EXPECT_EQ(Pixels.pData, nullptr);
    }
    pContext->Flush();
    ASSERT_NO_FATAL_FAILURE(MapReady(*pReadback, Pixels));
    EXPECT_EQ(pRenderer->ReadPixels(Attribs), RADIENT_STATUS_INVALID_OPERATION);
    EXPECT_EQ(pReadback->Map(Pixels), RADIENT_STATUS_INVALID_OPERATION);
    EXPECT_EQ(Pixels.pData, nullptr);
    pReadback->Unmap();
    EXPECT_EQ(pReadback->Map(Pixels), RADIENT_STATUS_INVALID_OPERATION);
}

// Read directly from a 4x MSAA target. ReadPixels() must return
// RADIENT_STATUS_UNSUPPORTED and leave the readback format unknown.
TEST_F(RadientPixelReadbackGPUTest, RejectsMultisampledTarget)
{
    if ((pDevice->GetTextureFormatInfoExt(TEX_FORMAT_RGBA8_UNORM).SampleCounts & SAMPLE_COUNT_4) == 0)
        GTEST_SKIP() << "4x MSAA is unsupported";

    TextureDesc Desc;
    Desc.Name        = "Multisampled readback source";
    Desc.Type        = RESOURCE_DIM_TEX_2D;
    Desc.Width       = Width;
    Desc.Height      = Height;
    Desc.Format      = TEX_FORMAT_RGBA8_UNORM;
    Desc.SampleCount = 4;
    Desc.BindFlags   = BIND_RENDER_TARGET;
    RefCntAutoPtr<ITexture> pTexture;
    pDevice->CreateTexture(Desc, nullptr, &pTexture);
    ASSERT_NE(pTexture, nullptr);
    RadientRenderTargetDesc TargetDesc;
    TargetDesc.pColorRTV = pTexture->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    ASSERT_EQ(pEngine->CreateRenderTarget(TargetDesc, &pTarget), RADIENT_STATUS_OK);
    Attribs.pRenderTarget = pTarget;
    EXPECT_EQ(pRenderer->ReadPixels(Attribs), RADIENT_STATUS_UNSUPPORTED);
    EXPECT_EQ(pReadback->GetDesc().Format, RADIENT_TEXTURE_FORMAT_UNKNOWN);
}

// Release the readback before submitting its copy. Submitting the abandoned
// copy must be safe, and a new readback must return every source pixel.
TEST_F(RadientPixelReadbackGPUTest, ReleaseBeforeSubmission)
{
    ASSERT_NO_FATAL_FAILURE(CreateTarget());
    ASSERT_EQ(pRenderer->ReadPixels(Attribs), RADIENT_STATUS_OK);
    pReadback.Release();
    pContext->Flush();
    ASSERT_EQ(pEngine->CreatePixelReadback(&pReadback), RADIENT_STATUS_OK);
    Attribs.pReadback = pReadback;
    ASSERT_EQ(pRenderer->ReadPixels(Attribs), RADIENT_STATUS_OK);
    pContext->Flush();
    ASSERT_NO_FATAL_FAILURE(CheckPixels(*pReadback, {0, 0, Width, Height}));
}

// ReadPixels() must reject a swap chain without COPY_SOURCE usage. With that
// usage enabled, every pixel in the requested back-buffer region must match
// the RGBA clear color, and the readback must never call Present().
TEST_F(RadientPixelReadbackGPUTest, SwapChain)
{
    ISwapChain* const pSwapChain = pEnv->GetSwapChain();
    ASSERT_NE(pSwapChain, nullptr);
    RadientRenderTargetDesc Desc;
    Desc.pSwapChain = pSwapChain;
    if ((pSwapChain->GetDesc().Usage & SWAP_CHAIN_USAGE_COPY_SOURCE) == 0)
    {
        ASSERT_EQ(pEngine->CreateRenderTarget(Desc, &pTarget), RADIENT_STATUS_OK);
        Attribs.pRenderTarget = pTarget;
        EXPECT_EQ(pRenderer->ReadPixels(Attribs), RADIENT_STATUS_INVALID_OPERATION);
        pTarget.Release();
    }
    RefCntAutoPtr<ISwapChain> pCopyable{MakeNewRCObj<ReadbackSwapChain>()(pSwapChain)};
    Desc.pSwapChain = pCopyable;
    ASSERT_EQ(pEngine->CreateRenderTarget(Desc, &pTarget), RADIENT_STATUS_OK);
    Attribs.pRenderTarget = pTarget;
    Attribs.SrcRect       = {1, 2, 3, 4};
    ITextureView* pRTV    = pTarget->GetColorRTV();
    ASSERT_NE(pRTV, nullptr);
    constexpr Pixel Expected     = {31, 97, 163, 229};
    const float     ClearColor[] = {Expected[0] / 255.f, Expected[1] / 255.f, Expected[2] / 255.f, Expected[3] / 255.f};
    pContext->SetRenderTargets(1, &pRTV, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->ClearRenderTarget(pRTV, ClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    ASSERT_EQ(pRenderer->ReadPixels(Attribs), RADIENT_STATUS_OK);
    pContext->Flush();

    ASSERT_NO_FATAL_FAILURE(CheckPixels(*pReadback, Attribs.SrcRect, RADIENT_TEXTURE_FORMAT_RGBA8_UNORM, &Expected));
}

} // namespace
