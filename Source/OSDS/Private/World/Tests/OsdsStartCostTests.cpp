// Copyright OSDS contributors. All Rights Reserved.

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "World/OsdsSignals.h"
#include "World/OsdsTrees.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsStartCostTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

// The near tree models: built when their packages are in and their mesh is compiled, and never waited for without end.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTreeModelWaitTest, "OSDS.World.StartCost.TreeModels", OsdsStartCostTest::Flags)
bool FOsdsTreeModelWaitTest::RunTest(const FString&)
{
	TestFalse(TEXT("not while packages load"), AOsdsTrees::MayBuildModel(2, false, 5.0, 10.0));
	TestFalse(TEXT("not while its mesh compiles"), AOsdsTrees::MayBuildModel(0, true, 5.0, 10.0));
	TestTrue(TEXT("once both are done"), AOsdsTrees::MayBuildModel(0, false, 5.0, 10.0));
	TestTrue(TEXT("and at the end of the wait whatever is missing"), AOsdsTrees::MayBuildModel(2, true, 10.0, 10.0));
	TestNotNull(TEXT("it has a switch"), IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Start.TreeSteps")));
	return true;
}

// What a start waits for is counted once each, and the signals' models are loaded before there is a car.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStartCostWorldTest, "OSDS.World.StartCost.BeforeTheCar", OsdsStartCostTest::Flags)
bool FOsdsStartCostWorldTest::RunTest(const FString&)
{
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Start.WarmSignals"));
	if (!TestNotNull(TEXT("the switch"), Switch)) return false;
	const int32 Was = Switch->GetInt();
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsStartCostTest"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->GetWorldSettings()->NotifyBeginPlay();
	AOsdsWorldStreamer* Streamer = World->SpawnActor<AOsdsWorldStreamer>();
	Streamer->bUseHelper = false;

	int32 Ready = -1, Total = -1;
	Streamer->CountStartTiles(FVector::ZeroVector, 1, Ready, Total);
	TestEqual(TEXT("no place yet: nothing to wait for"), Total, 0);
	Streamer->StartAt(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat, TEXT("start cost"));
	FVector Velocity;
	Streamer->CountStartTiles(Streamer->CurrentFocus(Velocity), 1, Ready, Total);
	TestEqual(TEXT("the ring round the start"), Total, 9);
	TestEqual(TEXT("none of it stands yet"), Ready, 0);

	if (FApp::CanEverRender())
	{
		for (const int32 On : { 0, 1 })
		{
			Switch->Set(On, ECVF_SetByCode);
			AOsdsSignals* Signals = World->SpawnActor<AOsdsSignals>();
			Signals->Streamer = Streamer;
			Signals->Tick(0.016f);
			TestEqual(On ? TEXT("loaded with no car in the world") : TEXT("switched off: not before the car, as in 4.3"), Signals->ArePartsLoaded(), On != 0);
			Signals->Destroy();
		}
	}
	else AddInfo(TEXT("nothing is drawn in this run: the signals' models are not checked"));

	Switch->Set(Was, ECVF_SetByCode);
	Streamer->Destroy();
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

#endif
