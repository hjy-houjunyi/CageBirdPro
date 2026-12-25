#include "CageBirdWhiteboxActors.h"

#include "CageBirdGameManager.h"
#include "CageBirdPlayerController.h"
#include "CageBirdProTypes.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerState.h"
#include "Misc/CommandLine.h"

namespace
{
	const FLinearColor HudInk(0.97f, 0.92f, 0.79f, 1.0f);
	const FLinearColor HudMuted(0.76f, 0.72f, 0.62f, 1.0f);
	const FLinearColor HudDark(0.025f, 0.035f, 0.060f, 0.86f);
	const FLinearColor HudGold(0.98f, 0.70f, 0.26f, 1.0f);
	const FLinearColor HudRoleA(0.24f, 0.68f, 1.0f, 1.0f);
	const FLinearColor HudRoleB(1.0f, 0.54f, 0.18f, 1.0f);
	const FLinearColor HudRed(1.0f, 0.16f, 0.10f, 1.0f);
	const FLinearColor HudGreen(0.20f, 0.94f, 0.43f, 1.0f);
	const FLinearColor HudYellow(1.0f, 0.75f, 0.10f, 1.0f);

	FLinearColor HudWithAlpha(const FLinearColor& Color, float Alpha)
	{
		return FLinearColor(Color.R, Color.G, Color.B, Alpha);
	}

	FLinearColor HudHallColor(ECageBirdStage Stage, bool bFrozen)
	{
		switch (Stage)
		{
		case ECageBirdStage::Stage0_Learn: return FLinearColor(1.0f, 0.82f, 0.62f, 1.0f);
		case ECageBirdStage::Stage1_Chase: return FLinearColor(1.0f, 0.06f, 0.03f, 1.0f);
		case ECageBirdStage::Stage2_Timer: return FLinearColor(0.05f, 1.0f, 0.12f, 1.0f);
		case ECageBirdStage::Stage3_Line: return bFrozen ? FLinearColor(1.0f, 0.72f, 0.04f, 1.0f) : FLinearColor(1.0f, 0.06f, 0.03f, 1.0f);
		default: return FLinearColor(1.0f, 1.0f, 1.0f, 1.0f);
		}
	}

	const TCHAR* HudLightName(bool bIsA, const FLinearColor& Color)
	{
		// The room booleans map directly to green/red; hall also has warm-white/white.
		if (Color.R > 0.9f && Color.G > 0.9f && Color.B > 0.9f) { return TEXT("白"); }
		if (Color.R > 0.85f && Color.G > 0.65f && Color.B < 0.25f) { return TEXT("黄"); }
		if (Color.G > 0.75f && Color.R < 0.45f) { return TEXT("绿"); }
		if (Color.R > 0.85f && Color.G > 0.65f && Color.B > 0.45f) { return TEXT("暖白"); }
		(void)bIsA;
		return TEXT("红");
	}

	const TCHAR* HudTargetName(int32 Target)
	{
		switch (Target)
		{
		case 1: return TEXT("A 房");
		case 2: return TEXT("B 房");
		case 3: return TEXT("大厅");
		default: return TEXT("停住");
		}
	}

	FString HudStageTitle(ECageBirdStage Stage)
	{
		switch (Stage)
		{
		case ECageBirdStage::Stage0_Learn: return FString(TEXT("Stage 0 · 学习"));
		case ECageBirdStage::Stage1_Chase: return FString(TEXT("Stage 1 · 追灯"));
		case ECageBirdStage::Stage2_Timer: return FString(TEXT("Stage 2 · 续时"));
		case ECageBirdStage::Stage3_Line: return FString(TEXT("Stage 3 · 六角星"));
		default: return FString(TEXT("Stage 4 · 通关"));
		}
	}

	FString HudStageGoal(const FCageBirdRuntimeState& State)
	{
		switch (State.Stage)
		{
		case ECageBirdStage::Stage0_Learn:
			return FString(TEXT("目标 · 拾取并上板 2 块拼图"));
		case ECageBirdStage::Stage1_Chase:
			return FString::Printf(TEXT("目标 · 累计 %d/4 块拼图 → 下一阶段"), FMath::Clamp(State.PuzzleCount, 0, 4));
		case ECageBirdStage::Stage2_Timer:
			return FString(TEXT("目标 · 拼图板 5/5 + 两房全绿"));
		case ECageBirdStage::Stage3_Line:
			return FString(TEXT("目标 · A连3蓝 + B连3红 → 六角星后门边确认"));
		default:
			return FString(TEXT("通关！"));
		}
	}
}

void ACageBirdWhiteboxHUD::DrawHUD()
{
	Super::DrawHUD();
	if (!Canvas)
	{
		return;
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	ACageBirdGameManager* Manager = nullptr;
	for (TActorIterator<ACageBirdGameManager> It(World); It; ++It)
	{
		Manager = *It;
		break;
	}
	if (!Manager)
	{
		return;
	}

	ACageBirdPlayerController* Controller = Cast<ACageBirdPlayerController>(GetOwningPlayerController());
	const float W = static_cast<float>(Canvas->SizeX);
	const float H = static_cast<float>(Canvas->SizeY);
	if (W <= 1.0f || H <= 1.0f)
	{
		return;
	}

	const FCageBirdRuntimeState& State = Manager->State;
	const int32 StageValue = static_cast<int32>(State.Stage);
	const double Now = World->GetTimeSeconds();
	UFont* MediumFont = GEngine ? GEngine->GetMediumFont() : nullptr;
	UFont* LargeFont = GEngine ? GEngine->GetLargeFont() : nullptr;
	if (!MediumFont || !LargeFont)
	{
		return;
	}

	const TCHAR* PlayerLetter = Controller && !Controller->bIsPlayerA ? TEXT("B") : TEXT("A");
	const bool bLocalA = Controller ? Controller->bIsPlayerA : true;
	const float S = FMath::Clamp(FMath::Min(W / 1920.0f, H / 1080.0f), 0.45f, 2.0f);
	const float Fs = FMath::Clamp(S * 1.05f, 0.88f, 1.35f);
	const float Small = Fs * 0.78f;
	const float Margin = FMath::Max(10.0f, 16.0f * S);
	const float TopY = FMath::Max(8.0f, 12.0f * S);
	const float Gap = FMath::Max(6.0f, 8.0f * S);

	// ---- Formal UI texture cache: /Game/CageBirdPro/Art/UI/T_UI_* -------------------
	FString MissingUITextures;
	auto LoadUITex = [this, &MissingUITextures](TObjectPtr<UTexture2D>& Cached, const TCHAR* Name) -> UTexture2D*
	{
		if (Cached)
		{
			return Cached;
		}
		const FString Path = FString::Printf(TEXT("/Game/CageBirdPro/Art/UI/%s.%s"), Name, Name);
		Cached = LoadObject<UTexture2D>(nullptr, *Path);
		if (!Cached)
		{
			if (!MissingUITextures.IsEmpty())
			{
				MissingUITextures += TEXT(",");
			}
			MissingUITextures += Name;
		}
		return Cached;
	};

	if (!bUITextureLookupDone)
	{
		bUITextureLookupDone = true;
		LoadUITex(UITexStartIllustration, TEXT("T_UI_Start_Illustration"));
		LoadUITex(UITexRoleA, TEXT("T_UI_Role_A"));
		LoadUITex(UITexRoleB, TEXT("T_UI_Role_B"));
		LoadUITex(UITexLockA, TEXT("T_UI_Lock_A"));
		LoadUITex(UITexLockB, TEXT("T_UI_Lock_B"));
		LoadUITex(UITexDamageDoor, TEXT("T_UI_DamageDoor"));
		LoadUITex(UITexSpacePrompt, TEXT("T_UI_SpacePrompt"));
		LoadUITex(UITexCaughtMouth, TEXT("T_UI_Caught_Mouth"));
		LoadUITex(UITexEndPaperCrane, TEXT("T_UI_End_PaperCrane"));
		const int32 LoadedCount = (UITexStartIllustration ? 1 : 0)
			+ (UITexRoleA ? 1 : 0) + (UITexRoleB ? 1 : 0) + (UITexLockA ? 1 : 0) + (UITexLockB ? 1 : 0)
			+ (UITexDamageDoor ? 1 : 0) + (UITexSpacePrompt ? 1 : 0) + (UITexCaughtMouth ? 1 : 0)
			+ (UITexEndPaperCrane ? 1 : 0);
		if (MissingUITextures.IsEmpty())
		{
			UE_LOG(LogTemp, Display, TEXT("CageBirdWhiteboxHUD: formal UI textures ready=%d/9 path=/Game/CageBirdPro/Art/UI."), LoadedCount);
		}
		else if (!bUIMissingTextureLogged)
		{
			bUIMissingTextureLogged = true;
			UE_LOG(LogTemp, Warning, TEXT("CageBirdWhiteboxHUD: missing formal UI textures (%d/9 ready): %s"), LoadedCount, *MissingUITextures);
		}
	}

	// ---- Step N final ending: user hand-drawn Stage4 sequence (cage -> threads -> comic break) ----
	if (!bEndingTexturesLookupDone)
	{
		bEndingTexturesLookupDone = true;
		EndingCageFrames.Reset(16);
		EndingThreadFrames.Reset(16);
		for (int32 Frame = 1; Frame <= 16; ++Frame)
		{
			const FString CageName = FString::Printf(TEXT("T_EndAnim_Cage_%04d"), Frame);
			const FString CagePath = FString::Printf(TEXT("/Game/CageBirdPro/Art/VFX/EndAnim/%s.%s"), *CageName, *CageName);
			EndingCageFrames.Add(LoadObject<UTexture2D>(nullptr, *CagePath));
			const FString ThreadName = FString::Printf(TEXT("T_EndAnim_Threads_%04d"), Frame);
			const FString ThreadPath = FString::Printf(TEXT("/Game/CageBirdPro/Art/VFX/EndAnim/%s.%s"), *ThreadName, *ThreadName);
			EndingThreadFrames.Add(LoadObject<UTexture2D>(nullptr, *ThreadPath));
		}
		EndingComicBreak = LoadObject<UTexture2D>(nullptr,
			TEXT("/Game/CageBirdPro/Art/VFX/EndAnim/T_EndAnim_ComicBreak.T_EndAnim_ComicBreak"));
		int32 CageReady = 0;
		int32 ThreadReady = 0;
		for (int32 Frame = 0; Frame < EndingCageFrames.Num(); ++Frame)
		{
			if (EndingCageFrames[Frame]) { ++CageReady; }
		}
		for (int32 Frame = 0; Frame < EndingThreadFrames.Num(); ++Frame)
		{
			if (EndingThreadFrames[Frame]) { ++ThreadReady; }
		}
		const int32 ComicReady = EndingComicBreak ? 1 : 0;
		if (CageReady == 16 && ThreadReady == 16 && ComicReady == 1)
		{
			UE_LOG(LogTemp, Display,
				TEXT("CageBirdEndingAnim: textures ready cage=%d/16 threads=%d/16 comic=%d/1 sequence frames=33 source=cage16+threads16+comic1."),
				CageReady, ThreadReady, ComicReady);
		}
		else
		{
			UE_LOG(LogTemp, Warning,
				TEXT("CageBirdEndingAnim: textures missing cage=%d/16 threads=%d/16 comic=%d/1 path=/Game/CageBirdPro/Art/VFX/EndAnim."),
				CageReady, ThreadReady, ComicReady);
		}
	}

	// ---- Small drawing toolkit ------------------------------------------------------
	auto Fill = [this](float X, float Y, float Wi, float He, const FLinearColor& Color)
	{
		DrawRect(Color, X, Y, Wi, He);
	};

	auto DarkPanel = [this, &Fill, Fs](float X, float Y, float Wi, float He, const FLinearColor& Accent, float Alpha = 1.0f)
	{
		Fill(X, Y, Wi, He, HudWithAlpha(HudDark, 0.90f * Alpha));
		Fill(X, Y, Wi, FMath::Max(2.0f, 3.0f * FMath::Min(1.0f, Fs)), HudWithAlpha(Accent, 0.92f * Alpha));
	};

	auto DrawImage = [this](UTexture2D* Tex, float X, float Y, float Wi, float He, float Alpha)
	{
		if (Tex)
		{
			DrawTexture(Tex, X, Y, Wi, He, 0.0f, 0.0f, 1.0f, 1.0f, FLinearColor(1.0f, 1.0f, 1.0f, Alpha),
				BLEND_Translucent, 1.0f, false);
		}
	};

	auto DrawCover = [this, &DrawImage](UTexture2D* Tex, float X, float Y, float Wi, float He, float Alpha)
	{
		if (!Tex || Tex->GetSizeY() <= 0)
		{
			return;
		}
		const float TexAspect = static_cast<float>(Tex->GetSizeX()) / static_cast<float>(Tex->GetSizeY());
		const float BoxAspect = Wi / FMath::Max(1.0f, He);
		float DrawW = Wi;
		float DrawH = He;
		if (BoxAspect > TexAspect)
		{
			DrawH = Wi / TexAspect;
		}
		else
		{
			DrawW = He * TexAspect;
		}
		DrawImage(Tex, X + (Wi - DrawW) * 0.5f, Y + (He - DrawH) * 0.5f, DrawW, DrawH, Alpha);
	};

	auto TextC = [this](const FString& Text, const FLinearColor& Color, float CenterX, float Y, UFont* Font, float Scale, bool bShadow = false)
	{
		float TW = 0.0f;
		float TH = 0.0f;
		GetTextSize(Text, TW, TH, Font, Scale);
		if (bShadow)
		{
			DrawText(Text, FLinearColor(0.0f, 0.0f, 0.0f, 0.72f), CenterX - TW * 0.5f + 2.0f, Y + 2.0f, Font, Scale);
		}
		DrawText(Text, Color, CenterX - TW * 0.5f, Y, Font, Scale);
	};

	auto TextRight = [this](const FString& Text, const FLinearColor& Color, float RightX, float Y, UFont* Font, float Scale)
	{
		float TW = 0.0f;
		float TH = 0.0f;
		GetTextSize(Text, TW, TH, Font, Scale);
		DrawText(Text, Color, RightX - TW, Y, Font, Scale);
	};

	auto DrawArc = [this](FVector2D Center, float Radius, float Fraction, const FLinearColor& Color, float Thickness)
	{
		Fraction = FMath::Clamp(Fraction, 0.0f, 1.0f);
		const int32 Segments = FMath::Max(1, FMath::CeilToInt(48.0f * Fraction));
		if (Fraction <= 0.001f)
		{
			return;
		}
		FVector2D Previous = Center + FVector2D(0.0f, -Radius);
		for (int32 i = 1; i <= Segments; ++i)
		{
			const float Angle = -HALF_PI + (2.0f * PI * Fraction * i) / Segments;
			const FVector2D Next = Center + FVector2D(FMath::Cos(Angle) * Radius, FMath::Sin(Angle) * Radius);
			DrawLine(Previous.X, Previous.Y, Next.X, Next.Y, Color, Thickness);
			Previous = Next;
		}
	};

	auto DrawArcBg = [this](FVector2D Center, float Radius, const FLinearColor& Color, float Thickness)
	{
		const int32 Segments = 40;
		FVector2D Previous = Center + FVector2D(0.0f, -Radius);
		for (int32 i = 1; i <= Segments; ++i)
		{
			const float Angle = -HALF_PI + (2.0f * PI * i) / Segments;
			const FVector2D Next = Center + FVector2D(FMath::Cos(Angle) * Radius, FMath::Sin(Angle) * Radius);
			DrawLine(Previous.X, Previous.Y, Next.X, Next.Y, Color, Thickness);
			Previous = Next;
		}
	};

	// ---- Lobby: waiting / role-select uses the formal illustration ----------------
	int32 NumPlayers = 0;
	if (const AGameStateBase* GameState = World->GetGameState())
	{
		NumPlayers = GameState->PlayerArray.Num();
	}
	const int32 LobbyPhase = Manager->bMatchStarted ? 2 : (NumPlayers >= 2 ? 1 : 0);
	if (LobbyPhase != LastLobbyPhase)
	{
		const TCHAR* PhaseName = LobbyPhase == 0 ? TEXT("Waiting") : (LobbyPhase == 1 ? TEXT("RoleSelect") : TEXT("Playing"));
		UE_LOG(LogTemp, Display, TEXT("CageBirdWhiteboxHUD: lobby screen Player=%s Phase=%s ConnectedPlayers=%d MatchStarted=%s."),
			PlayerLetter, PhaseName, NumPlayers, Manager->bMatchStarted ? TEXT("true") : TEXT("false"));
		LastLobbyPhase = LobbyPhase;
	}

	if (LobbyPhase < 2)
	{
		Fill(0.0f, 0.0f, W, H, FLinearColor(0.01f, 0.02f, 0.03f, 1.0f));
		DrawCover(UITexStartIllustration, 0.0f, 0.0f, W, H, 1.0f);

		const float BandY = H * 0.72f;
		const float BandH = H - BandY;
		Fill(0.0f, BandY, W, BandH, FLinearColor(0.015f, 0.025f, 0.045f, 0.78f));
		Fill(0.0f, BandY, W, FMath::Max(2.0f, 3.0f * S), HudWithAlpha(HudGold, 0.90f));

		const float AvatarH = FMath::Clamp(H * 0.16f, 78.0f, 190.0f);
		const float AvatarTop = BandY + FMath::Max(8.0f, 18.0f * S);
		const float NameY = AvatarTop + AvatarH + FMath::Max(5.0f, 10.0f * S);
		const float CaptionY = NameY + FMath::Max(20.0f, 28.0f * S);
		const float LeftCX = W * 0.29f;
		const float RightCX = W * 0.71f;

		auto DrawLobbyRole = [&](bool bIsRoleA, float CenterX, float Y, float Hgt)
		{
			UTexture2D* RoleTexture = bIsRoleA ? UITexRoleA : UITexRoleB;
			const FLinearColor RoleColor = bIsRoleA ? HudRoleA : HudRoleB;
			const float Aspect = (RoleTexture && RoleTexture->GetSizeY() > 0)
				? static_cast<float>(RoleTexture->GetSizeX()) / static_cast<float>(RoleTexture->GetSizeY()) : 1.1f;
			const float DrawH = Hgt;
			const float DrawW = DrawH * Aspect;
			DrawImage(RoleTexture, CenterX - DrawW * 0.5f, Y, DrawW, DrawH, 1.0f);
			(void)RoleColor;
		};

		if (LobbyPhase == 0)
		{
			// Revision: no waiting word-art / paper banner. Keep the illustration unobstructed;
			// only a compact dark connection-state pill + the A/B role cards remain.
			const FString ConnectionLine = FString::Printf(TEXT("连接状态 %d / 2  ·  Host 等待 Client 加入"), FMath::Clamp(NumPlayers, 0, 2));
			float ConnW = 0.0f;
			float ConnH = 0.0f;
			GetTextSize(ConnectionLine, ConnW, ConnH, MediumFont, Fs * 0.95f);
			const float PillPadX = FMath::Max(10.0f, 18.0f * S);
			const float PillPadY = FMath::Max(4.0f, 8.0f * S);
			const float PillW = ConnW + PillPadX * 2.0f;
			const float PillH = ConnH + PillPadY * 2.0f;
			const float PillX = (W - PillW) * 0.5f;
			const float PillY = H * 0.040f;
			Fill(PillX, PillY, PillW, PillH, FLinearColor(0.015f, 0.030f, 0.055f, 0.62f));
			Fill(PillX, PillY, PillW, FMath::Max(2.0f, 3.0f * S), HudWithAlpha(HudGold, 0.88f));
			TextC(ConnectionLine, FLinearColor(0.98f, 0.96f, 0.88f, 1.0f), W * 0.5f,
				PillY + PillPadY, MediumFont, Fs * 0.95f);
		}
		else
		{
			const float NoteW = FMath::Min(W * 0.78f, 1300.0f * S);
			const float NoteX = (W - NoteW) * 0.5f;
			const float NoteY = H * 0.025f;
			const float NoteH = H * 0.155f;
			Fill(NoteX, NoteY, NoteW, NoteH, FLinearColor(0.020f, 0.032f, 0.060f, 0.66f));
			Fill(NoteX, NoteY, NoteW, FMath::Max(2.0f, 3.0f * S), HudWithAlpha(HudGold, 0.90f));
			TextC(TEXT("两名玩家已就位！"), FLinearColor(1.0f, 0.93f, 0.73f, 1.0f), W * 0.5f,
				H * 0.05f, LargeFont, Fs * 1.35f, true);
			TextC(TEXT("房主按 [1] 选择 玩家A  ·  [2] 选择 玩家B  ·  即将自动开始"), FLinearColor(1.0f, 0.94f, 0.80f, 1.0f),
				W * 0.5f, H * 0.135f, MediumFont, Fs * 0.94f, true);
			if (UITexSpacePrompt && UITexSpacePrompt->GetSizeY() > 0)
			{
				const float SpaceH = FMath::Min(H * 0.18f, 150.0f);
				const float SpaceW = SpaceH * static_cast<float>(UITexSpacePrompt->GetSizeX()) / static_cast<float>(UITexSpacePrompt->GetSizeY());
				DrawImage(UITexSpacePrompt, W * 0.5f - SpaceW * 0.5f, H * 0.19f, SpaceW, SpaceH, 1.0f);
			}
			TextC(TEXT("准备就绪 · 等待开始"), FLinearColor(1.0f, 0.96f, 0.84f, 1.0f), W * 0.5f,
				H * 0.415f, MediumFont, Fs * 1.0f, true);
		}

		if (LobbyPhase == 0)
		{
			DrawLobbyRole(bLocalA, LeftCX, AvatarTop, AvatarH * 0.82f);
			DrawLobbyRole(!bLocalA, RightCX, AvatarTop, AvatarH * 0.82f);
			TextC(FString::Printf(TEXT("玩家 %s · 你"), PlayerLetter), bLocalA ? HudRoleA : HudRoleB,
				bLocalA ? LeftCX : RightCX, NameY, MediumFont, Fs * 1.05f, true);
			TextC(Controller && Controller->HasAuthority() ? TEXT("Host(本地)") : TEXT("Client(本地)"),
				HudInk, bLocalA ? LeftCX : RightCX, CaptionY, MediumFont, Small, true);
			const float OtherCX = bLocalA ? RightCX : LeftCX;
			const TCHAR* OtherLetter = bLocalA ? TEXT("B") : TEXT("A");
			TextC(FString::Printf(TEXT("玩家 %s · 未连接"), OtherLetter),
				bLocalA ? HudRoleB : HudRoleA, OtherCX, NameY, MediumFont, Fs * 1.0f, true);
			TextC(TEXT("单人试玩：按 [F1] 进入单人演示（F1–F4 跳关 / 或启动加 -SoloDemo）"),
				HudGold, W * 0.5f, H - FMath::Max(46.0f, 62.0f * S), MediumFont, Fs * 0.82f, true);
			TextC(TEXT("把同样的窗口启动为 Client 加入 127.0.0.1"), HudMuted, W * 0.5f,
				H - FMath::Max(22.0f, 32.0f * S), MediumFont, Small, true);
		}
		else
		{
			// Both connections are present: show both formal role badges and mark the local role.
			const float RoleDrawH = AvatarH * 0.82f;
			UTexture2D* LocalTexture = bLocalA ? UITexRoleA : UITexRoleB;
			const float LocalAspect = (LocalTexture && LocalTexture->GetSizeY() > 0)
				? static_cast<float>(LocalTexture->GetSizeX()) / static_cast<float>(LocalTexture->GetSizeY()) : 1.1f;
			const float LocalW = RoleDrawH * LocalAspect;
			const float LocalCX = bLocalA ? LeftCX : RightCX;
			Fill(LocalCX - LocalW * 0.5f - 6.0f, AvatarTop - 5.0f, LocalW + 12.0f, RoleDrawH + 10.0f,
				HudWithAlpha(bLocalA ? HudRoleA : HudRoleB, 0.24f));
			DrawLobbyRole(true, LeftCX, AvatarTop, RoleDrawH);
			DrawLobbyRole(false, RightCX, AvatarTop, RoleDrawH);
			TextC(TEXT("玩家 A"), HudRoleA, LeftCX, NameY, MediumFont, Fs * 1.05f, true);
			TextC(TEXT("玩家 B"), HudRoleB, RightCX, NameY, MediumFont, Fs * 1.05f, true);
			TextC(bLocalA ? TEXT("你 · 已连接") : TEXT("队友 · 已连接"), HudInk, LeftCX, CaptionY, MediumFont, Small, true);
			TextC(!bLocalA ? TEXT("你 · 已连接") : TEXT("队友 · 已连接"), HudInk, RightCX, CaptionY, MediumFont, Small, true);
		}
		return;
	}

	// ---- Stage transitions + old HUD logging contract (smoke scripts match these) ----
	if (StageValue != LastStageValue)
	{
		if (LastEndingAnimPhase >= 0 && State.Stage != ECageBirdStage::Stage4_End)
		{
			UE_LOG(LogTemp, Display,
				TEXT("CageBirdEndingAnim: Stopped/Reset Player=%s NewStage=%d; frame index reset (no residual overlay)."),
				PlayerLetter, StageValue);
		}
		LastEndingAnimPhase = -1;
		LastEndingAnimFrameIndex = -1;
		ConnectionOrder.Reset();
		ConnectionOrderA.Reset();
		ConnectionOrderB.Reset();
		bStage3OverlayLogged = false;
		bStage4PounceLogged = false;
		bStage4WinLogged = false;
		if (State.Stage == ECageBirdStage::Stage4_End)
		{
			Stage4StartTime = Now;
		}
		if (State.Stage == ECageBirdStage::Stage3_Line && !bStage3OverlayLogged)
		{
			bStage3OverlayLogged = true;
			UE_LOG(LogTemp, Display,
				TEXT("CageBirdWhiteboxHUD: Stage3 overlay active (six nail highlights, A blue / B red triangles + closure + preview lines + hand red-line placeholder)."));
		}
		LastStageValue = StageValue;
	}

	// ---- Monster target hint (old logging retained; visual uses the new top-right card) ----
	if (State.MonsterTarget != LastMonsterTarget)
	{
		LastMonsterTarget = State.MonsterTarget;
		if (State.Stage == ECageBirdStage::Stage1_Chase || State.Stage == ECageBirdStage::Stage2_Timer)
		{
			MonsterHintUntil = static_cast<float>(Now) + 1.8f;
			FString Hint;
			switch (State.MonsterTarget)
			{
			case 1: Hint = TEXT("怪改向 → A 房（追绿灯）"); break;
			case 2: Hint = TEXT("怪改向 → B 房（追绿灯）"); break;
			case 3: Hint = TEXT("怪改向 → 大厅"); break;
			default: Hint = TEXT("怪停机 · 缩小 / 熄光"); break;
			}
			UE_LOG(LogTemp, Display, TEXT("CageBirdWhiteboxHUD: monster hint Player=%s %s"), PlayerLetter, *Hint);
		}
	}

	const bool bCaughtNow = Manager->IsCaughtPending();

	// ---- Stage4: user hand-drawn ending -> statistics --------------------------------
	// Actual supplied desktop artwork, unmodified: 片段一.gif -> p2.gif -> S4.png.
	// All original frames are shown once as a fast comic flipbook (24fps for each 16-frame
	// GIF, S4 held for 5.00s, then 0.20s fade to stats = ~6.33s total). No keying/recolor/tint/crop.
	// Presentation is on the local HUD from replicated State.Stage (server-triggered).
	// No map mesh, collision, RPC, inventory or gameplay state is changed here.
	if (State.Stage == ECageBirdStage::Stage4_End)
	{
		// Test-only slow capture for PrintWindow screenshots; normal launches are untouched.
		static const bool bEndingSlowCapture = FParse::Param(FCommandLine::Get(), TEXT("CageBirdEndingSlowCapture"));
		const float SinceStage4 = static_cast<float>(Now - Stage4StartTime) / (bEndingSlowCapture ? 4.0f : 1.0f);
		constexpr float EndCageSeconds = 16.0f / 24.0f;
		constexpr float EndThreadSeconds = 16.0f / 24.0f;
		constexpr float EndComicStart = EndCageSeconds + EndThreadSeconds;
		constexpr float EndComicSeconds = 5.00f;
		constexpr float EndAnimTotal = EndComicStart + EndComicSeconds;
		const bool bHasEndingSequence = EndingCageFrames.Num() == 16 && EndingThreadFrames.Num() == 16 && EndingComicBreak;
		const float EndStatsReveal = bHasEndingSequence ? EndAnimTotal : 1.15f;
		const bool bEndingActive = bHasEndingSequence && SinceStage4 < EndAnimTotal + 0.20f;
		const bool bShowEndingStats = SinceStage4 >= EndStatsReveal;

		if (bShowEndingStats)
		{
			DrawCover(UITexEndPaperCrane, 0.0f, 0.0f, W, H, 1.0f);
			if (!bStage4WinLogged)
			{
				bStage4WinLogged = true;
				UE_LOG(LogTemp, Display,
					TEXT("CageBirdWhiteboxHUD: win panel Player=%s TimeUsed=%.1f Caught=%d Switch=%d."),
					PlayerLetter, State.TimeUsed, State.CaughtCount, State.SwitchCount);
			}

			const float PW = FMath::Min(W * 0.66f, 820.0f * S);
			const float PH = H * 0.275f;
			const float PX = (W - PW) * 0.5f;
			const float PY = H * 0.68f;
			Fill(PX, PY, PW, PH, FLinearColor(0.025f, 0.04f, 0.07f, 0.90f));
			Fill(PX, PY, PW, FMath::Max(2.0f, 4.0f * S), HudWithAlpha(HudGold, 0.95f));
			TextC(TEXT("通 关"), FLinearColor(1.0f, 0.88f, 0.46f, 1.0f), W * 0.5f, PY + PH * 0.055f, LargeFont, Fs * 1.42f, true);
			TextC(TEXT("折纸鹤飞走了 · 笼门已开"), FLinearColor(1.0f, 0.72f, 0.42f, 1.0f), W * 0.5f, PY + PH * 0.235f, MediumFont, Fs * 0.86f);

			const FString Labels[3] = { TEXT("用时"), TEXT("被吃"), TEXT("换灯") };
			const FString Values[3] = {
				FString::Printf(TEXT("%.1f 秒"), State.TimeUsed),
				FString::Printf(TEXT("%d 次"), State.CaughtCount),
				FString::Printf(TEXT("%d 次"), State.SwitchCount)
			};
			const FLinearColor ValueColors[3] = { HudRoleA, HudRed, HudRoleB };
			for (int32 i = 0; i < 3; ++i)
			{
				const float CX = PX + PW * (static_cast<float>(i) + 0.5f) / 3.0f;
				TextC(Labels[i], HudMuted, CX, PY + PH * 0.39f, MediumFont, Fs * 0.82f);
				TextC(Values[i], ValueColors[i], CX, PY + PH * 0.535f, LargeFont, Fs * 1.20f);
				if (i > 0)
				{
					Fill(PX + PW * i / 3.0f, PY + PH * 0.42f, 1.5f, PH * 0.30f, FLinearColor(1.0f, 0.86f, 0.62f, 0.28f));
				}
			}
			TextC(TEXT("Stage 4 · 纸鹤已经飞出窗口"), HudMuted, W * 0.5f, PY + PH * 0.795f, MediumFont, Fs * 0.72f);
			TextC(TEXT("按 R/Enter 重新开始 · ESC 退出"), FLinearColor(1.0f, 0.90f, 0.58f, 1.0f),
				W * 0.5f, PY + PH * 0.925f, MediumFont, Fs * 0.84f, true);
		}
		else if (!bHasEndingSequence)
		{
			// Defensive fallback only if the imported ending textures are unavailable.
			if (!bStage4PounceLogged)
			{
				bStage4PounceLogged = true;
				UE_LOG(LogTemp, Display, TEXT("CageBirdWhiteboxHUD: Stage4 pounce placeholder active Player=%s."), PlayerLetter);
			}
			const float Flash = 0.60f + 0.40f * FMath::Sin(static_cast<float>(Now) * 26.0f);
			const float BannerW = W * 0.68f;
			const float BannerX = (W - BannerW) * 0.5f;
			const float BannerY = H * 0.025f;
			Fill(BannerX, BannerY, BannerW, H * 0.155f, FLinearColor(0.02f, 0.02f, 0.045f, 0.68f));
			Fill(BannerX, BannerY, BannerW, FMath::Max(2.0f, 4.0f * S), FLinearColor(1.0f, 0.18f, 0.10f, 0.60f + 0.35f * Flash));
			TextC(TEXT("折纸鹤扑笼 ！！"), FLinearColor(1.0f, 0.20f, 0.12f + 0.2f * Flash, 1.0f),
				W * 0.5f, BannerY + H * 0.020f, LargeFont, Fs * 1.50f, true);
			TextC(TEXT("笼门破碎 · 纸鹤飞走了"), FLinearColor(1.0f, 0.86f, 0.62f, 1.0f),
				W * 0.5f, BannerY + H * 0.085f, MediumFont, Fs * 0.95f, true);
		}

		if (bEndingActive)
		{
			// Play the original artwork at full opacity to the very end, then fade it over
			// the real win panel in the following 0.20s.
			const float EndOverlayAlpha = FMath::Clamp((EndAnimTotal + 0.20f - SinceStage4) / 0.20f, 0.0f, 1.0f);
			const bool bComicPhase = SinceStage4 >= EndComicStart;
			const bool bThreadPhase = SinceStage4 >= EndCageSeconds && !bComicPhase;
			const int32 EndingPhase = bComicPhase ? 2 : (bThreadPhase ? 1 : 0);

			int32 FrameIndex = 0;
			int32 FrameCount = 0;
			if (!bComicPhase)
			{
				const float LocalT = SinceStage4 - (bThreadPhase ? EndCageSeconds : 0.0f);
				const float PerFrame = EndCageSeconds / 16.0f;
				FrameIndex = FMath::Clamp(static_cast<int32>(LocalT / PerFrame), 0, 15);
				FrameCount = 16;
			}
			else
			{
				FrameCount = 1;
				FrameIndex = 0;
			}

			if (EndingPhase != LastEndingAnimPhase || FrameIndex != LastEndingAnimFrameIndex)
			{
				LastEndingAnimPhase = EndingPhase;
				LastEndingAnimFrameIndex = FrameIndex;
				UE_LOG(LogTemp, Display,
					TEXT("CageBirdEndingAnim: Phase=%d Player=%s Role=%s Frame=%02d/%02d SinceStage4=%.3f Overlay=%.2f."),
					EndingPhase, PlayerLetter, bLocalA ? TEXT("A") : TEXT("B"), FrameIndex + 1, FrameCount, SinceStage4, EndOverlayAlpha);
			}

			// Raw user artwork only: no brightness keying, no recolor, no tint panel, no crop.
			// A dark letterbox backing is behind the original 16:9 frame (not over it).
			Fill(0.0f, 0.0f, W, H, FLinearColor(0.012f, 0.015f, 0.022f, EndOverlayAlpha));

			auto DrawEndContain = [this, &DrawImage, W, H](UTexture2D* Texture, float Alpha)
			{
				if (!Texture || Texture->GetSizeX() <= 0 || Texture->GetSizeY() <= 0)
				{
					return;
				}
				const float TexAspect = static_cast<float>(Texture->GetSizeX()) / static_cast<float>(Texture->GetSizeY());
				const float BoxAspect = W / FMath::Max(1.0f, H);
				float DrawW = W;
				float DrawH = H;
				if (TexAspect > BoxAspect)
				{
					DrawW = W;
					DrawH = W / TexAspect;
				}
				else
				{
					DrawH = H;
					DrawW = H * TexAspect;
				}
				DrawImage(Texture, (W - DrawW) * 0.5f, (H - DrawH) * 0.5f, DrawW, DrawH, Alpha);
			};

			if (EndingPhase == 0)
			{
				if (EndingCageFrames.IsValidIndex(FrameIndex)) { DrawEndContain(EndingCageFrames[FrameIndex], EndOverlayAlpha); }
			}
			else if (EndingPhase == 1)
			{
				if (EndingThreadFrames.IsValidIndex(FrameIndex)) { DrawEndContain(EndingThreadFrames[FrameIndex], EndOverlayAlpha); }
			}
			else
			{
				DrawEndContain(EndingComicBreak, EndOverlayAlpha);
			}
		}
		return;
	}


	// =================================================================================
	// Persistent, code-generated HUD (all values read live from Manager.State/Controller)
	// =================================================================================
	const FLinearColor PlayerAccent = bLocalA ? HudRoleA : HudRoleB;
	const float RoleW = FMath::Max(206.0f, 330.0f * S);
	const float RoleH = FMath::Max(58.0f, 96.0f * S);
	// Narrow top-center card: leaves projected Stage3 nail/door-button markers visible.
	const float CenterW = FMath::Min(W * 0.34f, 600.0f * S);
	const float CenterX = (W - CenterW) * 0.5f;
	const float MonsterW = FMath::Max(160.0f, 270.0f * S);
	const float MonsterX = W - Margin - MonsterW;

	// ---- Role card (formal role avatar + local identity) ----
	const float RoleX = Margin;
	Fill(RoleX, TopY, RoleW, RoleH, FLinearColor(0.025f, 0.035f, 0.060f, 0.88f));
	Fill(RoleX, TopY, FMath::Max(3.0f, 5.0f * S), RoleH, PlayerAccent);
	UTexture2D* LocalRoleTexture = bLocalA ? UITexRoleA : UITexRoleB;
	float LocalRoleImageW = 40.0f;
	if (LocalRoleTexture && LocalRoleTexture->GetSizeY() > 0)
	{
		const float AH = RoleH - FMath::Max(8.0f, 12.0f * S);
		LocalRoleImageW = AH * static_cast<float>(LocalRoleTexture->GetSizeX()) / static_cast<float>(LocalRoleTexture->GetSizeY());
		DrawImage(LocalRoleTexture, RoleX + FMath::Max(8.0f, 12.0f * S), TopY + (RoleH - AH) * 0.5f, LocalRoleImageW, AH, 1.0f);
	}
	const float RoleTextX = RoleX + FMath::Max(8.0f, 12.0f * S) + LocalRoleImageW + FMath::Max(6.0f, 10.0f * S);
	DrawText(FString::Printf(TEXT("玩家 %s"), PlayerLetter), PlayerAccent, RoleTextX,
		TopY + FMath::Max(4.0f, 8.0f * S), MediumFont, Fs * 1.04f);
	DrawText(Controller && Controller->HasAuthority() ? TEXT("Host(Server) · 你") : TEXT("Client · 你"), HudInk, RoleTextX,
		TopY + FMath::Max(28.0f, 46.0f * S), MediumFont, Small);

	// ---- Monster target card ----
	Fill(MonsterX, TopY, MonsterW, RoleH, FLinearColor(0.025f, 0.035f, 0.060f, 0.88f));
	const bool bHintFresh = Now < MonsterHintUntil;
	Fill(MonsterX, TopY, MonsterW, FMath::Max(2.0f, 3.0f * S), bHintFresh ? HudYellow : FLinearColor(0.92f, 0.84f, 0.66f, 0.75f));
	DrawText(TEXT("怪物目标"), HudMuted, MonsterX + FMath::Max(8.0f, 10.0f * S), TopY + FMath::Max(4.0f, 7.0f * S), MediumFont, Small);
	DrawText(HudTargetName(State.MonsterTarget), bHintFresh ? HudYellow : HudInk, MonsterX + FMath::Max(8.0f, 10.0f * S),
		TopY + FMath::Max(25.0f, 41.0f * S), MediumFont, Fs * 1.12f);
	TextRight(State.bMonsterVisible ? TEXT("显形") : TEXT("隐藏"), State.bMonsterVisible ? FLinearColor(1.0f, 0.56f, 0.40f, 1.0f) : HudMuted,
		MonsterX + MonsterW - FMath::Max(8.0f, 10.0f * S), TopY + FMath::Max(28.0f, 46.0f * S), MediumFont, Small);

	// ---- Lights + switch cooldown card ----
	const FLinearColor HallColor = HudHallColor(State.Stage, State.bFrozen);
	const FLinearColor RoomAColor = State.RoomALightGreen ? HudGreen : HudRed;
	const FLinearColor RoomBColor = State.RoomBLightGreen ? HudGreen : HudRed;
	const float LightsY = TopY + RoleH + Gap;
	const float LightsW = RoleW;
	const float LightsH = FMath::Max(132.0f, 160.0f * S);
	Fill(RoleX, LightsY, LightsW, LightsH, FLinearColor(0.025f, 0.035f, 0.060f, 0.88f));
	Fill(RoleX, LightsY, LightsW, FMath::Max(2.0f, 3.0f * S), FLinearColor(0.95f, 0.84f, 0.66f, 0.80f));
	const float CardPad = FMath::Max(8.0f, 10.0f * S);
	const float RowStep = FMath::Max(17.0f, 22.0f * S);
	const float RowsY = LightsY + FMath::Max(26.0f, 36.0f * S);
	DrawText(TEXT("灯光状态"), HudInk, RoleX + CardPad, LightsY + FMath::Max(4.0f, 7.0f * S), MediumFont, Fs * 0.86f);
	const TCHAR* LightLabels[3] = { TEXT("大厅"), TEXT("A 房"), TEXT("B 房") };
	const FLinearColor LightColors[3] = { HallColor, RoomAColor, RoomBColor };
	const float ChipLabelW = FMath::Max(32.0f, 38.0f * S);
	const float ChipW = FMath::Max(42.0f, 48.0f * S);
	for (int32 i = 0; i < 3; ++i)
	{
		const float RowY = RowsY + RowStep * i;
		DrawText(LightLabels[i], HudInk, RoleX + CardPad, RowY, MediumFont, Small);
		Fill(RoleX + CardPad + ChipLabelW, RowY + 1.0f, ChipW, RowStep - 3.0f,
			FLinearColor(LightColors[i].R, LightColors[i].G, LightColors[i].B, 0.92f));
		DrawText(HudLightName(i == 1, LightColors[i]), FLinearColor(0.03f, 0.03f, 0.04f, 1.0f),
			RoleX + CardPad + ChipLabelW + 6.0f, RowY + 1.0f, MediumFont, Small);
	}
	const float MonsterLineY = RowsY + RowStep * 3.0f;
	DrawText(FString::Printf(TEXT("怪物 %s → %s"), State.bMonsterVisible ? TEXT("显形") : TEXT("隐藏"), HudTargetName(State.MonsterTarget)),
		HudInk, RoleX + CardPad, MonsterLineY, MediumFont, Small);
	const float CooldownY = MonsterLineY + RowStep;
	DrawText(TEXT("换灯冷却"), HudInk, RoleX + CardPad, CooldownY, MediumFont, Small);
	const bool bCooling = State.SwitchCooldown > 0.01f;
	TextRight(bCooling ? FString::Printf(TEXT("%.1fs"), State.SwitchCooldown) : FString(TEXT("就绪")),
		bCooling ? HudYellow : HudGreen, RoleX + LightsW - CardPad, CooldownY, MediumFont, Small);
	const float CoolBarY = CooldownY + RowStep - 3.0f;
	const float CoolBarW = LightsW - CardPad * 2.0f;
	Fill(RoleX + CardPad, CoolBarY, CoolBarW, FMath::Max(4.0f, 6.0f * S), FLinearColor(0.03f, 0.03f, 0.04f, 0.95f));
	const float CoolFrac = bCooling ? FMath::Clamp(1.0f - State.SwitchCooldown / FMath::Max(0.01f, Manager->Config.SwitchCooldown), 0.0f, 1.0f) : 1.0f;
	Fill(RoleX + CardPad, CoolBarY, CoolBarW * CoolFrac, FMath::Max(4.0f, 6.0f * S), bCooling ? HudYellow : HudGreen);

	// ---- Teammate status strip (bottom-left) ----
	const bool bHasTeammate = NumPlayers >= 2;
	const bool bTeammateA = !bLocalA;
	const TCHAR* TeammateLetter = bTeammateA ? TEXT("A") : TEXT("B");
	const FLinearColor TeammateColor = bTeammateA ? HudRoleA : HudRoleB;
	const float TeamW = FMath::Max(250.0f, 430.0f * S);
	const float TeamH = FMath::Max(42.0f, 68.0f * S);
	const float TeamX = Margin;
	const float TeamY = H - TeamH - FMath::Max(10.0f, 16.0f * S);
	Fill(TeamX, TeamY, TeamW, TeamH, FLinearColor(0.025f, 0.035f, 0.060f, 0.84f));
	Fill(TeamX, TeamY, FMath::Max(2.0f, 4.0f * S), TeamH, bHasTeammate ? TeammateColor : HudWithAlpha(TeammateColor, 0.35f));
	UTexture2D* TeamTexture = bTeammateA ? UITexRoleA : UITexRoleB;
	float TeamImgW = 0.0f;
	if (TeamTexture && TeamTexture->GetSizeY() > 0)
	{
		const float AH = TeamH - FMath::Max(6.0f, 10.0f * S);
		TeamImgW = AH * static_cast<float>(TeamTexture->GetSizeX()) / static_cast<float>(TeamTexture->GetSizeY());
		DrawImage(TeamTexture, TeamX + FMath::Max(6.0f, 8.0f * S), TeamY + (TeamH - AH) * 0.5f, TeamImgW, AH, bHasTeammate ? 1.0f : 0.32f);
	}
	const float TeamTextX = TeamX + FMath::Max(6.0f, 8.0f * S) + TeamImgW + FMath::Max(5.0f, 8.0f * S);
	DrawText(FString::Printf(TEXT("队友 %s"), TeammateLetter), bHasTeammate ? TeammateColor : HudMuted, TeamTextX,
		TeamY + FMath::Max(3.0f, 5.0f * S), MediumFont, Fs * 0.86f);
	FString TeamStatus;
	if (bCaughtNow)
	{
		TeamStatus = TEXT("被吃！0.8s 后回到阶段入口");
	}
	else if (!bHasTeammate)
	{
		TeamStatus = TEXT("未连接（PIE 单人预览）");
	}
	else if (bTeammateA ? State.bCarryingPuzzleA : State.bCarryingPuzzleB)
	{
		TeamStatus = TEXT("携带拼图 · 等待上板");
	}
	else if (State.Stage == ECageBirdStage::Stage3_Line)
	{
		TeamStatus = FString::Printf(TEXT("A蓝 %d/%d · B红 %d/%d"), State.NailsConnectedA, FMath::Max(1, Manager->Config.NailsPerPlayer), State.NailsConnectedB, FMath::Max(1, Manager->Config.NailsPerPlayer));
	}
	else if (State.Stage == ECageBirdStage::Stage4_End)
	{
		TeamStatus = TEXT("已通关");
	}
	else
	{
		TeamStatus = TEXT("空手 · 寻找拼图");
	}
	DrawText(TeamStatus, HudInk, TeamTextX, TeamY + FMath::Max(21.0f, 36.0f * S), MediumFont, Small);

	// ---- Local room lock badge: bottom-left status zone, directly above teammate strip ----
	// Only THIS controller's room image is ever drawn (A->T_UI_Lock_A, B->T_UI_Lock_B).
	// The source PNGs are transparent hand-drawn lettering; use a small, quiet dark strip
	// with a role-colour edge and keep a clear gap above the teammate panel.
	const bool bLockedRooms = (State.Stage == ECageBirdStage::Stage1_Chase || State.Stage == ECageBirdStage::Stage2_Timer)
		&& !State.bRoomExitUnlocked;
	const bool bShowLocalLock = bLockedRooms && !bCaughtNow;
	if (bShowLocalLock)
	{
		UTexture2D* LocalLockTexture = bLocalA ? UITexLockA : UITexLockB;
		const float LockHintH = FMath::Max(24.0f, 31.0f * S);
		const float LockAspect = (LocalLockTexture && LocalLockTexture->GetSizeY() > 0)
			? static_cast<float>(LocalLockTexture->GetSizeX()) / static_cast<float>(LocalLockTexture->GetSizeY())
			: 4.0f;
		const float LockImgW = LockHintH * LockAspect;
		const float LockPadX = FMath::Max(3.0f, 6.0f * S);
		const float LockPadY = FMath::Max(1.5f, 3.0f * S);
		const float BadgeW = LockImgW + LockPadX * 2.0f;
		const float BadgeH = LockHintH + LockPadY * 2.0f;
		const float LockGap = FMath::Max(7.0f, 10.0f * S);
		const float BadgeX = TeamX;
		const float BadgeY = TeamY - LockGap - BadgeH;
		// Thin translucent strip, not an opaque banner. A gets a slightly lighter cool slate so
		// the dark-blue hand lettering stays legible; B's orange lettering sits on dark slate.
		Fill(BadgeX, BadgeY, BadgeW, BadgeH, bLocalA
			? FLinearColor(0.065f, 0.095f, 0.135f, 0.58f)
			: FLinearColor(0.035f, 0.045f, 0.060f, 0.58f));
		Fill(BadgeX, BadgeY, FMath::Max(2.0f, 3.0f * S), BadgeH, HudWithAlpha(PlayerAccent, 0.88f));
		if (LocalLockTexture && LocalLockTexture->GetSizeY() > 0)
		{
			DrawImage(LocalLockTexture, BadgeX + LockPadX + FMath::Max(1.0f, 1.5f * S), BadgeY + LockPadY,
				LockImgW, LockHintH, 0.96f);
		}
		else
		{
			DrawText(bLocalA ? TEXT("A房已上锁") : TEXT("B房已上锁"), PlayerAccent,
				BadgeX + LockPadX, BadgeY + LockPadY, MediumFont, FMath::Max(0.62f, Fs * 0.68f));
		}
	}

	// ---- Top-center stage card: stage goal + puzzle progress -----------------------
	const float CenterH = FMath::Max(84.0f, 100.0f * S);
	Fill(CenterX, TopY, CenterW, CenterH, FLinearColor(0.025f, 0.035f, 0.060f, 0.86f));
	Fill(CenterX, TopY, CenterW, FMath::Max(3.0f, 5.0f * S), HudGold);
	const FString StageTitle = HudStageTitle(State.Stage);
	const FString StageGoal = HudStageGoal(State);
	TextC(StageTitle, FLinearColor(1.0f, 0.92f, 0.73f, 1.0f), CenterX + CenterW * 0.5f,
		TopY + FMath::Max(3.0f, 5.0f * S), LargeFont, FMath::Max(0.80f, Fs * 0.95f));
	TextC(StageGoal, FLinearColor(1.0f, 0.88f, 0.64f, 1.0f), CenterX + CenterW * 0.5f,
		TopY + FMath::Max(24.0f, 30.0f * S), MediumFont, Small);
	const float CenterPad = FMath::Max(8.0f, 14.0f * S);
	const float PuzzleY = TopY + FMath::Max(45.0f, 52.0f * S);
	DrawText(FString::Printf(TEXT("拼图 %d/5"), FMath::Clamp(State.PuzzleCount, 0, 5)), HudInk,
		CenterX + CenterPad, PuzzleY, MediumFont, Small);
	TextRight(FString::Printf(TEXT("已上板 %.0f/5"), FMath::Clamp(State.PuzzleBoardProgress, 0.0f, 5.0f)), HudInk,
		CenterX + CenterW - CenterPad, PuzzleY, MediumFont, Small);
	const float ProgY = TopY + FMath::Max(63.0f, 74.0f * S);
	const float ProgW = CenterW - CenterPad * 2.0f;
	const float ProgH = FMath::Max(5.0f, 8.0f * S);
	Fill(CenterX + CenterPad, ProgY, ProgW, ProgH, FLinearColor(0.02f, 0.02f, 0.03f, 0.96f));
	Fill(CenterX + CenterPad, ProgY, ProgW * FMath::Clamp(State.PuzzleCount / 5.0f, 0.0f, 1.0f), ProgH, HudGold);
	for (int32 Tick = 1; Tick < 5; ++Tick)
	{
		Fill(CenterX + CenterPad + ProgW * Tick / 5.0f - 1.0f, ProgY, 2.0f, ProgH, FLinearColor(0.02f, 0.03f, 0.05f, 0.96f));
	}

	// ---- Row below: Stage2 12s timer / Stage3 yellow-red ring / damage door ----
	// Revision: lock提示 lives in the bottom-left status zone (drawn by the teammate panel).
	float BelowY = TopY + CenterH + Gap;
	const float TimerW = FMath::Max(160.0f, 280.0f * S);
	const float TimerH = FMath::Max(46.0f, 70.0f * S);
	const bool bTimerRow = State.Stage == ECageBirdStage::Stage2_Timer;

	auto DrawStage2Timer = [&](float X, float Y)
	{
		const float TimerValue = FMath::Max(0.0f, State.MainLightTimer);
		const bool bBothGreen = State.RoomALightGreen && State.RoomBLightGreen;
		const FLinearColor TColor = bBothGreen ? HudGreen : (TimerValue <= 3.0f ? HudRed : HudGold);
		Fill(X, Y, TimerW, TimerH, FLinearColor(0.025f, 0.035f, 0.060f, 0.90f));
		Fill(X, Y, TimerW, FMath::Max(2.0f, 3.0f * S), TColor);
		DrawText(TEXT("续时表"), HudMuted, X + FMath::Max(7.0f, 10.0f * S), Y + FMath::Max(3.0f, 5.0f * S), MediumFont, Small);
		TextRight(bBothGreen ? TEXT("两房绿 · 停表") : TEXT("两房绿 +5s"), bBothGreen ? HudGreen : HudMuted,
			X + TimerW - FMath::Max(7.0f, 10.0f * S), Y + FMath::Max(3.0f, 5.0f * S), MediumFont, Small);
		DrawText(FString::Printf(TEXT("%.1fs"), TimerValue), TColor, X + FMath::Max(8.0f, 12.0f * S),
			Y + FMath::Max(19.0f, 27.0f * S), LargeFont, FMath::Max(0.95f, Fs * 1.02f));
		const float BarX = X + FMath::Max(7.0f, 10.0f * S);
		const float BarY = Y + TimerH - FMath::Max(7.0f, 10.0f * S);
		const float BarW = TimerW - FMath::Max(14.0f, 20.0f * S);
		const float BarH = FMath::Max(4.0f, 6.0f * S);
		Fill(BarX, BarY, BarW, BarH, FLinearColor(0.02f, 0.02f, 0.03f, 0.96f));
		const float MaxTimer = FMath::Max(1.0f, Manager->Config.Stage2InitialTimer + Manager->Config.Stage2GreenBonus);
		Fill(BarX, BarY, BarW * FMath::Clamp(TimerValue / MaxTimer, 0.0f, 1.0f), BarH, TColor);
	};

	if (bTimerRow)
	{
		DrawStage2Timer((W - TimerW) * 0.5f, BelowY);
		BelowY += TimerH + Gap;
	}

	// Breaching doors: formal warning prefix art + live red countdown (gone once Broken).
	{
		const float DamageW = FMath::Max(370.0f, 640.0f * S);
		const float DamageH = FMath::Max(54.0f, 84.0f * S);
		int32 VisibleBreaches = 0;
		for (int32 Slot = 0; Slot < 2; ++Slot)
		{
			if (State.DoorState[Slot] != ECageBirdRoomDoorState::Breaching)
			{
				continue;
			}
			const float X = (W - DamageW) * 0.5f;
			const float Y = BelowY + VisibleBreaches * (DamageH + Gap);
			const float Pulse = 0.65f + 0.35f * FMath::Sin(static_cast<float>(Now) * 15.0f);
			Fill(X, Y, DamageW, DamageH, FLinearColor(0.17f, 0.015f, 0.010f, 0.88f));
			Fill(X, Y, DamageW, FMath::Max(2.0f, 4.0f * S), FLinearColor(1.0f, 0.20f, 0.12f, Pulse));
			const float ImageH = FMath::Max(32.0f, DamageH - 16.0f * S);
			if (UITexDamageDoor && UITexDamageDoor->GetSizeY() > 0)
			{
				const float ImageW = ImageH * static_cast<float>(UITexDamageDoor->GetSizeX()) / static_cast<float>(UITexDamageDoor->GetSizeY());
				DrawImage(UITexDamageDoor, X + FMath::Max(6.0f, 10.0f * S), Y + (DamageH - ImageH) * 0.5f, ImageW, ImageH, 1.0f);
			}
			const float TextX = X + FMath::Max(140.0f, 220.0f * S);
			const float Remaining = FMath::Max(0.0f, State.DoorBreachRemaining[Slot]);
			DrawText(FString::Printf(TEXT("%s房 破门！ %.1fs"), Slot == 0 ? TEXT("A") : TEXT("B"), Remaining),
				FLinearColor(1.0f, 0.30f, 0.20f, 1.0f), TextX, Y + FMath::Max(8.0f, 14.0f * S),
				MediumFont, FMath::Max(0.90f, Fs * 1.02f));
			DrawText(TEXT("红灯亮着别靠门 · 换灯 / 离开"), FLinearColor(1.0f, 0.76f, 0.50f, 1.0f), TextX,
				Y + FMath::Max(30.0f, 48.0f * S), MediumFont, Small);
			const float BarX = TextX;
			const float BarW = X + DamageW - FMath::Max(9.0f, 14.0f * S) - BarX;
			const float BarY = Y + DamageH - FMath::Max(8.0f, 12.0f * S);
			const float BarH = FMath::Max(4.0f, 6.0f * S);
			Fill(BarX, BarY, BarW, BarH, FLinearColor(0.02f, 0.02f, 0.03f, 0.95f));
			Fill(BarX, BarY, BarW * FMath::Clamp(Remaining / FMath::Max(0.01f, Manager->Config.DoorBreachSeconds), 0.0f, 1.0f), BarH,
				FLinearColor(1.0f, 0.16f, 0.10f, 1.0f));
			++VisibleBreaches;
		}
		BelowY += VisibleBreaches * (DamageH + Gap);
	}

	// Stage3 yellow/red circular timer lives under the left light card so the top-center
	// projected nail rings / door button / preview lines stay fully visible.
	if (State.Stage == ECageBirdStage::Stage3_Line)
	{
		const float RingR = FMath::Max(20.0f, 32.0f * S);
		const float PanelW = RoleW;
		const float PanelH = FMath::Max(72.0f, 112.0f * S);
		const float PanelX = RoleX;
		const float PanelY = LightsY + LightsH + Gap;
		const bool bYellow = State.bFrozen;
		const FLinearColor RingColor = bYellow ? HudYellow : HudRed;
		Fill(PanelX, PanelY, PanelW, PanelH, FLinearColor(0.025f, 0.035f, 0.060f, 0.90f));
		Fill(PanelX, PanelY, PanelW, FMath::Max(2.0f, 3.0f * S), RingColor);
		const FVector2D RingCenter(PanelX + FMath::Max(8.0f, 12.0f * S) + RingR, PanelY + PanelH * 0.5f);
		DrawArcBg(RingCenter, RingR, FLinearColor(0.22f, 0.22f, 0.25f, 0.95f), FMath::Max(3.0f, 5.0f * S));
		const float RingTimer = bYellow ? State.YellowTimer : State.RedTimer;
		const float RingDenom = bYellow ? Manager->Config.YellowDuration : Manager->Config.RedDuration;
		DrawArc(RingCenter, RingR, RingTimer / FMath::Max(0.01f, RingDenom), RingColor, FMath::Max(3.0f, 5.0f * S));
		TextC(FString::Printf(TEXT("%.1f"), FMath::Max(0.0f, RingTimer)), RingColor, RingCenter.X, RingCenter.Y - FMath::Max(9.0f, 11.0f * S),
			MediumFont, FMath::Max(0.62f, Small * 0.92f));
		const float TextX = RingCenter.X + RingR + FMath::Max(8.0f, 12.0f * S);
		DrawText(bYellow ? TEXT("黄灯 · 先别动") : TEXT("红灯 · 连线"), RingColor, TextX, PanelY + PanelH * 0.07f,
			MediumFont, FMath::Max(0.84f, Fs * 0.93f));
		const int32 HudNailsPerPlayer = FMath::Max(1, Manager->Config.NailsPerPlayer);
		const bool bNailsFull = CageBirdAreAllNailsConnected(State, Manager->Config);
		DrawText(FString::Printf(TEXT("A蓝 %d/%d · B红 %d/%d"), State.NailsConnectedA, HudNailsPerPlayer, State.NailsConnectedB, HudNailsPerPlayer), HudInk,
			TextX, PanelY + PanelH * 0.36f, MediumFont, Small);
		const FString MissingNails = bNailsFull ? FString(TEXT("六角星完成 → 门边按 R / T"))
			: FString::Printf(TEXT("还差 A蓝 %d · B红 %d（按门会被吃）"), FMath::Max(0, HudNailsPerPlayer - State.NailsConnectedA), FMath::Max(0, HudNailsPerPlayer - State.NailsConnectedB));
		DrawText(MissingNails, bNailsFull ? HudInk : HudRed, TextX, PanelY + PanelH * 0.64f, MediumFont, Small);
	}

	// ---- Stage3 six-nail star: A blue triangle + B red triangle, each closes on its 3rd nail ----
if (State.Stage == ECageBirdStage::Stage3_Line)
{
	const int32 HudNailsPerPlayer = FMath::Max(1, Manager->Config.NailsPerPlayer);
	auto SyncNailOrder = [&State](int32 ConnectedCount, TArray<int32>& Order, int32 ExpectedConnectedBy)
	{
		if (ConnectedCount < Order.Num() || ConnectedCount == 0)
		{
			Order.Reset();
		}
		for (int32 NailIndex = 0; NailIndex < State.Nails.Num(); ++NailIndex)
		{
			if (State.Nails[NailIndex].bConnected && State.Nails[NailIndex].ConnectedBy == ExpectedConnectedBy && !Order.Contains(NailIndex))
			{
				Order.Add(NailIndex);
			}
		}
		if (Order.Num() > ConnectedCount)
		{
			Order.SetNum(ConnectedCount);
		}
	};
	SyncNailOrder(State.NailsConnectedA, ConnectionOrderA, 1);
	SyncNailOrder(State.NailsConnectedB, ConnectionOrderB, 2);

	TArray<FVector2D> NailScreens;
	TArray<bool> NailOnScreen;
	NailScreens.SetNum(State.Nails.Num());
	NailOnScreen.Init(false, State.Nails.Num());
	for (TActorIterator<ACageBirdNail> It(World); It; ++It)
	{
		ACageBirdNail* Nail = *It;
		if (!Controller || !Nail || !State.Nails.IsValidIndex(Nail->NailIndex))
		{
			continue;
		}
		FVector2D ScreenLocation;
		if (Controller->ProjectWorldLocationToScreen(Nail->GetActorLocation(), ScreenLocation, true))
		{
			NailScreens[Nail->NailIndex] = ScreenLocation;
			NailOnScreen[Nail->NailIndex] = true;
		}
	}

	const FLinearColor SolidBlue(0.06f, 0.68f, 1.0f, 1.0f);
	const FLinearColor SolidRed(1.0f, 0.12f, 0.05f, 1.0f);
	const FLinearColor PreviewBlue(0.10f, 0.78f, 1.0f, 0.80f);
	const FLinearColor PreviewRed(1.0f, 0.30f, 0.18f, 0.80f);
	auto DrawPreviewEdge = [this](const FVector2D& A, const FVector2D& B, const FLinearColor& Color)
	{
		const FVector2D Delta = B - A;
		const float Length = Delta.Size();
		if (Length < 1.0f) { return; }
		const FVector2D Dir = Delta / Length;
		const FLinearColor HaloColor(Color.R, Color.G, Color.B, 0.22f);
		for (float T = 0.0f; T < Length; T += 23.0f)
		{
			const float E = FMath::Min(T + 14.0f, Length);
			DrawLine(A.X + Dir.X * T, A.Y + Dir.Y * T, A.X + Dir.X * E, A.Y + Dir.Y * E, HaloColor, 8.0f);
			DrawLine(A.X + Dir.X * T, A.Y + Dir.Y * T, A.X + Dir.X * E, A.Y + Dir.Y * E, Color, 2.4f);
		}
	};
	auto DrawSolidEdge = [this](int32 From, int32 To, const TArray<FVector2D>& Screens, const TArray<bool>& OnScreen, const FLinearColor& Color)
	{
		if (Screens.IsValidIndex(From) && Screens.IsValidIndex(To) && OnScreen[From] && OnScreen[To])
		{
			const FVector2D& A = Screens[From];
			const FVector2D& B = Screens[To];
		DrawLine(A.X, A.Y, B.X, B.Y, FLinearColor(Color.R, Color.G, Color.B, 0.16f), 10.0f);
		DrawLine(A.X, A.Y, B.X, B.Y, FLinearColor(Color.R, Color.G, Color.B, 0.36f), 6.0f);
		DrawLine(A.X, A.Y, B.X, B.Y, Color, 3.0f);
		}
	};

	for (int32 NailOwner = 1; NailOwner <= 2; ++NailOwner)
	{
		const bool bBlue = NailOwner == 1;
		const TArray<int32>& Order = bBlue ? ConnectionOrderA : ConnectionOrderB;
		const int32 ConnectedCount = bBlue ? State.NailsConnectedA : State.NailsConnectedB;
		const FLinearColor SolidColor = bBlue ? SolidBlue : SolidRed;
		const FLinearColor PreviewColor = bBlue ? PreviewBlue : PreviewRed;

		// Connected solid chain + automatic closing edge when this player's third nail lands.
		for (int32 OrderIndex = 1; OrderIndex < Order.Num(); ++OrderIndex)
		{
			DrawSolidEdge(Order[OrderIndex - 1], Order[OrderIndex], NailScreens, NailOnScreen, SolidColor);
		}
		if (ConnectedCount >= HudNailsPerPlayer && Order.Num() >= HudNailsPerPlayer && Order[0] != Order.Last())
		{
			DrawSolidEdge(Order.Last(), Order[0], NailScreens, NailOnScreen, SolidColor);
		}

		// Same-colour dashed previews for this player's unfinished triangle.
		if (ConnectedCount < HudNailsPerPlayer)
		{
			if (Order.Num() > 0)
			{
				const int32 From = Order.Last();
				if (NailScreens.IsValidIndex(From) && NailOnScreen[From])
				{
					for (int32 NailIndex = 0; NailIndex < State.Nails.Num(); ++NailIndex)
					{
						if (!State.Nails[NailIndex].bConnected && NailOnScreen[NailIndex] &&
							CageBirdNailIsOwnedByPlayerA(NailIndex) == bBlue)
						{
							DrawPreviewEdge(NailScreens[From], NailScreens[NailIndex], PreviewColor);
						}
					}
				}
			}
			else
			{
				for (int32 I = 0; I < State.Nails.Num(); ++I)
				{
					for (int32 J = I + 1; J < State.Nails.Num(); ++J)
					{
						if (!State.Nails[I].bConnected && !State.Nails[J].bConnected && NailOnScreen[I] && NailOnScreen[J] &&
							CageBirdNailIsOwnedByPlayerA(I) == bBlue && CageBirdNailIsOwnedByPlayerA(J) == bBlue)
						{
							DrawPreviewEdge(NailScreens[I], NailScreens[J], PreviewColor);
						}
					}
				}
			}
		}
	}

	for (int32 NailIndex = 0; NailIndex < State.Nails.Num(); ++NailIndex)
	{
		if (!NailOnScreen[NailIndex])
		{
			continue;
		}
		const bool bConnected = State.Nails[NailIndex].bConnected;
		const bool bOwnerA = CageBirdNailIsOwnedByPlayerA(NailIndex);
		const int32 OwnerConnected = bOwnerA ? State.NailsConnectedA : State.NailsConnectedB;
		const bool bOwnerFull = OwnerConnected >= HudNailsPerPlayer;
		const bool bConnectable = !bConnected && State.bCanDraw && !bOwnerFull;
		const FLinearColor OwnerColor = bOwnerA ? SolidBlue : SolidRed;
		const FLinearColor RingColor = HudWithAlpha(OwnerColor, bConnected ? 1.0f : (bConnectable ? 0.96f : 0.55f));
		const float RingRadius = bConnected ? 14.0f : 20.0f;
		// Layered emissive-style halos: bright core + mid halo + soft outer bloom.
		DrawArcBg(NailScreens[NailIndex], RingRadius + 6.0f, FLinearColor(OwnerColor.R, OwnerColor.G, OwnerColor.B, 0.13f), 8.0f);
		DrawArcBg(NailScreens[NailIndex], RingRadius + 2.0f, FLinearColor(OwnerColor.R, OwnerColor.G, OwnerColor.B, 0.34f), 4.0f);
		DrawArcBg(NailScreens[NailIndex], RingRadius, RingColor, bConnected ? 3.4f : 2.4f);
		DrawRect(RingColor, NailScreens[NailIndex].X - 4.0f, NailScreens[NailIndex].Y - 4.0f, 8.0f, 8.0f);
		const TCHAR* StateLabel = bConnected ? TEXT("已连") : (bOwnerFull ? TEXT("已满") : (bConnectable ? TEXT("可连") : TEXT("未连")));
		const FString Label = FString::Printf(TEXT("钉%d %s · %s"), NailIndex + 1, bOwnerA ? TEXT("A蓝") : TEXT("B红"), StateLabel);
		float NailLabelW = 0.0f;
		float NailLabelH = 0.0f;
		GetTextSize(Label, NailLabelW, NailLabelH, MediumFont, 0.82f);
		const float NailLabelX = NailScreens[NailIndex].X + RingRadius + 17.0f;
		const float NailLabelY = NailScreens[NailIndex].Y - 24.0f;
		Fill(NailLabelX - 3.0f, NailLabelY - 1.0f, NailLabelW + 6.0f, NailLabelH + 3.0f, FLinearColor(0.02f, 0.025f, 0.04f, 0.66f));
		DrawText(Label, RingColor, NailLabelX, NailLabelY, MediumFont, 0.82f);
	}

	FVector2D DoorScreen(0.0f, 0.0f);
	bool bDoorOnScreen = false;
	for (TActorIterator<ACageBirdDoorButton> It(World); It; ++It)
	{
		if (Controller && Controller->ProjectWorldLocationToScreen(It->GetActorLocation(), DoorScreen, true))
		{
			bDoorOnScreen = true;
			break;
		}
	}
	if (bDoorOnScreen)
	{
		const FLinearColor DoorColor(1.0f, 0.9f, 0.55f, 1.0f);
		DrawArcBg(DoorScreen, 14.0f, DoorColor, 2.0f);
		const FString DoorText = FString::Printf(TEXT("门按钮 A蓝 %d/%d · B红 %d/%d"), State.NailsConnectedA, HudNailsPerPlayer, State.NailsConnectedB, HudNailsPerPlayer);
		float DTW = 0.0f;
		float DTH = 0.0f;
		GetTextSize(DoorText, DTW, DTH, MediumFont, 0.78f);
		Fill(DoorScreen.X + 16.0f, DoorScreen.Y - 3.0f, DTW + 10.0f, DTH + 6.0f, FLinearColor(0.02f, 0.03f, 0.05f, 0.76f));
		DrawText(DoorText, DoorColor, DoorScreen.X + 21.0f, DoorScreen.Y, MediumFont, 0.78f);
	}

	// Keep the hand red-line placeholder styled as a small footer chip.
	const float HandW = 138.0f;
	const float HandX = W - HandW - 8.0f;
	const float HandY = H - 42.0f;
	Fill(HandX, HandY, HandW, 36.0f, FLinearColor(0.0f, 0.0f, 0.0f, 0.45f));
	DrawText(TEXT("手背红线"), SolidRed, HandX + 6.0f, HandY + 2.0f, MediumFont, 0.68f);
	DrawLine(HandX + 7.0f, HandY + 29.0f, HandX + 47.0f, HandY + 23.0f, SolidRed, 2.0f);
	DrawLine(HandX + 47.0f, HandY + 23.0f, HandX + 91.0f, HandY + 31.0f, SolidRed, 2.0f);
	DrawLine(HandX + 91.0f, HandY + 31.0f, HandX + 132.0f, HandY + 23.0f, SolidRed, 2.0f);
}
// ---- Bottom prompt + hold bar (only this local controller's interactable prompt) ----
	if (Controller && !Controller->CurrentPromptText.IsEmpty())
	{
		const FString Prompt = Controller->CurrentPromptText;
		float PW = 0.0f;
		float PH = 0.0f;
		GetTextSize(Prompt, PW, PH, MediumFont, Fs);
		const float PanelW = FMath::Min(W - 24.0f, PW + 36.0f);
		const float PanelH = PH + FMath::Max(12.0f, 20.0f * S);
		const float PX = (W - PanelW) * 0.5f;
		const float PY = H - PanelH - FMath::Max(22.0f, 38.0f * S);
		Fill(PX, PY, PanelW, PanelH, FLinearColor(0.02f, 0.03f, 0.055f, 0.82f));
		Fill(PX, PY, PanelW, FMath::Max(2.0f, 3.0f * S), HudWithAlpha(HudGold, 0.95f));
		TextC(Prompt, FLinearColor(1.0f, 0.94f, 0.72f, 1.0f), W * 0.5f, PY + FMath::Max(4.0f, 7.0f * S), MediumFont, Fs);
		if (Controller->CurrentHoldTarget && Cast<ICageBirdInteractable>(Controller->CurrentHoldTarget.Get()))
		{
			if (const ICageBirdInteractable* Holdable = Cast<ICageBirdInteractable>(Controller->CurrentHoldTarget.Get()))
			{
				const float HoldTime = Holdable->GetHoldTime();
				if (HoldTime > 0.0f)
				{
					const float Fraction = FMath::Clamp(Controller->CurrentHoldProgress / HoldTime, 0.0f, 1.0f);
					Fill(PX + 10.0f, PY + PanelH + 4.0f, PanelW - 20.0f, 6.0f, FLinearColor(0.05f, 0.05f, 0.05f, 0.9f));
					Fill(PX + 10.0f, PY + PanelH + 4.0f, (PanelW - 20.0f) * Fraction, 6.0f, FLinearColor(0.95f, 0.2f, 0.1f, 1.0f));
				}
			}
		}
	}

	// ---- Throw hint + charge meter + local prediction dots (unchanged gameplay source) ----
	const bool bThrowCarrying = Controller && !State.bFrozen &&
		(State.Stage == ECageBirdStage::Stage1_Chase || State.Stage == ECageBirdStage::Stage2_Timer) &&
		(Controller->bIsPlayerA ? State.bCarryingPuzzleA : State.bCarryingPuzzleB);
	if (bThrowCarrying)
	{
		const float ChargeW = FMath::Min(W - 24.0f, FMath::Max(300.0f, 440.0f * S));
		const float ChargeH = FMath::Max(42.0f, 52.0f * S);
		const float ChargeX = (W - ChargeW) * 0.5f;
		const float ChargeY = H - FMath::Max(170.0f, 150.0f * S + 22.0f);
		Fill(ChargeX, ChargeY, ChargeW, ChargeH, FLinearColor(0.02f, 0.03f, 0.055f, 0.84f));
		Fill(ChargeX, ChargeY, ChargeW, FMath::Max(2.0f, 3.0f * S), HudGold);
		const float Charge01 = FMath::Clamp(Controller->GetThrowCharge01(), 0.0f, 1.0f);
		const FString ThrowHint = Controller->IsChargingThrow()
			? FString::Printf(TEXT("蓄力投掷 %.0f%% · 松开 G / 鼠标左键"), Charge01 * 100.0f)
			: FString(TEXT("按住 G / 鼠标左键 蓄力投掷"));
		DrawText(ThrowHint, FLinearColor(1.0f, 0.88f, 0.5f, 1.0f), ChargeX + 12.0f, ChargeY + FMath::Max(3.0f, 5.0f * S), MediumFont, Fs * 0.86f);
		const float BarX = ChargeX + 12.0f;
		const float BarY = ChargeY + ChargeH - FMath::Max(14.0f, 19.0f * S);
		const float BarW = ChargeW - 24.0f;
		const float BarH = FMath::Max(6.0f, 10.0f * S);
		Fill(BarX, BarY, BarW, BarH, FLinearColor(0.05f, 0.05f, 0.05f, 0.9f));
		Fill(BarX, BarY, BarW * Charge01, BarH, FLinearColor(0.95f, 0.72f, 0.2f, 1.0f));

		if (Controller->IsChargingThrow() && Controller->GetPawn())
		{
			FRotator Aim = Controller->GetControlRotation();
			Aim.Pitch = FMath::Clamp(Aim.Pitch + Manager->Config.ThrowUpwardAssistDegrees, -89.0f, 89.0f);
			Aim.Roll = 0.0f;
			const float Speed = FMath::Lerp(Manager->Config.ThrowSpeedMin, Manager->Config.ThrowSpeedMax, Charge01);
			const FVector V0 = Aim.Vector() * Speed;
			const FVector Start = Controller->GetPawn()->GetActorTransform().TransformPosition(FVector(45.0f, 0.0f, 20.0f));
			const FVector Gravity(0.0f, 0.0f, -980.0f);
			for (int32 Dot = 1; Dot <= 24; ++Dot)
			{
				const float T = static_cast<float>(Dot) * 0.075f;
				const FVector Predicted = Start + V0 * T + 0.5f * Gravity * T * T;
				FVector2D ScreenPoint;
				if (Controller->ProjectWorldLocationToScreen(Predicted, ScreenPoint, true))
				{
					const float Alpha = FMath::Clamp(1.0f - T / 1.8f, 0.25f, 1.0f);
					DrawRect(FLinearColor(1.0f, 0.86f, 0.32f, Alpha), ScreenPoint.X - 2.5f, ScreenPoint.Y - 2.5f, 5.0f, 5.0f);
				}
			}
		}
	}

	// Final exam: persistent context hint. R stays A's interact key during normal play;
	// restart is accepted only on the win/caught pages (further explained in README.txt).
	if (Manager->bMatchStarted)
	{
		const FString FooterHint = Manager->IsSoloDemoMode()
			? FString(TEXT("单人演示 F1–F4 跳关 · 通关/被吃时按 R/Enter 重新开始 · ESC 退出"))
			: FString(TEXT("通关/被吃时按 R/Enter 重新开始 · ESC 退出"));
		TextC(FooterHint, HudMuted, W * 0.5f, H - FMath::Max(16.0f, 22.0f * S), MediumFont, Small, true);
	}

	// ---- Caught: formal full-screen mouth mask, black bars, short fade around the snapshot return ----
	if (bCaughtNow)
	{
		if (!bCaughtOverlayActive)
		{
			bCaughtOverlayActive = true;
			CaughtOverlayStartTime = Now;
			UE_LOG(LogTemp, Display, TEXT("CageBirdWhiteboxHUD: caught overlay active Player=%s."), PlayerLetter);
		}

		const float FadeDuration = FMath::Max(0.15f, Manager->Config.CaughtFadeDuration);
		const float Elapsed = static_cast<float>(Now - CaughtOverlayStartTime);
		const float FadeIn = FMath::Clamp(Elapsed / 0.06f, 0.0f, 1.0f);
		const float FadeOut = FMath::Clamp((FadeDuration - Elapsed) / 0.14f, 0.0f, 1.0f);
		const float OverlayAlpha = FMath::Min(FadeIn, FadeOut);
		DrawCover(UITexCaughtMouth, 0.0f, 0.0f, W, H, OverlayAlpha);
		Fill(0.0f, 0.0f, W, H, FLinearColor(0.02f, 0.0f, 0.0f, 0.18f * OverlayAlpha));
		const float BarHeight = FMath::Max(22.0f, H * 0.095f);
		Fill(0.0f, 0.0f, W, BarHeight, FLinearColor(0.0f, 0.0f, 0.0f, 0.97f * OverlayAlpha));
		Fill(0.0f, H - BarHeight, W, BarHeight, FLinearColor(0.0f, 0.0f, 0.0f, 0.97f * OverlayAlpha));
		const float CaughtW = FMath::Min(W * 0.62f, 900.0f * S);
		const float CaughtH = FMath::Min(H * 0.26f, 250.0f * S);
		const float CaughtX = (W - CaughtW) * 0.5f;
		const float CaughtY = H * 0.375f;
		Fill(CaughtX, CaughtY, CaughtW, CaughtH, FLinearColor(0.015f, 0.005f, 0.008f, 0.78f * OverlayAlpha));
		Fill(CaughtX, CaughtY, CaughtW, FMath::Max(2.0f, 4.0f * S), FLinearColor(1.0f, 0.16f, 0.10f, 0.90f * OverlayAlpha));
		Fill(CaughtX, CaughtY + CaughtH - FMath::Max(2.0f, 4.0f * S), CaughtW, FMath::Max(2.0f, 4.0f * S),
			FLinearColor(1.0f, 0.16f, 0.10f, 0.55f * OverlayAlpha));
		TextC(TEXT("被 吃 ！"), FLinearColor(1.0f, 0.98f, 0.86f, OverlayAlpha), W * 0.5f, CaughtY + CaughtH * 0.08f,
			LargeFont, Fs * 2.30f, true);
		TextC(TEXT("回到当前阶段入口"), FLinearColor(1.0f, 0.97f, 0.88f, OverlayAlpha), W * 0.5f, CaughtY + CaughtH * 0.49f,
			LargeFont, Fs * 1.28f, true);
		TextC(FString::Printf(TEXT("%.1fs 后回到阶段入口…"), FMath::Max(0.0f, FadeDuration - Elapsed)),
			FLinearColor(1.0f, 0.75f, 0.55f, OverlayAlpha), W * 0.5f, CaughtY + CaughtH * 0.79f, MediumFont, Fs * 0.90f, true);
		TextC(TEXT("按 R/Enter 重新开始 · ESC 退出"), FLinearColor(1.0f, 0.93f, 0.72f, OverlayAlpha),
			W * 0.5f, CaughtY + CaughtH * 0.885f, MediumFont, Fs * 0.84f, true);
	}
	else
	{
		bCaughtOverlayActive = false;
		CaughtOverlayStartTime = 0.0;
	}
}
