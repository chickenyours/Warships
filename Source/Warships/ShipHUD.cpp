#include "ShipSystems.h"
#include "SeaEnvironment.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/SceneComponent.h"

void ANavalTrialHUD::DrawHUD()
{
    Super::DrawHUD();
    ANavalPlayerController* Controller = Cast<ANavalPlayerController>(PlayerOwner);
    ANavalShip* Ship = Controller ? Cast<ANavalShip>(Controller->GetPawn()) : nullptr;
    if (!Ship || !Ship->Definition || !Canvas) return;
    const float Width = Canvas->SizeX;
    const float Height = Canvas->SizeY;
    const float Scale = FMath::Clamp(Height / 900.f, .65f, 1.8f);
    const FLinearColor White(.86f, .92f, .94f, 1.f);
    const FLinearColor Cyan(.15f, .85f, .81f, 1.f);
    const FLinearColor Red(1.f, .3f, .24f, 1.f);
    const FLinearColor Gold(1.f, .73f, .25f, 1.f);
    const FLinearColor Panel(.015f, .026f, .038f, .8f);
    auto Label = [&](const FString& Text, float X, float Y, FLinearColor Color, float Size = 1.f)
    {
        DrawText(Text, Color, X, Y, GEngine->GetSmallFont(), Scale * Size);
    };
    auto Ring = [&](float X, float Y, float Radius, FLinearColor Color, float Thickness, float Fraction = 1.f)
    {
        constexpr int32 Segments = 32;
        const int32 Visible = FMath::Clamp(FMath::CeilToInt(Fraction * Segments), 0, Segments);
        for (int32 Segment = 0; Segment < Visible; ++Segment)
        {
            const float A = -HALF_PI + 2.f * PI * Segment / Segments;
            const float B = -HALF_PI + 2.f * PI * FMath::Min(Fraction * Segments, float(Segment + 1)) / Segments;
            DrawLine(X + Radius * FMath::Cos(A), Y + Radius * FMath::Sin(A),
                X + Radius * FMath::Cos(B), Y + Radius * FMath::Sin(B), Color, Thickness);
        }
    };
    DrawRect(Panel, 22 * Scale, 20 * Scale, 355 * Scale, 60 * Scale);
    Label(TEXT("STEEL WAKE  /  GUNNERY TRIAL"), 35 * Scale, 28 * Scale, White, 1.2f);
    Label(TEXT("ARCHIPELAGO    |    3 x 2 MAIN BATTERY"), 35 * Scale, 55 * Scale, Cyan, .85f);
    Label(FString::Printf(TEXT("HITS %d     DAMAGE %.0f"), Ship->TotalHits, Ship->TotalDamage), Width - 300 * Scale, 30 * Scale, White);

    const float CenterX = Width * .5f;
    const float CenterY = Height * .5f;
    FLinearColor ReticleColor = Ship->FireControl->bValidSolution ? White : Red;
    if (!Controller->bTacticalMode)
    {
        const int32 Ticks = Controller->bBinocular ? 10 : 4;
        const float Spacing = Controller->bBinocular ? 23.f : 18.f;
        DrawLine(CenterX - (Ticks + .5f) * Spacing * Scale, CenterY,
            CenterX + (Ticks + .5f) * Spacing * Scale, CenterY, ReticleColor, 1.f);
        for (int32 Index = -Ticks; Index <= Ticks; ++Index)
        {
            const float X = CenterX + Index * Spacing * Scale;
            const float Tick = Index == 0 ? 11.f : Index % 2 == 0 ? 7.f : 4.f;
            DrawLine(X, CenterY - Tick * Scale, X, CenterY + Tick * Scale, ReticleColor, Index == 0 ? 2.f : 1.f);
        }
        Ring(CenterX, CenterY, 5.f * Scale, ReticleColor, 1.5f);
    }
    const float Range = FVector::Dist2D(Ship->GetActorLocation(), Ship->FireControl->AimPoint)
        / (Ship->Definition->WorldCentimetersPerMeter * 1000.f);
    bool bAnyTrajectory = false;
    for (const FNavalGunState& Gun : Ship->FireControl->Guns) bAnyTrajectory |= Gun.bTrajectoryValid;
    if (!Controller->bTacticalMode)
        Label(Ship->FireControl->bValidSolution ? FString::Printf(TEXT("%.2f km    %.1f s"), Range, Ship->FireControl->FlightTime)
            : FString::Printf(TEXT("%.2f km    NO SOLUTION"), Range), CenterX - 65 * Scale, CenterY + 20 * Scale, White);
    else
    {
        Label(TEXT("TACTICAL COMMAND"), 35 * Scale, 95 * Scale, Cyan, 1.05f);
        Label(Controller->bNavigationActive ? (Controller->bNavigationBraking ? TEXT("WAYPOINT  /  BRAKING") : TEXT("WAYPOINT  /  STEERING"))
            : TEXT("RIGHT CLICK SEA  /  ORDER COURSE"), 35 * Scale, 119 * Scale, White, .8f);
        Label(Controller->bTacticalAimSet ? (Ship->FireControl->bValidSolution
            ? FString::Printf(TEXT("GUN TARGET %.2f km  /  %.1f s"), Range, Ship->FireControl->FlightTime)
            : FString::Printf(TEXT("GUN TARGET %.2f km  /  %s"), Range,
                bAnyTrajectory ? TEXT("NO FIRING ARC") : TEXT("RANGE / ELEVATION")))
            : TEXT("LEFT CLICK  /  SET GUN TARGET"), 35 * Scale, 140 * Scale, ReticleColor, .8f);
        if (Ship->FireControl->HasQueuedFire())
            Label(TEXT("SALVO QUEUED  /  WAITING FOR MOUNTS"), 35 * Scale, 164 * Scale, Gold, .82f);
        FVector2D ShipScreen, Screen;
        const bool bShipScreen = Controller->ProjectWorldLocationToScreen(Ship->GetActorLocation(), ShipScreen);
        if (Controller->bNavigationActive && Controller->ProjectWorldLocationToScreen(Controller->NavigationPoint, Screen))
        {
            if (bShipScreen) DrawLine(ShipScreen.X, ShipScreen.Y, Screen.X, Screen.Y, Gold, 1.5f);
            DrawLine(Screen.X - 11 * Scale, Screen.Y, Screen.X - 3 * Scale, Screen.Y, Gold, 2.f);
            DrawLine(Screen.X + 3 * Scale, Screen.Y, Screen.X + 11 * Scale, Screen.Y, Gold, 2.f);
            DrawLine(Screen.X, Screen.Y - 11 * Scale, Screen.X, Screen.Y + 11 * Scale, Gold, 2.f);
            Label(TEXT("COURSE"), Screen.X + 14 * Scale, Screen.Y - 15 * Scale, Gold, .8f);
        }
        if (Controller->bTacticalAimSet && Controller->ProjectWorldLocationToScreen(Controller->TacticalAimPoint, Screen))
        {
            if (bShipScreen)
            {
                FLinearColor AimGuide = ReticleColor;
                AimGuide.A = .22f;
                DrawLine(ShipScreen.X, ShipScreen.Y, Screen.X, Screen.Y, AimGuide, 1.f);
            }
            DrawLine(Screen.X - 14 * Scale, Screen.Y, Screen.X - 4 * Scale, Screen.Y, ReticleColor, 2.f);
            DrawLine(Screen.X + 4 * Scale, Screen.Y, Screen.X + 14 * Scale, Screen.Y, ReticleColor, 2.f);
            DrawLine(Screen.X, Screen.Y - 14 * Scale, Screen.X, Screen.Y - 4 * Scale, ReticleColor, 2.f);
            DrawLine(Screen.X, Screen.Y + 4 * Scale, Screen.X, Screen.Y + 14 * Scale, ReticleColor, 2.f);
            Label(TEXT("GUN AIM"), Screen.X + 16 * Scale, Screen.Y + 7 * Scale, ReticleColor, .8f);
            // The outline is the fire-control landing envelope at this range.
            const FVector Forward = (Controller->TacticalAimPoint - Ship->GetActorLocation()).GetSafeNormal2D();
            const FVector Right(-Forward.Y, Forward.X, 0.);
            const FVector2D Radii = UShipFireControlComponent::DispersionRadiiCm(*Ship->Definition,
                FVector::Dist2D(Controller->TacticalAimPoint, Ship->GetActorLocation()));
            FVector2D Previous = FVector2D::ZeroVector;
            bool bPrevious = false;
            for (int32 Segment = 0; Segment <= 32; ++Segment)
            {
                const double Angle = Segment * 2. * PI / 32.;
                const FVector WorldPoint = Controller->TacticalAimPoint
                    + Right * (Radii.X * FMath::Cos(Angle)) + Forward * (Radii.Y * FMath::Sin(Angle));
                FVector2D Current;
                const bool bCurrent = Controller->ProjectWorldLocationToScreen(WorldPoint, Current);
                if (bCurrent && bPrevious)
                {
                    FLinearColor Envelope = ReticleColor;
                    Envelope.A = .28f;
                    DrawLine(Previous.X, Previous.Y, Current.X, Current.Y, Envelope, 1.f);
                }
                Previous = Current;
                bPrevious = bCurrent;
            }
        }
    }
    if (Controller->bBinocular)
        Label(FString::Printf(TEXT("x%.1f   WHEEL ZOOM"), Controller->GetScopeMagnification()), CenterX + 100 * Scale, CenterY + 20 * Scale, Cyan, .8f);
    if (Controller->bFreeLook) Label(TEXT("FREE LOOK / AIM HELD"), CenterX - 80 * Scale, CenterY + 42 * Scale, Gold, .9f);
    // The indicator is screen-space; one water sample anchors all nearby gun
    // directions without repeating the costly CPU spectral query per segment.
    const double GuideSeaZ = Controller->bTacticalMode
        ? ASeaEnvironment::WaterHeight(Ship->GetActorLocation(), GetWorld()->GetTimeSeconds()) + 80. : 0.;
    TArray<FVector2D, TInlineAllocator<4>> ImpactLabelPositions;
    for (int Index = 0; Index < Ship->FireControl->Guns.Num(); ++Index)
    {
        const FNavalGunState& Gun = Ship->FireControl->Guns[Index];
        FVector2D Screen;
        // Show the CURRENT gun direction on the water near the hull. It is a
        // heading aid, while the numbered circles show the simulated impact.
        if (Controller->bTacticalMode && Gun.PitchPivot)
        {
            const FVector Muzzle = Ship->FireControl->Muzzle(Index, 0);
            FVector Start = Muzzle;
            Start.Z = GuideSeaZ;
            const FVector Heading = FVector(Gun.PitchPivot->GetForwardVector().X,
                Gun.PitchPivot->GetForwardVector().Y, 0.).GetSafeNormal();
            const double GuideLength = Gun.bHasPredictedImpact
                ? FMath::Min(35000., FVector::Dist2D(Start, Gun.PredictedImpact)) : 35000.;
            const FLinearColor GuideColor = !Gun.bCanBear ? Red
                : Gun.bAligned && Gun.ReloadRemaining <= 0.f ? Cyan : Gold;
            for (int Segment = 0; Segment < 4; ++Segment)
            {
                FVector A = Start + Heading * (GuideLength * Segment / 4.);
                FVector B = Start + Heading * (GuideLength * (Segment + 1) / 4.);
                FVector2D AScreen, BScreen;
                if (Controller->ProjectWorldLocationToScreen(A, AScreen)
                    && Controller->ProjectWorldLocationToScreen(B, BScreen))
                {
                    FLinearColor SegmentColor = GuideColor;
                    SegmentColor.A = FMath::Lerp(.22f, .05f, (Segment + .5f) / 4.f);
                    DrawLine(AScreen.X, AScreen.Y, BScreen.X, BScreen.Y, SegmentColor, 1.5f * Scale);
                }
            }
        }
        // Tactical markers identify each mount's current predicted impact.
        // The fixed sight-mode scale above remains at screen centre as the hull heaves.
        if (Controller->bTacticalMode && Gun.bHasPredictedImpact
            && Controller->ProjectWorldLocationToScreen(Gun.DisplayedImpact, Screen))
        {
            const FLinearColor Color = !Gun.bCanBear ? Red : Gun.bAligned && Gun.ReloadRemaining <= 0.f ? Cyan : Gold;
            const float Progress = 1.f - FMath::Clamp(Gun.ReloadRemaining / FMath::Max(0.01f, Ship->Definition->ReloadSeconds), 0.f, 1.f);
            FVector2D Marker = Screen;
            FVector2D AimScreen;
            if (Controller->bTacticalAimSet
                && Controller->ProjectWorldLocationToScreen(Controller->TacticalAimPoint, AimScreen)
                && FVector2D::Distance(Marker, AimScreen) < 25.f * Scale)
                Marker.Y += 34.f * Scale;
            const float Push = Screen.X < Width * .65f ? 28.f * Scale : -28.f * Scale;
            for (const FVector2D& PreviousMarker : ImpactLabelPositions)
                if (FVector2D::Distance(Marker, PreviousMarker) < 27.f * Scale)
                    Marker.X = PreviousMarker.X + Push;
            ImpactLabelPositions.Add(Marker);
            if (FVector2D::Distance(Marker, Screen) > 2.f * Scale)
            {
                FLinearColor Leader = Color;
                Leader.A = .45f;
                DrawLine(Screen.X, Screen.Y, Marker.X, Marker.Y, Leader, 1.f * Scale);
            }
            for (int32 Row = -7; Row <= 7; ++Row)
            {
                const float HalfWidth = FMath::Sqrt(49.f - Row * Row) * Scale;
                DrawLine(Marker.X - HalfWidth, Marker.Y + Row * Scale,
                    Marker.X + HalfWidth, Marker.Y + Row * Scale, Panel, 1.4f * Scale);
            }
            Ring(Marker.X, Marker.Y, 12.f * Scale, FLinearColor(.06f, .11f, .13f, .9f), 3.f * Scale);
            Ring(Marker.X, Marker.Y, 12.f * Scale, Color, 3.f * Scale, Progress);
            Label(FString::FromInt(Index + 1), Marker.X - 3.5f * Scale,
                Marker.Y - 8.f * Scale, White, .85f);
        }
    }

    // Far shells fall below a pixel in the 3D view. A small, screen-space
    // streak keeps a salvo readable without enlarging its collision geometry.
    if (Controller->bTacticalMode && Controller->PlayerCameraManager)
    {
        const FVector CameraLocation = Controller->PlayerCameraManager->GetCameraLocation();
        for (TActorIterator<ANavalProjectile> It(GetWorld()); It; ++It)
        {
            if (It->GetShooter() != Ship || FVector::Dist(CameraLocation, It->GetActorLocation()) < 120000.) continue;
            FVector2D ShellScreen, BackScreen;
            if (!Controller->ProjectWorldLocationToScreen(It->GetActorLocation(), ShellScreen)
                || ShellScreen.X < 0 || ShellScreen.X >= Width || ShellScreen.Y < 0 || ShellScreen.Y >= Height) continue;
            FVector2D Trail(-1., 0.);
            if (Controller->ProjectWorldLocationToScreen(It->GetActorLocation() - It->GetFlightVelocity().GetSafeNormal() * 3000., BackScreen))
                Trail = (BackScreen - ShellScreen).GetSafeNormal();
            DrawLine(ShellScreen.X, ShellScreen.Y, ShellScreen.X + Trail.X * 12.f * Scale,
                ShellScreen.Y + Trail.Y * 12.f * Scale, FLinearColor(1.f, .67f, .26f, .72f), 2.f * Scale);
            DrawRect(FLinearColor(1.f, .93f, .72f, .9f), ShellScreen.X - 1.5f * Scale,
                ShellScreen.Y - 1.5f * Scale, 3.f * Scale, 3.f * Scale);
        }
    }

    const float PanelY = Height - 205 * Scale;
    DrawRect(Panel, 22 * Scale, PanelY, 315 * Scale, 180 * Scale);
    Label(Ship->Definition->DisplayName, 35 * Scale, PanelY + 10 * Scale, White, 1.1f);
    const float HealthFraction = FMath::Clamp(Ship->Damage->Health / Ship->Definition->MaxHealth, 0.f, 1.f);
    DrawRect(FLinearColor(.13f, .2f, .22f), 35 * Scale, PanelY + 37 * Scale, 285 * Scale, 8 * Scale);
    DrawRect(Cyan, 35 * Scale, PanelY + 37 * Scale, 285 * Scale * HealthFraction, 8 * Scale);
    Label(FString::Printf(TEXT("%.0f / %.0f"), Ship->Damage->Health, Ship->Definition->MaxHealth), 35 * Scale, PanelY + 49 * Scale, White, .8f);
    Label(FString::Printf(TEXT("%5.1f kn"), Ship->Motion->GetSpeedKnots()), 35 * Scale, PanelY + 77 * Scale, White, 1.65f);
    Label(TEXT("ENGINE ORDER"), 188 * Scale, PanelY + 66 * Scale, White, .72f);
    Label(Ship->Motion->GearName(), 188 * Scale, PanelY + 84 * Scale, Cyan, 1.1f);
    const TCHAR* Gears[] = {TEXT("R"), TEXT("0"), TEXT("1/4"), TEXT("1/2"), TEXT("3/4"), TEXT("F")};
    for (int Index = 0; Index < 6; ++Index)
    {
        const bool Active = Ship->Motion->Gear + 1 == Index;
        DrawRect(Active ? Cyan : FLinearColor(.1f, .15f, .18f), (35 + Index * 48) * Scale, PanelY + 115 * Scale, 42 * Scale, 20 * Scale);
        Label(Gears[Index], (43 + Index * 48) * Scale, PanelY + 116 * Scale, Active ? FLinearColor::Black : White, .8f);
    }
    const float RudderX = 177 * Scale;
    DrawLine(40 * Scale, PanelY + 159 * Scale, 315 * Scale, PanelY + 159 * Scale, White);
    const float OrderX = RudderX + Ship->Motion->GetOrderedRudder() * 130 * Scale;
    DrawLine(OrderX - 4 * Scale, PanelY + 146 * Scale, OrderX, PanelY + 150 * Scale, Gold, 2.f);
    DrawLine(OrderX + 4 * Scale, PanelY + 146 * Scale, OrderX, PanelY + 150 * Scale, Gold, 2.f);
    DrawRect(Cyan, RudderX + Ship->Motion->Rudder * 130 * Scale - 3 * Scale, PanelY + 151 * Scale, 6 * Scale, 16 * Scale);
    Label(TEXT("PORT"), 40 * Scale, PanelY + 138 * Scale, White, .7f);
    Label(TEXT("STBD"), 280 * Scale, PanelY + 138 * Scale, White, .7f);

    for (int Index = 0; Index < Ship->FireControl->Guns.Num(); ++Index)
    {
        const FNavalGunState& Gun = Ship->FireControl->Guns[Index];
        const float X = CenterX + (Index - 1) * 84 * Scale - 36 * Scale;
        const float Y = Height - 102 * Scale;
        const FLinearColor Color = !Ship->FireControl->bAimEnabled ? Gold
            : !Gun.bCanBear ? Red : Gun.ReloadRemaining > 0 || !Gun.bAligned ? Gold : Cyan;
        DrawRect(Panel, X, Y, 72 * Scale, 52 * Scale);
        Label(FString::Printf(TEXT("%c  x2"), 'A' + Index), X + 9 * Scale, Y + 6 * Scale, Color);
        Label(!Ship->FireControl->bAimEnabled ? TEXT("HOLD AIM")
            : !Gun.bTrajectoryValid ? TEXT("RANGE") : !Gun.bCanBear ? TEXT("ARC")
            : Gun.ReloadRemaining > 0 ? FString::Printf(TEXT("%.1fs"), Gun.ReloadRemaining)
            : !Gun.bAligned ? TEXT("TURN") : Gun.bImpactOnTerrain ? TEXT("READY LAND") : TEXT("READY"),
            X + 9 * Scale, Y + 27 * Scale, Color, .8f);
    }
    Label(Controller->bTacticalMode
        ? TEXT("WASD/edge pan  G center ship  Q/E camera  RMB course  F/V engine  LMB aim  SPACE fire  Wheel range  Shift+Wheel angle  M sight")
        : TEXT("W/S gear  A/D rudder  Q/E hold  RMB hold / Shift tap aim  LMB fire  B scope  Wheel zoom  X lock  V bridge  M tactical"),
        25 * Scale, Height - 20 * Scale, White, .68f);

    // North-up local chart, matching world geometry in metres.
    const float MapSize = 190 * Scale;
    const FVector2D MapOrigin(Width - MapSize - 25 * Scale, Height - MapSize - 40 * Scale);
    DrawRect(Panel, MapOrigin.X, MapOrigin.Y, MapSize, MapSize);
    const FVector2D MapCenter = MapOrigin + FVector2D(MapSize * .5f);
    auto OnMap = [&](FVector Position) { return MapCenter + FVector2D(Position.Y, -Position.X) * (MapSize / 500000.f); };
    for (int Index = 0; Index < 32; ++Index)
    {
        const double AngleA = Index * 2. * PI / 32.;
        const double AngleB = (Index + 1) * 2. * PI / 32.;
        const FVector2D A = OnMap(FVector(FMath::Cos(AngleA) * 52000., FMath::Sin(AngleA) * 52000., 0));
        const FVector2D B = OnMap(FVector(FMath::Cos(AngleB) * 52000., FMath::Sin(AngleB) * 52000., 0));
        DrawLine(A.X, A.Y, B.X, B.Y, FLinearColor(.43f, .5f, .31f), 3.f);
    }
    Label(TEXT("N"), MapCenter.X - 4 * Scale, MapOrigin.Y + 4 * Scale, White, .8f);
    for (TActorIterator<ANavalShip> It(GetWorld()); It; ++It)
    {
        const FVector2D Point = OnMap(It->GetActorLocation());
        const FVector2D Tip = OnMap(It->GetActorLocation() + It->GetActorForwardVector() * 19000.);
        const FLinearColor Color = It->bEnemy ? Red : Cyan;
        DrawRect(Color, Point.X - 3 * Scale, Point.Y - 3 * Scale, 6 * Scale, 6 * Scale);
        DrawLine(Point.X, Point.Y, Tip.X, Tip.Y, Color, 2.f);
        if (!It->bEnemy) continue;
        FVector2D Screen;
        if (!Controller->ProjectWorldLocationToScreen(It->GetActorLocation() + FVector(0, 0, 4000), Screen)) continue;
        Label(It->Damage->bSinking ? TEXT("SINKING") : TEXT("TARGET SHIP"), Screen.X - 50 * Scale, Screen.Y - 30 * Scale, Red, .9f);
        DrawRect(Panel, Screen.X - 55 * Scale, Screen.Y - 9 * Scale, 110 * Scale, 6 * Scale);
        DrawRect(Red, Screen.X - 55 * Scale, Screen.Y - 9 * Scale, 110 * Scale * FMath::Clamp(It->Damage->Health / It->Definition->MaxHealth, 0.f, 1.f), 6 * Scale);
        if (Controller->LockedTarget == *It) Label(TEXT("[ LOCKED ]"), Screen.X - 40 * Scale, Screen.Y + 5 * Scale, Gold, .8f);
        const double SinceHit = GetWorld()->GetTimeSeconds() - It->LastHitTime;
        if (SinceHit < 2.) Label(FString::Printf(TEXT("- %.0f"), It->LastDamage), Screen.X - 35 * Scale, Screen.Y - (60 + SinceHit * 25) * Scale, Gold, 1.4f);
    }
    if (GetWorld()->GetTimeSeconds() - Ship->LastHitTime < 1.5)
        Label(FString::Printf(TEXT("HIT  +%.0f"), Ship->LastDamage), CenterX - 55 * Scale, CenterY + 65 * Scale, Gold, 1.3f);
    if (Ship->Damage->bSinking) Label(TEXT("SHIP LOST - PRESS R TO RESET"), CenterX - 160 * Scale, Height * .25f, Red, 1.4f);
}
