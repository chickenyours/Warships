#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "NavalAssetLibrary.generated.h"

class UStaticMesh;

/** Asset validation usable from editor Python and unattended commandlets. */
UCLASS()
class WARSHIPS_API UNavalAssetLibrary : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()

public:
    /** Preserve imported normals and rebuild MikkTSpace tangents on LOD 0.
     * bApply=false only checks existing settings and never modifies the mesh.
     * Runtime builds do not expose source models and return false.
     */
    UFUNCTION(BlueprintCallable, Category="Naval|Assets")
    static bool ConfigureShipMeshNormals(UStaticMesh* Mesh, bool bApply = false);
};
