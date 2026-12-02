# Architecture

`GameAnimSampleCpp.uproject` targets Unreal Engine 5.9 and pairs a native gameplay runtime module with an editor migration module and two standalone runtime plugins.

## Module & Plugin Topology

| Component | Type | Responsibility | Key Dependencies |
| --- | --- | --- | --- |
| `GameAnimationSampleCpp` | Runtime module | Native CMC and Mover characters (`ASampleCmcCharacter`, `ASampleMoverCharacter`, `USampleMover*` modes and transitions), native camera state and traversal inputs (`FSampleCharacterPropertiesForCamera`, `FSampleTraversalCheckInputs`, `USampleCameraStateLibrary`, `USampleTraversalComponent`), controllers (`ASampleSandboxPlayerController`, `ASampleLocomotorController`, `ASampleNpcController`), `USamplePawnPushComponent`, `USampleVisualOverrideComponent`, `USampleAnimationTickComponent`, `SampleWaterPhysics`, `ASampleLevelTeleporter`, sandbox fixtures, and hot-path property/world caching (`SamplePropertyAccess`). | `Core`, `CoreUObject`, `Engine`, `AnimGraphRuntime`, `EnhancedInput`, `NetCore`, `Mover`, `PhysicsControl`, `StateTreeModule`, `SmartObjectsModule`, `GameplayInteractionsModule`, `Water` |
| `GameAnimationSampleCppEditor` | Editor module | Automated asset migration and verification utilities (including `USampleNativeStructMigrationLibrary`) for reparenting imported sample assets, replacing Blueprint graphs with native calls, and converting legacy `UUserDefinedStruct` payloads. Excluded from Game builds. | `Core`, `CoreUObject`, `Engine`, `UnrealEd`, `BlueprintGraph`, `KismetCompiler`, `Chooser`, `GameAnimationSampleCpp` |
| `SampleLocomotion` | Standalone runtime plugin | Reusable capsule movement intent, game-thread animation snapshot, and synchronous traversal geometry/clearance probes with no dependency on the game module or sample content. | `Core`, `CoreUObject`, `Engine`, `EnhancedInput` |
| `AcousticPathTracing` | Standalone runtime plugin | Client-side physical acoustic path tracing, Mass Law wall attenuation, Maekawa barrier diffraction, ISO 9613-1 air absorption, mixed water-air ray segmentation, `GAcousticWaterCache`, dynamic reverb synthesis, and spatial test fixtures (`AOrbitAudioEmitter`, `AAcousticSurfaceBeacon`, `AAcousticObstructionController`). See [Plugins/AcousticPathTracing/README.md](../Plugins/AcousticPathTracing/README.md). | `Core`, `CoreUObject`, `Engine`, `AudioMixer`, `DeveloperSettings`, `PhysicsCore`, `Water` |

## C++ vs. Asset Ownership Boundary

- **Native C++**: Input handling, character movement and Mover modes/transitions, traversal clearance and collision scopes, camera state assembly, Smart Object claims/cancellations, ragdoll simulation and replication, water physics, level fixtures/teleporters, acoustic path tracing, and runtime performance caches.
- **Unreal Assets (`Content/`)**: Animation Blueprints, Pose Search databases and schemas, Chooser Tables, IK Rigs and retargeters, Control Rigs, MetaHuman/character meshes, UI layouts, level geometry, and lighting.
- **Retired Legacy Blueprints & Structs**: Fifteen migrated non-animation runtime Blueprints (`BP_AnimNotify_SimpleCameraShake`, `BP_NotifyState_OverrideMovementMode`, `BP_NotifyState_OverrideCapsuleCollision`, `BP_MovementMode_Falling`, `BP_MovementMode_Walking`, `BP_MovementMode_Slide`, `BP_MovementMode_Ragdoll`, `B_MovementMode_Flying`, `BP_MovementTransition_ToSlide`, `BP_MovementTransition_FromSlide`, `AC_PreCMCTick`, `AC_PostABPTick`, `AC_VisualOverrideManager`, `PC_Sandbox`, `PC_Locomotor`) and two interface `UUserDefinedStruct` assets (`S_CharacterPropertiesForCamera`, `S_TraversalCheckInputs`) have been removed from `Content/` and archived under `Saved/BlueprintMigration/`.

For detailed integration boundaries when adopting `SampleLocomotion`, `AcousticPathTracing`, or individual game systems in another UE 5.9 project, see [Migration.md](Migration.md).

## Configuration & Local Sample Import

A clean repository checkout opens Unreal Engine's default Open World template map. Running the local sample import and migration pipeline (see [README.md](../README.md#local-reference-workspace)) copies Epic's Game Animation Sample assets into `Content/`, preserves package paths, configures `User*.ini` overrides for `DefaultLevel` and sample settings, and connects authored assets to native C++ classes.

## Verification & CI

- **Repository & LFS checks**: GitHub Actions (`.github/workflows/repository-checks.yml`) runs `Scripts/validate_repository.py --project GameAnimSampleCpp` and `git lfs fsck --pointers HEAD` on every push and pull request.
- **Native builds**: Both `GameAnimationSampleCppEditor` (`Win64 Development`) and `GameAnimationSampleCpp` (`Win64 Development`) build with Unreal Build Tool, and `./Scripts/GenerateVisualStudioProjects.ps1 -VerifyOnly` validates all `.sln` and `.slnx` project filters.
- **Unreal Automation**: Running `Automation RunTests GameAnimationSampleCpp+SampleLocomotion+AcousticPathTracing` under `UnrealEditor-Cmd.exe -NullRHI` executes all 38 native runtime, migration, locomotion, and acoustic tests.
- **Packaged builds & benchmarks**: Packaged Win64 Game/Editor verification and Blueprint-vs-C++ performance benchmarks are documented in [ReferenceBehavior.md](ReferenceBehavior.md) and [PerformanceComparison.md](PerformanceComparison.md).
- **API documentation**: `doxygen Doxyfile` generates the HTML reference under `Saved/Doxygen/html/` with `WARN_AS_ERROR = FAIL_ON_WARNINGS`.
