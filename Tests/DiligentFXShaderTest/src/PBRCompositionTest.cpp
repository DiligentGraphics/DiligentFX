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

#include <cmath>
#include "ShaderTest.hpp"

namespace
{

using namespace ShaderTest;

namespace WithIBL
{
#include <PBRCompositionIBL.inc>
}

namespace WithoutIBL
{
#include <PBRCompositionNoIBL.inc>
}

namespace Anisotropy
{
#include <PBRNormalMappedAnisotropy.inc>
}

namespace AnisotropyUV
{
#include <PBRAnisotropyUV.inc>
}

namespace Float3Tangent
{
#include <PBRAnisotropyFloat3Tangent.inc>
}

namespace Float4Tangent
{
#include <PBRAnisotropyFloat4Tangent.inc>
}

namespace PackedNormals
{
#include <PBRPackedNormals.inc>
}

namespace PackedNormalsMorph
{
#include <PBRPackedNormalsMorph.inc>
}

// Decode SNORM16 pairs from WriteOctahedralNormals on both hemispheres and at the reserved corner.
TEST(PBRComposition, OctahedralNormals)
{
    using PackedNormals::TransformNormal;
    ExpectNear(TransformNormal({0, 0}), {0, 0, 1});
    ExpectNear(TransformNormal({-1, 0}), {-1, 0, 0});
    ExpectNear(TransformNormal({0, 1}), {0, 1, 0});
    ExpectNear(TransformNormal({1, 1}), {0, 0, -1});
    ExpectNear(TransformNormal({-1, -1}), {0, 0, 0});

    const float Upper = 1.0f / std::sqrt(14.0f);
    const float Lower = 1.0f / std::sqrt(6.0f);
    ExpectNear(TransformNormal({5461 / 32767.f, -10922 / 32767.f}), {Upper, -2 * Upper, 3 * Upper}, 5e-5f);
    ExpectNear(TransformNormal({-16384 / 32767.f, 24575 / 32767.f}), {-Lower, 2 * Lower, -Lower}, 5e-5f);
    ExpectNear(TransformNormal({16384 / 32767.f, -24575 / 32767.f}), {Lower, -2 * Lower, -Lower}, 5e-5f);
}

// Adding a unit Z delta to a unit equatorial normal must tilt it by 45 degrees.
TEST(PBRComposition, OctahedralNormalMorph)
{
    float Delta[] = {0, 0, 1};
    ExpectNear(PackedNormalsMorph::TransformNormal({16384 / 32767.f, 16384 / 32767.f}, {Delta, 3}),
               {0.5f, 0.5f, std::sqrt(0.5f)}, 5e-5f);
    ExpectNear(PackedNormalsMorph::TransformNormal({-1, -1}, {Delta, 3}), {0, 0, 1});
}

using PixelShader = decltype(&WithIBL::ShadePixel);

struct Pixel
{
    float3 BaseColor        = {1, 1, 1};
    float  IOR              = 1;
    float  Transmission     = 1;
    float  Thickness        = 0;
    float  RedSheen         = 0;
    float  Clearcoat        = 0;
    int    LightCount       = 0;
    float  LastMip          = 0;
    float2 PreintegratedGGX = {1, 0};
    float3 PrefilteredEnv   = {1, 1, 1};
    float3 Position         = {0, 0, 1};
    bool   Orthographic     = false;

    float3 Shade(PixelShader Shader, ITexture& Background) const
    {
        ConstantTexture GGX{SLANG_TEXTURE_2D, {PreintegratedGGX.x, PreintegratedGGX.y, 0, 0}};
        ConstantTexture Sheen{SLANG_TEXTURE_2D, {0.5f, 0, 0, 0}};
        ConstantTexture Irradiance{SLANG_TEXTURE_CUBE, {1, 1, 1, 1}};
        ConstantTexture Prefiltered{SLANG_TEXTURE_CUBE, {PrefilteredEnv.x, PrefilteredEnv.y, PrefilteredEnv.z, 1}};
        return Shader(BaseColor, IOR, Transmission, Thickness, RedSheen, Clearcoat, LightCount, LastMip,
                      Position, Orthographic, {&Background}, {&GGX}, {&Sheen}, {&Irradiance}, {&Prefiltered}, {});
    }
};

// A white diffuse surface receives the white light first, then an additional red light.
TEST(PBRComposition, PunctualLightAccumulation)
{
    ConstantTexture Background{SLANG_TEXTURE_2D, {0, 0, 0, 1}};
    Pixel           Surface;
    Surface.Transmission = 0;
    Surface.LightCount   = 0;
    ExpectNear(Surface.Shade(WithoutIBL::ShadePixel, Background), {0, 0, 0});
    Surface.LightCount = 1;
    ExpectNear(Surface.Shade(WithoutIBL::ShadePixel, Background), {1, 1, 1});
    Surface.LightCount = 2;
    ExpectNear(Surface.Shade(WithoutIBL::ShadePixel, Background), {2, 1, 1});
}

// Tilt the normal along the bitangent. The half-vector stays perpendicular
// to the tangent, so changing its roughness scales the response by alphaB / alphaT.
TEST(PBRComposition, NormalMappedAnisotropy)
{
    constexpr float Z    = 0.995f;
    const float     Tilt = std::sqrt(1 - Z * Z);
    const float3    TSNormal{0, Tilt, Z};
    for (float Strength : {0.0f, 0.1f, 0.25f, 0.5f})
    {
        SCOPED_TRACE(Strength);
        float       Isotropic = 0;
        const float Lighting  = Anisotropy::ShadeMetal(Strength, 0, {0, 0, 1}, TSNormal, &Isotropic);
        const float AlphaT    = 0.01f + 0.99f * Strength * Strength;
        EXPECT_NEAR(Isotropic, 0.0788066f, 2e-6f);
        EXPECT_NEAR(Lighting, Isotropic * 0.01f / AlphaT, 2e-6f);
    }
}

// Rotating the normal tilt and anisotropy together leaves the highlight unchanged.
TEST(PBRComposition, RotatedNormalMappedAnisotropy)
{
    constexpr float Z         = 0.995f;
    const float     Tilt      = std::sqrt(1 - Z * Z);
    const float     Rotation  = std::atan2(0.8f, 0.6f);
    float           Isotropic = 0;
    const float     AlongX    = Anisotropy::ShadeMetal(0.25f, 0, {0, 0, 1}, {Tilt, 0, Z}, &Isotropic);
    const float     Rotated   = Anisotropy::ShadeMetal(0.25f, Rotation, {0, 0, 1}, {0.6f * Tilt, 0.8f * Tilt, Z}, &Isotropic);
    EXPECT_GT(AlongX, Isotropic);
    EXPECT_NEAR(Rotated, AlongX, 1e-5f * AlongX);
}

// A normal parallel to the original tangent leaves no direction to project.
// A quarter turn of the frame must still preserve the smooth specular peak.
TEST(PBRComposition, NormalAlongAnisotropyTangent)
{
    float       Isotropic = 0;
    const float Lighting  = Anisotropy::ShadeMetal(0, 0, {1, 0, 0}, {1, 0, 0}, &Isotropic);
    EXPECT_GT(Isotropic, 0);
    EXPECT_NEAR(Lighting, Isotropic, 1e-5f * Isotropic);
}

// At 45 degrees, mirroring V swaps the two diagonal axes. Tilting the normal
// toward X rotates both axes by the same angle about Y.
TEST(PBRComposition, AnisotropyHandedness)
{
    const float Diagonal = std::sqrt(0.5f);
    for (const float3& Normal : {float3{0, 0, 1}, float3{0.6f, 0, 0.8f}})
    {
        for (float Sign : {1.f, -1.f})
        {
            SCOPED_TRACE(Sign);
            const float3 Expected{Normal.z * Diagonal, Sign * Diagonal, -Normal.x * Diagonal};
            ExpectNear(Float4Tangent::AnisotropyAxis(Normal, Sign, 1), Expected);
            ExpectNear(Anisotropy::AnisotropyAxis(Normal, Sign, 1), Expected);
        }
    }
}

// Without a normal map, changing UV1 must not flip the axis reconstructed from UV0.
TEST(PBRComposition, AnisotropyUVSelection)
{
    const float  Diagonal = std::sqrt(0.5f);
    const float3 PositiveV{Diagonal, -Diagonal, 0};
    const float3 NegativeV{Diagonal, Diagonal, 0};
    float        Selector = 0;
    ExpectNear(AnisotropyUV::AnisotropyAxis(0.25f, 0.25f, -1, &Selector), PositiveV);
    ExpectNear(AnisotropyUV::AnisotropyAxis(0.25f, 1.f, -1, &Selector), PositiveV);
    EXPECT_EQ(Selector, -1.f);
    ExpectNear(AnisotropyUV::AnisotropyAxis(-0.25f, -1.f, -1, &Selector), NegativeV);

    // An explicit normal map selector still controls the tangent frame.
    ExpectNear(AnisotropyUV::AnisotropyAxis(0.25f, -1.f, 0, &Selector), PositiveV);
    ExpectNear(AnisotropyUV::AnisotropyAxis(0.25f, -1.f, 1, &Selector), NegativeV);
}

// Mirroring the model reverses the sign once, cancelling an authored or UV mirror.
TEST(PBRComposition, MirroredAnisotropyTransform)
{
    const float Diagonal = std::sqrt(0.5f);
    for (const float3& Normal : {float3{0, 0, 1}, float3{0, 0.6f, 0.8f}})
    {
        for (float Sign : {1.f, -1.f})
        {
            SCOPED_TRACE(Sign);
            const float3 Expected{Diagonal, -Sign * Normal.z * Diagonal, -Normal.y * Diagonal};
            ExpectNear(Float4Tangent::AnisotropyAxis(Normal, Sign, -1), Expected);
            ExpectNear(Anisotropy::AnisotropyAxis(Normal, Sign, -1), Expected);
        }
    }
}

// A three-component vertex input has implicit positive handedness before transformation.
TEST(PBRComposition, LegacyAnisotropyTangent)
{
    const float3 Normal{0.6f, 0, 0.8f};
    for (float ScaleY : {1.f, -1.f})
    {
        ExpectNear(Float3Tangent::AnisotropyAxis(Normal, 1, ScaleY),
                   Float4Tangent::AnisotropyAxis(Normal, 1, ScaleY));
    }
}

// Without lights or IBL, glass still transmits the tinted background at its material weight.
TEST(PBRComposition, TransmissionWithoutLights)
{
    ConstantTexture Background{SLANG_TEXTURE_2D, {0.25f, 0.6f, 0.75f, 1}};
    Pixel           Glass;
    Glass.BaseColor = {0.8f, 0.5f, 0.2f};
    ExpectNear(Glass.Shade(WithoutIBL::ShadePixel, Background), {0.2f, 0.3f, 0.15f});
    Glass.Transmission = 0.5f;
    ExpectNear(Glass.Shade(WithoutIBL::ShadePixel, Background), {0.1f, 0.15f, 0.075f});

    // Two attenuation distances multiply each channel by its squared attenuation color.
    Glass.Thickness = 2;
    ExpectNear(Glass.Shade(WithoutIBL::ShadePixel, Background), {0.025f, 0.15f, 0.0046875f});
}

// Even when no reflected lighting is evaluated, the sheen lookup must run
// to attenuate transmission by 1 - 0.8 * 0.5.
TEST(PBRComposition, SheenWithoutLights)
{
    ConstantTexture White{SLANG_TEXTURE_2D, {1, 1, 1, 1}};
    Pixel           Glass;
    Glass.RedSheen = 0.8f;
    ExpectNear(Glass.Shade(WithoutIBL::ShadePixel, White), {0.6f, 0.6f, 0.6f});
}

// The frame exposes four of the nine mips. At IOR 4/3, the shader samples
// halfway to the last available mip and reflects 1/49 at normal incidence.
TEST(PBRComposition, TransmissionLastMip)
{
    SampleLocationTexture Background;
    Pixel                 Glass;
    Glass.LastMip = 3;
    Glass.IOR     = 4.0f / 3;
    ExpectNear(Glass.Shade(WithoutIBL::ShadePixel, Background), {24.0f / 49, 24.0f / 49, 72.0f / 49});
}

// The black channel isolates reflected IBL, while the white channel must
// recover all remaining energy from the transmission buffer.
TEST(PBRComposition, TransmissionWithIBL)
{
    ConstantTexture Background{SLANG_TEXTURE_2D, {0, 0.5f, 1, 1}};
    Pixel           Glass;
    Glass.IOR              = 1.5f;
    Glass.PreintegratedGGX = {0.4f, 0.1f};

    // The first bounce reflects 0.04 * 0.4 + 0.1. Each subsequent bounce
    // retains half the average Fresnel (3/35).
    constexpr float Reflected = 0.116f / (1.0f - 3.0f / 70);
    ExpectNear(Glass.Shade(WithIBL::ShadePixel, Background), {Reflected, (1 + Reflected) / 2, 1});
}

// Black glass isolates specular reflection. A unit-roughness surface reflects
// F0/4 under the normal light plus F0 times the colored prefiltered radiance.
TEST(PBRComposition, SpecularReflection)
{
    ConstantTexture Background{SLANG_TEXTURE_2D, {1, 1, 1, 1}};
    Pixel           Glass;
    Glass.BaseColor      = {0, 0, 0};
    Glass.LightCount     = 1;
    Glass.IOR            = 1.5f;
    Glass.PrefilteredEnv = {0.25f, 0.5f, 1};
    for (float Transmission : {0.0f, 0.5f, 1.0f})
    {
        SCOPED_TRACE(Transmission);
        Glass.Transmission = Transmission;
        ExpectNear(Glass.Shade(WithoutIBL::ShadePixel, Background), {0.01f, 0.01f, 0.01f});
        ExpectNear(Glass.Shade(WithIBL::ShadePixel, Background), {0.02f, 0.03f, 0.05f});
    }
}

// Red sheen leaves 60% of the underlying light. The half-strength coat passes
// 98% of that, including the background, and contributes its own reflection.
TEST(PBRComposition, LayeredTransmission)
{
    ConstantTexture Black{SLANG_TEXTURE_2D, {0, 0, 0, 1}};
    ConstantTexture White{SLANG_TEXTURE_2D, {1, 1, 1, 1}};
    Pixel           Glass;
    Glass.Transmission = 0.5f;
    Glass.RedSheen     = 0.8f;
    Glass.Clearcoat    = 0.5f;
    Glass.LightCount   = 1;
    for (PixelShader Shader : {WithoutIBL::ShadePixel, WithIBL::ShadePixel})
    {
        const bool IBL = Shader == WithIBL::ShadePixel;
        SCOPED_TRACE(IBL);
        const float3 Reflected = Glass.Shade(Shader, Black);
        // Green and blue have no sheen reflection. Each light source contributes
        // 0.5 * 0.6 * 0.98 in diffuse plus its clearcoat specular term.
        constexpr float Fraction = 0.5f * 0.6f * 0.98f;
        const float     Expected = Fraction + 0.005f + (IBL ? Fraction + 0.02f : 0);
        EXPECT_NEAR(Reflected.y, Expected, 1e-6f);
        EXPECT_NEAR(Reflected.z, Expected, 1e-6f);
        ExpectNear(Glass.Shade(Shader, White), {Reflected.x + Fraction, Expected + Fraction, Expected + Fraction});
    }
}

// Moving across a flat surface changes the view-dependent highlight only in perspective.
TEST(PBRComposition, OrthographicReflection)
{
    ConstantTexture Background{SLANG_TEXTURE_2D, {0, 0, 0, 1}};
    Pixel           Surface;
    Surface.BaseColor    = {0, 0, 0};
    Surface.IOR          = 1.5f;
    Surface.Transmission = 0;
    Surface.LightCount   = 1;
    Surface.Orthographic = true;
    const float3 Center  = Surface.Shade(WithoutIBL::ShadePixel, Background);
    ExpectNear(Center, {0.01f, 0.01f, 0.01f});
    Surface.Position = {4.0f / 3, 0, 1};
    ExpectNear(Surface.Shade(WithoutIBL::ShadePixel, Background), Center);
    Surface.Orthographic = false;
    EXPECT_GT(Surface.Shade(WithoutIBL::ShadePixel, Background).x, Center.x);
}

} // namespace
