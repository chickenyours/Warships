#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "SourceWakeStamps.generated.h"

class ANavalShip;
class UTexture2D;
class UMaterialInstanceDynamic;
struct FSourceWakeRuntimeData;

/** Original forward wake and propeller surface-foam layers in the ocean material. */
UCLASS(ClassGroup=(Naval), meta=(BlueprintSpawnableComponent))
class WARSHIPS_API USourceWakeStampsComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    USourceWakeStampsComponent();
    virtual ~USourceWakeStampsComponent() override;
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
        FActorComponentTickFunction* ThisTickFunction) override;

    /** Texture is 5 x 192 RGBA32F, nearest/clamp, one stamp per row.
     * 0=centerXYcm,halfXYcm; 1=cosYaw,sinYaw,frame,atlasKind;
     * 2=original tint RGBA; 3=tilingU,V,flipU,V;
     * 4=AABB halfXYcm,layer,ageSeconds. Atlas kinds: 0=Noise,1=Foam,2=Dop.
     * SourceWakeBounds=(minX,minY,maxX,maxY); SourceWakeCount guards unused rows.
     * SourceWakePacketInvSize=(1/5,1/192,0,0). Frame is fixed for a stamp's life.
     */
    void ApplyToMaterial(UMaterialInstanceDynamic* Material) const;
    UFUNCTION(BlueprintCallable, Category="Naval|SourceWake") void ResetStamps();
    UFUNCTION(BlueprintPure, Category="Naval|SourceWake") int32 GetStampCount() const { return UploadedCount; }

    UPROPERTY(EditAnywhere, Category="Naval|SourceWake") bool bEnabled = true;
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake", meta=(ClampMin="16",ClampMax="192")) int32 StampBudget = 192;
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake", meta=(ClampMin="1",ClampMax="60")) float UploadHz = 60.f;

    // Explicit unit adapter: our imported 247.8m ship uses 1500cm/source unit.
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Adapters") float SourceUnitCentimeters = 1500.f;
    // Native CPU size -> vertex halfextent factor remains untraced; isolated here.
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Adapters") float HalfExtentPerSourceSize = 1.f;
    // Original channels are Intensity 0..5; their complete Python feeds remain
    // unresolved. Channel 5's paired curves are neutral at 5, the other channels
    // retain 1. The optional speed feed is an explicit UE adapter.
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Adapters") TArray<float> IntensityChannels;
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Adapters") bool bMapSpeedToIntensity0 = true;
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Adapters") float FullIntensitySpeedKnots = 32.f;
    // Source scalar rate is treated as particles/sec; native accumulator not recovered.
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Adapters") float RateTimeAdapter = 1.f;
    // Source ageScale/ageAuxScale multiply main/tint clocks in this port.
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Adapters") float LifecycleTimeAdapter = 1.f;
    // Source stream/damping curves are retained; velocity composition is a bounded port.
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Adapters") bool bApplySourceVelocityCurves = true;
    /** Calibrated lateral stream speed; source native velocity units remain unresolved. */
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Adapters") float StreamVelocityAdapter = .25f;
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Adapters") float SternFoamWidthAdapter = .82f;
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Adapters") float SternFoamCoverageAdapter = .82f;
    // Source renderers request velocityOriented. The exact native CPU basis is
    // unresolved; this bounded adapter aligns texture axes to measured travel
    // at emission while anchors retain the hull frame. -WakeLegacyOrientation
    // selects the previous hull-heading basis for an isolated visual comparison.
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Adapters") bool bUseVelocityAlignedBasis = true;
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Diagnostics") bool bLogWakeDiagnostics = false;
    // Exact Gneisenau A-hull (GSB017, current demo) *_ep.skel_ext source positions.
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Anchors") FVector BowAnchorSource = FVector(0,0,8.109100341796875);
    UPROPERTY(EditAnywhere, Category="Naval|SourceWake|Anchors") FVector SternAnchorSource = FVector(0,0,-7.717599868774414);

private:
    void CreatePacketTexture();
    void UploadPackets();
    UPROPERTY(Transient) TObjectPtr<ANavalShip> Ship;
    UPROPERTY(Transient) TObjectPtr<UTexture2D> PacketTexture;
    TSharedPtr<FSourceWakeRuntimeData> Runtime;
    FLinearColor PacketBounds = FLinearColor(0,0,0,0);
    int32 UploadedCount = 0;
    float UploadAccumulator = 0.f;
    FVector PreviousPosition = FVector::ZeroVector;
    float PreviousYaw = 0.f;
    float DiagnosticAccumulator = 0.f;
    bool bPacketDumped = false;
    bool bPreviousSternWake = false;
};
