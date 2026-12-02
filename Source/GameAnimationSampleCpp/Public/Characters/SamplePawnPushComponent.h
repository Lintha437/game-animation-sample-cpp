#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Engine/NetSerialization.h"
#include "SamplePawnPushComponent.generated.h"

class APawn;
class UCapsuleComponent;
class UCharacterMovementComponent;
class UCharacterMoverComponent;

/**
 * Compact replicated push state synchronizing passive collision-driven locomotion to remote clients.
 */
USTRUCT(BlueprintType)
struct GAMEANIMATIONSAMPLECPP_API FSamplePawnPushMotionState
{
    GENERATED_BODY()

    /** Horizontal world direction in which this pawn is currently being pushed. */
    UPROPERTY()
    FVector_NetQuantizeNormal PushDirection{FVector::ForwardVector};

    /** True while an authoritative neighbor push is displacing this pawn. */
    UPROPERTY()
    bool bReceivingPush = false;

    /** Monotonic change counter ensuring repeated identical push directions still trigger replication. */
    UPROPERTY()
    uint8 Sequence = 0;
};

/**
 * Resolves mutual pushing, pushing resistance, and passive push locomotion state between colliding pawns.
 *
 * Authority evaluates capsule overlaps in PrePhysics tick to push neighbors and replicate passive-push state,
 * while locally controlled pawns also evaluate outgoing resistance so client prediction matches server caps.
 */
UCLASS(ClassGroup = (Gameplay), meta = (BlueprintSpawnableComponent))
class GAMEANIMATIONSAMPLECPP_API USamplePawnPushComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    /** Configures default pushing tuning, replication, and PrePhysics ticking. */
    USamplePawnPushComponent();

    /** Caches owner pawn and movement/collision components to avoid per-frame component scans. */
    virtual void BeginPlay() override;

    /** Registers replicated passive-push state properties. */
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

    /** Evaluates neighboring colliding pawns for push separation, resistance caps, and passive-push replication. */
    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
        FActorComponentTickFunction* ThisTickFunction) override;

    /** Applies a single authoritative contact-push step against nearby eligible pawns. Callable for deterministic tests. */
    void PushOverlappingPawns(float DeltaTime);

    /** @return Whether this pawn is actively pressing into at least one eligible blocking pawn. */
    UFUNCTION(BlueprintPure, Category = "Sample|Push")
    bool IsActivelyPushingPawn() const { return bActivelyPushing; }

    /** @return Active maximum horizontal speed limit (cm/s) while pushing, or FLT_MAX when unresisted. */
    UFUNCTION(BlueprintPure, Category = "Sample|Push")
    float GetPushingSpeedCap() const { return bActivelyPushing ? ActivePusherMaxSpeed : FLT_MAX; }

    /** @return Active maximum acceleration limit (cm/s^2) while pushing, or FLT_MAX when unresisted. */
    UFUNCTION(BlueprintPure, Category = "Sample|Push")
    float GetPushingAccelerationCap() const { return bActivelyPushing ? ActivePusherAcceleration : FLT_MAX; }

    /**
     * Checks whether this pawn is currently receiving an external collision push.
     * @param OutPushDirection Normalized 2D world direction of the incoming push when returning true.
     * @return True when an active or recently received push is driving this pawn.
     */
    UFUNCTION(BlueprintPure, Category = "Sample|Push")
    bool IsBeingPushed(FVector& OutPushDirection) const;

    /** @return True while this pawn is receiving an external collision push. */
    UFUNCTION(BlueprintPure, Category = "Sample|Push")
    bool HasIncomingPush() const
    {
        FVector UnusedDirection = FVector::ZeroVector;
        return IsBeingPushed(UnusedDirection);
    }

    /** Marks whether the owning character injected synthetic locomotion input purely for a passive push this tick. */
    void SetPassivePushInputActive(bool bActive) { bPassivePushInputActive = bActive; }

    /** @return True when current movement input originated from passive push synthesis rather than player/AI intent. */
    bool IsPassivePushInputActive() const { return bPassivePushInputActive; }

    /** Horizontal intent push speed applied when pressing against another blocking pawn (cm/s). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Sample|Push", meta = (ClampMin = "0.0"))
    float IntentPushSpeed = 120.0f;

    /** Maximum horizontal push velocity imparted to a pushed pawn (cm/s). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Sample|Push", meta = (ClampMin = "0.0"))
    float MaxPushSpeed = 128.0f;

    /** Base maximum horizontal movement speed (cm/s) permitted while actively pushing one blocking pawn. */
    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Sample|Push", meta = (ClampMin = "10.0"))
    float PusherResistanceMaxSpeed = 135.0f;

    /** Floor maximum movement speed (cm/s) so a pushing pawn can always advance slowly against multiple targets. */
    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Sample|Push", meta = (ClampMin = "10.0"))
    float PusherResistanceMinSpeed = 85.0f;

    /** Reduced acceleration limit (cm/s^2) applied while pushing so resistance feels physically heavy. */
    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Sample|Push", meta = (ClampMin = "10.0"))
    float PusherResistanceAcceleration = 360.0f;

    /** Grace window (s) preserving passive-push footwork between contact ticks or network updates. */
    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Sample|Push", meta = (ClampMin = "0.0"))
    float PushMotionHoldSeconds = 0.28f;

    /** Extra proximity skin beyond summed capsule radii so blocking sweeps trigger continuous pushing (cm). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Sample|Push", meta = (ClampMin = "0.0"))
    float ContactSkin = 14.0f;

    /** Proportional gain converting capsule penetration depth into outward separation speed (1/s). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Sample|Push", meta = (ClampMin = "0.0"))
    float OverlapGain = 10.0f;

    /** Maximum capsule radius assumed when bounding the neighbor overlap query (cm). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Sample|Push", meta = (ClampMin = "10.0"))
    float MaxNeighborRadius = 60.0f;

private:
    void EvaluatePawnPush(float DeltaTime, bool bApplyToNeighbors);
    void RefreshOwnerCache() const;
    void NotifyIncomingPush(const FVector& PushDirection, double WorldTime);
    void UpdateReplicatedPushState(APawn& OwnerPawn, double WorldTime);
    static bool IsPawnEligibleForPush(const APawn& Candidate, const UCapsuleComponent*& OutCapsule,
        const USamplePawnPushComponent* CandidatePush = nullptr);
    static bool ArePawnsIgnoringEachOther(const APawn& A, const UCapsuleComponent& CapsuleA,
        const APawn& B, const UCapsuleComponent& CapsuleB);
    static FVector ResolvePawnVelocity2D(const APawn& Pawn, const USamplePawnPushComponent* PushComp = nullptr);
    static FVector ResolvePawnInputDirection2D(const APawn& Pawn, const USamplePawnPushComponent* PushComp = nullptr);
    static void ApplyHorizontalPushVelocity(APawn& Target, const FVector& PushDirection, double DesiredSpeed,
        USamplePawnPushComponent* TargetPush = nullptr);

    /** Authoritative passive-push direction replicated for autonomous and simulated proxy footwork. */
    UPROPERTY(Replicated)
    FSamplePawnPushMotionState ReplicatedPushMotion;

    mutable TWeakObjectPtr<APawn> CachedOwnerPawn;
    mutable TWeakObjectPtr<UCapsuleComponent> CachedCapsule;
    mutable TWeakObjectPtr<UCharacterMovementComponent> CachedCmc;
    mutable TWeakObjectPtr<UCharacterMoverComponent> CachedMover;
    mutable bool bOwnerCacheInitialized = false;

    bool bActivelyPushing = false;
    float ActivePusherMaxSpeed = FLT_MAX;
    float ActivePusherAcceleration = FLT_MAX;
    double LastIncomingPushTime = -100.0;
    FVector LastIncomingPushDir = FVector::ZeroVector;
    bool bPassivePushInputActive = false;
};
