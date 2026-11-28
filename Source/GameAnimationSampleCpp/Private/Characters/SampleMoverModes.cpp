#include "Characters/SampleMoverModes.h"
#include "Characters/SampleMoverCharacter.h"
#include "Characters/SamplePawnPushComponent.h"
#include "Characters/SampleWaterPhysics.h"

#include "Components/CapsuleComponent.h"
#include "Components/SceneComponent.h"
#include "DefaultMovementSet/CharacterMoverComponent.h"
#include "DefaultMovementSet/Settings/StanceSettings.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameplayTagContainer.h"
#include "Kismet/BlueprintSpringMathLibrary.h"
#include "Kismet/KismetSystemLibrary.h"
#include "MoveLibrary/MovementUtils.h"
#include "MoverDataModelTypes.h"
#include "MoverSimulationTypes.h"
#include "UObject/UnrealType.h"
#include "UserDefinedStructSupport.h"
#include "Utilities/SamplePropertyAccess.h"

namespace
{
    const FName LocomotionInputType(TEXT("S_MoverCustomInputs"));
    const FName RagdollInputType(TEXT("S_MoverCustomInputs_Ragdoll"));
    const FName RagdollModeTransformField(TEXT("RagdollTransform_33_5FE542414D593629259855B867DEA655"));

    const FInstancedStruct* FindSampleMoverModeInput(const FMoverDataCollection& Command, FName TypeName = LocomotionInputType)
    {
        for (const TSharedPtr<FMoverDataStructBase>& Data : Command.GetDataArray())
        {
            if (!Data || Data->GetScriptStruct() != FMoverUserDefinedDataStruct::StaticStruct())
            {
                continue;
            }
            const auto& Snapshot = static_cast<const FMoverUserDefinedDataStruct&>(*Data).StructInstance;
            const UScriptStruct* Type = Snapshot.GetScriptStruct();
            if (Type && Type->GetFName() == TypeName)
            {
                return &Snapshot;
            }
        }
        return nullptr;
    }

    const FTransform* FindSampleRagdollModeTransform(const FMoverDataCollection& Command)
    {
        const auto* Snapshot = FindSampleMoverModeInput(Command, RagdollInputType);
        const auto* Field = Snapshot ? FindFProperty<FStructProperty>(Snapshot->GetScriptStruct(), RagdollModeTransformField) : nullptr;
        return Field && Field->Struct == TBaseStructure<FTransform>::Get()
            ? Field->ContainerPtrToValuePtr<FTransform>(Snapshot->GetMemory()) : nullptr;
    }

    constexpr int32 MoverLandingWindowAction = 0x4D4F5701;
    constexpr int32 MoverSlideBoostAction = 0x4D4F5702;
    const FName RotationOffsetField(TEXT("RotationOffset_14_9438753848B6A37A4F76569318195C60"));

    double ReadSampleModeNumber(const UStruct* Type, const void* Data, FName Name)
    {
        return SamplePropertyAccess::ReadNumber(Type, Data, Name);
    }

    double ReadSampleModeNumber(const UObject& Object, FName Name, double Fallback = 0.0)
    {
        return SamplePropertyAccess::ReadNumber(Object.GetClass(), &Object, Name, Fallback);
    }

    double ReadSampleModeNumber(const FInstancedStruct* Input, FName Name)
    {
        return Input ? SamplePropertyAccess::ReadNumber(Input->GetScriptStruct(), Input->GetMemory(), Name) : 0.0;
    }

    int64 ReadSampleModeGait(const FInstancedStruct* Input)
    {
        if (!Input)
        {
            return 0;
        }
        const auto* Field = Input->GetScriptStruct()->FindPropertyByName(TEXT("Gait_5_13BB29FB446593C2412547A541C4C00B"));
        return Field ? SamplePropertyAccess::ReadEnum(*Field, Field->ContainerPtrToValuePtr<void>(Input->GetMemory())) : 0;
    }

    bool ReadSampleModeFlag(const UObject& Object, FName Name, bool bFallback = false)
    {
        return SamplePropertyAccess::ReadBool(Object, Name, bFallback);
    }

    void SetSampleModeFlag(UObject& Object, FName Name, bool bValue)
    {
        SamplePropertyAccess::WriteBool(Object, Name, bValue);
    }

    FVector GetSampleFloorNormal(const UMoverComponent* Mover)
    {
        FHitResult Hit;
        if (Mover)
        {
            Mover->TryGetFloorCheckHitResult(Hit);
        }
        return Hit.Normal;
    }

    FQuat OffsetSampleMoverFacing(const FQuat& Facing, double CurrentOffset, const FInstancedStruct* Input)
    {
        const double Offset = FMath::Clamp(ReadSampleModeNumber(Input, RotationOffsetField),
            CurrentOffset - 179.0, CurrentOffset + 179.0);
        return FRotator(0.0, Offset, 0.0).Quaternion() * Facing;
    }

    double MapSampleModeRange(double Value, double InputMin, double InputMax, double OutputMin, double OutputMax)
    {
        return FMath::GetMappedRangeValueClamped(FVector2D(InputMin, InputMax), FVector2D(OutputMin, OutputMax), Value);
    }
}

void USampleMoverFallingMode::GenerateMove_Implementation(const FMoverSimContext& SimContext,
    const FMoverTickStartData& StartState, const FMoverTimeStep& TimeStep, FProposedMove& OutProposedMove) const
{
    Super::GenerateMove_Implementation(SimContext, StartState, TimeStep, OutProposedMove);
    const FMoverDataCollection& Command = StartState.InputCmd.InputCollection;
    const auto* Input = Command.FindDataByType<FCharacterDefaultInputs>();
    const auto* State = StartState.SyncState.SyncStateCollection.FindDataByType<FMoverDefaultSyncState>();
    FRotator Facing = Input ? Input->OrientationIntent.Rotation() : FRotator::ZeroRotator;
    Facing.Yaw += ReadSampleModeNumber(FindSampleMoverModeInput(Command), RotationOffsetField);
    const FRotator Current = State ? State->GetOrientation_BaseSpace() : FRotator::ZeroRotator;
    const UWorld* World = GetWorld();
    const float DeltaSeconds = World ? World->GetDeltaSeconds() : 0.0f;
    OutProposedMove.AngularVelocityDegrees = UMovementUtils::ComputeAngularVelocityDegrees(Current, Facing, DeltaSeconds, 300.0f);
}

FTransitionEvalResult USampleMoverEnterSlideTransition::Evaluate_Implementation(const FSimulationTickParams& Params) const
{
    const UMoverComponent* Mover = Params.MovingComps.MoverComponent.Get();
    static const FGameplayTag Crouching = FGameplayTag::RequestGameplayTag(TEXT("Mover.Stance.IsCrouching"), false);
    return Mover && Crouching.IsValid() && Mover->HasGameplayTag(Crouching, false) &&
        Params.ProposedMove.LinearVelocity.SizeSquared2D() > FMath::Square(380.0)
        ? FTransitionEvalResult(TEXT("Sliding")) : FTransitionEvalResult::NoTransition;
}

FTransitionEvalResult USampleMoverExitSlideTransition::Evaluate_Implementation(const FSimulationTickParams& Params) const
{
    const auto* Mover = Cast<UCharacterMoverComponent>(Params.MovingComps.MoverComponent.Get());
    return !Mover || !Mover->IsCrouching() || Params.ProposedMove.LinearVelocity.SizeSquared2D() <= FMath::Square(200.0)
        ? FTransitionEvalResult(TEXT("Walking")) : FTransitionEvalResult::NoTransition;
}

USampleMoverWalkingMode::USampleMoverWalkingMode()
{
    MaxSpeedOverride = -1.0f;
    Acceleration = 1000.0f;
    Deceleration = 1500.0f;
    TurningStrength = 8.0f;
    FacingSmoothingTime = 0.5f;
    SharedSettingsClasses.AddUnique(UStanceSettings::StaticClass());
    Transitions.Add(CreateDefaultSubobject<USampleMoverEnterSlideTransition>(TEXT("EnterSlideTransition")));
}

void USampleMoverWalkingMode::Activate(const FMoverEventContext& Context, FName PrevModeName,
    const FMoverSimContext& SimContext, const FMoverTickStartData& StartState, FMoverSyncState* OutSyncState,
    FMoverAuxStateContext* OutAuxState)
{
    Super::Activate(Context, PrevModeName, SimContext, StartState, OutSyncState, OutAuxState);
    if (!bSupportsAsync)
    {
        BeginMoverLandingWindow();
    }
}

void USampleMoverWalkingMode::Activate_External(const FMoverEventContext& Context)
{
    Super::Activate_External(Context);
    if (bSupportsAsync)
    {
        BeginMoverLandingWindow();
    }
}

void USampleMoverWalkingMode::BeginMoverLandingWindow()
{
    if (const auto* Mover = GetMoverComponent(); Mover && Mover->GetMovementModeName() == TEXT("Falling"))
    {
        bJustLanded = true;
        SetSampleModeFlag(*this, TEXT("JustLanded"), true);
        UKismetSystemLibrary::RetriggerableDelay(this, 0.2f, FLatentActionInfo(0, MoverLandingWindowAction,
            GET_FUNCTION_NAME_STRING_CHECKED(USampleMoverWalkingMode, ClearMoverLandingWindow), this));
    }
}

void USampleMoverWalkingMode::ClearMoverLandingWindow()
{
    bJustLanded = false;
    SetSampleModeFlag(*this, TEXT("JustLanded"), false);
}

void USampleMoverWalkingMode::GenerateWalkMove_Implementation(FMoverTickStartData& StartState, float DeltaSeconds,
    const FMoverSimContext& SimContext, const FVector& DesiredVelocity, const FQuat& DesiredFacing,
    const FQuat& CurrentFacing, FVector& InOutAngularVelocityDegrees, FVector& InOutVelocity)
{
    const auto* Mover = GetMoverComponent<UCharacterMoverComponent>();
    const FMoverDataCollection& Command = StartState.InputCmd.InputCollection;
    const auto* DefaultInput = Command.FindDataByType<FCharacterDefaultInputs>();
    const auto* Input = FindSampleMoverModeInput(Command);
    const int64 Gait = ReadSampleModeGait(Input);
    const bool bIdle = !DefaultInput || DefaultInput->GetMoveInput().IsNearlyZero();
    const double Speed = InOutVelocity.Size2D();
    const double TargetRunSpeed = ReadSampleModeNumber(*this, TEXT("RunSpeed"), WalkSettings.RunSpeed);
    const double TargetSprintSpeed = ReadSampleModeNumber(*this, TEXT("SprintSpeed"), WalkSettings.SprintSpeed);
    const float CurrentOffset = static_cast<float>((CurrentFacing.Rotator() - DesiredFacing.Rotator()).GetNormalized().Yaw);
    const FQuat Facing = OffsetSampleMoverFacing(DesiredFacing, CurrentOffset, Input);

    static const FGameplayTag RootMotion = FGameplayTag::RequestGameplayTag(TEXT("Mover.AnimRootMotion"), false);
    FVector Velocity = DesiredVelocity;
    if (Mover && RootMotion.IsValid() && Mover->HasGameplayTag(RootMotion, false))
    {
        Velocity = InOutVelocity;
    }
    else if (ReadSampleModeFlag(*this, TEXT("SlopeRelativeVelocity"), WalkSettings.bSlopeRelativeVelocity))
    {
        Velocity = FQuat::FindBetweenNormals(FVector::UpVector, GetSampleFloorNormal(Mover)).RotateVector(DesiredVelocity);
    }

    const double GroundSpeed = Gait == 2
        ? TargetSprintSpeed
        : (Gait == 1 ? TargetRunSpeed : ReadSampleModeNumber(*this, TEXT("WalkSpeed"), WalkSettings.WalkSpeed));
    MaxSpeedOverride = Mover && Mover->IsCrouching()
        ? ReadSampleModeNumber(*this, TEXT("CrouchSpeed"), WalkSettings.CrouchSpeed) : GroundSpeed;
    const double ActiveAcceleration = Gait == 0
        ? ReadSampleModeNumber(*this, TEXT("WalkAcceleration"), WalkSettings.WalkAcceleration)
        : (Gait == 2 && Speed > TargetRunSpeed
            ? ReadSampleModeNumber(*this, TEXT("SprintAcceleration"), WalkSettings.SprintAcceleration)
            : ReadSampleModeNumber(*this, TEXT("RunAcceleration"), WalkSettings.RunAcceleration));
    Acceleration = ActiveAcceleration;
    if (const APawn* OwnerPawn = Mover ? Cast<APawn>(Mover->GetOwner()) : nullptr)
    {
        if (const USamplePawnPushComponent* PushComp = OwnerPawn->FindComponentByClass<USamplePawnPushComponent>())
        {
            FVector PushDir = FVector::ZeroVector;
            if (PushComp->IsActivelyPushingPawn())
            {
                MaxSpeedOverride = FMath::Min(MaxSpeedOverride, static_cast<double>(PushComp->GetPushingSpeedCap()));
                Acceleration = FMath::Min(Acceleration, static_cast<double>(PushComp->GetPushingAccelerationCap()));
            }
            else if (PushComp->IsPassivePushInputActive() || (bIdle && PushComp->IsBeingPushed(PushDir)))
            {
                MaxSpeedOverride = FMath::Min(MaxSpeedOverride, static_cast<double>(PushComp->MaxPushSpeed));
            }
        }
    }
    const bool bLandingBrake = bJustLanded || ReadSampleModeFlag(*this, TEXT("JustLanded"));
    Deceleration = bIdle
        ? (bLandingBrake ? 20000.0 : ReadSampleModeNumber(*this, TEXT("StoppingDeceleration"), WalkSettings.StoppingDeceleration))
        : ReadSampleModeNumber(*this, TEXT("GaitChangeDeceleration"), WalkSettings.GaitChangeDeceleration);
    TurningStrength = MapSampleModeRange(Speed, TargetRunSpeed, TargetSprintSpeed,
        ReadSampleModeNumber(*this, TEXT("Walk/RunTurnStrength"), WalkSettings.WalkRunTurnStrength),
        ReadSampleModeNumber(*this, TEXT("SprintTurnStrength"), WalkSettings.SprintTurnStrength));
    const double MovingFacingTime = MapSampleModeRange(Speed, TargetRunSpeed, TargetSprintSpeed,
        ReadSampleModeNumber(*this, TEXT("Walk/RunFacingTime"), WalkSettings.WalkRunFacingTime),
        ReadSampleModeNumber(*this, TEXT("SprintFacingTime"), WalkSettings.SprintFacingTime));
    FacingSmoothingTime = bIdle ? ReadSampleModeNumber(*this, TEXT("IdleFacingTime"), WalkSettings.IdleFacingTime)
        : MapSampleModeRange(FMath::Abs(CurrentOffset), 90.0, 135.0, MovingFacingTime, 0.2);

    Super::GenerateWalkMove_Implementation(StartState, DeltaSeconds, SimContext, Velocity, Facing, CurrentFacing,
        InOutAngularVelocityDegrees, InOutVelocity);
    const double ControlRate = ReadSampleModeNumber(Input, TEXT("ControlRotationRate_29_A6F8894147153250CDA5C889CD9DB171"));
    if (CurrentOffset >= 135.0f)
    {
        InOutAngularVelocityDegrees.Z = FMath::Clamp(InOutAngularVelocityDegrees.Z, -1000.0, ControlRate);
    }
    else if (CurrentOffset <= -135.0f)
    {
        InOutAngularVelocityDegrees.Z = FMath::Clamp(InOutAngularVelocityDegrees.Z, ControlRate, 1000.0);
    }
}

USampleMoverSlidingMode::USampleMoverSlidingMode()
{
    MaxSpeedOverride = -1.0f;
    Acceleration = 2000.0f;
    Deceleration = 200.0f;
    TurningStrength = 1.0f;
    FacingSmoothingTime = 0.15f;
    SharedSettingsClasses.AddUnique(UStanceSettings::StaticClass());
    Transitions.Add(CreateDefaultSubobject<USampleMoverExitSlideTransition>(TEXT("ExitSlideTransition")));
}

void USampleMoverSlidingMode::Activate(const FMoverEventContext& Context, FName PrevModeName,
    const FMoverSimContext& SimContext, const FMoverTickStartData& StartState, FMoverSyncState* OutSyncState,
    FMoverAuxStateContext* OutAuxState)
{
    Super::Activate(Context, PrevModeName, SimContext, StartState, OutSyncState, OutAuxState);
    if (!bSupportsAsync)
    {
        BeginMoverSlideBoost();
    }
}

void USampleMoverSlidingMode::Activate_External(const FMoverEventContext& Context)
{
    Super::Activate_External(Context);
    if (bSupportsAsync)
    {
        BeginMoverSlideBoost();
    }
}

void USampleMoverSlidingMode::BeginMoverSlideBoost()
{
    bInitialBoost = true;
    SetSampleModeFlag(*this, TEXT("InitialBoost"), true);
    UKismetSystemLibrary::Delay(this, ReadSampleModeNumber(*this, TEXT("InitialBoostTime"), SlideSettings.InitialBoostTime),
        FLatentActionInfo(0, MoverSlideBoostAction,
            GET_FUNCTION_NAME_STRING_CHECKED(USampleMoverSlidingMode, ClearMoverSlideBoost), this));
}

void USampleMoverSlidingMode::ClearMoverSlideBoost()
{
    bInitialBoost = false;
    SetSampleModeFlag(*this, TEXT("InitialBoost"), false);
}

void USampleMoverSlidingMode::GenerateWalkMove_Implementation(FMoverTickStartData& StartState, float DeltaSeconds,
    const FMoverSimContext& SimContext, const FVector& DesiredVelocity, const FQuat& DesiredFacing,
    const FQuat& CurrentFacing, FVector& InOutAngularVelocityDegrees, FVector& InOutVelocity)
{
    const auto* Input = FindSampleMoverModeInput(StartState.InputCmd.InputCollection);
    const FVector FloorNormal = GetSampleFloorNormal(GetMoverComponent());
    const double Slope = FMath::RadiansToDegrees(FMath::Acos(FVector::DotProduct(FloorNormal, DesiredVelocity.GetSafeNormal()))) - 90.0;
    const double Shallow = ReadSampleModeNumber(*this, TEXT("ShallowSlopeAngle"), SlideSettings.ShallowSlopeAngle);
    const double Steep = ReadSampleModeNumber(*this, TEXT("SteepSlopeAngle"), SlideSettings.SteepSlopeAngle);
    const bool bBoost = bInitialBoost || ReadSampleModeFlag(*this, TEXT("InitialBoost"));
    const double SlopeSpeed = Slope > -Shallow
        ? ReadSampleModeNumber(*this, TEXT("FlatGroundSpeed"), SlideSettings.FlatGroundSpeed)
        : MapSampleModeRange(Slope, -Shallow, -Steep,
            ReadSampleModeNumber(*this, TEXT("ShallowSlopeSpeed"), SlideSettings.ShallowSlopeSpeed),
            ReadSampleModeNumber(*this, TEXT("SteepSlopeSpeed"), SlideSettings.SteepSlopeSpeed));
    MaxSpeedOverride = bBoost
        ? ReadSampleModeNumber(*this, TEXT("InitialBoostSpeed"), SlideSettings.InitialBoostSpeed) : SlopeSpeed;
    Acceleration = bBoost
        ? ReadSampleModeNumber(*this, TEXT("InitialBoostAcceleration"), SlideSettings.InitialBoostAcceleration)
        : ReadSampleModeNumber(*this, TEXT("AfterBoostAcceleration"), SlideSettings.AfterBoostAcceleration);
    Deceleration = MapSampleModeRange(Slope, Shallow, Steep,
        ReadSampleModeNumber(*this, TEXT("FlatGroundDeceleration"), SlideSettings.FlatGroundDeceleration),
        ReadSampleModeNumber(*this, TEXT("SteepSlopeDeceleration"), SlideSettings.SteepSlopeDeceleration));

    const double CurrentOffset = (CurrentFacing.Rotator() - DesiredFacing.Rotator()).GetNormalized().Yaw;
    const FQuat Facing = OffsetSampleMoverFacing(DesiredFacing, CurrentOffset, Input);
    Super::GenerateWalkMove_Implementation(StartState, DeltaSeconds, SimContext, DesiredVelocity, Facing, CurrentFacing,
        InOutAngularVelocityDegrees, InOutVelocity);
}

void USampleMoverFlyingMode::GenerateFlyingMove_Implementation(FMoverTickStartData& StartState, float DeltaSeconds,
    const FVector& DesiredVelocity, const FQuat& DesiredFacing, const FQuat& CurrentFacing,
    FVector& InOutAngularVelocityDegrees, FVector& InOutVelocity)
{
    InOutVelocity = UBlueprintSpringMathLibrary::DampVector(InOutVelocity, DesiredVelocity, DeltaSeconds, 0.1f);
    const FQuat Facing = UBlueprintSpringMathLibrary::DampQuat(CurrentFacing, DesiredFacing, DeltaSeconds);
    InOutAngularVelocityDegrees = UMovementUtils::ComputeAngularVelocityDegrees(
        CurrentFacing.Rotator(), Facing.Rotator(), DeltaSeconds);
}

void USampleMoverRagdollMode::SimulationTick_Implementation(const FSimulationTickParams& Params, FMoverTickEndData& OutputState)
{
    OutputState.MovementEndState.RemainingMs = 0.0f;
    USceneComponent* UpdatedComponent = Params.MovingComps.UpdatedComponent.Get();
    if (!UpdatedComponent)
    {
        return;
    }

    const auto& Command = Params.StartState.InputCmd.InputCollection;
    const ASampleMoverCharacter* OwnerCharacter = Params.MovingComps.MoverComponent.IsValid()
        ? Cast<ASampleMoverCharacter>(Params.MovingComps.MoverComponent->GetOwner())
        : nullptr;

    FTransform AuthoritativePelvisTransform;
    const FTransform* Pelvis = FindSampleRagdollModeTransform(Command);
    if (OwnerCharacter && OwnerCharacter->HasAuthority())
    {
        // Keep capsule placement server-authoritative rather than trusting client-simulated pelvis transforms.
        AuthoritativePelvisTransform = OwnerCharacter->ResolveRagdollTransform();
        Pelvis = &AuthoritativePelvisTransform;
    }
    else if (OwnerCharacter && !OwnerCharacter->HasAuthority() && OwnerCharacter->GetReplicatedRagdollPelvis().bValid)
    {
        const FSampleRagdollPelvisState& RepPelvis = OwnerCharacter->GetReplicatedRagdollPelvis();
        AuthoritativePelvisTransform = FTransform(RepPelvis.Rotation, FVector(RepPelvis.Location));
        Pelvis = &AuthoritativePelvisTransform;
    }

    const auto* Previous = Params.StartState.SyncState.SyncStateCollection.FindDataByType<FMoverDefaultSyncState>();
    const float DeltaSeconds = Params.TimeStep.StepMs * 0.001f;
    FVector Velocity = FVector::ZeroVector;
    FVector AngularVelocity = FVector::ZeroVector;

    if (Pelvis && Previous && DeltaSeconds > 0.0f)
    {
        constexpr double TraceDepth = 88.0;
        constexpr float TraceRadius = 30.0f;
        constexpr double CapsuleHeightFromGround = 86.0 + 1.9;
        FVector Location = Pelvis->GetLocation();
        const int32 Debug = UKismetSystemLibrary::GetConsoleVariableIntValue(TEXT("DDCVar.CharacterPhysics.DrawDebug"));
        FHitResult Ground;
        if (UKismetSystemLibrary::SphereTraceSingle(this, Location, Location - FVector(0.0, 0.0, TraceDepth),
            TraceRadius, UEngineTypes::ConvertToTraceType(ECC_Visibility), false, {},
            Debug == 1 ? EDrawDebugTrace::ForOneFrame : EDrawDebugTrace::None, Ground, true))
        {
            Location.Z += CapsuleHeightFromGround - FMath::Abs(Ground.ImpactPoint.Z - Ground.TraceStart.Z);
        }

        const auto* Inputs = Command.FindDataByType<FCharacterDefaultInputs>();
        FRotator Facing = Inputs ? Inputs->OrientationIntent.Rotation() : FRotator::ZeroRotator;
        if (OwnerCharacter && OwnerCharacter->HasAuthority())
        {
            const FVector ServerFacing = OwnerCharacter->ResolveRagdollFacing();
            if (!ServerFacing.IsNearlyZero())
            {
                Facing = ServerFacing.Rotation();
            }
        }
        const FVector Delta = Location - Previous->GetLocation_WorldSpace();
        FHitResult MoveHit;
        UMovementUtils::TrySafeMoveAndSlideUpdatedComponentNoMovementRecord(
            Params.MovingComps, Delta, Facing.Quaternion(), false, MoveHit, ETeleportType::None);
        Velocity = Delta / DeltaSeconds;
        AngularVelocity = UMovementUtils::ComputeAngularVelocityDegrees(
            Previous->GetOrientation_WorldSpace(), Facing, DeltaSeconds);
    }

    auto& State = OutputState.SyncState.SyncStateCollection.FindOrAddMutableDataByType<FMoverDefaultSyncState>();
    State = FMoverDefaultSyncState();
    State.SetTransforms_WorldSpace(UpdatedComponent->GetComponentLocation(), UpdatedComponent->GetComponentRotation(),
        Velocity, AngularVelocity);
}

namespace
{
    bool IsStandingOnWalkableFloorForWater(const AActor& OwnerActor, float MaxDistanceCm = 7.0f)
    {
        const UWorld* World = OwnerActor.GetWorld();
        const UCapsuleComponent* Capsule = OwnerActor.FindComponentByClass<UCapsuleComponent>();
        if (!World || !Capsule)
        {
            return false;
        }

        const FVector Start = Capsule->GetComponentLocation() + FVector(0.0, 0.0, 2.5);
        const FVector End = Start - FVector(0.0, 0.0, MaxDistanceCm + 2.5f);
        const FCollisionShape Shape = FCollisionShape::MakeCapsule(
            FMath::Max(4.0f, Capsule->GetScaledCapsuleRadius() * 0.90f),
            FMath::Max(10.0f, Capsule->GetScaledCapsuleHalfHeight()));
        FCollisionQueryParams Params(SCENE_QUERY_STAT(SampleWaterFloorSweep), false, &OwnerActor);

        FHitResult Hit;
        if (!World->SweepSingleByChannel(Hit, Start, End, FQuat::Identity, ECC_Pawn, Shape, Params))
        {
            return false;
        }
        return Hit.bBlockingHit && Hit.ImpactNormal.Z >= 0.71f && Hit.Distance <= (MaxDistanceCm + 2.5f);
    }

    bool IsMoverJumpHeld(const FSimulationTickParams& Params)
    {
        const FCharacterDefaultInputs* Defaults =
            Params.StartState.InputCmd.InputCollection.FindDataByType<FCharacterDefaultInputs>();
        return Defaults && Defaults->bIsJumpPressed;
    }
}

FTransitionEvalResult USampleMoverEnterWaterTransition::Evaluate_Implementation(const FSimulationTickParams& Params) const
{
    const FName CurrentMode = Params.StartState.SyncState.MovementMode;
    if (CurrentMode == TEXT("Swimming") || CurrentMode == TEXT("Ragdoll"))
    {
        return FTransitionEvalResult::NoTransition;
    }

    const UMoverComponent* Mover = Params.MovingComps.MoverComponent.Get();
    const AActor* OwnerActor = Mover ? Mover->GetOwner() : nullptr;
    if (!OwnerActor)
    {
        return FTransitionEvalResult::NoTransition;
    }

    FSampleWaterSubmersionState WaterState;
    if (!SampleWaterPhysics::QueryActorWaterSubmersion(*OwnerActor, WaterState) ||
        WaterState.ImmersionDepthCm < MinSubmersionDepthCm)
    {
        return FTransitionEvalResult::NoTransition;
    }

    const bool bJumpHeld = IsMoverJumpHeld(Params);
    const bool bOnFloor = IsStandingOnWalkableFloorForWater(*OwnerActor, 7.0f);
    if (!bOnFloor || bJumpHeld)
    {
        return FTransitionEvalResult(TEXT("Swimming"));
    }

    return FTransitionEvalResult::NoTransition;
}

FTransitionEvalResult USampleMoverExitWaterTransition::Evaluate_Implementation(const FSimulationTickParams& Params) const
{
    if (Params.StartState.SyncState.MovementMode != TEXT("Swimming"))
    {
        return FTransitionEvalResult::NoTransition;
    }

    const UMoverComponent* Mover = Params.MovingComps.MoverComponent.Get();
    const AActor* OwnerActor = Mover ? Mover->GetOwner() : nullptr;
    if (!OwnerActor)
    {
        return FTransitionEvalResult::NoTransition;
    }

    const bool bJumpHeld = IsMoverJumpHeld(Params);
    const bool bOnFloor = IsStandingOnWalkableFloorForWater(*OwnerActor, 7.0f);

    FSampleWaterSubmersionState WaterState;
    const bool bInWater = SampleWaterPhysics::QueryActorWaterSubmersion(*OwnerActor, WaterState);

    if (!bInWater)
    {
        return FTransitionEvalResult(bOnFloor ? TEXT("Walking") : TEXT("Falling"));
    }

    const FMoverDefaultSyncState* SyncState =
        Params.StartState.SyncState.SyncStateCollection.FindDataByType<FMoverDefaultSyncState>();
    const float VelZ = SyncState ? static_cast<float>(SyncState->GetVelocity_WorldSpace().Z) : 0.0f;

    if (!bJumpHeld && bOnFloor && VelZ <= 15.0f)
    {
        return FTransitionEvalResult(TEXT("Walking"));
    }

    return FTransitionEvalResult::NoTransition;
}

USampleMoverSwimmingMode::USampleMoverSwimmingMode()
{
    MaxSpeedOverride = SwimPlanarSpeed;
    Transitions.Add(CreateDefaultSubobject<USampleMoverExitWaterTransition>(TEXT("ExitWaterTransition")));
}

void USampleMoverSwimmingMode::GenerateFlyingMove_Implementation(FMoverTickStartData& StartState, float DeltaSeconds,
    const FVector& DesiredVelocity, const FQuat& DesiredFacing, const FQuat& CurrentFacing,
    FVector& InOutAngularVelocityDegrees, FVector& InOutVelocity)
{
    MaxSpeedOverride = SwimPlanarSpeed;

    const FVector TargetPlanar(DesiredVelocity.X, DesiredVelocity.Y, 0.0);
    const FVector CurrentPlanar(InOutVelocity.X, InOutVelocity.Y, 0.0);
    const FVector SmoothedPlanar = UBlueprintSpringMathLibrary::DampVector(CurrentPlanar, TargetPlanar, DeltaSeconds, 0.16f);

    const FCharacterDefaultInputs* Inputs = StartState.InputCmd.InputCollection.FindDataByType<FCharacterDefaultInputs>();
    const bool bJumpHeld = Inputs && Inputs->bIsJumpPressed;

    float ImmersionDepthCm = 30.0f;
    if (const UMoverComponent* Mover = GetMoverComponent())
    {
        if (const AActor* OwnerActor = Mover->GetOwner())
        {
            FSampleWaterSubmersionState WaterState;
            if (SampleWaterPhysics::QueryActorWaterSubmersion(*OwnerActor, WaterState))
            {
                ImmersionDepthCm = WaterState.ImmersionDepthCm;
            }
            else
            {
                ImmersionDepthCm = 0.0f;
            }
        }
    }

    const float NewVelZ = SampleWaterPhysics::ComputeSubmergedVerticalVelocity(
        static_cast<float>(InOutVelocity.Z), DeltaSeconds, ImmersionDepthCm, bJumpHeld);
    InOutVelocity = FVector(SmoothedPlanar.X, SmoothedPlanar.Y, NewVelZ);

    const FQuat Facing = UBlueprintSpringMathLibrary::DampQuat(CurrentFacing, DesiredFacing, DeltaSeconds);
    InOutAngularVelocityDegrees = UMovementUtils::ComputeAngularVelocityDegrees(
        CurrentFacing.Rotator(), Facing.Rotator(), DeltaSeconds);
}
