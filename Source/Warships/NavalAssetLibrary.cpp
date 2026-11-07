#include "NavalAssetLibrary.h"

#include "Engine/StaticMesh.h"

bool UNavalAssetLibrary::ConfigureShipMeshNormals(UStaticMesh* Mesh, bool bApply)
{
#if WITH_EDITOR
    if (!IsInGameThread() || !IsValid(Mesh) || Mesh->GetNumSourceModels() < 1)
    {
        UE_LOG(LogTemp, Error, TEXT("Naval mesh normal validation requires a valid LOD 0 on the game thread."));
        return false;
    }

    const FMeshBuildSettings& Existing = Mesh->GetSourceModel(0).BuildSettings;
    const bool bMatches = !Existing.bRecomputeNormals && Existing.bRecomputeTangents && Existing.bUseMikkTSpace;
    if (bMatches || !bApply) return bMatches;

    // Avoid editor-subsystem APIs: unattended commandlets may have no
    // UAssetEditorSubsystem, which their setters unconditionally dereference.
    Mesh->Modify();
    FMeshBuildSettings& Settings = Mesh->GetSourceModel(0).BuildSettings;
    Settings.bRecomputeNormals = false;
    Settings.bRecomputeTangents = true;
    Settings.bUseMikkTSpace = true;
    TArray<FText> Errors;
    Mesh->Build(false, &Errors);
    Mesh->MarkPackageDirty();
    for (const FText& Error : Errors)
    {
        UE_LOG(LogTemp, Error, TEXT("Naval mesh build %s: %s"), *Mesh->GetName(), *Error.ToString());
    }
    return Errors.IsEmpty();
#else
    return false;
#endif
}
