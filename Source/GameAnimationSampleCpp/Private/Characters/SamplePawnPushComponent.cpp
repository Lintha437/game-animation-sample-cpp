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
#include "Net/UnrealNetwork.h"

namespace
{
    const FName RagdollModeName(TEXT("Ragdoll"));
    const FName TraversingModeName(TEXT("Traversing"));

    struct FWorldPawnCacheEntry
    {
        double LastRefreshTimeSec = -100.0;
        bool bDirty = true;
        bool bHooksInstalled = false;
        TArray<TWeakObjectPtr<APawn>> Pawns;
    };

    TMap<uint32, FWorldPawnCacheEntry> GWorldPawnCache;
    bool GPawnWorldCleanupHooked = false;

    const TArray<TWeakObjectPtr<APawn>>& GetWorldPawnsCached(UWorld& World)
    {
        const uint32 WorldId = World.GetUniqueID();
        const double NowSec = FPlatformTime::Seconds();
        FWorldPawnCacheEntry& Entry = GWorldPawnCache.FindOrAdd(WorldId);

        if (!GPawnWorldCleanupHooked)
        {
            GPawnWorldCleanupHooked = true;
            FWorldDelegates::OnWorldCleanup.AddLambda([](UWorld* CleanedWorld, bool, bool)
            {
                if (CleanedWorld)
                {
                    GWorldPawnCache.Remove(CleanedWorld->GetUniqueID());
                }
            });
        }
        if (!Entry.bHooksInstalled)
        {
            Entry.bHooksInstalled = true;
            World.AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateLambda([WorldId](AActor* Spawned)
            {
                if (Spawned && Spawned->IsA<APawn>())
                {
                    if (FWorldPawnCacheEntry* Found = GWorldPawnCache.Find(WorldId))
                    {
                        Found->bDirty = true;
                    }
                }
            }));
        }

        if (Entry.bDirty || (NowSec - Entry.LastRefreshTimeSec) >= 0.5)
        {
            Entry.Pawns.Reset();
            for (APawn* Pawn : TActorRange<APawn>(&World))
            {
                if (IsValid(Pawn))
                {
                    Entry.Pawns.Add(Pawn);
                }
            }
            Entry.LastRefreshTimeSec = NowSec;
            Entry.bDirty = false;
        }
        return Entry.Pawns;
    }
}

USamplePawnPushComponent::USamplePawnPushComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = true;
    PrimaryComponentTick.TickGroup = TG_PrePhysics;
    SetIsReplicatedByDefault(true);
}

void USamplePawnPushComponent::BeginPlay()
{
    Super::BeginPlay();
    RefreshOwnerCache();
}

void USamplePawnPushComponent::RefreshOwnerCache() const
{
    APawn* OwnerPawn = Cast<APawn>(GetOwner());
    CachedOwnerPawn = OwnerPawn;
    if (!OwnerPawn)
    {
        CachedCapsule.Reset();
        CachedCmc.Reset();
        CachedMover.Reset();
        bOwnerCacheInitialized = true;
        return;
    }
    CachedCapsule = Cast<UCapsuleComponent>(OwnerPawn->GetRootComponent());
    CachedCmc = OwnerPawn->FindComponentByClass<UCharacterMovementComponent>();
    CachedMover = OwnerPawn->FindComponentByClass<UCharacterMoverComponent>();
    bOwnerCacheInitialized = true;
}

void USamplePawnPushComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(USamplePawnPushComponent, ReplicatedPushMotion);
}

void USamplePawnPushComponent::TickComponent(float DeltaTime, ELevelTick TickType,
    FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

    APawn* OwnerPawn = bOwnerCacheInitialized ? CachedOwnerPawn.Get() : Cast<APawn>(GetOwner());
    if (!OwnerPawn || DeltaTime <= SMALL_NUMBER)
    {
        return;
    }

    const bool bAuthority = OwnerPawn->HasAuthority();
    if (!bAuthority && !OwnerPawn->IsLocallyControlled())
    {
        return;
    }

    UWorld* World = GetWorld();
    if (!World)
    {
        return;
    }
    const TArray<TWeakObjectPtr<APawn>>& CachedPawns = GetWorldPawnsCached(*World);
    if (CachedPawns.Num() <= 1 && !bActivelyPushing && !ReplicatedPushMotion.bReceivingPush &&
        (World->GetTimeSeconds() - LastIncomingPushTime) > static_cast<double>(PushMotionHoldSeconds))
    {
        return;
    }

    EvaluatePawnPush(DeltaTime, bAuthority);
}

void USamplePawnPushComponent::PushOverlappingPawns(float DeltaTime)
{
    EvaluatePawnPush(DeltaTime, true);
}

void USamplePawnPushComponent::EvaluatePawnPush(float DeltaTime, bool bApplyToNeighbors)
{
    bActivelyPushing = false;
    ActivePusherMaxSpeed = FLT_MAX;
    ActivePusherAcceleration = FLT_MAX;

    if (!bOwnerCacheInitialized || CachedOwnerPawn.Get() != GetOwner())
    {
        RefreshOwnerCache();
    }
    APawn* OwnerPawn = CachedOwnerPawn.Get();
    UWorld* World = GetWorld();
    const UCapsuleComponent* OwnerCapsule = nullptr;
    if (!OwnerPawn || !World)
    {
        return;
    }
    const double WorldTime = World->GetTimeSeconds();
    if (!IsPawnEligibleForPush(*OwnerPawn, OwnerCapsule, this))
    {
        if (bApplyToNeighbors)
        {
            UpdateReplicatedPushState(*OwnerPawn, WorldTime);
        }
        return;
    }

    const FVector OwnerLoc = OwnerCapsule->GetComponentLocation();
    const float OwnerRadius = OwnerCapsule->GetScaledCapsuleRadius();
    const float OwnerHalfHeight = OwnerCapsule->GetScaledCapsuleHalfHeight();
    const FVector OwnerVel2D = ResolvePawnVelocity2D(*OwnerPawn, this);
    const FVector OwnerIntent2D = ResolvePawnInputDirection2D(*OwnerPawn, this);
    const double MaxRangeSq = FMath::Square(static_cast<double>(OwnerRadius + MaxNeighborRadius + ContactSkin));
    const double CoarseMaxZDelta = static_cast<double>(OwnerHalfHeight) + 150.0;

    int32 BlockingNeighborCount = 0;
    bool bAnyCounterPush = false;

    const TArray<TWeakObjectPtr<APawn>>& WorldPawns = GetWorldPawnsCached(*World);
    for (const TWeakObjectPtr<APawn>& PawnPtr : WorldPawns)
    {
        APawn* OtherPawn = PawnPtr.Get();
        if (!IsValid(OtherPawn) || OtherPawn == OwnerPawn)
        {
            continue;
        }

        // Broadphase distance check on root location before scanning components or checking ignore arrays.
        const FVector OtherApproxLoc = OtherPawn->GetActorLocation();
        if (FVector::DistSquared2D(OwnerLoc, OtherApproxLoc) > MaxRangeSq ||
            FMath::Abs(OtherApproxLoc.Z - OwnerLoc.Z) > CoarseMaxZDelta)
        {
            continue;
        }

        USamplePawnPushComponent* OtherPush = OtherPawn->FindComponentByClass<USamplePawnPushComponent>();
        if (OtherPush && (!OtherPush->bOwnerCacheInitialized || OtherPush->CachedOwnerPawn.Get() != OtherPawn))
        {
            OtherPush->RefreshOwnerCache();
        }

        const UCapsuleComponent* OtherCapsule = nullptr;
        if (!IsPawnEligibleForPush(*OtherPawn, OtherCapsule, OtherPush) ||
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
        const double IntentDot = OwnerIntent2D.IsNearlyZero()
            ? 0.0
            : FMath::Max(0.0, FVector::DotProduct(OwnerIntent2D, PushDir));
        const double IntentToward = IntentDot * static_cast<double>(IntentPushSpeed);
        const double OverlapDepth = FMath::Max(0.0, TouchDist - DistXY);
        const double OverlapSpeed = OverlapDepth > 0.25
            ? FMath::Clamp(OverlapDepth * static_cast<double>(OverlapGain), 35.0, static_cast<double>(MaxPushSpeed))
            : 0.0;

        if (IntentDot > 0.15 || (OwnerIntent2D.IsNearlyZero() && VelToward > 25.0 && DistXY <= TouchDist + 2.0))
        {
            ++BlockingNeighborCount;
            const FVector OtherIntent2D = ResolvePawnInputDirection2D(*OtherPawn, OtherPush);
            if (!OtherIntent2D.IsNearlyZero() && FVector::DotProduct(OtherIntent2D, -PushDir) > 0.25)
            {
                bAnyCounterPush = true;
            }
        }

        const double DesiredPushSpeed = FMath::Clamp(
            FMath::Max(VelToward * 0.75, IntentToward) + OverlapSpeed,
            0.0,
            static_cast<double>(MaxPushSpeed));

        if (bApplyToNeighbors && DesiredPushSpeed > 10.0)
        {
            ApplyHorizontalPushVelocity(*OtherPawn, PushDir, DesiredPushSpeed, OtherPush);
            if (OtherPush)
            {
                OtherPush->NotifyIncomingPush(PushDir, WorldTime);
            }
        }
    }

    if (BlockingNeighborCount > 0)
    {
        const float LoadDenom = 1.0f + 0.35f * static_cast<float>(BlockingNeighborCount - 1)
            + (bAnyCounterPush ? 0.35f : 0.0f);
        bActivelyPushing = true;
        ActivePusherMaxSpeed = FMath::Max(PusherResistanceMinSpeed, PusherResistanceMaxSpeed / LoadDenom);
        ActivePusherAcceleration = PusherResistanceAcceleration;
    }

    if (bApplyToNeighbors)
    {
        UpdateReplicatedPushState(*OwnerPawn, WorldTime);
    }
}

void USamplePawnPushComponent::NotifyIncomingPush(const FVector& PushDirection, double WorldTime)
{
    FVector Dir2D = PushDirection;
    Dir2D.Z = 0.0;
    if (!Dir2D.Normalize())
    {
        return;
    }
    LastIncomingPushDir = Dir2D;
    LastIncomingPushTime = WorldTime;

    APawn* OwnerPawn = Cast<APawn>(GetOwner());
    if (OwnerPawn && OwnerPawn->HasAuthority())
    {
        UpdateReplicatedPushState(*OwnerPawn, WorldTime);
    }
}

void USamplePawnPushComponent::UpdateReplicatedPushState(APawn& OwnerPawn, double WorldTime)
{
    const bool bActive = !LastIncomingPushDir.IsNearlyZero()
        && (WorldTime - LastIncomingPushTime) <= static_cast<double>(PushMotionHoldSeconds);
    const FVector TargetDir = bActive ? LastIncomingPushDir : FVector::ForwardVector;
    const bool bStateChanged = bActive != ReplicatedPushMotion.bReceivingPush;
    const bool bDirChanged = bActive &&
        FVector::DotProduct(FVector(ReplicatedPushMotion.PushDirection).GetSafeNormal2D(), TargetDir) < 0.96;
    if (bStateChanged || bDirChanged)
    {
        ReplicatedPushMotion.bReceivingPush = bActive;
        ReplicatedPushMotion.PushDirection = TargetDir;
        ++ReplicatedPushMotion.Sequence;
        OwnerPawn.ForceNetUpdate();
    }
}

bool USamplePawnPushComponent::IsBeingPushed(FVector& OutPushDirection) const
{
    if (const APawn* OwnerPawn = Cast<APawn>(GetOwner()); OwnerPawn && OwnerPawn->HasAuthority())
    {
        const UWorld* World = GetWorld();
        if (World && !LastIncomingPushDir.IsNearlyZero() &&
            (World->GetTimeSeconds() - LastIncomingPushTime) <= static_cast<double>(PushMotionHoldSeconds))
        {
            OutPushDirection = LastIncomingPushDir;
            return true;
        }
    }

    if (ReplicatedPushMotion.bReceivingPush)
    {
        FVector Dir2D(ReplicatedPushMotion.PushDirection);
        Dir2D.Z = 0.0;
        if (Dir2D.Normalize())
        {
            OutPushDirection = Dir2D;
            return true;
        }
    }

    OutPushDirection = FVector::ZeroVector;
    return false;
}

bool USamplePawnPushComponent::IsPawnEligibleForPush(const APawn& Candidate, const UCapsuleComponent*& OutCapsule,
    const USamplePawnPushComponent* CandidatePush)
{
    OutCapsule = CandidatePush ? CandidatePush->CachedCapsule.Get() : Cast<UCapsuleComponent>(Candidate.GetRootComponent());
    if (!OutCapsule || OutCapsule->GetCollisionEnabled() == ECollisionEnabled::NoCollision ||
        OutCapsule->GetCollisionResponseToChannel(ECC_Pawn) != ECR_Block)
    {
        OutCapsule = nullptr;
        return false;
    }

    if (const auto* Mover = CandidatePush ? CandidatePush->CachedMover.Get() : Candidate.FindComponentByClass<UCharacterMoverComponent>())
    {
        const FName Mode = Mover->GetMovementModeName();
        if (Mode == RagdollModeName || Mode == TraversingModeName)
        {
            return false;
        }
    }
    if (const auto* Cmc = CandidatePush ? CandidatePush->CachedCmc.Get() : Candidate.FindComponentByClass<UCharacterMovementComponent>())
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

FVector USamplePawnPushComponent::ResolvePawnVelocity2D(const APawn& Pawn, const USamplePawnPushComponent* PushComp)
{
    FVector Vel = Pawn.GetVelocity();
    if (const auto* Mover = PushComp ? PushComp->CachedMover.Get() : Pawn.FindComponentByClass<UCharacterMoverComponent>())
    {
        Vel = Mover->GetVelocity();
    }
    Vel.Z = 0.0;
    return Vel;
}

FVector USamplePawnPushComponent::ResolvePawnInputDirection2D(const APawn& Pawn, const USamplePawnPushComponent* PushComp)
{
    const USamplePawnPushComponent* ResolvedPush = PushComp ? PushComp : Pawn.FindComponentByClass<USamplePawnPushComponent>();
    if (ResolvedPush && ResolvedPush->IsPassivePushInputActive())
    {
        return FVector::ZeroVector;
    }

    FVector Pending = Pawn.GetPendingMovementInputVector();
    Pending.Z = 0.0;
    if (!Pending.IsNearlyZero())
    {
        return Pending.GetSafeNormal();
    }

    if (const auto* Cmc = PushComp ? PushComp->CachedCmc.Get() : Pawn.FindComponentByClass<UCharacterMovementComponent>())
    {
        FVector Accel = Cmc->GetCurrentAcceleration();
        Accel.Z = 0.0;
        if (!Accel.IsNearlyZero())
        {
            return Accel.GetSafeNormal();
        }
    }
    if (const auto* Mover = PushComp ? PushComp->CachedMover.Get() : Pawn.FindComponentByClass<UCharacterMoverComponent>())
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
    FVector LastInput = Pawn.GetLastMovementInputVector();
    LastInput.Z = 0.0;
    return LastInput.GetSafeNormal();
}

void USamplePawnPushComponent::ApplyHorizontalPushVelocity(APawn& Target, const FVector& PushDirection, double DesiredSpeed,
    USamplePawnPushComponent* TargetPush)
{
    if (auto* Mover = TargetPush ? TargetPush->CachedMover.Get() : Target.FindComponentByClass<UCharacterMoverComponent>())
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

    if (auto* Cmc = TargetPush ? TargetPush->CachedCmc.Get() : Target.FindComponentByClass<UCharacterMovementComponent>())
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
