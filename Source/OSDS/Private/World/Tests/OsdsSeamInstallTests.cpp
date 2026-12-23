// Copyright OSDS contributors. All Rights Reserved.

#include "Async/TaskGraphInterfaces.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "UObject/UObjectGlobals.h"
#include "World/OsdsBrush.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRealWater.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsWorldSubsystem.h"
#include "World/OsdsWorldResources.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldTile.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsSeamInstallTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	double TileSizeM() { return FOsdsWorldFrame::ForPlace(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat).TileSizeM; }

	TSharedRef<FOsdsTileBuild> BuildWith(const FIntPoint& Tile, double Side, const TMap<FIntPoint, TSharedPtr<FOsdsTileBuild>>& Done)
	{
		FOsdsTileData Data;
		FString Error;
		OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(Tile), Data, Error);
		const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(Tile, Side, [&Done](const FIntPoint& T) -> const FOsdsTileBuild*
		{
			const TSharedPtr<FOsdsTileBuild>* Found = Done.Find(T);
			return Found ? Found->Get() : nullptr;
		});
		return OsdsTileBuilder::Build(Data, Side, Contracts);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSeamBankingTest, "OSDS.World.SeamBanking", OsdsSeamInstallTest::Flags)
bool FOsdsSeamBankingTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSeamInstallTest;
	// The start tile, then its east and south neighbours built to its contracts.
	const double Side = TileSizeM();
	const FIntPoint Start(18180, 27908);
	TMap<FIntPoint, TSharedPtr<FOsdsTileBuild>> Done;
	Done.Add(Start, BuildWith(Start, Side, Done));
	int32 Pairs = 0, Lifts = 0;
	double WorstBank = 0.0, WorstGrade = 0.0;
	for (const FIntPoint Step : { FIntPoint(1, 0), FIntPoint(0, 1), FIntPoint(-1, 0), FIntPoint(0, -1) })
	{
		const FIntPoint Next = Start + Step;
		if (!OsdsTileData::HasBundledTile(Next)) continue;
		const TSharedRef<FOsdsTileBuild> B = BuildWith(Next, Side, Done);
		const FOsdsTileBuild& A = *Done[Start];
		const FVector2d Shift(Step.X * Side, Step.Y * Side);
		for (const FOsdsRibbon& RB : B->Roads.Ribbons)
		{
			for (int32 End = 0; End < 2; ++End)
			{
				if (!(End == 0 ? RB.bStartOnBoundary : RB.bEndOnBoundary)) continue;
				const FOsdsRibbonStation& SB = End == 0 ? RB.St[0] : RB.St.Last();
				// The same point on the start tile.
				const FVector2d OnA = SB.C + Shift;
				for (const FOsdsRibbon& RA : A.Roads.Ribbons)
				{
					for (int32 EndA = 0; EndA < 2; ++EndA)
					{
						if (!(EndA == 0 ? RA.bStartOnBoundary : RA.bEndOnBoundary)) continue;
						const FOsdsRibbonStation& SA = EndA == 0 ? RA.St[0] : RA.St.Last();
						if (FVector2d::Distance(SA.C, OnA) > 0.05 || FMath::Abs(FVector2d::DotProduct(SA.T, SB.T)) < 0.7) continue;
						++Pairs;
						// The seam section stores the banking it has, the same seen from either side.
						const double Sign = FVector2d::DotProduct(SA.T, SB.T) >= 0.0 ? 1.0 : -1.0;
						// The cross-slope as built (edge heights), which is what the tyres meet.
						const double XA = (SA.HL - SA.HR) / (2.0 * FMath::Max(SA.HalfW, 0.1)), XB = (SB.HL - SB.HR) / (2.0 * FMath::Max(SB.HalfW, 0.1));
						WorstBank = FMath::Max(WorstBank, FMath::Abs(XA - Sign * XB));
					}
				}
			}
		}
		Done.Add(Next, B);
	}
	// Seam pins change the grade by 1 % at most: the profile's slope near an uncontracted end
	// on the start tile differs from the slope 60 m in by no more than the lift allows.
	for (const FOsdsRibbon& R : Done[Start]->Roads.Ribbons)
	{
		for (int32 k = 1; k < R.St.Num(); ++k)
		{
			const double Ds = R.St[k].S - R.St[k - 1].S;
			if (Ds < 1.0) continue;
			const double FromEnd = FMath::Min(R.St[k].S - R.St[0].S, R.St.Last().S - R.St[k].S);
			if (FromEnd > 30.0) continue;
			if (!(R.bStartOnBoundary || R.bEndOnBoundary)) continue;
			++Lifts;
			WorstGrade = FMath::Max(WorstGrade, FMath::Abs(R.St[k].Z - R.St[k - 1].Z) / Ds);
		}
	}
	AddInfo(FString::Printf(TEXT("%d seam pairs, worst banking mismatch %.5f; worst grade within 30 m of a seam %.3f over %d steps"), Pairs, WorstBank, WorstGrade, Lifts));
	TestTrue(TEXT("seams found"), Pairs > 3);
	// Contracted ends meet exactly; an end whose neighbour found no contract (a corner, a
	// split) is solved on each side alone and may differ by about a centimetre at the edges.
	TestTrue(FString::Printf(TEXT("the banking meets across the seam (%.5f)"), WorstBank), WorstBank < 3e-3);
	TestTrue(FString::Printf(TEXT("no steep pin ramp at a seam (%.3f)"), WorstGrade), WorstGrade < 0.12);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStepInstallTest, "OSDS.World.StepInstall", OsdsSeamInstallTest::Flags)
bool FOsdsStepInstallTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSeamInstallTest;
	// A tile installed without the drawn resources (headless) is complete at once; its
	// collision is there after one install.
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsStepInstallTest"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->GetWorldSettings()->NotifyBeginPlay();
	{
		const double Side = TileSizeM();
		TMap<FIntPoint, TSharedPtr<FOsdsTileBuild>> None;
		const TSharedRef<FOsdsTileBuild> Build = BuildWith(FIntPoint(18180, 27908), Side, None);
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AOsdsWorldTile* Tile = World->SpawnActor<AOsdsWorldTile>(AOsdsWorldTile::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		Tile->Install(Build, nullptr, nullptr, false);
		TestFalse(TEXT("headless: no steps left after the install"), Tile->HasPendingInstall());
		FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
		TestTrue(TEXT("headless: collision ready"), Tile->IsCollisionReady());
		// ContinueInstall with nothing left does nothing.
		TestTrue(TEXT("nothing to continue"), Tile->ContinueInstall(5.0) < 5.0);
		Tile->Destroy();

		// With the world's resources the install is staged: steps remain, the tile is not
		// collision-ready until its collision step has run, and each ContinueInstall runs at least one.
		UOsdsWorldResources* Resources = NewObject<UOsdsWorldResources>();
		Resources->AddToRoot();
		Resources->Initialise();
		// Rain that came before the tile: its materials take it in the install, and later rain and sharper photographs find them in the list.
		FOsdsSurfaceWeather Rain;
		Rain.Wet = 0.4f;
		TestEqual(TEXT("rain with no tile writes nothing"), Resources->SetSurfaceWeather(Rain), 0);
		AOsdsWorldTile* Staged = World->SpawnActor<AOsdsWorldTile>(AOsdsWorldTile::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		Staged->Install(BuildWith(FIntPoint(18180, 27908), Side, None), Resources, nullptr, false);
		TestTrue(TEXT("staged: steps remain after the install"), Staged->HasPendingInstall());
		if (TestEqual(TEXT("staged: one material a layer"), Staged->Materials.Num(), static_cast<int32>(EOsdsTileLayer::Count)))
		{
			for (int32 Layer = 0; Layer < Staged->Materials.Num(); ++Layer)
			{
				int32 Listed = 0;
				Resources->ForEachLayerInstance(static_cast<EOsdsTileLayer>(Layer), [&](UMaterialInstanceDynamic& M) { Listed += &M == Staged->Materials[Layer].Get() ? 1 : 0; });
				// Real water (osds.World.RealWater) is not: UOsdsRealWater moves its level, and one level needs one writer.
				UMaterialInterface* RealWater = OsdsRealWater::Material();
				const bool bRealWater = RealWater && Layer == static_cast<int32>(EOsdsTileLayer::Water) && Staged->Materials[Layer]->GetBaseMaterial() == RealWater->GetBaseMaterial();
				TestEqual(FString::Printf(TEXT("staged: layer %d is in the list"), Layer), Listed, bRealWater ? 0 : 1);
			}
			float Wet = -1.f;
			Staged->Materials[static_cast<int32>(EOsdsTileLayer::Asphalt)]->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Wet")), Wet);
			TestEqual(TEXT("staged: the road is wet from the start"), Wet, 0.4f);
			Rain.Wet = 0.8f;
			TestEqual(TEXT("staged: more rain reaches the five wet layers"), Resources->SetSurfaceWeather(Rain), 5);
			// The daylight and the lamps go to every layer that reads them, and to no other.
			auto Read = [&](int32 Layer, const TCHAR* Name)
			{
				float Value = -1.f;
				Staged->Materials[Layer]->GetScalarParameterValue(FMaterialParameterInfo(Name), Value);
				return Value;
			};
			// Which layers read them is asked of the saved materials (OSDS.World.SavedMaterials holds those to the code): a run
			// without graphics gives every layer the engine's default material, which reads nothing.
			auto Reads = [&](int32 Layer, const TCHAR* Name)
			{
				TArray<FMaterialParameterInfo> Infos;
				TArray<FGuid> Ids;
				if (const UMaterialInterface* Saved = LoadObject<UMaterialInterface>(nullptr, *OsdsWorldMaterials::AssetPath(static_cast<EOsdsTileLayer>(Layer)))) Saved->GetAllScalarParameterInfo(Infos, Ids);
				return Infos.ContainsByPredicate([Name](const FMaterialParameterInfo& Info) { return Info.Name == Name; });
			};
			Staged->SetLightsOn(0.5f, 0.4f);
			int32 DayLayers = 0;
			for (int32 Layer = 0; Layer < Staged->Materials.Num(); ++Layer)
			{
				if (Reads(Layer, TEXT("Lights"))) TestEqual(FString::Printf(TEXT("staged: layer %d has the lamps"), Layer), Read(Layer, TEXT("Lights")), 0.5f);
				if (!Reads(Layer, TEXT("Day"))) continue;
				++DayLayers;
				TestEqual(FString::Printf(TEXT("staged: layer %d has the daylight"), Layer), Read(Layer, TEXT("Day")), 0.4f);
			}
			TestTrue(TEXT("staged: the walls read the daylight"), DayLayers > 0);
			Staged->SetLightsOn(0.5f, 0.405f);
			TestEqual(TEXT("staged: a step nobody sees is not sent"), Read(static_cast<int32>(EOsdsTileLayer::Building), TEXT("Day")), 0.4f);
		}
		TestFalse(TEXT("staged: not collision-ready before the collision step"), Staged->IsCollisionReady());
		int32 Steps = 0;
		while (Staged->HasPendingInstall() && Steps < 100)
		{
			Staged->ContinueInstall(0.0); // a zero budget still runs one step
			++Steps;
		}
		AddInfo(FString::Printf(TEXT("%d install steps"), Steps));
		TestTrue(TEXT("staged: several steps (collision sections, one cook, palms, signs)"), Steps >= 3 && Steps < 100);
		FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
		TestTrue(TEXT("staged: collision ready once the steps are done"), Staged->IsCollisionReady());
		Staged->Destroy();

		// A step that waits for its models goes behind the others, and holds back neither the tile's collision nor the next tile.
		AOsdsWorldTile* Waiting = World->SpawnActor<AOsdsWorldTile>(AOsdsWorldTile::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		Waiting->Install(BuildWith(FIntPoint(18180, 27908), Side, None), Resources, nullptr, false);
		bool bLoaded = false, bLater = false;
		Waiting->AddInstallStep([&bLoaded]() { return bLoaded; });
		Waiting->AddInstallStep([&bLater]() { bLater = true; return true; });
		TestTrue(TEXT("waiting: work to do at first"), Waiting->HasInstallWork());
		TestFalse(TEXT("waiting: not collision-ready before the collision step"), Waiting->IsCollisionReady());
		for (int32 i = 0; i < 200 && Waiting->HasInstallWork(); ++i) Waiting->ContinueInstall(0.0);
		FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
		TestTrue(TEXT("waiting: the step behind it ran"), bLater);
		TestTrue(TEXT("waiting: the step itself is still there"), Waiting->HasPendingInstall());
		TestFalse(TEXT("waiting: the next tile may go in"), Waiting->HasInstallWork());
		TestTrue(TEXT("waiting: collision ready all the same"), Waiting->IsCollisionReady());
		TestTrue(TEXT("waiting: one look a call, no spinning"), Waiting->ContinueInstall(1000.0) < 500.0);
		bLoaded = true;
		Waiting->ContinueInstall(0.0);
		TestFalse(TEXT("waiting: done once its models are there"), Waiting->HasPendingInstall());
		Waiting->Destroy();
		Resources->RemoveFromRoot();
	}
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

// A tile's props go in by parts once the car is placed, standing or not (#278): many steps, and in the end the same pieces
// in the same places as all at once.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPropStepsTest, "OSDS.World.PropSteps", OsdsSeamInstallTest::Flags)
bool FOsdsPropStepsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSeamInstallTest;
	int32 Model = INDEX_NONE;
	const TArray<FOsdsCarlaEntry>& Catalogue = OsdsCarlaCatalog::Entries();
	for (int32 i = 0; i < Catalogue.Num() && Model == INDEX_NONE; ++i) if (!Catalogue[i].bFurniture && !Catalogue[i].bCollide && OsdsCarlaCatalog::Mesh(i)) Model = i;
	if (Model == INDEX_NONE) { AddInfo(TEXT("no prop models in this checkout: nothing to install")); return true; }
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.PropSteps"));
	if (!TestNotNull(TEXT("the switch"), Switch)) return false;
	IConsoleVariable* Budget = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Start.InstallMs"));
	if (!TestNotNull(TEXT("the start's budget"), Budget)) return false;
	const float BudgetWas = Budget->GetFloat();
	const int32 Was = Switch->GetInt();
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsPropStepsTest"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->GetWorldSettings()->NotifyBeginPlay();
	UOsdsWorldResources* Resources = NewObject<UOsdsWorldResources>();
	Resources->AddToRoot();
	Resources->Initialise();
	const TMap<FIntPoint, TSharedPtr<FOsdsTileBuild>> None;
	AOsdsWorldStreamer* Streamer = World->SpawnActor<AOsdsWorldStreamer>();
	Streamer->bUseHelper = false;
	Streamer->StartAt(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat, TEXT("props"));
	// Always at once, always in parts, then the default behind the loading screen and with a placed car that stands still;
	// last, behind the loading screen without the start's own budget (as in 4.3).
	constexpr int32 Runs = 5;
	const int32 Modes[Runs] = { 0, 2, 1, 1, 1 };
	int32 Steps[Runs] = {}, Pieces[Runs] = {};
	FVector Sum[Runs] = { FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector };
	for (int32 Run = 0; Run < Runs; ++Run)
	{
		Switch->Set(Modes[Run], ECVF_SetByCode);
		Budget->Set(Run == 4 ? 0.f : 20.f, ECVF_SetByCode);
		Streamer->SetStartBoost(Run != 3);
		const TSharedRef<FOsdsTileBuild> Build = BuildWith(FIntPoint(18180, 27908), TileSizeM(), None);
		for (int32 i = 0; i < 5000; ++i)
		{
			FOsdsPropInstance& P = Build->PropInstances.AddDefaulted_GetRef();
			P.Entry = Model;
			P.LocationCm = FVector(500.0 * (i % 100), 500.0 * (i / 100), 0.0);
			P.CullM = 40.f; // close-up scatter
		}
		FActorSpawnParameters Params;
		Params.Owner = Streamer;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AOsdsWorldTile* Tile = World->SpawnActor<AOsdsWorldTile>(AOsdsWorldTile::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		Tile->Install(Build, Resources, nullptr, false);
		const double Until = FPlatformTime::Seconds() + 30.0;
		while (Tile->HasPendingInstall() && FPlatformTime::Seconds() < Until)
		{
			Tile->ContinueInstall(0.0); // one step
			++Steps[Run];
			ProcessAsyncLoading(true, false, 0.01);
		}
		TestFalse(TEXT("the install ends"), Tile->HasPendingInstall());
		TestTrue(TEXT("the placed list is freed"), Build->PropInstances.IsEmpty());
		TArray<UInstancedStaticMeshComponent*> Components;
		Tile->GetComponents(Components);
		for (const UInstancedStaticMeshComponent* C : Components)
		{
			Pieces[Run] += C->GetInstanceCount();
			for (int32 i = 0; i < C->GetInstanceCount(); ++i)
			{
				FTransform At;
				if (C->GetInstanceTransform(i, At)) Sum[Run] += At.GetLocation();
			}
		}
		Tile->Destroy();
	}
	AddInfo(FString::Printf(TEXT("%d steps at once, %d in parts, %d at the start, %d standing, %d pieces"), Steps[0], Steps[1], Steps[2], Steps[3], Pieces[1]));
	TestTrue(TEXT("in parts takes more steps"), Steps[1] >= Steps[0] + 2);
	TestTrue(TEXT("behind the loading screen in parts too: no step stands the loading screen still"), Steps[2] >= Steps[0] + 2);
	TestEqual(TEXT("without the start's budget all at once, as in 4.3"), Steps[4], Steps[0]);
	TestTrue(TEXT("a placed car that stands gets parts too"), Steps[3] >= Steps[0] + 2);
	TestTrue(TEXT("the pieces are there"), Pieces[0] >= 5000);
	for (int32 Run = 1; Run < Runs; ++Run)
	{
		TestEqual(TEXT("as many pieces"), Pieces[Run], Pieces[0]);
		TestTrue(TEXT("in the same places"), Sum[0].Equals(Sum[Run], 1.0));
	}
	Streamer->SetStartBoost(false); // the last run above left the loading screen up: now the car is placed
	// The next place after a drive waits for whole tiles from the first one on, whoever is placed there (the jet too).
	TestFalse(TEXT("driving: no start waits"), Streamer->IsStartPending());
	Streamer->StartAt(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat, TEXT("the next place"));
	TestTrue(TEXT("a new place: a start waits"), Streamer->IsStartPending());
	Streamer->Destroy();
	Switch->Set(Was, ECVF_SetByCode);
	Budget->Set(BudgetWas, ECVF_SetByCode);
	Resources->RemoveFromRoot();
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

// Everything the Brush draws with is ready after Warm: the first tile with potholes makes nothing (#278).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBrushWarmTest, "OSDS.World.Brush.Warm", OsdsSeamInstallTest::Flags)
bool FOsdsBrushWarmTest::RunTest(const FString& Parameters)
{
	if (!FApp::CanEverRender()) { AddInfo(TEXT("nothing is drawn in this run")); return true; }
	OsdsBrush::Warm();
	const double Start = FPlatformTime::Seconds();
	TestNotNull(TEXT("marks"), OsdsBrush::MarkMaterial());
	for (int32 K = 0; K < static_cast<int32>(OsdsBrush::EThing::Count); ++K) TestNotNull(TEXT("thing"), OsdsBrush::ThingMesh(static_cast<OsdsBrush::EThing>(K)));
	const double Ms = (FPlatformTime::Seconds() - Start) * 1000.0;
	TestTrue(*FString::Printf(TEXT("nothing left to make (%.2f ms)"), Ms), Ms < 6.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsObliqueSeamTest, "OSDS.World.ObliqueSeam", OsdsSeamInstallTest::Flags)
bool FOsdsObliqueSeamTest::RunTest(const FString&)
{
	constexpr double Side = 500.0;
	FOsdsTileData West, East;
	FString Error;
	const bool bWest = OsdsTileData::Parse(TEXT("{\"id\":[100,500],\"grid\":1,\"h\":[90,100,90,100],\"roads\":[[\"secondary\",0,\"Memorial Drive\",[[0.8,0.12],[1,0.5]],11]]}"), West, Error);
	const bool bEast = OsdsTileData::Parse(TEXT("{\"id\":[101,500],\"grid\":1,\"h\":[100,110,100,110],\"roads\":[[\"secondary\",0,\"Memorial Drive\",[[0,0.5],[0.2,0.88]],11]]}"), East, Error);
	if (!TestTrue(TEXT("the oblique tiles parse"), bWest && bEast)) return false;
	const TSharedRef<FOsdsTileBuild> WestBuild = OsdsTileBuilder::Build(West, Side);
	const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(East.Id, Side, [&](const FIntPoint& Id) -> const FOsdsTileBuild*
	{
		return Id == West.Id ? &WestBuild.Get() : nullptr;
	});
	const TSharedRef<FOsdsTileBuild> EastBuild = OsdsTileBuilder::Build(East, Side, Contracts);
	TestEqual(TEXT("a road that enters the adjoining tile at an oblique angle takes its contract"), EastBuild->Roads.NumContractedEnds, 1);
	if (TestEqual(TEXT("one continuing ribbon per tile"), WestBuild->Roads.Ribbons.Num() + EastBuild->Roads.Ribbons.Num(), 2)
		&& WestBuild->Roads.Ribbons.Num() == 1 && EastBuild->Roads.Ribbons.Num() == 1)
	{
		const double Step = FMath::Abs(WestBuild->Roads.Ribbons[0].St.Last().HC - EastBuild->Roads.Ribbons[0].St[0].HC);
		TestTrue(FString::Printf(TEXT("centre columns meet within 2 cm (%.3f m)"), Step), Step < 0.02);
	}
	return true;
}

// Which of two tiles is built first must not change their border (#290): each alone gives the same road height and width
// there, so whichever comes first writes the contract the other would have written.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSeamOrderTest, "OSDS.World.SeamOrder", OsdsSeamInstallTest::Flags)
bool FOsdsSeamOrderTest::RunTest(const FString&)
{
	constexpr double Side = 500.0;
	// Ground that rises 4 % east and falls 8 % south, the same on the shared edge from both tiles.
	auto Parse = [&](int32 X, const TCHAR* Roads, FOsdsTileData& Out)
	{
		constexpr int32 Grid = 8;
		FString H, Error;
		for (int32 j = 0; j <= Grid; ++j)
		for (int32 i = 0; i <= Grid; ++i) H += FString::Printf(TEXT("%s%.4f"), H.IsEmpty() ? TEXT("") : TEXT(","), 100.0 + 0.04 * Side * (X - 100 + static_cast<double>(i) / Grid) - 0.08 * Side * j / Grid);
		return OsdsTileData::Parse(FString::Printf(TEXT("{\"id\":[%d,500],\"grid\":%d,\"h\":[%s],\"roads\":[%s]}"), X, Grid, *H, Roads), Out, Error);
	};
	struct FCase { const TCHAR* Name; const TCHAR* West; const TCHAR* East; };
	const FCase Cases[] = {
		{ TEXT("a bend of 30 degrees on the border"),
			TEXT("[\"secondary\",0,\"Hill Road\",[[0.4,0.5],[1.0,0.5]],11]"),
			TEXT("[\"secondary\",0,\"Hill Road\",[[0.0,0.5],[0.5,0.7887]],11]") },
		{ TEXT("a width that changes 5 m past the border"),
			TEXT("[\"secondary\",0,\"Hill Road\",[[0.4,0.5],[1.0,0.5]],9]"),
			TEXT("[\"secondary\",0,\"Hill Road\",[[0.0,0.5],[0.01,0.5]],9],[\"secondary\",0,\"Hill Road\",[[0.01,0.5],[0.6,0.5]],14]") },
	};
	for (const FCase& Case : Cases)
	{
		FOsdsTileData West, East;
		if (!TestTrue(FString::Printf(TEXT("%s: the tiles parse"), Case.Name), Parse(100, Case.West, West) && Parse(101, Case.East, East))) return false;
		// The border's one road end after each order, in the west tile's metres.
		auto Border = [&](bool bWestFirst, FOsdsSeamEnd& Out)
		{
			const FOsdsTileData& First = bWestFirst ? West : East;
			const FOsdsTileData& Second = bWestFirst ? East : West;
			const TSharedRef<FOsdsTileBuild> A = OsdsTileBuilder::Build(First, Side);
			const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(Second.Id, Side, [&](const FIntPoint& Id) -> const FOsdsTileBuild* { return Id == First.Id ? &A.Get() : nullptr; });
			const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Second, Side, Contracts);
			const FOsdsSeamCheck Check = FOsdsRoadNetwork::CheckSeams(B->SeamEnds, Contracts);
			TestTrue(FString::Printf(TEXT("%s: the second tile meets the first (%d roads, %.4f m)"), Case.Name, Check.Met, Check.WorstStepM), Check.Met == 1 && Check.AloneNeighbour.IsEmpty() && Check.WorstStepM < 1e-3);
			// The check the game logs reads the finished tiles, so it must also see a step no contract knows of.
			const FOsdsBorderCheck Seam = OsdsTileBuilder::CheckBorder(A.Get(), B.Get());
			TestTrue(FString::Printf(TEXT("%s: the finished tiles meet (%d roads, %d alone, %.4f m)"), Case.Name, Seam.Ends.Met, Seam.Alone, Seam.WorstM()), Seam.Ends.Met == 1 && Seam.Alone == 0 && Seam.Ends.WorstStepM < 1e-3);
			FOsdsTileBuild& Moved = B.Get();
			const TArray<FOsdsSeamEnd> Kept = Moved.SeamEnds;
			for (FOsdsSeamEnd& End : Moved.SeamEnds) { End.HL += 0.1; End.HC += 0.1; End.HR += 0.1; }
			TestNearlyEqual(FString::Printf(TEXT("%s: a 10 cm step is seen"), Case.Name), OsdsTileBuilder::CheckBorder(A.Get(), Moved).Ends.WorstStepM, 0.1, 1e-3);
			Moved.SeamEnds = Kept;
			const FOsdsTileBuild& W = bWestFirst ? A.Get() : B.Get();
			for (const FOsdsSeamEnd& End : W.SeamEnds) if (FMath::Abs(End.P.X - Side) < 1e-3) { Out = End; return true; }
			return false;
		};
		FOsdsSeamEnd WestFirst, EastFirst;
		if (!TestTrue(FString::Printf(TEXT("%s: a road end on the border"), Case.Name), Border(true, WestFirst) && Border(false, EastFirst))) continue;
		const FOsdsSeamCheck Orders = FOsdsRoadNetwork::CheckSeams({ WestFirst }, { EastFirst });
		// The way the section points still comes from the tile built first: reported, not solved.
		AddInfo(FString::Printf(TEXT("%s: the two orders give heights %.4f m and widths %.4f m apart; the sections point %.1f degrees apart"), Case.Name, Orders.WorstStepM, Orders.WorstWidthM,
			FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FMath::Abs(FVector2d::DotProduct(WestFirst.T, EastFirst.T)), 0.0, 1.0)))));
		TestEqual(FString::Printf(TEXT("%s: one road in both orders"), Case.Name), Orders.Met, 1);
		TestTrue(FString::Printf(TEXT("%s: either order gives one height within 2 mm (%.4f m)"), Case.Name, Orders.WorstStepM), Orders.WorstStepM < 0.002);
		TestTrue(FString::Printf(TEXT("%s: and one width (%.4f m)"), Case.Name, Orders.WorstWidthM), Orders.WorstWidthM < 0.002);
	}
	// Two tiles built at once know nothing of each other; and a road the next tile does not have is held against its ground.
	{
		FOsdsTileData West, East, Bare, Edge;
		if (!TestTrue(TEXT("the tiles parse"), Parse(100, Cases[0].West, West) && Parse(101, Cases[0].East, East) && Parse(101, TEXT(""), Bare)
			&& Parse(100, TEXT("[\"secondary\",0,\"Shore Road\",[[0.998,0.1],[0.998,0.9]],11]"), Edge))) return false;
		const TSharedRef<FOsdsTileBuild> W = OsdsTileBuilder::Build(West, Side), E = OsdsTileBuilder::Build(East, Side);
		const TSharedRef<FOsdsTileBuild> None = OsdsTileBuilder::Build(Bare, Side), Shore = OsdsTileBuilder::Build(Edge, Side);
		const FOsdsBorderCheck AtOnce = OsdsTileBuilder::CheckBorder(W.Get(), E.Get());
		TestTrue(FString::Printf(TEXT("built at once they are compared, and agree within 2 mm (%d roads, %.4f m)"), AtOnce.Ends.Met, AtOnce.Ends.WorstStepM), AtOnce.Ends.Met == 1 && AtOnce.Ends.WorstStepM < 0.002);
		const FOsdsBorderCheck Lone = OsdsTileBuilder::CheckBorder(W.Get(), None.Get()), Back = OsdsTileBuilder::CheckBorder(None.Get(), W.Get());
		TestTrue(FString::Printf(TEXT("a road that stops at the border is a step (%d ends, %.3f m)"), Lone.Alone, Lone.WorstLooseM), Lone.Alone == 1 && Lone.WorstLooseM > 0.02);
		TestTrue(TEXT("seen the same from both tiles"), Back.Alone == 1 && FMath::IsNearlyEqual(Back.WorstLooseM, Lone.WorstLooseM, 1e-6));
		const FOsdsBorderCheck Over = OsdsTileBuilder::CheckBorder(Shore.Get(), None.Get());
		TestTrue(FString::Printf(TEXT("a road along the border is looked at too (%d edges, %.3f m)"), Over.Over, Over.WorstLooseM), Over.Over > 50);
	}
	// Real tiles round the start in Miami Beach, each road network built alone: how far apart the two orders are. Only
	// reported: the map's own ends differ by up to 0.3 m between its zoom-14 tiles, and bridges keep their own height.
	const double RealSide = OsdsSeamInstallTest::TileSizeM();
	auto EndsOf = [&](const FIntPoint& Id)
	{
		TArray<FOsdsSeamEnd> Ends;
		FOsdsTileData Data;
		FString Error;
		if (!OsdsTileData::HasBundledTile(Id) || !OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(Id), Data, Error)) return Ends;
		FOsdsRoadNetwork Roads;
		Roads.Build(Data, RealSide);
		Roads.CollectSeamEnds(Ends);
		return Ends;
	};
	for (int32 Y = 27906; Y <= 27909; ++Y)
	for (int32 X = 18178; X <= 18181; ++X)
	for (const FIntPoint Step : { FIntPoint(1, 0), FIntPoint(0, 1) })
	{
		const FVector2d Shift = FVector2d(Step.X, Step.Y) * RealSide;
		auto OnEdge = [&](const FVector2d& P) { return FMath::Abs(Step.X ? P.X - RealSide : P.Y - RealSide) < 1e-3; };
		TArray<FOsdsSeamEnd> Here = EndsOf(FIntPoint(X, Y)), There = EndsOf(FIntPoint(X, Y) + Step);
		for (FOsdsSeamEnd& End : There) End.P += Shift;
		Here.RemoveAll([&](const FOsdsSeamEnd& End) { return !OnEdge(End.P); });
		There.RemoveAll([&](const FOsdsSeamEnd& End) { return !OnEdge(End.P); });
		if (Here.IsEmpty() || There.IsEmpty()) continue;
		const FOsdsSeamCheck Real = FOsdsRoadNetwork::CheckSeams(Here, There);
		AddInfo(FString::Printf(TEXT("%d_%d and %d_%d: %d roads, the two orders at most %.1f cm and %.2f m of width apart, %d with no road across"), X, Y, X + Step.X, Y + Step.Y, Real.Met, Real.WorstStepM * 100.0, Real.WorstWidthM, Real.AloneNeighbour.Num()));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSlopedSeamTest, "OSDS.World.SlopedSeam", OsdsSeamInstallTest::Flags)
bool FOsdsSlopedSeamTest::RunTest(const FString& Parameters)
{
	// Two small synthetic tiles on a hillside: the ground rises 6 % east and falls 8 % across
	// the road (north to south), and one road runs east across their shared edge.
	constexpr double Side = 550.0;
	auto TileJson = [](int32 X, double Z0, const TCHAR* Road)
	{
		FString H;
		const int32 Grid = 8;
		for (int32 j = 0; j <= Grid; ++j)
		for (int32 i = 0; i <= Grid; ++i)
		{
			const double East = (i / double(Grid)) * Side, South = (j / double(Grid)) * Side;
			if (!H.IsEmpty()) H += TEXT(",");
			H += FString::Printf(TEXT("%.3f"), Z0 + 0.06 * East - 0.08 * (South - 0.5 * Side));
		}
		return FString::Printf(TEXT("{\"id\":[%d,500],\"grid\":%d,\"h\":[%s],\"roads\":[%s]}"), X, Grid, *H, Road);
	};
	FOsdsTileData A, B;
	FString Error;
	const bool bA = OsdsTileData::Parse(TileJson(100, 0.0, TEXT("[\"tertiary\",0,\"Hill Road\",[[0.2,0.5],[0.6,0.52],[1.0,0.5]],7]")), A, Error);
	const bool bB = OsdsTileData::Parse(TileJson(101, 0.06 * Side, TEXT("[\"tertiary\",0,\"Hill Road\",[[0.0,0.5],[0.4,0.48],[0.8,0.5]],7]")), B, Error);
	if (!TestTrue(FString::Printf(TEXT("synthetic tiles parse (%s)"), *Error), bA && bB)) return false;
	TMap<FIntPoint, TSharedPtr<FOsdsTileBuild>> Done;
	const TSharedRef<FOsdsTileBuild> BA = OsdsTileBuilder::Build(A, Side);
	Done.Add(A.Id, BA);
	const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(B.Id, Side, [&Done](const FIntPoint& T) -> const FOsdsTileBuild*
	{
		const TSharedPtr<FOsdsTileBuild>* Found = Done.Find(T);
		return Found ? Found->Get() : nullptr;
	});
	const TSharedRef<FOsdsTileBuild> BB = OsdsTileBuilder::Build(B, Side, Contracts);
	const FOsdsRibbon* RA = BA->Roads.Ribbons.FindByPredicate([](const FOsdsRibbon& R) { return R.bEndOnBoundary || R.bStartOnBoundary; });
	const FOsdsRibbon* RB = BB->Roads.Ribbons.FindByPredicate([](const FOsdsRibbon& R) { return R.bEndOnBoundary || R.bStartOnBoundary; });
	if (!TestNotNull(TEXT("road on tile A"), RA) || !TestNotNull(TEXT("road on tile B"), RB)) return false;
	const FOsdsRibbonStation& EA = RA->bEndOnBoundary ? RA->St.Last() : RA->St[0];
	const FOsdsRibbonStation& EB = RB->bStartOnBoundary ? RB->St[0] : RB->St.Last();
	// The sections meet exactly, banking and all.
	const bool bSame = FVector2d::DotProduct(EA.T, EB.T) >= 0.0;
	TestTrue(FString::Printf(TEXT("centre heights meet (%.4f / %.4f)"), EA.HC, EB.HC), FMath::Abs(EA.HC - EB.HC) < 1e-3);
	TestTrue(TEXT("edge heights meet"), FMath::Abs((bSame ? EA.HL : EA.HR) - EB.HL) < 1e-3 && FMath::Abs((bSame ? EA.HR : EA.HL) - EB.HR) < 1e-3);
	TestTrue(TEXT("the seam keeps its banking"), FMath::Abs((bSame ? EA.E : -EA.E) - EB.E) < 1e-3);
	// Built at the same time (no contract on either side, as when two tiles stream in together),
	// the two seam sections still meet: no step at the tile edge.
	{
		const TSharedRef<FOsdsTileBuild> Alone = OsdsTileBuilder::Build(B, Side);
		const FOsdsRibbon* R2 = Alone->Roads.Ribbons.FindByPredicate([](const FOsdsRibbon& R) { return R.bEndOnBoundary || R.bStartOnBoundary; });
		if (TestNotNull(TEXT("road on the independent tile B"), R2))
		{
			const FOsdsRibbonStation& E2 = R2->bStartOnBoundary ? R2->St[0] : R2->St.Last();
			const bool bSame2 = FVector2d::DotProduct(EA.T, E2.T) >= 0.0;
			const double Step = FMath::Max3(FMath::Abs(EA.HC - E2.HC), FMath::Abs((bSame2 ? EA.HL : EA.HR) - E2.HL), FMath::Abs((bSame2 ? EA.HR : EA.HL) - E2.HR));
			AddInfo(FString::Printf(TEXT("seam step between independently built tiles: %.4f m"), Step));
			// Each side samples the shared ground along its own section line: about a centimetre on this 8 %% sidehill.
			TestTrue(FString::Printf(TEXT("independently built tiles meet at the seam (%.4f m)"), Step), Step < 0.02);
		}
	}
	// Grade change from the seam pins: at most 1 % plus the hill's own change of grade.
	double Worst = 0.0;
	for (const FOsdsRibbon* R : { RA, RB })
	{
		for (int32 k = 2; k < R->St.Num(); ++k)
		{
			const double D1 = R->St[k - 1].S - R->St[k - 2].S, D2 = R->St[k].S - R->St[k - 1].S;
			if (D1 < 1.0 || D2 < 1.0) continue;
			const double G1 = (R->St[k - 1].Z - R->St[k - 2].Z) / D1, G2 = (R->St[k].Z - R->St[k - 1].Z) / D2;
			Worst = FMath::Max(Worst, FMath::Abs(FMath::Abs(G2) - 0.06));
		}
	}
	AddInfo(FString::Printf(TEXT("worst departure from the hill's 6 %% grade: %.4f"), Worst));
	// Every boundary end keeps its clearance: the shared ground stays under both edges of the
	// seam section by the shoulder drop (0.05 m), across the whole carriageway.
	double WorstClear = 1e9;
	for (const TPair<const FOsdsTileData*, const FOsdsTileBuild*>& T : { TPair<const FOsdsTileData*, const FOsdsTileBuild*>(&A, &BA.Get()), TPair<const FOsdsTileData*, const FOsdsTileBuild*>(&B, &BB.Get()) })
	{
		for (const FOsdsRibbon& R : T.Value->Roads.Ribbons)
		{
			for (int32 End = 0; End < 2; ++End)
			{
				if (!(End == 0 ? R.bStartOnBoundary : R.bEndOnBoundary)) continue;
				const FOsdsRibbonStation& St = End == 0 ? R.St[0] : R.St.Last();
				for (double L = -St.HalfW; L <= St.HalfW + 1e-6; L += 0.5)
				{
					const double Ground = T.Key->HeightAtUnit((St.C + St.R * L) / Side);
					WorstClear = FMath::Min(WorstClear, St.Height(L) - Ground);
				}
			}
		}
	}
	AddInfo(FString::Printf(TEXT("least clearance over the ground at a seam: %.3f m"), WorstClear));
	TestTrue(FString::Printf(TEXT("the road clears the ground at the seams (%.3f m)"), WorstClear), WorstClear >= 0.04);
	TestTrue(FString::Printf(TEXT("seam pins bend the grade by about 1 %% at most (%.4f)"), Worst), Worst < 0.02);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBridgeDeckProfileTest, "OSDS.World.BridgeDeckProfile", OsdsSeamInstallTest::Flags)
bool FOsdsBridgeDeckProfileTest::RunTest(const FString& Parameters)
{
	// The helper supplies the full-chain deck profile in `bridges`. A deck at 10 m over
	// flat zero-metre ground must remain at that height even when this tile has no
	// neighbouring seam contract yet.
	const FString Json = TEXT("{\"id\":[100,100],\"grid\":1,\"h\":[0,0,0,0],\"roads\":[[\"primary\",0,\"test deck\",[[0,0.5],[1,0.5]],8,\"paved\",\"bridge\"]],\"bridges\":[[\"primary\",\"test deck\",[[0,0.5],[1,0.5]],8,[10,10],0,0]]}");
	FOsdsTileData A;
	FString Error;
	if (!TestTrue(TEXT("bridge tile parses"), OsdsTileData::Parse(Json, A, Error)))
	{
		AddError(Error);
		return false;
	}
	TestEqual(TEXT("the tile keeps the exported bridge profile"), A.Bridges.Num(), 1);
	constexpr double Side = 200.0;
	auto DeckHeightError = [](const FOsdsRoadNetwork& Roads)
	{
		double Worst = 0.0;
		for (const FOsdsRibbon& Ribbon : Roads.Ribbons)
		{
			for (const FOsdsRibbonStation& Station : Ribbon.St)
			{
				if (Station.bBridge) Worst = FMath::Max(Worst, FMath::Abs(Station.HC - 10.0));
			}
		}
		return Worst;
	};
	auto FindEnd = [](const FOsdsRoadNetwork& Roads, double X, FOsdsSeamEnd& OutEnd)
	{
		TArray<FOsdsSeamEnd> Ends;
		Roads.CollectSeamEnds(Ends);
		for (const FOsdsSeamEnd& End : Ends)
		{
			if (FMath::Abs(End.P.X - X) < 0.05) { OutEnd = End; return true; }
		}
		return false;
	};
	auto Translate = [](const FOsdsRoadNetwork& Roads, double DX)
	{
		TArray<FOsdsSeamEnd> Ends;
		Roads.CollectSeamEnds(Ends);
		for (FOsdsSeamEnd& End : Ends) End.P.X += DX;
		return Ends;
	};

	FOsdsRoadNetwork FirstBuilt;
	FirstBuilt.Build(A, Side);
	TestEqual(TEXT("one bridge ribbon"), FirstBuilt.Ribbons.Num(), 1);
	const double UncontractedError = DeckHeightError(FirstBuilt);
	TestTrue(FString::Printf(TEXT("the uncontracted deck follows its authored profile (%.3f m error)"), UncontractedError), UncontractedError < 0.02);

	FOsdsTileData B = A;
	B.Id = FIntPoint(101, 100);
	FOsdsRoadNetwork SecondBuilt;
	SecondBuilt.Build(B, Side, Translate(FirstBuilt, -Side));
	FOsdsSeamEnd FirstEast, SecondWest;
	const bool bFirstEast = FindEnd(FirstBuilt, Side, FirstEast);
	const bool bSecondWest = FindEnd(SecondBuilt, 0.0, SecondWest);
	TestTrue(TEXT("the first bridge tile has an east seam"), bFirstEast);
	TestTrue(TEXT("the later bridge tile has a west seam"), bSecondWest);
	if (bFirstEast && bSecondWest) TestTrue(TEXT("a later tile agrees with the existing bridge seam"), FMath::Abs(FirstEast.HC - SecondWest.HC) < 0.01);
	TestTrue(FString::Printf(TEXT("the later tile keeps the authored deck profile (%.3f m error)"), DeckHeightError(SecondBuilt)), DeckHeightError(SecondBuilt) < 0.02);

	FOsdsRoadNetwork ReverseFirst;
	ReverseFirst.Build(B, Side);
	FOsdsRoadNetwork ReverseSecond;
	A.Id = FIntPoint(100, 100);
	ReverseSecond.Build(A, Side, Translate(ReverseFirst, Side));
	FOsdsSeamEnd ReverseWest, ReverseEast;
	const bool bReverseWest = FindEnd(ReverseFirst, 0.0, ReverseWest);
	const bool bReverseEast = FindEnd(ReverseSecond, Side, ReverseEast);
	TestTrue(TEXT("the reverse first tile has a west seam"), bReverseWest);
	TestTrue(TEXT("the reverse second tile has an east seam"), bReverseEast);
	TestTrue(FString::Printf(TEXT("the reverse build order keeps its deck profile (%.3f m error)"), DeckHeightError(ReverseFirst)), DeckHeightError(ReverseFirst) < 0.02);
	if (bReverseWest && bReverseEast) TestTrue(TEXT("reverse build order meets at the same deck height"), FMath::Abs(ReverseWest.HC - ReverseEast.HC) < 0.01);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBridgeFlagSeamTest, "OSDS.World.BridgeFlagAcrossSeam", OsdsSeamInstallTest::Flags)
bool FOsdsBridgeFlagSeamTest::RunTest(const FString& Parameters)
{
	// N4 / H4 (Mackinac): the neighbour tile's road ends on the seam as a bridge deck, but this
	// tile's road row lost its "bridge" flag, so the deck stretch was built at ground level (a hole,
	// a lip and a fall). The exported deck profile is still here, so the flag must follow the
	// seam contract: this road is the same deck, at the deck's height.
	const FString Json = TEXT("{\"id\":[101,100],\"grid\":1,\"h\":[0,0,0,0],\"roads\":[[\"primary\",0,\"test deck\",[[0,0.5],[1,0.5]],8,\"paved\"]],\"bridges\":[[\"primary\",\"test deck\",[[0,0.5],[1,0.5]],8,[10,10],0,0]]}");
	FOsdsTileData B;
	FString Error;
	if (!TestTrue(TEXT("tile parses"), OsdsTileData::Parse(Json, B, Error)))
	{
		AddError(Error);
		return false;
	}
	constexpr double Side = 200.0;
	FOsdsSeamEnd Neighbour;
	Neighbour.P = FVector2d(0.0, 0.5 * Side);
	Neighbour.T = FVector2d(1.0, 0.0);
	Neighbour.HalfW = 4.0;
	Neighbour.HL = Neighbour.HC = Neighbour.HR = 10.0;
	Neighbour.bBridge = true;
	FOsdsRoadNetwork Built;
	Built.Build(B, Side, { Neighbour });
	if (!TestEqual(TEXT("one ribbon"), Built.Ribbons.Num(), 1)) return false;
	const FOsdsRibbon& Ribbon = Built.Ribbons[0];
	TestTrue(TEXT("the seam end of the road is a bridge deck"), Ribbon.St[0].bBridge);
	TestTrue(FString::Printf(TEXT("the deck stays at its height at the seam (%.2f m)"), Ribbon.St[0].HC), FMath::Abs(Ribbon.St[0].HC - 10.0) < 0.05);
	// A road with no bridge neighbour is left alone: no flag invented.
	FOsdsSeamEnd Ground = Neighbour;
	Ground.bBridge = false;
	Ground.HL = Ground.HC = Ground.HR = 0.0;
	FOsdsRoadNetwork Plain;
	Plain.Build(B, Side, { Ground });
	if (Plain.Ribbons.Num() == 1) TestFalse(TEXT("no bridge neighbour, no bridge flag"), Plain.Ribbons[0].St[0].bBridge);
	return true;
}

// A deck that ends on the tile edge beside a steep slope keeps its height there (Glenwood Canyon, 2026-12-19: I-70's deck
// was lifted 7 m at the seam to clear the canyon wall next to it, and the car took off).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBridgeSeamSlopeTest, "OSDS.World.BridgeSeamBesideSlope", OsdsSeamInstallTest::Flags)
bool FOsdsBridgeSeamSlopeTest::RunTest(const FString& Parameters)
{
	// The ground climbs 1 in 1 across the road (100 m at its centre line, 104 m at its edge); the deck is at 102 m.
	const FString Json = TEXT("{\"id\":[100,100],\"grid\":1,\"h\":[0,0,200,200],")
		TEXT("\"roads\":[[\"motorway\",0,\"canyon deck\",[[0,0.5],[1,0.5]],8,\"paved\",\"bridge\"]],")
		TEXT("\"bridges\":[[\"motorway\",\"canyon deck\",[[0,0.5],[1,0.5]],8,[102,102],0,0]]}");
	FOsdsTileData Data;
	FString Error;
	if (!TestTrue(TEXT("tile parses"), OsdsTileData::Parse(Json, Data, Error)))
	{
		AddError(Error);
		return false;
	}
	FOsdsRoadNetwork Roads;
	Roads.Build(Data, 200.0);
	if (!TestEqual(TEXT("one ribbon"), Roads.Ribbons.Num(), 1)) return false;
	const TArray<FOsdsRibbonStation>& St = Roads.Ribbons[0].St;
	TestTrue(FString::Printf(TEXT("the deck keeps its height at the first seam (%.2f m)"), St[0].HC), FMath::Abs(St[0].HC - 102.0) < 0.05);
	TestTrue(FString::Printf(TEXT("... and at the last (%.2f m)"), St.Last().HC), FMath::Abs(St.Last().HC - 102.0) < 0.05);
	return true;
}

// A deck well over its approach (Glenwood Canyon, 2026-12-19: I-70 rose like a ramp and the car took off): the approach
// climbs to it at a road's grade, not in a fixed 20 m.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBridgeApproachTest, "OSDS.World.BridgeApproachGrade", OsdsSeamInstallTest::Flags)
bool FOsdsBridgeApproachTest::RunTest(const FString& Parameters)
{
	// Flat ground at 0 m; a deck at 6 m over the middle of a 2 km road (both approaches have 800 m).
	const FString Json = TEXT("{\"id\":[100,100],\"grid\":1,\"h\":[0,0,0,0],")
		TEXT("\"roads\":[[\"motorway\",0,\"approach\",[[0.02,0.5],[0.4,0.5]],8,\"paved\"],[\"motorway\",0,\"approach\",[[0.4,0.5],[0.6,0.5]],8,\"paved\",\"bridge\"],[\"motorway\",0,\"approach\",[[0.6,0.5],[0.98,0.5]],8,\"paved\"]],")
		TEXT("\"bridges\":[[\"motorway\",\"approach\",[[0.4,0.5],[0.5,0.5],[0.6,0.5]],8,[6,6,6],0,0]]}");
	FOsdsTileData Data;
	FString Error;
	if (!TestTrue(TEXT("tile parses"), OsdsTileData::Parse(Json, Data, Error)))
	{
		AddError(Error);
		return false;
	}
	FOsdsRoadNetwork Roads;
	Roads.Build(Data, 2000.0);
	double Steepest = 0.0, Top = 0.0;
	for (const FOsdsRibbon& Ribbon : Roads.Ribbons)
	{
		for (int32 i = 0; i + 1 < Ribbon.St.Num(); ++i)
		{
			const double Run = Ribbon.St[i + 1].S - Ribbon.St[i].S;
			Top = FMath::Max(Top, Ribbon.St[i].HC);
			if (Run > 0.5) Steepest = FMath::Max(Steepest, FMath::Abs(Ribbon.St[i + 1].HC - Ribbon.St[i].HC) / Run);
		}
	}
	TestTrue(FString::Printf(TEXT("the deck keeps its height (%.2f m)"), Top), FMath::Abs(Top - 6.0) < 0.1);
	TestTrue(FString::Printf(TEXT("the approach is no steeper than 7 %% (%.1f %%)"), 100.0 * Steepest), Steepest < 0.07);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBridgeDeckSmoothTest, "OSDS.World.BridgeDeckSmooth", OsdsSeamInstallTest::Flags)
bool FOsdsBridgeDeckSmoothTest::RunTest(const FString& Parameters)
{
	// The owner's report: "the bridges go up and down, not flat across". A deck row whose station
	// heights carry noise and one point dropped to the valley floor (a chain split at a ramp) must
	// still give one smooth deck: a straight grade from end to end plus at most a crest, never a sag.
	const FString Json = TEXT("{\"id\":[100,100],\"grid\":1,\"h\":[0,0,0,0],")
		TEXT("\"roads\":[[\"primary\",0,\"wavy deck\",[[0,0.5],[1,0.5]],8,\"paved\",\"bridge\"]],")
		TEXT("\"bridges\":[[\"primary\",\"wavy deck\",[[0,0.5],[0.1,0.5],[0.2,0.5],[0.3,0.5],[0.4,0.5],[0.5,0.5],[0.6,0.5],[0.7,0.5],[0.8,0.5],[0.9,0.5],[1,0.5]],8,")
		TEXT("[10,10.6,9.4,11.5,6,11.2,10.5,12.3,10.9,11.9,12],0,0]]}");
	FOsdsTileData Data;
	FString Error;
	if (!TestTrue(TEXT("wavy bridge tile parses"), OsdsTileData::Parse(Json, Data, Error)))
	{
		AddError(Error);
		return false;
	}
	FOsdsRoadNetwork Roads;
	Roads.Build(Data, 200.0);
	TArray<double> Z;
	for (const FOsdsRibbon& Ribbon : Roads.Ribbons)
	{
		for (const FOsdsRibbonStation& Station : Ribbon.St) if (Station.bBridge) Z.Add(Station.HC);
	}
	if (!TestTrue(TEXT("the deck has stations"), Z.Num() > 10)) return false;
	TestTrue(FString::Printf(TEXT("the deck starts at its first end (%.2f m)"), Z[0]), FMath::Abs(Z[0] - 10.0) < 0.1 || FMath::Abs(Z[0] - 12.0) < 0.1);
	TestTrue(FString::Printf(TEXT("the deck ends at its other end (%.2f m)"), Z.Last()), FMath::Abs(Z.Last() - 10.0) < 0.1 || FMath::Abs(Z.Last() - 12.0) < 0.1);
	double WorstSag = 0.0, Lowest = 1e9;
	for (int32 i = 1; i + 1 < Z.Num(); ++i)
	{
		WorstSag = FMath::Max(WorstSag, Z[i + 1] - 2.0 * Z[i] + Z[i - 1]);
		Lowest = FMath::Min(Lowest, Z[i]);
	}
	TestTrue(FString::Printf(TEXT("no sag anywhere on the deck (worst second difference %.4f m)"), WorstSag), WorstSag < 0.005);
	TestTrue(FString::Printf(TEXT("the dropped point does not pull the deck down (lowest %.2f m)"), Lowest), Lowest > 9.9);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBridgeOverRoadTest, "OSDS.World.BridgeOverRoad", OsdsSeamInstallTest::Flags)
bool FOsdsBridgeOverRoadTest::RunTest(const FString& Parameters)
{
	// A street on a deck 6.5 m over a primary road: neither road joins the other. The junction join
	// pulled a deck down to the road under it within 15 m (and lifted the road below to the deck).
	const FString Json = TEXT("{\"id\":[100,100],\"grid\":1,\"h\":[0,0,0,0],")
		TEXT("\"roads\":[[\"residential\",0,\"over\",[[0,0.5],[1,0.5]],7,\"paved\",\"bridge\"],")
		TEXT("[\"primary\",0,\"under\",[[0.5,0],[0.5,1]],10,\"paved\",\"\"]],")
		TEXT("\"bridges\":[[\"residential\",\"over\",[[0,0.5],[1,0.5]],7,[6.5,6.5],0,0]]}");
	FOsdsTileData Data;
	FString Error;
	if (!TestTrue(TEXT("overpass tile parses"), OsdsTileData::Parse(Json, Data, Error)))
	{
		AddError(Error);
		return false;
	}
	FOsdsRoadNetwork Roads;
	Roads.Build(Data, 200.0);
	double DeckWorst = 0.0, UnderWorst = 0.0;
	for (const FOsdsRibbon& Ribbon : Roads.Ribbons)
	{
		for (const FOsdsRibbonStation& Station : Ribbon.St)
		{
			for (int32 c = 0; c < 5; ++c)
			{
				if (Station.bBridge) DeckWorst = FMath::Max(DeckWorst, FMath::Abs(Station.Column(c) - 6.5));
				else UnderWorst = FMath::Max(UnderWorst, FMath::Abs(Station.Column(c)));
			}
		}
	}
	TestTrue(FString::Printf(TEXT("the deck keeps its height over the road (worst %.2f m off)"), DeckWorst), DeckWorst < 0.25);
	TestTrue(FString::Printf(TEXT("the road under keeps its own level (worst %.2f m off)"), UnderWorst), UnderWorst < 0.25);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCornerStubTest, "OSDS.World.CornerStubGrade", OsdsSeamInstallTest::Flags)
bool FOsdsCornerStubTest::RunTest(const FString& Parameters)
{
	// A 12 % hill; the road cuts 5.5 m across the tile's north-east corner, built before its neighbours.
	constexpr double Side = 500.0;
	FOsdsTileData T;
	FString Error;
	if (!TestTrue(TEXT("parses"), OsdsTileData::Parse(TEXT("{\"id\":[100,500],\"grid\":1,\"h\":[200,152,164,116],\"roads\":[[\"minor\",0,\"Corner Road\",[[1,0.0066],[0.9912,0]],8]]}"), T, Error))) return false;
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(T, Side);
	if (!TestEqual(TEXT("one ribbon"), B->Roads.Ribbons.Num(), 1)) return false;
	const FOsdsRibbon& R = B->Roads.Ribbons[0];
	TestTrue(TEXT("both ends on the tile edge"), R.bStartOnBoundary && R.bEndOnBoundary);
	const double Way = R.St.Last().Z >= R.St[0].Z ? 1.0 : -1.0;
	double Worst = 0.0;
	for (int32 k = 1; k < R.St.Num(); ++k)
	{
		Worst = FMath::Max(Worst, FMath::Abs(Way * (R.St[k].Z - R.St[k - 1].Z) / (R.St[k].S - R.St[k - 1].S) - 0.12));
	}
	TestTrue(FString::Printf(TEXT("the stub keeps the hill's grade (%.3f off)"), Worst), Worst < 0.03);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsJunctionReleaseTest, "OSDS.World.JunctionReleaseGrade", OsdsSeamInstallTest::Flags)
bool FOsdsJunctionReleaseTest::RunTest(const FString& Parameters)
{
	// A road climbs a 12 % hill and crosses a longer, level road, which is built first and keeps its shape.
	constexpr double Side = 500.0;
	FOsdsTileData T;
	FString Error;
	if (!TestTrue(TEXT("parses"), OsdsTileData::Parse(TEXT("{\"id\":[100,500],\"grid\":1,\"h\":[100,160,100,160],\"roads\":[[\"minor\",0,\"Level Road\",[[0.5006,0.05],[0.5006,0.95]],8],[\"minor\",0,\"Hill Road\",[[0.2,0.5],[0.8,0.5]],8]]}"), T, Error))) return false;
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(T, Side);
	const FOsdsRibbon* Hill = B->Roads.Ribbons.FindByPredicate([](const FOsdsRibbon& R) { return R.Name == TEXT("Hill Road"); });
	if (!TestNotNull(TEXT("the hill road"), Hill)) return false;
	TestTrue(TEXT("the level road is built first"), B->Roads.Ribbons[0].Name == TEXT("Level Road"));
	double Worst = 0.0;
	int32 Near = 0;
	for (int32 k = 1; k < Hill->St.Num(); ++k)
	{
		const FOsdsRibbonStation& P = Hill->St[k - 1];
		const FOsdsRibbonStation& Q = Hill->St[k];
		if (FMath::Abs(Q.C.X - 250.3) > 12.0 || Q.S - P.S < 0.05) continue;
		++Near;
		for (int32 c : { 0, 2, 4 })
		{
			const double A = c == 0 ? P.HL : c == 2 ? P.HC : P.HR, Z = c == 0 ? Q.HL : c == 2 ? Q.HC : Q.HR;
			Worst = FMath::Max(Worst, FMath::Abs(Z - A) / (Q.S - P.S));
		}
	}
	TestTrue(TEXT("stations at the junction"), Near > 10);
	TestTrue(FString::Printf(TEXT("the road leaves the junction without a step (steepest %.2f)"), Worst), Worst < 0.25);
	return true;
}

#endif
