#pragma once

#include "CoreMinimal.h"
#include "SampleCameraStateTypes.generated.h"

/** Camera framing distance preset mapped directly to runtime Chooser byte values of E_CameraStyle. */
UENUM(BlueprintType)
enum class ESampleCameraStyle : uint8
{
    Close = 0   UMETA(DisplayName = "Close"),
    Medium = 1  UMETA(DisplayName = "Medium"),
    Far = 2     UMETA(DisplayName = "Far"),
    Debug = 3   UMETA(DisplayName = "Debug"),
};

/** Camera behavior mode mapped to the authored camera rigs in CHT_CameraRig. */
UENUM(BlueprintType)
enum class ESampleCameraMode : uint8
{
    FreeCam = 0     UMETA(DisplayName = "FreeCam"),
    Strafe = 1      UMETA(DisplayName = "Strafe"),
    Aim = 2         UMETA(DisplayName = "Aim"),
    TwinStick = 3   UMETA(DisplayName = "TwinStick"),
};

/** Character gait state exposed to camera selection. */
UENUM(BlueprintType)
enum class ESampleCameraGait : uint8
{
    Walk = 0    UMETA(DisplayName = "Walk"),
    Run = 1     UMETA(DisplayName = "Run"),
    Sprint = 2  UMETA(DisplayName = "Sprint"),
};

/** Character stance state exposed to camera crouch-offset evaluation. */
UENUM(BlueprintType)
enum class ESampleCameraStance : uint8
{
    Stand = 0   UMETA(DisplayName = "Stand"),
    Crouch = 1  UMETA(DisplayName = "Crouch"),
};

/** Coarsened locomotion mode consumed by CHT_CameraRig (including Ragdoll camera framing). */
UENUM(BlueprintType)
enum class ESampleCameraMovementMode : uint8
{
    OnGround = 0    UMETA(DisplayName = "OnGround"),
    InAir = 1       UMETA(DisplayName = "InAir"),
    Sliding = 2     UMETA(DisplayName = "Sliding"),
    Traversing = 3  UMETA(DisplayName = "Traversing"),
    Ragdoll = 4     UMETA(DisplayName = "Ragdoll"),
    Flying = 5      UMETA(DisplayName = "Flying"),
};

/**
 * Native camera state snapshot returned by pawn interfaces and consumed by the camera director Chooser.
 * Replaces the Blueprint S_CharacterPropertiesForCamera user-defined struct while preserving identical enum byte values.
 */
USTRUCT(BlueprintType)
struct GAMEANIMATIONSAMPLECPP_API FSampleCharacterPropertiesForCamera
{
    GENERATED_BODY()

    /** Active camera distance framing style. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
    ESampleCameraStyle CameraStyle = ESampleCameraStyle::Close;

    /** Active aiming, strafe, free-cam, or twin-stick camera mode. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
    ESampleCameraMode CameraMode = ESampleCameraMode::FreeCam;

    /** Current character locomotion gait. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
    ESampleCameraGait Gait = ESampleCameraGait::Walk;

    /** Standing or crouching character stance. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
    ESampleCameraStance Stance = ESampleCameraStance::Stand;

    /** Coarsened character movement mode (defaults to OnGround matching the authored struct). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
    ESampleCameraMovementMode MovementMode = ESampleCameraMovementMode::OnGround;
};
