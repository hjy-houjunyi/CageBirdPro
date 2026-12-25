#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Net/UnrealNetwork.h"
#include "CageBirdMonsterAI.generated.h"

class ACageBirdGameManager;
class ACageBirdPlayerController;

UCLASS()
class CAGEBIRDPRO_API ACageBirdMonsterAI : public AActor
{
    GENERATED_BODY()

public:
    ACageBirdMonsterAI();

    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

    /** Server-only entry for hidden/scale presentation that clients receive via OnRep. */
    void SetServerVisualPresentation(bool bInHidden, float Scale);

    UFUNCTION()
    void OnRep_VisualPresentation();

    UFUNCTION(BlueprintCallable, Category = "CageBird|Monster")
    void TickMonster(float DeltaTime);

    UFUNCTION(BlueprintCallable, Category = "CageBird|Monster")
    void SetMonsterTarget(int32 NewTarget);

    UFUNCTION(BlueprintCallable, Category = "CageBird|Monster")
    AActor* ResolveTargetActor(int32 Target) const;

    UFUNCTION(BlueprintCallable, Category = "CageBird|Monster")
    void MoveTowardsTarget(AActor* Target, float Speed, float DeltaTime);

    UFUNCTION(BlueprintCallable, Category = "CageBird|Monster")
    bool CheckCatchPlayer() const;

    UFUNCTION(BlueprintCallable, Category = "CageBird|Monster")
    void StopAndDimShrink();

    UFUNCTION(BlueprintCallable, Category = "CageBird|Monster")
    void PlayVoiceDirectionalShift();

    UFUNCTION(BlueprintCallable, Category="CageBird|Monster")
    void SetMonsterCollisionEnabled(bool bEnabled);

    /** Server-only: 0 closed .. 1 fully open. Replicated to clients for the Boss jaw presentation. */
    void SetServerMouthOpen(float InOpen);

    float GetMouthOpen() const { return ReplicatedMouthOpen; }

    UFUNCTION()
    void OnRep_MouthOpen();

    /**
     * Presentation-only proximity query. Mirrors the capture conditions but
     * expands the horizontal radius by ExtraRadius; it never calls OnPlayerCaught
     * and does not change the capture rule.
     */
    bool IsWithinCatchWarningRange(float ExtraRadius) const;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Refs")
    TObjectPtr<ACageBirdGameManager> Manager;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|Monster")
    bool bNeedTurn = false;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|Monster")
    float TurnTimer = 0.0f;

private:
	int32 LastLoggedMonsterSpeedZone = -1;
	/** Step J: server-only bite windup state. Not replicated (mouth/scale already are). */
	int32 BiteWindupPlayerIndex = INDEX_NONE;
	float BiteWindupRemainingSeconds = 0.0f;

	/** Tight bite-contact query for one tick; optional 2D distance for logs/tests. */
	ACageBirdPlayerController* FindBiteCandidate(float* OutDistance2D = nullptr) const;
	void CancelBiteWindup();
	void TickBiteAttack(float DeltaTime);

	/** Step F: StopAndDimShrink is called every idle tick; latch the audio cue once per stop. */
	bool bStopAudioLatched = false;

    UPROPERTY(ReplicatedUsing = OnRep_VisualPresentation)
    bool bReplicatedHidden = false;

    UPROPERTY(ReplicatedUsing = OnRep_VisualPresentation)
    float ReplicatedVisualScale = 1.0f;

    UPROPERTY(ReplicatedUsing = OnRep_MouthOpen)
    float ReplicatedMouthOpen = 0.0f;

    bool bLoggedMouthOpenPresentation = false;

    void ApplyReplicatedVisualPresentation();

protected:
    virtual void ApplyMouthOpenPresentation(float InOpen);

    UFUNCTION(BlueprintImplementableEvent, Category="CageBird|Feedback")
    void OnStopAndDimShrink();

    UFUNCTION(BlueprintImplementableEvent, Category="CageBird|Feedback")
    void OnVoiceDirectionalShift();
};
