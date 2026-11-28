#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "AcousticAudioSettings.generated.h"

class UMaterialInterface;
class USoundAttenuation;
class USoundBase;
class USoundSubmixBase;
class USubmixEffectReverbPreset;

/**
 * Project-configurable settings and optional asset overrides for the Acoustic Path Tracing plugin.
 *
 * All asset pointers are optional. When left unset in another Unreal Engine project, the plugin falls
 * back to procedurally configured runtime USoundAttenuation and UReverbEffect instances without requiring
 * project-specific sound or material assets.
 */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Acoustic Path Tracing"))
class ACOUSTICPATHTRACING_API UAcousticAudioSettings : public UDeveloperSettings
{
    GENERATED_BODY()

public:
    /** Initializes default acoustic parameters and standard bone/exclusion conventions. */
    UAcousticAudioSettings();

    /** @return Container category under Project Settings where these settings appear. */
    virtual FName GetCategoryName() const override { return TEXT("Plugins"); }

    /** Optional project USoundAttenuation asset updated and shared across spatial sounds at runtime. */
    UPROPERTY(Config, EditAnywhere, Category = "Assets")
    TSoftObjectPtr<USoundAttenuation> DefaultAttenuationAsset;

    /** Optional project reverb USoundSubmixBase asset receiving spatial early/late reverb sends. */
    UPROPERTY(Config, EditAnywhere, Category = "Assets")
    TSoftObjectPtr<USoundSubmixBase> ReverbSubmixAsset;

    /** Optional project USubmixEffectReverbPreset dynamically driven by listener geometry ray metrics. */
    UPROPERTY(Config, EditAnywhere, Category = "Assets")
    TSoftObjectPtr<USubmixEffectReverbPreset> ReverbPresetAsset;

    /** Sound asset path fragments excluded from automatic spatial acoustic tracking (e.g. ambient beds). */
    UPROPERTY(Config, EditAnywhere, Category = "Filtering")
    TArray<FString> AmbientExclusionPathFragments;

    /** Default speed of sound in air (cm/s, ~343 m/s). */
    UPROPERTY(Config, EditAnywhere, Category = "Physics", meta = (ClampMin = "1000.0", ClampMax = "500000.0"))
    float AirSoundSpeedCmPerSec = 34300.0f;

    /** Default speed of sound in liquid volumes (cm/s, ~1480 m/s in water). */
    UPROPERTY(Config, EditAnywhere, Category = "Physics", meta = (ClampMin = "1000.0", ClampMax = "500000.0"))
    float LiquidSoundSpeedCmPerSec = 148000.0f;

    /** Maximum probe ray length used when sampling listener room geometry (cm). */
    UPROPERTY(Config, EditAnywhere, Category = "Physics", meta = (ClampMin = "500.0", ClampMax = "25000.0"))
    float MaxEnvironmentRayCm = 6500.0f;

    /** Distance beyond which tracked world audio components are muted cleanly (cm). */
    UPROPERTY(Config, EditAnywhere, Category = "Physics", meta = (ClampMin = "500.0", ClampMax = "25000.0"))
    float MaxAudibleSourceTraceCm = 4200.0f;

    /** Global output volume multiplier applied across tracked spatial sounds and early reflections. */
    UPROPERTY(Config, EditAnywhere, Category = "Output", meta = (ClampMin = "0.05", ClampMax = "16.0"))
    float GlobalVolumeMultiplier = 4.0f;

    /** Socket name used for left-foot Foley attachments when the skeletal mesh defines it. */
    UPROPERTY(Config, EditAnywhere, Category = "Foley")
    FName LeftFootSocketName = TEXT("foot_l");

    /** Socket name used for right-foot Foley attachments when the skeletal mesh defines it. */
    UPROPERTY(Config, EditAnywhere, Category = "Foley")
    FName RightFootSocketName = TEXT("foot_r");

    /**
     * Optional Unreal enum asset path mapping byte Foley side indices to left/right sockets
     * (when omitted, byte 0 maps to LeftFootSocketName and 1/2 map to RightFootSocketName).
     */
    UPROPERTY(Config, EditAnywhere, Category = "Foley")
    FSoftObjectPath FoleySideEnumPath;

    /** Optional default sound waves loaded by AOrbitAudioEmitter when its SoundPool is empty. */
    UPROPERTY(Config, EditAnywhere, Category = "Orbit Emitter")
    TArray<TSoftObjectPtr<USoundBase>> DefaultOrbitSoundAssets;

    /** Optional material applied to AOrbitAudioEmitter's orbiting beacon sphere when configured. */
    UPROPERTY(Config, EditAnywhere, Category = "Orbit Emitter")
    TSoftObjectPtr<UMaterialInterface> OrbitBeaconMaterialAsset;

    /** Optional material applied to AOrbitAudioEmitter's floor center pad when configured. */
    UPROPERTY(Config, EditAnywhere, Category = "Orbit Emitter")
    TSoftObjectPtr<UMaterialInterface> OrbitCenterMarkerMaterialAsset;
};
