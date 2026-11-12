#include "ShipSystems.h"

#include "SeaEnvironment.h"
#include "Components/BoxComponent.h"
#include "Engine/World.h"

namespace
{
    constexpr float CentimetersPerSecondPerKnot = 51.444444f;
    constexpr float MaximumSimulationStep = 1.f / 60.f;

    float ResponseAlpha(float DeltaSeconds, float ResponseSeconds)
    {
        return 1.f - FMath::Exp(-DeltaSeconds / FMath::Max(.05f, ResponseSeconds));
    }
}

UShipMotionComponent::UShipMotionComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

void UShipMotionComponent::ChangeGear(int Direction)
{
    Gear = FMath::Clamp(Gear + FMath::Sign(Direction), -1, 4);
}

void UShipMotionComponent::LockRudder(int Direction)
{
    LockedRudder = FMath::Clamp(LockedRudder + .5f * FMath::Sign(Direction), -1.f, 1.f);
}

FString UShipMotionComponent::GearName() const
{
    static const TCHAR* Labels[] = {TEXT("倒车"), TEXT("停车"), TEXT("四分之一"), TEXT("半速"), TEXT("四分之三"), TEXT("全速")};
    return Labels[FMath::Clamp(Gear + 1, 0, 5)];
}

float UShipMotionComponent::GetSpeedKnots() const
{
    const ANavalShip* Ship = Cast<ANavalShip>(GetOwner());
    if (!Ship || !Ship->Definition) return 0.f;
    const FVector Forward = FRotator(0, Heading, 0).Vector();
    return FVector::DotProduct(Velocity, Forward)
        / (CentimetersPerSecondPerKnot * FMath::Max(.01f, Ship->Definition->MovementScale));
}

float UShipMotionComponent::GetOrderedSpeedKnots() const
{
    const ANavalShip* Ship = Cast<ANavalShip>(GetOwner());
    if (!Ship || !Ship->Definition || bStationary || (Ship->Damage && Ship->Damage->bSinking)) return 0.f;
    if (Ship->PatrolNumber > 0 && Gear > 0) return Ship->Definition->PatrolSpeedKnots;
    if (Gear < 0) return -(Ship->Definition->MaxSpeedKnots * .25f + 4.9f);
    return Ship->Definition->MaxSpeedKnots * FMath::Clamp(Gear, 0, 4) * .25f;
}

float UShipMotionComponent::GetOrderedRudder() const
{
    const ANavalShip* Ship = Cast<ANavalShip>(GetOwner());
    if (Ship && Ship->Damage && Ship->Damage->bSinking) return 0.f;
    return FMath::Clamp(FMath::IsNearlyZero(RudderInput) ? LockedRudder : RudderInput, -1.f, 1.f);
}

void UShipMotionComponent::TickComponent(float Dt, ELevelTick TickType, FActorComponentTickFunction* Function)
{
    Super::TickComponent(Dt, TickType, Function);
    if (!FMath::IsFinite(Dt) || Dt <= 0.f) return;
    // Advance exactly the elapsed frame time. A fixed-step accumulator made the
    // camera-followed hull alternate between one and two movement steps at 90 FPS.
    // Only long frames are subdivided, keeping collision and heave stable.
    const float SimulatedDt = FMath::Min(Dt, .25f);
    const ANavalShip* Ship = Cast<ANavalShip>(GetOwner());
    if (!Ship || !Ship->Definition) return;
    const FVector Position = Ship->GetActorLocation();
    const FVector Forward = bInitialized ? FRotator(0, Heading, 0).Vector()
        : Ship->GetActorForwardVector().GetSafeNormal2D();
    const FVector Right(-Forward.Y, Forward.X, 0);
    const FVector Extent = Ship->HullCollision->GetUnscaledBoxExtent();
    const float HalfLength = FMath::Max(1000.f, float(Extent.X * .7));
    const float HalfBeam = FMath::Max(300.f, float(Extent.Y * .8));
    const double Time = GetWorld()->GetTimeSeconds();
    // Reuse one buoyancy target across any long-frame substeps, rather than
    // running the costly spectrum inversion repeatedly after a hitch.
    const FWaterSamples Water{
        ASeaEnvironment::WaterHeight(Position + Forward * HalfLength, Time),
        ASeaEnvironment::WaterHeight(Position - Forward * HalfLength, Time),
        ASeaEnvironment::WaterHeight(Position - Right * HalfBeam, Time),
        ASeaEnvironment::WaterHeight(Position + Right * HalfBeam, Time)};
    const int32 Steps = FMath::Max(1, FMath::CeilToInt(SimulatedDt / MaximumSimulationStep));
    for (int32 Index = 0; Index < Steps; ++Index)
        Step(SimulatedDt / Steps, Water);
}

void UShipMotionComponent::Step(float Dt, const FWaterSamples& Water)
{
    ANavalShip* Ship = Cast<ANavalShip>(GetOwner());
    if (!Ship || !Ship->Definition) return;
    const UShipDefinition& Definition = *Ship->Definition;
    const float ResponseScale = FMath::Max(.1f, HandlingResponseScale);
    if (!bInitialized)
    {
        Heading = Ship->GetActorRotation().Yaw;
        bInitialized = true;
    }

    const bool Sinking = Ship->Damage && Ship->Damage->bSinking;
    if (!FMath::IsNearlyZero(RudderInput)) LockedRudder = 0.f;
    const float OrderedRudder = GetOrderedRudder();
    // RudderShift is the configured hard-port to hard-starboard travel time.
    Rudder = FMath::FInterpConstantTo(Rudder, OrderedRudder, Dt, 2.f * ResponseScale / FMath::Max(.1f, Definition.RudderShift));

    FVector Forward = FRotator(0, Heading, 0).Vector();
    const float Speed = FVector::DotProduct(Velocity, Forward);
    const float SpeedKnots = FMath::Abs(GetSpeedKnots());
    const float TopSpeed = FMath::Max(1.f, Definition.MaxSpeedKnots);
    const float TurnLoss = .25f * FMath::Abs(Rudder) * FMath::Clamp(SpeedKnots / (TopSpeed * .75f), 0.f, 1.f);
    const float OrderedSpeed = GetOrderedSpeedKnots() * CentimetersPerSecondPerKnot
        * Definition.MovementScale * (1.f - TurnLoss);
    // Separate powered braking and reverse response. GameParams' reverse engine
    // ramp is half the forward ramp; these velocity-response taus remain a fit.
    const bool bBraking = Speed * OrderedSpeed < 0.f || FMath::Abs(OrderedSpeed) < FMath::Abs(Speed);
    const float EngineSeconds = bBraking ? Definition.BrakingResponse
        : OrderedSpeed < 0.f ? Definition.ReverseResponse : Definition.EngineResponse;
    float NextSpeed = FMath::Lerp(Speed, OrderedSpeed, ResponseAlpha(Dt, EngineSeconds / ResponseScale));
    if (Gear == 0 && FMath::Abs(NextSpeed) < .03f * CentimetersPerSecondPerKnot * Definition.MovementScale)
        NextSpeed = 0.f;

    // The radius curve is an authored approximation of the documented low-speed widening.
    const float RadiusFactor = SpeedKnots < 18.f
        ? FMath::Lerp(1.4f, .85f, SpeedKnots / 18.f)
        : FMath::Lerp(.85f, 1.f, FMath::Clamp((SpeedKnots - 18.f) / FMath::Max(1.f, TopSpeed * .75f - 18.f), 0.f, 1.f));
    const float Radius = FMath::Max(5000.f, Definition.TurningRadiusMeters * Definition.WorldCentimetersPerMeter * RadiusFactor / ResponseScale);
    const FVector PlanarRight(-Forward.Y, Forward.X, 0);
    const float LateralSpeed = FVector::DotProduct(Velocity, PlanarRight);
    // A turning radius describes the centre-of-mass path, so v/r uses ground
    // speed, including the small sideways component, rather than surge alone.
    const float SignedGroundSpeed = FMath::Sign(NextSpeed) * FMath::Sqrt(NextSpeed * NextSpeed + LateralSpeed * LateralSpeed);
    const float DesiredYawRate = bStationary ? 0.f : FMath::RadiansToDegrees(SignedGroundSpeed / Radius) * Rudder;
    YawRate = FMath::Lerp(YawRate, DesiredYawRate, ResponseAlpha(Dt, 2.f / ResponseScale));
    Heading = FRotator::NormalizeAxis(Heading + YawRate * Dt);
    const FVector OldForward = Forward;
    Forward = FRotator(0, Heading, 0).Vector();
    // Heading leads the velocity slightly as the hull develops lateral water force.
    const FVector PropelledVelocity = Velocity + OldForward * (NextSpeed - Speed);
    const double ForwardSpeed = FVector::DotProduct(PropelledVelocity, Forward);
    const FVector LateralVelocity = PropelledVelocity - Forward * ForwardSpeed;
    // TurnLoss already calibrates the longitudinal loss (24 kn at full helm).
    // Reusing ForwardSpeed here applied a second, uncalibrated yaw-projection loss.
    Velocity = Forward * NextSpeed + LateralVelocity * FMath::Exp(-Dt * ResponseScale / 2.5f);
    Velocity.Z = 0;
    if (bStationary) Velocity = FVector::ZeroVector;

    const FVector CurrentPosition = Ship->GetActorLocation();
    const FVector Extent = Ship->HullCollision->GetUnscaledBoxExtent();
    const float HalfLength = FMath::Max(1000.f, float(Extent.X * .7));
    const float HalfBeam = FMath::Max(300.f, float(Extent.Y * .8));
    const float SinkDepth = Ship->Damage ? Ship->Damage->SinkDepth : 0.f;
    const float WaterLevel = (Water.Bow + Water.Stern + Water.Port + Water.Starboard) * .25f - SinkDepth;
    HeaveVelocity += ((WaterLevel - CurrentPosition.Z) * 2.2f - HeaveVelocity * 2.8f) * Dt;

    const FRotator CurrentRotation = Ship->GetActorRotation();
    const float WavePitch = FMath::RadiansToDegrees(FMath::Atan2(Water.Bow - Water.Stern, 2.f * HalfLength));
    const float WaveRoll = -FMath::RadiansToDegrees(FMath::Atan2(Water.Starboard - Water.Port, 2.f * HalfBeam));
    const float TurnHeel = YawRate * SpeedKnots * .045f;
    const float FloodList = Ship->Damage ? Ship->Damage->ListAngle : 0.f;
    const FRotator NewRotation(
        FMath::Lerp(CurrentRotation.Pitch, WavePitch - (Sinking ? 5.f : 0.f), ResponseAlpha(Dt, 1.4f)),
        Heading,
        FMath::Lerp(CurrentRotation.Roll, WaveRoll - TurnHeel + FloodList, ResponseAlpha(Dt, 1.8f)));
    const FVector Destination = CurrentPosition + Velocity * Dt + FVector(0, 0, HeaveVelocity * Dt);
    FHitResult Collision;
    Ship->SetActorLocationAndRotation(Destination, NewRotation, true, &Collision);
    if (Collision.bBlockingHit)
    {
        // Remove only velocity entering the obstacle, preserving sliding along the coast.
        const double IntoObstacle = FVector::DotProduct(Velocity, Collision.Normal);
        if (IntoObstacle < 0.) Velocity -= Collision.Normal * IntoObstacle;
        Velocity *= .95f;
        if (Collision.Normal.Z > .5f && HeaveVelocity < 0.f) HeaveVelocity = 0.f;
    }
}

UShipDamageComponent::UShipDamageComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

void UShipDamageComponent::BeginPlay()
{
    Super::BeginPlay();
    if (const ANavalShip* Ship = Cast<ANavalShip>(GetOwner()))
    {
        if (Ship->Definition) Health = FMath::Max(1.f, Ship->Definition->MaxHealth);
    }
}

float UShipDamageComponent::Hit(float Damage, const FVector& WorldPoint)
{
    if (bSinking || !FMath::IsFinite(Damage) || Damage <= 0.f) return 0.f;
    const float Applied = FMath::Min(Health, Damage);
    Health -= Applied;
    ANavalShip* Ship = Cast<ANavalShip>(GetOwner());
    if (Ship)
    {
        Ship->LastDamage = Applied;
        Ship->LastHitTime = GetWorld()->GetTimeSeconds();
    }
    if (Health <= 0.f)
    {
        Health = 0.f;
        bSinking = true;
        const FVector LocalHit = GetOwner()->GetActorTransform().InverseTransformPosition(WorldPoint);
        ListAngle = LocalHit.Y < 0.f ? -1.f : 1.f;
        if (Ship && Ship->Motion) Ship->Motion->Gear = 0;
    }
    return Applied;
}

void UShipDamageComponent::TickComponent(float Dt, ELevelTick TickType, FActorComponentTickFunction* Function)
{
    Super::TickComponent(Dt, TickType, Function);
    if (!bSinking || !FMath::IsFinite(Dt) || Dt <= 0.f) return;
    Flooding = FMath::Clamp(Flooding + Dt / 35.f, 0.f, 1.f);
    SinkDepth += Dt * (25.f + 160.f * Flooding * Flooding);
    const float ListSign = ListAngle < 0.f ? -1.f : 1.f;
    ListAngle = ListSign * (1.f + 79.f * Flooding * Flooding);
    if (Flooding > .45f) GetOwner()->SetActorEnableCollision(false);
    if (SinkDepth > 10000.f) GetOwner()->Destroy();
}
