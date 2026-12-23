// Copyright OSDS contributors. All Rights Reserved.

#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionVertexInterpolator.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/AutomationTest.h"
#include "Environment/OsdsWeather.h"
#include "World/OsdsGrassField.h"
#include "World/OsdsTrees.h"
#include "World/OsdsWind.h"
#include "World/OsdsWorldStreamer.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsTreeStickyTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	/** Sets a console variable at the priority it has, and puts the old value back. */
	struct FHeld
	{
		IConsoleVariable* Var;
		float Was = 0.f;
		explicit FHeld(const TCHAR* Name) : Var(IConsoleManager::Get().FindConsoleVariable(Name)) { if (Var) Was = Var->GetFloat(); }
		~FHeld() { Set(Was); }
		void Set(float Value) { if (Var) Var->SetWithCurrentPriority(Value); }
	};
}

/** The parts of the trees no other code may touch. */
struct FOsdsTreesTestAccess
{
	static bool Build(AOsdsTrees& Trees) { return Trees.BuildMeshes(); }
	static void ScaleChanged(AOsdsTrees& Trees) { Trees.FollowViewScale(); }
	static void MoveEye(AOsdsTrees& Trees, const FVector& Eye) { Trees.MoveEye(Eye); }
	static void ApplyWind(AOsdsTrees& Trees) { Trees.ApplyWind(); }
	static UHierarchicalInstancedStaticMeshComponent* Shrubs(const AOsdsTrees& Trees) { return Trees.ShrubRing; }
	static int32 NumModels(const AOsdsTrees& Trees) { return Trees.ModelRings.Num(); }
	/** Every kind of tree that changes its level, or (bFar) that ends far off. */
	static TArray<UHierarchicalInstancedStaticMeshComponent*> Rings(const AOsdsTrees& Trees, bool bFar)
	{
		TArray<UHierarchicalInstancedStaticMeshComponent*> Out;
		for (int32 i = 0; i < Trees.Rings.Num(); ++i) if (Trees.Rings[i] && (i % 3 == 2) == bFar) Out.Add(Trees.Rings[i]);
		if (!bFar) for (UHierarchicalInstancedStaticMeshComponent* Ring : Trees.ModelRings) Out.Add(Ring);
		return Out;
	}
	static TArray<UHierarchicalInstancedStaticMeshComponent*> ShadowRings(const AOsdsTrees& Trees)
	{
		TArray<UHierarchicalInstancedStaticMeshComponent*> Out;
		for (UHierarchicalInstancedStaticMeshComponent* Ring : Trees.ShadowRings) Out.Add(Ring);
		return Out;
	}
	static const UStaticMesh* ShrubMesh(const AOsdsTrees& Trees) { return Trees.ShrubRing ? Trees.ShrubRing->GetStaticMesh() : nullptr; }
	/** One tree of the first kind in every list a tile may draw it from: how many components stand for it (and how many of those are drawn). */
	static int32 Install(AOsdsTrees& Trees, int32& OutDrawn)
	{
		AOsdsTrees::FTileTrees& Tile = Trees.TileTrees.FindOrAdd(FIntPoint(2, 2));
		for (int32 Level = 0; Level < 3; ++Level) Tile.Lists[Level] = { FTransform(FVector(0.0, 0.0, 0.0)) };
		Trees.InstallTile(Tile, FVector::ZeroVector);
		OutDrawn = 0;
		for (const TWeakObjectPtr<UHierarchicalInstancedStaticMeshComponent>& Part : Tile.Parts) OutDrawn += Part.IsValid() && Part->bRenderInMainPass ? 1 : 0;
		return Tile.Parts.Num();
	}
	static UHierarchicalInstancedStaticMeshComponent* Plant(AOsdsTrees& Trees, UHierarchicalInstancedStaticMeshComponent* Ring)
	{
		AOsdsTrees::FTileTrees& Tile = Trees.TileTrees.FindOrAdd(FIntPoint(1, 1));
		Trees.AddPart(Tile, FVector::ZeroVector, Ring, { FTransform::Identity }, nullptr);
		return Tile.Parts.Num() > 0 ? Tile.Parts.Last().Get() : nullptr;
	}
};

// The sums are OSDS.World.Trees.Sticky's; this asks whether the trees that are drawn use them: the components' own draw
// distances, the numbers in their materials, the copies that stand on a tile, and the kept eye.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTreeStickyWiringTest, "OSDS.World.Trees.StickyWiring", OsdsTreeStickyTest::Flags)
bool FOsdsTreeStickyWiringTest::RunTest(const FString&)
{
	using FAccess = FOsdsTreesTestAccess;
	OsdsTreeStickyTest::FHeld Sticky(TEXT("osds.Trees.Sticky")), StickyM(TEXT("osds.Trees.StickyM")), Steps(TEXT("osds.Start.TreeSteps")), Scale(TEXT("r.ViewDistanceScale")), One(TEXT("osds.Trees.One"));
	if (!TestTrue(TEXT("the switches"), Sticky.Var && StickyM.Var && Steps.Var && Scale.Var && One.Var)) return false;
	One.Set(0.f); // the trees that change their level
	Steps.Set(0.f); // the models at once
	StickyM.Set(6.f);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsTreeStickyTest"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->GetWorldSettings()->NotifyBeginPlay();
	AOsdsWorldStreamer* Streamer = World->SpawnActor<AOsdsWorldStreamer>();
	Streamer->bUseHelper = false;
	Streamer->StartAt(-83.97, 35.47, TEXT("sticky trees")); // the Tail of the Dragon: the models follow the region

	// How far (cm, in the picture) the engine's cut lies past the end of the material's fade: under 0, a tree is cut off part way.
	auto Spare = [](const UHierarchicalInstancedStaticMeshComponent* Ring, float ViewScale)
	{
		float Least = MAX_flt;
		for (int32 i = 0; i < Ring->GetNumMaterials(); ++i)
		{
			UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(Ring->GetMaterial(i));
			if (!M) return -MAX_flt;
			const float In = M->K2_GetScalarParameterValue(TEXT("FadeIn")), InBand = M->K2_GetScalarParameterValue(TEXT("BandIn"));
			const float Out = M->K2_GetScalarParameterValue(TEXT("FadeOut")), OutBand = M->K2_GetScalarParameterValue(TEXT("BandOut"));
			Least = FMath::Min(Least, Ring->InstanceEndCullDistance * ViewScale - (Out + OutBand));
			if (In > 0.f && Ring->InstanceMinDrawDistance > 0) Least = FMath::Min(Least, In - InBand - Ring->InstanceMinDrawDistance * ViewScale);
		}
		return Least;
	};

	for (const bool bSticky : { true, false })
	{
		Sticky.Set(bSticky ? 1.f : 0.f);
		Scale.Set(0.8f); // High
		AOsdsTrees* Trees = World->SpawnActor<AOsdsTrees>();
		if (!TestNotNull(TEXT("the trees"), Trees)) break;
		Trees->Streamer = Streamer;
		if (!TestTrue(TEXT("the tree meshes are built"), FAccess::Build(*Trees))) break;
		if (FAccess::NumModels(*Trees) == 0) AddInfo(TEXT("no tree models in this checkout: our own trees only"));
		const TArray<UHierarchicalInstancedStaticMeshComponent*> Near = FAccess::Rings(*Trees, false), Far = FAccess::Rings(*Trees, true);
		TestTrue(TEXT("there are near and far trees"), Near.Num() > 0 && Far.Num() > 0);
		if (!bSticky)
		{
			for (const UHierarchicalInstancedStaticMeshComponent* Ring : Near)
				TestTrue(TEXT("switched off, as before: cut off before it has faded"), Spare(Ring, 0.8f) < 0.f);
			Trees->Destroy();
			continue;
		}
		TArray<UHierarchicalInstancedStaticMeshComponent*> All = Near;
		All.Append(Far);
		TArray<UHierarchicalInstancedStaticMeshComponent*> Standing;
		for (UHierarchicalInstancedStaticMeshComponent* Ring : All)
		{
			TestTrue(TEXT("High: faded out before the cut, wherever the kept eye is"), Spare(Ring, 0.8f) >= 600.f);
			UHierarchicalInstancedStaticMeshComponent* Part = FAccess::Plant(*Trees, Ring);
			if (TestNotNull(TEXT("a tree stands on a tile"), Part)) Standing.Add(Part);
			for (int32 i = 0; i < Ring->GetNumMaterials(); ++i)
			{
				TArray<FMaterialParameterInfo> Infos;
				TArray<FGuid> Ids;
				if (const UMaterialInterface* M = Ring->GetMaterial(i)) M->GetMaterial()->GetAllVectorParameterInfo(Infos, Ids);
				TestTrue(TEXT("the material knows the kept eye"), Infos.ContainsByPredicate([](const FMaterialParameterInfo& Info) { return Info.Name == TEXT("KeptEye"); }));
			}
		}
		// The menu goes from High to Medium with trees standing.
		Scale.Set(0.6f);
		FAccess::ScaleChanged(*Trees);
		for (const UHierarchicalInstancedStaticMeshComponent* Ring : All) TestTrue(TEXT("Medium: the rings follow"), Spare(Ring, 0.6f) >= 600.f);
		for (const UHierarchicalInstancedStaticMeshComponent* Part : Standing) TestTrue(TEXT("Medium: the trees that stand follow"), Spare(Part, 0.6f) >= 600.f);
		// Driven 50 m, every tree measures from 6 m behind the camera.
		TestTrue(TEXT("asked once a frame"), FWorldDelegates::OnWorldPostActorTick.IsBoundToObject(Trees));
		for (int32 i = 0; i <= 100; ++i) FAccess::MoveEye(*Trees, FVector(50.0 * i, 0.0, 0.0));
		for (const UHierarchicalInstancedStaticMeshComponent* Part : Standing)
		{
			for (int32 i = 0; i < Part->GetNumMaterials(); ++i)
			{
				UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(Part->GetMaterial(i));
				if (TestNotNull(TEXT("its material"), M)) TestEqual(TEXT("the kept eye trails the camera"), M->K2_GetVectorParameterValue(TEXT("KeptEye")).R, -600.f, 26.f);
			}
		}
		Trees->Destroy();
		TestFalse(TEXT("gone with the trees"), FWorldDelegates::OnWorldPostActorTick.IsBoundToObject(Trees));
	}

	Streamer->Destroy();
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

// One shape (osds.Trees.One): the trees that are really built have one ring a kind, no near model, no fade close by, and a
// shadow; one tree is drawn by one component. Switched off, the same tree is drawn by three.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTreeOneWiringTest, "OSDS.World.Trees.OneWiring", OsdsTreeStickyTest::Flags)
bool FOsdsTreeOneWiringTest::RunTest(const FString&)
{
	using FAccess = FOsdsTreesTestAccess;
	OsdsTreeStickyTest::FHeld One(TEXT("osds.Trees.One")), Steps(TEXT("osds.Start.TreeSteps")), Scale(TEXT("r.ViewDistanceScale")), FarShadows(TEXT("osds.Trees.FarShadows"));
	if (!TestTrue(TEXT("the switches"), One.Var && Steps.Var && Scale.Var && FarShadows.Var)) return false;
	TestEqual(TEXT("on from the start"), One.Var->GetDefaultValue(), FString(TEXT("1")));
	Steps.Set(0.f);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsTreeOneTest"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->GetWorldSettings()->NotifyBeginPlay();
	AOsdsWorldStreamer* Streamer = World->SpawnActor<AOsdsWorldStreamer>();
	Streamer->bUseHelper = false;
	Streamer->StartAt(-83.97, 35.47, TEXT("one tree"));
	for (const bool bOne : { true, false })
	{
		One.Set(bOne ? 1.f : 0.f);
		Scale.Set(0.8f); // High
		FarShadows.Set(0.f); // as below Ultra, whatever this PC's preset is
		AOsdsTrees* Trees = World->SpawnActor<AOsdsTrees>();
		if (!TestNotNull(TEXT("the trees"), Trees)) break;
		Trees->Streamer = Streamer;
		if (!TestTrue(TEXT("the tree meshes are built"), FAccess::Build(*Trees))) break;
		int32 Drawn = 0;
		const int32 Parts = FAccess::Install(*Trees, Drawn);
		if (!bOne)
		{
			TestEqual(TEXT("switched off, as before: three components for one tree"), Drawn, 3);
			TestEqual(TEXT("switched off: no copy for the shadows"), FAccess::ShadowRings(*Trees).Num(), 0);
			Trees->Destroy();
			continue;
		}
		TestEqual(TEXT("one component draws the tree"), Drawn, 1);
		TestEqual(TEXT("no near models"), FAccess::NumModels(*Trees), 0);
		TestEqual(TEXT("no nearer levels"), FAccess::Rings(*Trees, false).Num(), 0);
		const TArray<UHierarchicalInstancedStaticMeshComponent*> Kinds = FAccess::Rings(*Trees, true), Shadows = FAccess::ShadowRings(*Trees);
		if (!TestEqual(TEXT("broadleaf and pine, two shapes each"), Kinds.Num(), 4)) break;
		const UStaticMesh* Shrub = FAccess::ShrubMesh(*Trees);
		const UStaticMesh* Broadleaf = Kinds[0]->GetStaticMesh();
		if (TestTrue(TEXT("a mesh for the shrubs and the broadleaf"), Shrub && Broadleaf))
			TestTrue(TEXT("the shrubs, thousands a tile, keep the far crown's fewer triangles"), Shrub->GetNumTriangles(0) < Broadleaf->GetNumTriangles(0));
		for (const float ViewScale : { 0.8f, 0.6f })
		{
			Scale.Set(ViewScale);
			FAccess::ScaleChanged(*Trees);
			for (const UHierarchicalInstancedStaticMeshComponent* Ring : Kinds)
			{
				TestEqual(TEXT("drawn from the camera on"), static_cast<int32>(Ring->InstanceMinDrawDistance), 0);
				for (int32 i = 0; i < Ring->GetNumMaterials(); ++i)
				{
					UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(Ring->GetMaterial(i));
					if (!TestNotNull(TEXT("its material"), M)) continue;
					TestEqual(TEXT("no fade in"), M->K2_GetScalarParameterValue(TEXT("FadeIn")), 0.f);
					const float End = M->K2_GetScalarParameterValue(TEXT("FadeOut")) + M->K2_GetScalarParameterValue(TEXT("BandOut"));
					TestTrue(TEXT("gone just before the cut"), End <= Ring->InstanceEndCullDistance * ViewScale && End > 0.95f * Ring->InstanceEndCullDistance * ViewScale);
				}
			}
			for (const UHierarchicalInstancedStaticMeshComponent* Ring : Shadows)
				TestTrue(TEXT("near shadows follow the setting"), Ring->InstanceEndCullDistance * ViewScale > 3000.f && Ring->InstanceEndCullDistance * ViewScale < 7000.f);
		}
		if (TestFalse(TEXT("no far shadows"), Kinds[0]->CastShadow))
		{
			TestEqual(TEXT("a shadow for every kind"), Shadows.Num(), 4);
			TestEqual(TEXT("and a component that throws it"), Parts, 2);
			for (const UHierarchicalInstancedStaticMeshComponent* Ring : Shadows)
				TestTrue(TEXT("in the shadows only"), Ring->CastShadow && !Ring->bRenderInMainPass && !Ring->bRenderInDepthPass);
		}
		Trees->Destroy();
	}
	Streamer->Destroy();
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

// The wind and the leaf light reach the trees that are really built and those that stand: the engine's switches on the
// components, the numbers in the materials, both ways.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTreeWindWiringTest, "OSDS.World.Trees.WindWiring", OsdsTreeStickyTest::Flags)
bool FOsdsTreeWindWiringTest::RunTest(const FString&)
{
	using FAccess = FOsdsTreesTestAccess;
	OsdsTreeStickyTest::FHeld Wind(TEXT("osds.World.Wind")), Light(TEXT("osds.World.LeafLight")), One(TEXT("osds.Trees.One")), Scale(TEXT("r.ViewDistanceScale")), FarShadows(TEXT("osds.Trees.FarShadows"));
	if (!TestTrue(TEXT("the switches"), Wind.Var && Light.Var && One.Var && Scale.Var && FarShadows.Var)) return false;
	TestEqual(TEXT("wind is on from the start, with still shadows"), Wind.Var->GetDefaultValue(), FString(TEXT("1")));
	TestEqual(TEXT("so is the leaf light"), Light.Var->GetDefaultValue(), FString(TEXT("1")));
	One.Set(1.f);
	Scale.Set(0.8f);
	FarShadows.Set(0.f);
	Wind.Set(1.f);
	Light.Set(1.f);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsTreeWindTest"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->GetWorldSettings()->NotifyBeginPlay();
	AOsdsWorldStreamer* Streamer = World->SpawnActor<AOsdsWorldStreamer>();
	Streamer->bUseHelper = false;
	Streamer->StartAt(-83.97, 35.47, TEXT("windy trees"));
	AOsdsTrees* Trees = World->SpawnActor<AOsdsTrees>();
	Trees->Streamer = Streamer;
	if (TestTrue(TEXT("the tree meshes are built"), FAccess::Build(*Trees)))
	{
		FOsdsWeatherConditions Weather;
		Weather.WindSpeedMs = 8.f;
		Weather.WindGustMs = 13.f;
		Weather.WindFromDeg = 270.f; // from the west: it blows east, +X
		OsdsWind::Update(World, Weather, 0.0, Streamer->GetFrame());
		TArray<UHierarchicalInstancedStaticMeshComponent*> All = FAccess::Rings(*Trees, true);
		TestTrue(TEXT("there are trees"), All.Num() > 0);
		All.Append(FAccess::ShadowRings(*Trees));
		for (int32 i = All.Num() - 1; i >= 0; --i) if (UHierarchicalInstancedStaticMeshComponent* Part = FAccess::Plant(*Trees, All[i])) All.Add(Part);
		if (FAccess::Shrubs(*Trees)) All.Add(FAccess::Shrubs(*Trees));
		for (const int32 Mode : { 1, 2, 0, 1 })
		{
			Wind.Set(static_cast<float>(Mode));
			Light.Set(Mode == 0 ? 0.f : 1.f);
			FAccess::ApplyWind(*Trees);
			OsdsWind::Update(World, Weather, 0.0, Streamer->GetFrame());
			for (const UHierarchicalInstancedStaticMeshComponent* C : All)
			{
				TestEqual(FString::Printf(TEXT("wind %d: cached shadows"), Mode), static_cast<int32>(C->ShadowCacheInvalidationBehavior),
					static_cast<int32>(Mode == 1 ? EShadowCacheInvalidationBehavior::Rigid : EShadowCacheInvalidationBehavior::Auto));
				for (int32 i = 0; i < C->GetNumMaterials(); ++i)
				{
					UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(C->GetMaterial(i));
					if (!TestNotNull(TEXT("its material"), M)) continue;
					TestTrue(TEXT("the material has the wind in it"), OsdsWind::Knows(M));
					const FLinearColor Now = M->K2_GetVectorParameterValue(TEXT("WindNow"));
					TestEqual(TEXT("its switch"), Now.A, static_cast<float>(Mode));
					TestTrue(TEXT("8 m/s, to the east"), FMath::IsNearlyEqual(Now.B, 8.f, 0.01f) && Now.R > 0.99f);
					TestEqual(TEXT("moving shadows only with 2"), Mode == 0 ? 0.f : M->K2_GetVectorParameterValue(TEXT("WindBend")).A, Mode == 2 ? 1.f : 0.f);
					TestTrue(TEXT("leaves flutter"), M->K2_GetVectorParameterValue(TEXT("WindReach")).B > 0.f);
					const float End = M->K2_GetVectorParameterValue(TEXT("WindReach")).G;
					if (Mode == 0) TestEqual(TEXT("off: every tree is worked out, as before"), C->WorldPositionOffsetDisableDistance, 0);
					else TestTrue(TEXT("the engine stops only trees that stand still already"), C->WorldPositionOffsetDisableDistance * 0.8f >= End + 1500.f);
					if (i > 0) TestEqual(TEXT("the leaves' light"), M->K2_GetVectorParameterValue(TEXT("LeafThrough")).A, Mode == 0 ? 0.f : 1.f);
				}
			}
		}
	}
	// The bark's place comes from the vertex, not from the pixel that has the sway in it.
#if WITH_EDITOR
	if (const UMaterial* Bark = AOsdsTrees::BuildBarkMaterial(GetTransientPackage(), NAME_None, RF_Transient, false))
	{
		int32 Interpolators = 0;
		for (const UMaterialExpression* E : Bark->GetExpressions()) Interpolators += E && E->IsA<UMaterialExpressionVertexInterpolator>() ? 1 : 0;
		TestEqual(TEXT("the bark stays on a swaying trunk"), Interpolators, 2);
	}
#endif
	for (const bool bCards : { false, true })
	{
		const UMaterial* Grass = AOsdsGrassField::BuildMaterial(GetTransientPackage(), NAME_None, RF_Transient, bCards);
		TArray<FMaterialParameterInfo> Infos;
		TArray<FGuid> Ids;
		if (Grass) Grass->GetAllVectorParameterInfo(Infos, Ids);
		for (const TCHAR* Name : { TEXT("WindNow"), TEXT("WindField"), TEXT("LeafThrough") })
			TestTrue(TEXT("the grass follows the same gusts"), Infos.ContainsByPredicate([Name](const FMaterialParameterInfo& Info) { return Info.Name == Name; }));
	}
	Trees->Destroy();
	Streamer->Destroy();
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

// A late photograph changes no species beside the car, but does behind the loading picture and far off.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTreeKeptSpeciesTest, "OSDS.World.Trees.KeptSpecies", OsdsTreeStickyTest::Flags)
bool FOsdsTreeKeptSpeciesTest::RunTest(const FString&)
{
	TestFalse(TEXT("50 m from the car a tree stays what it is"), AOsdsTrees::TakesNewSpecies(true, false, 5000.0));
	TestTrue(TEXT("400 m away the photograph decides"), AOsdsTrees::TakesNewSpecies(true, false, 40000.0));
	TestTrue(TEXT("behind the loading picture too"), AOsdsTrees::TakesNewSpecies(true, true, 5000.0));
	TestFalse(TEXT("without a photograph nothing new is known"), AOsdsTrees::TakesNewSpecies(false, true, 40000.0));
	return true;
}

#endif
