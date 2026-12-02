#pragma once

#include "Kismet/BlueprintFunctionLibrary.h"
#include "SampleNativeStructMigrationLibrary.generated.h"

/**
 * Migrates BPI_SandboxCharacter_Pawn, CameraDirector_SandboxCharacter, CHT_CameraRig, AC_TraversalLogic,
 * and sandbox character blueprints from S_CharacterPropertiesForCamera and S_TraversalCheckInputs
 * user-defined structs to native C++ USTRUCT payloads.
 */
UCLASS()
class GAMEANIMATIONSAMPLECPPEDITOR_API USampleNativeStructMigrationLibrary : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()

public:
    /**
     * Converts all consumers of S_CharacterPropertiesForCamera and S_TraversalCheckInputs to native
     * FSampleCharacterPropertiesForCamera and FSampleTraversalCheckInputs, compiles, and saves packages.
     * Safe to invoke repeatedly; skips work cleanly when already migrated.
     * @return True if every target compiled cleanly and saved without error.
     */
    UFUNCTION(BlueprintCallable, Category = "Sample|Migration")
    static bool MigrateCameraAndTraversalNativeStructs();
};
