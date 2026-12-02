// Copyright Epic Games, Inc. All Rights Reserved.

#include "Characters/SampleCmcCharacter.h"
#include "Characters/SampleMoverCharacter.h"
#include "Characters/SampleMoverModes.h"
#include "Characters/SampleWaterPhysics.h"

#include "Components/BrushComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PhysicsVolume.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FSampleWaterSwimmingTest,
    "SampleLocomotion.Water.SwimmingAndBuoyancy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FSampleWaterSwimmingTest::RunTest(const FString& Parameters)
{
    // 1. Passive buoyancy damps fast plunge velocity toward gentle slow sinking.
    float PassiveVelZ = -550.0f;
    for (int32 Step = 0; Step < 30; ++Step)
    {
        PassiveVelZ = SampleWaterPhysics::ComputeSubmergedVerticalVelocity(PassiveVelZ, 1.0f / 60.0f, 150.0f, false);
    }
    TestTrue(TEXT("Fluid drag damps fast falling velocity into slow buoyant descent (> -120 cm/s)"),
        PassiveVelZ > -120.0f && PassiveVelZ <= 0.0f);

    float EquilibriumVelZ = 0.0f;
    for (int32 Step = 0; Step < 90; ++Step)
    {
        EquilibriumVelZ = SampleWaterPhysics::ComputeSubmergedVerticalVelocity(EquilibriumVelZ, 1.0f / 30.0f, 150.0f, false);
    }
    TestTrue(TEXT("Passive sinking converges near -42 cm/s terminal buoyancy speed"),
        FMath::IsNearlyEqual(EquilibriumVelZ, SampleWaterPhysics::PassiveSinkSpeedCmPerSec, 3.0f));

    // 2. Holding Spacebar (jump) reverses sink smoothly into upward floating.
    float RisingVelZ = EquilibriumVelZ;
    for (int32 Step = 0; Step < 30; ++Step)
    {
        RisingVelZ = SampleWaterPhysics::ComputeSubmergedVerticalVelocity(RisingVelZ, 1.0f / 30.0f, 150.0f, true);
    }
    TestTrue(TEXT("Holding jump in deep water ascends toward +210 cm/s"),
        RisingVelZ > 175.0f && RisingVelZ <= SampleWaterPhysics::UpwardFloatSpeedCmPerSec + 1.0f);

    const float SurfaceCappedVelZ = SampleWaterPhysics::ComputeSubmergedVerticalVelocity(180.0f, 0.05f, 0.0f, true);
    TestTrue(TEXT("Ascent tapers smoothly as character reaches the water surface"), SurfaceCappedVelZ < 180.0f);

    // 3. Mover swimming mode wires exit transition and CMC initializes water buoyancy parameters.
    const USampleMoverSwimmingMode* SwimCdo = GetDefault<USampleMoverSwimmingMode>();
    TestNotNull(TEXT("USampleMoverSwimmingMode CDO exists"), SwimCdo);
    const bool bHasExitTransition = SwimCdo && SwimCdo->Transitions.ContainsByPredicate(
        [](const TObjectPtr<UBaseMovementModeTransition>& T)
        {
            return T && T->IsA<USampleMoverExitWaterTransition>();
        });
    TestTrue(TEXT("USampleMoverSwimmingMode registers USampleMoverExitWaterTransition"), bHasExitTransition);

    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Transient world created"), World))
    {
        return false;
    }
    ON_SCOPE_EXIT { World->DestroyWorld(false); };
    World->InitializeActorsForPlay(FURL());
    World->BeginPlay();

    if (ASampleCmcCharacter* CmcChar = World->SpawnActor<ASampleCmcCharacter>(FVector(0.0, 0.0, 200.0), FRotator::ZeroRotator))
    {
        CmcChar->InitializeCmcRuntime();
        const UCharacterMovementComponent* CMC = CmcChar->GetCharacterMovement();
        TestTrue(TEXT("CMC runtime initializes gentle sink buoyancy (< 1.0)"), CMC && FMath::IsNearlyEqual(CMC->Buoyancy, 0.88f, 0.02f));
        TestTrue(TEXT("CMC runtime configures swim planar speed"), CMC && FMath::IsNearlyEqual(CMC->MaxSwimSpeed, SampleWaterPhysics::SwimPlanarSpeedCmPerSec, 1.0f));
    }

    if (ASampleMoverCharacter* MoverChar = World->SpawnActor<ASampleMoverCharacter>(FVector(300.0, 0.0, 200.0), FRotator::ZeroRotator))
    {
        FSampleWaterSubmersionState OutWater;
        TestFalse(TEXT("Character outside any water body or volume reports dry state"),
            SampleWaterPhysics::QueryActorWaterSubmersion(*MoverChar, OutWater));
    }

    return true;
}

#endif
