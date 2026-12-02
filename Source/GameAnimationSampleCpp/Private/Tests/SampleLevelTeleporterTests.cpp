#include "Sandbox/SampleLevelTeleporter.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Characters/SampleCmcCharacter.h"
#include "Characters/SampleMoverCharacter.h"
#include "Components/BoxComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FSampleLevelTeleporterMigrationTest,
    "GameAnimationSampleCpp.Migration.LevelTeleporter",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FSampleLevelTeleporterMigrationTest::RunTest(const FString& Parameters)
{
    UClass* Class = LoadClass<ASampleLevelTeleporter>(nullptr,
        TEXT("/Game/Levels/LevelPrototyping/Teleporter_Level.Teleporter_Level_C"));
    if (!TestNotNull(TEXT("Migrated portal class"), Class))
    {
        return false;
    }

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

    ASampleLevelTeleporter* Portal = World->SpawnActor<ASampleLevelTeleporter>(Class);
    AActor* Entrant = World->SpawnActor<AActor>();
    if (!TestNotNull(TEXT("Portal actor"), Portal) || !TestNotNull(TEXT("Entering actor"), Entrant))
    {
        return false;
    }

    const FObjectPropertyBase* TriggerProperty = FindFProperty<FObjectPropertyBase>(Class, TEXT("Trigger"));
    const FObjectPropertyBase* LabelProperty = FindFProperty<FObjectPropertyBase>(Class, TEXT("DestinationName"));
    const FTextProperty* DestinationProperty = FindFProperty<FTextProperty>(Class, TEXT("Destination"));
    if (!TestNotNull(TEXT("Trigger property"), TriggerProperty) ||
        !TestNotNull(TEXT("Label property"), LabelProperty) ||
        !TestNotNull(TEXT("Destination property"), DestinationProperty))
    {
        return false;
    }

    UPrimitiveComponent* Trigger = Cast<UPrimitiveComponent>(TriggerProperty->GetObjectPropertyValue_InContainer(Portal));
    const UTextRenderComponent* Label = Cast<UTextRenderComponent>(LabelProperty->GetObjectPropertyValue_InContainer(Portal));
    if (!TestNotNull(TEXT("Authored trigger"), Trigger) || !TestNotNull(TEXT("Authored label"), Label))
    {
        return false;
    }

    const UFunction* UpdateName = Class->FindFunctionByName(TEXT("UpdateName"));
    TestTrue(TEXT("Label function has no Blueprint bytecode"), UpdateName && UpdateName->Script.IsEmpty());
    Portal->DispatchBeginPlay();

    DestinationProperty->SetPropertyValue_InContainer(Portal, FText::FromString(TEXT("MissingMapForTest")));
    Trigger->OnComponentBeginOverlap.Broadcast(Trigger, Entrant, nullptr, 0, false, FHitResult());
    TestTrue(TEXT("Missing destination queues no travel"), World->NextURL.IsEmpty());

    DestinationProperty->SetPropertyValue_InContainer(Portal, FText::FromString(TEXT("NPCLevel")));
    Portal->UpdateName();
    TestEqual(TEXT("Label uses the assigned destination"), Label->Text.ToString(), FString(TEXT("To\r\nNPCLevel")));

    Trigger->OnComponentBeginOverlap.Broadcast(Trigger, nullptr, nullptr, 0, false, FHitResult());
    TestTrue(TEXT("Missing entrant queues no travel"), World->NextURL.IsEmpty());

    Trigger->OnComponentBeginOverlap.Broadcast(Trigger, Entrant, nullptr, 0, false, FHitResult());
    TestEqual(TEXT("Authority queues the listen destination"), World->NextURL, FString(TEXT("/Game/Levels/NPCLevel?listen")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FSampleTeleporterAndRelevancyRegressionTest,
    "GameAnimationSampleCpp.Migration.TeleporterAndRelevancy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FSampleTeleporterAndRelevancyRegressionTest::RunTest(const FString& Parameters)
{
    TestTrue(TEXT("Native CMC CDO is always net-relevant"), GetDefault<ASampleCmcCharacter>()->bAlwaysRelevant);
    TestTrue(TEXT("Native Mover CDO is always net-relevant"), GetDefault<ASampleMoverCharacter>()->bAlwaysRelevant);

    UClass* CmcClass = LoadClass<ASampleCmcCharacter>(nullptr,
        TEXT("/Game/Blueprints/SandboxCharacter_CMC.SandboxCharacter_CMC_C"));
    UClass* MoverClass = LoadClass<ASampleMoverCharacter>(nullptr,
        TEXT("/Game/Blueprints/SandboxCharacter_Mover.SandboxCharacter_Mover_C"));
    if (TestNotNull(TEXT("CMC blueprint class"), CmcClass))
    {
        TestTrue(TEXT("CMC blueprint CDO is always net-relevant"), CmcClass->GetDefaultObject<AActor>()->bAlwaysRelevant);
    }
    if (TestNotNull(TEXT("Mover blueprint class"), MoverClass))
    {
        TestTrue(TEXT("Mover blueprint CDO is always net-relevant"), MoverClass->GetDefaultObject<AActor>()->bAlwaysRelevant);
    }

    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Transient world"), World))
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

    UClass* PortalClass = LoadClass<ASampleLevelTeleporter>(nullptr,
        TEXT("/Game/Levels/LevelPrototyping/Teleporter_Level.Teleporter_Level_C"));
    if (!TestNotNull(TEXT("Portal class"), PortalClass))
    {
        return false;
    }
    ASampleLevelTeleporter* Portal = World->SpawnActor<ASampleLevelTeleporter>(PortalClass);
    if (!TestNotNull(TEXT("Spawned portal"), Portal))
    {
        return false;
    }

    if (const FObjectPropertyBase* TriggerProperty = FindFProperty<FObjectPropertyBase>(PortalClass, TEXT("Trigger")))
    {
        if (UBoxComponent* Box = Cast<UBoxComponent>(TriggerProperty->GetObjectPropertyValue_InContainer(Portal)))
        {
            Box->SetBoxExtent(FVector(15.0f, 15.0f, 20.0f));
            Portal->DispatchBeginPlay();
            const FVector Extent = Box->GetUnscaledBoxExtent();
            TestTrue(TEXT("Narrow box trigger X extent is widened to >= 42 cm"), Extent.X >= 42.0f);
            TestTrue(TEXT("Narrow box trigger Y extent is widened to >= 42 cm"), Extent.Y >= 42.0f);
        }
    }

    return true;
}

#endif
