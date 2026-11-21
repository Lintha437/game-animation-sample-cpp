#include "Characters/SampleMoverCharacter.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Net/UnrealNetwork.h"
#include "PoseSearch/PoseSearchResult.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FSampleRagdollMultiplayerTest,
    "GameAnimationSampleCpp.Migration.RagdollMultiplayerReplication",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FSampleRagdollMultiplayerTest::RunTest(const FString& Parameters)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Transient game world"), World))
    {
        return false;
    }
    ON_SCOPE_EXIT { World->DestroyWorld(false); };
    World->InitializeActorsForPlay(FURL());
    World->BeginPlay();

    UClass* RagdollBpClass = StaticLoadClass(ASampleMoverCharacter::StaticClass(), nullptr,
        TEXT("/Game/Blueprints/SandboxCharacter_Mover_Ragdoll.SandboxCharacter_Mover_Ragdoll_C"));
    if (!TestNotNull(TEXT("SandboxCharacter_Mover_Ragdoll class"), RagdollBpClass))
    {
        return false;
    }

    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    ASampleMoverCharacter* Initiator = World->SpawnActor<ASampleMoverCharacter>(
        RagdollBpClass, FVector(0.0, 0.0, 100.0), FRotator::ZeroRotator, Params);
    ASampleMoverCharacter* Partner = World->SpawnActor<ASampleMoverCharacter>(
        RagdollBpClass, FVector(120.0, 0.0, 100.0), FRotator::ZeroRotator, Params);
    if (!TestNotNull(TEXT("Initiator pawn spawned"), Initiator) ||
        !TestNotNull(TEXT("Partner pawn spawned"), Partner))
    {
        return false;
    }

    Initiator->InitializeRagdollRuntime();
    Partner->InitializeRagdollRuntime();

    TestTrue(TEXT("SandboxCharacter_Mover_Ragdoll replicates"), Initiator->GetIsReplicated());

    TArray<FLifetimeProperty> LifetimeProps;
    Initiator->GetLifetimeReplicatedProps(LifetimeProps);
    const FProperty* ReplicatedProp = FindFProperty<FStructProperty>(
        ASampleMoverCharacter::StaticClass(), TEXT("ReplicatedRagdollState"));
    TestNotNull(TEXT("ReplicatedRagdollState property exists"), ReplicatedProp);
    const bool bRegistered = ReplicatedProp && LifetimeProps.ContainsByPredicate(
        [ReplicatedProp](const FLifetimeProperty& Prop)
        {
            return Prop.RepIndex == ReplicatedProp->RepIndex;
        });
    TestTrue(TEXT("ReplicatedRagdollState registered in GetLifetimeReplicatedProps"), bRegistered);

    const FProperty* PelvisProp = FindFProperty<FStructProperty>(
        ASampleMoverCharacter::StaticClass(), TEXT("ReplicatedRagdollPelvis"));
    TestNotNull(TEXT("ReplicatedRagdollPelvis property exists"), PelvisProp);
    const bool bPelvisRegistered = PelvisProp && LifetimeProps.ContainsByPredicate(
        [PelvisProp](const FLifetimeProperty& Prop)
        {
            return Prop.RepIndex == PelvisProp->RepIndex;
        });
    TestTrue(TEXT("ReplicatedRagdollPelvis registered in GetLifetimeReplicatedProps"), bPelvisRegistered);

    auto* PartnerCapsule = Partner->FindComponentByClass<UCapsuleComponent>();
    TestNotNull(TEXT("Partner capsule resolved"), PartnerCapsule);
    Initiator->BeginPairedInteractionCollision(PartnerCapsule);
    TestEqual(TEXT("Initiator tracks paired interaction collision"), Initiator->GetActivePairedInteractionCount(), 1);
    TestEqual(TEXT("Partner tracks paired interaction collision"), Partner->GetActivePairedInteractionCount(), 1);

    // Fallback cleanup when no montage asset exists clears paired collision on both participants.
    FPoseSearchBlueprintResult EmptyResult;
    EmptyResult.Role = TEXT("Attacker");
    Initiator->ExecuteCharacterInteractionAnimation(EmptyResult);
    TestEqual(TEXT("Initiator paired collision cleared"), Initiator->GetActivePairedInteractionCount(), 0);
    TestEqual(TEXT("Partner paired collision cleared"), Partner->GetActivePairedInteractionCount(), 0);

    const FMontageBlendSettings BlendSettings;
    const FVector Impulse(1200.0, 0.0, 0.0);
    const bool bTriggered = Partner->TriggerAuthoritativeRagdollWithImpulse(
        true, BlendSettings, 0, nullptr, Impulse, TEXT("pelvis"));
    TestTrue(TEXT("TriggerAuthoritativeRagdollWithImpulse succeeds on ragdoll blueprint"), bTriggered);
    TestTrue(TEXT("ReplicatedRagdollState becomes active"), Partner->GetReplicatedRagdollState().bActive);
    TestEqual(TEXT("ReplicatedRagdollState records hit bone"),
        Partner->GetReplicatedRagdollState().HitBoneName, FName(TEXT("pelvis")));
    TestTrue(TEXT("ReplicatedRagdollState advances sequence"),
        Partner->GetReplicatedRagdollState().Sequence != 0);

    return true;
}

#endif
