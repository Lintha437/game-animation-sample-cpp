#include "Characters/SamplePawnPushComponent.h"

#include "Characters/SampleCmcCharacter.h"
#include "Characters/SampleMoverCharacter.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FSamplePawnPushTest,
    "GameAnimationSampleCpp.Migration.PawnMutualPush",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FSamplePawnPushTest::RunTest(const FString& Parameters)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Transient game world"), World))
    {
        return false;
    }
    ON_SCOPE_EXIT { World->DestroyWorld(false); };
    World->InitializeActorsForPlay(FURL());
    World->BeginPlay();

    UClass* CmcBpClass = StaticLoadClass(ASampleCmcCharacter::StaticClass(), nullptr,
        TEXT("/Game/Blueprints/SandboxCharacter_CMC.SandboxCharacter_CMC_C"));
    UClass* MoverBpClass = StaticLoadClass(ASampleMoverCharacter::StaticClass(), nullptr,
        TEXT("/Game/Blueprints/SandboxCharacter_Mover.SandboxCharacter_Mover_C"));
    if (!TestNotNull(TEXT("SandboxCharacter_CMC class"), CmcBpClass) ||
        !TestNotNull(TEXT("SandboxCharacter_Mover class"), MoverBpClass))
    {
        return false;
    }

    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    auto* PawnA = World->SpawnActor<ASampleCmcCharacter>(CmcBpClass, FVector(0.0, 0.0, 100.0), FRotator::ZeroRotator, Params);
    auto* PawnB = World->SpawnActor<ASampleCmcCharacter>(CmcBpClass, FVector(65.0, 0.0, 100.0), FRotator::ZeroRotator, Params);
    auto* PawnC = World->SpawnActor<ASampleMoverCharacter>(MoverBpClass, FVector(0.0, 300.0, 100.0), FRotator::ZeroRotator, Params);
    if (!TestNotNull(TEXT("PawnA"), PawnA) || !TestNotNull(TEXT("PawnB"), PawnB) || !TestNotNull(TEXT("PawnC"), PawnC))
    {
        return false;
    }

    PawnA->InitializeCmcRuntime();
    PawnB->InitializeCmcRuntime();

    TestNotNull(TEXT("CMC pawn has push component"), PawnA->FindComponentByClass<USamplePawnPushComponent>());
    TestNotNull(TEXT("Mover pawn has push component"), PawnC->FindComponentByClass<USamplePawnPushComponent>());
    TestEqual(TEXT("CMC capsule blocks Pawn after init"),
        static_cast<uint8>(PawnA->GetCapsuleComponent()->GetCollisionResponseToChannel(ECC_Pawn)),
        static_cast<uint8>(ECR_Block));

    // Give PawnA forward velocity toward PawnB and verify mutual pushing imparts +X velocity to PawnB.
    PawnA->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
    PawnB->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
    PawnA->GetCharacterMovement()->Velocity = FVector(300.0, 0.0, 0.0);
    PawnB->GetCharacterMovement()->Velocity = FVector::ZeroVector;

    AddInfo(FString::Printf(TEXT("PawnA r=%.1f hh=%.1f col=%d pawn=%d mode=%d velA=%.1f | PawnB r=%.1f hh=%.1f col=%d pawn=%d mode=%d"),
        PawnA->GetCapsuleComponent()->GetScaledCapsuleRadius(),
        PawnA->GetCapsuleComponent()->GetScaledCapsuleHalfHeight(),
        static_cast<int32>(PawnA->GetCapsuleComponent()->GetCollisionEnabled()),
        static_cast<int32>(PawnA->GetCapsuleComponent()->GetCollisionResponseToChannel(ECC_Pawn)),
        static_cast<int32>(PawnA->GetCharacterMovement()->MovementMode),
        PawnA->GetVelocity().X,
        PawnB->GetCapsuleComponent()->GetScaledCapsuleRadius(),
        PawnB->GetCapsuleComponent()->GetScaledCapsuleHalfHeight(),
        static_cast<int32>(PawnB->GetCapsuleComponent()->GetCollisionEnabled()),
        static_cast<int32>(PawnB->GetCapsuleComponent()->GetCollisionResponseToChannel(ECC_Pawn)),
        static_cast<int32>(PawnB->GetCharacterMovement()->MovementMode)));

    auto* PushA = PawnA->FindComponentByClass<USamplePawnPushComponent>();
    PushA->PushOverlappingPawns(1.0f / 30.0f);
    AddInfo(FString::Printf(TEXT("After push PawnB.Vel.X=%.2f"), PawnB->GetCharacterMovement()->Velocity.X));
    TestTrue(TEXT("Pushing CMC pawn imparts forward velocity to neighbor"),
        PawnB->GetCharacterMovement()->Velocity.X > 100.0);

    // Ignored pairs (e.g. paired interactions / Smart Objects) must not be pushed.
    PawnB->GetCharacterMovement()->Velocity = FVector::ZeroVector;
    PawnA->GetCapsuleComponent()->IgnoreActorWhenMoving(PawnB, true);
    PushA->PushOverlappingPawns(1.0f / 30.0f);
    TestTrue(TEXT("Ignored neighbor receives zero push velocity"),
        FMath::IsNearlyZero(PawnB->GetCharacterMovement()->Velocity.X, 1.0));

    // Ragdoll capsules ignore ECC_Pawn and must not be pushed.
    PawnA->GetCapsuleComponent()->IgnoreActorWhenMoving(PawnB, false);
    PawnB->GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
    PushA->PushOverlappingPawns(1.0f / 30.0f);
    TestTrue(TEXT("Pawn-ignoring capsule receives zero push velocity"),
        FMath::IsNearlyZero(PawnB->GetCharacterMovement()->Velocity.X, 1.0));

    return true;
}

#endif
