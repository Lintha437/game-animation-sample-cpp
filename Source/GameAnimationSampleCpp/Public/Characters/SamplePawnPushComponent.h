#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "SamplePawnPushComponent.generated.h"

class APawn;
class UCapsuleComponent;

/**
 * Resolves mutual pushing between colliding players and NPCs across CMC and Mover pawns.
 *
 * Runs authoritatively on the server (or standalone host) during PrePhysics tick to keep
 * pawn-to-pawn separation and shove momentum synchronized without client prediction conflicts.
 */
UCLASS(ClassGroup = (Gameplay), meta = (BlueprintSpawnableComponent))
class GAMEANIMATIONSAMPLECPP_API USamplePawnPushComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    /** Configures default pushing tuning and PrePhysics authoritative ticking. */
    USamplePawnPushComponent();

    /** Evaluates neighboring colliding pawns and applies mutual separation and push velocity. */
    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
        FActorComponentTickFunction* ThisTickFunction) override;

    /** Applies a single contact-push step against nearby eligible pawns. Callable for deterministic tests. */
    void PushOverlappingPawns(float DeltaTime);

    /** Horizontal intent push speed applied when pressing against another blocking pawn (cm/s). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Sample|Push", meta = (ClampMin = "0.0"))
    float IntentPushSpeed = 240.0f;

    /** Maximum horizontal push velocity imparted to a pushed pawn (cm/s). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Sample|Push", meta = (ClampMin = "0.0"))
    float MaxPushSpeed = 260.0f;

    /** Extra proximity skin beyond summed capsule radii so blocking sweeps trigger continuous pushing (cm). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Sample|Push", meta = (ClampMin = "0.0"))
    float ContactSkin = 10.0f;

    /** Proportional gain converting capsule penetration depth into outward separation speed (1/s). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Sample|Push", meta = (ClampMin = "0.0"))
    float OverlapGain = 10.0f;

    /** Maximum capsule radius assumed when bounding the neighbor overlap query (cm). */
    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Sample|Push", meta = (ClampMin = "10.0"))
    float MaxNeighborRadius = 60.0f;

private:
    bool IsPawnEligibleForPush(const APawn& Candidate, const UCapsuleComponent*& OutCapsule) const;
    static bool ArePawnsIgnoringEachOther(const APawn& A, const UCapsuleComponent& CapsuleA,
        const APawn& B, const UCapsuleComponent& CapsuleB);
    static FVector ResolvePawnVelocity2D(const APawn& Pawn);
    static FVector ResolvePawnInputDirection2D(const APawn& Pawn);
    static void ApplyHorizontalPushVelocity(APawn& Target, const FVector& PushDirection, double DesiredSpeed);
};
