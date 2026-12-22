// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/StaticMesh.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCollectionParameter.h"
#include "Materials/MaterialExpressionMaterialFunctionCall.h"
#include "Materials/MaterialFunctionInterface.h"
#include "Materials/MaterialInterface.h"
#include "MaterialShared.h"
#include "StaticParameterSet.h"
#include "RHIGlobals.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Engine/Texture2D.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsSignals.h"
#include "World/OsdsStreetProps.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Modules/ModuleManager.h"

// The CARLA art (CC-BY 4.0, fetched by scripts/fetch-carla.ps1 into Content/Carla): every static mesh must
// load with real materials (no slot falling back to the engine's default material because a parent
// material was not fetched). Writes Saved/CarlaAssets.txt: each mesh, its size and its missing parents.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarlaAssetsTest, "OSDS.World.CarlaAssets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOsdsCarlaAssetsTest::RunTest(const FString& Parameters)
{
	if (!FPaths::DirectoryExists(FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Carla"))))
	{
		AddInfo(TEXT("Content/Carla is not fetched (scripts/fetch-carla.ps1): nothing to check"));
		return true;
	}
	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
	// The models the game places (the catalogue, data/carla/props.json, and the signal parts): loading
	// all 21 GB of the fetched art took over 20 minutes.
	// By default only what ships (the catalogue and the signal parts, about 90 meshes). The full
	// sweep of data/carla/candidates.txt (over 1100 meshes, an hour or more on a cold cache) and the
	// facade texture export run only with OSDS_CARLA_SWEEP=1, when the catalogue is remade.
	const bool bSweep = !FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_CARLA_SWEEP")).IsEmpty();
	TArray<FString> Wanted;
	FString Text;
	if (bSweep && FFileHelper::LoadFileToString(Text, *FPaths::Combine(FPaths::ProjectDir(), TEXT("data"), TEXT("carla"), TEXT("candidates.txt"))))
	{
		Text.ParseIntoArrayLines(Wanted);
	}
	for (const FOsdsCarlaEntry& E : OsdsCarlaCatalog::Entries()) Wanted.AddUnique(E.Path);
	for (const FString& P : AOsdsSignals::CarlaMeshPaths()) Wanted.AddUnique(P);
	TArray<FAssetData> Meshes;
	for (const FString& P : Wanted)
	{
		FAssetData A = Registry.GetAssetByObjectPath(FSoftObjectPath(P));
		if (!A.IsValid()) { UStaticMesh* M = LoadObject<UStaticMesh>(nullptr, *P, nullptr, LOAD_NoWarn | LOAD_Quiet); if (M) A = FAssetData(M); }
		if (A.IsValid()) Meshes.Add(A);
	}
	int32 Good = 0, Bad = 0;
	TArray<FString> Lines;
	for (const FAssetData& A : Meshes)
	{
		UStaticMesh* Mesh = Cast<UStaticMesh>(A.GetAsset());
		if (!Mesh) { ++Bad; Lines.Add(FString::Printf(TEXT("FAIL-LOAD %s"), *A.GetObjectPathString())); continue; }
		TArray<FString> Missing;
		for (const FStaticMaterial& Slot : Mesh->GetStaticMaterials())
		{
			UMaterialInterface* M = Slot.MaterialInterface;
			UMaterial* Base = M ? M->GetMaterial() : nullptr;
			if (!M || !Base || Base == UMaterial::GetDefaultMaterial(MD_Surface)) Missing.Add(M ? M->GetPathName() : TEXT("(none)"));
		}
		const FBox Box = Mesh->GetBoundingBox();
		const FVector Size = Box.GetSize() / 100.0;
		Lines.Add(FString::Printf(TEXT("%s %s %.2fx%.2fx%.2f m min(%.2f,%.2f,%.2f) max(%.2f,%.2f,%.2f) %s"), Missing.IsEmpty() ? TEXT("OK  ") : TEXT("MISS"), *A.GetObjectPathString(),
			Size.X, Size.Y, Size.Z, Box.Min.X / 100.0, Box.Min.Y / 100.0, Box.Min.Z / 100.0, Box.Max.X / 100.0, Box.Max.Y / 100.0, Box.Max.Z / 100.0, *FString::Join(Missing, TEXT(", "))));
		(Missing.IsEmpty() ? Good : Bad)++;
	}
	FFileHelper::SaveStringArrayToFile(Lines, *FPaths::Combine(FPaths::ProjectSavedDir(), bSweep ? TEXT("CarlaAssets.txt") : TEXT("CarlaAssetsShipped.txt")));
	AddInfo(FString::Printf(TEXT("CARLA meshes: %d complete, %d with missing materials (Saved/CarlaAssets.txt)"), Good, Bad));
	UE_LOG(LogTemp, Display, TEXT("CARLAASSETS %d complete, %d missing"), Good, Bad);
	TestEqual(TEXT("every CARLA mesh the game places loads with its materials"), Bad, 0);
	if (!bSweep) return true;
	// The facade albedo textures as PNG (Saved/CarlaTex), to choose and scale them by eye.
	TArray<FAssetData> Textures;
	Registry.ScanPathsSynchronous({ TEXT("/Game/Carla/Static/GenericMaterials/Facade/Textures") }, true);
	Registry.GetAssetsByPath(TEXT("/Game/Carla/Static/GenericMaterials/Facade/Textures"), Textures, true);
	IImageWrapperModule& Wrappers = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	for (const FAssetData& A : Textures)
	{
		if (!A.AssetName.ToString().EndsWith(TEXT("_d"))) continue;
		UTexture2D* T = Cast<UTexture2D>(A.GetAsset());
		if (!T || !T->Source.IsValid() || T->Source.GetFormat() != TSF_BGRA8) continue;
		TArray64<uint8> Mip;
		if (!T->Source.GetMipData(Mip, 0)) continue;
		TSharedPtr<IImageWrapper> Png = Wrappers.CreateImageWrapper(EImageFormat::PNG);
		if (Png->SetRaw(Mip.GetData(), Mip.Num(), T->Source.GetSizeX(), T->Source.GetSizeY(), ERGBFormat::BGRA, 8))
		{
			FFileHelper::SaveArrayToFile(Png->GetCompressed(), *FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("CarlaTex"), A.AssetName.ToString() + TEXT(".png")));
		}
	}
	return true;
}

namespace OsdsCarlaAssetTest
{
	/**
	 * What a material needs to compile and was not fetched, or empty. Only nodes that lead to the material's outputs under
	 * its own static switches count, as in the engine's compiler. CARLA's M_VegetationMaster, the parent of 33 plant
	 * materials, calls MF_WorldspaceColorVariation, where two calls to functions that do not exist feed nothing: a list of
	 * all nodes calls every bush broken, and they compile and draw with a renderer.
	 */
	FString MissingPart(UMaterialInterface* M)
	{
		UMaterial* Base = M ? M->GetMaterial() : nullptr;
		if (!Base) return TEXT("no material");
		FStaticParameterSet Switches;
		M->GetStaticParameterValues(Switches);
		// The values are the composed ones, but the flag is set only for the instance's own, not for its parent's, and the walk skips the rest.
		for (FStaticSwitchParameter& Switch : Switches.StaticSwitchParameters) Switch.bOverride = true;
		TArray<UMaterialExpression*> Used;
		Base->GetAllReferencedExpressions(Used, &Switches, ERHIFeatureLevel::Num, EMaterialQualityLevel::Num, ERHIShadingPath::Num, true);
		for (const UMaterialExpression* Node : Used)
		{
			if (const UMaterialExpressionMaterialFunctionCall* Call = Cast<UMaterialExpressionMaterialFunctionCall>(Node); Call && !Call->MaterialFunction) return TEXT("calls a material function that is not here");
			if (const UMaterialExpressionCollectionParameter* Shared = Cast<UMaterialExpressionCollectionParameter>(Node); Shared && !Shared->Collection) return TEXT("reads a parameter collection that is not here");
		}
		return FString();
	}
}

// What the game draws as instances needs a material that can: without the instancing flag, or with a material
// that does not compile, the engine draws its default grey, and a packaged game cannot set the flag. Checked for
// every catalogue model (its CARLA material, or the maps its row names for the game's own prop material) and the
// traffic signals' maps.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsNoGreyPropsTest, "OSDS.World.CarlaAssets.NoGrey",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOsdsNoGreyPropsTest::RunTest(const FString& Parameters)
{
	if (!FPaths::DirectoryExists(FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Carla"))))
	{
		AddInfo(TEXT("Content/Carla is not fetched (scripts/fetch-carla.ps1): nothing to check"));
		return true;
	}
	// Without a renderer (check.ps1 runs with -nullrhi) the engine compiles no material, so there are no errors to read. The
	// known causes, a function or a parameter collection that was not fetched, are looked for in the nodes the material uses either way.
	const bool bCompiles = FApp::CanEverRender();
	if (!bCompiles) AddWarning(TEXT("no renderer: missing material functions and parameter collections are checked, other compile errors are not (run this test once in an editor with a renderer)"));
	auto Fault = [bCompiles](UMaterialInterface* M) -> FString
	{
		const UMaterial* Base = M ? M->GetMaterial() : nullptr;
		if (!Base || Base == UMaterial::GetDefaultMaterial(MD_Surface)) return TEXT("no material");
		if (!M->GetUsageByFlag(MATUSAGE_InstancedStaticMeshes)) return TEXT("no instancing flag");
		const FString Missing = OsdsCarlaAssetTest::MissingPart(M);
		if (!Missing.IsEmpty()) return Missing;
		if (!bCompiles) return FString();
		FMaterialResource* Resource = M->GetMaterialResource(GMaxRHIShaderPlatform);
		if (!Resource) return TEXT("nothing to draw with (no material resource)");
		Resource->FinishCompilation();
		if (!Resource->GetCompileErrors().IsEmpty()) return TEXT("does not compile: ") + Resource->GetCompileErrors()[0];
		return FString();
	};
	// The check can fail: two materials that a renderer refuses for these causes (neither is in the catalogue).
	for (const TCHAR* Path : { TEXT("/Game/Carla/Static/Vegetation/Bushes/IndividualComponents/Materials/HedgeBush/M_HedgeBush01_Leaf.M_HedgeBush01_Leaf"),
		TEXT("/Game/Carla/Static/Vegetation/Grass/GenericComponents/Grass/M_FoliageMaster.M_FoliageMaster") })
	{
		UMaterialInterface* Broken = LoadObject<UMaterialInterface>(nullptr, Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (Broken) TestFalse(FString::Printf(TEXT("%s is known to miss a part"), *GetNameSafe(Broken)), OsdsCarlaAssetTest::MissingPart(Broken).IsEmpty());
	}
	const TArray<FOsdsCarlaEntry>& All = OsdsCarlaCatalog::Entries();
	int32 OwnSets = 0;
	for (int32 i = 0; i < All.Num(); ++i)
	{
		const FOsdsCarlaEntry& E = All[i];
		if (E.bFurniture) continue; // OSDS.World.StreetProps.Lookup
		if (!E.Textures.IsEmpty())
		{
			++OwnSets;
			const FString Why = Fault(OsdsStreetProps::OwnMaterial(E.Textures, E.Rough, E.Metal));
			TestTrue(FString::Printf(TEXT("%s: its own maps on the prop material (%s)"), *E.Key, *Why), Why.IsEmpty());
			continue;
		}
		UStaticMesh* Mesh = OsdsCarlaCatalog::Mesh(i);
		if (!Mesh) continue; // OSDS.World.CarlaAssets
		for (const FStaticMaterial& Slot : Mesh->GetStaticMaterials())
		{
			const FString Why = Fault(Slot.MaterialInterface);
			TestTrue(FString::Printf(TEXT("%s: %s can draw as instances (%s)"), *E.Key, *GetNameSafe(Slot.MaterialInterface), *Why), Why.IsEmpty());
		}
	}
	AddInfo(FString::Printf(TEXT("%d of %d catalogue models take the prop material with their own maps"), OwnSets, All.Num()));
	for (const bool bOnGround : { true, false })
	{
		const FString Why = Fault(OsdsStreetProps::OwnMaterial(AOsdsSignals::CarlaMaps(), 0.6, 0.0, bOnGround));
		TestTrue(FString::Printf(TEXT("traffic signal poles and arms: their own maps on the prop material (%s)"), *Why), Why.IsEmpty());
	}
	// The rocks, billboards, flag, barrels and arrow board whose CARLA material is known to fail.
	if (OsdsCarlaCatalog::MapEntries() > 0) TestTrue(TEXT("the map names the maps of models CARLA's material cannot draw"), OwnSets >= 24);
	return true;
}

#endif
