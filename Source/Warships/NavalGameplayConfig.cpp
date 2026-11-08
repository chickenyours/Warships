#include "NavalGameplayConfig.h"
#include "ShipSystems.h"

#include "Dom/JsonObject.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

void FNavalGameplayConfig::Apply(UShipDefinition& Definition)
{
    FString Path = FPaths::ProjectDir() / TEXT("NavalGameplay.json");
    if (!FPaths::FileExists(Path))
        Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("../NavalGameplay.json"));
    if (!FPaths::FileExists(Path))
        Path = FPaths::GetPath(FPlatformProcess::ExecutablePath()) / TEXT("NavalGameplay.json");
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
    const TSharedPtr<FJsonObject>* Ship = nullptr;
    if (Root->TryGetObjectField(TEXT("ship"), Ship))
    {
        Number(*Ship, TEXT("max_speed_knots"), Definition.MaxSpeedKnots, 1., 100.);
        Number(*Ship, TEXT("reload_seconds"), Definition.ReloadSeconds, .1, 300.);
        Number(*Ship, TEXT("turret_turn_degrees_per_second"), Definition.TurretDegreesPerSecond, .1, 60.);
    }
    const TSharedPtr<FJsonObject>* Dispersion = nullptr;
    if (Root->TryGetObjectField(TEXT("dispersion"), Dispersion))
    {
        Number(*Dispersion, TEXT("minimum_radius_meters"), Definition.MinimumDispersionMeters, 0., 500.);
        Number(*Dispersion, TEXT("lateral_radius_at_max_range_meters"), Definition.LateralDispersionAtMaxRangeMeters, 0., 1000.);
        Number(*Dispersion, TEXT("longitudinal_radius_at_max_range_meters"), Definition.LongitudinalDispersionAtMaxRangeMeters, 0., 1000.);
    }
    UE_LOG(LogTemp, Display,
        TEXT("NAVAL_GAMEPLAY_CONFIG path=%s speed_knots=%.2f reload_s=%.2f turret_deg_s=%.2f dispersion_m=(%.2f, %.2f, %.2f)"),
        *Path, Definition.MaxSpeedKnots, Definition.ReloadSeconds, Definition.TurretDegreesPerSecond,
        Definition.MinimumDispersionMeters, Definition.LateralDispersionAtMaxRangeMeters,
        Definition.LongitudinalDispersionAtMaxRangeMeters);
}
