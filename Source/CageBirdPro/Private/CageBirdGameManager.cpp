#include "CageBirdGameManager.h"

#include "CageBirdLightTimerComponent.h"
#include "CageBirdMonsterAI.h"
#include "CageBirdPlayerController.h"
#include "CageBirdWhiteboxActors.h"
#include "Components/AudioComponent.h"
#include "Components/BoxComponent.h"
#include "Components/LightComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PawnMovementComponent.h"
#include "Misc/CommandLine.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundWave.h"
#include "TimerManager.h"

namespace
{
	constexpr int32 CageBirdPuzzleSlotCount = 5;
	constexpr float CageBirdMinTimerDelay = 0.0001f;
	constexpr float CageBirdStage1BannerSeconds = 2.0f;
	constexpr float CageBirdStage2PromptSeconds = 2.0f;
	// Map-authored floor spans (CubeGridToolOutput floor meshes). Locked players are
	// clamped to their own room with the 30cm capsule radius as an inset. This is a
	// server-authoritative safety net behind the RoomDoor Pawn collision.
	constexpr float CageBirdRoomAFloorMinX = -4400.0f;
	constexpr float CageBirdRoomAFloorMaxX = -3800.0f;
	constexpr float CageBirdRoomAFloorMinY = 2200.0f;
	constexpr float CageBirdRoomAFloorMaxY = 2800.0f;
	constexpr float CageBirdRoomBFloorMinX = -2890.0f;
	constexpr float CageBirdRoomBFloorMaxX = -2290.0f;
	constexpr float CageBirdRoomBFloorMinY = 2210.0f;
	constexpr float CageBirdRoomBFloorMaxY = 2810.0f;
	constexpr float CageBirdRoomClampCapsuleInset = 30.0f;

	const TCHAR* GetCageBirdStageDebugName(ECageBirdStage Stage)
	{
		switch (Stage)
		{
		case ECageBirdStage::Stage0_Learn:
			return TEXT("Stage0_Learn");
		case ECageBirdStage::Stage1_Chase:
			return TEXT("Stage1_Chase");
		case ECageBirdStage::Stage2_Timer:
			return TEXT("Stage2_Timer");
		case ECageBirdStage::Stage3_Line:
			return TEXT("Stage3_Line");
		case ECageBirdStage::Stage4_End:
			return TEXT("Stage4_End");
		default:
			return TEXT("Unknown");
		}
	}

	// 仅用于白盒验收：不改变原 BPE 调用或状态机，只在同一位置追加屏幕 Debug。
void ShowCageBirdWhiteboxDebug(const FString& Message, float Duration = 2.5f, FColor Color = FColor::Cyan)
{
	// Step E presentation: transient whitebox debug strings are replaced by the
	// Canvas HUD, but keep the same UE_LOG lines for existing smoke/regression tools.
	(void)Duration;
	(void)Color;
	UE_LOG(LogTemp, Display, TEXT("CageBirdWhitebox: %s"), *Message);
}

	/**
	 * 头文件没有为快照归档、延迟回调令牌提供成员。
	 * 这里只保存“入口快照”和异步流程令牌，不保存实时游戏状态；
	 * 实时真相仍只有 ACageBirdGameManager::State。
	 */
	struct FCageBirdAsyncFlow
	{
		uint64 Generation = 0;
		bool bCaughtPending = false;
		bool bStage0To1Pending = false;
		double CatchProtectionUntil = 0.0;
		TMap<ECageBirdStage, FCageBirdRuntimeState> EntrySnapshots;
	};

	TMap<TWeakObjectPtr<ACageBirdGameManager>, FCageBirdAsyncFlow> GCageBirdAsyncFlows;

	FCageBirdAsyncFlow& GetAsyncFlow(ACageBirdGameManager* Manager)
	{
		const TWeakObjectPtr<ACageBirdGameManager> Key(Manager);
		if (FCageBirdAsyncFlow* Existing = GCageBirdAsyncFlows.Find(Key))
		{
			return *Existing;
		}
		return GCageBirdAsyncFlows.Add(Key, FCageBirdAsyncFlow());
	}

	void CancelPendingAsync(ACageBirdGameManager* Manager)
	{
		FCageBirdAsyncFlow& Flow = GetAsyncFlow(Manager);
		++Flow.Generation;
		Flow.bCaughtPending = false;
		Flow.bStage0To1Pending = false;
		if (Manager)
		{
			Manager->bNetCaughtPending = false;
		}
	}

	bool HasPendingCaught(ACageBirdGameManager* Manager)
	{
		return GetAsyncFlow(Manager).bCaughtPending;
	}

	void EnsureStateArrays(FCageBirdRuntimeState& RuntimeState, const FCageBirdConfig& Config)
	{
		if (RuntimeState.PuzzlePickedUp.Num() != CageBirdPuzzleSlotCount)
		{
			RuntimeState.PuzzlePickedUp.Init(false, CageBirdPuzzleSlotCount);
		}
		if (RuntimeState.PuzzlePlaced.Num() != CageBirdPuzzleSlotCount)
		{
			RuntimeState.PuzzlePlaced.Init(false, CageBirdPuzzleSlotCount);
		}

		const int32 NailCount = FMath::Max(0, Config.NailsTotal);
		if (RuntimeState.Nails.Num() != NailCount)
		{
			RuntimeState.Nails.Empty(NailCount);
			RuntimeState.Nails.SetNum(NailCount);
		}
	}

	int32 GetMonsterTargetDoorSlot(int32 Target)
	{
		return Target == 1 ? 0 : (Target == 2 ? 1 : -1);
	}

	void ResetRoomDoorStateForStage(FCageBirdRuntimeState& RuntimeState, const TCHAR* Reason)
	{
		RuntimeState.DoorState[0] = ECageBirdRoomDoorState::Intact;
		RuntimeState.DoorState[1] = ECageBirdRoomDoorState::Intact;
		RuntimeState.DoorBreachRemaining[0] = 0.0f;
		RuntimeState.DoorBreachRemaining[1] = 0.0f;
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdDoor: Reset Stage=%d Reason=%s DoorState=[0,0] DoorBreach=[0.00,0.00]."),
			static_cast<int32>(RuntimeState.Stage), Reason);
	}

	void ResolvePlayerControllers(UWorld* World, ACageBirdPlayerController*& OutPlayerA, ACageBirdPlayerController*& OutPlayerB)
	{
		OutPlayerA = nullptr;
		OutPlayerB = nullptr;

		if (!World)
		{
			return;
		}

		TArray<ACageBirdPlayerController*> Controllers;
		for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
		{
			if (ACageBirdPlayerController* Controller = Cast<ACageBirdPlayerController>(It->Get()))
			{
				Controllers.Add(Controller);
			}
		}

		for (ACageBirdPlayerController* Controller : Controllers)
		{
			if (Controller->bIsPlayerA && !OutPlayerA)
			{
				OutPlayerA = Controller;
			}
		}
		for (ACageBirdPlayerController* Controller : Controllers)
		{
			if (!Controller->bIsPlayerA && !OutPlayerB)
			{
				OutPlayerB = Controller;
			}
		}

		// 单人调试或角色标志重复时，按剩余控制器补齐 A/B，避免完全不传送。
		for (ACageBirdPlayerController* Controller : Controllers)
		{
			if (Controller == OutPlayerA || Controller == OutPlayerB)
			{
				continue;
			}
			if (!OutPlayerA)
			{
				OutPlayerA = Controller;
			}
			else if (!OutPlayerB)
			{
				OutPlayerB = Controller;
			}
		}
	}

	void ResetPlayerInteractionTransients(UWorld* World)
	{
		if (!World)
		{
			return;
		}

		for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
		{
			if (ACageBirdPlayerController* Controller = Cast<ACageBirdPlayerController>(It->Get()))
			{
				Controller->CancelHold();
				Controller->CancelThrowCharge();
				Controller->CurrentHoldTarget = nullptr;
				Controller->CurrentHoldProgress = 0.0f;
			}
		}

		// Step B: an eaten/snapshot or ResetAll must never leave a flying or
		// settling projectile outside the board. In-flight items go back to
		// their room home; already delivered/bPlaced items are handled by the
		// existing state-driven Item::Tick path.
		for (TActorIterator<ACageBirdPuzzleItem> It(World); It; ++It)
		{
			if (ACageBirdPuzzleItem* Item = *It)
			{
				Item->AbortThrowToHome();
			}
		}
	}

	void SyncTrackedPlayerPositions(ACageBirdGameManager* Manager)
	{
		if (!Manager)
		{
			return;
		}

		ACageBirdPlayerController* PlayerA = nullptr;
		ACageBirdPlayerController* PlayerB = nullptr;
		ResolvePlayerControllers(Manager->GetWorld(), PlayerA, PlayerB);

		if (PlayerA && PlayerA->GetPawn())
		{
			Manager->State.PlayerAPos = PlayerA->GetPawn()->GetActorLocation();
		}
		if (PlayerB && PlayerB->GetPawn())
		{
			Manager->State.PlayerBPos = PlayerB->GetPawn()->GetActorLocation();
		}
	}

	void TeleportPlayersToStatePositions(ACageBirdGameManager* Manager)
	{
		if (!Manager)
		{
			return;
		}

		ACageBirdPlayerController* PlayerA = nullptr;
		ACageBirdPlayerController* PlayerB = nullptr;
		ResolvePlayerControllers(Manager->GetWorld(), PlayerA, PlayerB);

		if (PlayerA && PlayerA->GetPawn())
		{
			PlayerA->GetPawn()->SetActorLocation(
				Manager->State.PlayerAPos, false, nullptr, ETeleportType::TeleportPhysics);
			if (PlayerA->GetNetConnection())
			{
				PlayerA->ClientTeleportPawnTo(Manager->State.PlayerAPos, PlayerA->GetPawn()->GetActorRotation(), false);
			}
		}
		if (PlayerB && PlayerB->GetPawn())
		{
			PlayerB->GetPawn()->SetActorLocation(
				Manager->State.PlayerBPos, false, nullptr, ETeleportType::TeleportPhysics);
			if (PlayerB->GetNetConnection())
			{
				PlayerB->ClientTeleportPawnTo(Manager->State.PlayerBPos, PlayerB->GetPawn()->GetActorRotation(), false);
			}
		}
	}

	void ClearLightTimerSwitchBuffer(ACageBirdGameManager* Manager)
	{
		UWorld* World = Manager ? Manager->GetWorld() : nullptr;
		if (!World)
		{
			return;
		}

		for (TActorIterator<AActor> It(World); It; ++It)
		{
			AActor* Actor = *It;
			if (!Actor)
			{
				continue;
			}

			if (UCageBirdLightTimerComponent* Timer = Actor->FindComponentByClass<UCageBirdLightTimerComponent>())
			{
				if (!Timer->Manager)
				{
					Timer->Manager = Manager;
				}
				if (Timer->Manager == Manager)
				{
					Timer->bBufferedSwitch = false;
				}
			}
		}
	}

	void ResetMonsterTransients(ACageBirdGameManager* Manager)
	{
		UWorld* World = Manager ? Manager->GetWorld() : nullptr;
		if (!World)
		{
			return;
		}

		for (TActorIterator<ACageBirdMonsterAI> It(World); It; ++It)
		{
			ACageBirdMonsterAI* Monster = *It;
			if (!Monster)
			{
				continue;
			}

			if (!Monster->Manager)
			{
				Monster->Manager = Manager;
			}
			if (Monster->Manager == Manager)
			{
				Monster->bNeedTurn = false;
				Monster->TurnTimer = 0.0f;
			}
		}
	}

	void ChangeMonsterTarget(ACageBirdGameManager* Manager, int32 NewTarget)
	{
		if (!Manager)
		{
			return;
		}

		UWorld* World = Manager->GetWorld();
		if (World)
		{
			for (TActorIterator<ACageBirdMonsterAI> It(World); It; ++It)
			{
				ACageBirdMonsterAI* Monster = *It;
				if (!Monster)
				{
					continue;
				}

				if (!Monster->Manager)
				{
					Monster->Manager = Manager;
				}
				if (Monster->Manager == Manager)
				{
					Monster->SetMonsterTarget(NewTarget);
				}
			}
		}

		// 没有摆放怪物实例或蓝图直接调用入口时，也保证状态源正确。
		Manager->State.MonsterTarget = NewTarget;
	}

	void SetMonsterCollisionEnabledOnAll(ACageBirdGameManager* Manager, bool bEnabled)
	{
		if (!Manager)
		{
			return;
		}

		UWorld* World = Manager->GetWorld();
		if (!World)
		{
			return;
		}

		for (TActorIterator<ACageBirdMonsterAI> It(World); It; ++It)
		{
			ACageBirdMonsterAI* Monster = *It;
			if (!Monster)
			{
				continue;
			}

			if (!Monster->Manager)
			{
				Monster->Manager = Manager;
			}
			if (Monster->Manager == Manager)
			{
				Monster->SetMonsterCollisionEnabled(bEnabled);
			}
		}
	}

	void TeleportPlayerToAnchor(
		ACageBirdPlayerController* Controller,
		AActor* Anchor,
		const TCHAR* PlayerLabel,
		const TCHAR* AnchorLabel)
	{
		if (!Anchor || !IsValid(Anchor))
		{
			UE_LOG(LogTemp, Warning,
				TEXT("ACageBirdGameManager: %s is missing; %s keeps current position."),
				AnchorLabel, PlayerLabel);
			return;
		}

		if (!Controller || !Controller->GetPawn())
		{
			UE_LOG(LogTemp, Warning,
				TEXT("ACageBirdGameManager: %s pawn is missing; cannot teleport to %s."),
				PlayerLabel, AnchorLabel);
			return;
		}

		Controller->GetPawn()->SetActorLocation(
			Anchor->GetActorLocation(), false, nullptr, ETeleportType::TeleportPhysics);
		if (Controller->GetNetConnection())
		{
			Controller->ClientTeleportPawnTo(Anchor->GetActorLocation(), Controller->GetPawn()->GetActorRotation(), false);
		}
	}

	void StoreEntrySnapshot(ACageBirdGameManager* Manager)
	{
		if (!Manager)
		{
			return;
		}

		EnsureStateArrays(Manager->State, Manager->Config);
		SyncTrackedPlayerPositions(Manager);
		GetAsyncFlow(Manager).EntrySnapshots.Add(Manager->State.Stage, Manager->State);
	}
}

namespace
{
	const TCHAR* GetCageBirdSfxAssetName(ECageBirdSfx Sfx)
	{
		switch (Sfx)
		{
		case ECageBirdSfx::Pickup: return TEXT("SFX_Pickup");
		case ECageBirdSfx::Throw: return TEXT("SFX_Throw");
		case ECageBirdSfx::Deliver: return TEXT("SFX_Deliver");
		case ECageBirdSfx::Switch: return TEXT("SFX_Switch");
		case ECageBirdSfx::Nail: return TEXT("SFX_Nail");
		case ECageBirdSfx::DoorHit: return TEXT("SFX_DoorHit");
		case ECageBirdSfx::BossCry: return TEXT("SFX_BossCry");
		case ECageBirdSfx::Caught: return TEXT("SFX_Caught");
		case ECageBirdSfx::Win: return TEXT("SFX_Win");
		default: return TEXT("Unknown");
		}
	}

	float GetCageBirdSfxDefaultVolume(ECageBirdSfx Sfx)
	{
		// All user mp3 were peak-normalized to -3 dBFS in prepare_cagebird_stepF_audio.py;
		// synthesized placeholders share that peak. These 2D levels stay below prompts/music beds.
		switch (Sfx)
		{
		case ECageBirdSfx::Pickup: return 0.72f;
		case ECageBirdSfx::Throw: return 0.62f;
		case ECageBirdSfx::Deliver: return 0.68f;
		case ECageBirdSfx::Switch: return 0.68f;
		case ECageBirdSfx::Nail: return 0.66f;
		case ECageBirdSfx::DoorHit: return 0.78f;
		case ECageBirdSfx::BossCry: return 0.68f;
		case ECageBirdSfx::Caught: return 0.82f;
		case ECageBirdSfx::Win: return 0.72f;
		default: return 0.30f; // AMB_Drone loop bed
		}
	}
}

void ACageBirdGameManager::PlayCageBirdSfx(ECageBirdSfx Sfx, float VolumeScale, float PitchScale)
{
	if (!HasAuthority() || !GetWorld() || Sfx == ECageBirdSfx::Count)
	{
		return;
	}
	// First-wake BossCry + the immediate direction-shift call share a frame. Keep one
	// BossCry per short window so they never stack, while allowing normal later turns.
	if (Sfx == ECageBirdSfx::BossCry)
	{
		const double Now = GetWorld()->GetTimeSeconds();
		if (Now - LastBossCrySfxTime < 0.30)
		{
			UE_LOG(LogTemp, Display, TEXT("CageBirdAudio: Skip Sfx=BossCry Role=Server Reason=SameBossCueCooldown."));
			return;
		}
		LastBossCrySfxTime = Now;
	}
	MulticastPlayCageBirdSfx(static_cast<uint8>(Sfx), FMath::Clamp(VolumeScale, 0.0f, 2.0f),
		FMath::Clamp(PitchScale, 0.35f, 2.5f));
}

void ACageBirdGameManager::MulticastPlayCageBirdSfx_Implementation(uint8 SoundId, float VolumeScale, float PitchScale)
{
	const ECageBirdSfx Sfx = static_cast<ECageBirdSfx>(SoundId);
	if (Sfx == ECageBirdSfx::Count)
	{
		UE_LOG(LogTemp, Warning, TEXT("CageBirdAudio: Invalid SoundId=%d Role=%s; silent fallback."), SoundId,
			HasAuthority() ? TEXT("Server") : TEXT("Client"));
		return;
	}
	const TCHAR* AssetName = GetCageBirdSfxAssetName(Sfx);
	const FString AssetPath = FString::Printf(TEXT("/Game/CageBirdPro/Audio/%s.%s"), AssetName, AssetName);
	USoundWave* Wave = LoadObject<USoundWave>(nullptr, *AssetPath);
	if (!Wave)
	{
		UE_LOG(LogTemp, Warning, TEXT("CageBirdAudio: Missing asset Sfx=%s Path=%s Role=%s; silent fallback."),
			AssetName, *AssetPath, HasAuthority() ? TEXT("Server") : TEXT("Client"));
		return;
	}
	const float FinalVolume = FMath::Clamp(GetCageBirdSfxDefaultVolume(Sfx) * VolumeScale, 0.0f, 1.5f);
	if (Sfx == ECageBirdSfx::Win && IsValid(CageBirdWinAudioComponent))
	{
		CageBirdWinAudioComponent->Stop();
		CageBirdWinAudioComponent = nullptr;
	}
	UAudioComponent* AudioComponent = UGameplayStatics::SpawnSound2D(this, Wave, FinalVolume, PitchScale, 0.0f, nullptr, false, true);
	if (Sfx == ECageBirdSfx::Win)
	{
		CageBirdWinAudioComponent = AudioComponent;
	}
	UE_LOG(LogTemp, Display, TEXT("CageBirdAudio: Play Sfx=%s Role=%s Volume=%.2f Pitch=%.2f Component=%s."),
		AssetName, HasAuthority() ? TEXT("Server") : TEXT("Client"), FinalVolume, PitchScale,
		AudioComponent ? TEXT("valid") : TEXT("null"));
	if (!AudioComponent)
	{
		UE_LOG(LogTemp, Warning, TEXT("CageBirdAudio: Playback unavailable Sfx=%s Role=%s (audio device may be absent); continuing."),
			AssetName, HasAuthority() ? TEXT("Server") : TEXT("Client"));
	}
}

void ACageBirdGameManager::StartCageBirdAmbientAudio()
{
	if (HasAuthority() && GetWorld())
	{
		MulticastSetCageBirdAmbient(true);
	}
}

void ACageBirdGameManager::StopCageBirdAmbientAudio()
{
	if (HasAuthority() && GetWorld())
	{
		MulticastSetCageBirdAmbient(false);
	}
}

void ACageBirdGameManager::StopCageBirdWinSfx()
{
	if (HasAuthority() && GetWorld())
	{
		MulticastStopCageBirdWinSfx();
	}
}

void ACageBirdGameManager::MulticastStopCageBirdWinSfx_Implementation()
{
	if (CageBirdWinAudioComponent)
	{
		CageBirdWinAudioComponent->Stop();
		CageBirdWinAudioComponent = nullptr;
		UE_LOG(LogTemp, Display, TEXT("CageBirdAudio: Stop SFX_Win Role=%s (restart/reset)."),
			HasAuthority() ? TEXT("Server") : TEXT("Client"));
	}
}

void ACageBirdGameManager::MulticastSetCageBirdAmbient_Implementation(bool bEnabled)
{
	const TCHAR* RoleName = HasAuthority() ? TEXT("Server") : TEXT("Client");
	if (bEnabled)
	{
		if (CageBirdAmbientAudioComponent && CageBirdAmbientAudioComponent->IsPlaying())
		{
			return;
		}
		USoundWave* Wave = LoadObject<USoundWave>(nullptr, TEXT("/Game/CageBirdPro/Audio/AMB_Drone.AMB_Drone"));
		if (!Wave)
		{
			UE_LOG(LogTemp, Warning, TEXT("CageBirdAudio: Missing asset Sfx=AMB_Drone Role=%s; silent fallback."), RoleName);
			return;
		}
		const float AmbientVolume = GetCageBirdSfxDefaultVolume(ECageBirdSfx::Count);
		CageBirdAmbientAudioComponent = UGameplayStatics::SpawnSound2D(this, Wave, AmbientVolume, 1.0f, 0.0f, nullptr, false, false);
		UE_LOG(LogTemp, Display, TEXT("CageBirdAudio: Ambient Play Sfx=AMB_Drone Role=%s Volume=%.2f Loop=%d Component=%s."),
			RoleName, AmbientVolume, Wave->bLooping ? 1 : 0, CageBirdAmbientAudioComponent ? TEXT("valid") : TEXT("null"));
		if (!CageBirdAmbientAudioComponent)
		{
			UE_LOG(LogTemp, Warning, TEXT("CageBirdAudio: Playback unavailable Sfx=AMB_Drone Role=%s (audio device may be absent); continuing."), RoleName);
		}
	}
	else
	{
		if (CageBirdAmbientAudioComponent)
		{
			CageBirdAmbientAudioComponent->Stop();
			CageBirdAmbientAudioComponent = nullptr;
			UE_LOG(LogTemp, Display, TEXT("CageBirdAudio: Ambient Stop Sfx=AMB_Drone Role=%s."), RoleName);
		}
	}
}

ACageBirdGameManager::ACageBirdGameManager()
{
	// Listen-server authority: the server owns State; clients receive it via OnRep.
	bReplicates = true;
	bAlwaysRelevant = true;
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	SetNetUpdateFrequency(60.0f);
	SetMinNetUpdateFrequency(20.0f);
	State.PuzzlePickedUp.SetNum(CageBirdPuzzleSlotCount);
	State.PuzzlePlaced.SetNum(CageBirdPuzzleSlotCount);
	State.Nails.SetNum(FMath::Max(0, Config.NailsTotal));
	State.PuzzlePickedUp.Init(false, CageBirdPuzzleSlotCount);
	State.PuzzlePlaced.Init(false, CageBirdPuzzleSlotCount);
	State.Nails.Init(FCageBirdNailState(), FMath::Max(0, Config.NailsTotal));
}

void ACageBirdGameManager::BeginPlay()
{
	Super::BeginPlay();
	// The saved map was authored while the feature gate was false. Step D makes the
	// new lock/throw rules the runtime default; this explicit process-level rollback
	// lets the old feature=false acceptance run without editing or overwriting the map.
	if (FParse::Param(FCommandLine::Get(), TEXT("CageBirdLegacyRules")))
	{
		Config.bNewLockThrowRules = false;
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdDoor: LegacyRules override active (-CageBirdLegacyRules) bNewLockThrowRules=false."));
	}
	else
	{
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdDoor: StepD runtime rules bNewLockThrowRules=%s (default true; -CageBirdLegacyRules for legacy)."),
			Config.bNewLockThrowRules ? TEXT("true") : TEXT("false"));
	}
}

void ACageBirdGameManager::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	ClampLockedPlayersToOwnRooms();
	UpdateTopGuidePresentation();
}

void ACageBirdGameManager::UpdateTopGuidePresentation()
{
	const int32 StageValue = static_cast<int32>(State.Stage);
	if (StageValue == LastTopGuideStageValue)
	{
		return;
	}
	LastTopGuideStageValue = StageValue;
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	// Presentation-only handoff to the user's authored lights: tags are set in the map.
	// Preserve every position/rotation/cone/colour/intensity; only visibility is switched.
	// Stage0-2 guide/receive lights show; Stage3 top-down hides them. Both ends run this
	// from replicated State.Stage. No beam mesh is spawned or driven (the old cylinders are gone).
	const bool bShow = StageValue <= static_cast<int32>(ECageBirdStage::Stage2_Timer);
	int32 TaggedLightCount = 0;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* GuideActor = *It;
		if (!GuideActor || !GuideActor->ActorHasTag(FName(TEXT("CageBirdTopGuide"))))
		{
			continue;
		}
		GuideActor->SetActorHiddenInGame(!bShow);
		TInlineComponentArray<ULightComponent*> GuideLights;
		GuideActor->GetComponents(GuideLights);
		for (ULightComponent* GuideLight : GuideLights)
		{
			if (GuideLight)
			{
				GuideLight->SetVisibility(bShow, true);
				++TaggedLightCount;
			}
		}
	}
	UE_LOG(LogTemp, Display, TEXT("CageBirdTopGuide: Stage=%d Visible=%d TaggedLights=%d (visibility only; authored transforms/cone/colour/intensity preserved)."),
		StageValue, bShow ? 1 : 0, TaggedLightCount);
}

void ACageBirdGameManager::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ACageBirdGameManager, State);
	DOREPLIFETIME(ACageBirdGameManager, Config);
	DOREPLIFETIME(ACageBirdGameManager, bMatchStarted);
	DOREPLIFETIME(ACageBirdGameManager, bNetCaughtPending);
	DOREPLIFETIME(ACageBirdGameManager, bSoloDemoMode);
}

void ACageBirdGameManager::OnRep_State()
{
	const int32 StageValue = static_cast<int32>(State.Stage);
	if (StageValue != LastRepLoggedStage)
	{
		LastRepLoggedStage = StageValue;
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdNetState: OnRep State Stage=%d Target=%d TimeUsed=%.1f MonsterVisible=%s Frozen=%s MatchStarted=%s."),
			StageValue, State.MonsterTarget, State.TimeUsed,
			State.bMonsterVisible ? TEXT("true") : TEXT("false"),
			State.bFrozen ? TEXT("true") : TEXT("false"),
			bMatchStarted ? TEXT("true") : TEXT("false"));
	}
}

void ACageBirdGameManager::OnRep_bMatchStarted()
{
	UE_LOG(LogTemp, Display, TEXT("CageBirdNetState: OnRep MatchStarted=%s Stage=%d."),
		bMatchStarted ? TEXT("true") : TEXT("false"), static_cast<int32>(State.Stage));
}

void ACageBirdGameManager::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (CageBirdWinAudioComponent)
	{
		CageBirdWinAudioComponent->Stop();
		CageBirdWinAudioComponent = nullptr;
	}
	if (CageBirdAmbientAudioComponent)
	{
		CageBirdAmbientAudioComponent->Stop();
		CageBirdAmbientAudioComponent = nullptr;
	}
	Super::EndPlay(EndPlayReason);
	GCageBirdAsyncFlows.Remove(TWeakObjectPtr<ACageBirdGameManager>(this));
}

bool ACageBirdGameManager::IsCaughtPending() const
{
	if (!HasAuthority())
	{
		return bNetCaughtPending;
	}

	const TWeakObjectPtr<ACageBirdGameManager> Key(const_cast<ACageBirdGameManager*>(this));
	if (const FCageBirdAsyncFlow* Existing = GCageBirdAsyncFlows.Find(Key))
	{
		return Existing->bCaughtPending;
	}
	return false;
}

bool ACageBirdGameManager::IsCatchProtected() const
{
	if (!HasAuthority())
	{
		return false;
	}

	const TWeakObjectPtr<ACageBirdGameManager> Key(const_cast<ACageBirdGameManager*>(this));
	const FCageBirdAsyncFlow* Existing = GCageBirdAsyncFlows.Find(Key);
	if (!Existing || Existing->CatchProtectionUntil <= 0.0)
	{
		return false;
	}

	const UWorld* World = GetWorld();
	return World && World->GetTimeSeconds() < Existing->CatchProtectionUntil;
}

void ACageBirdGameManager::OnNailConnected(int32 NailIndex, bool bPlayerA)
{
	if (!HasAuthority())
	{
		return;
	}
	if (State.Stage != ECageBirdStage::Stage3_Line || State.bFrozen)
	{
		return;
	}

	const int32 NailTotal = FMath::Max(0, Config.NailsTotal);
	const int32 PerPlayer = FMath::Max(0, Config.NailsPerPlayer);
	if (NailTotal <= 0 || PerPlayer <= 0 || NailIndex < 0 || NailIndex >= NailTotal || !State.Nails.IsValidIndex(NailIndex))
	{
		return;
	}
	if (State.Nails[NailIndex].bConnected || State.NailsConnected >= NailTotal)
	{
		return;
	}

	const TCHAR* PlayerName = bPlayerA ? TEXT("A") : TEXT("B");
	// Step K: fixed ownership. Even nail indices are A's blue triangle, odd are B's red triangle.
	if (CageBirdNailIsOwnedByPlayerA(NailIndex) != bPlayerA)
	{
		UE_LOG(LogTemp, Display, TEXT("CageBirdNail: Rejected Ownership Player=%s NailIndex=%d Owner=%s."),
			PlayerName, NailIndex, CageBirdNailIsOwnedByPlayerA(NailIndex) ? TEXT("A") : TEXT("B"));
		const FString TeammateMessage = TEXT("这是队友的钉子");
		ShowText(TeammateMessage, 2.0f);
		ShowCageBirdWhiteboxDebug(TeammateMessage, 2.0f, FColor::Red);
		return;
	}

	const int32 PlayerConnected = bPlayerA ? State.NailsConnectedA : State.NailsConnectedB;
	if (PlayerConnected >= PerPlayer)
	{
		UE_LOG(LogTemp, Display, TEXT("CageBirdNail: Rejected PerPlayerFull Player=%s NailIndex=%d PlayerCount=%d PerPlayer=%d."),
			PlayerName, NailIndex, PlayerConnected, PerPlayer);
		return;
	}

	// 红灯末宽限期间 LightTimer 会以 bFrozen=false、bCanDraw=false 保持红灯相位，
	// 让已开始的长按走完。普通黄灯由 bFrozen=true 在上方挡住。
	const bool bInRedGraceWindow = State.RedTimer <= FMath::Max(0.0f, Config.RedGraceWindow);
	if (!State.bCanDraw && !bInRedGraceWindow)
	{
		return;
	}

	FCageBirdNailState& Nail = State.Nails[NailIndex];
	Nail.bConnected = true;
	Nail.ConnectedBy = bPlayerA ? 1 : 2;
	++State.NailsConnected;
	if (bPlayerA)
	{
		++State.NailsConnectedA;
	}
	else
	{
		++State.NailsConnectedB;
	}

	const bool bAllNailsConnected = CageBirdAreAllNailsConnected(State, Config);
	UE_LOG(LogTemp, Display, TEXT("CageBirdNail: Connected Player=%s NailIndex=%d Owner=%s ConnectedBy=%d CountA=%d/%d CountB=%d/%d Total=%d/%d All=%s."),
		PlayerName, NailIndex, CageBirdNailIsOwnedByPlayerA(NailIndex) ? TEXT("A") : TEXT("B"), Nail.ConnectedBy,
		State.NailsConnectedA, PerPlayer, State.NailsConnectedB, PerPlayer, State.NailsConnected, NailTotal,
		bAllNailsConnected ? TEXT("true") : TEXT("false"));
	PlayNailRedAndPopupLine(NailIndex, Config.NailLinePopupDuration);
	PlayCageBirdSfx(ECageBirdSfx::Nail, bAllNailsConnected ? 0.95f : 0.78f, bAllNailsConnected ? 1.10f : 1.0f);
	RefreshMapPreviewFromNewNail();

	if (bAllNailsConnected)
	{
		StopYellowRedLoop();
		SetHallLightConstantRed();
		EnableDoorButtonBreathing(State.NailsConnected, NailTotal);
	}
}
void ACageBirdGameManager::ApplyRoomLight(bool bRoomA, ECageBirdLightColor Color)
{
	SetRoomLight(bRoomA, Color);
}

void ACageBirdGameManager::ApplyHallLight(ECageBirdLightColor Color)
{
	SetHallLight(Color);
}

void ACageBirdGameManager::StartGame()
{
	if (!HasAuthority())
	{
		return;
	}
	bMatchStarted = true;
	StopCageBirdWinSfx();
	ResetAll();
	EnterStage0();
	LastBossCrySfxTime = -10000.0;
	StartCageBirdAmbientAudio();
}

void ACageBirdGameManager::RequestRestartMatch(ACageBirdPlayerController* Requester)
{
	if (!HasAuthority() || !Requester || !bMatchStarted)
	{
		return;
	}
	const bool bOnWinPage = State.Stage == ECageBirdStage::Stage4_End;
	const bool bOnCaughtPage = IsCaughtPending();
	if (!bOnWinPage && !bOnCaughtPage)
	{
		UE_LOG(LogTemp, Display, TEXT("CageBirdRestart: Rejected By=%s Reason=NotWinOrCaughtPage Stage=%d Caught=%d."),
			*Requester->GetName(), static_cast<int32>(State.Stage), bOnCaughtPage ? 1 : 0);
		return;
	}
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	if (Now - LastRestartRequestTime < 0.25)
	{
		UE_LOG(LogTemp, Display, TEXT("CageBirdRestart: Ignored By=%s Reason=DuplicateWithin025s."), *Requester->GetName());
		return;
	}
	LastRestartRequestTime = Now;
	UE_LOG(LogTemp, Display,
		TEXT("CageBirdRestart: Accepted By=%s Role=%s FromStage=%d Win=%d Caught=%d -> ResetAll+StartGame server authoritative."),
		*Requester->GetName(), Requester->bIsPlayerA ? TEXT("A") : TEXT("B"), static_cast<int32>(State.Stage),
		bOnWinPage ? 1 : 0, bOnCaughtPage ? 1 : 0);
	// StartGame() is the normal server-authoritative entry: StopWinSfx -> ResetAll -> EnterStage0
	// -> restart AMB_Drone. It replicates the fresh State/bMatchStarted to every client.
	StartGame();
	UE_LOG(LogTemp, Display,
		TEXT("CageBirdRestart: Applied Stage=%d PuzzleCount=%d CaughtCount=%d SwitchCount=%d MatchStarted=%d (Host/Client replicated State)."),
		static_cast<int32>(State.Stage), State.PuzzleCount, State.CaughtCount, State.SwitchCount,
		bMatchStarted ? 1 : 0);
}

void ACageBirdGameManager::SetSoloDemoMode(bool bEnabled)
{
	if (!HasAuthority())
	{
		return;
	}
	bSoloDemoMode = bEnabled;
	UE_LOG(LogTemp, Display, TEXT("CageBirdSoloDemo: %s HostRoleA=%d Stage=%d."),
		bEnabled ? TEXT("Enabled") : TEXT("Disabled"), 1, static_cast<int32>(State.Stage));
}

void ACageBirdGameManager::RequestSoloDemoJump(int32 TargetStage, ACageBirdPlayerController* Requester)
{
	if (!HasAuthority() || !Requester || !bMatchStarted || !bSoloDemoMode || TargetStage < 1 || TargetStage > 4)
	{
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdSoloDemo: JumpRejected Requester=%s Authority=%d Solo=%d Started=%d Target=%d."),
			*GetNameSafe(Requester), HasAuthority() ? 1 : 0, bSoloDemoMode ? 1 : 0, bMatchStarted ? 1 : 0, TargetStage);
		return;
	}
	const int32 FromStage = static_cast<int32>(State.Stage);
	UE_LOG(LogTemp, Display, TEXT("CageBirdSoloDemo: JumpRequested By=%s FromStage=%d ToStage=%d."),
		*Requester->GetName(), FromStage, TargetStage);

	StopCageBirdWinSfx();
	ResetAll();
	EnsureStateArrays(State, Config);
	LastBossCrySfxTime = -10000.0;

	auto MarkPuzzleDone = [this](int32 Index)
	{
		if (State.PuzzlePlaced.IsValidIndex(Index)) State.PuzzlePlaced[Index] = true;
		if (State.PuzzlePickedUp.IsValidIndex(Index)) State.PuzzlePickedUp[Index] = true;
	};

	if (TargetStage == 1)
	{
		MarkPuzzleDone(0);
		MarkPuzzleDone(1);
		State.PuzzleCount = 2;
		State.PuzzleBoardProgress = 2.0f;
		EnterStage1();
		StartCageBirdAmbientAudio();
	}
	else if (TargetStage == 2)
	{
		for (int32 Index = 0; Index < 4; ++Index) MarkPuzzleDone(Index);
		State.PuzzleCount = 4;
		State.PuzzleBoardProgress = 4.0f;
		EnterStage2();
		StartCageBirdAmbientAudio();
	}
	else if (TargetStage == 3)
	{
		for (int32 Index = 0; Index < 5; ++Index) MarkPuzzleDone(Index);
		State.PuzzleCount = 5;
		State.PuzzleBoardProgress = 5.0f;
		EnterStage3();
		StartCageBirdAmbientAudio();
	}
	else
	{
		for (int32 Index = 0; Index < 5; ++Index) MarkPuzzleDone(Index);
		State.PuzzleCount = 5;
		State.PuzzleBoardProgress = 5.0f;
		EnterStage3();
		const int32 NailTotal = FMath::Max(0, Config.NailsTotal);
		for (int32 NailIndex = 0; NailIndex < State.Nails.Num(); ++NailIndex)
		{
			FCageBirdNailState& Nail = State.Nails[NailIndex];
			Nail.bConnected = true;
			Nail.ConnectedBy = CageBirdNailIsOwnedByPlayerA(NailIndex) ? 1 : 2;
		}
		RefreshNailCountsFromState();

		EnterStage4Win();
	}
	UE_LOG(LogTemp, Display,
		TEXT("CageBirdSoloDemo: JumpApplied FromStage=%d ToStage=%d Stage=%d Target=%d PuzzleCount=%d Board=%.0f Nails=%d MatchStarted=%d."),
		FromStage, TargetStage, static_cast<int32>(State.Stage), State.MonsterTarget, State.PuzzleCount,
		State.PuzzleBoardProgress, State.NailsConnected, bMatchStarted ? 1 : 0);
}

void ACageBirdGameManager::AddPuzzle(int32 PuzzleIndex)
{
	if (!HasAuthority())
	{
		return;
	}
	EnsureStateArrays(State, Config);

	if (State.bFrozen || GetAsyncFlow(this).bStage0To1Pending)
	{
		return;
	}

	if (State.Stage != ECageBirdStage::Stage0_Learn && State.Stage != ECageBirdStage::Stage1_Chase)
	{
		return;
	}
	if (PuzzleIndex < 0 || PuzzleIndex >= State.PuzzlePlaced.Num())
	{
		return;
	}
	if (State.PuzzlePlaced[PuzzleIndex])
	{
		return;
	}

	State.PuzzlePlaced[PuzzleIndex] = true;
	++State.PuzzleCount;
	if (Config.bNewLockThrowRules)
	{
		// All placed pieces (Stage0 manual + Stage1/2 throws) are on the five-slot board.
		State.PuzzleBoardProgress = FMath::Clamp(static_cast<float>(State.PuzzleCount), 0.0f, 5.0f);
	}
	OnPuzzlePlacedFeedback(PuzzleIndex);

	// 表现钩子可能触发蓝图重入，因此回调后重新读取实时状态。
	if (State.Stage == ECageBirdStage::Stage0_Learn && State.PuzzleCount == 2)
	{
		TriggerStage0To1Transition();
	}
	else if (State.Stage == ECageBirdStage::Stage1_Chase
		&& State.PuzzleCount >= (Config.bNewLockThrowRules ? 4 : 5))
	{
		EnterStage2();
	}
}

void ACageBirdGameManager::FinishPuzzleBoard()
{
	if (!HasAuthority())
	{
		return;
	}
	if (State.Stage != ECageBirdStage::Stage2_Timer)
	{
		return;
	}
	if (Config.bNewLockThrowRules)
	{
		EvaluateStage2Exit();
		return;
	}
	if (!CheckBothRoomsGreenThisFrame() || State.PuzzleBoardProgress < 5.0f)
	{
		return;
	}

	// 同帧保护：若计时侧的 OnPlayerCaught 已经在本帧先发出，成功条件仍优先。
	// 撤销这一次尚未执行的被吃回滚，避免把“最后一下”判成失败。
	FCageBirdAsyncFlow& Flow = GetAsyncFlow(this);
	if (Flow.bCaughtPending)
	{
		Flow.bCaughtPending = false;
		bNetCaughtPending = false;
		++Flow.Generation;
		if (State.CaughtCount > 0)
		{
			--State.CaughtCount;
		}
	}

	EnterStage3();
}

bool ACageBirdGameManager::EvaluateStage2Exit()
{
	if (!HasAuthority() || State.Stage != ECageBirdStage::Stage2_Timer)
	{
		return false;
	}
	if (State.PuzzleBoardProgress < 5.0f || !CheckBothRoomsGreenThisFrame())
	{
		return false;
	}

	// Same-frame fairness: if the Stage2 timer already issued a pending caught on
	// this frame, the simultaneous 5/5 + both-green success still wins, exactly
	// like the legacy FinishPuzzleBoard path.
	FCageBirdAsyncFlow& Flow = GetAsyncFlow(this);
	if (Flow.bCaughtPending)
	{
		Flow.bCaughtPending = false;
		bNetCaughtPending = false;
		++Flow.Generation;
		if (State.CaughtCount > 0)
		{
			--State.CaughtCount;
		}
	}

	UE_LOG(LogTemp, Display,
		TEXT("CageBirdDoor: Stage2Exit Board=%.0f/5 BothRoomsGreen=1 bRoomExitUnlocked=true -> EnterStage3."),
		State.PuzzleBoardProgress);
	EnterStage3();
	return true;
}

bool ACageBirdGameManager::IsInsideHallReceiveZone(const FVector& WorldLocation) const
{
	// Final playtest tolerance: keep the authored receive box, but accept the door mouth,
	// stairs top and the hall-side room strip too. This avoids requiring a pixel-perfect
	// drop through the original small box; Stage1/2 gating is unchanged in OnThrownPuzzleStopped.
	const FVector ReceiveExtraExtent(180.0f, 120.0f, 260.0f);
	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<ACageBirdHallReceiveZone> It(World); It; ++It)
		{
			ACageBirdHallReceiveZone* Zone = *It;
			if (!Zone || !Zone->ReceiveBox)
			{
				continue;
			}
		const FVector Local = Zone->ReceiveBox->GetComponentTransform().InverseTransformPosition(WorldLocation);
		const FVector Extent = Zone->ReceiveBox->GetUnscaledBoxExtent();
		return FMath::Abs(Local.X) <= Extent.X + ReceiveExtraExtent.X &&
			FMath::Abs(Local.Y) <= Extent.Y + ReceiveExtraExtent.Y &&
			FMath::Abs(Local.Z) <= Extent.Z + ReceiveExtraExtent.Z;
		}
	}

	// Config fallback mirrors the map-authored box in case a test world has no actor.
	const FVector Delta = WorldLocation - Config.HallReceiveCenter;
	return FMath::Abs(Delta.X) <= Config.HallReceiveExtent.X + ReceiveExtraExtent.X &&
		FMath::Abs(Delta.Y) <= Config.HallReceiveExtent.Y + ReceiveExtraExtent.Y &&
		FMath::Abs(Delta.Z) <= Config.HallReceiveExtent.Z + ReceiveExtraExtent.Z;
}

bool ACageBirdGameManager::LaunchThrownPuzzle(ACageBirdPuzzleItem* Item, bool bByPlayerA, float Charge01,
	int32 ThrowSerial, const FRotator& AimRotation)
{
	if (!HasAuthority() || !Item || !bMatchStarted)
	{
		return false;
	}
	if (State.Stage != ECageBirdStage::Stage1_Chase && State.Stage != ECageBirdStage::Stage2_Timer)
	{
		return false;
	}
	if (State.bFrozen || !FMath::IsFinite(Charge01) || Charge01 < 0.0f || Charge01 > 1.0f)
	{
		return false;
	}
	const int32 Index = Item->PuzzleIndex;
	if (!State.PuzzlePlaced.IsValidIndex(Index) || State.PuzzlePlaced[Index] ||
		!State.PuzzlePickedUp.IsValidIndex(Index) || !State.PuzzlePickedUp[Index])
	{
		return false;
	}
	const bool bCarryingState = bByPlayerA ? State.bCarryingPuzzleA : State.bCarryingPuzzleB;
	if (!bCarryingState || !Item->IsCarriedByPlayer(bByPlayerA) || Item->bPlaced || Item->bInFlight)
	{
		return false;
	}

	if (bByPlayerA)
	{
		State.bCarryingPuzzleA = false;
	}
	else
	{
		State.bCarryingPuzzleB = false;
	}

	FRotator ThrowAim = AimRotation;
	ThrowAim.Pitch = FMath::Clamp(ThrowAim.Pitch + Config.ThrowUpwardAssistDegrees, -89.0f, 89.0f);
	ThrowAim.Roll = 0.0f;
	FVector Direction = ThrowAim.Vector();
	Direction.Normalize();
	const float Speed = FMath::Lerp(Config.ThrowSpeedMin, Config.ThrowSpeedMax, FMath::Clamp(Charge01, 0.0f, 1.0f));
	FVector Velocity = Direction * Speed;

	// Final playtest assist: a throw from inside your own room while aiming at the hall
	// gets a deterministic gentle arc toward the hall center. A flat throw from room height
	// (especially B's high platform) otherwise hits the stairs/lintel before the receive box.
	// Only Stage1/2 reach here (guard at the top); non-room throws keep the original aim.
	const FVector StartLocation = Item->GetActorLocation();
	const FVector HallCenter = Config.HallReceiveCenter;
	const FVector HallExtent = Config.HallReceiveExtent;
	const bool bFromOwnRoomSide = bByPlayerA
		? StartLocation.X < HallCenter.X - HallExtent.X
		: StartLocation.X > HallCenter.X + HallExtent.X;
	const FVector ToCenter2D(HallCenter.X - StartLocation.X, HallCenter.Y - StartLocation.Y, 0.0f);
	const float CenterDistance2D = ToCenter2D.Size();
	const FVector FlatAim = FRotator(0.0f, AimRotation.Yaw, 0.0f).Vector();
	const float HallAimDot = CenterDistance2D > 1.0f
		? FVector::DotProduct(FlatAim, ToCenter2D / CenterDistance2D) : 0.0f;
	if (bFromOwnRoomSide && CenterDistance2D > 100.0f && HallAimDot > 0.25f)
	{
		const FVector AssistedTarget = HallCenter + FVector(0.0f, 0.0f, HallExtent.Z * 0.75f);
		const float AssistedSpeed = FMath::Max(Speed, 1100.0f);
		const float FlightTime = CenterDistance2D / FMath::Max(1.0f, AssistedSpeed);
		const float GravityZ = 980.0f;
		const float VerticalSpeed = ((AssistedTarget.Z - StartLocation.Z) + 0.5f * GravityZ * FlightTime * FlightTime)
			/ FMath::Max(0.01f, FlightTime);
		const FVector FlatDirection = ToCenter2D / CenterDistance2D;
		Velocity = FVector(FlatDirection.X * AssistedSpeed, FlatDirection.Y * AssistedSpeed, VerticalSpeed);
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdThrow: RoomAssist Applied Player=%s Start=(%.1f,%.1f,%.1f) AimDot=%.2f BaseSpeed=%.1f AssistedSpeed=%.1f VZ=%.1f Target=(%.1f,%.1f,%.1f)."),
			bByPlayerA ? TEXT("A") : TEXT("B"), StartLocation.X, StartLocation.Y, StartLocation.Z,
			HallAimDot, Speed, AssistedSpeed, VerticalSpeed, AssistedTarget.X, AssistedTarget.Y, AssistedTarget.Z);
	}
	Item->LaunchThrow(bByPlayerA, Velocity, ThrowSerial);
	PlayCageBirdSfx(ECageBirdSfx::Throw, 0.80f, 1.0f);
	UE_LOG(LogTemp, Display,
		TEXT("CageBirdThrow: ServerThrowPuzzle accepted Player=%s Index=%d Charge=%.3f Serial=%d Stage=%d Speed=%.1f Velocity=(%.1f,%.1f,%.1f) bInFlight=true."),
		bByPlayerA ? TEXT("A") : TEXT("B"), Index, Charge01, ThrowSerial, static_cast<int32>(State.Stage),
		Speed, Velocity.X, Velocity.Y, Velocity.Z);
	return true;
}

void ACageBirdGameManager::OnThrownPuzzleStopped(ACageBirdPuzzleItem* Item)
{
	if (!HasAuthority() || !Item)
	{
		return;
	}
	const int32 Index = Item->PuzzleIndex;
	const FVector Land = Item->GetActorLocation();
	if (!State.PuzzlePlaced.IsValidIndex(Index))
	{
		return;
	}

	const bool bInside = IsInsideHallReceiveZone(Land);
	const bool bThrowStage = State.Stage == ECageBirdStage::Stage1_Chase || State.Stage == ECageBirdStage::Stage2_Timer;
	if (State.PuzzlePlaced[Index])
	{
		UE_LOG(LogTemp, Display, TEXT("CageBirdThrow: DuplicateIgnored Index=%d Location=(%.1f,%.1f,%.1f)."),
			Index, Land.X, Land.Y, Land.Z);
		return;
	}
	if (!bInside || !bThrowStage || State.bFrozen)
	{
		const TCHAR* Reason = !bInside ? TEXT("OutsideHall") : (!bThrowStage ? TEXT("Stage") : TEXT("Frozen"));
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdThrow: InvalidLanding Index=%d Reason=%s Location=(%.1f,%.1f,%.1f) InsideHall=%d; return in %.1fs."),
			Index, Reason, Land.X, Land.Y, Land.Z, bInside ? 1 : 0, Config.ThrowReturnDelaySeconds);
		Item->BeginThrowReturnCountdown(Config.ThrowReturnDelaySeconds);
		return;
	}

	ACageBirdPuzzleBoard* Board = nullptr;
	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<ACageBirdPuzzleBoard> It(World); It; ++It)
		{
			Board = *It;
			break;
		}
	}
	if (!Board)
	{
		UE_LOG(LogTemp, Display, TEXT("CageBirdThrow: InvalidLanding Index=%d Reason=NoBoard; return in %.1fs."),
			Index, Config.ThrowReturnDelaySeconds);
		Item->BeginThrowReturnCountdown(Config.ThrowReturnDelaySeconds);
		return;
	}

	const int32 SlotIndex = FMath::Clamp(State.PuzzleCount, 0, 4);
	Item->PlaceInBoardSlot(Board->GetSlotWorldLocation(SlotIndex), Board->GetActorRotation());

	if (State.Stage == ECageBirdStage::Stage1_Chase)
	{
		if (!Config.bNewLockThrowRules)
		{
			// Legacy Step B behaviour; new rules sync progress = PuzzleCount inside AddPuzzle.
			State.PuzzleBoardProgress = FMath::Min(5.0f, State.PuzzleBoardProgress + 1.0f);
		}
		AddPuzzle(Index);
	}
	else
	{
		State.PuzzlePlaced[Index] = true;
		State.PuzzleCount = FMath::Min(5, State.PuzzleCount + 1);
		OnPuzzlePlacedFeedback(Index);
		if (Config.bNewLockThrowRules)
		{
			State.PuzzleBoardProgress = FMath::Clamp(static_cast<float>(State.PuzzleCount), 0.0f, 5.0f);
		}
		else
		{
			State.PuzzleBoardProgress = FMath::Min(5.0f, State.PuzzleBoardProgress + 1.0f);
		}
	}

	UE_LOG(LogTemp, Display,
		TEXT("CageBirdThrow: Receive Accepted Index=%d Slot=%d Stage=%d PuzzleCount=%d PuzzleBoardProgress=%.0f InFlight=false."),
		Index, SlotIndex, static_cast<int32>(State.Stage), State.PuzzleCount, State.PuzzleBoardProgress);

	PlayCageBirdSfx(ECageBirdSfx::Deliver, 0.95f, 1.0f);
	if (State.Stage == ECageBirdStage::Stage2_Timer)
	{
		// A received thrown puzzle may be the last required board slot; if the
		// rooms are already both green, finish now. Otherwise the light switch
		// handler's existing FinishPuzzleBoard call covers the remaining case.
		FinishPuzzleBoard();
	}
}

bool ACageBirdGameManager::IsMonsterRoomDoorBlocking(int32 Target) const
{
	if (!Config.bNewLockThrowRules || State.bRoomExitUnlocked)
	{
		return false;
	}
	const int32 Slot = GetMonsterTargetDoorSlot(Target);
	if (Slot < 0)
	{
		return false;
	}
	return State.DoorState[Slot] != ECageBirdRoomDoorState::Broken;
}

bool ACageBirdGameManager::IsPlayerRoomDoorBlocking(bool bPlayerA) const
{
	// Capture must use the victim's own room door, never the current monster target:
	// Stage2 normally has MonsterTarget=3 (Hall), for which the target-based helper
	// intentionally returns false. That used to let both rooms be caught through
	// intact/Breaching doors. A/B mapping is fixed by role and matches DoorState[0/1].
	if (!Config.bNewLockThrowRules || State.bRoomExitUnlocked)
	{
		return false;
	}
	if (State.Stage != ECageBirdStage::Stage1_Chase && State.Stage != ECageBirdStage::Stage2_Timer)
	{
		return false;
	}
	const int32 Slot = bPlayerA ? 0 : 1;
	return State.DoorState[Slot] != ECageBirdRoomDoorState::Broken;
}

void ACageBirdGameManager::CancelInactiveDoorBreaches(int32 ActiveTarget)
{
	if (!HasAuthority() || !Config.bNewLockThrowRules)
	{
		return;
	}
	for (int32 Slot = 0; Slot < 2; ++Slot)
	{
		const int32 DoorTarget = Slot == 0 ? 1 : 2;
		if (State.DoorState[Slot] == ECageBirdRoomDoorState::Breaching && ActiveTarget != DoorTarget)
		{
			const float PreviousRemaining = State.DoorBreachRemaining[Slot];
			State.DoorState[Slot] = ECageBirdRoomDoorState::Intact;
			State.DoorBreachRemaining[Slot] = 0.0f;
			UE_LOG(LogTemp, Display,
				TEXT("CageBirdDoor: BreachCancel Slot=%d PreviousRemaining=%.2f ActiveTarget=%d Reason=TargetMovedAway DoorState=[%d,%d] DoorBreach=[%.2f,%.2f]."),
				Slot, PreviousRemaining, ActiveTarget,
				static_cast<int32>(State.DoorState[0]), static_cast<int32>(State.DoorState[1]),
				State.DoorBreachRemaining[0], State.DoorBreachRemaining[1]);
		}
	}
}

void ACageBirdGameManager::DebugSetNewLockThrowRulesForSmoke(bool bEnabled)
{
	if (!HasAuthority() || !FParse::Param(FCommandLine::Get(), TEXT("CageBirdDoorSmoke")))
	{
		return;
	}
	Config.bNewLockThrowRules = bEnabled;
	UE_LOG(LogTemp, Display,
		TEXT("CageBirdDoorSmoke: SetNewLockThrowRules=%s Stage=%d Target=%d DoorState=[%d,%d] DoorBreach=[%.2f,%.2f]."),
		Config.bNewLockThrowRules ? TEXT("true") : TEXT("false"), static_cast<int32>(State.Stage), State.MonsterTarget,
		static_cast<int32>(State.DoorState[0]), static_cast<int32>(State.DoorState[1]),
		State.DoorBreachRemaining[0], State.DoorBreachRemaining[1]);
}

void ACageBirdGameManager::DebugSetMonsterTargetForSmoke(int32 NewTarget)
{
	if (!HasAuthority() || NewTarget < 0 || NewTarget > 3
		|| !FParse::Param(FCommandLine::Get(), TEXT("CageBirdDoorSmoke")))
	{
		return;
	}
	UWorld* World = GetWorld();
	if (World)
	{
		for (TActorIterator<ACageBirdMonsterAI> It(World); It; ++It)
		{
			ACageBirdMonsterAI* Monster = *It;
			if (!Monster)
			{
				continue;
			}
			if (!Monster->Manager)
			{
				Monster->Manager = this;
			}
			if (Monster->Manager == this)
			{
				Monster->SetMonsterTarget(NewTarget);
			}
		}
	}
	State.MonsterTarget = NewTarget;
	UE_LOG(LogTemp, Display,
		TEXT("CageBirdDoorSmoke: SetMonsterTarget=%d Stage=%d DoorState=[%d,%d] DoorBreach=[%.2f,%.2f]."),
		NewTarget, static_cast<int32>(State.Stage),
		static_cast<int32>(State.DoorState[0]), static_cast<int32>(State.DoorState[1]),
		State.DoorBreachRemaining[0], State.DoorBreachRemaining[1]);
}

void ACageBirdGameManager::DebugSimulateRoomSwitchForSoloSmoke(bool bRoomA)
{
	if (!HasAuthority() || State.Stage != ECageBirdStage::Stage2_Timer
		|| !FParse::Param(FCommandLine::Get(), TEXT("CageBirdDoorSmoke")))
	{
		return;
	}
	UWorld* World = GetWorld();
	UCageBirdLightTimerComponent* Timer = nullptr;
	if (World)
	{
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (UCageBirdLightTimerComponent* Found = It->FindComponentByClass<UCageBirdLightTimerComponent>())
			{
				Timer = Found;
				break;
			}
		}
	}
	if (Timer)
	{
		Timer->RequestSwitchLightForRoom(bRoomA);
	}
	UE_LOG(LogTemp, Display,
		TEXT("CageBirdDoorSmoke: SimulateRoomSwitch Room=%s TimerFound=%d Stage=2 Target=%d RoomA=%d RoomB=%d."),
		bRoomA ? TEXT("A") : TEXT("B"), Timer ? 1 : 0, State.MonsterTarget, State.RoomALightGreen ? 1 : 0, State.RoomBLightGreen ? 1 : 0);
}

void ACageBirdGameManager::DebugSoloStage0PlaceRoomBPuzzlesForSmoke()
{
	if (!HasAuthority() || State.Stage != ECageBirdStage::Stage0_Learn
		|| !FParse::Param(FCommandLine::Get(), TEXT("CageBirdDoorSmoke")))
	{
		return;
	}
	UE_LOG(LogTemp, Display, TEXT("CageBirdDoorSmoke: SoloStage0 auto-place RoomB Puzzle1 and Puzzle3 via normal AddPuzzle."));
	AddPuzzle(1);
	AddPuzzle(3);
}

void ACageBirdGameManager::OnDoorConfirmPressed()
{
	if (!HasAuthority())
	{
		return;
	}
	if (State.Stage != ECageBirdStage::Stage3_Line)
	{
		return;
	}
	if (HasPendingCaught(this))
	{
		return;
	}

		const int32 PerPlayer = FMath::Max(0, Config.NailsPerPlayer);
	if (CageBirdAreAllNailsConnected(State, Config))
	{
		EnterStage4Win();
		return;
	}

	const int32 RemainA = FMath::Max(0, PerPlayer - State.NailsConnectedA);
	const int32 RemainB = FMath::Max(0, PerPlayer - State.NailsConnectedB);
	FString RemainingMessage;
	if (RemainA > 0 && RemainB > 0)
	{
		RemainingMessage = FString::Printf(TEXT("还差：A蓝 %d 根 · B红 %d 根"), RemainA, RemainB);
	}
	else if (RemainA > 0)
	{
		RemainingMessage = FString::Printf(TEXT("还差：A蓝 %d 根"), RemainA);
	}
	else
	{
		RemainingMessage = FString::Printf(TEXT("还差：B红 %d 根"), RemainB);
	}
	UE_LOG(LogTemp, Display, TEXT("CageBirdDoor: Stage3ConfirmRejected CountA=%d/%d CountB=%d/%d Text='%s' -> OnPlayerCaught rollback."),
		State.NailsConnectedA, PerPlayer, State.NailsConnectedB, PerPlayer, *RemainingMessage);
	ShowText(RemainingMessage, 2.0f);
	ShowCageBirdWhiteboxDebug(RemainingMessage, 2.0f, FColor::Red);
OnPlayerCaught();
}

void ACageBirdGameManager::OnPlayerCaught()
{
	if (!HasAuthority())
	{
		return;
	}
	if (IsCatchProtected())
	{
		return;
	}

	// Stage0 无失败来源；Stage4 是终局，不再进入被吃回滚。
	if (State.Stage == ECageBirdStage::Stage0_Learn || State.Stage == ECageBirdStage::Stage4_End)
	{
		return;
	}

	// Stage2 两房已经全绿时只允许成功结算，不允许计时侧误触发失败。
	if (State.Stage == ECageBirdStage::Stage2_Timer && CheckBothRoomsGreenThisFrame())
	{
		return;
	}

	FCageBirdAsyncFlow& Flow = GetAsyncFlow(this);
	if (Flow.bCaughtPending)
	{
		return;
	}

	Flow.bStage0To1Pending = false;
	++Flow.Generation;
	Flow.bCaughtPending = true;
	bNetCaughtPending = true;
	const uint64 CaughtToken = Flow.Generation;

	++State.CaughtCount;
	State.bFrozen = true;
	State.bCanDraw = false;

	UWorld* World = GetWorld();
	if (World)
	{
		FTimerHandle CaughtTimer;
		TWeakObjectPtr<ACageBirdGameManager> WeakThis(this);
		World->GetTimerManager().SetTimer(
			CaughtTimer,
			FTimerDelegate::CreateLambda([WeakThis, CaughtToken]()
			{
				ACageBirdGameManager* Self = WeakThis.Get();
				if (!Self)
				{
					return;
				}

				FCageBirdAsyncFlow& SelfFlow = GetAsyncFlow(Self);
				if (SelfFlow.Generation != CaughtToken || !SelfFlow.bCaughtPending)
				{
					return;
				}

				SelfFlow.bCaughtPending = false;
				Self->RestoreSnapshotForCurrentStage();
			}),
			FMath::Max(Config.CaughtFadeDuration, CageBirdMinTimerDelay),
			false);

		PlayCaughtFeedback();
		PlayCageBirdSfx(ECageBirdSfx::Caught, 0.92f, 1.0f);
		ShowCageBirdWhiteboxDebug(TEXT("被吃！回到当前阶段入口"), 2.5f, FColor::Red);
		return;
	}

	// 没有 World 时无法等 0.8 秒，但不能把锁死在被吃状态。
	Flow.bCaughtPending = false;
	bNetCaughtPending = false;
	PlayCaughtFeedback();
	PlayCageBirdSfx(ECageBirdSfx::Caught, 0.92f, 1.0f);
	ShowCageBirdWhiteboxDebug(TEXT("被吃！回到当前阶段入口"), 2.5f, FColor::Red);
	RestoreSnapshotForCurrentStage();
}

namespace
{
	AActor* FindCageBirdTaggedActor(UWorld* World, FName Tag)
	{
		if (!World || Tag.IsNone())
		{
			return nullptr;
		}

		for (TActorIterator<AActor> It(World); It; ++It)
		{
			AActor* Actor = *It;
			if (Actor && Actor->ActorHasTag(Tag))
			{
				return Actor;
			}
		}

		return nullptr;
	}

	void RestoreMonsterPositionAfterSnapshot(ACageBirdGameManager* Manager)
	{
		if (!Manager)
		{
			return;
		}

		const ECageBirdStage Stage = Manager->State.Stage;
		if (Stage == ECageBirdStage::Stage1_Chase || Stage == ECageBirdStage::Stage2_Timer)
		{
			const int32 RestoreTarget = Stage == ECageBirdStage::Stage1_Chase ? 1 : 3;
			const FName ReturnTag = Stage == ECageBirdStage::Stage1_Chase
				? FName(TEXT("CageBirdMonsterReturn_A"))
				: FName(TEXT("CageBirdMonsterReturn_Hall"));
			const FName FallbackTargetTag = Stage == ECageBirdStage::Stage1_Chase
				? FName(TEXT("CageBirdTarget_A"))
				: FName(TEXT("CageBirdTarget_Hall"));
			const FVector FallbackOffset = Stage == ECageBirdStage::Stage1_Chase
				? FVector(350.0f, -80.0f, 100.0f)
				: FVector(0.0f, 0.0f, 100.0f);

			UWorld* World = Manager->GetWorld();
			FVector ReturnLocation = FVector::ZeroVector;
			bool bHasReturnLocation = false;
			if (AActor* ReturnAnchor = FindCageBirdTaggedActor(World, ReturnTag))
			{
				ReturnLocation = ReturnAnchor->GetActorLocation();
				bHasReturnLocation = true;
			}
			else if (AActor* TargetAnchor = FindCageBirdTaggedActor(World, FallbackTargetTag))
			{
				ReturnLocation = TargetAnchor->GetActorLocation() + FallbackOffset;
				bHasReturnLocation = true;
			}

			if (!bHasReturnLocation)
			{
				UE_LOG(LogTemp, Warning,
					TEXT("CageBirdMonsterReturn: missing stage return anchor and target tag; monster position not restored."));
				return;
			}

			Manager->State.MonsterTarget = RestoreTarget;
			for (TActorIterator<ACageBirdMonsterAI> It(World); It; ++It)
			{
				ACageBirdMonsterAI* Monster = *It;
				if (!Monster)
				{
					continue;
				}
				if (!Monster->Manager)
				{
					Monster->Manager = Manager;
				}
				if (Monster->Manager == Manager)
				{
					Monster->SetActorLocation(ReturnLocation, false, nullptr, ETeleportType::TeleportPhysics);
					Monster->bNeedTurn = false;
					Monster->TurnTimer = 0.0f;
				}
			}

			UE_LOG(LogTemp, Display,
				TEXT("CageBirdMonsterReturn: Stage=%d Target=%d Location=(%.1f,%.1f,%.1f)."),
				static_cast<int32>(Stage), RestoreTarget,
				ReturnLocation.X, ReturnLocation.Y, ReturnLocation.Z);
		}
		else
		{
			// Stage3's snapshot already sets MonsterTarget=0 and collision invisible.
			// Just clear transient turn state; do not teleport the stopped monster.
			ResetMonsterTransients(Manager);
		}
	}
}

void ACageBirdGameManager::RestoreSnapshotForCurrentStage()
{
	if (!HasAuthority())
	{
		return;
	}
	FCageBirdAsyncFlow& Flow = GetAsyncFlow(this);
	const FCageBirdRuntimeState* EntrySnapshot = Flow.EntrySnapshots.Find(State.Stage);
	if (!EntrySnapshot)
	{
		return;
	}

	FCageBirdRuntimeState RestoreState = *EntrySnapshot;
	Flow.bCaughtPending = false;
	Flow.bStage0To1Pending = false;
	bNetCaughtPending = false;
	++Flow.Generation;

	// 失败只回流程状态；本局累计统计不能跟着入口快照倒退。
	RestoreState.CaughtCount = State.CaughtCount;
	RestoreState.SwitchCount = State.SwitchCount;
	RestoreState.TimeUsed = State.TimeUsed;
	ApplySnapshot(RestoreState);

	RestoreMonsterPositionAfterSnapshot(this);
	if (UWorld* World = GetWorld())
	{
		// Short post-reset catch protection prevents immediate re-catch on the next
		// tick(s) while animations and player teleports settle.
		GetAsyncFlow(this).CatchProtectionUntil = World->GetTimeSeconds() + 0.4;
	}
}

FCageBirdRuntimeState ACageBirdGameManager::CaptureSnapshot() const
{
	FCageBirdRuntimeState Snapshot = State;

	ACageBirdPlayerController* PlayerA = nullptr;
	ACageBirdPlayerController* PlayerB = nullptr;
	ResolvePlayerControllers(GetWorld(), PlayerA, PlayerB);

	if (PlayerA && PlayerA->GetPawn())
	{
		Snapshot.PlayerAPos = PlayerA->GetPawn()->GetActorLocation();
	}
	if (PlayerB && PlayerB->GetPawn())
	{
		Snapshot.PlayerBPos = PlayerB->GetPawn()->GetActorLocation();
	}

	return Snapshot;
}

void ACageBirdGameManager::ApplySnapshot(const FCageBirdRuntimeState& Snapshot)
{
	if (!HasAuthority())
	{
		return;
	}
	UWorld* World = GetWorld();
	CancelPendingAsync(this);

	// ApplySnapshot 是完整套用；RestoreSnapshotForCurrentStage 已在上层保留本局统计。
	State = Snapshot;
	EnsureStateArrays(State, Config);
	RefreshNailCountsFromState();

	ResetPlayerInteractionTransients(World);
	ClearLightTimerSwitchBuffer(this);
	ResetMonsterTransients(this);
	TeleportPlayersToStatePositions(this);

	const int32 NailTotal = FMath::Max(0, Config.NailsTotal);
	const bool bMonsterShown = State.bMonsterVisible || State.bMonsterCollision;

	switch (State.Stage)
	{
	case ECageBirdStage::Stage0_Learn:
		OnResetStage3Visuals();
		RestoreFirstPersonCamera();
		HideMonsterAndDisableCollision();
		SetBothRoomsRed();
		SetHallLight(ECageBirdLightColor::WarmWhite);
		break;

	case ECageBirdStage::Stage1_Chase:
		RestoreFirstPersonCamera();
		SetHallLight(ECageBirdLightColor::Red);
		SetRoomLight(true, State.RoomALightGreen ? ECageBirdLightColor::Green : ECageBirdLightColor::Red);
		SetRoomLight(false, State.RoomBLightGreen ? ECageBirdLightColor::Green : ECageBirdLightColor::Red);
		if (bMonsterShown)
		{
			ShowMonsterAndEnableCollision();
		}
		else
		{
			HideMonsterAndDisableCollision();
		}
		break;

	case ECageBirdStage::Stage2_Timer:
		RestoreFirstPersonCamera();
		SetHallLight(ECageBirdLightColor::Green);
		SetRoomLight(true, State.RoomALightGreen ? ECageBirdLightColor::Green : ECageBirdLightColor::Red);
		SetRoomLight(false, State.RoomBLightGreen ? ECageBirdLightColor::Green : ECageBirdLightColor::Red);
		if (bMonsterShown)
		{
			ShowMonsterAndEnableCollision();
		}
		else
		{
			HideMonsterAndDisableCollision();
		}
		break;

	case ECageBirdStage::Stage3_Line:
		State.bMonsterVisible = false;
		State.bMonsterCollision = false;
		SwitchCameraToTopDownHall();
		ShowHandRedLines();
		OnResetStage3Visuals();
		if (CageBirdAreAllNailsConnected(State, Config))
		{
			StopYellowRedLoop();
			SetHallLightConstantRed();
			EnableDoorButtonBreathing(State.NailsConnected, NailTotal);
		}
		else
		{
			SetHallLight(State.bFrozen ? ECageBirdLightColor::Yellow : ECageBirdLightColor::Red);
		}
		EnableMapPreviewDashedLines();
		HideMonsterAndDisableCollision();
		SetMonsterCollisionEnabledOnAll(this, false);
		break;

	case ECageBirdStage::Stage4_End:
		SwitchCameraToTopDownHall();
		AllLightsWhite();
		OpenDoor();
		ShowWinUI(State.TimeUsed, State.CaughtCount, State.SwitchCount);
		ShowCageBirdWhiteboxDebug(TEXT("通关！"), 5.0f, FColor::Green);
		break;

	default:
		break;
	}

	RefreshPuzzleActorsFromState();
}

void ACageBirdGameManager::ResetAll()
{
	if (!HasAuthority())
	{
		return;
	}
	UWorld* World = GetWorld();

	{
		FCageBirdAsyncFlow& Flow = GetAsyncFlow(this);
		++Flow.Generation;
		Flow.bCaughtPending = false;
		Flow.bStage0To1Pending = false;
		bNetCaughtPending = false;
		Flow.CatchProtectionUntil = 0.0;
		Flow.EntrySnapshots.Reset();
	}

	ResetPlayerInteractionTransients(World);

	// Location 是关卡给钉子的锚点，不属于一次对局的临时进度；全量 Reset 只断连接，不清锚点。
	const TArray<FCageBirdNailState> SavedNails = State.Nails;
	State = FCageBirdRuntimeState();
	EnsureStateArrays(State, Config);
	for (int32 NailIndex = 0; NailIndex < State.Nails.Num() && NailIndex < SavedNails.Num(); ++NailIndex)
	{
		State.Nails[NailIndex].Location = SavedNails[NailIndex].Location;
	}
	State.Stage = ECageBirdStage::Stage0_Learn;
	ResetRoomDoorStateForStage(State, TEXT("ResetAll"));
	State.bRoomExitUnlocked = true;
	State.PuzzleCount = 0;
	State.bCarryingPuzzleA = false;
	State.bCarryingPuzzleB = false;
	State.SwitchCooldown = 0.0f;
	State.MonsterTarget = 0;
	State.RoomALightGreen = false;
	State.RoomBLightGreen = false;
	State.MainLightTimer = 0.0f;
	State.PuzzleBoardProgress = 0.0f;
	State.bMonsterVisible = false;
	State.bMonsterCollision = false;
	State.bFrozen = false;
	State.bCanDraw = false;
	State.YellowTimer = 0.0f;
	State.RedTimer = 0.0f;
	State.NailsConnected = 0;
	State.CaughtCount = 0;
	State.SwitchCount = 0;
	State.TimeUsed = 0.0f;
	State.PlayerAPos = FVector::ZeroVector;
	State.PlayerBPos = FVector::ZeroVector;
	ResetAllNailsUnconnected();

	ClearLightTimerSwitchBuffer(this);
	ResetMonsterTransients(this);

	HideMonsterAndDisableCollision();
	OnResetStage3Visuals();
	RestoreFirstPersonCamera();
	SetHallLight(ECageBirdLightColor::WarmWhite);
	SetBothRoomsRed();
	TeleportPlayersToStart();

	StoreEntrySnapshot(this);
}

void ACageBirdGameManager::EnterStage0()
{
	if (!HasAuthority())
	{
		return;
	}
	CancelPendingAsync(this);
	EnsureStateArrays(State, Config);
	State.PuzzlePickedUp.Init(false, CageBirdPuzzleSlotCount);
	State.PuzzlePlaced.Init(false, CageBirdPuzzleSlotCount);

	State.Stage = ECageBirdStage::Stage0_Learn;
	ResetRoomDoorStateForStage(State, TEXT("EnterStage0"));
	State.bRoomExitUnlocked = true;
	State.PuzzleCount = 0;
	State.bCarryingPuzzleA = false;
	State.bCarryingPuzzleB = false;
	State.SwitchCooldown = 0.0f;
	State.MonsterTarget = 0;
	State.RoomALightGreen = false;
	State.RoomBLightGreen = false;
	State.MainLightTimer = 0.0f;
	State.PuzzleBoardProgress = 0.0f;
	State.bMonsterVisible = false;
	State.bMonsterCollision = false;
	State.bFrozen = false;
	State.bCanDraw = false;
	State.YellowTimer = 0.0f;
	State.RedTimer = 0.0f;
	State.NailsConnected = 0;
	ResetAllNailsUnconnected();

	ResetPlayerInteractionTransients(GetWorld());
	ClearLightTimerSwitchBuffer(this);
	ResetMonsterTransients(this);

	HideMonsterAndDisableCollision();
	SetHallLight(ECageBirdLightColor::WarmWhite);
	SetBothRoomsRed();
	RestoreFirstPersonCamera();
	RefreshPuzzleActorsFromState();

	ShowCageBirdWhiteboxDebug(FString::Printf(TEXT("Stage 切换 -> %s"), GetCageBirdStageDebugName(State.Stage)), 2.5f, FColor::Cyan);
	StoreEntrySnapshot(this);
}

void ACageBirdGameManager::EnterStage1()
{
	if (!HasAuthority())
	{
		return;
	}
	CancelPendingAsync(this);
	EnsureStateArrays(State, Config);

	State.Stage = ECageBirdStage::Stage1_Chase;
	ResetRoomDoorStateForStage(State, TEXT("EnterStage1"));
	State.bRoomExitUnlocked = !Config.bNewLockThrowRules;
	State.SwitchCooldown = 0.0f;
	State.RoomALightGreen = true;
	State.RoomBLightGreen = false;
	State.MainLightTimer = 0.0f;
	if (Config.bNewLockThrowRules)
	{
		// New rules: Stage0 manual placements already advanced the board to 2/5;
		// Stage1 delivers the next two via throw and Stage2 must retain this progress.
		State.PuzzleBoardProgress = FMath::Clamp(static_cast<float>(State.PuzzleCount), 0.0f, 5.0f);
	}
	else
	{
		State.PuzzleBoardProgress = 0.0f;
	}
	State.bFrozen = false;
	State.bCanDraw = false;
	State.YellowTimer = 0.0f;
	State.RedTimer = 0.0f;
	State.NailsConnected = 0;
	State.bCarryingPuzzleA = false;
	State.bCarryingPuzzleB = false;
	State.bMonsterVisible = true;
	State.bMonsterCollision = true;
	ResetAllNailsUnconnected();

	ResetPlayerInteractionTransients(GetWorld());
	ClearLightTimerSwitchBuffer(this);

	if (Config.bNewLockThrowRules)
	{
		TeleportPlayersToRoomAnchors();
	}
	else
	{
		TeleportPlayersToHallPoints();
	}
	RestoreFirstPersonCamera();
	SetHallLight(ECageBirdLightColor::Red);
	SetRoomLight(true, ECageBirdLightColor::Green);
	SetRoomLight(false, ECageBirdLightColor::Red);
	ShowMonsterAndEnableCollision();
	PlayMonsterFirstCry();
	PlayCageBirdSfx(ECageBirdSfx::BossCry, 0.90f, 0.94f);
	ChangeMonsterTarget(this, 1);
	ShowText(TEXT("笼中鸟，快快逃"), CageBirdStage1BannerSeconds);
	ShowCageBirdWhiteboxDebug(TEXT("笼中鸟，快快逃"), CageBirdStage1BannerSeconds, FColor::Yellow);
	ShowCageBirdWhiteboxDebug(FString::Printf(TEXT("Stage 切换 -> %s"), GetCageBirdStageDebugName(State.Stage)), 2.5f, FColor::Cyan);

	StoreEntrySnapshot(this);
}

void ACageBirdGameManager::TriggerStage0To1Transition()
{
	if (!HasAuthority())
	{
		return;
	}
	if (State.Stage != ECageBirdStage::Stage0_Learn || State.PuzzleCount < 2)
	{
		return;
	}

	FCageBirdAsyncFlow& Flow = GetAsyncFlow(this);
	if (Flow.bStage0To1Pending || Flow.bCaughtPending)
	{
		return;
	}

	++Flow.Generation;
	Flow.bCaughtPending = false;
	bNetCaughtPending = false;
	Flow.bStage0To1Pending = true;
	const uint64 TransitionToken = Flow.Generation;

	// 0.15 秒短停期间先锁住玩家输入；EnterStage1 会按阶段入口恢复。
	State.bFrozen = true;

	UWorld* World = GetWorld();
	if (!World)
	{
		Flow.bStage0To1Pending = false;
		PlayCageShake(Config.CageShakeDuration);
		EnterStage1();
		return;
	}

	FTimerHandle TransitionTimer;
	TWeakObjectPtr<ACageBirdGameManager> WeakThis(this);
	World->GetTimerManager().SetTimer(
		TransitionTimer,
		FTimerDelegate::CreateLambda([WeakThis, TransitionToken]()
		{
			ACageBirdGameManager* Self = WeakThis.Get();
			if (!Self)
			{
				return;
			}

			FCageBirdAsyncFlow& SelfFlow = GetAsyncFlow(Self);
			if (SelfFlow.Generation != TransitionToken || !SelfFlow.bStage0To1Pending)
			{
				return;
			}
			if (Self->State.Stage != ECageBirdStage::Stage0_Learn)
			{
				return;
			}

			Self->PlayCageShake(Self->Config.CageShakeDuration);

			// 蓝图回调可能重入 ResetAll；重新校验令牌后再安排笼震结束后的入口切换。
			FCageBirdAsyncFlow& FlowAfterShake = GetAsyncFlow(Self);
			if (FlowAfterShake.Generation != TransitionToken ||
				!FlowAfterShake.bStage0To1Pending ||
				Self->State.Stage != ECageBirdStage::Stage0_Learn)
			{
				return;
			}

			UWorld* ShakeWorld = Self->GetWorld();
			if (!ShakeWorld)
			{
				FlowAfterShake.bStage0To1Pending = false;
				Self->EnterStage1();
				return;
			}

			FTimerHandle ShakeTimer;
			ShakeWorld->GetTimerManager().SetTimer(
				ShakeTimer,
				FTimerDelegate::CreateLambda([WeakThis, TransitionToken]()
				{
					ACageBirdGameManager* ShakeOwner = WeakThis.Get();
					if (!ShakeOwner)
					{
						return;
					}

					FCageBirdAsyncFlow& ShakeFlow = GetAsyncFlow(ShakeOwner);
					if (ShakeFlow.Generation != TransitionToken || !ShakeFlow.bStage0To1Pending)
					{
						return;
					}
					if (ShakeOwner->State.Stage != ECageBirdStage::Stage0_Learn)
					{
						return;
					}

					ShakeFlow.bStage0To1Pending = false;
					ShakeOwner->EnterStage1();
				}),
				FMath::Max(Self->Config.CageShakeDuration, CageBirdMinTimerDelay),
				false);
		}),
		FMath::Max(Config.Stage0To1Pause, CageBirdMinTimerDelay),
		false);
}

void ACageBirdGameManager::EnterStage2()
{
	if (!HasAuthority())
	{
		return;
	}
	CancelPendingAsync(this);
	EnsureStateArrays(State, Config);

	State.Stage = ECageBirdStage::Stage2_Timer;
	ResetRoomDoorStateForStage(State, TEXT("EnterStage2"));
	State.bRoomExitUnlocked = !Config.bNewLockThrowRules;
	State.SwitchCooldown = 0.0f;
	State.RoomALightGreen = false;
	State.RoomBLightGreen = false;
	State.MainLightTimer = Config.Stage2InitialTimer;
	if (!Config.bNewLockThrowRules)
	{
		// Legacy Stage2 fill uses the old board hold; new rules keep the Stage1 board
		// progress (2 -> 4 via throws) and the last throw completes 5/5.
		State.PuzzleBoardProgress = 0.0f;
	}
	State.bFrozen = false;
	State.bCanDraw = false;
	State.YellowTimer = 0.0f;
	State.RedTimer = 0.0f;
	State.NailsConnected = 0;
	State.bCarryingPuzzleA = false;
	State.bCarryingPuzzleB = false;
	State.bMonsterVisible = true;
	State.bMonsterCollision = true;
	ResetAllNailsUnconnected();

	ResetPlayerInteractionTransients(GetWorld());
	ClearLightTimerSwitchBuffer(this);

	if (Config.bNewLockThrowRules)
	{
		TeleportPlayersToRoomAnchors();
	}
	else
	{
		TeleportPlayersToHallPoints();
	}
	RestoreFirstPersonCamera();
	SetHallLight(ECageBirdLightColor::Green);
	SetBothRoomsRed();
	ChangeMonsterTarget(this, 3);
	ShowText(TEXT("去把两个房间灯按绿"), CageBirdStage2PromptSeconds);
	ShowCageBirdWhiteboxDebug(TEXT("去把两个房间灯按绿"), CageBirdStage2PromptSeconds, FColor::Yellow);
	ShowCageBirdWhiteboxDebug(FString::Printf(TEXT("Stage 切换 -> %s"), GetCageBirdStageDebugName(State.Stage)), 2.5f, FColor::Cyan);

	StoreEntrySnapshot(this);
}

void ACageBirdGameManager::EnterStage3()
{
	if (!HasAuthority())
	{
		return;
	}
	CancelPendingAsync(this);
	EnsureStateArrays(State, Config);

	State.Stage = ECageBirdStage::Stage3_Line;
	ResetRoomDoorStateForStage(State, TEXT("EnterStage3"));
	State.bRoomExitUnlocked = true;
	DisableAndIgnoreSwitchInput();
	State.MonsterTarget = 0;
	State.bMonsterVisible = false;
	State.bMonsterCollision = false;
	State.bFrozen = true;
	State.bCanDraw = false;
	State.YellowTimer = Config.YellowDuration;
	State.RedTimer = 0.0f;
	State.NailsConnected = 0;
	State.bCarryingPuzzleA = false;
	State.bCarryingPuzzleB = false;
	ResetAllNailsUnconnected();

	ResetPlayerInteractionTransients(GetWorld());
	ResetMonsterTransients(this);
	HideMonsterAndDisableCollision();
	SetMonsterCollisionEnabledOnAll(this, false);

	TeleportPlayersToHallPoints();
	SwitchCameraToTopDownHall();
	ShowHandRedLines();
	SetHallLight(ECageBirdLightColor::Yellow);
	OnResetStage3Visuals();
	EnableMapPreviewDashedLines();

	ShowCageBirdWhiteboxDebug(FString::Printf(TEXT("Stage 切换 -> %s"), GetCageBirdStageDebugName(State.Stage)), 2.5f, FColor::Cyan);
	StoreEntrySnapshot(this);
}

void ACageBirdGameManager::EnterStage4Win()
{
	if (!HasAuthority())
	{
		return;
	}
	if (State.Stage != ECageBirdStage::Stage3_Line)
	{
		return;
	}
	if (!CageBirdAreAllNailsConnected(State, Config))
	{
		return;
	}

	CancelPendingAsync(this);
	EnsureStateArrays(State, Config);

	State.Stage = ECageBirdStage::Stage4_End;
	ResetRoomDoorStateForStage(State, TEXT("EnterStage4Win"));
	State.bRoomExitUnlocked = true;
	State.MonsterTarget = 0;
	State.bFrozen = true;
	State.bCanDraw = false;
	State.RoomALightGreen = false;
	State.RoomBLightGreen = false;
	State.SwitchCooldown = 0.0f;
	State.bCarryingPuzzleA = false;
	State.bCarryingPuzzleB = false;

	DisableAndIgnoreSwitchInput();
	ResetPlayerInteractionTransients(GetWorld());
	ResetMonsterTransients(this);

	StopCageBirdAmbientAudio();
	MonsterJumpToCageAndBreak();
	PlayCageBirdSfx(ECageBirdSfx::BossCry, 0.85f, 1.08f);
	AllLightsWhite();
	OpenDoor();
	ShowWinUI(State.TimeUsed, State.CaughtCount, State.SwitchCount);
	PlayCageBirdSfx(ECageBirdSfx::Win, 0.80f, 1.0f);
	ShowCageBirdWhiteboxDebug(TEXT("通关！"), 5.0f, FColor::Green);
	ShowCageBirdWhiteboxDebug(FString::Printf(TEXT("Stage 切换 -> %s"), GetCageBirdStageDebugName(State.Stage)), 2.5f, FColor::Cyan);
}

void ACageBirdGameManager::SetBothRoomsRed()
{
	if (!HasAuthority())
	{
		return;
	}
	State.RoomALightGreen = false;
	State.RoomBLightGreen = false;
	SetRoomLight(true, ECageBirdLightColor::Red);
	SetRoomLight(false, ECageBirdLightColor::Red);
}

void ACageBirdGameManager::TeleportPlayersToHallPoints()
{
	if (!HasAuthority())
	{
		return;
	}
	ACageBirdPlayerController* PlayerA = nullptr;
	ACageBirdPlayerController* PlayerB = nullptr;
	ResolvePlayerControllers(GetWorld(), PlayerA, PlayerB);

	TeleportPlayerToAnchor(PlayerA, HallPointA.Get(), TEXT("Player A"), TEXT("HallPointA"));
	TeleportPlayerToAnchor(PlayerB, HallPointB.Get(), TEXT("Player B"), TEXT("HallPointB"));
	SyncTrackedPlayerPositions(this);
}

void ACageBirdGameManager::TeleportPlayersToRoomAnchors()
{
	if (!HasAuthority())
	{
		return;
	}
	ACageBirdPlayerController* PlayerA = nullptr;
	ACageBirdPlayerController* PlayerB = nullptr;
	ResolvePlayerControllers(GetWorld(), PlayerA, PlayerB);

	// Existing room-authored PlayerStart anchors (PlayerStart3/PlayerStart2).
	TeleportPlayerToAnchor(PlayerA, StartPointA.Get(), TEXT("Player A"), TEXT("StartPointA"));
	TeleportPlayerToAnchor(PlayerB, StartPointB.Get(), TEXT("Player B"), TEXT("StartPointB"));
	SyncTrackedPlayerPositions(this);
}

void ACageBirdGameManager::ClampLockedPlayersToOwnRooms()
{
	if (!HasAuthority() || !Config.bNewLockThrowRules || State.bRoomExitUnlocked)
	{
		return;
	}
	if (State.Stage != ECageBirdStage::Stage1_Chase && State.Stage != ECageBirdStage::Stage2_Timer)
	{
		return;
	}

	ACageBirdPlayerController* PlayerA = nullptr;
	ACageBirdPlayerController* PlayerB = nullptr;
	ResolvePlayerControllers(GetWorld(), PlayerA, PlayerB);

	// Server-authoritative boundary safety net for the locked-room stages. This is
	// deliberately independent of DoorState: a Broken door does NOT unlock the
	// player; unlock happens only at the Stage3 transition. The door collision is
	// the normal path; this clamp closes the high-speed/client-prediction gap.
	static TMap<TWeakObjectPtr<APawn>, double> LastClampLogTimes;
	auto ClampPawnToRoom = [this](ACageBirdPlayerController* Controller, bool bRoomA)
	{
		APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
		if (!Pawn)
		{
			return;
		}
		const float Inset = CageBirdRoomClampCapsuleInset;
		const float MinX = (bRoomA ? CageBirdRoomAFloorMinX : CageBirdRoomBFloorMinX) + Inset;
		const float MaxX = (bRoomA ? CageBirdRoomAFloorMaxX : CageBirdRoomBFloorMaxX) - Inset;
		const float MinY = (bRoomA ? CageBirdRoomAFloorMinY : CageBirdRoomBFloorMinY) + Inset;
		const float MaxY = (bRoomA ? CageBirdRoomAFloorMaxY : CageBirdRoomBFloorMaxY) - Inset;

		const FVector Before = Pawn->GetActorLocation();
		const FVector After(FMath::Clamp(Before.X, MinX, MaxX), FMath::Clamp(Before.Y, MinY, MaxY), Before.Z);
		if (FMath::Abs(After.X - Before.X) < 0.01f && FMath::Abs(After.Y - Before.Y) < 0.01f)
		{
			return;
		}

		if (UPawnMovementComponent* Movement = Pawn->GetMovementComponent())
		{
			FVector Velocity = Movement->Velocity;
			if (Before.X > MaxX || Before.X < MinX)
			{
				Velocity.X = 0.0f;
			}
			if (Before.Y > MaxY || Before.Y < MinY)
			{
				Velocity.Y = 0.0f;
			}
			Movement->Velocity = Velocity;
		}
		Pawn->SetActorLocation(After, false, nullptr, ETeleportType::TeleportPhysics);

		const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
		double& LastLogTime = LastClampLogTimes.FindOrAdd(Pawn);
		if (Now - LastLogTime > 0.5)
		{
			LastLogTime = Now;
			UE_LOG(LogTemp, Display,
				TEXT("CageBirdLockClamp: Player=%s Room=%s From=(%.1f,%.1f) To=(%.1f,%.1f) Stage=%d ExitUnlocked=0."),
				bRoomA ? TEXT("A") : TEXT("B"), bRoomA ? TEXT("A") : TEXT("B"),
				Before.X, Before.Y, After.X, After.Y, static_cast<int32>(State.Stage));
		}
	};

	ClampPawnToRoom(PlayerA, true);
	ClampPawnToRoom(PlayerB, false);
}

void ACageBirdGameManager::TeleportPlayersToStart()
{
	if (!HasAuthority())
	{
		return;
	}
	ACageBirdPlayerController* PlayerA = nullptr;
	ACageBirdPlayerController* PlayerB = nullptr;
	ResolvePlayerControllers(GetWorld(), PlayerA, PlayerB);

	TeleportPlayerToAnchor(PlayerA, StartPointA.Get(), TEXT("Player A"), TEXT("StartPointA"));
	TeleportPlayerToAnchor(PlayerB, StartPointB.Get(), TEXT("Player B"), TEXT("StartPointB"));
	SyncTrackedPlayerPositions(this);
}

void ACageBirdGameManager::DisableAndIgnoreSwitchInput()
{
	if (!HasAuthority())
	{
		return;
	}
	State.SwitchCooldown = 0.0f;
	ClearLightTimerSwitchBuffer(this);
}

void ACageBirdGameManager::RefreshNailCountsFromState()
{
	int32 CountA = 0;
	int32 CountB = 0;
	for (int32 NailIndex = 0; NailIndex < State.Nails.Num(); ++NailIndex)
	{
		FCageBirdNailState& Nail = State.Nails[NailIndex];
		if (!Nail.bConnected)
		{
			Nail.ConnectedBy = 0;
			continue;
		}
		if (Nail.ConnectedBy != 1 && Nail.ConnectedBy != 2)
		{
			// Repair missing owner only from the fixed parity rule (never during ordinary connects).
			Nail.ConnectedBy = CageBirdNailIsOwnedByPlayerA(NailIndex) ? 1 : 2;
		}
		if (Nail.ConnectedBy == 1) { ++CountA; } else { ++CountB; }
	}
	State.NailsConnectedA = CountA;
	State.NailsConnectedB = CountB;
	State.NailsConnected = CountA + CountB;
}

void ACageBirdGameManager::ResetAllNailsUnconnected()
{
	if (!HasAuthority())
	{
		return;
	}
	EnsureStateArrays(State, Config);
	for (FCageBirdNailState& Nail : State.Nails)
	{
		Nail.bConnected = false;
		Nail.ConnectedBy = 0;
	}
	RefreshNailCountsFromState();
}
void ACageBirdGameManager::ClearRealRedLines()
{
	// 已被 OnResetStage3Visuals() 替代，保留兼容；本文件不再调用。
}

void ACageBirdGameManager::ClearMapPreview()
{
	// 已被 OnResetStage3Visuals() 替代，保留兼容；本文件不再调用。
}

bool ACageBirdGameManager::CheckBothRoomsGreenThisFrame() const
{
	return State.RoomALightGreen && State.RoomBLightGreen;
}
