// Copyright OSDS contributors. All Rights Reserved.

#include "Async/TaskGraphInterfaces.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "World/OsdsStartProgress.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsStartProgressTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

// The tile builder itself tells how far it is, only for the start that asked, and the roads are there before it begins.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStartProgressTest, "OSDS.World.StartProgress.Book", OsdsStartProgressTest::Flags)
bool FOsdsStartProgressTest::RunTest(const FString&)
{
	using namespace OsdsStartProgress;
	const FIntPoint Tile(18179, 27907);
	FOsdsTileData Data;
	FString Error;
	if (!TestTrue(TEXT("the bundled tile loads"), OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(Tile), Data, Error))) return false;
	const double SideM = OsdsGeo::TileSizeMetres(UOsdsWorldSubsystem::BundledLat);

	const FBookPtr Book = MakeShared<FBook, ESPMode::ThreadSafe>();
	TestTrue(TEXT("nothing yet"), Book->StageOf(Tile) == EStage::None && !Book->RoadsOf(Tile).IsValid());
	Book->NoteMap(Data, SideM);
	TestTrue(TEXT("the map is read"), Book->StageOf(Tile) == EStage::Map);
	const TSharedPtr<const FRoads, ESPMode::ThreadSafe> Roads = Book->RoadsOf(Tile);
	if (!TestTrue(TEXT("its roads can be drawn before anything is built"), Roads.IsValid() && Roads->Num() > 5)) return false;
	int32 Pieces = 0, LastKind = 2;
	for (const FRoad& Road : *Roads)
	{
		Pieces += Road.Points.Num() - 1;
		TestTrue(TEXT("a road has two ends"), Road.Points.Num() >= 2);
		TestTrue(TEXT("main roads first"), Road.Kind <= LastKind);
		LastKind = Road.Kind;
	}
	TestTrue(TEXT("few enough to draw every frame"), Pieces <= MaxSegments);

	OsdsTileBuilder::Build(Data, SideM, TArray<FOsdsSeamEnd>());
	TestTrue(TEXT("a build nobody watches writes nothing"), Book->StageOf(Tile) == EStage::Map);
	{
		const FScope Watched(Book, Tile);
		OsdsTileBuilder::Build(Data, SideM, TArray<FOsdsSeamEnd>());
	}
	TestTrue(TEXT("a watched build has passed roads, ground and buildings"), Book->StageOf(Tile) == EStage::Buildings);
	Book->Note(Tile, EStage::Roads);
	TestTrue(TEXT("a stage never goes back"), Book->StageOf(Tile) == EStage::Buildings);
	Passed(EStage::Buildings); // outside a scope: nowhere to write, no crash

	// "Roads" is said when the asphalt and the sidewalks are made, not when they are only planned.
	FString Source;
	if (!FFileHelper::LoadFileToString(Source, *FPaths::Combine(FPaths::ProjectDir(), TEXT("Source/OSDS/Private/World/OsdsTileBuilder.cpp"))))
	{
		AddInfo(TEXT("OsdsTileBuilder.cpp is not next to the binaries (packaged build); the place of the marks is not checked"));
		return true;
	}
	const int32 Ground = Source.Find(TEXT("Passed(OsdsStartProgress::EStage::Ground)")), Ribbons = Source.Find(TEXT("--- road ribbons"));
	const int32 LastRun = Source.Find(TEXT("else EmitRun(PR.Run")), RoadsMade = Source.Find(TEXT("Passed(OsdsStartProgress::EStage::Roads)"));
	const int32 Houses = Source.Find(TEXT("OsdsTileDetail::BuildBuildings(Context)")), Built = Source.Find(TEXT("Passed(OsdsStartProgress::EStage::Buildings)"));
	TestTrue(TEXT("ground, road ribbons and their sides, the roads' mark, buildings, their mark"),
		Ground != INDEX_NONE && Ground < Ribbons && Ribbons < LastRun && LastRun < RoadsMade && RoadsMade < Houses && Houses < Built);
	return true;
}

// A start counts its tiles by stage, each stage never ahead of the one before; with the switch off there is no book.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStartProgressStreamTest, "OSDS.World.StartProgress.Stream", OsdsStartProgressTest::Flags)
bool FOsdsStartProgressStreamTest::RunTest(const FString&)
{
	using namespace OsdsStartProgress;
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Loading.Look"));
	if (!TestNotNull(TEXT("the switch"), Switch)) return false;
	const int32 Was = Switch->GetInt();
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsStartProgressTest"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->GetWorldSettings()->NotifyBeginPlay();
	AOsdsWorldStreamer* Streamer = World->SpawnActor<AOsdsWorldStreamer>();
	Streamer->bUseHelper = false;

	Switch->Set(0, ECVF_SetByCode);
	Streamer->StartAt(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat, TEXT("start progress"));
	TestFalse(TEXT("switched off: nothing is kept"), Streamer->GetStartBook().IsValid());

	Switch->Set(1, ECVF_SetByCode);
	Streamer->StartAt(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat, TEXT("start progress"));
	TestTrue(TEXT("a book for this start"), Streamer->GetStartBook().IsValid());
	FVector Velocity;
	const FVector Start = Streamer->CurrentFocus(Velocity);
	FCount Count = Streamer->CountStartStages(Start, 1);
	TestTrue(TEXT("nine tiles, none begun"), Count.Total == 9 && Count.Whole == 0 && Count.Map == 0);
	TestEqual(TEXT("the jet waits for one"), Streamer->CountStartStages(Start, 0).Total, 1);

	bool bOrder = true, bBeforeItStands = false;
	const double Until = FPlatformTime::Seconds() + 60.0;
	while (FPlatformTime::Seconds() < Until && !(bBeforeItStands && Count.Buildings > 0))
	{
		Streamer->TickStreaming(0.016f);
		FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
		FPlatformProcess::Sleep(0.005f);
		Count = Streamer->CountStartStages(Start, 1);
		bOrder &= Count.Map >= Count.Ground && Count.Ground >= Count.Roads && Count.Roads >= Count.Buildings && Count.Buildings >= Count.Whole;
		bBeforeItStands |= Count.Map > Count.Whole;
	}
	TestTrue(TEXT("the map counts before the tile stands"), bBeforeItStands);
	TestTrue(TEXT("buildings are reached"), Count.Buildings > 0);
	TestTrue(TEXT("never a stage ahead of the one before it"), bOrder);

	Switch->Set(Was, ECVF_SetByCode);
	Streamer->Destroy();
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

#endif
