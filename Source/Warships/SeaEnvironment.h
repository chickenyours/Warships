#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SeaEnvironment.generated.h"

class UProceduralMeshComponent;
class UAudioComponent;
class UMaterialInstanceDynamic;
class USpectralOceanComponent;
class UTextureRenderTarget2D;
class UTextureRenderTargetCube;
class USceneCaptureComponentCube;
class UStaticMeshComponent;
class UOceanPlanarCaptureComponent;
class ANavalShip;
class ASkyLight;

/** Runtime sea-trial environment. Wave sampling and the ocean shader share the same coefficients. */
UCLASS()
class WARSHIPS_API ASeaEnvironment : public AActor
{
    GENERATED_BODY()
public:
    ASeaEnvironment();
    virtual void BeginPlay() override;
    virtual void Tick(float DeltaSeconds) override;

    static double WaterHeight(const FVector& Position, double Time);
    static FVector WaterNormal(const FVector& Position, double Time);
    static double MaximumWaveHeight();
    static void ApplyWaterMaterial(UMaterialInstanceDynamic* Material);
    /** Recapture the current sky dome for water reflection and ship ambient light. Call after weather changes. */
    UFUNCTION(BlueprintCallable, Category="Naval|Ocean") void RefreshSkyLighting();

private:
    void BuildOcean();
    void BuildIsland();
    void BuildLighting();
    void UpdateLocalWater(const ANavalShip& Ship, float DeltaSeconds);

    UPROPERTY(VisibleAnywhere) TObjectPtr<UProceduralMeshComponent> Ocean;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UProceduralMeshComponent> Island;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UProceduralMeshComponent> Shoreline;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UAudioComponent> OceanAudio;
    UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> OceanMaterial;
    UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> SourceSky;
    UPROPERTY(VisibleAnywhere) TObjectPtr<USceneCaptureComponentCube> SkyCubeCapture;
    UPROPERTY(Transient) TObjectPtr<UTextureRenderTargetCube> SkyCubeTarget;
    UPROPERTY(Transient) TObjectPtr<ASkyLight> SkyLightActor;
    int32 SkyCubeWarmupFrames = 0;
    UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> FarWater;
    FVector FarWaterOffset = FVector::ZeroVector;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UOceanPlanarCaptureComponent> PlanarCapture;
    UPROPERTY(VisibleAnywhere) TObjectPtr<USpectralOceanComponent> SpectralOcean;
    UPROPERTY(Transient) TObjectPtr<UTextureRenderTarget2D> LocalWaterFields[2];
    FIntPoint LocalWaterCell = FIntPoint::ZeroValue;
    int32 LocalWaterReadIndex = 0;
    float LocalWaterMovingTime = 0.f;
    bool bLocalWaterValidated = false;
    bool bPlanarValidated = false;
    TArray<float> FrameTimes;
    float FrameProfileElapsed = 0.f;
};
