"""Install physical acoustic attenuation and verify native Foley audio routing."""

from hashlib import sha256
from pathlib import Path
import unreal


ATTENUATION_ASSET = "/Game/Audio/DefaultAttenuation"


def _backup(descriptor: Path, asset_path: str) -> Path:
    package = descriptor.parent / "Content" / (asset_path.removeprefix("/Game/") + ".uasset")
    if not package.is_file():
        raise RuntimeError(f"Missing audio package: {package}")
    payload = package.read_bytes()
    if not payload:
        raise RuntimeError(f"Empty audio package: {package}")
    digest = sha256(payload).hexdigest()
    backup = descriptor.parent / "Saved" / "BlueprintMigration" / "NativeAudioAcoustics" / digest / package.name
    backup.parent.mkdir(parents=True, exist_ok=True)
    if not backup.exists():
        backup.write_bytes(payload)
    return backup


def migrate():
    descriptor = Path(unreal.Paths.get_project_file_path()).resolve()
    if descriptor.name != "GameAnimSampleCpp.uproject":
        raise RuntimeError("Run this migration inside GameAnimSampleCpp.")

    audio_lib = getattr(unreal, "AcousticAudioLibrary", None)
    if audio_lib is None:
        raise RuntimeError("AcousticAudioLibrary from the AcousticPathTracing plugin must be compiled before migrating audio settings.")

    att = unreal.load_asset(ATTENUATION_ASSET)
    if not att:
        raise RuntimeError(f"Missing attenuation asset: {ATTENUATION_ASSET}")

    settings = att.get_editor_property("attenuation")
    already_configured = (
        bool(settings.get_editor_property("attenuate"))
        and bool(settings.get_editor_property("spatialize"))
        and bool(settings.get_editor_property("attenuate_with_lpf"))
        and bool(settings.get_editor_property("enable_occlusion"))
        and bool(settings.get_editor_property("enable_reverb_send"))
        and bool(settings.get_editor_property("enable_submix_sends"))
        and abs(float(settings.get_editor_property("attenuation_shape_extents").x) - 50.0) < 1.0
        and abs(float(settings.get_editor_property("falloff_distance")) - 1800.0) < 1.0
    )
    if already_configured:
        unreal.log(f"Acoustic attenuation already configured: {ATTENUATION_ASSET}")
        return

    backup = _backup(descriptor, ATTENUATION_ASSET)
    if not audio_lib.configure_default_attenuation_asset(att):
        raise RuntimeError(f"Failed to configure attenuation settings. Backup: {backup}")

    assets = unreal.get_editor_subsystem(unreal.EditorAssetSubsystem)
    if not assets.save_loaded_asset(att, only_if_is_dirty=False):
        raise RuntimeError(f"Failed to save attenuation asset. Backup: {backup}")
    unreal.log(f"Configured and saved acoustic attenuation asset: {ATTENUATION_ASSET}")


if __name__ == "__main__":
    migrate()
