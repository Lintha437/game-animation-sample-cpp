# Changelog

All notable changes to **GameAnimationSampleCpp** are documented in this file.

## [1.0.0] - 2026-12-02

### Added
- **Native Runtime Module (`GameAnimationSampleCpp`)**:
  - Dual locomotion implementations (`ASampleCmcCharacter` and `ASampleMoverCharacter` with native `USampleMover*` modes and transitions for Walking, Falling, Slide, Flying, Ragdoll, Swimming, and BasedMovement).
  - Native camera and traversal systems (`FSampleCharacterPropertiesForCamera`, `FSampleTraversalCheckInputs`, 5 native `UENUM`s, `USampleCameraStateLibrary`, `USampleTraversalComponent`, `USampleTraversalLedgeLibrary`, and `FSampleTraversalClearanceQuery`).
  - Native controllers and gameplay systems (`ASampleSandboxPlayerController`, `ASampleLocomotorController`, `ASampleNpcController`, `USamplePawnPushComponent`, `USampleVisualOverrideComponent`, `USampleAnimationTickComponent`, `SampleWaterPhysics`, `ASampleLevelTeleporter`, and sandbox fixtures).
  - Hot-path optimizations including `SamplePropertyAccess::FindCachedProperty`, cached `IConsoleVariable*` handles, dry-land `FindFloor` sweep skipping, and event-invalidated pawn/water world caches.
- **Editor Migration Module (`GameAnimationSampleCppEditor`)**:
  - Ordered asset and Blueprint migration pipeline (`Scripts/apply_reference_migrations.py`) and native struct migration (`USampleNativeStructMigrationLibrary`).
- **Portable Plugins**:
  - `SampleLocomotion`: reusable capsule locomotion, animation snapshot, and traversal probe plugin.
  - `AcousticPathTracing`: client-side physical acoustic path tracing with Mass Law barrier attenuation, Maekawa diffraction, ISO 9613-1 air absorption, mixed water-air ray segmentation, `GAcousticWaterCache`, dynamic reverb synthesis, and `AcousticLevel` spatial fixtures.
- **Documentation & Licensing**:
  - MIT License (`LICENSE`) for project source code, plugins, scripts, and project-authored documentation.
  - Architecture, migration, reference parity, and Blueprint-vs-C++ performance benchmark documentation under `Docs/`.

### Changed
- Retired 15 migrated non-animation runtime Blueprints and 2 legacy `UUserDefinedStruct` assets (`S_CharacterPropertiesForCamera`, `S_TraversalCheckInputs`) from `Content/` into `Saved/BlueprintMigration/`.
- Aligned `SampleLocomotion` plugin version metadata to `1.0.0`.
