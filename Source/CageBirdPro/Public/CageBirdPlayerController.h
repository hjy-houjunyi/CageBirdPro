#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "Net/UnrealNetwork.h"
#include "CageBirdPlayerController.generated.h"

class AActor;

UCLASS()
class CAGEBIRDPRO_API ACageBirdPlayerController : public APlayerController
{
    GENERATED_BODY()

public:
    UFUNCTION(BlueprintCallable, Category = "CageBird|Interact")
    void TickInteraction();

    UFUNCTION(BlueprintCallable, Category = "CageBird|Interact")
    void TickHoldInteraction(float DeltaTime);

    UFUNCTION(BlueprintCallable, Category = "CageBird|Interact")
    bool WasInteractPressed() const;

    UFUNCTION(BlueprintCallable, Category = "CageBird|Interact")
    bool IsInteractHeld() const;

    UFUNCTION(BlueprintCallable, Category = "CageBird|Interact")
    void ShowPrompt(const FString& PromptText);

    UFUNCTION(BlueprintCallable, Category = "CageBird|Interact")
    void HidePrompt();

    UFUNCTION(BlueprintCallable, Category = "CageBird|Interact")
    void CancelHold();

    UFUNCTION(BlueprintCallable, Category = "CageBird|Throw")
    void CancelThrowCharge();

    bool IsChargingThrow() const { return bThrowCharging; }
    float GetThrowCharge01() const { return bThrowCharging ? ThrowChargeValue : 0.0f; }

    virtual void BeginPlay() override;
    virtual void PlayerTick(float DeltaTime) override;
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

    UPROPERTY(ReplicatedUsing = OnRep_bIsPlayerA, EditAnywhere, BlueprintReadWrite, Category = "CageBird|Role")
    bool bIsPlayerA = true;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|Interact")
    TObjectPtr<AActor> CurrentHoldTarget = nullptr;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|Interact")
    float CurrentHoldProgress = 0.0f;

    /** Last prompt passed to ShowPrompt; Whitebox HUD reads it every frame. */
    UPROPERTY(BlueprintReadOnly, Category = "CageBird|Interact")
    FString CurrentPromptText;

    /** True on the server while a validated hold is in progress for this player. */
    bool HasActiveServerHold() const { return ServerHoldTarget.IsValid(); }

protected:
    UFUNCTION()
    void OnRep_bIsPlayerA();

    UFUNCTION(BlueprintImplementableEvent, Category="CageBird|UI")
    void OnShowPrompt(const FString& PromptText);

    UFUNCTION(BlueprintImplementableEvent, Category="CageBird|UI")
    void OnHidePrompt();

    // Client -> authority. Target pointers are map actors already replicated to the client.
    UFUNCTION(Server, Reliable)
    void ServerInteract(AActor* Target);

    /** Client -> authority. Charge01 is clamped/validated on the server; direction comes from server ControlRotation. */
    UFUNCTION(Server, Reliable)
    void ServerThrowPuzzle(float Charge01);

    UFUNCTION(Server, Reliable)
    void ServerBeginHold(AActor* Target);

    UFUNCTION(Server, Reliable)
    void ServerCompleteHold(AActor* Target);

    UFUNCTION(Server, Reliable)
    void ServerCancelHold(AActor* Target);

    /** Final exam: client R/Enter on win/caught page -> server validates restart. */
    UFUNCTION(Server, Reliable)
    void ServerRequestRestartMatch();

    /** Final exam: local F1 in a single-host lobby -> server starts the solo demo. */
    UFUNCTION(Server, Reliable)
    void ServerRequestSoloDemoStart();

public:
    /** Server -> owning client: snap the local pawn after authoritative teleport. */
    UFUNCTION(Client, Reliable)
    void ClientTeleportPawnTo(const FVector& Location, const FRotator& NewRotation, bool bResetViewControl);

private:
    bool bLoggedInputMap = false;
    bool bLoggedPieLobbyBlock = false;
    double LastPieInputDiagnosticTime = -1.0;
    bool bThrowCharging = false;
    double ThrowChargeStartTime = 0.0;
    float ThrowChargeValue = 0.0f;
    double LastServerThrowTime = -1000.0;
    int32 ServerThrowSerial = 0;
    TWeakObjectPtr<AActor> ServerHoldTarget;
    double ServerHoldStartTime = 0.0;
    int32 ServerHoldSerial = 0;

    void ClearServerHold();
    void TickThrowCharge();
};
