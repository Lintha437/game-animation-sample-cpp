// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "SampleWaterPhysics.generated.h"

class AActor;
class APawn;
class UInputAction;

/** Snapshot describing whether an actor is submerged inside a UE5 water body or water physics volume. */
USTRUCT(BlueprintType)
struct GAMEANIMATIONSAMPLECPP_API FSampleWaterSubmersionState
{
    GENERATED_BODY()

    /** True when the actor's immersion reference point (capsule center/chest) lies beneath the water surface. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Water")
    bool bInWater = false;

    /** True when the actor's anatomical head/ear position lies beneath the water surface. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Water")
    bool bHeadSubmerged = false;

    /** True when water submersion was resolved from a UE5 AWaterBody actor. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Water")
    bool bFromWaterBody = false;

    /** World-space Z coordinate of the resolved water surface above/around the actor (cm). */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Water")
    float WaterSurfaceZ = 0.0f;

    /** Positive depth in centimeters below WaterSurfaceZ measured at the actor's immersion reference point. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Water")
    float ImmersionDepthCm = 0.0f;

    /** Positive depth in centimeters below WaterSurfaceZ measured at the actor's head/ear position. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Water")
    float HeadImmersionDepthCm = 0.0f;
};

/**
 * Shared water-submersion query and buoyancy kinematics helpers used across both the Mover
 * and CMC character locomotion pipelines.
 */
namespace SampleWaterPhysics
{
    /** Default downward terminal sinking velocity under passive water buoyancy (cm/s). */
    inline constexpr float PassiveSinkSpeedCmPerSec = -42.0f;

    /** Default upward swimming velocity when holding Spacebar / jump underwater (cm/s). */
    inline constexpr float UpwardFloatSpeedCmPerSec = 210.0f;

    /** Default horizontal swimming speed inside water (cm/s). */
    inline constexpr float SwimPlanarSpeedCmPerSec = 280.0f;

    /**
     * Evaluates whether a world-space point lies inside any UE5 AWaterBody or APhysicsVolume(bWaterVolume).
     *
     * @param World               World owning water actors and volumes.
     * @param Point               World-space location to test.
     * @param OutWaterSurfaceZ    Resolved water surface height (cm) when inside water.
     * @param OutImmersionDepthCm Depth below WaterSurfaceZ in centimeters (> 0 when submerged).
     * @param OutFromWaterBody    Set true if matched by a UE5 AWaterBody.
     * @return True when Point lies beneath an active water surface inside horizontal bounds.
     */
    GAMEANIMATIONSAMPLECPP_API bool EvaluatePointInWater(
        const UWorld& World,
        const FVector& Point,
        float& OutWaterSurfaceZ,
        float& OutImmersionDepthCm,
        bool& OutFromWaterBody);

    /**
     * Resolves torso/chest submersion and head submersion for an actor (Pawn) against UE5 AWaterBody actors
     * and water APhysicsVolumes.
     *
     * @param Actor    Actor whose capsule center and head position should be evaluated.
     * @param OutState Populated submersion and depth metrics.
     * @return True when the actor torso/center is submerged (`OutState.bInWater`).
     */
    GAMEANIMATIONSAMPLECPP_API bool QueryActorWaterSubmersion(
        const AActor& Actor,
        FSampleWaterSubmersionState& OutState);

    /**
     * Computes updated vertical velocity (cm/s) for a submerged character under fluid drag,
     * gentle negative buoyancy when idle, and smooth upward ascent while Spacebar/Jump is held.
     *
     * @param CurrentVelZ      Current vertical velocity in world Z (cm/s).
     * @param DeltaSeconds     Simulation time step duration (s).
     * @param ImmersionDepthCm Immersion depth below the water surface at capsule center (cm).
     * @param bJumpHeld        True while the player holds Jump/Spacebar to float upward.
     * @return Updated vertical velocity (cm/s).
     */
    GAMEANIMATIONSAMPLECPP_API float ComputeSubmergedVerticalVelocity(
        float CurrentVelZ,
        float DeltaSeconds,
        float ImmersionDepthCm,
        bool bJumpHeld);

    /**
     * Resolves whether the local player controlling Pawn is currently holding Jump/Spacebar,
     * checking Enhanced Input action state first and raw keyboard/gamepad fallback when unbound.
     *
     * @param Pawn       Controlled pawn whose input component and controller are inspected.
     * @param JumpAction Authored Enhanced Input jump action asset reference.
     * @return True when jump input is continuously held.
     */
    GAMEANIMATIONSAMPLECPP_API bool IsJumpInputHeld(
        const APawn& Pawn,
        const TSoftObjectPtr<UInputAction>& JumpAction);
}
