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
#include "Misc/Paths.h"
#include "TimerManager.h"
#include "CoreGlobals.h"
#include "UnrealClient.h"
#include "HAL/FileManager.h"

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
        if (State.Controller->bBinocular != bScope) return TEXT("scope toggle state disagrees with camera");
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
        if (bScope && State.Ship->CameraArm->GetRelativeLocation().Z < 5000.f)
            return FString::Printf(TEXT("scope observer was not elevated: %.3f cm"), State.Ship->CameraArm->GetRelativeLocation().Z);
        return FString();
    }

    void BuildSteps(FNavalInputState& State)
    {
        Add(State, TEXT("initial STOP and navigation camera"), [](FNavalInputState&) {}, [](FNavalInputState& S)
        {
            if (S.Ship->Motion->Gear != 0) return FString(TEXT("initial gear is not STOP"));
            return CheckScope(S, false, 1.f);
        }, .25);
        Add(State, TEXT("dispersion envelope expands with range"), [](FNavalInputState&) {}, [](FNavalInputState& S)
        {
            const UShipDefinition& Definition = *S.Ship->Definition;
            const double Units = Definition.WorldCentimetersPerMeter;
            const FVector2D Near = UShipFireControlComponent::DispersionRadiiCm(Definition, 1000. * Units);
            const FVector2D Far = UShipFireControlComponent::DispersionRadiiCm(Definition, Definition.MaxRangeMeters * Units);
            return Far.X > Near.X && Far.Y > Near.Y && Near.X > 0. && Near.Y > 0.
                ? FString() : FString(TEXT("shell landing envelope did not grow in both axes"));
        });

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

        Add(State, TEXT("idle camera leaves main guns parked"), [](FNavalInputState& S)
        {
            S.HeldPoint = S.Ship->FireControl->AimPoint;
            S.OldTacticalYaw = S.Ship->FireControl->Guns[0].YawPivot->GetRelativeRotation().Yaw;
            Send(S, EKeys::MouseX, IE_Axis, 800.f);
        }, [](FNavalInputState& S)
        {
            if (S.Ship->FireControl->bAimEnabled) return FString(TEXT("main guns track the idle camera"));
            const double Drift = FVector::Distance(S.HeldPoint, S.Ship->FireControl->AimPoint);
            if (Drift > 1.) return FString::Printf(TEXT("idle aim drift %.3f cm"), Drift);
            return ExpectNear(TEXT("parked turret yaw"), S.Ship->FireControl->Guns[0].YawPivot->GetRelativeRotation().Yaw,
                S.OldTacticalYaw, .01);
        }, .25);
        Add(State, TEXT("RMB hold enables main gun tracking"), [](FNavalInputState& S)
        {
            Send(S, EKeys::RightMouseButton, IE_Pressed, 1.f);
        }, [](FNavalInputState& S)
        {
            return S.Ship->FireControl->bAimEnabled ? FString() : FString(TEXT("RMB did not enable aiming"));
        }, .25);
        Add(State, TEXT("RMB release parks main guns"), [](FNavalInputState& S)
        {
            Send(S, EKeys::RightMouseButton, IE_Released, 0.f);
            S.HeldPoint = S.Ship->FireControl->AimPoint;
        }, [](FNavalInputState& S)
        {
            if (S.Ship->FireControl->bAimEnabled) return FString(TEXT("RMB release left aiming active"));
            return ExpectNear(TEXT("held aim point"), FVector::Distance(S.HeldPoint, S.Ship->FireControl->AimPoint), 0., 1.);
        }, .2);
        Add(State, TEXT("Shift tap enters elevated scope and gun aim"), [](FNavalInputState& S)
        {
            Send(S, EKeys::LeftShift, IE_Pressed, 1.f);
        }, [](FNavalInputState& S)
        {
            if (!S.Ship->FireControl->bAimEnabled) return FString(TEXT("Shift did not enable aiming"));
            return CheckScope(S, true, 3.5f);
        }, 1.15);
        Add(State, TEXT("Shift release leaves scope and aim latched"), [](FNavalInputState& S)
        {
            Send(S, EKeys::LeftShift, IE_Released, 0.f);
        }, [](FNavalInputState& S)
        {
            if (!S.Ship->FireControl->bAimEnabled) return FString(TEXT("Shift release stopped latched aim"));
            return CheckScope(S, true, 3.5f);
        }, .2);
        if (FParse::Param(FCommandLine::Get(), TEXT("NavalSightCapture")))
            Add(State, TEXT("capture elevated horizontal sight"), [](FNavalInputState&)
            {
                FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir() / TEXT("NavalScopeSight.png"), false, false);
            }, [](FNavalInputState&)
            {
                return IFileManager::Get().FileSize(*(FPaths::ProjectSavedDir() / TEXT("NavalScopeSight.png"))) > 0
                    ? FString() : FString(TEXT("scope sight screenshot was not written"));
            }, .7);
        auto Wheel = [&State](float Delta, float Zoom)
        {
            Add(State, FString::Printf(TEXT("MouseWheelAxis %.0f -> %.1fx actual FOV"), Delta, Zoom),
                [Delta](FNavalInputState& S) { Send(S, EKeys::MouseWheelAxis, IE_Axis, Delta); },
                [Zoom](FNavalInputState& S) { return CheckScope(S, true, Zoom); }, .8);
        };
        Wheel(-1.f, 2.f); Wheel(-1.f, 2.f);
        Wheel(1.f, 3.5f); Wheel(1.f, 6.f); Wheel(1.f, 12.f); Wheel(1.f, 12.f);
        Wheel(-1.f, 6.f); Wheel(-1.f, 3.5f);
        Add(State, TEXT("second Shift tap returns to navigation"), [](FNavalInputState& S)
        {
            Send(S, EKeys::LeftShift, IE_Pressed, 1.f);
        }, [](FNavalInputState& S)
        {
            if (S.Ship->FireControl->bAimEnabled) return FString(TEXT("second Shift press left aiming active"));
            return CheckScope(S, false, 1.f);
        }, 1.);
        Add(State, TEXT("second Shift release remains in navigation"), [](FNavalInputState& S)
        {
            Send(S, EKeys::LeftShift, IE_Released, 0.f);
        }, [](FNavalInputState& S)
        {
            if (S.Ship->FireControl->bAimEnabled) return FString(TEXT("second Shift release restarted aim"));
            return CheckScope(S, false, 1.f);
        });
        Add(State, TEXT("B toggles optional scope"), [](FNavalInputState& S) { Tap(S, EKeys::B); },
            [](FNavalInputState& S) { return CheckScope(S, true, 3.5f); }, 1.);
        Add(State, TEXT("B closes optional scope"), [](FNavalInputState& S) { Tap(S, EKeys::B); },
            [](FNavalInputState& S) { return CheckScope(S, false, 1.f); }, 1.);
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
        Add(State, TEXT("W pans tactical camera without changing ship speed"), [](FNavalInputState& S)
        {
            S.BeforeMoveShip = S.Ship->CameraArm->TargetOffset;
            Send(S, EKeys::W, IE_Pressed, 1.f);
        }, [](FNavalInputState& S)
        {
            Send(S, EKeys::W, IE_Released, 0.f);
            if (S.Ship->Motion->Gear != 0) return FString(TEXT("W changed tactical engine order"));
            return FVector::Dist2D(S.BeforeMoveShip, S.Ship->CameraArm->TargetOffset) > 100.
                ? FString() : FString(TEXT("W did not pan tactical camera"));
        }, .2);
        Add(State, TEXT("A pans tactical camera without steering"), [](FNavalInputState& S)
        {
            S.BeforeMoveShip = S.Ship->CameraArm->TargetOffset;
            Send(S, EKeys::A, IE_Pressed, 1.f);
        }, [](FNavalInputState& S)
        {
            Send(S, EKeys::A, IE_Released, 0.f);
            if (FMath::Abs(S.Ship->Motion->GetOrderedRudder()) > .001f) return FString(TEXT("A steered ship in tactical mode"));
            return FVector::Dist2D(S.BeforeMoveShip, S.Ship->CameraArm->TargetOffset) > 100.
                ? FString() : FString(TEXT("A did not pan tactical camera"));
        }, .2);
        Add(State, TEXT("G recenters tactical camera on ship"), [](FNavalInputState& S)
        {
            S.Controller->SetMouseLocation(2, 2);
            Tap(S, EKeys::G);
        },
            [](FNavalInputState& S)
            {
                const FString OffsetError = ExpectNear(TEXT("camera pan after G"), S.Ship->CameraArm->TargetOffset.Size2D(), 0., 1.);
                if (!OffsetError.IsEmpty()) return OffsetError;
                float X = 0.f, Y = 0.f;
                int32 Width = 0, Height = 0;
                S.Controller->GetViewportSize(Width, Height);
                if (S.Controller->GetMousePosition(X, Y) && Width > 0 && Height > 0
                    && FVector2D::Distance(FVector2D(X, Y), FVector2D(Width * .5f, Height * .5f)) > 2.)
                    return FString(TEXT("G left cursor at screen edge, so camera can drift again"));
                return FString();
            });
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
        if (FParse::Param(FCommandLine::Get(), TEXT("NavalSightCapture")))
            Add(State, TEXT("capture numbered reload circles"), [](FNavalInputState& S)
            {
                S.Controller->bTacticalAimSet = true;
                S.Controller->TacticalAimPoint = S.Target->GetActorLocation();
                for (FNavalGunState& Gun : S.Ship->FireControl->Guns)
                    Gun.ReloadRemaining = S.Ship->Definition->ReloadSeconds * .5f;
                FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir() / TEXT("NavalTacticalSight.png"), false, false);
            }, [](FNavalInputState&)
            {
                return IFileManager::Get().FileSize(*(FPaths::ProjectSavedDir() / TEXT("NavalTacticalSight.png"))) > 0
                    ? FString() : FString(TEXT("tactical sight screenshot was not written"));
            }, .7);
        Add(State, TEXT("M restores sight mode"), [](FNavalInputState& S) { Tap(S, EKeys::M); },
            [](FNavalInputState& S)
            {
                if (S.Controller->bTacticalMode) return FString(TEXT("M did not restore sight mode"));
                if (S.Ship->FireControl->bAimEnabled) return FString(TEXT("ship view started tracking guns without RMB or Shift"));
                float X = 0.f, Y = 0.f;
                int32 Width = 0, Height = 0;
                S.Controller->GetViewportSize(Width, Height);
                if (S.Controller->GetMousePosition(X, Y) && Width > 0 && Height > 0
                    && FVector2D::Distance(FVector2D(X, Y), FVector2D(Width * .5f, Height * .5f)) > 2.)
                    return FString(TEXT("ship-view cursor did not recenter"));
                return FString();
            }, .15);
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
