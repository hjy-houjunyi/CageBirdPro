#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "CageBirdProTypes.h"
#include "Net/UnrealNetwork.h"
#include "CageBirdGameManager.generated.h"

class ACageBirdPuzzleItem;
class ACageBirdPlayerController;
class UAudioComponent;

/** Step F: minimal audio feedback ids. All gameplay SFX are server-authoritative + multicasted. */
enum class ECageBirdSfx : uint8
{
    Pickup,
    Throw,
    Deliver,
    Switch,
    Nail,
    DoorHit,
    BossCry,
    Caught,
    Win,
    Count
};

UCLASS()
class CAGEBIRDPRO_API ACageBirdGameManager : public AActor
{
    GENERATED_BODY()

public:
    ACageBirdGameManager();

    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

    UFUNCTION()
    void OnRep_State();

    UFUNCTION()
    void OnRep_bMatchStarted();

    UFUNCTION(BlueprintCallable, Category = "CageBird|Flow")
    void StartGame();

    UFUNCTION(BlueprintCallable, Category = "CageBird|Flow")
    void AddPuzzle(int32 PuzzleIndex);

    UFUNCTION(BlueprintCallable, Category = "CageBird|Flow")
    void FinishPuzzleBoard();

    /** Step D: Stage2 success requires Board 5/5 AND both rooms green; unlocks and enters Stage3. */
    bool EvaluateStage2Exit();

    /** Server-only Step B throw landing resolution (auto count + board slot). */
    void OnThrownPuzzleStopped(ACageBirdPuzzleItem* Item);

    /** Server-only Step B launch: applies Config values and starts replicated projectile motion. */
    bool LaunchThrownPuzzle(ACageBirdPuzzleItem* Item, bool bByPlayerA, float Charge01, int32 ThrowSerial,
        const FRotator& AimRotation);

    bool IsInsideHallReceiveZone(const FVector& WorldLocation) const;

/** Step C: true when the room door for this monster target still blocks capture. */
bool IsMonsterRoomDoorBlocking(int32 Target) const;

/** Step J: capture gate per player's own room (A->door[0], B->door[1]), independent of MonsterTarget. */
bool IsPlayerRoomDoorBlocking(bool bPlayerA) const;

/** Step C: cancel an unfinished Breaching door if the monster target moved away from its room. */
void CancelInactiveDoorBreaches(int32 ActiveTarget);

    /** Step C smoke-only runtime controls; both are gated by -CageBirdDoorSmoke and authority. */
    void DebugSetNewLockThrowRulesForSmoke(bool bEnabled);
    void DebugSetMonsterTargetForSmoke(int32 NewTarget);
    /** Step D solo-PIE helpers: simulate the absent B player's switch / Stage0 RoomB placements. */
    void DebugSimulateRoomSwitchForSoloSmoke(bool bRoomA);
    void DebugSoloStage0PlaceRoomBPuzzlesForSmoke();

    /** Step F audio feedback. Call only on the authoritative server; multicasts to host+clients. */
    void PlayCageBirdSfx(ECageBirdSfx Sfx, float VolumeScale = 1.0f, float PitchScale = 1.0f);

    /** Final exam: server-authoritative restart (R/Enter on win or caught page). */
    void RequestRestartMatch(ACageBirdPlayerController* Requester);
    /** Final exam: solo demo mode enables F1-F4 stage jumps without touching normal two-player rules. */
    void SetSoloDemoMode(bool bEnabled);
    bool IsSoloDemoMode() const { return bSoloDemoMode; }
    void RequestSoloDemoJump(int32 TargetStage, ACageBirdPlayerController* Requester);

    UFUNCTION(BlueprintCallable, Category = "CageBird|Flow")
    void OnDoorConfirmPressed();

    UFUNCTION(BlueprintCallable, Category = "CageBird|Flow")
    void OnPlayerCaught();

	UFUNCTION(BlueprintCallable, Category="CageBird|Nail")
	void OnNailConnected(int32 NailIndex, bool bPlayerA);

    UFUNCTION(BlueprintCallable, Category="CageBird|Light")
    void ApplyRoomLight(bool bRoomA, ECageBirdLightColor Color);

    UFUNCTION(BlueprintCallable, Category="CageBird|Light")
    void ApplyHallLight(ECageBirdLightColor Color);

    UFUNCTION(BlueprintCallable, Category="CageBird|Flow")
    bool IsCaughtPending() const;

    bool IsCatchProtected() const;

    UFUNCTION(BlueprintCallable, Category = "CageBird|Flow")
    void RestoreSnapshotForCurrentStage();

    UFUNCTION(BlueprintCallable, Category = "CageBird|Snapshot")
    FCageBirdRuntimeState CaptureSnapshot() const;

    UFUNCTION(BlueprintCallable, Category = "CageBird|Snapshot")
    void ApplySnapshot(const FCageBirdRuntimeState& Snapshot);

    UFUNCTION(BlueprintCallable, Category = "CageBird|Snapshot")
    void ResetAll();

    UPROPERTY(ReplicatedUsing = OnRep_State, EditAnywhere, BlueprintReadWrite, Category = "CageBird|State")
    FCageBirdRuntimeState State;

    UPROPERTY(Replicated, EditAnywhere, BlueprintReadWrite, Category = "CageBird|Config")
    FCageBirdConfig Config;

    /** Set only by the authoritative server in StartGame; clients wait for replication. */
    UPROPERTY(ReplicatedUsing = OnRep_bMatchStarted, BlueprintReadOnly, Category = "CageBird|Net")
    bool bMatchStarted = false;

    /** Replicated mirror of the server's asynchronous caught-pending flag for client HUD. */
    UPROPERTY(Replicated, BlueprintReadOnly, Category = "CageBird|Net")
    bool bNetCaughtPending = false;

    /** Replicated HUD/demo-mode flag. Set only by GameMode's -SoloDemo/F1 solo demo starter. */
    UPROPERTY(Replicated, BlueprintReadOnly, Category = "CageBird|Net")
    bool bSoloDemoMode = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="CageBird|Anchors")
    TObjectPtr<AActor> HallPointA;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="CageBird|Anchors")
    TObjectPtr<AActor> HallPointB;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="CageBird|Anchors")
    TObjectPtr<AActor> StartPointA;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="CageBird|Anchors")
    TObjectPtr<AActor> StartPointB;

protected:
    virtual void BeginPlay() override;
    virtual void Tick(float DeltaSeconds) override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	int32 LastRepLoggedStage = -1;
	int32 LastTopGuideStageValue = -1;

    void EnterStage0();
    void EnterStage1();
    void TriggerStage0To1Transition();
    void EnterStage2();
    void EnterStage3();
	void EnterStage4Win();
	/** Step L presentation-only: show authored warm top lights/beams in Stage0-2, hide in Stage3-4. */
	void UpdateTopGuidePresentation();

    void SetBothRoomsRed();
    void TeleportPlayersToHallPoints();
    void TeleportPlayersToRoomAnchors();
    void ClampLockedPlayersToOwnRooms();
    void TeleportPlayersToStart();
    void DisableAndIgnoreSwitchInput();
	void ResetAllNailsUnconnected();
	/** Step K: rebuild NailsConnected/A/B from per-nail ConnectedBy (snapshot/reset safety). */
	void RefreshNailCountsFromState();
    void ClearRealRedLines();
    void ClearMapPreview();
    bool CheckBothRoomsGreenThisFrame() const;

    /** Step F audio feedback implementation (server authority entry + reliable NetMulticast). */
    UFUNCTION(NetMulticast, Reliable)
    void MulticastPlayCageBirdSfx(uint8 SoundId, float VolumeScale, float PitchScale);

    UFUNCTION(NetMulticast, Reliable)
    void MulticastSetCageBirdAmbient(bool bEnabled);

    UFUNCTION(NetMulticast, Reliable)
    void MulticastStopCageBirdWinSfx();

    void StartCageBirdAmbientAudio();
    void StopCageBirdAmbientAudio();
    void StopCageBirdWinSfx();

    UPROPERTY(Transient)
    TObjectPtr<UAudioComponent> CageBirdAmbientAudioComponent;

    UPROPERTY(Transient)
    TObjectPtr<UAudioComponent> CageBirdWinAudioComponent;

    /** Suppress the simultaneous direction-shift BossCry right after the Stage1 first cry. */
    double LastBossCrySfxTime = -10000.0;
    double LastRestartRequestTime = -10000.0;

    // 表现层钩子：蓝图实现
    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void OnPuzzlePlacedFeedback(int32 PuzzleIndex);

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void PlayCaughtFeedback();

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void PlayCageShake(float Duration);

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void ShowText(const FString& Text, float Duration);

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void SetHallLight(ECageBirdLightColor Color);

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void SetRoomLight(bool bRoomA, ECageBirdLightColor Color);

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void ShowMonsterAndEnableCollision();

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void HideMonsterAndDisableCollision();

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void PlayMonsterFirstCry();

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void SwitchCameraToTopDownHall();

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void RestoreFirstPersonCamera();

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void ShowHandRedLines();

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void EnableMapPreviewDashedLines();

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void RefreshMapPreviewFromNewNail();

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void PlayNailRedAndPopupLine(int32 NailIndex, float Duration);

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void StopYellowRedLoop();

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void SetHallLightConstantRed();

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void EnableDoorButtonBreathing(int32 Connected, int32 Total);

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void MonsterJumpToCageAndBreak();

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void AllLightsWhite();

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void OpenDoor();

    UFUNCTION(BlueprintImplementableEvent, Category = "CageBird|Feedback")
    void ShowWinUI(float TimeUsed, int32 CaughtCount, int32 SwitchCount);

    UFUNCTION(BlueprintImplementableEvent, Category="CageBird|Feedback")
    void OnResetStage3Visuals();

    UFUNCTION(BlueprintImplementableEvent, Category="CageBird|Feedback")
    void RefreshPuzzleActorsFromState();
};
