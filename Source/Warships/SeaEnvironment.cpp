#include "SeaEnvironment.h"
#include "SpectralOceanComponent.h"
#include "NavalWakeComponent.h"
#include "OceanLocalDispatch.h"
#include "OceanPlanarCapture.h"
#include "SourceWakeStamps.h"
#include "ShipSystems.h"
#include "Algo/BinarySearch.h"
#include "EngineUtils.h"

#include "ProceduralMeshComponent.h"
#include "KismetProceduralMeshLibrary.h"
#include "Components/AudioComponent.h"
#include "Components/SceneCaptureComponentCube.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/SkyLight.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/TextureRenderTargetCube.h"
#include "Engine/TextureCube.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Math/Float16Color.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Sound/SoundWave.h"
#include "TextureResource.h"

namespace
{
    double CoastRadius(double Angle)
    {
        return 52000.0 * (1.0 + .12 * FMath::Sin(3.0 * Angle + .4)
            + .065 * FMath::Sin(7.0 * Angle - .8) + .035 * FMath::Sin(13.0 * Angle));
    }

    double IslandHeight(double X, double Y, double RadiusFraction)
    {
        const double Ridge = 10500.0 * FMath::Exp(-FMath::Square((X + 9000.0) / 18000.0)
            - FMath::Square((Y - 2500.0) / 25000.0))
            + 5200.0 * FMath::Exp(-FMath::Square((X - 18000.0) / 14000.0)
                - FMath::Square((Y + 6000.0) / 16000.0));
        const double Noise = FMath::PerlinNoise2D(FVector2D(X, Y) / 3700.0) * 1100.0
            + FMath::PerlinNoise2D(FVector2D(X + 1400.0, Y) / 1100.0) * 250.0;
        const double Shore = FMath::Clamp((1.0 - RadiusFraction) / .18, 0.0, 1.0);
        return (Ridge + Noise + 450.0) * Shore - 130.0;
    }
}

ASeaEnvironment::ASeaEnvironment()
{
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.TickGroup = TG_PostUpdateWork;
    SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("EnvironmentRoot")));
    SpectralOcean = CreateDefaultSubobject<USpectralOceanComponent>(TEXT("SpectralOcean"));
    Ocean = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("Ocean"));
    Ocean->SetupAttachment(RootComponent);
    Ocean->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Ocean->SetCastShadow(false);
    Ocean->BoundsScale = 3.f;
    Island = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("Island"));
    Island->SetupAttachment(RootComponent);
    Island->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    Island->SetCollisionResponseToAllChannels(ECR_Block);
    Island->bUseAsyncCooking = true;
    Shoreline = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("ShoreFoam"));
    Shoreline->SetupAttachment(RootComponent);
    Shoreline->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Shoreline->SetCastShadow(false);
    OceanAudio = CreateDefaultSubobject<UAudioComponent>(TEXT("OceanAmbience"));
    OceanAudio->SetupAttachment(RootComponent);
    OceanAudio->bAutoActivate = false;
    OceanAudio->bAllowSpatialization = false;
    PlanarCapture = CreateDefaultSubobject<UOceanPlanarCaptureComponent>(TEXT("OceanPlanarCapture"));
    PlanarCapture->SetupAttachment(RootComponent);
    SkyCubeCapture = CreateDefaultSubobject<USceneCaptureComponentCube>(TEXT("OceanSkyCapture"));
    SkyCubeCapture->SetupAttachment(RootComponent);
    SkyCubeCapture->bCaptureEveryFrame = false;
    SkyCubeCapture->bCaptureOnMovement = false;
    SkyCubeCapture->CaptureSource = SCS_SceneColorHDR;
    SkyCubeCapture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
}

double ASeaEnvironment::WaterHeight(const FVector& Position, double Time)
{
    const USpectralOceanComponent* Spectrum = USpectralOceanComponent::Active();
    return Spectrum ? Spectrum->SampleHeight(Position, Time) : 0.;
}

FVector ASeaEnvironment::WaterNormal(const FVector& Position, double Time)
{
    const USpectralOceanComponent* Spectrum = USpectralOceanComponent::Active();
    return Spectrum ? Spectrum->SampleNormal(Position, Time) : FVector::UpVector;
}

double ASeaEnvironment::MaximumWaveHeight()
{
    const USpectralOceanComponent* Spectrum = USpectralOceanComponent::Active();
    return Spectrum ? Spectrum->MaximumWaveHeight() : 0.;
}

void ASeaEnvironment::ApplyWaterMaterial(UMaterialInstanceDynamic* Material)
{
    USpectralOceanComponent* Spectrum = USpectralOceanComponent::Active();
    if (!Spectrum || !Material) return;
    Spectrum->ApplyToMaterial(Material);
    APlayerController* Controller = Spectrum->GetWorld()->GetFirstPlayerController();
    FVector CameraPosition = FVector::ZeroVector;
    FRotator CameraRotation;
    if (Controller) Controller->GetPlayerViewPoint(CameraPosition, CameraRotation);
    FLinearColor Phase01(0, 0, 0, 0), Phase2(0, 0, 0, 0);
    if (Spectrum->Profile)
    {
        // Preserve each FFT band's world phase in double precision, then let
        // camera-relative shader coordinates stay small even after long travel.
        auto Phase = [&CameraPosition, Spectrum](int32 Band, double Frequency)
        {
            const double BaseLength = Spectrum->Profile->Bands.IsValidIndex(Band)
                ? FMath::Max(1., double(Spectrum->Profile->Bands[Band].PatchLength)
                    * Spectrum->Profile->SpectrumUnitCentimeters) : 1.;
            const double Length = FMath::Max(1., BaseLength / Frequency);
            auto UnitPhase = [Length](double Coordinate)
            {
                const double Wrapped = FMath::Fmod(Coordinate, Length) / Length;
                return float(Wrapped < 0. ? Wrapped + 1. : Wrapped);
            };
            return FVector2f(UnitPhase(CameraPosition.X), UnitPhase(CameraPosition.Y));
        };
        float RippleFrequency = 2.f;
        FParse::Value(FCommandLine::Get(), TEXT("RippleFrequency="), RippleFrequency);
        RippleFrequency = FMath::Clamp(RippleFrequency, 1.f, 3.f);
        const FVector2f Long = Phase(0, 1.), Medium = Phase(1, 1.), Short = Phase(2, 1.);
        // A separate wrapped origin keeps noninteger short-ripple frequencies
        // continuous as the camera travels across the source 7 m FFT patch.
        const FVector2f Ripple = Phase(2, RippleFrequency);
        Phase01 = FLinearColor(Long.X, Long.Y, Medium.X, Medium.Y);
        Phase2 = FLinearColor(Short.X, Short.Y, Ripple.X, Ripple.Y);
    }
    Material->SetVectorParameterValue(TEXT("WavePhase01"), Phase01);
    Material->SetVectorParameterValue(TEXT("WavePhase2"), Phase2);
    ANavalShip* Ship = Controller ? Cast<ANavalShip>(Controller->GetPawn()) : nullptr;
    if (Ship)
    {
        const FVector Position = Ship->GetActorLocation();
        const FVector Forward = Ship->GetActorForwardVector();
        Material->SetVectorParameterValue(TEXT("ShipPosition"),FLinearColor(Position.X,Position.Y,Position.Z,0));
        Material->SetVectorParameterValue(TEXT("ShipForward"),FLinearColor(Forward.X,Forward.Y,0,0));
        Material->SetScalarParameterValue(TEXT("ShipSpeedKnots"),Ship->Motion->GetSpeedKnots());
        if (const USourceWakeStampsComponent* Wake = Ship->FindComponentByClass<USourceWakeStampsComponent>())
            Wake->ApplyToMaterial(Material);
    }
}

void ASeaEnvironment::BeginPlay()
{
    Super::BeginPlay();
    AddTickPrerequisiteComponent(SpectralOcean);
    BuildOcean();
    BuildIsland();
    BuildLighting();
    RefreshSkyLighting();
    UPrimitiveComponent* Exclusions[] = {Ocean, FarWater, Shoreline, SourceSky};
    PlanarCapture->SetExcludedPrimitives(Exclusions);
    if (USoundWave* Sound = LoadObject<USoundWave>(nullptr, TEXT("/Game/Naval/Audio/ocean.ocean")))
    {
        OceanAudio->SetSound(Sound);
        OceanAudio->SetVolumeMultiplier(.36f);
        OceanAudio->Play();
    }
}

void ASeaEnvironment::BuildOcean()
{
    // Dense around the camera, progressively larger quads toward the horizon.
    constexpr int32 Resolution = 384;
    TArray<FVector> Vertices;
    TArray<FVector> Normals;
    TArray<FVector2D> UVs;
    TArray<int32> Triangles;
    for (int32 Y = 0; Y <= Resolution; ++Y)
    {
        for (int32 X = 0; X <= Resolution; ++X)
        {
            const double U = 2.0 * X / Resolution - 1.0;
            const double V = 2.0 * Y / Resolution - 1.0;
            auto GridCoordinate = [](double T)
            {
                const double A = FMath::Abs(T);
                return FMath::Sign(T) * (A <= .65 ? A / .65 * 35000.
                    : 35000. + FMath::Pow((A-.65)/.35,3.) * 1965000.);
            };
            const double PX = GridCoordinate(U);
            const double PY = GridCoordinate(V);
            Vertices.Add(FVector(PX, PY, 0));
            Normals.Add(FVector::UpVector);
            UVs.Add(FVector2D(X / double(Resolution), Y / double(Resolution)));
            if (X < Resolution && Y < Resolution)
            {
                const int32 A = Y * (Resolution + 1) + X;
                Triangles.Append({A, A + Resolution + 1, A + 1,
                    A + 1, A + Resolution + 1, A + Resolution + 2});
            }
        }
    }
    // Unreferenced bound vertices reserve vertical extent for shader displacement.
    Vertices.Add(FVector(0,0,-2500)); Vertices.Add(FVector(0,0,2500));
    Normals.Add(FVector::UpVector); Normals.Add(FVector::UpVector);
    UVs.Add(FVector2D::ZeroVector); UVs.Add(FVector2D::ZeroVector);
    Ocean->CreateMeshSection(0, Vertices, Triangles, Normals, UVs, TArray<FColor>(), TArray<FProcMeshTangent>(), false);
    if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Naval/M_OceanFFT.M_OceanFFT")))
    {
        OceanMaterial = UMaterialInstanceDynamic::Create(Base, this);
        Ocean->SetMaterial(0, OceanMaterial);
        SpectralOcean->ApplyAppearance(OceanMaterial);
    }

    // The source Ocean map's four-vertex Water node supplies the distant backdrop.
    // Source bounds were unavailable to its exporter, so scale from imported bounds.
    if (UStaticMesh* SourcePlane = LoadObject<UStaticMesh>(nullptr,
        TEXT("/Game/Naval/SourceOcean/SM_SourceOceanPlane.SM_SourceOceanPlane")))
    {
        UStaticMeshComponent* FarOcean = NewObject<UStaticMeshComponent>(this, TEXT("SourceOceanBackdrop"));
        FarOcean->SetupAttachment(RootComponent);
        FarOcean->SetStaticMesh(SourcePlane);
        FarOcean->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        FarOcean->SetCastShadow(false);
        FarOcean->SetMaterial(0, OceanMaterial);
        const FBox Bounds = SourcePlane->GetBoundingBox();
        const FVector Size = Bounds.GetSize();
        const double Scale = 4000000.0 / FMath::Max(1.0, FMath::Max(Size.X, Size.Y));
        const FVector Center = Bounds.GetCenter();
        FarOcean->SetRelativeScale3D(FVector(Scale, Scale, 1));
        FarWaterOffset = FVector(-Center.X * Scale, -Center.Y * Scale, -2000.0 - Center.Z);
        FarOcean->SetRelativeLocation(FarWaterOffset);
        FarOcean->RegisterComponent();
        AddInstanceComponent(FarOcean);
        FarWater = FarOcean;
    }
}

void ASeaEnvironment::BuildIsland()
{
    constexpr int32 Rings = 70;
    constexpr int32 Segments = 192;
    TArray<FVector> Vertices;
    TArray<FVector2D> UVs;
    TArray<FLinearColor> Colors;
    TArray<int32> Triangles;
    for (int32 Ring = 0; Ring <= Rings; ++Ring)
    {
        const double Fraction = Ring / double(Rings);
        for (int32 Segment = 0; Segment <= Segments; ++Segment)
        {
            const double Angle = 2.0 * PI * Segment / Segments;
            const double Radius = CoastRadius(Angle) * Fraction;
            const double X = Radius * FMath::Cos(Angle);
            const double Y = Radius * FMath::Sin(Angle) * .8;
            const double Z = IslandHeight(X, Y, Fraction);
            Vertices.Add(FVector(X, Y, Z));
            UVs.Add(FVector2D(X / 2000.0, Y / 2000.0));
            const float Rock = FMath::Clamp((float(Z) - 3000.f) / 4500.f, 0.f, 1.f);
            FLinearColor Color = FMath::Lerp(FLinearColor(.15f, .19f, .085f), FLinearColor(.26f, .25f, .22f), Rock);
            if (Fraction > .90) Color = FMath::Lerp(Color, FLinearColor(.44f, .40f, .28f), float((Fraction - .90) / .10));
            Colors.Add(Color);
            if (Ring < Rings && Segment < Segments)
            {
                const int32 A = Ring * (Segments + 1) + Segment;
                Triangles.Append({A, A + 1, A + Segments + 1,
                    A + 1, A + Segments + 2, A + Segments + 1});
            }
        }
    }
    TArray<FVector> Normals;
    TArray<FProcMeshTangent> Tangents;
    UKismetProceduralMeshLibrary::CalculateTangentsForMesh(Vertices, Triangles, UVs, Normals, Tangents);
    Island->CreateMeshSection_LinearColor(0, Vertices, Triangles, Normals, UVs, Colors, Tangents, true);
    UMaterialInterface* RockMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Naval/M_Island.M_Island"));
    Island->SetMaterial(0, RockMaterial);

    Vertices.Reset(); UVs.Reset(); Triangles.Reset(); Normals.Reset();
    for (int32 Segment = 0; Segment <= Segments; ++Segment)
    {
        const double Angle = 2.0 * PI * Segment / Segments;
        for (int32 Edge = 0; Edge < 2; ++Edge)
        {
            const double Radius = CoastRadius(Angle) * (Edge == 0 ? .985 : 1.065);
            Vertices.Add(FVector(Radius * FMath::Cos(Angle), Radius * FMath::Sin(Angle) * .8, 28));
            UVs.Add(FVector2D(Segment / 12.f, Edge));
            Normals.Add(FVector::UpVector);
        }
        if (Segment < Segments)
        {
            const int32 A = Segment * 2;
            Triangles.Append({A, A + 2, A + 1, A + 1, A + 2, A + 3});
        }
    }
    Shoreline->CreateMeshSection(0, Vertices, Triangles, Normals, UVs, TArray<FColor>(), TArray<FProcMeshTangent>(), false);
    Shoreline->SetMaterial(0, LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Naval/M_Shore.M_Shore")));

    UInstancedStaticMeshComponent* Rocks = NewObject<UInstancedStaticMeshComponent>(this, TEXT("CoastalRocks"));
    Rocks->SetupAttachment(RootComponent);
    Rocks->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere")));
    Rocks->SetMaterial(0, LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Naval/M_Rock.M_Rock")));
    Rocks->RegisterComponent();
    AddInstanceComponent(Rocks);
    FRandomStream Random(9017);
    for (int32 Index = 0; Index < 65; ++Index)
    {
        const double Angle = Random.FRandRange(0.f, 2.f * PI);
        const double Fraction = Random.FRandRange(.94f, 1.08f);
        const double Radius = CoastRadius(Angle) * Fraction;
        const FVector Position(Radius * FMath::Cos(Angle), Radius * FMath::Sin(Angle) * .8, -180);
        Rocks->AddInstance(FTransform(FRotator(Random.FRandRange(-20, 20), Angle * 180.0 / PI, Random.FRandRange(-15, 15)),
            Position, FVector(Random.FRandRange(5, 18), Random.FRandRange(4, 12), Random.FRandRange(4, 14))));
    }
}

void ASeaEnvironment::BuildLighting()
{
    const UOceanSpectrumProfile* Profile = SpectralOcean->Profile;
    const FLinearColor Angles = Profile ? Profile->SolarAngles : FLinearColor(222,38,.53f,0);
    const FLinearColor Solar = Profile ? Profile->SolarColor : FLinearColor(3,3,3,1);
    // UE's directional-light forward vector points from the sun toward the scene.
    ADirectionalLight* Sun = GetWorld()->SpawnActor<ADirectionalLight>(FVector(0, 0, 200000),
        FRotator(-Angles.G, Angles.R + 180.f, 0));
    Sun->SetMobility(EComponentMobility::Movable);
    UDirectionalLightComponent* Sunlight = Cast<UDirectionalLightComponent>(Sun->GetLightComponent());
    Sunlight->SetIntensity(105000.f);
    Sunlight->SetLightColor(Solar / FMath::Max(Solar.R, .001f));
    Sunlight->SetLightSourceAngle(Angles.B);
    Sunlight->SetAtmosphereSunLight(true);
    Sunlight->SetDynamicShadowDistanceMovableLight(100000.f);
    if (OceanMaterial)
    {
        const FVector ToSun = -Sun->GetActorForwardVector();
        OceanMaterial->SetVectorParameterValue(TEXT("SourceSunVector"), FLinearColor(ToSun.X, ToSun.Y, ToSun.Z));
        OceanMaterial->SetScalarParameterValue(TEXT("UESunReferenceLux"), Sunlight->Intensity);
    }
    AActor* AtmosphereActor = GetWorld()->SpawnActor<AActor>();
    USkyAtmosphereComponent* Atmosphere = NewObject<USkyAtmosphereComponent>(AtmosphereActor);
    AtmosphereActor->SetRootComponent(Atmosphere);
    AtmosphereActor->AddInstanceComponent(Atmosphere);
    Atmosphere->RegisterComponent();
    ASkyLight* Sky = GetWorld()->SpawnActor<ASkyLight>();
    SkyLightActor = Sky;
    Sky->GetLightComponent()->SetMobility(EComponentMobility::Movable);
    if (Profile && Profile->ReflectionProbe)
    {
        Sky->GetLightComponent()->SourceType = SLS_SpecifiedCubemap;
        Sky->GetLightComponent()->SetCubemap(Profile->ReflectionProbe);
        Sky->GetLightComponent()->SetIntensity(Profile->AmbientMultiplier * FMath::Exp2(13.2f));

        const bool bDock = Profile->SourcePreset == TEXT("Dock_Default");
        UStaticMesh* Dome = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Naval/OceanV4/SM_SourceSky.SM_SourceSky"));
        const TCHAR* SkyPath = bDock ? TEXT("/Game/Naval/OceanV4/M_DockSourceSky.M_DockSourceSky")
            : TEXT("/Game/Naval/OceanV4/M_SolomonSourceSky.M_SolomonSourceSky");
        UMaterialInterface* SkyMaterial = LoadObject<UMaterialInterface>(nullptr, SkyPath);
        if (Dome && SkyMaterial)
        {
            SourceSky = NewObject<UStaticMeshComponent>(this, TEXT("SourceSky"));
            SourceSky->SetupAttachment(RootComponent);
            SourceSky->SetStaticMesh(Dome);
            SourceSky->SetMaterial(0, SkyMaterial);
            SourceSky->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            SourceSky->SetCastShadow(false);
            SourceSky->SetRelativeScale3D(FVector(300));
            SourceSky->RegisterComponent();
        }
    }
    else
    {
        Sky->GetLightComponent()->SetIntensity(1.1f);
        Sky->GetLightComponent()->SetRealTimeCaptureEnabled(true);
    }
    AExponentialHeightFog* Fog = GetWorld()->SpawnActor<AExponentialHeightFog>();
    Fog->GetComponent()->SetFogDensity(.0007f);
    Fog->GetComponent()->SetFogHeightFalloff(.08f);
    Fog->GetComponent()->SetFogInscatteringColor(FLinearColor(.48f, .64f, .72f));
    Fog->GetComponent()->SetStartDistance(120000.f);
    Fog->GetComponent()->SetFogMaxOpacity(.45f);
    APostProcessVolume* Post = GetWorld()->SpawnActor<APostProcessVolume>();
    Post->bUnbound = true;
    Post->Settings.bOverride_AutoExposureMinBrightness = true;
    Post->Settings.bOverride_AutoExposureMaxBrightness = true;
    Post->Settings.AutoExposureMinBrightness = 13.2f;
    Post->Settings.AutoExposureMaxBrightness = 13.2f;
    Post->Settings.bOverride_AutoExposureBias = true;
    Post->Settings.AutoExposureBias = 0.f;
    Post->Settings.bOverride_BloomIntensity = true;
    Post->Settings.BloomIntensity = .28f;
    Post->Settings.bOverride_MotionBlurAmount = true;
    Post->Settings.MotionBlurAmount = 0.f;
}

void ASeaEnvironment::RefreshSkyLighting()
{
    const UOceanSpectrumProfile* Profile = SpectralOcean ? SpectralOcean->Profile : nullptr;
    if (!Profile || !Profile->ReflectionProbe || !SourceSky || !OceanMaterial || !SkyCubeCapture || !SkyLightActor)
        return;

    // The source water samples a runtime PMREM. Capture the current sky dome
    // once per weather change; its imported source cube remains the fallback.
    if (!SkyCubeTarget)
    {
        SkyCubeTarget = NewObject<UTextureRenderTargetCube>(this, NAME_None, RF_Transient);
        SkyCubeTarget->ClearColor = FLinearColor::Black;
        SkyCubeTarget->bHDR = true;
        SkyCubeTarget->OverrideFormat = PF_FloatRGBA;
        SkyCubeTarget->bForceLinearGamma = true;
        SkyCubeTarget->bAutoGenerateMips = true;
        SkyCubeTarget->MipsSamplerFilter = TF_Trilinear;
        SkyCubeTarget->Filter = TF_Trilinear;
        SkyCubeTarget->InitAutoFormat(256);
        SkyCubeTarget->UpdateResourceImmediate(true);
        SkyCubeCapture->TextureTarget = SkyCubeTarget;
    }
    SkyCubeCapture->ClearShowOnlyComponents();
    SkyCubeCapture->ShowOnlyComponent(SourceSky);
    if (APlayerController* Player = GetWorld()->GetFirstPlayerController())
    {
        FVector Eye;
        FRotator Rotation;
        Player->GetPlayerViewPoint(Eye, Rotation);
        SourceSky->SetWorldLocation(Eye);
    }
    const FVector SkyCenter = SourceSky->GetComponentLocation();
    SkyCubeCapture->SetWorldLocation(SkyCenter);
    SkyLightActor->SetActorLocation(SkyCenter);
    SkyCubeCapture->CaptureScene();
    OceanMaterial->SetTextureParameterValue(TEXT("LiveSkyCube"), SkyCubeTarget);
    SkyCubeWarmupFrames = 3;

    USkyLightComponent* Sky = SkyLightActor->GetLightComponent();
    Sky->SourceType = SLS_CapturedScene;
    Sky->bCaptureEmissiveOnly = true;
    // The sky dome already emits source radiance multiplied by 2^13.2.
    Sky->SetIntensity(Profile->AmbientMultiplier);
    Sky->RecaptureSky();
    UE_LOG(LogTemp, Display, TEXT("OCEAN_SKY_CAPTURE requested size=256 mips=%d source=%s"),
        SkyCubeTarget->GetNumMips(), *Profile->SourcePreset.ToString());
}

void ASeaEnvironment::UpdateLocalWater(const ANavalShip& Ship, float DeltaSeconds)
{
    if (!OceanMaterial || DeltaSeconds <= 0.f) return;
    constexpr double CellCm = FOceanLocalDispatch::CellSize * FOceanLocalDispatch::UnitCm;
    const FVector Position = Ship.GetActorLocation();
    const FIntPoint NextCell(FMath::RoundToInt32(Position.X / CellCm), FMath::RoundToInt32(Position.Y / CellCm));
    const FVector2d Centre = FVector2d(NextCell.X, NextCell.Y) * CellCm;
    if (!LocalWaterFields[0])
    {
        for (TObjectPtr<UTextureRenderTarget2D>& Field : LocalWaterFields)
        {
            Field = NewObject<UTextureRenderTarget2D>(this);
            Field->ClearColor = FLinearColor(0, 0, 0, 0);
            Field->bCanCreateUAV = true;
            Field->bSupportsUAV = true;
            Field->AddressX = TA_Clamp;
            Field->AddressY = TA_Clamp;
            Field->Filter = TF_Bilinear;
            Field->InitCustomFormat(FOceanLocalDispatch::Resolution, FOceanLocalDispatch::Resolution, PF_FloatRGBA, true);
            Field->UpdateResourceImmediate(true);
        }
        LocalWaterCell = NextCell;
    }

    const FVector2f Offset((FVector2d(Position.X, Position.Y) - Centre) / FOceanLocalDispatch::UnitCm);
    const FVector Forward = Ship.GetActorForwardVector().GetSafeNormal2D();
    FVector2f HalfExtent(24783.f * .5f, 3098.f * .5f);
    if (const UNavalWakeComponent* Wake = Ship.FindComponentByClass<UNavalWakeComponent>())
        HalfExtent = FVector2f(Wake->HullLength, Wake->HullBeam) * .5f;
    HalfExtent /= FOceanLocalDispatch::UnitCm;
    // Native ship disturbance writer, 0x140258780. Mass is converted kg→t.
    const float Tonnes = Ship.Definition ? Ship.Definition->WaterDisplacementMassKg * .001f : 0.f;
    const int32 Band = Tonnes <= 1200.f ? 0 : Tonnes <= 2500.f ? 1 : Tonnes <= 15000.f ? 2 : 3;
    struct FDisturbanceBand { float StartSpeed, FullSpeed, Amplitude; };
    static constexpr FDisturbanceBand DisturbanceBands[] = {
        {7, 28, .6f}, {6, 26, .85f}, {6, 27, 1.1f}, {5, 24, 1.7f}
    };
    const FDisturbanceBand& Range = DisturbanceBands[Band];
    const float Knots = FMath::Abs(Ship.Motion->GetSpeedKnots());
    const float Strength = Ship.Damage->bSinking ? 0.f
        : FMath::Clamp((Knots - Range.StartSpeed) / (Range.FullSpeed - Range.StartSpeed), 0.f, 1.f) * Range.Amplitude;
    const bool bMoving = Strength >= .01f;
    const int32 WriteIndex = 1 - LocalWaterReadIndex;
    FOceanLocalDispatch::Execute(LocalWaterFields[LocalWaterReadIndex], LocalWaterFields[WriteIndex],
        NextCell - LocalWaterCell, Offset, FVector2f(Forward.X, Forward.Y), HalfExtent,
        Strength, DeltaSeconds);
    LocalWaterCell = NextCell;
    LocalWaterReadIndex = WriteIndex;
    OceanMaterial->SetTextureParameterValue(TEXT("LocalWaterField"), LocalWaterFields[WriteIndex]);
    OceanMaterial->SetVectorParameterValue(TEXT("LocalWaterDomain"),
        FLinearColor(Centre.X, Centre.Y, FOceanLocalDispatch::Area * FOceanLocalDispatch::UnitCm, FOceanLocalDispatch::UnitCm));
    FVector CameraPosition = FVector::ZeroVector;
    FRotator CameraRotation;
    if (APlayerController* Controller = GetWorld()->GetFirstPlayerController())
        Controller->GetPlayerViewPoint(CameraPosition, CameraRotation);
    OceanMaterial->SetVectorParameterValue(TEXT("LocalWaterDomainRelative"),
        FLinearColor(Centre.X - CameraPosition.X, Centre.Y - CameraPosition.Y,
            FOceanLocalDispatch::Area * FOceanLocalDispatch::UnitCm, FOceanLocalDispatch::UnitCm));

    static const bool bValidate = FParse::Param(FCommandLine::Get(), TEXT("OceanLocalValidate"));
    if (bValidate && bMoving && !bLocalWaterValidated)
    {
        LocalWaterMovingTime += DeltaSeconds;
        if (LocalWaterMovingTime < 5.f) return;
        bLocalWaterValidated = true;
        TArray<FFloat16Color> Data;
        bool bPass = LocalWaterFields[WriteIndex]->GameThread_GetRenderTargetResource()->ReadFloat16Pixels(Data);
        constexpr int32 Size = FOceanLocalDispatch::Resolution;
        bPass &= Data.Num() == Size * Size;
        float PeakHeight = 0.f;
        float PeakGradient = 0.f;
        float MaxGradientError = 0.f;
        for (int32 Index = 0; Index < Data.Num(); ++Index)
        {
            const FFloat16Color& Pixel = Data[Index];
            const float H = Pixel.R.GetFloat();
            const float GX = Pixel.B.GetFloat();
            const float GY = Pixel.A.GetFloat();
            bPass &= FMath::IsFinite(H) && FMath::IsFinite(GX) && FMath::IsFinite(GY) && FMath::IsFinite(Pixel.G.GetFloat());
            PeakHeight = FMath::Max(PeakHeight, FMath::Abs(H));
            PeakGradient = FMath::Max(PeakGradient, FMath::Max(FMath::Abs(GX), FMath::Abs(GY)));
            const int32 X = Index % Size;
            const int32 Y = Index / Size;
            if (X == 0 || Y == 0 || X >= Size - 1 || Y >= Size - 1 || Index + Size >= Data.Num()) continue;
            const float ExpectedX = (Data[Index-1].R.GetFloat() - Data[Index+1].R.GetFloat()) / FOceanLocalDispatch::CellSize;
            const float ExpectedY = (Data[Index-Size].R.GetFloat() - Data[Index+Size].R.GetFloat()) / FOceanLocalDispatch::CellSize;
            MaxGradientError = FMath::Max(MaxGradientError, FMath::Max(FMath::Abs(GX-ExpectedX), FMath::Abs(GY-ExpectedY)));
        }
        bPass &= PeakHeight > 1.e-5f && PeakGradient > 1.e-5f && MaxGradientError < .01f;
        UE_LOG(LogTemp, Display, TEXT("OCEAN_LOCAL_%s peak_height_bw=%.6f peak_gradient=%.6f max_gradient_error=%.6f"),
            bPass ? TEXT("PASS") : TEXT("FAIL"), PeakHeight, PeakGradient, MaxGradientError);
        if (!bPass) FPlatformMisc::RequestExitWithStatus(false, 3);
    }
}

void ASeaEnvironment::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (SkyCubeWarmupFrames > 0 && --SkyCubeWarmupFrames == 0 && OceanMaterial)
    {
        OceanMaterial->SetScalarParameterValue(TEXT("LiveSkyCubeEnabled"), 1.f);
        UE_LOG(LogTemp, Display, TEXT("OCEAN_SKY_CAPTURE active"));
    }
    static const bool bFrameProfile = FParse::Param(FCommandLine::Get(), TEXT("NavalFrameProfile"));
    if (bFrameProfile && GetWorld()->GetTimeSeconds() > 5.f)
    {
        FrameTimes.Add(DeltaSeconds * 1000.f);
        FrameProfileElapsed += DeltaSeconds;
        if (FrameProfileElapsed >= 10.f && !FrameTimes.IsEmpty())
        {
            FrameTimes.Sort();
            const int32 Count = FrameTimes.Num();
            const int32 Slow16 = Count - Algo::UpperBound(FrameTimes, 16.7f);
            const int32 Slow33 = Count - Algo::UpperBound(FrameTimes, 33.3f);
            UE_LOG(LogTemp, Display, TEXT("NAVAL_FRAME_PROFILE count=%d p50=%.2fms p95=%.2fms p99=%.2fms max=%.2fms over16=%d over33=%d"),
                Count, FrameTimes[Count/2], FrameTimes[FMath::Min(Count-1,Count*95/100)],
                FrameTimes[FMath::Min(Count-1,Count*99/100)], FrameTimes.Last(), Slow16, Slow33);
            FrameTimes.Reset();
            FrameProfileElapsed = 0.f;
        }
    }
    if (APlayerController* Player = GetWorld()->GetFirstPlayerController())
    {
        if (SourceSky)
        {
            FVector Eye;
            FRotator ViewRotation;
            Player->GetPlayerViewPoint(Eye, ViewRotation);
            SourceSky->SetWorldLocation(Eye);
        }
        if (APawn* Pawn = Player->GetPawn())
        {
            FVector Center = Pawn->GetActorLocation();
            // The spectrum is world anchored; moving the dense mesh continuously
            // avoids 10 m jumps in near-field tessellation as the ship advances.
            Center.Z = 0;
            Ocean->SetWorldLocation(Center);
            if (FarWater) FarWater->SetWorldLocation(Center + FarWaterOffset);
            if (ANavalShip* Ship = Cast<ANavalShip>(Pawn))
            {
                UpdateLocalWater(*Ship, DeltaSeconds);
                if (!Ship->FindComponentByClass<USourceWakeStampsComponent>())
                {
                    USourceWakeStampsComponent* Wake = NewObject<USourceWakeStampsComponent>(Ship, TEXT("SourceWakeStamps"));
                    Ship->AddInstanceComponent(Wake);
                    Wake->RegisterComponent();
                }
            }
        }
        if (OceanMaterial && Player->PlayerCameraManager && !IsRunningDedicatedServer())
        {
            const FMinimalViewInfo& MainView = Player->PlayerCameraManager->GetCameraCacheView();
            if (PlanarCapture->CaptureReflection(MainView, 0.f))
                PlanarCapture->ApplyToMaterial(OceanMaterial);
            static const bool bValidatePlanar = FParse::Param(FCommandLine::Get(), TEXT("OceanReflectionValidate"));
            if (bValidatePlanar && !bPlanarValidated && GetWorld()->GetTimeSeconds() >= 8.f)
            {
                bPlanarValidated = true;
                FString Projection, Coverage;
                const bool bProjection = PlanarCapture->ValidateProjection(Projection);
                const bool bCoverage = PlanarCapture->ValidateCoverage(Coverage);
                UE_LOG(LogTemp, Display, TEXT("OCEAN_REFLECTION_%s %s %s"),
                    bProjection && bCoverage ? TEXT("PASS") : TEXT("FAIL"), *Projection, *Coverage);
                const APawn* Pawn = Player->GetPawn();
                const USourceWakeStampsComponent* Wake = Pawn ? Pawn->FindComponentByClass<USourceWakeStampsComponent>() : nullptr;
                UE_LOG(LogTemp, Display, TEXT("OCEAN_SOURCE_WAKE_STAMPS count=%d"), Wake ? Wake->GetStampCount() : 0);
            }
        }
    }
    ApplyWaterMaterial(OceanMaterial);
    for (TActorIterator<ANavalShip> Ship(GetWorld()); Ship; ++Ship)
    {
        if (!Ship->FindComponentByClass<UNavalWakeComponent>())
        {
            UNavalWakeComponent* Wake = NewObject<UNavalWakeComponent>(*Ship,TEXT("WakeController"));
            Ship->AddInstanceComponent(Wake);
            Wake->RegisterComponent();
        }
    }
}
