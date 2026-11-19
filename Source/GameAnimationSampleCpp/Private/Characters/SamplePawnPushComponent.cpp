#include "Characters/SamplePawnPushComponent.h"

#include "Components/CapsuleComponent.h"
#include "DefaultMovementSet/CharacterMoverComponent.h"
#include "DefaultMovementSet/InstantMovementEffects/BasicInstantMovementEffects.h"
#include "DefaultMovementSet/NavMoverComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "MoverDataModelTypes.h"

namespace
{
    const FName RagdollModeName(TEXT("Ragdoll"));
    const FName TraversingModeName(TEXT("Traversing"));
}

USamplePawnPushComponent::USamplePawnPushComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = true;
    PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

void USamplePawnPushComponent::TickComponent(float DeltaTime, ELevelTick TickType,
    FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

    const APawn* OwnerPawn = Cast<APawn>(GetOwner());
    if (!OwnerPawn || !OwnerPawn->HasAuthority() || DeltaTime <= SMALL_NUMBER)
    {
        return;
    }

    PushOverlappingPawns(DeltaTime);
}

void USamplePawnPushComponent::PushOverlappingPawns(float DeltaTime)
{
    const APawn* OwnerPawn = Cast<APawn>(GetOwner());
    UWorld* World = GetWorld();
    const UCapsuleComponent* OwnerCapsule = nullptr;
    if (!OwnerPawn || !World || !IsPawnEligibleForPush(*OwnerPawn, OwnerCapsule))
    {
        return;
    }

    const FVector OwnerLoc = OwnerCapsule->GetComponentLocation();
    const float OwnerRadius = OwnerCapsule->GetScaledCapsuleRadius();
    const float OwnerHalfHeight = OwnerCapsule->GetScaledCapsuleHalfHeight();
    const FVector OwnerVel2D = ResolvePawnVelocity2D(*OwnerPawn);
    const FVector OwnerIntent2D = ResolvePawnInputDirection2D(*OwnerPawn);
    const double MaxRangeSq = FMath::Square(static_cast<double>(OwnerRadius + MaxNeighborRadius + ContactSkin));

    for (APawn* OtherPawn : TActorRange<APawn>(World))
    {
        if (!IsValid(OtherPawn) || OtherPawn == OwnerPawn)
        {
            continue;
        }

        const UCapsuleComponent* OtherCapsule = nullptr;
        if (!IsPawnEligibleForPush(*OtherPawn, OtherCapsule) ||
            ArePawnsIgnoringEachOther(*OwnerPawn, *OwnerCapsule, *OtherPawn, *OtherCapsule))
        {
            continue;
        }

        const FVector OtherLoc = OtherCapsule->GetComponentLocation();
        if (FVector::DistSquared2D(OwnerLoc, OtherLoc) > MaxRangeSq)
        {
            continue;
        }
        const float OtherHalfHeight = OtherCapsule->GetScaledCapsuleHalfHeight();
        if (FMath::Abs(OtherLoc.Z - OwnerLoc.Z) >= (OwnerHalfHeight + OtherHalfHeight))
        {
            continue;
        }

        FVector DeltaXY = OtherLoc - OwnerLoc;
        DeltaXY.Z = 0.0;
        const double DistXY = DeltaXY.Size();
        const double TouchDist = static_cast<double>(OwnerRadius + OtherCapsule->GetScaledCapsuleRadius());
        if (DistXY > TouchDist + static_cast<double>(ContactSkin))
        {
            continue;
        }

        FVector PushDir = DistXY > 0.5 ? (DeltaXY / DistXY) : OwnerPawn->GetActorForwardVector().GetSafeNormal2D();
        if (PushDir.IsNearlyZero())
        {
            PushDir = FVector::ForwardVector;
        }

        const double VelToward = FMath::Max(0.0, FVector::DotProduct(OwnerVel2D, PushDir));
        const double IntentToward = OwnerIntent2D.IsNearlyZero()
            ? 0.0
            : FMath::Max(0.0, FVector::DotProduct(OwnerIntent2D, PushDir)) * static_cast<double>(IntentPushSpeed);
        const double OverlapDepth = FMath::Max(0.0, TouchDist - DistXY);
        const double OverlapSpeed = OverlapDepth > 0.25
            ? FMath::Clamp(OverlapDepth * static_cast<double>(OverlapGain), 40.0, static_cast<double>(MaxPushSpeed))
            : 0.0;
        const double DesiredPushSpeed = FMath::Clamp(
            FMath::Max(VelToward * 0.75, IntentToward) + OverlapSpeed,
            0.0,
            static_cast<double>(MaxPushSpeed));

        if (DesiredPushSpeed > 10.0)
        {
            ApplyHorizontalPushVelocity(*OtherPawn, PushDir, DesiredPushSpeed);
        }
    }
}

bool USamplePawnPushComponent::IsPawnEligibleForPush(const APawn& Candidate, const UCapsuleComponent*& OutCapsule) const
{
    OutCapsule = Cast<UCapsuleComponent>(Candidate.GetRootComponent());
    if (!OutCapsule || OutCapsule->GetCollisionEnabled() == ECollisionEnabled::NoCollision ||
        OutCapsule->GetCollisionResponseToChannel(ECC_Pawn) != ECR_Block)
    {
        OutCapsule = nullptr;
        return false;
    }

    if (const auto* Mover = Candidate.FindComponentByClass<UCharacterMoverComponent>())
    {
        const FName Mode = Mover->GetMovementModeName();
        if (Mode == RagdollModeName || Mode == TraversingModeName)
        {
            return false;
        }
    }
    if (const auto* Cmc = Candidate.FindComponentByClass<UCharacterMovementComponent>())
    {
        if (Cmc->MovementMode == MOVE_None)
        {
            return false;
        }
    }
    return true;
}

bool USamplePawnPushComponent::ArePawnsIgnoringEachOther(const APawn& A, const UCapsuleComponent& CapsuleA,
    const APawn& B, const UCapsuleComponent& CapsuleB)
{
    return CapsuleA.GetMoveIgnoreActors().Contains(&B) ||
        CapsuleB.GetMoveIgnoreActors().Contains(&A) ||
        CapsuleA.GetMoveIgnoreComponents().Contains(&CapsuleB) ||
        CapsuleB.GetMoveIgnoreComponents().Contains(&CapsuleA);
}

FVector USamplePawnPushComponent::ResolvePawnVelocity2D(const APawn& Pawn)
{
    FVector Vel = Pawn.GetVelocity();
    if (const auto* Mover = Pawn.FindComponentByClass<UCharacterMoverComponent>())
    {
        Vel = Mover->GetVelocity();
    }
    Vel.Z = 0.0;
    return Vel;
}

FVector USamplePawnPushComponent::ResolvePawnInputDirection2D(const APawn& Pawn)
{
    if (const auto* Cmc = Pawn.FindComponentByClass<UCharacterMovementComponent>())
    {
        FVector Accel = Cmc->GetCurrentAcceleration();
        Accel.Z = 0.0;
        if (!Accel.IsNearlyZero())
        {
            return Accel.GetSafeNormal();
        }
    }
    if (const auto* Mover = Pawn.FindComponentByClass<UCharacterMoverComponent>())
    {
        if (const auto* Defaults = Mover->GetLastInputCmd().InputCollection.FindDataByType<FCharacterDefaultInputs>())
        {
            FVector Intent = Defaults->GetMoveInput();
            Intent.Z = 0.0;
            if (!Intent.IsNearlyZero())
            {
                return Intent.GetSafeNormal();
            }
        }
    }
    FVector Pending = Pawn.GetPendingMovementInputVector();
    if (Pending.IsNearlyZero())
    {
        Pending = Pawn.GetLastMovementInputVector();
    }
    Pending.Z = 0.0;
    return Pending.GetSafeNormal();
}

void USamplePawnPushComponent::ApplyHorizontalPushVelocity(APawn& Target, const FVector& PushDirection, double DesiredSpeed)
{
    if (auto* Mover = Target.FindComponentByClass<UCharacterMoverComponent>())
    {
        FVector CurVel = Mover->GetVelocity();
        CurVel.Z = 0.0;
        const double Along = FVector::DotProduct(CurVel, PushDirection);
        const double Delta = DesiredSpeed - Along;
        if (Delta > 5.0)
        {
            TSharedPtr<FApplyVelocityEffect> Effect = MakeShared<FApplyVelocityEffect>();
            Effect->bAdditiveVelocity = true;
            Effect->ForceMovementMode = Mover->GetMovementModeName();
            Effect->VelocityToApply = PushDirection * Delta;
            Mover->QueueInstantMovementEffect(Effect);
        }
        return;
    }

    if (auto* Cmc = Target.FindComponentByClass<UCharacterMovementComponent>())
    {
        if (!Cmc->IsMovingOnGround() && !Cmc->IsFalling())
        {
            return;
        }
        FVector CurVel = Cmc->Velocity;
        CurVel.Z = 0.0;
        const double Along = FVector::DotProduct(CurVel, PushDirection);
        const double Delta = DesiredSpeed - Along;
        if (Delta > 5.0)
        {
            Cmc->Velocity += PushDirection * Delta;
        }
    }
}
