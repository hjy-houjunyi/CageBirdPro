#include "CageBirdMonsterAI.h"

#include "CageBirdGameManager.h"
#include "CageBirdPlayerController.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PawnMovementComponent.h"
#include "Net/UnrealNetwork.h"

namespace
{
	constexpr float CageBirdMonsterStopDistanceSq = 0.0001f;
	// Step J: the 0.45-scaled boss may only bite at true mouth/contact distance.
	// 60cm is a fixed horizontal center-to-center bite range (not body radius sum).
	constexpr float CageBirdMonsterBiteRange = 60.0f;
	constexpr float CageBirdMonsterBiteWindupSeconds = 0.24f;
	constexpr float CageBirdMonsterBiteMouthOpenMinimum = 0.75f;
	// Ground-probe tuning for the whitebox ramp/platform. The monster center rides
	// ~100cm above the floor while the player capsule center rides ~80cm above it.
	constexpr float CageBirdMonsterGroundProbeUp = 250.0f;
	constexpr float CageBirdMonsterGroundProbeDown = 350.0f;
	constexpr float CageBirdMonsterMaxGroundStep = 50.0f;
	// Same-level monster/player centers differ by ~20cm. A 60cm platform creates
	// a >=40cm cross-level difference, so 35cm blocks floor/platform cross-catches
	// while still allowing close ramp catch contact.
	constexpr float CageBirdMonsterCatchMaxHeightDifference = 35.0f;

	/**
	 * 头文件没有给两张房门/大厅的目标 Actor 引用或字段。
	 * 在关卡侧用 Actor Tag 提供三个目标锚点，且不改任何头文件：
	 *   MonsterTarget=1 -> CageBirdTarget_A
	 *   MonsterTarget=2 -> CageBirdTarget_B
	 *   MonsterTarget=3 -> CageBirdTarget_Hall
	 * 若关卡采用别的引用方式，只需替换此函数，不影响 TickMonster 的其余逻辑。
	 */
	FName GetMonsterTargetTag(int32 Target)
	{
		switch (Target)
		{
		case 1:
			return FName(TEXT("CageBirdTarget_A"));
		case 2:
			return FName(TEXT("CageBirdTarget_B"));
		case 3:
			return FName(TEXT("CageBirdTarget_Hall"));
		default:
			return NAME_None;
		}
	}

	enum class ECageBirdMonsterSpeedZone : uint8
	{
		Hall,
		RoomA,
		RoomB,
		StairsCorridor
	};

	struct FCageBirdMonsterSpeedSample
	{
		ECageBirdMonsterSpeedZone Zone;
		const TCHAR* ZoneName;
		float Multiplier;
		float Speed;
	};

	/**
	 * Fixed base 420cm/s, no longer based on the slowest player speed.
	 * The boxes match the user-built greybox: A room x<-3800; B room x>-2890;
	 * stair + entrance corridor x[-3170,-2890] y[2280,2780]; everything else
	 * is Hall. Boundaries are deliberately simple/hard-coded for this map.
	 */
	FCageBirdMonsterSpeedSample GetMonsterSpeedSample(const FVector& Location)
	{
		constexpr float BaseSpeed = 420.0f;
		constexpr float HallMultiplier = 0.50f;
		constexpr float RoomMultiplier = 0.65f;
		constexpr float StairsCorridorMultiplier = 0.75f;

		if (Location.X < -3800.0f)
		{
			return {ECageBirdMonsterSpeedZone::RoomA, TEXT("RoomA"), RoomMultiplier, BaseSpeed * RoomMultiplier};
		}
		if (Location.X > -2890.0f)
		{
			return {ECageBirdMonsterSpeedZone::RoomB, TEXT("RoomB"), RoomMultiplier, BaseSpeed * RoomMultiplier};
		}
		if (Location.X >= -3170.0f && Location.X <= -2890.0f &&
			Location.Y >= 2280.0f && Location.Y <= 2780.0f)
		{
			return {ECageBirdMonsterSpeedZone::StairsCorridor, TEXT("StairsCorridor"),
				StairsCorridorMultiplier, BaseSpeed * StairsCorridorMultiplier};
		}
		return {ECageBirdMonsterSpeedZone::Hall, TEXT("Hall"), HallMultiplier, BaseSpeed * HallMultiplier};
	}

	constexpr float CageBirdDoorStopArrivalRadius = 8.0f;

	int32 GetMonsterTargetDoorSlot(int32 Target)
	{
		return Target == 1 ? 0 : (Target == 2 ? 1 : -1);
	}

	AActor* FindMonsterDoorStopActor(UWorld* World, int32 Target)
	{
		if (!World)
		{
			return nullptr;
		}
		const FName StopTag = Target == 1 ? FName(TEXT("CageBirdDoorStop_A"))
			: (Target == 2 ? FName(TEXT("CageBirdDoorStop_B")) : NAME_None);
		if (StopTag.IsNone())
		{
			return nullptr;
		}
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (*It && It->ActorHasTag(StopTag))
			{
				return *It;
			}
		}
		// Defensive fallback only: the map authors an explicit DoorStop Actor.
		const FName DoorTag = Target == 1 ? FName(TEXT("CageBirdRoomDoor_A"))
			: FName(TEXT("CageBirdRoomDoor_B"));
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (*It && It->ActorHasTag(DoorTag))
			{
				return *It;
			}
		}
		return nullptr;
	}
}

ACageBirdMonsterAI::ACageBirdMonsterAI()
{
	bReplicates = true;
	bAlwaysRelevant = true;
	SetReplicateMovement(true);
	SetNetUpdateFrequency(60.0f);
	SetMinNetUpdateFrequency(20.0f);
}

void ACageBirdMonsterAI::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ACageBirdMonsterAI, bReplicatedHidden);
	DOREPLIFETIME(ACageBirdMonsterAI, ReplicatedVisualScale);
	DOREPLIFETIME(ACageBirdMonsterAI, ReplicatedMouthOpen);
}

void ACageBirdMonsterAI::ApplyReplicatedVisualPresentation()
{
	SetActorHiddenInGame(bReplicatedHidden);
	SetActorScale3D(FVector(FMath::Max(ReplicatedVisualScale, 0.01f)));
}

void ACageBirdMonsterAI::OnRep_VisualPresentation()
{
	ApplyReplicatedVisualPresentation();
}

void ACageBirdMonsterAI::SetServerVisualPresentation(bool bInHidden, float Scale)
{
	if (!HasAuthority())
	{
		return;
	}
	const float NewScale = FMath::Max(Scale, 0.01f);
	if (bReplicatedHidden == bInHidden && FMath::IsNearlyEqual(ReplicatedVisualScale, NewScale, 0.0001f))
	{
		return;
	}
	bReplicatedHidden = bInHidden;
	ReplicatedVisualScale = NewScale;
	ApplyReplicatedVisualPresentation();
}

void ACageBirdMonsterAI::ApplyMouthOpenPresentation(float InOpen)
{
	// The gameplay monster base has no mesh; ACageBirdWhiteboxMonsterAI overrides
	// this to pose the rigged boss jaw.
}

void ACageBirdMonsterAI::OnRep_MouthOpen()
{
	if (ReplicatedMouthOpen > 0.05f && !bLoggedMouthOpenPresentation)
	{
		bLoggedMouthOpenPresentation = true;
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdMouth: OnRep Client/Replica received JawOpen=%.2f Actor=%s."),
			ReplicatedMouthOpen, *GetName());
	}
	else if (ReplicatedMouthOpen <= 0.01f && bLoggedMouthOpenPresentation)
	{
		bLoggedMouthOpenPresentation = false;
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdMouth: OnRep Client/Replica closed JawOpen=%.2f Actor=%s."),
			ReplicatedMouthOpen, *GetName());
	}
	ApplyMouthOpenPresentation(ReplicatedMouthOpen);
}

void ACageBirdMonsterAI::SetServerMouthOpen(float InOpen)
{
	if (!HasAuthority())
	{
		return;
	}
	const float NewOpen = FMath::Clamp(InOpen, 0.0f, 1.0f);
	if (FMath::IsNearlyEqual(ReplicatedMouthOpen, NewOpen, 0.0001f))
	{
		return;
	}
	const bool bWasOpen = ReplicatedMouthOpen > 0.05f;
	ReplicatedMouthOpen = NewOpen;
	if (!bWasOpen && NewOpen > 0.05f && Manager)
	{
		Manager->PlayCageBirdSfx(ECageBirdSfx::BossCry, 0.60f, 1.22f);
	}
	ApplyMouthOpenPresentation(ReplicatedMouthOpen);
}

void ACageBirdMonsterAI::TickMonster(float DeltaTime)
{
	if (!HasAuthority())
	{
		return;
	}
	if (!Manager)
	{
		return;
	}

	FCageBirdRuntimeState& State = Manager->State;
	// A light switch (or stage timeout) may have moved the target without
	// going through this AI's SetMonsterTarget. Always clear stale Breaching.
	Manager->CancelInactiveDoorBreaches(State.MonsterTarget);
	if (!State.bMonsterVisible || State.Stage == ECageBirdStage::Stage3_Line || State.Stage == ECageBirdStage::Stage4_End
		|| State.bFrozen || State.MonsterTarget == 0)
	{
		CancelBiteWindup();
	}

	// Stage0 隐藏/未唤醒不追；Stage3 起退出追捕；被吃反馈期间不继续移动或补刀。
	if (!State.bMonsterVisible)
	{
		return;
	}
	if (State.Stage == ECageBirdStage::Stage3_Line || State.Stage == ECageBirdStage::Stage4_End)
	{
		return;
	}
	if (State.bFrozen)
	{
		return;
	}

	if (State.MonsterTarget == 0)
	{
		StopAndDimShrink();
		return;
	}

	AActor* Target = ResolveTargetActor(State.MonsterTarget);
	if (!Target)
	{
		// 目标锚点缺失时不移动也不误判捕获；关卡补齐 Target Tag 后即可恢复追逐。
		CancelBiteWindup();
		return;
	}

	const float SafeDeltaTime = FMath::Max(0.0f, DeltaTime);

	if (bNeedTurn)
	{
		CancelBiteWindup();
		TurnTimer -= SafeDeltaTime;
		if (TurnTimer <= 0.0f)
		{
			TurnTimer = 0.0f;
			bNeedTurn = false;
		}
		return;
	}

	// Fixed linear speed by zone (base 420cm/s): Hall210, RoomA/B273, StairsCorridor315.
	// Capture radius/height/grace/return logic still runs exactly as before below.
	const FCageBirdMonsterSpeedSample SpeedSample = GetMonsterSpeedSample(GetActorLocation());
	const int32 SpeedZoneId = static_cast<int32>(SpeedSample.Zone);
	if (SpeedZoneId != LastLoggedMonsterSpeedZone)
	{
		LastLoggedMonsterSpeedZone = SpeedZoneId;
		const FVector SpeedLocation = GetActorLocation();
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdMonsterSpeed: Zone=%s Base=420.0 Multiplier=%.2f Speed=%.1f Location=(%.0f,%.0f,%.1f) Target=%d."),
			SpeedSample.ZoneName, SpeedSample.Multiplier, SpeedSample.Speed,
			SpeedLocation.X, SpeedLocation.Y, SpeedLocation.Z, State.MonsterTarget);
	}
	const int32 DoorSlot = GetMonsterTargetDoorSlot(State.MonsterTarget);
	if (Manager->Config.bNewLockThrowRules && !State.bRoomExitUnlocked && DoorSlot >= 0
		&& State.DoorState[DoorSlot] != ECageBirdRoomDoorState::Broken)
	{
		CancelBiteWindup();
		UWorld* World = Manager->GetWorld();
		AActor* DoorStop = FindMonsterDoorStopActor(World, State.MonsterTarget);
		if (!DoorStop)
		{
			static double LastMissingStopLogTime = -1000.0;
			const double Now = World ? World->GetTimeSeconds() : 0.0;
			if (Now - LastMissingStopLogTime > 1.0)
			{
				LastMissingStopLogTime = Now;
				UE_LOG(LogTemp, Warning,
					TEXT("CageBirdDoor: Missing DoorStop actor for target=%d; monster waits and capture stays suppressed."),
					State.MonsterTarget);
			}
			return;
		}

		const FVector StopLocation = DoorStop->GetActorLocation();
		if (State.DoorState[DoorSlot] == ECageBirdRoomDoorState::Intact)
		{
			if (FVector::DistSquared2D(GetActorLocation(), StopLocation)
				> FMath::Square(CageBirdDoorStopArrivalRadius))
			{
				if (SpeedSample.Speed > 0.0f && SafeDeltaTime > 0.0f)
				{
					MoveTowardsTarget(DoorStop, SpeedSample.Speed, SafeDeltaTime);
				}
			}
			if (FVector::DistSquared2D(GetActorLocation(), StopLocation)
				<= FMath::Square(CageBirdDoorStopArrivalRadius))
			{
				State.DoorState[DoorSlot] = ECageBirdRoomDoorState::Breaching;
				State.DoorBreachRemaining[DoorSlot] = FMath::Max(0.05f, Manager->Config.DoorBreachSeconds);
				UE_LOG(LogTemp, Display,
					TEXT("CageBirdDoor: BreachBegin Slot=%d Target=%d Stop=%s Location=(%.1f,%.1f,%.1f) Remaining=%.2f DoorState=[%d,%d]."),
					DoorSlot, State.MonsterTarget, *DoorStop->GetName(),
					StopLocation.X, StopLocation.Y, StopLocation.Z, State.DoorBreachRemaining[DoorSlot],
					static_cast<int32>(State.DoorState[0]), static_cast<int32>(State.DoorState[1]));
				Manager->PlayCageBirdSfx(ECageBirdSfx::DoorHit, 0.95f, 1.0f);
			}
		// While Intact or Breaching the monster is parked outside the door and
		// never starts a bite windup. The actual per-player door gate is checked
		// in FindBiteCandidate for both A and B (not just the monster target).
		CancelBiteWindup();
		CheckCatchPlayer();
		return;
		}

		// Breaching: stay at the stop anchor and count down on the authoritative server.
		const float PreviousRemaining = State.DoorBreachRemaining[DoorSlot];
		const float NewRemaining = PreviousRemaining - SafeDeltaTime;
		State.DoorBreachRemaining[DoorSlot] = FMath::Max(0.0f, NewRemaining);
		if (NewRemaining <= 0.0f)
		{
			State.DoorBreachRemaining[DoorSlot] = 0.0f;
			State.DoorState[DoorSlot] = ECageBirdRoomDoorState::Broken;
			UE_LOG(LogTemp, Display,
				TEXT("CageBirdDoor: BreachBroken Slot=%d Target=%d Location=(%.1f,%.1f,%.1f) DoorState=[%d,%d] DoorBreach=[%.2f,%.2f]."),
				DoorSlot, State.MonsterTarget, GetActorLocation().X, GetActorLocation().Y, GetActorLocation().Z,
				static_cast<int32>(State.DoorState[0]), static_cast<int32>(State.DoorState[1]),
				State.DoorBreachRemaining[0], State.DoorBreachRemaining[1]);
			Manager->PlayCageBirdSfx(ECageBirdSfx::DoorHit, 1.0f, 0.84f);
			// Fall through this same tick: now chase the original target/capture.
		}
		else
		{
			CancelBiteWindup();
			CheckCatchPlayer();
			return;
		}
	}

	if (SpeedSample.Speed > 0.0f && SafeDeltaTime > 0.0f)
	{
		MoveTowardsTarget(Target, SpeedSample.Speed, SafeDeltaTime);
	}

	TickBiteAttack(SafeDeltaTime);
}

void ACageBirdMonsterAI::SetMonsterTarget(int32 NewTarget)
{
	if (!HasAuthority())
	{
		return;
	}
	if (!Manager)
	{
		return;
	}

	if (NewTarget < 0 || NewTarget > 3)
	{
		return;
	}

	FCageBirdRuntimeState& State = Manager->State;
	if (NewTarget == State.MonsterTarget)
	{
		return;
	}

	State.MonsterTarget = NewTarget;
	if (NewTarget != 0)
	{
		bStopAudioLatched = false;
	}
	Manager->CancelInactiveDoorBreaches(NewTarget);

	// 0 是无目标停机：立刻结束转身等待，不播放“改向”叫声。
	if (NewTarget == 0)
	{
		bNeedTurn = false;
		TurnTimer = 0.0f;
		return;
	}

	bNeedTurn = true;
	TurnTimer = FMath::Max(0.0f, Manager->Config.MonsterTurnDelay);
	PlayVoiceDirectionalShift();
}

AActor* ACageBirdMonsterAI::ResolveTargetActor(int32 Target) const
{
	const FName TargetTag = GetMonsterTargetTag(Target);
	if (TargetTag.IsNone())
	{
		return nullptr;
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}

	// TODO: 头文件没有 A 房 / B 房 / 大厅的 Actor 引用，也没有字段可写入这些引用。
	// 当前以关卡 Actor Tag 作为最小外部约定；不可用时需要补充目标引用。
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* Candidate = *It;
		if (!Candidate || Candidate == this || Candidate == Manager.Get())
		{
			continue;
		}
		if (Candidate->ActorHasTag(TargetTag))
		{
			return Candidate;
		}
	}

	return nullptr;
}

void ACageBirdMonsterAI::MoveTowardsTarget(AActor* Target, float Speed, float DeltaTime)
{
	if (!HasAuthority())
	{
		return;
	}
	if (!Target || !IsValid(Target) || Target == this)
	{
		return;
	}

	if (Speed <= 0.0f || DeltaTime <= 0.0f)
	{
		return;
	}

	const FVector CurrentLocation = GetActorLocation();
	FVector ToTarget = Target->GetActorLocation() - CurrentLocation;
	ToTarget.Z = 0.0f;

	const float DistanceSq = ToTarget.SizeSquared();
	if (DistanceSq <= CageBirdMonsterStopDistanceSq)
	{
		return;
	}

	const float Distance = FMath::Sqrt(DistanceSq);
	const float StepDistance = FMath::Min(Speed * DeltaTime, Distance);
	const FVector Direction = ToTarget / Distance;

	FVector NewLocation = CurrentLocation + Direction * StepDistance;

	// Follow the walkable world surface under the next horizontal position instead of
	// keeping the actor's Z fixed. This lets the simple AActor-based monster ascend /
	// descend the whitebox ramps without needing a CharacterMovementComponent.
	if (UWorld* World = GetWorld())
	{
		FCollisionQueryParams QueryParams(FName(TEXT("CageBirdMonsterGroundProbe")), false, this);
		const FCollisionObjectQueryParams ObjectParams(ECC_WorldStatic);

		const FVector CurrentProbeStart = CurrentLocation + FVector(0.0f, 0.0f, CageBirdMonsterGroundProbeUp);
		const FVector CurrentProbeEnd = CurrentLocation - FVector(0.0f, 0.0f, CageBirdMonsterGroundProbeDown);
		FHitResult CurrentGroundHit;
		if (World->LineTraceSingleByObjectType(CurrentGroundHit, CurrentProbeStart, CurrentProbeEnd, ObjectParams, QueryParams))
		{
			const FVector CandidateXY(NewLocation.X, NewLocation.Y, CurrentLocation.Z);
			const FVector CandidateProbeStart = CandidateXY + FVector(0.0f, 0.0f, CageBirdMonsterGroundProbeUp);
			const FVector CandidateProbeEnd = CandidateXY - FVector(0.0f, 0.0f, CageBirdMonsterGroundProbeDown);
			FHitResult CandidateGroundHit;
			if (World->LineTraceSingleByObjectType(CandidateGroundHit, CandidateProbeStart, CandidateProbeEnd, ObjectParams, QueryParams))
			{
				const float GroundClearance = CurrentLocation.Z - CurrentGroundHit.ImpactPoint.Z;
				const float CandidateZ = CandidateGroundHit.ImpactPoint.Z + GroundClearance;
				if (FMath::Abs(CandidateZ - CurrentLocation.Z) <= CageBirdMonsterMaxGroundStep)
				{
					NewLocation.Z = CandidateZ;
				}
			}
		}
	}

	// Still a horizontal heading + swept SetActorLocation; only Z now follows the ramp.
	FHitResult Hit;
	SetActorLocation(NewLocation, true, &Hit, ETeleportType::None);
}

ACageBirdPlayerController* ACageBirdMonsterAI::FindBiteCandidate(float* OutDistance2D) const
{
	if (!HasAuthority() || !Manager)
	{
		return nullptr;
	}
	if (Manager->IsCatchProtected())
	{
		return nullptr;
	}

	const FCageBirdRuntimeState& State = Manager->State;
	if (State.Stage != ECageBirdStage::Stage1_Chase && State.Stage != ECageBirdStage::Stage2_Timer)
	{
		return nullptr;
	}
	if (!State.bMonsterVisible || !State.bMonsterCollision || State.bFrozen || State.MonsterTarget == 0)
	{
		return nullptr;
	}

	UWorld* World = Manager->GetWorld();
	if (!World)
	{
		return nullptr;
	}
	static double LastDoorCaptureSuppressedLogTime = -1000.0;
	const FVector MonsterLocation = GetActorLocation();

	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		ACageBirdPlayerController* Controller = Cast<ACageBirdPlayerController>(It->Get());
		if (!Controller)
		{
			continue;
		}
		APawn* PlayerPawn = Controller->GetPawn();
		if (!PlayerPawn)
		{
			continue;
		}

		const FVector PlayerLocation = PlayerPawn->GetActorLocation();
		if (FMath::Abs(MonsterLocation.Z - PlayerLocation.Z) > CageBirdMonsterCatchMaxHeightDifference)
		{
			continue;
		}

		const float Distance2D = FVector::Dist2D(MonsterLocation, PlayerLocation);
		if (Distance2D > CageBirdMonsterBiteRange)
		{
			// Step J: body overlap / the old simple-radius + fallback is no longer capture.
			continue;
		}

		// Door ownership is per player, not per MonsterTarget. Stage2 Hall target=3 has
		// no target door at all; both A/B must still be protected by their own door.
		if (Manager->IsPlayerRoomDoorBlocking(Controller->bIsPlayerA))
		{
			const double Now = World->GetTimeSeconds();
			if (Now - LastDoorCaptureSuppressedLogTime > 0.5)
			{
				LastDoorCaptureSuppressedLogTime = Now;
				UE_LOG(LogTemp, Display,
					TEXT("CageBirdDoor: CaptureSuppressed Trigger=BiteRange Player=%s DoorSlot=%d DoorState=[%d,%d] DoorBreach=[%.2f,%.2f] Distance2D=%.1f BiteRange=%.1f Monster=(%.1f,%.1f,%.1f) Player=(%.1f,%.1f,%.1f)."),
					Controller->bIsPlayerA ? TEXT("A") : TEXT("B"), Controller->bIsPlayerA ? 0 : 1,
					static_cast<int32>(State.DoorState[0]), static_cast<int32>(State.DoorState[1]),
					State.DoorBreachRemaining[0], State.DoorBreachRemaining[1], Distance2D, CageBirdMonsterBiteRange,
					MonsterLocation.X, MonsterLocation.Y, MonsterLocation.Z,
					PlayerLocation.X, PlayerLocation.Y, PlayerLocation.Z);
			}
			continue;
		}

		if (OutDistance2D)
		{
			*OutDistance2D = Distance2D;
		}
		return Controller;
	}

	return nullptr;
}

bool ACageBirdMonsterAI::CheckCatchPlayer() const
{
	// Step J: true only for a legal, close-range bite candidate. TickMonster turns
	// that candidate into OnPlayerCaught only after the mouth-open attack windup.
	return FindBiteCandidate() != nullptr;
}

void ACageBirdMonsterAI::CancelBiteWindup()
{
	BiteWindupPlayerIndex = INDEX_NONE;
	BiteWindupRemainingSeconds = 0.0f;
}

void ACageBirdMonsterAI::TickBiteAttack(float DeltaTime)
{
	float Distance2D = 0.0f;
	ACageBirdPlayerController* Candidate = FindBiteCandidate(&Distance2D);
	if (!Candidate)
	{
		CancelBiteWindup();
		return;
	}

	const int32 CandidateIndex = Candidate->bIsPlayerA ? 0 : 1;
	if (BiteWindupPlayerIndex != CandidateIndex)
	{
		CancelBiteWindup();
		// The existing warning-range mouth presentation opens first; the bite then
		// needs a short extra windup. A body brush that never gets this close is ignored.
		if (GetMouthOpen() < CageBirdMonsterBiteMouthOpenMinimum)
		{
			return;
		}
		BiteWindupPlayerIndex = CandidateIndex;
		BiteWindupRemainingSeconds = CageBirdMonsterBiteWindupSeconds;
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdBite: WindupStart Player=%s Target=%d Distance2D=%.1f BiteRange=%.1f MouthOpen=%.2f Windup=%.2f."),
			Candidate->bIsPlayerA ? TEXT("A") : TEXT("B"), Manager->State.MonsterTarget,
			Distance2D, CageBirdMonsterBiteRange, GetMouthOpen(), CageBirdMonsterBiteWindupSeconds);
		return;
	}

	if (GetMouthOpen() < CageBirdMonsterBiteMouthOpenMinimum)
	{
		CancelBiteWindup();
		return;
	}
	BiteWindupRemainingSeconds -= FMath::Max(0.0f, DeltaTime);
	if (BiteWindupRemainingSeconds > 0.0f)
	{
		return;
	}

	UE_LOG(LogTemp, Display,
		TEXT("CageBirdBite: Hit Player=%s Target=%d Distance2D=%.1f BiteRange=%.1f Windup=%.2f."),
		Candidate->bIsPlayerA ? TEXT("A") : TEXT("B"), Manager->State.MonsterTarget,
		Distance2D, CageBirdMonsterBiteRange, CageBirdMonsterBiteWindupSeconds);
	CancelBiteWindup();
	Manager->OnPlayerCaught();
}
bool ACageBirdMonsterAI::IsWithinCatchWarningRange(float ExtraRadius) const
{
	if (!HasAuthority() || !Manager)
	{
		return false;
	}
	if (Manager->IsCatchProtected())
	{
		return false;
	}
	const FCageBirdRuntimeState& State = Manager->State;
	if (State.Stage != ECageBirdStage::Stage1_Chase && State.Stage != ECageBirdStage::Stage2_Timer)
	{
		return false;
	}
	if (!State.bMonsterVisible || !State.bMonsterCollision || State.bFrozen || State.MonsterTarget == 0)
	{
		return false;
	}
	UWorld* World = Manager->GetWorld();
	if (!World)
	{
		return false;
	}
	const FVector MonsterLocation = GetActorLocation();
	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		const ACageBirdPlayerController* Controller = Cast<ACageBirdPlayerController>(It->Get());
		if (!Controller)
		{
			continue;
		}
		const APawn* PlayerPawn = Controller->GetPawn();
		if (!PlayerPawn)
		{
			continue;
		}
		const FVector PlayerLocation = PlayerPawn->GetActorLocation();
		if (FMath::Abs(MonsterLocation.Z - PlayerLocation.Z) > CageBirdMonsterCatchMaxHeightDifference)
		{
			continue;
		}
		const float WarningRadius = CageBirdMonsterBiteRange + FMath::Max(0.0f, ExtraRadius);
		if (FVector::DistSquared2D(MonsterLocation, PlayerLocation) <= FMath::Square(WarningRadius))
		{
			if (Manager->IsPlayerRoomDoorBlocking(Controller->bIsPlayerA))
			{
				static double LastDoorWarningSuppressedLogTime = -1000.0;
				const double Now = World->GetTimeSeconds();
				if (Now - LastDoorWarningSuppressedLogTime > 0.5)
				{
					LastDoorWarningSuppressedLogTime = Now;
					UE_LOG(LogTemp, Display,
				TEXT("CageBirdDoor: MouthWarnSuppressed Player=%s DoorSlot=%d Target=%d DoorState=[%d,%d] DoorBreach=[%.2f,%.2f] Distance2D=%.1f WarningRadius=%.1f."),
				Controller->bIsPlayerA ? TEXT("A") : TEXT("B"), Controller->bIsPlayerA ? 0 : 1, State.MonsterTarget,
				static_cast<int32>(State.DoorState[0]), static_cast<int32>(State.DoorState[1]),
						State.DoorBreachRemaining[0], State.DoorBreachRemaining[1],
						FVector::Dist2D(MonsterLocation, PlayerLocation), WarningRadius);
				}
				return false;
			}
			return true;
		}
	}
	return false;
}

void ACageBirdMonsterAI::SetMonsterCollisionEnabled(bool bEnabled)
{
	if (!HasAuthority())
	{
		return;
	}
	const bool bActorCollisionNeedsUpdate = GetActorEnableCollision() != bEnabled;

	if (Manager)
	{
		if (Manager->State.bMonsterCollision != bEnabled)
		{
			Manager->State.bMonsterCollision = bEnabled;
		}
	}

	if (bActorCollisionNeedsUpdate)
	{
		SetActorEnableCollision(bEnabled);
	}
}

void ACageBirdMonsterAI::StopAndDimShrink()
{
	if (!HasAuthority())
	{
		return;
	}
	OnStopAndDimShrink();
	if (!bStopAudioLatched)
	{
		bStopAudioLatched = true;
		if (Manager)
		{
			Manager->PlayCageBirdSfx(ECageBirdSfx::BossCry, 0.42f, 0.62f);
		}
	}
}

void ACageBirdMonsterAI::PlayVoiceDirectionalShift()
{
	OnVoiceDirectionalShift();
	if (Manager)
	{
		Manager->PlayCageBirdSfx(ECageBirdSfx::BossCry, 0.55f, 1.16f);
	}
}
