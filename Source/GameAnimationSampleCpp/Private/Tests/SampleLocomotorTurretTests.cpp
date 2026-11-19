#include "Examples/SampleLocomotorExample.h"

#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FSampleLocomotorTurretReplicationTest,
    "GameAnimationSampleCpp.Migration.LocomotorTurretReplication",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FSampleLocomotorTurretReplicationTest::RunTest(const FString& Parameters)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Transient game world"), World))
    {
        return false;
    }
    ON_SCOPE_EXIT { World->DestroyWorld(false); };
    World->InitializeActorsForPlay(FURL());
    World->BeginPlay();

    UClass* WalkerClass = LoadClass<ASampleLocomotorWalker>(nullptr,
        TEXT("/Game/IsolatedExamples/Locomotor/BP_Walker.BP_Walker_C"));
    if (!TestNotNull(TEXT("BP_Walker class"), WalkerClass))
    {
        return false;
    }

    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    auto* Walker = World->SpawnActor<ASampleLocomotorWalker>(
        WalkerClass, FVector(0.0, 0.0, 100.0), FRotator(0.0, 135.0, 0.0), Params);
    if (!TestNotNull(TEXT("Spawned BP_Walker"), Walker))
    {
        return false;
    }

    // Without a controller (simulated proxy path), GetTurretAimRotation returns GetBaseAimRotation
    // carrying replicated actor yaw and RemoteViewPitch instead of zero ControlRotation.
    Walker->SetRemoteViewPitch(25.0f);
    const FRotator Aim = Walker->GetTurretAimRotation();
    TestEqual(TEXT("Simulated walker aim yaw preserves actor rotation"), Aim.Yaw, 135.0, 1.0);
    TestTrue(TEXT("Simulated walker aim pitch reflects RemoteViewPitch"), FMath::Abs(Aim.Pitch - 25.0) < 3.0);

    return true;
}

#endif
