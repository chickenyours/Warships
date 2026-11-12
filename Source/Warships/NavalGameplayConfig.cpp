#include "NavalGameplayConfig.h"
#include "ShipSystems.h"

#include "Dom/JsonObject.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
    double LevelRange(float Speed, float Drag, float ElevationDegrees, float GravityScale)
    {
        FVector Position = FVector::ZeroVector;
        const double Angle = FMath::DegreesToRadians(double(ElevationDegrees));
        FVector Velocity(Speed * FMath::Cos(Angle), 0., Speed * FMath::Sin(Angle));
        constexpr float Step = 1.f / 60.f;
        for (int32 Index = 0; Index < 12000; ++Index)
        {
            const FVector Previous = Position;
            UShipFireControlComponent::Integrate(Position, Velocity, Step, Drag, 1.f, GravityScale);
            if (Position.Z <= 0.)
                return FMath::Lerp(Previous.X, Position.X, Previous.Z / (Previous.Z - Position.Z));
        }
        return Position.X;
    }
}

void FNavalGameplayConfig::Apply(UShipDefinition& Definition, bool bSecondary)
{
    const float OriginalElevation = Definition.MaxElevationDegrees;
    if (bSecondary)
    {
        // This battery climbs to a useful elevation within its short playable range.
        Definition.MaxElevationDegrees = 40.f;
        Definition.ShellGravityScale = 6.75f;
    }
    FString Path;
    FParse::Value(FCommandLine::Get(), TEXT("-NavalGameplayConfig="), Path);
    if (Path.IsEmpty())
        Path = FPlatformMisc::GetEnvironmentVariable(TEXT("WARSHIPS_GAMEPLAY_CONFIG"));
    if (Path.IsEmpty())
    {
        Path = FPaths::ProjectDir() / TEXT("NavalGameplay.json");
        if (!FPaths::FileExists(Path))
            Path = FPaths::ProjectDir() / TEXT("../NavalGameplay.json");
        if (!FPaths::FileExists(Path))
            Path = FPaths::GetPath(FPlatformProcess::ExecutablePath()) / TEXT("NavalGameplay.json");
    }
    Path = FPaths::ConvertRelativePathToFull(Path);
    FString Text;
    if (!FFileHelper::LoadFileToString(Text, *Path))
    {
        UE_LOG(LogTemp, Warning, TEXT("NAVAL_GAMEPLAY_CONFIG missing path=%s; using asset defaults"), *Path);
        return;
    }
    TSharedPtr<FJsonObject> Root;
    const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
    if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
    {
        UE_LOG(LogTemp, Error, TEXT("NAVAL_GAMEPLAY_CONFIG invalid JSON path=%s; using asset defaults"), *Path);
        return;
    }

    auto Number = [&Path](const TSharedPtr<FJsonObject>& Group, const TCHAR* Name,
        float& Destination, double Minimum, double Maximum)
    {
        double Value = 0.;
        if (!Group.IsValid() || !Group->TryGetNumberField(Name, Value)) return;
        if (!FMath::IsFinite(Value) || Value < Minimum || Value > Maximum)
        {
            UE_LOG(LogTemp, Warning, TEXT("NAVAL_GAMEPLAY_CONFIG ignored %s=%.3f outside [%.3f, %.3f] in %s"),
                Name, Value, Minimum, Maximum, *Path);
            return;
        }
        Destination = float(Value);
    };
    const float OriginalSpeed = Definition.MuzzleSpeedMeters;
    if (bSecondary)
    {
        const TSharedPtr<FJsonObject>* Group = nullptr;
        if (Root->TryGetObjectField(TEXT("secondary"), Group))
        {
            Number(*Group, TEXT("muzzle_speed_meters_per_second"), Definition.MuzzleSpeedMeters, 250., 1500.);
            Number(*Group, TEXT("reload_seconds"), Definition.ReloadSeconds, .1, 300.);
            Number(*Group, TEXT("dispersion_angle_degrees"), Definition.DispersionAngleDegrees, 0., 15.);
        }
    }
    else
    {
        const TSharedPtr<FJsonObject>* Ship = nullptr;
        if (Root->TryGetObjectField(TEXT("ship"), Ship))
        {
            Number(*Ship, TEXT("max_speed_knots"), Definition.MaxSpeedKnots, 1., 100.);
            Number(*Ship, TEXT("reload_seconds"), Definition.ReloadSeconds, .1, 300.);
            Number(*Ship, TEXT("turret_turn_degrees_per_second"), Definition.TurretDegreesPerSecond, .1, 360.);
        }
        const TSharedPtr<FJsonObject>* Dispersion = nullptr;
        if (Root->TryGetObjectField(TEXT("dispersion"), Dispersion))
        {
            Number(*Dispersion, TEXT("minimum_radius_meters"), Definition.MinimumDispersionMeters, 0., 500.);
            Number(*Dispersion, TEXT("lateral_radius_at_max_range_meters"), Definition.LateralDispersionAtMaxRangeMeters, 0., 1000.);
            Number(*Dispersion, TEXT("longitudinal_radius_at_max_range_meters"), Definition.LongitudinalDispersionAtMaxRangeMeters, 0., 1000.);
            Number(*Dispersion, TEXT("angle_degrees"), Definition.DispersionAngleDegrees, 0., 15.);
        }
        const TSharedPtr<FJsonObject>* Group = nullptr;
        if (Root->TryGetObjectField(TEXT("projectile"), Group))
            Number(*Group, TEXT("muzzle_speed_meters_per_second"), Definition.MuzzleSpeedMeters, 250., 1500.);
        if (Root->TryGetObjectField(TEXT("targets"), Group))
            Number(*Group, TEXT("speed_knots"), Definition.PatrolSpeedKnots, 0., 55.);
    }
    if (Definition.MuzzleSpeedMeters != OriginalSpeed)
    {
        // Scale the authored range against the original trajectory at the new speed.
        const double NewRange = LevelRange(Definition.MuzzleSpeedMeters, Definition.ShellDrag, OriginalElevation, 1.f);
        Definition.MaxRangeMeters = FMath::Min(NewRange, Definition.MaxRangeMeters * NewRange
            / FMath::Max(1., LevelRange(OriginalSpeed, Definition.ShellDrag, OriginalElevation, 1.f)));
    }
    if (bSecondary)
    {
        // Leave room for hull motion and the difference between the two barrel offsets.
        const double LoftedRange = LevelRange(Definition.MuzzleSpeedMeters, Definition.ShellDrag,
            Definition.MaxElevationDegrees, Definition.ShellGravityScale);
        Definition.MaxRangeMeters = FMath::Min(double(Definition.MaxRangeMeters), .98 * LoftedRange);
    }
    UE_LOG(LogTemp, Display,
        TEXT("NAVAL_GAMEPLAY_CONFIG path=%s battery=%s speed_knots=%.2f reload_s=%.2f turret_deg_s=%.2f dispersion_m=(%.2f, %.2f, %.2f) shell_mps=%.2f range_m=%.2f angle_deg=%.3f patrol_kn=%.2f elevation_limit_deg=%.1f"),
        *Path, bSecondary ? TEXT("secondary") : TEXT("main"),
        Definition.MaxSpeedKnots, Definition.ReloadSeconds, Definition.TurretDegreesPerSecond,
        Definition.MinimumDispersionMeters, Definition.LateralDispersionAtMaxRangeMeters,
        Definition.LongitudinalDispersionAtMaxRangeMeters, Definition.MuzzleSpeedMeters, Definition.MaxRangeMeters,
        Definition.DispersionAngleDegrees, Definition.PatrolSpeedKnots, Definition.MaxElevationDegrees);
}
