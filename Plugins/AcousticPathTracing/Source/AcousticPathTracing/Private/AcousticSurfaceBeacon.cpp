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

    ClockFaceMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ClockFaceMesh"));
    ClockFaceMesh->SetupAttachment(SceneRoot);
    ClockFaceMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    ClockFaceMesh->SetRelativeLocation(FVector(0.0, 0.0, 120.0));
    ClockFaceMesh->SetRelativeRotation(FRotator(90.0, 0.0, 0.0));
    ClockFaceMesh->SetRelativeScale3D(FVector(1.05, 1.05, 0.08));
    if (CylinderMesh.Succeeded())
    {
        ClockFaceMesh->SetStaticMesh(CylinderMesh.Object);
    }

    ClockMinuteHandMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ClockMinuteHandMesh"));
    ClockMinuteHandMesh->SetupAttachment(SceneRoot);
    ClockMinuteHandMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    ClockMinuteHandMesh->SetRelativeLocation(FVector(8.0, 0.0, 120.0));
    ClockMinuteHandMesh->SetRelativeScale3D(FVector(0.04, 0.05, 0.34));

    ClockSecondHandMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ClockSecondHandMesh"));
    ClockSecondHandMesh->SetupAttachment(SceneRoot);
    ClockSecondHandMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    ClockSecondHandMesh->SetRelativeLocation(FVector(10.0, 0.0, 120.0));
    ClockSecondHandMesh->SetRelativeScale3D(FVector(0.03, 0.03, 0.44));

    static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeMesh(TEXT("/Engine/BasicShapes/Cube.Cube"));
    if (CubeMesh.Succeeded())
    {
        ClockMinuteHandMesh->SetStaticMesh(CubeMesh.Object);
        ClockSecondHandMesh->SetStaticMesh(CubeMesh.Object);
    }

    UpdateVisualIndicators();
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
    if (VisualStyle == EAcousticBeaconVisualStyle::WaterBuoy)
    {
        if (BuoyRingMesh && BobAmplitudeCm > 0.0f && BobFrequencyHz > 0.0f)
        {
            const float OffsetZ = FMath::Sin(ElapsedBobTime * BobFrequencyHz * TWO_PI) * BobAmplitudeCm;
            BuoyRingMesh->SetRelativeLocation(FVector(0.0, 0.0, 4.0 + OffsetZ));
        }
    }
    else if (bIsActive && ClockSecondHandMesh && ClockMinuteHandMesh)
    {
        const int32 TickStep = FMath::FloorToInt(ElapsedBobTime);
        if (TickStep != LastClockTickStep)
        {
            LastClockTickStep = TickStep;
            const float SecondAngleDeg = static_cast<float>(TickStep % 60) * 6.0f;
            const float MinuteAngleDeg = static_cast<float>(TickStep) * 0.1f;
            ClockSecondHandMesh->SetRelativeRotation(FRotator(0.0, 0.0, -SecondAngleDeg));
            ClockMinuteHandMesh->SetRelativeRotation(FRotator(0.0, 0.0, -MinuteAngleDeg));
        }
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
    const bool bIsClock = VisualStyle == EAcousticBeaconVisualStyle::TickingClock;

    if (BuoyRingMesh)
    {
        BuoyRingMesh->SetVisibility(!bIsClock);
    }
    if (SpeakerDomeMesh)
    {
        SpeakerDomeMesh->SetVisibility(!bIsClock);
    }
    if (ClockFaceMesh)
    {
        ClockFaceMesh->SetVisibility(bIsClock);
    }
    if (ClockMinuteHandMesh)
    {
        ClockMinuteHandMesh->SetVisibility(bIsClock);
    }
    if (ClockSecondHandMesh)
    {
        ClockSecondHandMesh->SetVisibility(bIsClock);
    }

    if (BeaconAudioComponent)
    {
        BeaconAudioComponent->AttachToComponent(
            bIsClock ? static_cast<USceneComponent*>(SceneRoot) : static_cast<USceneComponent*>(BuoyRingMesh),
            FAttachmentTransformRules::KeepRelativeTransform);
        BeaconAudioComponent->SetRelativeLocation(bIsClock ? FVector(16.0, 0.0, 120.0) : FVector(0.0, 0.0, 260.0));
    }

    if (BeaconLight)
    {
        BeaconLight->SetVisibility(bIsActive);
        BeaconLight->SetLightColor(bIsClock ? FColor(255, 225, 160) : FColor(255, 175, 70));
        BeaconLight->SetRelativeLocation(bIsClock ? FVector(45.0, 0.0, 155.0) : FVector(0.0, 0.0, 340.0));
    }
    if (BeaconLabel)
    {
        BeaconLabel->SetRelativeLocation(bIsClock ? FVector(16.0, 0.0, 200.0) : FVector(0.0, 0.0, 88.0));
        BeaconLabel->SetText(!LabelText.IsEmpty()
            ? LabelText
            : (bIsClock
                ? NSLOCTEXT("AcousticSurfaceBeacon", "DefaultClockLabel", "Ticking Clock\r\nAudio Source")
                : NSLOCTEXT("AcousticSurfaceBeacon", "DefaultLabel", "Water Surface\r\nClock Beacon")));
    }
}
