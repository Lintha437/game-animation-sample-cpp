"""Migrate S_CharacterPropertiesForCamera and S_TraversalCheckInputs consumers to native C++ USTRUCTs."""

from pathlib import Path
import shutil


LEGACY_STRUCTS = (
    ("/Game/Blueprints/Data/S_CharacterPropertiesForCamera", "Content/Blueprints/Data/S_CharacterPropertiesForCamera.uasset"),
    ("/Game/Blueprints/Data/S_TraversalCheckInputs", "Content/Blueprints/Data/S_TraversalCheckInputs.uasset"),
)


def migrate():
    """Run native USTRUCT graph/Chooser conversion inside Unreal Editor and verify zero remaining struct refs."""
    import unreal

    descriptor = Path(unreal.Paths.get_project_file_path()).resolve()
    if descriptor.name != "GameAnimSampleCpp.uproject":
        raise RuntimeError("Run native struct migration in GameAnimSampleCpp.")

    if not unreal.SampleNativeStructMigrationLibrary.migrate_camera_and_traversal_native_structs():
        raise RuntimeError("Native struct migration failed. Check Unreal Editor log for details.")

    reg = unreal.AssetRegistryHelpers.get_asset_registry()
    reg.scan_files_synchronous([
        "/Game/Blueprints/Data/S_CharacterPropertiesForCamera",
        "/Game/Blueprints/Data/S_TraversalCheckInputs",
        "/Game/Blueprints/Cameras/CameraDirector_SandboxCharacter",
        "/Game/Blueprints/Cameras/CHT_CameraRig",
        "/Game/Blueprints/BPI_SandboxCharacter_Pawn",
        "/Game/Blueprints/AC_TraversalLogic",
        "/Game/Blueprints/SandboxCharacter_CMC",
        "/Game/Blueprints/SandboxCharacter_Mover",
        "/Game/Blueprints/SandboxCharacter_Mover_Ragdoll",
    ], True)
    reg.search_all_assets(True)
    for pkg, _ in LEGACY_STRUCTS:
        refs = [str(r) for r in reg.get_referencers(pkg, unreal.AssetRegistryDependencyOptions())]
        if refs:
            raise RuntimeError(f"Legacy struct {pkg} still referenced by: {refs}")
    unreal.log("Native Camera/Traversal USTRUCT migration verified cleanly with 0 legacy struct referencers.")


def remove_legacy_struct_packages(descriptor: Path):
    """Move retired UserDefinedStruct packages out of Content while Editor is closed."""
    project = descriptor.resolve().parent
    recovery = project / "Saved/BlueprintMigration/NativeStructs"
    moved = 0
    for _, rel_path in LEGACY_STRUCTS:
        src = (project / rel_path).resolve()
        if not src.exists():
            continue
        archive = (recovery / "Retired" / rel_path).resolve()
        archive.parent.mkdir(parents=True, exist_ok=True)
        shutil.move(str(src), str(archive))
        moved += 1
    return moved


if __name__ == "__main__":
    migrate()
