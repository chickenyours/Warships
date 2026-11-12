#include "NavalEffectSprites.h"

#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInterface.h"

namespace
{
    template <typename Key, typename Value>
    Value SampleKeys(TConstArrayView<Key> Keys, float Time, Value Fallback)
    {
        if (Keys.IsEmpty()) return Fallback;
        if (Time <= Keys[0].Time) return Keys[0].Value;
        for (int32 Index = 1; Index < Keys.Num(); ++Index)
        {
            const Key& A = Keys[Index - 1];
            const Key& B = Keys[Index];
            if (Time <= B.Time)
                return FMath::Lerp(A.Value, B.Value, (Time - A.Time) / FMath::Max(UE_SMALL_NUMBER, B.Time - A.Time));
        }
        return Keys.Last().Value;
    }

    float FrameProgress(const FNavalEffectSprite& Sprite, float Time)
    {
        if (Sprite.FrameRateKeys.IsEmpty()) return Time * Sprite.FrameRate;
        float Frames = 0.f;
        float Start = 0.f;
        float Rate = Sprite.FrameRateKeys[0].Value;
        for (const FNavalEffectValueKey& Key : Sprite.FrameRateKeys)
        {
            const float End = FMath::Min(Key.Time, Time);
            if (End > Start)
            {
                const float EndRate = FMath::Lerp(Rate, Key.Value, (End - Start) / (Key.Time - Start));
                Frames += (End - Start) * (Rate + EndRate) * .5f;
            }
            if (End >= Time) return Frames;
            Start = End;
            Rate = Key.Value;
        }
        return Frames + (Time - Start) * Rate;
    }
}

UNavalEffectSprites::UNavalEffectSprites(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer)
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
    SetCollisionEnabled(ECollisionEnabled::NoCollision);
    SetCastShadow(false);
    SetCanEverAffectNavigation(false);
    bUseAsyncCooking = true;
}

UNavalEffectSprites* UNavalEffectSprites::AttachTo(AActor& Owner)
{
    UNavalEffectSprites* Mesh = NewObject<UNavalEffectSprites>(&Owner);
    Owner.AddInstanceComponent(Mesh);
    Mesh->SetupAttachment(Owner.GetRootComponent());
    Mesh->SetAbsolute(true, true, true);
    Mesh->SetWorldLocation(Owner.GetActorLocation());
    Mesh->RegisterComponent();
    return Mesh;
}

bool UNavalEffectSprites::SetAtlas(int32 Section, const TCHAR* MaterialName)
{
    const FString Path = FString::Printf(TEXT("/Game/Naval/SourceVfx/%s.%s"), MaterialName, MaterialName);
    UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, *Path);
    if (!Material) return false;
    if (Section >= SectionCapacity.Num()) SectionCapacity.SetNumZeroed(Section + 1);
    SetMaterial(Section, Material);
    return true;
}

void UNavalEffectSprites::AddSprite(const FNavalEffectSprite& Sprite)
{
    if (Sprites.Num() >= 192 || !SectionCapacity.IsValidIndex(Sprite.Section) || !GetMaterial(Sprite.Section))
        return;
    Sprites.Add(Sprite);
    SetComponentTickEnabled(true);
}

void UNavalEffectSprites::ResetSprites()
{
    Sprites.Reset();
    for (int32 Section = 0; Section < SectionCapacity.Num(); ++Section)
        if (SectionCapacity[Section]) SetMeshSectionVisible(Section, false);
    SetComponentTickEnabled(false);
}

void UNavalEffectSprites::TickComponent(float DeltaSeconds, ELevelTick TickType,
    FActorComponentTickFunction* TickFunction)
{
    Super::TickComponent(DeltaSeconds, TickType, TickFunction);
    const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
    if (!Controller || !Controller->PlayerCameraManager) return;
    const FQuat Camera = Controller->PlayerCameraManager->GetCameraRotation().Quaternion();

    Sprites.RemoveAll([](const FNavalEffectSprite& Sprite) { return Sprite.Age >= Sprite.Lifetime; });
    if (Sprites.IsEmpty())
    {
        ResetSprites();
        return;
    }
    for (int32 Section = 0; Section < SectionCapacity.Num(); ++Section)
        UpdateCards(Section, Camera.GetRightVector(), Camera.GetUpVector());
    for (FNavalEffectSprite& Sprite : Sprites) Sprite.Age += DeltaSeconds;
}

void UNavalEffectSprites::UpdateCards(int32 Section, const FVector& ViewRight, const FVector& ViewUp)
{
    TArray<FVector> Vertices;
    TArray<FVector2D> UV, NextUV, FrameBlend, Lighting;
    TArray<FLinearColor> Colors;
    for (const FNavalEffectSprite& Sprite : Sprites)
    {
        if (Sprite.Section != Section || Sprite.Age < 0.f) continue;
        const float T = Sprite.Age;
        const float EffectTime = T * Sprite.AgeRate;
        const float Progress = FMath::Clamp(T / Sprite.Lifetime, 0.f, 1.f);
        FVector Offset = Sprite.Velocity * T;
        if (Sprite.StreamHalfLife > 0.f)
        {
            const double Rate = .6931471805599453 / Sprite.StreamHalfLife;
            Offset = Sprite.StreamVelocity * T + (Sprite.Velocity - Sprite.StreamVelocity)
                * ((1. - FMath::Exp(-Rate * T)) / Rate);
            if (Sprite.bHorizontalStream) Offset.Z = Sprite.Velocity.Z * T;
        }
        Offset += Sprite.Acceleration * (.5f * T * T);
        Offset.Z += Sprite.VerticalJerk * (T * T * T / 6.f);
        const float HalfScale = .5f * SampleKeys(Sprite.SizeKeys, EffectTime,
            FMath::Lerp(Sprite.StartScale, Sprite.EndScale, Progress));
        float S, C;
        FMath::SinCos(&S, &C, Sprite.Roll + Sprite.RollRate * T);
        const FVector Vertical = Sprite.bUpright ? FVector::UpVector : ViewUp;
        const FVector Horizontal = Sprite.bUpright ? ViewRight.GetSafeNormal2D() : ViewRight;
        const FVector Right = (Horizontal * C + Vertical * S) * (Sprite.Size.X * HalfScale);
        const FVector Up = (Vertical * C - Horizontal * S) * (Sprite.Size.Y * HalfScale);
        const FVector Center = Sprite.Origin + Offset - GetComponentLocation()
            + Right * Sprite.CenterOffset.X + Up * Sprite.CenterOffset.Y;
        Vertices.Append({Center - Right + Up, Center + Right + Up, Center - Right - Up, Center + Right - Up});

        const int32 LastFrame = FMath::Min(Sprite.LastFrame, Sprite.Atlas.X * Sprite.Atlas.Y - 1);
        const float Frame = FMath::Min(float(LastFrame), Sprite.FirstFrame + FrameProgress(Sprite, EffectTime));
        const int32 Current = FMath::FloorToInt(Frame);
        auto AddFrame = [&Sprite](TArray<FVector2D>& Coordinates, int32 Index)
        {
            constexpr float Inset = .008f;
            const double Left = (Index % Sprite.Atlas.X + (Sprite.bFlipX ? 1.f - Inset : Inset)) / Sprite.Atlas.X;
            const double RightU = (Index % Sprite.Atlas.X + (Sprite.bFlipX ? Inset : 1.f - Inset)) / Sprite.Atlas.X;
            const double Top = (Index / Sprite.Atlas.X + Inset) / Sprite.Atlas.Y;
            const double Bottom = (Index / Sprite.Atlas.X + 1.f - Inset) / Sprite.Atlas.Y;
            Coordinates.Append({FVector2D(Left, Top), FVector2D(RightU, Top), FVector2D(Left, Bottom), FVector2D(RightU, Bottom)});
        };
        AddFrame(UV, Current);
        AddFrame(NextUV, FMath::Min(LastFrame, Current + 1));
        const FVector2D Blend(Frame - Current, Sprite.MotionWarp);
        FrameBlend.Append({Blend, Blend, Blend, Blend});
        const float Glow = Sprite.GlowFadeEnd > Sprite.GlowFadeStart
            ? 1.f - FMath::SmoothStep(Sprite.GlowFadeStart, Sprite.GlowFadeEnd, T) : 1.f;
        const FVector2D Light(Glow, 0.f);
        Lighting.Append({Light, Light, Light, Light});
        FLinearColor Color = Sprite.Color * SampleKeys(Sprite.TintKeys, EffectTime, FLinearColor::White);
        if (Sprite.FadeIn > 0.f) Color.A *= FMath::Clamp(T / Sprite.FadeIn, 0.f, 1.f);
        if (Sprite.FadeOut > 0.f) Color.A *= FMath::Clamp((Sprite.Lifetime - T) / Sprite.FadeOut, 0.f, 1.f);
        // UProceduralMeshComponent stores vertex colours in UNORM8.
        Color.R *= .25f;
        Color.G *= .25f;
        Color.B *= .25f;
        Colors.Append({Color, Color, Color, Color});
    }

    const int32 Count = Vertices.Num() / 4;
    int32& Capacity = SectionCapacity[Section];
    if (Count == 0)
    {
        if (Capacity) SetMeshSectionVisible(Section, false);
        return;
    }

    const bool bGrow = Count > Capacity;
    if (bGrow) Capacity = FMath::RoundUpToPowerOfTwo(Count);
    const FVector Padding = Vertices.Last();
    while (Vertices.Num() < 4 * Capacity)
    {
        Vertices.Add(Padding);
        UV.Add(FVector2D::ZeroVector);
        NextUV.Add(FVector2D::ZeroVector);
        FrameBlend.Add(FVector2D::ZeroVector);
        Lighting.Add(FVector2D::ZeroVector);
        Colors.Add(FLinearColor::Transparent);
    }
    const TArray<FVector> Normals;
    const TArray<FProcMeshTangent> Tangents;
    if (bGrow)
    {
        TArray<int32> Indices;
        Indices.Reserve(6 * Capacity);
        for (int32 Card = 0; Card < Capacity; ++Card)
        {
            const int32 I = 4 * Card;
            Indices.Append({I, I + 2, I + 1, I + 1, I + 2, I + 3});
        }
        CreateMeshSection_LinearColor(Section, Vertices, Indices, Normals, UV, NextUV, FrameBlend,
            Lighting, Colors, Tangents, false, false);
    }
    else
    {
        UpdateMeshSection_LinearColor(Section, Vertices, Normals, UV, NextUV, FrameBlend,
            Lighting, Colors, Tangents, false);
    }
    SetMeshSectionVisible(Section, true);
}
