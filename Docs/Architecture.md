# Architecture

`GameAnimSampleCpp.uproject` selects the UE 5.9 Launcher installation and loads the `GameAnimationSampleCpp` runtime module. Both targets share that module, which depends on Core, CoreUObject, Engine, AnimGraphRuntime, Enhanced Input and NetCore. The Editor target also loads `GameAnimationSampleCppEditor` for local asset migration. Its graph operations preserve existing Blueprint connections while switching call sites to native functions. Game targets exclude the Editor module.

The default configuration opens the engine Open World template. The local sample import uses Unreal's project-level `User*.ini` overrides to open the sample's `DefaultLevel` and preserve its animation, input and collision settings.

`SampleLocomotion` owns reusable capsule movement intent, the game-thread animation snapshot, and synchronous ledge probes. Its runtime dependencies are Core, CoreUObject, Engine and Enhanced Input. It owns no input contexts, maps or animation packages. The host project owns player input contexts, character presentation, animation graphs and action execution. See the [migration guide](Migration.md) for the integration boundaries.

`AcousticPathTracing` ([plugin README](../Plugins/AcousticPathTracing/README.md)) owns client-side physical acoustic path tracing, Mass-Law/Rayleigh barrier and liquid transmission physics, 1-hop speed-of-sound early reflections, spherical listener reverberation synthesis, and `AOrbitAudioEmitter`. Its runtime dependencies are Core, CoreUObject, Engine, AudioMixer, DeveloperSettings and PhysicsCore, with optional asset overrides configured through `UAcousticAudioSettings` in `Config/DefaultGame.ini`.

The [local sample import](../README.md#local-reference-workspace) adds the sample's configuration and packages to this checkout or an isolated workspace. The project module's `USampleAnimationTickComponent` runs the pre-movement and post-animation dispatch in the two migrated component assets. The portable plugin and remaining authored graphs continue to use the host's input and asset setup. [Reference behavior](ReferenceBehavior.md) records the migration procedure and parity checks.

## Verification

GitHub Actions runs repository metadata and LFS pointer checks on hosted runners. Native CI requires an isolated Windows runner with the confirmed UE 5.9 installation and a compatible Visual Studio toolchain.

For native CI, build the Win64 Development Editor and Game targets using the commands in the README. Run registered project Automation tests once available using `UnrealEditor-Cmd.exe` with a project-specific test filter and publish the test report and build logs. Add Win64 UAT packaging when project content and release requirements are available. Keep untrusted pull requests on hosted metadata checks.

Local verification used Unreal Engine 5.9.0 build 60738873, MSVC 14.44.35229 and Windows SDK 10.0.26100.0. Both Win64 Development targets built successfully. The README's Unreal Automation filter passed both tests with exit code zero. Doxygen 1.18.0 generated the API reference with warnings treated as errors. A separate UE 5.9 project built its own Editor module against the plugin's public headers and exports. Packaged builds, rendered parity, replication and performance budgets are **Not run**.
