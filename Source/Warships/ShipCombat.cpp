#include "ShipSystems.h"
#include "SeaEnvironment.h"
#include "SeaFeedback.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "Kismet/GameplayStatics.h"
#include "ProceduralMeshComponent.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Sound/SoundBase.h"

namespace
{
    struct FSourceSecondaryArc
    {
        double Min, Max, DeadMin, DeadMax;

        bool CanFire(double Yaw) const
        {
            return Yaw >= Min && Yaw <= Max && (Yaw < DeadMin || Yaw > DeadMax);
        }
    };

    // A_ATBA/HP_GGS_1..15 in original order. The model import maps source
    // (X,Y,Z) to UE (Z,-X,Y), so the source yaw intervals reverse.
    constexpr FSourceSecondaryArc SecondaryArcs[] = {
        {0,151,0,5}, {-151,0,-5,0}, {0,150,0,14}, {-150,0,-14,0},
        {0,147,0,3}, {-147,0,-3,0}, {0,178,0,2}, {-178,0,-2,0},
        {-146,0,-13,0}, {0,146,0,13}, {-150,0,-11,0}, {0,150,0,11},
        {-144,0,-5,0}, {0,144,0,5}, {-145,145,-49,49},
    };
}

UShipFireControlComponent::UShipFireControlComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostPhysics;
}

void UShipFireControlComponent::Integrate(FVector& Position, FVector& Velocity, float Dt, float Drag,
    float WorldUnitsPerMeter, float GravityScale)
{
    // Integrate in world units while retaining SI shell parameters. The map and
    // ship-model scales differ; gravity, speed and drag must use the same mapping.
    const float Units = FMath::Max(1.f, WorldUnitsPerMeter);
    const FVector Gravity(0, 0, -9.81 * Units * GravityScale);
    const FVector Acceleration = Gravity - Velocity * Velocity.Size() * (Drag / Units);
    const FVector MidVelocity = Velocity + Acceleration * (Dt * .5);
    Position += MidVelocity * Dt;
    Velocity += (Gravity - MidVelocity * MidVelocity.Size() * (Drag / Units)) * Dt;
}

bool UShipFireControlComponent::SolveTrajectory(const FVector& DeltaCm, const UShipDefinition& Definition,
    FVector& Velocity, float& FlightSeconds)
{
    const double Distance = FVector2D(DeltaCm.X, DeltaCm.Y).Size();
    Velocity = FVector::ZeroVector;
    FlightSeconds = 0.f;
    const double Units = FMath::Max(1.f, Definition.WorldCentimetersPerMeter);
    if (Distance < 100. || Distance > Definition.MaxRangeMeters * Units
        || Definition.MuzzleSpeedMeters <= 0.f || Definition.ShellTimeScale <= 0.f) return false;
    const double Speed = Definition.MuzzleSpeedMeters * Units;
    auto HeightAtRange = [&](double Angle, double& Time)
    {
        FVector Position = FVector::ZeroVector;
        FVector SpeedVector(Speed * FMath::Cos(Angle), 0, Speed * FMath::Sin(Angle));
        Time = 0.;
        constexpr float Step = 1.f / 60.f;
        for (int Index = 0; Index < 6000; ++Index)
        {
            const FVector Previous = Position;
            Integrate(Position, SpeedVector, Step, Definition.ShellDrag, Units, Definition.ShellGravityScale);
            if (Position.X >= Distance)
            {
                const double Alpha = (Distance - Previous.X) / (Position.X - Previous.X);
                Time += Alpha * Step;
                return FMath::Lerp(Previous.Z, Position.Z, Alpha);
            }
            Time += Step;
            if (SpeedVector.X < 100.) break;
        }
        return -1.e12;
    };
    double Low = FMath::DegreesToRadians(-1.);
    double High = FMath::DegreesToRadians(double(Definition.MaxElevationDegrees));
    double Time = 0.;
    if (HeightAtRange(High, Time) < DeltaCm.Z || HeightAtRange(Low, Time) > DeltaCm.Z) return false;
    // The solver runs at 20 Hz. Fourteen bisections suffice for the mount tolerances.
    for (int Index = 0; Index < 14; ++Index)
    {
        const double Middle = (Low + High) * .5;
        if (HeightAtRange(Middle, Time) < DeltaCm.Z) Low = Middle;
        else High = Middle;
    }
    const double Angle = (Low + High) * .5;
    HeightAtRange(Angle, Time);
    Velocity = FVector(DeltaCm.X / Distance * Speed * FMath::Cos(Angle),
        DeltaCm.Y / Distance * Speed * FMath::Cos(Angle), Speed * FMath::Sin(Angle));
    FlightSeconds = Time / Definition.ShellTimeScale;
    return true;
}

FVector2D UShipFireControlComponent::DispersionRadiiCm(const UShipDefinition& Definition, double RangeCm)
{
    const double MaxRangeCm = FMath::Max(1., double(Definition.MaxRangeMeters) * Definition.WorldCentimetersPerMeter);
    const double Fraction = FMath::Clamp(RangeCm / MaxRangeCm, 0., 1.);
    const double Units = FMath::Max(1.f, Definition.WorldCentimetersPerMeter);
    const double Minimum = FMath::Max(0.f, Definition.MinimumDispersionMeters);
    if (Definition.DispersionAngleDegrees >= 0.f)
    {
        const double Width = FMath::Max(Minimum * Units, RangeCm *
            FMath::Tan(FMath::DegreesToRadians(Definition.DispersionAngleDegrees)));
        const double Shape = Definition.LongitudinalDispersionAtMaxRangeMeters /
            FMath::Max(1.f, Definition.LateralDispersionAtMaxRangeMeters);
        return FVector2D(Width, FMath::Max(Minimum * Units, Width * Shape));
    }
    return FVector2D(
        FMath::Lerp(Minimum, FMath::Max(Minimum, double(Definition.LateralDispersionAtMaxRangeMeters)), Fraction) * Units,
        FMath::Lerp(Minimum, FMath::Max(Minimum, double(Definition.LongitudinalDispersionAtMaxRangeMeters)), Fraction) * Units);
}

const UShipDefinition& UShipFireControlComponent::GetBattery() const
{
    const ANavalShip* Ship = CastChecked<ANavalShip>(GetOwner());
    return *(bSecondary && Ship->SecondaryDefinition ? Ship->SecondaryDefinition.Get() : Ship->Definition.Get());
}

void UShipFireControlComponent::BuildMounts()
{
    ANavalShip* Ship = CastChecked<ANavalShip>(GetOwner());
    const TArray<FNavalMount>& Mounts = GetBattery().Mounts;
    UStaticMesh* Cylinder = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
    UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
    UMaterialInterface* Steel = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Naval/M_Steel.M_Steel"));
    for (int Index = 0; Index < Mounts.Num(); ++Index)
    {
        const FNavalMount& Mount = Mounts[Index];
        FNavalGunState State;
        // Spread expensive ballistic and collision queries across frames.
        State.SolveCountdown = Index * (.05f / FMath::Max(1, Mounts.Num()));
        State.ImpactCountdown = Index * (.125f / FMath::Max(1, Mounts.Num()));
        State.YawPivot = NewObject<USceneComponent>(Ship);
        State.YawPivot->SetupAttachment(Ship->GetRootComponent());
        State.YawPivot->RegisterComponent();
        State.YawPivot->SetRelativeLocation(Mount.Position);
        State.YawPivot->SetRelativeRotation(FRotator(0, Mount.RestYaw, 0));
        auto AddMesh = [&](USceneComponent* Parent, UStaticMesh* Mesh)
        {
            UStaticMeshComponent* Component = NewObject<UStaticMeshComponent>(Ship);
            Component->SetupAttachment(Parent);
            Component->SetStaticMesh(Mesh);
            Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Component->RegisterComponent();
            Ship->DetailMeshes.Add(Component);
            return Component;
        };
        UStaticMeshComponent* Turret = AddMesh(State.YawPivot, Mount.TurretMesh ? Mount.TurretMesh.Get() : Cube);
        if (!Mount.TurretMesh)
        {
            Turret->SetRelativeScale3D(FVector(12, 10, 4));
            Turret->SetMaterial(0, Steel);
        }
        State.PitchPivot = NewObject<USceneComponent>(Ship);
        State.PitchPivot->SetupAttachment(State.YawPivot);
        State.PitchPivot->RegisterComponent();
        State.PitchPivot->SetRelativeLocation(Mount.BarrelPivot);
        if (Mount.BarrelMesh) AddMesh(State.PitchPivot, Mount.BarrelMesh);
        else
        {
            for (int Barrel = 0; Barrel < Mount.BarrelCount; ++Barrel)
            {
                UStaticMeshComponent* Gun = AddMesh(State.PitchPivot, Cylinder);
                Gun->SetRelativeLocation(FVector(Mount.BarrelLength * .5,
                    (Barrel - (Mount.BarrelCount - 1) * .5) * Mount.BarrelSpacing, 0));
                Gun->SetRelativeRotation(FRotator(90, 0, 0));
                Gun->SetRelativeScale3D(FVector(.55, .55, Mount.BarrelLength / 100.));
                Gun->SetMaterial(0, Steel);
            }
        }
        Guns.Add(State);
    }
}

FVector UShipFireControlComponent::Muzzle(int Mount, int Barrel) const
{
    const FNavalMount& Definition = GetBattery().Mounts[Mount];
    const FVector Offset = Definition.MuzzleOffsets.IsValidIndex(Barrel) ? Definition.MuzzleOffsets[Barrel]
        : FVector(Definition.BarrelLength, (Barrel - (Definition.BarrelCount - 1) * .5) * Definition.BarrelSpacing, 0.);
    return Guns[Mount].PitchPivot->GetComponentTransform().TransformPosition(Offset);
}

bool UShipFireControlComponent::PredictImpact(const FVector& Start, const FVector& InitialVelocity,
    FVector& Impact, float& Seconds, bool& bTerrain) const
{
    const ANavalShip* Ship = CastChecked<ANavalShip>(GetOwner());
    const UShipDefinition& Battery = GetBattery();
    FVector Position = Start;
    FVector Velocity = InitialVelocity;
    float PhysicalTime = 0.f;
    bTerrain = false;
    Seconds = 0.f;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(NavalImpactPrediction), true, Ship);
    constexpr float Step = 1.f / 30.f;
    const double MaximumSeaHeight = ASeaEnvironment::MaximumWaveHeight();
    // Short integration substeps keep the collision chords close to the arc.
    // Rebuilt at 8 Hz, independent of the rendered frame rate.
    for (int Segment = 0; Segment < 675; ++Segment)
    {
        const FVector SegmentStart = Position;
        for (int Substep = 0; Substep < 4; ++Substep)
            Integrate(Position, Velocity, Step, Battery.ShellDrag,
                Battery.WorldCentimetersPerMeter, Battery.ShellGravityScale);
        bool bWaterContact = false;
        double WaterAlpha = 1.;
        // The spectrum's absolute-amplitude sum bounds every possible crest.
        // Above it, both endpoints and the whole collision chord clear the sea.
        if (FMath::Min(SegmentStart.Z, Position.Z) <= MaximumSeaHeight)
        {
            const double Now = GetWorld()->GetTimeSeconds();
            const double StartHeight = SegmentStart.Z - ASeaEnvironment::WaterHeight(SegmentStart, Now);
            const double EndHeight = Position.Z - ASeaEnvironment::WaterHeight(Position, Now);
            bWaterContact = StartHeight <= 0. || EndHeight <= 0.;
            WaterAlpha = StartHeight <= 0. ? 0. : FMath::Clamp(StartHeight / FMath::Max(.001, StartHeight - EndHeight), 0., 1.);
        }
        FHitResult Hit;
        const bool bSolidHit = GetWorld()->LineTraceSingleByChannel(Hit, SegmentStart, Position, ECC_Visibility, Query);
        if (bSolidHit && (!bWaterContact || Hit.Time <= WaterAlpha))
        {
            Impact = Hit.ImpactPoint;
            Seconds = (PhysicalTime + Hit.Time * Step * 4.f) / Battery.ShellTimeScale;
            bTerrain = Cast<ANavalShip>(Hit.GetActor()) == nullptr;
            return true;
        }
        if (bWaterContact)
        {
            Impact = FMath::Lerp(SegmentStart, Position, WaterAlpha);
            Seconds = (PhysicalTime + WaterAlpha * Step * 4.f) / Battery.ShellTimeScale;
            return true;
        }
        PhysicalTime += Step * 4.f;
        if (FVector::DistSquared2D(Position, Start) > FMath::Square(Battery.MaxRangeMeters * Battery.WorldCentimetersPerMeter * 1.5f)) break;
    }
    return false;
}

void UShipFireControlComponent::RequestFire(bool bFullSalvo, bool bQueueUntilReady)
{
    if (bQueueUntilReady && !Guns.IsEmpty())
    {
        // A tactical click orders one shot per mount. Each mount waits for its
        // own traverse/reload, and a new aim order explicitly cancels the queue.
        PendingSalvoMounts.Init(1, Guns.Num());
        PendingAimPoint = AimPoint;
        RequestedMounts = 0;
        FireRequestExpiry = GetWorld()->GetTimeSeconds()
            + FMath::Max(35.f, GetBattery().ReloadSeconds + 4.f);
        return;
    }
    PendingSalvoMounts.Reset();
    // The original sight-mode press/release grace remains short.
    RequestedMounts = bFullSalvo ? MAX_int32 : 1;
    FireRequestExpiry = GetWorld()->GetTimeSeconds() + .2;
}

void UShipFireControlComponent::CancelPendingFire()
{
    PendingSalvoMounts.Reset();
    RequestedMounts = 0;
    FireRequestExpiry = -1.;
}

void UShipFireControlComponent::TickComponent(float Dt, ELevelTick TickType, FActorComponentTickFunction* Function)
{
    Super::TickComponent(Dt, TickType, Function);
    ANavalShip* Ship = Cast<ANavalShip>(GetOwner());
    if (!Ship || !Ship->Definition || Ship->Damage->bSinking || Guns.IsEmpty()) return;
    const UShipDefinition& Battery = GetBattery();
    const float MuzzleSpeed = Battery.MuzzleSpeedMeters * Battery.WorldCentimetersPerMeter;
    const FVector LocalAim = Ship->GetActorTransform().InverseTransformPositionNoScale(AimPoint);
    if (bAimEnabled && !bWasAimEnabled)
        for (FNavalGunState& Gun : Guns) Gun.SolveCountdown = 0.f;
    bWasAimEnabled = bAimEnabled;
    if (bAimEnabled && FVector::DistSquared(AimPoint, LastSolvedAim) > FMath::Square(1000.))
    {
        LastSolvedAim = AimPoint;
        for (int32 Index = 0; Index < Guns.Num(); ++Index)
            Guns[Index].SolveCountdown = FMath::Min(Guns[Index].SolveCountdown,
                Index * (.05f / FMath::Max(1, Guns.Num())));
    }
    if (bAimEnabled)
    {
        bValidSolution = false;
        FlightTime = 0.f;
    }
    auto UpdateImpactDisplay = [Dt](FNavalGunState& State, bool bHadImpact)
    {
        if (!State.bHasPredictedImpact) return;
        if (!bHadImpact) State.DisplayedImpact = State.PredictedImpact;
        else State.DisplayedImpact = FMath::Lerp(State.DisplayedImpact, State.PredictedImpact,
            1.f - FMath::Exp(-Dt / .07f));
    };
    for (int Index = 0; Index < Guns.Num(); ++Index)
    {
        FNavalGunState& State = Guns[Index];
        const FNavalMount& Mount = Battery.Mounts[Index];
        State.ReloadRemaining = FMath::Max(0.f, State.ReloadRemaining - Dt);
        State.ImpactCountdown -= Dt;
        const bool bRefreshImpact = State.ImpactCountdown <= 0.f;
        if (bRefreshImpact) State.ImpactCountdown = .125f;
        if (!bAimEnabled)
        {
            State.bHasPredictedImpact = false;
            continue;
        }
        const FSourceSecondaryArc* SourceArc = bSecondary && Guns.Num() == UE_ARRAY_COUNT(SecondaryArcs)
            ? &SecondaryArcs[Index] : nullptr;
        if (SourceArc && !SourceArc->CanFire(FMath::FindDeltaAngleDegrees(double(Mount.RestYaw),
            (LocalAim - Mount.Position).Rotation().Yaw)))
        {
            State.bCanBear = State.bAligned = State.bTrajectoryValid = State.bHasPredictedImpact = false;
            State.SolveCountdown = 0.f;
            continue;
        }
        State.SolveCountdown -= Dt;
        const bool bRefreshSolution = State.SolveCountdown <= 0.f;
        if (bRefreshSolution) State.SolveCountdown = .05f;
        if (bRefreshSolution)
        {
            // Solve against the intended muzzle, rather than the muzzle while
            // the mount is turning. The latter makes the target chase the gun.
            const FVector Pivot = State.PitchPivot->GetComponentLocation();
            FVector InitialVelocity;
            float InitialFlight = 0.f;
            State.bTrajectoryValid = SolveTrajectory(AimPoint - Pivot, Battery,
                InitialVelocity, InitialFlight);
            if (State.bTrajectoryValid)
            {
                const FVector IntendedMuzzle = Pivot + InitialVelocity.GetSafeNormal() * Mount.BarrelLength;
                State.bTrajectoryValid = SolveTrajectory(AimPoint - IntendedMuzzle, Battery,
                    State.LaunchVelocity, State.FlightSeconds);
            }
            else
            {
                State.LaunchVelocity = FVector::ZeroVector;
                State.FlightSeconds = 0.f;
            }
        }
        const bool bWasBearing = State.bCanBear;
        State.bCanBear = State.bTrajectoryValid;
        if (!State.bCanBear)
        {
            State.bAligned = false;
            const bool bHadImpact = State.bHasPredictedImpact;
            if (!bSecondary && bRefreshImpact && Ship->IsPlayerControlled())
                State.bHasPredictedImpact = PredictImpact(Muzzle(Index, 0), State.PitchPivot->GetForwardVector()
                    * MuzzleSpeed, State.PredictedImpact, State.ImpactFlightSeconds, State.bImpactOnTerrain);
            UpdateImpactDisplay(State, bHadImpact);
            continue;
        }
        // Reproject the cached world solution every frame so hull roll/pitch and
        // turning do not alter the bore's intended world direction between solves.
        const FVector LocalDirection = Ship->GetActorTransform().InverseTransformVectorNoScale(State.LaunchVelocity);
        const FRotator Desired = LocalDirection.Rotation();
        const float FromRest = FMath::FindDeltaAngleDegrees(Mount.RestYaw, Desired.Yaw);
        const float ArcSlack = bWasBearing ? .3f : 0.f;
        State.bCanBear = FMath::Abs(FromRest) <= Mount.TraverseLimit + ArcSlack
            && Desired.Pitch >= -1.f - ArcSlack && Desired.Pitch <= Battery.MaxElevationDegrees + ArcSlack
            && (!SourceArc || SourceArc->CanFire(FromRest));
        // Traverse within the permitted arc, avoiding a shortcut through the superstructure.
        float CurrentFromRest = FMath::FindDeltaAngleDegrees(Mount.RestYaw, State.YawPivot->GetRelativeRotation().Yaw);
        const float TargetFromRest = FMath::Clamp(FromRest, -Mount.TraverseLimit, Mount.TraverseLimit);
        const float Response = FMath::Clamp(TurretResponseMultiplier, .1f, 4.f);
        CurrentFromRest = FMath::FInterpConstantTo(CurrentFromRest, TargetFromRest, Dt,
            Battery.TurretDegreesPerSecond * Response);
        State.YawPivot->SetRelativeRotation(FRotator(0, Mount.RestYaw + CurrentFromRest, 0));
        const float Elevation = FMath::FInterpConstantTo(State.PitchPivot->GetRelativeRotation().Pitch,
            FMath::Clamp(Desired.Pitch, -1.f, Battery.MaxElevationDegrees), Dt, 6.f * Response);
        State.PitchPivot->SetRelativeRotation(FRotator(Elevation, 0, 0));
        const bool bHadImpact = State.bHasPredictedImpact;
        if (bRefreshImpact && Ship->IsPlayerControlled())
            State.bHasPredictedImpact = PredictImpact(Muzzle(Index, 0), State.PitchPivot->GetForwardVector()
                * MuzzleSpeed, State.PredictedImpact, State.ImpactFlightSeconds, State.bImpactOnTerrain);
        UpdateImpactDisplay(State, bHadImpact);
        // Use a modest target-space envelope and hysteresis. The former permits
        // wave-driven hull motion between 20 Hz solves; the latter prevents a
        // ready mount flickering between READY and TURN at the boundary.
        const double RangeCm = FMath::Max(100., FVector::Dist2D(AimPoint, State.PitchPivot->GetComponentLocation()));
        const float YawTolerance = FMath::Clamp(float(FMath::RadiansToDegrees(FMath::Atan2(1500., RangeCm))), .08f, .32f);
        const float PitchTolerance = FMath::Clamp(float(FMath::RadiansToDegrees(FMath::Atan2(500., RangeCm))), .03f, .14f);
        const float ReadyHysteresis = State.bAligned ? 1.6f : 1.f;
        State.bAligned = State.bCanBear && FMath::Abs(CurrentFromRest - FromRest) < YawTolerance * ReadyHysteresis
            && FMath::Abs(Elevation - Desired.Pitch) < PitchTolerance * ReadyHysteresis;
        if (State.bCanBear)
        {
            FlightTime = State.FlightSeconds;
            bValidSolution = true;
        }
    }
    RippleCountdown -= Dt;
    if (!PendingSalvoMounts.IsEmpty())
    {
        if (GetWorld()->GetTimeSeconds() > FireRequestExpiry
            || FVector::DistSquared(AimPoint, PendingAimPoint) > FMath::Square(1000.))
            CancelPendingFire();
        else
        {
            FireSalvo(MAX_int32, &PendingSalvoMounts);
            if (!HasQueuedFire()) PendingSalvoMounts.Reset();
        }
    }
    if (RequestedMounts > 0 && GetWorld()->GetTimeSeconds() <= FireRequestExpiry)
    {
        if (FireSalvo(RequestedMounts) > 0)
        {
            RequestedMounts = 0;
            RippleCountdown = .25f;
        }
    }
    else
    {
        RequestedMounts = 0;
        if (bFiring && RippleCountdown <= 0.f && FireSalvo(1) > 0) RippleCountdown = .25f;
    }
}

int UShipFireControlComponent::FireSalvo(int MaxMounts, TArray<uint8>* PendingMounts)
{
    ANavalShip* Ship = CastChecked<ANavalShip>(GetOwner());
    if (Ship->Damage->bSinking || Guns.IsEmpty()) return 0;
    const UShipDefinition& Battery = GetBattery();
    int FiredMounts = 0;
    const int FirstMount = NextMount;
    for (int Offset = 0; Offset < Guns.Num() && FiredMounts < MaxMounts; ++Offset)
    {
        const int Index = (FirstMount + Offset) % Guns.Num();
        if (PendingMounts && !PendingMounts->IsValidIndex(Index)) continue;
        if (PendingMounts && (*PendingMounts)[Index] == 0) continue;
        FNavalGunState& Gun = Guns[Index];
        if (!Gun.bAligned || Gun.ReloadRemaining > 0.f) continue;
        ++FiredMounts;
        if (PendingMounts) (*PendingMounts)[Index] = 0;
        NextMount = (Index + 1) % Guns.Num();
        Gun.ReloadRemaining = Battery.ReloadSeconds;
        for (int Barrel = 0; Barrel < Battery.Mounts[Index].BarrelCount; ++Barrel)
        {
            const FVector Position = Muzzle(Index, Barrel);
            FActorSpawnParameters Parameters;
            Parameters.Owner = Ship;
            Parameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
            ANavalProjectile* Shell = GetWorld()->SpawnActor<ANavalProjectile>(Position, FRotator::ZeroRotator, Parameters);
            if (!Shell) continue;
            const FVector Forward = (AimPoint - Position).GetSafeNormal2D();
            const FVector Right(-Forward.Y, Forward.X, 0.);
            const FVector2D Radii = DispersionRadiiCm(Battery, FVector::Dist2D(Position, AimPoint));
            const double Angle = 2. * PI * DispersionRandom.FRand();
            const double Radius = FMath::Sqrt(DispersionRandom.FRand());
            FVector ScatteredAim = AimPoint + Right * (Radii.X * Radius * FMath::Cos(Angle))
                + Forward * (Radii.Y * Radius * FMath::Sin(Angle));
            // A target on the range boundary has a clipped, rather than an
            // unsolvable, outer half of its landing ellipse.
            const FVector ScatteredOffset = ScatteredAim - Position;
            const double MaxRange = double(Battery.MaxRangeMeters) * Battery.WorldCentimetersPerMeter - 100.;
            if (ScatteredOffset.Size2D() > MaxRange)
                ScatteredAim = Position + ScatteredOffset * (MaxRange / ScatteredOffset.Size2D());
            FVector ShotVelocity;
            float ShotFlight = 0.f;
            if (!SolveTrajectory(ScatteredAim - Position, Battery, ShotVelocity, ShotFlight))
                ShotVelocity = Gun.LaunchVelocity;
            Shell->Launch(Ship, ShotVelocity, bSecondary);
            ASeaFeedback::Emit(GetWorld(), Position, bSecondary ? ENavalFeedback::SecondaryMuzzle : ENavalFeedback::Muzzle,
                Gun.PitchPivot->GetForwardVector(), (Barrel == 0 ? 1.f : .65f) * (bSecondary ? .73f : 1.f), Ship->GetVelocity());
        }
    }
    return FiredMounts;
}

namespace
{
    constexpr float SourceShellScale = .12f;
    // Native shellLength = 3 at 1500 cm/source unit. The separate tracerLength
    // value in GameParams belongs to the smoke-history pass.
    constexpr double ShellTrailLength = 4500.;
    constexpr double ShellTrailSampleSpacing = 525.;
    constexpr int32 ShellTrailRows = 12;
}

ANavalProjectile::ANavalProjectile()
{
    PrimaryActorTick.bCanEverTick = true;
    SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("ShellRoot")));
    ShellBody = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ShellBody"));
    ShellBody->SetupAttachment(RootComponent);
    ShellBody->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    ShellBody->SetCastShadow(false);
    ShellBody->SetReceivesDecals(false);
    ShellTrail = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("ShellTrail"));
    ShellTrail->SetupAttachment(RootComponent);
    ShellTrail->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    ShellTrail->SetCastShadow(false);
    ShellTrail->SetCanEverAffectNavigation(false);
}

void ANavalProjectile::Launch(ANavalShip* Source, const FVector& InitialVelocity, bool bUseSecondary)
{
    Shooter = Source;
    Velocity = InitialVelocity;
    if (!Source || !Source->Definition) { Destroy(); return; }
    bSecondaryShell = bUseSecondary && Source->SecondaryDefinition != nullptr;
    const UShipDefinition& Battery = *(bSecondaryShell ? Source->SecondaryDefinition.Get() : Source->Definition.Get());
    FlightDrag = Battery.ShellDrag;
    FlightTimeScale = Battery.ShellTimeScale;
    FlightUnits = Battery.WorldCentimetersPerMeter;
    FlightGravityScale = Battery.ShellGravityScale;
    ImpactDamage = Battery.ShellDamage;
    SetActorRotation(Velocity.Rotation());
    SetLifeSpan(60.f);
    if (GetNetMode() == NM_DedicatedServer) return;
    const bool bOwn = Source && Source->IsPlayerControlled();
    ShellBody->SetStaticMesh(LoadObject<UStaticMesh>(nullptr,
        TEXT("/Game/Naval/SourceVfx/SM_SourceShell.SM_SourceShell")));
    ShellBody->SetRelativeScale3D(FVector(bSecondaryShell ? .06f : SourceShellScale));
    if (bSecondaryShell)
    {
        ShellBody->SetMaterial(0, LoadObject<UMaterialInterface>(nullptr,
            TEXT("/Game/Naval/SourceVfx/M_SecondaryShellBody.M_SecondaryShellBody")));
        ShellBody->SetMaterial(1, LoadObject<UMaterialInterface>(nullptr,
            TEXT("/Game/Naval/SourceVfx/M_SecondaryShellHead.M_SecondaryShellHead")));
    }
    const TCHAR* TrailMaterial = bSecondaryShell ? TEXT("/Game/Naval/SourceVfx/M_SecondaryShellTrail.M_SecondaryShellTrail") : bOwn
        ? TEXT("/Game/Naval/SourceVfx/M_ShellTrailOwn.M_ShellTrailOwn")
        : TEXT("/Game/Naval/SourceVfx/M_ShellTrail.M_ShellTrail");
    ShellTrail->SetMaterial(0, LoadObject<UMaterialInterface>(nullptr, TrailMaterial));
    if (bSecondaryShell && FParse::Param(FCommandLine::Get(), TEXT("NavalVfxTrace")))
        UE_LOG(LogTemp, Display, TEXT("NAVAL_SECONDARY_SHELL shell_mps=%.1f mesh=%d white_trail=%d pitch_deg=%.2f"),
            Velocity.Size() / FlightUnits, ShellBody->GetStaticMesh() != nullptr, ShellTrail->GetMaterial(0) != nullptr,
            Velocity.Rotation().Pitch);
    if (ShellTrail->GetMaterial(0))
    {
        TrailPoints.Reserve(ShellTrailRows);
        TrailPoints.Add(GetActorLocation());
    }
    if (FParse::Param(FCommandLine::Get(), TEXT("NavalVfxTrace")) &&
        FParse::Param(FCommandLine::Get(), TEXT("GunneryVfxView")))
        UE_LOG(LogTemp, Display, TEXT("NAVAL_SOURCE_SHELL mesh=%d trail=%d own=%d"),
            ShellBody->GetStaticMesh() != nullptr, !TrailPoints.IsEmpty(), bOwn);
}

void ANavalProjectile::RecordTrailPoint(const FVector& Position)
{
    if (TrailPoints.IsEmpty() || FVector::DistSquared(TrailPoints.Last(), Position) <
        FMath::Square(ShellTrailSampleSpacing)) return;
    TrailPoints.Add(Position);
    int32 Obsolete = 0;
    const double TrailLength = bSecondaryShell ? 3075. : ShellTrailLength;
    while (Obsolete + 1 < TrailPoints.Num() &&
        (TrailPoints.Num() - Obsolete >= ShellTrailRows ||
            FVector::DistSquared(TrailPoints[Obsolete + 1], Position) > FMath::Square(TrailLength)))
        ++Obsolete;
    if (Obsolete) TrailPoints.RemoveAt(0, Obsolete, EAllowShrinking::No);
}

void ANavalProjectile::UpdateFlightVisual()
{
    const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
    const APlayerCameraManager* Camera = Controller ? Controller->PlayerCameraManager : nullptr;
    if (!Camera) return;
    const FVector Head = GetActorLocation();
    const FVector Eye = Camera->GetCameraLocation();
    int32 ViewWidth = 1600, ViewHeight = 900;
    Controller->GetViewportSize(ViewWidth, ViewHeight);
    const double PixelWidth = 2. * FVector::Distance(Eye, Head)
        * FMath::Tan(FMath::DegreesToRadians(.5 * Camera->GetFOVAngle())) / FMath::Max(1, ViewWidth);
    // Preserve the original close-up proportions, then keep a few pixels of
    // contrast at combat zoom. This scale belongs only to the visual mesh.
    const double BaseScale = bSecondaryShell ? .06 : SourceShellScale;
    const double Radial = FMath::Clamp(1.65 * PixelWidth / 100., BaseScale, 2.5);
    const double Axial = FMath::Clamp((bSecondaryShell ? 3.7 : 5.6) * PixelWidth / 459., BaseScale, 2.0);
    ShellBody->SetRelativeScale3D(FVector(Axial, Radial, Radial));
    if (TrailPoints.IsEmpty()) return;

    TArray<FVector> Vertices;
    TArray<FVector2D> UVs;
    Vertices.Reserve(2 * ShellTrailRows);
    UVs.Reserve(2 * ShellTrailRows);
    const FTransform Transform = ShellTrail->GetComponentTransform();
    const double TrailLength = bSecondaryShell ? 3075. : ShellTrailLength;
    const double HalfWidth = FMath::Clamp(.7 * PixelWidth, 17.5, bSecondaryShell ? 115.5 : 145.5);
    auto AddRow = [&](const FVector& Center, const FVector& Tangent, double Along)
    {
        const FVector Cross = FVector::CrossProduct(Tangent, Eye - Center)
            .GetSafeNormal(UE_SMALL_NUMBER, Camera->GetCameraRotation().Quaternion().GetRightVector());
        Vertices.Add(Transform.InverseTransformPosition(Center - Cross * HalfWidth));
        Vertices.Add(Transform.InverseTransformPosition(Center + Cross * HalfWidth));
        const double U = 1. - Along / TrailLength;
        UVs.Emplace(U, 0.);
        UVs.Emplace(U, 1.);
    };
    AddRow(Head, Velocity, 0.);
    FVector Last = Head;
    double Length = 0.;
    for (int32 Index = TrailPoints.Num() - 1; Index >= 0; --Index)
    {
        const FVector Delta = Last - TrailPoints[Index];
        const double Distance = Delta.Size();
        if (Distance < 1.) continue;
        const double Used = FMath::Min(Distance, TrailLength - Length);
        Last -= Delta * (Used / Distance);
        Length += Used;
        AddRow(Last, Delta, Length);
        if (Length >= TrailLength) break;
    }
    if (Vertices.Num() == 2) return;
    const FVector Padding = Vertices.Last();
    while (Vertices.Num() < 2 * ShellTrailRows)
    {
        Vertices.Add(Padding);
        UVs.Add(FVector2D::ZeroVector);
    }
    const TArray<FVector> Normals;
    const TArray<FLinearColor> Colors;
    const TArray<FProcMeshTangent> Tangents;
    if (ShellTrail->GetNumSections() == 0)
    {
        TArray<int32> Indices;
        for (int32 Row = 0; Row + 1 < ShellTrailRows; ++Row)
        {
            const int32 I = Row * 2;
            Indices.Append({I, I + 1, I + 2, I + 1, I + 3, I + 2});
        }
        ShellTrail->CreateMeshSection_LinearColor(0, Vertices, Indices, Normals, UVs, Colors, Tangents, false, false);
    }
    else
    {
        ShellTrail->UpdateMeshSection_LinearColor(0, Vertices, Normals, UVs, Colors, Tangents, false);
    }
}

void ANavalProjectile::Tick(float Dt)
{
    Super::Tick(Dt);
    if (!IsValid(Shooter) || !Shooter->Definition) { Destroy(); return; }
    float Remaining = FMath::Min(Dt, .25f) * FlightTimeScale;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(NavalShell), true, Shooter);
    Query.AddIgnoredActor(this);
    const double MaximumSeaHeight = ASeaEnvironment::MaximumWaveHeight();
    while (Remaining > SMALL_NUMBER)
    {
        const float Step = FMath::Min(Remaining, 1.f / 120.f);
        Remaining -= Step;
        const FVector Start = GetActorLocation();
        FVector End = Start;
        UShipFireControlComponent::Integrate(End, Velocity, Step, FlightDrag, FlightUnits, FlightGravityScale);
        bool bWaterContact = false;
        double WaterAlpha = 1.;
        if (FMath::Min(Start.Z, End.Z) <= MaximumSeaHeight)
        {
            const double Time = GetWorld()->GetTimeSeconds();
            const double StartHeight = Start.Z - ASeaEnvironment::WaterHeight(Start, Time);
            const double EndHeight = End.Z - ASeaEnvironment::WaterHeight(End, Time);
            bWaterContact = StartHeight <= 0. || EndHeight <= 0.;
            WaterAlpha = StartHeight <= 0. ? 0. :
                FMath::Clamp(StartHeight / FMath::Max(.001, StartHeight - EndHeight), 0., 1.);
        }
        FHitResult Hit;
        const bool bSolidHit = GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Query);
        // A single integration segment can cross both the sea and an underwater
        // hull/rock surface. Resolve the first contact rather than giving solids priority.
        if (bSolidHit && (!bWaterContact || Hit.Time <= WaterAlpha))
        {
            ANavalShip* Target = Cast<ANavalShip>(Hit.GetActor());
            if (Target)
            {
                const float Incidence = FMath::Abs(FVector::DotProduct(Velocity.GetSafeNormal(), Hit.ImpactNormal));
                const float Applied = Target->Damage->Hit(ImpactDamage * FMath::Lerp(.3f, 1.f, Incidence), Hit.ImpactPoint);
                if (Applied > 0.f)
                {
                    Shooter->LastDamage = Applied;
                    Shooter->LastHitTime = GetWorld()->GetTimeSeconds();
                    Shooter->TotalDamage += Applied;
                    Shooter->TotalHits++;
                    if (Shooter->IsPlayerControlled())
                        UGameplayStatics::PlaySound2D(GetWorld(), LoadObject<USoundBase>(nullptr,
                            TEXT("/Game/Naval/Audio/hit_confirm.hit_confirm")), .45f);
                    Target->LastDamage = Applied;
                    Target->LastHitTime = GetWorld()->GetTimeSeconds();
                }
            }
            ASeaFeedback::Emit(GetWorld(), Hit.ImpactPoint,
                Target ? ENavalFeedback::ShipHit : ENavalFeedback::GroundHit, Hit.ImpactNormal, bSecondaryShell ? .52f : 1.f);
            Destroy();
            return;
        }
        if (bWaterContact)
        {
            ASeaFeedback::Emit(GetWorld(), FMath::Lerp(Start, End, WaterAlpha),
                ENavalFeedback::WaterImpact, FVector::UpVector, bSecondaryShell ? .52f : 1.f);
            Destroy();
            return;
        }
        SetActorLocation(End);
        RecordTrailPoint(End);
    }
    SetActorRotation(Velocity.Rotation());
    UpdateFlightVisual();
}
