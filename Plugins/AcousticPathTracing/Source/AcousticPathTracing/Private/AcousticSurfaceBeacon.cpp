#include "AcousticSurfaceBeacon.h"

#include "AcousticAudioSettings.h"
#include "AcousticAudioSubsystem.h"
#include "Components/AudioComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Net/UnrealNetwork.h"
#include "Sound/SoundBase.h"
#include "UObject/ConstructorHelpers.h"
#include "UObject/UnrealType.h"

AAcousticSurfaceBeacon::AAcousticSurfaceBeacon()
{
    PrimaryActorTick.bCanEverTick = true;
    bReplicates = true;
    bAlwaysRelevant = true;

    LabelText = NSLOCTEXT("AcousticSurfaceBeacon", "DefaultLabel", "Water Surface\r\nAudio Beacon");

    SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
    SetRootComponent(SceneRoot);

    BuoyRingMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("BuoyRingMesh"));
    BuoyRingMesh->SetupAttachment(SceneRoot);
    BuoyRingMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    BuoyRingMesh->SetRelativeLocation(FVector(0.0, 0.0, 4.0));
    BuoyRingMesh->SetRelativeScale3D(FVector(1.05, 1.05, 0.14));

    SpeakerDomeMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("SpeakerDomeMesh"));
    SpeakerDomeMesh->SetupAttachment(BuoyRingMesh);
    SpeakerDomeMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    SpeakerDomeMesh->SetRelativeLocation(FVector(0.0, 0.0, 200.0));
    SpeakerDomeMesh->SetRelativeScale3D(FVector(0.45, 0.45, 3.2));

    BeaconLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("BeaconLight"));
    BeaconLight->SetupAttachment(BuoyRingMesh);
    BeaconLight->SetRelativeLocation(FVector(0.0, 0.0, 340.0));
    BeaconLight->SetLightColor(FColor(255, 175, 70));
    BeaconLight->SetIntensity(1200.0f);
    BeaconLight->SetIntensityUnits(ELightUnits::Lumens);
    BeaconLight->SetAttenuationRadius(750.0f);
    BeaconLight->SetCastShadows(false);

    BeaconLabel = CreateDefaultSubobject<UTextRenderComponent>(TEXT("BeaconLabel"));
    BeaconLabel->SetupAttachment(SceneRoot);
    BeaconLabel->SetRelativeLocation(FVector(0.0, 0.0, 88.0));
    BeaconLabel->SetHorizontalAlignment(EHorizTextAligment::EHTA_Center);
    BeaconLabel->SetVerticalAlignment(EVerticalTextAligment::EVRTA_TextCenter);
    BeaconLabel->SetWorldSize(24.0f);
    BeaconLabel->SetTextRenderColor(FColor(255, 205, 110));
    BeaconLabel->SetText(LabelText);

    BeaconAudioComponent = CreateDefaultSubobject<UAudioComponent>(TEXT("BeaconAudioComponent"));
    BeaconAudioComponent->SetupAttachment(BuoyRingMesh);
    BeaconAudioComponent->SetRelativeLocation(FVector(0.0, 0.0, 260.0));
    BeaconAudioComponent->bAutoActivate = false;
    BeaconAudioComponent->bAllowSpatialization = true;
    BeaconAudioComponent->bIsUISound = false;
    BeaconAudioComponent->SetVolumeMultiplier(SourceVolumeMultiplier);

    static ConstructorHelpers::FObjectFinder<UStaticMesh> CylinderMesh(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
    if (CylinderMesh.Succeeded())
    {
        BuoyRingMesh->SetStaticMesh(CylinderMesh.Object);
    }

    static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereMesh(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
    if (SphereMesh.Succeeded())
    {
        SpeakerDomeMesh->SetStaticMesh(SphereMesh.Object);
    }
}

void AAcousticSurfaceBeacon::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(AAcousticSurfaceBeacon, bIsActive);
}

void AAcousticSurfaceBeacon::OnConstruction(const FTransform& Transform)
{
    Super::OnConstruction(Transform);
    UpdateVisualIndicators();
}

void AAcousticSurfaceBeacon::BeginPlay()
{
    Super::BeginPlay();
    UpdateVisualIndicators();

    if (IsValid(ToggleButton))
    {
        if (const auto* EventProp = FindFProperty<FMulticastDelegateProperty>(ToggleButton->GetClass(), TEXT("ButtonPressed")))
        {
            if (EventProp->SignatureFunction && EventProp->SignatureFunction->NumParms == 0)
            {
                FScriptDelegate Delegate;
                Delegate.BindUFunction(this, GET_FUNCTION_NAME_CHECKED(AAcousticSurfaceBeacon, ToggleBeaconActive));
                EventProp->AddDelegate(MoveTemp(Delegate), ToggleButton);
            }
        }
    }

    const UWorld* World = GetWorld();
    if (World && World->GetNetMode() != NM_DedicatedServer && !IsRunningDedicatedServer() && bIsActive)
    {
        StartBeaconPlayback();
    }
}

void AAcousticSurfaceBeacon::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);

    if (DeltaSeconds <= SMALL_NUMBER)
    {
        return;
    }

    ElapsedBobTime += DeltaSeconds;
    if (BuoyRingMesh && BobAmplitudeCm > 0.0f && BobFrequencyHz > 0.0f)
    {
        const float OffsetZ = FMath::Sin(ElapsedBobTime * BobFrequencyHz * TWO_PI) * BobAmplitudeCm;
        BuoyRingMesh->SetRelativeLocation(FVector(0.0, 0.0, 4.0 + OffsetZ));
    }

    const UWorld* World = GetWorld();
    if (!bIsActive || !World || World->GetNetMode() == NM_DedicatedServer || IsRunningDedicatedServer())
    {
        return;
    }

    if (BeaconAudioComponent && !BeaconAudioComponent->IsPlaying())
    {
        RepeatAccumulatorSeconds += DeltaSeconds;
        if (RepeatAccumulatorSeconds >= RepeatIntervalSeconds)
        {
            RepeatAccumulatorSeconds = 0.0f;
            StartBeaconPlayback();
        }
    }
}

void AAcousticSurfaceBeacon::ToggleBeaconActive()
{
    SetBeaconActive(!bIsActive);
}

void AAcousticSurfaceBeacon::SetBeaconActive(bool bActive)
{
    if (HasAuthority())
    {
        bIsActive = bActive;
        OnRep_IsActive();
    }
}

void AAcousticSurfaceBeacon::OnRep_IsActive()
{
    UpdateVisualIndicators();
    if (!bIsActive && BeaconAudioComponent && BeaconAudioComponent->IsPlaying())
    {
        BeaconAudioComponent->Stop();
    }
    else if (bIsActive && BeaconAudioComponent && !BeaconAudioComponent->IsPlaying())
    {
        const UWorld* World = GetWorld();
        if (World && World->GetNetMode() != NM_DedicatedServer && !IsRunningDedicatedServer())
        {
            StartBeaconPlayback();
        }
    }
}

void AAcousticSurfaceBeacon::StartBeaconPlayback()
{
    UWorld* World = GetWorld();
    if (!World || !BeaconAudioComponent)
    {
        return;
    }

    USoundBase* SoundObj = !BeaconSoundAsset.IsNull() ? BeaconSoundAsset.LoadSynchronous() : nullptr;
    if (!SoundObj)
    {
        const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
        if (Settings && !Settings->DefaultOrbitSoundAssets.IsEmpty() && !Settings->DefaultOrbitSoundAssets[0].IsNull())
        {
            SoundObj = Settings->DefaultOrbitSoundAssets[0].LoadSynchronous();
        }
    }
    if (!IsValid(SoundObj))
    {
        return;
    }

    BeaconAudioComponent->SetSound(SoundObj);
    BeaconAudioComponent->SetVolumeMultiplier(SourceVolumeMultiplier * UAcousticAudioSubsystem::GetGlobalVolumeMultiplier());
    if (UAcousticAudioSubsystem* AcousticSubsystem = World->GetSubsystem<UAcousticAudioSubsystem>())
    {
        if (!BeaconAudioComponent->AttenuationSettings)
        {
            BeaconAudioComponent->SetAttenuationSettings(AcousticSubsystem->GetAcousticAttenuation());
        }
        AcousticSubsystem->RegisterSpatialAudioComponent(BeaconAudioComponent, SourceVolumeMultiplier);
    }
    BeaconAudioComponent->Play(0.0f);
}

void AAcousticSurfaceBeacon::UpdateVisualIndicators()
{
    if (BeaconLight)
    {
        BeaconLight->SetVisibility(bIsActive);
    }
    if (BeaconLabel)
    {
        BeaconLabel->SetText(LabelText.IsEmpty()
            ? NSLOCTEXT("AcousticSurfaceBeacon", "DefaultLabel", "Water Surface\r\nAudio Beacon")
            : LabelText);
    }
}
