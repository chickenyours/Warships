#pragma once

#include "CoreMinimal.h"
#include "ProceduralMeshComponent.h"
#include "NavalEffectSprites.generated.h"

struct FNavalEffectValueKey { float Time, Value; };
struct FNavalEffectColorKey { float Time; FLinearColor Value; };

struct FNavalEffectSprite
{
    FVector Origin = FVector::ZeroVector;
    FVector Velocity = FVector::ZeroVector;
    FVector Acceleration = FVector::ZeroVector;
    FVector StreamVelocity = FVector::ZeroVector;
    float StreamHalfLife = 0.f;
    bool bHorizontalStream = false;
    float VerticalJerk = 0.f;
    FVector2D Size = FVector2D(100, 100);
    float StartScale = 1.f;
    float EndScale = 1.f;
    FLinearColor Color = FLinearColor::White;
    float Age = 0.f;
    float AgeRate = 1.f;
    float Lifetime = 1.f;
    float FadeIn = 0.f;
    float FadeOut = .3f;
    float Roll = 0.f;
    float RollRate = 0.f;
    FIntPoint Atlas = FIntPoint(1, 1);
    float FrameRate = 0.f;
    float MotionWarp = 0.f;
    float GlowFadeStart = 0.f;
    float GlowFadeEnd = 0.f;
    int32 FirstFrame = 0;
    int32 LastFrame = MAX_int32;
    int32 Section = 0;
    bool bFlipX = false;
    bool bUpright = false;
    FVector2D CenterOffset = FVector2D::ZeroVector;
    TConstArrayView<FNavalEffectValueKey> SizeKeys;
    TConstArrayView<FNavalEffectValueKey> FrameRateKeys;
    TConstArrayView<FNavalEffectColorKey> TintKeys;
};

/** World-space particles rendered as textured cards, one mesh section per atlas. */
UCLASS()
class UNavalEffectSprites : public UProceduralMeshComponent
{
    GENERATED_BODY()

public:
    explicit UNavalEffectSprites(const FObjectInitializer& ObjectInitializer);
    static UNavalEffectSprites* AttachTo(AActor& Owner);
    bool SetAtlas(int32 Section, const TCHAR* MaterialName);
    void AddSprite(const FNavalEffectSprite& Sprite);
    void ResetSprites();

    virtual void TickComponent(float DeltaSeconds, ELevelTick TickType,
        FActorComponentTickFunction* TickFunction) override;

private:
    void UpdateCards(int32 Section, const FVector& ViewRight, const FVector& ViewUp);

    TArray<FNavalEffectSprite> Sprites;
    TArray<int32> SectionCapacity;
};
