// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AcousticObstructionController.generated.h"

class AAcousticSurfaceBeacon;
class UBoxComponent;
class UPointLightComponent;
class USceneComponent;
class UStaticMeshComponent;
class UTextRenderComponent;

/**
 * Interactive acoustic barrier presets cycled inside the Acoustic Path Tracing obstruction test chamber.
 */
UENUM(BlueprintType)
enum class EAcousticObstructionMode : uint8
{
    /** Direct line-of-sight with zero intermediate acoustic barriers. */
    Unobstructed UMETA(DisplayName = "Unobstructed"),
    /** Center baffle blocking direct line-of-sight while leaving lateral/overhead open-air detour paths. */
    PartialObstacle UMETA(DisplayName = "Partial Obstacle (Open Air Path)"),
    /** Full floor-to-ceiling sealed wall eliminating all air propagation paths. */
    FullObstacle UMETA(DisplayName = "Full Obstacle (Sealed)")
};

/**
 * Interactive console controller that toggles between Unobstructed, PartialObstacle, and FullObstacle
 * barriers between a ticking acoustic clock beacon and the player listener, displaying live path attenuation
 * telemetry and accepting both `E` key proximity input and optional floor-button activation.
 */
UCLASS(Blueprintable)
class ACOUSTICPATHTRACING_API AAcousticObstructionController : public AActor
{
    GENERATED_BODY()

public:
    /** Constructs the console pedestal, status indicator, proximity box, and telemetry text components. */
    AAcousticObstructionController();

    /** Currently active obstruction configuration for the paired test chamber. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, ReplicatedUsing = OnRep_ObstructionMode, Category = "Acoustic Obstruction")
    EAcousticObstructionMode ObstructionMode = EAcousticObstructionMode::Unobstructed;

    /** Partial baffle actor enabled exclusively in PartialObstacle mode (leaves side/top air gaps open). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic Obstruction")
    TObjectPtr<AActor> PartialObstacleActor = nullptr;

    /** Sealed floor-to-ceiling wall actor enabled exclusively in FullObstacle mode. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic Obstruction")
    TObjectPtr<AActor> FullObstacleActor = nullptr;

    /** Optional interactive floor button actor exposing a zero-parameter ButtonPressed multicast delegate. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic Obstruction")
    TObjectPtr<AActor> TriggerButtonActor = nullptr;

    /** Paired ticking clock acoustic source measured by the live status telemetry readout. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic Obstruction")
    TObjectPtr<AAcousticSurfaceBeacon> TargetClockBeacon = nullptr;

    /** Maximum distance (cm) within which pressing the E interact key triggers a mode cycle. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic Obstruction", meta = (ClampMin = "100.0"))
    float InteractionRadiusCm = 340.0f;

    /** Advances ObstructionMode through Unobstructed -> PartialObstacle -> FullObstacle -> Unobstructed. */
    UFUNCTION(BlueprintCallable, Category = "Acoustic Obstruction")
    void CycleObstructionMode();

    /**
     * Applies a specific obstruction preset cleanly on authority or forwards a server RPC from a client.
     *
     * @param NewMode Target obstruction configuration.
     */
    UFUNCTION(BlueprintCallable, Category = "Acoustic Obstruction")
    void SetObstructionMode(EAcousticObstructionMode NewMode);

    /** @return Currently active obstruction mode. */
    UFUNCTION(BlueprintPure, Category = "Acoustic Obstruction")
    EAcousticObstructionMode GetObstructionMode() const { return ObstructionMode; }

    /** Registers replicated properties. */
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

    /** Polls local `E` key proximity interaction and updates live path-tracing telemetry readout. */
    virtual void Tick(float DeltaSeconds) override;

#if WITH_EDITOR
    /** Synchronizes barrier visibility and collision immediately when edited in the Unreal Editor viewport. */
    virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

protected:
    /** Applies initial barrier visibility/collision and binds any linked TriggerButtonActor delegate. */
    virtual void BeginPlay() override;

    /** Applies barrier states upon world load and construction. */
    virtual void OnConstruction(const FTransform& Transform) override;

private:
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components", meta = (AllowPrivateAccess = "true"))
    TObjectPtr<USceneComponent> SceneRoot = nullptr;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components", meta = (AllowPrivateAccess = "true"))
    TObjectPtr<UStaticMeshComponent> ConsolePedestalMesh = nullptr;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components", meta = (AllowPrivateAccess = "true"))
    TObjectPtr<UStaticMeshComponent> ModeIndicatorMesh = nullptr;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components", meta = (AllowPrivateAccess = "true"))
    TObjectPtr<UPointLightComponent> ModeIndicatorLight = nullptr;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components", meta = (AllowPrivateAccess = "true"))
    TObjectPtr<UTextRenderComponent> StatusText = nullptr;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components", meta = (AllowPrivateAccess = "true"))
    TObjectPtr<UBoxComponent> InteractionTrigger = nullptr;

    UFUNCTION(Server, Reliable)
    void ServerSetObstructionMode(EAcousticObstructionMode NewMode);

    UFUNCTION()
    void OnRep_ObstructionMode();

    UFUNCTION()
    void HandleButtonPressed();

    void ApplyObstructionModeState();
    void RefreshTelemetryDisplay();
    static void SetBarrierActorActive(AActor* Barrier, bool bActive);

    double LastInteractionWorldTime = -10.0;
    double LastTelemetryUpdateTime = -10.0;
};
