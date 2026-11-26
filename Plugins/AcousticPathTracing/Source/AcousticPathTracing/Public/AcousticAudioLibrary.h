#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "AcousticAudioLibrary.generated.h"

class AActor;
class UAudioComponent;
class USceneComponent;
class USkeletalMeshComponent;
class USoundAttenuation;
class USoundBase;

/**
 * Blueprint and native helpers for spawning 3D spatialized sounds wired into acoustic path tracing.
 */
UCLASS()
class ACOUSTICPATHTRACING_API UAcousticAudioLibrary : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()

public:
    /**
     * Spawns a spatialized 3D sound at a world location using physical attenuation and immediate
     * client-side acoustic path-tracing evaluation.
     *
     * @param WorldContextObject Context object used to resolve the active world.
     * @param Sound              Sound asset to play spatially.
     * @param Location           World-space spawn location.
     * @param Rotation           Initial world-space orientation.
     * @param VolumeMultiplier   Base volume scale before attenuation and occlusion.
     * @param PitchMultiplier    Playback pitch multiplier.
     * @param AttenuationOverride Optional explicit attenuation settings; uses subsystem default when omitted.
     * @return Spawned UAudioComponent, or nullptr on dedicated servers or invalid inputs.
     */
    UFUNCTION(BlueprintCallable, Category = "Acoustic Audio", meta = (WorldContext = "WorldContextObject"))
    static UAudioComponent* PlaySpatialSoundAtLocation(
        const UObject* WorldContextObject,
        USoundBase* Sound,
        FVector Location,
        FRotator Rotation = FRotator::ZeroRotator,
        float VolumeMultiplier = 1.0f,
        float PitchMultiplier = 1.0f,
        USoundAttenuation* AttenuationOverride = nullptr);

    /**
     * Spawns a spatialized 3D sound attached to a scene or mesh socket with physical distance attenuation
     * and immediate acoustic path-tracing evaluation.
     *
     * @param Sound              Sound asset to play spatially.
     * @param AttachToComponent  Parent component to attach to.
     * @param AttachPointName    Optional socket name on the parent component.
     * @param Location           Relative or world offset according to LocationType.
     * @param LocationType       Attachment transform rule.
     * @param VolumeMultiplier   Base volume scale before attenuation and occlusion.
     * @param PitchMultiplier    Playback pitch multiplier.
     * @param AttenuationOverride Optional explicit attenuation settings; uses subsystem default when omitted.
     * @return Spawned UAudioComponent, or nullptr on dedicated servers or invalid inputs.
     */
    UFUNCTION(BlueprintCallable, Category = "Acoustic Audio")
    static UAudioComponent* PlaySpatialSoundAttached(
        USoundBase* Sound,
        USceneComponent* AttachToComponent,
        FName AttachPointName = NAME_None,
        FVector Location = FVector::ZeroVector,
        EAttachLocation::Type LocationType = EAttachLocation::KeepRelativeOffset,
        float VolumeMultiplier = 1.0f,
        float PitchMultiplier = 1.0f,
        USoundAttenuation* AttenuationOverride = nullptr);

    /**
     * Resolves configured foot socket attachment and spawns 3D spatialized Foley audio for an actor,
     * optionally checking a Blueprint/native CanPlayFoleyEvents() method on Owner.
     *
     * @param Owner                  Actor emitting the Foley sound.
     * @param Sound                  Sound asset to play.
     * @param FoleySide              Encoded foot/side index mapped through UAcousticAudioSettings.
     * @param VolumeMultiplier       Base volume multiplier.
     * @param PitchMultiplier        Base pitch multiplier.
     * @param bCheckCanPlayInterface When true, queries Owner->CanPlayFoleyEvents() if implemented.
     * @return Spawned UAudioComponent, or nullptr when suppressed or running on a dedicated server.
     */
    UFUNCTION(BlueprintCallable, Category = "Acoustic Audio")
    static UAudioComponent* PlaySpatialFoleyEvent(
        AActor* Owner,
        USoundBase* Sound,
        uint8 FoleySide,
        float VolumeMultiplier = 1.0f,
        float PitchMultiplier = 1.0f,
        bool bCheckCanPlayInterface = true);

    /**
     * Plays 3D spatialized Foley audio directly from an animation notify mesh component,
     * using non-spatialized 2D audio only in editor asset preview worlds.
     *
     * @param MeshComp         Skeletal mesh receiving the animation notify.
     * @param Sound            Sound asset to play.
     * @param FoleySide        Encoded foot/side index mapped through UAcousticAudioSettings.
     * @param VolumeMultiplier Base volume multiplier.
     * @param PitchMultiplier  Base pitch multiplier.
     * @return Spawned UAudioComponent in game/PIE worlds, or nullptr in preview worlds / servers.
     */
    UFUNCTION(BlueprintCallable, Category = "Acoustic Audio")
    static UAudioComponent* PlaySpatialFoleyFromNotify(
        USkeletalMeshComponent* MeshComp,
        USoundBase* Sound,
        uint8 FoleySide,
        float VolumeMultiplier = 1.0f,
        float PitchMultiplier = 1.0f);

    /**
     * Applies physical spatial attenuation, air absorption, occlusion, and configured reverb submix
     * settings to a USoundAttenuation asset.
     *
     * @param TargetAttenuation Existing USoundAttenuation asset to update.
     * @return True if TargetAttenuation was valid and updated.
     */
    UFUNCTION(BlueprintCallable, Category = "Acoustic Audio")
    static bool ConfigureDefaultAttenuationAsset(USoundAttenuation* TargetAttenuation);
};
