#if WITH_DEV_AUTOMATION_TESTS

#include "DefaultMovementSet/CharacterMoverComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "MoverDataModelTypes.h"
#include "Camera/SampleCameraStateLibrary.h"
#include "Camera/SampleCameraStateTypes.h"
#include "UObject/StructOnScope.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FSampleCameraStateTest,
    "GameAnimationSampleCpp.Migration.CameraCharacterState",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FSampleCameraStateTest::RunTest(const FString& Parameters)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Transient game world"), World))
    {
        return false;
    }
    ON_SCOPE_EXIT { World->DestroyWorld(false); };
    World->InitializeActorsForPlay(FURL());
    const auto Spawn = [World](const TCHAR* ClassPath)
    {
        UClass* Class = LoadClass<APawn>(nullptr, ClassPath);
        FActorSpawnParameters SpawnParams;
        SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        return Class ? World->SpawnActor<APawn>(Class, FTransform::Identity, SpawnParams) : nullptr;
    };
    const auto Verify = [this](APawn& Pawn, uint8 Style, uint8 Mode, uint8 Gait, uint8 Stance, ESampleCameraMovementMode ExpectedMode)
    {
        UFunction* Query = Pawn.FindFunction(TEXT("Get_PropertiesForCamera"));
        const auto* Return = Query ? CastField<FStructProperty>(Query->GetReturnProperty()) : nullptr;
        if (!TestTrue(TEXT("Pawn camera interface returns native FSampleCharacterPropertiesForCamera"),
            Return && Return->Struct == FSampleCharacterPropertiesForCamera::StaticStruct()))
        {
            return;
        }
        FStructOnScope Args(Query);
        Pawn.ProcessEvent(Query, Args.GetStructMemory());
        const auto* Data = Return->ContainerPtrToValuePtr<FSampleCharacterPropertiesForCamera>(Args.GetStructMemory());
        if (TestNotNull(TEXT("Camera properties result pointer"), Data))
        {
            TestEqual(Pawn.GetName() + TEXT(" CameraStyle"), static_cast<uint8>(Data->CameraStyle), Style);
            TestEqual(Pawn.GetName() + TEXT(" CameraMode"), static_cast<uint8>(Data->CameraMode), Mode);
            TestEqual(Pawn.GetName() + TEXT(" Gait"), static_cast<uint8>(Data->Gait), Gait);
            TestEqual(Pawn.GetName() + TEXT(" Stance"), static_cast<uint8>(Data->Stance), Stance);
            TestEqual(Pawn.GetName() + TEXT(" MovementMode"), static_cast<uint8>(Data->MovementMode),
                static_cast<uint8>(ExpectedMode));
        }
    };

    auto* Cmc = Cast<ACharacter>(Spawn(TEXT("/Game/Blueprints/SandboxCharacter_CMC.SandboxCharacter_CMC_C")));
    const auto* CmcGait = Cmc ? FindFProperty<FByteProperty>(Cmc->GetClass(), TEXT("Gait")) : nullptr;
    const auto* Style = Cmc ? FindFProperty<FByteProperty>(Cmc->GetClass(), TEXT("CameraStyle")) : nullptr;
    const auto* Input = Cmc ? FindFProperty<FStructProperty>(Cmc->GetClass(), TEXT("CharacterInputState")) : nullptr;
    const auto* Aim = Input ? FindFProperty<FBoolProperty>(Input->Struct,
        TEXT("WantsToAim_7_3A4AA0AA4DE529A3B213E68BECD246F8")) : nullptr;
    const auto* Strafe = Input ? FindFProperty<FBoolProperty>(Input->Struct,
        TEXT("WantsToStrafe_5_64E842184F7691CD179DFCBA7158A4D9")) : nullptr;
    if (!TestTrue(TEXT("CMC camera inputs"), Cmc && CmcGait && Style && Aim && Strafe))
    {
        return false;
    }
    void* InputData = Input->ContainerPtrToValuePtr<void>(Cmc);
    for (uint8 Mask = 0; Mask < 4; ++Mask)
    {
        const bool bAim = (Mask & 1) != 0;
        const bool bStrafe = (Mask & 2) != 0;
        Aim->SetPropertyValue_InContainer(InputData, bAim);
        Strafe->SetPropertyValue_InContainer(InputData, bStrafe);
        CmcGait->SetPropertyValue_InContainer(Cmc, Mask % 3);
        Style->SetPropertyValue_InContainer(Cmc, (Mask + 1) % 3);
        Cmc->bIsCrouched = bStrafe;
        Cmc->GetCharacterMovement()->MovementMode = bAim ? MOVE_Falling : MOVE_Walking;
        Verify(*Cmc, (Mask + 1) % 3, bAim ? 2 : bStrafe ? 1 : 0, Mask % 3, bStrafe ? 1 : 0,
            ESampleCameraMovementMode::OnGround);
    }

    APawn* Mover = Spawn(TEXT("/Game/Blueprints/SandboxCharacter_Mover.SandboxCharacter_Mover_C"));
    auto* CharacterMover = Mover ? Mover->FindComponentByClass<UCharacterMoverComponent>() : nullptr;
    const auto* Pre = Mover ? FindFProperty<FStructProperty>(Mover->GetClass(), TEXT("MoverCustomInputs_PreSim")) : nullptr;
    const auto* Post = Mover ? FindFProperty<FStructProperty>(Mover->GetClass(), TEXT("MoverCustomInputs_PostSim")) : nullptr;
    const auto* TwinStick = Mover ? FindFProperty<FBoolProperty>(Mover->GetClass(), TEXT("TwinStickMode")) : nullptr;
    const auto* Gait = Post ? FindFProperty<FByteProperty>(Post->Struct,
        TEXT("Gait_5_13BB29FB446593C2412547A541C4C00B")) : nullptr;
    const auto* Rotation = Post ? FindFProperty<FByteProperty>(Post->Struct,
        TEXT("RotationMode_11_A4BE1D7943913AA41D3A5BB9A6A7B0A9")) : nullptr;
    const auto* Component = Mover ? FindFProperty<FObjectPropertyBase>(Mover->GetClass(), TEXT("CharacterMover")) : nullptr;
    if (!TestTrue(TEXT("Mover camera inputs"), CharacterMover && Pre && Post && Pre->SameType(Post) &&
        TwinStick && Gait && Rotation && Component))
    {
        return false;
    }
    for (const bool bFalling : {false, true})
    {
        FMoverSyncState State = CharacterMover->GetSyncState();
        State.MovementMode = bFalling ? TEXT("Falling") : TEXT("Walking");
        State.SyncStateCollection.FindOrAddMutableDataByType<FMoverDefaultSyncState>();
        CharacterMover->OnSimulationStateInitialized(State, FMoverAuxStateContext());
        for (uint8 Value = 0; Value < 3; ++Value)
        {
            void* PreData = Pre->ContainerPtrToValuePtr<void>(Mover);
            void* PostData = Post->ContainerPtrToValuePtr<void>(Mover);
            Gait->SetPropertyValue_InContainer(PreData, (Value + 1) % 3);
            Rotation->SetPropertyValue_InContainer(PreData, (Value + 2) % 3);
            Gait->SetPropertyValue_InContainer(PostData, Value);
            Rotation->SetPropertyValue_InContainer(PostData, Value);
            for (const bool bTwinStick : {false, true})
            {
                TwinStick->SetPropertyValue_InContainer(Mover, bTwinStick);
                Verify(*Mover, 2, bTwinStick ? 3 : Value, Value, 0,
                    bFalling ? ESampleCameraMovementMode::InAir : ESampleCameraMovementMode::OnGround);
            }
        }
    }
    UObject* MovementReference = Component->GetObjectPropertyValue_InContainer(Mover);
    Component->SetObjectPropertyValue_InContainer(Mover, nullptr);
    Verify(*Mover, 2, 0, 0, 0, ESampleCameraMovementMode::OnGround);
    Component->SetObjectPropertyValue_InContainer(Mover, MovementReference);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FSampleCameraSelectionPolicyTest,
    "GameAnimationSampleCpp.Migration.CameraSelectionPolicy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FSampleCameraSelectionPolicyTest::RunTest(const FString& Parameters)
{
    const UEnum* StyleEnum = StaticEnum<ESampleCameraStyle>();
    if (!TestNotNull(TEXT("Native camera style enum"), StyleEnum))
    {
        return false;
    }

    FSampleCharacterPropertiesForCamera Source;
    Source.CameraStyle = ESampleCameraStyle::Far;
    Source.CameraMode = ESampleCameraMode::TwinStick;
    Source.Gait = ESampleCameraGait::Sprint;
    Source.Stance = ESampleCameraStance::Crouch;
    Source.MovementMode = ESampleCameraMovementMode::Flying;

    const int32 Styles[] = {MIN_int32, -257, -256, -1, 0, 1, 2, 3, 4, 5, 255, 256, 257, 259, MAX_int32};
    for (const int32 Style : Styles)
    {
        const FString Context = FString::Printf(TEXT("Camera style %d: "), Style);
        const uint8 Byte = static_cast<uint8>(Style);
        const uint8 ExpectedStyle = StyleEnum->IsValidEnumValueOrBitfield(Byte) ? Byte :
            static_cast<uint8>(StyleEnum->GetMaxEnumValue());
        const FSampleCharacterPropertiesForCamera Selection =
            USampleCameraStateLibrary::BuildNativeCameraSelection(Source, Style);
        TestEqual(Context + TEXT("selection receives expected style"),
            static_cast<uint8>(Selection.CameraStyle), ExpectedStyle);
        TestEqual(Context + TEXT("preserves CameraMode"),
            static_cast<uint8>(Selection.CameraMode), static_cast<uint8>(Source.CameraMode));
        TestEqual(Context + TEXT("preserves Gait"),
            static_cast<uint8>(Selection.Gait), static_cast<uint8>(Source.Gait));
        TestEqual(Context + TEXT("preserves Stance"),
            static_cast<uint8>(Selection.Stance), static_cast<uint8>(Source.Stance));
        TestEqual(Context + TEXT("preserves MovementMode"),
            static_cast<uint8>(Selection.MovementMode), static_cast<uint8>(Source.MovementMode));
        TestEqual(Context + TEXT("crouch eligibility uses original integer"),
            USampleCameraStateLibrary::IsCrouchRigEligible(Style, 1), Style != 3);
        TestFalse(Context + TEXT("standing excludes crouch rig"),
            USampleCameraStateLibrary::IsCrouchRigEligible(Style, 0));
        TestFalse(Context + TEXT("unknown stance excludes crouch rig"),
            USampleCameraStateLibrary::IsCrouchRigEligible(Style, 255));
    }
    return true;
}

#endif
