# GameAnimationSampleCpp

**GameAnimationSampleCpp** is a native Unreal Engine 5.9 C++ refactor of Epic Games' **Game Animation Sample Project (GASP)**. It migrates gameplay, locomotion, traversal, camera state, NPC Smart Object interactions, ragdoll physics, and spatial audio logic out of Blueprints into clean, documented C++ so teams can integrate GASP systems directly into C++ projects and achieve substantially higher runtime performance while preserving behavioral parity.

A clean checkout opens Unreal's Open World template level with all native modules and plugins ready to build. Importing the locally acquired Game Animation Sample content adds the sample maps, skeletons, Motion Matching databases, Choosers, Control Rigs, and animation assets wired directly to the native C++ classes.

## Architecture & Modules

- **`Source/GameAnimationSampleCpp/`** — Core runtime module implementing dual locomotion tracks (`ASampleCmcCharacter` for Character Movement Component and `ASampleMoverCharacter` for UE 5.9 `UCharacterMoverComponent` + `NetworkPrediction` modes including Walking, Falling, Slide, Flying, Ragdoll, Swimming, and BasedMovement), native camera state and traversal inputs (`FSampleCharacterPropertiesForCamera`, `FSampleTraversalCheckInputs`, `USampleCameraStateLibrary`, `USampleTraversalComponent`), `ASampleSandboxPlayerController`, `ASampleNpcController` (StateTree + Smart Objects), `USamplePawnPushComponent`, `USampleVisualOverrideComponent`, `USampleAnimationTickComponent`, water physics, level teleporters, and hot-path property/world caching.
- **`Source/GameAnimationSampleCppEditor/`** — Editor-only migration and validation utilities (including `USampleNativeStructMigrationLibrary`) that connect imported sample assets to native C++ parent classes, components, notifies, and structs.
- **`Plugins/SampleLocomotion/`** — Portable runtime plugin providing reusable capsule locomotion, animation state snapshots, and synchronous ledge/clearance probes with no dependency on the sample project content.
- **`Plugins/AcousticPathTracing/`** — Portable client-side acoustic ray-tracing plugin supporting multi-hop reflections, Mass Law barrier attenuation, Maekawa diffraction, ISO 9613-1 air absorption, mixed water-air ray segmentation, dynamic reverb synthesis, and spatial test fixtures. See [Plugins/AcousticPathTracing/README.md](Plugins/AcousticPathTracing/README.md).

## Performance Highlights

Migrating Blueprint VM logic, `UUserDefinedStruct` marshaling, and per-frame reflection lookups into native C++ with generation-tagged property caching yields substantial gains over the original Blueprint sample (see [Docs/PerformanceComparison.md](Docs/PerformanceComparison.md) for full methodology and data):

- **Pre-CMC update (`UpdateBeforeCmcTick`)**: **85.5% faster** (`18.1320 -> 2.6235 us/call`, `6.91x` gross speedup).
- **Native camera & traversal interface structs**: Direct native calls (`BuildNativeCameraProperties` at `2.0735 us/call`, `BuildNativeTraversalInputs` at `1.8649 us/call`) run **2.0x–2.4x faster** than the original Blueprint getters.
- **Interactive PIE `TickActors`**: **9.2%–17.6% lower** CPU time across sandbox and 3-player listen-server scenarios.
- **CPU-bound standalone simulation (`-NullRHI` / uncapped DX12)**: Up to **33.4% lower** median frame time in `-NullRHI` (`DefaultLevel` Mover: `2.382 -> 1.588 ms`) and **9.5%–18.6% lower** DX12 frame time on `DefaultLevel:mover` (`185.0 FPS`), `RagdollLevel` (`138.8 FPS`), and `NPCLevel` (`179.7 FPS`).

## Open and Build on Windows

1. Install **Unreal Engine 5.9**, **Git LFS**, and **Visual Studio** with the *Game development with C++* workload and a Windows SDK supported by UE 5.9.
2. Clone the repository and pull LFS assets:

```powershell
git clone https://github.com/Lintha437/game-animation-sample-cpp.git
cd game-animation-sample-cpp
git lfs install --local
git lfs pull
```

3. Open `GameAnimSampleCpp.uproject` and allow Unreal Editor to build missing modules when prompted, or build from PowerShell with `$env:UE_ROOT` set to your Unreal Engine 5.9 installation directory:

```powershell
$project = (Resolve-Path .\GameAnimSampleCpp.uproject).Path
$build = Join-Path $env:UE_ROOT 'Engine\Build\BatchFiles\Build.bat'
& $build GameAnimationSampleCppEditor Win64 Development "-Project=$project" -WaitMutex
& $build GameAnimationSampleCpp Win64 Development "-Project=$project" -WaitMutex
```

## Develop in Visual Studio

Install Visual Studio with *Game development with C++*, *Desktop development with C++*, *.NET desktop development*, the .NET SDK, and a UE 5.9-compatible Windows SDK. Regenerate project files after cloning, moving the checkout, switching engine installs, or adding/removing modules.

In Windows Explorer, right-click `GameAnimSampleCpp.uproject` and choose **Show more options -> Generate Visual Studio project files**, or run the helper script from the repository root:

```powershell
./Scripts/GenerateVisualStudioProjects.ps1 -EngineRoot '<UE5_ROOT>'
```

To verify existing `.sln` and `.slnx` project files and module filters without regenerating them:

```powershell
./Scripts/GenerateVisualStudioProjects.ps1 -VerifyOnly
```

| Solution | Purpose |
| --- | --- |
| `GameAnimSampleCpp.sln` / `GameAnimSampleCpp.slnx` | C++ development for `GameAnimationSampleCpp`, `GameAnimationSampleCppEditor`, `SampleLocomotion`, and `AcousticPathTracing` (use **Development Editor / Win64** for Editor debugging and **Development / Win64** for standalone Game builds). |
| `Automation_GameAnimSampleCpp.sln` / `Automation_GameAnimSampleCpp.slnx` | Engine .NET automation scripts (`AutomationUtils`, `BuildGraph`). |

Close Unreal Editor before running a full C++ rebuild from Visual Studio or the command line.

## Local Reference Workspace

To run the full sample levels with Epic's authored animations and maps, acquire the [Game Animation Sample](https://www.fab.com/listings/880e319a-a59e-4ed2-b268-b32dac7fa016) via Epic Games Launcher and import its content into your local workspace using Python 3.10+:

```powershell
python Scripts/prepare_reference_workspace.py '<Path\To\GameAnimationSample>' --install-here
```

Build the Editor target and run the ordered C++ migration pipeline while Unreal Editor is closed:

```powershell
$ue = '<UE5_ROOT>'
$project = (Resolve-Path GameAnimSampleCpp.uproject).Path
& "$ue\Engine\Build\BatchFiles\Build.bat" GameAnimationSampleCppEditor Win64 Development "-Project=$project" -WaitMutex
if ($LASTEXITCODE -ne 0) { throw 'Editor build failed.' }
python Scripts/apply_reference_migrations.py $project --engine-root $ue
if ($LASTEXITCODE -ne 0) { throw 'Reference asset migration failed. Check the log reported by the script.' }
```

The importer preserves package paths, writes local configuration overrides, and keeps imported Epic assets excluded from accidental Git commits. Omit `--install-here` to prepare and test the migration in a separate workspace directory instead of the checkout. Logs and pre-migration backups are stored under `Saved/Logs/ReferenceMigration-*/` and `Saved/BlueprintMigration/`.

After migration, open `GameAnimSampleCpp.uproject` to play `DefaultLevel` or explore `LocomotorLevel`, `LookAtPOI_Level`, `NPCLevel`, `RagdollLevel`, and `AcousticLevel` under **Content -> Levels**.

## Tests & API Documentation

Run repository metadata and Git LFS pointer checks:

```powershell
python Scripts/validate_repository.py --project GameAnimSampleCpp
git lfs fsck --pointers HEAD
```

Run the native Unreal Automation test suite after building the Editor target:

```powershell
$editor = Join-Path $env:UE_ROOT 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
$project = (Resolve-Path .\GameAnimSampleCpp.uproject).Path
& $editor $project -Unattended -NullRHI -NoSound '-ExecCmds=Automation RunTests GameAnimationSampleCpp+SampleLocomotion+AcousticPathTracing' '-TestExit=Automation Test Queue Empty'
```

Generate the native C++ API reference with Doxygen (`Saved/Doxygen/html/index.html`):

```powershell
doxygen Doxyfile
```

## Documentation

- [Architecture Overview](Docs/Architecture.md)
- [C++ & Plugin Migration Guide](Docs/Migration.md)
- [Performance Comparison (Blueprint vs C++)](Docs/PerformanceComparison.md)
- [Reference Behavior & Parity Criteria](Docs/ReferenceBehavior.md)
- [AcousticPathTracing Plugin Guide](Plugins/AcousticPathTracing/README.md)
- [Contributing Guide](CONTRIBUTING.md)

## License

This project's native C++ source code, plugins, scripts, and project-authored documentation are licensed under the [MIT License](LICENSE) (`Copyright (c) 2026 Fadewstz (lintha437@gmail.com)`).

Epic Games' **Game Animation Sample** content packages, animations, meshes, and sample assets are not included in this repository and remain subject to the [Fab EULA](https://www.fab.com/eula) and Unreal Engine license terms.
