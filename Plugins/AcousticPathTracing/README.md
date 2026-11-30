# AcousticPathTracing

A self-contained Unreal Engine 5 runtime plugin (`UE 5.9+`) for client-side physical acoustic path tracing, material-aware solid/liquid reflection and transmission physics, speed-of-sound staggered early reflections, dynamic environmental reverberation synthesis, and 360-degree spatial surround testing.

It has zero dependencies on any specific host project or game module. Every project-specific sound, submix, enum, socket, or material reference is optional and configurable through `UAcousticAudioSettings` (`Project Settings -> Plugins -> Acoustic Path Tracing`).

---

## Features

- **Client-Only Execution**: `UAcousticAudioSubsystem` initializes only on game and PIE worlds with an active local listener (`IsRunningDedicatedServer() == false`), skipping dedicated server ticks and traces automatically.
- **Physical Spatial Attenuation & HRTF**: Configures `USoundAttenuation` (`Inverse` physical `1/r` distance rolloff without hard distance cutoffs, HRTF binaural spatialization, ISO 9613-1 aligned air-absorption LPF `20000 -> 4330 Hz` over `300 -> 10000 cm`, listener focus attenuation, and optional submix sends; native coarse `bEnableOcclusion` is disabled so `UAcousticAudioSubsystem` acts as the single authoritative multi-medium solver).
- **Spherical Listener Environment Probes & Pawn-Head Reception**: Traces amortized Fibonacci-sphere probe rays (`26` directions, `9` rays/tick) around the local Pawn head/ears (`ResolvePawnHeadLocation` + `SetAudioListenerOverride` / `SetAudioListenerAttenuationOverride`, never the trailing third-person camera) against `ECC_Visibility` solids and `AWaterBody`/`APhysicsVolume(bWaterVolume)` liquids to derive enclosure ratio, overhead ceiling ratio, mean free path, and asymmetric `P75 - P25` arrival spread.
- **Dynamic Reverb Synthesis**: Drives either a project-assigned `USubmixEffectReverbPreset` or a procedural `UReverbEffect` on the active `FAudioDevice` to transition smoothly between dry outdoor air, semi-enclosed courtyards, spacious stone/concrete halls, and dark submerged underwater acoustics (`GainHF = 0.08`).
- **1-Hop Speed-of-Sound Early Reflections**: Emits `14` omnidirectional source probes per transient non-looping sound, computes direct-vs-reflected path delay (`34,300 cm/s` in air, `148,000 cm/s` in water), differentiates solid (`UPhysicalMaterial` restitution & density) from liquid interfaces, and traces return-path obstruction from each reflection hit back to the listener.
- **Physical Solid Thickness, Maekawa Diffraction & Mixed Water-Air Segmentation**:
  - **Solid Obstacles**: Evaluates barrier thickness via paired forward/reverse traces and applies architectural Mass Law (`110 kg/m^2` characteristic surface mass, `2.2 g/cm^3` default masonry density for untagged world geometry) plus internal damping so near-wall sounds remain quietly audible while scaling smoothly with wall thickness.
  - **Open-Air Detours**: Uses Maekawa/Kurze–Anderson Fresnel barrier diffraction (`N = 2 * delta / lambda` across lateral and overhead air detours) rather than double-attenuating partial obstacles.
  - **Water & Mixed Media**: Integrates continuous 3D water vs air path segments along direct and diffracted rays (`TraceWaterMediumIntervals`), applies bounded-pool dispersion (`exp(-0.0018 * d_cm)`), Rayleigh air-liquid boundary transmission loss (`0.16` per crossing, `<= 520 Hz`), ISO air continuation (`exp(-5.75e-6 * d_air_cm)`), and submerged ear coupling (`190–320 Hz`), scales underwater gameplay playback intensity by `UnderwaterVolumeMultiplier` (`4.0x`) without altering filter/reverb characteristics, and uses `FAudioDevice::CreateComponent` in `UAcousticAudioLibrary` before `Play()` so short transients (such as underwater footsteps) never emit an unfiltered frame-0 transient.
- **Interactive Test Actors**: Replicated test fixtures driven at `4.0x` emitter gain: `AOrbitAudioEmitter` (360-degree binaural clock pulse emitter), `AAcousticSurfaceBeacon` (`WaterBuoy` & visible animated `TickingClock` styles), and `AAcousticObstructionController` (`E`-key / button-cycled `Unobstructed` / `PartialObstacle` / `FullObstacle` live telemetry console).

---

## Module Contents

| File | Responsibility |
| --- | --- |
| [`AcousticPathTracing.uplugin`](AcousticPathTracing.uplugin) | Plugin descriptor declaring the `AcousticPathTracing` runtime module |
| [`Source/AcousticPathTracing/Public/AcousticAudioTypes.h`](Source/AcousticPathTracing/Public/AcousticAudioTypes.h) | Blueprint-readable `FAcousticEnvironmentState` and `FAcousticSourcePathResult` structs |
| [`Source/AcousticPathTracing/Public/AcousticAudioSettings.h`](Source/AcousticPathTracing/Public/AcousticAudioSettings.h) | `UDeveloperSettings` config class for speed of sound, trace ranges, exclusion filters, and optional asset overrides |
| [`Source/AcousticPathTracing/Public/AcousticAudioSubsystem.h`](Source/AcousticPathTracing/Public/AcousticAudioSubsystem.h) | Client-side `UTickableWorldSubsystem` managing environment probes, reverb synthesis, component discovery, and 1-hop reflections |
| [`Source/AcousticPathTracing/Public/AcousticAudioLibrary.h`](Source/AcousticPathTracing/Public/AcousticAudioLibrary.h) | Blueprint & C++ static helpers for spawning tracked 3D spatial sounds and socket-attached Foley |
| [`Source/AcousticPathTracing/Public/OrbitAudioEmitter.h`](Source/AcousticPathTracing/Public/OrbitAudioEmitter.h) | Replicated 360-degree orbiting spatial audio emitter actor for binaural HRTF validation |
| [`Source/AcousticPathTracing/Public/AcousticSurfaceBeacon.h`](Source/AcousticPathTracing/Public/AcousticSurfaceBeacon.h) | Visible surface-floating `WaterBuoy` / animated `TickingClock` spatial emitter beacon |
| [`Source/AcousticPathTracing/Public/AcousticObstructionController.h`](Source/AcousticPathTracing/Public/AcousticObstructionController.h) | `E`-key & button-activated 3-mode barrier switcher (`Unobstructed` / `Partial` / `Full`) with live telemetry |
| [`Source/AcousticPathTracing/Private/Tests/AcousticAudioTests.cpp`](Source/AcousticPathTracing/Private/Tests/AcousticAudioTests.cpp) | Automation tests (`AcousticPathTracing.Audio.AcousticPathTracing`) covering all static physics and world-trace behaviors |

---

## Migrating into Another Unreal Engine Project

### 1. Copy the Plugin

Copy the entire `Plugins/AcousticPathTracing` folder into the target project's `Plugins/` directory:

```text
YourProject/
├── Config/
├── Content/
├── Plugins/
│   └── AcousticPathTracing/
│       ├── AcousticPathTracing.uplugin
│       ├── README.md
│       └── Source/AcousticPathTracing/...
├── Source/
└── YourProject.uproject
```

### 2. Enable the Plugin

Add an entry to `YourProject.uproject` under `"Plugins"`:

```json
{
  "Name": "AcousticPathTracing",
  "Enabled": true
}
```

Alternatively, open the project in Unreal Editor, open **Edit -> Plugins**, enable **Acoustic Path Tracing**, and restart the editor.

### 3. Add Optional C++ Module Dependency

If your game C++ code directly calls `UAcousticAudioSubsystem`, `UAcousticAudioLibrary`, or `AOrbitAudioEmitter`, add `"AcousticPathTracing"` to your module's `.Build.cs`:

```csharp
PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "AcousticPathTracing" });
```

Blueprint-only projects can use all Blueprint nodes (`UAcousticAudioLibrary`, `UAcousticAudioSubsystem`, `AOrbitAudioEmitter`) without modifying any `.Build.cs`.

### 4. Rebuild and Generate Project Files

Regenerate Visual Studio / IDE project files and build your Editor and Game targets:

```powershell
# Example using UnrealBuildTool on Windows
& "D:\Program Files\Epic Games\UE_5.9\Engine\Build\BatchFiles\Build.bat" YourProjectEditor Win64 Development -Project="Path\To\YourProject.uproject" -WaitMutex
```

### 5. Optional Project Configuration (`DefaultGame.ini`)

The plugin works immediately with zero project assets because `UAcousticAudioSubsystem` creates procedural `USoundAttenuation` and `UReverbEffect` fallbacks automatically. To wire your own attenuation asset, submix reverb chain, foot sockets, or default orbit test sounds, configure `Config/DefaultGame.ini` or edit **Project Settings -> Plugins -> Acoustic Path Tracing**:

```ini
[/Script/AcousticPathTracing.AcousticAudioSettings]
DefaultAttenuationAsset=/Game/Audio/YourAttenuation.YourAttenuation
ReverbSubmixAsset=/Game/Audio/Mix/YourReverbSubmix.YourReverbSubmix
ReverbPresetAsset=/Game/Audio/Mix/Effects/YourReverbPreset.YourReverbPreset
+AmbientExclusionPathFragments=/Game/Audio/Music/
AirSoundSpeedCmPerSec=34300.0
LiquidSoundSpeedCmPerSec=148000.0
MaxEnvironmentRayCm=6500.0
MaxAudibleSourceTraceCm=20000.0
MinAudibleAmplitudeThreshold=0.025
EmitterVolumeMultiplier=4.0
GlobalVolumeMultiplier=1.0
UnderwaterVolumeMultiplier=4.0
LeftFootSocketName=foot_l
RightFootSocketName=foot_r
```

---

## Usage Guide

### Automatic World Emitter Discovery

Once `UAcousticAudioSubsystem` is active in a client or standalone world, any playing 3D `UAudioComponent` with `bAllowSpatialization = true` and `bIsUISound = false` (whose sound asset does not match `AmbientExclusionPathFragments`) is discovered automatically within `0.10 s`, bound to the configured/procedural spatial `USoundAttenuation`, combined with `EmitterVolumeMultiplier` (`4.0` applied at the emitter side while `GlobalVolumeMultiplier` stays `1.0`), and continuously updated with occlusion, diffraction, medium transmission loss, threshold-based propagation cutoff, and reflections.

### Blueprint Usage

- **Play Spatial Sound at Location / Attached**: Call `UAcousticAudioLibrary::PlaySpatialSoundAtLocation` or `UAcousticAudioLibrary::PlaySpatialSoundAttached` to spawn 3D sounds with frame-zero path evaluation (no loud single-frame pop before tick).
- **Animation Notify & Character Foley**: Call `UAcousticAudioLibrary::PlaySpatialFoleyFromNotify` from an AnimNotify graph (plays 2D only inside editor asset preview worlds) or `UAcousticAudioLibrary::PlaySpatialFoleyEvent` from a character component.
- **Query Acoustic Environment**: Retrieve `GetSubsystem<UAcousticAudioSubsystem>()` in Blueprint or C++ and call `GetCurrentEnvironmentState()` to inspect `EnclosureRatio`, `CeilingEnclosureRatio`, `MeanFreePathCm`, and synthesized reverb parameters.
- **Update Existing Attenuation Assets**: Call `UAcousticAudioLibrary::ConfigureDefaultAttenuationAsset(TargetAttenuation)` from Editor utility scripts to write standard physical rolloff, HRTF, air absorption, and occlusion settings into an existing `.uasset`.

### C++ Usage

```cpp
#include "AcousticAudioLibrary.h"
#include "AcousticAudioSubsystem.h"

void PlayImpactWithAcoustics(UWorld* World, USoundBase* ImpactSound, const FVector& HitLocation)
{
    UAcousticAudioLibrary::PlaySpatialSoundAtLocation(World, ImpactSound, HitLocation);
}

void InspectAcoustics(const UWorld* World)
{
    if (const UAcousticAudioSubsystem* Acoustics = World ? World->GetSubsystem<UAcousticAudioSubsystem>() : nullptr)
    {
        const FAcousticEnvironmentState Env = Acoustics->GetCurrentEnvironmentState();
        UE_LOG(LogTemp, Log, TEXT("Enclosure=%.2f Decay=%.2fs Wet=%.2f"),
            Env.EnclosureRatio, Env.DecayTimeSeconds, Env.WetLevel);
    }
}
```

### Liquid & Surface Physics Setup

- **Solid Surfaces**: Assign `UPhysicalMaterial` assets to blocking meshes/landscape. Higher `Density` and measured `Start <-> End` component thickness drive Mass-Law transmission loss; higher `Restitution` produces brighter, stronger early reflections.
- **Water / Liquid Volumes**: Place an `APhysicsVolume` (with `bWaterVolume = true` and query collision enabled) to model underwater propagation speed (`1480 m/s`), air-to-liquid boundary impedance drops, and heavy high-frequency fluid damping.

### Stereo Orbit Emitter Setup

Place an `AOrbitAudioEmitter` in any level, assign `SoundPool` entries directly on the instance (or configure `DefaultOrbitSoundAssets` in settings), adjust `OrbitRadius`, `SourceHeightOffset`, `AngularSpeedDegPerSec`, and `BeatIntervalSeconds`, and optionally assign `ToggleButton` to any actor exposing a zero-parameter `ButtonPressed` multicast delegate.

---

## Verification

Run the plugin's automated unit and world-trace suite headless:

```powershell
& "<UE5_ROOT>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "Path\To\YourProject.uproject" `
  -ExecCmds="Automation RunTests AcousticPathTracing; Quit" -NullRHI -NoSplash -NoSound -Unattended -NOPAUSE
```
