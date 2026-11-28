#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AcousticSurfaceBeacon.generated.h"

class UAudioComponent;
class UMaterialInterface;
class UPointLightComponent;
class USceneComponent;
class USoundBase;
class UStaticMeshComponent;
class UTextRenderComponent;

/** Visual presentation style for AAcousticSurfaceBeacon instances. */
UENUM(BlueprintType)
enum class EAcousticBeaconVisualStyle : uint8
{
    /** Floating buoy ring with glowing acoustic transducer dome for water surfaces. */
    WaterBuoy = 0,
    /** Analog clock dial bezel with live-ticking hands for indoor/chamber clock acoustic tests. */
    TickingClock = 1,
};

/**
 * Visible spatial audio emitter actor designed to float on water surfaces or mount as an animated ticking clock.
 *
 * Emits continuous or periodic clock test audio at an emitter-side gain (4x default),
 * automatically registers its UAudioComponent with UAcousticAudioSubsystem, gently bobs on water
 * surfaces or steps its analog second hand, and supports optional LevelButton toggling.
 */
UCLASS(Blueprintable)
class ACOUSTICPATHTRACING_API AAcousticSurfaceBeacon : public AActor
{
    GENERATED_BODY()

public:
    /** Constructs default floating buoy geometry, glowing beacon light, label, and spatial audio component. */
    AAcousticSurfaceBeacon();

    /** Registers replicated activation state across server and connected clients. */
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

    /** Synchronizes visual indicators and sound asset assignment in the editor and at placement time. */
    virtual void OnConstruction(const FTransform& Transform) override;

    /** Binds optional toggle button delegates and starts spatial audio playback on non-dedicated-server worlds. */
    virtual void BeginPlay() override;

    /** Animates gentle vertical buoy bobbing and retriggers non-looping test audio when configured. */
    virtual void Tick(float DeltaSeconds) override;

    /** Toggles whether the surface beacon is actively playing spatial test audio. */
    UFUNCTION(BlueprintCallable, Category = "Acoustic Audio|Beacon")
    void ToggleBeaconActive();

    /** Explicitly enables or disables beacon spatial audio playback. */
    UFUNCTION(BlueprintCallable, Category = "Acoustic Audio|Beacon")
    void SetBeaconActive(bool bActive);

    /** Visual presentation style switching between floating water buoy and ticking analog clock. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic Audio|Beacon")
    EAcousticBeaconVisualStyle VisualStyle = EAcousticBeaconVisualStyle::WaterBuoy;

    /** Emitter-side source volume multiplier (4.0 = 4x emission strength before medium attenuation). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic Audio|Beacon", meta = (ClampMin = "0.05", ClampMax = "16.0"))
    float SourceVolumeMultiplier = 4.0f;

    /** Sound asset played at the visible beacon surface (non-footstep looping or periodic wave). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic Audio|Beacon")
    TSoftObjectPtr<USoundBase> BeaconSoundAsset;

    /** Optional repeat interval (seconds) when BeaconSoundAsset is non-looping (0 = continuous or restart on finish). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic Audio|Beacon", meta = (ClampMin = "0.0", ClampMax = "30.0"))
    float RepeatIntervalSeconds = 0.0f;

    /** Vertical floating bob amplitude applied visually above the anchor plane (cm). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic Audio|Beacon", meta = (ClampMin = "0.0", ClampMax = "30.0"))
    float BobAmplitudeCm = 3.5f;

    /** Visual floating bob frequency (Hz). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic Audio|Beacon", meta = (ClampMin = "0.0", ClampMax = "4.0"))
    float BobFrequencyHz = 0.55f;

    /** World-space text displayed above the beacon mesh. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic Audio|Beacon")
    FText LabelText;

    /** Optional actor exposing a zero-parameter ButtonPressed multicast delegate to toggle playback. */
    UPROPERTY(EditInstanceOnly, BlueprintReadWrite, Category = "Acoustic Audio|Beacon")
    TObjectPtr<AActor> ToggleButton;

    /** Whether the beacon starts active immediately on BeginPlay. */
    UPROPERTY(EditAnywhere, ReplicatedUsing = OnRep_IsActive, BlueprintReadWrite, Category = "Acoustic Audio|Beacon")
    bool bIsActive = true;

    /** Updates buoy/clock mesh visibility, beacon light color, and label status text. */
    UFUNCTION(BlueprintCallable, Category = "Acoustic Audio|Beacon")
    void UpdateVisualIndicators();

protected:
    /** Applies replicated active state changes cleanly to visuals and playback. */
    UFUNCTION()
    void OnRep_IsActive();

    /** Starts or restarts BeaconSoundAsset through the spatialized BeaconAudioComponent. */
    void StartBeaconPlayback();

    /** Root anchor component placed on the water surface or test pedestal. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<USceneComponent> SceneRoot;

    /** Wide buoy ring sitting flush on the water surface for clear silhouette visibility. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<UStaticMeshComponent> BuoyRingMesh;

    /** Elevated acoustic transducer dome emitting sound visually above the water surface. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<UStaticMeshComponent> SpeakerDomeMesh;

    /** Warm accent light illuminating the floating beacon on the water surface. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<UPointLightComponent> BeaconLight;

    /** World-space text label identifying the visible acoustic test source. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<UTextRenderComponent> BeaconLabel;

    /** Spatialized 3D audio component registered with UAcousticAudioSubsystem. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<UAudioComponent> BeaconAudioComponent;

    /** Upright circular clock face visible when VisualStyle is TickingClock. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<UStaticMeshComponent> ClockFaceMesh;

    /** Ticking clock minute hand pivot/bar visible when VisualStyle is TickingClock. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<UStaticMeshComponent> ClockMinuteHandMesh;

    /** Stepping clock second hand ticking 6 degrees per second when VisualStyle is TickingClock. */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
    TObjectPtr<UStaticMeshComponent> ClockSecondHandMesh;

private:
    float ElapsedBobTime = 0.0f;
    float RepeatAccumulatorSeconds = 0.0f;
    int32 LastClockTickStep = -1;
};
