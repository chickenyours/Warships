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
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/TextureRenderTargetCube.h"
#include "Engine/TextureCube.h"
#include "Engine/World.h"
#include "ConvexVolume.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Camera/PlayerCameraManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Math/Float16Color.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "RenderingThread.h"
#include "Sound/SoundWave.h"
#include "TextureResource.h"

namespace
{
    constexpr float SourceRadianceToScene = 9410.137f; // 2^13.2, shared with the source sky and water materials.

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

void UNavalSkyLightComponent::SetSourceDiffuse(const TArray<FLinearColor>& PackedSH)
{
    if (PackedSH.Num() != 7) return;

    // Rotate the native SH polynomial from (-Y,Z,X) into UE world axes,
    // then invert the UE renderer's diffuse SH packing. The resulting
    // GetSkySHDiffuse is the original ship_material_001 diffuse polynomial.
    const float SqrtPI = FMath::Sqrt(UE_PI);
    const float C0 = 1.f / (2.f * SqrtPI);
    const float C1 = FMath::Sqrt(3.f) / (3.f * SqrtPI);
    const float C2 = FMath::Sqrt(15.f) / (8.f * SqrtPI);
    const float C3 = FMath::Sqrt(5.f) / (16.f * SqrtPI);
    FSHVector3* Channels[] = { &SourceDiffuse.R, &SourceDiffuse.G, &SourceDiffuse.B };
    for (int32 Channel = 0; Channel < UE_ARRAY_COUNT(Channels); ++Channel)
    {
        const FLinearColor& A = PackedSH[Channel];
        const FLinearColor& B = PackedSH[3 + Channel];
        const float C = PackedSH[6].Component(Channel);
        FSHVector3& SH = *Channels[Channel];
        SH.V[1] = A.A / C1;
        SH.V[2] = A.G / C1;
        SH.V[3] = -A.B / C1;
        SH.V[4] = -B.A / C2;
        SH.V[5] = B.R / C2;
        SH.V[6] = -(B.B + 3.f * C) / (6.f * C3);
        SH.V[7] = -B.G / C2;
        SH.V[8] = (B.B - C) / C2;
        SH.V[0] = (A.R + .5f * (B.B + C) + C3 * SH.V[6]) / C0;
    }
    bPendingSourceDiffuse = true;
}

void UNavalSkyLightComponent::ApplySourceDiffuseAfterCapture()
{
    if (!bPendingSourceDiffuse || !bHasEverCaptured || !IrradianceMapFence.IsFenceComplete()) return;
    // The capture still supplies specular reflections. Its render-thread
    // writes are complete, so replace only the diffuse coefficients.
    FSHVectorRGB3* Destination = &IrradianceEnvironmentMap;
    ENQUEUE_RENDER_COMMAND(ApplyNavalSourceDiffuse)([Destination, Diffuse = SourceDiffuse](FRHICommandListImmediate&)
    {
        *Destination = Diffuse;
    });
    MarkRenderStateDirty();
    bPendingSourceDiffuse = false;
    UE_LOG(LogTemp, Display, TEXT("NAVAL_SCENE_SOURCE_SH applied channels=3 bands=3"));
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
    SkyCubeCapture->ShowFlags.SetEyeAdaptation(false);
    SkyCubeCapture->ShowFlags.SetPostProcessing(false);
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
    const ANavalPlayerController* NavalController = Cast<ANavalPlayerController>(Controller);
    Material->SetScalarParameterValue(TEXT("OceanBinocularFactor"),
        NavalController && NavalController->bBinocular ? 1.f : 0.f);
    if (Controller && Controller->PlayerCameraManager)
    {
        const FMinimalViewInfo& Camera = Controller->PlayerCameraManager->GetCameraCacheView();
        const double VerticalFov = FMath::RadiansToDegrees(2. * FMath::Atan(
            FMath::Tan(FMath::DegreesToRadians(Camera.FOV * .5)) / FMath::Max(1., double(Camera.AspectRatio))));
        const double Zoom = FMath::Clamp((50. - VerticalFov) / 46., 0., 1.);
        Material->SetScalarParameterValue(TEXT("SourceWaterFogZoom"), FMath::Clamp((5. * Zoom - 1.) / 3., 0., 1.));
    }
    FVector CameraPosition = FVector::ZeroVector;
    FRotator CameraRotation;
    if (Controller) Controller->GetPlayerViewPoint(CameraPosition, CameraRotation);
    FLinearColor Phase01(0, 0, 0, 0), Phase2(0, 0, 0, 0);
    FLinearColor WarpPhase01(0, 0, 0, 0), WarpPhase2(0, 0, 0, 0), MacroPhase(0, 0, 0, 0);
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
        // The source UV warp uses sin/cos of unwrapped world UV. Wrap the
        // camera origin by that trigonometric period in double precision;
        // FFT texture phase above must still wrap by one patch.
        const double WarpFrequency = FMath::Max(.0001, double(Spectrum->Profile->VariationExtra.A));
        const double WarpPeriod = 2. * PI / WarpFrequency;
        auto WarpPhase = [&CameraPosition, Spectrum, WarpPeriod](int32 Band)
        {
            const double Length = Spectrum->Profile->Bands.IsValidIndex(Band)
                ? FMath::Max(1., double(Spectrum->Profile->Bands[Band].PatchLength)
                    * Spectrum->Profile->SpectrumUnitCentimeters) : 1.;
            auto Wrap = [Length, WarpPeriod](double Coordinate)
            {
                const double Phase = FMath::Fmod(Coordinate / Length, WarpPeriod);
                return float(Phase < 0. ? Phase + WarpPeriod : Phase);
            };
            return FVector2f(Wrap(CameraPosition.X), Wrap(CameraPosition.Y));
        };
        const FVector2f WarpLong = WarpPhase(0), WarpMedium = WarpPhase(1), WarpShort = WarpPhase(2);
        WarpPhase01 = FLinearColor(WarpLong.X, WarpLong.Y, WarpMedium.X, WarpMedium.Y);
        WarpPhase2 = FLinearColor(WarpShort.X, WarpShort.Y, 0, 0);
        auto UnitMacroPhase = [](double Cycles)
        {
            const double Wrapped = FMath::Fmod(Cycles, 1.);
            return float(Wrapped < 0. ? Wrapped + 1. : Wrapped);
        };
        const double CameraX = double(CameraPosition.X);
        const double CameraY = double(CameraPosition.Y);
        MacroPhase = FLinearColor(
            UnitMacroPhase(CameraX / 43000. + CameraY / 71000.),
            UnitMacroPhase(CameraX / 67000. - CameraY / 51000.),
            UnitMacroPhase(CameraX / 181000. + CameraY / 257000.), 0.f);
    }
    Material->SetVectorParameterValue(TEXT("WavePhase01"), Phase01);
    Material->SetVectorParameterValue(TEXT("WavePhase2"), Phase2);
    Material->SetVectorParameterValue(TEXT("WaveWarpPhase01"), WarpPhase01);
    Material->SetVectorParameterValue(TEXT("WaveWarpPhase2"), WarpPhase2);
    Material->SetVectorParameterValue(TEXT("MacroPhase"), MacroPhase);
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
    const UOceanSpectrumProfile* Profile = SpectralOcean->Profile;
    bNativeOceanGrid = Profile
        && (Profile->SourcePreset == TEXT("Dock_Default") || Profile->SourcePreset == TEXT("01_solomon_islands_Cloudy"))
        && !FParse::Param(FCommandLine::Get(), TEXT("LegacyOceanGrid"));
    if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Naval/M_OceanFFT.M_OceanFFT")))
    {
        OceanMaterial = UMaterialInstanceDynamic::Create(Base, this);
        Ocean->SetMaterial(0, OceanMaterial);
        SpectralOcean->ApplyAppearance(OceanMaterial);
        OceanMaterial->SetScalarParameterValue(TEXT("NativeSeaGrid"), bNativeOceanGrid ? 1.f : 0.f);
        OceanMaterial->SetScalarParameterValue(TEXT("OceanSpaceVariationEnabled"),
            Profile && Profile->SourcePreset == TEXT("01_solomon_islands_Cloudy") ? 1.f : 0.f);
    }
    if (bNativeOceanGrid)
        return;

    // Harbor and the comparison path use the original trial mesh.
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

void ASeaEnvironment::UpdateNativeOceanGrid(const FMinimalViewInfo& View)
{
    if (NativeGridTileCount > 0 && NativeGridEye.Equals(View.Location, .1)
        && NativeGridRotation.Equals(View.Rotation, .001)
        && NativeGridFov == View.FOV && NativeGridAspect == View.AspectRatio)
        return;

    constexpr double CentimetersPerBWUnit = 1500.;
    constexpr int32 LevelCount = 5;
    // Quality index 2 in the client uses this tile buffer before hardware tessellation.
    constexpr int32 TileSide = 65;
    constexpr double HorizonExtension = 20000.;
    const FVector2D Camera(-View.Location.Y / CentimetersPerBWUnit, View.Location.X / CentimetersPerBWUnit);
    const double Height = FMath::Abs(View.Location.Z) / CentimetersPerBWUnit;
    const double VerticalFov = FMath::RadiansToDegrees(2. * FMath::Atan(
        FMath::Tan(FMath::DegreesToRadians(View.FOV * .5)) / FMath::Max(1., double(View.AspectRatio))));
    // Client 0x14026e70a–0x14026e8c7 chooses the grid extent and morph distance scale.
    const double FovBlend = FMath::Clamp((50. - VerticalFov) / 46., 0., 1.);
    const double HeightBlend = FMath::Clamp((Height - 8.) / 12., 0., 1.);
    const double GridBlend = FMath::Min(1., HeightBlend + FovBlend);
    const double Radius = 290. + 26. * FMath::FloorToDouble(10. * GridBlend);
    const double DistanceScale = FMath::Lerp(1., .4, FovBlend);
    const double OriginStep = Radius / (TileSide - 1);
    const FVector Forward = View.Rotation.Vector();
    const FVector2D BiasedCenter = Camera + FVector2D(-Forward.Y, Forward.X) * (Radius * (1. - DistanceScale));
    const FVector2D Center = FVector2D(FMath::FloorToDouble(BiasedCenter.X / OriginStep) + .5,
        FMath::FloorToDouble(BiasedCenter.Y / OriginStep) + .5) * OriginStep;
    const FVector2D CameraLocal = Camera - Center;
    const FVector WorldCenter(Center.Y * CentimetersPerBWUnit, -Center.X * CentimetersPerBWUnit, 0.);

    double LODStart[LevelCount];
    FVector2D Morph[LevelCount];
    double Distance = 0.;
    double Minimum = FMath::Lerp(8., 11., GridBlend);
    double HalfWidth = Radius / (1 << (LevelCount - 1));
    for (int32 Level = 0; Level < LevelCount; ++Level)
    {
        LODStart[Level] = Distance;
        const double Span = FMath::Max(HalfWidth * UE_SQRT_2, Minimum);
        const double BlendSpan = .3 * Span;
        Distance += Span + BlendSpan;
        Morph[Level] = FVector2D(1. / BlendSpan, (BlendSpan - Distance) / BlendSpan);
        Minimum = (Span + BlendSpan) * FMath::Lerp(1.4, 2., GridBlend);
        HalfWidth *= 2.;
    }
    Morph[LevelCount - 1] = FVector2D::ZeroVector;

    const FMatrix ProjectionAxes(
        FPlane(0, 0, 1, 0), FPlane(1, 0, 0, 0), FPlane(0, 1, 0, 0), FPlane(0, 0, 0, 1));
    FConvexVolume Frustum;
    GetViewFrustumBounds(Frustum, FTranslationMatrix(WorldCenter - View.Location)
        * FInverseRotationMatrix(View.Rotation) * ProjectionAxes * View.CalculateProjectionMatrix(), false);

    struct FTile
    {
        FVector2D Min;
        FVector2D Max;
        int32 Level;
    };
    TArray<FTile, TInlineAllocator<64>> Pending;
    TArray<FTile, TInlineAllocator<64>> Visible;
    Pending.Add({FVector2D(-Radius, -Radius), FVector2D(Radius, Radius), LevelCount - 1});
    while (!Pending.IsEmpty())
    {
        const FTile Tile = Pending.Pop(EAllowShrinking::No);
        const FVector2D ExtMin(Tile.Min.X <= -Radius ? Tile.Min.X - HorizonExtension : Tile.Min.X,
            Tile.Min.Y <= -Radius ? Tile.Min.Y - HorizonExtension : Tile.Min.Y);
        const FVector2D ExtMax(Tile.Max.X >= Radius ? Tile.Max.X + HorizonExtension : Tile.Max.X,
            Tile.Max.Y >= Radius ? Tile.Max.Y + HorizonExtension : Tile.Max.Y);
        const FVector2D ExtCenter = (ExtMin + ExtMax) * .5;
        const FVector2D ExtHalf = (ExtMax - ExtMin) * .5;
        if (!Frustum.IntersectBox(FVector(ExtCenter.Y, -ExtCenter.X, 0.) * CentimetersPerBWUnit,
            FVector(ExtHalf.Y, ExtHalf.X, 4.) * CentimetersPerBWUnit))
            continue;

        // Client 0x14029e804–0x14029e894: split when the tile overlaps the
        // finer level's camera-centered square, including eye altitude.
        const double Limit = LODStart[Tile.Level] / DistanceScale;
        if (Tile.Level > 0 && Tile.Max.X - CameraLocal.X - Height >= -Limit
            && Tile.Max.Y - CameraLocal.Y - Height >= -Limit
            && Tile.Min.X - CameraLocal.X + Height <= Limit
            && Tile.Min.Y - CameraLocal.Y + Height <= Limit)
        {
            const FVector2D Mid = (Tile.Min + Tile.Max) * .5;
            Pending.Add({Tile.Min, Mid, Tile.Level - 1});
            Pending.Add({FVector2D(Mid.X, Tile.Min.Y), FVector2D(Tile.Max.X, Mid.Y), Tile.Level - 1});
            Pending.Add({FVector2D(Tile.Min.X, Mid.Y), FVector2D(Mid.X, Tile.Max.Y), Tile.Level - 1});
            Pending.Add({Mid, Tile.Max, Tile.Level - 1});
            continue;
        }
        Visible.Add(Tile);
    }
    if (Visible.IsEmpty())
        return;

    // The client provides these coarse-grid offsets for each 4×4 vertex block.
    static const FIntPoint CoarseOffset[16] = {
        {0,0}, {1,0}, {0,0}, {-1,0}, {0,1}, {1,1}, {0,1}, {-1,1},
        {0,0}, {1,0}, {0,0}, {-1,0}, {0,-1}, {1,-1}, {0,-1}, {-1,-1}};
    const int32 VertexCount = Visible.Num() * TileSide * TileSide;
    NativeGridVertices.SetNumUninitialized(VertexCount + 2, EAllowShrinking::No);
    NativeGridDisplacementWeights.SetNumUninitialized(VertexCount + 2, EAllowShrinking::No);
    int32 Index = 0;
    for (const FTile& Tile : Visible)
    {
        const double Step = (Tile.Max.X - Tile.Min.X) / (TileSide - 1);
        for (int32 Y = 0; Y < TileSide; ++Y)
        {
            for (int32 X = 0; X < TileSide; ++X)
            {
                FVector2D P = Tile.Min + FVector2D(X, Y) * Step;
                const FIntPoint Offset = CoarseOffset[(Y & 3) * 4 + (X & 3)];
                const double D = ((P - CameraLocal).Size() + Height) * DistanceScale;
                P += FVector2D(Offset.X, Offset.Y) * Step
                    * FMath::Clamp(D * Morph[Tile.Level].X + Morph[Tile.Level].Y, 0., 1.);
                const double Edge = FMath::Max(FMath::Abs(P.X), FMath::Abs(P.Y));
                NativeGridDisplacementWeights[Index] = FVector2D(
                    1. - FMath::Clamp((Edge - Radius) * .2 + 1., 0., 1.), 0.);
                if (FMath::Abs(P.X) >= Radius - .05)
                    P.X += FMath::Sign(P.X) * HorizonExtension;
                if (FMath::Abs(P.Y) >= Radius - .05)
                    P.Y += FMath::Sign(P.Y) * HorizonExtension;
                NativeGridVertices[Index++] = FVector(P.Y, -P.X, 0.) * CentimetersPerBWUnit;
            }
        }
    }
    NativeGridVertices[VertexCount] = FVector(0., 0., -2500.);
    NativeGridVertices[VertexCount + 1] = FVector(0., 0., 2500.);
    NativeGridDisplacementWeights[VertexCount] = FVector2D::ZeroVector;
    NativeGridDisplacementWeights[VertexCount + 1] = FVector2D::ZeroVector;

    if (Visible.Num() != NativeGridTileCount)
    {
        // Client 0x1402b0ec0 triangulates each 2×2 cell block around its center.
        static const int32 Fan[24] = {0,1,4, 1,2,4, 0,4,3, 4,2,5,
            3,4,6, 6,4,7, 4,8,7, 4,5,8};
        NativeGridIndices.Reset(Visible.Num() * FMath::Square(TileSide - 1) * 6);
        for (int32 Tile = 0; Tile < Visible.Num(); ++Tile)
        {
            const int32 Base = Tile * TileSide * TileSide;
            for (int32 Y = 0; Y < TileSide - 1; Y += 2)
                for (int32 X = 0; X < TileSide - 1; X += 2)
                    for (int32 Corner = 0; Corner < UE_ARRAY_COUNT(Fan); Corner += 3)
                    {
                        const auto Vertex = [=](int32 FanIndex)
                        {
                            return Base + (Y + FanIndex / 3) * TileSide + X + FanIndex % 3;
                        };
                        NativeGridIndices.Add(Vertex(Fan[Corner]));
                        NativeGridIndices.Add(Vertex(Fan[Corner + 2]));
                        NativeGridIndices.Add(Vertex(Fan[Corner + 1]));
                    }
        }
        Ocean->CreateMeshSection(0, NativeGridVertices, NativeGridIndices, {}, {}, NativeGridDisplacementWeights,
            {}, {}, {}, {}, false);
        if (NativeGridTileCount == 0)
            UE_LOG(LogTemp, Display, TEXT("OCEAN_NATIVE_GRID tiles=%d tile_side=%d lods=%d radius_bw=%.1f"),
                Visible.Num(), TileSide, LevelCount, Radius);
        NativeGridTileCount = Visible.Num();
    }
    else
    {
        Ocean->UpdateMeshSection(0, NativeGridVertices, {}, {}, NativeGridDisplacementWeights, {}, {}, {}, {});
    }
    Ocean->SetWorldLocation(WorldCenter);
    NativeGridEye = View.Location;
    NativeGridRotation = View.Rotation;
    NativeGridFov = View.FOV;
    NativeGridAspect = View.AspectRatio;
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

void ASeaEnvironment::BuildSourceCloudLighting(const FNavalDaylightSettings& Daylight,
    UDirectionalLightComponent& Sunlight, const FVector& ToSun, bool bCloudShadows, bool bDockContrast)
{
    bUseSourceCloudVolume = Daylight.CloudVolumeKilometers.Y > 0.f
        && !FParse::Param(FCommandLine::Get(), TEXT("NoSourceCloudVolume"));
    if (bUseSourceCloudVolume)
        UE_LOG(LogTemp, Display, TEXT("NAVAL_SOURCE_CLOUD_VOLUME bottom_km=%.3f depth_km=%.3f"),
            Daylight.CloudVolumeKilometers.X, Daylight.CloudVolumeKilometers.Y);
    if (!bCloudShadows) return;

    UMaterialInstanceDynamic* Function = UMaterialInstanceDynamic::Create(Daylight.CloudShadowMaterial, this);
    Sunlight.SetLightFunctionMaterial(Function);
    Sunlight.SetLightFunctionFadeDistance(30000000.f);
    Sunlight.SetLightFunctionDisabledBrightness(1.f);
    // Start at a native mask phase with direct sun on the ship and mixed light offshore.
    float CloudTimeOffset = bDockContrast ? 1223.f : 0.f;
    FParse::Value(FCommandLine::Get(), TEXT("SourceCloudPhaseSeconds="), CloudTimeOffset);
    for (UMaterialInstanceDynamic* Receiver : {Function, OceanMaterial.Get()})
    {
        if (!Receiver) continue;
        Receiver->SetScalarParameterValue(TEXT("SourceDockCloudContrast"), bDockContrast ? 1.f : 0.f);
        Receiver->SetScalarParameterValue(TEXT("SourceCloudTimeOffset"), CloudTimeOffset);
    }
    const bool bVolumeProjection = bUseSourceCloudVolume && Daylight.CloudProjectionMaterial
        && !FParse::Param(FCommandLine::Get(), TEXT("SourceCloudMaskOnly"));
    const bool bVolumeOnly = bVolumeProjection && FParse::Param(FCommandLine::Get(), TEXT("SourceCloudVolumeShadow"));
    if (bVolumeProjection)
    {
        constexpr float WidthCm = 4000000.f;
        constexpr int32 MapSize = 512;
        const FLinearColor SunDirection(ToSun.X, ToSun.Y, ToSun.Z);
        SourceCloudProjection = NewObject<UTextureRenderTarget2D>(this, TEXT("SourceCloudProjection"));
        SourceCloudProjection->RenderTargetFormat = RTF_R16f;
        SourceCloudProjection->ClearColor = FLinearColor::White;
        SourceCloudProjection->AddressX = TA_Clamp;
        SourceCloudProjection->AddressY = TA_Clamp;
        SourceCloudProjection->Filter = TF_Bilinear;
        SourceCloudProjection->InitAutoFormat(MapSize, MapSize);
        SourceCloudProjection->UpdateResourceImmediate(true);
        UMaterialInstanceDynamic* Projection = UMaterialInstanceDynamic::Create(Daylight.CloudProjectionMaterial, this);
        Projection->SetVectorParameterValue(TEXT("SourceCloudToSun"), SunDirection);
        Projection->SetScalarParameterValue(TEXT("SourceCloudProjectionWidth"), WidthCm);
        UKismetRenderingLibrary::DrawMaterialToRenderTarget(this, SourceCloudProjection, Projection);
        if (FParse::Param(FCommandLine::Get(), TEXT("SourceCloudProjectionValidate")))
        {
            TArray<FLinearColor> Samples;
            FTextureRenderTargetResource* Resource = SourceCloudProjection->GameThread_GetRenderTargetResource();
            if (Resource && Resource->ReadLinearColorPixels(Samples) && !Samples.IsEmpty())
            {
                float Minimum = 1.f;
                float Maximum = 0.f;
                int32 Shadowed = 0;
                double NearestDistanceSquared = TNumericLimits<double>::Max();
                FVector2D NearestShadowMeters = FVector2D::ZeroVector;
                for (int32 Index = 0; Index < Samples.Num(); ++Index)
                {
                    const FLinearColor& Sample = Samples[Index];
                    Minimum = FMath::Min(Minimum, Sample.R);
                    Maximum = FMath::Max(Maximum, Sample.R);
                    Shadowed += Sample.R < .95f ? 1 : 0;
                    if (Sample.R < .60f)
                    {
                        const FVector2D UV((Index % MapSize + .5) / MapSize, (Index / MapSize + .5) / MapSize);
                        const FVector2D Meters = (UV - FVector2D(.5, .5)) * (WidthCm / 100.f);
                        const double DistanceSquared = FVector2D::DistSquared(Meters, FVector2D(-1100., -800.));
                        if (DistanceSquared < NearestDistanceSquared)
                        {
                            NearestDistanceSquared = DistanceSquared;
                            NearestShadowMeters = Meters;
                        }
                    }
                }
                UE_LOG(LogTemp, Display, TEXT("NAVAL_CLOUD_PROJECTION_RANGE min=%.4f max=%.4f shadowed=%.4f samples=%d nearest_below_0.6_m=(%.1f,%.1f)"),
                    Minimum, Maximum, float(Shadowed) / Samples.Num(), Samples.Num(), NearestShadowMeters.X, NearestShadowMeters.Y);
            }
            else
            {
                UE_LOG(LogTemp, Warning, TEXT("NAVAL_CLOUD_PROJECTION_RANGE readback failed"));
            }
        }

        for (UMaterialInstanceDynamic* Receiver : {Function, OceanMaterial.Get()})
        {
            if (!Receiver) continue;
            Receiver->SetTextureParameterValue(TEXT("SourceCloudProjection"), SourceCloudProjection);
            Receiver->SetVectorParameterValue(TEXT("SourceCloudToSun"), SunDirection);
            Receiver->SetScalarParameterValue(TEXT("SourceCloudProjectionWidth"), WidthCm);
            Receiver->SetScalarParameterValue(TEXT("SourceCloudProjectionEnabled"), bVolumeOnly ? 2.f : 1.f);
        }
    }
    UE_LOG(LogTemp, Display, TEXT("NAVAL_SOURCE_CLOUD_SHADOWS mode=%s profile=%s start_phase_s=%.1f"),
        bVolumeOnly ? TEXT("VolumeProjection") : bVolumeProjection ? TEXT("AuthoredMask+VolumeProjection") : TEXT("AuthoredMask"),
        bDockContrast ? TEXT("Dock/Default") : TEXT("Ocean/Sunny"), CloudTimeOffset);
}

void ASeaEnvironment::BuildLighting()
{
    const UOceanSpectrumProfile* Profile = SpectralOcean->Profile;
    const FNavalDaylightSettings* Daylight = Profile && Profile->Daylight.SkyMaterial ? &Profile->Daylight : nullptr;
    const FNavalDockContrastSettings* Dock = Daylight ? Profile->ActiveDockContrast() : nullptr;
    const TArray<FLinearColor>* AmbientSH = Dock ? &Dock->AmbientSH : Daylight ? &Daylight->AmbientSH : nullptr;
    const bool bSourceTransmission = Daylight && Daylight->AbsorptionPerCm.R > 0.f
        && !FParse::Param(FCommandLine::Get(), TEXT("LegacyWaterOptics"));
    bUseSourceWaterRange = bSourceTransmission && Daylight->FogColorDensity.A > 0.f
        && !FParse::Param(FCommandLine::Get(), TEXT("LegacyWaterRange"));
    const FLinearColor Angles = Profile ? Profile->SceneSolarAngles() : FLinearColor(222,38,.53f,0);
    const FLinearColor Solar = Dock ? Dock->SolarColor : Daylight ? Daylight->SolarColor : Profile ? Profile->SolarColor : FLinearColor(3,3,3,1);
    float SceneSunYaw = Angles.R;
    float SceneSunPitch = Angles.G;
    FParse::Value(FCommandLine::Get(), TEXT("SceneSunYaw="), SceneSunYaw);
    FParse::Value(FCommandLine::Get(), TEXT("SceneSunPitch="), SceneSunPitch);
    SceneSunPitch = FMath::Clamp(SceneSunPitch, 5.f, 80.f);
    const FVector ToSun = FRotator(SceneSunPitch, SceneSunYaw, 0.f).Vector();
    ADirectionalLight* Sun = GetWorld()->SpawnActor<ADirectionalLight>(FVector(0, 0, 200000),
        FRotator::ZeroRotator);
    Sun->SetMobility(EComponentMobility::Movable);
    // Spawning composes the requested transform with ADirectionalLight's -46° template pitch.
    // Assign the incoming ray after spawning so the mesh and water see the same sun.
    Sun->SetActorRotation((-ToSun).Rotation());
    UDirectionalLightComponent* Sunlight = Cast<UDirectionalLightComponent>(Sun->GetLightComponent());
    // Both the native ship shader and UE diffuse BRDF apply the Lambert 1/pi factor.
    Sunlight->SetIntensity(Daylight ? Solar.R * SourceRadianceToScene : 105000.f);
    Sunlight->SetLightColor(Solar / FMath::Max(Solar.R, .001f));
    Sunlight->SetLightSourceAngle(Angles.B);
    Sunlight->SetAtmosphereSunLight(!Daylight);
    Sunlight->SetDynamicShadowDistanceMovableLight(200000.f);
    const bool bSourceWaterLighting = bSourceTransmission
        && !FParse::Param(FCommandLine::Get(), TEXT("LegacyWaterLighting"));
    const bool bCloudShadows = bSourceWaterLighting && Daylight->CloudShadowMaterial
        && !FParse::Param(FCommandLine::Get(), TEXT("NoSourceCloudShadows"));
    if (bSourceWaterLighting)
        BuildSourceCloudLighting(*Daylight, *Sunlight, ToSun, bCloudShadows, Dock != nullptr);
    if (OceanMaterial)
    {
        OceanMaterial->SetVectorParameterValue(TEXT("SourceSunVector"), FLinearColor(ToSun.X, ToSun.Y, ToSun.Z));
        OceanMaterial->SetScalarParameterValue(TEXT("UESunReferenceLux"), Sunlight->Intensity);
        if (Daylight)
        {
            OceanMaterial->SetVectorParameterValue(TEXT("SourceSolarColor"), Solar);
            OceanMaterial->SetScalarParameterValue(TEXT("SourceDirectDaylight"), 1.f);
            OceanMaterial->SetScalarParameterValue(TEXT("SourceCloudShadows"), bCloudShadows ? 1.f : 0.f);
            OceanMaterial->SetScalarParameterValue(TEXT("SourceWaterLighting"), bSourceWaterLighting ? 1.f : 0.f);
            OceanMaterial->SetScalarParameterValue(TEXT("SourceWaterGeometryShadows"), bSourceWaterLighting
                && !FParse::Param(FCommandLine::Get(), TEXT("NoSourceWaterShadows")) ? 1.f : 0.f);
            OceanMaterial->SetScalarParameterValue(TEXT("SourceCloudReflectionInfluence"),
                Dock ? Dock->CloudReflectionInfluence : Daylight->CloudReflectionInfluence);
            OceanMaterial->SetTextureParameterValue(TEXT("SourceReflectionProbe"), Daylight->ReflectionProbe);
            // The Dock probe contains the bright sky lobe around the authored Dock sun.
            // Keep the Sunny probe for the hybrid scene's fog and subsurface lighting.
            const bool bDockProbe = Dock && Profile->ReflectionProbe
                && !FParse::Param(FCommandLine::Get(), TEXT("LegacySolarReflection"));
            OceanMaterial->SetTextureParameterValue(TEXT("SourceEnvironmentProbe"),
                bDockProbe ? Profile->ReflectionProbe.Get() : Daylight->ReflectionProbe.Get());
            if (bSourceTransmission)
            {
                OceanMaterial->SetScalarParameterValue(TEXT("SourceOpaqueTransmission"), 1.f);
                OceanMaterial->SetVectorParameterValue(TEXT("SourceWaterOptics"), Daylight->WaterOptics);
                OceanMaterial->SetVectorParameterValue(TEXT("WaterAbsorptionPerCm"), Daylight->AbsorptionPerCm);
                const FLinearColor Turbidity = Dock ? Dock->Turbidity : Daylight->Turbidity;
                OceanMaterial->SetVectorParameterValue(TEXT("SourceTurbidity"), Turbidity);
                OceanMaterial->SetVectorParameterValue(TEXT("SourceTurbiditySecondary"),
                    Dock ? Dock->TurbiditySecondary : Daylight->TurbiditySecondary);
                OceanMaterial->SetScalarParameterValue(TEXT("SourceTurbidityDesaturationPower"),
                    Dock ? Dock->TurbidityDesaturationPower : Daylight->TurbidityDesaturationPower);
                OceanMaterial->SetVectorParameterValue(TEXT("SourceSubsurfaceSun"), Dock ? Dock->SubsurfaceSun : Daylight->SubsurfaceSun);
                OceanMaterial->SetVectorParameterValue(TEXT("SourceSubsurfaceEnv"), Dock ? Dock->SubsurfaceEnvironment : Daylight->SubsurfaceEnvironment);
                OceanMaterial->SetVectorParameterValue(TEXT("SourceSubsurfaceColor"), Dock ? Dock->SubsurfaceColor : Daylight->SubsurfaceColor);
                OceanMaterial->SetVectorParameterValue(TEXT("SourceFoamSubsurfaceRamps"), Daylight->FoamSubsurfaceRamps);
                OceanMaterial->SetVectorParameterValue(TEXT("SourceFoamSubsurfaceParams"), Daylight->FoamSubsurfaceParams);
                OceanMaterial->SetScalarParameterValue(TEXT("SourceGlitterIntensity"), Dock ? Dock->Glitter.X : Daylight->GlitterRefraction.R);
                OceanMaterial->SetScalarParameterValue(TEXT("SourceGlitterGlossiness"), Dock ? Dock->Glitter.Y : Daylight->GlitterRefraction.G);
                OceanMaterial->SetScalarParameterValue(TEXT("SourceRefractionDistortion"), Daylight->GlitterRefraction.B);
                UE_LOG(LogTemp, Display, TEXT("NAVAL_SOURCE_WATER_OPTICS lighting=%s refraction=%.3f extinction_cm=%.6f/%.6f/%.6f turbidity_gain=%.3f"),
                    Dock ? TEXT("Dock/Default") : TEXT("Ocean/Sunny"), Daylight->GlitterRefraction.B,
                    Daylight->AbsorptionPerCm.R, Daylight->AbsorptionPerCm.G, Daylight->AbsorptionPerCm.B, Turbidity.A);
            }
            if (bUseSourceWaterRange)
            {
                OceanMaterial->SetScalarParameterValue(TEXT("SourceWaterRange"), 1.f);
                OceanMaterial->SetVectorParameterValue(TEXT("SourceReflectionRange"), Daylight->ReflectionRange);
                OceanMaterial->SetVectorParameterValue(TEXT("SourceRangeFogColor"), Daylight->FogColorDensity);
                OceanMaterial->SetVectorParameterValue(TEXT("SourceRangeFogShape"), Daylight->FogShape);
                OceanMaterial->SetVectorParameterValue(TEXT("SourceRangeFogSky"), Daylight->FogSky);
                UE_LOG(LogTemp, Display, TEXT("NAVAL_SOURCE_WATER_RANGE facets=9 roughness=%.3f fresnel_bw=%.1f fog_density=%.4f"),
                    Daylight->WaterOptics.G, Daylight->ReflectionRange.G, Daylight->FogColorDensity.A);
            }
            const bool bHasAmbientSH = AmbientSH->Num() == 7;
            OceanMaterial->SetScalarParameterValue(TEXT("SourceFoamSHEnabled"), bHasAmbientSH ? 1.f : 0.f);
            if (bHasAmbientSH)
                for (int32 Index = 0; Index < 7; ++Index)
                    OceanMaterial->SetVectorParameterValue(FName(*FString::Printf(TEXT("SourceFoamSH%d"), Index)),
                        (*AmbientSH)[Index]);
        }
        // UE's on-ground illuminance already contains this light's RGB. The
        // source foam adapter removes the second colour tint while retaining
        // its direct-light luminance; this switch isolates the correction.
        float FoamSingleSunTint=1.f;
        FParse::Value(FCommandLine::Get(), TEXT("FoamSingleSunTint="), FoamSingleSunTint);
        if (FParse::Param(FCommandLine::Get(), TEXT("FoamLegacySunTint"))) FoamSingleSunTint=0.f;
        FoamSingleSunTint=FMath::Clamp(FoamSingleSunTint,0.f,1.f);
        OceanMaterial->SetScalarParameterValue(TEXT("SourceFoamSingleSunTint"), FoamSingleSunTint);
        UE_LOG(LogTemp,Display,TEXT("OCEAN_FOAM_SUN_TINT single_tint=%.2f"), FoamSingleSunTint);
    }
    if (!Daylight)
    {
        AActor* AtmosphereActor = GetWorld()->SpawnActor<AActor>();
        USkyAtmosphereComponent* Atmosphere = NewObject<USkyAtmosphereComponent>(AtmosphereActor);
        AtmosphereActor->SetRootComponent(Atmosphere);
        AtmosphereActor->AddInstanceComponent(Atmosphere);
        Atmosphere->RegisterComponent();
    }
    SkyLight = NewObject<UNavalSkyLightComponent>(this, TEXT("NavalSkyLight"));
    SkyLight->SetupAttachment(RootComponent);
    SkyLight->SetMobility(EComponentMobility::Movable);
    if (Profile && Profile->ReflectionProbe)
    {
        SkyLight->SourceType = SLS_SpecifiedCubemap;
        SkyLight->SetCubemap(Daylight ? Daylight->SceneReflectionProbe : Profile->ReflectionProbe);
        float SceneSkyFill = Profile->SourcePreset == TEXT("Dock_Default") ? 1.25f : 1.f;
        FParse::Value(FCommandLine::Get(), TEXT("SceneSkyFill="), SceneSkyFill);
        // UE captured-sky diffuse floor for shadow-side ship detail.
        SkyLight->SetIntensity(SourceRadianceToScene * (Daylight ? 1.f :
            Profile->AmbientMultiplier * FMath::Clamp(SceneSkyFill, .5f, 2.f)));
        if (Daylight)
        {
            SkyLight->bLowerHemisphereIsBlack = false;
            SkyLight->SetSourceDiffuse(*AmbientSH);
        }

        const bool bDock = Profile->SourcePreset == TEXT("Dock_Default");
        UStaticMesh* Dome = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Naval/OceanV4/SM_SourceSky.SM_SourceSky"));
        const TCHAR* SkyPath = bDock ? TEXT("/Game/Naval/OceanV4/M_DockSourceSky.M_DockSourceSky")
            : TEXT("/Game/Naval/OceanV4/M_SolomonSourceSky.M_SolomonSourceSky");
        UMaterialInterface* SkyMaterial = Daylight ? Daylight->SkyMaterial.Get() : LoadObject<UMaterialInterface>(nullptr, SkyPath);
        if (Dome && SkyMaterial)
        {
            SourceSky = NewObject<UStaticMeshComponent>(this, TEXT("SourceSky"));
            SourceSky->SetupAttachment(RootComponent);
            SourceSky->SetStaticMesh(Dome);
            if (bUseSourceWaterRange || bUseSourceCloudVolume)
            {
                UMaterialInstanceDynamic* SkyInstance = UMaterialInstanceDynamic::Create(SkyMaterial, this);
                SkyInstance->SetScalarParameterValue(TEXT("SourceWaterRange"), bUseSourceWaterRange ? 1.f : 0.f);
                SkyInstance->SetVectorParameterValue(TEXT("SourceRangeFogColor"), Daylight->FogColorDensity);
                SkyInstance->SetVectorParameterValue(TEXT("SourceRangeFogShape"), Daylight->FogShape);
                SkyInstance->SetVectorParameterValue(TEXT("SourceRangeFogSky"), Daylight->FogSky);
                SkyInstance->SetTextureParameterValue(TEXT("SourceSkyHorizonProbe"), Daylight->ReflectionProbe);
                SkyInstance->SetScalarParameterValue(TEXT("SourceCloudVolume"), bUseSourceCloudVolume ? 1.f : 0.f);
                SkyInstance->SetVectorParameterValue(TEXT("SourceCloudToSun"), FLinearColor(ToSun.X, ToSun.Y, ToSun.Z));
                SkyInstance->SetVectorParameterValue(TEXT("SourceCloudSunColor"), Daylight->SolarColor);
                SourceSky->SetMaterial(0, SkyInstance);
            }
            else SourceSky->SetMaterial(0, SkyMaterial);
            SourceSky->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            SourceSky->SetCastShadow(false);
            // Original sky vertices are pushed to reversed-Z far depth. Keep
            // UE's camera-centered dome beyond even the extended sea-grid corners.
            SourceSky->SetRelativeScale3D(FVector(bUseSourceWaterRange ? 10000. : 300.));
            SourceSky->RegisterComponent();
        }
    }
    else
    {
        SkyLight->SetIntensity(1.1f);
        SkyLight->SetRealTimeCaptureEnabled(true);
    }
    AddInstanceComponent(SkyLight);
    SkyLight->RegisterComponent();
    if (!bUseSourceWaterRange)
    {
        AExponentialHeightFog* Fog = GetWorld()->SpawnActor<AExponentialHeightFog>();
        Fog->GetComponent()->SetFogDensity(.0007f);
        Fog->GetComponent()->SetFogHeightFalloff(.08f);
        Fog->GetComponent()->SetFogInscatteringColor(FLinearColor(.48f, .64f, .72f));
        Fog->GetComponent()->SetStartDistance(120000.f);
        Fog->GetComponent()->SetFogMaxOpacity(.45f);
    }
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
    if (Daylight)
    {
        // UE basic metering supplies a geometric mean and targets 18% gray.
        // Convert the source average-luminance limits to UE's EV100 white point.
        constexpr float UEMiddleGray = .18f;
        const FLinearColor Exposure = Daylight->Exposure;
        Post->Settings.bOverride_AutoExposureMethod = true;
        Post->Settings.AutoExposureMethod = AEM_Basic;
        Post->Settings.AutoExposureMinBrightness = FMath::Log2(SourceRadianceToScene * Exposure.R / UEMiddleGray);
        Post->Settings.AutoExposureMaxBrightness = FMath::Log2(SourceRadianceToScene * Exposure.G / UEMiddleGray);
        Post->Settings.AutoExposureBias = FMath::Log2(Exposure.B / UEMiddleGray);
        Post->Settings.BloomIntensity = Daylight->BloomAmount;
        if (UMaterialInterface* Resolve = LoadObject<UMaterialInterface>(nullptr,
            TEXT("/Game/Naval/OceanV4/M_OceanSunnyTonemap.M_OceanSunnyTonemap")))
        {
            UMaterialInstanceDynamic* ToneMapper = UMaterialInstanceDynamic::Create(Resolve, Post);
            ToneMapper->SetVectorParameterValue(TEXT("SourceGTCurve"), Daylight->ToneCurve);
            Post->AddOrUpdateBlendable(ToneMapper);
        }
        const FLinearColor NativeSun = Dock ? Dock->SolarAngles : Daylight->SolarAngles;
        const FRotator ActualSun = (-Sunlight->GetDirection()).Rotation();
        UE_LOG(LogTemp, Display, TEXT("NAVAL_SCENE_LIGHTING sun_profile=%s native_sun=%.2f/%.2f ue_sun=%.2f/%.2f rgb=%.4f/%.4f/%.4f eye=%.3f..%.3f gray=%.3f"),
            Dock ? TEXT("Dock/Default") : TEXT("Ocean/Sunny"),
            NativeSun.R, NativeSun.G, ActualSun.Yaw, ActualSun.Pitch, Solar.R, Solar.G, Solar.B,
            Exposure.R, Exposure.G, Exposure.B);
    }
}

void ASeaEnvironment::RefreshSkyLighting()
{
    const UOceanSpectrumProfile* Profile = SpectralOcean ? SpectralOcean->Profile : nullptr;
    if (!Profile || !Profile->ReflectionProbe || !SourceSky || !OceanMaterial || !SkyCubeCapture || !SkyLight)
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
    SkyCubeCapture->CaptureScene();
    OceanMaterial->SetTextureParameterValue(TEXT("LiveSkyCube"), SkyCubeTarget);
    SkyCubeWarmupFrames = 3;

    if (!Profile->Daylight.SkyMaterial)
    {
        SkyLight->SetWorldLocation(SkyCenter);
        SkyLight->SourceType = SLS_CapturedScene;
        SkyLight->bCaptureEmissiveOnly = true;
        // The sky dome already emits source radiance multiplied by 2^13.2.
        float SceneSkyFill = Profile->SourcePreset == TEXT("Dock_Default") ? 1.25f : 1.f;
        FParse::Value(FCommandLine::Get(), TEXT("SceneSkyFill="), SceneSkyFill);
        SkyLight->SetIntensity(Profile->AmbientMultiplier * FMath::Clamp(SceneSkyFill, .5f, 2.f));
        SkyLight->RecaptureSky();
    }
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
        constexpr float NeighborSpacing = 2.f * FOceanLocalDispatch::CellSize;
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
            const float ExpectedX = (Data[Index-1].R.GetFloat() - Data[Index+1].R.GetFloat()) / NeighborSpacing;
            const float ExpectedY = (Data[Index-Size].R.GetFloat() - Data[Index+Size].R.GetFloat()) / NeighborSpacing;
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
    if (SkyLight) SkyLight->ApplySourceDiffuseAfterCapture();
    if (SkyCubeWarmupFrames > 0 && --SkyCubeWarmupFrames == 0 && OceanMaterial)
    {
        const bool bUseLiveSky = FParse::Param(FCommandLine::Get(), TEXT("LiveSourceSky"))
            && !FParse::Param(FCommandLine::Get(), TEXT("SourceProbeOnly"));
        OceanMaterial->SetScalarParameterValue(TEXT("LiveSkyCubeEnabled"), bUseLiveSky ? 1.f : 0.f);
        const bool bUseReflectionSky = bUseSourceWaterRange && bUseLiveSky;
        OceanMaterial->SetScalarParameterValue(TEXT("SourceReflectionSkyReady"), bUseReflectionSky ? 1.f : 0.f);
        UE_LOG(LogTemp, Display, TEXT("OCEAN_SKY_CAPTURE %s"), bUseReflectionSky ? TEXT("range reflection sky ready") :
            bUseSourceWaterRange ? TEXT("range reflection using authored probe") : bUseLiveSky ? TEXT("active") : TEXT("source probe only"));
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
        if (bNativeOceanGrid && Player->PlayerCameraManager)
            UpdateNativeOceanGrid(Player->PlayerCameraManager->GetCameraCacheView());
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
            if (!bNativeOceanGrid)
            {
                Center.Z = 0;
                Ocean->SetWorldLocation(Center);
                if (FarWater) FarWater->SetWorldLocation(Center + FarWaterOffset);
            }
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
            if (Ship->PatrolNumber > 0)
            {
                Wake->bCompositeOnOcean = false;
                Wake->FoamLifetime = 12.f;
                Wake->SampleSpacing = 650.f;
            }
            Ship->AddInstanceComponent(Wake);
            Wake->RegisterComponent();
        }
    }
}
