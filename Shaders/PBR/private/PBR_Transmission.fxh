#ifndef _PBR_TRANSMISSION_FXH_
#define _PBR_TRANSMISSION_FXH_

#if ENABLE_VOLUME
/// Converts object-space thickness to travel distance along a unit world-space ray.
float GetWorldVolumeThickness(float ObjectSpaceThickness, float3 WorldSpaceRay, float4x4 ObjectToWorld)
{
    float3 X = MATRIX_ROW(ObjectToWorld, 0).xyz;
    float3 Y = MATRIX_ROW(ObjectToWorld, 1).xyz;
    float3 Z = MATRIX_ROW(ObjectToWorld, 2).xyz;

    // These cross products form the columns of the adjugate of the linear transform.
    float3 YZ = cross(Y, Z);
    float3 ZX = cross(Z, X);
    float3 XY = cross(X, Y);

    // The inverse is the adjugate divided by the determinant. Defer that division
    // so the object-space ray length is scaled by the absolute determinant.
    float3 ScaledObjectRay = float3(dot(WorldSpaceRay, YZ), dot(WorldSpaceRay, ZX), dot(WorldSpaceRay, XY));
    float  ScaledRayLength = length(ScaledObjectRay);
    float  Determinant     = dot(X, YZ);

    return ScaledRayLength > 0.0 ? ObjectSpaceThickness * abs(Determinant) / ScaledRayLength : 0.0;
}
#endif

float GetTransmissionWeight(in SurfaceShadingInfo Shading, in SurfaceLightingInfo Lighting)
{
#if USE_IBL
    float TransmissionScale = Lighting.IBLTransmissionScale;
#else
    // Without the GGX lookup, estimate base-layer reflection with analytical Fresnel.
    SurfaceReflectanceInfo Srf = Shading.BaseLayer.Srf;
    float3 Reflectance = SchlickReflection(Shading.BaseLayer.NdotV, Srf.Reflectance0, Srf.Reflectance90);
#   if ENABLE_IRIDESCENCE
    Reflectance = lerp(Reflectance, Srf.IridescenceFresnel, Srf.IridescenceFactor);
#   endif
    float TransmissionScale = saturate(GetUnreflectedEnergy(Reflectance, 1.0));
#endif

#if ENABLE_SHEEN
    TransmissionScale *= GetSheenAlbedoScaling(Shading.Sheen);
#endif

    // Only the dielectric fraction transmits, even though we reuse the mixed reflectance.
    return Shading.Transmission * (1.0 - Shading.BaseLayer.Metallic) * TransmissionScale;
}

float3 GetTransmittedRadiance(in SurfaceShadingInfo Shading,
                              in float3             BaseColor,
                              in float2             PixelPos,
                              in float4x4           NodeMatrix,
                              in Texture2D          TransmissionBuffer,
                              in SamplerState       TransmissionBuffer_sampler,
                              in float              TransmissionBufferLastMip)
{
    float IOR = g_Material.Basic.IOR_or_SpecularFactorR;
    // Zero represents an infinite IOR.
    float Eta = IOR > 0.0 ? 1.0 / max(IOR, 1.0) : 0.0;
    float2 UV = PixelPos * g_Frame.Camera.f4ViewportSize.zw;

#if ENABLE_VOLUME
    if (Shading.VolumeThickness > 0.0)
    {
        float3 Ray = Eta == 1.0 ? -Shading.View : refract(-Shading.View, Shading.BaseLayer.Normal, Eta);
        float Distance = GetWorldVolumeThickness(Shading.VolumeThickness, Ray, NodeMatrix);
        if (Eta != 1.0)
        {
            float4 ExitPos = mul(float4(Shading.Pos + Ray * Distance, 1.0), g_Frame.Camera.mViewProj);
            if (ExitPos.w > 0.0 && ExitPos.z >= NDC_MIN_Z * ExitPos.w && ExitPos.z <= ExitPos.w)
            {
                float2 ExitUV = NormalizedDeviceXYToTexUV(ExitPos.xy / ExitPos.w);
                if (all(GreaterEqual(ExitUV, float2(0.0, 0.0))) && all(LessEqual(ExitUV, float2(1.0, 1.0))))
                {
                    UV = ExitUV;
                }
            }
        }

        // The importer stores the unspecified (infinite) attenuation distance as FLT_MAX.
        float AttenuationDistance = g_Material.Volume.AttenuationDistance;
        if (Distance > 0.0 && AttenuationDistance > 0.0 && AttenuationDistance < 3.402823466e38)
        {
            float3 Color = float3(g_Material.Volume.AttenuationColorR, g_Material.Volume.AttenuationColorG, g_Material.Volume.AttenuationColorB);
            BaseColor *= pow(saturate(Color), float3(1.0, 1.0, 1.0) * (Distance / AttenuationDistance));
        }
    }
#endif

    // Microfacets spread the transmitted ray more as the two indices diverge.
    float Lod = Shading.BaseLayer.Srf.PerceptualRoughness * sqrt(1.0 - Eta) * TransmissionBufferLastMip;
    float3 Background = TransmissionBuffer.SampleLevel(TransmissionBuffer_sampler, UV, Lod).rgb;
    return Background * BaseColor;
}

#endif // _PBR_TRANSMISSION_FXH_
