#include "Characters/SampleCmcCharacter.h"
#include "Characters/SampleMoverCharacter.h"
#include "Characters/SamplePawnSetup.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Components/ChildActorComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FSampleCharacterLumenAndShadowsTest,
    "GameAnimationSampleCpp.Lighting.CharacterLumenAndShadows",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FSampleCharacterLumenAndShadowsTest::RunTest(const FString& Parameters)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Transient game world"), World))
    {
        return false;
    }
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
    };
    World->InitializeActorsForPlay(FURL());

    auto VerifySkeletalMeshLumen = [this](const TCHAR* Context, const USkeletalMeshComponent* Mesh)
    {
        if (!TestNotNull(Context, Mesh))
        {
            return;
        }
        TestTrue(FString::Printf(TEXT("%s CastShadow"), Context), Mesh->CastShadow != 0);
        TestTrue(FString::Printf(TEXT("%s bCastDynamicShadow"), Context), Mesh->bCastDynamicShadow != 0);
        TestTrue(FString::Printf(TEXT("%s bAffectDynamicIndirectLighting"), Context), Mesh->bAffectDynamicIndirectLighting != 0);
        TestTrue(FString::Printf(TEXT("%s bAffectDistanceFieldLighting"), Context), Mesh->bAffectDistanceFieldLighting != 0);
        TestTrue(FString::Printf(TEXT("%s bVisibleInRayTracing"), Context), Mesh->bVisibleInRayTracing != 0);
        TestTrue(FString::Printf(TEXT("%s bCastInsetShadow"), Context), Mesh->bCastInsetShadow != 0);
        TestTrue(FString::Printf(TEXT("%s bCastCapsuleDirectShadow"), Context), Mesh->bCastCapsuleDirectShadow != 0);
        TestTrue(FString::Printf(TEXT("%s bCastCapsuleIndirectShadow"), Context), Mesh->bCastCapsuleIndirectShadow != 0);
        TestTrue(FString::Printf(TEXT("%s CapsuleIndirectShadowMinVisibility"), Context),
            FMath::IsNearlyEqual(Mesh->CapsuleIndirectShadowMinVisibility, 0.12f, 0.01f));
    };

    if (UClass* CmcClass = LoadClass<ASampleCmcCharacter>(nullptr,
        TEXT("/Game/Blueprints/SandboxCharacter_CMC.SandboxCharacter_CMC_C")))
    {
        ASampleCmcCharacter* Cmc = World->SpawnActor<ASampleCmcCharacter>(CmcClass);
        if (TestNotNull(TEXT("Spawned CMC character"), Cmc))
        {
            Cmc->DispatchBeginPlay();
            VerifySkeletalMeshLumen(TEXT("CMC CharacterMesh0"), Cmc->GetMesh());
        }
    }

    if (UClass* MoverClass = LoadClass<ASampleMoverCharacter>(nullptr,
        TEXT("/Game/Blueprints/SandboxCharacter_Mover.SandboxCharacter_Mover_C")))
    {
        ASampleMoverCharacter* Mover = World->SpawnActor<ASampleMoverCharacter>(MoverClass);
        if (TestNotNull(TEXT("Spawned Mover character"), Mover))
        {
            Mover->DispatchBeginPlay();
            VerifySkeletalMeshLumen(TEXT("Mover SkeletalMesh"), Mover->FindComponentByClass<USkeletalMeshComponent>());
        }
    }

    AActor* ParentActor = World->SpawnActor<AActor>();
    AActor* ChildActor = World->SpawnActor<AActor>();
    if (TestNotNull(TEXT("Parent actor"), ParentActor) && TestNotNull(TEXT("Child actor"), ChildActor))
    {
        auto* ChildSkeletal = NewObject<USkeletalMeshComponent>(ChildActor);
        ChildSkeletal->bCastCapsuleDirectShadow = false;
        ChildSkeletal->bCastCapsuleIndirectShadow = false;
        ChildSkeletal->bAffectDynamicIndirectLighting = false;
        ChildActor->SetRootComponent(ChildSkeletal);
        ChildSkeletal->RegisterComponent();

        auto* ChildComp = NewObject<UChildActorComponent>(ParentActor);
        ParentActor->SetRootComponent(ChildComp);
        ChildComp->RegisterComponent();
        ChildActor->AttachToComponent(ChildComp, FAttachmentTransformRules::KeepRelativeTransform);

        SamplePawnSetup::ConfigureCharacterLumenAndShadows(*ChildActor);
        VerifySkeletalMeshLumen(TEXT("VisualOverride child mesh"), ChildSkeletal);
    }

    return true;
}

#endif
