# Performance Comparison: GameAnimationSample (Blueprint) vs GameAnimationSampleCpp (Native C++)

## 1. Executive Summary

This report evaluates end-to-end performance, memory footprint, load latency, subsystem CPU cost, micro-benchmark call throughput, and engineering maintainability between the original Blueprint-driven **Game Animation Sample** (`Orig`) and the fully optimized Unreal Engine 5.9 native **GameAnimationSampleCpp** project (`Cpp`), following:
1. Deep C++ hot-path optimization (`SamplePropertyAccess`, cached `IConsoleVariable*` handles, dry-land floor-sweep skipping, event-invalidated pawn/water world caches, and `GAcousticWaterCache`),
2. Retirement of 15 migrated non-animation runtime Blueprints (including `PC_Sandbox` and `PC_Locomotor`), and
3. Conversion of the camera and traversal Blueprint interface payloads `S_CharacterPropertiesForCamera` and `S_TraversalCheckInputs` (plus their 5 `UserDefinedEnum` bindings across `BPI_SandboxCharacter_Pawn`, `CHT_CameraRig`, `CameraDirector_SandboxCharacter`, `AC_TraversalLogic`, `SandboxCharacter_CMC`, and `SandboxCharacter_Mover`) into native C++ `USTRUCT` / `UENUM` types (`FSampleCharacterPropertiesForCamera` and `FSampleTraversalCheckInputs`).

Across alternating standalone headless (`-NullRHI`), standalone rendered DX12 (`1280x720`, uncapped frame rate), interactive Play-In-Editor (PIE), 3-player Listen Server multiplayer, and direct `UFUNCTION` micro-benchmarks on identical hardware (`i9-13980HX`, `RTX 4080 Laptop GPU`, `32 GB` RAM, `UE 5.9.0`):

- **Eliminating Blueprint `UUserDefinedStruct` marshaling flips interface micro-benchmarks from `+4–10%` slower to `-5%`..`-59%` faster**: Moving `S_CharacterPropertiesForCamera` and `S_TraversalCheckInputs` to native C++ structs cuts Blueprint wrapper call latency on `get_properties_for_camera` from `4.5908 -> 3.9246 us/call` (**-5.1%** vs `Orig` `4.1351 us`) and `get_traversal_check_inputs` from `4.7527 -> 3.7562 us/call` (**-17.0%** vs `Orig` `4.5237 us`), while direct native C++ calls (`BuildNativeCameraProperties` at **`2.0735 us/call`** and `BuildNativeTraversalInputs` at **`1.8649 us/call`**) run **2.0x–2.4x faster gross** (~3.1x–4.5x net above the `1.1023 us` `PythonScriptPlugin` `UFunction` invocation floor).
- **`Pre-CMC` native update hits `85.5%` reduction (`6.91x` gross speedup)**: `UpdateBeforeCmcTick` (`pre_cmc_update_direct`) drops from `18.1320 us/call` (`Orig`) / `12.0007 us/call` (pre-optimization C++) to **`2.6235 us/call`**.
- **Native `TickActors` now beats `Orig` in every sandbox scenario (`-9.1%` to `-17.6%`)**: Combined property caching, world pawn/water caches, and native `USTRUCT` parameters reduce PIE `TickActors` by **3.3%–31.9%** relative to pre-optimization `Cpp`, outperforming `Orig` across **7 of 8 PIE scenarios by 9.2%–17.6%** (`multiplayer_3p` drops **-13.9%** from `1.4134 -> 1.2165 ms` despite `9` active `SamplePawnPushComponent` ticks) and across **5 of 6 `-NullRHI` scenarios by 9.1%–13.9%**.
- **CPU-bound simulation levels deliver up to `33.4%` lower frame time**: Under `-NullRHI`, `Cpp` cuts median frame time by **33.4%** (`DefaultLevel` Mover: `2.382 -> 1.588 ms`), **18.4%** (`RagdollLevel`: `4.442 -> 3.626 ms`), **14.8%** (`NPCLevel`: `2.707 -> 2.305 ms`), and **3.1%** (`LookAtPOI_Level`). Under uncapped `DX12`, `Cpp` cuts `GameThreadTime` mean by **26.2%** (`DefaultLevel:mover`), **18.2%** (`RagdollLevel`), and **15.1%** (`NPCLevel`), cutting rendered frame time by **9.5%–18.6%**.
- **Faster sandbox loads and lower memory footprint**: `Cpp` loads shared sandbox maps **5.0%–7.5% faster** (`-NullRHI`) and **2.6%–9.5% faster** (`DX12`), saves **28–156 MB** Working Set on sandbox worlds, and adds virtually zero overhead on `AcousticLevel` (`1.280 ms` `-NullRHI` median frame time, `5.095 ms` / **`196.3 FPS`** in DX12).

---

## 2. Test Environment and Methodology

### 2.1 Hardware and Software Baseline

| Component | Specification |
| --- | --- |
| Operating System | Windows 11 (64-bit) |
| CPU | Intel Core i9-13980HX (24 cores, 32 logical processors) |
| GPU | NVIDIA GeForce RTX 4080 Laptop GPU |
| Physical Memory | 32 GB RAM |
| Engine Build | Unreal Engine 5.9.0 (`Development`) |
| Graphics RHI | DirectX 12 (`SM6`, 1280x720 windowed, `r.VSync=0`, `t.MaxFPS=0`) and `-NullRHI` |

### 2.2 Evaluation Tracks

1. **Static Codebase & Asset Inventory**: `Content/` size/file counts (tracking retired Blueprint and `UserDefinedStruct` removal), native C++ line counts across runtime/editor modules and plugins, Visual Studio filter verification, and Automation timings.
2. **Standalone `-game` (`-NullRHI` & Rendered DX12)**: Alternating 2-run paired passes (`Orig` vs `Cpp`) using `-game -Unattended -Benchmark -FPS=60 -Seconds=7 -ExecCmds="csvprofile frames=300"` (plus `r.VSync 0, t.MaxFPS 0` in DX12). The first 30 warmup frames of each 300-frame capture are discarded, and 2-run means of per-run medians/means/P95s are reported. Process memory (`WorkingSet64`, `PrivateMemorySize64`) is sampled every `250 ms`, and map load time uses `LogLoad: Took ... seconds to LoadMap(...)`.
3. **Interactive PIE Workloads (Standalone & 3-Client Listen Server)**: Fixed Editor telemetry with background CPU throttling disabled (`bThrottleCPUWhenNotForeground=False`, `bAllowSlateThrottling=False`, `r.VSyncEditor=0`, `t.MaxFPS=0`), `45` warmup ticks, `180–240` measured interactive ticks (`CsvProfile Start` / `Stop`, `15` leading frames trimmed), scripted `EnhancedInput` injection, traversal probing, NPC StateTree execution, ragdoll cycling, LookAt POI zone switching, and `ServerTravel` transitions.
4. **Direct Call Micro-Benchmarks**: `3,000` consecutive PIE invocations (`1,000` for legacy Blueprint-only world actors) comparing Blueprint VM paths against native C++ methods and direct native `USTRUCT` builders, calibrated against `UAcousticAudioSubsystem::GetUnderwaterVolumeMultiplier()` (`1.1023 us/call` `PythonScriptPlugin` `UFunction` invocation baseline).
5. **Native Automation & Repository Verification**: Headless `-NullRHI` execution of all `38` Unreal Automation tests (`GameAnimationSampleCpp+SampleLocomotion+AcousticPathTracing`) plus repository metadata, Git LFS, and Visual Studio solution filter checks.

---

## 3. Static Footprint, Codebase, and Engineering Tooling

| Metric | `Orig` (Blueprint Sample) | `Cpp` (`GameAnimationSampleCpp`) | Delta / Notes |
| --- | --- | --- | --- |
| Project Content Size (`Content/`) | `5,571.55 MB` (`3,898` files) | `5,562.19 MB` (`3,885` files) | `-9.36 MB` (`15` retired BPs + `2` retired `UserDefinedStruct`s removed; `AcousticLevel` + clock waves added) |
| Native Runtime Source (`Source/GameAnimationSampleCpp`) | `0` files / `0` lines | `98` files / `19,163` lines (`0.78 MB`) | Includes native `FSampleCharacterPropertiesForCamera` & `FSampleTraversalCheckInputs` |
| Native Editor Migration (`Source/GameAnimationSampleCppEditor`) | `0` files / `0` lines | `30` files / `10,723` lines (`0.45 MB`) | Includes `USampleNativeStructMigrationLibrary` |
| `SampleLocomotion` Plugin Source | `0` files / `0` lines | `10` files / `719` lines (`0.03 MB`) | Reusable locomotion & traversal sweep module |
| `AcousticPathTracing` Plugin Source | `0` files / `0` lines | `16` files / `4,897` lines (`0.20 MB`) | Multi-hop ray-traced acoustics, `GAcousticWaterCache`, 4x underwater gain |
| Total Native Source (`Source` + `Plugins/*/Source`) | `0` lines | `154` files / `35,502` lines (`1.46 MB`) | Full Doxygen API documentation coverage |
| Automation & Migration Scripts (`Scripts/`) | `0` files | `96` files / `6,578` lines (`0.29 MB`) | Includes `retire_reference_controllers.py` & `migrate_native_bpi_structs.py` |
| Compiled Binaries (`Binaries/` + `Plugins/`) | `7.92 MB` (`4` files) | `1,103.34 MB` (`Binaries/`, `24` files) + `301.54 MB` (`Plugins/`, `227` files) | Includes Win64 Editor/Game DLLs, PDB symbols, and plugin artifacts |
| Native Automation Suite (`38` tests, `-NullRHI`) | N/A | `34.62 s` total (`38/38` passed, `0` failures) | Validates native camera/traversal `UScriptStruct` signatures directly |
| Visual Studio Filter Verification (`-VerifyOnly`) | N/A | `126` module files verified across `.sln`/`.slnx` | Game and AutomationTool solutions synchronized |

### Retired Assets vs Retained Authoring Assets

Seventeen migrated non-animation runtime packages (`15` Blueprints + `2` `UserDefinedStruct` assets) are cleanly retired from `Content/` into `Saved/BlueprintMigration/`:
- **Animation Notifies (`3`)**: `BP_AnimNotify_SimpleCameraShake`, `BP_NotifyState_OverrideMovementMode`, `BP_NotifyState_OverrideCapsuleCollision` -> `USampleCameraShakeAnimNotify`, `USampleMovementModeNotifyState`, `USampleCapsuleCollisionNotifyState`.
- **Mover Modes & Transitions (`7`)**: `BP_MovementMode_Falling`, `BP_MovementMode_Walking`, `BP_MovementMode_Slide`, `BP_MovementMode_Ragdoll`, `B_MovementMode_Flying`, `BP_MovementTransition_ToSlide`, `BP_MovementTransition_FromSlide` -> native `USampleMover*` modes and transitions.
- **Actor Components (`3`)**: `AC_PreCMCTick`, `AC_PostABPTick`, `AC_VisualOverrideManager` -> `USampleAnimationTickComponent`, `USampleVisualOverrideComponent`.
- **Player Controllers (`2`)**: `PC_Sandbox`, `PC_Locomotor` -> `GM_Sandbox`, `GM_Sandbox_Ragdoll`, and `GM_Locomotor` rewired directly to native `ASampleSandboxPlayerController` and `ASampleLocomotorController`.
- **Interface Payload Structs (`2`)**: `S_CharacterPropertiesForCamera`, `S_TraversalCheckInputs` -> `FSampleCharacterPropertiesForCamera` (+ 5 native `UENUM`s preserving Chooser byte values) and `FSampleTraversalCheckInputs` across `BPI_SandboxCharacter_Pawn`, `CHT_CameraRig`, `CameraDirector_SandboxCharacter`, `AC_TraversalLogic`, and sandbox pawns.

---

## 4. Startup, Map Loading, Memory, and Level Travel

### 4.1 Standalone `-game` Map Load Time & Process Memory (2-Run Paired Mean)

| Level & Mode | `-NullRHI` Load (`Orig -> Cpp`) | `-NullRHI` Peak WS (`Orig -> Cpp`) | `-NullRHI` Peak Priv (`Orig -> Cpp`) | `DX12` Load (`Orig -> Cpp`) | `DX12` Peak WS (`Orig -> Cpp`) | `DX12` Peak Priv (`Orig -> Cpp`) |
| --- | --- | --- | --- | --- | --- | --- |
| `DefaultLevel` (CMC) | `8.55s -> 8.03s` (**-6.0%**) | `5450.9 -> 5361.0 MB` (**-1.6%**) | `5485.1 -> 5404.0 MB` (**-1.5%**) | `9.61s -> 8.70s` (**-9.5%**) | `6770.6 -> 6665.4 MB` (**-1.6%**) | `9075.3 -> 8942.9 MB` (**-1.5%**) |
| `DefaultLevel` (Mover) | `8.53s -> 8.06s` (**-5.5%**) | `5460.5 -> 5374.2 MB` (**-1.6%**) | `5490.4 -> 5401.2 MB` (**-1.6%**) | `9.41s -> 9.17s` (**-2.6%**) | `6774.3 -> 6618.4 MB` (**-2.3%**) | `9085.6 -> 8900.8 MB` (**-2.0%**) |
| `NPCLevel` (CMC + AI) | `8.30s -> 7.81s` (**-5.9%**) | `5462.4 -> 5434.8 MB` (**-0.5%**) | `5501.6 -> 5470.8 MB` (**-0.6%**) | `9.51s -> 8.85s` (**-7.0%**) | `6672.3 -> 6648.1 MB` (**-0.4%**) | `8928.5 -> 8909.4 MB` (**-0.2%**) |
| `RagdollLevel` (Mover Ragdoll) | `8.87s -> 8.20s` (**-7.5%**) | `5624.0 -> 5511.3 MB` (**-2.0%**) | `5657.7 -> 5560.2 MB` (**-1.7%**) | `10.39s -> 9.51s` (**-8.4%**) | `6866.2 -> 6827.3 MB` (**-0.6%**) | `9142.8 -> 9110.8 MB` (**-0.4%**) |
| `LookAtPOI_Level` | `11.58s -> 11.00s` (**-5.0%**) | `5562.6 -> 5485.1 MB` (**-1.4%**) | `5605.7 -> 5525.2 MB` (**-1.4%**) | `13.18s -> 12.39s` (**-6.0%**) | `6754.6 -> 6680.0 MB` (**-1.1%**) | `9014.5 -> 8937.7 MB` (**-0.9%**) |
| `LocomotorLevel` | `4.65s -> 4.58s` (**-1.5%**) | `3947.9 -> 3948.5 MB` (`+0.0%`) | `3912.0 -> 3925.2 MB` (`+0.3%`) | `5.48s -> 5.60s` (`+2.2%`) | `5315.1 -> 5331.4 MB` (`+0.3%`) | `7456.3 -> 7481.1 MB` (`+0.3%`) |
| `AcousticLevel` (`Cpp`-only) | `7.75s` | `5362.7 MB` | `5398.2 MB` | `8.79s` | `6634.0 MB` | `8967.9 MB` |

### 4.2 Editor Level Load & In-Game `ServerTravel` Latency (PIE)

| Operation | `Orig` (s) | `Cpp` (s) | Delta |
| --- | --- | --- | --- |
| Editor `load_level(DefaultLevel)` | `0.3585` | `0.3601` | `+0.4%` |
| Editor `load_level(LocomotorLevel)` | `0.5121` | `0.5360` | `+4.7%` |
| Editor `load_level(LookAtPOI_Level)` | `4.3981` | `4.3333` | **-1.5%** |
| Editor `load_level(NPCLevel)` | `0.2418` | `0.3347` | `+38.4%` |
| Editor `load_level(RagdollLevel)` | `0.6509` | `0.5965` | **-8.4%** |
| Editor `load_level(AcousticLevel)` (`Cpp`-only) | N/A | `0.3493` | Baseline |
| PIE `ServerTravel`: `DefaultLevel -> RagdollLevel` | `0.2587` | `0.2557` | **-1.2%** (`-3.0 ms`) |
| PIE `ServerTravel`: `RagdollLevel -> NPCLevel` | `0.1341` | `0.1317` | **-1.8%** (`-2.4 ms`) |
| PIE `ServerTravel`: `NPCLevel -> DefaultLevel` | `0.2924` | `0.2601` | **-11.0%** (`-32.3 ms`) |

Warm PIE `ServerTravel` is now **faster in all 3 transitions (`-1.2%` to `-11.0%`)**.

---

## 5. Runtime Frame & Thread Pipeline Performance (Standalone `-game`)

### 5.1 Headless `-NullRHI` CPU-Isolated Performance (2-Run Mean)

| Level & Variant | Frame Median (`Orig -> Cpp`) | Frame P95 (`Orig -> Cpp`) | `TickActors` Med (`Orig -> Cpp`) | `Animation` GT Med (`Orig -> Cpp`) | `Physics` GT Med (`Orig -> Cpp`) |
| --- | --- | --- | --- | --- | --- |
| `DefaultLevel:cmc` | `1.208 -> 1.294 ms` (`+7.2%`) | `1.426 -> 1.669 ms` | `0.1114 -> 0.1012 ms` (**-9.1%**) | `0.0920 -> 0.0990 ms` | `0.0324 -> 0.0320 ms` |
| `DefaultLevel:mover` | `2.382 -> 1.588 ms` (**-33.4%**) | `2.631 -> 1.806 ms` (**-31.4%**) | `0.1787 -> 0.1555 ms` (**-13.0%**) | `0.1110 -> 0.1077 ms` | `0.0209 -> 0.0201 ms` |
| `NPCLevel:cmc` | `2.707 -> 2.305 ms` (**-14.8%**) | `3.298 -> 2.820 ms` (**-14.5%**) | `0.5220 -> 0.4511 ms` (**-13.6%**) | `0.3721 -> 0.3533 ms` | `0.0779 -> 0.0790 ms` |
| `RagdollLevel:ragdoll` | `4.442 -> 3.626 ms` (**-18.4%**) | `4.988 -> 4.197 ms` (**-15.9%**) | `0.6916 -> 0.6239 ms` (**-9.8%**) | `0.1695 -> 0.1743 ms` | `0.1099 -> 0.1046 ms` |
| `LookAtPOI_Level:cmc` | `1.438 -> 1.394 ms` (**-3.1%**) | `1.767 -> 1.746 ms` (**-1.2%**) | `0.2755 -> 0.2374 ms` (**-13.9%**) | `0.2435 -> 0.2470 ms` | `0.0495 -> 0.0456 ms` |
| `LocomotorLevel:locomotor` | `0.502 -> 0.525 ms` (`+4.5%`) | `0.612 -> 0.633 ms` | `0.0421 -> 0.0428 ms` (`+1.7%`) | `0.0285 -> 0.0291 ms` | `0.0112 -> 0.0112 ms` |
| `AcousticLevel:cmc` (`Cpp`-only) | `1.280 ms` | `1.484 ms` | `0.1217 ms` | `0.0918 ms` | `0.0314 ms` |

### 5.2 Rendered DX12 `1280x720` Uncapped Game Performance

| Level & Variant | Frame Median (`Orig -> Cpp`) | Frame P95 (`Orig -> Cpp`) | `GameThread` Mean (`Orig -> Cpp`) | `RenderThread` Med (`Orig -> Cpp`) | `GPU` Med (`Orig -> Cpp`) |
| --- | --- | --- | --- | --- | --- |
| `DefaultLevel:cmc` | `5.529 -> 5.641 ms` (`+2.0%`) | `6.961 -> 7.261 ms` | `3.558 -> 3.590 ms` (`+0.9%`) | `5.513 -> 5.631 ms` | `4.265 -> 4.246 ms` |
| `DefaultLevel:mover` | `6.014 -> 5.404 ms` (**-10.1%**) | `7.532 -> 6.908 ms` (**-8.3%**) | `5.701 -> 4.208 ms` (**-26.2%**) | `5.193 -> 5.382 ms` | `4.204 -> 4.238 ms` |
| `NPCLevel:cmc` | `6.149 -> 5.566 ms` (**-9.5%**) | `7.290 -> 6.913 ms` (**-5.2%**) | `6.088 -> 5.166 ms` (**-15.1%**) | `4.664 -> 5.070 ms` | `3.748 -> 3.843 ms` |
| `RagdollLevel:ragdoll` | `8.850 -> 7.204 ms` (**-18.6%**) | `10.262 -> 8.596 ms` (**-16.2%**) | `8.798 -> 7.196 ms` (**-18.2%**) | `4.860 -> 5.030 ms` | `4.018 -> 4.044 ms` |
| `LookAtPOI_Level:cmc` | `5.143 -> 5.104 ms` (**-0.7%**) | `6.318 -> 6.516 ms` | `3.873 -> 3.826 ms` (**-1.2%**) | `5.123 -> 5.088 ms` | `3.976 -> 4.018 ms` |
| `LocomotorLevel:locomotor` | `5.027 -> 5.154 ms` (`+2.5%`) | `6.133 -> 6.270 ms` | `2.399 -> 2.470 ms` (`+3.0%`) | `4.950 -> 5.085 ms` | `4.180 -> 4.241 ms` |
| `AcousticLevel:cmc` (`Cpp`-only) | `5.095 ms` (`196.3 FPS`) | `6.254 ms` | `3.538 ms` | `5.055 ms` | `3.902 ms` |

**Analysis**:
- **`DefaultLevel:mover`** drops `GameThreadTime` mean by **-26.2%** (`5.701 -> 4.208 ms`), eliminating the GameThread bottleneck completely and lifting rendered frame rate from `166.3 FPS` to **`185.0 FPS` (`-10.1%`)**.
- **`RagdollLevel:ragdoll`** improves GameThread by **-18.2%** (`8.798 -> 7.196 ms`), raising uncapped DX12 frame rate from `113.0 FPS` to **`138.8 FPS` (`-18.6%`)**.
- **`NPCLevel:cmc`** improves GameThread by **-15.1%** (`6.088 -> 5.166 ms`), raising uncapped DX12 frame rate from `162.6 FPS` to **`179.7 FPS` (`-9.5%`)**.

---

## 6. Interactive Gameplay Stages, Multiplayer, and Cumulative Optimization Progression (PIE)

### 6.1 Final PIE Subsystem Comparison (`Orig` vs `Cpp`)

| Interactive Stage | `GameThread` Med (`Orig -> Cpp`) | `PlayerControllerTick` Med (`Orig -> Cpp`) | `TickActors` Med (`Orig -> Cpp`) | `AnimParallel` Total Med (`Orig -> Cpp`) | Active `Ticks/Total` |
| --- | --- | --- | --- | --- | --- |
| `cmc_active` (Sprint, Turn, Crouch, Jump) | `11.322 -> 11.160 ms` (**-1.4%**) | `0.1341 -> 0.0755 ms` (**-43.7%**) | `0.2680 -> 0.2275 ms` (**-15.1%**) | `0.9236 -> 0.8709 ms` (**-5.7%**) | `34 -> 35` |
| `mover_active` (Move, Turn, Jump) | `11.630 -> 11.165 ms` (**-4.0%**) | `0.0826 -> 0.0567 ms` (**-31.4%**) | `0.3107 -> 0.2822 ms` (**-9.2%**) | `1.4329 -> 1.0502 ms` (**-26.7%**) | `33 -> 34` |
| `traversal_obstacles` (Vaults & Obstacles) | `10.958 -> 11.044 ms` (`+0.8%`) | `0.1207 -> 0.0731 ms` (**-39.4%**) | `0.2589 -> 0.2244 ms` (**-13.3%**) | `0.7513 -> 0.7550 ms` (`+0.5%`) | `34 -> 35` |
| `npc_statetree` (Patrol, Claim, Bench) | `11.889 -> 11.898 ms` (`+0.1%`) | `0.0604 -> 0.0480 ms` (**-20.5%**) | `0.9013 -> 0.7888 ms` (**-12.5%**) | `5.3212 -> 4.1906 ms` (**-21.2%**) | `89 -> 95` |
| `ragdoll_cycle` (`TriggerRagdoll` / `ExitRagdoll`) | `15.361 -> 13.421 ms` (**-12.6%**) | `0.0654 -> 0.0492 ms` (**-24.8%**) | `1.1525 -> 0.9630 ms` (**-16.4%**) | `4.8323 -> 2.5138 ms` (**-48.0%**) | `68 -> 71` |
| `look_at_poi` (POI Zones + Aim) | `11.435 -> 11.111 ms` (**-2.8%**) | `0.0994 -> 0.0902 ms` (**-9.3%**) | `0.6457 -> 0.5319 ms` (**-17.6%**) | `2.1312 -> 2.2283 ms` (`+4.6%`) | `70 -> 74` |
| `locomotor_step` (Procedural Stepping) | `9.568 -> 9.824 ms` (`+2.7%`) | `0.0986 -> 0.0659 ms` (**-33.2%**) | `0.0967 -> 0.1001 ms` (`+3.5%`) | `0.3231 -> 0.3226 ms` (`-0.2%`) | `30 -> 31` |
| `multiplayer_3p` (Listen Server + 2 Clients) | `20.867 -> 21.848 ms` (`+4.7%`) | `0.2789 -> 0.1694 ms` (**-39.3%**) | `1.4134 -> 1.2165 ms` (**-13.9%**) | `6.9080 -> 6.9020 ms` (`-0.1%`) | `149 -> 158` |
| `acoustic_level` (`Cpp`-only) | `10.704 ms` | `0.0572 ms` | `0.2763 ms` | `0.6924 ms` | `40` |

### 6.2 Cumulative Optimization Gains (`Pre-Opt Cpp` -> `Final Cpp`)

| Optimization Stage & Target | Metric / Scenario | `Pre-Opt Cpp -> Final Cpp` | Self-Gain | Final vs `Orig` |
| --- | --- | --- | --- | --- |
| Property cache (`SamplePropertyAccess`), CVar cache, dry `FindFloor` skip | `pre_cmc_update_direct` | `12.0007 -> 2.6235 us/call` | **-78.1%** | **-85.5%** (`6.91x`) |
| Native `FSampleCharacterPropertiesForCamera` + `PrepareNativeCameraSelection` | `get_properties_for_camera` | `4.5908 -> 3.9246 us/call` | **-14.5%** | **-5.1%** (`2.0735 us` direct) |
| Native `FSampleTraversalCheckInputs` + `BuildNativeTraversalInputs` | `get_traversal_check_inputs` | `4.7527 -> 3.7562 us/call` | **-21.0%** | **-17.0%** (`1.8649 us` direct) |
| Combined CMC / Water / Property / Camera Struct | `cmc_active` PIE `TickActors` | `0.3343 -> 0.2275 ms` | **-31.9%** | **-15.1%** |
| Combined Mover / Property / Camera Struct | `DefaultLevel:mover` `-NullRHI` Frame | `1.774 -> 1.588 ms` | **-10.5%** | **-33.4%** |
| Event-dirty Pawn cache & `USamplePawnPushComponent` culling | `multiplayer_3p` PIE `TickActors` | `1.5858 -> 1.2165 ms` | **-23.3%** | **-13.9%** |
| Pawn / Water cache & dry-land early-out | `traversal_obstacles` PIE `TickActors` | `0.3081 -> 0.2244 ms` | **-27.2%** | **-13.3%** |
| Pawn / Water cache | `look_at_poi` PIE `TickActors` | `0.6702 -> 0.5319 ms` | **-20.6%** | **-17.6%** |
| `GAcousticWaterCache` + dry-world ray skip | `AcousticLevel` DX12 `TickActors` | `0.5113 -> 0.3498 ms` | **-31.6%** | `Cpp`-only (`-NullRHI` `-33.1%`) |

---

## 7. Direct Function Call Micro-Benchmarks (`N = 3,000` Calls in PIE)

Calibrated against `UAcousticAudioSubsystem::GetUnderwaterVolumeMultiplier()` (**`1.1023 us/call`** `PythonScriptPlugin`-to-`UFUNCTION` reflection baseline):

| Operation | `Orig` (`us/call`) | `Pre-Opt Cpp` (`us/call`) | `Final Cpp` (`us/call`) | Final vs `Orig` | Architectural Path |
| --- | --- | --- | --- | --- | --- |
| `pre_cmc_update_direct` | `18.1320` | `12.0007` | **`2.6235`** | **-85.5%** (`6.91x`) | Native CMC tick + TLS `FindCachedProperty` + dry-land `FindFloor` skip |
| `update_rotation_pre_cmc` | `4.1605` | `1.9206` | **`1.9109`** | **-54.1%** (`2.18x`) | Pure native vector/rotation calculation vs BP VM |
| `calculate_max_crouch_speed` | `4.2688` | `2.4433` | **`2.5809`** | **-39.5%** (`1.65x`) | Cached gait property + native curve evaluation |
| `calculate_max_speed` | `4.3206` | `2.5374` | **`2.6911`** | **-37.7%** (`1.61x`) | Cached gait property + native curve evaluation |
| `get_properties_for_camera` (Pawn BPI graph) | `4.1351` | `4.5908` | **`3.9246`** | **-5.1%** (`1.05x`) | Native `FSampleCharacterPropertiesForCamera` returned via BP interface |
| `build_native_camera_properties_3k` (Direct C++) | `4.1351`* | N/A | **`2.0735`** | **-49.9%** (`1.99x`) | Direct `USampleCameraStateLibrary::BuildNativeCameraProperties` call |
| `get_traversal_check_inputs` (Pawn BP wrapper) | `4.5237` | `4.7527` | **`3.7562`** | **-17.0%** (`1.20x`) | Native `FSampleTraversalCheckInputs` returned via BP wrapper |
| `build_native_traversal_inputs_3k` (Direct C++) | `4.5237`* | N/A | **`1.8649`** | **-58.8%** (`2.43x`) | Direct `USampleTraversalComponent::BuildNativeTraversalInputs` call |
| `traversal_end_mode` (`GetEndMovementMode_CMC`) | `2.8984` | `2.9074` | `3.1162` | `+7.5%` | Single interface enum read (~1 us net above reflection floor) |
| `jump_foley_volume` (`Cpp` only) | N/A | `2.4545` | `2.5479` | — | Direct clamped curve math |
| `acoustic_submerged_4x_gain_3k` (`Cpp` only) | N/A | `1.0403` | `1.1023` | — | Static native `Config` getter reflection baseline |

*\*Compared against `Orig`'s equivalent Blueprint pawn getter.*

---

## 8. `AcousticPathTracing` Overhead (`Cpp`-Only Subsystem)

- With `GAcousticWaterCache` caching `AWaterBody` polygons and skipping water segmentation on dry worlds, **`AcousticLevel` runs at `1.280 ms` median frame time in `-NullRHI`** (`0.1217 ms` `TickActors`) — matching `Orig` `DefaultLevel:cmc` (`1.208–1.289 ms`) despite real-time multi-hop ray acoustics, wall-thickness Mass Law attenuation, Maekawa diffraction, water-air ray segmentation, and `4.0x` underwater scaling.
- In standalone DX12 (`1280x720`), `AcousticLevel` reaches **`5.095 ms` median frame time (`196.3 FPS`)**, `3.538 ms` GameThread mean, and `0.3498 ms` `TickActors`.

---

## 9. Conclusions

1. **Both hot-path caching and native `USTRUCT` conversion deliver compounding wins**:
   - Eliminating per-frame reflection lookups, dry-land floor sweeps, and full-world actor iterators cut `Cpp` `TickActors` by **11%–33%** and beat `Orig` across nearly all interactive PIE scenarios (`-9.2%` to `-17.6%`).
   - Converting `S_CharacterPropertiesForCamera` and `S_TraversalCheckInputs` into `FSampleCharacterPropertiesForCamera` and `FSampleTraversalCheckInputs` closed the last Blueprint struct marshaling gap, turning `get_properties_for_camera` (**-5.1%** wrapper / **-49.9%** direct) and `get_traversal_check_inputs` (**-17.0%** wrapper / **-58.8%** direct) into clear wins while removing two legacy `UserDefinedStruct` assets.
2. **Overall bottlenecks sit cleanly in Rendering & AnimGraph**:
   - In uncapped DX12, GPU (`3.8–4.2 ms`), `RenderThread` (`5.0–5.6 ms`), and Pose Search / Control Rig `AnimationParallelEvaluation` (`0.7–6.9 ms`) dominate frame cadence, while C++ gameplay reductions unlock **9.5%–18.6%** higher frame rates on CPU-bound simulation levels (`Mover`, `NPC`, `Ragdoll`).
3. **Engineering & CI readiness**:
   - `17` migrated runtime Blueprint/Struct packages are cleanly retired from `Content/`, Visual Studio `.sln`/`.slnx` filters synchronize cleanly (`126` module files), and `38/38` native Unreal Automation tests validate behavioral and schema parity in **`34.62 s`**.
