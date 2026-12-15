#include "PostFX_Common.fxh"

// A fixed offset per grid cell avoids sampling the same phase of a repeating
// pattern. All channels, including the opacity mask, use the same location.
float2 MaterialSampleOffset(uint2 Cell)
{
    CRNG Rng = InitCRND(Cell, 0u);
    float X = Rand(Rng);
    return float2(X, Rand(Rng));
}
