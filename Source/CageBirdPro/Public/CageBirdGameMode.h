#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "CageBirdGameMode.generated.h"

class ACageBirdPlayerController;
class ACageBirdGameManager;

/**
 * CageBirdPro Listen Server GameMode (server only).
 * - Host and Client are recorded by the server; default Host=A, Client=B.
 * - Host can press 1 (A) or 2 (B) before StartGame; the client role is the inverse.
 * - StartGame is only called after both controllers have pawns and a short role-choice grace has elapsed.
 */
UCLASS()
class CAGEBIRDPRO_API ACageBirdGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	ACageBirdGameMode();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void PostLogin(APlayerController* NewPlayer) override;
	virtual void Logout(AController* Exiting) override;
	virtual AActor* ChoosePlayerStart_Implementation(AController* Player) override;

	/** Server-only. bHostIsA=true for key 1, false for key 2. */
	void RequestHostRoleSelection(bool bHostIsA);
	/** Final exam: F1 in a single-host lobby or -SoloDemo launch -> start solo demo (Host=A). */
	void RequestSoloDemoStart(ACageBirdPlayerController* Requester);
	bool IsGameStarted() const { return bGameStarted; }

private:
	UPROPERTY()
	TObjectPtr<ACageBirdGameManager> GameManager;

	UPROPERTY()
	TObjectPtr<ACageBirdPlayerController> HostController;

	UPROPERTY()
	TObjectPtr<ACageBirdPlayerController> ClientController;

	UPROPERTY(EditAnywhere, Category = "CageBird|Net")
	float RoleSelectionGraceSeconds = 3.0f;

	bool bGameStarted = false;
	bool bPendingHostIsA = true;
	bool bLoggedWaitingForSecond = false;
	/** PIE-only single-local-player preview: wait briefly for a second PIE client before auto-starting. */
	bool bLoggedPieSoloWait = false;
	double PieSoloStartTime = 0.0;
	double SoloDemoLaunchStartTime = 0.0;
	double EarliestStartTime = 0.0;
	/** Final networking polish: -ClientIP=x.x.x.x[:port] parsed at standalone map load, then ClientTravel on Tick. */
	FString PendingClientIP;

	void TeleportCurrentPawnsToAssignedStarts();
	void LogPostStartState();
};
