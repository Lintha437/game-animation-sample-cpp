// Copyright Epic Games, Inc. All Rights Reserved.

#include "AcousticObstructionController.h"

#include "AcousticAudioSubsystem.h"
#include "AcousticAudioTypes.h"
#include "AcousticSurfaceBeacon.h"
#include "Components/AudioComponent.h"
#include "Components/BoxComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "Net/UnrealNetwork.h"
#include "UObject/ConstructorHelpers.h"
#include "UObject/UnrealType.h"

AAcousticObstructionController::AAcousticObstructionController()
{
    PrimaryActorTick.bCanEverTick = true;
    bReplicates = true;
    bAlwaysRelevant = true;

    SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
    SetRootComponent(SceneRoot);

    ConsolePedestalMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ConsolePedestalMesh"));
    ConsolePedestalMesh->SetupAttachment(SceneRoot);
    ConsolePedestalMesh->SetRelativeLocation(FVector(0.0, 0.0, 48.0));
    ConsolePedestalMesh->SetRelativeScale3D(FVector(0.55, 0.72, 0.96));
    ConsolePedestalMesh->SetCollisionProfileName(TEXT("BlockAll"));

    ModeIndicatorMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ModeIndicatorMesh"));
    ModeIndicatorMesh->SetupAttachment(SceneRoot);
    ModeIndicatorMesh->SetRelativeLocation(FVector(0.0, 0.0, 118.0));
    ModeIndicatorMesh->SetRelativeScale3D(FVector(0.32, 0.32, 0.32));
    ModeIndicatorMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

    static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeMesh(TEXT("/Engine/BasicShapes/Cube.Cube"));
    if (CubeMesh.Succeeded())
    {
        ConsolePedestalMesh->SetStaticMesh(CubeMesh.Object);
    }

    static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereMesh(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
    if (SphereMesh.Succeeded())
    {
        ModeIndicatorMesh->SetStaticMesh(SphereMesh.Object);
    }

    ModeIndicatorLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("ModeIndicatorLight"));
    ModeIndicatorLight->SetupAttachment(SceneRoot);
    ModeIndicatorLight->SetRelativeLocation(FVector(0.0, 0.0, 150.0));
    ModeIndicatorLight->SetIntensityUnits(ELightUnits::Lumens);
    ModeIndicatorLight->SetIntensity(950.0f);
    ModeIndicatorLight->SetAttenuationRadius(520.0f);
    ModeIndicatorLight->SetLightColor(FColor(95, 240, 130));
    ModeIndicatorLight->SetCastShadows(false);

    StatusText = CreateDefaultSubobject<UTextRenderComponent>(TEXT("StatusText"));
    StatusText->SetupAttachment(SceneRoot);
    StatusText->SetRelativeLocation(FVector(0.0, 0.0, 215.0));
    StatusText->SetHorizontalAlignment(EHorizTextAligment::EHTA_Center);
    StatusText->SetVerticalAlignment(EVerticalTextAligment::EVRTA_TextCenter);
    StatusText->SetWorldSize(22.0f);
    StatusText->SetTextRenderColor(FColor(225, 255, 235));

    InteractionTrigger = CreateDefaultSubobject<UBoxComponent>(TEXT("InteractionTrigger"));
    InteractionTrigger->SetupAttachment(SceneRoot);
    InteractionTrigger->SetRelativeLocation(FVector(0.0, 0.0, 95.0));
    InteractionTrigger->SetBoxExtent(FVector(165.0, 165.0, 115.0));
    InteractionTrigger->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    InteractionTrigger->SetCollisionResponseToAllChannels(ECR_Ignore);
    InteractionTrigger->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
}

void AAcousticObstructionController::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(AAcousticObstructionController, ObstructionMode);
}

void AAcousticObstructionController::OnConstruction(const FTransform& Transform)
{
    Super::OnConstruction(Transform);
    ApplyObstructionModeState();
}

#if WITH_EDITOR
void AAcousticObstructionController::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
    Super::PostEditChangeProperty(PropertyChangedEvent);
    ApplyObstructionModeState();
}
#endif

void AAcousticObstructionController::BeginPlay()
{
    Super::BeginPlay();
    ApplyObstructionModeState();

    if (IsValid(TriggerButtonActor))
    {
        if (FMulticastDelegateProperty* DelegateProp = FindFProperty<FMulticastDelegateProperty>(
                TriggerButtonActor->GetClass(), TEXT("ButtonPressed")))
        {
            FScriptDelegate ScriptDelegate;
            ScriptDelegate.BindUFunction(this, GET_FUNCTION_NAME_CHECKED(AAcousticObstructionController, HandleButtonPressed));
            DelegateProp->AddDelegate(ScriptDelegate, TriggerButtonActor);
        }
    }

    RefreshTelemetryDisplay();
}

void AAcousticObstructionController::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);

    const UWorld* World = GetWorld();
    if (!World)
    {
        return;
    }

    if (APlayerController* LocalPC = World->GetFirstPlayerController())
    {
        if (LocalPC->IsLocalController())
        {
            if (APawn* LocalPawn = LocalPC->GetPawn())
            {
                const bool bOverlappingTrigger = IsValid(InteractionTrigger) && InteractionTrigger->IsOverlappingActor(LocalPawn);
                const bool bWithinRadius = FVector::Dist(LocalPawn->GetActorLocation(), GetActorLocation()) <= InteractionRadiusCm;
                if ((bOverlappingTrigger || bWithinRadius) && LocalPC->WasInputKeyJustPressed(EKeys::E))
                {
                    const double Now = World->GetTimeSeconds();
                    if ((Now - LastInteractionWorldTime) >= 0.25)
                    {
                        LastInteractionWorldTime = Now;
                        CycleObstructionMode();
                    }
                }
            }
        }
    }

    const double Now = World->GetTimeSeconds();
    if ((Now - LastTelemetryUpdateTime) >= 0.15)
    {
        LastTelemetryUpdateTime = Now;
        RefreshTelemetryDisplay();
    }
}

void AAcousticObstructionController::CycleObstructionMode()
{
    const uint8 NextIndex = (static_cast<uint8>(ObstructionMode) + 1) % 3;
    SetObstructionMode(static_cast<EAcousticObstructionMode>(NextIndex));
}

void AAcousticObstructionController::SetObstructionMode(EAcousticObstructionMode NewMode)
{
    if (!HasAuthority())
    {
        ServerSetObstructionMode(NewMode);
        return;
    }

    if (ObstructionMode != NewMode)
    {
        ObstructionMode = NewMode;
    }
    ApplyObstructionModeState();
    RefreshTelemetryDisplay();
}

void AAcousticObstructionController::ServerSetObstructionMode_Implementation(EAcousticObstructionMode NewMode)
{
    SetObstructionMode(NewMode);
}

void AAcousticObstructionController::OnRep_ObstructionMode()
{
    ApplyObstructionModeState();
    RefreshTelemetryDisplay();
}

void AAcousticObstructionController::HandleButtonPressed()
{
    if (HasAuthority())
    {
        CycleObstructionMode();
    }
}

void AAcousticObstructionController::ApplyObstructionModeState()
{
    const bool bEnablePartial = (ObstructionMode == EAcousticObstructionMode::PartialObstacle);
    const bool bEnableFull = (ObstructionMode == EAcousticObstructionMode::FullObstacle);

    SetBarrierActorActive(PartialObstacleActor, bEnablePartial);
    SetBarrierActorActive(FullObstacleActor, bEnableFull);

    FColor IndicatorColor(95, 240, 130);
    if (ObstructionMode == EAcousticObstructionMode::PartialObstacle)
    {
        IndicatorColor = FColor(255, 195, 70);
    }
    else if (ObstructionMode == EAcousticObstructionMode::FullObstacle)
    {
        IndicatorColor = FColor(255, 85, 85);
    }

    if (IsValid(ModeIndicatorLight))
    {
        ModeIndicatorLight->SetLightColor(IndicatorColor);
    }
    if (IsValid(StatusText))
    {
        StatusText->SetTextRenderColor(IndicatorColor);
    }
}

void AAcousticObstructionController::RefreshTelemetryDisplay()
{
    if (!IsValid(StatusText))
    {
        return;
    }

    FString ModeLabel = TEXT("1/3 UNOBSTRUCTED (Clear LOS)");
    if (ObstructionMode == EAcousticObstructionMode::PartialObstacle)
    {
        ModeLabel = TEXT("2/3 PARTIAL OBSTACLE (Air Path Open)");
    }
    else if (ObstructionMode == EAcousticObstructionMode::FullObstacle)
    {
        ModeLabel = TEXT("3/3 FULL OBSTACLE (Sealed Room)");
    }

    FString TelemetryLine = TEXT("Press [E] or Step On Switch");
    const UWorld* World = GetWorld();
    if (World && IsValid(TargetClockBeacon))
    {
        FVector EvalEarLoc = GetActorLocation() + FVector(0.0, 0.0, 150.0);
        TArray<const AActor*> IgnoredActors;
        IgnoredActors.Add(this);
        IgnoredActors.Add(TargetClockBeacon);

        if (const APlayerController* LocalPC = World->GetFirstPlayerController())
        {
            if (const APawn* ListenerPawn = LocalPC->GetPawn())
            {
                EvalEarLoc = UAcousticAudioSubsystem::ResolvePawnHeadLocation(*ListenerPawn);
                IgnoredActors.Add(ListenerPawn);
            }
        }

        FAcousticEnvironmentState EnvState;
        if (const UAcousticAudioSubsystem* Subsystem = World->GetSubsystem<UAcousticAudioSubsystem>())
        {
            EnvState = Subsystem->GetCurrentEnvironmentState();
        }

        const UAudioComponent* BeaconAudio = TargetClockBeacon->FindComponentByClass<UAudioComponent>();
        const FVector SourceLoc = IsValid(BeaconAudio) ? BeaconAudio->GetComponentLocation() : TargetClockBeacon->GetActorLocation();
        const FAcousticSourcePathResult PathResult = UAcousticAudioSubsystem::EvaluateSourceAcousticPath(
            *World,
            SourceLoc,
            EvalEarLoc,
            EnvState,
            IgnoredActors,
            TargetClockBeacon->SourceVolumeMultiplier,
            EnvState.bListenerSubmerged);

        TelemetryLine = FString::Printf(
            TEXT("Gain %.2f | LPF %.0f Hz | %s\r\nPress [E] to Switch Mode"),
            PathResult.TransmissionGain,
            PathResult.LowPassCutoffHz,
            PathResult.bHasOpenAirPath ? TEXT("Open Air Path") : TEXT("Blocked (Solid Only)"));
    }

    StatusText->SetText(FText::FromString(FString::Printf(TEXT("%s\r\n%s"), *ModeLabel, *TelemetryLine)));
}

void AAcousticObstructionController::SetBarrierActorActive(AActor* Barrier, bool bActive)
{
    if (!IsValid(Barrier))
    {
        return;
    }

    Barrier->SetActorHiddenInGame(!bActive);
    Barrier->SetActorEnableCollision(bActive);

    TInlineComponentArray<UPrimitiveComponent*> PrimComponents;
    Barrier->GetComponents<UPrimitiveComponent>(PrimComponents);
    for (UPrimitiveComponent* Prim : PrimComponents)
    {
        if (Prim)
        {
            Prim->SetVisibility(bActive, true);
            Prim->SetCollisionEnabled(bActive ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision);
        }
    }
}
