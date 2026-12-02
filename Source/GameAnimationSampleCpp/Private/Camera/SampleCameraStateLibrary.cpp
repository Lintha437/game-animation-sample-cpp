#include "Camera/SampleCameraStateLibrary.h"

#include "DefaultMovementSet/CharacterMoverComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/KismetNodeHelperLibrary.h"
#include "Characters/SampleCmcCharacter.h"
#include "Characters/SampleMoverCharacter.h"
#include "StructUtils/UserDefinedStruct.h"
#include "UObject/UnrealType.h"
#include "Utilities/SamplePropertyAccess.h"

namespace
{
    constexpr TCHAR CameraStyleCVar[] = TEXT("DDCvar.CameraStyle");

    int32 ReadCameraStyleCVar()
    {
        static IConsoleVariable* CachedVar = nullptr;
        if (!CachedVar)
        {
            CachedVar = IConsoleManager::Get().FindConsoleVariable(CameraStyleCVar);
        }
        return CachedVar ? CachedVar->GetInt() : 0;
    }

    bool IsCameraPropertiesStruct(const UScriptStruct* Struct)
    {
        return Struct && Struct->IsA<UUserDefinedStruct>() &&
            Struct->GetFName() == TEXT("S_CharacterPropertiesForCamera");
    }

    void WriteCameraState(const UScriptStruct& Struct, void* Data, uint8 Mode, uint8 Gait, bool bCrouching)
    {
        if (const auto* Field = SamplePropertyAccess::FindCachedProperty<FByteProperty>(&Struct, TEXT("CameraMode_6_A59B5561435DC3553D7444B49C47015A")))
        {
            Field->SetPropertyValue_InContainer(Data, Mode);
        }
        if (const auto* Field = SamplePropertyAccess::FindCachedProperty<FByteProperty>(&Struct, TEXT("Gait_23_479D639548BC1B9BF402EEAB5E71E3C3")))
        {
            Field->SetPropertyValue_InContainer(Data, Gait);
        }
        if (const auto* Field = SamplePropertyAccess::FindCachedProperty<FByteProperty>(&Struct, TEXT("Stance_10_65A83BF64BE8EDFA2FA9FC817B1ECD53")))
        {
            Field->SetPropertyValue_InContainer(Data, bCrouching ? 1 : 0);
        }
    }

    void SampleCameraState(const UUserDefinedStruct& Struct, void* Data, const APawn* Pawn)
    {
        // CMC leaves movement mode at its authored default. Mover does the same for camera style.
        Struct.CopyScriptStruct(Data, Struct.GetDefaultInstance());
        if (const auto* Cmc = Cast<ASampleCmcCharacter>(Pawn))
        {
            const auto* Movement = Cmc->GetCharacterMovement();
            WriteCameraState(Struct, Data, Cmc->GetAuthoredCameraModeValue(), Cmc->GetAuthoredGaitValue(),
                Movement && Movement->IsCrouching());
            if (const auto* Field = SamplePropertyAccess::FindCachedProperty<FByteProperty>(&Struct, TEXT("CameraStyle_9_3AB8E4E240527073591DBC8A5CC26A59")))
            {
                Field->SetPropertyValue_InContainer(Data, Cmc->GetAuthoredCameraStyleValue());
            }
        }
        else if (const auto* Mover = Cast<ASampleMoverCharacter>(Pawn))
        {
            const auto* Field = SamplePropertyAccess::FindCachedProperty<FObjectPropertyBase>(Mover->GetClass(), TEXT("CharacterMover"));
            const auto* Movement = Field ? Cast<UCharacterMoverComponent>(Field->GetObjectPropertyValue_InContainer(Mover)) : nullptr;
            if (!IsValid(Movement))
            {
                return;
            }
            WriteCameraState(Struct, Data, Mover->GetAuthoredCameraModeValue(), Mover->GetAuthoredGaitValue(),
                Movement->IsCrouching());
            if (const auto* Mode = SamplePropertyAccess::FindCachedProperty<FByteProperty>(&Struct, TEXT("MovementMode_29_9179014C47EBE85BE880F78CB6E2E69D")))
            {
                Mode->SetPropertyValue_InContainer(Data, Mover->ResolveMovementModeValue());
            }
        }
    }
}

FSampleCharacterPropertiesForCamera USampleCameraStateLibrary::BuildNativeCameraProperties(const APawn* Pawn)
{
    FSampleCharacterPropertiesForCamera Result;
    if (const auto* Cmc = Cast<ASampleCmcCharacter>(Pawn))
    {
        const auto* Movement = Cmc->GetCharacterMovement();
        Result.CameraMode = static_cast<ESampleCameraMode>(Cmc->GetAuthoredCameraModeValue());
        Result.Gait = static_cast<ESampleCameraGait>(Cmc->GetAuthoredGaitValue());
        Result.Stance = (Movement && Movement->IsCrouching())
            ? ESampleCameraStance::Crouch
            : ESampleCameraStance::Stand;
        Result.CameraStyle = static_cast<ESampleCameraStyle>(Cmc->GetAuthoredCameraStyleValue());
    }
    else if (const auto* Mover = Cast<ASampleMoverCharacter>(Pawn))
    {
        // Preserve Mover's authored Far (2) camera style when the component is valid or missing.
        Result.CameraStyle = ESampleCameraStyle::Far;
        const auto* Field = SamplePropertyAccess::FindCachedProperty<FObjectPropertyBase>(
            Mover->GetClass(), TEXT("CharacterMover"));
        const auto* Movement = Field
            ? Cast<UCharacterMoverComponent>(Field->GetObjectPropertyValue_InContainer(Mover))
            : nullptr;
        if (!IsValid(Movement))
        {
            return Result;
        }
        Result.CameraMode = static_cast<ESampleCameraMode>(Mover->GetAuthoredCameraModeValue());
        Result.Gait = static_cast<ESampleCameraGait>(Mover->GetAuthoredGaitValue());
        Result.Stance = Movement->IsCrouching() ? ESampleCameraStance::Crouch : ESampleCameraStance::Stand;
        Result.MovementMode = static_cast<ESampleCameraMovementMode>(Mover->ResolveMovementModeValue());
    }
    return Result;
}

FSampleCharacterPropertiesForCamera USampleCameraStateLibrary::BuildNativeCameraSelection(
    const FSampleCharacterPropertiesForCamera& Source, int32 CameraStyle)
{
    FSampleCharacterPropertiesForCamera Selection = Source;
    const UEnum* StyleEnum = StaticEnum<ESampleCameraStyle>();
    const uint8 ValidStyle = StyleEnum
        ? UKismetNodeHelperLibrary::GetValidValue(StyleEnum, static_cast<uint8>(CameraStyle))
        : static_cast<uint8>(ESampleCameraStyle::Close);
    Selection.CameraStyle = static_cast<ESampleCameraStyle>(ValidStyle);
    return Selection;
}

FSampleCharacterPropertiesForCamera USampleCameraStateLibrary::PrepareNativeCameraSelection(
    const FSampleCharacterPropertiesForCamera& CharacterProperties)
{
    return BuildNativeCameraSelection(CharacterProperties, ReadCameraStyleCVar());
}

bool USampleCameraStateLibrary::ShouldActivateNativeCrouchRig(
    const FSampleCharacterPropertiesForCamera& CharacterProperties)
{
    return IsCrouchRigEligible(ReadCameraStyleCVar(), static_cast<uint8>(CharacterProperties.Stance));
}

void USampleCameraStateLibrary::BuildImportedCameraProperties(const APawn*, int32&)
{
    checkNoEntry();
}

DEFINE_FUNCTION(USampleCameraStateLibrary::execBuildImportedCameraProperties)
{
    P_GET_OBJECT(APawn, Pawn);
    Stack.MostRecentProperty = nullptr;
    Stack.MostRecentPropertyAddress = nullptr;
    Stack.StepCompiledIn<FStructProperty>(nullptr);
    const auto* Property = CastField<FStructProperty>(Stack.MostRecentProperty);
    const auto* Struct = Property ? Cast<UUserDefinedStruct>(Property->Struct.Get()) : nullptr;
    void* Data = Stack.MostRecentPropertyAddress;
    P_FINISH;

    P_NATIVE_BEGIN;
    if (Data && Struct && Struct->GetFName() == TEXT("S_CharacterPropertiesForCamera"))
    {
        SampleCameraState(*Struct, Data, Pawn);
    }
    P_NATIVE_END;
}

bool USampleCameraStateLibrary::BuildCameraSelection(const UScriptStruct& Struct,
    const void* CharacterProperties, void* SelectionProperties, int32 CameraStyle)
{
    const auto* Style = SamplePropertyAccess::FindCachedProperty<FByteProperty>(&Struct,
        TEXT("CameraStyle_9_3AB8E4E240527073591DBC8A5CC26A59"));
    const UEnum* StyleEnum = Style ? Style->GetIntPropertyEnum() : nullptr;
    if (!IsCameraPropertiesStruct(&Struct) || !CharacterProperties || !SelectionProperties || !StyleEnum)
    {
        return false;
    }

    if (CharacterProperties != SelectionProperties)
    {
        Struct.CopyScriptStruct(SelectionProperties, CharacterProperties);
    }
    Style->SetPropertyValue_InContainer(SelectionProperties,
        UKismetNodeHelperLibrary::GetValidValue(StyleEnum, static_cast<uint8>(CameraStyle)));
    return true;
}

bool USampleCameraStateLibrary::IsCrouchRigEligible(int32 CameraStyle, uint8 Stance)
{
    return CameraStyle != 3 && Stance == 1;
}

void USampleCameraStateLibrary::PrepareImportedCameraSelection(const int32&, int32&)
{
    checkNoEntry();
}

DEFINE_FUNCTION(USampleCameraStateLibrary::execPrepareImportedCameraSelection)
{
    Stack.MostRecentProperty = nullptr;
    Stack.MostRecentPropertyAddress = nullptr;
    Stack.StepCompiledIn<FStructProperty>(nullptr);
    const auto* Input = CastField<FStructProperty>(Stack.MostRecentProperty);
    const void* InputData = Stack.MostRecentPropertyAddress;

    Stack.MostRecentProperty = nullptr;
    Stack.MostRecentPropertyAddress = nullptr;
    Stack.StepCompiledIn<FStructProperty>(nullptr);
    const auto* Output = CastField<FStructProperty>(Stack.MostRecentProperty);
    void* OutputData = Stack.MostRecentPropertyAddress;
    P_FINISH;

    P_NATIVE_BEGIN;
    if (Input && Output && Input->Struct == Output->Struct && IsCameraPropertiesStruct(Input->Struct))
    {
        BuildCameraSelection(*Input->Struct, InputData, OutputData, ReadCameraStyleCVar());
    }
    P_NATIVE_END;
}

bool USampleCameraStateLibrary::ShouldActivateImportedCrouchRig(const int32&)
{
    checkNoEntry();
    return false;
}

DEFINE_FUNCTION(USampleCameraStateLibrary::execShouldActivateImportedCrouchRig)
{
    Stack.MostRecentProperty = nullptr;
    Stack.MostRecentPropertyAddress = nullptr;
    Stack.StepCompiledIn<FStructProperty>(nullptr);
    const auto* Input = CastField<FStructProperty>(Stack.MostRecentProperty);
    const void* Data = Stack.MostRecentPropertyAddress;
    P_FINISH;

    P_NATIVE_BEGIN;
    bool bEligible = false;
    if (Input && Data && IsCameraPropertiesStruct(Input->Struct))
    {
        const auto* Stance = SamplePropertyAccess::FindCachedProperty<FByteProperty>(Input->Struct,
            TEXT("Stance_10_65A83BF64BE8EDFA2FA9FC817B1ECD53"));
        if (Stance)
        {
            bEligible = IsCrouchRigEligible(ReadCameraStyleCVar(),
                Stance->GetPropertyValue_InContainer(Data));
        }
    }
    *static_cast<bool*>(RESULT_PARAM) = bEligible;
    P_NATIVE_END;
}
