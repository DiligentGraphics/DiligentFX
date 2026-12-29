#ifndef _SCREEN_SPACE_AMBIENT_OCCLUSION_STRUCTURES_FXH_
#define _SCREEN_SPACE_AMBIENT_OCCLUSION_STRUCTURES_FXH_

#ifndef __cplusplus
#   include "ShaderDefinitions.fxh"
#elif !defined(_SHADER_DEFINITIONS_FXH_)
#   error "Include ShaderDefinitions.fxh before including this file"
#endif

// Maximum mip level of depth buffer used in XeGTAO algorithm
#define SSAO_DEPTH_PREFILTERED_MAX_MIP 4

// Maximum mip level of history buffer used in the resampled history step
#define SSAO_DEPTH_HISTORY_CONVOLUTED_MAX_MIP 4

// Maximum number of frames using the fixed history buffer
#define SSAO_OCCLUSION_HISTORY_MAX_FRAMES_WITH_HISTORY_FIX 4

// Maximum number of frames using denoiser
#define SSAO_OCCLUSION_HISTORY_MAX_FRAMES_WITH_DENOISING 8

// Default number of angular slices when the shader is compiled without an override.
#ifndef SSAO_SLICE_COUNT
#   define SSAO_SLICE_COUNT 3
#endif

// Default number of radial samples on each side of a slice.
#ifndef SSAO_SAMPLES_PER_SLICE
#   define SSAO_SAMPLES_PER_SLICE 3
#endif

// Number of hemisphere-slice sectors encoded in the visibility bitmask (must fit in a 32-bit uint)
#define SSAO_BITMASK_SECTOR_COUNT 32

// Number of samples on the Poisson disc used in the spatial reconstruction step
#define SSAO_SPATIAL_RECONSTRUCTION_SAMPLES 8

// Sets the sigma in Gaussian weighting for points on the Poisson disk at the spatial reconstruction step
#define SSAO_SPATIAL_RECONSTRUCTION_SIGMA 0.9

// Sets the sigma of depth component in the bilateral upsampling step
#define SSAO_BILATERAL_UPSAMPLING_DEPTH_SIGMA 0.0075

// Use the slope fallback when the total bilateral weight is at or below this threshold.
#define SSAO_BILATERAL_UPSAMPLING_MIN_WEIGHT_SUM 1e-8

// Defines the threshold for pixel velocity difference that determines whether a pixel is considered to have "no history" in the temporal accumulation step
#define SSAO_TEMPORAL_MOTION_VECTOR_DIFF_FACTOR 128.0

// Sets the minimum value for the variance gamma in the temporal accumulation step
#define SSAO_TEMPORAL_MIN_VARIANCE_GAMMA 0.5

// Sets the maximum value for the variance gamma in the temporal accumulation step
#define SSAO_TEMPORAL_MAX_VARIANCE_GAMMA 2.5

// Determines the similarity of the depth in the current and previous frame to calculate the disoclusion in the temporal accumulation step
#define SSAO_DISOCCLUSION_DEPTH_THRESHOLD 0.01

// Maximum history length in the temporal accumulation step.
// Higher values reduce noise for the price of increased ghosting.
#define SSAO_MAX_HISTORY_LENGTH 16.0

// Ambient occlusion algorithm (ScreenSpaceAmbientOcclusionAttribs::Algorithm)
#define SSAO_ALGORITHM_GTAO 0
#define SSAO_ALGORITHM_HBAO 1
#define SSAO_ALGORITHM_VBAO 2

struct ScreenSpaceAmbientOcclusionAttribs
{
    // The value defines world space radius of ambient occlusion
    float EffectRadius                DEFAULT_VALUE(1.0f);

    // Gently reduces sample impact as it gets out of the 'Effect radius' bounds
    float EffectFalloffRange          DEFAULT_VALUE(0.615f);

    // Use different value as compared to the ground truth radius to counter inherent screen space biases
    float RadiusMultiplier            DEFAULT_VALUE(1.457f);

    // Controls the main trade-off between performance (memory bandwidth) and quality (temporal stability is the first affected, thin objects next)
    float DepthMIPSamplingOffset      DEFAULT_VALUE(3.3f);

    // Maximum weight of reprojected occlusion in the temporal blend, in the [0, 1] range.
    float TemporalStabilityFactor     DEFAULT_VALUE(15.f / 16.f);

    // Controls the kernel size in the spatial reconstruction step. Increasing the value increases the deviation from the ground truth but reduces the noise
    float SpatialReconstructionRadius DEFAULT_VALUE(4.0f);
    
    // If this parameter is set to true, the current frame will be written to the current history buffer without interpolation with the previous history buffer
    BOOL  ResetAccumulation           DEFAULT_VALUE(FALSE);
    
    // The parameter is responsible for adjusting the intensity of SSAO with time
    float AlphaInterpolation          DEFAULT_VALUE(1.0);

    // View-space occluder thickness used by the visibility bitmask method. Larger values let more light pass behind thin surfaces
    float BitmaskThickness            DEFAULT_VALUE(0.5f);

    // Ambient occlusion algorithm (SSAO_ALGORITHM_GTAO / SSAO_ALGORITHM_HBAO / SSAO_ALGORITHM_VBAO)
    uint  Algorithm                   DEFAULT_VALUE(SSAO_ALGORITHM_GTAO);

    // Number of angular slices sampled per pixel, in the [2, 4] range.
    uint  SliceCount                  DEFAULT_VALUE(SSAO_SLICE_COUNT);

    // Number of radial samples on each side of a slice, in the [2, 4] range.
    uint  SamplesPerSlice             DEFAULT_VALUE(SSAO_SAMPLES_PER_SLICE);
};

#ifdef CHECK_STRUCT_ALIGNMENT
    CHECK_STRUCT_ALIGNMENT(ScreenSpaceAmbientOcclusionAttribs);
#endif

#endif //_SCREEN_SPACE_AMBIENT_OCCLUSION_STRUCTURES_FXH_
