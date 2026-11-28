#include "OrbitAudioEmitter.h"

#include "AcousticAudioSettings.h"
#include "AcousticAudioSubsystem.h"
#include "Components/AudioComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "Net/UnrealNetwork.h"
#include "Sound/SoundBase.h"
#include "UObject/ConstructorHelpers.h"
#include "UObject/UnrealType.h"

AOrbitAudioEmitter::AOrbitAudioEmitter()
{
    PrimaryActorTick.bCanEverTick = true;
    bReplicates = true;
    bAlwaysRelevant = true;

    SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
    SetRootComponent(SceneRoot);

    CenterMarkerMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("CenterMarkerMesh"));
    CenterMarkerMesh->SetupAttachment(SceneRoot);
    CenterMarkerMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    CenterMarkerMesh->SetRelativeLocation(FVector(0.0, 0.0, 2.0));
    CenterMarkerMesh->SetRelativeScale3D(FVector(1.5, 1.5, 0.04));

    CenterLabel = CreateDefaultSubobject<UTextRenderComponent>(TEXT("CenterLabel"));
    CenterLabel->SetupAttachment(SceneRoot);
    CenterLabel->SetRelativeLocation(FVector(0.0, 0.0, 52.0));
    CenterLabel->SetHorizontalAlignment(EHorizTextAligment::EHTA_Center);
    CenterLabel->SetVerticalAlignment(EVerticalTextAligment::EVRTA_TextCenter);
    CenterLabel->SetWorldSize(28.0f);
    CenterLabel->SetTextRenderColor(FColor(90, 220, 255));
    CenterLabel->SetText(NSLOCTEXT("AcousticOrbitAudio", "CenterLabel", "Stereo Surround\r\nStand Here"));

    OrbitBeaconMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("OrbitBeaconMesh"));
    OrbitBeaconMesh->SetupAttachment(SceneRoot);
    OrbitBeaconMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    OrbitBeaconMesh->SetRelativeScale3D(FVector(0.65, 0.65, 0.65));

    OrbitBeaconLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("OrbitBeaconLight"));
    OrbitBeaconLight->SetupAttachment(OrbitBeaconMesh);
    OrbitBeaconLight->SetLightColor(FColor(70, 200, 255));
    OrbitBeaconLight->SetIntensity(8.0f);
    OrbitBeaconLight->SetAttenuationRadius(700.0f);
    OrbitBeaconLight->SetCastShadows(false);

    OrbitAudioComponent = CreateDefaultSubobject<UAudioComponent>(TEXT("OrbitAudioComponent"));
    OrbitAudioComponent->SetupAttachment(OrbitBeaconMesh);
    OrbitAudioComponent->bAutoActivate = false;
    OrbitAudioComponent->bAllowSpatialization = true;
    OrbitAudioComponent->bIsUISound = false;
    OrbitAudioComponent->SetVolumeMultiplier(BaseVolumeMultiplier);

    static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereMesh(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
    if (SphereMesh.Succeeded())
    {
        OrbitBeaconMesh->SetStaticMesh(SphereMesh.Object);
    }

    static ConstructorHelpers::FObjectFinder<UStaticMesh> CylinderMesh(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
    if (CylinderMesh.Succeeded())
    {
        CenterMarkerMesh->SetStaticMesh(CylinderMesh.Object);
    }
}

void AOrbitAudioEmitter::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(AOrbitAudioEmitter, bIsActive);
}

FVector AOrbitAudioEmitter::ComputeOrbitRelativeLocation(float AngleDegrees) const
{
    const float AngleRad = FMath::DegreesToRadians(AngleDegrees);
    return FVector(
        FMath::Cos(AngleRad) * OrbitRadius,
        FMath::Sin(AngleRad) * OrbitRadius,
        SourceHeightOffset);
}

void AOrbitAudioEmitter::OnConstruction(const FTransform& Transform)
{
    Super::OnConstruction(Transform);
    ApplyConfiguredMaterials();
    ApplyBeaconTransform(CurrentAngleDegrees);
    UpdateVisualIndicators();
}

void AOrbitAudioEmitter::BeginPlay()
{
    Super::BeginPlay();

    ApplyConfiguredMaterials();
    PopulateDefaultSoundPoolIfEmpty();
    ApplyBeaconTransform(CurrentAngleDegrees);
    UpdateVisualIndicators();

    if (IsValid(ToggleButton))
    {
        if (const auto* EventProp = FindFProperty<FMulticastDelegateProperty>(ToggleButton->GetClass(), TEXT("ButtonPressed")))
        {
            if (EventProp->SignatureFunction && EventProp->SignatureFunction->NumParms == 0)
            {
                FScriptDelegate Delegate;
                Delegate.BindUFunction(this, GET_FUNCTION_NAME_CHECKED(AOrbitAudioEmitter, ToggleOrbitActive));
                EventProp->AddDelegate(MoveTemp(Delegate), ToggleButton);
            }
        }
    }

    const UWorld* World = GetWorld();
    if (World && World->GetNetMode() != NM_DedicatedServer && !IsRunningDedicatedServer() && bIsActive)
    {
        EmitNextBeat();
    }
}

void AOrbitAudioEmitter::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);

    if (!bIsActive || DeltaSeconds <= SMALL_NUMBER)
    {
        return;
    }

    CurrentAngleDegrees = FMath::Fmod(CurrentAngleDegrees + AngularSpeedDegPerSec * DeltaSeconds, 360.0f);
    if (CurrentAngleDegrees < 0.0f)
    {
        CurrentAngleDegrees += 360.0f;
    }
    ApplyBeaconTransform(CurrentAngleDegrees);

    const UWorld* World = GetWorld();
    if (!World || World->GetNetMode() == NM_DedicatedServer || IsRunningDedicatedServer())
    {
        return;
    }

    BeatAccumulatorSeconds += DeltaSeconds;
    if (BeatAccumulatorSeconds >= BeatIntervalSeconds)
    {
        BeatAccumulatorSeconds = FMath::Fmod(BeatAccumulatorSeconds, BeatIntervalSeconds);
        EmitNextBeat();
    }
}

void AOrbitAudioEmitter::ToggleOrbitActive()
{
    SetOrbitActive(!bIsActive);
}

void AOrbitAudioEmitter::SetOrbitActive(bool bActive)
{
    if (HasAuthority())
    {
        bIsActive = bActive;
        OnRep_IsActive();
    }
}

void AOrbitAudioEmitter::OnRep_IsActive()
{
    UpdateVisualIndicators();
    if (!bIsActive && OrbitAudioComponent && OrbitAudioComponent->IsPlaying())
    {
        OrbitAudioComponent->Stop();
    }
}

void AOrbitAudioEmitter::ApplyConfiguredMaterials()
{
    const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
    if (!Settings)
    {
        return;
    }

    if (OrbitBeaconMesh && !Settings->OrbitBeaconMaterialAsset.IsNull())
    {
        if (UMaterialInterface* BeaconMat = Settings->OrbitBeaconMaterialAsset.LoadSynchronous())
        {
            OrbitBeaconMesh->SetMaterial(0, BeaconMat);
        }
    }

    if (CenterMarkerMesh && !Settings->OrbitCenterMarkerMaterialAsset.IsNull())
    {
        if (UMaterialInterface* CenterMat = Settings->OrbitCenterMarkerMaterialAsset.LoadSynchronous())
        {
            CenterMarkerMesh->SetMaterial(0, CenterMat);
        }
    }
}

void AOrbitAudioEmitter::ApplyBeaconTransform(float AngleDegrees)
{
    if (OrbitBeaconMesh)
    {
        OrbitBeaconMesh->SetRelativeLocation(ComputeOrbitRelativeLocation(AngleDegrees));
        OrbitBeaconMesh->SetRelativeRotation(FRotator(0.0, AngleDegrees + 90.0f, 0.0));
    }
}

void AOrbitAudioEmitter::UpdateVisualIndicators()
{
    if (OrbitBeaconLight)
    {
        OrbitBeaconLight->SetVisibility(bIsActive);
    }
    if (CenterLabel)
    {
        CenterLabel->SetText(bIsActive
            ? NSLOCTEXT("AcousticOrbitAudio", "CenterLabelActive", "Stereo Surround\r\nOrbit Active")
            : NSLOCTEXT("AcousticOrbitAudio", "CenterLabelPaused", "Stereo Surround\r\nPaused"));
    }
}

void AOrbitAudioEmitter::PopulateDefaultSoundPoolIfEmpty()
{
    if (!SoundPool.IsEmpty())
    {
        return;
    }

    const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
    if (!Settings)
    {
        return;
    }

    for (const TSoftObjectPtr<USoundBase>& SoundPtr : Settings->DefaultOrbitSoundAssets)
    {
        if (!SoundPtr.IsNull())
        {
            if (USoundBase* Wave = SoundPtr.LoadSynchronous())
            {
                SoundPool.Add(Wave);
            }
        }
    }
}

void AOrbitAudioEmitter::EmitNextBeat()
{
    UWorld* World = GetWorld();
    if (!World || !OrbitAudioComponent || SoundPool.IsEmpty())
    {
        return;
    }

    USoundBase* SelectedSound = SoundPool[NextSoundIndex % SoundPool.Num()].Get();
    ++NextSoundIndex;
    if (!IsValid(SelectedSound))
    {
        return;
    }

    OrbitAudioComponent->SetSound(SelectedSound);
    if (UAcousticAudioSubsystem* AcousticSubsystem = World->GetSubsystem<UAcousticAudioSubsystem>())
    {
        if (!OrbitAudioComponent->AttenuationSettings)
        {
            OrbitAudioComponent->SetAttenuationSettings(AcousticSubsystem->GetAcousticAttenuation());
        }
        AcousticSubsystem->RegisterSpatialAudioComponent(OrbitAudioComponent, BaseVolumeMultiplier);
    }
    else
    {
        OrbitAudioComponent->SetVolumeMultiplier(BaseVolumeMultiplier * UAcousticAudioSubsystem::GetGlobalVolumeMultiplier());
    }
    OrbitAudioComponent->Play(0.0f);
}
