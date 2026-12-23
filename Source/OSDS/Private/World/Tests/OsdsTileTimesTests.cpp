// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsTileTimes.h"

#include "Async/TaskGraphInterfaces.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "Misc/AutomationTest.h"
#include "Misc/Parse.h"
#include "StaticMeshResources.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsWorldTile.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsTileTimesTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	constexpr double Side = 500.0;

	// GOLDEN LINE: scripts/test_tile_times.py reads it from here and checks that the script understands it.
	const TCHAR* const Golden =
		TEXT("OSDS TILE v1 16_100_200 total=9130 queue=40 helper=610 parse=55 facts=120 photowait=3000 build=2990")
		TEXT(" [mask=100 roads=700 terrain=500 ribbons=300 buildings=600 markings=200 web=300 draw=200 grass=60 tops=30]")
		TEXT(" photo=1 a14=300 a16=400 sharp=500 history=20 wear=320 inbox=30 install=140 worst=13.5 collision=30 other=25")
		TEXT(" tris=177102 first=1 saved=0 late=0 pictures=550 work=62");
	// END OF GOLDEN LINE

	/** A small made-up tile on a slope with the roads given (as in OSDS.World.SeamOrder). */
	bool Parse(int32 X, const TCHAR* Roads, FOsdsTileData& Out)
	{
		constexpr int32 Grid = 8;
		FString Heights, Error;
		for (int32 j = 0; j <= Grid; ++j)
		for (int32 i = 0; i <= Grid; ++i) Heights += FString::Printf(TEXT("%s%.4f"), Heights.IsEmpty() ? TEXT("") : TEXT(","), 100.0 + 0.04 * Side * (X - 100 + static_cast<double>(i) / Grid) - 0.08 * Side * j / Grid);
		return OsdsTileData::Parse(FString::Printf(TEXT("{\"id\":[%d,500],\"grid\":%d,\"h\":[%s],\"roads\":[%s]}"), X, Grid, *Heights, Roads), Out, Error);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTileTimesTest, "OSDS.World.TileTimes", OsdsTileTimesTest::Flags)
bool FOsdsTileTimesTest::RunTest(const FString&)
{
	using P = EOsdsTilePart;
	using S = EOsdsBuildPart;
	// Made-up times on a made-up clock, in the order of a real tile.
	FOsdsTileTimes T;
	double Now = 1000.0;
	auto Lap = [&](P Part, double Ms) { Now += Ms / 1000.0; T.Lap(Part, Now); };
	T.Start(Now);
	Lap(P::Queue, 635.0);
	T.Move(P::Queue, P::Helper, 610.0);
	Lap(P::Queue, 15.0);
	Lap(P::Parse, 55.0);
	Now += 0.025;
	T.Rest(Now); // 25 ms that belong to nothing
	Lap(P::Pictures, 50.0);
	Lap(P::Facts, 120.0);
	Lap(P::PhotoWait, 3000.0);
	T.BuildParts.Start(Now);
	double Inside = Now;
	const double Parts[] = { 100.0, 700.0, 500.0, 300.0, 600.0, 200.0, 300.0, 200.0, 60.0, 30.0 };
	static_assert(UE_ARRAY_COUNT(Parts) == FOsdsBuildTimes::Num);
	for (int32 i = 0; i < FOsdsBuildTimes::Num; ++i) { Inside += Parts[i] / 1000.0; T.BuildParts.Lap(static_cast<S>(i), Inside); }
	Lap(P::Build, 2990.0);
	Lap(P::A14, 300.0);
	Lap(P::Pictures, 200.0);
	Lap(P::A16, 400.0);
	Lap(P::Sharp, 500.0);
	Lap(P::Pictures, 300.0);
	Lap(P::History, 20.0);
	Lap(P::Wear, 320.0);
	Lap(P::Inbox, 30.0);
	for (const double StepMs : { 12.0, 13.5, 12.5, 12.0, 12.0 }) T.NoteStep(StepMs);
	Lap(P::Install, 140.0);
	Lap(P::Collision, 30.0);
	T.Triangles = 177102;
	T.bPhoto = T.bFirst = true;
	const FString Line = T.Line(TEXT("100_200"));
	TestEqual(TEXT("the line"), Line, FString(OsdsTileTimesTest::Golden));

	// Read back from its text: the parts add up to the total within 5 %.
	auto Read = [&](const TCHAR* Key)
	{
		double V = -1.0;
		TestTrue(FString::Printf(TEXT("%s is in the line"), Key), FParse::Value(*Line, Key, V));
		return V;
	};
	const double Total = Read(TEXT("total="));
	double Sum = 0.0, BuildSum = 0.0;
	for (const TCHAR* Key : { TEXT("queue="), TEXT("helper="), TEXT("parse="), TEXT("facts="), TEXT("photowait="), TEXT("build="), TEXT("a14="), TEXT("a16="), TEXT("sharp="),
		TEXT("history="), TEXT("wear="), TEXT("inbox="), TEXT("install="), TEXT("collision="), TEXT("pictures=") }) Sum += Read(Key);
	for (const TCHAR* Key : { TEXT("mask="), TEXT("roads="), TEXT("terrain="), TEXT("ribbons="), TEXT("buildings="), TEXT("markings="), TEXT("web="), TEXT("draw="), TEXT("grass="), TEXT("tops=") }) BuildSum += Read(Key);
	TestTrue(FString::Printf(TEXT("the parts (%.0f ms) add up to the total (%.0f ms) within 5 %%"), Sum, Total), FMath::Abs(Total - Sum) <= 0.05 * Total);
	TestNearlyEqual(TEXT("what is left is `other`"), Total - Sum, Read(TEXT("other=")), 1.0);
	TestNearlyEqual(TEXT("the build's parts are the build"), BuildSum, Read(TEXT("build=")), 1.0);

	// The clock's small rules.
	FOsdsTileTimes Small;
	Small.Start(10.0);
	Small.Lap(P::Queue, 10.1);
	Small.Move(P::Queue, P::Helper, 500.0);
	TestNearlyEqual(TEXT("no more is moved than there is"), Small.Of(P::Helper), 100.0, 1e-6);
	TestNearlyEqual(TEXT("and nothing is left behind"), Small.Of(P::Queue), 0.0, 1e-6);
	Small.NoteStep(4.0);
	Small.NoteStep(9.0);
	Small.NoteStep(2.0);
	TestTrue(TEXT("the longest step, and all of them"), Small.WorstStepMs == 9.0 && Small.WorkMs == 15.0);
	Small.Start(20.0);
	TestTrue(TEXT("a new start forgets the old parts"), Small.SumMs() == 0.0 && Small.TotalMs() == 0.0);
	return true;
}

// The real builder and the real tile keep the times: the build's own parts cover the build, and the tile tells its times once.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTileTimesKeptTest, "OSDS.World.TileTimesKept", OsdsTileTimesTest::Flags)
bool FOsdsTileTimesKeptTest::RunTest(const FString&)
{
	using namespace OsdsTileTimesTest;
	FOsdsTileData Data;
	if (!TestTrue(TEXT("the tile parses"), Parse(100, TEXT("[\"secondary\",0,\"Hill Road\",[[0.0,0.5],[1.0,0.5]],11]"), Data))) return false;
	FOsdsTileTimes Times;
	Times.Start();
	const TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, Side);
	Times.Lap(EOsdsTilePart::Build);
	const double Outside = Times.Of(EOsdsTilePart::Build), Inside = Build->Parts.SumMs();
	TestTrue(FString::Printf(TEXT("the build's parts (%.1f ms) are the build (%.1f ms) within 5 %% or 2 ms"), Inside, Outside), FMath::Abs(Outside - Inside) <= FMath::Max(0.05 * Outside, 2.0));
	TestTrue(TEXT("roads, terrain and ribbons took time"), Build->Parts.Of(EOsdsBuildPart::Roads) > 0.0 && Build->Parts.Of(EOsdsBuildPart::Terrain) > 0.0 && Build->Parts.Of(EOsdsBuildPart::Ribbons) > 0.0);

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsTileTimesTest"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->GetWorldSettings()->NotifyBeginPlay();
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AOsdsWorldTile* Tile = World->SpawnActor<AOsdsWorldTile>(AOsdsWorldTile::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		FOsdsTileTimes Done;
		TestFalse(TEXT("nothing to tell before an install"), Tile->TakeTimes(Done));
		Times.Lap(EOsdsTilePart::Inbox);
		Tile->KeepTimes(Times);
		TestFalse(TEXT("nor while the install has not run"), Tile->TakeTimes(Done));
		Tile->Install(Build, nullptr, nullptr, false);
		FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
		if (TestTrue(TEXT("told once the collision is there"), Tile->TakeTimes(Done)))
		{
			TestTrue(TEXT("what the worker measured is kept"), Done.Of(EOsdsTilePart::Build) == Outside);
			TestTrue(FString::Printf(TEXT("the install has a time (%.2f ms), its work (%.2f ms) lies inside it"), Done.Of(EOsdsTilePart::Install), Done.WorkMs),
				Done.Of(EOsdsTilePart::Install) > 0.0 && Done.WorkMs > 0.0 && Done.WorkMs <= Done.Of(EOsdsTilePart::Install) + 0.5);
			TestTrue(TEXT("the longest step is one of the steps"), Done.WorstStepMs > 0.0 && Done.WorstStepMs <= Done.WorkMs);
			TestTrue(FString::Printf(TEXT("the parts (%.1f ms) add up to the total (%.1f ms) within 5 %%"), Done.SumMs(), Done.TotalMs()), FMath::Abs(Done.TotalMs() - Done.SumMs()) <= 0.05 * Done.TotalMs());
		}
		TestFalse(TEXT("and only once"), Tile->TakeTimes(Done));
		Tile->Destroy();
	}
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

// CheckBorder sees two roads that meet at the same height but not at the same place.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSeamSidewaysTest, "OSDS.World.SeamSideways", OsdsTileTimesTest::Flags)
bool FOsdsSeamSidewaysTest::RunTest(const FString&)
{
	using namespace OsdsTileTimesTest;
	auto End = [](double X, double Y, const FVector2d& T, double HalfW)
	{
		FOsdsSeamEnd Road;
		Road.P = FVector2d(X, Y);
		Road.T = T;
		Road.HalfW = HalfW;
		return Road;
	};
	const FVector2d East(1.0, 0.0);
	FOsdsTileBuild W, E; // the west tile and the east one: nothing in them but their road ends
	W.Tile = FIntPoint(100, 500);
	E.Tile = FIntPoint(101, 500);
	W.TileSizeM = E.TileSizeM = Side;
	W.SeamEnds = { End(Side, 100.0, East, 4.0), End(Side, 300.0, East, 4.0) };
	E.SeamEnds = { End(0.0, 100.0, East, 4.0), End(0.0, 300.0, East, 4.0) };
	const FOsdsBorderCheck Same = OsdsTileBuilder::CheckBorder(W, E);
	TestTrue(TEXT("roads that lie on each other: no gap"), Same.Ends.Met == 2 && Same.WorstMiddleM < 1e-9 && Same.WorstSideM < 1e-9);

	E.SeamEnds[1].P.Y = 300.4;
	const FOsdsBorderCheck Moved = OsdsTileBuilder::CheckBorder(W, E), Back = OsdsTileBuilder::CheckBorder(E, W);
	TestTrue(FString::Printf(TEXT("one 0.4 m aside: %.3f and %.3f m, at that road"), Moved.WorstMiddleM, Moved.WorstSideM),
		FMath::IsNearlyEqual(Moved.WorstMiddleM, 0.4, 1e-6) && FMath::IsNearlyEqual(Moved.WorstSideM, 0.4, 1e-6) && FMath::IsNearlyEqual(Moved.WorstSideP.Y, 300.0, 1e-6));
	TestTrue(TEXT("the same from the other tile"), FMath::IsNearlyEqual(Back.WorstSideM, Moved.WorstSideM, 1e-6));
	TestTrue(TEXT("the height check still says no step"), Moved.WorstM() < 1e-9);

	E.SeamEnds[1].T = -East;
	TestTrue(TEXT("a road whose stations run the other way is the same road"), FMath::IsNearlyEqual(OsdsTileBuilder::CheckBorder(W, E).WorstSideM, 0.4, 1e-6));

	E.SeamEnds[1] = End(0.0, 300.0, East, 5.0);
	const FOsdsBorderCheck Wide = OsdsTileBuilder::CheckBorder(W, E);
	TestTrue(TEXT("2 m wider: the middles meet, the paved edges are 1 m apart"), Wide.WorstMiddleM < 1e-9 && FMath::IsNearlyEqual(Wide.WorstSideM, 1.0, 1e-6));

	E.SeamEnds[1].HalfW = 4.0;
	const double Turn = FMath::DegreesToRadians(10.0);
	E.SeamEnds[1].T = FVector2d(FMath::Cos(Turn), FMath::Sin(Turn));
	TestTrue(TEXT("a bend of 10 degrees on the edge opens a wedge"), FMath::IsNearlyEqual(OsdsTileBuilder::CheckBorder(W, E).WorstSideM, 2.0 * 4.0 * FMath::Sin(0.5 * Turn), 1e-6));

	// Two roads close together: each is held against the one it really meets.
	W.SeamEnds = { End(Side, 100.0, East, 0.5), End(Side, 101.2, East, 0.5) };
	E.SeamEnds = { End(0.0, 101.1, East, 0.5), End(0.0, 100.0, East, 0.5) };
	const FOsdsBorderCheck Close = OsdsTileBuilder::CheckBorder(W, E);
	TestTrue(FString::Printf(TEXT("two roads side by side (%d meet, %.3f m)"), Close.Ends.Met, Close.WorstMiddleM), Close.Ends.Met == 2 && FMath::IsNearlyEqual(Close.WorstMiddleM, 0.1, 1e-6));

	E.SeamEnds = { End(0.0, 103.0, East, 0.5) };
	const FOsdsBorderCheck Far = OsdsTileBuilder::CheckBorder(W, E);
	TestTrue(TEXT("more than 1.5 m apart they do not meet: counted as ends with no road across, not as a gap"), Far.Ends.Met == 0 && Far.Alone == 3 && Far.WorstSideM == 0.0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
