#include "NavalInputChecks.h"

#include "ShipSystems.h"
#include "Camera/CameraComponent.h"
#include "Components/BoxComponent.h"
#include "Components/InputComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerInput.h"
#include "GameFramework/SpringArmComponent.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "InputKeyEventArgs.h"
#include "InputCoreTypes.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "TimerManager.h"
#include "CoreGlobals.h"

namespace
{
    struct FNavalInputState;

    struct FInputCheckStep
    {
        FString Name;
        TFunction<void(FNavalInputState&)> Begin;
        TFunction<FString(FNavalInputState&)> Check;
        double SettleSeconds = .08;
        uint64 SettleFrames = 2;
    };

    struct FNavalInputState
    {
        FTimerHandle Timer;
        TWeakObjectPtr<ANavalPlayerController> Controller;
        TWeakObjectPtr<ANavalShip> Ship;
        TWeakObjectPtr<ANavalShip> Target;
        TArray<FInputCheckStep> Steps;
        TArray<FKey> PendingKeyReleases;
        int Step = -1;
        uint64 StepFrame = 0;
        uint64 LastFrame = MAX_uint64;
        double StepTime = 0.;
        double StartWallTime = FPlatformTime::Seconds();
        bool bInitialized = false;
        bool bFinished = false;
        FVector HeldPoint = FVector::ZeroVector;
        FVector ExpectedRestoredPoint = FVector::ZeroVector;
        FVector OldCameraForward = FVector::ForwardVector;
        FVector BeforeMoveShip = FVector::ZeroVector;
        double ExpectedMouseYaw = 0.;
        double OldTacticalYaw = 0.;
        float OldLockedRudder = 0.f;
    };

    void Send(FNavalInputState& State, const FKey& Key, EInputEvent Event, float Amount)
    {
        // UE's simulated-event constructor supplies a valid timestamp and sample
        // count, while entering the same InputKey/PlayerInput path as hardware.
        State.Controller->InputKey(FInputKeyEventArgs::CreateSimulated(Key, Event, Amount));
    }

    void Tap(FNavalInputState& State, const FKey& Key)
    {
        Send(State, Key, IE_Pressed, 1.f);
        State.PendingKeyReleases.AddUnique(Key);
    }

    void Add(FNavalInputState& State, const FString& Name,
        TFunction<void(FNavalInputState&)> Begin, TFunction<FString(FNavalInputState&)> Check,
        double Seconds = .08, uint64 Frames = 2)
    {
        FInputCheckStep Step;
        Step.Name = Name;
        Step.Begin = MoveTemp(Begin);
        Step.Check = MoveTemp(Check);
        Step.SettleSeconds = Seconds;
        Step.SettleFrames = Frames;
        State.Steps.Add(MoveTemp(Step));
    }

    FString ExpectNear(const TCHAR* Name, double Actual, double Expected, double Tolerance = .001)
    {
        return FMath::IsFinite(Actual) && FMath::Abs(Actual - Expected) <= Tolerance
            ? FString() : FString::Printf(TEXT("%s actual=%.6f expected=%.6f tolerance=%.6f"), Name, Actual, Expected, Tolerance);
    }

    FString CheckScope(FNavalInputState& State, bool bScope, float Magnification)
    {
        if (State.Controller->bBinocular != bScope) return TEXT("Shift did not toggle scope state");
        if (bScope)
        {
            const FString MagnificationError = ExpectNear(TEXT("scope magnification"), State.Controller->GetScopeMagnification(), Magnification);
            if (!MagnificationError.IsEmpty()) return MagnificationError;
        }
        const double Fov = bScope ? FMath::RadiansToDegrees(2. * FMath::Atan(FMath::Tan(FMath::DegreesToRadians(37.5)) / Magnification)) : 75.;
        const FString FovError = ExpectNear(TEXT("actual Camera FOV"), State.Ship->Camera->FieldOfView, Fov, .15);
        if (!FovError.IsEmpty()) return FovError;
        if (bScope && State.Ship->CameraArm->TargetArmLength > 80.f)
            return FString::Printf(TEXT("scope spring arm did not retract: %.3f cm"), State.Ship->CameraArm->TargetArmLength);
        return FString();
    }

    void BuildSteps(FNavalInputState& State)
    {
        Add(State, TEXT("initial STOP and navigation camera"), [](FNavalInputState&) {}, [](FNavalInputState& S)
        {
            if (S.Ship->Motion->Gear != 0) return FString(TEXT("initial gear is not STOP"));
            return CheckScope(S, false, 1.f);
        }, .25);

        auto Gear = [&State](const FKey& Key, int Expected)
        {
            Add(State, FString::Printf(TEXT("%s gear=%d"), *Key.ToString(), Expected),
                [Key](FNavalInputState& S) { Tap(S, Key); },
                [Expected](FNavalInputState& S) { return ExpectNear(TEXT("gear"), S.Ship->Motion->Gear, Expected); });
        };
        for (int GearIndex = 1; GearIndex <= 4; ++GearIndex) Gear(EKeys::W, GearIndex);
        Gear(EKeys::W, 4);
        for (int GearIndex = 3; GearIndex >= -1; --GearIndex) Gear(EKeys::S, GearIndex);
        Gear(EKeys::S, -1);
        Gear(EKeys::W, 0);

        auto Rudder = [&State](const FKey& Key, float Expected)
        {
            Add(State, FString::Printf(TEXT("%s locked rudder=%.1f"), *Key.ToString(), Expected),
                [Key](FNavalInputState& S) { Tap(S, Key); }, [Expected](FNavalInputState& S)
                {
                    const FString LockError = ExpectNear(TEXT("locked rudder"), S.Ship->Motion->LockedRudder, Expected);
                    return LockError.IsEmpty() ? ExpectNear(TEXT("ordered rudder"), S.Ship->Motion->GetOrderedRudder(), Expected) : LockError;
                });
        };
        Rudder(EKeys::Q, -.5f); Rudder(EKeys::Q, -1.f); Rudder(EKeys::Q, -1.f);
        Rudder(EKeys::E, -.5f); Rudder(EKeys::E, 0.f); Rudder(EKeys::E, .5f);
        Rudder(EKeys::E, 1.f); Rudder(EKeys::E, 1.f);
        Rudder(EKeys::Q, .5f); Rudder(EKeys::Q, 0.f);

        Add(State, TEXT("Shift enter default 3.5x"), [](FNavalInputState& S) { Tap(S, EKeys::LeftShift); },
            [](FNavalInputState& S) { return CheckScope(S, true, 3.5f); }, 1.15);
        auto Wheel = [&State](float Delta, float Zoom)
        {
            Add(State, FString::Printf(TEXT("MouseWheelAxis %.0f -> %.1fx actual FOV"), Delta, Zoom),
                [Delta](FNavalInputState& S) { Send(S, EKeys::MouseWheelAxis, IE_Axis, Delta); },
                [Zoom](FNavalInputState& S) { return CheckScope(S, true, Zoom); }, .8);
        };
        Wheel(-1.f, 2.f); Wheel(-1.f, 2.f);
        Wheel(1.f, 3.5f); Wheel(1.f, 6.f); Wheel(1.f, 12.f); Wheel(1.f, 12.f);
        Wheel(-1.f, 6.f); Wheel(-1.f, 3.5f);
        Add(State, TEXT("Shift leave scope 75deg"), [](FNavalInputState& S) { Tap(S, EKeys::LeftShift); },
            [](FNavalInputState& S) { return CheckScope(S, false, 1.f); }, 1.);

        Add(State, TEXT("scope aiming fixture"), [](FNavalInputState& S)
        {
            // A stable selected-target anchor and above-water point isolate the
            // input restoration from stochastic animated-water intersections.
            // No private controller method or test-only product API is involved.
            S.Controller->LockedTarget = S.Target.Get();
            const double Height = FMath::Clamp(double(S.Target->HullVisual->Bounds.GetBox().Max.Z) * .5, 500., 1500.);
            S.Ship->FireControl->AimPoint = S.Target->GetActorLocation() + FVector(0, 0, Height);
            Tap(S, EKeys::LeftShift);
        }, [](FNavalInputState& S) { return CheckScope(S, true, 3.5f); }, 1.15);

        Add(State, TEXT("RMB press holds fire-control aim"), [](FNavalInputState& S)
        {
            Send(S, EKeys::RightMouseButton, IE_Pressed, 1.f);
        }, [](FNavalInputState& S)
        {
            if (!S.Controller->bFreeLook) return FString(TEXT("RMB press did not enter free look"));
            S.HeldPoint = S.Ship->FireControl->AimPoint;
            S.OldCameraForward = S.Ship->Camera->GetForwardVector();
            return FString();
        });
        Add(State, TEXT("MouseX changes free camera without moving aim"), [](FNavalInputState& S)
        {
            S.ExpectedMouseYaw = 800. * .07 * .13332 * FMath::Tan(FMath::DegreesToRadians(double(S.Ship->Camera->FieldOfView) * .5))
                / FMath::Tan(FMath::DegreesToRadians(37.5));
            Send(S, EKeys::MouseX, IE_Axis, 800.f);
        }, [](FNavalInputState& S)
        {
            const double PointDrift = FVector::Distance(S.HeldPoint, S.Ship->FireControl->AimPoint);
            if (PointDrift > 1.) return FString::Printf(TEXT("free-look aim drift %.3f cm"), PointDrift);
            const double ActualYaw = FMath::FindDeltaAngleDegrees(S.OldCameraForward.Rotation().Yaw, S.Ship->Camera->GetForwardVector().Rotation().Yaw);
            UE_LOG(LogTemp, Display, TEXT("NAVAL_INPUT_MEASURE mouse_yaw_deg=%.6f expected_single_scale_deg=%.6f"), ActualYaw, S.ExpectedMouseYaw);
            return ExpectNear(TEXT("single-scaled MouseX yaw degrees"), ActualYaw, S.ExpectedMouseYaw, .03);
        });
        Add(State, TEXT("move own ship 200m while holding RMB"), [](FNavalInputState& S)
        {
            S.BeforeMoveShip = S.Ship->GetActorLocation();
            const FVector Away = (S.BeforeMoveShip - S.Target->GetActorLocation()).GetSafeNormal2D();
            S.Ship->SetActorLocation(S.BeforeMoveShip + Away * 20000., false, nullptr, ETeleportType::TeleportPhysics);
        }, [](FNavalInputState& S)
        {
            if (!S.Controller->bFreeLook) return FString(TEXT("free look ended before release"));
            const FString MoveError = ExpectNear(TEXT("own-ship displacement cm"), FVector::Dist2D(S.BeforeMoveShip, S.Ship->GetActorLocation()), 20000., .1);
            if (!MoveError.IsEmpty()) return MoveError;
            const FVector Anchor = S.Target->GetActorLocation();
            const double Ratio = FVector::Distance(Anchor, S.Ship->GetActorLocation()) / FVector::Distance(Anchor, S.BeforeMoveShip);
            const FVector Expected = Anchor + (S.HeldPoint - Anchor) * Ratio;
            const double Drift = FVector::Distance(Expected, S.Ship->FireControl->AimPoint);
            if (Drift > 1.) return FString::Printf(TEXT("target-relative held aim drift %.3f cm"), Drift);
            S.ExpectedRestoredPoint = S.Ship->FireControl->AimPoint;
            return FString();
        });
        Add(State, TEXT("RMB release retains AimPoint and camera ray"), [](FNavalInputState& S)
        {
            Send(S, EKeys::RightMouseButton, IE_Released, 0.f);
        }, [](FNavalInputState& S)
        {
            if (S.Controller->bFreeLook) return FString(TEXT("RMB release did not leave free look"));
            const double PointDrift = FVector::Distance(S.ExpectedRestoredPoint, S.Ship->FireControl->AimPoint);
            if (PointDrift > 1.) return FString::Printf(TEXT("release-frame aim drift %.3f cm"), PointDrift);
            const FVector Delta = S.ExpectedRestoredPoint - S.Ship->Camera->GetComponentLocation();
            const FVector Direction = S.Ship->Camera->GetForwardVector();
            const double Along = FVector::DotProduct(Delta, Direction);
            const double RayMiss = (Delta - Direction * Along).Size();
            if (Along <= 0. || RayMiss > 2.) return FString::Printf(TEXT("restored camera misses held point by %.3f cm, along=%.3f"), RayMiss, Along);
            UE_LOG(LogTemp, Display, TEXT("NAVAL_INPUT_MEASURE release_point_drift_cm=%.6f camera_ray_miss_cm=%.6f"), PointDrift, RayMiss);
            return FString();
        }, 0., 1);
        Add(State, TEXT("AimPoint stable after restoration frames"), [](FNavalInputState&) {}, [](FNavalInputState& S)
        {
            const double Drift = FVector::Distance(S.ExpectedRestoredPoint, S.Ship->FireControl->AimPoint);
            UE_LOG(LogTemp, Display, TEXT("NAVAL_INPUT_MEASURE settled_aim_drift_cm=%.6f"), Drift);
            // Range assistance legitimately recalculates the selected-target
            // slant distance. The fixture limits that change to well below 2 m.
            return Drift <= 200. ? FString() : FString::Printf(TEXT("settled aim changed by %.3f cm"), Drift);
        }, .35, 4);

        Add(State, TEXT("LMB press reaches fire control"), [](FNavalInputState& S) { Send(S, EKeys::LeftMouseButton, IE_Pressed, 1.f); },
            [](FNavalInputState& S) { return S.Ship->FireControl->bFiring ? FString() : FString(TEXT("LMB press did not set firing")); }, 0., 1);
        Add(State, TEXT("LMB release reaches fire control"), [](FNavalInputState& S) { Send(S, EKeys::LeftMouseButton, IE_Released, 0.f); },
            [](FNavalInputState& S)
            {
                int Reloading = 0;
                for (const FNavalGunState& Gun : S.Ship->FireControl->Guns) if (Gun.ReloadRemaining > 0.f) ++Reloading;
                UE_LOG(LogTemp, Display, TEXT("NAVAL_INPUT_MEASURE fire_input_seen=1 reloading_mounts=%d hits=%d (no hit assertion)"), Reloading, S.Ship->TotalHits);
                return S.Ship->FireControl->bFiring ? FString(TEXT("LMB release did not clear firing")) : FString();
            }, 0., 1);

        Add(State, TEXT("M enters tactical mode"), [](FNavalInputState& S) { Tap(S, EKeys::M); },
            [](FNavalInputState& S) { return S.Controller->bTacticalMode ? FString() : FString(TEXT("M did not switch to tactical mode")); }, .15);
        Add(State, TEXT("F advances tactical engine order"), [](FNavalInputState& S) { Tap(S, EKeys::F); },
            [](FNavalInputState& S) { return ExpectNear(TEXT("tactical gear"), S.Ship->Motion->Gear, 1); });
        Add(State, TEXT("V reduces tactical engine order"), [](FNavalInputState& S) { Tap(S, EKeys::V); },
            [](FNavalInputState& S) { return ExpectNear(TEXT("tactical gear"), S.Ship->Motion->Gear, 0); });
        Add(State, TEXT("Q orbits tactical camera without steering"), [](FNavalInputState& S)
        {
            S.OldTacticalYaw = S.Ship->CameraArm->GetComponentRotation().Yaw;
            S.OldLockedRudder = S.Ship->Motion->LockedRudder;
            Send(S, EKeys::Q, IE_Pressed, 1.f);
        }, [](FNavalInputState& S)
        {
            Send(S, EKeys::Q, IE_Released, 0.f);
            const double Turn = FMath::FindDeltaAngleDegrees(S.OldTacticalYaw, S.Ship->CameraArm->GetComponentRotation().Yaw);
            if (Turn >= -2.) return FString::Printf(TEXT("Q camera turn %.3f degrees"), Turn);
            return ExpectNear(TEXT("Q leaves helm unchanged"), S.Ship->Motion->LockedRudder, S.OldLockedRudder);
        }, .2);
        Add(State, TEXT("E orbits tactical camera without steering"), [](FNavalInputState& S)
        {
            S.OldTacticalYaw = S.Ship->CameraArm->GetComponentRotation().Yaw;
            S.OldLockedRudder = S.Ship->Motion->LockedRudder;
            Send(S, EKeys::E, IE_Pressed, 1.f);
        }, [](FNavalInputState& S)
        {
            Send(S, EKeys::E, IE_Released, 0.f);
            const double Turn = FMath::FindDeltaAngleDegrees(S.OldTacticalYaw, S.Ship->CameraArm->GetComponentRotation().Yaw);
            if (Turn <= 2.) return FString::Printf(TEXT("E camera turn %.3f degrees"), Turn);
            return ExpectNear(TEXT("E leaves helm unchanged"), S.Ship->Motion->LockedRudder, S.OldLockedRudder);
        }, .2);
        Add(State, TEXT("space keeps tactical salvo while mounts traverse"), [](FNavalInputState& S)
        {
            S.Ship->FireControl->CancelPendingFire();
            S.Ship->FireControl->AimPoint = S.Target->GetActorLocation() + FVector(0, 0, 200);
            for (FNavalGunState& Gun : S.Ship->FireControl->Guns)
            {
                Gun.ReloadRemaining = 0.f;
                Gun.bAligned = false;
                Gun.YawPivot->SetRelativeRotation(FRotator(0, Gun.YawPivot->GetRelativeRotation().Yaw + 15.f, 0));
            }
            Tap(S, EKeys::SpaceBar);
        }, [](FNavalInputState& S)
        {
            return S.Ship->FireControl->HasQueuedFire() ? FString() : FString(TEXT("salvo request expired during traverse"));
        }, .35);
        Add(State, TEXT("queued tactical salvo fires after alignment"), [](FNavalInputState&) {},
            [](FNavalInputState& S)
            {
                int Reloading = 0;
                for (const FNavalGunState& Gun : S.Ship->FireControl->Guns)
                    if (Gun.ReloadRemaining > 0.f) ++Reloading;
                const FString Error = Reloading > 0 ? FString() : FString(TEXT("no mount fired after reaching aim"));
                S.Ship->FireControl->CancelPendingFire();
                return Error;
            }, 2.5);
        Add(State, TEXT("M restores sight mode"), [](FNavalInputState& S) { Tap(S, EKeys::M); },
            [](FNavalInputState& S) { return !S.Controller->bTacticalMode ? FString() : FString(TEXT("M did not restore sight mode")); }, .15);
    }

    void Finish(FNavalInputState& State, UWorld& World, const FString& Error)
    {
        if (State.bFinished) return;
        State.bFinished = true;
        const int CheckCount = State.Steps.Num();
        const int FailedStep = State.Step;
        const double Elapsed = FPlatformTime::Seconds() - State.StartWallTime;
        const FString ErrorCopy = Error;
        const bool bSuccess = ErrorCopy.IsEmpty();
        World.GetTimerManager().ClearTimer(State.Timer);
        // ClearTimer may destroy the executing delegate. Everything below is a
        // local snapshot; the caller also owns State until its callback returns.
        if (bSuccess)
        {
            UE_LOG(LogTemp, Display, TEXT("NAVAL_INPUT_PASS checks=%d elapsed_wall_s=%.3f input_path=PlayerController.InputKey"), CheckCount, Elapsed);
        }
        else
        {
            UE_LOG(LogTemp, Error, TEXT("NAVAL_INPUT_FAIL step=%d elapsed_wall_s=%.3f reason=%s"), FailedStep, Elapsed, *ErrorCopy);
        }
        FPlatformMisc::RequestExitWithStatus(false, bSuccess ? 0 : 1);
    }
}

void StartNavalInputChecks(UWorld* World)
{
    if (!World || !FParse::Param(FCommandLine::Get(), TEXT("NavalInputTest"))) return;
    const TSharedRef<FNavalInputState> State = MakeShared<FNavalInputState>();
    FTimerManagerTimerParameters Parameters;
    Parameters.bLoop = true;
    Parameters.bMaxOncePerFrame = true;
    Parameters.FirstDelay = .01f;
    World->GetTimerManager().SetTimer(State->Timer, FTimerDelegate::CreateWeakLambda(World, [World, State]()
    {
        // The timer owns the capture. Retain a separate local strong reference
        // before Finish can clear the timer and destroy this delegate mid-call.
        const TSharedRef<FNavalInputState> LiveState = State;
        if (LiveState->bFinished || LiveState->LastFrame == GFrameCounter) return;
        LiveState->LastFrame = GFrameCounter;
        if (FPlatformTime::Seconds() - LiveState->StartWallTime > 24.)
        {
            Finish(*LiveState, *World, TEXT("24 second timeout waiting for input/controller/camera"));
            return;
        }
        if (!LiveState->bInitialized)
        {
            ANavalPlayerController* PC = Cast<ANavalPlayerController>(World->GetFirstPlayerController());
            ANavalShip* Ship = PC ? Cast<ANavalShip>(PC->GetPawn()) : nullptr;
            if (!PC || !PC->PlayerInput || !PC->InputComponent || !Ship || !Ship->Definition) return;
            ANavalShip* Target = nullptr;
            for (TActorIterator<ANavalShip> It(World); It; ++It) if (It->bEnemy) { Target = *It; break; }
            if (!Target) return;
            LiveState->Controller = PC;
            LiveState->Ship = Ship;
            LiveState->Target = Target;
            // This is an input/camera check, not a propulsion or ocean benchmark.
            // Freeze fixture poses; production controller, fire-control and arm
            // still tick. SmokeTest independently exercises real moving hulls.
            Ship->Motion->SetComponentTickEnabled(false);
            Ship->Motion->Velocity = FVector::ZeroVector;
            Ship->SetActorLocationAndRotation(FVector(-250000., -250000., 0.), FRotator::ZeroRotator, false, nullptr, ETeleportType::TeleportPhysics);
            Target->Motion->SetComponentTickEnabled(false);
            Target->SetActorLocationAndRotation(Ship->GetActorLocation() + FRotator(0, 35, 0).Vector() * 100000., FRotator::ZeroRotator,
                false, nullptr, ETeleportType::TeleportPhysics);
            Target->SetActorEnableCollision(false);
            PC->LockedTarget = nullptr;
            BuildSteps(*LiveState);
            LiveState->bInitialized = true;
            UE_LOG(LogTemp, Display, TEXT("NAVAL_INPUT_BEGIN checks=%d fixture_motion_frozen=1 target_collision_disabled=1"), LiveState->Steps.Num());
        }
        if (!LiveState->Controller.IsValid() || !LiveState->Ship.IsValid() || !LiveState->Target.IsValid())
        {
            Finish(*LiveState, *World, TEXT("controller or fixture actor destroyed"));
            return;
        }
        if (LiveState->Step >= 0 && GFrameCounter > LiveState->StepFrame)
        {
            for (const FKey& Key : LiveState->PendingKeyReleases) Send(*LiveState, Key, IE_Released, 0.f);
            LiveState->PendingKeyReleases.Reset();
            const FInputCheckStep& Current = LiveState->Steps[LiveState->Step];
            if (GFrameCounter - LiveState->StepFrame < Current.SettleFrames || World->GetTimeSeconds() - LiveState->StepTime < Current.SettleSeconds) return;
            const FString Error = Current.Check(*LiveState);
            if (!Error.IsEmpty())
            {
                Finish(*LiveState, *World, Current.Name + TEXT(": ") + Error);
                return;
            }
            UE_LOG(LogTemp, Display, TEXT("NAVAL_INPUT_CHECK PASS %s"), *Current.Name);
        }
        ++LiveState->Step;
        if (LiveState->Step >= LiveState->Steps.Num())
        {
            Finish(*LiveState, *World, FString());
            return;
        }
        LiveState->StepFrame = GFrameCounter;
        LiveState->StepTime = World->GetTimeSeconds();
        LiveState->Steps[LiveState->Step].Begin(*LiveState);
    }), .001f, Parameters);
}
