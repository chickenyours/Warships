#include "SeaFeedback.h"

#include "SeaEnvironment.h"
#include "Components/AudioComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Sound/SoundWave.h"

ASeaFeedback::ASeaFeedback()
{
    PrimaryActorTick.bCanEverTick = true;
    SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("FeedbackRoot")));
}

void ASeaFeedback::Emit(UWorld* World, FVector Location, FName Kind, float Strength)
{
    if (!World) return;
    if (Kind == TEXT("Wake")) return; // UNavalWakeComponent owns continuous world-space tracks.
    FTransform Transform(Location);
    ASeaFeedback* Effect = World->SpawnActorDeferred<ASeaFeedback>(StaticClass(), Transform);
    if (!Effect) return;
    Effect->EffectKind = Kind;
    Effect->EffectStrength = FMath::Clamp(Strength, .2f, 4.f);
    UGameplayStatics::FinishSpawningActor(Effect, Transform);
}

void ASeaFeedback::BeginPlay()
{
    Super::BeginPlay();
    const bool bWake = EffectKind == TEXT("Wake");
    const bool bWater = EffectKind == TEXT("Splash") || bWake;
    const bool bMuzzle = EffectKind == TEXT("Muzzle");
    Duration = bWake ? 7.f : bWater ? 3.f : bMuzzle ? 1.7f : 3.5f;
    SetLifeSpan(Duration);
    const int32 Count = bWake ? 1 : bWater ? 12 : 9;
    UStaticMesh* Sphere = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
    UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
    UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr,
        bWake ? TEXT("/Game/Naval/M_Foam.M_Foam") : TEXT("/Game/Naval/M_FX.M_FX"));
    if (!Base)
    {
        Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
    }
    FRandomStream Random(GetUniqueID());
    for (int32 Index = 0; Index < Count; ++Index)
    {
        UStaticMeshComponent* Particle = NewObject<UStaticMeshComponent>(this);
        Particle->SetupAttachment(RootComponent);
        Particle->SetStaticMesh(bWake ? Plane : Sphere);
        Particle->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Particle->SetCastShadow(false);
        Particle->RegisterComponent();
        AddInstanceComponent(Particle);
        UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(Base, this);
        Material->SetVectorParameterValue(TEXT("Tint"), bWater ? FLinearColor(.72f, .86f, .88f) : FLinearColor(1.f, .35f, .06f));
        Material->SetScalarParameterValue(TEXT("Glow"), bWater ? 0.f : 18000.f);
        Material->SetScalarParameterValue(TEXT("Fade"), 1.f);
        Particle->SetMaterial(0, Material);
        const FVector Scale = bWake ? FVector(7.f, 5.f, 1.f) * EffectStrength
            : FVector(Random.FRandRange(.8f, 1.6f), Random.FRandRange(.8f, 1.6f), bWater ? 3.f : 1.4f) * EffectStrength;
        Particle->SetRelativeScale3D(Scale);
        Particle->SetRelativeRotation(FRotator(0, Random.FRandRange(0, 360), 0));
        Particle->SetRelativeLocation(FVector(0, 0, bWake ? 15.f : 0.f));
        const float Angle = Random.FRandRange(0.f, 2.f * PI);
        FVector Velocity(FMath::Cos(Angle) * Random.FRandRange(50, 230), FMath::Sin(Angle) * Random.FRandRange(50, 230),
            bWater ? Random.FRandRange(420, 1000) : Random.FRandRange(100, 450));
        if (bWake) Velocity = FVector::ZeroVector;
        Particles.Add(Particle);
        Materials.Add(Material);
        Velocities.Add(Velocity * EffectStrength);
        InitialScales.Add(Scale);
    }
    if (!bWater)
    {
        Flash = NewObject<UPointLightComponent>(this);
        Flash->SetupAttachment(RootComponent);
        Flash->SetIntensity(18000000.f * EffectStrength);
        Flash->SetAttenuationRadius(bMuzzle ? 7000.f : 11000.f);
        Flash->SetLightColor(FLinearColor(1.f, .48f, .13f));
        Flash->SetCastShadows(false);
        Flash->RegisterComponent();
        AddInstanceComponent(Flash);
    }
    if (!bWake)
    {
        const TCHAR* SoundPath = bWater ? TEXT("/Game/Naval/Audio/splash.splash")
            : bMuzzle ? TEXT("/Game/Naval/Audio/gun.gun") : TEXT("/Game/Naval/Audio/impact.impact");
        if (USoundWave* Sound = LoadObject<USoundWave>(nullptr, SoundPath))
        {
            UAudioComponent* Audio = NewObject<UAudioComponent>(this);
            Audio->SetupAttachment(RootComponent);
            Audio->bAutoActivate = false;
            Audio->bAutoDestroy = true;
            Audio->bStopWhenOwnerDestroyed = false;
            Audio->bOverrideAttenuation = true;
            Audio->AttenuationOverrides.bAttenuate = true;
            Audio->AttenuationOverrides.bSpatialize = true;
            Audio->AttenuationOverrides.AttenuationShapeExtents = FVector(30000.f, 0, 0);
            Audio->AttenuationOverrides.FalloffDistance = 450000.f;
            Audio->SetSound(Sound);
            Audio->SetVolumeMultiplier(bMuzzle ? .65f : .8f);
            Audio->SetPitchMultiplier(Random.FRandRange(.94f, 1.06f));
            Audio->RegisterComponent();
            AddInstanceComponent(Audio);
            Audio->Play();
        }
    }
}

void ASeaFeedback::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    Age += DeltaSeconds;
    const bool bWake = EffectKind == TEXT("Wake");
    const bool bWater = EffectKind == TEXT("Splash") || bWake;
    const float Life = FMath::Clamp(Age / Duration, 0.f, 1.f);
    if (Flash) Flash->SetIntensity(18000000.f * EffectStrength * FMath::Max(0.f, 1.f - Age / .17f));
    for (int32 Index = 0; Index < Particles.Num(); ++Index)
    {
        UStaticMeshComponent* Particle = Particles[Index];
        if (bWake)
        {
            FVector Position = GetActorLocation();
            Position.Z = ASeaEnvironment::WaterHeight(Position, GetWorld()->GetTimeSeconds()) + 18.f;
            Particle->SetWorldLocation(Position);
            Particle->SetRelativeScale3D(InitialScales[Index] * (1.f + Life * 2.8f));
            Materials[Index]->SetScalarParameterValue(TEXT("Fade"), .48f * FMath::Square(1.f - Life));
            continue;
        }
        const FVector Velocity = Velocities[Index];
        const double Gravity = bWater ? 500.0 : 50.0;
        const FVector Offset = Velocity * Age + FVector(Age * 65.f, 0, -.5 * Gravity * Age * Age);
        Particle->SetRelativeLocation(Offset);
        Particle->SetRelativeScale3D(InitialScales[Index] * (1.f + Life * (bWater ? .7f : 4.f)));
        Materials[Index]->SetScalarParameterValue(TEXT("Fade"), FMath::Square(1.f - Life) * .85f);
        if (!bWater)
        {
            const float Smoke = FMath::Clamp((Age - .08f) / .22f, 0.f, 1.f);
            Materials[Index]->SetVectorParameterValue(TEXT("Tint"), FMath::Lerp(FLinearColor(1.f, .35f, .06f), FLinearColor(.12f, .13f, .14f), Smoke));
            Materials[Index]->SetScalarParameterValue(TEXT("Glow"), 18000.f * (1.f - Smoke));
        }
    }
}
