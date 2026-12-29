// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class CKSharedTypes : ModuleRules
{
	public CKSharedTypes(ReadOnlyTargetRules Target) : base(Target)
	{
		if (Target.Version.MajorVersion < 5 || (Target.Version.MajorVersion == 5 && Target.Version.MinorVersion < 9))
		{
			throw new BuildException("This version of CrowdySDK needs Unreal Engine 5.9 or newer, and this engine is {0}.{1}. Move the project to 5.9, or use CrowdySDK 2.34.0, the last version for 5.8.",
				Target.Version.MajorVersion, Target.Version.MinorVersion);
		}

		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
		PrecompileForTargets = PrecompileTargetsType.Any;
		bUsePrecompiled = false;
		PublicIncludePaths.AddRange(
			new string[] {
				// ... add public include paths required here ...
			}
			);
				
		
		PrivateIncludePaths.AddRange(
			new string[] {
				// ... add other private include paths required here ...
			}
			);
			
		
		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"ProceduralMeshComponent",
				// ... add other public dependencies that you statically link with here ...
			}
			);
			
		
		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"CoreUObject",
				"Engine",
				"Slate",
				"SlateCore",
				// ... add private dependencies that you statically link with here ...	
			}
			);
		
		
		DynamicallyLoadedModuleNames.AddRange(
			new string[]
			{
				// ... add any modules that your module loads dynamically here ...
			}
			);
	}
}
