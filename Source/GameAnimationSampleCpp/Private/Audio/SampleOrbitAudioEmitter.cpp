#include "Audio/SampleOrbitAudioEmitter.h"

#include "Audio/SampleAcousticAudioSubsystem.h"
#include "Components/AudioComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "Net/UnrealNetwork.h"
#include "Sandbox/SampleSandboxFixtures.h"
#include "Sound/SoundBase.h"
#include "UObject/ConstructorHelpers.h"
#include "UObject/UnrealType.h"

ASampleOrbitAudioEmitter::ASampleOrbitAudioEmitter()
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
    CenterLabel->SetText(NSLOCTEXT("SampleOrbitAudio", "CenterLabel", "Stereo Surround\r\nStand Here"));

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

    static ConstructorHelpers::FObjectFinder<UMaterialInterface> BeaconMat(
        TEXT("/Game/Levels/LevelPrototyping/Materials/MI_Solid_Blue.MI_Solid_Blue"));
    if (BeaconMat.Succeeded())
    {
        OrbitBeaconMesh->SetMaterial(0, BeaconMat.Object);
    }

    static ConstructorHelpers::FObjectFinder<UMaterialInterface> CenterMat(
        TEXT("/Game/Levels/LevelPrototyping/Materials/MI_Transparent_Green.MI_Transparent_Green"));
    if (CenterMat.Succeeded())
    {
        CenterMarkerMesh->SetMaterial(0, CenterMat.Object);
    }
}

void ASampleOrbitAudioEmitter::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(ASampleOrbitAudioEmitter, bIsActive);
}

FVector ASampleOrbitAudioEmitter::ComputeOrbitRelativeLocation(float AngleDegrees) const
{
    const float AngleRad = FMath::DegreesToRadians(AngleDegrees);
    return FVector(
        FMath::Cos(AngleRad) * OrbitRadius,
        FMath::Sin(AngleRad) * OrbitRadius,
        SourceHeightOffset);
}

void ASampleOrbitAudioEmitter::OnConstruction(const FTransform& Transform)
{
    Super::OnConstruction(Transform);
    ApplyBeaconTransform(CurrentAngleDegrees);
    UpdateVisualIndicators();
}

void ASampleOrbitAudioEmitter::BeginPlay()
{
    Super::BeginPlay();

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
                Delegate.BindUFunction(this, GET_FUNCTION_NAME_CHECKED(ASampleOrbitAudioEmitter, ToggleOrbitActive));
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

void ASampleOrbitAudioEmitter::Tick(float DeltaSeconds)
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

void ASampleOrbitAudioEmitter::ToggleOrbitActive()
{
    SetOrbitActive(!bIsActive);
}

void ASampleOrbitAudioEmitter::SetOrbitActive(bool bActive)
{
    if (HasAuthority())
    {
        bIsActive = bActive;
        OnRep_IsActive();
    }
}

void ASampleOrbitAudioEmitter::OnRep_IsActive()
{
    UpdateVisualIndicators();
    if (!bIsActive && OrbitAudioComponent && OrbitAudioComponent->IsPlaying())
    {
        OrbitAudioComponent->Stop();
    }
}

void ASampleOrbitAudioEmitter::ApplyBeaconTransform(float AngleDegrees)
{
    if (OrbitBeaconMesh)
    {
        OrbitBeaconMesh->SetRelativeLocation(ComputeOrbitRelativeLocation(AngleDegrees));
        OrbitBeaconMesh->SetRelativeRotation(FRotator(0.0, AngleDegrees + 90.0f, 0.0));
    }
}

void ASampleOrbitAudioEmitter::UpdateVisualIndicators()
{
    if (OrbitBeaconLight)
    {
        OrbitBeaconLight->SetVisibility(bIsActive);
    }
    if (CenterLabel)
    {
        CenterLabel->SetText(bIsActive
            ? NSLOCTEXT("SampleOrbitAudio", "CenterLabelActive", "Stereo Surround\r\nOrbit Active")
            : NSLOCTEXT("SampleOrbitAudio", "CenterLabelPaused", "Stereo Surround\r\nPaused"));
    }
}

void ASampleOrbitAudioEmitter::PopulateDefaultSoundPoolIfEmpty()
{
    if (!SoundPool.IsEmpty())
    {
        return;
    }

    static const TCHAR* DefaultSoundPaths[] = {
        TEXT("/Game/Audio/Foley/SoundWaves/Sneaker/Concrete/Foley_fs_1p_sneaker_concrete_walk_01.Foley_fs_1p_sneaker_concrete_walk_01"),
        TEXT("/Game/Audio/Foley/SoundWaves/Sneaker/Concrete/Foley_fs_1p_sneaker_concrete_walk_04.Foley_fs_1p_sneaker_concrete_walk_04"),
        TEXT("/Game/Audio/Foley/SoundWaves/Sneaker/Concrete/Foley_fs_1p_sneaker_concrete_walk_07.Foley_fs_1p_sneaker_concrete_walk_07"),
        TEXT("/Game/Audio/Foley/SoundWaves/Sneaker/Concrete/Foley_fs_1p_sneaker_concrete_walk_10.Foley_fs_1p_sneaker_concrete_walk_10"),
        TEXT("/Game/Audio/Foley/SoundWaves/Sneaker/Concrete/Foley_fs_1p_sneaker_concrete_walk_13.Foley_fs_1p_sneaker_concrete_walk_13"),
        TEXT("/Game/Audio/Foley/SoundWaves/Sneaker/Concrete/Foley_fs_1p_sneaker_concrete_walk_16.Foley_fs_1p_sneaker_concrete_walk_16")
    };

    for (const TCHAR* Path : DefaultSoundPaths)
    {
        if (USoundBase* Wave = LoadObject<USoundBase>(nullptr, Path))
        {
            SoundPool.Add(Wave);
        }
    }
}

void ASampleOrbitAudioEmitter::EmitNextBeat()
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
    if (USampleAcousticAudioSubsystem* AcousticSubsystem = World->GetSubsystem<USampleAcousticAudioSubsystem>())
    {
        if (!OrbitAudioComponent->AttenuationSettings)
        {
            OrbitAudioComponent->SetAttenuationSettings(AcousticSubsystem->GetAcousticAttenuation());
        }
        AcousticSubsystem->RegisterSpatialAudioComponent(OrbitAudioComponent, BaseVolumeMultiplier);
    }
    OrbitAudioComponent->Play(0.0f);
}
