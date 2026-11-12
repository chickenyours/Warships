#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SeaFeedback.generated.h"

class UPointLightComponent;

enum class ENavalFeedback : uint8 { Muzzle, SecondaryMuzzle, ShipHit, GroundHit, WaterImpact };

/** Battle particles tied to the existing firing and first-contact events. */
UCLASS()
class WARSHIPS_API ASeaFeedback : public AActor
{
    GENERATED_BODY()
public:
    ASeaFeedback();
    static void Emit(UWorld* World, const FVector& Location, ENavalFeedback Kind,
        const FVector& Direction, float Strength = 1.f, const FVector& InheritedVelocity = FVector::ZeroVector);
    virtual void BeginPlay() override;
    virtual void Tick(float DeltaSeconds) override;

private:
    ENavalFeedback EffectKind = ENavalFeedback::Muzzle;
    FVector EffectDirection = FVector::ForwardVector;
    FVector InheritedMotion = FVector::ZeroVector;
    float EffectStrength = 1.f;
    float Age = 0.f;
    float LightLifetime = .2f;
    UPROPERTY() TObjectPtr<UPointLightComponent> Flash;
};
