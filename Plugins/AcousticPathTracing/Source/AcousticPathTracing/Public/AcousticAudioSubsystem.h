#pragma once

#include "AcousticAudioTypes.h"
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "UObject/ObjectKey.h"
#include "AcousticAudioSubsystem.generated.h"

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
 * Performs amortized spherical listener geometry ray tracing to synthesize realistic room and open-air
 * reverberation via UE5's audio device and optional submix reverb presets, configures physical spatial
 * attenuation, emits speed-of-sound early reflections from solid and liquid boundaries, and evaluates
 * direct occlusion, material transmission, and edge diffraction for active 3D audio components.
 */
UCLASS()
class ACOUSTICPATHTRACING_API UAcousticAudioSubsystem : public UTickableWorldSubsystem
{
    GENERATED_BODY()

public:
    /** Creates this subsystem only on game or PIE worlds that can host a local audio listener. */
    virtual bool ShouldCreateSubsystem(UObject* Outer) const override;

    /** Initializes shared acoustic attenuation settings, optional reverb submix assets, and async occlusion CVars. */
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;

    /** Activates dynamic environmental reverb once world play begins on non-dedicated-server worlds. */
    virtual void OnWorldBeginPlay(UWorld& InWorld) override;

    /** Deactivates world reverb overrides, restores submix preset snapshots, and clears tracked state. */
    virtual void Deinitialize() override;

    /** Advances listener environment ray tracing and updates active spatial audio paths on clients. */
    virtual void Tick(float DeltaTime) override;

    /** Returns profiling stat id required by FTickableGameObject. */
    virtual TStatId GetStatId() const override;

    /**
     * Populates FSoundAttenuationSettings with physical distance rolloff, HRTF spatialization,
     * air absorption LPF, native UE5 occlusion tracing, listener focus, and optional reverb submix sends.
     *
     * @param InOutSettings Attenuation settings structure to configure in place.
     * @param ReverbSubmix  Optional submix target for wet reverb routing.
     */
    static void ConfigureAcousticAttenuationSettings(
        FSoundAttenuationSettings& InOutSettings,
        USoundSubmixBase* ReverbSubmix = nullptr);

    /**
     * Derives environmental reverberation parameters from aggregate primary probe ray-trace metrics.
     * Callable without an active audio device for deterministic unit testing.
     *
     * @param EnclosureRatio        Fraction of spherical probe rays striking surrounding geometry [0..1].
     * @param CeilingEnclosureRatio Fraction of upward probe rays striking overhead ceiling/roof [0..1].
     * @param MeanFreePathCm        Average weighted path distance (cm).
     * @return Synthesized environmental reverberation metrics and parameters.
     */
    static FAcousticEnvironmentState EvaluateEnvironmentFromRayMetrics(
        float EnclosureRatio,
        float CeilingEnclosureRatio,
        float MeanFreePathCm);

    /**
     * Evaluates direct line-of-sight occlusion, four-point edge diffraction, air/liquid medium transmission,
     * threshold-based audibility cutoff, and reverb send for a sound source relative to a listener.
     *
     * @param World              World used for physical line and volume traces.
     * @param SourceLocation     World-space sound emission point.
     * @param ListenerLocation   World-space local listener/ear reception point.
     * @param Environment        Current environmental acoustics metrics.
     * @param IgnoredActors      Actors (such as source owner and listener pawn) ignored by obstruction traces.
     * @param SourceBaseVolume   Emitter-side linear amplitude before physical propagation attenuation.
     * @param bListenerSubmerged Force submerged ear reception physics when listener pawn head is underwater.
     * @return Per-source transmission gain, cutoff frequency, liquid path metrics, and reverb send metrics.
     */
    static FAcousticSourcePathResult EvaluateSourceAcousticPath(
        const UWorld& World,
        const FVector& SourceLocation,
        const FVector& ListenerLocation,
        const FAcousticEnvironmentState& Environment,
        const TArray<const AActor*>& IgnoredActors,
        float SourceBaseVolume = 1.0f,
        bool bListenerSubmerged = false);

    /**
     * Computes inverse-distance spherical spreading amplitude attenuation outside InnerRadiusCm.
     * Matches UE5's Inverse attenuation model smoothly with zero distance-wall discontinuities.
     *
     * @param DistanceCm          World distance between source and listener (cm).
     * @param InnerRadiusCm       Inner full-volume sphere radius (cm).
     * @param ReferenceDistanceCm Reference distance outside InnerRadiusCm where spreading gain is 1.0 (cm).
     * @return Linear amplitude spreading factor [0..1].
     */
    static float ComputeSphericalSpreadingGain(
        float DistanceCm,
        float InnerRadiusCm = 50.0f,
        float ReferenceDistanceCm = 100.0f);

    /**
     * Queries whether a world-space point is submerged inside either a UE5 AWaterBody or an APhysicsVolume(bWaterVolume).
     *
     * @param World               World containing water bodies and physics volumes.
     * @param Point               World-space query location (e.g. pawn head/ears or camera).
     * @param OutWaterSurfaceZ    Resolved water surface Z coordinate at XY if submerged.
     * @param OutImmersionDepthCm Depth below the water surface in centimeters (> 0 when submerged).
     * @return True when Point lies inside and below a liquid volume or UE5 water body surface.
     */
    static bool EvaluateWaterSubmersionAtPoint(
        const UWorld& World,
        const FVector& Point,
        float& OutWaterSurfaceZ,
        float& OutImmersionDepthCm);

    /**
     * Resolves the world-space head/ear reception location for a listener pawn, preferring its skeletal "head" socket
     * and falling back to an anatomical offset above capsule origin.
     *
     * @param ListenerPawn Possessed listener pawn.
     * @return World-space ear/head location.
     */
    static FVector ResolvePawnHeadLocation(const AActor& ListenerPawn);

    /**
     * Computes physical acoustic reflection attenuation, low-pass cutoff, and arrival time delta
     * for a single source-probe surface hit based on medium sound speed and Solid vs Liquid physics.
     *
     * @param bIsLiquidSurface    True when the reflection occurs at a liquid boundary.
     * @param bSubmergedInLiquid  True when wave propagation occurs within liquid rather than air.
     * @param Restitution         Surface PhysicalMaterial restitution [0..1].
     * @param MaterialDensity     Surface PhysicalMaterial density.
     * @param SourceToHitCm       Outbound distance from source to surface hit (cm).
     * @param HitToListenerCm     Return distance from surface hit to listener (cm).
     * @param DirectDistanceCm    Direct source-to-listener distance (cm).
     * @param OutDelaySeconds     Arrival delay relative to direct wave (s).
     * @param OutReflectionGain   Specular reflection amplitude multiplier.
     * @param OutLowPassCutoffHz  Effective high-frequency filter cutoff after reflection (Hz).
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
     * Computes physical obstruction and medium transmission attenuation along an arbitrary propagation segment
     * using architectural Mass Law (solid barriers), Rayleigh acoustic impedance mismatch (air-liquid interfaces),
     * viscous liquid absorption, and ISO-inspired air absorption.
     *
     * @param TotalDistanceCm          Total path segment length (cm).
     * @param SolidThicknessCm         Cumulative solid barrier thickness (cm).
     * @param SolidAverageDensity      Weighted average solid PhysicalMaterial density.
     * @param SolidBarrierCount        Number of distinct solid barriers traversed.
     * @param LiquidPathCm             Distance propagated through liquid media (cm).
     * @param AirLiquidInterfaceCount  Number of air<->liquid boundary crossings.
     * @param OutTransmissionGain      Combined linear amplitude transmission factor [0.04..1].
     * @param OutLowPassCutoffHz       Resulting segment low-pass filter frequency (Hz).
     * @param SubmergedListenerDepthCm Immersion depth of listener ears underwater in cm (0 when listening in air).
     */
    static void EvaluateSegmentTransmissionPhysics(
        float TotalDistanceCm,
        float SolidThicknessCm,
        float SolidAverageDensity,
        int32 SolidBarrierCount,
        float LiquidPathCm,
        int32 AirLiquidInterfaceCount,
        float& OutTransmissionGain,
        float& OutLowPassCutoffHz,
        float SubmergedListenerDepthCm = 0.0f);

    /**
     * Registers a 3D audio component for immediate frame-zero and continuous acoustic path-tracing updates.
     *
     * @param AudioComponent     Component to manage spatially.
     * @param BaseVolumeOverride Optional unoccluded base volume multiplier (negative uses component volume).
     */
    void RegisterSpatialAudioComponent(UAudioComponent* AudioComponent, float BaseVolumeOverride = -1.0f);

    /** @return Shared acoustic USoundAttenuation asset or procedural fallback configured for spatial playback. */
    UFUNCTION(BlueprintPure, Category = "Acoustic Audio")
    USoundAttenuation* GetAcousticAttenuation() const;

    /** @return Optional configured reverb submix asset when assigned in project settings. */
    UFUNCTION(BlueprintPure, Category = "Acoustic Audio")
    USoundSubmixBase* GetReverbSubmix() const { return ReverbSubmixAsset; }

    /** @return Latest smoothed client acoustic environment state. */
    UFUNCTION(BlueprintPure, Category = "Acoustic Audio")
    FAcousticEnvironmentState GetCurrentEnvironmentState() const { return CurrentEnvironment; }

    /** @return Configured global listener/receiver output multiplier (default 1.0). */
    UFUNCTION(BlueprintPure, Category = "Acoustic Audio")
    static float GetGlobalVolumeMultiplier();

    /** @return Configured underwater propagation playback intensity multiplier (default 4.0). */
    UFUNCTION(BlueprintPure, Category = "Acoustic Audio")
    static float GetUnderwaterVolumeMultiplier();

    /** @return Configured default emitter-side source volume multiplier (default 4.0). */
    UFUNCTION(BlueprintPure, Category = "Acoustic Audio")
    static float GetEmitterVolumeMultiplier();

    /** @return Configured minimum attenuated amplitude below which acoustic propagation stops. */
    UFUNCTION(BlueprintPure, Category = "Acoustic Audio")
    static float GetMinAudibleAmplitudeThreshold();

private:
    struct FTrackedComponentVolume
    {
        float BaseVolume = 1.0f;
        float LastAppliedVolume = 1.0f;
    };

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
    bool ResolveListenerReception(FVector& OutCameraLocation, FVector& OutForward, FVector& OutEffectiveEarLocation,
        AActor*& OutListenerPawn, bool& OutHeadSubmerged) const;
    void EnsureAcousticAssetsLoaded();
    void SampleListenerEnvironment(float DeltaTime, const FVector& ListenerLocation,
        const FVector& EffectiveEarLocation, const AActor* ListenerPawn, bool bHeadSubmerged);
    void ApplyEnvironmentToAudioSystem(float DeltaTime);
    void DiscoverWorldAudioComponents();
    void UpdateTrackedAudioComponent(FTrackedAudioEntry& Entry, const FVector& CameraLocation,
        const FVector& EffectiveEarLocation, const AActor* ListenerPawn, bool bHeadSubmerged,
        double WorldTime, float DeltaTime, bool bForceImmediate);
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

    FAcousticEnvironmentState TargetEnvironment;
    FAcousticEnvironmentState CurrentEnvironment;
    TArray<FTrackedAudioEntry> TrackedAudio;
    TMap<FObjectKey, FTrackedComponentVolume> KnownComponentVolumes;
    mutable TWeakObjectPtr<APlayerController> ActiveListenerPC;
    double LastDiscoveryTime = -10.0;
    bool bAssetsInitialized = false;
    bool bReverbActivated = false;
    bool bHasSavedReverbSettings = false;
    TArray<uint8> SavedReverbSettingsSnapshot;
};
