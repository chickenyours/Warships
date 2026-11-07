#pragma once

#include "CoreMinimal.h"
#include "Components/SceneCaptureComponent2D.h"
#include "OceanPlanarCapture.generated.h"

class UMaterialInstanceDynamic;
class UTextureRenderTarget2D;

/** Actual capture basis, in UE centimeters. Project with this basis, not main-view screen UV. */
struct FOceanPlanarReflectionView
{
    FVector Origin = FVector::ZeroVector;
    FVector Forward = FVector::ForwardVector;
    FVector Right = FVector::RightVector;
    FVector Up = FVector::UpVector;
    FVector FarPlaneCenter = FVector::ZeroVector;
    FVector2D ProjectionScale = FVector2D::UnitVector;
    FMatrix WorldToClip = FMatrix::Identity;
    FIntPoint Size = FIntPoint::ZeroValue;
    float SeaLevelCm = 0.f;
    int32 MipCount = 1;
    bool bValid = false;
};

/**
 * Geometry-only planar reflection adapter. Call explicitly after updating the player camera.
 * The linear HDR render target stores premultiplied scene RGB and INVERSE opacity in A:
 * coverage = 1-A. Empty pixels are (0,0,0,1). This is not WoWS's compressed reflection RT.
 */
UCLASS(ClassGroup = Rendering, meta = (BlueprintSpawnableComponent))
class WARSHIPS_API UOceanPlanarCaptureComponent : public USceneCaptureComponent2D
{
    GENERATED_BODY()

public:
    UOceanPlanarCaptureComponent();

    /** Pass the ocean, shoreline/deformation surfaces, and any sky mesh. Do not hide their whole owner if it also owns the island. */
    void SetExcludedPrimitives(TConstArrayView<UPrimitiveComponent*> Primitives);

    /** Height=0 derives it from MainView.AspectRatio; otherwise the supplied dimensions define the capture aspect. */
    bool CaptureReflection(const FMinimalViewInfo& MainView, float SeaLevelCm,
        int32 Width = 1024, int32 Height = 0, float FarPlaneDistanceCm = 2000000.f);

    UTextureRenderTarget2D* GetReflectionTexture() const { return ReflectionTarget; }
    const FOceanPlanarReflectionView& GetReflectionView() const { return ReflectionView; }

    /** Returns false for points behind the capture or outside its image. UV remains unclamped for shader parity. */
    bool ProjectWorldToUV(const FVector& WorldPosition, FVector2D& OutUV) const;

    /** Sets PlanarReflectionRT, PlanarCaptureOrigin/Forward/Right/Up/FarPlane/Size/Params on a dynamic material. */
    void ApplyToMaterial(UMaterialInstanceDynamic* Material) const;

    /** Cheap deterministic check of the published basis and exact engine view/projection matrix. */
    bool ValidateProjection(FString& OutDetails) const;

    /** Explicit diagnostic readback; blocks for GPU completion. Never call every frame. */
    bool ValidateCoverage(FString& OutDetails, bool bRequireMixedCoverage = true) const;

private:
    bool EnsureTarget(int32 Width, int32 Height);
    void ConfigureShowFlags();

    UPROPERTY(Transient) TObjectPtr<UTextureRenderTarget2D> ReflectionTarget;
    FOceanPlanarReflectionView ReflectionView;
    bool bExclusionsConfigured = false;
    bool bLoggedClipPolicy = false;
};
