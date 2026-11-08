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
    if (Definition->HullMesh) HullVisual->SetStaticMesh(Definition->HullMesh);
    else
    {
        HullVisual->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
        HullVisual->SetRelativeScale3D(FVector(220, 28, 11));
        HullVisual->SetMaterial(0, LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Naval/M_Steel.M_Steel")));
    }
    Damage->Health = Definition->MaxHealth;
    Motion->bStationary = bEnemy;
    FireControl->BuildMounts();
    FireControl->AimPoint = GetActorLocation() + GetActorForwardVector() * 200000.;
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
    WakeTimer += Dt;
    const float Speed = FMath::Abs(Motion->GetSpeedKnots());
    EngineAudio->SetPitchMultiplier(.65f + Speed / 45.f);
    EngineAudio->SetVolumeMultiplier(.12f + Speed / 70.f);
    if (WakeTimer > .18f && Speed > 1.f && !Damage->bSinking)
    {
        WakeTimer = 0.f;
        FVector Stern = GetActorLocation() - GetActorForwardVector() * 10500.;
        Stern.Z = ASeaEnvironment::WaterHeight(Stern, GetWorld()->GetTimeSeconds()) + 8.;
        ASeaFeedback::Emit(GetWorld(), Stern, TEXT("Wake"), FMath::Clamp(Speed / 20.f, .3f, 1.6f));
    }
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
    InputComponent->BindAction(TEXT("TacticalGearUp"), IE_Pressed, this, &ANavalPlayerController::TacticalGearUp);
    InputComponent->BindAction(TEXT("TacticalGearDown"), IE_Pressed, this, &ANavalPlayerController::TacticalGearDown);
    InputComponent->BindAction(TEXT("TacticalFire"), IE_Pressed, this, &ANavalPlayerController::TacticalFire);
    InputComponent->BindAction(TEXT("TacticalNavigate"), IE_Pressed, this, &ANavalPlayerController::TacticalNavigate);
    InputComponent->BindAction(TEXT("TacticalAim"), IE_Pressed, this, &ANavalPlayerController::TacticalAim);
    InputComponent->BindAction(TEXT("PitchModifier"), IE_Pressed, this, &ANavalPlayerController::PitchModifierStart);
    InputComponent->BindAction(TEXT("PitchModifier"), IE_Released, this, &ANavalPlayerController::PitchModifierEnd);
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
    if (bTacticalMode) return;
    const ANavalShip* Ship = Cast<ANavalShip>(GetPawn());
    const float Fov = Ship ? Ship->Camera->FieldOfView : 75.f;
    const float OpticalScale = FMath::Tan(FMath::DegreesToRadians(Fov * .5f)) / FMath::Tan(FMath::DegreesToRadians(37.5f));
    // Preserve the previous 75-degree navigation gain: .16 * (75 * .011110).
    // Engine FOV scaling is disabled so scope input is scaled exactly once.
    ViewYaw = FRotator::NormalizeAxis(ViewYaw + Value * .13332f * OpticalScale);
}

void ANavalPlayerController::MouseY(float Value)
{
    if (bTacticalMode) return;
    const ANavalShip* Ship = Cast<ANavalShip>(GetPawn());
    const float Fov = Ship ? Ship->Camera->FieldOfView : 75.f;
    const float OpticalScale = FMath::Tan(FMath::DegreesToRadians(Fov * .5f)) / FMath::Tan(FMath::DegreesToRadians(37.5f));
    ViewPitch = FMath::Clamp(ViewPitch + Value * .09999f * OpticalScale,
        bBinocular ? -35.f : -78.f, bBinocular ? -.2f : 8.f);
}

void ANavalPlayerController::Zoom(float Value)
{
    if (FMath::IsNearlyZero(Value)) return;
    if (bTacticalMode)
    {
        if (bPitchModifier) TacticalPitch = FMath::Clamp(TacticalPitch - Value * 4.f, -80.f, -25.f);
        else TacticalDistance = FMath::Clamp(TacticalDistance - Value * TacticalDistance * .12f, 30000.f, 650000.f);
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
        Ship->FireControl->RequestFire(Now - LastFirePressTime <= .28);
        Ship->FireControl->bFiring = true;
        LastFirePressTime = Now;
    }
}
void ANavalPlayerController::FireEnd() { if (!bTacticalMode) if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn())) Ship->FireControl->bFiring = false; }
void ANavalPlayerController::ToggleBridge()
{
    if (bTacticalMode) return;
    bBridge = !bBridge;
    bScopeAimLatched = bBinocularLatched = bBinocular = false;
    ViewPitch = bBridge ? -2.f : -40.f;
    if (ANavalShip* Ship = Cast<ANavalShip>(GetPawn())) Ship->FireControl->bAimEnabled = bGunAimRMB;
}
void ANavalPlayerController::FreeLookStart()
{
    if (bTacticalMode) return;
    AimRestoreFrames = 0;
    bFreeLook = true;
    HeldAimYaw = ViewYaw;
    HeldAimPitch = ViewPitch;
    if (const ANavalShip* Ship = Cast<ANavalShip>(GetPawn()))
    {
        HeldTrackingPosition = IsValid(LockedTarget) ? LockedTarget->GetActorLocation() : Ship->GetActorLocation();
        HeldTrackingYaw = IsValid(LockedTarget) ? (HeldTrackingPosition - Ship->GetActorLocation()).Rotation().Yaw : Ship->GetActorRotation().Yaw;
        HeldTrackingDistance = FVector::Distance(HeldTrackingPosition, Ship->GetActorLocation());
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
        RestoredAimPoint = Ship->FireControl->AimPoint;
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

void ANavalPlayerController::SelectTarget()
{
    if (bTacticalMode) return;
    ANavalShip* Best = nullptr;
    float BestDistance = 500.f;
    int Width, Height;
    GetViewportSize(Width, Height);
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
    LockedTarget = Best;
    LeadSolveCountdown = 0.f;
    TargetFlightSeconds = 0.f;
}

void ANavalPlayerController::PlayerTick(float Dt)
{
    Super::PlayerTick(Dt);
    ANavalShip* Ship = Cast<ANavalShip>(GetPawn());
    if (!Ship || !Ship->Definition) return;
    if (bTacticalMode) { UpdateTacticalCamera(Dt, *Ship); return; }
    Ship->CameraArm->TargetArmLength = FMath::FInterpTo(Ship->CameraArm->TargetArmLength,
        bBinocular || bBridge ? 0.f : CameraDistance, Dt, 8.f);
    const FVector CameraAnchor = bBridge ? FVector(2500, 0, 3400)
        : FVector(0, 0, bBinocular ? 5200 : 2000);
    Ship->CameraArm->SetRelativeLocation(FMath::VInterpTo(
        Ship->CameraArm->GetRelativeLocation(), CameraAnchor, Dt, 8.f));
    if (AimRestoreFrames > 0)
    {
        const FVector ArmOrigin = Ship->CameraArm->GetComponentLocation();
        const FVector ToHeldPoint = RestoredAimPoint - ArmOrigin;
        FRotator RestoredView = ToHeldPoint.Rotation();
        if (!bBinocular && !bBridge)
        {
            // The .28-L forward focus offset imposes a minimum sight range.
            // If sailing brought the held point inside it, shorten the boom just
            // enough to retain that point within the normal pitch limits.
            const double PitchLimit = ToHeldPoint.Z <= 0. ? 78. : 8.;
            const double MinimumHorizontal = FMath::Abs(ToHeldPoint.Z) / FMath::Tan(FMath::DegreesToRadians(PitchLimit)) + 1.;
            const double MaximumArm = FMath::Max(0., (ToHeldPoint.Size2D() - MinimumHorizontal) / .28);
            if (Ship->CameraArm->TargetArmLength > MaximumArm)
            {
                Ship->CameraArm->TargetArmLength = MaximumArm;
                CameraDistance = FMath::Min(CameraDistance, float(MaximumArm));
            }
        }
        for (int Pass = 0; Pass < 2; ++Pass)
        {
            const FVector FocusOffset = bBinocular || bBridge ? FVector::ZeroVector
                : FRotator(0, RestoredView.Yaw, 0).Vector() * Ship->CameraArm->TargetArmLength * .28;
            const FVector SocketOffset = RestoredView.RotateVector(Ship->CameraArm->SocketOffset);
            // Camera = focus - lookDirection*armLength. The last term is parallel
            // to the sight line, so solve around the focus instead of the old camera.
            RestoredView = (RestoredAimPoint - ArmOrigin - FocusOffset - SocketOffset).Rotation();
        }
        ViewYaw = RestoredView.Yaw;
        ViewPitch = FMath::Clamp(RestoredView.Pitch, -78.f, 8.f);
    }
    Ship->CameraArm->SetWorldRotation(FRotator(ViewPitch, ViewYaw, 0));
    // Put the ship below the aiming reticle while keeping the requested 40-degree
    // navigation view. TargetOffset is world-space and scales with camera zoom.
    Ship->CameraArm->TargetOffset = bBinocular || bBridge ? FVector::ZeroVector
        : FRotator(0, ViewYaw, 0).Vector() * Ship->CameraArm->TargetArmLength * .28f;
    // The optical sight must not be obstructed by the observer's own rigging.
    Ship->HullVisual->SetOwnerNoSee(bBinocular);
    for (UStaticMeshComponent* Detail : Ship->DetailMeshes)
        if (Detail) Detail->SetOwnerNoSee(bBinocular);
    const float ScopeFov = FMath::RadiansToDegrees(2.f * FMath::Atan(FMath::Tan(FMath::DegreesToRadians(37.5f)) / GetScopeMagnification()));
    Ship->Camera->SetFieldOfView(FMath::FInterpTo(Ship->Camera->FieldOfView, bBinocular ? ScopeFov : 75.f, Dt, 10.f));
    if (!IsValid(LockedTarget) || LockedTarget->Damage->bSinking) LockedTarget = nullptr;
    if (AimRestoreFrames > 0)
    {
        AimPoint = RestoredAimPoint;
        Ship->FireControl->AimPoint = RestoredAimPoint;
        --AimRestoreFrames;
        return;
    }
    if (bFreeLook)
    {
        // SmartLookPoint.keepRelativePos tracks target-relative bearing and range;
        // without a selected target, it follows own-ship position and heading.
        const FVector Anchor = LockedTarget ? LockedTarget->GetActorLocation() : Ship->GetActorLocation();
        const float TrackingYaw = LockedTarget ? (Anchor - Ship->GetActorLocation()).Rotation().Yaw : Ship->GetActorRotation().Yaw;
        const float TrackingDistance = FVector::Distance(Anchor, Ship->GetActorLocation());
        if (HeldTrackingTarget.IsStale() || HeldTrackingTarget.Get() != LockedTarget.Get())
        {
            HeldTrackingPosition = Anchor;
            HeldTrackingYaw = TrackingYaw;
            HeldTrackingDistance = TrackingDistance;
            HeldTrackingTarget = LockedTarget.Get();
            return;
        }
        const float Scale = LockedTarget && HeldTrackingDistance > 1.f ? TrackingDistance / HeldTrackingDistance : 1.f;
        const float DeltaYaw = FMath::FindDeltaAngleDegrees(HeldTrackingYaw, TrackingYaw);
        AimPoint = Anchor + (Ship->FireControl->AimPoint - HeldTrackingPosition).RotateAngleAxis(DeltaYaw, FVector::UpVector) * Scale;
        Ship->FireControl->AimPoint = AimPoint;
        HeldAimYaw = FRotator::NormalizeAxis(HeldAimYaw + DeltaYaw);
        HeldTrackingPosition = Anchor;
        HeldTrackingYaw = TrackingYaw;
        HeldTrackingDistance = TrackingDistance;
        return;
    }
    if (!bGunAimRMB && !bScopeAimLatched) return;
    const FVector Origin = Ship->Camera->GetComponentLocation();
    const FVector CameraDirection = Ship->Camera->GetForwardVector();
    const double MaxRange = Ship->Definition->MaxRangeMeters * Ship->Definition->WorldCentimetersPerMeter;
    double Distance = CameraDirection.Z < -.0001 ? -Origin.Z / CameraDirection.Z : MaxRange;
    Distance = FMath::Clamp(Distance, 5000., MaxRange);
    AimPoint = Origin + CameraDirection * Distance;
    AimPoint.Z = ASeaEnvironment::WaterHeight(AimPoint, GetWorld()->GetTimeSeconds());
    FCollisionQueryParams Query(SCENE_QUERY_STAT(NavalAim), true, Ship);
    FHitResult LookHit;
    const bool bLookHit = GetWorld()->LineTraceSingleByChannel(LookHit, Origin, AimPoint, ECC_Visibility, Query);
    if (bLookHit) AimPoint = LookHit.ImpactPoint;
    const FVector RawLookPoint = AimPoint;
    const FVector Direction = (RawLookPoint - Origin).GetSafeNormal();

    // Recovered ClientTargeting.updateTargetingPointFromCamera: the selected
    // target supplies a predicted RANGE; the player's ray still supplies bearing.
    // See Research/AIMING_CONTROL_FLOW.md for bytecode offsets and limits.
    if (LockedTarget)
    {
        const FVector TargetPosition = LockedTarget->GetActorLocation();
        FVector TargetVelocity = LockedTarget->GetVelocity();
        TargetVelocity.Z = 0.;
        const double TargetRange = FVector::Dist2D(Ship->GetActorLocation(), TargetPosition);
        LeadSolveCountdown -= Dt;
        if (TargetVelocity.SizeSquared2D() > 1. && LeadSolveCountdown <= 0.f)
        {
            FVector UnusedVelocity;
            const FVector GunPosition = Ship->FireControl->Guns.IsEmpty() ? Ship->GetActorLocation() : Ship->FireControl->Muzzle(0, 0);
            TargetFlightSeconds = 0.f;
            UShipFireControlComponent::SolveTrajectory(TargetPosition - GunPosition, *Ship->Definition, UnusedVelocity, TargetFlightSeconds);
            LeadSolveCountdown = .1f;
        }
        // AimAssist.getAimPointFast makes one time-of-flight correction. The demo
        // uses its own seconds/centimetres rather than WoWS server-speed encoding.
        double LeadTime = TargetFlightSeconds;
        if (TargetRange > 1.)
            LeadTime *= FVector::Dist2D(Ship->GetActorLocation(), TargetPosition + TargetVelocity * LeadTime) / TargetRange;
        const FVector PredictedTarget = TargetPosition + TargetVelocity * LeadTime;
        const double HorizontalDirection = Direction.Size2D();
        if (HorizontalDirection > .001)
        {
            FVector Assisted = Origin + Direction * (FVector::Distance(Origin, PredictedTarget) / HorizontalDirection);
            if (bLookHit && LookHit.GetActor() == LockedTarget)
                Assisted += Direction * FVector::DotProduct(Direction, RawLookPoint - TargetPosition);

            // The source uses calm sea y=0 and target.height; this scene adapts
            // those bounds to animated water and the imported mesh's world bounds.
            const double SeaHeight = ASeaEnvironment::WaterHeight(Assisted, GetWorld()->GetTimeSeconds());
            const double TargetTop = FMath::Max(LockedTarget->HullVisual->Bounds.GetBox().Max.Z,
                LockedTarget->HullCollision->Bounds.GetBox().Max.Z);
            if (Assisted.Z >= SeaHeight && Assisted.Z <= TargetTop)
                AimPoint = Assisted;
            else if (Assisted.Z < SeaHeight && Origin.Z > SeaHeight)
                AimPoint = FMath::Lerp(Origin, Assisted, (Origin.Z - SeaHeight) / (Origin.Z - Assisted.Z));
        }
    }

    // The demo has a bounded firing range even if the camera lies behind the ship.
    const FVector AimOffset = AimPoint - Ship->GetActorLocation();
    if (AimOffset.Size2D() > MaxRange)
    {
        AimPoint = Ship->GetActorLocation() + AimOffset * (MaxRange / AimOffset.Size2D());
        AimPoint.Z = ASeaEnvironment::WaterHeight(AimPoint, GetWorld()->GetTimeSeconds());
    }
    FHitResult Hit;
    if (GetWorld()->LineTraceSingleByChannel(Hit, Origin, AimPoint, ECC_Visibility, Query))
        AimPoint = Hit.ImpactPoint;
    Ship->FireControl->AimPoint = AimPoint;
}

ANavalTrialGameMode::ANavalTrialGameMode()
{
    DefaultPawnClass = ANavalShip::StaticClass();
    PlayerControllerClass = ANavalPlayerController::StaticClass();
    HUDClass = ANavalTrialHUD::StaticClass();
}

APawn* ANavalTrialGameMode::SpawnDefaultPawnFor_Implementation(AController* NewPlayer, AActor* StartSpot)
{
    FActorSpawnParameters Parameters;
    Parameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    return GetWorld()->SpawnActor<ANavalShip>(FVector(-110000, -80000, 0), FRotator(0, 20, 0), Parameters);
}

void ANavalTrialGameMode::StartPlay()
{
    GetWorld()->SpawnActor<ASeaEnvironment>();
    const FTransform Transform(FRotator(0, 20, 0), FVector(-70000, 25000, 0));
    ANavalShip* Target = GetWorld()->SpawnActorDeferred<ANavalShip>(ANavalShip::StaticClass(), Transform);
    Target->bEnemy = true;
    UGameplayStatics::FinishSpawningActor(Target, Transform);
    Super::StartPlay();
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
            int Phase = 0;
            double StartWallTime = FPlatformTime::Seconds();
            double PhaseStartTime = 0.;
            double LastTrailSample = 0.;
            uint64 StartFrame = 0;
            FTimerHandle Timer;
            TWeakObjectPtr<ACameraActor> Camera;
            TArray<FVector> Trail;
            FString Paths[24];
            FVector FixedAnchor;
            FDateTime PreviousTimestamps[24];
        };
        const TSharedRef<FVisualTrialState> State = MakeShared<FVisualTrialState>();
        const TWeakObjectPtr<ANavalShip> VisualTarget = Target;
        const bool bStraightWake = FParse::Param(FCommandLine::Get(), TEXT("WakeStraightTest"));
        const bool bFoamEvolution = FParse::Param(FCommandLine::Get(), TEXT("FoamEvolutionTest"));
        const bool bFarOcean = FParse::Param(FCommandLine::Get(), TEXT("FarOceanVisualTest"));
        const int CaptureCount = bFoamEvolution ? 24 : 3;
        const bool bOpenWaterFoamView = bFoamEvolution || FParse::Param(FCommandLine::Get(), TEXT("OpenWaterFoamView"));
        GetWorld()->GetTimerManager().SetTimer(State->Timer, FTimerDelegate::CreateWeakLambda(this, [this, State, VisualTarget, bOpenWaterFoamView, bFoamEvolution, bFarOcean, CaptureCount, bStraightWake]()
        {
            // ClearTimer can destroy its delegate; keep captured state alive until return.
            const TSharedRef<FVisualTrialState> LiveState = State;
            const double Now = FPlatformTime::Seconds();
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
                LiveState->StartFrame = GFrameCounter;
                LiveState->bInitialized = true;
                const TCHAR* Names[] = {TEXT("NavalHullFixed.png"), TEXT("NavalWakeFFT.png"), TEXT("NavalOceanFFT.png")};
                for (int Index = 0; Index < CaptureCount; ++Index)
                {
                    const FString Name = bFoamEvolution ? FString::Printf(TEXT("FoamEvolution_%02d.png"), Index)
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
                Player->SetActorLocation(bFarOcean ? FVector(100000000., 100000000., 0.)
                    : FVector(-180000., -160000., 0.), false, nullptr, ETeleportType::TeleportPhysics);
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
                if (ANavalShip* Enemy = VisualTarget.Get())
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
            const FVector Position = bFoamEvolution ? LiveState->FixedAnchor : Player->GetActorLocation();
            const FVector Forward = FRotator(0, Player->GetActorRotation().Yaw, 0).Vector();
            const FVector Right(-Forward.Y, Forward.X, 0);
            if (Now - LiveState->LastTrailSample >= .25)
            {
                LiveState->Trail.Add(Position);
                if (LiveState->Trail.Num() > 160) LiveState->Trail.RemoveAt(0);
                LiveState->LastTrailSample = Now;
            }
            const int ViewPhase = bFoamEvolution || bFarOcean ? 0 : FMath::Min(LiveState->Phase, 2);
            FVector CameraPosition;
            FRotator CameraRotation;
            if (bOpenWaterFoamView && ViewPhase != 2)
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
                        const FLinearColor Sun = Sea->Profile->SolarAngles;
                        const FVector Horizontal = FRotator(0, Sun.R, 0).Vector();
                        CameraPosition = Position - Horizontal*32000.;
                        CameraPosition.Z = 32000.*FMath::Tan(FMath::DegreesToRadians(Sun.G));
                        CameraRotation = (Position-CameraPosition).Rotation();
                    }
                }
                Camera->GetCameraComponent()->SetFieldOfView(65.f);
            }
            Camera->SetActorLocationAndRotation(CameraPosition, CameraRotation);
            if (Controller->GetViewTarget() != Camera) Controller->SetViewTargetWithBlend(Camera, 0.f);
            if (Controller->PlayerCameraManager) Controller->PlayerCameraManager->UpdateCamera(0.f);

            if (LiveState->bWaitingForScreenshot && !FScreenshotRequest::IsScreenshotRequested())
            {
                LiveState->bWaitingForScreenshot = false;
                ++LiveState->Phase;
                LiveState->PhaseStartTime = Now;
            }
            if (LiveState->Phase < CaptureCount && !LiveState->bWaitingForScreenshot && !FScreenshotRequest::IsScreenshotRequested()
                && Now - LiveState->PhaseStartTime >= (bFarOcean ? 3.0 : bFoamEvolution && LiveState->Phase > 0 ? 1.0 : 12.0))
            {
                FScreenshotRequest::RequestScreenshot(LiveState->Paths[LiveState->Phase], false, false);
                LiveState->bWaitingForScreenshot = true;
                const uint64 Frames = GFrameCounter - LiveState->StartFrame;
                const double Elapsed = Now - LiveState->StartWallTime;
                UE_LOG(LogTemp, Display, TEXT("NAVAL_VISUAL_CAPTURE phase=%d path=%s elapsed=%.2fs avg_frame_ms=%.2f speed=%.2fkn"),
                    LiveState->Phase, *LiveState->Paths[LiveState->Phase], Elapsed, Frames ? Elapsed * 1000. / Frames : 0., Player->Motion->GetSpeedKnots());
            }
            if (LiveState->Phase >= CaptureCount && Now - LiveState->PhaseStartTime >= 9.)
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
