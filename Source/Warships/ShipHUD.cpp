#include "ShipSystems.h"
#include "SeaEnvironment.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/FontFace.h"
#include "CanvasItem.h"
#include "EngineUtils.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/SceneComponent.h"

namespace
{
    constexpr float HelpHeader = 30.f;
    constexpr float HelpRow = 19.f;
    constexpr int32 HelpRows = 11;

    void ClipChartEdge(TArray<FVector2D>& Polygon, int32 Axis, double Edge, bool bKeepGreater)
    {
        if (Polygon.IsEmpty()) return;
        TArray<FVector2D> Clipped;
        FVector2D Previous = Polygon.Last();
        auto Inside = [Axis, Edge, bKeepGreater](const FVector2D& P)
        {
            return bKeepGreater ? P[Axis] >= Edge : P[Axis] <= Edge;
        };
        bool bPreviousInside = Inside(Previous);
        for (const FVector2D& Current : Polygon)
        {
            const bool bCurrentInside = Inside(Current);
            if (bPreviousInside != bCurrentInside)
            {
                const double Alpha = (Edge - Previous[Axis]) / (Current[Axis] - Previous[Axis]);
                Clipped.Add(FMath::Lerp(Previous, Current, Alpha));
            }
            if (bCurrentInside) Clipped.Add(Current);
            Previous = Current;
            bPreviousInside = bCurrentInside;
        }
        Polygon = MoveTemp(Clipped);
    }
}

FBox2D ANavalTrialHUD::ControlHelpBounds(float ViewHeight, bool bTactical, bool bExpanded)
{
    const float Scale = FMath::Clamp(ViewHeight / 900.f, .65f, 1.8f);
    const FVector2D Origin(22. * Scale, (bTactical ? 192. : 96.) * Scale);
    const double Body = bExpanded ? HelpRow * HelpRows + 10. : 0.;
    return FBox2D(Origin, Origin + FVector2D(280. * Scale, (HelpHeader + Body) * Scale));
}

void ANavalTrialHUD::DrawHUD()
{
    Super::DrawHUD();
    ANavalPlayerController* Controller = Cast<ANavalPlayerController>(PlayerOwner);
    ANavalShip* Ship = Controller ? Cast<ANavalShip>(Controller->GetPawn()) : nullptr;
    if (!Ship || !Ship->Definition || !Canvas) return;
    const UShipFireControlComponent* Fire = Ship->ActiveFireControl();
    const UShipDefinition& Battery = Fire->GetBattery();
    const bool bSecondary = Fire->bSecondary;
    const float Width = Canvas->SizeX;
    const float Height = Canvas->SizeY;
    const float Scale = FMath::Clamp(Height / 900.f, .65f, 1.8f);
    const FLinearColor White(.86f, .92f, .94f, 1.f);
    const FLinearColor Cyan(.15f, .85f, .81f, 1.f);
    const FLinearColor Red(1.f, .3f, .24f, 1.f);
    const FLinearColor Gold(1.f, .73f, .25f, 1.f);
    const FLinearColor Panel(.015f, .026f, .038f, .8f);
    if (!bChineseFontLoaded)
    {
        bChineseFontLoaded = true;
        if (UFontFace* Face = LoadObject<UFontFace>(nullptr, TEXT("/Game/Naval/Secondary/F_Chinese.F_Chinese")))
        {
            ChineseFont = NewObject<UFont>(this);
            ChineseFont->FontCacheType = EFontCacheType::Runtime;
            FTypefaceEntry& Entry = ChineseFont->GetMutableInternalCompositeFont().DefaultTypeface.Fonts.Emplace_GetRef(FName(TEXT("Regular")));
            Entry.Font = FFontData(Face);
        }
    }
    auto Label = [&](const FString& Text, float X, float Y, FLinearColor Color, float Size = 1.f)
    {
        FCanvasTextItem Item(FVector2D(X, Y), FText::FromString(Text),
            FSlateFontInfo(ChineseFont ? ChineseFont.Get() : GEngine->GetSmallFont(), 11.f * Scale * Size), Color);
        Canvas->DrawItem(Item);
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
    Label(TEXT("群岛海战试玩"), 35 * Scale, 28 * Scale, White, 1.2f);
    Label(TEXT("格奈森瑙 · 炮术训练"), 35 * Scale, 55 * Scale, Cyan, .85f);
    Label(FString::Printf(TEXT("命中 %d    伤害 %.0f"), Ship->TotalHits, Ship->TotalDamage), Width - 300 * Scale, 30 * Scale, White);

    const float CenterX = Width * .5f;
    const float CenterY = Height * .5f;
    FLinearColor ReticleColor = Fire->bValidSolution ? White : Red;
    if (!Controller->bTacticalMode)
    {
        const FLinearColor ReticleShadow(.015f, .026f, .038f, .88f);
        auto RulerStroke = [&](float X0, float Y0, float X1, float Y1, float Thickness)
        {
            DrawLine(X0, Y0, X1, Y1, ReticleShadow, Thickness + 2.f * Scale);
            DrawLine(X0, Y0, X1, Y1, ReticleColor, Thickness);
        };
        const int32 Ticks = Controller->bBinocular ? 10 : 4;
        const float Spacing = Controller->bBinocular ? 23.f : 18.f;
        RulerStroke(CenterX - (Ticks + .5f) * Spacing * Scale, CenterY,
            CenterX + (Ticks + .5f) * Spacing * Scale, CenterY, Scale);
        for (int32 Index = -Ticks; Index <= Ticks; ++Index)
        {
            const float X = CenterX + Index * Spacing * Scale;
            const float Tick = Index == 0 ? 11.f : Index % 2 == 0 ? 7.f : 4.f;
            RulerStroke(X, CenterY - Tick * Scale, X, CenterY + Tick * Scale, Index == 0 ? 2.f * Scale : Scale);
        }
        Ring(CenterX, CenterY, 5.f * Scale, ReticleShadow, 3.3f * Scale);
        Ring(CenterX, CenterY, 5.f * Scale, ReticleColor, 1.5f);

        if (const APlayerCameraManager* Camera = Controller->PlayerCameraManager; Camera && !bSecondary)
        {
            const double CameraYaw = Camera->GetCameraRotation().Yaw;
            const double RulerAngle = FMath::Clamp(Camera->GetFOVAngle() * .5, 10., 50.);
            const float RulerWidth = Ticks * Spacing * Scale;
            TArray<FVector2D, TInlineAllocator<3>> Markers;
            for (int32 Index = 0; Index < Fire->Guns.Num(); ++Index)
            {
                const FNavalGunState& Gun = Fire->Guns[Index];
                if (!Gun.YawPivot) continue;
                const double Bearing = FMath::FindDeltaAngleDegrees(CameraYaw, Gun.YawPivot->GetComponentRotation().Yaw);
                const float X = CenterX + RulerWidth * FMath::Clamp(Bearing / RulerAngle, -1., 1.);
                float Y = CenterY - 24.f * Scale;
                for (const FVector2D& Other : Markers)
                    if (FMath::Abs(X - Other.X) < 17.f * Scale && FMath::Abs(Y - Other.Y) < 2.f * Scale)
                        Y -= 16.f * Scale;
                Markers.Emplace(X, Y);
                const bool bActive = Fire->bAimEnabled;
                const FLinearColor Status = !bActive ? White : !Gun.bCanBear ? Red
                    : Gun.bAligned && Gun.ReloadRemaining <= 0.f ? Cyan : Gold;
                const float Ready = 1.f - FMath::Clamp(Gun.ReloadRemaining /
                    FMath::Max(.01f, Battery.ReloadSeconds), 0.f, 1.f);
                Ring(X, Y, 7.f * Scale, Panel, 3.3f * Scale);
                Ring(X, Y, 7.f * Scale, Status.CopyWithNewOpacity(.40f), 1.1f * Scale);
                Ring(X, Y, 7.f * Scale, Status, 1.6f * Scale, Ready);
                Label(FString::Chr(TCHAR('A' + Index)), X - 3.6f * Scale, Y - 6.f * Scale, Status, .72f);
                if (FMath::Abs(Bearing) > RulerAngle)
                {
                    const float Side = Bearing < 0. ? -1.f : 1.f;
                    DrawLine(X + 9.f * Scale * Side, Y - 2.5f * Scale,
                        X + 13.f * Scale * Side, Y, Status, 1.f);
                    DrawLine(X + 13.f * Scale * Side, Y,
                        X + 9.f * Scale * Side, Y + 2.5f * Scale, Status, 1.f);
                }
            }
        }
    }
    const float Range = FVector::Dist2D(Ship->GetActorLocation(), Fire->AimPoint)
        / (Ship->Definition->WorldCentimetersPerMeter * 1000.f);
    bool bAnyTrajectory = false;
    for (const FNavalGunState& Gun : Fire->Guns) bAnyTrajectory |= Gun.bTrajectoryValid;
    if (!Controller->bTacticalMode)
        Label(Fire->bValidSolution ? FString::Printf(TEXT("%.2f 公里    %.1f 秒"), Range, Fire->FlightTime)
            : FString::Printf(TEXT("%.2f 公里    未就绪"), Range), CenterX - 65 * Scale, CenterY + 20 * Scale, White);
    else
    {
        Label(TEXT("战术指挥"), 35 * Scale, 95 * Scale, Cyan, 1.05f);
        Label(Controller->bNavigationActive ? (Controller->bNavigationBraking ? TEXT("航路点 · 正在减速") : TEXT("航路点 · 正在转向"))
            : TEXT("右键海面设定航向"), 35 * Scale, 119 * Scale, White, .8f);
        Label(Controller->bTacticalAimSet ? (Fire->bValidSolution
            ? FString::Printf(TEXT("炮击目标 %.2f 公里 · %.1f 秒"), Range, Fire->FlightTime)
            : FString::Printf(TEXT("炮击目标 %.2f 公里 · %s"), Range,
                bAnyTrajectory ? TEXT("超出射界") : TEXT("超出射程或俯仰限制")))
            : TEXT("左键选定炮击目标"), 35 * Scale, 140 * Scale, ReticleColor, .8f);
        if (Fire->HasQueuedFire())
            Label(TEXT("齐射待命 · 等待炮塔就绪"), 35 * Scale, 164 * Scale, Gold, .82f);
        FVector2D ShipScreen, Screen;
        const bool bShipScreen = Controller->ProjectWorldLocationToScreen(Ship->GetActorLocation(), ShipScreen);
        if (Controller->bNavigationActive && Controller->ProjectWorldLocationToScreen(Controller->NavigationPoint, Screen))
        {
            if (bShipScreen) DrawLine(ShipScreen.X, ShipScreen.Y, Screen.X, Screen.Y, Gold, 1.5f);
            DrawLine(Screen.X - 11 * Scale, Screen.Y, Screen.X - 3 * Scale, Screen.Y, Gold, 2.f);
            DrawLine(Screen.X + 3 * Scale, Screen.Y, Screen.X + 11 * Scale, Screen.Y, Gold, 2.f);
            DrawLine(Screen.X, Screen.Y - 11 * Scale, Screen.X, Screen.Y + 11 * Scale, Gold, 2.f);
            Label(TEXT("航路点"), Screen.X + 14 * Scale, Screen.Y - 15 * Scale, Gold, .8f);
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
            Label(TEXT("瞄准点"), Screen.X + 16 * Scale, Screen.Y + 7 * Scale, ReticleColor, .8f);
            // The outline is the fire-control landing envelope at this range.
            const FVector Forward = (Controller->TacticalAimPoint - Ship->GetActorLocation()).GetSafeNormal2D();
            const FVector Right(-Forward.Y, Forward.X, 0.);
            const FVector2D Radii = UShipFireControlComponent::DispersionRadiiCm(Battery,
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
        Label(FString::Printf(TEXT("%.1f 倍 · 滚轮缩放"), Controller->GetScopeMagnification()), CenterX + 100 * Scale, CenterY + 20 * Scale, Cyan, .8f);
    if (Controller->bFreeLook) Label(TEXT("自由观察 · 锁定瞄准"), CenterX - 80 * Scale, CenterY + 42 * Scale, Gold, .9f);
    // The indicator is screen-space; one water sample anchors all nearby gun
    // directions without repeating the costly CPU spectral query per segment.
    const double GuideSeaZ = Controller->bTacticalMode
        ? ASeaEnvironment::WaterHeight(Ship->GetActorLocation(), GetWorld()->GetTimeSeconds()) + 80. : 0.;
    TArray<FVector2D, TInlineAllocator<4>> ImpactLabelPositions;
    for (int Index = 0; Index < Fire->Guns.Num(); ++Index)
    {
        const FNavalGunState& Gun = Fire->Guns[Index];
        FVector2D Screen;
        // Show the CURRENT gun direction on the water near the hull. It is a
        // heading aid, while the numbered circles show the simulated impact.
        if (Controller->bTacticalMode && Fire->bAimEnabled && Gun.PitchPivot && (!bSecondary || Gun.bCanBear))
        {
            const FVector Muzzle = Fire->Muzzle(Index, 0);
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
        if (Controller->bTacticalMode && Fire->bAimEnabled && Gun.bHasPredictedImpact
            && (!bSecondary || (Gun.bCanBear && ImpactLabelPositions.Num() < 4))
            && Controller->ProjectWorldLocationToScreen(Gun.DisplayedImpact, Screen))
        {
            const FLinearColor Color = !Gun.bCanBear ? Red : Gun.bAligned && Gun.ReloadRemaining <= 0.f ? Cyan : Gold;
            const float Progress = 1.f - FMath::Clamp(Gun.ReloadRemaining / FMath::Max(0.01f, Battery.ReloadSeconds), 0.f, 1.f);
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
            if (It->GetShooter() != Ship || FVector::Dist(CameraLocation, It->GetActorLocation()) < 380000.) continue;
            FVector2D ShellScreen, BackScreen;
            if (!Controller->ProjectWorldLocationToScreen(It->GetActorLocation(), ShellScreen)
                || ShellScreen.X < 0 || ShellScreen.X >= Width || ShellScreen.Y < 0 || ShellScreen.Y >= Height) continue;
            FVector2D Trail(-1., 0.);
            if (Controller->ProjectWorldLocationToScreen(It->GetActorLocation() - It->GetFlightVelocity().GetSafeNormal() * 3000., BackScreen))
                Trail = (BackScreen - ShellScreen).GetSafeNormal();
            const FLinearColor TrailColor = It->IsSecondaryShell() ? FLinearColor(.94f, .96f, 1.f, .82f)
                : FLinearColor(.53f, .855f, .925f, .72f);
            DrawLine(ShellScreen.X, ShellScreen.Y, ShellScreen.X + Trail.X * 12.f * Scale,
                ShellScreen.Y + Trail.Y * 12.f * Scale, TrailColor, 2.f * Scale);
            DrawRect(FLinearColor(.83f, .96f, 1.f, .9f), ShellScreen.X - 1.5f * Scale,
                ShellScreen.Y - 1.5f * Scale, 3.f * Scale, 3.f * Scale);
        }
    }

    const float PanelY = Height - 205 * Scale;
    DrawRect(Panel, 22 * Scale, PanelY, 315 * Scale, 180 * Scale);
    Label(TEXT("格奈森瑙"), 35 * Scale, PanelY + 10 * Scale, White, 1.1f);
    const float HealthFraction = FMath::Clamp(Ship->Damage->Health / Ship->Definition->MaxHealth, 0.f, 1.f);
    DrawRect(FLinearColor(.13f, .2f, .22f), 35 * Scale, PanelY + 37 * Scale, 285 * Scale, 8 * Scale);
    DrawRect(Cyan, 35 * Scale, PanelY + 37 * Scale, 285 * Scale * HealthFraction, 8 * Scale);
    Label(FString::Printf(TEXT("%.0f / %.0f"), Ship->Damage->Health, Ship->Definition->MaxHealth), 35 * Scale, PanelY + 49 * Scale, White, .8f);
    Label(FString::Printf(TEXT("%5.1f 节"), Ship->Motion->GetSpeedKnots()), 35 * Scale, PanelY + 77 * Scale, White, 1.65f);
    Label(TEXT("车钟"), 188 * Scale, PanelY + 66 * Scale, White, .72f);
    Label(Ship->Motion->GearName(), 188 * Scale, PanelY + 84 * Scale, Cyan, 1.1f);
    const TCHAR* Gears[] = {TEXT("倒"), TEXT("0"), TEXT("1/4"), TEXT("1/2"), TEXT("3/4"), TEXT("全")};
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
    Label(TEXT("左舷"), 40 * Scale, PanelY + 138 * Scale, White, .7f);
    Label(TEXT("右舷"), 280 * Scale, PanelY + 138 * Scale, White, .7f);

    const float BatteryX = CenterX - 154.f * Scale;
    const float BatteryY = Height - 136.f * Scale;
    DrawRect(Panel, BatteryX, BatteryY, 308.f * Scale, 26.f * Scale);
    Label(TEXT("[1] 主炮"), BatteryX + 10.f * Scale, BatteryY + 5.f * Scale, bSecondary ? White : Cyan, .86f);
    Label(TEXT("[2] 副炮"), BatteryX + 92.f * Scale, BatteryY + 5.f * Scale, bSecondary ? Cyan : White, .86f);
    Label(FString::Printf(TEXT("射程 %.1f 公里"), Battery.MaxRangeMeters / 1000.f),
        BatteryX + 181.f * Scale, BatteryY + 5.f * Scale, White, .8f);
    if (bSecondary)
    {
        int32 Ready = 0, Loading = 0;
        for (const FNavalGunState& Gun : Fire->Guns)
        {
            Ready += Gun.bAligned && Gun.ReloadRemaining <= 0.f;
            Loading += Gun.ReloadRemaining > 0.f;
        }
        DrawRect(Panel, BatteryX, BatteryY + 32.f * Scale, 308.f * Scale, 34.f * Scale);
        Label(FString::Printf(TEXT("副炮 %d 座    就绪 %d    装填 %d"), Fire->Guns.Num(), Ready, Loading),
            BatteryX + 10.f * Scale, BatteryY + 40.f * Scale, White, .88f);
    }
    for (int Index = 0; !bSecondary && Index < Fire->Guns.Num(); ++Index)
    {
        const FNavalGunState& Gun = Fire->Guns[Index];
        const float X = CenterX + (Index - 1) * 84 * Scale - 36 * Scale;
        const float Y = Height - 102 * Scale;
        const FLinearColor Color = !Fire->bAimEnabled ? Gold
            : !Gun.bCanBear ? Red : Gun.ReloadRemaining > 0 || !Gun.bAligned ? Gold : Cyan;
        DrawRect(Panel, X, Y, 72 * Scale, 52 * Scale);
        Label(FString::Printf(TEXT("%c  x2"), 'A' + Index), X + 9 * Scale, Y + 6 * Scale, Color);
        Label(!Fire->bAimEnabled ? TEXT("待瞄准")
            : !Gun.bTrajectoryValid ? TEXT("射程外") : !Gun.bCanBear ? TEXT("射界外")
            : Gun.ReloadRemaining > 0 ? FString::Printf(TEXT("%.1f 秒"), Gun.ReloadRemaining)
            : !Gun.bAligned ? TEXT("转向中") : Gun.bImpactOnTerrain ? TEXT("可打岸") : TEXT("就绪"),
            X + 9 * Scale, Y + 27 * Scale, Color, .8f);
    }
    const bool bHelpExpanded = Controller->IsControlHelpExpanded();
    const FBox2D Help = ControlHelpBounds(Height, Controller->bTacticalMode, bHelpExpanded);
    DrawRect(Panel, Help.Min.X, Help.Min.Y, Help.GetSize().X, Help.GetSize().Y);
    DrawRect(FLinearColor(.031f, .082f, .106f, .91f), Help.Min.X, Help.Min.Y, Help.GetSize().X, HelpHeader * Scale);
    Label(TEXT("试玩快捷键"), Help.Min.X + 12. * Scale, Help.Min.Y + 7. * Scale, White, .92f);
    Label(bHelpExpanded ? TEXT("[H]  -") : TEXT("[H]  +"), Help.Max.X - 45. * Scale, Help.Min.Y + 7. * Scale, Cyan, .9f);
    if (bHelpExpanded)
    {
        struct FBinding { const TCHAR* Key; const TCHAR* Action; };
        static const FBinding Tactical[HelpRows] = {
            {TEXT("M"), TEXT("主视角")}, {TEXT("WASD / 屏幕边缘"), TEXT("平移视角")},
            {TEXT("G / 长按 G"), TEXT("回舰 / 跟随偏移")}, {TEXT("Q / E"), TEXT("旋转视角")},
            {TEXT("滚轮"), TEXT("缩放")}, {TEXT("Shift + 滚轮"), TEXT("调整俯角")},
            {TEXT("鼠标右键"), TEXT("设定航向")}, {TEXT("F / V"), TEXT("车钟")},
            {TEXT("左键 / 空格"), TEXT("瞄准 / 齐射")}, {TEXT("1 / 2"), TEXT("主炮 / 副炮")}, {TEXT("R / Esc"), TEXT("重置 / 退出")}
        };
        static const FBinding Main[HelpRows] = {
            {TEXT("M"), TEXT("俯视模式")}, {TEXT("鼠标"), TEXT("观察")},
            {TEXT("W / S"), TEXT("车钟")}, {TEXT("A / D"), TEXT("转舵")},
            {TEXT("Q / E"), TEXT("锁舵")}, {TEXT("右键 / 左 Shift"), TEXT("跟瞄 / 持续瞄准")},
            {TEXT("B / 滚轮"), TEXT("望远镜 / 缩放")}, {TEXT("X / V"), TEXT("锁定或解除 / 舰桥")},
            {TEXT("鼠标左键"), TEXT("开火")}, {TEXT("1 / 2"), TEXT("主炮 / 副炮")}, {TEXT("R / Esc"), TEXT("重置 / 退出")}
        };
        const FBinding* Bindings = Controller->bTacticalMode ? Tactical : Main;
        for (int32 I = 0; I < HelpRows; ++I)
        {
            const float Y = Help.Min.Y + (HelpHeader + 5.f + I * HelpRow) * Scale;
            Label(Bindings[I].Key, Help.Min.X + 12.f * Scale, Y, Cyan, .79f);
            Label(Bindings[I].Action, Help.Min.X + 145.f * Scale, Y, White, .79f);
        }
    }

    // North-up chart covering the expanded training waters.
    const float MapSize = 236 * Scale;
    const FVector2D MapOrigin(Width - MapSize - 25 * Scale, Height - MapSize - 40 * Scale);
    DrawRect(Panel, MapOrigin.X, MapOrigin.Y, MapSize, MapSize);
    const FVector2D MapCenter = MapOrigin + FVector2D(MapSize * .5f);
    auto OnMap = [&](FVector Position)
    {
        return MapCenter + FVector2D(Position.Y, -Position.X) * (MapSize / NavalTrial::ChartSpanCm);
    };
    for (int Index = 0; Index < 32; ++Index)
    {
        const double AngleA = Index * 2. * PI / 32.;
        const double AngleB = (Index + 1) * 2. * PI / 32.;
        const FVector2D A = OnMap(FVector(FMath::Cos(AngleA) * 52000., FMath::Sin(AngleA) * 52000., 0));
        const FVector2D B = OnMap(FVector(FMath::Cos(AngleB) * 52000., FMath::Sin(AngleB) * 52000., 0));
        DrawLine(A.X, A.Y, B.X, B.Y, FLinearColor(.43f, .5f, .31f), 3.f);
    }
    if (const APlayerCameraManager* Camera = Controller->PlayerCameraManager)
    {
        TArray<FVector2D> ViewOutline;
        if (Controller->bTacticalMode)
        {
            // Project the actual viewport corners onto the map's mean sea
            // plane. Horizon rays extend beyond the chart before clipping.
            const FVector2D Corners[] = {{0., 0.}, {Width, 0.}, {Width, Height}, {0., Height}};
            for (const FVector2D& Corner : Corners)
            {
                FVector Origin, Ray;
                if (!Controller->DeprojectScreenPositionToWorld(Corner.X, Corner.Y, Origin, Ray))
                {
                    ViewOutline.Reset();
                    break;
                }
                constexpr double Far = 8000000.;
                const double Travel = Ray.Z < -.00001 && Origin.Z > 0. ? FMath::Min(-Origin.Z / Ray.Z, Far) : Far;
                ViewOutline.Add(OnMap(Origin + Ray * Travel));
            }
        }
        else
        {
            const FVector ShipPosition = Ship->GetActorLocation();
            const double Yaw = Camera->GetCameraRotation().Yaw;
            const double HalfFov = Camera->GetFOVAngle() * .5;
            ViewOutline.Add(OnMap(ShipPosition));
            constexpr int32 ArcSegments = 24;
            for (int32 Segment = 0; Segment <= ArcSegments; ++Segment)
            {
                const double Bearing = Yaw + FMath::Lerp(-HalfFov, HalfFov, double(Segment) / ArcSegments);
                ViewOutline.Add(OnMap(ShipPosition + FRotator(0., Bearing, 0.).Vector() * 160000.));
            }
        }
        ClipChartEdge(ViewOutline, 0, MapOrigin.X + 1., true);
        ClipChartEdge(ViewOutline, 0, MapOrigin.X + MapSize - 1., false);
        ClipChartEdge(ViewOutline, 1, MapOrigin.Y + 1., true);
        ClipChartEdge(ViewOutline, 1, MapOrigin.Y + MapSize - 1., false);
        const FLinearColor ViewColor = Controller->bTacticalMode ? Cyan : White;
        for (int32 I = 0; ViewOutline.Num() > 2 && I < ViewOutline.Num(); ++I)
        {
            const FVector2D A = ViewOutline[I];
            const FVector2D B = ViewOutline[(I + 1) % ViewOutline.Num()];
            DrawLine(A.X, A.Y, B.X, B.Y, ViewColor.CopyWithNewOpacity(.8f), 1.25f * Scale);
        }
        if (Controller->bTacticalMode)
            Label(Controller->IsTacticalCameraFollowing() ? TEXT("跟随中") : TEXT("自由镜头"),
                MapOrigin.X + 6.f * Scale, MapOrigin.Y + MapSize - 17.f * Scale, ViewColor, .72f);
    }
    Label(TEXT("北"), MapCenter.X - 4 * Scale, MapOrigin.Y + 4 * Scale, White, .8f);
    const float ScaleRight = MapOrigin.X + MapSize - 8.f * Scale;
    const float ScaleY = MapOrigin.Y + MapSize - 8.f * Scale;
    const float ScaleLeft = ScaleRight - 5000. * Ship->Definition->WorldCentimetersPerMeter * MapSize / NavalTrial::ChartSpanCm;
    DrawLine(ScaleLeft, ScaleY, ScaleRight, ScaleY, White.CopyWithNewOpacity(.65f), Scale);
    Label(TEXT("5 公里"), (ScaleLeft + ScaleRight) * .5f - 12.f * Scale, ScaleY - 15.f * Scale, White, .68f);
    for (TActorIterator<ANavalShip> It(GetWorld()); It; ++It)
    {
        const FVector2D Point = OnMap(It->GetActorLocation());
        const FVector2D Tip = OnMap(It->GetActorLocation() + It->GetActorForwardVector() * 19000.);
        const FLinearColor Color = It->bEnemy ? Red : Cyan;
        if (Point.X >= MapOrigin.X && Point.X <= MapOrigin.X + MapSize &&
            Point.Y >= MapOrigin.Y && Point.Y <= MapOrigin.Y + MapSize)
        {
            DrawRect(Color, Point.X - 3 * Scale, Point.Y - 3 * Scale, 6 * Scale, 6 * Scale);
            DrawLine(Point.X, Point.Y, FMath::Clamp(Tip.X, MapOrigin.X, MapOrigin.X + MapSize),
                FMath::Clamp(Tip.Y, MapOrigin.Y, MapOrigin.Y + MapSize), Color, 2.f);
        }
        if (!It->bEnemy) continue;
        FVector2D Screen;
        if (!Controller->ProjectWorldLocationToScreen(It->GetActorLocation() + FVector(0, 0, 4000), Screen)) continue;
        if (Screen.X < 0. || Screen.X > Width || Screen.Y < 0. || Screen.Y > Height) continue;
        const FString TargetName = It->Damage->bSinking ? TEXT("沉没中")
            : It->PatrolNumber > 0 ? FString::Printf(TEXT("巡航靶舰 %d"), It->PatrolNumber) : FString(TEXT("固定靶舰"));
        Label(TargetName, Screen.X - 50 * Scale, Screen.Y - 30 * Scale, Red, .9f);
        DrawRect(Panel, Screen.X - 55 * Scale, Screen.Y - 9 * Scale, 110 * Scale, 6 * Scale);
        DrawRect(Red, Screen.X - 55 * Scale, Screen.Y - 9 * Scale, 110 * Scale * FMath::Clamp(It->Damage->Health / It->Definition->MaxHealth, 0.f, 1.f), 6 * Scale);
        if (Controller->LockedTarget == *It) Label(TEXT("[ 已锁定 ]"), Screen.X - 40 * Scale, Screen.Y + 5 * Scale, Gold, .8f);
        const double SinceHit = GetWorld()->GetTimeSeconds() - It->LastHitTime;
        if (SinceHit < 2.) Label(FString::Printf(TEXT("- %.0f"), It->LastDamage), Screen.X - 35 * Scale, Screen.Y - (60 + SinceHit * 25) * Scale, Gold, 1.4f);
    }
    if (GetWorld()->GetTimeSeconds() - Ship->LastHitTime < 1.5)
        Label(FString::Printf(TEXT("命中  +%.0f"), Ship->LastDamage), CenterX - 55 * Scale, CenterY + 65 * Scale, Gold, 1.3f);
    if (Ship->Damage->bSinking) Label(TEXT("本舰沉没 · 按 R 重置"), CenterX - 160 * Scale, Height * .25f, Red, 1.4f);
}
