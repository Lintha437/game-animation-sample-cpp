#include "Blueprints/SampleNativeStructMigrationLibrary.h"

#include "Camera/SampleCameraStateLibrary.h"
#include "Camera/SampleCameraStateTypes.h"
#include "Chooser.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "EnumColumn.h"
#include "K2Node_CallFunction.h"
#include "K2Node_EditablePinBase.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_Message.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/PackageName.h"
#include "Serialization/ArchiveUObject.h"
#include "StructUtils/UserDefinedStruct.h"
#include "Traversal/SampleTraversalComponent.h"
#include "Traversal/SampleTraversalTypes.h"
#include "UObject/SavePackage.h"

namespace
{
    bool SaveAssetPackage(UObject& Asset)
    {
        UPackage* Package = Asset.GetOutermost();
        if (!Package)
        {
            return false;
        }
        const FString PackageFilename = FPackageName::LongPackageNameToFilename(
            Package->GetName(),
            Asset.IsA<UWorld>() ? FPackageName::GetMapPackageExtension() : FPackageName::GetAssetPackageExtension());
        FSavePackageArgs Args;
        Args.TopLevelFlags = RF_Public | RF_Standalone;
        Args.SaveFlags = SAVE_NoError;
        return UPackage::SavePackage(Package, &Asset, *PackageFilename, Args);
    }

    bool UpdateChooserCameraTable(UScriptStruct* NativeCameraStruct)
    {
        auto* Chooser = LoadObject<UChooserTable>(nullptr, TEXT("/Game/Blueprints/Cameras/CHT_CameraRig.CHT_CameraRig"));
        if (!Chooser || !NativeCameraStruct)
        {
            return false;
        }

        bool bChanged = false;
        for (FInstancedStruct& Ctx : Chooser->ContextData)
        {
            if (auto* StructCtx = Ctx.GetMutablePtr<FContextObjectTypeStruct>())
            {
                if (StructCtx->Struct != NativeCameraStruct)
                {
                    StructCtx->Struct = NativeCameraStruct;
                    bChanged = true;
                }
            }
        }

        struct FColumnTarget
        {
            const TCHAR* OldPropertyPrefix;
            FName NewPropertyName;
            UEnum* NativeEnum;
        };
        const FColumnTarget Targets[] = {
            {TEXT("CameraStyle"), FName(TEXT("CameraStyle")), StaticEnum<ESampleCameraStyle>()},
            {TEXT("CameraMode"), FName(TEXT("CameraMode")), StaticEnum<ESampleCameraMode>()},
            {TEXT("MovementMode"), FName(TEXT("MovementMode")), StaticEnum<ESampleCameraMovementMode>()},
        };

        for (FInstancedStruct& ColStruct : Chooser->ColumnsStructs)
        {
            auto* EnumCol = ColStruct.GetMutablePtr<FEnumColumn>();
            auto* EnumProp = EnumCol ? EnumCol->InputValue.GetMutablePtr<FEnumContextProperty>() : nullptr;
            if (!EnumProp || EnumProp->Binding.PropertyBindingChain.IsEmpty())
            {
                continue;
            }
            const FString ChainLeaf = EnumProp->Binding.PropertyBindingChain.Last().ToString();
            for (const FColumnTarget& Target : Targets)
            {
                if (!ChainLeaf.StartsWith(Target.OldPropertyPrefix))
                {
                    continue;
                }
                if (EnumProp->Binding.Enum != Target.NativeEnum ||
                    EnumProp->Binding.PropertyBindingChain.Last() != Target.NewPropertyName)
                {
                    EnumProp->Binding.Enum = Target.NativeEnum;
                    EnumProp->Binding.PropertyBindingChain = {Target.NewPropertyName};
                    EnumProp->Binding.DisplayName = Target.NewPropertyName.ToString();
                    bChanged = true;
                }
                for (FChooserEnumRowData& Row : EnumCol->RowValues)
                {
                    const FName NativeName = Target.NativeEnum->GetNameByValue(Row.Value);
                    if (NativeName != NAME_None && Row.ValueName != NativeName)
                    {
                        Row.ValueName = NativeName;
                        bChanged = true;
                    }
                }
                if (Target.NativeEnum)
                {
                    const FName DefName = Target.NativeEnum->GetNameByValue(EnumCol->DefaultRowValue.Value);
                    if (DefName != NAME_None && EnumCol->DefaultRowValue.ValueName != DefName)
                    {
                        EnumCol->DefaultRowValue.ValueName = DefName;
                        bChanged = true;
                    }
                }
                break;
            }
        }

        if (bChanged)
        {
            Chooser->Modify();
            Chooser->Compile(true);
            Chooser->MarkPackageDirty();
            return SaveAssetPackage(*Chooser);
        }
        return true;
    }

    bool ReplacePinsStruct(UEdGraph* Graph, const UUserDefinedStruct* OldStruct, UScriptStruct* NewStruct)
    {
        if (!Graph || !OldStruct || !NewStruct)
        {
            return false;
        }
        bool bChanged = false;
        for (UEdGraphNode* Node : Graph->Nodes)
        {
            if (!Node)
            {
                continue;
            }
            if (auto* Editable = Cast<UK2Node_EditablePinBase>(Node))
            {
                for (const TSharedPtr<FUserPinInfo>& PinInfo : Editable->UserDefinedPins)
                {
                    if (PinInfo && PinInfo->PinType.PinCategory == UEdGraphSchema_K2::PC_Struct &&
                        PinInfo->PinType.PinSubCategoryObject == OldStruct)
                    {
                        PinInfo->PinType.PinSubCategoryObject = NewStruct;
                        bChanged = true;
                    }
                }
            }
            if (auto* Entry = Cast<UK2Node_FunctionEntry>(Node))
            {
                for (FBPVariableDescription& LocalVar : Entry->LocalVariables)
                {
                    if (LocalVar.VarType.PinCategory == UEdGraphSchema_K2::PC_Struct &&
                        LocalVar.VarType.PinSubCategoryObject == OldStruct)
                    {
                        LocalVar.VarType.PinSubCategoryObject = NewStruct;
                        bChanged = true;
                    }
                }
            }
            for (UEdGraphPin* Pin : Node->Pins)
            {
                if (Pin && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Struct &&
                    Pin->PinType.PinSubCategoryObject == OldStruct)
                {
                    Pin->PinType.PinSubCategoryObject = NewStruct;
                    bChanged = true;
                }
            }
        }
        return bChanged;
    }

    bool UpdateMemberVarType(UBlueprint& Blueprint, const UUserDefinedStruct* OldStruct, UScriptStruct* NewStruct)
    {
        bool bChanged = false;
        for (FBPVariableDescription& Var : Blueprint.NewVariables)
        {
            if (Var.VarType.PinCategory == UEdGraphSchema_K2::PC_Struct &&
                Var.VarType.PinSubCategoryObject == OldStruct)
            {
                Var.VarType.PinSubCategoryObject = NewStruct;
                Var.DefaultValue.Reset();
                bChanged = true;
            }
        }
        return bChanged;
    }

    bool SwapCallFunction(UEdGraph* Graph, const FName OldMemberName, UFunction* NewFunction,
        const TMap<FName, FName>& PinRenames, UScriptStruct* ReplacePinSubObjFrom = nullptr,
        UScriptStruct* ReplacePinSubObjTo = nullptr)
    {
        if (!Graph || !NewFunction)
        {
            return false;
        }
        bool bChanged = false;
        for (UEdGraphNode* Node : Graph->Nodes)
        {
            auto* Call = Cast<UK2Node_CallFunction>(Node);
            if (!Call || Call->FunctionReference.GetMemberName() != OldMemberName)
            {
                continue;
            }
            Call->Modify();
            Call->FunctionReference.SetFromField<UFunction>(NewFunction, false);
            for (const TPair<FName, FName>& Pair : PinRenames)
            {
                if (UEdGraphPin* Pin = Call->FindPin(Pair.Key))
                {
                    Pin->Modify();
                    Pin->PinName = Pair.Value;
                }
            }
            if (ReplacePinSubObjFrom && ReplacePinSubObjTo)
            {
                for (UEdGraphPin* Pin : Call->Pins)
                {
                    if (Pin && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Struct &&
                        Pin->PinType.PinSubCategoryObject == ReplacePinSubObjFrom)
                    {
                        Pin->PinType.PinSubCategoryObject = ReplacePinSubObjTo;
                    }
                }
            }
            bChanged = true;
        }
        return bChanged;
    }

    bool RewireChooserNodes(UEdGraph* Graph, UScriptStruct* OldStruct, UScriptStruct* NewStruct)
    {
        if (!Graph || !NewStruct)
        {
            return false;
        }
        bool bChanged = false;
        for (UEdGraphNode* Node : Graph->Nodes)
        {
            if (!Node || !Node->GetClass()->GetName().Contains(TEXT("EvaluateChooser")))
            {
                continue;
            }
            TArray<UEdGraphPin*> OldLinks;
            bool bNeedsRewire = false;
            for (UEdGraphPin* Pin : Node->Pins)
            {
                if (!Pin || Pin->Direction != EGPD_Input)
                {
                    continue;
                }
                const bool bIsLegacy =
                    (OldStruct && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Struct &&
                        Pin->PinType.PinSubCategoryObject == OldStruct) ||
                    Pin->bOrphanedPin || Pin->PinName == TEXT("S_CharacterPropertiesForCamera");
                if (bIsLegacy)
                {
                    OldLinks.Append(Pin->LinkedTo);
                    Pin->BreakAllPinLinks(true);
                    bNeedsRewire = true;
                }
            }
            if (!bNeedsRewire)
            {
                continue;
            }

            Node->Modify();
            Node->ReconstructNode();

            UEdGraphPin* NewStructPin = nullptr;
            for (UEdGraphPin* Pin : Node->Pins)
            {
                if (Pin && !Pin->bOrphanedPin && Pin->Direction == EGPD_Input &&
                    Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Struct &&
                    Pin->PinType.PinSubCategoryObject == NewStruct)
                {
                    NewStructPin = Pin;
                    break;
                }
            }
            if (NewStructPin)
            {
                const UEdGraphSchema* Schema = Graph->GetSchema();
                for (UEdGraphPin* Peer : OldLinks)
                {
                    Schema->TryCreateConnection(Peer, NewStructPin);
                }
            }
            bChanged = true;
        }
        return bChanged;
    }

    void GatherAllGraphs(UBlueprint& Blueprint, TArray<UEdGraph*>& OutGraphs)
    {
        Blueprint.GetAllGraphs(OutGraphs);
    }

    bool CompileAndSaveBlueprint(UBlueprint& Blueprint)
    {
        FBlueprintEditorUtils::ConformImplementedInterfaces(&Blueprint);
        FBlueprintEditorUtils::RefreshAllNodes(&Blueprint);
        FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(&Blueprint);
        FKismetEditorUtilities::CompileBlueprint(&Blueprint);
        if (Blueprint.Status == BS_Error)
        {
            UE_LOG(LogTemp, Error, TEXT("Blueprint %s compiled with errors"), *Blueprint.GetPathName());
            return false;
        }
        Blueprint.MarkPackageDirty();
        return SaveAssetPackage(Blueprint);
    }
}

bool USampleNativeStructMigrationLibrary::MigrateCameraAndTraversalNativeStructs()
{
    auto* OldCameraStruct = LoadObject<UUserDefinedStruct>(nullptr,
        TEXT("/Game/Blueprints/Data/S_CharacterPropertiesForCamera.S_CharacterPropertiesForCamera"));
    auto* OldTraversalStruct = LoadObject<UUserDefinedStruct>(nullptr,
        TEXT("/Game/Blueprints/Data/S_TraversalCheckInputs.S_TraversalCheckInputs"));
    UScriptStruct* NativeCameraStruct = FSampleCharacterPropertiesForCamera::StaticStruct();
    UScriptStruct* NativeTraversalStruct = FSampleTraversalCheckInputs::StaticStruct();

    if (!UpdateChooserCameraTable(NativeCameraStruct))
    {
        return false;
    }

    UFunction* BuildCamFn = USampleCameraStateLibrary::StaticClass()->FindFunctionByName(TEXT("BuildNativeCameraProperties"));
    UFunction* PrepCamFn = USampleCameraStateLibrary::StaticClass()->FindFunctionByName(TEXT("PrepareNativeCameraSelection"));
    UFunction* CrouchCamFn = USampleCameraStateLibrary::StaticClass()->FindFunctionByName(TEXT("ShouldActivateNativeCrouchRig"));
    UFunction* BuildTravFn = USampleTraversalComponent::StaticClass()->FindFunctionByName(TEXT("BuildNativeTraversalInputs"));
    UFunction* EvalTravFn = USampleTraversalComponent::StaticClass()->FindFunctionByName(TEXT("EvaluateNativeTraversalClearance"));

    if (!BuildCamFn || !PrepCamFn || !CrouchCamFn || !BuildTravFn || !EvalTravFn)
    {
        return false;
    }

    const TCHAR* TargetPaths[] = {
        TEXT("/Game/Blueprints/BPI_SandboxCharacter_Pawn.BPI_SandboxCharacter_Pawn"),
        TEXT("/Game/Blueprints/AC_TraversalLogic.AC_TraversalLogic"),
        TEXT("/Game/Blueprints/SandboxCharacter_CMC.SandboxCharacter_CMC"),
        TEXT("/Game/Blueprints/SandboxCharacter_Mover.SandboxCharacter_Mover"),
        TEXT("/Game/Blueprints/SandboxCharacter_Mover_Ragdoll.SandboxCharacter_Mover_Ragdoll"),
        TEXT("/Game/Blueprints/Cameras/CameraDirector_SandboxCharacter.CameraDirector_SandboxCharacter"),
    };

    for (const TCHAR* AssetPath : TargetPaths)
    {
        UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, AssetPath);
        if (!Blueprint)
        {
            return false;
        }
        bool bModified = false;
        if (OldCameraStruct)
        {
            bModified |= UpdateMemberVarType(*Blueprint, OldCameraStruct, NativeCameraStruct);
        }
        if (OldTraversalStruct)
        {
            bModified |= UpdateMemberVarType(*Blueprint, OldTraversalStruct, NativeTraversalStruct);
        }

        TArray<UEdGraph*> Graphs;
        GatherAllGraphs(*Blueprint, Graphs);
        for (UEdGraph* Graph : Graphs)
        {
            if (OldCameraStruct)
            {
                bModified |= ReplacePinsStruct(Graph, OldCameraStruct, NativeCameraStruct);
                bModified |= SwapCallFunction(Graph, TEXT("BuildImportedCameraProperties"), BuildCamFn,
                    {{TEXT("Properties"), FName(TEXT("ReturnValue"))}}, OldCameraStruct, NativeCameraStruct);
                bModified |= SwapCallFunction(Graph, TEXT("PrepareImportedCameraSelection"), PrepCamFn,
                    {{TEXT("SelectionProperties"), FName(TEXT("ReturnValue"))}}, OldCameraStruct, NativeCameraStruct);
                bModified |= SwapCallFunction(Graph, TEXT("ShouldActivateImportedCrouchRig"), CrouchCamFn,
                    {}, OldCameraStruct, NativeCameraStruct);
            }
            bModified |= RewireChooserNodes(Graph, OldCameraStruct, NativeCameraStruct);
            if (OldTraversalStruct)
            {
                bModified |= ReplacePinsStruct(Graph, OldTraversalStruct, NativeTraversalStruct);
                bModified |= SwapCallFunction(Graph, TEXT("BuildImportedTraversalInputs"), BuildTravFn,
                    {{TEXT("Inputs"), FName(TEXT("ReturnValue"))}}, OldTraversalStruct, NativeTraversalStruct);
                bModified |= SwapCallFunction(Graph, TEXT("EvaluateTraversalClearance"), EvalTravFn,
                    {}, OldTraversalStruct, NativeTraversalStruct);
            }
        }

        if (bModified || Blueprint->IsUpToDate() == false)
        {
            if (!CompileAndSaveBlueprint(*Blueprint))
            {
                return false;
            }
        }
    }

    return true;
}
