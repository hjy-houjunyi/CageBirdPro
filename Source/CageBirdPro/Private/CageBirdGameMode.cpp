#include "CageBirdGameMode.h"

#include "CageBirdGameManager.h"
#include "CageBirdPlayerController.h"
#include "CageBirdWhiteboxActors.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerStart.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogCageBirdGameMode, Log, All);

namespace
{
	APlayerStart* FindRolePlayerStart(UWorld* World, bool bPlayerA)
	{
		if (!World)
		{
			return nullptr;
		}

		const FName DesiredTag = bPlayerA ? FName(TEXT("PlayerStartA")) : FName(TEXT("PlayerStartB"));
		const FString DesiredPrefix = bPlayerA ? TEXT("PlayerStart_A") : TEXT("PlayerStart_B");
		for (TActorIterator<APlayerStart> It(World); It; ++It)
		{
			APlayerStart* Start = *It;
			if (Start && (Start->PlayerStartTag == DesiredTag || Start->ActorHasTag(DesiredTag) ||
				Start->GetName().StartsWith(DesiredPrefix)))
			{
				return Start;
			}
		}
		return nullptr;
	}

	const TCHAR* RoleText(bool bPlayerA)
	{
		return bPlayerA ? TEXT("A") : TEXT("B");
	}

	void LogControllerSummary(ACageBirdPlayerController* Controller, const TCHAR* Side)
	{
		if (!Controller)
		{
			UE_LOG(LogCageBirdGameMode, Display, TEXT("CageBirdNet: %s=none."), Side);
			return;
		}
		const APawn* Pawn = Controller->GetPawn();
		const FVector Location = Pawn ? Pawn->GetActorLocation() : FVector::ZeroVector;
		UE_LOG(LogCageBirdGameMode, Display,
			TEXT("CageBirdNet: %s=%s role=%s Authority=%s Local=%s Pawn=%s PawnLoc=(%.1f,%.1f,%.1f)."),
			Side, *Controller->GetName(), RoleText(Controller->bIsPlayerA),
			Controller->HasAuthority() ? TEXT("true") : TEXT("false"),
			Controller->IsLocalController() ? TEXT("true") : TEXT("false"),
			Pawn ? *Pawn->GetName() : TEXT("null"),
			Location.X, Location.Y, Location.Z);
	}
}

ACageBirdGameMode::ACageBirdGameMode()
{
	PlayerControllerClass = ACageBirdPlayerController::StaticClass();
	DefaultPawnClass = ACageBirdWhiteboxPawn::StaticClass();
	HUDClass = ACageBirdWhiteboxHUD::StaticClass();
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
}

void ACageBirdGameMode::BeginPlay()
{
	Super::BeginPlay();

	UWorld* World = GetWorld();
	// Default packaged double-click has no "?listen" URL: turn this first standalone
	// map load into a real Listen Server so a Client can join 127.0.0.1:7777.
	// Explicit -SoloDemo stays standalone; PIE uses its own solo-preview branch.
	if (World && World->WorldType == EWorldType::Game && World->GetNetMode() == NM_Standalone
		&& !FParse::Param(FCommandLine::Get(), TEXT("SoloDemo")))
	{
		// Final networking polish: explicit Client mode from -ClientIP=<host>[:port].
		// Shipping has no usable console, so this is the reliable client entry point.
		// Positional "HJY_ALQ.exe <IP>[:port]" is still handled natively by the engine URL path.
		FString RawClientIP;
		if (FParse::Value(FCommandLine::Get(), TEXT("ClientIP="), RawClientIP))
		{
			FString ClientTarget = RawClientIP.TrimStartAndEnd().TrimQuotes();
			if (!ClientTarget.IsEmpty() && !ClientTarget.Contains(TEXT(" ")) && ClientTarget.Len() <= 128)
			{
				const bool bHasPort = ClientTarget.StartsWith(TEXT("["))
					? ClientTarget.Contains(TEXT("]:"))
					: ClientTarget.Contains(TEXT(":"));
				if (!bHasPort)
				{
					ClientTarget += TEXT(":7777");
				}
				PendingClientIP = ClientTarget;
				UE_LOG(LogCageBirdGameMode, Display,
					TEXT("CageBirdNet: CLIENT_CMD parsed -ClientIP=%s -> ClientTravel target=%s (default port7777 appended=%d). Not starting Host/listen."),
					*RawClientIP, *ClientTarget, bHasPort ? 0 : 1);
				return;
			}
			UE_LOG(LogCageBirdGameMode, Warning,
				TEXT("CageBirdNet: CLIENT_CMD invalid -ClientIP value [%s]; ignored, continuing as default Host."), *RawClientIP);
		}
		const FString MapPath = World->GetOutermost()->GetName();
		UE_LOG(LogCageBirdGameMode, Display,
			TEXT("CageBirdNet: default standalone launch -> ServerTravel(%s?listen) to become Listen Server host."),
			*MapPath);
		World->ServerTravel(MapPath + TEXT("?listen"), false, true);
		return;
	}
	if (World)
	{
		for (TActorIterator<ACageBirdGameManager> It(World); It; ++It)
		{
			GameManager = *It;
			break;
		}
	}

	if (!GameManager)
	{
		UE_LOG(LogCageBirdGameMode, Warning,
			TEXT("CageBirdNet: BeginPlay could not find ACageBirdGameManager; StartGame skipped."));
		return;
	}

	// Deliberately no CreatePlayer here. In Listen Server there is one local host
	// player on the server and one remote client PlayerController; nobody creates
	// a second local split-screen PlayerController.
	UE_LOG(LogCageBirdGameMode, Display,
		TEXT("CageBirdNet: GameMode BeginPlay (Listen Server). Waiting for Host and Client; no second LocalPlayer is created. Client/Host role grace=%.1fs."),
		RoleSelectionGraceSeconds);
}

void ACageBirdGameMode::PostLogin(APlayerController* NewPlayer)
{
	ACageBirdPlayerController* CageController = Cast<ACageBirdPlayerController>(NewPlayer);
	if (!CageController)
	{
		Super::PostLogin(NewPlayer);
		return;
	}

	const bool bIsHost = (NewPlayer->GetNetConnection() == nullptr) || NewPlayer->IsLocalController();
	if (bIsHost)
	{
		if (HostController && HostController != CageController)
		{
			UE_LOG(LogCageBirdGameMode, Warning, TEXT("CageBirdNet: a second host login was seen; replacing recorded host %s."), *HostController->GetName());
		}
		HostController = CageController;
		CageController->bIsPlayerA = bPendingHostIsA;
		UE_LOG(LogCageBirdGameMode, Display,
			TEXT("CageBirdNet: PostLogin Side=Host controller=%s -> bIsPlayerA=%s (default Host=A)."),
			*CageController->GetName(), RoleText(CageController->bIsPlayerA));
	}
	else
	{
		if (ClientController && ClientController != CageController)
		{
			UE_LOG(LogCageBirdGameMode, Warning, TEXT("CageBirdNet: a second client login was seen; replacing recorded client %s."), *ClientController->GetName());
		}
		ClientController = CageController;
		// The client always takes the inverse role of the host; this property replicates via OnRep_bIsPlayerA.
		CageController->bIsPlayerA = !bPendingHostIsA;
		UE_LOG(LogCageBirdGameMode, Display,
			TEXT("CageBirdNet: PostLogin Side=Client controller=%s -> bIsPlayerA=%s (inverse of Host and replicated on connect)."),
			*CageController->GetName(), RoleText(CageController->bIsPlayerA));
	}

	Super::PostLogin(NewPlayer);

	// Make the fresh Pawn's initial yaw match the controller view after ChoosePlayerStart.
	if (CageController->GetPawn())
	{
		CageController->SetControlRotation(FRotator(0.0f, CageController->GetPawn()->GetActorRotation().Yaw, 0.0f));
	}
	EarliestStartTime = 0.0;
	bLoggedWaitingForSecond = false;
	LogControllerSummary(HostController, TEXT("Host"));
	LogControllerSummary(ClientController, TEXT("Client"));
	if (!HostController || !ClientController)
	{
		UE_LOG(LogCageBirdGameMode, Display,
			TEXT("CageBirdNet: JOINED_COUNT=%d (need 2; StartGame is NOT called while only one player is connected)."),
			(HostController ? 1 : 0) + (ClientController ? 1 : 0));
	}
}

void ACageBirdGameMode::Logout(AController* Exiting)
{
	Super::Logout(Exiting);
	if (Exiting == HostController)
	{
		UE_LOG(LogCageBirdGameMode, Display, TEXT("CageBirdNet: Host logged out."));
		HostController = nullptr;
	}
	if (Exiting == ClientController)
	{
		UE_LOG(LogCageBirdGameMode, Display, TEXT("CageBirdNet: Client logged out."));
		ClientController = nullptr;
	}
	EarliestStartTime = 0.0;
}

void ACageBirdGameMode::RequestHostRoleSelection(bool bHostIsA)
{
	if (!HasAuthority() || bGameStarted || !HostController)
	{
		UE_LOG(LogCageBirdGameMode, Display,
			TEXT("CageBirdNet: HostRoleChoice ignored (authority=%s started=%s host=%s)."),
			HasAuthority() ? TEXT("true") : TEXT("false"), bGameStarted ? TEXT("true") : TEXT("false"),
			HostController ? TEXT("valid") : TEXT("null"));
		return;
	}

	bPendingHostIsA = bHostIsA;
	HostController->bIsPlayerA = bHostIsA;
	if (ClientController)
	{
		ClientController->bIsPlayerA = !bHostIsA;
	}
	TeleportCurrentPawnsToAssignedStarts();

	if (UWorld* World = GetWorld())
	{
		if (ClientController && HostController->GetPawn() && ClientController->GetPawn())
		{
			EarliestStartTime = World->GetTimeSeconds() + FMath::Max(0.0f, RoleSelectionGraceSeconds);
		}
	}

	UE_LOG(LogCageBirdGameMode, Display,
		TEXT("CageBirdNet: HOST_CHOICE key=%s -> Host role=%s, Client role=%s (Client=inverse; bIsPlayerA replicated; grace restarted %.1fs)."),
		bHostIsA ? TEXT("1/A") : TEXT("2/B"), RoleText(HostController->bIsPlayerA),
		ClientController ? RoleText(ClientController->bIsPlayerA) : TEXT("waiting"), RoleSelectionGraceSeconds);
	LogControllerSummary(HostController, TEXT("Host"));
	LogControllerSummary(ClientController, TEXT("Client"));
}

void ACageBirdGameMode::RequestSoloDemoStart(ACageBirdPlayerController* Requester)
{
	if (!HasAuthority() || !GameManager || !Requester)
	{
		return;
	}
	if (bGameStarted)
	{
		UE_LOG(LogCageBirdGameMode, Display, TEXT("CageBirdSoloDemo: StartIgnored AlreadyStarted=%d."), bGameStarted ? 1 : 0);
		return;
	}
	if (ClientController || Requester != HostController)
	{
		UE_LOG(LogCageBirdGameMode, Display,
			TEXT("CageBirdSoloDemo: StartRejected Requester=%s Reason=RequiresSingleHostLobby Client=%s."),
			*Requester->GetName(), ClientController ? TEXT("connected") : TEXT("none"));
		return;
	}
	if (!HostController->GetPawn())
	{
		UE_LOG(LogCageBirdGameMode, Display, TEXT("CageBirdSoloDemo: StartDeferred Reason=HostPawnNotReady."));
		return;
	}

	// Solo demo is always one local Host as A. No second LocalPlayer is created.
	bPendingHostIsA = true;
	HostController->bIsPlayerA = true;
	bGameStarted = true;
	GameManager->SetSoloDemoMode(true);
	UE_LOG(LogCageBirdGameMode, Display,
		TEXT("CageBirdNet: SOLO_DEMO_START Host=%s HostRole=A Client=none Source=%s PIE=%d. F1-F4 jump keys enabled."),
		*HostController->GetName(), Requester == HostController ? TEXT("F1_or_CommandLine") : TEXT("unknown"),
		(GetWorld() && GetWorld()->WorldType == EWorldType::PIE) ? 1 : 0);
	GameManager->StartGame();
	LogPostStartState();
}

void ACageBirdGameMode::TeleportCurrentPawnsToAssignedStarts()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	auto MoveControllerToRoleStart = [World](ACageBirdPlayerController* Controller)
	{
		if (!Controller || !Controller->GetPawn())
		{
			return;
		}
		if (APlayerStart* Start = FindRolePlayerStart(World, Controller->bIsPlayerA))
		{
			Controller->GetPawn()->SetActorLocationAndRotation(
				Start->GetActorLocation(), Start->GetActorRotation(), false, nullptr, ETeleportType::TeleportPhysics);
			Controller->SetControlRotation(FRotator(0.0f, Start->GetActorRotation().Yaw, 0.0f));
			if (Controller->GetNetConnection())
			{
				Controller->ClientTeleportPawnTo(Start->GetActorLocation(), Start->GetActorRotation(), true);
			}
			UE_LOG(LogCageBirdGameMode, Display,
				TEXT("CageBirdNet: role-change reposition %s -> %s (%s)."),
				*Controller->GetName(), *Start->GetName(), RoleText(Controller->bIsPlayerA));
		}
	};
	MoveControllerToRoleStart(HostController);
	MoveControllerToRoleStart(ClientController);
}

void ACageBirdGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!PendingClientIP.IsEmpty())
	{
		UWorld* TravelWorld = GetWorld();
		if (TravelWorld)
		{
			if (APlayerController* LocalPC = TravelWorld->GetFirstPlayerController())
			{
				const FString Target = PendingClientIP;
				PendingClientIP.Reset();
				UE_LOG(LogCageBirdGameMode, Display,
					TEXT("CageBirdNet: CLIENT_CMD ClientTravel now target=%s PC=%s using command-line Host address (not hardcoded loopback)."),
					*Target, *LocalPC->GetName());
				LocalPC->ClientTravel(Target, ETravelType::TRAVEL_Absolute);
				return;
			}
		}
		return;
	}

	if (!HasAuthority() || !GameManager || bGameStarted)
	{
		return;
	}

	// PIE convenience: Play-in-Editor defaults to ONE local Host. The Listen Server
	// lobby above deliberately waits for Host + Client, which left a single PIE
	// session stuck before StartGame (PlayerTick's lobby gate then ignored movement/
	// mouse). If this is PIE and only the Host exists, keep a 1s window for a second
	// PIE player to arrive and then start the normal Stage0 flow for solo preview.
	// This branch is unreachable in -game Listen Server (WorldType == Game), so the
	// two-process Host+Client flow is unchanged.
	UWorld* PieWorld = GetWorld();
	// Final exam: explicit solo demo only (launch flag -SoloDemo). Without the flag
	// a packaged single instance keeps waiting for a Client exactly as before.
	if (PieWorld && HostController && HostController->GetPawn() && !ClientController
		&& FParse::Param(FCommandLine::Get(), TEXT("SoloDemo")))
	{
		const double SoloNow = PieWorld->GetTimeSeconds();
		if (SoloDemoLaunchStartTime <= 0.0)
		{
			SoloDemoLaunchStartTime = SoloNow + 0.5;
			UE_LOG(LogCageBirdGameMode, Display,
				TEXT("CageBirdNet: SOLO_DEMO_WAIT -SoloDemo host only, waiting 0.5s for late second player before starting solo demo."));
		}
		if (SoloNow >= SoloDemoLaunchStartTime)
		{
			RequestSoloDemoStart(HostController);
			return;
		}
	}
	if (PieWorld && PieWorld->WorldType == EWorldType::PIE &&
		HostController && HostController->GetPawn() && !ClientController)
	{
		const double PieNow = PieWorld->GetTimeSeconds();
		if (PieSoloStartTime <= 0.0)
		{
			PieSoloStartTime = PieNow + 1.0;
			if (!bLoggedPieSoloWait)
			{
				bLoggedPieSoloWait = true;
				UE_LOG(LogCageBirdGameMode, Display,
					TEXT("CageBirdNet: PIE_SOLO_PREVIEW host only, waiting 1.0s for a possible second PIE player. bNewLockThrowRules=%s."),
					GameManager->Config.bNewLockThrowRules ? TEXT("true") : TEXT("false"));
			}
		}
		if (PieNow >= PieSoloStartTime)
		{
			bGameStarted = true;
			UE_LOG(LogCageBirdGameMode, Display,
				TEXT("CageBirdNet: PIE_SOLO_PREVIEW StartGame called by server ONCE for single local Host. Host=%s HostRole=%s (default Host=A). Client=none."),
				*HostController->GetName(), RoleText(HostController->bIsPlayerA));
			GameManager->StartGame();
			LogPostStartState();
			return;
		}
	}

	if (!HostController || !ClientController || !HostController->GetPawn() || !ClientController->GetPawn())
	{
		EarliestStartTime = 0.0;
		if (!bLoggedWaitingForSecond)
		{
			bLoggedWaitingForSecond = true;
			UE_LOG(LogCageBirdGameMode, Display,
				TEXT("CageBirdNet: WAITING host=%s client=%s pawns=%s/%s. StartGame not called."),
				HostController ? TEXT("yes") : TEXT("no"), ClientController ? TEXT("yes") : TEXT("no"),
				(HostController && HostController->GetPawn()) ? TEXT("yes") : TEXT("no"),
				(ClientController && ClientController->GetPawn()) ? TEXT("yes") : TEXT("no"));
		}
		return;
	}
	// Roles must always be opposite. This is only a defensive repair; RequestHostRoleSelection sets both normally.
	if (HostController->bIsPlayerA == ClientController->bIsPlayerA)
	{
		ClientController->bIsPlayerA = !HostController->bIsPlayerA;
		UE_LOG(LogCageBirdGameMode, Warning, TEXT("CageBirdNet: repaired duplicate role; Client forced to inverse %s."), RoleText(ClientController->bIsPlayerA));
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	const double Now = World->GetTimeSeconds();
	if (EarliestStartTime <= 0.0)
	{
		EarliestStartTime = Now + FMath::Max(0.0f, RoleSelectionGraceSeconds);
		UE_LOG(LogCageBirdGameMode, Display,
			TEXT("CageBirdNet: BOTH_CONNECTED Host=%s role=%s Client=%s role=%s. Host may press 1(A)/2(B); StartGame starts after %.1fs empty role-choice grace."),
			*HostController->GetName(), RoleText(HostController->bIsPlayerA),
			*ClientController->GetName(), RoleText(ClientController->bIsPlayerA), RoleSelectionGraceSeconds);
	}
	if (Now < EarliestStartTime)
	{
		return;
	}

	bGameStarted = true;
	LogControllerSummary(HostController, TEXT("Host@Start"));
	LogControllerSummary(ClientController, TEXT("Client@Start"));
	GameManager->StartGame();
	UE_LOG(LogCageBirdGameMode, Display,
		TEXT("CageBirdNet: StartGame called by server ONCE. Host=%s HostRole=%s Client=%s ClientRole=%s Stage=%d."),
		*HostController->GetName(), RoleText(HostController->bIsPlayerA),
		*ClientController->GetName(), RoleText(ClientController->bIsPlayerA),
		static_cast<int32>(GameManager->State.Stage));
	LogPostStartState();
}

void ACageBirdGameMode::LogPostStartState()
{
	LogControllerSummary(HostController, TEXT("Host@PostStart"));
	LogControllerSummary(ClientController, TEXT("Client@PostStart"));
	if (GameManager)
	{
		UE_LOG(LogCageBirdGameMode, Display,
			TEXT("CageBirdNet: PostStart Stage=%d PlayerAPos=(%.1f,%.1f,%.1f) PlayerBPos=(%.1f,%.1f,%.1f) MatchStarted=%s."),
			static_cast<int32>(GameManager->State.Stage),
			GameManager->State.PlayerAPos.X, GameManager->State.PlayerAPos.Y, GameManager->State.PlayerAPos.Z,
			GameManager->State.PlayerBPos.X, GameManager->State.PlayerBPos.Y, GameManager->State.PlayerBPos.Z,
			GameManager->bMatchStarted ? TEXT("true") : TEXT("false"));
	}
}

AActor* ACageBirdGameMode::ChoosePlayerStart_Implementation(AController* Player)
{
	if (ACageBirdPlayerController* CageController = Cast<ACageBirdPlayerController>(Player))
	{
		// In Listen Server, login calls ChoosePlayerStart before PostLogin and
		// before a remote controller's NetConnection is usable here. Host's
		// PostLogin has already recorded HostController for the later Client, so
		// that record is the reliable discriminator at this point.
		const bool bIsHostLogin = HostController ? (HostController == CageController) : true;
		const bool bDesiredPlayerA = bIsHostLogin ? bPendingHostIsA : !bPendingHostIsA;
		if (CageController->bIsPlayerA != bDesiredPlayerA)
		{
			CageController->bIsPlayerA = bDesiredPlayerA;
			UE_LOG(LogCageBirdGameMode, Display,
				TEXT("CageBirdNet: ChoosePlayerStart pre-assigned %s as %s (HostLogin=%s PendingHost=A:%s)."),
				*CageController->GetName(), RoleText(bDesiredPlayerA),
				bIsHostLogin ? TEXT("true") : TEXT("false"), bPendingHostIsA ? TEXT("true") : TEXT("false"));
		}

		const bool bUsePlayerAStart = CageController->bIsPlayerA;
		if (APlayerStart* Start = FindRolePlayerStart(GetWorld(), bUsePlayerAStart))
		{
			UE_LOG(LogCageBirdGameMode, Display,
				TEXT("CageBirdNet: ChoosePlayerStart controller=%s bIsPlayerA=%s -> %s (ActorTag=%s)."),
				*CageController->GetName(), RoleText(bUsePlayerAStart), *Start->GetName(),
				bUsePlayerAStart ? TEXT("PlayerStartA") : TEXT("PlayerStartB"));
			return Start;
		}
		UE_LOG(LogCageBirdGameMode, Warning,
			TEXT("CageBirdNet: no PlayerStart tagged PlayerStartA/B found for %s."), *CageController->GetName());
	}
	return Super::ChoosePlayerStart_Implementation(Player);
}
