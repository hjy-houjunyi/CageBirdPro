// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class HJY_ALQ : ModuleRules
{
	public HJY_ALQ(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"EnhancedInput",
			"AIModule",
			"StateTreeModule",
			"GameplayStateTreeModule",
			"UMG",
			"Slate"
		});

		PrivateDependencyModuleNames.AddRange(new string[] {
			"Json",
			"PhysicsCore"
		});

		PublicIncludePaths.AddRange(new string[] {
			"HJY_ALQ",
			"HJY_ALQ/Variant_Horror",
			"HJY_ALQ/Variant_Horror/UI",
			"HJY_ALQ/Variant_Shooter",
			"HJY_ALQ/Variant_Shooter/AI",
			"HJY_ALQ/Variant_Shooter/UI",
			"HJY_ALQ/Variant_Shooter/Weapons"
		});

		// Uncomment if you are using Slate UI
		// PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore" });

		// Uncomment if you are using online features
		// PrivateDependencyModuleNames.Add("OnlineSubsystem");

		// To include OnlineSubsystemSteam, add it to the plugins section in your uproject file with the Enabled attribute set to true
	}
}
