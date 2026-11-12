#include "NavalWakeComponent.h"

#include "ShipSystems.h"
#include "SeaEnvironment.h"
#include "NavalEffectSprites.h"
#include "Components/SceneComponent.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "ProceduralMeshComponent.h"

namespace
{
    float SprayCurve(TConstArrayView<FVector2f> Keys, float Input)
    {
        for (int32 Index = 1; Index < Keys.Num(); ++Index)
        {
            const FVector2f& A = Keys[Index - 1];
            const FVector2f& B = Keys[Index];
            if (Input <= B.X)
                return FMath::Lerp(A.Y, B.Y, FMath::Clamp((Input - A.X) / (B.X - A.X), 0.f, 1.f));
        }
        return Keys.Last().Y;
    }

    void ReserveWaterDisplacementBounds(TArray<FVector>& Vertices, TArray<FVector>& Normals,
        TArray<FVector2D>& UV, TArray<FLinearColor>& Colors, TArray<FProcMeshTangent>& Tangents,
        float WaterPlaneOffset)
    {
        if (Vertices.IsEmpty()) return;
        // ProceduralMesh's scene proxy does not populate MaxWPOExtent from its
        // materials. Unindexed vertices extend the bounds without drawing or
        // altering the existing triangle topology, UVs, or horizontal bounds.
        // Keep this limit synchronized with both water materials' WPO limit.
        const FVector Reference = Vertices[0];
        for (float Height : {-2500.f, 2500.f})
        {
            Vertices.Emplace(Reference.X, Reference.Y, WaterPlaneOffset + Height);
            Normals.Add(FVector::UpVector);
            UV.Add(FVector2D::ZeroVector);
            Colors.Add(FLinearColor::Transparent);
            Tangents.Emplace(FVector::ForwardVector, false);
        }
    }
}

UNavalWakeComponent::UNavalWakeComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostPhysics;
    RibbonMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(TEXT("/Game/Naval/M_WakeRibbon.M_WakeRibbon")));
    BowMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(TEXT("/Game/Naval/M_BowFoam.M_BowFoam")));
}

UProceduralMeshComponent* UNavalWakeComponent::CreateWakeMesh(FName Name)
{
    UProceduralMeshComponent* Mesh = NewObject<UProceduralMeshComponent>(GetOwner(), Name);
    GetOwner()->AddInstanceComponent(Mesh);
    Mesh->SetupAttachment(GetOwner()->GetRootComponent());
    Mesh->SetAbsolute(true, true, true);
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Mesh->SetCastShadow(false);
    Mesh->SetCanEverAffectNavigation(false);
    Mesh->bUseAsyncCooking = true;
    Mesh->RegisterComponent();
    Mesh->SetWorldTransform(FTransform::Identity);
    return Mesh;
}

void UNavalWakeComponent::BeginPlay()
{
    Super::BeginPlay();
    Ship = Cast<ANavalShip>(GetOwner());
    if (!Ship)
    {
        SetComponentTickEnabled(false);
        return;
    }
    AddTickPrerequisiteComponent(Ship->Motion);
    PreviousShipPosition = Ship->GetActorLocation();
    if (GetWorld()->GetNetMode() != NM_DedicatedServer && !FParse::Param(FCommandLine::Get(), TEXT("NoSourceBowSpray")))
    {
        BowSpray = UNavalEffectSprites::AttachTo(*Ship);
        if (!BowSpray->SetAtlas(0, TEXT("M_BowSpray")))
        {
            BowSpray->DestroyComponent();
            BowSpray = nullptr;
        }
        SprayRandom.Initialize(Ship->GetUniqueID());
    }
    if (!bCompositeOnOcean) EnsureFallbackMeshes();
}

void UNavalWakeComponent::EnsureFallbackMeshes()
{
    if (TrailMesh && BowMesh) return;
    TrailMesh = CreateWakeMesh(TEXT("ContinuousWake"));
    BowMesh = CreateWakeMesh(TEXT("BowFoam"));
    if (UMaterialInterface* Material = RibbonMaterial.LoadSynchronous())
    {
        RibbonMID = UMaterialInstanceDynamic::Create(Material, this);
        for (int32 Section = 0; Section < 3; ++Section)
        {
            TrailMesh->SetMaterial(Section, RibbonMID);
        }
    }
    if (UMaterialInterface* Material = BowMaterial.LoadSynchronous())
    {
        BowMID = UMaterialInstanceDynamic::Create(Material, this);
        BowMesh->SetMaterial(0, BowMID);
    }
    // A missing material produces no opaque fallback plane in the scene.
    TrailMesh->SetVisibility(!bCompositeOnOcean && RibbonMID != nullptr);
    BowMesh->SetVisibility(!bCompositeOnOcean && BowMID != nullptr);
}

void UNavalWakeComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    if (IsValid(TrailMesh)) TrailMesh->DestroyComponent();
    if (IsValid(BowMesh)) BowMesh->DestroyComponent();
    if (IsValid(BowSpray)) BowSpray->DestroyComponent();
    Super::EndPlay(Reason);
}

void UNavalWakeComponent::ResetWake()
{
    Samples.Reset();
    TrailDistance = 0.0;
    ++CurrentStrip;
    bWasEmitting = false;
    bHasCurrentHead = false;
    BowStrength = 0.f;
    SprayRemainder = 0.f;
    if (BowSpray) BowSpray->ResetSprites();
    if (TrailMesh) TrailMesh->ClearAllMeshSections();
    if (BowMesh) BowMesh->ClearAllMeshSections();
    if (Ship) PreviousShipPosition = Ship->GetActorLocation();
}

void UNavalWakeComponent::RecordSample(double Time, const FVector& Position,
    const FVector& Forward, float WorldSpeed, float Strength)
{
    if (!Samples.IsEmpty() && Samples.Last().Strip == CurrentStrip)
    {
        TrailDistance += FVector::Dist2D(Samples.Last().Position, Position);
    }
    FNavalWakeSample Sample;
    Sample.Position = Position;
    Sample.Position.Z = WaterPlaneOffset;
    Sample.Forward = Forward;
    Sample.Right = FVector::CrossProduct(FVector::UpVector, Forward).GetSafeNormal();
    Sample.CreatedAt = Time;
    Sample.DistanceAlongTrail = TrailDistance;
    Sample.WorldSpeed = WorldSpeed;
    Sample.Strength = Strength;
    Sample.Strip = CurrentStrip;
    Samples.Add(Sample);
    constexpr int32 MaximumSamples = 768;
    if (Samples.Num() > MaximumSamples)
    {
        Samples.RemoveAt(0, Samples.Num() - MaximumSamples, EAllowShrinking::No);
    }
}

void UNavalWakeComponent::TickComponent(float DeltaTime, ELevelTick TickType,
    FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    if (!Ship || !Ship->Motion || !Ship->Damage) return;

    const double Time = GetWorld()->GetTimeSeconds();
    const FVector ShipPosition = Ship->GetActorLocation();
    if (FVector::Dist2D(ShipPosition, PreviousShipPosition) > HullLength)
    {
        ResetWake();
    }
    PreviousShipPosition = ShipPosition;

    const float SignedKnots = Ship->Motion->GetSpeedKnots();
    const float SpeedKnots = FMath::Abs(SignedKnots);
    const bool bReverse = SignedKnots < -.3f;
    FVector Forward = Ship->GetActorForwardVector();
    Forward.Z = 0;
    Forward = Forward.GetSafeNormal() * (bReverse ? -1.f : 1.f);
    const float WorldSpeed = Ship->GetVelocity().Size2D();
    const float Strength = FMath::SmoothStep(.4f, 26.f, SpeedKnots);
    const bool bEmitting = SpeedKnots > .4f && WorldSpeed > 20.f && !Ship->Damage->bSinking;
    if (bEmitting != bWasEmitting || (bEmitting && bReverse != bWasReverse))
    {
        ++CurrentStrip;
    }
    bWasEmitting = bEmitting;
    bWasReverse = bReverse;

    int32 Expired = 0;
    while (Expired < Samples.Num() && Time - Samples[Expired].CreatedAt > FoamLifetime)
    {
        ++Expired;
    }
    if (Expired > 0) Samples.RemoveAt(0, Expired, EAllowShrinking::No);

    // The transom is behind the direction of travel, including when backing.
    FVector Emitter = ShipPosition - Forward * (HullLength * .47f);
    Emitter.Z = WaterPlaneOffset;
    FNavalWakeSample LiveHead;
    bool bHasLiveHead = false;
    if (bEmitting)
    {
        const bool bNewStrip = Samples.IsEmpty() || Samples.Last().Strip != CurrentStrip;
        const double Distance = bNewStrip ? 0.0 : FVector::Dist2D(Samples.Last().Position, Emitter);
        if (bNewStrip || Distance >= FMath::Max(100.f, SampleSpacing))
        {
            RecordSample(Time, Emitter, Forward, WorldSpeed, Strength);
        }
        LiveHead = Samples.Last();
        LiveHead.DistanceAlongTrail += FVector::Dist2D(LiveHead.Position, Emitter);
        LiveHead.Position = Emitter;
        LiveHead.Forward = Forward;
        LiveHead.Right = FVector::CrossProduct(FVector::UpVector, Forward).GetSafeNormal();
        LiveHead.CreatedAt = Time;
        LiveHead.Strength = Strength;
        bHasLiveHead = FVector::DistSquared2D(Samples.Last().Position, Emitter) > 1.0;
    }

    const float Response = 1.f - FMath::Exp(-DeltaTime / .8f);
    BowStrength = FMath::Lerp(BowStrength, bEmitting ? Strength : 0.f, Response);
    UpdateBowSpray(DeltaTime, Time, Forward, SpeedKnots, bEmitting && !bReverse);
    bHasCurrentHead = bHasLiveHead;
    if (bHasCurrentHead) CurrentHead = LiveHead;
    if (bCompositeOnOcean)
    {
        if (TrailMesh) TrailMesh->SetVisibility(false);
        if (BowMesh) BowMesh->SetVisibility(false);
        MeshUpdateTime = 0.f;
        return;
    }

    EnsureFallbackMeshes();
    TrailMesh->SetVisibility(RibbonMID != nullptr);
    BowMesh->SetVisibility(BowMID != nullptr);
    if (RibbonMID) ASeaEnvironment::ApplyWaterMaterial(RibbonMID);
    if (BowMID) ASeaEnvironment::ApplyWaterMaterial(BowMID);
    MeshUpdateTime += DeltaTime;
    if (MeshUpdateTime < 1.f / 30.f) return;
    MeshUpdateTime = 0.f;
    BuildRibbons(Time, bHasLiveHead ? &LiveHead : nullptr);
    BuildBow(Forward, BowStrength, bReverse);
}

void UNavalWakeComponent::UpdateBowSpray(float DeltaTime, double Time, const FVector& Forward, float Knots, bool bEmit)
{
    if (!BowSpray || !bEmit)
    {
        SprayRemainder = 0.f;
        return;
    }

    // WakeTraceForward_front/high, Sprey_L and Sprey_R. Map ship speed to
    // Intensity 0 like the existing source wake. Channel 2 selects the enabled branch.
    static const FVector2f RateKeys[] = {{0,0},{.7222f,0},{.8333f,.2267f},{1.0278f,.593f},
        {1.417f,.8f},{1.8333f,.8721f},{10,1.5f}};
    static const FVector2f SizeKeys[] = {{0,0},{.4444f,.186f},{.6944f,.3953f},{1,.884f},{5,1},{10,1}};
    static const FVector2f IndexKeys[] = {{0,.7f},{3.2906f,1.2f},{7,.7f}};
    static const FNavalEffectColorKey PortTint[] = {
        {0,FLinearColor(1.25f,1.25f,1.25f,0)}, {.0464f,FLinearColor::White},
        {.4986f,FLinearColor::White}, {.8f,FLinearColor(1,1,1,0)}};
    static const FNavalEffectColorKey StarboardTint[] = {
        {0,FLinearColor(1.25f,1.25f,1.25f,0)}, {.0464f,FLinearColor::White},
        {.5043f,FLinearColor::White}, {.8f,FLinearColor(1,1,1,0)}};
    constexpr float Units = 1500.f;
    const float Intensity = 10.f * FMath::Clamp(Knots / 32.f, 0.f, 1.f);
    const float Rate = 25.f * SprayCurve(RateKeys, Intensity);
    if (Rate <= 0.f) return;

    SprayRemainder += Rate * FMath::Min(DeltaTime, .15f);
    if (SprayRemainder < 1.f) return;
    const FVector Right = FVector::CrossProduct(FVector::UpVector, Forward);
    const FVector Anchor = Ship->GetActorLocation() + Forward * (HullLength * (12163.65f / 24783.f));
    const float Drift = FMath::Min(Intensity / 5.f, 1.f);
    const float AgeRate = 1.5f - .5f * Drift;
    while (SprayRemainder >= 1.f)
    {
        SprayRemainder -= 1.f;
        const float Age = SprayRemainder / Rate;
        FVector Birth = Anchor - Ship->GetVelocity() * Age;
        Birth.Z = ASeaEnvironment::WaterHeight(Birth, Time - Age) + 12.;
        const float SizeGain = SprayCurve(SizeKeys, Intensity) * SprayCurve(IndexKeys, float(SprayIndex));
        SprayIndex = (SprayIndex + 1) % 7;
        for (int32 Side : {-1, 1})
        {
            FNavalEffectSprite Sprite;
            Sprite.Origin = Birth;
            Sprite.Velocity = Forward * (.623f * Intensity * Units)
                + (Right * (Side * SprayRandom.FRandRange(.3f, .8f)) + FVector::UpVector * .35f) * (Units * Drift);
            Sprite.StreamVelocity = Right * (Side * Units * Drift);
            Sprite.StreamHalfLife = .125f;
            Sprite.bHorizontalStream = true;
            Sprite.VerticalJerk = -12.f * Units / .8f;
            const float Size = 2.f * Units * SprayRandom.FRandRange(.7f, .8f) * SizeGain;
            Sprite.Size = FVector2D(Size, Size);
            Sprite.StartScale = .047f;
            Sprite.AgeRate = AgeRate;
            Sprite.Lifetime = .8f / AgeRate;
            Sprite.Age = Age;
            Sprite.FadeOut = 0.f;
            Sprite.Roll = SprayRandom.FRandRange(0.f, 2.f * PI);
            Sprite.Atlas = FIntPoint(7, 7);
            Sprite.FirstFrame = 6;
            Sprite.LastFrame = 43;
            Sprite.FrameRate = 32.f;
            Sprite.MotionWarp = .017f;
            Sprite.TintKeys = Side < 0 ? MakeArrayView(PortTint) : MakeArrayView(StarboardTint);
            BowSpray->AddSprite(Sprite);
        }
    }
}

void UNavalWakeComponent::ApplySurfaceParameters(UMaterialInstanceDynamic* Material) const
{
    if (!Material) return;
    Material->SetVectorParameterValue(TEXT("HullWakeDimensions"), FLinearColor(HullLength, HullBeam, 0, 0));
    Material->SetScalarParameterValue(TEXT("HullWakeStrength"), bCompositeOnOcean ? BowStrength : 0.f);
    constexpr int32 MaximumPoints = 32;
    FLinearColor Points[MaximumPoints];
    for (FLinearColor& Point : Points) Point = FLinearColor(0.f, 0.f, 0.f, -1.f);
    int32 PointCount = 0;

    if (bCompositeOnOcean && GetWorld())
    {
        const double MinimumTime = GetWorld()->GetTimeSeconds() - FMath::Min(45.f, FoamLifetime);
        int32 FirstSample = 0;
        while (FirstSample < Samples.Num() && Samples[FirstSample].CreatedAt < MinimumTime) ++FirstSample;
        const int32 StoredCount = Samples.Num() - FirstSample;
        const bool bIncludeHead = bHasCurrentHead && CurrentHead.CreatedAt >= MinimumTime
            && (StoredCount == 0 || CurrentHead.CreatedAt > Samples.Last().CreatedAt);
        const int32 SourceCount = StoredCount + (bIncludeHead ? 1 : 0);
        auto Source = [&](int32 Index) -> const FNavalWakeSample&
        {
            return Index < StoredCount ? Samples[FirstSample + Index] : CurrentHead;
        };

        PointCount = FMath::Min(MaximumPoints, SourceCount);
        if (PointCount > 0)
        {
            const double StartTime = Source(0).CreatedAt;
            const double EndTime = Source(SourceCount - 1).CreatedAt;
            int32 Lower = 0;
            int32 PreviousStrip = INDEX_NONE;
            for (int32 Index = 0; Index < PointCount; ++Index)
            {
                const double Time = PointCount == 1 ? EndTime
                    : FMath::Lerp(StartTime, EndTime, double(Index) / (PointCount - 1));
                while (Lower + 1 < SourceCount && Source(Lower + 1).CreatedAt <= Time) ++Lower;
                const FNavalWakeSample& A = Source(Lower);
                const FNavalWakeSample& B = Source(FMath::Min(Lower + 1, SourceCount - 1));
                FVector Position = A.Position;
                float Strength = A.Strength;
                int32 Strip = A.Strip;
                const double Span = B.CreatedAt - A.CreatedAt;
                if (Span > UE_SMALL_NUMBER && Time > A.CreatedAt)
                {
                    const double Alpha = FMath::Clamp((Time - A.CreatedAt) / Span, 0.0, 1.0);
                    if (A.Strip == B.Strip)
                    {
                        Position = FMath::Lerp(A.Position, B.Position, Alpha);
                        Strength = FMath::Lerp(A.Strength, B.Strength, static_cast<float>(Alpha));
                    }
                    else
                    {
                        // Never interpolate a path across a pause or reversal.
                        // A sentinel also suppresses both adjacent shader edges.
                        Strength = -1.f;
                        Strip = B.Strip;
                    }
                }
                if (Index > 0 && PreviousStrip != Strip) Strength = -1.f;
                Points[Index] = FLinearColor(Position.X, Position.Y, Time, Strength);
                PreviousStrip = Strip;
            }
        }
    }

    Material->SetScalarParameterValue(TEXT("WakePointCount"), PointCount);
    for (int32 Index = 0; Index < MaximumPoints; ++Index)
    {
        const FName Name(*FString::Printf(TEXT("WakePoint%d"), Index));
        Material->SetVectorParameterValue(Name, Points[Index]);
    }
}

void UNavalWakeComponent::BuildRibbons(double Time, const FNavalWakeSample* LiveHead)
{
    if (!TrailMesh) return;
    // Across a 45-second wake the widest band is about 54m. Twenty-four
    // intervals keep WPO sampling below 3m instead of bridging a whole wave.
    constexpr int32 CrossSegments = 24;
    constexpr int32 Columns = CrossSegments + 1;
    const int32 Count = Samples.Num() + (LiveHead ? 1 : 0);
    if (Count < 2)
    {
        TrailMesh->ClearAllMeshSections();
        return;
    }
    for (int32 Section = 0; Section < 3; ++Section)
    {
        const int32 Side = Section == 0 ? 0 : (Section == 1 ? -1 : 1);
        TArray<FVector> Vertices, Normals;
        TArray<FVector2D> UV;
        TArray<FLinearColor> Colors;
        TArray<FProcMeshTangent> Tangents;
        TArray<int32> Indices;
        Vertices.Reserve(Count * Columns + 2);
        Normals.Reserve(Count * Columns + 2);
        UV.Reserve(Count * Columns + 2);
        Colors.Reserve(Count * Columns + 2);
        Tangents.Reserve(Count * Columns + 2);
        Indices.Reserve((Count - 1) * CrossSegments * 6);
        int32 PreviousStrip = INDEX_NONE;
        for (int32 Index = 0; Index < Count; ++Index)
        {
            const FNavalWakeSample& Sample = Index < Samples.Num() ? Samples[Index] : *LiveHead;
            const float Age = static_cast<float>(FMath::Max(0.0, Time - Sample.CreatedAt));
            const float Life = Side == 0 ? FoamLifetime : FMath::Min(FoamLifetime, 18.f);
            const float Fade = FMath::Exp(-Age / (Side == 0 ? 26.f : 12.f))
                * FMath::Clamp((Life - Age) / 4.f, 0.f, 1.f);
            FVector Centre = Sample.Position;
            float HalfWidth = HullBeam * .25f + Age * 35.f;
            float Intensity = Sample.Strength;
            if (Side != 0)
            {
                // Kelvin half-angle tan(19.47 degrees) = 1/sqrt(8). The wave
                // bands spread along the right vector recorded at emission.
                Centre += Sample.Right * Side * (HullBeam * .42f + Age * Sample.WorldSpeed * .35355339f);
                HalfWidth = HullBeam * .065f + Age * 55.f;
                Intensity *= .55f;
            }
            const FLinearColor Color(Intensity, Sample.Strength, (Side + 1.f) * .5f, Fade);
            for (int32 Edge = 0; Edge < Columns; ++Edge)
            {
                const float Across = static_cast<float>(Edge) / CrossSegments;
                FVector Position = Centre + Sample.Right * FMath::Lerp(-HalfWidth, HalfWidth, Across);
                Position.Z = WaterPlaneOffset;
                Vertices.Add(Position);
                Normals.Add(FVector::UpVector);
                UV.Emplace(Across, Sample.DistanceAlongTrail / FMath::Max(100.f, TextureLength));
                Colors.Add(Color);
                // U points right and V follows the travelled path, so the
                // UV basis is left handed with respect to the upward normal.
                Tangents.Emplace(Sample.Right, true);
            }
            if (Index > 0 && PreviousStrip == Sample.Strip)
            {
                const int32 PreviousRow = (Index - 1) * Columns;
                const int32 Row = Index * Columns;
                for (int32 Edge = 0; Edge < CrossSegments; ++Edge)
                {
                    const int32 A = PreviousRow + Edge;
                    const int32 B = Row + Edge;
                    Indices.Append({A, B, A + 1, A + 1, B, B + 1});
                }
            }
            PreviousStrip = Sample.Strip;
        }
        ReserveWaterDisplacementBounds(Vertices, Normals, UV, Colors, Tangents, WaterPlaneOffset);
        TrailMesh->CreateMeshSection_LinearColor(Section, Vertices, Indices, Normals, UV, Colors, Tangents, false);
    }
}

void UNavalWakeComponent::BuildBow(const FVector& Forward, float Strength, bool bReverse)
{
    if (!BowMesh || Strength < .001f)
    {
        if (BowMesh) BowMesh->ClearAllMeshSections();
        return;
    }
    const FVector Right = FVector::CrossProduct(FVector::UpVector, Forward).GetSafeNormal();
    const FVector Origin = Ship->GetActorLocation();
    TArray<FVector> Vertices, Normals;
    TArray<FVector2D> UV;
    TArray<FLinearColor> Colors;
    TArray<FProcMeshTangent> Tangents;
    TArray<int32> Indices;
    constexpr int32 Segments = 24;
    constexpr int32 CrossSegments = 4;
    constexpr int32 Columns = CrossSegments + 1;
    Vertices.Reserve(2 * (Segments + 1) * Columns + 2);
    Normals.Reserve(2 * (Segments + 1) * Columns + 2);
    UV.Reserve(2 * (Segments + 1) * Columns + 2);
    Colors.Reserve(2 * (Segments + 1) * Columns + 2);
    Tangents.Reserve(2 * (Segments + 1) * Columns + 2);
    Indices.Reserve(2 * Segments * CrossSegments * 6);
    for (int32 Side : {-1, 1})
    {
        const int32 Start = Vertices.Num();
        for (int32 Segment = 0; Segment <= Segments; ++Segment)
        {
            const float T = static_cast<float>(Segment) / Segments;
            const float X = HullLength * (.505f - .245f * T);
            const float Profile = FMath::Sin(T * PI * .5f);
            const float HullRadius = HullBeam * .49f * (bReverse ? .5f + .5f * Profile : Profile);
            const float FoamWidth = (80.f + 650.f * FMath::Sqrt(T)) * FMath::Sqrt(Strength);
            const float Fade = FMath::SmoothStep(0.f, .12f, T) * (1.f - FMath::SmoothStep(.65f, 1.f, T));
            for (int32 Edge = 0; Edge < Columns; ++Edge)
            {
                const float Across = static_cast<float>(Edge) / CrossSegments;
                FVector Position = Origin + Forward * X + Right * Side * (HullRadius + FMath::Lerp(-40.f, FoamWidth, Across));
                Position.Z = WaterPlaneOffset;
                Vertices.Add(Position);
                Normals.Add(FVector::UpVector);
                UV.Emplace(Across, T * HullLength * .245f / FMath::Max(100.f, TextureLength));
                Colors.Emplace(Strength, Strength, (Side + 1.f) * .5f, Fade);
                Tangents.Emplace(Right * Side, Side < 0);
            }
            if (Segment > 0)
            {
                const int32 PreviousRow = Start + (Segment - 1) * Columns;
                const int32 Row = Start + Segment * Columns;
                for (int32 Edge = 0; Edge < CrossSegments; ++Edge)
                {
                    const int32 A = PreviousRow + Edge;
                    const int32 B = Row + Edge;
                    if (Side > 0) Indices.Append({A, A + 1, B, A + 1, B + 1, B});
                    else Indices.Append({A, B, A + 1, A + 1, B, B + 1});
                }
            }
        }
    }
    ReserveWaterDisplacementBounds(Vertices, Normals, UV, Colors, Tangents, WaterPlaneOffset);
    BowMesh->CreateMeshSection_LinearColor(0, Vertices, Indices, Normals, UV, Colors, Tangents, false);
}
