#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "SampleAcousticAudioLibrary.generated.h"

class UAudioComponent;
class USceneComponent;
class USoundAttenuation;
class USoundBase;

/**
 * Blueprint and native helpers for spawning 3D spatialized sounds wired into acoustic path tracing.
 */
UCLASS()
class GAMEANIMATIONSAMPLECPP_API USampleAcousticAudioLibrary : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()

public:
    /**
     * Spawns a spatialized 3D sound at a world location using physical attenuation and immediate
     * client-side acoustic path-tracing evaluation.
     */
    UFUNCTION(BlueprintCallable, Category = "Sample|Audio", meta = (WorldContext = "WorldContextObject"))
    static UAudioComponent* PlaySpatialSoundAtLocation(
        const UObject* WorldContextObject,
        USoundBase* Sound,
        FVector Location,
        FRotator Rotation = FRotator::ZeroRotator,
        float VolumeMultiplier = 1.0f,
        float PitchMultiplier = 1.0f,
        USoundAttenuation* AttenuationOverride = nullptr);

    /**
     * Spawns a spatialized 3D sound attached to a scene/mesh socket (such as foot_l or foot_r)
     * with physical distance attenuation and immediate acoustic path-tracing evaluation.
     */
    UFUNCTION(BlueprintCallable, Category = "Sample|Audio")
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
     * Resolves foot socket attachment and spawns 3D spatialized Foley audio for an actor,
     * checking I_FoleyAudioBankInterface::CanPlayFoleyEvents when requested.
     */
    UFUNCTION(BlueprintCallable, Category = "Sample|Audio")
    static UAudioComponent* PlaySpatialFoleyEvent(
        AActor* Owner,
        USoundBase* Sound,
        uint8 FoleySide,
        float VolumeMultiplier = 1.0f,
        float PitchMultiplier = 1.0f,
        bool bCheckCanPlayInterface = true);

    /**
     * Plays 3D spatialized Foley audio directly from an animation notify mesh component,
     * replacing non-spatialized 2D fallbacks in game worlds while preserving editor preview playback.
     */
    UFUNCTION(BlueprintCallable, Category = "Sample|Audio")
    static UAudioComponent* PlaySpatialFoleyFromNotify(
        USkeletalMeshComponent* MeshComp,
        USoundBase* Sound,
        uint8 FoleySide,
        float VolumeMultiplier = 1.0f,
        float PitchMultiplier = 1.0f);

    /**
     * Applies physical spatial attenuation, air absorption, occlusion, and SM_Reverb submix
     * settings to a USoundAttenuation asset (such as /Game/Audio/DefaultAttenuation).
     */
    UFUNCTION(BlueprintCallable, Category = "Sample|Audio")
    static bool ConfigureDefaultAttenuationAsset(USoundAttenuation* TargetAttenuation);
};
