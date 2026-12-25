#include "CageBirdWhiteboxActors.h"

#include "CageBirdGameManager.h"
#include "CageBirdLightTimerComponent.h"
#include "CageBirdMonsterAI.h"
#include "CageBirdPlayerController.h"
#include "Camera/CameraComponent.h"
#include "Camera/CameraActor.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/LightComponent.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/EngineTypes.h"
#include "Engine/Engine.h"
#include "Engine/Canvas.h"
#include "Engine/Font.h"
#include "Engine/PointLight.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "Net/UnrealNetwork.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	bool IsPlayerCarryingPuzzle(const ACageBirdGameManager* Manager, bool bPlayerA)
	{
		if (!Manager)
		{
			return false;
		}

		return bPlayerA ? Manager->State.bCarryingPuzzleA : Manager->State.bCarryingPuzzleB;
	}

	UCageBirdLightTimerComponent* FindLightTimerComponent(ACageBirdGameManager* Manager)
	{
		if (!Manager)
		{
			return nullptr;
		}

		UWorld* World = Manager->GetWorld();
		if (!World)
		{
			return nullptr;
		}

		for (TActorIterator<AActor> It(World); It; ++It)
		{
			UCageBirdLightTimerComponent* Timer = It->FindComponentByClass<UCageBirdLightTimerComponent>();
			if (Timer && (!Timer->Manager || Timer->Manager == Manager))
			{
				return Timer;
			}
		}

		return nullptr;
	}

	AActor* FindWhiteboxTaggedActor(UWorld* World, FName Tag)
	{
		if (!World || Tag.IsNone())
		{
			return nullptr;
		}

		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (*It && It->ActorHasTag(Tag))
			{
				return *It;
			}
		}

		return nullptr;
	}

	FLinearColor GetWhiteboxRed()
	{
		return FLinearColor(1.0f, 0.06f, 0.03f);
	}

	FLinearColor GetWhiteboxGreen()
	{
		return FLinearColor(0.05f, 1.0f, 0.12f);
	}

	FLinearColor GetWhiteboxYellow()
	{
		return FLinearColor(1.0f, 0.72f, 0.04f);
	}

	FLinearColor GetWhiteboxWhite()
	{
		return FLinearColor(1.0f, 1.0f, 1.0f);
	}

	FLinearColor GetWhiteboxWarmWhite()
	{
		return FLinearColor(1.0f, 0.82f, 0.62f);
	}
}

ACageBirdWhiteboxMonsterAI::ACageBirdWhiteboxMonsterAI()
{
	PrimaryActorTick.bCanEverTick = false;
	SetReplicateMovement(true);

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	RootComponent = SceneRoot;

	VisualComponent = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Visual"));
	VisualComponent->SetupAttachment(SceneRoot);
	VisualComponent->SetMobility(EComponentMobility::Movable);
	VisualComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	VisualComponent->SetGenerateOverlapEvents(false);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeMesh(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeMesh.Succeeded())
	{
		VisualComponent->SetStaticMesh(CubeMesh.Object);
	}
	VisualComponent->SetRelativeScale3D(FVector(0.5f, 0.5f, 1.0f));
	// Replaced by the rigged paper-crane body below. Keep the old cube object
	// (not deleted, no collision) as a fallback/debug reference only.
	VisualComponent->SetVisibility(false);
	VisualComponent->SetHiddenInGame(true);

	// Phase-2 split-beak Boss in a new asset folder; the old SK_Monster_Boss is
	// preserved untouched as a fallback. The poseable component lets the
	// server/replica pose Jaw directly without adding animation assets.
	// Bounds: 288 x 405 x 198cm with sole at local z=0. 0.45 gives 129.6 x
	// 182.25 x 89.1cm, which fits the 200x220 doorway visually without changing
	// any capture threshold. The actor root is 100cm above the floor, so the
	// default relative z=-100 places the model sole on the floor. Host adjusts
	// this offset when the actor is uniformly scaled during the stop-shrink.
	static ConstructorHelpers::FObjectFinder<USkeletalMesh> BossMeshFinder(
		TEXT("/Game/CageBirdPro/Boss/Monster_Boss_SplitBeak/SK_Monster_Boss_SplitBeak_Runtime.SK_Monster_Boss_SplitBeak_Runtime"));
	static ConstructorHelpers::FObjectFinder<USkeletalMesh> OldBossMeshFinder(
		TEXT("/Game/CageBirdPro/Boss/Monster_Boss/SK_Monster_Boss.SK_Monster_Boss"));
	BossBody = CreateDefaultSubobject<UPoseableMeshComponent>(TEXT("BossBody"));
	BossBody->SetupAttachment(SceneRoot);
	BossBody->SetMobility(EComponentMobility::Movable);
	BossBody->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	BossBody->SetGenerateOverlapEvents(false);
	BossBody->SetCanEverAffectNavigation(false);
	BossBody->SetRelativeLocation(FVector(0.0f, 0.0f, -100.0f));
	BossBody->SetRelativeRotation(FRotator::ZeroRotator);
	BossBody->SetRelativeScale3D(FVector(0.45f));
	if (BossMeshFinder.Succeeded())
	{
		BossBody->SetSkinnedAssetAndUpdate(BossMeshFinder.Object, true);
	}
	else if (OldBossMeshFinder.Succeeded())
	{
		BossBody->SetSkinnedAssetAndUpdate(OldBossMeshFinder.Object, true);
	}
}

void ACageBirdWhiteboxMonsterAI::BeginPlay()
{
	Super::BeginPlay();
	EnsureJawRestCached();
	ApplyMouthOpenPresentation(GetMouthOpen());
}

void ACageBirdWhiteboxMonsterAI::EnsureJawRestCached()
{
	if (bJawRestCached || !BossBody)
	{
		return;
	}
	JawBoneIndex = BossBody->GetBoneIndex(FName(TEXT("Jaw")));
	if (JawBoneIndex == INDEX_NONE)
	{
		if (!bJawMissingLogged)
		{
			bJawMissingLogged = true;
			UE_LOG(LogTemp, Warning,
				TEXT("CageBirdMouth: Boss mesh has no Jaw bone; jaw presentation disabled on %s."), *GetName());
		}
		return;
	}

	CachedJawRestCS = BossBody->GetBoneTransformByName(FName(TEXT("Jaw")), EBoneSpaces::ComponentSpace);
	bJawRestCached = true;
	const USkeletalMesh* SkinnedMesh = Cast<USkeletalMesh>(BossBody->GetSkinnedAsset());
	UE_LOG(LogTemp, Display,
		TEXT("CageBirdMouth: Jaw rest cached Mesh=%s BoneIndex=%d RestCS=Loc(%.3f,%.3f,%.3f) Rot(%.5f,%.5f,%.5f,%.5f) Scale(%.1f,%.1f,%.1f) Hinge=LocalX OpenRange=0..%.1fdeg."),
		SkinnedMesh ? *SkinnedMesh->GetName() : TEXT("none"), JawBoneIndex,
		CachedJawRestCS.GetLocation().X, CachedJawRestCS.GetLocation().Y, CachedJawRestCS.GetLocation().Z,
		CachedJawRestCS.GetRotation().X, CachedJawRestCS.GetRotation().Y, CachedJawRestCS.GetRotation().Z,
		CachedJawRestCS.GetRotation().W, CachedJawRestCS.GetScale3D().X, CachedJawRestCS.GetScale3D().Y,
		CachedJawRestCS.GetScale3D().Z, 20.0f);
}

void ACageBirdWhiteboxMonsterAI::ApplyMouthOpenPresentation(float InOpen)
{
	if (!BossBody)
	{
		return;
	}
	EnsureJawRestCached();
	if (!bJawRestCached)
	{
		return;
	}

	// The imported UE Jaw local X axis is the lower-beak hinge. Negative angle
	// opens downward in UE (the Blender +X angle has mirrored handedness here).
	const float Clamped = FMath::Clamp(InOpen, 0.0f, 1.0f);
	const float AngleDegrees = -20.0f * Clamped;
	const FQuat LocalDelta(FVector::ForwardVector, FMath::DegreesToRadians(AngleDegrees));
	const FTransform NewCS = CachedJawRestCS * FTransform(LocalDelta, FVector::ZeroVector, FVector::OneVector);
	BossBody->SetBoneTransformByName(FName(TEXT("Jaw")), NewCS, EBoneSpaces::ComponentSpace);
	if (Clamped >= 0.9f && LastJawOpenApplied < 0.9f)
	{
		// Known lower-beak tip (same Blender->UE mapping as the split validation).
		const FVector LocalTip = CachedJawRestCS.InverseTransformPosition(FVector(148.157f, -1.506f, 154.085f));
		const FVector NewTip = NewCS.TransformPosition(LocalTip);
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdMouth: Jaw pose OPEN=%.2f Angle=%.1fdeg TipZ %.2f -> %.2f (Drop=%.2fcm, LocalX hinge)."),
			1.0f, AngleDegrees, CachedJawRestCS.TransformPosition(LocalTip).Z, NewTip.Z,
			CachedJawRestCS.TransformPosition(LocalTip).Z - NewTip.Z);
	}
	LastJawOpenApplied = Clamped;
}

ACageBirdWhiteboxBase::ACageBirdWhiteboxBase()
{
	PrimaryActorTick.bCanEverTick = false;
	bReplicates = true;
	bAlwaysRelevant = true;

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	RootComponent = SceneRoot;

	VisualComponent = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Visual"));
	VisualComponent->SetupAttachment(SceneRoot);
	VisualComponent->SetMobility(EComponentMobility::Movable);
	VisualComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	VisualComponent->SetGenerateOverlapEvents(false);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeMesh(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeMesh.Succeeded())
	{
		VisualComponent->SetStaticMesh(CubeMesh.Object);
	}
}

ACageBirdGameManager* ACageBirdWhiteboxBase::ResolveManager() const
{
	if (Manager)
	{
		return Manager;
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}

	for (TActorIterator<ACageBirdGameManager> It(World); It; ++It)
	{
		return *It;
	}

	return nullptr;
}

ACageBirdPlayerController* ACageBirdWhiteboxBase::ResolvePlayerController(bool bPlayerA) const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}

	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		ACageBirdPlayerController* Controller = Cast<ACageBirdPlayerController>(It->Get());
		if (!Controller)
		{
			continue;
		}

		if (Controller->bIsPlayerA == bPlayerA)
		{
			return Controller;
		}
	}

	return nullptr;
}

ACageBirdPuzzleItem::ACageBirdPuzzleItem()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	SetReplicateMovement(true);
	VisualComponent->SetRelativeScale3D(FVector(0.28f));

	ProjectileMotion = CreateDefaultSubobject<UProjectileMovementComponent>(TEXT("ThrowProjectile"));
	ProjectileMotion->SetUpdatedComponent(VisualComponent);
	ProjectileMotion->InitialSpeed = 0.0f;
	ProjectileMotion->MaxSpeed = 0.0f;
	ProjectileMotion->ProjectileGravityScale = 1.0f;
	ProjectileMotion->bRotationFollowsVelocity = false;
	ProjectileMotion->bShouldBounce = false;
	ProjectileMotion->SetAutoActivate(false);
	ProjectileMotion->SetComponentTickEnabled(false);
	ProjectileMotion->OnProjectileStop.AddDynamic(this, &ACageBirdPuzzleItem::HandleProjectileStopped);
}

void ACageBirdPuzzleItem::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ACageBirdPuzzleItem, bCarried);
	DOREPLIFETIME(ACageBirdPuzzleItem, bPlaced);
	DOREPLIFETIME(ACageBirdPuzzleItem, bCarriedByPlayerA);
	DOREPLIFETIME(ACageBirdPuzzleItem, Carrier);
	DOREPLIFETIME(ACageBirdPuzzleItem, bInFlight);
	DOREPLIFETIME(ACageBirdPuzzleItem, ThrowSerial);
}

void ACageBirdPuzzleItem::BeginPlay()
{
	Super::BeginPlay();

	if (!bHasHome)
	{
		HomeLocation = GetActorLocation();
		HomeRotation = GetActorRotation();
		bHasHome = true;
	}
	// Actor movement replication only follows the root component. Make the
	// visual box the root so the server-driven ProjectileMovement transform is
	// actually replicated to remote clients (the map's old SceneRoot remains an
	// unattached, harmless subobject). Keep the existing world transform/scale.
	if (VisualComponent && RootComponent != VisualComponent)
	{
		VisualComponent->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
		SetRootComponent(VisualComponent);
	}
	if (ProjectileMotion)
	{
		ProjectileMotion->SetUpdatedComponent(VisualComponent);
		// Dormant until LaunchThrow on the server. An active ProjectileMovement
		// would keep applying gravity to a resting/carried puzzle and make it
		// fall out of the map. Clients only display the replicated transform.
		ProjectileMotion->SetComponentTickEnabled(false);
	}
}

void ACageBirdPuzzleItem::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	// Server owns bring-back-to-home state correction. Clients display the
	// replicated booleans, attachment and actor transform.
	if (!HasAuthority())
	{
		return;
	}

	ACageBirdGameManager* M = ResolveManager();
	if (!M || !bHasHome || !M->State.PuzzlePlaced.IsValidIndex(PuzzleIndex))
	{
		return;
	}

	const FCageBirdRuntimeState& State = M->State;
	if (State.PuzzlePlaced[PuzzleIndex])
	{
		return;
	}

	// 快照/ResetAll 把逻辑状态改回未放置时，让这个白盒实体回到原位。
	if (bPlaced)
	{
		ResetToHome();
		return;
	}

	if (bInFlight)
	{
		// A snapshot/ResetAll that leaves the throw stages must never strand a
		// projectile outside the board. The manager cancels transients as well;
		// this is the item-side safety net for late state replication/refresh.
		if (State.Stage != ECageBirdStage::Stage1_Chase && State.Stage != ECageBirdStage::Stage2_Timer)
		{
			UE_LOG(LogTemp, Display, TEXT("CageBirdThrow: ReturnHome Index=%d Reason=StageNotThrowable Stage=%d."),
				PuzzleIndex, static_cast<int32>(State.Stage));
			ResetToHome();
			return;
		}
		if (ThrowReturnRemaining > 0.0f)
		{
			ThrowReturnRemaining -= DeltaSeconds;
			if (ThrowReturnRemaining <= 0.0f)
			{
				UE_LOG(LogTemp, Display, TEXT("CageBirdThrow: ReturnHome Index=%d Reason=InvalidLandedDelay."), PuzzleIndex);
				ResetToHome();
			}
			return;
		}
		if (ThrowFlightTimeoutRemaining > 0.0f)
		{
			ThrowFlightTimeoutRemaining -= DeltaSeconds;
			if (ThrowFlightTimeoutRemaining <= 0.0f)
			{
				UE_LOG(LogTemp, Display, TEXT("CageBirdThrow: ReturnHome Index=%d Reason=FlightTimeout."), PuzzleIndex);
				ResetToHome();
			}
		}
		return;
	}

	if (bCarried)
	{
		const bool bStillCarrying = bCarriedByPlayerA ? State.bCarryingPuzzleA : State.bCarryingPuzzleB;
		const bool bStatePicked = State.PuzzlePickedUp.IsValidIndex(PuzzleIndex) && State.PuzzlePickedUp[PuzzleIndex];
		if (!bStillCarrying || !bStatePicked)
		{
			ResetToHome();
		}
	}
}

FString ACageBirdPuzzleItem::GetPromptText(bool bPlayerA) const
{
	const ACageBirdGameManager* M = ResolveManager();
	if (!M)
	{
		return FString();
	}

	const FCageBirdRuntimeState& State = M->State;
	const bool bPickupStage = State.Stage == ECageBirdStage::Stage0_Learn
		|| State.Stage == ECageBirdStage::Stage1_Chase
		|| (State.Stage == ECageBirdStage::Stage2_Timer && M->Config.bNewLockThrowRules);
	if (!bPickupStage)
	{
		return FString();
	}
	if (State.bFrozen || bCarried || bPlaced || bInFlight || !State.PuzzlePlaced.IsValidIndex(PuzzleIndex))
	{
		return FString();
	}
	if (State.PuzzlePlaced[PuzzleIndex] ||
		(State.PuzzlePickedUp.IsValidIndex(PuzzleIndex) && State.PuzzlePickedUp[PuzzleIndex]))
	{
		return FString();
	}
	if (IsPlayerCarryingPuzzle(M, bPlayerA))
	{
		return FString();
	}

	return bPlayerA ? FString(TEXT("[R] 拾取")) : FString(TEXT("[T] 拾取"));
}

void ACageBirdPuzzleItem::Interact(bool bPlayerA)
{
	ACageBirdGameManager* M = ResolveManager();
	if (!M || bCarried || bPlaced || bInFlight)
	{
		return;
	}

	FCageBirdRuntimeState& State = M->State;
	const bool bPickupStage = State.Stage == ECageBirdStage::Stage0_Learn
		|| State.Stage == ECageBirdStage::Stage1_Chase
		|| (State.Stage == ECageBirdStage::Stage2_Timer && M->Config.bNewLockThrowRules);
	if (State.bFrozen || !bPickupStage)
	{
		return;
	}
	if (!State.PuzzlePlaced.IsValidIndex(PuzzleIndex) || State.PuzzlePlaced[PuzzleIndex])
	{
		return;
	}
	if (State.PuzzlePickedUp.IsValidIndex(PuzzleIndex) && State.PuzzlePickedUp[PuzzleIndex])
	{
		return;
	}
	if (IsPlayerCarryingPuzzle(M, bPlayerA))
	{
		return;
	}

	ACageBirdPlayerController* Controller = ResolvePlayerController(bPlayerA);
	APawn* PlayerPawn = Controller ? Controller->GetPawn() : nullptr;
	if (!Controller || !PlayerPawn)
	{
		return;
	}

	bCarried = true;
	bCarriedByPlayerA = bPlayerA;
	Carrier = Controller;

	if (State.PuzzlePickedUp.IsValidIndex(PuzzleIndex))
	{
		State.PuzzlePickedUp[PuzzleIndex] = true;
	}
	if (bPlayerA)
	{
		State.bCarryingPuzzleA = true;
	}
	else
	{
		State.bCarryingPuzzleB = true;
	}
	M->PlayCageBirdSfx(ECageBirdSfx::Pickup, 0.95f, 1.0f);

	AttachToActor(PlayerPawn, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
	SetActorRelativeLocation(PickupRelativeLocation);
	SetActorRelativeRotation(FRotator::ZeroRotator);
	SetActorEnableCollision(false);
	if (VisualComponent)
	{
		VisualComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
}

bool ACageBirdPuzzleItem::IsCarriedByPlayer(bool bPlayerA) const
{
	return bCarried && bCarriedByPlayerA == bPlayerA;
}

void ACageBirdPuzzleItem::PlaceInBoardSlot(const FVector& WorldLocation, const FRotator& WorldRotation)
{
	StopThrowProjectile();
	if (GetAttachParentActor())
	{
		DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
	}

	SetActorLocationAndRotation(WorldLocation, WorldRotation, false, nullptr, ETeleportType::TeleportPhysics);
	SetActorEnableCollision(false);
	if (VisualComponent)
	{
		VisualComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}

	bCarried = false;
	bPlaced = true;
	bInFlight = false;
	bCarriedByPlayerA = false;
	Carrier = nullptr;
}

void ACageBirdPuzzleItem::ResetToHome()
{
	if (!bHasHome)
	{
		return;
	}
	if (ACageBirdGameManager* M = ResolveManager())
	{
		// A throw that lands outside the hall (or times out) must become
		// pickable again: the legacy pickup guard also checks this State flag.
		if (!M->State.PuzzlePlaced.IsValidIndex(PuzzleIndex) || !M->State.PuzzlePlaced[PuzzleIndex])
		{
			if (M->State.PuzzlePickedUp.IsValidIndex(PuzzleIndex))
			{
				M->State.PuzzlePickedUp[PuzzleIndex] = false;
			}
		}
	}

	if (GetAttachParentActor())
	{
		DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
	}

	StopThrowProjectile();
	SetActorLocationAndRotation(HomeLocation, HomeRotation, false, nullptr, ETeleportType::TeleportPhysics);
	SetActorEnableCollision(true);
	if (VisualComponent)
	{
		VisualComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}

	bCarried = false;
	bPlaced = false;
	bInFlight = false;
	bCarriedByPlayerA = false;
	Carrier = nullptr;
}

void ACageBirdPuzzleItem::StopThrowProjectile()
{
	if (ProjectileMotion)
	{
		ProjectileMotion->StopMovementImmediately();
		ProjectileMotion->Velocity = FVector::ZeroVector;
		ProjectileMotion->SetComponentTickEnabled(false);
		if (ProjectileMotion->IsActive())
		{
			ProjectileMotion->Deactivate();
		}
	}
	ThrowReturnRemaining = 0.0f;
	ThrowFlightTimeoutRemaining = 0.0f;
	bInFlight = false;
}

void ACageBirdPuzzleItem::LaunchThrow(bool bByPlayerA, const FVector& InitialVelocity, int32 NewThrowSerial)
{
	ACageBirdGameManager* M = ResolveManager();
	if (!HasAuthority() || !M)
	{
		return;
	}
	if (GetAttachParentActor())
	{
		DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
	}
	bCarried = false;
	bPlaced = false;
	bCarriedByPlayerA = bByPlayerA;
	Carrier = nullptr;
	bInFlight = true;
	ThrowSerial = NewThrowSerial;
	ThrowReturnRemaining = 0.0f;
	ThrowFlightTimeoutRemaining = FMath::Max(0.1f, M->Config.ThrowFlightTimeoutSeconds);

	SetActorEnableCollision(true);
	if (VisualComponent)
	{
		// Block world geometry for the projectile sweep, but never block the
		// two player capsules (so a throw cannot stop on its thrower).
		VisualComponent->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		VisualComponent->SetCollisionObjectType(ECC_WorldDynamic);
		VisualComponent->SetCollisionResponseToAllChannels(ECR_Block);
		VisualComponent->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
		VisualComponent->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
		VisualComponent->SetGenerateOverlapEvents(false);
	}
	if (ProjectileMotion)
	{
		ProjectileMotion->SetUpdatedComponent(VisualComponent);
		ProjectileMotion->SetComponentTickEnabled(true);
		if (!ProjectileMotion->IsActive())
		{
			ProjectileMotion->Activate(true);
		}
		ProjectileMotion->Velocity = InitialVelocity;
	}
}

void ACageBirdPuzzleItem::BeginThrowReturnCountdown(float DelaySeconds)
{
	if (!HasAuthority() || !bInFlight)
	{
		return;
	}
	ThrowFlightTimeoutRemaining = 0.0f;
	ThrowReturnRemaining = FMath::Max(0.0f, DelaySeconds);
	if (ProjectileMotion)
	{
		ProjectileMotion->StopMovementImmediately();
		ProjectileMotion->Velocity = FVector::ZeroVector;
		ProjectileMotion->SetComponentTickEnabled(false);
		if (ProjectileMotion->IsActive())
		{
			ProjectileMotion->Deactivate();
		}
	}
}

void ACageBirdPuzzleItem::AbortThrowToHome()
{
	if (!HasAuthority() || !bInFlight)
	{
		return;
	}
	UE_LOG(LogTemp, Display, TEXT("CageBirdThrow: ReturnHome Index=%d Reason=ResetOrSnapshot."), PuzzleIndex);
	ResetToHome();
}

void ACageBirdPuzzleItem::HandleProjectileStopped(const FHitResult& ImpactResult)
{
	if (!HasAuthority() || !bInFlight)
	{
		return;
	}
	ACageBirdGameManager* M = ResolveManager();
	if (M)
	{
		M->OnThrownPuzzleStopped(this);
	}
	else
	{
		BeginThrowReturnCountdown(2.0f);
	}
}

ACageBirdPuzzleBoard::ACageBirdPuzzleBoard()
{
	VisualComponent->SetRelativeScale3D(FVector(3.4f, 0.18f, 0.9f));
}

FString ACageBirdPuzzleBoard::GetPromptText(bool bPlayerA) const
{
	const ACageBirdGameManager* M = ResolveManager();
	if (!M)
	{
		return FString();
	}

	const FCageBirdRuntimeState& State = M->State;
	if (State.Stage == ECageBirdStage::Stage0_Learn || State.Stage == ECageBirdStage::Stage1_Chase)
	{
		if (State.bFrozen || !IsPlayerCarryingPuzzle(M, bPlayerA))
		{
			return FString();
		}
		return bPlayerA ? FString(TEXT("[R] 放入")) : FString(TEXT("[T] 放入"));
	}

	if (State.Stage == ECageBirdStage::Stage2_Timer)
	{
		if (M->Config.bNewLockThrowRules || State.bFrozen || State.PuzzleBoardProgress >= 5.0f)
		{
			return FString();
		}
		return bPlayerA ? FString(TEXT("长按 [R] 填格")) : FString(TEXT("长按 [T] 填格"));
	}

	return FString();
}

float ACageBirdPuzzleBoard::GetHoldTime() const
{
	const ACageBirdGameManager* M = ResolveManager();
	if (!M || M->Config.bNewLockThrowRules
		|| M->State.Stage != ECageBirdStage::Stage2_Timer || M->State.PuzzleBoardProgress >= 5.0f)
	{
		return 0.0f;
	}

	return FMath::Max(0.0f, M->Config.PuzzleBoardHoldTime);
}

void ACageBirdPuzzleBoard::Interact(bool bPlayerA)
{
	ACageBirdGameManager* M = ResolveManager();
	if (!M)
	{
		return;
	}

	FCageBirdRuntimeState& State = M->State;
	// Stage2 的拼图板格由长按 CompleteHold 推进；IsInteract 开始只负责把长按目标交给控制器。
	if (State.Stage != ECageBirdStage::Stage0_Learn && State.Stage != ECageBirdStage::Stage1_Chase)
	{
		return;
	}
	if (State.bFrozen || !IsPlayerCarryingPuzzle(M, bPlayerA))
	{
		return;
	}

	ACageBirdPuzzleItem* Item = FindCarriedPuzzle(bPlayerA);
	if (!Item || !State.PuzzlePlaced.IsValidIndex(Item->PuzzleIndex))
	{
		return;
	}

	const int32 SlotIndex = FMath::Clamp(State.PuzzleCount, 0, 4);
	const FVector SlotLocation = GetSlotWorldLocation(SlotIndex);
	const FRotator SlotRotation = GetActorRotation();

	Item->PlaceInBoardSlot(SlotLocation, SlotRotation);
	M->AddPuzzle(Item->PuzzleIndex);
	M->PlayCageBirdSfx(ECageBirdSfx::Deliver, 0.85f, 1.0f);

	if (bPlayerA)
	{
		M->State.bCarryingPuzzleA = false;
	}
	else
	{
		M->State.bCarryingPuzzleB = false;
	}
}

void ACageBirdPuzzleBoard::CompleteHold(bool bPlayerA)
{
	ACageBirdGameManager* M = ResolveManager();
	if (!M)
	{
		return;
	}

	FCageBirdRuntimeState& State = M->State;
	if (M->Config.bNewLockThrowRules
		|| State.Stage != ECageBirdStage::Stage2_Timer || State.bFrozen || State.PuzzleBoardProgress >= 5.0f)
	{
		return;
	}

	State.PuzzleBoardProgress = FMath::Min(5.0f, State.PuzzleBoardProgress + 1.0f);
	if (State.PuzzleBoardProgress >= 5.0f)
	{
		M->FinishPuzzleBoard();
	}
}

ACageBirdPuzzleItem* ACageBirdPuzzleBoard::FindCarriedPuzzle(bool bPlayerA) const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}

	for (TActorIterator<ACageBirdPuzzleItem> It(World); It; ++It)
	{
		ACageBirdPuzzleItem* Item = *It;
		if (Item && Item->IsCarriedByPlayer(bPlayerA))
		{
			return Item;
		}
	}

	return nullptr;
}

FVector ACageBirdPuzzleBoard::GetSlotWorldLocation(int32 SlotIndex) const
{
	const FVector LocalOffset(
		(static_cast<float>(SlotIndex) - 2.0f) * SlotSpacing,
		SlotSurfaceOffset,
		SlotHeightOffset);
	return GetActorTransform().TransformPosition(LocalOffset);
}

ACageBirdRoomSwitch::ACageBirdRoomSwitch()
{
	VisualComponent->SetRelativeScale3D(FVector(0.12f, 0.12f, 0.28f));
}

FString ACageBirdRoomSwitch::GetPromptText(bool bPlayerA) const
{
	const ACageBirdGameManager* M = ResolveManager();
	if (!M)
	{
		return FString();
	}

	const FCageBirdRuntimeState& State = M->State;
	if (State.bFrozen)
	{
		return FString();
	}

	if (State.Stage == ECageBirdStage::Stage1_Chase)
	{
		return bPlayerA ? FString(TEXT("[R] 换灯")) : FString(TEXT("[T] 换灯"));
	}

	if (State.Stage == ECageBirdStage::Stage2_Timer)
	{
		const bool bRoomAlreadyGreen = RoomIsA ? State.RoomALightGreen : State.RoomBLightGreen;
		if (bRoomAlreadyGreen)
		{
			return FString();
		}

		const TCHAR* RoomName = RoomIsA ? TEXT("A房") : TEXT("B房");
		return bPlayerA
			? FString::Printf(TEXT("[R] 点亮 %s"), RoomName)
			: FString::Printf(TEXT("[T] 点亮 %s"), RoomName);
	}

	return FString();
}

void ACageBirdRoomSwitch::Interact(bool bPlayerA)
{
	ACageBirdGameManager* M = ResolveManager();
	if (!M)
	{
		return;
	}

	UCageBirdLightTimerComponent* Timer = FindLightTimerComponent(M);
	if (!Timer)
	{
		UE_LOG(LogTemp, Warning, TEXT("CageBirdRoomSwitch: no UCageBirdLightTimerComponent found in world."));
		return;
	}

	if (!Timer->Manager)
	{
		Timer->Manager = M;
	}

	if (M->State.Stage == ECageBirdStage::Stage1_Chase)
	{
		Timer->RequestSwitchLight();
	}
	else if (M->State.Stage == ECageBirdStage::Stage2_Timer)
	{
		Timer->RequestSwitchLightForRoom(RoomIsA);
	}
}

ACageBirdNail::ACageBirdNail()
{
	VisualComponent->SetRelativeScale3D(FVector(0.18f, 0.18f, 0.55f));
}

FString ACageBirdNail::GetPromptText(bool bPlayerA) const
{
	const ACageBirdGameManager* M = ResolveManager();
	if (!M)
	{
		return FString();
	}

	const FCageBirdRuntimeState& State = M->State;
	const int32 NailTotal = FMath::Max(0, M->Config.NailsTotal);
	const int32 PerPlayer = FMath::Max(0, M->Config.NailsPerPlayer);
	if (State.Stage != ECageBirdStage::Stage3_Line || State.bFrozen)
	{
		return FString();
	}
	if (CageBirdNailIsOwnedByPlayerA(NailIndex) != bPlayerA)
	{
		return FString(TEXT("这是队友的钉子"));
	}
	if (!State.bCanDraw)
	{
		return FString();
	}
	if (NailTotal <= 0 || NailIndex < 0 || NailIndex >= NailTotal ||
		!State.Nails.IsValidIndex(NailIndex) || State.Nails[NailIndex].bConnected ||
		(bPlayerA ? State.NailsConnectedA : State.NailsConnectedB) >= PerPlayer ||
		State.NailsConnected >= NailTotal)
	{
		return FString();
	}

	return bPlayerA ? FString(TEXT("长按 [R] 连接蓝线")) : FString(TEXT("长按 [T] 连接红线"));
}

float ACageBirdNail::GetHoldTime() const
{
	const ACageBirdGameManager* M = ResolveManager();
	return M ? FMath::Max(0.0f, M->Config.NailHoldTime) : 0.0f;
}

void ACageBirdNail::Interact(bool bPlayerA)
{
	// 钉子使用长按完成交互：按下只由 PlayerController 开始蓄力，CompleteHold 才结算。
}

void ACageBirdNail::CompleteHold(bool bPlayerA)
{
	ACageBirdGameManager* M = ResolveManager();
	if (M)
	{
		M->OnNailConnected(NailIndex, bPlayerA);
	}
}

ACageBirdDoorButton::ACageBirdDoorButton()
{
	VisualComponent->SetRelativeScale3D(FVector(0.24f, 0.10f, 0.24f));
}

FString ACageBirdDoorButton::GetPromptText(bool bPlayerA) const
{
	const ACageBirdGameManager* M = ResolveManager();
	if (!M)
	{
		return FString();
	}

	const FCageBirdRuntimeState& State = M->State;
	if (State.Stage != ECageBirdStage::Stage3_Line || State.bFrozen)
	{
		return FString();
	}

	const int32 PerPlayer = FMath::Max(0, M->Config.NailsPerPlayer);
	const FString Progress = FString::Printf(TEXT("门按钮 A蓝 %d/%d · B红 %d/%d"),
		State.NailsConnectedA, PerPlayer, State.NailsConnectedB, PerPlayer);
	return bPlayerA
		? FString::Printf(TEXT("%s  [R] 确认"), *Progress)
		: FString::Printf(TEXT("%s  [T] 确认"), *Progress);
}

void ACageBirdDoorButton::Interact(bool bPlayerA)
{
	ACageBirdGameManager* M = ResolveManager();
	if (M)
	{
		M->OnDoorConfirmPressed();
	}
}

ACageBirdRoomDoor::ACageBirdRoomDoor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;

	BlockingBox = CreateDefaultSubobject<UBoxComponent>(TEXT("BlockingBox"));
	RootComponent = BlockingBox;
	BlockingBox->SetMobility(EComponentMobility::Movable);
	// RoomA default: 30 x 180 x 200, centered on (-3800,2500,210) when placed.
	// RoomB instance overrides this to 30 x 450 x 200 centered on the stair-top entry.
	BlockingBox->SetBoxExtent(FVector(15.0f, 90.0f, 100.0f));
	BlockingBox->SetCollisionObjectType(ECC_WorldStatic);
	// Default idle state: collision OFF. Tick enables QueryOnly collision only
	// when Config.bNewLockThrowRules is true and the door is not Broken. Only
	// Pawn can ever be blocked; thrown puzzles (WorldDynamic/PhysicsBody) are
	// ignored by the response table.
	BlockingBox->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	BlockingBox->SetCollisionResponseToAllChannels(ECR_Ignore);
	BlockingBox->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
	BlockingBox->SetGenerateOverlapEvents(false);
	BlockingBox->SetCanEverAffectNavigation(false);
	BlockingBox->SetHiddenInGame(true);
	BlockingBox->SetVisibility(false);
}

void ACageBirdRoomDoor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	UWorld* World = GetWorld();
	if (!World || !BlockingBox)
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

	const int32 Slot = GetDoorSlot();
	DoorState = Manager->State.DoorState[Slot];
	DoorBreachRemaining = Manager->State.DoorBreachRemaining[Slot];

	const bool bRuleEnabled = Manager->Config.bNewLockThrowRules;
	const bool bRoomLocked = !Manager->State.bRoomExitUnlocked;
	const bool bShouldBlock = bRuleEnabled && bRoomLocked && DoorState != ECageBirdRoomDoorState::Broken;
	const bool bBlockingNow = BlockingBox->GetCollisionEnabled() != ECollisionEnabled::NoCollision;
	if (bBlockingNow == bShouldBlock)
	{
		return;
	}

	if (bShouldBlock)
	{
		BlockingBox->SetCollisionResponseToAllChannels(ECR_Ignore);
		BlockingBox->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
		BlockingBox->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	}
	else
	{
		BlockingBox->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}

	const FVector Extent = BlockingBox->GetUnscaledBoxExtent();
	UE_LOG(LogTemp, Display,
		TEXT("CageBirdDoor: Collision=%s Slot=%d bRoomA=%d Feature=%d RoomExitUnlocked=%d DoorState=%d DoorBreach=[%.2f,%.2f] Extent=(%.1f,%.1f,%.1f) RespPawn=%d RespWorldDynamic=%d RespPhysicsBody=%d."),
		bShouldBlock ? TEXT("Enabled(QueryOnly)") : TEXT("Disabled"),
		Slot, bRoomA ? 1 : 0, bRuleEnabled ? 1 : 0, bRoomLocked ? 0 : 1, static_cast<int32>(DoorState),
		Manager->State.DoorBreachRemaining[0], Manager->State.DoorBreachRemaining[1],
		Extent.X, Extent.Y, Extent.Z,
		static_cast<int32>(BlockingBox->GetCollisionResponseToChannel(ECC_Pawn)),
		static_cast<int32>(BlockingBox->GetCollisionResponseToChannel(ECC_WorldDynamic)),
		static_cast<int32>(BlockingBox->GetCollisionResponseToChannel(ECC_PhysicsBody)));
}

ACageBirdHallReceiveZone::ACageBirdHallReceiveZone()
{
	PrimaryActorTick.bCanEverTick = false;

	ReceiveBox = CreateDefaultSubobject<UBoxComponent>(TEXT("ReceiveBox"));
	RootComponent = ReceiveBox;
	ReceiveBox->SetMobility(EComponentMobility::Movable);
	// Default: full hall floor span x[-3800,-2890], y[2200,3200], above-floor z[20,320].
	ReceiveBox->SetBoxExtent(FVector(455.0f, 500.0f, 150.0f));
	ReceiveBox->SetCollisionObjectType(ECC_WorldDynamic);
	// Step A inert: NoCollision + no overlap events, no BeginPlay/Tick/counting.
	ReceiveBox->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ReceiveBox->SetCollisionResponseToAllChannels(ECR_Ignore);
	ReceiveBox->SetGenerateOverlapEvents(false);
	ReceiveBox->SetCanEverAffectNavigation(false);
	ReceiveBox->SetHiddenInGame(true);
	ReceiveBox->SetVisibility(false);
}

ACageBirdWhiteboxRuntimeHost::ACageBirdWhiteboxRuntimeHost()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	bReplicates = true;
	bAlwaysRelevant = true;

	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	RootComponent = Root;
	LightTimer = CreateDefaultSubobject<UCageBirdLightTimerComponent>(TEXT("LightTimer"));
}

void ACageBirdWhiteboxRuntimeHost::BeginPlay()
{
	Super::BeginPlay();

	if (!Manager)
	{
		UWorld* World = GetWorld();
		if (World)
		{
			for (TActorIterator<ACageBirdGameManager> It(World); It; ++It)
			{
				Manager = *It;
				break;
			}
		}
	}

	if (LightTimer)
	{
		LightTimer->Manager = Manager;
	}
}

void ACageBirdWhiteboxRuntimeHost::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!Manager)
	{
		return;
	}

	UpdateWhiteboxViewTargets();
	UpdateWhiteboxFeedback(DeltaSeconds);

	if (HasAuthority())
	{
		if (LightTimer && bDriveTimerTick)
		{
			LightTimer->TickTimers(DeltaSeconds);
		}

		if (bDriveMonsterTick)
		{
			UWorld* World = GetWorld();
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
					Monster->TickMonster(DeltaSeconds);
				}
			}
		}
	}

	if (LogWhiteboxPositions)
	{
		PositionLogAccumulator += FMath::Max(0.0f, DeltaSeconds);
		if (PositionLogAccumulator >= FMath::Max(0.1f, PositionLogInterval))
		{
			PositionLogAccumulator = 0.0f;

			UWorld* LogWorld = GetWorld();
			ACageBirdPlayerController* PlayerA = nullptr;
			ACageBirdPlayerController* PlayerB = nullptr;
			if (LogWorld)
			{
				for (FConstPlayerControllerIterator It = LogWorld->GetPlayerControllerIterator(); It; ++It)
				{
					if (ACageBirdPlayerController* Controller = Cast<ACageBirdPlayerController>(It->Get()))
					{
						if (Controller->bIsPlayerA && !PlayerA)
						{
							PlayerA = Controller;
						}
						else if (!Controller->bIsPlayerA && !PlayerB)
						{
							PlayerB = Controller;
						}
					}
				}
			}

			const FString AText = (PlayerA && PlayerA->GetPawn())
				? PlayerA->GetPawn()->GetActorLocation().ToString()
				: FString(TEXT("none"));
			const FString BText = (PlayerB && PlayerB->GetPawn())
				? PlayerB->GetPawn()->GetActorLocation().ToString()
				: FString(TEXT("none"));

			FString MonsterText = TEXT("none");
			if (LogWorld)
			{
				for (TActorIterator<ACageBirdMonsterAI> It(LogWorld); It; ++It)
				{
					if (It->Manager == Manager)
					{
						MonsterText = It->GetActorLocation().ToString();
						break;
					}
				}
			}

			const float PlayerAYaw = (PlayerA && PlayerA->GetPawn()) ? PlayerA->GetPawn()->GetActorRotation().Yaw : 0.0f;
			const float PlayerBYaw = (PlayerB && PlayerB->GetPawn()) ? PlayerB->GetPawn()->GetActorRotation().Yaw : 0.0f;
			const float PlayerAControlPitch = PlayerA ? PlayerA->GetControlRotation().Pitch : 0.0f;
			UE_LOG(LogTemp, Display,
				TEXT("CageBirdWhitebox positions: Stage=%d Target=%d Monster=%s PlayerA=%s PlayerB=%s SwitchCount=%d Cooldown=%.2f MainTimer=%.2f RoomA=%d RoomB=%d PuzzleCount=%d Board=%.1f Nails=%d NailsA=%d NailsB=%d Caught=%d Frozen=%d CanDraw=%d Yellow=%.2f Red=%.2f PendingCaught=%d Protected=%d TimeUsed=%.1f CarryingA=%d CarryingB=%d PlayerAYaw=%.1f PlayerBYaw=%.1f PlayerAControlPitch=%.1f DoorState=[%d,%d] DoorBreach=[%.2f,%.2f] RoomExit=%d"),
				static_cast<int32>(Manager->State.Stage),
				Manager->State.MonsterTarget,
				*MonsterText, *AText, *BText,
				Manager->State.SwitchCount,
				Manager->State.SwitchCooldown,
				Manager->State.MainLightTimer,
				Manager->State.RoomALightGreen ? 1 : 0,
				Manager->State.RoomBLightGreen ? 1 : 0,
				Manager->State.PuzzleCount,
				Manager->State.PuzzleBoardProgress,
				Manager->State.NailsConnected,
		Manager->State.NailsConnectedA,
		Manager->State.NailsConnectedB,
				Manager->State.CaughtCount,
				Manager->State.bFrozen ? 1 : 0,
				Manager->State.bCanDraw ? 1 : 0,
				Manager->State.YellowTimer,
				Manager->State.RedTimer,
				Manager->IsCaughtPending() ? 1 : 0,
				Manager->IsCatchProtected() ? 1 : 0,
				Manager->State.TimeUsed,
				Manager->State.bCarryingPuzzleA ? 1 : 0,
				Manager->State.bCarryingPuzzleB ? 1 : 0,
				PlayerAYaw, PlayerBYaw, PlayerAControlPitch,
				static_cast<int32>(Manager->State.DoorState[0]), static_cast<int32>(Manager->State.DoorState[1]),
				Manager->State.DoorBreachRemaining[0], Manager->State.DoorBreachRemaining[1],
				Manager->State.bRoomExitUnlocked ? 1 : 0);
		}
	}
}

void ACageBirdWhiteboxRuntimeHost::UpdateWhiteboxViewTargets()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	const ECageBirdStage Stage = Manager->State.Stage;
	const int32 StageValue = static_cast<int32>(Stage);
	const bool bStageChanged = StageValue != LastAppliedCameraStage;
	LastAppliedCameraStage = StageValue;
	CameraLogAccumulator += FMath::Max(0.0f, World->GetDeltaSeconds());
	const bool bPeriodicLog = CameraLogAccumulator >= 1.0f;
	if (bPeriodicLog)
	{
		CameraLogAccumulator = 0.0f;
	}

	const bool bUseTopDown = Stage == ECageBirdStage::Stage3_Line || Stage == ECageBirdStage::Stage4_End;
	ACameraActor* TopDownCamera = nullptr;
	if (bUseTopDown)
	{
		for (TActorIterator<ACameraActor> It(World); It; ++It)
		{
			TopDownCamera = *It;
			break;
		}
	}

	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		ACageBirdPlayerController* Controller = Cast<ACageBirdPlayerController>(It->Get());
		if (!Controller || !Controller->IsLocalController())
		{
			continue;
		}

		// ViewTarget ownership is entirely this whitebox host: Stage0-2 is the
		// player's own Pawn + CameraComponent; Stage3-4 is the hall camera.
		// Re-assert every tick so a later engine auto-camera change cannot steal it.
		Controller->bAutoManageActiveCameraTarget = false;

		APawn* OwnedPawn = Controller->GetPawn();
		AActor* DesiredViewTarget = bUseTopDown ? static_cast<AActor*>(TopDownCamera) : static_cast<AActor*>(OwnedPawn);
		bool bChangedThisTick = false;
		if (DesiredViewTarget && Controller->GetViewTarget() != DesiredViewTarget)
		{
			Controller->SetViewTarget(DesiredViewTarget);
			bChangedThisTick = true;
		}

		if (bStageChanged || bChangedThisTick || bPeriodicLog)
		{
			AActor* ActualTarget = Controller->GetViewTarget();
			UCameraComponent* PawnCamera = OwnedPawn ? OwnedPawn->FindComponentByClass<UCameraComponent>() : nullptr;
			FVector ViewLocation = FVector::ZeroVector;
			FRotator ViewRotation = FRotator::ZeroRotator;
			Controller->GetPlayerViewPoint(ViewLocation, ViewRotation);

			UE_LOG(LogTemp, Display,
				TEXT("CageBirdWhitebox camera: Stage=%d Player=%s ViewTarget=%s ActualOwnPawn=%s ActualTopDown=%s PawnCamera=%s CameraActive=%s ViewLoc=(%.1f,%.1f,%.1f) ViewRot=(%.1f,%.1f,%.1f)."),
				StageValue,
				Controller->bIsPlayerA ? TEXT("A") : TEXT("B"),
				ActualTarget ? *ActualTarget->GetName() : TEXT("none"),
				ActualTarget == OwnedPawn ? TEXT("true") : TEXT("false"),
				ActualTarget && ActualTarget == TopDownCamera ? TEXT("true") : TEXT("false"),
				PawnCamera ? *PawnCamera->GetName() : TEXT("none"),
				(PawnCamera && PawnCamera->IsActive()) ? TEXT("true") : TEXT("false"),
				ViewLocation.X, ViewLocation.Y, ViewLocation.Z,
				ViewRotation.Roll, ViewRotation.Pitch, ViewRotation.Yaw);
		}
	}

	if (bStageChanged)
	{
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdWhitebox: ViewTarget policy Stage=%d -> %s (%s)."),
			StageValue,
			bUseTopDown ? TEXT("Camera_TopDownHall") : TEXT("each local Pawn CameraComponent"),
			bUseTopDown && !TopDownCamera ? TEXT("camera missing") : TEXT("ok"));
	}
}

void ACageBirdWhiteboxRuntimeHost::UpdateWhiteboxFeedback(float DeltaSeconds)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	const FCageBirdRuntimeState& State = Manager->State;
	const ECageBirdStage Stage = State.Stage;
	const bool bStage4 = Stage == ECageBirdStage::Stage4_End;
	const double Now = World->GetTimeSeconds();
	const bool bServerCaughtMouth = HasAuthority() && Manager->IsCaughtPending();
	if (HasAuthority())
	{
		if (bServerCaughtMouth && !bCaughtMouthWasPending)
		{
			CaughtMouthStartTime = Now;
		}
		if (!bServerCaughtMouth)
		{
			CaughtMouthStartTime = 0.0;
		}
		bCaughtMouthWasPending = bServerCaughtMouth;
	}
	auto ComputeMouthPulse = [](float Elapsed, float AttackSeconds, float HoldUntilSeconds, float TotalSeconds)
	{
		if (Elapsed <= 0.0f || Elapsed >= TotalSeconds)
		{
			return 0.0f;
		}
		if (Elapsed < AttackSeconds)
		{
			return FMath::SmoothStep(0.0f, 1.0f, Elapsed / FMath::Max(0.01f, AttackSeconds));
		}
		if (Elapsed < HoldUntilSeconds)
		{
			return 1.0f;
		}
		return 1.0f - FMath::SmoothStep(0.0f, 1.0f,
			(Elapsed - HoldUntilSeconds) / FMath::Max(0.01f, TotalSeconds - HoldUntilSeconds));
	};

	// Presentation-only stage timer for the Stage4 Boss pounce. The Manager's
	// State/capture rules stay untouched; after the short pounce the Boss is
	// hidden again and its pre-pounce transform is restored.
	if (static_cast<int32>(Stage) != LastVisualMonsterStage)
	{
		LastVisualMonsterStage = static_cast<int32>(Stage);
		bStage4PounceVisualActive = bStage4;
		if (bStage4)
		{
			Stage4PounceVisualStartTime = Now;
			bStage4PounceVisualInitialized = false;
		}
	}
	if (bStage4PounceVisualActive && Now - Stage4PounceVisualStartTime >= 1.15)
	{
		bStage4PounceVisualActive = false;
	}

	// Stage0-2 hide the monster placeholder; Stage1/2 show it so A-room pursuit is readable.
	const float MonsterStopScale = (State.bMonsterVisible && State.MonsterTarget == 0) ? 0.35f : 1.0f;
	const int32 MonsterStopScaleState = MonsterStopScale < 0.99f ? 1 : 0;
	if (MonsterStopScaleState != LastMonsterStopScaleState)
	{
		LastMonsterStopScaleState = MonsterStopScaleState;
		UE_LOG(LogTemp, Display,
			TEXT("CageBirdWhitebox: MonsterStopScale=%.2f for Target=%d Visible=%s."),
			MonsterStopScale, State.MonsterTarget, State.bMonsterVisible ? TEXT("true") : TEXT("false"));
	}
	for (TActorIterator<ACageBirdMonsterAI> It(World); It; ++It)
	{
		if (ACageBirdMonsterAI* Monster = *It)
		{
			const bool bPounceActive = bStage4PounceVisualActive && bStage4;
			if (!HasAuthority())
			{
				// Client: position/rotation/scale/visibility come from
				// SetReplicateMovement + replicated visual presentation fields.
				// Only keep the child mesh grounded under the replicated actor scale.
				if (ACageBirdWhiteboxMonsterAI* WhiteboxMonster = Cast<ACageBirdWhiteboxMonsterAI>(Monster))
				{
					if (UPoseableMeshComponent* BossBody = WhiteboxMonster->BossBody)
					{
						const float EffectiveScale = bPounceActive ? 1.0f : FMath::Max(MonsterStopScale, 0.01f);
						BossBody->SetRelativeLocation(FVector(0.0f, 0.0f, -100.0f / EffectiveScale));
					}
				}
				continue;
			}

			// Mouth presentation is decided ONLY on the server and travels through
			// ReplicatedMouthOpen. Clients never evaluate these gameplay/time inputs.
			const float CaughtMouthTotal = FMath::Max(0.25f, Manager->Config.CaughtFadeDuration);
			float DesiredMouthOpen = 0.0f;
			int32 MouthPhase = 0;
			if (bPounceActive)
			{
				DesiredMouthOpen = ComputeMouthPulse(
					static_cast<float>(Now - Stage4PounceVisualStartTime), 0.14f, 0.62f, 1.15f);
				MouthPhase = 3;
			}
			else if (bServerCaughtMouth && CaughtMouthStartTime > 0.0)
			{
				DesiredMouthOpen = ComputeMouthPulse(
					static_cast<float>(Now - CaughtMouthStartTime), 0.12f, 0.48f, CaughtMouthTotal);
				MouthPhase = 2;
			}
			else if (Monster->IsWithinCatchWarningRange(90.0f))
			{
				DesiredMouthOpen = 1.0f;
				MouthPhase = 1;
			}
			if (DesiredMouthOpen <= 0.001f)
			{
				MouthPhase = 0;
			}
			const float SmoothedMouthOpen = FMath::FInterpTo(
				Monster->GetMouthOpen(), DesiredMouthOpen, FMath::Max(0.0f, DeltaSeconds), 22.0f);
			Monster->SetServerMouthOpen(
				(DesiredMouthOpen <= 0.001f && SmoothedMouthOpen < 0.02f) ? 0.0f : SmoothedMouthOpen);
			if (MouthPhase != LastMouthPresentationPhase)
			{
				static const TCHAR* MouthPhaseNames[] = {
					TEXT("Idle"), TEXT("CapturePreOpen"), TEXT("Caught"), TEXT("Stage4Pounce")
				};
				LastMouthPresentationPhase = MouthPhase;
				UE_LOG(LogTemp, Display,
					TEXT("CageBirdMouth: Server phase=%s Stage=%d Target=%d TargetOpen=%.2f ReplicatedOpen=%.2f Actor=%s."),
					MouthPhaseNames[FMath::Clamp(MouthPhase, 0, 3)], static_cast<int32>(Stage),
					State.MonsterTarget, DesiredMouthOpen, Monster->GetMouthOpen(), *Monster->GetName());
			}

			if (bPounceActive)
			{
				if (!bStage4PounceVisualInitialized)
				{
					bStage4PounceVisualInitialized = true;
					Stage4PounceSavedLocation = Monster->GetActorLocation();
					Stage4PounceSavedRotation = Monster->GetActorRotation();
					UE_LOG(LogTemp, Display,
						TEXT("CageBirdWhiteboxMonsterVisual: Stage4 pounce active on SK_Monster_Boss (saved loc and rotation)."));
				}

				const float PounceT = FMath::Clamp(
					static_cast<float>((Now - Stage4PounceVisualStartTime) / 1.15), 0.0f, 1.0f);
				const float Ease = PounceT * PounceT * (3.0f - 2.0f * PounceT);
				// The whitebox map has no cage mesh; these are presentation-only
				// hall coordinates under the Stage3/4 top-down camera.
				const FVector PounceStart(-3700.0f, 2860.0f, 200.0f);
				const FVector PounceEnd(-3360.0f, 2780.0f, 200.0f);
				FVector PouncePosition = FMath::Lerp(PounceStart, PounceEnd, Ease);
				PouncePosition.Z += FMath::Sin(Ease * PI) * 48.0f;
				const FRotator PounceRotation(0.0f, (PounceEnd - PounceStart).Rotation().Yaw, 0.0f);
				Monster->SetActorLocationAndRotation(PouncePosition, PounceRotation, false, nullptr, ETeleportType::TeleportPhysics);
				Monster->SetServerVisualPresentation(false, 1.0f);
			}
			else
			{
				if (bStage4PounceVisualInitialized)
				{
					Monster->SetActorLocationAndRotation(
						Stage4PounceSavedLocation, Stage4PounceSavedRotation, false, nullptr, ETeleportType::TeleportPhysics);
					bStage4PounceVisualInitialized = false;
				}

				Monster->SetServerVisualPresentation(!State.bMonsterVisible, MonsterStopScale);

				// Presentation-only facing: the cube was symmetrical, so the old
				// game logic never needed a yaw. Turn the paper crane toward its
				// current target at 360deg/s while it is in Stage1/2.
				if (State.bMonsterVisible && !State.bFrozen && State.MonsterTarget > 0)
				{
					if (AActor* TargetActor = Monster->ResolveTargetActor(State.MonsterTarget))
					{
						FVector ToTarget = TargetActor->GetActorLocation() - Monster->GetActorLocation();
						ToTarget.Z = 0.0f;
						if (ToTarget.SizeSquared2D() > 1.0f)
						{
							const float NewYaw = FMath::FixedTurn(
								Monster->GetActorRotation().Yaw, ToTarget.Rotation().Yaw,
								360.0f * FMath::Max(0.0f, DeltaSeconds));
							Monster->SetActorRotation(FRotator(0.0f, NewYaw, 0.0f));
						}
					}
				}
			}

			if (State.MonsterTarget != LastMonsterFacingTarget)
			{
				LastMonsterFacingTarget = State.MonsterTarget;
				UE_LOG(LogTemp, Display,
					TEXT("CageBirdWhiteboxMonsterVisual: Boss facing target=%d visible=%s stage=%d."),
					State.MonsterTarget, State.bMonsterVisible ? TEXT("true") : TEXT("false"), static_cast<int32>(Stage));
			}

			if (ACageBirdWhiteboxMonsterAI* WhiteboxMonster = Cast<ACageBirdWhiteboxMonsterAI>(Monster))
			{
				if (UPoseableMeshComponent* BossBody = WhiteboxMonster->BossBody)
				{
					// Actor-uniform scaling happens about the root 100cm above the
					// floor. Compensate the child offset so the crane stays grounded
					// during the Stage2 Target=0 0.35 shrink.
					const float EffectiveScale = bPounceActive ? 1.0f : FMath::Max(MonsterStopScale, 0.01f);
					BossBody->SetRelativeLocation(FVector(0.0f, 0.0f, -100.0f / EffectiveScale));
					if (!bBossVisualLogged)
					{
						bBossVisualLogged = true;
						UE_LOG(LogTemp, Display,
							TEXT("CageBirdWhiteboxMonsterVisual: BossBody=%s RelScale=0.45 ActorScale=%.2f VisualHeight=%.1f Tint=%s."),
							Cast<USkeletalMesh>(BossBody->GetSkinnedAsset())
								? *Cast<USkeletalMesh>(BossBody->GetSkinnedAsset())->GetName() : TEXT("none"),
							MonsterStopScale, 198.0f * 0.45f * MonsterStopScale,
							TEXT("M_PaperCrane"));
					}
				}
			}
		}
	}

	// Nails are only gameplay-relevant in Stage3; keep them hidden before that.
	const bool bShowNails = Stage == ECageBirdStage::Stage3_Line;
	for (TActorIterator<ACageBirdNail> It(World); It; ++It)
	{
		if (ACageBirdNail* Nail = *It)
		{
			Nail->SetActorHiddenInGame(!bShowNails);
		}
	}

	HudRefreshAccumulator += FMath::Max(0.0f, DeltaSeconds);
	if (HudRefreshAccumulator < 0.2f)
	{
		return;
	}
	HudRefreshAccumulator = 0.0f;

	// Minimal colored-light feedback. The formal Manager light BPEs are unbound.
	FLinearColor HallColor;
	switch (Stage)
	{
	case ECageBirdStage::Stage0_Learn:
		HallColor = GetWhiteboxWarmWhite();
		break;
	case ECageBirdStage::Stage1_Chase:
		HallColor = GetWhiteboxRed();
		break;
	case ECageBirdStage::Stage2_Timer:
		HallColor = GetWhiteboxGreen();
		break;
	case ECageBirdStage::Stage3_Line:
		HallColor = State.bFrozen ? GetWhiteboxYellow() : GetWhiteboxRed();
		break;
	case ECageBirdStage::Stage4_End:
	default:
		HallColor = GetWhiteboxWhite();
		break;
	}

	const FLinearColor RoomAColor = bStage4 ? GetWhiteboxWhite()
		: (State.RoomALightGreen ? GetWhiteboxGreen() : GetWhiteboxRed());
	const FLinearColor RoomBColor = bStage4 ? GetWhiteboxWhite()
		: (State.RoomBLightGreen ? GetWhiteboxGreen() : GetWhiteboxRed());

	auto ApplyPointLightColor = [World](const TCHAR* Tag, const FLinearColor& Color)
	{
		if (APointLight* Light = Cast<APointLight>(FindWhiteboxTaggedActor(World, FName(Tag))))
		{
			if (ULightComponent* LightComponent = Light->GetLightComponent())
			{
				LightComponent->SetLightColor(Color, true);
			}
		}
	};
	ApplyPointLightColor(TEXT("CageBirdWhiteboxLight_Hall"), HallColor);
	ApplyPointLightColor(TEXT("CageBirdWhiteboxLight_A"), RoomAColor);
	ApplyPointLightColor(TEXT("CageBirdWhiteboxLight_B"), RoomBColor);

	if (!GEngine)
	{
		return;
	}

	const TCHAR* StageLabel = TEXT("Stage0 学习");
	switch (Stage)
	{
	case ECageBirdStage::Stage0_Learn: StageLabel = TEXT("Stage0 学习"); break;
	case ECageBirdStage::Stage1_Chase: StageLabel = TEXT("Stage1 追灯"); break;
	case ECageBirdStage::Stage2_Timer: StageLabel = TEXT("Stage2 续时"); break;
	case ECageBirdStage::Stage3_Line: StageLabel = TEXT("Stage3 连线"); break;
	case ECageBirdStage::Stage4_End: StageLabel = TEXT("Stage4 通关"); break;
	default: break;
	}

	FString Objective;
	switch (Stage)
	{
	case ECageBirdStage::Stage0_Learn:
		Objective = TEXT("目标：拾取并拼入 2 块拼图");
		break;
	case ECageBirdStage::Stage1_Chase:
		Objective = State.PuzzleCount >= 4
			? TEXT("目标：还差 1 块 —— 大厅北侧深处")
			: TEXT("目标：再找 3 块拼图（第 5 块在大厅北侧深处）");
		break;
	case ECageBirdStage::Stage2_Timer:
		Objective = TEXT("目标：两房全绿 + 拼图板 5/5（每格长按 0.6s）");
		break;
	case ECageBirdStage::Stage3_Line:
		Objective = TEXT("目标：3 枚钉子各长按 1s → 门边按钮确认");
		break;
	default:
		Objective = TEXT("通关！");
		break;
	}

	auto ColorName = [](const FLinearColor& Color) -> const TCHAR*
	{
		if (Color.Equals(GetWhiteboxGreen(), 0.1f)) { return TEXT("绿"); }
		if (Color.Equals(GetWhiteboxRed(), 0.1f)) { return TEXT("红"); }
		if (Color.Equals(GetWhiteboxYellow(), 0.1f)) { return TEXT("黄"); }
		if (Color.Equals(GetWhiteboxWarmWhite(), 0.1f)) { return TEXT("暖白"); }
		return TEXT("白");
	};

	const TCHAR* TargetName = TEXT("停住");
	switch (State.MonsterTarget)
	{
	case 1: TargetName = TEXT("A房"); break;
	case 2: TargetName = TEXT("B房"); break;
	case 3: TargetName = TEXT("大厅"); break;
	default: break;
	}

	const FString StatusLine = FString::Printf(
		TEXT("灯光：大厅=%s  A房=%s  B房=%s  |  怪物:%s 目标=%s  |  已送入大厅=%d/5 板=%.0f/5 钉=%d/%d"),
		ColorName(HallColor), ColorName(RoomAColor), ColorName(RoomBColor),
		State.bMonsterVisible ? TEXT("显形") : TEXT("隐藏"),
		TargetName, State.PuzzleCount, State.PuzzleBoardProgress,
		State.NailsConnected, FMath::Max(0, Manager->Config.NailsTotal));
	const FString ObjectiveLine = Stage == ECageBirdStage::Stage1_Chase
		? FString::Printf(TEXT("%s  |  A: WASD/R + 鼠标  B: 方向键/T"), *Objective)
		: Objective;

	// Step E presentation: the old four AddOnScreenDebugMessage rows are now drawn
	// by ACageBirdWhiteboxHUD as the persistent code-generated HUD (role card,
	// stage objective, light color chips, puzzle progress, timers, cooldown,
	// prompt/charge and teammate strip). Keep this feedback function only for the
	// lighting refresh/UE_LOG side effects so existing smoke logs are unchanged.
	(void)StageLabel;
	(void)ObjectiveLine;
	(void)StatusLine;
}

void ACageBirdWhiteboxHUD::DrawHUDLegacyPlaceholder()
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
	const TCHAR* PlayerLetter = Controller && !Controller->bIsPlayerA ? TEXT("B") : TEXT("A");

	auto DrawCentered = [this, W](const FString& Text, const FLinearColor& Color, float CenterX,
		float Y, UFont* Font, float Scale)
	{
		float TextWidth = 0.0f;
		float TextHeight = 0.0f;
		GetTextSize(Text, TextWidth, TextHeight, Font, Scale);
		DrawText(Text, Color, CenterX - TextWidth * 0.5f, Y, Font, Scale);
	};

	auto DrawDashed = [this](FVector2D A, FVector2D B, const FLinearColor& Color, float Thickness)
	{
		const FVector2D Delta = B - A;
		const float Length = Delta.Size();
		if (Length < 1.0f)
		{
			return;
		}
		const FVector2D Dir = Delta / Length;
		const float Dash = 14.0f;
		const float Gap = 9.0f;
		for (float T = 0.0f; T < Length; T += Dash + Gap)
		{
			const float E = FMath::Min(T + Dash, Length);
			DrawLine(A.X + Dir.X * T, A.Y + Dir.Y * T, A.X + Dir.X * E, A.Y + Dir.Y * E, Color, Thickness);
		}
	};

	auto DrawRing = [this](FVector2D Center, float Radius, const FLinearColor& Color, float Thickness)
	{
		const int32 Segments = 28;
		FVector2D Previous = Center + FVector2D(Radius, 0.0f);
		for (int32 i = 1; i <= Segments; ++i)
		{
			const float Angle = (2.0f * PI * i) / Segments;
			const FVector2D Next = Center + FVector2D(FMath::Cos(Angle) * Radius, FMath::Sin(Angle) * Radius);
			DrawLine(Previous.X, Previous.Y, Next.X, Next.Y, Color, Thickness);
			Previous = Next;
		}
	};

	// Always-visible local identity in each Listen Server window. PlayerLetter
	// comes from this controller's replicated bIsPlayerA.
	if (Controller)
	{
		const TCHAR* SideLabel = Controller->HasAuthority() ? TEXT("Host(Server)") : TEXT("Client");
		const FString RoleLine = FString::Printf(TEXT("我的角色：[%s]  ·  %s  ·  LocalWindow"), PlayerLetter, SideLabel);
		float RoleW = 0.0f;
		float RoleH = 0.0f;
		GetTextSize(RoleLine, RoleW, RoleH, MediumFont, 0.95f);
		DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.62f), 12.0f, 10.0f, RoleW + 16.0f, RoleH + 8.0f);
		DrawText(RoleLine, Controller->bIsPlayerA ? FLinearColor(0.45f, 0.75f, 1.0f) : FLinearColor(1.0f, 0.72f, 0.35f),
			20.0f, 14.0f, MediumFont, 0.95f);
	}

	if (StageValue != LastStageValue)
	{
		ConnectionOrder.Reset();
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
				TEXT("CageBirdWhiteboxHUD: Stage3 overlay active (three nail highlights + preview lines + hand red-line placeholder)."));
		}
		LastStageValue = StageValue;
	}

	// --- Monster target change hint (read-only view of Manager.State). ----------------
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
	if (Now < MonsterHintUntil && (State.Stage == ECageBirdStage::Stage1_Chase || State.Stage == ECageBirdStage::Stage2_Timer))
	{
		const TCHAR* Hint = State.MonsterTarget == 1 ? TEXT("怪改向 → A 房")
			: State.MonsterTarget == 2 ? TEXT("怪改向 → B 房")
			: State.MonsterTarget == 3 ? TEXT("怪改向 → 大厅")
			: TEXT("怪停机 · 缩小 / 熄光");
		float TW = 0.0f;
		float TH = 0.0f;
		GetTextSize(Hint, TW, TH, MediumFont, 1.0f);
		const float X = FMath::Max(18.0f, W - TW - 18.0f);
		DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.62f), X - 8.0f, 18.0f, TW + 16.0f, TH + 8.0f);
		DrawText(Hint, FLinearColor(1.0f, 0.82f, 0.25f), X, 22.0f, MediumFont, 1.0f);
	}

	// --- Stage3: nail highlights, unconnected preview and hand red-line placeholder. ---
	if (State.Stage == ECageBirdStage::Stage3_Line)
	{
		if (State.NailsConnected < ConnectionOrder.Num() || State.NailsConnected == 0)
		{
			ConnectionOrder.Reset();
		}
		for (int32 NailIndex = 0; NailIndex < State.Nails.Num(); ++NailIndex)
		{
			if (State.Nails[NailIndex].bConnected && !ConnectionOrder.Contains(NailIndex))
			{
				ConnectionOrder.Add(NailIndex);
			}
		}
		if (ConnectionOrder.Num() > State.NailsConnected)
		{
			ConnectionOrder.SetNum(State.NailsConnected);
		}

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

		const FLinearColor PreviewColor(1.0f, 0.26f, 0.20f, 0.62f);
		const FLinearColor SolidRed(1.0f, 0.07f, 0.04f, 1.0f);
		const FLinearColor WarmOutline(1.0f, 0.62f, 0.16f, 1.0f);

		if (ConnectionOrder.Num() > 0)
		{
			const int32 From = ConnectionOrder.Last();
			if (State.Nails.IsValidIndex(From) && NailOnScreen[From])
			{
				for (int32 NailIndex = 0; NailIndex < State.Nails.Num(); ++NailIndex)
				{
					if (!State.Nails[NailIndex].bConnected && NailOnScreen[NailIndex])
					{
						DrawDashed(NailScreens[From], NailScreens[NailIndex], PreviewColor, 2.0f);
					}
				}
			}
		}

		for (int32 OrderIndex = 1; OrderIndex < ConnectionOrder.Num(); ++OrderIndex)
		{
			const int32 AIndex = ConnectionOrder[OrderIndex - 1];
			const int32 BIndex = ConnectionOrder[OrderIndex];
			if (State.Nails.IsValidIndex(AIndex) && State.Nails.IsValidIndex(BIndex) && NailOnScreen[AIndex] && NailOnScreen[BIndex])
			{
				DrawLine(NailScreens[AIndex].X, NailScreens[AIndex].Y, NailScreens[BIndex].X,
					NailScreens[BIndex].Y, SolidRed, 4.0f);
			}
		}

		for (int32 NailIndex = 0; NailIndex < State.Nails.Num(); ++NailIndex)
		{
			if (!NailOnScreen[NailIndex])
			{
				continue;
			}
			const bool bConnected = State.Nails[NailIndex].bConnected;
			const FLinearColor RingColor = bConnected ? SolidRed : WarmOutline;
			DrawRing(NailScreens[NailIndex], bConnected ? 14.0f : 20.0f, RingColor, bConnected ? 3.0f : 2.0f);
			DrawRect(RingColor, NailScreens[NailIndex].X - 4.0f, NailScreens[NailIndex].Y - 4.0f, 8.0f, 8.0f);
			const FString Label = FString::Printf(TEXT("钉%d %s"), NailIndex + 1,
				bConnected ? TEXT("已连") : (ConnectionOrder.Num() == 0 ? TEXT("未连·可作起点") : TEXT("未连")));
			DrawText(Label, RingColor, NailScreens[NailIndex].X + 22.0f, NailScreens[NailIndex].Y - 24.0f,
				MediumFont, 0.82f);
		}

		const int32 NailTotal = FMath::Max(1, Manager->Config.NailsTotal);

		// Door-button highlight on the fixed top-down view. Its world position
		// projects near the top-right of the hall; keep the timer/instructions
		// centred so this marker is not covered by the HUD itself.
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
			DrawRing(DoorScreen, 14.0f, DoorColor, 2.0f);
			DrawText(FString::Printf(TEXT("门按钮 %d/%d"), State.NailsConnected, NailTotal),
				DoorColor, DoorScreen.X + 18.0f, DoorScreen.Y + 2.0f, MediumFont, 0.78f);
		}

		// The hand red-line is a code-only placeholder (the real arm BPE is unbound).
		// Bottom-right keeps it clear of nail1 at the bottom-left of the hall view.
		const float HandW = 138.0f;
		const float HandX = W - HandW - 8.0f;
		const float HandY = H - 42.0f;
		DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.45f), HandX, HandY, HandW, 36.0f);
		DrawText(TEXT("手背红线"), SolidRed, HandX + 6.0f, HandY + 2.0f, MediumFont, 0.68f);
		DrawLine(HandX + 7.0f, HandY + 29.0f, HandX + 47.0f, HandY + 23.0f, SolidRed, 2.0f);
		DrawLine(HandX + 47.0f, HandY + 23.0f, HandX + 91.0f, HandY + 31.0f, SolidRed, 2.0f);
		DrawLine(HandX + 91.0f, HandY + 31.0f, HandX + 132.0f, HandY + 23.0f, SolidRed, 2.0f);

		FString Instruction;
		if (State.NailsConnected >= NailTotal)
		{
			Instruction = TEXT("三钉已满 → 门边按 R / T");
		}
		else if (State.bFrozen)
		{
			Instruction = FString::Printf(TEXT("黄灯先别动  %.1fs"), State.YellowTimer);
		}
		else
		{
			Instruction = FString::Printf(TEXT("红灯 %.1fs · 靠近钉子长按1s"), State.RedTimer);
		}
		float IW = 0.0f;
		float IH = 0.0f;
		const float InstructionScale = 0.92f;
		GetTextSize(Instruction, IW, IH, LargeFont, InstructionScale);
		const float IX = (W - IW) * 0.5f;
		const float IY = 2.0f;
		DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.60f), IX - 8.0f, IY - 1.0f, IW + 16.0f, IH + 4.0f);
		DrawText(Instruction, State.bFrozen ? FLinearColor(1.0f, 0.82f, 0.15f) : FLinearColor(1.0f, 0.35f, 0.20f),
			IX, IY, LargeFont, InstructionScale);
	}

	// --- Caught feedback: black bars + text + low-frequency pulse placeholder. --------
	const bool bCaughtNow = Manager->IsCaughtPending();
	if (bCaughtNow)
	{
		if (!bCaughtOverlayActive)
		{
			bCaughtOverlayActive = true;
			UE_LOG(LogTemp, Display, TEXT("CageBirdWhiteboxHUD: caught overlay active Player=%s."), PlayerLetter);
		}
		const float BarHeight = FMath::Max(22.0f, H * 0.12f);
		DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.93f), 0.0f, 0.0f, W, BarHeight);
		DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.93f), 0.0f, H - BarHeight, W, BarHeight);
		DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.58f), W * 0.09f, H * 0.28f, W * 0.82f, H * 0.38f);
		DrawCentered(TEXT("被 吃 ！"), FLinearColor(1.0f, 0.08f, 0.05f), W * 0.5f, H * 0.31f, LargeFont, 1.55f);
		DrawCentered(TEXT("回到当前阶段入口"), FLinearColor(1.0f, 0.88f, 0.78f), W * 0.5f,
			H * 0.31f + 48.0f, MediumFont, 1.0f);
		const int32 Bars = 18;
		const float BarWidth = FMath::Min(6.0f, W * 0.008f);
		const float CenterX = W * 0.5f;
		for (int32 i = 0; i < Bars; ++i)
		{
			const float Pulse = 0.5f + 0.5f * FMath::Sin(static_cast<float>(Now) * 24.0f + i * 0.65f);
			const float BarHeightSmall = 3.0f + Pulse * 22.0f;
			DrawRect(FLinearColor(1.0f, 0.18f, 0.10f, 0.9f), CenterX + (i - Bars * 0.5f) * (BarWidth + 4.0f),
				H * 0.80f - BarHeightSmall * 0.5f, BarWidth, BarHeightSmall);
		}
		DrawText(TEXT("低频占位"), FLinearColor(1.0f, 0.6f, 0.5f), CenterX - 30.0f, H * 0.83f, MediumFont, 0.75f);
	}
	else
	{
		bCaughtOverlayActive = false;
	}

	// --- Prompt bar + hold progress. ----------------------------------------------------
	if (Controller && !Controller->CurrentPromptText.IsEmpty())
	{
		const FString Prompt = FString::Printf(TEXT("[%s] %s"), PlayerLetter, *Controller->CurrentPromptText);
		float PW = 0.0f;
		float PH = 0.0f;
		GetTextSize(Prompt, PW, PH, MediumFont, 1.0f);
		const float PanelW = FMath::Min(W - 24.0f, PW + 28.0f);
		const float PanelH = PH + 18.0f;
		const float PX = (W - PanelW) * 0.5f;
		const float PY = H - PanelH - 58.0f;
		DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.62f), PX, PY, PanelW, PanelH);
		DrawText(Prompt, FLinearColor(1.0f, 0.93f, 0.72f), PX + 14.0f, PY + 7.0f, MediumFont, 1.0f);
		if (Controller->CurrentHoldTarget && Cast<ICageBirdInteractable>(Controller->CurrentHoldTarget.Get()))
		{
			if (const ICageBirdInteractable* Holdable = Cast<ICageBirdInteractable>(Controller->CurrentHoldTarget.Get()))
			{
				const float HoldTime = Holdable->GetHoldTime();
				if (HoldTime > 0.0f)
				{
					const float Fraction = FMath::Clamp(Controller->CurrentHoldProgress / HoldTime, 0.0f, 1.0f);
					DrawRect(FLinearColor(0.05f, 0.05f, 0.05f, 0.9f), PX, PY + PanelH + 4.0f, PanelW, 6.0f);
					DrawRect(FLinearColor(0.95f, 0.2f, 0.1f, 1.0f), PX, PY + PanelH + 4.0f, PanelW * Fraction, 6.0f);
				}
			}
		}
	}

	// --- Step B: throw hint / charge meter / local trajectory prediction. ---------------
	const bool bThrowCarrying = Controller && !State.bFrozen &&
		(State.Stage == ECageBirdStage::Stage1_Chase || State.Stage == ECageBirdStage::Stage2_Timer) &&
		(Controller->bIsPlayerA ? State.bCarryingPuzzleA : State.bCarryingPuzzleB);
	if (bThrowCarrying)
	{
		const float ChargeW = FMath::Min(W - 24.0f, 440.0f);
		const float ChargeH = 52.0f;
		const float ChargeX = (W - ChargeW) * 0.5f;
		const float ChargeY = H - 170.0f;
		DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.68f), ChargeX, ChargeY, ChargeW, ChargeH);
		const float Charge01 = FMath::Clamp(Controller->GetThrowCharge01(), 0.0f, 1.0f);
		const FString ThrowHint = Controller->IsChargingThrow()
			? FString::Printf(TEXT("蓄力投掷 %.0f%%  ·  松开 G / 鼠标左键"), Charge01 * 100.0f)
			: FString(TEXT("按住 G / 鼠标左键 蓄力投掷"));
		DrawText(ThrowHint, FLinearColor(1.0f, 0.88f, 0.5f, 1.0f), ChargeX + 12.0f, ChargeY + 5.0f, MediumFont, 0.9f);
		const float BarX = ChargeX + 12.0f;
		const float BarY = ChargeY + 29.0f;
		const float BarW = ChargeW - 24.0f;
		DrawRect(FLinearColor(0.05f, 0.05f, 0.05f, 0.9f), BarX, BarY, BarW, 12.0f);
		DrawRect(FLinearColor(0.95f, 0.72f, 0.2f, 1.0f), BarX, BarY, BarW * Charge01, 12.0f);

		// Client-side prediction dots. Same aim assist / speed formula as the
		// authoritative server LaunchThrownPuzzle; the server remains the only
		// source of the real projectile, hits and counting.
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

	// --- Stage4 pounce placeholder, then the three-stat win page. -----------------------
	if (State.Stage == ECageBirdStage::Stage4_End)
	{
		const float SinceStage4 = static_cast<float>(Now - Stage4StartTime);
		if (SinceStage4 < 1.15f)
		{
			if (!bStage4PounceLogged)
			{
				bStage4PounceLogged = true;
				UE_LOG(LogTemp, Display, TEXT("CageBirdWhiteboxHUD: Stage4 pounce placeholder active Player=%s."), PlayerLetter);
			}
			const float Flash = 0.55f + 0.45f * FMath::Sin(static_cast<float>(Now) * 26.0f);
			// The old HUD cube is gone: the real SK_Monster_Boss SkeletalMesh now
			// performs the pounce in the top-down world. Keep the title compact at
			// the top so its wings remain visible under the text.
			DrawRect(FLinearColor(0.05f, 0.01f, 0.0f, 0.18f), 0.0f, 0.0f, W, H);
			DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.60f), W * 0.05f, 0.0f, W * 0.90f, H * 0.27f);
			DrawCentered(TEXT("折纸鹤扑笼 ！！"), FLinearColor(1.0f, 0.18f, 0.1f + 0.2f * Flash), W * 0.5f,
				H * 0.045f, LargeFont, 1.25f);
			DrawCentered(TEXT("笼门破碎（白盒占位）"), FLinearColor(1.0f, 0.86f, 0.6f), W * 0.5f,
				H * 0.045f + 38.0f, MediumFont, 0.9f);
		}
		else
		{
			if (!bStage4WinLogged)
			{
				bStage4WinLogged = true;
				UE_LOG(LogTemp, Display,
					TEXT("CageBirdWhiteboxHUD: win panel Player=%s TimeUsed=%.1f Caught=%d Switch=%d."),
					PlayerLetter, State.TimeUsed, State.CaughtCount, State.SwitchCount);
			}
			const float PW = FMath::Min(W * 0.82f, 620.0f);
			const float PH = FMath::Min(H * 0.76f, 254.0f);
			const float PX = (W - PW) * 0.5f;
			const float PY = (H - PH) * 0.5f;
			DrawRect(FLinearColor(0.015f, 0.02f, 0.03f, 0.90f), PX, PY, PW, PH);
			DrawRect(FLinearColor(0.35f, 0.25f, 0.08f, 0.9f), PX, PY, PW, 3.0f);
			DrawCentered(TEXT("通 关"), FLinearColor(1.0f, 0.84f, 0.32f), W * 0.5f, PY + PH * 0.08f, LargeFont, 1.55f);
			DrawCentered(TEXT("怪物扑笼 · 笼门破碎"), FLinearColor(1.0f, 0.55f, 0.25f), W * 0.5f,
				PY + PH * 0.36f, MediumFont, 0.9f);
			DrawCentered(FString::Printf(TEXT("用时 %.1f 秒    |    被吃 %d 次    |    换灯 %d 次"),
				State.TimeUsed, State.CaughtCount, State.SwitchCount), FLinearColor::White, W * 0.5f,
				PY + PH * 0.54f, MediumFont, 1.0f);
			DrawCentered(TEXT("白盒通关页占位 · 正式美术/BPE 后续替换"), FLinearColor(0.65f, 0.68f, 0.72f),
				W * 0.5f, PY + PH * 0.79f, MediumFont, 0.72f);
		}
	}
}

ACageBirdWhiteboxPawn::ACageBirdWhiteboxPawn()
{
	// Tick only drives presentation: Idle/Walk animation and the two player tints.
	// Movement/collision/camera/input logic stays in CharacterMovement and
	// CageBirdPlayerController.
	PrimaryActorTick.bCanEverTick = true;
	bReplicates = true;
	bAlwaysRelevant = true;
	SetReplicateMovement(true);
	bUseControllerRotationYaw = false;

	GetCapsuleComponent()->InitCapsuleSize(30.0f, 80.0f);
	GetCapsuleComponent()->SetCollisionProfileName(TEXT("Pawn"));

	UCharacterMovementComponent* MoveComp = GetCharacterMovement();
	MoveComp->MaxWalkSpeed = 600.0f;
	MoveComp->MaxAcceleration = 2048.0f;
	MoveComp->BrakingDecelerationWalking = 2048.0f;
	MoveComp->SetWalkableFloorAngle(45.0f);
	MoveComp->MaxStepHeight = 45.0f;
	MoveComp->bOrientRotationToMovement = false;
	MoveComp->bUseControllerDesiredRotation = false;

	CameraComponent = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	CameraComponent->SetupAttachment(GetCapsuleComponent());
	CameraComponent->SetRelativeLocation(FVector(0.0f, 0.0f, 55.0f));
	CameraComponent->bUsePawnControlRotation = false;
	CameraComponent->SetFieldOfView(90.0f);

	// The desktop "departblend" copy is an unrigged split of the primitive player:
	// its visible set removes the head, torso and ears and keeps arms/legs/feet.
	// This is a camera-attached, owner-only view model. It is offset forward so
	// the arms enter the first-person lower frame while the center stays clear.
	// It has no collision, never shadows, and is hidden in the Stage3 top-down
	// view because that view target is the hall camera, not its owner pawn.
	FirstPersonBodyMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("FirstPersonBody"));
	FirstPersonBodyMesh->SetupAttachment(CameraComponent);
	FirstPersonBodyMesh->SetRelativeLocation(FirstPersonBodyBaseLocation);
	// Blender source front is -Y (tail bones/vertices sit at +Y), so Yaw +90
	// turns the front to UE +X (= camera forward / Pawn Forward).
	FirstPersonBodyMesh->SetRelativeRotation(FRotator(0.0f, 90.0f, 0.0f));
	FirstPersonBodyMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	FirstPersonBodyMesh->SetGenerateOverlapEvents(false);
	FirstPersonBodyMesh->SetCanEverAffectNavigation(false);
	FirstPersonBodyMesh->SetOnlyOwnerSee(true);
	FirstPersonBodyMesh->SetCastShadow(false);
	FirstPersonBodyMesh->SetReceivesDecals(false);
	FirstPersonBodyMesh->SetVisibility(true);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> FirstPersonSplitFinder(
		TEXT("/Game/CageBirdPro/Characters/SplitPlayerB_v2/SM_PlayerB_FP_Split_v2.SM_PlayerB_FP_Split_v2"));
	if (FirstPersonSplitFinder.Succeeded())
	{
		FirstPersonBodyMesh->SetStaticMesh(FirstPersonSplitFinder.Object);
	}

	// Rigged PlayerB imported from Content/CageBirdPro/Characters. The mesh is
	// 120cm tall with its sole at local z=0, so relative z=-80 puts the soles on
	// the capsule bottom while the camera stays 15cm above the top of the body.
	// The capsule (not the skeletal mesh) remains the only collision volume.
	static ConstructorHelpers::FObjectFinder<USkeletalMesh> PlayerMeshFinder(
		TEXT("/Game/CageBirdPro/Characters/SKM_PlayerB_CageBird.SKM_PlayerB_CageBird"));
	static ConstructorHelpers::FObjectFinder<UAnimSequence> IdleAnimationFinder(
		TEXT("/Game/CageBirdPro/Characters/SKM_PlayerB_CageBirdroot_Idle.SKM_PlayerB_CageBirdroot_Idle"));
	static ConstructorHelpers::FObjectFinder<UAnimSequence> WalkAnimationFinder(
		TEXT("/Game/CageBirdPro/Characters/SKM_PlayerB_CageBirdroot_Walk.SKM_PlayerB_CageBirdroot_Walk"));
	if (IdleAnimationFinder.Succeeded())
	{
		IdleAnimation = IdleAnimationFinder.Object;
	}
	if (WalkAnimationFinder.Succeeded())
	{
		WalkAnimation = WalkAnimationFinder.Object;
	}

	if (USkeletalMeshComponent* BodyMesh = GetMesh())
	{
		if (PlayerMeshFinder.Succeeded())
		{
			BodyMesh->SetSkeletalMeshAsset(PlayerMeshFinder.Object);
		}
		BodyMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -80.0f));
		// Same Yaw +90 as the FP split viewmodel: full SKM front = Pawn Forward.
		BodyMesh->SetRelativeRotation(FRotator(0.0f, 90.0f, 0.0f));
		BodyMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		BodyMesh->SetGenerateOverlapEvents(false);
		BodyMesh->SetCanEverAffectNavigation(false);
		BodyMesh->SetVisibility(true);
		// First-person self uses the split view model above; teammates still see
		// this complete skinned mesh, including the head/front and Idle/Walk.
		BodyMesh->SetOwnerNoSee(true);
		BodyMesh->SetAnimationMode(EAnimationMode::AnimationSingleNode);
	}
}

void ACageBirdWhiteboxPawn::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ACageBirdWhiteboxPawn, bReplicatedIsPlayerA);
}

void ACageBirdWhiteboxPawn::BeginPlay()
{
	Super::BeginPlay();
	ConfigureLookMode();

	if (USkeletalMeshComponent* BodyMesh = GetMesh())
	{
		BodyMesh->SetAnimationMode(EAnimationMode::AnimationSingleNode);
		if (IdleAnimation)
		{
			BodyMesh->PlayAnimation(IdleAnimation, true);
		}
	}

	ApplyPlayerTint();
}

void ACageBirdWhiteboxPawn::ConfigureLookMode()
{
	if (bLookModeConfigured)
	{
		return;
	}

	ACageBirdPlayerController* CageController = Cast<ACageBirdPlayerController>(GetController());
	if (!CageController)
	{
		return;
	}

	// Network: every local window has its own mouse and controls its own Pawn
	// (both A and B). Standard first-person controller rotation; B no longer uses
	// keyboard-only auto-facing from the single-mouse split-screen build.
	bUseControllerRotationYaw = true;
	if (CameraComponent)
	{
		CameraComponent->bUsePawnControlRotation = true;
	}
	if (CageController->IsLocalController())
	{
		FRotator InitialControl(0.0f, GetActorRotation().Yaw, 0.0f);
		CageController->SetControlRotation(InitialControl);
	}
	bLookModeConfigured = true;

	UE_LOG(LogTemp, Display,
		TEXT("CageBirdPawn look: Player=%s MouseYawPitch=true PawnYawFollowsController=%s CameraUsesControlRotation=%s PitchClamp=75.0 Local=%s."),
		CageController->bIsPlayerA ? TEXT("A") : TEXT("B"),
		bUseControllerRotationYaw ? TEXT("true") : TEXT("false"),
		(CameraComponent && CameraComponent->bUsePawnControlRotation) ? TEXT("true") : TEXT("false"),
		CageController->IsLocalController() ? TEXT("true") : TEXT("false"));
}

void ACageBirdWhiteboxPawn::ApplyPlayerTint()
{
	const bool bRoleA = ShouldUsePlayerATint();
	if (bPlayerTintApplied && bPlayerTintRoleIsA == bRoleA)
	{
		return;
	}
	USkeletalMeshComponent* BodyMesh = GetMesh();

	const FLinearColor Tint = bRoleA
		? FLinearColor(0.16f, 0.48f, 0.95f)
		: FLinearColor(1.0f, 0.42f, 0.12f);
	bool bAnyTintApplied = false;
	if (BodyMesh)
	{
		if (UMaterialInstanceDynamic* DynamicMaterial = BodyMesh->CreateDynamicMaterialInstance(0))
		{
			DynamicMaterial->SetVectorParameterValue(FName(TEXT("Tint")), Tint);
			bAnyTintApplied = true;
		}
	}
	if (FirstPersonBodyMesh)
	{
		const int32 NumMaterials = FirstPersonBodyMesh->GetNumMaterials();
		for (int32 MaterialIndex = 0; MaterialIndex < NumMaterials; ++MaterialIndex)
		{
			if (UMaterialInstanceDynamic* DynamicMaterial = FirstPersonBodyMesh->CreateDynamicMaterialInstance(MaterialIndex))
			{
				DynamicMaterial->SetVectorParameterValue(FName(TEXT("Tint")), Tint);
				bAnyTintApplied = true;
			}
		}
	}
	if (!bAnyTintApplied)
	{
		return;
	}
	bPlayerTintApplied = true;
	bPlayerTintRoleIsA = bRoleA;

	UE_LOG(LogTemp, Display,
		TEXT("CageBirdPawn visual: Player=%s LocalController=%s Mesh=%s RelLoc=(%.1f,%.1f,%.1f) RelRot=(%.1f,%.1f,%.1f) Tint=(%.2f,%.2f,%.2f) OwnerNoSee=%s FirstPersonMesh=%s FPOnlyOwnerSee=%s FPRelLoc=(%.1f,%.1f,%.1f)."),
		bRoleA ? TEXT("A") : TEXT("B"), GetController() ? TEXT("yes") : TEXT("no(remote)"),
		BodyMesh->GetSkeletalMeshAsset() ? *BodyMesh->GetSkeletalMeshAsset()->GetName() : TEXT("none"),
		BodyMesh->GetRelativeLocation().X, BodyMesh->GetRelativeLocation().Y, BodyMesh->GetRelativeLocation().Z,
		BodyMesh->GetRelativeRotation().Pitch, BodyMesh->GetRelativeRotation().Yaw, BodyMesh->GetRelativeRotation().Roll,
		Tint.R, Tint.G, Tint.B,
		BodyMesh->bOwnerNoSee ? TEXT("true") : TEXT("false"),
		(FirstPersonBodyMesh && FirstPersonBodyMesh->GetStaticMesh()) ? *FirstPersonBodyMesh->GetStaticMesh()->GetName() : TEXT("none"),
		(FirstPersonBodyMesh && FirstPersonBodyMesh->bOnlyOwnerSee) ? TEXT("true") : TEXT("false"),
		FirstPersonBodyMesh ? FirstPersonBodyMesh->GetRelativeLocation().X : 0.0f,
		FirstPersonBodyMesh ? FirstPersonBodyMesh->GetRelativeLocation().Y : 0.0f,
		FirstPersonBodyMesh ? FirstPersonBodyMesh->GetRelativeLocation().Z : 0.0f);
}

bool ACageBirdWhiteboxPawn::ShouldUsePlayerATint() const
{
	if (const ACageBirdPlayerController* CageController = Cast<ACageBirdPlayerController>(GetController()))
	{
		return CageController->bIsPlayerA;
	}
	// On a remote client there is no local PlayerController for a teammate Pawn;
	// the server mirrors the role in this replicated field for tint selection.
	return bReplicatedIsPlayerA;
}

void ACageBirdWhiteboxPawn::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (HasAuthority())
	{
		if (const ACageBirdPlayerController* AuthorityCageController = Cast<ACageBirdPlayerController>(GetController()))
		{
			if (bReplicatedIsPlayerA != AuthorityCageController->bIsPlayerA)
			{
				bReplicatedIsPlayerA = AuthorityCageController->bIsPlayerA;
				UE_LOG(LogTemp, Display,
					TEXT("CageBirdNetRole: Pawn replicated role -> Player=%s Pawn=%s."),
					bReplicatedIsPlayerA ? TEXT("A") : TEXT("B"), *GetName());
				ForceNetUpdate();
			}
		}
	}
	const bool bCurrentRoleA = ShouldUsePlayerATint();
	if (!bPlayerTintApplied || bCurrentRoleA != bPlayerTintRoleIsA)
	{
		ApplyPlayerTint();
	}
	if (!bLookModeConfigured)
	{
		ConfigureLookMode();
	}

	USkeletalMeshComponent* BodyMesh = GetMesh();
	if (!BodyMesh)
	{
		return;
	}

	const bool bMoving = GetVelocity().SizeSquared2D() > FMath::Square(25.0f);
	if (bMoving != bWalkAnimationActive)
	{
		UAnimSequence* NextAnimation = bMoving ? WalkAnimation.Get() : IdleAnimation.Get();
		if (NextAnimation)
		{
			BodyMesh->PlayAnimation(NextAnimation, true);
			bWalkAnimationActive = bMoving;
		}
	}

	// The split FBX is an unrigged static mesh, so it cannot play Walk directly.
	// Add a small speed-driven view-model bob to give walking presence to the
	// owner without moving the camera or changing the capsule movement.
	if (FirstPersonBodyMesh)
	{
		const float Speed2D = GetVelocity().Size2D();
		if (bMoving)
		{
			FirstPersonBobPhase += DeltaSeconds * 10.0f;
		}
		const float BobStrength = FMath::Clamp(Speed2D / 600.0f, 0.0f, 1.0f);
		const float BobZ = bMoving ? FMath::Sin(FirstPersonBobPhase) * 1.6f * BobStrength : 0.0f;
		const float SwayY = bMoving ? FMath::Sin(FirstPersonBobPhase * 0.5f) * 0.9f * BobStrength : 0.0f;
		FirstPersonBodyMesh->SetRelativeLocation(FirstPersonBodyBaseLocation + FVector(0.0f, SwayY, BobZ));
	}
}
