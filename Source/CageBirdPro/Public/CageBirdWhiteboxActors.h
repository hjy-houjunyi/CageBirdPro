#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/HUD.h"
#include "Animation/AnimSequence.h"
#include "CageBirdInteractable.h"
#include "CageBirdMonsterAI.h"
#include "CageBirdProTypes.h"
#include "CageBirdWhiteboxActors.generated.h"

class ACageBirdGameManager;
class ACageBirdPlayerController;
class ACageBirdPuzzleBoard;
class UCameraComponent;
class UCageBirdLightTimerComponent;
class USceneComponent;
class USkeletalMeshComponent;
class UPoseableMeshComponent;
class UStaticMeshComponent;
class UBoxComponent;
class UProjectileMovementComponent;
class UTexture2D;

/**
 * 白盒用 MonsterAI 子类：原 ACageBirdMonsterAI 没有 RootComponent，无法在关卡里放置到指定位置。
 * 子类只补 RootComponent 和可视化，逻辑仍完全走 ACageBirdMonsterAI。
 */
UCLASS()
class CAGEBIRDPRO_API ACageBirdWhiteboxMonsterAI : public ACageBirdMonsterAI
{
	GENERATED_BODY()

public:
	ACageBirdWhiteboxMonsterAI();
	virtual void BeginPlay() override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "CageBird|Whitebox")
	TObjectPtr<USceneComponent> SceneRoot;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "CageBird|Whitebox")
	TObjectPtr<UStaticMeshComponent> VisualComponent;

	// Rigged paper-crane Boss body. VisualComponent stays as the old cube but is
	// hidden; it still owns no collision, so capture uses the same actor/radius.
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "CageBird|Whitebox")
	TObjectPtr<UPoseableMeshComponent> BossBody;

private:
	void EnsureJawRestCached();
	virtual void ApplyMouthOpenPresentation(float InOpen) override;
	FTransform CachedJawRestCS = FTransform::Identity;
	bool bJawRestCached = false;
	int32 JawBoneIndex = INDEX_NONE;
	float LastJawOpenApplied = -1.0f;
	bool bJawMissingLogged = false;
};

/**
 * 白盒占位交互对象公共基类：只提供 Manager 查找和最小可变方块显示。
 * 具体交互规则见各个子类，不改变现有 CageBirdPro 契约。
 */
UCLASS(Abstract)
class CAGEBIRDPRO_API ACageBirdWhiteboxBase : public AActor, public ICageBirdInteractable
{
	GENERATED_BODY()

public:
	ACageBirdWhiteboxBase();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	TObjectPtr<ACageBirdGameManager> Manager;

protected:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "CageBird|Whitebox")
	TObjectPtr<USceneComponent> SceneRoot;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "CageBird|Whitebox")
	TObjectPtr<UStaticMeshComponent> VisualComponent;

	ACageBirdGameManager* ResolveManager() const;
	ACageBirdPlayerController* ResolvePlayerController(bool bPlayerA) const;

	virtual FString GetPromptText(bool bPlayerA) const override { return FString(); }
	virtual void Interact(bool bPlayerA) override {}
};

UCLASS()
class CAGEBIRDPRO_API ACageBirdPuzzleItem : public ACageBirdWhiteboxBase
{
	GENERATED_BODY()

public:
	ACageBirdPuzzleItem();
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	int32 PuzzleIndex = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	FVector PickupRelativeLocation = FVector(45.0f, 0.0f, 20.0f);

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "CageBird|Whitebox")
	bool bCarried = false;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "CageBird|Whitebox")
	bool bPlaced = false;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "CageBird|Whitebox")
	bool bCarriedByPlayerA = false;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "CageBird|Whitebox")
	TObjectPtr<AActor> Carrier;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "CageBird|Throw")
	bool bInFlight = false;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "CageBird|Throw")
	int32 ThrowSerial = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "CageBird|Throw")
	TObjectPtr<UProjectileMovementComponent> ProjectileMotion;

	virtual FString GetPromptText(bool bPlayerA) const override;
	virtual void Interact(bool bPlayerA) override;

	bool IsCarriedByPlayer(bool bPlayerA) const;
	void PlaceInBoardSlot(const FVector& WorldLocation, const FRotator& WorldRotation);
	void ResetToHome();
	bool IsInFlight() const { return bInFlight; }
	void LaunchThrow(bool bByPlayerA, const FVector& InitialVelocity, int32 NewThrowSerial);
	void BeginThrowReturnCountdown(float DelaySeconds);
	void AbortThrowToHome();
	UFUNCTION()
	void HandleProjectileStopped(const FHitResult& ImpactResult);

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

private:
	FVector HomeLocation = FVector::ZeroVector;
	FRotator HomeRotation = FRotator::ZeroRotator;
	bool bHasHome = false;
	float ThrowReturnRemaining = 0.0f;
	float ThrowFlightTimeoutRemaining = 0.0f;

	void StopThrowProjectile();
};

UCLASS()
class CAGEBIRDPRO_API ACageBirdPuzzleBoard : public ACageBirdWhiteboxBase
{
	GENERATED_BODY()

public:
	ACageBirdPuzzleBoard();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	float SlotSpacing = 55.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	float SlotSurfaceOffset = -16.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	float SlotHeightOffset = 0.0f;

	virtual FString GetPromptText(bool bPlayerA) const override;
	virtual void Interact(bool bPlayerA) override;
	virtual float GetHoldTime() const override;
	virtual void CompleteHold(bool bPlayerA) override;
	FVector GetSlotWorldLocation(int32 SlotIndex) const;

private:
	ACageBirdPuzzleItem* FindCarriedPuzzle(bool bPlayerA) const;
};

UCLASS()
class CAGEBIRDPRO_API ACageBirdRoomSwitch : public ACageBirdWhiteboxBase
{
	GENERATED_BODY()

public:
	ACageBirdRoomSwitch();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	bool RoomIsA = true;

	virtual FString GetPromptText(bool bPlayerA) const override;
	virtual void Interact(bool bPlayerA) override;
};

UCLASS()
class CAGEBIRDPRO_API ACageBirdNail : public ACageBirdWhiteboxBase
{
	GENERATED_BODY()

public:
	ACageBirdNail();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	int32 NailIndex = 0;

	virtual FString GetPromptText(bool bPlayerA) const override;
	virtual void Interact(bool bPlayerA) override;
	virtual float GetHoldTime() const override;
	virtual void CompleteHold(bool bPlayerA) override;
};

UCLASS()
class CAGEBIRDPRO_API ACageBirdDoorButton : public ACageBirdWhiteboxBase
{
	GENERATED_BODY()

public:
	ACageBirdDoorButton();

	virtual FString GetPromptText(bool bPlayerA) const override;
	virtual void Interact(bool bPlayerA) override;
};

/**
 * Step C room doorway. Inactive while Config.bNewLockThrowRules is false.
 * When the rule is enabled, the blocking box is QueryOnly and blocks only
 * ECC_Pawn while State.DoorState[slot] is Intact/Breaching; WorldDynamic/
 * PhysicsBody (thrown puzzle items) remain ignored. The authoritative door
 * state lives in FCageBirdRuntimeState::DoorState[0/1], and this actor mirrors
 * it into the transient fields below for observation.
 */
UCLASS()
class CAGEBIRDPRO_API ACageBirdRoomDoor : public AActor
{
	GENERATED_BODY()

public:
	ACageBirdRoomDoor();
	virtual void Tick(float DeltaSeconds) override;

	/** true = RoomA door (State slot 0), false = RoomB door (State slot 1). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	bool bRoomA = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	float DoorBreachSeconds = 3.0f;

	// Mirrored from Manager->State each tick; not serialized, State is the source of truth.
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category = "CageBird|Whitebox")
	ECageBirdRoomDoorState DoorState = ECageBirdRoomDoorState::Intact;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category = "CageBird|Whitebox")
	float DoorBreachRemaining = 0.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "CageBird|Whitebox")
	TObjectPtr<UBoxComponent> BlockingBox;

	int32 GetDoorSlot() const { return bRoomA ? 0 : 1; }
};

/**
 * Step A inert hall receive-volume skeleton. No overlap binding, Tick, or counting.
 * When implemented, only the server will evaluate deliveries; this actor supplies
 * the map-authored hall bounds. Its box is NoCollision by default in Step A.
 */
UCLASS()
class CAGEBIRDPRO_API ACageBirdHallReceiveZone : public AActor
{
	GENERATED_BODY()

public:
	ACageBirdHallReceiveZone();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "CageBird|Whitebox")
	TObjectPtr<UBoxComponent> ReceiveBox;
};

/**
 * 白盒专用逐帧驱动：持有 LightTimer 组件并调用现有 public 的 TickTimers / TickMonster。
 * 不负责 StartGame、GameMode 或输入，方便后续蓝图/GameMode 接线时直接替换或停用。
 */
UCLASS()
class CAGEBIRDPRO_API ACageBirdWhiteboxRuntimeHost : public AActor
{
	GENERATED_BODY()

public:
	ACageBirdWhiteboxRuntimeHost();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	TObjectPtr<ACageBirdGameManager> Manager;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "CageBird|Whitebox")
	TObjectPtr<UCageBirdLightTimerComponent> LightTimer;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	bool bDriveTimerTick = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	bool bDriveMonsterTick = true;

	// Optional whitebox verification log (Stage / target / actor locations).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	bool LogWhiteboxPositions = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Whitebox")
	float PositionLogInterval = 0.75f;

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

private:
	float PositionLogAccumulator = 0.0f;
	int32 LastAppliedCameraStage = -1;
	int32 LastMonsterStopScaleState = -1;
	float CameraLogAccumulator = 0.0f;
	float HudRefreshAccumulator = 0.0f;
	int32 LastVisualMonsterStage = -1;
	int32 LastMonsterFacingTarget = -1;
	bool bStage4PounceVisualActive = false;
	bool bStage4PounceVisualInitialized = false;
	double Stage4PounceVisualStartTime = 0.0;
	double CaughtMouthStartTime = 0.0;
	bool bCaughtMouthWasPending = false;
	int32 LastMouthPresentationPhase = -1;
	FVector Stage4PounceSavedLocation = FVector::ZeroVector;
	FRotator Stage4PounceSavedRotation = FRotator::ZeroRotator;
	bool bBossVisualLogged = false;

	void UpdateWhiteboxViewTargets();
	void UpdateWhiteboxFeedback(float DeltaSeconds);
};

/**
 * Minimal first-person whitebox character: capsule + camera + CharacterMovementComponent.
 * Capsule is 60cm in diameter and 160cm tall, so it fits the 200x220 door openings;
 * CharacterMovement handles slopes (walkable floor angle) and step-up.
 */
UCLASS()
class CAGEBIRDPRO_API ACageBirdWhiteboxPawn : public ACharacter
{
	GENERATED_BODY()

public:
	ACageBirdWhiteboxPawn();
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "CageBird|Whitebox")
	TObjectPtr<UCameraComponent> CameraComponent;

	/** Head/torso-hidden split PlayerB static mesh, visible only to its owning local player. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "CageBird|Visual")
	TObjectPtr<UStaticMeshComponent> FirstPersonBodyMesh;

	UPROPERTY(BlueprintReadOnly, Category = "CageBird|Visual")
	TObjectPtr<UAnimSequence> IdleAnimation;

	UPROPERTY(BlueprintReadOnly, Category = "CageBird|Visual")
	TObjectPtr<UAnimSequence> WalkAnimation;

private:
	void ApplyPlayerTint();
	void ConfigureLookMode();
	bool ShouldUsePlayerATint() const;
	/** Server mirrors the owning Controller's role so remote pawns can tint on the other client. */
	UPROPERTY(Replicated)
	bool bReplicatedIsPlayerA = false;
	bool bPlayerTintApplied = false;
	bool bPlayerTintRoleIsA = true;
	bool bWalkAnimationActive = false;
	bool bLookModeConfigured = false;
	FVector FirstPersonBodyBaseLocation = FVector(82.0f, 0.0f, -88.0f);
	float FirstPersonBobPhase = 0.0f;
};

/**
 * Minimal, code-only presentation layer for the whitebox demo. This is not a
 * gameplay rule source: it only reads Manager.State and PlayerController prompt.
 * It replaces the unbound presentation BlueprintImplementableEvents with a
 * clearly readable placeholder (black bars, nail/line preview, win stats, ...).
 */
UCLASS()
class CAGEBIRDPRO_API ACageBirdWhiteboxHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;

private:
	int32 LastStageValue = -1;
	int32 LastMonsterTarget = -1;
	float MonsterHintUntil = 0.0f;
	bool bCaughtOverlayActive = false;
	bool bCaughtOverlayLogged = false;
	bool bStage3OverlayLogged = false;
	bool bStage4PounceLogged = false;
	bool bStage4WinLogged = false;
	double Stage4StartTime = 0.0;
	TArray<int32> ConnectionOrder;
	/** Step K: per-owner connection order used by the active HUD for triangles/closure. */
	TArray<int32> ConnectionOrderA;
	TArray<int32> ConnectionOrderB;

	// Formal UI Texture2D assets (Content/CageBirdPro/Art/UI). Loaded lazily and
	// cached here so DrawHUD never does a package lookup per frame.
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> UITexStartIllustration;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> UITexRoleA;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> UITexRoleB;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> UITexLockA;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> UITexLockB;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> UITexDamageDoor;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> UITexSpacePrompt;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> UITexCaughtMouth;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> UITexEndPaperCrane;
	/** Step N final ending: user hand-drawn Stage4 sequence (cage -> threads -> comic break). */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UTexture2D>> EndingCageFrames;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UTexture2D>> EndingThreadFrames;
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> EndingComicBreak;

	bool bUITextureLookupDone = false;
	bool bUIMissingTextureLogged = false;
	bool bEndingTexturesLookupDone = false;
	int32 LastEndingAnimPhase = -1;
	int32 LastEndingAnimFrameIndex = -1;
	int32 LastLobbyPhase = -1;
	double CaughtOverlayStartTime = 0.0;
	/** Old whitebox placeholder body, kept only as a reference; the formal UI lives in CageBirdHudUI.cpp. */
	void DrawHUDLegacyPlaceholder();
};
