#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Engine/DataAsset.h"
#include "SpectralOceanComponent.generated.h"

class UTexture2D;
class UTextureCube;
class UTextureRenderTarget2D;
class UMaterialInstanceDynamic;

USTRUCT(BlueprintType)
struct FNavalSpectrumBand
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float PatchLength = 300.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float WindMultiplier = 1.409f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float Fetch = 200.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float Amplitude = .75f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float PeakEnhancement = 3.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float SpreadBlend = .84f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float Swell = .355f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float Choppiness = 1.7f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float MinimumWaveLength = 12.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float MaximumWaveLength = 300.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float WindAngleOffset = 0.f;
};

/** Recovered source parameters are separate from the explicitly calibrated UE unit mapping. */
UCLASS(BlueprintType)
class WARSHIPS_API UOceanSpectrumProfile : public UDataAsset
{
    GENERATED_BODY()
public:
    UOceanSpectrumProfile();
    UPROPERTY(EditAnywhere, BlueprintReadWrite) TArray<FNavalSpectrumBand> Bands;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float BaseWindSpeed = 7.5f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float FetchScale = 1000.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float SpectrumUnitCentimeters = 100.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float HeightScale = .5f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float WindAngleDegrees = 117.6f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float Depth = 215.998f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float FoamFadeRate = .65f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float FoamCoverage = .3595f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float FoamHats = 1.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) int32 Seed = 192314;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) bool bUseSourceBandWindows = false;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FNavalSpectrumBand LargeWave;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float SpectrumIntersection = 6.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float WaveTimeScale = 1.f;
    /** Legacy appearance data retained for old materials; density foam uses its own material controls. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor FoamFilaments = FLinearColor(18.f,.64f,.16f,1.35f);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float WindRippleStrength = .45f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) TObjectPtr<UTextureCube> ReflectionProbe;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor Variation = FLinearColor(.367f,.75f,.703f,2.5f);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor VariationExtra = FLinearColor(0,.5f,0,2.f);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor FoamSurface = FLinearColor(1,1,.5f,.59f);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor WaterOptics = FLinearColor(.71f,.25f,.707f,0);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor AbsorptionPerCm = FLinearColor(.004873196f,.002274158f,.001993580f,0);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor Turbidity = FLinearColor(0,.272f,.6538f,.7f);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor SolarColor = FLinearColor(3,3,3,1);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor SolarAngles = FLinearColor(222,38,.53f,0);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float GlitterIntensity = .15f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float GlitterGlossiness = .65f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float AmbientMultiplier = .55f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FName SourcePreset;
};

/** GPU spectrum/IFFT and inexpensive same-spectrum buoyancy queries. */
UCLASS(ClassGroup=(Naval), meta=(BlueprintSpawnableComponent))
class WARSHIPS_API USpectralOceanComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    USpectralOceanComponent();
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void TickComponent(float Dt, ELevelTick Type, FActorComponentTickFunction* Tick) override;
    void ApplyToMaterial(UMaterialInstanceDynamic* Material) const;
    void ApplyAppearance(UMaterialInstanceDynamic* Material) const;
    double SampleHeight(const FVector& WorldPosition, double Time) const;
    FVector SampleNormal(const FVector& WorldPosition, double Time) const;
    static USpectralOceanComponent* Active();
    double MaximumWaveHeight() const { return HeightBoundCentimeters; }
    UPROPERTY(EditAnywhere, BlueprintReadWrite) TObjectPtr<UOceanSpectrumProfile> Profile;

private:
    struct FMode
    {
        FVector2f K;
        FVector2f H0;
        FVector2f Opposite;
        float PatchLength = 1.f;
        uint8 BandIndex = 0;
        float Omega = 0.f;
        float Choppy = 0.f;
        float Power = 0.f;
    };
    struct FPhysicsPhase
    {
        double Real = 0.;
        double Imag = 0.;
        double ChoppyOverK = 0.;
    };
    void InitializeSpectrum();
    void ValidateGPU(float Time);
    static double EvaluateHeight(const TArray<FMode>& Modes, const FVector2d& Position, double Time);
    void UpdatePhysicsPhases(double Time) const;
    UPROPERTY() TArray<TObjectPtr<UTexture2D>> InitialSpectra;
    UPROPERTY() TArray<TObjectPtr<UTextureRenderTarget2D>> Displacements;
    UPROPERTY() TArray<TObjectPtr<UTextureRenderTarget2D>> GradientA;
    UPROPERTY() TArray<TObjectPtr<UTextureRenderTarget2D>> GradientB;
    UPROPERTY() TArray<TObjectPtr<UTextureRenderTarget2D>> Moments;
    TArray<TArray<FMode>> FullModes;
    TArray<FMode> PhysicsModes;
    mutable TArray<FPhysicsPhase> PhysicsPhases;
    mutable double PhysicsPhaseTime = -1.;
    bool bWriteA = true;
    bool bFoamStatsSaved = false;
    bool bValidated = false;
    float SimulationTime = 0.f;
    double HeightBoundCentimeters = 0.;
};
