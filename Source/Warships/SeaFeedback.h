#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SeaFeedback.generated.h"

class UStaticMeshComponent;
class UMaterialInstanceDynamic;
class UPointLightComponent;

/** Short-lived battle feedback. Can be replaced by Niagara assets without changing weapon callers. */
UCLASS()
class WARSHIPS_API ASeaFeedback : public AActor
{
    GENERATED_BODY()
public:
    ASeaFeedback();
    static void Emit(UWorld* World, FVector Location, FName Kind, float Strength = 1.f);
    virtual void BeginPlay() override;
    virtual void Tick(float DeltaSeconds) override;

private:
    FName EffectKind;
    float EffectStrength = 1.f;
    float Age = 0.f;
    float Duration = 2.f;
    UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> Particles;
    UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> Materials;
    UPROPERTY() TObjectPtr<UPointLightComponent> Flash;
    TArray<FVector> Velocities;
    TArray<FVector> InitialScales;
};
