#pragma once

class UShipDefinition;

/** Reads NavalGameplay.json from the editor project root or packaged game root. */
struct FNavalGameplayConfig
{
    static void Apply(UShipDefinition& Definition);
};
