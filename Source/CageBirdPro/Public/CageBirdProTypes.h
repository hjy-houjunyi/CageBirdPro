#pragma once

#include "CoreMinimal.h"
#include "CageBirdProTypes.generated.h"

UENUM(BlueprintType)
enum class ECageBirdStage : uint8
{
    Stage0_Learn UMETA(DisplayName = "Stage0 起：安全学拿放"),
    Stage1_Chase UMETA(DisplayName = "Stage1 承：换灯躲怪"),
    Stage2_Timer UMETA(DisplayName = "Stage2 转：大厅猎场续时"),
    Stage3_Line  UMETA(DisplayName = "Stage3 合：黄停红连"),
    Stage4_End   UMETA(DisplayName = "Stage4 结：通关/被吃")
};

UENUM(BlueprintType)
enum class ECageBirdLightColor : uint8
{
    Red UMETA(DisplayName = "红"),
    Green UMETA(DisplayName = "绿"),
    Yellow UMETA(DisplayName = "黄"),
    White UMETA(DisplayName = "白"),
    WarmWhite UMETA(DisplayName = "暖白")
};

/**
 * Step A inert data skeleton for the locked-room / door-breach rule.
 * No Step A code drives these states; the default is an intact, inactive door.
 */
UENUM(BlueprintType)
enum class ECageBirdRoomDoorState : uint8
{
    Intact UMETA(DisplayName = "完好"),
    Breaching UMETA(DisplayName = "破门中"),
    Broken UMETA(DisplayName = "已破门")
};

USTRUCT(BlueprintType)
struct FCageBirdNailState
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird")
    bool bConnected = false;

    /** Step K: 0 = unconnected, 1 = A (blue triangle), 2 = B (red triangle). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird")
    int32 ConnectedBy = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird")
    FVector Location = FVector::ZeroVector;
};

USTRUCT(BlueprintType)
struct FCageBirdConfig
{
    GENERATED_BODY()

    // Step D: default ON. Set false (or launch with -CageBirdLegacyRules for the saved-map
    // false value) to run the legacy Stage0-4 rules unchanged.
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Feature")
    bool bNewLockThrowRules = true;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Door")
    float DoorBreachSeconds = 3.0f;

    // Step A placeholders only: no Step A code reads or applies these throw values.
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Throw")
    float ThrowChargeStartSeconds = 0.12f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Throw")
    float ThrowChargeMaxSeconds = 0.8f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Throw")
    float ThrowSpeedMin = 600.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Throw")
    float ThrowSpeedMax = 1250.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Throw")
    float ThrowUpwardAssistDegrees = 10.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Throw")
    float ThrowReturnDelaySeconds = 2.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Throw")
    float ThrowCooldownSeconds = 0.35f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Throw")
    float ThrowFlightTimeoutSeconds = 5.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Throw")
    FVector HallReceiveCenter = FVector(-3345.0f, 2700.0f, 170.0f);

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Throw")
    FVector HallReceiveExtent = FVector(455.0f, 500.0f, 150.0f);

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Timer")
    float SwitchCooldown = 3.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Timer")
    float SwitchBufferWindow = 0.2f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Timer")
    float Stage2InitialTimer = 12.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Timer")
    float Stage2GreenBonus = 5.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Timer")
    float YellowDuration = 2.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Timer")
    float RedDuration = 12.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Timer")
    float RedGraceWindow = 0.15f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Interact")
    float PuzzleBoardHoldTime = 0.6f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Interact")
    float NailHoldTime = 1.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Interact")
    float InteractRange = 200.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Interact")
    int32 NailsTotal = 6;

    /** Step K: each player owns/needs exactly three alternating nails (A even, B odd). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Interact")
    int32 NailsPerPlayer = 3;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Monster")
    float MonsterTurnDelay = 0.5f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Feedback")
    float CaughtFadeDuration = 0.8f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Feedback")
    float Stage0To1Pause = 0.15f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Feedback")
    float CageShakeDuration = 0.3f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Feedback")
    float LightSweepDuration = 0.12f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Feedback")
    float NailLinePopupDuration = 0.12f;
};

USTRUCT(BlueprintType)
struct FCageBirdRuntimeState
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    ECageBirdStage Stage = ECageBirdStage::Stage0_Learn;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    int32 PuzzleCount = 0;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    TArray<bool> PuzzlePickedUp;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    TArray<bool> PuzzlePlaced;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    bool bCarryingPuzzleA = false;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    bool bCarryingPuzzleB = false;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    float SwitchCooldown = 0.0f;

    // 0=停, 1=A房, 2=B房, 3=大厅
    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    int32 MonsterTarget = 0;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    bool RoomALightGreen = false;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    bool RoomBLightGreen = false;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    float MainLightTimer = 0.0f;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    float PuzzleBoardProgress = 0.0f;

    // Step A inert skeleton for the future locked-room rule. Index 0=A door, 1=B door.
    // No Step A code changes or evaluates these values, and bRoomExitUnlocked stays true.
    // Static arrays cannot be Blueprint-exposed; plain UPROPERTY still serializes/replicates
    // as part of the replicated FCageBirdRuntimeState struct.
    UPROPERTY()
    ECageBirdRoomDoorState DoorState[2] = {ECageBirdRoomDoorState::Intact, ECageBirdRoomDoorState::Intact};

    UPROPERTY()
    float DoorBreachRemaining[2] = {0.0f, 0.0f};

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    bool bRoomExitUnlocked = true;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    bool bMonsterVisible = false;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    bool bMonsterCollision = false;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    bool bFrozen = false;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    bool bCanDraw = false;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    float YellowTimer = 0.0f;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    float RedTimer = 0.0f;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    int32 NailsConnected = 0;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    int32 NailsConnectedA = 0;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    int32 NailsConnectedB = 0;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    TArray<FCageBirdNailState> Nails;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    FVector PlayerAPos = FVector::ZeroVector;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|State")
    FVector PlayerBPos = FVector::ZeroVector;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|Stats")
    int32 CaughtCount = 0;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|Stats")
    int32 SwitchCount = 0;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|Stats")
    float TimeUsed = 0.0f;
};

/** Step K fixed ownership: nail indices 0/2/4 belong to A, 1/3/5 belong to B. */
inline bool CageBirdNailIsOwnedByPlayerA(int32 NailIndex)
{
    return NailIndex >= 0 && (NailIndex % 2) == 0;
}

/** Stage3 pass condition: both players individually connected their three nails. */
inline bool CageBirdAreAllNailsConnected(const FCageBirdRuntimeState& State, const FCageBirdConfig& Config)
{
    const int32 PerPlayer = FMath::Max(0, Config.NailsPerPlayer);
    return PerPlayer > 0 && State.NailsConnectedA >= PerPlayer && State.NailsConnectedB >= PerPlayer;
}
