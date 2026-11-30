"""Switch GM_Sandbox and GM_Locomotor to native C++ player controllers and retire legacy controller packages."""

from pathlib import Path
import shutil


CONTROLLER_TARGETS = (
    (
        "/Game/Blueprints/GM_Sandbox",
        "/Script/GameAnimationSampleCpp.SampleSandboxPlayerController",
        "/Game/Blueprints/PC_Sandbox",
        "Content/Blueprints/PC_Sandbox.uasset",
    ),
    (
        "/Game/IsolatedExamples/Locomotor/GM_Locomotor",
        "/Script/GameAnimationSampleCpp.SampleLocomotorController",
        "/Game/IsolatedExamples/Locomotor/PC_Locomotor",
        "Content/IsolatedExamples/Locomotor/PC_Locomotor.uasset",
    ),
)

DEPENDENT_MODES = (
    "/Game/Blueprints/GM_Sandbox_Ragdoll",
)


def rewire_controllers():
    """Update GameMode player_controller_class defaults to native C++ classes and save assets."""
    import unreal

    descriptor = Path(unreal.Paths.get_project_file_path()).resolve()
    if descriptor.name != "GameAnimSampleCpp.uproject":
        raise RuntimeError("Run controller retirement in the native project.")

    assets = unreal.get_editor_subsystem(unreal.EditorAssetSubsystem)
    editor = unreal.BlueprintEditorLibrary

    for gm_pkg, native_ctrl_path, _, _ in CONTROLLER_TARGETS:
        gm_bp = unreal.load_asset(gm_pkg)
        native_ctrl = unreal.load_class(None, native_ctrl_path)
        if not gm_bp or not native_ctrl:
            raise RuntimeError(f"Failed loading {gm_pkg} or {native_ctrl_path}")
        gen = editor.generated_class(gm_bp)
        cdo = unreal.get_default_object(gen)
        if cdo.get_editor_property("player_controller_class") != native_ctrl:
            cdo.set_editor_property("player_controller_class", native_ctrl)
            if not editor.compile_blueprint(gm_bp):
                raise RuntimeError(f"Failed compiling {gm_pkg}")
            if not assets.save_loaded_asset(gm_bp, only_if_is_dirty=False):
                raise RuntimeError(f"Failed saving {gm_pkg}")

    for dep_pkg in DEPENDENT_MODES:
        dep_bp = unreal.load_asset(dep_pkg)
        if dep_bp:
            editor.compile_blueprint(dep_bp)
            assets.save_loaded_asset(dep_bp, only_if_is_dirty=False)


def remove_legacy_controller_packages(descriptor: Path):
    """Move backed-up legacy controller Blueprint packages out of Content with Editor closed."""
    project = descriptor.resolve().parent
    recovery = project / "Saved/BlueprintMigration/NativeControllers"
    moved = 0
    for _, _, _, rel_path in CONTROLLER_TARGETS:
        src = (project / rel_path).resolve()
        if not src.exists():
            continue
        archive = (recovery / "Retired" / rel_path).resolve()
        archive.parent.mkdir(parents=True, exist_ok=True)
        shutil.move(str(src), str(archive))
        moved += 1
    return moved


if __name__ == "__main__":
    rewire_controllers()
