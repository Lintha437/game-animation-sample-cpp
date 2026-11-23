#include "Audio/SampleAcousticAudioLibrary.h"
#include "Audio/SampleAcousticAudioSubsystem.h"
#include "Audio/SampleOrbitAudioEmitter.h"

#include "Components/AudioComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundWave.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FSampleAcousticAudioPathTracingTest,
    "GameAnimationSampleCpp.Audio.AcousticPathTracing",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FSampleAcousticAudioPathTracingTest::RunTest(const FString& Parameters)
{
    // Verify physical spatial attenuation configuration.
    FSoundAttenuationSettings Settings;
    USampleAcousticAudioSubsystem::ConfigureAcousticAttenuationSettings(Settings, nullptr);
    TestTrue(TEXT("Distance volume attenuation is enabled"), Settings.bAttenuate != 0);
    TestTrue(TEXT("3D spatialization is enabled"), Settings.bSpatialize != 0);
    TestTrue(TEXT("Air absorption low-pass filtering is enabled"), Settings.bAttenuateWithLPF != 0);
    TestTrue(TEXT("UE5 real-time occlusion tracing is enabled"), Settings.bEnableOcclusion != 0);
    TestTrue(TEXT("Reverb distance send is enabled"), Settings.bEnableReverbSend != 0);
    TestTrue(TEXT("Inner full-volume sphere radius is tight (< 75 cm)"), Settings.AttenuationShapeExtents.X < 75.0);
    TestTrue(TEXT("Falloff distance covers realistic spatial range (>= 1500 cm)"), Settings.FalloffDistance >= 1500.0f);
    TestTrue(TEXT("Air absorption reduces high frequencies over distance"), Settings.LPFFrequencyAtMax < Settings.LPFFrequencyAtMin);

    // Verify open outdoor vs tight room vs large enclosed hall reverb synthesis.
    const FSampleAcousticEnvironmentState OpenState =
        USampleAcousticAudioSubsystem::EvaluateEnvironmentFromRayMetrics(0.05f, 0.0f, 3500.0f);
    const FSampleAcousticEnvironmentState SmallRoomState =
        USampleAcousticAudioSubsystem::EvaluateEnvironmentFromRayMetrics(0.85f, 0.90f, 280.0f);
    const FSampleAcousticEnvironmentState LargeHallState =
        USampleAcousticAudioSubsystem::EvaluateEnvironmentFromRayMetrics(0.88f, 0.95f, 1500.0f);
    const FSampleAcousticEnvironmentState CavernousHallState =
        USampleAcousticAudioSubsystem::EvaluateEnvironmentFromRayMetrics(0.96f, 1.0f, 2900.0f);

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

    // Verify 1-hop speed-of-sound timing delta and Solid vs Liquid acoustic surface reflection properties.
    float SolidDelaySec = 0.0f, SolidGain = 0.0f, SolidCutoffHz = 0.0f;
    float LiquidDelaySec = 0.0f, LiquidGain = 0.0f, LiquidCutoffHz = 0.0f;
    float SubmergedDelaySec = 0.0f, SubmergedGain = 0.0f, SubmergedCutoffHz = 0.0f;

    USampleAcousticAudioSubsystem::EvaluateSurfaceReflectionResponse(
        false, false, 0.25f, 2.4f, 1200.0f, 1500.0f, 500.0f,
        SolidDelaySec, SolidGain, SolidCutoffHz);
    USampleAcousticAudioSubsystem::EvaluateSurfaceReflectionResponse(
        true, false, 0.0f, 1.0f, 1200.0f, 1500.0f, 500.0f,
        LiquidDelaySec, LiquidGain, LiquidCutoffHz);
    USampleAcousticAudioSubsystem::EvaluateSurfaceReflectionResponse(
        true, true, 0.0f, 1.0f, 1200.0f, 1500.0f, 500.0f,
        SubmergedDelaySec, SubmergedGain, SubmergedCutoffHz);

    TestTrue(TEXT("Air-borne reflection arrival delta matches ~343 m/s propagation time ((1200+1500-500)/34300)"),
        FMath::IsNearlyEqual(SolidDelaySec, 2200.0f / 34300.0f, 0.002f));
    TestTrue(TEXT("Liquid surface reflection retains higher brightness and reflectivity than concrete solid"),
        LiquidCutoffHz > SolidCutoffHz + 1000.0f && LiquidGain >= SolidGain);
    TestTrue(TEXT("Submerged liquid acoustic propagation travels faster with heavy HF damping"),
        SubmergedDelaySec < LiquidDelaySec * 0.5f && SubmergedCutoffHz < 800.0f);

    // Verify Mass-Law solid wall attenuation vs Rayleigh liquid boundary impedance and viscous absorption.
    float ThinWoodGain = 0.0f, ThinWoodCutoff = 0.0f;
    float ThickConcreteGain = 0.0f, ThickConcreteCutoff = 0.0f;
    float AirWaterCrossGain = 0.0f, AirWaterCrossCutoff = 0.0f;
    float SameWaterGain = 0.0f, SameWaterCutoff = 0.0f;

    USampleAcousticAudioSubsystem::EvaluateSegmentTransmissionPhysics(
        400.0f, 4.0f, 0.65f, 1, 0.0f, 0, ThinWoodGain, ThinWoodCutoff);
    USampleAcousticAudioSubsystem::EvaluateSegmentTransmissionPhysics(
        400.0f, 90.0f, 2.4f, 1, 0.0f, 0, ThickConcreteGain, ThickConcreteCutoff);
    USampleAcousticAudioSubsystem::EvaluateSegmentTransmissionPhysics(
        400.0f, 0.0f, 1.0f, 0, 200.0f, 2, AirWaterCrossGain, AirWaterCrossCutoff);
    USampleAcousticAudioSubsystem::EvaluateSegmentTransmissionPhysics(
        400.0f, 0.0f, 1.0f, 0, 400.0f, 0, SameWaterGain, SameWaterCutoff);

    TestTrue(TEXT("Thick dense concrete attenuates more amplitude and highs than thin wood"),
        ThickConcreteGain < ThinWoodGain && ThickConcreteCutoff < ThinWoodCutoff);
    TestTrue(TEXT("Air-liquid boundary crossings impose strong impedance reflection loss vs same-medium water"),
        AirWaterCrossGain < SameWaterGain * 0.25f);
    TestTrue(TEXT("Liquid propagation heavily filters high frequencies"),
        SameWaterCutoff < 1000.0f);

    // Verify live world multi-ray acoustic path tracing across open sight and blocking geometry.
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

    const FSampleAcousticSourcePathResult NearClear = USampleAcousticAudioSubsystem::EvaluateSourceAcousticPath(
        *World, NearSourceLoc, ListenerLoc, OpenState, Ignored);
    const FSampleAcousticSourcePathResult FarClear = USampleAcousticAudioSubsystem::EvaluateSourceAcousticPath(
        *World, FarSourceLoc, ListenerLoc, OpenState, Ignored);

    TestEqual(TEXT("Clear near path has full direct visibility"), NearClear.DirectVisibility, 1.0f);
    TestTrue(TEXT("Distant clear source loses high frequencies via air absorption"),
        FarClear.LowPassCutoffHz < NearClear.LowPassCutoffHz);

    // Place a solid wall between listener (0,0,100) and source (600,0,100) blocking ECC_Visibility.
    AActor* Wall = World->SpawnActor<AActor>();
    UBoxComponent* Box = NewObject<UBoxComponent>(Wall);
    Box->SetBoxExtent(FVector(25.0, 500.0, 300.0));
    Box->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    Box->SetCollisionResponseToAllChannels(ECR_Block);
    Wall->SetRootComponent(Box);
    Box->RegisterComponent();
    Wall->SetActorLocation(FVector(300.0, 0.0, 120.0));

    const FSampleAcousticSourcePathResult OccludedPath = USampleAcousticAudioSubsystem::EvaluateSourceAcousticPath(
        *World, FVector(600.0, 0.0, 100.0), ListenerLoc, LargeHallState, Ignored);

    TestEqual(TEXT("Wall blocks direct acoustic ray"), OccludedPath.DirectVisibility, 0.0f);
    TestTrue(TEXT("Occluded source reduces direct transmission gain"), OccludedPath.TransmissionGain < 0.65f);
    TestTrue(TEXT("Occluded source lowers low-pass cutoff below clear signal"), OccludedPath.LowPassCutoffHz < 5500.0f);
    TestTrue(TEXT("Occluded source in enclosed space elevates reverb send"), OccludedPath.ReverbSendLevel > 0.50f);

    // Verify subsystem attenuation ownership and spatial registration (works even under -NullRHI -NoSound).
    USampleAcousticAudioSubsystem* AcousticSubsystem = World->GetSubsystem<USampleAcousticAudioSubsystem>();
    TestNotNull(TEXT("Acoustic audio subsystem created on game world"), AcousticSubsystem);
    if (AcousticSubsystem)
    {
        USoundAttenuation* SharedAttenuation = AcousticSubsystem->GetAcousticAttenuation();
        TestNotNull(TEXT("Subsystem provides acoustic AttenuationSettings"), SharedAttenuation);
        if (SharedAttenuation)
        {
            TestTrue(TEXT("Shared attenuation enables distance rolloff and occlusion"),
                SharedAttenuation->Attenuation.bAttenuate != 0 &&
                SharedAttenuation->Attenuation.bEnableOcclusion != 0 &&
                SharedAttenuation->Attenuation.bSpatialize != 0);
        }

        USoundWave* DummyWave = NewObject<USoundWave>();
        DummyWave->Duration = 0.5f;
        UAudioComponent* AudioComp = NewObject<UAudioComponent>(Wall);
        AudioComp->SetSound(DummyWave);
        AudioComp->bAllowSpatialization = true;
        AudioComp->RegisterComponent();
        AcousticSubsystem->RegisterSpatialAudioComponent(AudioComp, 1.0f);
        TestNotNull(TEXT("Registered AudioComponent receives acoustic AttenuationSettings"),
            AudioComp->AttenuationSettings.Get());

        if (World->GetAudioDeviceRaw() != nullptr)
        {
            UAudioComponent* Spawned = USampleAcousticAudioLibrary::PlaySpatialSoundAtLocation(
                World, DummyWave, NearSourceLoc);
            TestNotNull(TEXT("Spatial helper spawns AudioComponent when audio device is active"), Spawned);
        }
    }

    // Verify stereo surround orbit emitter circular path kinematics and toggle controls.
    if (ASampleOrbitAudioEmitter* Emitter = World->SpawnActor<ASampleOrbitAudioEmitter>())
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
