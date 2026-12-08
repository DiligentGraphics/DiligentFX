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
#include "RadientGPUTestHelpers.hpp"
#include "ColorConversion.h"
#include "GPUTestingEnvironment.hpp"

#include "gtest/gtest.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

using namespace Diligent;
using namespace Diligent::Testing;
using namespace Diligent::Testing::RadientGPUTest;

namespace
{

using Pixel = std::array<Uint8, 4>;

class RadientRenderTextureGPUTest : public ::testing::Test
{
protected:
    static constexpr Uint32      Size = 64;
    static constexpr RadientRect FullTarget{0, 0, Size, Size};
    static constexpr RadientRect Centered{0, 16, Size, 32};
    using Image = std::array<std::array<Pixel, Size>, Size>;

    void TearDown() override
    {
        if (pAssets)
            pAssets->Stop(pContext);
    }

    void CreateTarget(TEXTURE_FORMAT Format, Uint32 AtlasSize = Size)
    {
        GPUTestingEnvironment* const pEnv = GPUTestingEnvironment::GetInstance();
        pDevice                           = pEnv->GetDevice();
        pContext                          = pEnv->GetDeviceContext();

        RadientEngineCreateInfo CI;
        CI.Backend.pDevice            = pDevice;
        CI.Backend.pImmediateContext  = pContext;
        CI.WorkerThreadCount          = 1;
        CI.Resources.TextureAtlasSize = AtlasSize;
        ASSERT_EQ(CreateRadientEngine(CI, &pEngine), RADIENT_STATUS_OK);
        ASSERT_EQ(pEngine->GetAssetManager(&pAssets), RADIENT_STATUS_OK);

        ASSERT_EQ(pEngine->CreateRenderer({}, &pRenderer), RADIENT_STATUS_OK);

        TextureDesc Desc;
        Desc.Name      = "Texture preview";
        Desc.Type      = RESOURCE_DIM_TEX_2D;
        Desc.Width     = Size;
        Desc.Height    = Size;
        Desc.Format    = Format;
        Desc.BindFlags = BIND_RENDER_TARGET;
        pDevice->CreateTexture(Desc, nullptr, &pOutput);
        ASSERT_NE(pOutput, nullptr);
        Desc.Name           = "Texture preview readback";
        Desc.BindFlags      = BIND_NONE;
        Desc.Usage          = USAGE_STAGING;
        Desc.CPUAccessFlags = CPU_ACCESS_READ;
        pDevice->CreateTexture(Desc, nullptr, &pReadback);
        ASSERT_NE(pReadback, nullptr);

        RadientRenderTargetDesc TargetDesc;
        TargetDesc.pColorRTV = pOutput->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
        ASSERT_EQ(pEngine->CreateRenderTarget(TargetDesc, &pTarget), RADIENT_STATUS_OK);
        Attribs.pRenderTarget = pTarget;
    }

    static void AddMip(RadientTextureDataX& Data, const std::vector<Pixel>& Source)
    {
        RadientDataBlobCreateInfo BlobCI;
        BlobCI.pData = Source.data();
        BlobCI.Size  = Source.size() * sizeof(Pixel);
        RefCntAutoPtr<IRadientDataBlob> pBlob;
        ASSERT_EQ(CreateRadientDataBlob(BlobCI, RADIENT_DATA_BLOB_STORAGE_MODE_COPY, &pBlob), RADIENT_STATUS_OK);
        Data.AddMip(pBlob);
    }

    // Start with a 2:1 texture drawn in the default identity mapping.
    // The centered 64x32 image should leave 16 dark gray rows above and below it.
    // The red band stays opaque, the blue region blends with the checkerboard,
    // and the transparent green region shows only the checkerboard.
    void Initialize(Uint32 Width, TEXTURE_FORMAT Format, Bool GenerateMips = False)
    {
        ASSERT_NO_FATAL_FAILURE(CreateTarget(Format));
        SourceWidth = Width;

        // The red top edge exposes vertical flips. Transparent green verifies
        // that RGB is available even at zero alpha.
        const Uint32       Height = Width / 2;
        std::vector<Pixel> Source(Width * Height);
        for (Uint32 Y = 0; Y < Height; ++Y)
        {
            for (Uint32 X = 0; X < Width; ++X)
            {
                Pixel& Texel = Source[Y * Width + X];
                if (Y < Height / 4)
                    Texel = {255, 0, 0, 255};
                else if (X < Width / 2)
                    Texel = {64, 128, 192, 96};
                else
                    Texel = {0, 255, 0, 0};
            }
        }

        RadientTextureDataX Data{Width, Height, RADIENT_TEXTURE_FORMAT_RGBA8_UNORM};
        Data.SetGenerateMips(GenerateMips);
        ASSERT_NO_FATAL_FAILURE(AddMip(Data, Source));
        ASSERT_TRUE(IsPendingOrOK(pAssets->LoadTexture(MakeTextureDataLoadInfo(Data), &pTexture)));

        Attribs.pTexture = pTexture;
        Attribs.IsSRGB   = True;

        ASSERT_NO_FATAL_FAILURE(RenderWhenReady());
        DrawReference(Centered);
        ASSERT_NO_FATAL_FAILURE(ExpectImage());
        const auto Binding = RadientTextureAssetManager::GetTextureBindingIdentity(pTexture);
        ASSERT_TRUE(Binding);
        EXPECT_EQ(Binding.StandaloneResourceId == 0, Width <= Size);
    }

    void RenderWhenReady()
    {
        // The first draw must return PENDING because the upload has not been
        // processed yet. Advancing uploads and retrying should eventually record
        // the draw and return OK without a scene or a BeginFrame()/EndFrame() pair.
        RADIENT_STATUS Status = pRenderer->RenderTexture(Attribs);
        ASSERT_EQ(Status, RADIENT_STATUS_PENDING);
        const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
        while (Status == RADIENT_STATUS_PENDING && std::chrono::steady_clock::now() < Deadline)
        {
            ASSERT_EQ(pAssets->UpdateGPUResources(pContext), RADIENT_STATUS_OK);
            Status = pRenderer->RenderTexture(Attribs);
            pContext->Flush();
            if (Status == RADIENT_STATUS_PENDING)
                TestingEnvironment::YieldExecution(1);
        }
        ASSERT_EQ(Status, RADIENT_STATUS_OK);
    }

    // Tests specify the expected image bounds independently of the renderer's
    // aspect-ratio calculation. Keep the previous image outside the destination.
    void DrawReference(const RadientRect& Bounds)
    {
        const RadientRect Dst    = Attribs.DstRect.Width == 0 ? FullTarget : Attribs.DstRect;
        const bool        Encode = pOutput->GetDesc().Format == TEX_FORMAT_RGBA8_UNORM_SRGB;
        const float4      Red{1, 0, 0, 1};
        const float4      Green{0, 1, 0, 0};
        float4            Blue = float4{64, 128, 192, 96} / 255.f;
        if (Attribs.IsSRGB)
            Blue = SRGBAToLinear(Blue);

        // Each color boundary spans one source texel under magnification.
        // At 1:1 and below, both boundaries fall between output pixels.
        const float TexelWidth  = std::max(1.f, static_cast<float>(Bounds.Width) / static_cast<float>(SourceWidth));
        const float TexelHeight = std::max(1.f, static_cast<float>(Bounds.Height) / static_cast<float>(SourceWidth / 2));
        const auto  Weight      = [](Uint32 Coord, Uint32 Edge, float TexelSize) {
            const float Distance = static_cast<float>(Coord) + 0.5f - static_cast<float>(Edge);
            return std::clamp(0.5f + Distance / TexelSize, 0.f, 1.f);
        };
        const auto Byte = [Encode](float Value) {
            if (Encode)
                Value = LinearToGamma(Value);
            return static_cast<Uint8>(std::lround(Value * 255.f));
        };
        const bool IsGL = pDevice->GetDeviceInfo().IsGLDevice();
        for (Uint32 Y = Dst.Y; Y < Dst.Y + Dst.Height; ++Y)
        {
            // The checkerboard is anchored to the native framebuffer origin.
            const Uint32 Row   = IsGL ? Size - 1 - Y : Y;
            const float  Below = Weight(Y, Bounds.Y + Bounds.Height / 4, TexelHeight);
            for (Uint32 X = Dst.X; X < Dst.X + Dst.Width; ++X)
            {
                Pixel& Result = Expected[Y][X];
                if (X < Bounds.X || X >= Bounds.X + Bounds.Width || Y < Bounds.Y || Y >= Bounds.Y + Bounds.Height)
                {
                    const Uint8 Bar = Byte(0.012f);
                    Result          = {Bar, Bar, Bar, 255};
                    continue;
                }

                const float  Right  = Weight(X, Bounds.X + Bounds.Width / 2, TexelWidth);
                const float4 Color  = lerp(Red, lerp(Blue, Green, Right), Below);
                const auto   Select = [&](RADIENT_TEXTURE_COMPONENT_SWIZZLE Selector, float Identity) {
                    const float Values[] = {Identity, 0.f, 1.f, Color.r, Color.g, Color.b, Color.a};
                    return Values[Selector];
                };
                const auto&  Map = Attribs.Swizzle;
                const float4 Mapped{Select(Map.R, Color.r), Select(Map.G, Color.g),
                                    Select(Map.B, Color.b), Select(Map.A, Color.a)};
                const float  Gray = (X / 8 + Row / 8) % 2 == 0 ? 0.27f : 0.16f;
                for (Uint32 C = 0; C < 3; ++C)
                    Result[C] = Byte(lerp(Gray, Mapped[C], Mapped.a));
                Result[3] = 255;
            }
        }
    }

    void ExpectImage()
    {
        pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
        CopyTextureAttribs Copy;
        Copy.pSrcTexture              = pOutput;
        Copy.SrcTextureTransitionMode = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
        Copy.pDstTexture              = pReadback;
        Copy.DstTextureTransitionMode = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
        pContext->CopyTexture(Copy);
        pContext->WaitForIdle();

        Image                    Pixels;
        MappedTextureSubresource Mapped;
        pContext->MapTextureSubresource(pReadback, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, Mapped);
        ASSERT_NE(Mapped.pData, nullptr);
        for (Uint32 Y = 0; Y < Size; ++Y)
        {
            const Uint32 Row = pDevice->GetDeviceInfo().IsGLDevice() ? Size - 1 - Y : Y;
            std::memcpy(Pixels[Y].data(), static_cast<const Uint8*>(Mapped.pData) + Row * Mapped.Stride, Size * sizeof(Pixel));
        }
        pContext->UnmapTextureSubresource(pReadback, 0, 0);

        // Check every pixel, including the bars and any previous draws outside
        // the destination. Allow an error of up to 2 per 8-bit RGB channel
        // for filtering and sRGB rounding. Alpha must always be 255.
        for (Uint32 Y = 0; Y < Size; ++Y)
        {
            for (Uint32 X = 0; X < Size; ++X)
            {
                for (Uint32 C = 0; C < 3; ++C)
                {
                    ASSERT_NEAR(int{Pixels[Y][X][C]}, int{Expected[Y][X][C]}, 2)
                        << "Pixel (" << X << ", " << Y << "), channel " << C;
                }
                ASSERT_EQ(Pixels[Y][X][3], 255u) << "Pixel (" << X << ", " << Y << "), alpha";
            }
        }
    }

    GPUTestingEnvironment::ScopedReset  AutoReset;
    IRenderDevice*                      pDevice  = nullptr;
    IDeviceContext*                     pContext = nullptr;
    RefCntAutoPtr<IRadientEngine>       pEngine;
    RefCntAutoPtr<IRadientAssetManager> pAssets;
    RefCntAutoPtr<IRadientRenderer>     pRenderer;
    RefCntAutoPtr<ITexture>             pOutput;
    RefCntAutoPtr<ITexture>             pReadback;
    RefCntAutoPtr<IRadientRenderTarget> pTarget;
    RefCntAutoPtr<IRadientTextureAsset> pTexture;
    RadientRenderTextureAttribs         Attribs;
    Uint32                              SourceWidth = 0;
    Image                               Expected{};
};

TEST_F(RadientRenderTextureGPUTest, DisplaysAtlasChannelsOnSRGBTarget)
{
    // Magnify an atlas region. Check every pixel after filtering, swizzling,
    // checkerboard compositing and hardware sRGB encoding, in that order.
    ASSERT_NO_FATAL_FAILURE(Initialize(16, TEX_FORMAT_RGBA8_UNORM_SRGB));
    constexpr auto R    = RADIENT_TEXTURE_COMPONENT_SWIZZLE_R;
    constexpr auto G    = RADIENT_TEXTURE_COMPONENT_SWIZZLE_G;
    constexpr auto B    = RADIENT_TEXTURE_COMPONENT_SWIZZLE_B;
    constexpr auto A    = RADIENT_TEXTURE_COMPONENT_SWIZZLE_A;
    constexpr auto Zero = RADIENT_TEXTURE_COMPONENT_SWIZZLE_ZERO;
    constexpr auto One  = RADIENT_TEXTURE_COMPONENT_SWIZZLE_ONE;

    // Reject out-of-range selectors before recording a draw.
    for (auto Member : {&RadientTextureComponentMapping::R, &RadientTextureComponentMapping::G,
                        &RadientTextureComponentMapping::B, &RadientTextureComponentMapping::A})
    {
        Attribs.Swizzle.*Member = RADIENT_TEXTURE_COMPONENT_SWIZZLE_COUNT;
        EXPECT_EQ(pRenderer->RenderTexture(Attribs), RADIENT_STATUS_INVALID_ARGUMENT);
        Attribs.Swizzle = {};
    }

    // Force opaque RGB, replicate individual channels, isolate metallic-roughness,
    // and route decoded color into alpha while moving source alpha into RGB.
    const RadientTextureComponentMapping Mappings[] = {
        {R, G, B, One},
        {R, R, R, One},
        {G, G, G, One},
        {B, B, B, One},
        {A, A, A, One},
        {Zero, G, B, One},
        {B, A, R, G},
        {One, R, G, Zero},
    };
    for (const auto& Mapping : Mappings)
    {
        SCOPED_TRACE(&Mapping - Mappings);
        Attribs.Swizzle = Mapping;
        ASSERT_EQ(pRenderer->RenderTexture(Attribs), RADIENT_STATUS_OK);
        DrawReference(Centered);
        ASSERT_NO_FATAL_FAILURE(ExpectImage());
    }
}

TEST_F(RadientRenderTextureGPUTest, SwitchesAtlasSlices)
{
    ASSERT_NO_FATAL_FAILURE(Initialize(16, TEX_FORMAT_RGBA8_UNORM));

    // Keep the first allocation alive so a full-size image needs another slice.
    const TestTextureParams             Params{Size, Size};
    const auto                          Blob = MakeTextureDataBlob(1, Params);
    const auto                          Data = MakeTextureData(Blob, Params);
    RefCntAutoPtr<IRadientTextureAsset> pSecond;
    ASSERT_TRUE(IsPendingOrOK(pAssets->LoadTexture(MakeTextureDataLoadInfo(Data), &pSecond)));
    Attribs.pTexture  = pSecond;
    Attribs.IsSRGB    = False;
    Attribs.Swizzle.A = RADIENT_TEXTURE_COMPONENT_SWIZZLE_ONE;
    ASSERT_NO_FATAL_FAILURE(RenderWhenReady());

    // This slice is drawn 1:1, so its RGB values should match the source.
    const void* pData = nullptr;
    ASSERT_EQ(Blob->BeginRead(&pData), RADIENT_STATUS_OK);
    std::memcpy(Expected.data(), pData, sizeof(Expected));
    ASSERT_EQ(Blob->EndRead(), RADIENT_STATUS_OK);
    ASSERT_NO_FATAL_FAILURE(ExpectImage());

    // Switching back should replace the full-size pattern with the original
    // centered image and its bars. A stale slice or UV transform leaves the
    // wrong pattern visible even if both draw calls succeed.
    Attribs.pTexture = pTexture;
    ASSERT_EQ(pRenderer->RenderTexture(Attribs), RADIENT_STATUS_OK);
    DrawReference(Centered);
    ASSERT_NO_FATAL_FAILURE(ExpectImage());
}

TEST_F(RadientRenderTextureGPUTest, DrawsMipmappedAtlasRegionInsideFrame)
{
    // Draw the 32x16 mipmapped texture at half size during an active frame.
    // Its 16x8 RGB preview should replace only the top-left corner of the
    // upper gray bar. The rest of the original RGBA preview must stay intact.
    ASSERT_NO_FATAL_FAILURE(Initialize(32, TEX_FORMAT_RGBA8_UNORM, True));
    Attribs.Swizzle.A = RADIENT_TEXTURE_COMPONENT_SWIZZLE_ONE;
    Attribs.DstRect   = {0, 0, 16, 8};
    ASSERT_TRUE(IsPendingOrOK(pRenderer->BeginFrame({})));
    EXPECT_EQ(pRenderer->RenderTexture(Attribs), RADIENT_STATUS_OK);
    EXPECT_EQ(pRenderer->EndFrame(), RADIENT_STATUS_OK);
    DrawReference(Attribs.DstRect);
    ASSERT_NO_FATAL_FAILURE(ExpectImage());
}

// At 1:1 a checkerboard must stay sharp all the way to each edge, even in
// regions only two or three rows high. At 4:1, each 4x4 square should become
// one pixel, while a repeating black-white-white-black row should average
// to gray. The red channel shows the stored values without sRGB conversion.
TEST_F(RadientRenderTextureGPUTest, PreservesAtlasTexelDetail)
{
    ASSERT_NO_FATAL_FAILURE(CreateTarget(TEX_FORMAT_RGBA8_UNORM, 256));
    Attribs.Swizzle = {RADIENT_TEXTURE_COMPONENT_SWIZZLE_R, RADIENT_TEXTURE_COMPONENT_SWIZZLE_R,
                       RADIENT_TEXTURE_COMPONENT_SWIZZLE_R, RADIENT_TEXTURE_COMPONENT_SWIZZLE_ONE};

    auto CheckPattern = [&](Uint32 Width, Uint32 Height, Uint32 Scale) {
        SCOPED_TRACE(::testing::Message() << Width << "x" << Height << " at 1/" << Scale);
        const bool         Average = Height == 1;
        std::vector<Pixel> Source(Width * Height);
        for (Uint32 Y = 0; Y < Height; ++Y)
        {
            for (Uint32 X = 0; X < Width; ++X)
            {
                const bool White      = Average ? (X % 4 == 1 || X % 4 == 2) : (X / Scale + Y / Scale) % 2 == 0;
                Source[Y * Width + X] = White ? Pixel{255, 255, 255, 255} : Pixel{0, 0, 0, 255};
            }
        }

        RadientTextureDataX Data{Width, Height, RADIENT_TEXTURE_FORMAT_RGBA8_UNORM};
        Data.SetGenerateMips(Scale > 1);
        ASSERT_NO_FATAL_FAILURE(AddMip(Data, Source));
        RefCntAutoPtr<IRadientTextureAsset> pAtlasTexture;
        ASSERT_TRUE(IsPendingOrOK(pAssets->LoadTexture(MakeTextureDataLoadInfo(Data), &pAtlasTexture)));
        Attribs.pTexture = pAtlasTexture;
        Attribs.DstRect  = {0, 0, Width / Scale, std::max(Height / Scale, 1u)};
        ASSERT_NO_FATAL_FAILURE(RenderWhenReady());
        ASSERT_EQ(RadientTextureAssetManager::GetTextureBindingIdentity(pAtlasTexture).StandaloneResourceId, 0u);

        for (Uint32 Y = 0; Y < Attribs.DstRect.Height; ++Y)
        {
            for (Uint32 X = 0; X < Attribs.DstRect.Width; ++X)
            {
                Expected[Y][X] = Average ? Pixel{128, 128, 128, 255} : Source[(Y * Width + X) * Scale];
            }
        }
        ASSERT_NO_FATAL_FAILURE(ExpectImage());
    };

    // Initialize the entire target before overlaying the smaller patterns.
    ASSERT_NO_FATAL_FAILURE(CheckPattern(64, 64, 1));
    ASSERT_NO_FATAL_FAILURE(CheckPattern(64, 32, 1));
    ASSERT_NO_FATAL_FAILURE(CheckPattern(64, 2, 1));
    ASSERT_NO_FATAL_FAILURE(CheckPattern(64, 3, 1));
    ASSERT_NO_FATAL_FAILURE(CheckPattern(128, 8, 4));
    ASSERT_NO_FATAL_FAILURE(CheckPattern(256, 1, 4));
}

// Stretch a non-power-of-two region to 64x64. A horizontal footprint of
// 95/64 texels should interpolate between the two supplied mips. A larger
// footprint must clamp to mip 1 without sampling the unpopulated mip tail.
TEST_F(RadientRenderTextureGPUTest, BlendsOnlyUploadedAtlasMips)
{
    ASSERT_NO_FATAL_FAILURE(CreateTarget(TEX_FORMAT_RGBA8_UNORM, 128));
    RadientTextureDataX Data{95, 7, RADIENT_TEXTURE_FORMAT_RGBA8_UNORM};
    Data.SetGenerateMips(False);
    ASSERT_NO_FATAL_FAILURE(AddMip(Data, std::vector<Pixel>(95 * 7, Pixel{0, 0, 0, 255})));
    ASSERT_NO_FATAL_FAILURE(AddMip(Data, std::vector<Pixel>(47 * 3, Pixel{255, 255, 255, 255})));
    ASSERT_TRUE(IsPendingOrOK(pAssets->LoadTexture(MakeTextureDataLoadInfo(Data), &pTexture)));
    Attribs.pTexture = pTexture;
    Attribs.Swizzle  = {
        RADIENT_TEXTURE_COMPONENT_SWIZZLE_R,
        RADIENT_TEXTURE_COMPONENT_SWIZZLE_R,
        RADIENT_TEXTURE_COMPONENT_SWIZZLE_R,
        RADIENT_TEXTURE_COMPONENT_SWIZZLE_ONE,
    };
    Attribs.PreserveAspectRatio = False;
    ASSERT_NO_FATAL_FAILURE(RenderWhenReady());
    ASSERT_EQ(RadientTextureAssetManager::GetTextureBindingIdentity(pTexture).StandaloneResourceId, 0u);

    const Uint8 Gray = static_cast<Uint8>(std::lround(255.f * std::log2(95.f / Size)));
    for (auto& Row : Expected)
        Row.fill(Pixel{Gray, Gray, Gray, 255});
    ASSERT_NO_FATAL_FAILURE(ExpectImage());

    Attribs.DstRect = {0, 0, 16, 8};
    ASSERT_EQ(pRenderer->RenderTexture(Attribs), RADIENT_STATUS_OK);
    for (Uint32 Y = 0; Y < Attribs.DstRect.Height; ++Y)
        std::fill_n(Expected[Y].begin(), Attribs.DstRect.Width, Pixel{255, 255, 255, 255});
    ASSERT_NO_FATAL_FAILURE(ExpectImage());
}

// A 256x1 or 1x256 texture fits into 64x64 at only a quarter pixel thick.
// Expect one white row or column at index 31, the upper or left central pixel.
// A 64x1 image fits at exactly one pixel and must not cover both central rows.
TEST_F(RadientRenderTextureGPUTest, KeepsThinTexturesVisible)
{
    ASSERT_NO_FATAL_FAILURE(CreateTarget(TEX_FORMAT_RGBA8_UNORM));
    constexpr Pixel White{255, 255, 255, 255};
    constexpr Pixel Gray{3, 3, 3, 255};
    for (const auto& Params : {TestTextureParams{256, 1}, TestTextureParams{1, 256}, TestTextureParams{64, 1}})
    {
        SCOPED_TRACE(::testing::Message() << Params.Width << "x" << Params.Height);
        RadientTextureDataX Data{Params.Width, Params.Height, RADIENT_TEXTURE_FORMAT_RGBA8_UNORM};
        Data.SetGenerateMips(False);
        ASSERT_NO_FATAL_FAILURE(AddMip(Data, std::vector<Pixel>(Params.Width * Params.Height, White)));
        RefCntAutoPtr<IRadientTextureAsset> pThinTexture;
        ASSERT_TRUE(IsPendingOrOK(pAssets->LoadTexture(MakeTextureDataLoadInfo(Data), &pThinTexture)));

        Attribs.pTexture = pThinTexture;
        Attribs.DstRect  = FullTarget;
        ASSERT_NO_FATAL_FAILURE(RenderWhenReady());

        auto CheckImage = [&](Uint32 Center) {
            const auto& Dst = Attribs.DstRect;
            for (Uint32 Y = Dst.Y; Y < Dst.Y + Dst.Height; ++Y)
            {
                for (Uint32 X = Dst.X; X < Dst.X + Dst.Width; ++X)
                {
                    const Uint32 Coord = Params.Width == 1 ? X : Y;
                    Expected[Y][X]     = Coord == Center ? White : Gray;
                }
            }
            ASSERT_NO_FATAL_FAILURE(ExpectImage());
        };
        ASSERT_NO_FATAL_FAILURE(CheckImage(31));

        // The odd-sized rectangle has a unique center at (27, 27). The parts
        // of the previous white line outside the rectangle must remain visible.
        Attribs.DstRect = {7, 5, 41, 45};
        ASSERT_EQ(pRenderer->RenderTexture(Attribs), RADIENT_STATUS_OK);
        ASSERT_NO_FATAL_FAILURE(CheckImage(27));
    }
}

TEST_F(RadientRenderTextureGPUTest, FitsStandaloneTextureAndPreservesSurroundingPixels)
{
    // The 128x64 source exceeds the 64x64 atlas. Stretch it over the entire
    // UNORM target using a linear source view. The blue region should retain
    // the original (64, 128, 192) values without output encoding.
    ASSERT_NO_FATAL_FAILURE(Initialize(128, TEX_FORMAT_RGBA8_UNORM));
    Attribs.pDeviceContext      = pContext;
    Attribs.Swizzle.A           = RADIENT_TEXTURE_COMPONENT_SWIZZLE_ONE;
    Attribs.PreserveAspectRatio = False;
    Attribs.IsSRGB              = False;
    ASSERT_EQ(pRenderer->RenderTexture(Attribs), RADIENT_STATUS_OK);
    DrawReference(FullTarget);

    // Overlay the same texture using its sRGB view. The image should occupy
    // rows 12-27, with eight gray rows above and below it inside the rectangle.
    // Blue should now read back as (13, 55, 134). Every pixel outside the
    // rectangle must retain the stretched image from the previous draw.
    Attribs.DstRect             = {8, 4, 32, 32};
    Attribs.PreserveAspectRatio = True;
    Attribs.IsSRGB              = True;
    ASSERT_EQ(pRenderer->RenderTexture(Attribs), RADIENT_STATUS_OK);
    DrawReference({8, 12, 32, 16});
    ASSERT_NO_FATAL_FAILURE(ExpectImage());

    // Only an all-zero rectangle selects the full target. Reject a zero width
    // with nonzero height and a right edge that would wrap in 32-bit arithmetic.
    Attribs.DstRect = {0, 0, 0, 8};
    EXPECT_EQ(pRenderer->RenderTexture(Attribs), RADIENT_STATUS_INVALID_ARGUMENT);
    Attribs.DstRect = {1, 0, ~0u, 8};
    EXPECT_EQ(pRenderer->RenderTexture(Attribs), RADIENT_STATUS_INVALID_ARGUMENT);
}

} // namespace
