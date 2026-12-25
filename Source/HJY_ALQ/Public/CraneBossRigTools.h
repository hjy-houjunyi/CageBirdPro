// Editor-side helper for the HJY_ALQ crane Boss rig. Does not change gameplay code or maps.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "CraneBossRigTools.generated.h"

class UPhysicsAsset;
class USkeletalMesh;

UCLASS()
class HJY_ALQ_API UCraneBossRigTools : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/**
	 * Replace the auto-imported PhysicsAsset bodies with the six simplified kinematic bodies
	 * described by the JSON plan (capsules + two convex wing hulls). No constraints are added.
	 * Shapes are expressed in rest-pose mesh/component space and converted into bone-local space.
	 */
	UFUNCTION(BlueprintCallable, Category = "ALQ|BossRig")
	static bool ConfigureCranePhysicsAsset(UPhysicsAsset* PhysicsAsset, USkeletalMesh* SkeletalMesh, const FString& PlanFile);

	/** JSON summary of bodies/types/shapes/constraints for the read-only Python audit. */
	UFUNCTION(BlueprintCallable, Category = "ALQ|BossRig")
	static FString DescribeCranePhysicsAsset(UPhysicsAsset* PhysicsAsset);
};
