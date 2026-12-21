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
		PrivateDependencyModuleNames.AddRange(new string[] { "CoreUObject", "Engine", "Json", "Projects", "RenderCore", "Renderer", "RHI", "Slate", "SlateCore" });

		string Sdk = Path.Combine(Target.ProjectFile.Directory.FullName, "ThirdParty", "DLSS");
		string Library = Path.Combine(Sdk, "lib", "nvsdk_ngx_d.lib");
		string Dll = Path.Combine(Sdk, "bin", "nvngx_dlss.dll");
		// Owner decision 2026-12-12: releases never carry any part of the DLSS SDK (no DLL, no
		// linked library, no NVIDIA marks). Only the editor build of a player who ran scripts/fetch-dlss.ps1
		// (OSDS.exe -game from the editor binaries) uses it; every packaged game target upscales with TSR.
		bool bReleaseBuild = Target.Type != TargetType.Editor;
		bool bHasSdk = !bReleaseBuild && Target.Platform == UnrealTargetPlatform.Win64 && File.Exists(Library) && File.Exists(Dll);
		// Rebuild the rules when the SDK is fetched or removed.
		ExternalDependencies.Add(Library);
		PrivateDefinitions.Add("OSDS_WITH_DLSS=" + (bHasSdk ? "1" : "0"));
		if (!bHasSdk) return;

		PrivateDependencyModuleNames.Add("D3D12RHI");
		AddEngineThirdPartyPrivateStaticDependencies(Target, "DX12");
		PrivateIncludePaths.Add(Path.Combine(Sdk, "include"));
		PublicAdditionalLibraries.Add(Library);

		// The DLL is not staged into any package (see licenses/NVIDIA DLSS.txt, "Release rule").
	}
}
