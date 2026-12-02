// Copyright OSDS contributors. All Rights Reserved.

using System;
using System.IO;
using UnrealBuildTool;

// DLSS Super Resolution through NVIDIA's NGX SDK, plugged into the engine's third-party temporal
// upscaler interface (docs/unreal-building.md, "DLSS"). The SDK is not in git:
// scripts/fetch-dlss.ps1 puts it in ThirdParty/DLSS. Without it the module builds empty and every
// preset upscales with TSR.
public class OsdsUpscaler : ModuleRules
{
	public OsdsUpscaler(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] { "Core" });
		PrivateDependencyModuleNames.AddRange(new string[] { "CoreUObject", "Engine", "Projects", "RenderCore", "Renderer", "RHI" });

		string Sdk = Path.Combine(Target.ProjectFile.Directory.FullName, "ThirdParty", "DLSS");
		string Library = Path.Combine(Sdk, "lib", "nvsdk_ngx_d.lib");
		string Dll = Path.Combine(Sdk, "bin", "nvngx_dlss.dll");
		bool bHasSdk = Target.Platform == UnrealTargetPlatform.Win64 && File.Exists(Library) && File.Exists(Dll);
		// Rebuild the rules when the SDK is fetched or removed.
		ExternalDependencies.Add(Library);
		PrivateDefinitions.Add("OSDS_WITH_DLSS=" + (bHasSdk ? "1" : "0"));
		if (!bHasSdk) return;

		PrivateDependencyModuleNames.Add("D3D12RHI");
		AddEngineThirdPartyPrivateStaticDependencies(Target, "DX12");
		PrivateIncludePaths.Add(Path.Combine(Sdk, "include"));
		PublicAdditionalLibraries.Add(Library);

		// A packaged game carries NVIDIA's DLL only when asked: distributing it brings the SDK
		// licence's attribution terms (licenses/NVIDIA DLSS.txt), which the Owner decides.
		if (Target.Type != TargetType.Editor && Environment.GetEnvironmentVariable("OSDS_SHIP_DLSS") == "1")
		{
			RuntimeDependencies.Add("$(TargetOutputDir)/nvngx_dlss.dll", Dll);
			RuntimeDependencies.Add("$(TargetOutputDir)/nvngx_dlss.license.txt", Path.Combine(Sdk, "bin", "nvngx_dlss.license.txt"), StagedFileType.NonUFS);
		}
	}
}
