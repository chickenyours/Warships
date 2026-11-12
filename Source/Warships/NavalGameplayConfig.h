#pragma once

class UShipDefinition;

/** Loads gameplay overrides from the launcher or the default project and package locations. */
struct FNavalGameplayConfig
{
    static void Apply(UShipDefinition& Definition, bool bSecondary = false);
};
