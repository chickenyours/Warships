#include "SeaFeedback.h"

#include "NavalEffectSprites.h"
#include "Components/AudioComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Sound/SoundWave.h"

namespace
{
    struct FSourceLayer
    {
        const TCHAR* Material;
        int32 Count;
        float EmissionWindow, Delay, Lifetime;
        FVector2D Size, AgeRate;
        float WidthRatio;
        FVector PositionMin, PositionMax, VelocityMin, VelocityMax;
        FVector Stream;
        float StreamHalfLife, Gravity, Inherit;
        float Rotation, RotationRange;
        FVector2D CenterOffset;
        FIntPoint Atlas;
        int32 FirstFrame, LastFrame;
        float MotionWarp;
        bool bUpright, bFlipX;
        TConstArrayView<FNavalEffectValueKey> SizeKeys, FrameRateKeys;
        TConstArrayView<FNavalEffectColorKey> TintKeys;
    };

#include "SourceBattleVfx.inl"

    TConstArrayView<FSourceLayer> GetLayers(ENavalFeedback Kind)
    {
        switch (Kind)
        {
        case ENavalFeedback::Muzzle: return MuzzleLayers;
        case ENavalFeedback::SecondaryMuzzle: return SecondaryMuzzleLayers;
        case ENavalFeedback::ShipHit: return ShipHitLayers;
        case ENavalFeedback::GroundHit: return GroundHitLayers;
        case ENavalFeedback::WaterImpact: return WaterImpactLayers;
        }
        return {};
    }

    constexpr double CentimetersPerSourceUnit = 1500.;
    constexpr float FlashIntensity = 18000000.f;
}

ASeaFeedback::ASeaFeedback()
{
    PrimaryActorTick.bCanEverTick = true;
    SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("FeedbackRoot")));
}

void ASeaFeedback::Emit(UWorld* World, const FVector& Location, ENavalFeedback Kind,
    const FVector& Direction, float Strength, const FVector& InheritedVelocity)
{
    if (!World || World->GetNetMode() == NM_DedicatedServer) return;
    const FTransform Transform(Location);
    ASeaFeedback* Effect = World->SpawnActorDeferred<ASeaFeedback>(StaticClass(), Transform);
    if (!Effect) return;
    Effect->EffectKind = Kind;
    Effect->EffectDirection = Direction.GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
    Effect->InheritedMotion = InheritedVelocity;
    Effect->EffectStrength = FMath::Clamp(Strength, .2f, 4.f);
    UGameplayStatics::FinishSpawningActor(Effect, Transform);
}

void ASeaFeedback::BeginPlay()
{
    Super::BeginPlay();
    const bool bWater = EffectKind == ENavalFeedback::WaterImpact;
    const bool bSecondaryMuzzle = EffectKind == ENavalFeedback::SecondaryMuzzle;
    const bool bMuzzle = EffectKind == ENavalFeedback::Muzzle || bSecondaryMuzzle;
    const FMatrix Basis = FRotationMatrix::MakeFromXZ(EffectDirection, FVector::UpVector);
    auto ToWorld = [&Basis, bWater](const FVector& Source)
    {
        const FVector Offset = FVector(Source.Z, -Source.X, Source.Y) * CentimetersPerSourceUnit;
        return bWater ? Offset : FVector(Basis.TransformVector(Offset));
    };
    FRandomStream Random(GetUniqueID());
    auto Between = [&Random](const FVector& Min, const FVector& Max)
    {
        return FVector(Random.FRandRange(Min.X, Max.X), Random.FRandRange(Min.Y, Max.Y),
            Random.FRandRange(Min.Z, Max.Z));
    };
    float Duration = .3f;
    int32 SpriteCount = 0;
    UNavalEffectSprites* Cards = UNavalEffectSprites::AttachTo(*this);
    TArray<FName, TInlineAllocator<8>> Atlases;
    for (const FSourceLayer& Layer : GetLayers(EffectKind))
    {
        const int32 Section = Atlases.AddUnique(FName(Layer.Material));
        if (!Cards->SetAtlas(Section, Layer.Material)) continue;
        for (int32 Index = 0; Index < Layer.Count; ++Index)
        {
            FNavalEffectSprite Sprite;
            const float Delay = Layer.Delay + Layer.EmissionWindow * Index / FMath::Max(1, Layer.Count);
            Sprite.Age = -Delay;
            Sprite.AgeRate = Random.FRandRange(Layer.AgeRate.X, Layer.AgeRate.Y);
            const bool bMainMuzzleCloud = bMuzzle && Layer.Lifetime > 1.f;
            if (bMainMuzzleCloud) Sprite.AgeRate *= 1.9f;
            Sprite.Lifetime = Layer.Lifetime / Sprite.AgeRate;
            Duration = FMath::Max(Duration, Delay + Sprite.Lifetime);
            const float Size = (bMainMuzzleCloud ? 1.73f : 2.f) * CentimetersPerSourceUnit * EffectStrength
                * Random.FRandRange(Layer.Size.X, Layer.Size.Y);
            Sprite.Size = FVector2D(Size * Layer.WidthRatio, Size);
            Sprite.Origin = GetActorLocation() + ToWorld(Between(Layer.PositionMin, Layer.PositionMax) * EffectStrength);
            Sprite.Velocity = ToWorld(Between(Layer.VelocityMin, Layer.VelocityMax) * EffectStrength)
                + InheritedMotion * Layer.Inherit;
            Sprite.StreamVelocity = ToWorld(Layer.Stream * EffectStrength);
            Sprite.StreamHalfLife = Layer.StreamHalfLife;
            if (bMainMuzzleCloud)
            {
                // Compress the sprite's visual age for this Demo. The initial
                // jet slows into a diffuse cloud that drifts up from the deck.
                Sprite.StreamVelocity = .35f * Sprite.StreamVelocity + .65f * InheritedMotion
                    + FVector(0, 0, 290.);
                Sprite.StreamHalfLife = .28f;
                Sprite.Color.A = .82f;
                Sprite.RollRate = Random.FRandRange(-.22f, .22f);
            }
            Sprite.Acceleration.Z = Layer.Gravity * CentimetersPerSourceUnit;
            Sprite.CenterOffset = Layer.CenterOffset;
            Sprite.Roll = Layer.Rotation + Random.FRandRange(0.f, Layer.RotationRange);
            Sprite.SizeKeys = Layer.SizeKeys;
            Sprite.TintKeys = Layer.TintKeys;
            Sprite.FrameRateKeys = Layer.FrameRateKeys;
            Sprite.Atlas = Layer.Atlas;
            Sprite.FirstFrame = Layer.FirstFrame;
            Sprite.LastFrame = Layer.LastFrame;
            Sprite.MotionWarp = Layer.MotionWarp;
            // Keep hot gas concentrated in the first part of the shot.
            Sprite.GlowFadeStart = bMuzzle ? .065f : .0966f;
            Sprite.GlowFadeEnd = bMuzzle ? .23f : .3961f;
            Sprite.bFlipX = Layer.bFlipX;
            Sprite.bUpright = Layer.bUpright;
            Sprite.FadeOut = bMainMuzzleCloud ? .66f : .13f;
            Sprite.Section = Section;
            Cards->AddSprite(Sprite);
            ++SpriteCount;
        }
    }
    SetLifeSpan(Duration + .1f);
    if (FParse::Param(FCommandLine::Get(), TEXT("NavalVfxTrace")))
        UE_LOG(LogTemp, Display, TEXT("NAVAL_SOURCE_BATTLE_VFX kind=%s sprites=%d duration=%.2f"),
            bSecondaryMuzzle ? TEXT("SecondaryMuzzle") : bMuzzle ? TEXT("Muzzle") : bWater ? TEXT("WaterImpact")
            : EffectKind == ENavalFeedback::ShipHit ? TEXT("ShipHit") : TEXT("GroundHit"), SpriteCount, Duration);
    if (!bWater)
    {
        LightLifetime = bMuzzle ? .095f : .2f;
        Flash = NewObject<UPointLightComponent>(this);
        Flash->SetupAttachment(RootComponent);
        Flash->SetIntensity(FlashIntensity * EffectStrength);
        Flash->SetAttenuationRadius(bSecondaryMuzzle ? 3200.f : bMuzzle ? 7000.f : 11000.f);
        Flash->SetLightColor(FLinearColor(1.f, .48f, .13f));
        Flash->SetCastShadows(false);
        AddInstanceComponent(Flash);
        Flash->RegisterComponent();
    }
    else SetActorTickEnabled(false);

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
        Audio->SetVolumeMultiplier(bSecondaryMuzzle ? .32f : bMuzzle ? .65f : .8f);
        Audio->SetPitchMultiplier(bSecondaryMuzzle ? Random.FRandRange(1.1f, 1.24f) : Random.FRandRange(.94f, 1.06f));
        AddInstanceComponent(Audio);
        Audio->RegisterComponent();
        Audio->Play();
    }
}

void ASeaFeedback::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    Age += DeltaSeconds;
    Flash->SetIntensity(FlashIntensity * EffectStrength * FMath::Max(0.f, 1.f - Age / LightLifetime));
    if (Age >= LightLifetime) SetActorTickEnabled(false);
}
