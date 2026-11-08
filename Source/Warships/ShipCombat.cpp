#include "ShipSystems.h"
#include "SeaEnvironment.h"
#include "SeaFeedback.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "DrawDebugHelpers.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundBase.h"

UShipFireControlComponent::UShipFireControlComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostPhysics;
}

void UShipFireControlComponent::Integrate(FVector& Position, FVector& Velocity, float Dt, float Drag, float WorldUnitsPerMeter)
{
    // Integrate in world units while retaining SI shell parameters. The map and
    // ship-model scales differ; gravity, speed and drag must use the same mapping.
    const float Units = FMath::Max(1.f, WorldUnitsPerMeter);
    const FVector Gravity(0, 0, -9.81 * Units);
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
            Integrate(Position, SpeedVector, Step, Definition.ShellDrag, Units);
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
    double High = FMath::DegreesToRadians(30.);
    double Time = 0.;
    if (HeightAtRange(High, Time) < DeltaCm.Z || HeightAtRange(Low, Time) > DeltaCm.Z) return false;
    // Fourteen bisections give <0.002 degree resolution; the solver runs at 20 Hz.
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
    return FVector2D(
        FMath::Lerp(Minimum, FMath::Max(Minimum, double(Definition.LateralDispersionAtMaxRangeMeters)), Fraction) * Units,
        FMath::Lerp(Minimum, FMath::Max(Minimum, double(Definition.LongitudinalDispersionAtMaxRangeMeters)), Fraction) * Units);
}

void UShipFireControlComponent::BuildMounts()
{
    ANavalShip* Ship = CastChecked<ANavalShip>(GetOwner());
    UStaticMesh* Cylinder = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
    UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
    UMaterialInterface* Steel = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Naval/M_Steel.M_Steel"));
    for (int Index = 0; Index < Ship->Definition->Mounts.Num(); ++Index)
    {
        const FNavalMount& Mount = Ship->Definition->Mounts[Index];
        FNavalGunState State;
        // Spread expensive ballistic and collision queries across frames.
        State.SolveCountdown = Index * (.05f / FMath::Max(1, Ship->Definition->Mounts.Num()));
        State.ImpactCountdown = Index * (.125f / FMath::Max(1, Ship->Definition->Mounts.Num()));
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
            for (int Barrel = 0; Barrel < 2; ++Barrel)
            {
                UStaticMeshComponent* Gun = AddMesh(State.PitchPivot, Cylinder);
                Gun->SetRelativeLocation(FVector(Mount.BarrelLength * .5, (Barrel ? 1 : -1) * Mount.BarrelSpacing * .5, 0));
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
    const ANavalShip* Ship = CastChecked<ANavalShip>(GetOwner());
    const FNavalMount& Definition = Ship->Definition->Mounts[Mount];
    return Guns[Mount].PitchPivot->GetComponentTransform().TransformPosition(
        FVector(Definition.BarrelLength, (Barrel ? 1 : -1) * Definition.BarrelSpacing * .5, 0));
}

bool UShipFireControlComponent::PredictImpact(const FVector& Start, const FVector& InitialVelocity,
    FVector& Impact, float& Seconds, bool& bTerrain) const
{
    const ANavalShip* Ship = CastChecked<ANavalShip>(GetOwner());
    FVector Position = Start;
    FVector Velocity = InitialVelocity;
    float PhysicalTime = 0.f;
    bTerrain = false;
    Seconds = 0.f;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(NavalImpactPrediction), true, Ship);
    constexpr float Step = 1.f / 30.f;
    const double MaximumSeaHeight = ASeaEnvironment::MaximumWaveHeight();
    // Four integration substeps per collision chord bound gravity curvature error
    // to roughly 2.2 cm. Rebuilt at 8 Hz, independent of the rendered frame rate.
    for (int Segment = 0; Segment < 675; ++Segment)
    {
        const FVector SegmentStart = Position;
        for (int Substep = 0; Substep < 4; ++Substep)
            Integrate(Position, Velocity, Step, Ship->Definition->ShellDrag, Ship->Definition->WorldCentimetersPerMeter);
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
            Seconds = (PhysicalTime + Hit.Time * Step * 4.f) / Ship->Definition->ShellTimeScale;
            bTerrain = Cast<ANavalShip>(Hit.GetActor()) == nullptr;
            return true;
        }
        if (bWaterContact)
        {
            Impact = FMath::Lerp(SegmentStart, Position, WaterAlpha);
            Seconds = (PhysicalTime + WaterAlpha * Step * 4.f) / Ship->Definition->ShellTimeScale;
            return true;
        }
        PhysicalTime += Step * 4.f;
        if (FVector::DistSquared2D(Position, Start) > FMath::Square(Ship->Definition->MaxRangeMeters * Ship->Definition->WorldCentimetersPerMeter * 1.5f)) break;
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
        const ANavalShip* Ship = Cast<ANavalShip>(GetOwner());
        FireRequestExpiry = GetWorld()->GetTimeSeconds()
            + FMath::Max(35.f, Ship && Ship->Definition ? Ship->Definition->ReloadSeconds + 4.f : 35.f);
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
    if (!Ship || !Ship->Definition || Ship->Damage->bSinking) return;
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
        const FNavalMount& Mount = Ship->Definition->Mounts[Index];
        State.ReloadRemaining = FMath::Max(0.f, State.ReloadRemaining - Dt);
        State.ImpactCountdown -= Dt;
        const bool bRefreshImpact = State.ImpactCountdown <= 0.f;
        if (bRefreshImpact) State.ImpactCountdown = .125f;
        if (!bAimEnabled)
        {
            const bool bHadImpact = State.bHasPredictedImpact;
            if (bRefreshImpact && Ship->IsPlayerControlled())
                State.bHasPredictedImpact = PredictImpact(Muzzle(Index, 0), State.PitchPivot->GetForwardVector()
                    * Ship->Definition->MuzzleSpeedMeters * Ship->Definition->WorldCentimetersPerMeter,
                    State.PredictedImpact, State.ImpactFlightSeconds, State.bImpactOnTerrain);
            UpdateImpactDisplay(State, bHadImpact);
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
            State.bTrajectoryValid = SolveTrajectory(AimPoint - Pivot, *Ship->Definition,
                InitialVelocity, InitialFlight);
            if (State.bTrajectoryValid)
            {
                const FVector IntendedMuzzle = Pivot + InitialVelocity.GetSafeNormal() * Mount.BarrelLength;
                State.bTrajectoryValid = SolveTrajectory(AimPoint - IntendedMuzzle, *Ship->Definition,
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
            if (bRefreshImpact && Ship->IsPlayerControlled())
                State.bHasPredictedImpact = PredictImpact(Muzzle(Index, 0), State.PitchPivot->GetForwardVector()
                    * Ship->Definition->MuzzleSpeedMeters * Ship->Definition->WorldCentimetersPerMeter, State.PredictedImpact, State.ImpactFlightSeconds, State.bImpactOnTerrain);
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
            && Desired.Pitch >= -1.f - ArcSlack && Desired.Pitch <= 30.f + ArcSlack;
        // Traverse within the permitted arc, avoiding a shortcut through the superstructure.
        float CurrentFromRest = FMath::FindDeltaAngleDegrees(Mount.RestYaw, State.YawPivot->GetRelativeRotation().Yaw);
        const float TargetFromRest = FMath::Clamp(FromRest, -Mount.TraverseLimit, Mount.TraverseLimit);
        const float Response = FMath::Clamp(TurretResponseMultiplier, .1f, 4.f);
        CurrentFromRest = FMath::FInterpConstantTo(CurrentFromRest, TargetFromRest, Dt,
            Ship->Definition->TurretDegreesPerSecond * Response);
        State.YawPivot->SetRelativeRotation(FRotator(0, Mount.RestYaw + CurrentFromRest, 0));
        const float Elevation = FMath::FInterpConstantTo(State.PitchPivot->GetRelativeRotation().Pitch,
            FMath::Clamp(Desired.Pitch, -1.f, 30.f), Dt, 6.f * Response);
        State.PitchPivot->SetRelativeRotation(FRotator(Elevation, 0, 0));
        const bool bHadImpact = State.bHasPredictedImpact;
        if (bRefreshImpact && Ship->IsPlayerControlled())
            State.bHasPredictedImpact = PredictImpact(Muzzle(Index, 0), State.PitchPivot->GetForwardVector()
                * Ship->Definition->MuzzleSpeedMeters * Ship->Definition->WorldCentimetersPerMeter, State.PredictedImpact, State.ImpactFlightSeconds, State.bImpactOnTerrain);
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
        Gun.ReloadRemaining = Ship->Definition->ReloadSeconds;
        for (int Barrel = 0; Barrel < 2; ++Barrel)
        {
            const FVector Position = Muzzle(Index, Barrel);
            FActorSpawnParameters Parameters;
            Parameters.Owner = Ship;
            Parameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
            ANavalProjectile* Shell = GetWorld()->SpawnActor<ANavalProjectile>(Position, FRotator::ZeroRotator, Parameters);
            if (!Shell) continue;
            const FVector Forward = (AimPoint - Position).GetSafeNormal2D();
            const FVector Right(-Forward.Y, Forward.X, 0.);
            const FVector2D Radii = DispersionRadiiCm(*Ship->Definition, FVector::Dist2D(Position, AimPoint));
            const double Angle = 2. * PI * DispersionRandom.FRand();
            const double Radius = FMath::Sqrt(DispersionRandom.FRand());
            FVector ScatteredAim = AimPoint + Right * (Radii.X * Radius * FMath::Cos(Angle))
                + Forward * (Radii.Y * Radius * FMath::Sin(Angle));
            // A target on the range boundary has a clipped, rather than an
            // unsolvable, outer half of its landing ellipse.
            const FVector ScatteredOffset = ScatteredAim - Position;
            const double MaxRange = double(Ship->Definition->MaxRangeMeters) * Ship->Definition->WorldCentimetersPerMeter - 100.;
            if (ScatteredOffset.Size2D() > MaxRange)
                ScatteredAim = Position + ScatteredOffset * (MaxRange / ScatteredOffset.Size2D());
            FVector ShotVelocity;
            float ShotFlight = 0.f;
            if (!SolveTrajectory(ScatteredAim - Position, *Ship->Definition, ShotVelocity, ShotFlight))
                ShotVelocity = Gun.LaunchVelocity;
            Shell->Launch(Ship, ShotVelocity);
            ASeaFeedback::Emit(GetWorld(), Position, TEXT("Muzzle"), Barrel == 0 ? 1.f : .65f);
        }
    }
    return FiredMounts;
}

ANavalProjectile::ANavalProjectile()
{
    PrimaryActorTick.bCanEverTick = true;
    Tracer = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Tracer"));
    RootComponent = Tracer;
    Tracer->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

void ANavalProjectile::Launch(ANavalShip* Source, const FVector& InitialVelocity)
{
    Shooter = Source;
    Velocity = InitialVelocity;
    Tracer->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere")));
    Tracer->SetMaterial(0, LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Naval/M_Tracer.M_Tracer")));
    // The old eight-metre visual streak bloomed into a large lozenge at
    // tactical zoom. Keep the physical shell path unchanged; the HUD supplies
    // the distant screen-space cue.
    Tracer->SetWorldScale3D(FVector(2.4f, .14f, .14f));
    SetActorRotation(Velocity.Rotation());
    SetLifeSpan(60.f);
}

void ANavalProjectile::Tick(float Dt)
{
    Super::Tick(Dt);
    if (!IsValid(Shooter) || !Shooter->Definition) { Destroy(); return; }
    Age += Dt;
    float Remaining = FMath::Min(Dt, .25f) * Shooter->Definition->ShellTimeScale;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(NavalShell), true, Shooter);
    Query.AddIgnoredActor(this);
    const double MaximumSeaHeight = ASeaEnvironment::MaximumWaveHeight();
    while (Remaining > SMALL_NUMBER)
    {
        const float Step = FMath::Min(Remaining, 1.f / 120.f);
        Remaining -= Step;
        const FVector Start = GetActorLocation();
        FVector End = Start;
        UShipFireControlComponent::Integrate(End, Velocity, Step, Shooter->Definition->ShellDrag, Shooter->Definition->WorldCentimetersPerMeter);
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
            if (ANavalShip* Target = Cast<ANavalShip>(Hit.GetActor()))
            {
                const float Incidence = FMath::Abs(FVector::DotProduct(Velocity.GetSafeNormal(), Hit.ImpactNormal));
                const float Applied = Target->Damage->Hit(Shooter->Definition->ShellDamage * FMath::Lerp(.3f, 1.f, Incidence), Hit.ImpactPoint);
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
            ASeaFeedback::Emit(GetWorld(), Hit.ImpactPoint, TEXT("Hit"), 1.f);
            Destroy();
            return;
        }
        if (bWaterContact)
        {
            ASeaFeedback::Emit(GetWorld(), FMath::Lerp(Start, End, WaterAlpha), TEXT("Splash"), 1.f);
            Destroy();
            return;
        }
        SetActorLocation(End);
    }
    DrawDebugLine(GetWorld(), GetActorLocation(), GetActorLocation() - Velocity.GetSafeNormal() * 1800.,
        FColor(205, 212, 216, 90), false, .25f, 0, 5.f);
    SetActorRotation(Velocity.Rotation());
}
