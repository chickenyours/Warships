#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Engine/DataAsset.h"
#include "SpectralOceanComponent.generated.h"

class UTexture2D;
class UTextureCube;
class UTextureRenderTarget2D;
class UMaterialInstanceDynamic;
class UMaterialInterface;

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

USTRUCT()
struct FNavalDockContrastSettings
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere) FLinearColor SolarColor;
    UPROPERTY(EditAnywhere) FLinearColor SolarAngles;
    UPROPERTY(EditAnywhere) TArray<FLinearColor> AmbientSH;
    UPROPERTY(EditAnywhere) FLinearColor SubsurfaceSun;
    UPROPERTY(EditAnywhere) FLinearColor SubsurfaceEnvironment;
    UPROPERTY(EditAnywhere) FLinearColor SubsurfaceColor;
    UPROPERTY(EditAnywhere) FLinearColor Turbidity;
    UPROPERTY(EditAnywhere) FLinearColor TurbiditySecondary;
    UPROPERTY(EditAnywhere) float TurbidityDesaturationPower = 0.f;
    UPROPERTY(EditAnywhere) FVector2D Glitter = FVector2D::ZeroVector;
    UPROPERTY(EditAnywhere) float CloudReflectionInfluence = 0.f;
};

USTRUCT()
struct FNavalDaylightSettings
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere) TObjectPtr<UMaterialInterface> SkyMaterial;
    UPROPERTY(EditAnywhere) TObjectPtr<UMaterialInterface> CloudShadowMaterial;
    UPROPERTY(EditAnywhere) TObjectPtr<UMaterialInterface> CloudProjectionMaterial;
    UPROPERTY(EditAnywhere) FVector CloudVolumeKilometers = FVector::ZeroVector;
    UPROPERTY(EditAnywhere) float CloudReflectionInfluence = 0.f;
    UPROPERTY(EditAnywhere) FNavalDockContrastSettings DockContrast;
    UPROPERTY(EditAnywhere) TObjectPtr<UTextureCube> ReflectionProbe;
    UPROPERTY(EditAnywhere) TObjectPtr<UTextureCube> SceneReflectionProbe;
    UPROPERTY(EditAnywhere) TArray<FLinearColor> AmbientSH;
    UPROPERTY(EditAnywhere) FLinearColor SolarColor = FLinearColor::White;
    UPROPERTY(EditAnywhere) FLinearColor SolarAngles = FLinearColor(222,38,.53f,0);
    // Eye dark/light limits and middle gray.
    UPROPERTY(EditAnywhere) FLinearColor Exposure = FLinearColor(.1f,1.f,.465f,0.f);
    UPROPERTY(EditAnywhere) FLinearColor ToneCurve = FLinearColor(1.2f,.2f,.2f,1.3f);
    UPROPERTY(EditAnywhere) float BloomAmount = .1f;
    UPROPERTY(EditAnywhere) FLinearColor WaterOptics;
    // Reflection sharpness and moment Fresnel start distance in BW units.
    UPROPERTY(EditAnywhere) FLinearColor ReflectionRange;
    // RGB and density, height/falloff/near distance/REM contribution, sky ramp and range flags.
    UPROPERTY(EditAnywhere) FLinearColor FogColorDensity;
    UPROPERTY(EditAnywhere) FLinearColor FogShape;
    UPROPERTY(EditAnywhere) FLinearColor FogSky;
    UPROPERTY(EditAnywhere) FLinearColor AbsorptionPerCm;
    UPROPERTY(EditAnywhere) FLinearColor Turbidity;
    UPROPERTY(EditAnywhere) FLinearColor TurbiditySecondary;
    // Glitter intensity and glossiness, refraction distortion and scattering gain.
    UPROPERTY(EditAnywhere) FLinearColor GlitterRefraction;
    UPROPERTY(EditAnywhere) FLinearColor SubsurfaceSun;
    UPROPERTY(EditAnywhere) FLinearColor SubsurfaceEnvironment;
    UPROPERTY(EditAnywhere) FLinearColor SubsurfaceColor;
    UPROPERTY(EditAnywhere) FLinearColor FoamSubsurfaceRamps;
    UPROPERTY(EditAnywhere) FLinearColor FoamSubsurfaceParams;
    UPROPERTY(EditAnywhere) float TurbidityDesaturationPower = 0.f;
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
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor FoamSubsurfaceRamps = FLinearColor(.55f,1.25f,.5f,2.f);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor FoamSubsurfaceParams = FLinearColor(1.f,2.15f,.55f,1.f);
    /** Seven packed source spherical-harmonic vectors for lit sea foam. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite) TArray<FLinearColor> FoamSH;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor WaterOptics = FLinearColor(.71f,.25f,.707f,0);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor AbsorptionPerCm = FLinearColor(.004873196f,.002274158f,.001993580f,0);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor Turbidity = FLinearColor(0,.272f,.6538f,.7f);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor SolarColor = FLinearColor(3,3,3,1);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor SolarAngles = FLinearColor(222,38,.53f,0);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor SourceSubsurfaceSun = FLinearColor(-.254f,.997f,.25f,6.6f);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor SourceSubsurfaceEnv = FLinearColor(-.3f,1.8f,1.05f,0.f);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FLinearColor SourceSubsurfaceColor = FLinearColor(.3007f,1.f,.7506f,1.f);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float GlitterIntensity = .15f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float GlitterGlossiness = .65f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float AmbientMultiplier = .55f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FName SourcePreset;
    UPROPERTY(EditAnywhere) FNavalDaylightSettings Daylight;

    const FNavalDockContrastSettings* ActiveDockContrast() const;
    FLinearColor SceneSolarAngles() const;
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
    /** CPU copy of the shipped variation map's first generated mip for the native query path. */
    TArray<uint8> SourceVariationMipRed;
    int32 SourceVariationMipWidth = 0;
    int32 SourceVariationMipHeight = 0;
    mutable TArray<FPhysicsPhase> PhysicsPhases;
    mutable double PhysicsPhaseTime = -1.;
    bool bWriteA = true;
    bool bFoamStatsSaved = false;
    bool bValidated = false;
    float SimulationTime = 0.f;
    double HeightBoundCentimeters = 0.;
};
