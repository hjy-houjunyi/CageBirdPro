#include "CageBirdPlayerController.h"

#include "CageBirdGameMode.h"
#include "CageBirdGameManager.h"
#include "CageBirdInteractable.h"
#include "CageBirdWhiteboxActors.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "InputCoreTypes.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

// PlayerTick 接管本地玩家每帧：最小移动 -> TickHoldInteraction(DeltaTime) -> TickInteraction()。

namespace
{
	TMap<TWeakObjectPtr<ACageBirdPlayerController>, FString> GCageBirdPromptTextCache;
	TWeakObjectPtr<UWorld> GCageBirdEscapeQuitRequestedWorld;

	// Degrees per GetInputMouseDelta unit. Measured with injected relative mouse:
	// 0.25 was ~0.033 deg/unit (too slow), so 1.0 gives roughly 0.13 deg/unit.
	constexpr float CageBirdMouseLookSensitivity = 1.0f;
	constexpr float CageBirdMousePitchLimit = 75.0f;

	void PruneDeadPromptCacheEntries()
	{
		for (auto It = GCageBirdPromptTextCache.CreateIterator(); It; ++It)
		{
			if (!It.Key().IsValid())
			{
				It.RemoveCurrent();
			}
		}
	}

	struct FCageBirdNearbyInteractable
	{
		AActor* Actor = nullptr;
		ICageBirdInteractable* Interactable = nullptr;
		FString PromptText;
		float DistanceSq = 0.0f;

		bool IsValid() const
		{
			return Actor != nullptr && Interactable != nullptr;
		}
	};

	ACageBirdGameManager* FindCageBirdManager(UWorld* World)
	{
		if (!World)
		{
			return nullptr;
		}

		for (TActorIterator<ACageBirdGameManager> It(World); It; ++It)
		{
			if (ACageBirdGameManager* Manager = *It)
			{
				return Manager;
			}
		}

		return nullptr;
	}

	bool IsWithinInteractionRange(const AActor* SourceActor, const AActor* TargetActor, float Range)
	{
		if (!SourceActor || !TargetActor)
		{
			return false;
		}

		const float SafeRange = FMath::Max(0.0f, Range);
		const float DistanceSq = FVector::DistSquared(SourceActor->GetActorLocation(), TargetActor->GetActorLocation());
		return DistanceSq <= FMath::Square(SafeRange);
	}

	/**
	 * 在 2 米（Config.InteractRange）内寻找最近的可用交互对象。
	 * 没有可显示提示文本的对象视为当前不可交互，避免已携带的拼图等物体抢占最近目标。
	 */
	FCageBirdNearbyInteractable FindNearestInteractable(
		UWorld* World,
		const AActor* Seeker,
		bool bPlayerA,
		float Range)
	{
		FCageBirdNearbyInteractable Best;
		if (!World || !Seeker)
		{
			return Best;
		}

		const float SafeRange = FMath::Max(0.0f, Range);
		const float RangeSq = FMath::Square(SafeRange);
		const FVector SeekerLocation = Seeker->GetActorLocation();

		for (TActorIterator<AActor> It(World); It; ++It)
		{
			AActor* Candidate = *It;
			if (!Candidate || Candidate == Seeker || Candidate->IsHidden())
			{
				continue;
			}

			ICageBirdInteractable* Interactable = Cast<ICageBirdInteractable>(Candidate);
			if (!Interactable)
			{
				continue;
			}

			const float DistanceSq = FVector::DistSquared(SeekerLocation, Candidate->GetActorLocation());
			if (DistanceSq > RangeSq)
			{
				continue;
			}
			if (Best.IsValid() && DistanceSq >= Best.DistanceSq)
			{
				continue;
			}

			FString PromptText = Interactable->GetPromptText(bPlayerA);
			if (PromptText.IsEmpty())
			{
				// 携带中的拼图或已失效的目标用空提示表示“当前不可交互”。
				continue;
			}

			Best.Actor = Candidate;
			Best.Interactable = Interactable;
			Best.PromptText = MoveTemp(PromptText);
			Best.DistanceSq = DistanceSq;
		}

		return Best;
	}

	bool IsCageBirdServerInteractionTargetValid(
		ACageBirdPlayerController* Controller,
		AActor* Target,
		ACageBirdGameManager*& OutManager,
		APawn*& OutPawn,
		ICageBirdInteractable*& OutInteractable)
	{
		OutManager = nullptr;
		OutPawn = nullptr;
		OutInteractable = nullptr;
		if (!Controller || !Controller->HasAuthority() || !IsValid(Target))
		{
			return false;
		}

		UWorld* World = Controller->GetWorld();
		if (!World)
		{
			return false;
		}
		OutManager = FindCageBirdManager(World);
		if (!OutManager || !OutManager->bMatchStarted)
		{
			return false;
		}
		OutPawn = Controller->GetPawn();
		if (!OutPawn)
		{
			return false;
		}
		OutInteractable = Cast<ICageBirdInteractable>(Target);
		if (!OutInteractable)
		{
			return false;
		}
		return IsWithinInteractionRange(OutPawn, Target, FMath::Max(0.0f, OutManager->Config.InteractRange));
	}
}

void ACageBirdPlayerController::BeginPlay()
{
	Super::BeginPlay();

	// 两个本地 Controller 都保持 GameOnly，避免键盘事件被编辑器/UI 焦点吞掉。
	FInputModeGameOnly InputMode;
	InputMode.SetConsumeCaptureMouseDown(false);
	SetInputMode(InputMode);
	bShowMouseCursor = false;
	// WhiteboxRuntimeHost owns ViewTarget selection (Pawn in Stage0-2, Hall camera only in Stage3-4).
	bAutoManageActiveCameraTarget = false;

	UE_LOG(LogTemp, Display,
		TEXT("CageBirdPlayerController: BeginPlay InputMode=GameOnly ShowMouseCursor=%s IsLocalController=%s."),
		bShowMouseCursor ? TEXT("true") : TEXT("false"),
		IsLocalController() ? TEXT("true") : TEXT("false"));
}

void ACageBirdPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);

	if (!IsLocalController())
	{
		return;
	}

	if (!bLoggedInputMap)
	{
		bLoggedInputMap = true;
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdPlayerController: InputMap A=R B=T. Player=%s Interact=%s Movement=%s."),
			bIsPlayerA ? TEXT("A") : TEXT("B"),
			bIsPlayerA ? TEXT("R") : TEXT("T"),
			bIsPlayerA ? TEXT("WASD") : TEXT("WASD+ArrowKeys"));
	}

	// ESC is local-only. A per-world guard makes the quit request happen once even
	// if more than one local tick ever observes the key in the same process.
	if (WasInputKeyJustPressed(EKeys::Escape))
	{
		UWorld* QuitWorld = GetWorld();
		if (QuitWorld && GCageBirdEscapeQuitRequestedWorld.Get() != QuitWorld)
		{
			GCageBirdEscapeQuitRequestedWorld = QuitWorld;
			UE_LOG(LogTemp, Display,
				TEXT("CageBirdPlayerController: Escape pressed by Player=%s -> QuitGame once (A=R, B=T interact map)."),
				bIsPlayerA ? TEXT("A") : TEXT("B"));
			UKismetSystemLibrary::QuitGame(this, this, EQuitPreference::Quit, true);
		}
		return;
	}

	UWorld* World = GetWorld();
	ACageBirdGameManager* Manager = FindCageBirdManager(World);
	if (!Manager)
	{
		return;
	}

	// Final exam: R/Enter restart is only available on the win page or the caught page.
	// During normal play R stays A's interact key and is not consumed here.
	if (Manager->bMatchStarted
		&& (Manager->State.Stage == ECageBirdStage::Stage4_End || Manager->IsCaughtPending()))
	{
		const bool bRestartR = WasInputKeyJustPressed(EKeys::R);
		const bool bRestartEnter = WasInputKeyJustPressed(EKeys::Enter);
		if (bRestartR || bRestartEnter)
		{
			const TCHAR* KeyName = bRestartR ? TEXT("R") : TEXT("Enter");
			UE_LOG(LogTemp, Display, TEXT("CageBirdRestart: KeyPressed Player=%s Key=%s Authority=%d Page=%s -> %s."),
				bIsPlayerA ? TEXT("A") : TEXT("B"), KeyName, HasAuthority() ? 1 : 0,
				Manager->State.Stage == ECageBirdStage::Stage4_End ? TEXT("Win") : TEXT("Caught"),
				HasAuthority() ? TEXT("server request") : TEXT("ServerRequestRestartMatch RPC"));
			if (HasAuthority())
			{
				Manager->RequestRestartMatch(this);
			}
			else
			{
				ServerRequestRestartMatch();
			}
			return;
		}
	}

	// Final exam: solo demo stage jumps. These are available only after -SoloDemo/F1
	// started a single-host demo, never in normal two-player or plain single-instance waiting.
	if (Manager->bMatchStarted && Manager->IsSoloDemoMode() && HasAuthority())
	{
		int32 DemoTarget = 0;
		const TCHAR* DemoKey = TEXT("");
		if (WasInputKeyJustPressed(EKeys::F1)) { DemoTarget = 1; DemoKey = TEXT("F1"); }
		else if (WasInputKeyJustPressed(EKeys::F2)) { DemoTarget = 2; DemoKey = TEXT("F2"); }
		else if (WasInputKeyJustPressed(EKeys::F3)) { DemoTarget = 3; DemoKey = TEXT("F3"); }
		else if (WasInputKeyJustPressed(EKeys::F4)) { DemoTarget = 4; DemoKey = TEXT("F4"); }
		if (DemoTarget > 0)
		{
			UE_LOG(LogTemp, Display, TEXT("CageBirdSoloDemo: KeyPressed Player=%s Key=%s TargetStage=%d FromStage=%d."),
				bIsPlayerA ? TEXT("A") : TEXT("B"), DemoKey, DemoTarget, static_cast<int32>(Manager->State.Stage));
			Manager->RequestSoloDemoJump(DemoTarget, this);
			return;
		}
	}

	// PIE-only diagnostics. This logs what the input pipeline actually sees
	// (controller/pawn/view target, lobby/freeze gates, movement mode, mouse delta
	// and held movement/interact keys) without changing gameplay or -game logging.
	const bool bPieWorld = World && World->WorldType == EWorldType::PIE;
	auto EmitPieInputDiagnostic = [this, Manager](const TCHAR* Phase, float MouseDX, float MouseDY)
	{
		const FCageBirdRuntimeState& S = Manager->State;
		APawn* DiagPawn = GetPawn();
		const ACharacter* DiagCharacter = Cast<ACharacter>(DiagPawn);
		const UCharacterMovementComponent* DiagMove = DiagCharacter ? DiagCharacter->GetCharacterMovement() : nullptr;
		const AActor* DiagView = GetViewTarget();
		const FVector DiagLoc = DiagPawn ? DiagPawn->GetActorLocation() : FVector::ZeroVector;
		const FVector DiagVel = DiagPawn ? DiagPawn->GetVelocity() : FVector::ZeroVector;
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdPIE InputDiag[%s]: bMatchStarted=%d IsLocal=%d bFrozen=%d bCanDraw=%d RoomExit=%d DoorState=[%d,%d] DoorBreach=[%.2f,%.2f] bNewLockThrowRules=%d Pawn=%s Loc=(%.1f,%.1f,%.1f) Vel=(%.1f,%.1f,%.1f) MovementMode=%d IsMovingOnGround=%d MaxWalkSpeed=%.1f ViewTarget=%s ViewTargetIsPawn=%d ControlPitch=%.1f ControlYaw=%.1f MouseDX=%.2f MouseDY=%.2f PlayerInput=%s ShowCursor=%d Keys[W=%d A=%d S=%d D=%d Up=%d Down=%d Left=%d Right=%d R=%d T=%d]."),
			Phase,
			Manager->bMatchStarted ? 1 : 0, IsLocalController() ? 1 : 0, S.bFrozen ? 1 : 0, S.bCanDraw ? 1 : 0,
			S.bRoomExitUnlocked ? 1 : 0, static_cast<int32>(S.DoorState[0]), static_cast<int32>(S.DoorState[1]),
			S.DoorBreachRemaining[0], S.DoorBreachRemaining[1], Manager->Config.bNewLockThrowRules ? 1 : 0,
			*GetNameSafe(DiagPawn), DiagLoc.X, DiagLoc.Y, DiagLoc.Z, DiagVel.X, DiagVel.Y, DiagVel.Z,
			DiagMove ? static_cast<int32>(DiagMove->MovementMode) : -1,
			DiagMove && DiagMove->IsMovingOnGround() ? 1 : 0, DiagMove ? DiagMove->MaxWalkSpeed : 0.0f,
			*GetNameSafe(DiagView), DiagPawn && DiagView == DiagPawn ? 1 : 0,
			GetControlRotation().Pitch, GetControlRotation().Yaw, MouseDX, MouseDY,
			PlayerInput ? TEXT("valid") : TEXT("null"), bShowMouseCursor ? 1 : 0,
			IsInputKeyDown(EKeys::W) ? 1 : 0, IsInputKeyDown(EKeys::A) ? 1 : 0, IsInputKeyDown(EKeys::S) ? 1 : 0,
			IsInputKeyDown(EKeys::D) ? 1 : 0, IsInputKeyDown(EKeys::Up) ? 1 : 0, IsInputKeyDown(EKeys::Down) ? 1 : 0,
			IsInputKeyDown(EKeys::Left) ? 1 : 0, IsInputKeyDown(EKeys::Right) ? 1 : 0,
			IsInputKeyDown(EKeys::R) ? 1 : 0, IsInputKeyDown(EKeys::T) ? 1 : 0);
	};
	if (bPieWorld && !Manager->bMatchStarted && !bLoggedPieLobbyBlock)
	{
		bLoggedPieLobbyBlock = true;
		EmitPieInputDiagnostic(TEXT("LOBBY_WAIT"), 0.0f, 0.0f);
	}

	// Lobby gate: before the server starts the match, only the host's 1/2 role
	// choice is accepted. No mouse look, movement or interaction can advance state.
	if (!Manager->bMatchStarted)
	{
		if (HasAuthority() && World)
		{
			if (ACageBirdGameMode* GameMode = Cast<ACageBirdGameMode>(World->GetAuthGameMode()))
			{
				if (WasInputKeyJustPressed(EKeys::One))
				{
					GameMode->RequestHostRoleSelection(true);
				}
				else if (WasInputKeyJustPressed(EKeys::Two))
				{
					GameMode->RequestHostRoleSelection(false);
				}
			}
		}
		if (WasInputKeyJustPressed(EKeys::F1))
		{
			UE_LOG(LogTemp, Display, TEXT("CageBirdSoloDemo: LobbyF1 Player=%s Authority=%d -> %s."),
				bIsPlayerA ? TEXT("A") : TEXT("B"), HasAuthority() ? 1 : 0,
				HasAuthority() ? TEXT("StartSoloDemo direct") : TEXT("ServerRequestSoloDemoStart RPC"));
			if (HasAuthority())
			{
				if (ACageBirdGameMode* GameMode = Cast<ACageBirdGameMode>(World ? World->GetAuthGameMode() : nullptr))
				{
					GameMode->RequestSoloDemoStart(this);
				}
			}
			else
			{
				ServerRequestSoloDemoStart();
			}
			return;
		}
		if (CurrentHoldTarget)
		{
			CancelHold();
		}
		return;
	}

	APawn* PlayerPawn = GetPawn();
	if (!PlayerPawn)
	{
		return;
	}

	const FCageBirdRuntimeState& State = Manager->State;
	// Step E UI/FullFlow automation only: each local window may reset its own view yaw
	// on F4. This is a local camera rotation helper, not an authority RPC or gameplay rule.
	if (IsLocalController() && FParse::Param(FCommandLine::Get(), TEXT("CageBirdDoorSmoke")))
	{
		if (WasInputKeyJustPressed(EKeys::F4)) { SetControlRotation(FRotator::ZeroRotator); }
	}
	if (HasAuthority() && FParse::Param(FCommandLine::Get(), TEXT("CageBirdDoorSmoke")))
	{
		// Step C DoorSmoke-only controls (absent on normal launches and all old regressions).
		if (WasInputKeyJustPressed(EKeys::F5)) { Manager->DebugSetNewLockThrowRulesForSmoke(true); }
		else if (WasInputKeyJustPressed(EKeys::F6)) { Manager->DebugSetMonsterTargetForSmoke(1); }
		else if (WasInputKeyJustPressed(EKeys::F7)) { Manager->DebugSetMonsterTargetForSmoke(2); }
		else if (WasInputKeyJustPressed(EKeys::F8)) { Manager->DebugSetMonsterTargetForSmoke(3); }
		else if (WasInputKeyJustPressed(EKeys::F9)) { Manager->DebugSetMonsterTargetForSmoke(0); }
		else if (WasInputKeyJustPressed(EKeys::F10)) { Manager->DebugSetNewLockThrowRulesForSmoke(false); }
		else if (WasInputKeyJustPressed(EKeys::F11)) { Manager->DebugSimulateRoomSwitchForSoloSmoke(false); }
		else if (WasInputKeyJustPressed(EKeys::F12)) { Manager->DebugSoloStage0PlaceRoomBPuzzlesForSmoke(); }
	}
	TickThrowCharge();
	const bool bTopDownStage = State.Stage == ECageBirdStage::Stage3_Line || State.Stage == ECageBirdStage::Stage4_End;
	// Test-only switch for long automated regressions; normal game (flag absent)
	// lets each local Listen Server window use its own mouse for its own Pawn.
	static const bool bMouseLookDisabledForTest = FParse::Param(FCommandLine::Get(), TEXT("CageBirdDisableMouseLook"));
	float FrameMouseX = 0.0f;
	float FrameMouseY = 0.0f;

	if (!bTopDownStage && !bMouseLookDisabledForTest)
	{
		GetInputMouseDelta(FrameMouseX, FrameMouseY);
		if (FMath::Abs(FrameMouseX) + FMath::Abs(FrameMouseY) > 0.001f)
		{
			FRotator NewControlRotation = GetControlRotation();
			NewControlRotation.Yaw = FMath::UnwindDegrees(NewControlRotation.Yaw + FrameMouseX * CageBirdMouseLookSensitivity);
			NewControlRotation.Pitch = FMath::Clamp(NewControlRotation.Pitch + FrameMouseY * CageBirdMouseLookSensitivity,
				-CageBirdMousePitchLimit, CageBirdMousePitchLimit);
			NewControlRotation.Roll = 0.0f;
			SetControlRotation(NewControlRotation);
			PlayerPawn->SetActorRotation(FRotator(0.0f, NewControlRotation.Yaw, 0.0f));
			if (FMath::Abs(FrameMouseX) >= 5.0f || FMath::Abs(FrameMouseY) >= 5.0f)
			{
				UE_LOG(LogTemp, Display,
					TEXT("CageBirdPlayerController: MouseLook Player=%s MouseDX=%.2f MouseDY=%.2f ControlPitch=%.2f ControlYaw=%.2f."),
					bIsPlayerA ? TEXT("A") : TEXT("B"),
					FrameMouseX, FrameMouseY, NewControlRotation.Pitch, NewControlRotation.Yaw);
			}
		}
	}

	if (!State.bFrozen)
	{
		const FRotator ViewYawRotation(0.0f, GetControlRotation().Yaw, 0.0f);
		const FVector Forward = ViewYawRotation.Vector();
		const FVector Right(-Forward.Y, Forward.X, 0.0f);
		FVector MoveDirection = FVector::ZeroVector;
		if (bIsPlayerA)
		{
			if (IsInputKeyDown(EKeys::W)) { MoveDirection += Forward; }
			if (IsInputKeyDown(EKeys::S)) { MoveDirection -= Forward; }
			if (IsInputKeyDown(EKeys::A)) { MoveDirection -= Right; }
			if (IsInputKeyDown(EKeys::D)) { MoveDirection += Right; }
		}
		else
		{
			// Final fix: B supports WASD as well as the legacy arrow keys. Each local
			// window has its own PlayerController, so these read only the focused window's keyboard.
			if (IsInputKeyDown(EKeys::W) || IsInputKeyDown(EKeys::Up)) { MoveDirection += Forward; }
			if (IsInputKeyDown(EKeys::S) || IsInputKeyDown(EKeys::Down)) { MoveDirection -= Forward; }
			if (IsInputKeyDown(EKeys::A) || IsInputKeyDown(EKeys::Left)) { MoveDirection -= Right; }
			if (IsInputKeyDown(EKeys::D) || IsInputKeyDown(EKeys::Right)) { MoveDirection += Right; }
		}

		MoveDirection.Z = 0.0f;
		if (!MoveDirection.IsNearlyZero())
		{
			PlayerPawn->AddMovementInput(MoveDirection.GetSafeNormal(), 1.0f);
		}
	}

	if (bPieWorld)
	{
		const double DiagNow = World->GetTimeSeconds();
		if (LastPieInputDiagnosticTime < 0.0 || DiagNow - LastPieInputDiagnosticTime >= 0.5)
		{
			LastPieInputDiagnosticTime = DiagNow;
			EmitPieInputDiagnostic(TEXT("TICK"), FrameMouseX, FrameMouseY);
		}
	}

	TickHoldInteraction(DeltaTime);
	TickInteraction();
}

void ACageBirdPlayerController::TickThrowCharge()
{
	if (!IsLocalController())
	{
		return;
	}
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	ACageBirdGameManager* Manager = FindCageBirdManager(World);
	if (!Manager)
	{
		return;
	}

	const FCageBirdRuntimeState& State = Manager->State;
	const bool bCarrying = bIsPlayerA ? State.bCarryingPuzzleA : State.bCarryingPuzzleB;
	const bool bCanThrow = Manager->bMatchStarted && !State.bFrozen && bCarrying &&
		(State.Stage == ECageBirdStage::Stage1_Chase || State.Stage == ECageBirdStage::Stage2_Timer);
	const bool bHeld = IsInputKeyDown(EKeys::G) || IsInputKeyDown(EKeys::LeftMouseButton);
	const double Now = World->GetTimeSeconds();

	if (!bCanThrow)
	{
		if (bThrowCharging)
		{
			bThrowCharging = false;
			ThrowChargeValue = 0.0f;
			UE_LOG(LogTemp, Display, TEXT("CageBirdThrow: ChargeCancel Player=%s Reason=NotEligible."),
				bIsPlayerA ? TEXT("A") : TEXT("B"));
		}
		return;
	}

	if (!bThrowCharging)
	{
		if (bHeld)
		{
			bThrowCharging = true;
			ThrowChargeStartTime = Now;
			ThrowChargeValue = 0.0f;
			UE_LOG(LogTemp, Display,
				TEXT("CageBirdThrow: ChargeStart Player=%s Stage=%d Start=%.2fs Max=%.2fs."),
				bIsPlayerA ? TEXT("A") : TEXT("B"), static_cast<int32>(State.Stage),
				Manager->Config.ThrowChargeStartSeconds, Manager->Config.ThrowChargeMaxSeconds);
		}
		return;
	}

	const float StartSecs = FMath::Max(0.0f, Manager->Config.ThrowChargeStartSeconds);
	const float MaxSecs = FMath::Max(StartSecs + 0.01f, Manager->Config.ThrowChargeMaxSeconds);
	const double Held = Now - ThrowChargeStartTime;
	if (bHeld)
	{
		ThrowChargeValue = FMath::Clamp(static_cast<float>(Held - StartSecs) / (MaxSecs - StartSecs), 0.0f, 1.0f);
		return;
	}

	const float Charge = ThrowChargeValue;
	const bool bArmed = Held >= StartSecs;
	bThrowCharging = false;
	ThrowChargeValue = 0.0f;
	if (!bArmed)
	{
		UE_LOG(LogTemp, Display, TEXT("CageBirdThrow: ChargeCancel Player=%s Reason=TooShort Held=%.3fs."),
			bIsPlayerA ? TEXT("A") : TEXT("B"), Held);
		return;
	}
	UE_LOG(LogTemp, Display, TEXT("CageBirdThrow: ChargeRelease Player=%s Held=%.3fs Charge=%.3f."),
		bIsPlayerA ? TEXT("A") : TEXT("B"), Held, Charge);
	ServerThrowPuzzle(Charge);
}

void ACageBirdPlayerController::CancelThrowCharge()
{
	bThrowCharging = false;
	ThrowChargeValue = 0.0f;
}

void ACageBirdPlayerController::TickInteraction()
{
	UWorld* World = GetWorld();
	APawn* PlayerPawn = GetPawn();
	ACageBirdGameManager* Manager = FindCageBirdManager(World);

	if (!World || !PlayerPawn || !Manager)
	{
		if (CurrentHoldTarget)
		{
			CancelHold();
		}
		HidePrompt();
		return;
	}

	const FCageBirdConfig& Config = Manager->Config;
	const FCageBirdRuntimeState& State = Manager->State;

	if (!Manager->bMatchStarted)
	{
		if (CurrentHoldTarget)
		{
			CancelHold();
		}
		HidePrompt();
		return;
	}

	// 被吃、转场短停、Stage3 黄灯等冻结期间：不接受新交互，也不显示按键提示。
	if (State.bFrozen)
	{
		if (CurrentHoldTarget)
		{
			CancelHold();
		}
		HidePrompt();
		return;
	}

	if (CurrentHoldTarget && (!IsValid(CurrentHoldTarget.Get()) || !Cast<ICageBirdInteractable>(CurrentHoldTarget.Get())))
	{
		CurrentHoldTarget = nullptr;
		CurrentHoldProgress = 0.0f;
	}

	const float InteractRange = FMath::Max(0.0f, Config.InteractRange);

	// 已有长按正在进行时，先独立维护这个长按：它的继续不依赖“当前最近可交互目标”
	// 是否仍返回非空提示（宽限期可能隐藏新长按提示，但已经按住的那一次必须能走完）。
	if (CurrentHoldTarget)
	{
		if (!IsWithinInteractionRange(PlayerPawn, CurrentHoldTarget.Get(), InteractRange))
		{
			CancelHold();
		}
		else
		{
			if (ICageBirdInteractable* HoldInteractable = Cast<ICageBirdInteractable>(CurrentHoldTarget.Get()))
			{
				const FString HoldPrompt = HoldInteractable->GetPromptText(bIsPlayerA);
				if (HoldPrompt.IsEmpty())
				{
					HidePrompt();
				}
				else
				{
					ShowPrompt(HoldPrompt);
				}
			}
			else
			{
				CancelHold();
			}

			if (CurrentHoldTarget)
			{
				// 已经开始的长按由 TickHoldInteraction 负责推进；这里不重复调用 Interact。
				return;
			}
		}
	}

	const FCageBirdNearbyInteractable Best = FindNearestInteractable(World, PlayerPawn, bIsPlayerA, InteractRange);

	if (!Best.IsValid())
	{
		HidePrompt();
		return;
	}

	const float HoldTime = Best.Interactable->GetHoldTime();

	// Stage3 黄灯由 bFrozen 挡住；红末宽限时 bCanDraw=false，
	// 已有长按已在上面继续处理，这里只禁止新发起钉子长按。
	if (HoldTime > 0.0f && State.Stage == ECageBirdStage::Stage3_Line && !State.bCanDraw)
	{
		HidePrompt();
		return;
	}

	// 一次只显示一条提示。
	ShowPrompt(Best.PromptText);

	if (!WasInteractPressed())
	{
		return;
	}

	if (HoldTime > 0.0f)
	{
		// Local presentation starts immediately; the server records the hold start
		// and validates the elapsed 0.6s/1.0s threshold when CompleteHold arrives.
		CurrentHoldTarget = Best.Actor;
		CurrentHoldProgress = 0.0f;
		ServerBeginHold(Best.Actor);
		return;
	}

	// 普通点按类：拾取、放入、灯闸、门边确认等，只由服务器执行。
	ServerInteract(Best.Actor);
}

void ACageBirdPlayerController::TickHoldInteraction(float DeltaTime)
{
	if (!CurrentHoldTarget)
	{
		CurrentHoldProgress = 0.0f;
		return;
	}

	AActor* HoldActor = CurrentHoldTarget.Get();
	ICageBirdInteractable* Holdable = Cast<ICageBirdInteractable>(HoldActor);
	if (!IsValid(HoldActor) || !Holdable)
	{
		CurrentHoldTarget = nullptr;
		CurrentHoldProgress = 0.0f;
		return;
	}

	if (!IsInteractHeld())
	{
		CancelHold();
		return;
	}

	UWorld* World = GetWorld();
	ACageBirdGameManager* Manager = FindCageBirdManager(World);
	APawn* PlayerPawn = GetPawn();

	if (!PlayerPawn)
	{
		CancelHold();
		return;
	}

	if (Manager)
	{
		// 冻结（被吃锁、进入黄灯等）取消当前长按。
		if (Manager->State.bFrozen)
		{
			CancelHold();
			return;
		}

		// 离开 2 米范围则取消本次蓄力；已完成格由具体交互对象自己保留。
		if (!IsWithinInteractionRange(PlayerPawn, HoldActor, Manager->Config.InteractRange))
		{
			CancelHold();
			return;
		}
	}

	const float HoldTime = Holdable->GetHoldTime();
	if (HoldTime <= 0.0f)
	{
		CancelHold();
		return;
	}

	CurrentHoldProgress += FMath::Max(0.0f, DeltaTime);

	if (CurrentHoldProgress >= HoldTime)
	{
		// Clear local state before sending so a replicated state change cannot
		// re-enter this completion. The server owns the actual completion.
		AActor* CompletedTarget = HoldActor;
		CurrentHoldTarget = nullptr;
		CurrentHoldProgress = 0.0f;
		ServerCompleteHold(CompletedTarget);
	}
}

bool ACageBirdPlayerController::WasInteractPressed() const
{
	if (bIsPlayerA)
	{
		return WasInputKeyJustPressed(EKeys::R);
	}

	return WasInputKeyJustPressed(EKeys::T);
}

bool ACageBirdPlayerController::IsInteractHeld() const
{
	if (bIsPlayerA)
	{
		return IsInputKeyDown(EKeys::R);
	}

	return IsInputKeyDown(EKeys::T);
}

void ACageBirdPlayerController::ShowPrompt(const FString& PromptText)
{
	PruneDeadPromptCacheEntries();
	const TWeakObjectPtr<ACageBirdPlayerController> Key(this);
	CurrentPromptText = PromptText;

	if (const FString* ExistingText = GCageBirdPromptTextCache.Find(Key))
	{
		if (*ExistingText == PromptText)
		{
			return;
		}
	}

	GCageBirdPromptTextCache.Add(Key, PromptText);
	UE_LOG(LogTemp, Display, TEXT("CageBirdWhitebox prompt: Player=%s Text=%s"),
		bIsPlayerA ? TEXT("A") : TEXT("B"), *PromptText);
	OnShowPrompt(PromptText);
}

void ACageBirdPlayerController::HidePrompt()
{
	PruneDeadPromptCacheEntries();
	const TWeakObjectPtr<ACageBirdPlayerController> Key(this);
	CurrentPromptText.Reset();

	if (GCageBirdPromptTextCache.Remove(Key) == 0)
	{
		return;
	}

	OnHidePrompt();
}

void ACageBirdPlayerController::CancelHold()
{
	AActor* CancelledTarget = CurrentHoldTarget.Get();
	if (CancelledTarget && IsLocalController())
	{
		ServerCancelHold(CancelledTarget);
	}

	ClearServerHold();
	CurrentHoldTarget = nullptr;
	CurrentHoldProgress = 0.0f;
}

void ACageBirdPlayerController::ClearServerHold()
{
	ServerHoldTarget = nullptr;
	ServerHoldStartTime = 0.0;
	++ServerHoldSerial;
}

void ACageBirdPlayerController::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ACageBirdPlayerController, bIsPlayerA);
}

void ACageBirdPlayerController::OnRep_bIsPlayerA()
{
	bLoggedInputMap = false;
	UE_LOG(LogTemp, Display,
		TEXT("CageBirdNetRole: OnRep bIsPlayerA=%s PlayerController=%s Local=%s."),
		bIsPlayerA ? TEXT("true") : TEXT("false"), *GetName(),
		IsLocalController() ? TEXT("true") : TEXT("false"));
	if (CurrentHoldTarget)
	{
		CancelHold();
	}
	HidePrompt();
}

void ACageBirdPlayerController::ServerInteract_Implementation(AActor* Target)
{
	ACageBirdGameManager* Manager = nullptr;
	APawn* ServerPawn = nullptr;
	ICageBirdInteractable* Interactable = nullptr;
	if (!IsCageBirdServerInteractionTargetValid(this, Target, Manager, ServerPawn, Interactable))
	{
		return;
	}
	if (Manager->State.bFrozen || Interactable->GetHoldTime() > 0.0f)
	{
		return;
	}
	if (Interactable->GetPromptText(bIsPlayerA).IsEmpty())
	{
		return;
	}

	Interactable->Interact(bIsPlayerA);
	UE_LOG(LogTemp, Display,
		TEXT("CageBirdNetRPC: ServerInteract accepted Player=%s Target=%s."),
		bIsPlayerA ? TEXT("A") : TEXT("B"), *Target->GetName());
}

void ACageBirdPlayerController::ServerThrowPuzzle_Implementation(float Charge01)
{
	UWorld* World = GetWorld();
	ACageBirdGameManager* Manager = FindCageBirdManager(World);
	auto Reject = [this, World, Manager](const TCHAR* Reason, float Charge)
	{
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdThrow: ServerThrowPuzzle rejected Player=%s Reason=%s Charge=%.3f Stage=%d Cooldown=%.2f Serial=%d."),
			bIsPlayerA ? TEXT("A") : TEXT("B"), Reason, Charge,
			Manager ? static_cast<int32>(Manager->State.Stage) : -1,
			Manager ? Manager->Config.ThrowCooldownSeconds : -1.0f, ServerThrowSerial);
	};

	if (!HasAuthority() || !World || !Manager)
	{
		Reject(TEXT("NoAuthorityOrManager"), Charge01);
		return;
	}
	const FCageBirdRuntimeState& S = Manager->State;
	if (!Manager->bMatchStarted)
	{
		Reject(TEXT("MatchNotStarted"), Charge01);
		return;
	}
	if (S.Stage != ECageBirdStage::Stage1_Chase && S.Stage != ECageBirdStage::Stage2_Timer)
	{
		Reject(TEXT("StageNotThrowable"), Charge01);
		return;
	}
	if (S.bFrozen)
	{
		Reject(TEXT("Frozen"), Charge01);
		return;
	}
	if (!FMath::IsFinite(Charge01) || Charge01 < 0.0f || Charge01 > 1.0f)
	{
		Reject(TEXT("ChargeOutOfRange"), Charge01);
		return;
	}
	const double Now = World->GetTimeSeconds();
	if (LastServerThrowTime > -900.0 && Now - LastServerThrowTime < FMath::Max(0.0f, Manager->Config.ThrowCooldownSeconds))
	{
		Reject(TEXT("Cooldown"), Charge01);
		return;
	}

	const bool bCarryingState = bIsPlayerA ? S.bCarryingPuzzleA : S.bCarryingPuzzleB;
	if (!bCarryingState)
	{
		Reject(TEXT("CarryingStateFalse"), Charge01);
		return;
	}

	ACageBirdPuzzleItem* CarriedItem = nullptr;
	int32 CarriedCount = 0;
	for (TActorIterator<ACageBirdPuzzleItem> It(World); It; ++It)
	{
		ACageBirdPuzzleItem* Candidate = *It;
		if (!Candidate || !Candidate->IsCarriedByPlayer(bIsPlayerA))
		{
			continue;
		}
		++CarriedCount;
		if (Candidate->Carrier != this)
		{
			Reject(TEXT("CarrierMismatch"), Charge01);
			return;
		}
		CarriedItem = Candidate;
	}
	if (CarriedCount != 1 || !CarriedItem)
	{
		Reject(CarriedCount > 1 ? TEXT("AmbiguousCarriedItem") : TEXT("NoCarriedItem"), Charge01);
		return;
	}
	if (CarriedItem->bPlaced || CarriedItem->bInFlight)
	{
		Reject(TEXT("AlreadyPlacedOrInFlight"), Charge01);
		return;
	}
	const int32 Index = CarriedItem->PuzzleIndex;
	if (!S.PuzzlePlaced.IsValidIndex(Index) || S.PuzzlePlaced[Index] ||
		!S.PuzzlePickedUp.IsValidIndex(Index) || !S.PuzzlePickedUp[Index])
	{
		Reject(TEXT("InvalidOrAlreadyPlacedPuzzle"), Charge01);
		return;
	}

	const int32 NewSerial = ServerThrowSerial + 1;
	if (!Manager->LaunchThrownPuzzle(CarriedItem, bIsPlayerA, Charge01, NewSerial, GetControlRotation()))
	{
		Reject(TEXT("LaunchRejected"), Charge01);
		return;
	}
	ServerThrowSerial = NewSerial;
	LastServerThrowTime = Now;
}

void ACageBirdPlayerController::ServerBeginHold_Implementation(AActor* Target)
{
	ACageBirdGameManager* Manager = nullptr;
	APawn* ServerPawn = nullptr;
	ICageBirdInteractable* Interactable = nullptr;
	if (!IsCageBirdServerInteractionTargetValid(this, Target, Manager, ServerPawn, Interactable))
	{
		return;
	}
	if (Manager->State.bFrozen || Interactable->GetHoldTime() <= 0.0f)
	{
		return;
	}
	if (Interactable->GetPromptText(bIsPlayerA).IsEmpty())
	{
		return;
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	ServerHoldTarget = Target;
	ServerHoldStartTime = World->GetTimeSeconds();
	++ServerHoldSerial;
	UE_LOG(LogTemp, Display,
		TEXT("CageBirdNetRPC: ServerBeginHold accepted Player=%s Target=%s HoldTime=%.2f Serial=%d."),
		bIsPlayerA ? TEXT("A") : TEXT("B"), *Target->GetName(), Interactable->GetHoldTime(), ServerHoldSerial);
}

void ACageBirdPlayerController::ServerCompleteHold_Implementation(AActor* Target)
{
	ACageBirdGameManager* Manager = nullptr;
	APawn* ServerPawn = nullptr;
	ICageBirdInteractable* Interactable = nullptr;
	if (!IsCageBirdServerInteractionTargetValid(this, Target, Manager, ServerPawn, Interactable))
	{
		ClearServerHold();
		return;
	}
	if (ServerHoldTarget.Get() != Target)
	{
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdNetRPC: ServerCompleteHold rejected (no matching begin) Player=%s Target=%s."),
			bIsPlayerA ? TEXT("A") : TEXT("B"), *Target->GetName());
		return;
	}

	const float HoldTime = Interactable->GetHoldTime();
	if (HoldTime <= 0.0f)
	{
		ClearServerHold();
		return;
	}
	UWorld* World = GetWorld();
	if (!World)
	{
		ClearServerHold();
		return;
	}

	const double Elapsed = World->GetTimeSeconds() - ServerHoldStartTime;
	if (Manager->State.bFrozen || Elapsed + 0.15 < static_cast<double>(HoldTime))
	{
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdNetRPC: ServerCompleteHold rejected Player=%s Target=%s Elapsed=%.3f HoldTime=%.2f Frozen=%s."),
			bIsPlayerA ? TEXT("A") : TEXT("B"), *Target->GetName(), Elapsed, HoldTime,
			Manager->State.bFrozen ? TEXT("true") : TEXT("false"));
		ClearServerHold();
		return;
	}
	if (Elapsed > static_cast<double>(HoldTime) + 0.75)
	{
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdNetRPC: ServerCompleteHold rejected (stale) Player=%s Target=%s Elapsed=%.3f HoldTime=%.2f."),
			bIsPlayerA ? TEXT("A") : TEXT("B"), *Target->GetName(), Elapsed, HoldTime);
		ClearServerHold();
		return;
	}

	ClearServerHold();
	Interactable->CompleteHold(bIsPlayerA);
	UE_LOG(LogTemp, Display,
		TEXT("CageBirdNetRPC: ServerCompleteHold accepted Player=%s Target=%s Elapsed=%.3f HoldTime=%.2f."),
		bIsPlayerA ? TEXT("A") : TEXT("B"), *Target->GetName(), Elapsed, HoldTime);
}

void ACageBirdPlayerController::ServerCancelHold_Implementation(AActor* Target)
{
	if (!HasAuthority())
	{
		return;
	}
	if (ServerHoldTarget.IsValid() && (!Target || ServerHoldTarget.Get() == Target))
	{
		ClearServerHold();
	}
}

void ACageBirdPlayerController::ServerRequestRestartMatch_Implementation()
{
	ACageBirdGameManager* Manager = FindCageBirdManager(GetWorld());
	if (!Manager)
	{
		UE_LOG(LogTemp, Display, TEXT("CageBirdRestart: ServerRPC received but Manager missing From=%s."), *GetName());
		return;
	}
	UE_LOG(LogTemp, Display, TEXT("CageBirdRestart: ServerRPC received From=%s Role=%s."), *GetName(),
		bIsPlayerA ? TEXT("A") : TEXT("B"));
	Manager->RequestRestartMatch(this);
}

void ACageBirdPlayerController::ServerRequestSoloDemoStart_Implementation()
{
	ACageBirdGameMode* GameMode = GetWorld() ? Cast<ACageBirdGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (GameMode)
	{
		GameMode->RequestSoloDemoStart(this);
	}
	else
	{
		UE_LOG(LogTemp, Display, TEXT("CageBirdSoloDemo: ServerRPC received but GameMode missing From=%s."), *GetName());
	}
}

void ACageBirdPlayerController::ClientTeleportPawnTo_Implementation(
	const FVector& Location, const FRotator& NewRotation, bool bResetViewControl)
{
	APawn* LocalPawn = GetPawn();
	if (!LocalPawn)
	{
		return;
	}
	if (ACharacter* LocalCharacter = Cast<ACharacter>(LocalPawn))
	{
		if (UCharacterMovementComponent* Movement = LocalCharacter->GetCharacterMovement())
		{
			Movement->StopMovementImmediately();
		}
	}
	LocalPawn->SetActorLocationAndRotation(Location, NewRotation, false, nullptr, ETeleportType::TeleportPhysics);
	if (bResetViewControl)
	{
		SetControlRotation(FRotator(0.0f, NewRotation.Yaw, 0.0f));
	}
	UE_LOG(LogTemp, Display,
		TEXT("CageBirdNetTeleport: ClientTeleportPawnTo applied Player=%s Pawn=%s Loc=(%.1f,%.1f,%.1f) Yaw=%.1f ResetView=%s."),
		bIsPlayerA ? TEXT("A") : TEXT("B"), *LocalPawn->GetName(), Location.X, Location.Y, Location.Z,
		NewRotation.Yaw, bResetViewControl ? TEXT("true") : TEXT("false"));
}
