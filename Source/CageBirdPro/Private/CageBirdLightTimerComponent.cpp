#include "CageBirdLightTimerComponent.h"

#include "CageBirdGameManager.h"
#include "CageBirdInteractable.h"
#include "CageBirdMonsterAI.h"
#include "CageBirdPlayerController.h"
#include "CoreGlobals.h"
#include "Engine/World.h"
#include "EngineUtils.h"

namespace
{
	/**
	 * 组件头文件没有用于保存 Stage2 超时结算帧的成员。
	 * 这里只保存一次性迟滞状态，不保存计时器或游戏进度；游戏状态仍只读写 Manager->State。
	 */
	struct FCageBirdLightTimerRuntime
	{
		bool bStage2TimeoutPending = false;
		bool bStage2FailureReported = false;
		uint64 TimeoutRequestFrame = 0;
	};

	TMap<TWeakObjectPtr<UCageBirdLightTimerComponent>, FCageBirdLightTimerRuntime> GLightTimerRuntimes;

	FCageBirdLightTimerRuntime& GetLightTimerRuntime(UCageBirdLightTimerComponent* Component)
	{
		const TWeakObjectPtr<UCageBirdLightTimerComponent> Key(Component);
		if (FCageBirdLightTimerRuntime* Existing = GLightTimerRuntimes.Find(Key))
		{
			return *Existing;
		}
		return GLightTimerRuntimes.Add(Key, FCageBirdLightTimerRuntime());
	}

	/**
	 * 通知场景里的怪物目标改变。通过已声明的 SetMonsterTarget 触发 AI 自己的转向/声音，
	 * 没有 AI 实例时仍保证 Manager->State.MonsterTarget 是唯一真相。
	 */
	void SetMonsterTargetThroughAI(ACageBirdGameManager* Manager, int32 NewTarget)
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

		Manager->State.MonsterTarget = NewTarget;
	}

	/**
	 * 两房全绿时目标直接归零。此时不需要“改向叫声”和转身停顿，
	 * AI 会在 TickMonster 中按既有逻辑停住、缩小并熄光。
	 */
	void SetMonsterTargetIdle(ACageBirdGameManager* Manager, int32 NewTarget)
	{
		if (!Manager)
		{
			return;
		}

		Manager->State.MonsterTarget = NewTarget;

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
				Monster->bNeedTurn = false;
				Monster->TurnTimer = 0.0f;
			}
		}
	}
}

void UCageBirdLightTimerComponent::TickTimers(float DeltaTime)
{
	if (!Manager || !GetOwner() || !GetOwner()->HasAuthority())
	{
		return;
	}

	FCageBirdRuntimeState& State = Manager->State;
	const FCageBirdConfig& Config = Manager->Config;
	const float DT = FMath::Max(0.0f, DeltaTime);
	FCageBirdLightTimerRuntime& Runtime = GetLightTimerRuntime(this);

	// 离开 Stage2 或换阶段后，旧的同帧超时迟滞立刻失效。
	if (State.Stage != ECageBirdStage::Stage2_Timer)
	{
		Runtime.bStage2TimeoutPending = false;
		Runtime.bStage2FailureReported = false;
		Runtime.TimeoutRequestFrame = 0;
	}

	// 预输入只存在于 Stage1 的冷却末 0.2 秒；其它阶段不得遗留缓冲。
	if (State.Stage != ECageBirdStage::Stage1_Chase)
	{
		bBufferedSwitch = false;
	}

	// 本组件是唯一每帧推进的计时接口；Stage4 后停表，被吃等待期间不计时。
	if (State.Stage != ECageBirdStage::Stage4_End && !Manager->IsCaughtPending())
	{
		State.TimeUsed += DT;
	}

	// 公共换灯冷却只在 Stage1 / Stage2 推进；被吃锁输入时不偷跑。
	if ((State.Stage == ECageBirdStage::Stage1_Chase || State.Stage == ECageBirdStage::Stage2_Timer)
		&& !State.bFrozen && State.SwitchCooldown > 0.0f)
	{
		State.SwitchCooldown = FMath::Max(0.0f, State.SwitchCooldown - DT);
	}

	if (State.Stage == ECageBirdStage::Stage1_Chase)
	{
		if (State.bFrozen)
		{
			bBufferedSwitch = false;
			return;
		}

		if (bBufferedSwitch && State.SwitchCooldown <= 0.0f)
		{
			bBufferedSwitch = false;
			ExecuteSwitchNow();
		}
		return;
	}

	if (State.Stage == ECageBirdStage::Stage2_Timer)
	{
		// 被吃反馈期间已有 Manager 的捕获锁；这里不推进表，也不重复触发。
		if (State.bFrozen)
		{
			Runtime.bStage2TimeoutPending = false;
			return;
		}

		if (State.RoomALightGreen && State.RoomBLightGreen)
		{
			Runtime.bStage2TimeoutPending = false;
			Runtime.bStage2FailureReported = false;
			return;
		}

		if (State.MainLightTimer > 0.0f)
		{
			Runtime.bStage2TimeoutPending = false;
			Runtime.bStage2FailureReported = false;

			State.MainLightTimer = FMath::Max(0.0f, State.MainLightTimer - DT);
			if (State.MainLightTimer <= 0.0f)
			{
				State.MainLightTimer = 0.0f;

				// 同帧已两房全绿则直接走成功结算，不挂超时。
				if (State.RoomALightGreen && State.RoomBLightGreen)
				{
					return;
				}

				// 同帧保护：不在计时归零的这一帧立刻判死。
				// 若本帧稍后第二房变绿（或新绿房把表加回正数），
				// GreenOneRoomIfRed 会撤销这个待结算标记。
				Runtime.bStage2TimeoutPending = true;
				Runtime.TimeoutRequestFrame = GFrameCounter;
			}
			return;
		}

		if (Runtime.bStage2FailureReported)
		{
			return;
		}

		if (!Runtime.bStage2TimeoutPending)
		{
			// 外部把表直接设为 0 的情况也走同样的“下一帧再结算”。
			Runtime.bStage2TimeoutPending = true;
			Runtime.TimeoutRequestFrame = GFrameCounter;
			return;
		}

		// 同一帧内多个 TickTimers 调用不提前结算；至少等到下一帧。
		if (GFrameCounter <= Runtime.TimeoutRequestFrame)
		{
			return;
		}

		Runtime.bStage2TimeoutPending = false;
		Runtime.bStage2FailureReported = true;
		Manager->OnPlayerCaught();
		return;
	}

	if (State.Stage == ECageBirdStage::Stage3_Line)
	{
		// Step K: A/B 各自 3 枚蓝红六角星完成后停止整个黄红循环。
		if (CageBirdAreAllNailsConnected(State, Config))
		{
			return;
		}

		if (State.bFrozen)
		{
			// 正常黄灯阶段 YellowTimer > 0。若 frozen 且黄灯时间也为 0，
			// 这是被吃锁（OnPlayerCaught 会把 bFrozen 置真）而不是黄灯，不能推进。
			if (State.YellowTimer <= 0.0f)
			{
				return;
			}

			State.YellowTimer = FMath::Max(0.0f, State.YellowTimer - DT);
			if (State.YellowTimer <= 0.0f)
			{
				State.YellowTimer = 0.0f;
				State.bFrozen = false;
				State.bCanDraw = true;
				State.RedTimer = Config.RedDuration;
				Manager->ApplyHallLight(ECageBirdLightColor::Red);
			}
			return;
		}

		State.RedTimer = FMath::Max(0.0f, State.RedTimer - DT);
		if (State.RedTimer > 0.0f)
		{
			return;
		}
		State.RedTimer = 0.0f;

		// 红灯末 0.15 秒宽限：只允许已经按住的那一次长按走完，
		// 不允许在宽限期间新发起钉子长按（bCanDraw=false）。
		if (IsAnyNailHoldInGraceWindow())
		{
			AllowCurrentHoldFinish();
			return;
		}

		// 红灯超时只回到黄灯，绝不走 OnPlayerCaught。
		State.bFrozen = true;
		State.bCanDraw = false;
		State.YellowTimer = Config.YellowDuration;
		State.RedTimer = 0.0f;
		Manager->ApplyHallLight(ECageBirdLightColor::Yellow);
		return;
	}
}

void UCageBirdLightTimerComponent::RequestSwitchLight()
{
	if (!Manager || !GetOwner() || !GetOwner()->HasAuthority())
	{
		return;
	}

	FCageBirdRuntimeState& State = Manager->State;
	const FCageBirdConfig& Config = Manager->Config;

	// 被吃反馈、转场锁期间以及非换灯阶段不接收输入。
	if (State.bFrozen)
	{
		return;
	}

	if (State.Stage == ECageBirdStage::Stage1_Chase)
	{
		if (State.SwitchCooldown <= 0.0f)
		{
			bBufferedSwitch = false;
			ExecuteSwitchNow();
			return;
		}

		if (State.SwitchCooldown <= Config.SwitchBufferWindow)
		{
			// 只登记一次，不提前消耗冷却；TickTimers 在真正归零时执行。
			bBufferedSwitch = true;
			return;
		}

		if (!bBufferedSwitch)
		{
			PlayCooldownPulseAndLowTone(State.SwitchCooldown);
		}
		return;
	}

	if (State.Stage == ECageBirdStage::Stage2_Timer)
	{
		if (State.RoomALightGreen && State.RoomBLightGreen)
		{
			return;
		}

		// 无参入口选择第一个未绿房间；冷却校验、计数和反馈统一在 bool 重载内完成。
		if (!State.RoomALightGreen)
		{
			GreenOneRoomIfRed(true);
		}
		else
		{
			GreenOneRoomIfRed(false);
		}
	}
}

void UCageBirdLightTimerComponent::RequestSwitchLightForRoom(bool bRoomA)
{
	if (!GetOwner() || !GetOwner()->HasAuthority())
	{
		return;
	}
	if (!Manager)
	{
		return;
	}

	const FCageBirdRuntimeState& State = Manager->State;
	if (State.Stage != ECageBirdStage::Stage2_Timer || State.bFrozen)
	{
		return;
	}

	GreenOneRoomIfRed(bRoomA);
}

void UCageBirdLightTimerComponent::ExecuteSwitchNow()
{
	if (!Manager || !GetOwner() || !GetOwner()->HasAuthority())
	{
		return;
	}

	FCageBirdRuntimeState& State = Manager->State;
	if (State.Stage != ECageBirdStage::Stage1_Chase || State.bFrozen)
	{
		return;
	}

	// 只允许在冷却真正归零后执行；缓冲路径在 TickTimers 里已等到归零。
	if (State.SwitchCooldown > 0.0f)
	{
		return;
	}

	bBufferedSwitch = false;

	// 两房互换，且保证始终恰好一间是绿灯房。
	State.RoomALightGreen = !State.RoomALightGreen;
	State.RoomBLightGreen = !State.RoomALightGreen;
	const int32 NewTarget = State.RoomALightGreen ? 1 : 2;

	Manager->ApplyRoomLight(true, State.RoomALightGreen ? ECageBirdLightColor::Green : ECageBirdLightColor::Red);
	Manager->ApplyRoomLight(false, State.RoomBLightGreen ? ECageBirdLightColor::Green : ECageBirdLightColor::Red);

	State.SwitchCooldown = Manager->Config.SwitchCooldown;
	++State.SwitchCount;
	SetMonsterTargetThroughAI(Manager, NewTarget);
	Manager->PlayCageBirdSfx(ECageBirdSfx::Switch, 0.85f, 1.0f);
}

void UCageBirdLightTimerComponent::GreenOneRoomIfRed()
{
	if (!Manager || !GetOwner() || !GetOwner()->HasAuthority())
	{
		return;
	}

	const FCageBirdRuntimeState& State = Manager->State;
	if (State.Stage != ECageBirdStage::Stage2_Timer)
	{
		return;
	}
	if (State.RoomALightGreen && State.RoomBLightGreen)
	{
		return;
	}

	if (!State.RoomALightGreen)
	{
		GreenOneRoomIfRed(true);
	}
	else
	{
		GreenOneRoomIfRed(false);
	}
}

void UCageBirdLightTimerComponent::GreenOneRoomIfRed(bool bRoomA)
{
	if (!Manager || !GetOwner() || !GetOwner()->HasAuthority())
	{
		return;
	}

	FCageBirdRuntimeState& State = Manager->State;
	const FCageBirdConfig& Config = Manager->Config;
	if (State.Stage != ECageBirdStage::Stage2_Timer || State.bFrozen)
	{
		return;
	}

	if (bRoomA)
	{
		if (State.RoomALightGreen)
		{
			return;
		}
	}
	else if (State.RoomBLightGreen)
	{
		return;
	}

	if (State.SwitchCooldown > 0.0f)
	{
		PlayCooldownPulseAndLowTone(State.SwitchCooldown);
		return;
	}

	State.SwitchCooldown = Config.SwitchCooldown;
	++State.SwitchCount;

	if (bRoomA)
	{
		State.RoomALightGreen = true;
	}
	else
	{
		State.RoomBLightGreen = true;
	}

	State.MainLightTimer += Config.Stage2GreenBonus;

	FCageBirdLightTimerRuntime& Runtime = GetLightTimerRuntime(this);
	Runtime.bStage2TimeoutPending = false;
	Runtime.bStage2FailureReported = false;
	Runtime.TimeoutRequestFrame = 0;

	Manager->ApplyRoomLight(bRoomA, ECageBirdLightColor::Green);
	Manager->PlayCageBirdSfx(ECageBirdSfx::Switch, 0.85f, 1.0f);

	if (State.RoomALightGreen && State.RoomBLightGreen)
	{
		// 两房全绿：怪立即停机；停表由 TickTimers 的“两房全绿直接返回”保证。
		SetMonsterTargetIdle(Manager, 0);
		Manager->ApplyHallLight(ECageBirdLightColor::Green);

		// 若拼图板已经 5/5，本次房间变绿就是最后一个条件，立即尝试进入 Stage3。
		Manager->FinishPuzzleBoard();
		return;
	}

	// 第一间房变绿：目标改为该房（1=A，2=B），由 AI 执行转向停顿和改向叫声。
	SetMonsterTargetThroughAI(Manager, bRoomA ? 1 : 2);
}

bool UCageBirdLightTimerComponent::IsAnyNailHoldInGraceWindow() const
{
	if (!Manager || !GetOwner() || !GetOwner()->HasAuthority())
	{
		return false;
	}

	const FCageBirdRuntimeState& State = Manager->State;
	const FCageBirdConfig& Config = Manager->Config;

	if (State.Stage != ECageBirdStage::Stage3_Line || State.bFrozen)
	{
		return false;
	}

	if (FMath::Max(0, Config.NailsTotal) <= 0 || CageBirdAreAllNailsConnected(State, Config))
	{
		return false;
	}

	if (State.RedTimer > Config.RedGraceWindow)
	{
		return false;
	}

	UWorld* World = Manager->GetWorld();
	if (!World)
	{
		return false;
	}

	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		ACageBirdPlayerController* Controller = Cast<ACageBirdPlayerController>(It->Get());
		if (!Controller)
		{
			continue;
		}
		if (Controller->HasActiveServerHold())
		{
			// ServerBeginHold 只为可长按对象设置（Stage3 中就是钉子）。
			return true;
		}
	}

	return false;
}

void UCageBirdLightTimerComponent::AllowCurrentHoldFinish()
{
	if (!Manager || !GetOwner() || !GetOwner()->HasAuthority())
	{
		return;
	}

	FCageBirdRuntimeState& State = Manager->State;
	if (State.Stage != ECageBirdStage::Stage3_Line || CageBirdAreAllNailsConnected(State, Manager->Config))
	{
		return;
	}

	// 必须在红线窗口内且确有正在进行的钉子长按才允许宽限。
	if (!IsAnyNailHoldInGraceWindow())
	{
		return;
	}

	// 保持红灯相位和现有 RedTimer（归零时刻即 0），让已开始的长按能继续累计；
	// bFrozen 保持 false 才能留在红灯分支，而 bCanDraw=false 阻止新发起长按。
	State.bFrozen = false;
	State.bCanDraw = false;
}

void UCageBirdLightTimerComponent::PlayCooldownPulseAndLowTone(float RemainingSeconds)
{
	if (Manager)
	{
		Manager->PlayCageBirdSfx(ECageBirdSfx::Switch, 0.42f, 0.62f);
	}
	OnCooldownPulse(RemainingSeconds);
}

void UCageBirdLightTimerComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	Super::EndPlay(EndPlayReason);
	GLightTimerRuntimes.Remove(TWeakObjectPtr<UCageBirdLightTimerComponent>(this));
}
