#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "NavalWakeComponent.generated.h"

class ANavalShip;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UProceduralMeshComponent;
class UNavalEffectSprites;

/** A wake sample stays in world coordinates after the ship has passed it. */
struct FNavalWakeSample
{
    FVector Position = FVector::ZeroVector;
    FVector Forward = FVector::ForwardVector;
    FVector Right = FVector::RightVector;
    double CreatedAt = 0.0;
    double DistanceAlongTrail = 0.0;
    float WorldSpeed = 0.f;
    float Strength = 0.f;
    int32 Strip = 0;
};

/** Continuous propeller wash, diverging wave bands and bow foam.
 *
 * Mesh vertices are placed on the mean water plane. The water material applies
 * the same FFT displacement as the ocean. UV0.x runs across each ribbon and
 * UV0.y is travelled distance / TextureLength. Vertex colours carry foam
 * strength (R), normalized speed (G), side (B: port=0, centre=.5, starboard=1),
 * and fade (A). Recorded paths follow turns and survive until their foam fades.
 */
UCLASS(ClassGroup=(Naval), meta=(BlueprintSpawnableComponent))
class WARSHIPS_API UNavalWakeComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UNavalWakeComponent();
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
        FActorComponentTickFunction* ThisTickFunction) override;

    UFUNCTION(BlueprintCallable, Category="Naval|Wake")
    void ResetWake();

    UFUNCTION(BlueprintPure, Category="Naval|Wake")
    int32 GetWakeSampleCount() const { return Samples.Num(); }

    /** Write at most 32 oldest-to-newest world-space history points for the
     * ocean material: XY=centimetres, Z=creation time, W=foam strength.
     * Negative W marks a break; shader segments touching a break are omitted.
     */
    void ApplySurfaceParameters(UMaterialInstanceDynamic* Material) const;

    UPROPERTY(EditAnywhere, Category="Naval|Wake")
    bool bCompositeOnOcean = true;

    UPROPERTY(EditAnywhere, Category="Naval|Wake", meta=(ClampMin="1000"))
    float HullLength = 24783.f;

    UPROPERTY(EditAnywhere, Category="Naval|Wake", meta=(ClampMin="200"))
    float HullBeam = 3098.f;

    UPROPERTY(EditAnywhere, Category="Naval|Wake", meta=(ClampMin="100"))
    float SampleSpacing = 250.f;

    UPROPERTY(EditAnywhere, Category="Naval|Wake", meta=(ClampMin="1"))
    float FoamLifetime = 45.f;

    UPROPERTY(EditAnywhere, Category="Naval|Wake", meta=(ClampMin="100"))
    float TextureLength = 3000.f;

    UPROPERTY(EditAnywhere, Category="Naval|Wake")
    float WaterPlaneOffset = 40.f;

    UPROPERTY(EditAnywhere, Category="Naval|Wake|Materials")
    TSoftObjectPtr<UMaterialInterface> RibbonMaterial;

    UPROPERTY(EditAnywhere, Category="Naval|Wake|Materials")
    TSoftObjectPtr<UMaterialInterface> BowMaterial;

private:
    UProceduralMeshComponent* CreateWakeMesh(FName Name);
    void EnsureFallbackMeshes();
    void RecordSample(double Time, const FVector& Position, const FVector& Forward,
        float WorldSpeed, float Strength);
    void BuildRibbons(double Time, const FNavalWakeSample* LiveHead);
    void BuildBow(const FVector& Forward, float Strength, bool bReverse);
    void UpdateBowSpray(float DeltaTime, double Time, const FVector& Forward, float Knots, bool bEmit);

    UPROPERTY(Transient) TObjectPtr<ANavalShip> Ship;
    UPROPERTY(Transient) TObjectPtr<UProceduralMeshComponent> TrailMesh;
    UPROPERTY(Transient) TObjectPtr<UProceduralMeshComponent> BowMesh;
    UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> RibbonMID;
    UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> BowMID;
    UPROPERTY(Transient) TObjectPtr<UNavalEffectSprites> BowSpray;

    TArray<FNavalWakeSample> Samples;
    FNavalWakeSample CurrentHead;
    FVector PreviousShipPosition = FVector::ZeroVector;
    double TrailDistance = 0.0;
    float MeshUpdateTime = 0.f;
    float BowStrength = 0.f;
    float SprayRemainder = 0.f;
    int32 SprayIndex = 0;
    FRandomStream SprayRandom;
    int32 CurrentStrip = 0;
    bool bWasEmitting = false;
    bool bWasReverse = false;
    bool bHasCurrentHead = false;
};
