#include "Audio/SampleAcousticAudioSubsystem.h"

#include "AudioDevice.h"
#include "CollisionQueryParams.h"
#include "Components/AudioComponent.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Sound/ReverbEffect.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "Sound/SoundSubmix.h"
#include "SubmixEffects/AudioMixerSubmixEffectReverb.h"
#include "UObject/UObjectIterator.h"

DEFINE_LOG_CATEGORY_STATIC(LogSampleAcousticAudio, Log, All);

namespace
{
    const FName AcousticReverbTag(TEXT("SampleAcousticEnvironment"));
    constexpr float MaxEnvironmentRayCm = 4500.0f;
    constexpr float MaxSecondaryBounceCm = 2500.0f;
    constexpr int32 TotalProbeDirections = 26;
    constexpr int32 RaysPerTick = 9;
    constexpr float MaxAudibleSourceTraceCm = 3200.0f;
    constexpr double SourceDiscoverIntervalSec = 0.10;
    constexpr double SourceRetraceIntervalSec = 0.08;

    TArray<FVector> BuildProbeDirections()
    {
        TArray<FVector> Directions;
        Directions.Reserve(TotalProbeDirections);

        // Fibonacci sphere biased slightly upward so ceiling/sky openness is sampled cleanly.
        const float GoldenAngle = PI * (3.0f - FMath::Sqrt(5.0f));
        for (int32 Index = 0; Index < TotalProbeDirections; ++Index)
        {
            const float T = (static_cast<float>(Index) + 0.5f) / static_cast<float>(TotalProbeDirections);
            const float Z = FMath::Lerp(-0.35f, 0.98f, T);
            const float RadiusXY = FMath::Sqrt(FMath::Max(0.0f, 1.0f - Z * Z));
            const float Theta = GoldenAngle * static_cast<float>(Index);
            Directions.Add(FVector(RadiusXY * FMath::Cos(Theta), RadiusXY * FMath::Sin(Theta), Z).GetSafeNormal());
        }
        return Directions;
    }

    FCollisionQueryParams BuildAcousticTraceParams(const TArray<const AActor*>& IgnoredActors)
    {
        FCollisionQueryParams Params(SCENE_QUERY_STAT(SampleAcousticTrace), false);
        Params.bReturnPhysicalMaterial = false;
        for (const AActor* Actor : IgnoredActors)
        {
            if (IsValid(Actor))
            {
                Params.AddIgnoredActor(Actor);
            }
        }
        return Params;
    }

    bool IsBlockedByWorldGeometry(const UWorld& World, const FVector& Start, const FVector& End,
        const FCollisionQueryParams& Params)
    {
        TArray<FHitResult> Hits;
        if (!World.LineTraceMultiByChannel(Hits, Start, End, ECC_Visibility, Params))
        {
            return false;
        }
        for (const FHitResult& Hit : Hits)
        {
            if (!Hit.bBlockingHit)
            {
                continue;
            }
            const AActor* HitActor = Hit.GetActor();
            if (HitActor && HitActor->IsA<APawn>())
            {
                continue;
            }
            return true;
        }
        return false;
    }

    bool TraceFirstWorldGeometryHit(const UWorld& World, const FVector& Start, const FVector& End,
        const FCollisionQueryParams& Params, FHitResult& OutHit)
    {
        TArray<FHitResult> Hits;
        if (!World.LineTraceMultiByChannel(Hits, Start, End, ECC_Visibility, Params))
        {
            return false;
        }
        for (const FHitResult& Hit : Hits)
        {
            if (!Hit.bBlockingHit)
            {
                continue;
            }
            const AActor* HitActor = Hit.GetActor();
            if (HitActor && HitActor->IsA<APawn>())
            {
                continue;
            }
            OutHit = Hit;
            return true;
        }
        return false;
    }
}

bool USampleAcousticAudioSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
    if (IsRunningDedicatedServer())
    {
        return false;
    }
    const UWorld* World = Cast<UWorld>(Outer);
    return World && (World->IsGameWorld() || World->WorldType == EWorldType::PIE);
}

void USampleAcousticAudioSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);

    ProbeDirections = BuildProbeDirections();
    ProbeSamples.SetNum(ProbeDirections.Num());
    ProbeCursor = 0;

    if (IConsoleVariable* AsyncOcclusionCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("au.UseAsyncOcclusionTraces")))
    {
        AsyncOcclusionCVar->Set(1, ECVF_SetByCode);
    }

    EnsureAcousticAssetsLoaded();
}

void USampleAcousticAudioSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
    Super::OnWorldBeginPlay(InWorld);

    if (InWorld.GetNetMode() == NM_DedicatedServer || IsRunningDedicatedServer())
    {
        return;
    }

    EnsureAcousticAssetsLoaded();
    TargetEnvironment = EvaluateEnvironmentFromRayMetrics(0.15f, 0.0f, 2200.0f);
    CurrentEnvironment = TargetEnvironment;
    ApplyEnvironmentToAudioSystem(1.0f);
}

void USampleAcousticAudioSubsystem::Deinitialize()
{
    if (bReverbActivated)
    {
        if (const UWorld* World = GetWorld())
        {
            if (FAudioDeviceHandle AudioDevice = World->GetAudioDevice())
            {
                AudioDevice->DeactivateReverbEffect(AcousticReverbTag);
            }
        }
        bReverbActivated = false;
    }

    if (ReverbPresetAsset && bHasSavedReverbSettings &&
        SavedReverbSettingsSnapshot.Num() == sizeof(FSubmixEffectReverbSettings))
    {
        FSubmixEffectReverbSettings Restored;
        FMemory::Memcpy(&Restored, SavedReverbSettingsSnapshot.GetData(), sizeof(FSubmixEffectReverbSettings));
        ReverbPresetAsset->Settings = Restored;
        ReverbPresetAsset->SetSettings(Restored);
        bHasSavedReverbSettings = false;
    }

    TrackedAudio.Reset();
    ProbeSamples.Reset();
    Super::Deinitialize();
}

TStatId USampleAcousticAudioSubsystem::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(USampleAcousticAudioSubsystem, STATGROUP_Tickables);
}

void USampleAcousticAudioSubsystem::ConfigureAcousticAttenuationSettings(
    FSoundAttenuationSettings& InOutSettings,
    USoundSubmixBase* ReverbSubmix)
{
    InOutSettings.bAttenuate = true;
    InOutSettings.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
    InOutSettings.AttenuationShape = EAttenuationShape::Sphere;
    InOutSettings.FalloffMode = ENaturalSoundFalloffMode::Silent;
    InOutSettings.dBAttenuationAtMax = -45.0f;
    InOutSettings.AttenuationShapeExtents = FVector(50.0, 0.0, 0.0);
    InOutSettings.FalloffDistance = 1800.0f;

    InOutSettings.bSpatialize = true;
    InOutSettings.SpatializationAlgorithm = ESoundSpatializationAlgorithm::SPATIALIZATION_HRTF;
    InOutSettings.BinauralRadius = 2500.0f;
    InOutSettings.NonSpatializedRadiusStart = 35.0f;
    InOutSettings.NonSpatializedRadiusEnd = 10.0f;
    InOutSettings.StereoSpread = 20.0f;
    InOutSettings.bApplyNormalizationToStereoSounds = true;

    InOutSettings.bAttenuateWithLPF = true;
    InOutSettings.AbsorptionMethod = EAirAbsorptionMethod::Linear;
    InOutSettings.LPFRadiusMin = 250.0f;
    InOutSettings.LPFRadiusMax = 1800.0f;
    InOutSettings.LPFFrequencyAtMin = 20000.0f;
    InOutSettings.LPFFrequencyAtMax = 1800.0f;
    InOutSettings.bEnableLogFrequencyScaling = true;

    InOutSettings.bEnableOcclusion = true;
    InOutSettings.OcclusionTraceChannel = ECC_Visibility;
    InOutSettings.OcclusionLowPassFilterFrequency = 1050.0f;
    InOutSettings.OcclusionVolumeAttenuation = 0.25f;
    InOutSettings.OcclusionInterpolationTime = 0.10f;

    InOutSettings.bEnableListenerFocus = true;
    InOutSettings.bEnableFocusInterpolation = true;
    InOutSettings.FocusAzimuth = 40.0f;
    InOutSettings.NonFocusAzimuth = 125.0f;
    InOutSettings.FocusVolumeAttenuation = 1.0f;
    InOutSettings.NonFocusVolumeAttenuation = 0.72f;
    InOutSettings.FocusAttackInterpSpeed = 10.0f;
    InOutSettings.FocusReleaseInterpSpeed = 5.0f;

    InOutSettings.bEnableReverbSend = true;
    InOutSettings.ReverbSendMethod = EReverbSendMethod::Linear;
    InOutSettings.ReverbDistanceMin = 150.0f;
    InOutSettings.ReverbDistanceMax = 1800.0f;
    InOutSettings.ReverbWetLevelMin = 0.14f;
    InOutSettings.ReverbWetLevelMax = 0.88f;

    if (ReverbSubmix)
    {
        InOutSettings.bEnableSubmixSends = true;
        InOutSettings.SubmixSendSettings.Empty(1);
        InOutSettings.SubmixSendSettings.AddUninitialized(1);
        FAttenuationSubmixSendSettings* Send = InOutSettings.SubmixSendSettings.GetData();
        FAttenuationSubmixSendSettings::StaticStruct()->InitializeStruct(Send, 1);
        Send->SoundSubmix = ReverbSubmix;
        Send->SendLevelControlMethod = ESendLevelControlMethod::Linear;
        Send->MinSendLevel = 0.14f;
        Send->MaxSendLevel = 0.88f;
        Send->MinSendDistance = 150.0f;
        Send->MaxSendDistance = 1800.0f;
    }
}

FSampleAcousticEnvironmentState USampleAcousticAudioSubsystem::EvaluateEnvironmentFromRayMetrics(
    float EnclosureRatio,
    float CeilingEnclosureRatio,
    float MeanFreePathCm)
{
    FSampleAcousticEnvironmentState State;
    const float ClampedEnclosure = FMath::Clamp(EnclosureRatio, 0.0f, 1.0f);
    const float ClampedCeiling = FMath::Clamp(CeilingEnclosureRatio, 0.0f, 1.0f);
    const float ClampedPath = FMath::Clamp(MeanFreePathCm, 120.0f, MaxEnvironmentRayCm);

    State.EnclosureRatio = ClampedEnclosure;
    State.CeilingEnclosureRatio = ClampedCeiling;
    State.MeanFreePathCm = ClampedPath;

    // Combine wall + roof enclosure so semi-open courtyards stay crisp while covered halls bloom naturally.
    const float EffectiveEnclosure = FMath::Clamp(ClampedEnclosure * 0.65f + ClampedCeiling * 0.35f, 0.0f, 1.0f);
    const float SizeNormalized = FMath::GetMappedRangeValueClamped(FVector2D(220.0f, 2200.0f), FVector2D(0.0f, 1.0f), ClampedPath);

    // Sabine-inspired scaling: enclosed large halls have long decay and late energy; tight rooms have quick reflections.
    State.DecayTimeSeconds = FMath::Clamp(0.35f + EffectiveEnclosure * (0.45f + 1.95f * SizeNormalized), 0.35f, 2.80f);
    State.ReflectionsDelay = FMath::Clamp(FMath::Lerp(0.008f, 0.068f, SizeNormalized) * FMath::Lerp(0.55f, 1.0f, EffectiveEnclosure), 0.005f, 0.12f);
    State.LateDelay = FMath::Clamp(0.014f + 0.065f * SizeNormalized, 0.012f, 0.095f);
    State.ReflectionsGain = FMath::Clamp(0.06f + EffectiveEnclosure * FMath::Lerp(0.82f, 0.48f, SizeNormalized), 0.06f, 1.15f);
    State.LateGain = FMath::Clamp(0.10f + EffectiveEnclosure * FMath::Lerp(0.45f, 1.35f, SizeNormalized), 0.10f, 1.60f);
    State.WetLevel = FMath::Clamp(0.07f + EffectiveEnclosure * FMath::Lerp(0.24f, 0.56f, SizeNormalized), 0.07f, 0.65f);
    State.Diffusion = FMath::Clamp(0.38f + EffectiveEnclosure * 0.52f, 0.35f, 0.92f);
    State.Density = FMath::Clamp(0.36f + EffectiveEnclosure * 0.54f, 0.35f, 0.90f);
    State.GainHF = FMath::Clamp(FMath::Lerp(0.76f, 0.34f, EffectiveEnclosure * SizeNormalized), 0.25f, 0.85f);
    return State;
}

FSampleAcousticSourcePathResult USampleAcousticAudioSubsystem::EvaluateSourceAcousticPath(
    const UWorld& World,
    const FVector& SourceLocation,
    const FVector& ListenerLocation,
    const FSampleAcousticEnvironmentState& Environment,
    const TArray<const AActor*>& IgnoredActors)
{
    FSampleAcousticSourcePathResult Result;
    Result.bEvaluated = true;

    const FVector Delta = ListenerLocation - SourceLocation;
    Result.DistanceCm = static_cast<float>(Delta.Size());

    if (Result.DistanceCm < 25.0f)
    {
        Result.DirectVisibility = 1.0f;
        Result.DiffractionVisibility = 1.0f;
        Result.TransmissionGain = 1.0f;
        Result.LowPassCutoffHz = 20000.0f;
        Result.ReverbSendLevel = FMath::Clamp(0.12f + Environment.EnclosureRatio * 0.25f, 0.08f, 0.65f);
        return Result;
    }

    const FVector SourceTraceOrigin = SourceLocation + FVector(0.0, 0.0, 20.0);
    const FCollisionQueryParams Params = BuildAcousticTraceParams(IgnoredActors);

    const bool bDirectBlocked = IsBlockedByWorldGeometry(World, SourceTraceOrigin, ListenerLocation, Params);
    Result.DirectVisibility = bDirectBlocked ? 0.0f : 1.0f;

    if (!bDirectBlocked)
    {
        Result.DiffractionVisibility = 1.0f;
    }
    else
    {
        const FVector Forward = Delta.GetSafeNormal();
        const FVector Side = FVector::CrossProduct(Forward, FVector::UpVector).GetSafeNormal();
        const FVector MidPoint = (SourceTraceOrigin + ListenerLocation) * 0.5;
        const FVector Probes[4] = {
            MidPoint + Side * 85.0,
            MidPoint - Side * 85.0,
            MidPoint + FVector(0.0, 0.0, 100.0),
            SourceTraceOrigin + FVector(0.0, 0.0, 80.0),
        };

        int32 ClearPaths = 0;
        for (const FVector& Probe : Probes)
        {
            if (!IsBlockedByWorldGeometry(World, SourceTraceOrigin, Probe, Params) &&
                !IsBlockedByWorldGeometry(World, Probe, ListenerLocation, Params))
            {
                ++ClearPaths;
            }
        }
        Result.DiffractionVisibility = static_cast<float>(ClearPaths) / 4.0f;
    }

    const float PathVisibility = 0.70f * Result.DirectVisibility + 0.30f * Result.DiffractionVisibility;
    Result.TransmissionGain = FMath::Clamp(FMath::Lerp(0.16f, 1.0f, PathVisibility), 0.14f, 1.0f);

    const float AirAbsorptionCutoff = FMath::GetMappedRangeValueClamped(
        FVector2D(250.0f, 1800.0f),
        FVector2D(20000.0f, 1800.0f),
        Result.DistanceCm);

    const float OcclusionCutoff = bDirectBlocked
        ? FMath::Lerp(900.0f, 5200.0f, Result.DiffractionVisibility)
        : 20000.0f;

    Result.LowPassCutoffHz = FMath::Min(AirAbsorptionCutoff, OcclusionCutoff);

    const float DistanceReverb = FMath::GetMappedRangeValueClamped(
        FVector2D(150.0f, 1800.0f),
        FVector2D(0.14f, 0.72f),
        Result.DistanceCm);
    const float OcclusionReverbBoost = bDirectBlocked ? 0.28f : 0.0f;
    const float EnclosureBoost = Environment.EnclosureRatio * 0.38f + Environment.CeilingEnclosureRatio * 0.22f;
    Result.ReverbSendLevel = FMath::Clamp(DistanceReverb + OcclusionReverbBoost + EnclosureBoost, 0.10f, 1.0f);

    return Result;
}

void USampleAcousticAudioSubsystem::EnsureAcousticAssetsLoaded()
{
    if (bAssetsInitialized)
    {
        return;
    }
    bAssetsInitialized = true;

    ReverbSubmixAsset = LoadObject<USoundSubmixBase>(nullptr, TEXT("/Game/Audio/Mix/SM_Reverb.SM_Reverb"));
    ReverbPresetAsset = LoadObject<USubmixEffectReverbPreset>(
        nullptr, TEXT("/Game/Audio/Mix/Effects/SMFX_Reverb_Default.SMFX_Reverb_Default"));
    if (ReverbPresetAsset && !bHasSavedReverbSettings)
    {
        SavedReverbSettingsSnapshot.SetNumUninitialized(sizeof(FSubmixEffectReverbSettings));
        FMemory::Memcpy(SavedReverbSettingsSnapshot.GetData(), &ReverbPresetAsset->Settings, sizeof(FSubmixEffectReverbSettings));
        bHasSavedReverbSettings = true;
    }
    DefaultAttenuationAsset = LoadObject<USoundAttenuation>(
        nullptr, TEXT("/Game/Audio/DefaultAttenuation.DefaultAttenuation"));

    if (DefaultAttenuationAsset)
    {
        ConfigureAcousticAttenuationSettings(DefaultAttenuationAsset->Attenuation, ReverbSubmixAsset);
    }

    if (!FallbackAttenuation)
    {
        FallbackAttenuation = NewObject<USoundAttenuation>(this, TEXT("SampleAcousticFallbackAttenuation"));
        ConfigureAcousticAttenuationSettings(FallbackAttenuation->Attenuation, ReverbSubmixAsset);
    }

    if (!DynamicReverbEffect)
    {
        DynamicReverbEffect = NewObject<UReverbEffect>(this, TEXT("SampleAcousticDynamicReverb"));
        DynamicReverbEffect->bBypassEarlyReflections = false;
        DynamicReverbEffect->bBypassLateReflections = false;
        DynamicReverbEffect->AirAbsorptionGainHF = 0.992f;
        DynamicReverbEffect->DecayHFRatio = 0.78f;
        DynamicReverbEffect->Gain = 0.42f;
    }
}

USoundAttenuation* USampleAcousticAudioSubsystem::GetAcousticAttenuation() const
{
    return DefaultAttenuationAsset ? DefaultAttenuationAsset.Get() : FallbackAttenuation.Get();
}

void USampleAcousticAudioSubsystem::RegisterSpatialAudioComponent(UAudioComponent* AudioComponent, float BaseVolumeOverride)
{
    UWorld* World = GetWorld();
    if (!World || !IsValid(AudioComponent) || World->GetNetMode() == NM_DedicatedServer || IsRunningDedicatedServer())
    {
        return;
    }
    if (!ShouldManageAudioComponent(*AudioComponent, *World, false))
    {
        return;
    }

    EnsureAcousticAssetsLoaded();

    for (FTrackedAudioEntry& Existing : TrackedAudio)
    {
        if (Existing.Component.Get() == AudioComponent)
        {
            if (BaseVolumeOverride >= 0.0f)
            {
                Existing.BaseVolume = BaseVolumeOverride;
            }
            return;
        }
    }

    FTrackedAudioEntry Entry;
    Entry.Component = AudioComponent;
    Entry.BaseVolume = BaseVolumeOverride >= 0.0f ? BaseVolumeOverride : AudioComponent->VolumeMultiplier;

    if (!AudioComponent->AttenuationSettings && !AudioComponent->bOverrideAttenuation)
    {
        AudioComponent->SetAttenuationSettings(GetAcousticAttenuation());
    }

    FVector ListenerLoc = FVector::ZeroVector;
    FVector ListenerFwd = FVector::ForwardVector;
    AActor* ListenerPawn = nullptr;
    if (ResolveListenerPose(ListenerLoc, ListenerFwd, ListenerPawn))
    {
        UpdateTrackedAudioComponent(Entry, ListenerLoc, ListenerPawn, World->GetTimeSeconds(), 1.0f, true);
    }

    TrackedAudio.Add(Entry);
}

void USampleAcousticAudioSubsystem::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);

    UWorld* World = GetWorld();
    if (!World || World->GetNetMode() == NM_DedicatedServer || IsRunningDedicatedServer() || DeltaTime <= SMALL_NUMBER)
    {
        return;
    }

    EnsureAcousticAssetsLoaded();

    FVector ListenerLoc = FVector::ZeroVector;
    FVector ListenerFwd = FVector::ForwardVector;
    AActor* ListenerPawn = nullptr;
    if (!ResolveListenerPose(ListenerLoc, ListenerFwd, ListenerPawn))
    {
        return;
    }

    SampleListenerEnvironment(DeltaTime, ListenerLoc, ListenerPawn);
    ApplyEnvironmentToAudioSystem(DeltaTime);

    const double WorldTime = World->GetTimeSeconds();
    if (WorldTime - LastDiscoveryTime >= SourceDiscoverIntervalSec)
    {
        LastDiscoveryTime = WorldTime;
        DiscoverWorldAudioComponents();
    }

    for (int32 Index = TrackedAudio.Num() - 1; Index >= 0; --Index)
    {
        UAudioComponent* Comp = TrackedAudio[Index].Component.Get();
        if (!IsValid(Comp) || !Comp->IsPlaying())
        {
            TrackedAudio.RemoveAtSwap(Index);
            continue;
        }
        UpdateTrackedAudioComponent(TrackedAudio[Index], ListenerLoc, ListenerPawn, WorldTime, DeltaTime, false);
    }
}

bool USampleAcousticAudioSubsystem::ResolveListenerPose(
    FVector& OutLocation, FVector& OutForward, AActor*& OutListenerPawn) const
{
    const UWorld* World = GetWorld();
    if (!World)
    {
        return false;
    }

    for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
    {
        const APlayerController* PC = It->Get();
        if (!PC || !PC->IsLocalController())
        {
            continue;
        }

        FVector RightDir = FVector::RightVector;
        PC->GetAudioListenerPosition(OutLocation, OutForward, RightDir);
        OutListenerPawn = PC->GetPawn();
        return true;
    }

    return false;
}

void USampleAcousticAudioSubsystem::SampleListenerEnvironment(
    float DeltaTime, const FVector& ListenerLocation, const AActor* ListenerPawn)
{
    const UWorld* World = GetWorld();
    if (!World || ProbeDirections.IsEmpty())
    {
        return;
    }

    TArray<const AActor*> Ignored;
    if (ListenerPawn)
    {
        Ignored.Add(ListenerPawn);
    }
    const FCollisionQueryParams Params = BuildAcousticTraceParams(Ignored);

    const FVector TraceStart = ListenerLocation + FVector(0.0, 0.0, 20.0);
    for (int32 Step = 0; Step < RaysPerTick; ++Step)
    {
        const int32 Index = ProbeCursor % ProbeDirections.Num();
        ++ProbeCursor;

        const FVector& Dir = ProbeDirections[Index];
        const FVector TraceEnd = TraceStart + Dir * MaxEnvironmentRayCm;
        FRaySample Sample;
        Sample.bOverhead = Dir.Z > 0.45f;

        FHitResult Hit1;
        if (TraceFirstWorldGeometryHit(*World, TraceStart, TraceEnd, Params, Hit1))
        {
            Sample.bHit = true;
            float EffectivePath = Hit1.Distance;

            const FVector BounceDir = FMath::GetReflectionVector(Dir, Hit1.ImpactNormal).GetSafeNormal();
            const FVector BounceStart = Hit1.ImpactPoint + Hit1.ImpactNormal * 4.0;
            FHitResult Hit2;
            if (TraceFirstWorldGeometryHit(*World, BounceStart, BounceStart + BounceDir * MaxSecondaryBounceCm, Params, Hit2))
            {
                EffectivePath = 0.65f * Hit1.Distance + 0.35f * Hit2.Distance;
            }
            else
            {
                EffectivePath = 0.65f * Hit1.Distance + 0.35f * MaxSecondaryBounceCm;
            }
            Sample.EffectivePathCm = EffectivePath;
        }
        else
        {
            Sample.bHit = false;
            Sample.EffectivePathCm = MaxEnvironmentRayCm;
        }

        ProbeSamples[Index] = Sample;
    }

    int32 HitCount = 0;
    int32 OverheadCount = 0;
    int32 OverheadHits = 0;
    float SumPathCm = 0.0f;

    for (const FRaySample& Sample : ProbeSamples)
    {
        if (Sample.bHit)
        {
            ++HitCount;
            SumPathCm += Sample.EffectivePathCm;
        }
        else
        {
            SumPathCm += MaxEnvironmentRayCm * 0.65f;
        }

        if (Sample.bOverhead)
        {
            ++OverheadCount;
            if (Sample.bHit)
            {
                ++OverheadHits;
            }
        }
    }

    const float EnclosureRatio = static_cast<float>(HitCount) / static_cast<float>(ProbeSamples.Num());
    const float CeilingRatio = OverheadCount > 0
        ? static_cast<float>(OverheadHits) / static_cast<float>(OverheadCount)
        : 0.0f;
    const float MeanPath = SumPathCm / static_cast<float>(ProbeSamples.Num());

    TargetEnvironment = EvaluateEnvironmentFromRayMetrics(EnclosureRatio, CeilingRatio, MeanPath);

    const float InterpSpeed = 3.0f;
    CurrentEnvironment.EnclosureRatio = FMath::FInterpTo(CurrentEnvironment.EnclosureRatio, TargetEnvironment.EnclosureRatio, DeltaTime, InterpSpeed);
    CurrentEnvironment.CeilingEnclosureRatio = FMath::FInterpTo(CurrentEnvironment.CeilingEnclosureRatio, TargetEnvironment.CeilingEnclosureRatio, DeltaTime, InterpSpeed);
    CurrentEnvironment.MeanFreePathCm = FMath::FInterpTo(CurrentEnvironment.MeanFreePathCm, TargetEnvironment.MeanFreePathCm, DeltaTime, InterpSpeed);
    CurrentEnvironment.DecayTimeSeconds = FMath::FInterpTo(CurrentEnvironment.DecayTimeSeconds, TargetEnvironment.DecayTimeSeconds, DeltaTime, InterpSpeed);
    CurrentEnvironment.ReflectionsGain = FMath::FInterpTo(CurrentEnvironment.ReflectionsGain, TargetEnvironment.ReflectionsGain, DeltaTime, InterpSpeed);
    CurrentEnvironment.ReflectionsDelay = FMath::FInterpTo(CurrentEnvironment.ReflectionsDelay, TargetEnvironment.ReflectionsDelay, DeltaTime, InterpSpeed);
    CurrentEnvironment.LateGain = FMath::FInterpTo(CurrentEnvironment.LateGain, TargetEnvironment.LateGain, DeltaTime, InterpSpeed);
    CurrentEnvironment.LateDelay = FMath::FInterpTo(CurrentEnvironment.LateDelay, TargetEnvironment.LateDelay, DeltaTime, InterpSpeed);
    CurrentEnvironment.WetLevel = FMath::FInterpTo(CurrentEnvironment.WetLevel, TargetEnvironment.WetLevel, DeltaTime, InterpSpeed);
    CurrentEnvironment.Diffusion = FMath::FInterpTo(CurrentEnvironment.Diffusion, TargetEnvironment.Diffusion, DeltaTime, InterpSpeed);
    CurrentEnvironment.Density = FMath::FInterpTo(CurrentEnvironment.Density, TargetEnvironment.Density, DeltaTime, InterpSpeed);
    CurrentEnvironment.GainHF = FMath::FInterpTo(CurrentEnvironment.GainHF, TargetEnvironment.GainHF, DeltaTime, InterpSpeed);
}

void USampleAcousticAudioSubsystem::ApplyEnvironmentToAudioSystem(float DeltaTime)
{
    if (ReverbPresetAsset)
    {
        FSubmixEffectReverbSettings SubmixSettings = ReverbPresetAsset->Settings;
        SubmixSettings.bBypass = false;
        SubmixSettings.bBypassEarlyReflections = false;
        SubmixSettings.bBypassLateReflections = false;
        SubmixSettings.DecayTime = CurrentEnvironment.DecayTimeSeconds;
        SubmixSettings.ReflectionsGain = CurrentEnvironment.ReflectionsGain;
        SubmixSettings.ReflectionsDelay = CurrentEnvironment.ReflectionsDelay;
        SubmixSettings.LateGain = CurrentEnvironment.LateGain;
        SubmixSettings.LateDelay = CurrentEnvironment.LateDelay;
        SubmixSettings.WetLevel = CurrentEnvironment.WetLevel;
        SubmixSettings.DryLevel = 0.0f;
        SubmixSettings.Diffusion = CurrentEnvironment.Diffusion;
        SubmixSettings.Density = CurrentEnvironment.Density;
        SubmixSettings.GainHF = CurrentEnvironment.GainHF;
        SubmixSettings.Gain = 0.45f;
        ReverbPresetAsset->Settings = SubmixSettings;
        ReverbPresetAsset->SetSettings(SubmixSettings);
    }

    if (DynamicReverbEffect)
    {
        DynamicReverbEffect->DecayTime = CurrentEnvironment.DecayTimeSeconds;
        DynamicReverbEffect->ReflectionsGain = CurrentEnvironment.ReflectionsGain;
        DynamicReverbEffect->ReflectionsDelay = CurrentEnvironment.ReflectionsDelay;
        DynamicReverbEffect->LateGain = CurrentEnvironment.LateGain;
        DynamicReverbEffect->LateDelay = CurrentEnvironment.LateDelay;
        DynamicReverbEffect->Diffusion = CurrentEnvironment.Diffusion;
        DynamicReverbEffect->Density = CurrentEnvironment.Density;
        DynamicReverbEffect->GainHF = CurrentEnvironment.GainHF;

        if (const UWorld* World = GetWorld())
        {
            if (FAudioDeviceHandle AudioDevice = World->GetAudioDevice())
            {
                AudioDevice->ActivateReverbEffect(
                    DynamicReverbEffect,
                    AcousticReverbTag,
                    10.0f,
                    FMath::Clamp(CurrentEnvironment.WetLevel * 1.4f, 0.1f, 0.85f),
                    0.25f);
                bReverbActivated = true;
            }
        }
    }
}

void USampleAcousticAudioSubsystem::DiscoverWorldAudioComponents()
{
    const UWorld* World = GetWorld();
    if (!World)
    {
        return;
    }

    for (TObjectIterator<UAudioComponent> It; It; ++It)
    {
        UAudioComponent* Comp = *It;
        if (!IsValid(Comp) || !ShouldManageAudioComponent(*Comp, *World, true))
        {
            continue;
        }
        RegisterSpatialAudioComponent(Comp);
    }
}

bool USampleAcousticAudioSubsystem::ShouldManageAudioComponent(
    const UAudioComponent& AudioComponent, const UWorld& World, bool bRequirePlaying)
{
    if (AudioComponent.GetWorld() != &World || AudioComponent.bIsUISound || !AudioComponent.bAllowSpatialization)
    {
        return false;
    }
    if (bRequirePlaying && !AudioComponent.IsPlaying())
    {
        return false;
    }

    const USoundBase* Sound = AudioComponent.Sound;
    if (!Sound)
    {
        return false;
    }

    const FString SoundPath = Sound->GetPathName();
    if (SoundPath.Contains(TEXT("/Audio/Ambient/")))
    {
        return false;
    }
    return true;
}

void USampleAcousticAudioSubsystem::UpdateTrackedAudioComponent(
    FTrackedAudioEntry& Entry,
    const FVector& ListenerLocation,
    const AActor* ListenerPawn,
    double WorldTime,
    float DeltaTime,
    bool bForceImmediate)
{
    UAudioComponent* Comp = Entry.Component.Get();
    const UWorld* World = GetWorld();
    if (!IsValid(Comp) || !World)
    {
        return;
    }

    if (!bForceImmediate && (WorldTime - Entry.LastTraceTime) < SourceRetraceIntervalSec)
    {
        return;
    }
    Entry.LastTraceTime = WorldTime;

    const FVector SourceLocation = Comp->GetComponentLocation();
    const double DistSq = FVector::DistSquared(SourceLocation, ListenerLocation);
    if (DistSq > FMath::Square(MaxAudibleSourceTraceCm))
    {
        Comp->SetVolumeMultiplier(0.0f);
        Comp->bEnableLowPassFilter = true;
        Comp->LowPassFilterFrequency = 900.0f;
        Comp->SetLowPassFilterEnabled(true);
        Comp->SetLowPassFilterFrequency(900.0f);
        return;
    }

    TArray<const AActor*> Ignored;
    if (ListenerPawn)
    {
        Ignored.Add(ListenerPawn);
    }
    if (const AActor* Owner = Comp->GetOwner())
    {
        Ignored.Add(Owner);
    }

    const FSampleAcousticSourcePathResult Path = EvaluateSourceAcousticPath(
        *World, SourceLocation, ListenerLocation, CurrentEnvironment, Ignored);

    const float InterpAlpha = bForceImmediate ? 1.0f : FMath::Clamp(DeltaTime * 12.0f, 0.25f, 1.0f);
    Entry.CurrentGain = FMath::Lerp(Entry.CurrentGain, Path.TransmissionGain, InterpAlpha);
    Entry.CurrentCutoffHz = FMath::Lerp(Entry.CurrentCutoffHz, Path.LowPassCutoffHz, InterpAlpha);
    Entry.CurrentReverbSend = FMath::Lerp(Entry.CurrentReverbSend, Path.ReverbSendLevel, InterpAlpha);

    Comp->SetVolumeMultiplier(Entry.BaseVolume * Entry.CurrentGain);
    Comp->bEnableLowPassFilter = true;
    Comp->LowPassFilterFrequency = Entry.CurrentCutoffHz;
    Comp->SetLowPassFilterEnabled(true);
    Comp->SetLowPassFilterFrequency(Entry.CurrentCutoffHz);

    if (ReverbSubmixAsset)
    {
        Comp->SetSubmixSend(ReverbSubmixAsset, Entry.CurrentReverbSend);
    }
}
