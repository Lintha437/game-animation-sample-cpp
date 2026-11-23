#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SampleOrbitAudioEmitter.generated.h"

class ASampleLevelButton;
class UAudioComponent;
class UPointLightComponent;
class USceneComponent;
class USoundBase;
class UStaticMeshComponent;
class UTextRenderComponent;

/**
 * Spatial audio test actor that orbits a visible sound beacon in a horizontal circle around its center.
 *
 * Designed for testing 360-degree binaural HRTF localization and surround continuity around a stationary
 * listener at the center pad. Automatically registers its attached spatial audio component with
 * USampleAcousticAudioSubsystem and supports server-replicated activation toggling via ASampleLevelButton.
 */
UCLASS(Blueprintable)
class GAMEANIMATIONSAMPLECPP_API ASampleOrbitAudioEmitter : public AActor
{
    GENERATED_BODY()

public:
    /** Constructs default scene hierarchy, visual beacon, center label, light, and spatial audio component. */
    ASampleOrbitAudioEmitter();

    /** Registers property replication for active orbit state across server and connected clients. */
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

    /** Positions the visual orbit beacon and updates center text whenever constructed or edited. */
    virtual void OnConstruction(const FTransform& Transform) override;

    /** Initializes default sound pool, binds optional level button, and schedules spatial beats on clients. */
    virtual void BeginPlay() override;

    /** Advances circular orbit angle and triggers discrete rhythmic spatial audio beats around the center. */
    virtual void Tick(float DeltaSeconds) override;

    /** Toggles whether the orbit beacon and spatial sound emission are active (server-authoritative when replicated). */
    UFUNCTION(BlueprintCallable, Category = "Sample|Audio")
    void ToggleOrbitActive();

    /** Explicitly sets whether the orbit beacon and spatial sound emission are active. */
    UFUNCTION(BlueprintCallable, Category = "Sample|Audio")
    void SetOrbitActive(bool bActive);

    /** Computes beacon offset relative to actor root for a given orbit angle (degrees). */
    FVector ComputeOrbitRelativeLocation(float AngleDegrees) const;

    /** Horizontal orbit radius around the actor origin (cm). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sample|Orbit Audio", meta = (ClampMin = "50.0", ClampMax = "2500.0"))
    float OrbitRadius = 420.0f;

    /** Height offset of the orbiting sound beacon above the actor origin (cm). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sample|Orbit Audio", meta = (ClampMin = "10.0", ClampMax = "800.0"))
    float SourceHeightOffset = 145.0f;

    /** Circular angular velocity in degrees per second (positive = counter-clockwise from top view). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sample|Orbit Audio", meta = (ClampMin = "-360.0", ClampMax = "360.0"))
    float AngularSpeedDegPerSec = 55.0f;

    /** Interval between consecutive spatial sound beats emitted by the orbiting beacon (seconds). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sample|Orbit Audio", meta = (ClampMin = "0.10", ClampMax = "3.0"))
    float BeatIntervalSeconds = 0.40f;

    /** Volume multiplier applied before spatial attenuation and acoustic path tracing. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sample|Orbit Audio", meta = (ClampMin = "0.05", ClampMax = "4.0"))
    float BaseVolumeMultiplier = 1.25f;

    /** Optional ordered pool of transient SoundBase assets cycled on each beat. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sample|Orbit Audio")
    TArray<TObjectPtr<USoundBase>> SoundPool;

    /** Optional LevelButton actor whose ButtonPressed event toggles this emitter on/off. */
    UPROPERTY(EditInstanceOnly, BlueprintReadWrite, Category = "Sample|Orbit Audio")
    TObjectPtr<ASampleLevelButton> ToggleButton;

    /** Whether the emitter starts active immediately when play begins. */
    UPROPERTY(EditAnywhere, ReplicatedUsing = OnRep_IsActive, BlueprintReadWrite, Category = "Sample|Orbit Audio")
    bool bIsActive = true;

protected:
    /** Applies replicated active state changes to visual beacons and active playback. */
    UFUNCTION()
    void OnRep_IsActive();

    /** Populates SoundPool with default concrete footstep waves when no assets are assigned. */
    void PopulateDefaultSoundPoolIfEmpty();

    /** Updates orbiting beacon relative location and tangential orientation from current orbit angle. */
    void ApplyBeaconTransform(float AngleDegrees);

    /** Emits the next transient spatial audio beat from SoundPool through the attached audio component. */
    void EmitNextBeat();

    /** Synchronizes beacon point light visibility and center label text with active state. */
    void UpdateVisualIndicators();

    /** Root transform component anchored at the orbit center. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<USceneComponent> SceneRoot;

    /** Flush circular marker indicating the stationary listener center position. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<UStaticMeshComponent> CenterMarkerMesh;

    /** World-space text label identifying the stereo surround orbit center and active state. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<UTextRenderComponent> CenterLabel;

    /** Visible sphere beacon orbiting horizontally around SceneRoot. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<UStaticMeshComponent> OrbitBeaconMesh;

    /** Dynamic accent light attached to OrbitBeaconMesh to highlight moving azimuth visually. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<UPointLightComponent> OrbitBeaconLight;

    /** Spatialized audio component attached to OrbitBeaconMesh and registered with acoustic tracing. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<UAudioComponent> OrbitAudioComponent;

private:
    float CurrentAngleDegrees = 0.0f;
    float BeatAccumulatorSeconds = 0.0f;
    int32 NextSoundIndex = 0;
};
