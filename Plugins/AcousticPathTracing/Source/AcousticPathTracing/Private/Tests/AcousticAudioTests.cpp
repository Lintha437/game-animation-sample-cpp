#include "AcousticAudioLibrary.h"
#include "AcousticAudioSettings.h"
#include "AcousticAudioSubsystem.h"
#include "AcousticObstructionController.h"
#include "AcousticSurfaceBeacon.h"
#include "OrbitAudioEmitter.h"

#include "Components/AudioComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundWave.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FAcousticPathTracingTest,
    "AcousticPathTracing.Audio.AcousticPathTracing",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAcousticPathTracingTest::RunTest(const FString& Parameters)
{
    FSoundAttenuationSettings Settings;
    UAcousticAudioSubsystem::ConfigureAcousticAttenuationSettings(Settings, nullptr);
    TestTrue(TEXT("Distance volume attenuation is enabled"), Settings.bAttenuate != 0);
    TestTrue(TEXT("3D spatialization is enabled"), Settings.bSpatialize != 0);
    TestTrue(TEXT("Air absorption low-pass filtering is enabled"), Settings.bAttenuateWithLPF != 0);
    TestFalse(TEXT("UE5 coarse single-ray occlusion disabled in favor of physical path solver"), Settings.bEnableOcclusion != 0);
    TestTrue(TEXT("Reverb distance send is enabled"), Settings.bEnableReverbSend != 0);
    TestTrue(TEXT("Inner full-volume sphere radius is tight (< 75 cm)"), Settings.AttenuationShapeExtents.X < 75.0);
    TestTrue(TEXT("Falloff distance covers realistic spatial range (>= 1500 cm)"), Settings.FalloffDistance >= 1500.0f);
    TestTrue(TEXT("Air absorption reduces high frequencies over distance"), Settings.LPFFrequencyAtMax < Settings.LPFFrequencyAtMin);

    const FAcousticEnvironmentState OpenState =
        UAcousticAudioSubsystem::EvaluateEnvironmentFromRayMetrics(0.05f, 0.0f, 3500.0f);
    const FAcousticEnvironmentState SmallRoomState =
        UAcousticAudioSubsystem::EvaluateEnvironmentFromRayMetrics(0.85f, 0.90f, 280.0f);
    const FAcousticEnvironmentState LargeHallState =
        UAcousticAudioSubsystem::EvaluateEnvironmentFromRayMetrics(0.88f, 0.95f, 1500.0f);
    const FAcousticEnvironmentState CavernousHallState =
        UAcousticAudioSubsystem::EvaluateEnvironmentFromRayMetrics(0.96f, 1.0f, 2900.0f);

    TestTrue(TEXT("Open outdoor space has short dry decay (< 0.65s)"), OpenState.DecayTimeSeconds < 0.65f);
    TestTrue(TEXT("Open outdoor space keeps low reverb wet level (< 0.16)"), OpenState.WetLevel < 0.16f);
    TestTrue(TEXT("Enclosed spaces increase decay time over outdoors"), LargeHallState.DecayTimeSeconds > OpenState.DecayTimeSeconds + 1.0f);
    TestTrue(TEXT("Enclosed spaces increase wet reverb over outdoors"), LargeHallState.WetLevel > OpenState.WetLevel + 0.20f);
    TestTrue(TEXT("Small room triggers shorter early reflection delay than large hall"),
        SmallRoomState.ReflectionsDelay < LargeHallState.ReflectionsDelay);
    TestTrue(TEXT("Cavernous enclosed hall exhibits slower acoustic reflection arrival than medium hall"),
        CavernousHallState.ReflectionsDelay > LargeHallState.ReflectionsDelay &&
        CavernousHallState.LateDelay > LargeHallState.LateDelay &&
        CavernousHallState.DecayTimeSeconds > LargeHallState.DecayTimeSeconds);

    float SolidDelaySec = 0.0f, SolidGain = 0.0f, SolidCutoffHz = 0.0f;
    float LiquidDelaySec = 0.0f, LiquidGain = 0.0f, LiquidCutoffHz = 0.0f;
    float SubmergedDelaySec = 0.0f, SubmergedGain = 0.0f, SubmergedCutoffHz = 0.0f;

    UAcousticAudioSubsystem::EvaluateSurfaceReflectionResponse(
        false, false, 0.25f, 2.4f, 1200.0f, 1500.0f, 500.0f,
        SolidDelaySec, SolidGain, SolidCutoffHz);
    UAcousticAudioSubsystem::EvaluateSurfaceReflectionResponse(
        true, false, 0.0f, 1.0f, 1200.0f, 1500.0f, 500.0f,
        LiquidDelaySec, LiquidGain, LiquidCutoffHz);
    UAcousticAudioSubsystem::EvaluateSurfaceReflectionResponse(
        true, true, 0.0f, 1.0f, 1200.0f, 1500.0f, 500.0f,
        SubmergedDelaySec, SubmergedGain, SubmergedCutoffHz);

    TestTrue(TEXT("Air-borne reflection arrival delta matches ~343 m/s propagation time ((1200+1500-500)/34300)"),
        FMath::IsNearlyEqual(SolidDelaySec, 2200.0f / 34300.0f, 0.002f));
    TestTrue(TEXT("Liquid surface reflection retains higher brightness and reflectivity than concrete solid"),
        LiquidCutoffHz > SolidCutoffHz + 1000.0f && LiquidGain >= SolidGain);
    TestTrue(TEXT("Submerged liquid acoustic propagation travels faster with heavy HF damping"),
        SubmergedDelaySec < LiquidDelaySec * 0.5f && SubmergedCutoffHz < 400.0f);

    float ThinWoodGain = 0.0f, ThinWoodCutoff = 0.0f;
    float MediumConcreteGain = 0.0f, MediumConcreteCutoff = 0.0f;
    float ThickConcreteGain = 0.0f, ThickConcreteCutoff = 0.0f;
    float AirWaterCrossGain = 0.0f, AirWaterCrossCutoff = 0.0f;
    float SameWaterGain = 0.0f, SameWaterCutoff = 0.0f;
    float SubmergedSameWaterGain = 0.0f, SubmergedSameWaterCutoff = 0.0f;

    UAcousticAudioSubsystem::EvaluateSegmentTransmissionPhysics(
        400.0f, 4.0f, 0.65f, 1, 0.0f, 0, ThinWoodGain, ThinWoodCutoff);
    UAcousticAudioSubsystem::EvaluateSegmentTransmissionPhysics(
        400.0f, 25.0f, 2.4f, 1, 0.0f, 0, MediumConcreteGain, MediumConcreteCutoff);
    UAcousticAudioSubsystem::EvaluateSegmentTransmissionPhysics(
        400.0f, 60.0f, 2.4f, 1, 0.0f, 0, ThickConcreteGain, ThickConcreteCutoff);
    UAcousticAudioSubsystem::EvaluateSegmentTransmissionPhysics(
        400.0f, 0.0f, 1.0f, 0, 200.0f, 2, AirWaterCrossGain, AirWaterCrossCutoff);
    UAcousticAudioSubsystem::EvaluateSegmentTransmissionPhysics(
        400.0f, 0.0f, 1.0f, 0, 400.0f, 0, SameWaterGain, SameWaterCutoff);
    UAcousticAudioSubsystem::EvaluateSegmentTransmissionPhysics(
        150.0f, 0.0f, 1.0f, 0, 150.0f, 0, SubmergedSameWaterGain, SubmergedSameWaterCutoff, 40.0f);

    TestTrue(TEXT("Wall transmission decreases monotonically with concrete wall thickness while remaining audible (> 0.10 at 60 cm)"),
        MediumConcreteGain < ThinWoodGain &&
        ThickConcreteGain < MediumConcreteGain &&
        ThickConcreteGain >= 0.10f &&
        ThickConcreteCutoff < MediumConcreteCutoff &&
        MediumConcreteCutoff < ThinWoodCutoff);
    TestTrue(TEXT("Air-liquid boundary crossings impose strong impedance reflection loss vs same-medium water"),
        AirWaterCrossGain < SameWaterGain * 0.10f);
    TestTrue(TEXT("Liquid propagation heavily filters high frequencies (< 800 Hz)"),
        SameWaterCutoff < 800.0f);
    TestTrue(TEXT("Submerged listener ear physics strongly muffle even short in-water paths like underwater footsteps"),
        SubmergedSameWaterGain < 0.45f && SubmergedSameWaterCutoff <= 240.0f);

    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Transient game world"), World))
    {
        return false;
    }
    ON_SCOPE_EXIT { World->DestroyWorld(false); };
    World->InitializeActorsForPlay(FURL());
    World->BeginPlay();

    const FVector ListenerLoc(0.0, 0.0, 100.0);
    const FVector NearSourceLoc(300.0, 0.0, 100.0);
    const FVector FarSourceLoc(1400.0, 0.0, 100.0);
    TArray<const AActor*> Ignored;

    const FAcousticSourcePathResult NearClear = UAcousticAudioSubsystem::EvaluateSourceAcousticPath(
        *World, NearSourceLoc, ListenerLoc, OpenState, Ignored);
    const FAcousticSourcePathResult FarClear = UAcousticAudioSubsystem::EvaluateSourceAcousticPath(
        *World, FarSourceLoc, ListenerLoc, OpenState, Ignored);

    TestEqual(TEXT("Clear near path has full direct visibility"), NearClear.DirectVisibility, 1.0f);
    TestTrue(TEXT("Distant clear source loses high frequencies via air absorption"),
        FarClear.LowPassCutoffHz < NearClear.LowPassCutoffHz);

    AActor* Wall = World->SpawnActor<AActor>();
    UBoxComponent* Box = NewObject<UBoxComponent>(Wall);
    Box->SetBoxExtent(FVector(25.0, 500.0, 300.0));
    Box->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    Box->SetCollisionResponseToAllChannels(ECR_Block);
    Wall->SetRootComponent(Box);
    Box->RegisterComponent();
    Wall->SetActorLocation(FVector(300.0, 0.0, 120.0));

    const FAcousticSourcePathResult OccludedPath = UAcousticAudioSubsystem::EvaluateSourceAcousticPath(
        *World, FVector(600.0, 0.0, 100.0), ListenerLoc, LargeHallState, Ignored);

    TestEqual(TEXT("Wall blocks direct acoustic ray"), OccludedPath.DirectVisibility, 0.0f);
    TestTrue(TEXT("Occluded source reduces direct transmission gain"), OccludedPath.TransmissionGain < 0.65f);
    TestTrue(TEXT("Occluded source lowers low-pass cutoff below clear signal"), OccludedPath.LowPassCutoffHz < 5500.0f);
    TestTrue(TEXT("Occluded source in enclosed space elevates reverb send"), OccludedPath.ReverbSendLevel > 0.50f);

    UAcousticAudioSubsystem* AcousticSubsystem = World->GetSubsystem<UAcousticAudioSubsystem>();
    TestNotNull(TEXT("Acoustic audio subsystem created on game world"), AcousticSubsystem);
    if (AcousticSubsystem)
    {
        USoundAttenuation* SharedAttenuation = AcousticSubsystem->GetAcousticAttenuation();
        TestNotNull(TEXT("Subsystem provides acoustic AttenuationSettings"), SharedAttenuation);
        if (SharedAttenuation)
        {
            TestTrue(TEXT("Shared attenuation enables distance rolloff, spatialization, and relies on subsystem path solver"),
                SharedAttenuation->Attenuation.bAttenuate != 0 &&
                SharedAttenuation->Attenuation.bEnableOcclusion == 0 &&
                SharedAttenuation->Attenuation.bSpatialize != 0);
        }

        TestEqual(TEXT("Default receiver/global volume multiplier is 1.0"),
            UAcousticAudioSubsystem::GetGlobalVolumeMultiplier(), 1.0f);
        TestEqual(TEXT("Default emitter-side volume multiplier is 4.0"),
            UAcousticAudioSubsystem::GetEmitterVolumeMultiplier(), 4.0f);
        TestEqual(TEXT("Default underwater playback intensity multiplier is 4.0"),
            UAcousticAudioSubsystem::GetUnderwaterVolumeMultiplier(), 4.0f);

        const float SpreadInner = UAcousticAudioSubsystem::ComputeSphericalSpreadingGain(50.0f);
        const float Spread5m = UAcousticAudioSubsystem::ComputeSphericalSpreadingGain(500.0f);
        const float Spread50m = UAcousticAudioSubsystem::ComputeSphericalSpreadingGain(5000.0f);
        const float Spread100m = UAcousticAudioSubsystem::ComputeSphericalSpreadingGain(10000.0f);
        TestEqual(TEXT("Spreading gain at InnerRadius is 1.0"), SpreadInner, 1.0f);
        TestTrue(TEXT("Continuous spherical spreading decays monotonically past 4200 cm without distance cliff"),
            Spread5m > Spread50m && Spread50m > Spread100m && Spread100m > 0.0f);

        const FAcousticSourcePathResult Mid4xResult = UAcousticAudioSubsystem::EvaluateSourceAcousticPath(
            *World, FVector(-6000.0, 0.0, 100.0), ListenerLoc, OpenState, Ignored, 4.0f, false);
        TestFalse(TEXT("4x emitter remains above audibility cutoff at 60m in clear air"), Mid4xResult.bBelowAudibleThreshold);
        TestEqual(TEXT("Clear air path keeps 1.0 underwater intensity scale"), Mid4xResult.UnderwaterGainMultiplier, 1.0f);
        TestTrue(TEXT("4x emitter retains realistic ISO air clarity at 60m (>= 4500 Hz, Gain > 0.90)"),
            Mid4xResult.TransmissionGain > 0.90f && Mid4xResult.LowPassCutoffHz >= 4500.0f);

        const FAcousticSourcePathResult InterStationResult = UAcousticAudioSubsystem::EvaluateSourceAcousticPath(
            *World, FVector(-16000.0, 0.0, 100.0), ListenerLoc, OpenState, Ignored, 4.0f, false);
        TestTrue(TEXT("Adjacent station spacing >= 160m drops 4x emitter below audibility threshold to avoid cross-talk"),
            InterStationResult.bBelowAudibleThreshold && InterStationResult.TransmissionGain == 0.0f);

        const FAcousticSourcePathResult SubmergedHeadResult = UAcousticAudioSubsystem::EvaluateSourceAcousticPath(
            *World, NearSourceLoc, ListenerLoc, OpenState, Ignored, 4.0f, true);
        const float ExpectedUnboostedAmplitude =
            4.0f * UAcousticAudioSubsystem::ComputeSphericalSpreadingGain(300.0f) * SubmergedHeadResult.TransmissionGain;
        TestTrue(TEXT("Submerged listener head enforces air->water boundary and deep underwater muffling (<= 340 Hz) with 4x intensity scaling"),
            SubmergedHeadResult.AirLiquidInterfaceCount >= 1 &&
            SubmergedHeadResult.LiquidPathCm > 0.0f &&
            SubmergedHeadResult.LowPassCutoffHz <= 340.0f &&
            SubmergedHeadResult.TransmissionGain < 0.25f &&
            FMath::IsNearlyEqual(SubmergedHeadResult.UnderwaterGainMultiplier, 4.0f, 1e-3f) &&
            FMath::IsNearlyEqual(SubmergedHeadResult.EffectivePropagatedAmplitude, ExpectedUnboostedAmplitude * 4.0f, 1e-3f));

        USoundWave* DummyWave = NewObject<USoundWave>();
        DummyWave->Duration = 0.5f;
        UAudioComponent* AudioComp = NewObject<UAudioComponent>(Wall);
        AudioComp->SetSound(DummyWave);
        AudioComp->bAllowSpatialization = true;
        AudioComp->RegisterComponent();
        AcousticSubsystem->RegisterSpatialAudioComponent(AudioComp, 4.0f);
        TestNotNull(TEXT("Registered AudioComponent receives acoustic AttenuationSettings"),
            AudioComp->AttenuationSettings.Get());
        TestTrue(TEXT("Registered AudioComponent preserves 4x emitter volume multiplier"),
            FMath::IsNearlyEqual(AudioComp->VolumeMultiplier, 4.0f, 1e-3f));

        // Simulate re-discovery of an already-scaled component after a tick cleanup without BaseVolumeOverride.
        AcousticSubsystem->Tick(0.05f);
        AcousticSubsystem->RegisterSpatialAudioComponent(AudioComp);
        TestTrue(TEXT("Re-registering scaled AudioComponent does not compound volume multiplier"),
            FMath::IsNearlyEqual(AudioComp->VolumeMultiplier, 4.0f, 1e-3f));

        if (World->GetAudioDeviceRaw() != nullptr)
        {
            UAudioComponent* Spawned = UAcousticAudioLibrary::PlaySpatialSoundAtLocation(
                World, DummyWave, NearSourceLoc);
            TestNotNull(TEXT("Spatial helper spawns AudioComponent when audio device is active"), Spawned);
            if (Spawned)
            {
                TestTrue(TEXT("Spawned spatial sound applies 4x emitter volume multiplier at spawn"),
                    FMath::IsNearlyEqual(Spawned->VolumeMultiplier, 4.0f, 1e-3f));
            }
        }
    }

    if (AAcousticSurfaceBeacon* SurfaceBeacon = World->SpawnActor<AAcousticSurfaceBeacon>())
    {
        TestTrue(TEXT("Surface beacon defaults to 4x emitter source volume"),
            FMath::IsNearlyEqual(SurfaceBeacon->SourceVolumeMultiplier, 4.0f, 1e-3f));
        TestTrue(TEXT("Surface beacon creates spatial audio component"),
            SurfaceBeacon->FindComponentByClass<UAudioComponent>() != nullptr);
        SurfaceBeacon->VisualStyle = EAcousticBeaconVisualStyle::TickingClock;
        SurfaceBeacon->UpdateVisualIndicators();
    }

    // Partial baffle with open side/overhead air paths vs completely sealed barrier (zero air path).
    Wall->Destroy();
    AActor* PartialBaffle = World->SpawnActor<AActor>();
    UBoxComponent* PartialBox = NewObject<UBoxComponent>(PartialBaffle);
    PartialBox->SetBoxExtent(FVector(20.0, 120.0, 120.0));
    PartialBox->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    PartialBox->SetCollisionResponseToAllChannels(ECR_Block);
    PartialBaffle->SetRootComponent(PartialBox);
    PartialBox->RegisterComponent();
    PartialBaffle->SetActorLocation(FVector(300.0, 0.0, 100.0));

    const FAcousticSourcePathResult PartialPath = UAcousticAudioSubsystem::EvaluateSourceAcousticPath(
        *World, FVector(600.0, 0.0, 100.0), ListenerLoc, OpenState, Ignored, 4.0f, false);
    TestEqual(TEXT("Partial baffle blocks direct LOS ray"), PartialPath.DirectVisibility, 0.0f);
    TestTrue(TEXT("Partial baffle preserves open air propagation path"), PartialPath.bHasOpenAirPath);
    TestTrue(TEXT("Maekawa open-air detour keeps strong transmission gain (>= 0.52)"), PartialPath.TransmissionGain >= 0.52f);
    TestTrue(TEXT("Maekawa open-air detour preserves bright high-frequency cutoff (>= 3200 Hz)"),
        PartialPath.LowPassCutoffHz >= 3200.0f);

    AActor* SealedBarrier = World->SpawnActor<AActor>();
    UBoxComponent* SealedBox = NewObject<UBoxComponent>(SealedBarrier);
    SealedBox->SetBoxExtent(FVector(30.0, 1600.0, 1200.0));
    SealedBox->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    SealedBox->SetCollisionResponseToAllChannels(ECR_Block);
    SealedBarrier->SetRootComponent(SealedBox);
    SealedBox->RegisterComponent();
    SealedBarrier->SetActorLocation(FVector(300.0, 0.0, 120.0));

    const FAcousticSourcePathResult SealedPath = UAcousticAudioSubsystem::EvaluateSourceAcousticPath(
        *World, FVector(600.0, 0.0, 100.0), ListenerLoc, LargeHallState, Ignored, 4.0f, false);
    TestFalse(TEXT("Completely sealed wall eliminates all open air paths"), SealedPath.bHasOpenAirPath);
    TestTrue(TEXT("Sealed 60 cm wall remains quietly audible near wall while attenuating substantially (0.10..0.24)"),
        SealedPath.TransmissionGain >= 0.10f && SealedPath.TransmissionGain <= 0.24f);
    TestTrue(TEXT("Sealed wall strongly muffles high frequencies (< 1200 Hz)"), SealedPath.LowPassCutoffHz < 1200.0f);
    TestTrue(TEXT("Partial open-air detour delivers much higher gain than sealed barrier"),
        PartialPath.TransmissionGain > (SealedPath.TransmissionGain * 3.0f));

    if (AAcousticObstructionController* Controller = World->SpawnActor<AAcousticObstructionController>())
    {
        Controller->PartialObstacleActor = PartialBaffle;
        Controller->FullObstacleActor = SealedBarrier;
        Controller->SetObstructionMode(EAcousticObstructionMode::Unobstructed);
        TestFalse(TEXT("Unobstructed mode disables partial barrier collision"), PartialBaffle->GetActorEnableCollision());
        TestFalse(TEXT("Unobstructed mode disables sealed barrier collision"), SealedBarrier->GetActorEnableCollision());

        Controller->CycleObstructionMode();
        TestEqual(TEXT("Cycle 1 activates PartialObstacle mode"),
            Controller->GetObstructionMode(), EAcousticObstructionMode::PartialObstacle);
        TestTrue(TEXT("PartialObstacle mode enables partial barrier collision"), PartialBaffle->GetActorEnableCollision());
        TestFalse(TEXT("PartialObstacle mode keeps sealed barrier disabled"), SealedBarrier->GetActorEnableCollision());

        Controller->CycleObstructionMode();
        TestEqual(TEXT("Cycle 2 activates FullObstacle mode"),
            Controller->GetObstructionMode(), EAcousticObstructionMode::FullObstacle);
        TestFalse(TEXT("FullObstacle mode disables partial barrier"), PartialBaffle->GetActorEnableCollision());
        TestTrue(TEXT("FullObstacle mode enables sealed barrier collision"), SealedBarrier->GetActorEnableCollision());

        Controller->CycleObstructionMode();
        TestEqual(TEXT("Cycle 3 wraps back to Unobstructed mode"),
            Controller->GetObstructionMode(), EAcousticObstructionMode::Unobstructed);
    }

    if (AOrbitAudioEmitter* Emitter = World->SpawnActor<AOrbitAudioEmitter>())
    {
        Emitter->OrbitRadius = 400.0f;
        Emitter->SourceHeightOffset = 140.0f;
        const FVector Pos0 = Emitter->ComputeOrbitRelativeLocation(0.0f);
        const FVector Pos90 = Emitter->ComputeOrbitRelativeLocation(90.0f);
        const FVector Pos180 = Emitter->ComputeOrbitRelativeLocation(180.0f);

        TestTrue(TEXT("Orbit at 0 deg lies on +X at OrbitRadius"), Pos0.Equals(FVector(400.0, 0.0, 140.0), 1.0));
        TestTrue(TEXT("Orbit at 90 deg lies on +Y at OrbitRadius"), Pos90.Equals(FVector(0.0, 400.0, 140.0), 1.0));
        TestTrue(TEXT("Orbit at 180 deg lies on -X at OrbitRadius"), Pos180.Equals(FVector(-400.0, 0.0, 140.0), 1.0));
        Emitter->ToggleOrbitActive();
        TestFalse(TEXT("ToggleOrbitActive flips active state to false"), Emitter->bIsActive);
        Emitter->ToggleOrbitActive();
        TestTrue(TEXT("ToggleOrbitActive flips active state back to true"), Emitter->bIsActive);
    }

    return true;
}

#endif
