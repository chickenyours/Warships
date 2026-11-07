#pragma once

#include "CoreMinimal.h"

class UTextureRenderTarget2D;

struct OCEANFFT_API FOceanLocalDispatch
{
    static constexpr int32 Resolution = 512;
    static constexpr float Area = 65.f;
    static constexpr float UnitCm = 1500.f;
    static constexpr float CellSize = Area / Resolution;

    static void Execute(UTextureRenderTarget2D* Previous, UTextureRenderTarget2D* Output,
        FIntPoint OriginDelta, FVector2f ShipOffset, FVector2f Heading, FVector2f HalfExtent,
        float ShipDisturbance, float DeltaSeconds);
};
