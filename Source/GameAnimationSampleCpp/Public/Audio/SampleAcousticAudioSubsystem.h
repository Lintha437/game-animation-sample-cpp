#pragma once

#include "CoreMinimal.h"
#include "Audio/SampleAcousticAudioTypes.h"
#include "Subsystems/WorldSubsystem.h"
#include "SampleAcousticAudioSubsystem.generated.h"

class AActor;
class UAudioComponent;
class UReverbEffect;
class USoundAttenuation;
class USoundSubmixBase;
class USubmixEffectReverbPreset;
struct FSoundAttenuationSettings;

/**
 * Client-side acoustic path-tracing and environmental reverberation subsystem.
 *
 * Performs amortized multi-bounce listener geometry ray tracing to synthesize realistic room/open-air
 * reverberation via UE5's audio device and submix reverb presets, configures physical spatial attenuation,
 * and evaluates multi-path occlusion and edge diffraction for active 3D audio components.
 */
UCLASS()
class GAMEANIMATIONSAMPLECPP_API USampleAcousticAudioSubsystem : public UTickableWorldSubsystem
{
    GENERATED_BODY()

public:
    /** Creates this subsystem only on game/PIE worlds that can host a local audio listener. */
    virtual bool ShouldCreateSubsystem(UObject* Outer) const override;

    /** Initializes shared acoustic attenuation settings, reverb submix assets, and async occlusion CVars. */
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;

    /** Activates dynamic environmental reverb once world play begins on non-dedicated-server worlds. */
    virtual void OnWorldBeginPlay(UWorld& InWorld) override;

    /** Deactivates world reverb overrides and clears tracked audio components. */
    virtual void Deinitialize() override;

    /** Advances listener environment ray tracing and updates active spatial audio paths on clients. */
    virtual void Tick(float DeltaTime) override;

    /** Returns profiling stat id required by FTickableGameObject. */
    virtual TStatId GetStatId() const override;

    /**
     * Populates FSoundAttenuationSettings with physical distance rolloff, HRTF spatialization,
     * air absorption LPF, native UE5 occlusion tracing, listener focus, and reverb submix sends.
     */
    static void ConfigureAcousticAttenuationSettings(
        FSoundAttenuationSettings& InOutSettings,
        USoundSubmixBase* ReverbSubmix = nullptr);

    /**
     * Derives environmental reverberation parameters from aggregate primary and bounce ray-trace metrics.
     * Callable without an active audio device for deterministic unit testing.
     */
    static FSampleAcousticEnvironmentState EvaluateEnvironmentFromRayMetrics(
        float EnclosureRatio,
        float CeilingEnclosureRatio,
        float MeanFreePathCm);

    /**
     * Evaluates direct line-of-sight occlusion, four-point edge diffraction, air absorption, and
     * reverb send for a sound source relative to a listener in the specified world.
     */
    static FSampleAcousticSourcePathResult EvaluateSourceAcousticPath(
        const UWorld& World,
        const FVector& SourceLocation,
        const FVector& ListenerLocation,
        const FSampleAcousticEnvironmentState& Environment,
        const TArray<const AActor*>& IgnoredActors);

    /**
     * Computes physical acoustic reflection attenuation, low-pass cutoff, and arrival time delta
     * for a single source-probe surface hit based on medium sound speed and Solid vs Liquid physics.
     */
    static void EvaluateSurfaceReflectionResponse(
        bool bIsLiquidSurface,
        bool bSubmergedInLiquid,
        float Restitution,
        float MaterialDensity,
        float SourceToHitCm,
        float HitToListenerCm,
        float DirectDistanceCm,
        float& OutDelaySeconds,
        float& OutReflectionGain,
        float& OutLowPassCutoffHz);

    /**
     * Computes physical obstruction & medium transmission attenuation along an arbitrary propagation segment
     * using architectural Mass Law (solid barriers), Rayleigh acoustic impedance mismatch (air-liquid interfaces),
     * viscous liquid absorption, and ISO-inspired air absorption.
     */
    static void EvaluateSegmentTransmissionPhysics(
        float TotalDistanceCm,
        float SolidThicknessCm,
        float SolidAverageDensity,
        int32 SolidBarrierCount,
        float LiquidPathCm,
        int32 AirLiquidInterfaceCount,
        float& OutTransmissionGain,
        float& OutLowPassCutoffHz);

    /**
     * Registers a 3D audio component for immediate frame-zero and continuous acoustic path-tracing updates.
     * Optionally supplies the component's unoccluded base volume multiplier.
     */
    void RegisterSpatialAudioComponent(UAudioComponent* AudioComponent, float BaseVolumeOverride = -1.0f);

    /** @return Shared acoustic USoundAttenuation asset/instance configured for spatial 3D sound playback. */
    UFUNCTION(BlueprintPure, Category = "Sample|Audio")
    USoundAttenuation* GetAcousticAttenuation() const;

    /** @return Shared reverb submix asset (/Game/Audio/Mix/SM_Reverb) when present. */
    UFUNCTION(BlueprintPure, Category = "Sample|Audio")
    USoundSubmixBase* GetReverbSubmix() const { return ReverbSubmixAsset; }

    /** @return Latest smoothed client acoustic environment state. */
    UFUNCTION(BlueprintPure, Category = "Sample|Audio")
    FSampleAcousticEnvironmentState GetCurrentEnvironmentState() const { return CurrentEnvironment; }

private:
    struct FTrackedAudioEntry
    {
        TWeakObjectPtr<UAudioComponent> Component;
        float BaseVolume = 1.0f;
        float CurrentGain = 1.0f;
        float CurrentCutoffHz = 20000.0f;
        float CurrentReverbSend = 0.14f;
        double LastTraceTime = -10.0;
    };

    struct FRaySample
    {
        bool bHit = false;
        bool bOverhead = false;
        bool bLiquid = false;
        float EffectivePathCm = 6500.0f;
    };

    bool ResolveListenerPose(FVector& OutLocation, FVector& OutForward, AActor*& OutListenerPawn) const;
    void EnsureAcousticAssetsLoaded();
    void SampleListenerEnvironment(float DeltaTime, const FVector& ListenerLocation, const AActor* ListenerPawn);
    void ApplyEnvironmentToAudioSystem(float DeltaTime);
    void DiscoverWorldAudioComponents();
    void UpdateTrackedAudioComponent(FTrackedAudioEntry& Entry, const FVector& ListenerLocation,
        const AActor* ListenerPawn, double WorldTime, float DeltaTime, bool bForceImmediate);
    static bool ShouldManageAudioComponent(const UAudioComponent& AudioComponent, const UWorld& World, bool bRequirePlaying);

    UPROPERTY(Transient)
    TObjectPtr<USoundAttenuation> DefaultAttenuationAsset;

    UPROPERTY(Transient)
    TObjectPtr<USoundAttenuation> FallbackAttenuation;

    UPROPERTY(Transient)
    TObjectPtr<USoundSubmixBase> ReverbSubmixAsset;

    UPROPERTY(Transient)
    TObjectPtr<USubmixEffectReverbPreset> ReverbPresetAsset;

    UPROPERTY(Transient)
    TObjectPtr<UReverbEffect> DynamicReverbEffect;

    TArray<FVector> ProbeDirections;
    TArray<FRaySample> ProbeSamples;
    int32 ProbeCursor = 0;

    FSampleAcousticEnvironmentState TargetEnvironment;
    FSampleAcousticEnvironmentState CurrentEnvironment;
    TArray<FTrackedAudioEntry> TrackedAudio;
    double LastDiscoveryTime = -10.0;
    bool bAssetsInitialized = false;
    bool bReverbActivated = false;
    bool bHasSavedReverbSettings = false;
    TArray<uint8> SavedReverbSettingsSnapshot;
};
