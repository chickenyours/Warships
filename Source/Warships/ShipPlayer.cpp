#include "ShipSystems.h"
#include "SeaEnvironment.h"
#include "SeaFeedback.h"
#include "SpectralOceanComponent.h"
#include "NavalInputChecks.h"
#include "NavalGameplayConfig.h"
#include "Camera/CameraComponent.h"
#include "Camera/CameraActor.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/SpringArmComponent.h"
#include "GameFramework/WorldSettings.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/AudioComponent.h"
#include "Components/InputComponent.h"
#include "Sound/SoundBase.h"
#include "EngineUtils.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "TimerManager.h"
#include "UnrealClient.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "CoreGlobals.h"
#include "InputCoreTypes.h"
#if WITH_EDITOR
#include "ShaderCompiler.h"
#endif

ANavalShip::ANavalShip()
{
    PrimaryActorTick.bCanEverTick = true;
    HullCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("HullCollision"));
    RootComponent = HullCollision;
    HullCollision->SetBoxExtent(FVector(12000, 1500, 650));
    HullCollision->SetCollisionProfileName(TEXT("BlockAllDynamic"));
    HullCollision->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
    HullVisual = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("HullVisual"));
    HullVisual->SetupAttachment(RootComponent);
    HullVisual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Motion = CreateDefaultSubobject<UShipMotionComponent>(TEXT("Motion"));
    FireControl = CreateDefaultSubobject<UShipFireControlComponent>(TEXT("FireControl"));
    SecondaryFireControl = CreateDefaultSubobject<UShipFireControlComponent>(TEXT("SecondaryFireControl"));
    SecondaryFireControl->bSecondary = true;
    Damage = CreateDefaultSubobject<UShipDamageComponent>(TEXT("Damage"));
    CameraArm = CreateDefaultSubobject<USpringArmComponent>(TEXT("CameraArm"));
    CameraArm->SetupAttachment(RootComponent);
    CameraArm->SetUsingAbsoluteRotation(true);
    CameraArm->TargetArmLength = 90000.f;
    CameraArm->bDoCollisionTest = false;
    CameraArm->SetRelativeLocation(FVector(0, 0, 2200));
    Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
    Camera->SetupAttachment(CameraArm);
    Camera->FieldOfView = 75.f;
    EngineAudio = CreateDefaultSubobject<UAudioComponent>(TEXT("EngineAudio"));
    EngineAudio->SetupAttachment(RootComponent);
    EngineAudio->bAutoActivate = false;
}

void ANavalShip::BeginPlay()
{
    Super::BeginPlay();
    if (!Definition) Definition = LoadObject<UShipDefinition>(nullptr, TEXT("/Game/Naval/DA_Gneisenau.DA_Gneisenau"));
    if (Definition) Definition = DuplicateObject<UShipDefinition>(Definition, this);
    if (!Definition)
    {
        Definition = NewObject<UShipDefinition>(this);
        for (int Index = 0; Index < 3; ++Index)
        {
            FNavalMount Mount;
            Mount.Position = FVector(Index == 0 ? 6700 : Index == 1 ? 3800 : -7100, 0, Index == 1 ? 1400 : 900);
            Mount.RestYaw = Index == 2 ? 180.f : 0.f;
            Definition->Mounts.Add(Mount);
        }
    }
    FNavalGameplayConfig::Apply(*Definition);
    if (UShipDefinition* Source = LoadObject<UShipDefinition>(nullptr,
        TEXT("/Game/Naval/Secondary/DA_SourceSecondary.DA_SourceSecondary")); Source && !Source->Mounts.IsEmpty())
    {
        SecondaryDefinition = DuplicateObject<UShipDefinition>(Source, this);
        SecondaryDefinition->WorldCentimetersPerMeter = Definition->WorldCentimetersPerMeter;
        SecondaryDefinition->DispersionAngleDegrees = 2.2f;
        FNavalGameplayConfig::Apply(*SecondaryDefinition, true);
        if (SecondaryDefinition->HullMesh) Definition->HullMesh = SecondaryDefinition->HullMesh;
    }
    if (Definition->HullMesh) HullVisual->SetStaticMesh(Definition->HullMesh);
    else
    {
        HullVisual->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
        HullVisual->SetRelativeScale3D(FVector(220, 28, 11));
        HullVisual->SetMaterial(0, LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Naval/M_Steel.M_Steel")));
    }
    Damage->Health = Definition->MaxHealth;
    Motion->bStationary = bEnemy && PatrolNumber == 0;
    if (PatrolNumber > 0) Motion->Gear = 3;
    FireControl->BuildMounts();
    FireControl->AimPoint = GetActorLocation() + GetActorForwardVector() * 200000.;
    if (SecondaryDefinition)
    {
        SecondaryFireControl->BuildMounts();
        SecondaryFireControl->AimPoint = FireControl->AimPoint;
    }
    if (!bEnemy)
    {
        EngineAudio->SetSound(LoadObject<USoundBase>(nullptr, TEXT("/Game/Naval/Audio/engine.engine")));
        EngineAudio->SetVolumeMultiplier(.25f);
        EngineAudio->Play();
    }
}

void ANavalShip::Tick(float Dt)
{
    Super::Tick(Dt);
    if (PatrolNumber > 0 && !Damage->bSinking) SteerPatrol();
    const float Speed = FMath::Abs(Motion->GetSpeedKnots());
    EngineAudio->SetPitchMultiplier(.65f + Speed / 45.f);
    EngineAudio->SetVolumeMultiplier(.12f + Speed / 70.f);
}

void ANavalShip::SteerPatrol()
{
    // Follow the island's radial tangent, correcting cross-track error by
    // steering back to the assigned ring through the normal helm simulation.
    const FVector Radial = GetActorLocation().GetSafeNormal2D();
    const double ErrorCm = GetActorLocation().Size2D() - PatrolRadius;
    const FVector Tangent(-Radial.Y, Radial.X, 0.);
    const FVector Course = Tangent - Radial * FMath::Clamp(ErrorCm / 36000., -.9, .9);
    const double HeadingError = FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw, Course.Rotation().Yaw);
    const double FeedForward = Definition->TurningRadiusMeters * Definition->WorldCentimetersPerMeter
        / (FMath::Max(.1f, Motion->HandlingResponseScale) * PatrolRadius);
    const double TurnRate = FMath::RadiansToDegrees(Motion->Velocity.Size2D() / PatrolRadius);
    Motion->SetRudder(FMath::Clamp(FeedForward + HeadingError / 32. - (Motion->YawRate - TurnRate) * .06, -1., 1.));
}

FVector ANavalShip::GetVelocity() const { return Motion->Velocity; }

void ANavalPlayerController::BeginPlay()
{
    Super::BeginPlay();
    if (FParse::Param(FCommandLine::Get(), TEXT("NavalInputTest"))) bTacticalMode = false;
    ApplyControlMode();
}

void ANavalPlayerController::SetupInputComponent()
{
    Super::SetupInputComponent();
    InputComponent->BindAction(TEXT("GearUp"), IE_Pressed, this, &ANavalPlayerController::GearUp);
    InputComponent->BindAction(TEXT("GearDown"), IE_Pressed, this, &ANavalPlayerController::GearDown);
    InputComponent->BindAction(TEXT("LockPort"), IE_Pressed, this, &ANavalPlayerController::LockPort);
    InputComponent->BindAction(TEXT("LockStarboard"), IE_Pressed, this, &ANavalPlayerController::LockStarboard);
    InputComponent->BindAction(TEXT("Fire"), IE_Pressed, this, &ANavalPlayerController::FireStart);
    InputComponent->BindAction(TEXT("Fire"), IE_Released, this, &ANavalPlayerController::FireEnd);
    InputComponent->BindAction(TEXT("Binocular"), IE_Pressed, this, &ANavalPlayerController::ToggleBinocular);
    InputComponent->BindAction(TEXT("GunAimHold"), IE_Pressed, this, &ANavalPlayerController::GunAimStart);
    InputComponent->BindAction(TEXT("GunAimHold"), IE_Released, this, &ANavalPlayerController::GunAimEnd);
    InputComponent->BindAction(TEXT("ScopeAimToggle"), IE_Pressed, this, &ANavalPlayerController::ScopeAimStart);
    InputComponent->BindAction(TEXT("Bridge"), IE_Pressed, this, &ANavalPlayerController::ToggleBridge);
    InputComponent->BindAction(TEXT("Target"), IE_Pressed, this, &ANavalPlayerController::SelectTarget);
    InputComponent->BindAction(TEXT("Reset"), IE_Pressed, this, &ANavalPlayerController::ResetTrial);
    InputComponent->BindAction(TEXT("Quit"), IE_Pressed, this, &ANavalPlayerController::QuitTrial);
    InputComponent->BindAxis(TEXT("Rudder"), this, &ANavalPlayerController::Rudder);
    InputComponent->BindAxis(TEXT("MouseX"), this, &ANavalPlayerController::MouseX);
    InputComponent->BindAxis(TEXT("MouseY"), this, &ANavalPlayerController::MouseY);
    InputComponent->BindAxis(TEXT("Zoom"), this, &ANavalPlayerController::Zoom);
    InputComponent->BindAxis(TEXT("TacticalCameraYaw"), this, &ANavalPlayerController::TacticalCameraYaw);
    InputComponent->BindAxis(TEXT("TacticalPanForward"), this, &ANavalPlayerController::TacticalPanForward);
    InputComponent->BindAxis(TEXT("TacticalPanRight"), this, &ANavalPlayerController::TacticalPanRight);
    InputComponent->BindAction(TEXT("ControlMode"), IE_Pressed, this, &ANavalPlayerController::ToggleControlMode);
    InputComponent->BindAction(TEXT("TacticalCenter"), IE_Pressed, this, &ANavalPlayerController::TacticalCenter);
    InputComponent->BindAction(TEXT("TacticalCenter"), IE_Released, this, &ANavalPlayerController::TacticalCenterEnd);
    InputComponent->BindAction(TEXT("TacticalGearUp"), IE_Pressed, this, &ANavalPlayerController::TacticalGearUp);
    InputComponent->BindAction(TEXT("TacticalGearDown"), IE_Pressed, this, &ANavalPlayerController::TacticalGearDown);
    InputComponent->BindAction(TEXT("TacticalFire"), IE_Pressed, this, &ANavalPlayerController::TacticalFire);
    InputComponent->BindAction(TEXT("TacticalNavigate"), IE_Pressed, this, &ANavalPlayerController::TacticalNavigate);
    InputComponent->BindAction(TEXT("TacticalAim"), IE_Pressed, this, &ANavalPlayerController::TacticalAim);
    InputComponent->BindAction(TEXT("PitchModifier"), IE_Pressed, this, &ANavalPlayerController::PitchModifierStart);
    InputComponent->BindAction(TEXT("PitchModifier"), IE_Released, this, &ANavalPlayerController::PitchModifierEnd);
    InputComponent->BindKey(EKeys::H, IE_Pressed, this, &ANavalPlayerController::ToggleControlHelp);
    InputComponent->BindKey(EKeys::One, IE_Pressed, this, &ANavalPlayerController::SelectMainBattery);
    InputComponent->BindKey(EKeys::Two, IE_Pressed, this, &ANavalPlayerController::SelectSecondaryBattery);
}

void ANavalPlayerController::SelectMainBattery() { SelectBattery(false); }
void ANavalPlayerController::SelectSecondaryBattery() { SelectBattery(true); }

void ANavalPlayerController::SelectBattery(bool bSecondary)
{
    ANavalShip* Ship = Cast<ANavalShip>(GetPawn());
    if (!Ship || Ship->bSecondarySelected == bSecondary || (bSecondary && !Ship->SecondaryDefinition)) return;
    UShipFireControlComponent* Previous = Ship->ActiveFireControl();
    const bool bAiming = Previous->bAimEnabled;
    Previous->bAimEnabled = Previous->bFiring = false;
    Previous->CancelPendingFire();
    Ship->bSecondarySelected = bSecondary;
    UShipFireControlComponent* Selected = Ship->ActiveFireControl();
    Selected->AimPoint = Previous->AimPoint;
    Selected->bAimEnabled = bAiming;
    if (!LockedTarget) SightLookPoint.Reset();
    AimRestoreFrames = 0;
    LastFirePressTime = -10.;
}

void ANavalPlayerController::ToggleControlHelp()
{
    bControlHelpExpanded = !bControlHelpExpanded;
}

bool ANavalPlayerController::CursorOverControlHelp(bool bHeaderOnly) const
{
    float X = 0.f, Y = 0.f;
    if (!GetMousePosition(X, Y)) return false;
    int32 Width = 0, Height = 0;
    GetViewportSize(Width, Height);
    return Height > 0 && ANavalTrialHUD::ControlHelpBounds(Height, bTacticalMode, bControlHelpExpanded && !bHeaderOnly)
        .IsInside(FVector2D(X, Y));
}

void ANavalPlayerController::GearUp() { if (!bTacticalMode) if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn())) Ship->Motion->ChangeGear(1); }
void ANavalPlayerController::GearDown() { if (!bTacticalMode) if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn())) Ship->Motion->ChangeGear(-1); }
void ANavalPlayerController::Rudder(float Value)
{
    if (bTacticalMode) return;
    if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn()))
    {
        Ship->Motion->SetRudder(Value);
    }
}
void ANavalPlayerController::LockPort() { if (!bTacticalMode) if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn())) Ship->Motion->LockRudder(-1); }
void ANavalPlayerController::LockStarboard() { if (!bTacticalMode) if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn())) Ship->Motion->LockRudder(1); }
float ANavalPlayerController::GetScopeMagnification() const
{
    // Observed snake_tail camera zoom states; UE horizontal-FOV conversion is ours.
    static const float Magnifications[] = {2.f, 3.5f, 6.f, 12.f};
    return Magnifications[FMath::Clamp(ScopeZoomIndex, 0, 3)];
}

void ANavalPlayerController::MouseX(float Value)
{
    if (bTacticalMode || FMath::IsNearlyZero(Value)) return;
    SightLookPoint.Reset();
    const ANavalShip* Ship = Cast<ANavalShip>(GetPawn());
    const float Fov = Ship ? Ship->Camera->FieldOfView : 75.f;
    const float OpticalScale = FMath::Tan(FMath::DegreesToRadians(Fov * .5f)) / FMath::Tan(FMath::DegreesToRadians(37.5f));
    // Preserve the previous 75-degree navigation gain: .16 * (75 * .011110).
    // Engine FOV scaling is disabled so scope input is scaled exactly once.
    ViewYaw = FRotator::NormalizeAxis(ViewYaw + Value * .13332f * OpticalScale);
}

void ANavalPlayerController::MouseY(float Value)
{
    if (bTacticalMode || FMath::IsNearlyZero(Value)) return;
    SightLookPoint.Reset();
    const ANavalShip* Ship = Cast<ANavalShip>(GetPawn());
    const float Fov = Ship ? Ship->Camera->FieldOfView : 75.f;
    const float OpticalScale = FMath::Tan(FMath::DegreesToRadians(Fov * .5f)) / FMath::Tan(FMath::DegreesToRadians(37.5f));
    float Precision = (bBinocular || (bGunAimRMB && !bBridge)) && !bFreeLook ? SightVerticalGain : 1.f;
    // A deliberate upward drag moves through distant ranges faster, while
    // the low-speed gain still controls small corrections at the horizon.
    if (Value > 0.f && Precision < 1.f)
        Precision = FMath::Lerp(Precision, FMath::Sqrt(Precision), FMath::SmoothStep(.45f, 7.f, Value));
    ViewPitch = FMath::Clamp(ViewPitch + Value * .09999f * OpticalScale * Precision,
        bBinocular || bGunAimRMB ? -87.f : -78.f, bBinocular ? 15.f : 8.f);
}

void ANavalPlayerController::Zoom(float Value)
{
    if (FMath::IsNearlyZero(Value)) return;
    if (bTacticalMode)
    {
        if (bPitchModifier) TacticalPitch = FMath::Clamp(TacticalPitch - Value * 4.f, -80.f, -25.f);
        else TacticalDistance = FMath::Clamp(TacticalDistance - Value * TacticalDistance * .12f, 30000.f, NavalTrial::TacticalZoomLimitCm);
        return;
    }
    if (bBinocular) ScopeZoomIndex = FMath::Clamp(ScopeZoomIndex + (Value > 0.f ? 1 : -1), 0, 3);
    else CameraDistance = FMath::Clamp(CameraDistance - Value * 3500.f, 22000.f, 100000.f);
}

void ANavalPlayerController::FireStart()
{
    if (bTacticalMode) return;
    if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn()))
    {
        const double Now = GetWorld()->GetTimeSeconds();
        Ship->ActiveFireControl()->RequestFire(Now - LastFirePressTime <= .28);
        Ship->ActiveFireControl()->bFiring = true;
        LastFirePressTime = Now;
    }
}
void ANavalPlayerController::FireEnd() { if (!bTacticalMode) if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn())) Ship->ActiveFireControl()->bFiring = false; }
void ANavalPlayerController::ToggleBridge()
{
    if (bTacticalMode) return;
    bBridge = !bBridge;
    bScopeAimLatched = bBinocularLatched = bBinocular = false;
    SightLookPoint.Reset();
    ViewPitch = bBridge ? -2.f : -40.f;
    if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn())) Ship->ActiveFireControl()->bAimEnabled = bGunAimRMB;
}
void ANavalPlayerController::FreeLookStart()
{
    if (bTacticalMode) return;
    AimRestoreFrames = 0;
    SightLookPoint.Reset();
    bFreeLook = true;
    HeldAimYaw = ViewYaw;
    HeldAimPitch = ViewPitch;
    if (const ANavalShip* Ship = Cast<ANavalShip>(GetPawn()))
    {
        HeldTrackingPosition = IsValid(LockedTarget) ? LockedTarget->GetActorLocation() : Ship->GetActorLocation();
        HeldTrackingYaw = IsValid(LockedTarget) ? (HeldTrackingPosition - Ship->GetActorLocation()).Rotation().Yaw : Ship->GetActorRotation().Yaw;
        HeldTrackingTarget = LockedTarget.Get();
    }
}
void ANavalPlayerController::FreeLookEnd()
{
    if (bTacticalMode) return;
    bFreeLook = false;
    ViewYaw = HeldAimYaw;
    ViewPitch = HeldAimPitch;
    if (const ANavalShip* Ship = Cast<ANavalShip>(GetPawn()))
    {
        RestoredAimPoint = Ship->ActiveFireControl()->AimPoint;
        if (bBinocular || bGunAimRMB) SightLookPoint = RestoredAimPoint;
        // Keep the fire-control point while the spring-arm socket catches up in
        // PostPhysics; restoring only the old pitch changes range after sailing.
        AimRestoreFrames = 2;
    }
}
void ANavalPlayerController::ResetTrial() { UGameplayStatics::OpenLevel(this, TEXT("Archipelago")); }
void ANavalPlayerController::QuitTrial() { UKismetSystemLibrary::QuitGame(this, this, EQuitPreference::Quit, false); }

void ANavalPlayerController::ToggleBinocular()
{
    if (bTacticalMode) return;
    bBinocularLatched = !bBinocularLatched;
    UpdateScopeMode();
}

void ANavalPlayerController::CaptureMainSight(const ANavalShip& Ship, const FVector& Origin,
    const FVector& Direction)
{
    const UShipDefinition& Battery = Ship.ActiveFireControl()->GetBattery();
    const double MaxRange = Battery.MaxRangeMeters * Battery.WorldCentimetersPerMeter;
    // A camera on a long boom can sit behind the ship by almost a kilometre.
    const double Reach = MaxRange + FVector::Dist2D(Origin, Ship.GetActorLocation());
    // Use mean sea level for the sight range so small wave-height changes
    // cannot push a shallow sight ray tens of metres along the water.
    const double Distance = Direction.Z < -.0001 ? FMath::Clamp(-Origin.Z / Direction.Z, 0., Reach) : Reach;
    FVector Point = Origin + Direction * Distance;
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(NavalSight), true, &Ship);
    FHitResult Hit;
    if (GetWorld()->LineTraceSingleByChannel(Hit, Origin, Point, ECC_Visibility, Query))
    {
        SightLookPoint = Hit.ImpactPoint;
        ANavalShip* Target = Cast<ANavalShip>(Hit.GetActor());
        if (Target != SuppressedSightTarget.Get())
        {
            SuppressedSightTarget.Reset();
            if (!LockedTarget && Target && Target->bEnemy && !Target->Damage->bSinking)
                LockedTarget = Target;
        }
        return;
    }

    SuppressedSightTarget.Reset();
    const FVector ShipOrigin = Ship.GetActorLocation();
    const FVector Offset = Point - ShipOrigin;
    if (Offset.Size2D() > MaxRange)
        Point = ShipOrigin + Offset * (MaxRange / Offset.Size2D());
    Point.Z = 0.;
    SightLookPoint = Point;
}

void ANavalPlayerController::UpdateScopeMode()
{
    const bool bWasScope = bBinocular;
    bBinocular = bScopeAimLatched || bBinocularLatched;
    if (bBinocular == bWasScope) return;
    SightVerticalGain = 1.f;
    if (bBinocular)
    {
        SavedPitch = ViewPitch;
        if (const ANavalShip* Ship = Cast<ANavalShip>(GetPawn()); Ship && Ship->Definition && !SightLookPoint.IsSet())
        {
            CaptureMainSight(*Ship, Ship->Camera->GetComponentLocation(), Ship->Camera->GetForwardVector());
        }
        bBridge = false;
        AimRestoreFrames = 0;
    }
    else if (!bGunAimRMB)
    {
        SightLookPoint.Reset();
        ViewPitch = SavedPitch;
    }
}

void ANavalPlayerController::AlignMainView(const ANavalShip& Ship, const FVector& Point, bool bRestoreHeldPoint)
{
    const FVector ArmOrigin = Ship.CameraArm->GetComponentLocation();
    const FVector ToPoint = Point - ArmOrigin;
    const bool bForwardOffset = !bBinocular && !bBridge;
    if (bRestoreHeldPoint && bForwardOffset)
    {
        const double PitchLimit = ToPoint.Z <= 0. ? 78. : 8.;
        const double MinimumHorizontal = FMath::Abs(ToPoint.Z) / FMath::Tan(FMath::DegreesToRadians(PitchLimit)) + 1.;
        const double MaximumArm = FMath::Max(0., (ToPoint.Size2D() - MinimumHorizontal) / .28);
        if (Ship.CameraArm->TargetArmLength > MaximumArm)
        {
            Ship.CameraArm->TargetArmLength = MaximumArm;
            CameraDistance = FMath::Min(CameraDistance, float(MaximumArm));
        }
    }
    FRotator View = ToPoint.Rotation();
    for (int Pass = 0; Pass < 2; ++Pass)
    {
        const FVector FocusOffset = bForwardOffset
            ? FRotator(0, View.Yaw, 0).Vector() * Ship.CameraArm->TargetArmLength * .28 : FVector::ZeroVector;
        View = (ToPoint - FocusOffset - View.RotateVector(Ship.CameraArm->SocketOffset)).Rotation();
    }
    ViewYaw = View.Yaw;
    ViewPitch = FMath::Clamp(View.Pitch, bBinocular || bGunAimRMB ? -89.5 : -78., bBinocular ? 25. : 8.);
}

void ANavalPlayerController::SelectTarget()
{
    if (bTacticalMode) return;
    ANavalShip* Best = nullptr;
    int Width = 0, Height = 0;
    GetViewportSize(Width, Height);
    float BestDistance = Height * .32f;
    for (TActorIterator<ANavalShip> It(GetWorld()); It; ++It)
    {
        if (!It->bEnemy || It->Damage->bSinking) continue;
        FVector2D Screen;
        if (ProjectWorldLocationToScreen(It->GetActorLocation(), Screen))
        {
            const float Distance = FVector2D::Distance(Screen, FVector2D(Width * .5, Height * .5));
            if (Distance < BestDistance) { BestDistance = Distance; Best = *It; }
        }
    }
    if (LockedTarget && (!Best || Best == LockedTarget))
    {
        SuppressedSightTarget = LockedTarget.Get();
        LockedTarget = nullptr;
    }
    else
    {
        SuppressedSightTarget.Reset();
        LockedTarget = Best;
    }
}

void ANavalPlayerController::PlayerTick(float Dt)
{
    Super::PlayerTick(Dt);
    ANavalShip* Ship = Cast<ANavalShip>(GetPawn());
    if (!Ship || !Ship->Definition) return;
    if (bTacticalMode) { UpdateTacticalCamera(Dt, *Ship); return; }
    UShipFireControlComponent* Fire = Ship->ActiveFireControl();
    const UShipDefinition& Battery = Fire->GetBattery();
    if (!IsValid(LockedTarget) || LockedTarget->Damage->bSinking) LockedTarget = nullptr;
    const bool bSightView = bBinocular || bGunAimRMB;
    if (bSightView && !bFreeLook)
    {
        if (!SightLookPoint.IsSet())
        {
            // Re-anchor on manual mouse input using the current boom geometry.
            const FRotator InputView(ViewPitch, ViewYaw, 0);
            const FVector Origin = Ship->CameraArm->GetComponentLocation() + Ship->CameraArm->TargetOffset
                + InputView.RotateVector(Ship->CameraArm->SocketOffset)
                - InputView.Vector() * Ship->CameraArm->TargetArmLength;
            CaptureMainSight(*Ship, Origin, InputView.Vector());
        }
        else if (LockedTarget && SightTrackedTarget.Get() == LockedTarget.Get())
        {
            FVector Movement = LockedTarget->GetActorLocation() - LastSightTargetPosition;
            Movement.Z = 0.; // Keep the reticle steady over the target's wave motion.
            SightLookPoint.GetValue() += Movement;
            if (AimRestoreFrames > 0) RestoredAimPoint += Movement;
        }
        SightTrackedTarget = LockedTarget.Get();
        if (LockedTarget) LastSightTargetPosition = LockedTarget->GetActorLocation();
    }
    else SightTrackedTarget.Reset();
    Ship->CameraArm->TargetArmLength = FMath::FInterpTo(Ship->CameraArm->TargetArmLength,
        bBinocular || bBridge ? 0.f : CameraDistance, Dt, 8.f);
    const double SightRange = SightLookPoint.IsSet()
        ? FVector::Dist2D(SightLookPoint.GetValue(), Ship->GetActorLocation()) : 0.;
    const double MaxRange = Battery.MaxRangeMeters * Battery.WorldCentimetersPerMeter;
    const double RangeFraction = FMath::Clamp(SightRange / FMath::Max(1., MaxRange), 0., 1.);
    const double Lift = FMath::Square(RangeFraction) * (.48 + .52 * RangeFraction);
    const double ViewHeight = bBinocular ? 5200. + 15800. * Lift
        : bSightView ? 2600. + 9000. * Lift : 2000.;
    const FVector CameraAnchor = bBridge ? FVector(2500, 0, 3400)
        : FVector(0, 0, ViewHeight);
    Ship->CameraArm->SetRelativeLocation(FMath::VInterpTo(
        Ship->CameraArm->GetRelativeLocation(), CameraAnchor, Dt, 8.f));
    if (AimRestoreFrames > 0) AlignMainView(*Ship, RestoredAimPoint, true);
    else if (bSightView && !bFreeLook && SightLookPoint.IsSet())
        AlignMainView(*Ship, SightLookPoint.GetValue(), false);
    Ship->CameraArm->SetWorldRotation(FRotator(ViewPitch, ViewYaw, 0));
    // Put the ship below the aiming reticle while keeping the requested 40-degree
    // navigation view. TargetOffset is world-space and scales with camera zoom.
    Ship->CameraArm->TargetOffset = bBinocular || bBridge ? FVector::ZeroVector
        : FRotator(0, ViewYaw, 0).Vector() * Ship->CameraArm->TargetArmLength * .28f;
    const FRotator View(ViewPitch, ViewYaw, 0);
    const FVector Origin = Ship->CameraArm->GetComponentLocation() + Ship->CameraArm->TargetOffset
        + View.RotateVector(Ship->CameraArm->SocketOffset) - View.Vector() * Ship->CameraArm->TargetArmLength;
    SightVerticalGain = 1.f;
    if (bSightView && SightLookPoint.IsSet())
    {
        // The slope of range against pitch is (range² + height²) / height.
        // Limit that slope at long range without changing yaw sensitivity.
        const FVector ToSight = SightLookPoint.GetValue() - Origin;
        const double Height = FMath::Max(2500., FMath::Abs(ToSight.Z));
        const double RangePerRadian = Height + ToSight.SizeSquared2D() / Height;
        SightVerticalGain = FMath::Clamp(1400000. / RangePerRadian, .05, 1.);
    }
    // The optical sight must not be obstructed by the observer's own rigging.
    Ship->HullVisual->SetOwnerNoSee(bBinocular);
    for (UStaticMeshComponent* Detail : Ship->DetailMeshes)
        if (Detail) Detail->SetOwnerNoSee(bBinocular);
    const float ScopeFov = FMath::RadiansToDegrees(2.f * FMath::Atan(FMath::Tan(FMath::DegreesToRadians(37.5f)) / GetScopeMagnification()));
    const float DesiredFov = bBinocular ? ScopeFov : bGunAimRMB ? 66.f : 75.f;
    Ship->Camera->SetFieldOfView(FMath::FInterpTo(Ship->Camera->FieldOfView, DesiredFov, Dt, 10.f));
    if (AimRestoreFrames > 0)
    {
        AimPoint = RestoredAimPoint;
        Fire->AimPoint = RestoredAimPoint;
        --AimRestoreFrames;
        return;
    }
    if (bFreeLook)
    {
        // SmartLookPoint.keepRelativePos tracks target-relative bearing and range;
        // without a selected target, it follows own-ship position and heading.
        const FVector Anchor = LockedTarget ? LockedTarget->GetActorLocation() : Ship->GetActorLocation();
        const float TrackingYaw = LockedTarget ? (Anchor - Ship->GetActorLocation()).Rotation().Yaw : Ship->GetActorRotation().Yaw;
        if (HeldTrackingTarget.IsStale() || HeldTrackingTarget.Get() != LockedTarget.Get())
        {
            HeldTrackingPosition = Anchor;
            HeldTrackingYaw = TrackingYaw;
            HeldTrackingTarget = LockedTarget.Get();
            return;
        }
        const float DeltaYaw = FMath::FindDeltaAngleDegrees(HeldTrackingYaw, TrackingYaw);
        if (LockedTarget)
        {
            const FVector Movement = Anchor - HeldTrackingPosition;
            AimPoint = Fire->AimPoint + FVector(Movement.X, Movement.Y, 0.);
        }
        else AimPoint = Anchor + (Fire->AimPoint - HeldTrackingPosition).RotateAngleAxis(DeltaYaw, FVector::UpVector);
        Fire->AimPoint = AimPoint;
        HeldAimYaw = FRotator::NormalizeAxis(HeldAimYaw + DeltaYaw);
        HeldTrackingPosition = Anchor;
        HeldTrackingYaw = TrackingYaw;
        return;
    }
    if ((!bGunAimRMB && !bScopeAimLatched) || !SightLookPoint.IsSet()) return;
    AimPoint = SightLookPoint.GetValue();

    // The demo has a bounded firing range even if the camera lies behind the ship.
    const FVector AimOffset = AimPoint - Ship->GetActorLocation();
    if (AimOffset.Size2D() > MaxRange)
    {
        AimPoint = Ship->GetActorLocation() + AimOffset * (MaxRange / AimOffset.Size2D());
        AimPoint.Z = ASeaEnvironment::WaterHeight(AimPoint, GetWorld()->GetTimeSeconds());
    }
    FCollisionQueryParams Query(SCENE_QUERY_STAT(NavalAim), true, Ship);
    // Preserve the selected offset even if the followed hull crosses the ray.
    if (LockedTarget) Query.AddIgnoredActor(LockedTarget.Get());
    FHitResult Hit;
    if (GetWorld()->LineTraceSingleByChannel(Hit, Origin, AimPoint, ECC_Visibility, Query))
        AimPoint = Hit.ImpactPoint;
    Fire->AimPoint = AimPoint;
}

ANavalTrialGameMode::ANavalTrialGameMode()
{
    DefaultPawnClass = ANavalShip::StaticClass();
    PlayerControllerClass = ANavalPlayerController::StaticClass();
    HUDClass = ANavalTrialHUD::StaticClass();
}

namespace
{
    bool UsesSingleTargetFixture()
    {
        const TCHAR* CommandLine = FCommandLine::Get();
        return FParse::Param(CommandLine, TEXT("NavalInputTest"))
            || FParse::Param(CommandLine, TEXT("NavalVisualTest"))
            || FParse::Param(CommandLine, TEXT("NavalSmokeTest"));
    }

    void StartPatrolCheck(ANavalTrialGameMode& Mode, const TArray<ANavalShip*>& Patrols)
    {
        UWorld* World = Mode.GetWorld();
        struct FPatrolObservation
        {
            TWeakObjectPtr<ANavalShip> Ship;
            double PreviousBearing = 0.;
            double Travel = 0.;
            double MaximumError = 0.;
        };
        TArray<FPatrolObservation> Observations;
        for (ANavalShip* Ship : Patrols)
            Observations.Add({Ship, Ship->GetActorLocation().Rotation().Yaw});
        const bool bCapture = FParse::Param(FCommandLine::Get(), TEXT("NavalPatrolCapture"));
        const double StartTime = World->GetTimeSeconds();
        World->GetWorldSettings()->SetTimeDilation(3.f);
        FTimerHandle Timer;
        World->GetTimerManager().SetTimer(Timer, FTimerDelegate::CreateWeakLambda(&Mode,
            [World, Observations = MoveTemp(Observations), StartTime, bCapture, bCaptured = false, bIdleChecked = false]() mutable
        {
            const double Elapsed = World->GetTimeSeconds() - StartTime;
            const ANavalShip* Player = Cast<ANavalShip>(UGameplayStatics::GetPlayerPawn(World, 0));
            if (!Player) return;
            if (!bIdleChecked && Elapsed > 2.)
            {
                bIdleChecked = true;
                bool bParked = !Player->FireControl->bAimEnabled;
                for (int32 I = 0; I < Player->FireControl->Guns.Num(); ++I)
                {
                    const FNavalGunState& Gun = Player->FireControl->Guns[I];
                    bParked &= FMath::Abs(FMath::FindDeltaAngleDegrees(
                        Gun.YawPivot->GetRelativeRotation().Yaw, Player->Definition->Mounts[I].RestYaw)) < .01;
                    bParked &= FMath::Abs(Gun.PitchPivot->GetRelativeRotation().Pitch) < .01;
                }
                const double SpawnDistance = Player->GetActorLocation().Size2D();
                UE_LOG(LogTemp, Display, TEXT("NAVAL_STARTUP_PARKED parked=%d spawn_cm=%.1f"), bParked, SpawnDistance);
                const ANavalPlayerController* Controller = Cast<ANavalPlayerController>(Player->GetController());
                const FRotator View = Player->Camera->GetComponentRotation();
                const float Distance = Player->CameraArm->TargetArmLength;
                const bool bOpeningView = Controller && Controller->IsTacticalCameraFollowing()
                    && FMath::IsNearlyEqual(View.Pitch, -40., .01)
                    && FMath::IsNearlyEqual(Distance, NavalTrial::OpeningTacticalDistanceCm, 1.f);
                UE_LOG(LogTemp, Display, TEXT("NAVAL_STARTUP_VIEW valid=%d pitch=%.2f yaw=%.2f distance_cm=%.1f"),
                    bOpeningView, View.Pitch, View.Yaw, Distance);
                if (!bParked || SpawnDistance < 400000. || !bOpeningView)
                {
                    FPlatformMisc::RequestExitWithStatus(false, 1);
                    return;
                }
            }
            if (bCapture && !bCaptured && Elapsed > 14.)
            {
                bCaptured = true;
                FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir() / TEXT("NavalPatrolFleet.png"), false, false);
            }
            bool bFullLaps = Observations.Num() == 3;
            for (FPatrolObservation& Observation : Observations)
            {
                const ANavalShip* Ship = Observation.Ship.Get();
                if (!Ship || Ship->Damage->bSinking)
                {
                    FPlatformMisc::RequestExitWithStatus(false, 1);
                    return;
                }
                const double Bearing = Ship->GetActorLocation().Rotation().Yaw;
                Observation.Travel += FMath::FindDeltaAngleDegrees(Observation.PreviousBearing, Bearing);
                Observation.PreviousBearing = Bearing;
                Observation.MaximumError = FMath::Max(Observation.MaximumError,
                    FMath::Abs(Ship->GetActorLocation().Size2D() - Ship->PatrolRadius));
                bFullLaps &= Observation.Travel >= 360.;
            }
            if (!bFullLaps && Elapsed < 460.) return;
            bool bPass = bIdleChecked && bFullLaps;
            for (const FPatrolObservation& Observation : Observations)
            {
                const ANavalShip* Ship = Observation.Ship.Get();
                const float Speed = Ship->Motion->GetSpeedKnots();
                bPass &= Speed > 16.f && Observation.MaximumError < 18000.;
                UE_LOG(LogTemp, Display, TEXT("NAVAL_PATROL_LAP id=%d angle=%.2f error_cm=%.1f speed_kn=%.2f"),
                    Ship->PatrolNumber, Observation.Travel, Observation.MaximumError, Speed);
            }
            UE_LOG(LogTemp, Display, TEXT("NAVAL_PATROL_%s elapsed_sim=%.1f"), bPass ? TEXT("PASS") : TEXT("FAIL"), Elapsed);
            FPlatformMisc::RequestExitWithStatus(false, bPass ? 0 : 1);
        }), 1.f, true);
    }
}

APawn* ANavalTrialGameMode::SpawnDefaultPawnFor_Implementation(AController* NewPlayer, AActor* StartSpot)
{
    FActorSpawnParameters Parameters;
    Parameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    const FVector Spawn = UsesSingleTargetFixture() ? FVector(-110000, -80000, 0) : FVector(-355000, -245000, 0);
    const double Heading = UsesSingleTargetFixture() ? 20. : (-Spawn).Rotation().Yaw;
    return GetWorld()->SpawnActor<ANavalShip>(Spawn, FRotator(0, Heading, 0), Parameters);
}

void ANavalTrialGameMode::StartPlay()
{
    GetWorld()->SpawnActor<ASeaEnvironment>();
    auto SpawnTarget = [this](const FVector& Position, double Heading, int32 PatrolNumber = 0, double Radius = 0.)
    {
        const FTransform Transform(FRotator(0, Heading, 0), Position);
        ANavalShip* Ship = GetWorld()->SpawnActorDeferred<ANavalShip>(ANavalShip::StaticClass(), Transform);
        if (Ship)
        {
            Ship->bEnemy = true;
            Ship->PatrolNumber = PatrolNumber;
            Ship->PatrolRadius = Radius;
            UGameplayStatics::FinishSpawningActor(Ship, Transform);
        }
        return Ship;
    };
    ANavalShip* Target = SpawnTarget(FVector(-70000, 25000, 0), 20.);
    TArray<ANavalShip*> Patrols;
    if (!UsesSingleTargetFixture())
    {
        constexpr double Radii[] = {112000., 140000., 170000.};
        constexpr double Bearings[] = {215., 335., 95.};
        for (int32 I = 0; I < UE_ARRAY_COUNT(Radii); ++I)
        {
            const FVector Position = FRotator(0., Bearings[I], 0.).Vector() * Radii[I];
            if (ANavalShip* Ship = SpawnTarget(Position, Bearings[I] + 90., I + 1, Radii[I]))
                Patrols.Add(Ship);
        }
    }
    Super::StartPlay();
    if (FParse::Param(FCommandLine::Get(), TEXT("NavalPatrolTest")))
    {
        StartPatrolCheck(*this, Patrols);
        return;
    }
    if(FParse::Param(FCommandLine::Get(),TEXT("NavalInputTest")))
    {
        StartNavalInputChecks(GetWorld());
        return;
    }
    if (FParse::Param(FCommandLine::Get(), TEXT("NavalVisualTest")))
    {
#if WITH_EDITOR
        // The first image must contain finished materials, not async shader fallbacks.
        if(GShaderCompilingManager)GShaderCompilingManager->FinishAllCompilation();
#endif
        // Dedicated view target: the normal controller may keep updating the pawn's
        // spring arm, while PlayerCameraManager continues ticking this camera.
        struct FVisualTrialState
        {
            bool bInitialized = false;
            bool bWaitingForScreenshot = false;
            bool bLoggedGlint = false;
            int Phase = 0;
            double StartWallTime = FPlatformTime::Seconds();
            double PhaseStartTime = 0.;
            double PhaseStartWorldTime = 0.;
            double BurstTime = 0.;
            int32 BurstPhase = INDEX_NONE;
            double StartWorldTime = 0.;
            double LastTrailSample = 0.;
            uint64 StartFrame = 0;
            FTimerHandle Timer;
            TWeakObjectPtr<ACameraActor> Camera;
            TWeakObjectPtr<ANavalProjectile> VisualShell;
            TArray<FVector> Trail;
            FString Paths[24];
            FVector FixedAnchor;
            FDateTime PreviousTimestamps[24];
        };
        const TSharedRef<FVisualTrialState> State = MakeShared<FVisualTrialState>();
        const TWeakObjectPtr<ANavalShip> VisualTarget = Target;
        const bool bStraightWake = FParse::Param(FCommandLine::Get(), TEXT("WakeStraightTest"));
        const bool bFoamEvolution = FParse::Param(FCommandLine::Get(), TEXT("FoamEvolutionTest"));
        const bool bFoamTopDown = FParse::Param(FCommandLine::Get(), TEXT("FoamTopDownView"));
        const bool bWaterline = FParse::Param(FCommandLine::Get(), TEXT("WaterlineVisualTest"));
        const bool bWaterDistanceView = bWaterline && FParse::Param(FCommandLine::Get(), TEXT("WaterDistanceView"));
        const bool bTopDownAtSpawn = bFoamTopDown && FParse::Param(FCommandLine::Get(), TEXT("FoamTopDownAtSpawn"));
        const bool bFarOcean = FParse::Param(FCommandLine::Get(), TEXT("FarOceanVisualTest"));
        const bool bFeedbackVisual = FParse::Param(FCommandLine::Get(), TEXT("FeedbackVisualTest"));
        const bool bGunneryView = FParse::Param(FCommandLine::Get(), TEXT("GunneryVfxView"));
        const bool bSecondaryView = bGunneryView && FParse::Param(FCommandLine::Get(), TEXT("SecondaryView"));
        const bool bSternWakeView = FParse::Param(FCommandLine::Get(), TEXT("SternWakeView"));
        const bool bBowSprayView = FParse::Param(FCommandLine::Get(), TEXT("BowSprayView"));
        const int CaptureCount = bFoamEvolution ? 24 : 3;
        const bool bOpenWaterFoamView = bFoamEvolution || bFoamTopDown || bWaterline || bFeedbackVisual || bGunneryView
            || FParse::Param(FCommandLine::Get(), TEXT("OpenWaterFoamView"));
        GetWorld()->GetTimerManager().SetTimer(State->Timer, FTimerDelegate::CreateWeakLambda(this, [this, State, VisualTarget, bOpenWaterFoamView, bFoamEvolution, bFoamTopDown, bTopDownAtSpawn, bWaterline, bWaterDistanceView, bFarOcean, CaptureCount, bStraightWake, bFeedbackVisual, bGunneryView, bSecondaryView, bSternWakeView, bBowSprayView]()
        {
            // ClearTimer can destroy its delegate; keep captured state alive until return.
            const TSharedRef<FVisualTrialState> LiveState = State;
            const double Now = FPlatformTime::Seconds();
            const double WorldTime = GetWorld()->GetTimeSeconds();
            if (Now - LiveState->StartWallTime > 180.)
            {
                UE_LOG(LogTemp, Error, TEXT("NAVAL_VISUAL_FAIL timeout waiting for pawn, renderer, or screenshot processing"));
                GetWorld()->GetTimerManager().ClearTimer(LiveState->Timer);
                FPlatformMisc::RequestExitWithStatus(false, 1);
                return;
            }
            ANavalShip* Player = Cast<ANavalShip>(UGameplayStatics::GetPlayerPawn(this, 0));
            APlayerController* Controller = UGameplayStatics::GetPlayerController(this, 0);
            if (!Player || !Player->Definition || !Controller) return;
            if (!LiveState->bInitialized)
            {
                ACameraActor* Camera = GetWorld()->SpawnActor<ACameraActor>();
                if (!Camera) return;
                LiveState->Camera = Camera;
                LiveState->StartWallTime = LiveState->PhaseStartTime = LiveState->LastTrailSample = Now;
                LiveState->StartWorldTime = LiveState->PhaseStartWorldTime = WorldTime;
                if (bSternWakeView) LiveState->LastTrailSample = WorldTime;
                LiveState->StartFrame = GFrameCounter;
                LiveState->bInitialized = true;
                const TCHAR* Names[] = {TEXT("NavalHullFixed.png"), TEXT("NavalWakeFFT.png"), TEXT("NavalOceanFFT.png")};
                for (int Index = 0; Index < CaptureCount; ++Index)
                {
                    const FString Name = bFeedbackVisual ? FString::Printf(TEXT("BattleVfx_%02d.png"), Index)
                        : bGunneryView ? FString::Printf(TEXT("%s_%02d.png"), bSecondaryView ? TEXT("Secondary") : TEXT("Gunnery"), Index)
                        : bSternWakeView ? FString::Printf(TEXT("SternWake_%02d.png"), Index)
                        : bBowSprayView ? FString::Printf(TEXT("BowSpray_%02d.png"), Index)
                        : bWaterline ? FString::Printf(TEXT("Waterline_%02d.png"), Index)
                        : bFoamTopDown ? FString::Printf(TEXT("TopDownFoam_%02d.png"), Index)
                        : bFoamEvolution ? FString::Printf(TEXT("FoamEvolution_%02d.png"), Index)
                        : bFarOcean ? FString::Printf(TEXT("NavalFarOcean_%d.png"), Index) : FString(Names[Index]);
                    LiveState->Paths[Index] = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / Name);
                    LiveState->PreviousTimestamps[Index] = IFileManager::Get().GetTimeStamp(*LiveState->Paths[Index]);
                }
                // Both straight headings and turning wakes share this repeatable capture.
                float Heading=0.f;
                if(bStraightWake && FParse::Value(FCommandLine::Get(),TEXT("WakeTestHeading="),Heading))
                {
                    Player->SetActorRotation(FRotator(0,Heading,0));
                    Player->Motion->ResetHeadingAfterTeleport(Heading);
                }
                if (!bTopDownAtSpawn && !bWaterDistanceView)
                {
                    Player->SetActorLocation(bFarOcean ? FVector(100000000., 100000000., 0.)
                        : FVector(-180000., -160000., 0.), false, nullptr, ETeleportType::TeleportPhysics);
                }
                if (bWaterDistanceView && FParse::Param(FCommandLine::Get(), TEXT("WaterCloudView")))
                {
                    float CloudTestX = Player->GetActorLocation().X / 100.0;
                    float CloudTestY = Player->GetActorLocation().Y / 100.0;
                    const bool bHasX = FParse::Value(FCommandLine::Get(), TEXT("CloudTestX="), CloudTestX);
                    const bool bHasY = FParse::Value(FCommandLine::Get(), TEXT("CloudTestY="), CloudTestY);
                    if (bHasX || bHasY)
                        Player->SetActorLocation(FVector(CloudTestX * 100.f, CloudTestY * 100.f, 0.),
                            false, nullptr, ETeleportType::TeleportPhysics);
                }
                LiveState->FixedAnchor = Player->GetActorLocation();
                Player->Motion->bStationary = bOpenWaterFoamView;
                Player->Motion->Gear = bOpenWaterFoamView ? 0 : 4;
                Player->Motion->RudderInput = 0.f;
                Player->Motion->LockedRudder = Player->Motion->Rudder = bOpenWaterFoamView || bStraightWake ? 0.f : 1.f;
                const FVector Forward = FRotator(0, Player->GetActorRotation().Yaw, 0).Vector();
                const float Speed = bOpenWaterFoamView ? 0.f : Player->Definition->MaxSpeedKnots * 51.444444f * Player->Definition->MovementScale;
                Player->Motion->Velocity = Forward * Speed;
                Player->Motion->YawRate = bStraightWake ? 0.f : FMath::RadiansToDegrees(Speed / FMath::Max(1.f,
                    Player->Definition->TurningRadiusMeters * Player->Definition->WorldCentimetersPerMeter));
                Player->FireControl->bFiring = false;
                if (ANavalShip* Enemy = VisualTarget.Get(); Enemy && !bWaterDistanceView)
                {
                    Enemy->SetActorLocation(FVector(800000, 800000, 0));
                    Enemy->SetActorHiddenInGame(true);
                }
                Controller->bAutoManageActiveCameraTarget = false;
                Controller->SetViewTargetWithBlend(Camera, 0.f);
                Controller->SetIgnoreMoveInput(true);
                Controller->SetIgnoreLookInput(true);
                if (AHUD* HUD = Controller->GetHUD()) HUD->bShowHUD = false;
                Camera->GetCameraComponent()->bConstrainAspectRatio = false;
                UE_LOG(LogTemp, Display, TEXT("NAVAL_VISUAL_START %s, captures=%d evolution=%d"),
                    bOpenWaterFoamView ? TEXT("stationary open-water foam") : TEXT("full-throttle offshore turn"), CaptureCount, bFoamEvolution);
            }
            ACameraActor* Camera = LiveState->Camera.Get();
            if (!Camera) return;
            const FVector Position = bFoamEvolution || bFoamTopDown ? LiveState->FixedAnchor : Player->GetActorLocation();
            const FVector Forward = FRotator(0, Player->GetActorRotation().Yaw, 0).Vector();
            const FVector Right(-Forward.Y, Forward.X, 0);
            const double TrailTime = bSternWakeView ? WorldTime : Now;
            if (TrailTime - LiveState->LastTrailSample >= .25)
            {
                LiveState->Trail.Add(bSternWakeView ? Position - Forward * 11600. : Position);
                if (LiveState->Trail.Num() > 160) LiveState->Trail.RemoveAt(0);
                LiveState->LastTrailSample = TrailTime;
            }
            const int ViewPhase = bFoamEvolution || bFarOcean ? 0 : FMath::Min(LiveState->Phase, 2);
            FVector CameraPosition;
            FRotator CameraRotation;
            if (bSecondaryView)
            {
                UShipFireControlComponent* Fire = Player->SecondaryFireControl;
                if (Fire->Guns.IsEmpty())
                {
                    UE_LOG(LogTemp, Error, TEXT("NAVAL_VISUAL_FAIL missing secondary battery"));
                    FPlatformMisc::RequestExitWithStatus(false, 1);
                    return;
                }
                Fire->AimPoint = LiveState->FixedAnchor + Right * 165000.;
                Fire->bAimEnabled = true;
                if (LiveState->BurstPhase == INDEX_NONE && WorldTime - LiveState->StartWorldTime >= 5.)
                {
                    LiveState->BurstPhase = 0;
                    LiveState->BurstTime = WorldTime;
                    Fire->RequestFire(true, true);
                }
                const FVector Focus = Position + FVector(0., 0., 1250.);
                CameraPosition = Focus + Right * 13800. + Forward * 4000. + FVector(0., 0., 8200.);
                CameraRotation = (Focus - CameraPosition).Rotation();
                Camera->GetCameraComponent()->SetFieldOfView(62.f);
                if (ViewPhase == 2)
                {
                    for (TActorIterator<ANavalProjectile> It(GetWorld()); It; ++It)
                    {
                        if (!It->IsSecondaryShell()) continue;
                        const FVector Shell = It->GetActorLocation();
                        CameraPosition = Shell + Forward * 5400. + Right * 1300. + FVector(0., 0., 800.);
                        CameraRotation = (Shell - Right * 1600. - CameraPosition).Rotation();
                        Camera->GetCameraComponent()->SetFieldOfView(44.f);
                        break;
                    }
                }
            }
            else if (bGunneryView)
            {
                const FVector Muzzle = Player->FireControl->Muzzle(0, 0);
                if (LiveState->BurstPhase == INDEX_NONE && WorldTime - LiveState->StartWorldTime >= 5.)
                {
                    LiveState->BurstPhase = 0;
                    LiveState->BurstTime = WorldTime;
                    const FVector Direction = (Forward + FVector(0, 0, .12)).GetSafeNormal();
                    FActorSpawnParameters Spawn;
                    Spawn.Owner = Player;
                    ANavalProjectile* Shell = GetWorld()->SpawnActor<ANavalProjectile>(Muzzle, Direction.Rotation(), Spawn);
                    LiveState->VisualShell = Shell;
                    if (Shell)
                        Shell->Launch(Player, Direction * Player->Definition->MuzzleSpeedMeters
                            * Player->Definition->WorldCentimetersPerMeter);
                    ASeaFeedback::Emit(GetWorld(), Muzzle, ENavalFeedback::Muzzle, Direction);
                }
                if (const ANavalProjectile* Shell = ViewPhase == 2 ? LiveState->VisualShell.Get() : nullptr)
                {
                    const FVector Point = Shell->GetActorLocation();
                    CameraPosition = Point + Forward * 2700. + Right * 7700. + FVector(0, 0, 1400.);
                    CameraRotation = (Point - Forward * 1700. - CameraPosition).Rotation();
                    Camera->GetCameraComponent()->SetFieldOfView(42.f);
                }
                else
                {
                    CameraPosition = Muzzle + Forward * 1200. + Right * 8800. + FVector(0, 0, 4700.);
                    CameraRotation = (Muzzle + Forward * 2000. + FVector(0, 0, 600.) - CameraPosition).Rotation();
                    Camera->GetCameraComponent()->SetFieldOfView(56.f);
                }
            }
            else if (bSternWakeView)
            {
                const FVector Stern = Position - Forward * 11600.;
                if (ViewPhase == 0)
                {
                    CameraPosition = Stern - Forward * 7500. + Right * 7500. + FVector(0, 0, 5800.);
                    CameraRotation = (Stern - Forward * 2600. - CameraPosition).Rotation();
                    Camera->GetCameraComponent()->SetFieldOfView(64.f);
                }
                else
                {
                    FBox WakeBounds(ForceInit);
                    WakeBounds += Position;
                    WakeBounds += Stern;
                    for (int32 I = FMath::Max(0, LiveState->Trail.Num() - 92); I < LiveState->Trail.Num(); ++I)
                        WakeBounds += LiveState->Trail[I];
                    const FVector LookAt = WakeBounds.GetCenter();
                    const double Height = FMath::Max(58000., 2.45 * WakeBounds.GetExtent().Size2D());
                    CameraPosition = LookAt - Forward * (.24 * Height) + Right * (.18 * Height) + FVector(0, 0, Height);
                    CameraRotation = (LookAt - CameraPosition).Rotation();
                    Camera->GetCameraComponent()->SetFieldOfView(69.f);
                }
            }
            else if (bFeedbackVisual)
            {
                FVector Spot = Player->FireControl->Muzzle(0, 0);
                if (ViewPhase == 1) Spot = Position + Forward * 2800. + Right * 1450. + FVector(0, 0, 470.);
                if (ViewPhase == 2)
                {
                    Spot = LiveState->FixedAnchor + Right * 12500.;
                    Spot.Z = ASeaEnvironment::WaterHeight(Spot, WorldTime);
                }
                CameraPosition = Spot - Forward * 7300. + Right * 10800. + FVector(0, 0, 4800.);
                CameraRotation = (Spot + FVector(0, 0, ViewPhase == 2 ? 1600. : 450.) - CameraPosition).Rotation();
                Camera->GetCameraComponent()->SetFieldOfView(54.f);
                if (LiveState->Phase < CaptureCount && LiveState->BurstPhase != LiveState->Phase
                    && WorldTime - LiveState->PhaseStartWorldTime >= (ViewPhase == 0 ? 5. : .8))
                {
                    LiveState->BurstPhase = LiveState->Phase;
                    LiveState->BurstTime = WorldTime;
                    if (ViewPhase == 2)
                    {
                        FActorSpawnParameters Spawn;
                        Spawn.Owner = Player;
                        if (ANavalProjectile* Shell = GetWorld()->SpawnActor<ANavalProjectile>(
                            Spot + FVector(0, 0, 600.), FRotator::ZeroRotator, Spawn))
                            Shell->Launch(Player, FVector(0, 0, -15000.));
                    }
                    else
                        ASeaFeedback::Emit(GetWorld(), Spot,
                            ViewPhase == 0 ? ENavalFeedback::Muzzle : ENavalFeedback::ShipHit,
                            ViewPhase == 0 ? Forward : Right);
                }
            }
            else if (bBowSprayView)
            {
                const FVector Nose = Position + Forward * 12164.;
                CameraPosition = Nose + Forward * 3650. + Right * 5900. + FVector(0, 0, 2700.);
                CameraRotation = (Nose - Forward * 550. + FVector(0, 0, 100.) - CameraPosition).Rotation();
                Camera->GetCameraComponent()->SetFieldOfView(61.f);
            }
            else if (bWaterline && ViewPhase != 2)
            {
                const bool bOblique = ViewPhase == 0;
                const double Along = bOblique ? 3800. : -1250.;
                CameraPosition = Position + Forward * Along + Right * (bOblique ? 4700. : 3850.)
                    + FVector(0., 0., bOblique ? 1050. : 2300.);
                const FVector LookAt = Position + Forward * Along + Right * 950. + FVector(0., 0., -120.);
                CameraRotation = (LookAt - CameraPosition).Rotation();
                Camera->GetCameraComponent()->SetFieldOfView(62.f);
            }
            else if (bFoamTopDown)
            {
                CameraPosition = Position - Forward * 5500. + Right * 5000. + FVector(0, 0, 34000.);
                CameraRotation = FRotator(-86., Forward.Rotation().Yaw - 45., 0.);
                Camera->GetCameraComponent()->SetFieldOfView(65.f);
            }
            else if (bWaterDistanceView)
            {
                if (FParse::Param(FCommandLine::Get(), TEXT("WaterCloudView")))
                {
                    CameraPosition = Position - Forward * 15000. + Right * 15000. + FVector(0., 0., 19000.);
                    const FVector LookAt = Position + Forward * 5400. + FVector(0., 0., 1000.);
                    CameraRotation = (LookAt - CameraPosition).Rotation();
                    Camera->GetCameraComponent()->SetFieldOfView(66.f);
                }
                else
                {
                    // Match the reference shot's spring-arm projection at spawn.
                    constexpr double ArmLength = 35800.;
                    CameraRotation = FRotator(-16., 89., 0.);
                    CameraPosition = Position + FVector(0., 0., 2000.)
                        + FRotator(0., CameraRotation.Yaw, 0.).Vector() * (.28 * ArmLength)
                        - CameraRotation.Vector() * ArmLength;
                    Camera->GetCameraComponent()->SetFieldOfView(75.f);
                }
            }
            else if (bOpenWaterFoamView && ViewPhase != 2)
            {
                CameraPosition = Position - Forward * 23000. + Right * (ViewPhase == 0 ? 4200. : 15000.)
                    + FVector(0, 0, 20500.);
                CameraRotation = (Position + Forward * 1800. - CameraPosition).Rotation();
                if(FParse::Param(FCommandLine::Get(),TEXT("FoamCloseView")))
                {
                    CameraPosition=Position+Forward*9000.+Right*6500.+FVector(0,0,4500.);
                    CameraRotation=(Position+Forward*10500.+Right*3500.-CameraPosition).Rotation();
                }
                Camera->GetCameraComponent()->SetFieldOfView(65.f);
            }
            else if (ViewPhase == 0)
            {
                CameraPosition = Position + Forward * 11000. + Right * 25000. + FVector(0, 0, 9000);
                CameraRotation = (Position + FVector(0, 0, 1400) - CameraPosition).Rotation();
                Camera->GetCameraComponent()->SetFieldOfView(60.f);
                if (FParse::Param(FCommandLine::Get(), TEXT("ReferenceShipView")))
                {
                    // Close oblique comparison for hull highlights and mast edges.
                    CameraPosition = Position + Forward * 5000. + Right * 18000. + FVector(0, 0, 10000.);
                    CameraRotation = (Position + FVector(0, 0, 3000.) - CameraPosition).Rotation();
                }
                if (FParse::Param(FCommandLine::Get(), TEXT("FarTacticalView")))
                {
                    // Match the maximum tactical arm distance and its default 40 degree depression.
                    CameraPosition = Position - Forward * 498000. + FVector(0, 0, 418000.);
                    CameraRotation = (Position - CameraPosition).Rotation();
                    Camera->GetCameraComponent()->SetFieldOfView(75.f);
                }
            }
            else if (ViewPhase == 1)
            {
                const FVector PreviousPosition = LiveState->Trail.Num() >= 25 ? LiveState->Trail[LiveState->Trail.Num() - 25] : Position - Forward * 20000.;
                const FVector LookAt = FMath::Lerp(Position, PreviousPosition, .65);
                CameraPosition = LookAt - Forward * 10000. + Right * 32000. + FVector(0, 0, 40000);
                CameraRotation = (LookAt - CameraPosition).Rotation();
                Camera->GetCameraComponent()->SetFieldOfView(65.f);
            }
            else
            {
                const FVector OutToSea = Position.GetSafeNormal2D();
                // Remain inside the ocean mesh's dense 350-metre region around the pawn.
                CameraPosition = Position + OutToSea * 22000.;
                CameraPosition.Z = FMath::Max(650., ASeaEnvironment::WaterHeight(CameraPosition, GetWorld()->GetTimeSeconds()) + 500.);
                CameraRotation = FRotator(-4.f, OutToSea.Rotation().Yaw, 0.f);
                if (FParse::Param(FCommandLine::Get(), TEXT("WaterReferenceGlint")))
                {
                    const USpectralOceanComponent* Sea = USpectralOceanComponent::Active();
                    if (Sea && Sea->Profile)
                    {
                        const FLinearColor Sun = Sea->Profile->SceneSolarAngles();
                        float Yaw = Sun.R;
                        float Pitch = Sun.G;
                        FParse::Value(FCommandLine::Get(), TEXT("SceneSunYaw="), Yaw);
                        FParse::Value(FCommandLine::Get(), TEXT("SceneSunPitch="), Pitch);
                        const FVector Horizontal = FRotator(0, Yaw, 0).Vector();
                        const FVector Side(-Horizontal.Y, Horizontal.X, 0.);
                        float GlintTargetOffsetCm = 15000.f;
                        FParse::Value(FCommandLine::Get(), TEXT("GlintTargetOffsetCm="), GlintTargetOffsetCm);
                        GlintTargetOffsetCm = FMath::Clamp(GlintTargetOffsetCm, -25000.f, 25000.f);
                        // Place the exact flat-water sun reflection on open sea,
                        // rather than under the ship where it was occluded.
                        FVector GlintTarget = Position + Side * GlintTargetOffsetCm;
                        GlintTarget.Z = 0.;
                        CameraPosition = GlintTarget - Horizontal * 32000.;
                        CameraPosition.Z = 32000. * FMath::Tan(FMath::DegreesToRadians(Pitch));
                        CameraRotation = (GlintTarget - CameraPosition).Rotation();
                        if (!LiveState->bLoggedGlint)
                        {
                            UE_LOG(LogTemp, Display, TEXT("OCEAN_GLINT_VIEW offset_cm=%.1f yaw=%.1f pitch=%.1f"),
                                GlintTargetOffsetCm, Yaw, Pitch);
                            LiveState->bLoggedGlint = true;
                        }
                    }
                }
                Camera->GetCameraComponent()->SetFieldOfView(65.f);
            }
            Camera->SetActorLocationAndRotation(CameraPosition, CameraRotation);
            if (Controller->GetViewTarget() != Camera) Controller->SetViewTargetWithBlend(Camera, 0.f);
            if (Controller->PlayerCameraManager) Controller->PlayerCameraManager->UpdateCamera(0.f);

            if (LiveState->bWaitingForScreenshot && !FScreenshotRequest::IsScreenshotRequested())
            {
                if (bFeedbackVisual)
                    for (TActorIterator<ASeaFeedback> Effect(GetWorld()); Effect; ++Effect) Effect->Destroy();
                LiveState->bWaitingForScreenshot = false;
                ++LiveState->Phase;
                LiveState->PhaseStartTime = Now;
                LiveState->PhaseStartWorldTime = WorldTime;
                // Recompute the camera and capture time for the new phase on
                // the next tick, after this view's screenshot has been saved.
                if (bGunneryView || bSternWakeView) return;
            }
            const bool bFixedCapture = bFoamTopDown || bWaterline || bFeedbackVisual || bBowSprayView
                || bGunneryView || bSternWakeView;
            constexpr double GunneryCaptureTimes[] = {.13, .75, 1.10};
            constexpr double SecondaryCaptureTimes[] = {.0, .13, .86};
            constexpr double SternCaptureTimes[] = {12., 30., 42.};
            const bool bCaptureDue = bSecondaryView
                ? (ViewPhase == 0 ? WorldTime - LiveState->StartWorldTime >= 4.7
                    : LiveState->BurstPhase != INDEX_NONE && WorldTime - LiveState->BurstTime >= SecondaryCaptureTimes[ViewPhase])
                : bGunneryView
                ? LiveState->BurstPhase != INDEX_NONE && WorldTime - LiveState->BurstTime >= GunneryCaptureTimes[ViewPhase]
                : bSternWakeView ? WorldTime - LiveState->StartWorldTime >= SternCaptureTimes[ViewPhase]
                : bFeedbackVisual
                ? LiveState->BurstPhase == LiveState->Phase && WorldTime - LiveState->BurstTime >= (ViewPhase == 2 ? .64 : .24)
                : bFixedCapture
                ? WorldTime - LiveState->PhaseStartWorldTime >= (LiveState->Phase == 0 ? 12. : .1)
                : Now - LiveState->PhaseStartTime >= (bFarOcean ? 3.0 : bFoamEvolution && LiveState->Phase > 0 ? 1.0 : 12.0);
            if (LiveState->Phase < CaptureCount && !LiveState->bWaitingForScreenshot && !FScreenshotRequest::IsScreenshotRequested()
                && bCaptureDue)
            {
                FScreenshotRequest::RequestScreenshot(LiveState->Paths[LiveState->Phase], false, false);
                LiveState->bWaitingForScreenshot = true;
                const uint64 Frames = GFrameCounter - LiveState->StartFrame;
                const double Elapsed = Now - LiveState->StartWallTime;
                UE_LOG(LogTemp, Display, TEXT("NAVAL_VISUAL_CAPTURE phase=%d path=%s elapsed=%.2fs sim=%.3fs avg_frame_ms=%.2f speed=%.2fkn"),
                    LiveState->Phase, *LiveState->Paths[LiveState->Phase], Elapsed, WorldTime-LiveState->StartWorldTime,
                    Frames ? Elapsed * 1000. / Frames : 0., Player->Motion->GetSpeedKnots());
            }
            if (LiveState->Phase >= CaptureCount && Now - LiveState->PhaseStartTime >= (bFixedCapture ? .25 : 9.))
            {
                bool bAllFresh = true;
                for (int Index = 0; Index < CaptureCount; ++Index)
                {
                    const int64 Bytes = IFileManager::Get().FileSize(*LiveState->Paths[Index]);
                    const bool bFresh = Bytes > 0 && IFileManager::Get().GetTimeStamp(*LiveState->Paths[Index]) != LiveState->PreviousTimestamps[Index];
                    bAllFresh &= bFresh;
                    UE_LOG(LogTemp, Display, TEXT("NAVAL_VISUAL_FILE fresh=%d bytes=%lld path=%s"), bFresh, Bytes, *LiveState->Paths[Index]);
                }
                const uint64 Frames = GFrameCounter - LiveState->StartFrame;
                const double Elapsed = Now - LiveState->StartWallTime;
                UE_LOG(LogTemp, Display, TEXT("NAVAL_VISUAL_%s elapsed=%.2fs frames=%llu avg_frame_ms=%.2f"),
                    bAllFresh ? TEXT("PASS") : TEXT("FAIL"), Elapsed, Frames, Frames ? Elapsed * 1000. / Frames : 0.);
                GetWorld()->GetTimerManager().ClearTimer(LiveState->Timer);
                FPlatformMisc::RequestExitWithStatus(false, bAllFresh ? 0 : 1);
            }
        }), .05f, true);
        return; // Visual regression is independent of capture-only and combat smoke modes.
    }
    if (FParse::Param(FCommandLine::Get(), TEXT("NavalCapture")))
    {
        FTimerHandle CaptureTimer;
        GetWorld()->GetTimerManager().SetTimer(CaptureTimer, FTimerDelegate::CreateWeakLambda(this, []()
        {
            FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir() / TEXT("NavalTrial.png"), true, false);
        }), 20.f, false);
    }
    if (FParse::Param(FCommandLine::Get(), TEXT("NavalSmokeTest")))
    {
        struct FTrialState { int Steps = 0; double InitialYaw = 0.; bool bMotionPassed = false; };
        const TSharedRef<FTrialState> State = MakeShared<FTrialState>();
        FTimerHandle Timer;
        GetWorld()->GetTimerManager().SetTimer(Timer, FTimerDelegate::CreateWeakLambda(this, [this, Target, State]()
        {
            ANavalShip* Player = Cast<ANavalShip>(UGameplayStatics::GetPlayerPawn(this, 0));
            if (!Player || !IsValid(Target)) return;
            ++State->Steps;
            if (State->Steps == 1)
            {
                State->InitialYaw = Player->GetActorRotation().Yaw;
                for (int Index = 0; Index < 4; ++Index) Player->Motion->ChangeGear(1);
                Player->Motion->LockRudder(1);
                Player->Motion->LockRudder(1);
            }
            if (State->Steps == 100)
            {
                State->bMotionPassed = Player->Motion->GetSpeedKnots() > 1.f
                    && FMath::Abs(Player->GetActorRotation().Yaw - State->InitialYaw) > .1f;
                Player->Motion->bStationary = true;
                Player->Motion->Velocity = FVector::ZeroVector;
                if (Player->GetController()) Player->GetController()->SetActorTickEnabled(false);
                Player->FireControl->bAimEnabled = true;
                Player->Definition = DuplicateObject<UShipDefinition>(Player->Definition, Player);
                Player->Definition->ReloadSeconds = .5f;
                Target->Damage->Health = 10000.f;
            }
            if (State->Steps >= 100)
            {
                Player->FireControl->AimPoint = Target->GetActorLocation() + FVector(0, 0, 200);
                Player->FireControl->bFiring = true;
            }
            if (State->Steps == 650)
            {
                const bool Passed = State->bMotionPassed && Player->TotalHits >= 2 && Target->Damage->bSinking;
                UE_LOG(LogTemp, Display, TEXT("NAVAL_SMOKE_%s speed=%.2f hits=%d damage=%.0f sinking=%d"),
                    Passed ? TEXT("PASS") : TEXT("FAIL"), Player->Motion->GetSpeedKnots(), Player->TotalHits,
                    Player->TotalDamage, Target->Damage->bSinking);
                FPlatformMisc::RequestExitWithStatus(false, Passed ? 0 : 1);
            }
        }), .1f, true);
    }
}
