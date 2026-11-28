#include "AcousticAudioLibrary.h"

#include "AcousticAudioSettings.h"
#include "AcousticAudioSubsystem.h"
#include "Components/AudioComponent.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundSubmix.h"
#include "UObject/StructOnScope.h"

namespace
{
    FName ResolveFoleySocketName(uint8 FoleySide, const USceneComponent* TargetComponent)
    {
        if (!TargetComponent)
        {
            return NAME_None;
        }

        const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
        const FName LeftFoot = Settings && !Settings->LeftFootSocketName.IsNone()
            ? Settings->LeftFootSocketName
            : FName(TEXT("foot_l"));
        const FName RightFoot = Settings && !Settings->RightFootSocketName.IsNone()
            ? Settings->RightFootSocketName
            : FName(TEXT("foot_r"));

        if (Settings && Settings->FoleySideEnumPath.IsValid())
        {
            if (const UEnum* SideEnum = LoadObject<UEnum>(nullptr, *Settings->FoleySideEnumPath.ToString()))
            {
                const FString EnumName = SideEnum->GetNameStringByValue(FoleySide);
                if (EnumName == TEXT("NewEnumerator0") && TargetComponent->DoesSocketExist(LeftFoot))
                {
                    return LeftFoot;
                }
                if (EnumName == TEXT("NewEnumerator2") && TargetComponent->DoesSocketExist(RightFoot))
                {
                    return RightFoot;
                }
                return NAME_None;
            }
        }

        if (FoleySide == 0 && TargetComponent->DoesSocketExist(LeftFoot))
        {
            return LeftFoot;
        }
        if ((FoleySide == 1 || FoleySide == 2) && TargetComponent->DoesSocketExist(RightFoot))
        {
            return RightFoot;
        }
        return NAME_None;
    }

    bool QueryCanPlayFoleyEvents(AActor& Owner)
    {
        UFunction* CanPlayFn = Owner.FindFunction(TEXT("CanPlayFoleyEvents"));
        if (!CanPlayFn)
        {
            return true;
        }
        FStructOnScope Params(CanPlayFn);
        Owner.ProcessEvent(CanPlayFn, Params.GetStructMemory());
        if (const FBoolProperty* RetProp = CastField<FBoolProperty>(CanPlayFn->GetReturnProperty()))
        {
            return RetProp->GetPropertyValue_InContainer(Params.GetStructMemory());
        }
        return true;
    }
}

UAudioComponent* UAcousticAudioLibrary::PlaySpatialSoundAtLocation(
    const UObject* WorldContextObject,
    USoundBase* Sound,
    FVector Location,
    FRotator Rotation,
    float VolumeMultiplier,
    float PitchMultiplier,
    USoundAttenuation* AttenuationOverride)
{
    UWorld* World = GEngine
        ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull)
        : nullptr;
    if (!World || !Sound || World->GetNetMode() == NM_DedicatedServer || IsRunningDedicatedServer())
    {
        return nullptr;
    }

    UAcousticAudioSubsystem* AcousticSubsystem = World->GetSubsystem<UAcousticAudioSubsystem>();
    USoundAttenuation* EffectiveAttenuation = AttenuationOverride
        ? AttenuationOverride
        : (AcousticSubsystem ? AcousticSubsystem->GetAcousticAttenuation() : nullptr);
    const float EmitterGain = VolumeMultiplier * UAcousticAudioSubsystem::GetEmitterVolumeMultiplier();
    const float InitialVolume = EmitterGain * UAcousticAudioSubsystem::GetGlobalVolumeMultiplier();

    UAudioComponent* AudioComponent = UGameplayStatics::SpawnSoundAtLocation(
        World,
        Sound,
        Location,
        Rotation,
        InitialVolume,
        PitchMultiplier,
        0.0f,
        EffectiveAttenuation,
        nullptr,
        true);

    if (AudioComponent)
    {
        AudioComponent->bAllowSpatialization = true;
        if (AcousticSubsystem)
        {
            AcousticSubsystem->RegisterSpatialAudioComponent(AudioComponent, EmitterGain);
        }
    }
    return AudioComponent;
}

UAudioComponent* UAcousticAudioLibrary::PlaySpatialSoundAttached(
    USoundBase* Sound,
    USceneComponent* AttachToComponent,
    FName AttachPointName,
    FVector Location,
    EAttachLocation::Type LocationType,
    float VolumeMultiplier,
    float PitchMultiplier,
    USoundAttenuation* AttenuationOverride)
{
    if (!Sound || !IsValid(AttachToComponent))
    {
        return nullptr;
    }

    UWorld* World = AttachToComponent->GetWorld();
    if (!World || World->GetNetMode() == NM_DedicatedServer || IsRunningDedicatedServer())
    {
        return nullptr;
    }

    UAcousticAudioSubsystem* AcousticSubsystem = World->GetSubsystem<UAcousticAudioSubsystem>();
    USoundAttenuation* EffectiveAttenuation = AttenuationOverride
        ? AttenuationOverride
        : (AcousticSubsystem ? AcousticSubsystem->GetAcousticAttenuation() : nullptr);
    const float EmitterGain = VolumeMultiplier * UAcousticAudioSubsystem::GetEmitterVolumeMultiplier();
    const float InitialVolume = EmitterGain * UAcousticAudioSubsystem::GetGlobalVolumeMultiplier();

    UAudioComponent* AudioComponent = UGameplayStatics::SpawnSoundAttached(
        Sound,
        AttachToComponent,
        AttachPointName,
        Location,
        FRotator::ZeroRotator,
        LocationType,
        true,
        InitialVolume,
        PitchMultiplier,
        0.0f,
        EffectiveAttenuation,
        nullptr,
        true);

    if (AudioComponent)
    {
        AudioComponent->bAllowSpatialization = true;
        if (AcousticSubsystem)
        {
            AcousticSubsystem->RegisterSpatialAudioComponent(AudioComponent, EmitterGain);
        }
    }
    return AudioComponent;
}

UAudioComponent* UAcousticAudioLibrary::PlaySpatialFoleyEvent(
    AActor* Owner,
    USoundBase* Sound,
    uint8 FoleySide,
    float VolumeMultiplier,
    float PitchMultiplier,
    bool bCheckCanPlayInterface)
{
    if (!IsValid(Owner) || !Sound)
    {
        return nullptr;
    }
    if (bCheckCanPlayInterface && !QueryCanPlayFoleyEvents(*Owner))
    {
        return nullptr;
    }

    USceneComponent* TargetComp = Owner->FindComponentByClass<USkeletalMeshComponent>();
    if (!TargetComp)
    {
        TargetComp = Owner->GetRootComponent();
    }
    if (!TargetComp)
    {
        return nullptr;
    }

    const FName SocketName = ResolveFoleySocketName(FoleySide, TargetComp);
    return PlaySpatialSoundAttached(
        Sound,
        TargetComp,
        SocketName,
        FVector::ZeroVector,
        EAttachLocation::KeepRelativeOffset,
        VolumeMultiplier,
        PitchMultiplier,
        nullptr);
}

UAudioComponent* UAcousticAudioLibrary::PlaySpatialFoleyFromNotify(
    USkeletalMeshComponent* MeshComp,
    USoundBase* Sound,
    uint8 FoleySide,
    float VolumeMultiplier,
    float PitchMultiplier)
{
    if (!IsValid(MeshComp) || !Sound)
    {
        return nullptr;
    }

    const UWorld* World = MeshComp->GetWorld();
    if (World && World->IsPreviewWorld())
    {
        UGameplayStatics::PlaySound2D(World, Sound, VolumeMultiplier, PitchMultiplier);
        return nullptr;
    }

    const FName SocketName = ResolveFoleySocketName(FoleySide, MeshComp);
    return PlaySpatialSoundAttached(
        Sound,
        MeshComp,
        SocketName,
        FVector::ZeroVector,
        EAttachLocation::KeepRelativeOffset,
        VolumeMultiplier,
        PitchMultiplier,
        nullptr);
}

bool UAcousticAudioLibrary::ConfigureDefaultAttenuationAsset(USoundAttenuation* TargetAttenuation)
{
    if (!IsValid(TargetAttenuation))
    {
        return false;
    }
    const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
    USoundSubmixBase* ReverbSubmix = Settings && !Settings->ReverbSubmixAsset.IsNull()
        ? Settings->ReverbSubmixAsset.LoadSynchronous()
        : nullptr;
    UAcousticAudioSubsystem::ConfigureAcousticAttenuationSettings(TargetAttenuation->Attenuation, ReverbSubmix);
    TargetAttenuation->Modify();
    return true;
}
