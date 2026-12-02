#pragma once

#include "CoreMinimal.h"
#include "SampleTraversalTypes.generated.h"

/**
 * Native sweep parameters passed between pawn approach builders and traversal clearance checks.
 * Mirrors the authored field semantics of the former S_TraversalCheckInputs asset without dynamic struct marshaling.
 */
USTRUCT(BlueprintType)
struct GAMEANIMATIONSAMPLECPP_API FSampleTraversalCheckInputs
{
    GENERATED_BODY()

    /** Normalized horizontal approach direction used for the forward obstacle trace. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traversal")
    FVector TraceForwardDirection = FVector::ZeroVector;

    /** Forward reach distance along TraceForwardDirection in centimeters. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traversal")
    double TraceForwardDistance = 0.0;

    /** Local-space start offset applied to the forward capsule sweep origin in centimeters. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traversal")
    FVector TraceOriginOffset = FVector::ZeroVector;

    /** Local-space end offset applied to the forward capsule sweep target in centimeters. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traversal")
    FVector TraceEndOffset = FVector::ZeroVector;

    /** Capsule sweep radius in centimeters. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traversal")
    double TraceRadius = 0.0;

    /** Capsule sweep half-height in centimeters. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traversal")
    double TraceHalfHeight = 0.0;
};
