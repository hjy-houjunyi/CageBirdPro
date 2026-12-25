// Editor-side helper for the HJY_ALQ crane Boss rig. Does not change gameplay code or maps.
#include "CraneBossRigTools.h"

#include "AnimationRuntime.h"
#include "Animation/Skeleton.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Misc/FileHelper.h"
#include "PhysicsEngine/AggregateGeom.h"
#include "BodySetupEnums.h"
#include "PhysicsEngine/ConvexElem.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PhysicsEngine/SphylElem.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	bool ReadVec3(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, FVector& Out)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Obj.IsValid() || !Obj->TryGetArrayField(Field, Values) || Values == nullptr || Values->Num() < 3)
		{
			return false;
		}
		Out = FVector((*Values)[0]->AsNumber(), (*Values)[1]->AsNumber(), (*Values)[2]->AsNumber());
		return true;
	}

	bool GetRefComponentTransforms(const USkeletalMesh* SkeletalMesh, TArray<FTransform>& OutComponent)
	{
		if (!SkeletalMesh)
		{
			return false;
		}
		const FReferenceSkeleton& RefSkeleton = SkeletalMesh->GetRefSkeleton();
		if (RefSkeleton.GetNum() == 0)
		{
			return false;
		}
		// GetRefBonePose() validates the ref skeleton. Copy into a local array because
		// FillUpComponentSpaceTransforms takes a view of a const array.
		TArray<FTransform> Local = RefSkeleton.GetRefBonePose();
		OutComponent.Reset();
		FAnimationRuntime::FillUpComponentSpaceTransforms(RefSkeleton, Local, OutComponent);
		return OutComponent.Num() == RefSkeleton.GetNum();
	}
}

bool UCraneBossRigTools::ConfigureCranePhysicsAsset(UPhysicsAsset* PhysicsAsset, USkeletalMesh* SkeletalMesh, const FString& PlanFile)
{
	if (!PhysicsAsset || !SkeletalMesh)
	{
		UE_LOG(LogTemp, Error, TEXT("[CraneBossRigTools] Null PhysicsAsset or SkeletalMesh"));
		return false;
	}

	FString JsonText;
	if (!FFileHelper::LoadFileToString(JsonText, *PlanFile))
	{
		UE_LOG(LogTemp, Error, TEXT("[CraneBossRigTools] Cannot read plan: %s"), *PlanFile);
		return false;
	}
	TSharedPtr<FJsonObject> RootObject;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
	if (!FJsonSerializer::Deserialize(Reader, RootObject) || !RootObject.IsValid())
	{
		UE_LOG(LogTemp, Error, TEXT("[CraneBossRigTools] Cannot parse plan JSON: %s"), *PlanFile);
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>* JsonBodies = nullptr;
	if (!RootObject->TryGetArrayField(TEXT("bodies"), JsonBodies) || JsonBodies == nullptr)
	{
		UE_LOG(LogTemp, Error, TEXT("[CraneBossRigTools] Plan has no bodies array"));
		return false;
	}

	TArray<FTransform> ComponentTransforms;
	if (!GetRefComponentTransforms(SkeletalMesh, ComponentTransforms))
	{
		return false;
	}
	const FReferenceSkeleton& RefSkeleton = SkeletalMesh->GetRefSkeleton();

	PhysicsAsset->Modify();
	for (USkeletalBodySetup* OldBody : PhysicsAsset->SkeletalBodySetups)
	{
		if (OldBody)
		{
			OldBody->MarkAsGarbage();
		}
	}
	PhysicsAsset->SkeletalBodySetups.Reset();
	// The auto-imported asset comes with a joint; this rig intentionally uses no ragdoll constraints.
	PhysicsAsset->ConstraintSetup.Reset();
	PhysicsAsset->BoundsBodies.Reset();

	int32 Added = 0;
	for (const TSharedPtr<FJsonValue>& Value : *JsonBodies)
	{
		const TSharedPtr<FJsonObject> BodyObj = Value.IsValid() ? Value->AsObject() : nullptr;
		if (!BodyObj.IsValid())
		{
			continue;
		}
		FString BoneName, Shape;
		if (!BodyObj->TryGetStringField(TEXT("bone"), BoneName) || !BodyObj->TryGetStringField(TEXT("shape"), Shape))
		{
			return false;
		}
		const int32 BoneIndex = RefSkeleton.FindBoneIndex(FName(*BoneName));
		if (BoneIndex == INDEX_NONE || !ComponentTransforms.IsValidIndex(BoneIndex))
		{
			UE_LOG(LogTemp, Error, TEXT("[CraneBossRigTools] Unknown body bone: %s"), *BoneName);
			return false;
		}
		const FTransform& BoneComp = ComponentTransforms[BoneIndex];

		USkeletalBodySetup* Body = NewObject<USkeletalBodySetup>(PhysicsAsset, NAME_None, RF_Transactional);
		Body->BoneName = FName(*BoneName);
		Body->PhysicsType = PhysType_Kinematic;
		Body->CollisionTraceFlag = CTF_UseSimpleAsComplex;
		Body->CollisionReponse = EBodyCollisionResponse::BodyCollision_Enabled;
		Body->bConsiderForBounds = true;

		if (Shape == TEXT("capsule"))
		{
			FVector Center, Direction;
			double Radius = 0.0, Length = 0.0;
			if (!ReadVec3(BodyObj, TEXT("center"), Center) || !ReadVec3(BodyObj, TEXT("direction"), Direction)
				|| !BodyObj->TryGetNumberField(TEXT("radius"), Radius) || !BodyObj->TryGetNumberField(TEXT("length"), Length))
			{
				UE_LOG(LogTemp, Error, TEXT("[CraneBossRigTools] Bad capsule plan for %s"), *BoneName);
				return false;
			}
			FKSphylElem Capsule;
			Capsule.Center = BoneComp.InverseTransformPosition(Center);
			const FQuat WorldRotation = FRotationMatrix::MakeFromZ(Direction.GetSafeNormal()).ToQuat();
			Capsule.Rotation = (BoneComp.GetRotation().Inverse() * WorldRotation).Rotator();
			Capsule.Radius = static_cast<float>(Radius);
			Capsule.Length = static_cast<float>(Length);
			Body->AggGeom.SphylElems.Add(Capsule);
		}
		else if (Shape == TEXT("convex"))
		{
			const TArray<TSharedPtr<FJsonValue>>* Points = nullptr;
			if (!BodyObj->TryGetArrayField(TEXT("points"), Points) || Points == nullptr || Points->Num() < 4)
			{
				UE_LOG(LogTemp, Error, TEXT("[CraneBossRigTools] Bad convex plan for %s"), *BoneName);
				return false;
			}
			FKConvexElem Hull;
			for (const TSharedPtr<FJsonValue>& PointValue : *Points)
			{
				const TArray<TSharedPtr<FJsonValue>>* P = nullptr;
				if (!PointValue.IsValid() || !PointValue->TryGetArray(P) || P == nullptr || P->Num() < 3)
				{
					continue;
				}
				const FVector WorldPoint((*P)[0]->AsNumber(), (*P)[1]->AsNumber(), (*P)[2]->AsNumber());
				Hull.VertexData.Add(BoneComp.InverseTransformPosition(WorldPoint));
			}
			if (Hull.VertexData.Num() < 4)
			{
				UE_LOG(LogTemp, Error, TEXT("[CraneBossRigTools] Convex hull needs >=4 points for %s"), *BoneName);
				return false;
			}
			Hull.UpdateElemBox();
			Body->AggGeom.ConvexElems.Add(Hull);
		}
		else
		{
			UE_LOG(LogTemp, Error, TEXT("[CraneBossRigTools] Unknown shape '%s' for %s"), *Shape, *BoneName);
			return false;
		}

		Body->InvalidatePhysicsData();
		PhysicsAsset->SkeletalBodySetups.Add(Body);
		++Added;
	}

	PhysicsAsset->UpdateBodySetupIndexMap();
	PhysicsAsset->UpdateBoundsBodiesArray();
#if WITH_EDITORONLY_DATA
	PhysicsAsset->PreviewSkeletalMesh = SkeletalMesh;
#endif
#if WITH_EDITOR
	PhysicsAsset->RefreshPhysicsAssetChange();
#endif
	PhysicsAsset->MarkPackageDirty();
	UE_LOG(LogTemp, Display, TEXT("[CraneBossRigTools] Configured %d kinematic bodies (0 constraints)."), Added);
	return Added > 0;
}

FString UCraneBossRigTools::DescribeCranePhysicsAsset(UPhysicsAsset* PhysicsAsset)
{
	if (!PhysicsAsset)
	{
		return TEXT("{\"error\":\"null physics asset\"}");
	}
	FString Out = TEXT("{\"bodies\":[");
	for (int32 Index = 0; Index < PhysicsAsset->SkeletalBodySetups.Num(); ++Index)
	{
		const USkeletalBodySetup* Body = PhysicsAsset->SkeletalBodySetups[Index];
		if (!Body)
		{
			continue;
		}
		if (Index > 0)
		{
			Out += TEXT(",");
		}
		Out += FString::Printf(
			TEXT("{\"bone\":\"%s\",\"physics_type\":%d,\"sphyl\":%d,\"convex\":%d,\"sphere\":%d,\"box\":%d,\"sample_radius\":%.2f,\"sample_length\":%.2f}"),
			*Body->BoneName.ToString(),
			static_cast<int32>(Body->PhysicsType.GetValue()),
			Body->AggGeom.SphylElems.Num(),
			Body->AggGeom.ConvexElems.Num(),
			Body->AggGeom.SphereElems.Num(),
			Body->AggGeom.BoxElems.Num(),
			Body->AggGeom.SphylElems.Num() > 0 ? Body->AggGeom.SphylElems[0].Radius : 0.0f,
			Body->AggGeom.SphylElems.Num() > 0 ? Body->AggGeom.SphylElems[0].Length : 0.0f);
	}
#if WITH_EDITORONLY_DATA
	const FString PreviewPath = PhysicsAsset->PreviewSkeletalMesh ? PhysicsAsset->PreviewSkeletalMesh->GetPathName() : FString();
#else
	const FString PreviewPath;
#endif
	Out += FString::Printf(TEXT("],\"constraint_count\":%d,\"preview_skeletal_mesh\":\"%s\"}"), PhysicsAsset->ConstraintSetup.Num(), *PreviewPath.ReplaceCharWithEscapedChar());
	return Out;
}
