#pragma once

#include "CoreMinimal.h"

class UTexture2D;
class UTextureRenderTarget2D;

/** All textures are owned by the caller for the lifetime of the queued dispatch. */
struct FOceanFFTBandDispatch
{
    UTexture2D* H0 = nullptr;
    UTextureRenderTarget2D* Displacement = nullptr;
    UTextureRenderTarget2D* Gradient = nullptr;
    UTextureRenderTarget2D* PreviousGradient = nullptr;
    UTextureRenderTarget2D* Moments = nullptr;
    float PatchLengthMeters = 300.f;
    float Choppiness = -1.7f;
};

/** Positive-sign, unnormalised 256x256 IFFT, matching the source DXBC convention.
 * The initial spectrum uses wrapped frequency ordering, so no final ifftshift is needed.
 */
class OCEANFFT_API FOceanFFTDispatch
{
public:
    static constexpr int32 Resolution = 256;
    static void Execute(const TArray<FOceanFFTBandDispatch>& Bands, float Time,
        float DeltaSeconds, float DepthMeters, float FoamFade, float FoamCoverage, float SpatialUnitToMeters);
};
