#include "ShipSystems.h"
#include "SeaEnvironment.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/World.h"

void ANavalPlayerController::ApplyControlMode()
{
    if (bBinocular) ViewPitch = SavedPitch;
    bShowMouseCursor = bTacticalMode;
    bGunAimRMB = false;
    bScopeAimLatched = false;
    bBinocularLatched = false;
    bBinocular = false;
    SightLookPoint.Reset();
    SightTrackedTarget.Reset();
    SuppressedSightTarget.Reset();
    SightVerticalGain = 1.f;
    bTacticalCenterHeld = false;
    if (bTacticalMode)
    {
        FInputModeGameAndUI Mode;
        Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
        Mode.SetHideCursorDuringCapture(false);
        SetInputMode(Mode);
        bBinocular = false;
        bBridge = false;
        bFreeLook = false;
        AimRestoreFrames = 0;
        ResetTacticalFocus();
    }
    else
    {
        SetInputMode(FInputModeGameOnly());
        int32 Width = 0, Height = 0;
        GetViewportSize(Width, Height);
        if (Width > 0 && Height > 0) SetMouseLocation(Width / 2, Height / 2);
        bPitchModifier = false;
        bNavigationActive = false;
        bNavigationBraking = false;
    }
    TacticalYawInput = 0.f;
    TacticalForwardInput = TacticalRightInput = 0.f;
    if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn()))
    {
        if (!bTacticalMode && Ship->CameraArm->IsUsingAbsoluteLocation())
        {
            Ship->CameraArm->SetAbsolute(false, true, false);
            Ship->CameraArm->SetRelativeLocation(FVector::ZeroVector);
        }
        UShipFireControlComponent* Fire = Ship->ActiveFireControl();
        Fire->bFiring = false;
        Fire->CancelPendingFire();
        Fire->bAimEnabled = bTacticalMode && bTacticalAimSet;
        Ship->Motion->SetRudder(0.f);
        Ship->Motion->LockedRudder = 0.f;
    }
}

void ANavalPlayerController::ToggleControlMode()
{
    bTacticalMode = !bTacticalMode;
    ApplyControlMode();
}

void ANavalPlayerController::PitchModifierStart() { bPitchModifier = true; }
void ANavalPlayerController::PitchModifierEnd() { bPitchModifier = false; }

void ANavalPlayerController::TacticalGearUp()
{
    if (bTacticalMode) if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn())) Ship->Motion->ChangeGear(1);
}
void ANavalPlayerController::TacticalGearDown()
{
    if (bTacticalMode) if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn())) Ship->Motion->ChangeGear(-1);
}
void ANavalPlayerController::TacticalFire()
{
    if (bTacticalMode && bTacticalAimSet)
        if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn())) Ship->ActiveFireControl()->RequestFire(true, true);
}
void ANavalPlayerController::TacticalCameraYaw(float Value)
{
    TacticalYawInput = bTacticalMode ? FMath::Clamp(Value, -1.f, 1.f) : 0.f;
}
void ANavalPlayerController::TacticalPanForward(float Value)
{
    TacticalForwardInput = bTacticalMode ? FMath::Clamp(Value, -1.f, 1.f) : 0.f;
}
void ANavalPlayerController::TacticalPanRight(float Value)
{
    TacticalRightInput = bTacticalMode ? FMath::Clamp(Value, -1.f, 1.f) : 0.f;
}
void ANavalPlayerController::TacticalCenter()
{
    if (!bTacticalMode) return;
    bTacticalCenterHeld = true;
    ResetTacticalFocus();
}

void ANavalPlayerController::TacticalCenterEnd()
{
    bTacticalCenterHeld = false;
}

void ANavalPlayerController::ResetTacticalFocus()
{
    bTacticalFollowing = true;
    TacticalPan = FVector::ZeroVector;
    int32 Width = 0, Height = 0;
    GetViewportSize(Width, Height);
    if (Width > 0 && Height > 0) SetMouseLocation(Width / 2, Height / 2);
}
void ANavalPlayerController::GunAimStart()
{
    if (bTacticalMode) return;
    bGunAimRMB = true;
    SightVerticalGain = 1.f;
    if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn()))
    {
        if (!bBinocular && Ship->Definition)
            CaptureMainSight(*Ship, Ship->Camera->GetComponentLocation(), Ship->Camera->GetForwardVector());
        Ship->ActiveFireControl()->bAimEnabled = true;
    }
}
void ANavalPlayerController::GunAimEnd()
{
    if (bTacticalMode) return;
    bGunAimRMB = false;
    if (!bBinocular) SightLookPoint.Reset();
    if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn())) Ship->ActiveFireControl()->bAimEnabled = bScopeAimLatched;
}
void ANavalPlayerController::ScopeAimStart()
{
    if (bTacticalMode) return;
    bScopeAimLatched = !bScopeAimLatched;
    UpdateScopeMode();
    if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn()))
        Ship->ActiveFireControl()->bAimEnabled = bGunAimRMB || bScopeAimLatched;
}

bool ANavalPlayerController::CursorWorldPoint(FVector& Point, ANavalShip*& HitShip) const
{
    HitShip = nullptr;
    if (CursorOverControlHelp()) return false;
    float X = 0.f, Y = 0.f;
    FVector Origin, Direction;
    if (!GetMousePosition(X, Y) || !DeprojectScreenPositionToWorld(X, Y, Origin, Direction)
        || Direction.Z >= -.01f) return false;
    const double Travel = -Origin.Z / Direction.Z;
    if (Travel <= 0. || Travel > 2000000.) return false;
    Point = Origin + Direction * Travel;
    const double Sea = ASeaEnvironment::WaterHeight(Point, GetWorld()->GetTimeSeconds());
    Point = Origin + Direction * ((Sea - Origin.Z) / Direction.Z);
    Point.Z = Sea;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(TacticalCursor), true, GetPawn());
    FHitResult Hit;
    if (GetWorld()->LineTraceSingleByChannel(Hit, Origin, Point, ECC_Visibility, Query))
    {
        Point = Hit.ImpactPoint;
        HitShip = Cast<ANavalShip>(Hit.GetActor());
    }
    return !Point.ContainsNaN();
}

void ANavalPlayerController::TacticalNavigate()
{
    if (!bTacticalMode) return;
    FVector Point;
    ANavalShip* HitShip;
    if (!CursorWorldPoint(Point, HitShip) || HitShip) return;
    // A direct heading order cannot route around an island.
    if (Point.Z > ASeaEnvironment::WaterHeight(Point, GetWorld()->GetTimeSeconds()) + 250.f) return;
    ANavalShip* Ship = Cast<ANavalShip>(GetPawn());
    if (!Ship || Ship->Damage->bSinking) return;
    NavigationPoint = Point;
    bNavigationActive = true;
    bNavigationBraking = false;
    Ship->Motion->SetRudder(0.f);
    Ship->Motion->LockedRudder = 0.f;
    if (Ship->Motion->Gear <= 0) Ship->Motion->Gear = 2;
}

void ANavalPlayerController::TacticalAim()
{
    if (!bTacticalMode) return;
    if (CursorOverControlHelp(true))
    {
        ToggleControlHelp();
        return;
    }
    FVector Point;
    ANavalShip* HitShip;
    if (!CursorWorldPoint(Point, HitShip)) return;
    ANavalShip* Ship = Cast<ANavalShip>(GetPawn());
    if (!Ship || !Ship->Definition) return;
    UShipFireControlComponent* Fire = Ship->ActiveFireControl();
    const UShipDefinition& Battery = Fire->GetBattery();
    const FVector Offset = Point - Ship->GetActorLocation();
    // A point at the centre-based limit can lie beyond an aft gun's muzzle.
    const double MaxRange = FMath::Max(1000.,
        Battery.MaxRangeMeters * Battery.WorldCentimetersPerMeter
        - Ship->HullCollision->GetUnscaledBoxExtent().X - 2000.);
    if (Offset.Size2D() > MaxRange)
    {
        Point = Ship->GetActorLocation() + Offset * (MaxRange / Offset.Size2D());
        Point.Z = ASeaEnvironment::WaterHeight(Point, GetWorld()->GetTimeSeconds());
    }
    LockedTarget = HitShip && HitShip->bEnemy ? HitShip : nullptr;
    Fire->CancelPendingFire();
    TacticalAimPoint = Point;
    bTacticalAimSet = true;
    AimPoint = Point;
    Fire->AimPoint = Point;
    Fire->bAimEnabled = true;
}

void ANavalPlayerController::UpdateNavigation(float Dt, ANavalShip& Ship)
{
    if (!bNavigationActive || Ship.Damage->bSinking) return;
    const FVector ToGoal = NavigationPoint - Ship.GetActorLocation();
    const double Distance = ToGoal.Size2D();
    const double Speed = Ship.Motion->Velocity.Size2D();
    const double StopDistance = Speed * Ship.Definition->BrakingResponse
        / FMath::Max(.1f, Ship.Motion->HandlingResponseScale) + 4500.;
    if (Distance < StopDistance) bNavigationBraking = true;
    if (bNavigationBraking)
    {
        Ship.Motion->Gear = 0;
        Ship.Motion->SetRudder(0.f);
        if (Speed < 80. || Distance < 2500.) bNavigationActive = false;
        return;
    }
    const float Error = FMath::FindDeltaAngleDegrees(Ship.GetActorRotation().Yaw, ToGoal.Rotation().Yaw);
    const float OrderedHelm = FMath::Clamp(Error / 22.f - Ship.Motion->YawRate * .22f, -1.f, 1.f);
    Ship.Motion->SetRudder(FMath::Abs(Error) < 1.5f ? 0.f : OrderedHelm);
}

void ANavalPlayerController::UpdateTacticalCamera(float Dt, ANavalShip& Ship)
{
    if (!bTacticalCameraInitialized)
    {
        bTacticalCameraInitialized = true;
        TacticalYaw = FRotator::NormalizeAxis(Ship.GetActorRotation().Yaw + 28.);
        const FRotator OpeningBearing(0., TacticalYaw, 0.);
        TacticalPan = OpeningBearing.RotateVector(FVector(1100., -700., 0.));
        Ship.CameraArm->TargetArmLength = TacticalDistance;
    }
    TacticalYaw = FRotator::NormalizeAxis(TacticalYaw + TacticalYawInput * 90.f * FMath::Min(Dt, .1f));
    int Width = 0, Height = 0;
    GetViewportSize(Width, Height);
    float X = 0.f, Y = 0.f;
    float Horizontal = 0.f, Vertical = 0.f;
    if (Width > 0 && Height > 0 && GetMousePosition(X, Y) &&
        !ANavalTrialHUD::ControlHelpBounds(Height, true, bControlHelpExpanded).IsInside(FVector2D(X, Y)))
    {
        constexpr float Edge = 28.f;
        Horizontal = X < Edge ? -1.f : X > Width - Edge ? 1.f : 0.f;
        Vertical = Y < Edge ? 1.f : Y > Height - Edge ? -1.f : 0.f;
    }
    const FRotator FlatView(0, TacticalYaw, 0);
    const FVector Pan = (FlatView.RotateVector(FVector::RightVector) * (Horizontal + TacticalRightInput)
        + FlatView.Vector() * (Vertical + TacticalForwardInput)).GetClampedToMaxSize(1.f);
    const FVector PanDelta = Pan * (TacticalDistance * .7f) * FMath::Min(Dt, .1f);
    if (!PanDelta.IsNearlyZero() && bTacticalFollowing && !bTacticalCenterHeld)
    {
        TacticalWorldFocus = Ship.GetActorLocation() + TacticalPan;
        bTacticalFollowing = false;
    }
    if (bTacticalFollowing) TacticalPan += PanDelta;
    else TacticalWorldFocus += PanDelta;
    Ship.CameraArm->TargetArmLength = FMath::FInterpTo(Ship.CameraArm->TargetArmLength, TacticalDistance, Dt, 5.f);
    if (Ship.CameraArm->IsUsingAbsoluteLocation() == bTacticalFollowing)
        Ship.CameraArm->SetAbsolute(!bTacticalFollowing, true, false);
    if (bTacticalFollowing) Ship.CameraArm->SetRelativeLocation(FVector::ZeroVector);
    else Ship.CameraArm->SetWorldLocation(TacticalWorldFocus);
    Ship.CameraArm->SetWorldRotation(FRotator(TacticalPitch, TacticalYaw, 0));
    Ship.CameraArm->TargetOffset = bTacticalFollowing ? TacticalPan : FVector::ZeroVector;
    Ship.HullVisual->SetOwnerNoSee(false);
    for (UStaticMeshComponent* Detail : Ship.DetailMeshes)
        if (Detail) Detail->SetOwnerNoSee(false);
    Ship.Camera->SetFieldOfView(FMath::FInterpTo(Ship.Camera->FieldOfView, 75.f, Dt, 10.f));
    if (!IsValid(LockedTarget) || LockedTarget->Damage->bSinking) LockedTarget = nullptr;
    UpdateNavigation(Dt, Ship);
    if (bTacticalAimSet)
    {
        AimPoint = TacticalAimPoint;
        Ship.ActiveFireControl()->AimPoint = TacticalAimPoint;
    }
}
