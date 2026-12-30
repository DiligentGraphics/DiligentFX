#include "SSAOVisibility.slang"
#include "ComputeBlueNoiseTexture.fx"

// Keep the receiver fixed so the only variation comes from the sampling sequence.
// Reproduce the RG8 noise and R8 visibility render targets before averaging frames.
export __extern_cpp float SampleStep(float4x4 Proj, uint2 NoiseCoord, uint FrameIndex)
{
    float2 Noise = SampleRandomVector1D1D(NoiseCoord, FrameIndex);
    Noise = round(Noise * 255.0) / 255.0;
    float Visibility = EvaluateStep(Proj, 256.5, 1.5, 0.615, Noise);
    return round(saturate(Visibility) * 255.0);
}
