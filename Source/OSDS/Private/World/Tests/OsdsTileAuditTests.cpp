// Copyright OSDS contributors. All Rights Reserved.
//
// The tile audit (OsdsTileAudit): one case per fault, each measured here on the mesh, the ground and
// the road itself and not by the audit's own count; a clean tile stays as it was; the same tile gives
// the same result; and the counts over every recorded place.

#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileAudit.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsWorldSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsStartTest
{
	bool BuildPlace(const FString& Dir, FOsdsWorldFrame& OutFrame, TMap<FIntPoint, TSharedRef<FOsdsTileBuild>>& OutBuilt, FVector& OutStartCm);
	int32 CountRecordedPlaces(const TArray<FString>& Roots);
	FString NoRecordedPlacesMessage(const TArray<FString>& Roots);
}

namespace OsdsTileAuditTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	constexpr double SideM = 500.0;

	int32 Found(const FOsdsTileBuild& B, EOsdsAuditRule R) { return B.Audit.Found[static_cast<int32>(R)]; }
	int32 Left(const FOsdsTileBuild& B, EOsdsAuditRule R) { return B.Audit.Left[static_cast<int32>(R)]; }

	/** Flat ground at 10 m, one straight two-way street along the middle, one 20 x 12 m building 60 m south of it. */
	TSharedRef<FOsdsTileBuild> Town()
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(17000, 25000);
		Data.Grid = 4;
		Data.Heights.Init(10.f, 25);
		FOsdsRoadRow Road;
		Road.Class = TEXT("minor");
		Road.WidthM = 8.0;
		Road.Points = { FVector2d(0.1, 0.5), FVector2d(0.9, 0.5) };
		Data.Roads.Add(Road);
		FOsdsBuildingRow House;
		for (const FVector2d& P : { FVector2d(240, 310), FVector2d(260, 310), FVector2d(260, 322), FVector2d(240, 322) }) House.Ring.Add(P / SideM);
		House.HeightM = 9.0;
		House.Use = TEXT("commercial");
		Data.Buildings.Add(House);
		return OsdsTileBuilder::Build(Data, SideM);
	}

	double LowestVertexM(const FOsdsTileBuild& B, const FOsdsBuildingSpan& S)
	{
		double Low = 1e9;
		for (int32 v = S.V0; v < S.V1; ++v) Low = FMath::Min(Low, B.Layer(EOsdsTileLayer::Building).Positions[v].Z * 0.01);
		return Low;
	}

	double HighestVertexM(const FOsdsTileBuild& B, const FOsdsBuildingSpan& S)
	{
		double High = -1e9;
		for (int32 v = S.V0; v < S.V1; ++v) High = FMath::Max(High, B.Layer(EOsdsTileLayer::Building).Positions[v].Z * 0.01);
		return High;
	}

	/** A pole as a placer writes one: a thin upright quad and its lamp, recorded. */
	void AddPole(FOsdsTileBuild& B, const FVector2d& P, double Z)
	{
		const FOsdsTileBuild::FObjectMark Mark = B.MarkObject(EOsdsTileLayer::Props);
		FOsdsMeshData& M = B.Layer(EOsdsTileLayer::Props);
		const FVector N(0.0, 1.0, 0.0);
		int32 I[4];
		int32 k = 0;
		for (const FVector2d& C : { FVector2d(-0.1, -0.3), FVector2d(0.1, -0.3), FVector2d(0.1, 8.0), FVector2d(-0.1, 8.0) })
		{
			I[k++] = M.Add(FVector((P.X + C.X) * 100.0, P.Y * 100.0, (Z + C.Y) * 100.0), N, FLinearColor::Gray, FVector2D::ZeroVector, FVector2D(OsdsSurfaceKind::Metal, 0.5));
		}
		M.Quad(I[0], I[1], I[2], I[3], N);
		B.LampPointsCm.Add(FVector(P.X * 100.0, P.Y * 100.0, (Z + 8.0) * 100.0));
		++B.StreetLights;
		B.AddPlacedObject(Mark, EOsdsObjectKind::StreetLight, P, Z);
	}

	bool OnCarriageway(const FOsdsTileBuild& B, const FVector2d& P)
	{
		FOsdsRoadHit Hit;
		return B.Roads.FindCarriageway(P, Hit);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTileAuditCleanTest, "OSDS.World.TileAudit.CleanTile", OsdsTileAuditTest::Flags)
bool FOsdsTileAuditCleanTest::RunTest(const FString& Parameters)
{
	using namespace OsdsTileAuditTest;
	const TSharedRef<FOsdsTileBuild> B = Town();
	TestTrue(TEXT("the build runs the audit"), B->Audit.bRan);
	if (!TestEqual(TEXT("the building is recorded"), B->BuildingSpans.Num(), 1)) return false;
	const TArray<FVector> Before = B->Layer(EOsdsTileLayer::Building).Positions;
	const int32 PropTriangles = B->Layer(EOsdsTileLayer::Props).Indices.Num();
	OsdsTileAudit::Run(*B, true);
	for (int32 i = 0; i < static_cast<int32>(EOsdsAuditRule::Count); ++i)
	{
		TestEqual(FString::Printf(TEXT("no false alarm: %s"), OsdsTileAudit::RuleName(static_cast<EOsdsAuditRule>(i))), B->Audit.Found[i], 0);
	}
	TestTrue(TEXT("a clean tile is not touched"), Before == B->Layer(EOsdsTileLayer::Building).Positions && PropTriangles == B->Layer(EOsdsTileLayer::Props).Indices.Num());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTileAuditBuildingTest, "OSDS.World.TileAudit.Buildings", OsdsTileAuditTest::Flags)
bool FOsdsTileAuditBuildingTest::RunTest(const FString& Parameters)
{
	using namespace OsdsTileAuditTest;
	auto SetGround = [](FOsdsTileBuild& B, TFunctionRef<double(const FVector2d&)> At)
	{
		const double Cell = B.TileSizeM / B.TerrainN;
		for (int32 y = 0; y <= B.TerrainN; ++y) for (int32 x = 0; x <= B.TerrainN; ++x) B.TerrainHeights[y * (B.TerrainN + 1) + x] = static_cast<float>(At(FVector2d(x * Cell, y * Cell)));
	};
	{
		// The ground falls away under the building: 1.5 m of air under the walls.
		const TSharedRef<FOsdsTileBuild> B = Town();
		if (!TestEqual(TEXT("the building is recorded"), B->BuildingSpans.Num(), 1)) return false;
		const double Roof = HighestVertexM(*B, B->BuildingSpans[0]);
		SetGround(*B, [](const FVector2d&) { return 8.2; });
		OsdsTileAudit::Run(*B, false);
		TestEqual(TEXT("floating: found"), Found(*B, EOsdsAuditRule::FloatingBuilding), 1);
		TestEqual(TEXT("floating: the check alone changes nothing"), Left(*B, EOsdsAuditRule::FloatingBuilding), 1);
		TestTrue(TEXT("floating: air under the wall before"), LowestVertexM(*B, B->BuildingSpans[0]) > 8.2 + 0.05);
		OsdsTileAudit::Run(*B, true);
		TestTrue(TEXT("floating: the wall reaches into the ground after"), LowestVertexM(*B, B->BuildingSpans[0]) <= 8.2);
		TestEqual(TEXT("floating: none left"), Left(*B, EOsdsAuditRule::FloatingBuilding), 0);
		TestTrue(TEXT("floating: the roof stays where it was"), FMath::IsNearlyEqual(HighestVertexM(*B, B->BuildingSpans[0]), Roof, 1e-4));
	}
	{
		// A hillside over the building: 7 m more ground at its east end than at its west.
		const TSharedRef<FOsdsTileBuild> B = Town();
		SetGround(*B, [](const FVector2d& P) { return 10.0 + FMath::Clamp((P.X - 240.0) / 20.0, 0.0, 1.0) * 7.0; });
		OsdsTileAudit::Run(*B, false);
		TestEqual(TEXT("buried: found"), Found(*B, EOsdsAuditRule::BuriedBuilding), 1);
		OsdsTileAudit::Run(*B, true);
		TestEqual(TEXT("buried: none left"), Left(*B, EOsdsAuditRule::BuriedBuilding), 0);
		TestTrue(TEXT("buried: half the building or more stands over the high ground"), HighestVertexM(*B, B->BuildingSpans[0]) - 17.0 >= 4.5);
		TestTrue(TEXT("buried: and its foot still reaches the low ground"), LowestVertexM(*B, B->BuildingSpans[0]) <= 10.0);
	}
	{
		// The roof 0.6 m over the walls.
		const TSharedRef<FOsdsTileBuild> B = Town();
		const FOsdsBuildingSpan S = B->BuildingSpans[0];
		FOsdsMeshData& M = B->Layer(EOsdsTileLayer::Building);
		auto RoofLow = [&] { double Z = 1e9; for (int32 v = S.V0; v < S.V1; ++v) if (FMath::FloorToInt(M.UV1[v].X) == 2) Z = FMath::Min(Z, M.Positions[v].Z); return Z; };
		const double Before = RoofLow();
		for (int32 v = S.V0; v < S.V1; ++v) if (FMath::FloorToInt(M.UV1[v].X) == 2) M.Positions[v].Z += 60.0;
		OsdsTileAudit::Run(*B, true);
		TestEqual(TEXT("roof: found"), Found(*B, EOsdsAuditRule::RoofGap), 1);
		TestEqual(TEXT("roof: none left"), Left(*B, EOsdsAuditRule::RoofGap), 0);
		TestTrue(FString::Printf(TEXT("roof: back on its walls (%.1f cm, was %.1f)"), RoofLow(), Before), FMath::Abs(RoofLow() - Before) <= 5.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTileAuditRoadTest, "OSDS.World.TileAudit.ObjectInRoad", OsdsTileAuditTest::Flags)
bool FOsdsTileAuditRoadTest::RunTest(const FString& Parameters)
{
	using namespace OsdsTileAuditTest;
	auto Faulty = []
	{
		const TSharedRef<FOsdsTileBuild> B = Town();
		AddPole(*B, FVector2d(200.0, 252.0), 10.0);       // in a lane, 2 m from the centre line
		AddPole(*B, FVector2d(220.0, 270.0), 10.0);       // beside the road: nothing wrong with it
		FOsdsPalmInstance Palm;
		Palm.LocationCm = FVector(30000.0, 24900.0, 1000.0); // in the other lane
		B->PalmInstances.Add(Palm);
		++B->Palms;
		return B;
	};
	const TSharedRef<FOsdsTileBuild> B = Faulty();
	const int32 Records = B->PlacedObjects.Num(), Palms = B->PalmInstances.Num();
	const FOsdsPlacedObject Good = B->PlacedObjects.Last();
	const FVector GoodAt = B->Layer(EOsdsTileLayer::Props).Positions[Good.V0];
	TestTrue(TEXT("the pole starts in the road"), OnCarriageway(*B, FVector2d(200.0, 252.0)));
	OsdsTileAudit::Run(*B, true);
	TestEqual(TEXT("two objects in the road found"), Found(*B, EOsdsAuditRule::ObjectInRoad), 2);
	TestEqual(TEXT("none left"), Left(*B, EOsdsAuditRule::ObjectInRoad), 0);
	TestEqual(TEXT("the pole was moved, not lost"), B->PlacedObjects.Num(), Records);
	TestEqual(TEXT("so was the palm"), B->PalmInstances.Num(), Palms);
	const FOsdsPlacedObject& Pole = B->PlacedObjects[Records - 2];
	const FOsdsMeshData& Props = B->Layer(EOsdsTileLayer::Props);
	for (int32 v = Pole.V0; v < Pole.V1; ++v)
	{
		TestFalse(TEXT("no part of the pole is over the road"), OnCarriageway(*B, FVector2d(Props.Positions[v].X, Props.Positions[v].Y) * 0.01));
	}
	if (TestTrue(TEXT("the pole has its lamp"), B->LampPointsCm.IsValidIndex(Pole.Lamp)))
	{
		TestTrue(TEXT("and the lamp went with it"), FVector2d::Distance(FVector2d(B->LampPointsCm[Pole.Lamp].X, B->LampPointsCm[Pole.Lamp].Y) * 0.01, Pole.FootM) < 0.2);
	}
	TestTrue(TEXT("it stays near its place"), FVector2d::Distance(Pole.FootM, FVector2d(200.0, 252.0)) <= OsdsTileAudit::MaxMoveM);
	const FVector PalmAt = B->PalmInstances.Last().LocationCm;
	TestFalse(TEXT("the palm is off the road"), OnCarriageway(*B, FVector2d(PalmAt.X, PalmAt.Y) * 0.01));
	TestTrue(TEXT("the pole beside the road did not move"), Props.Positions[B->PlacedObjects.Last().V0] == GoodAt);

	// No room beside the road within reach: the object is left out, and the others keep their triangles.
	const TSharedRef<FOsdsTileBuild> Full = Faulty();
	const FOsdsPlacedObject Last = Full->PlacedObjects.Last();
	const int32 FirstVertex = Full->Layer(EOsdsTileLayer::Props).Indices[Last.I0];
	Full->AddBuildingFootprint({ FVector2d(190, 240), FVector2d(210, 240), FVector2d(210, 265), FVector2d(190, 265) }, 9.0, 20.0);
	OsdsTileAudit::Run(*Full, true);
	TestEqual(TEXT("no room: taken out"), Full->PlacedObjects.Num(), Records - 1);
	TestEqual(TEXT("no room: none left in the road"), Left(*Full, EOsdsAuditRule::ObjectInRoad), 0);
	TestEqual(TEXT("no room: the next object still has its own triangles"), Full->Layer(EOsdsTileLayer::Props).Indices[Full->PlacedObjects.Last().I0], FirstVertex);

	// The same tile, the same result.
	const TSharedRef<FOsdsTileBuild> Again = Faulty();
	OsdsTileAudit::Run(*Again, true);
	TestTrue(TEXT("the same tile gives the same result"), Again->Layer(EOsdsTileLayer::Props).Positions == Props.Positions && Again->Layer(EOsdsTileLayer::Props).Indices == Props.Indices
		&& Again->LampPointsCm == B->LampPointsCm && Again->PalmInstances.Last().LocationCm == PalmAt);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTileAuditRecordedTest, "OSDS.World.TileAudit.Recorded", OsdsTileAuditTest::Flags)
bool FOsdsTileAuditRecordedTest::RunTest(const FString& Parameters)
{
	// Every recorded place: what the audit found, fixed and left, and its time. A slow report (Config/Tests/Tags.ini).
	// OSDS_PLACES=key,key picks some. Where the fixes are on, none of the four fixed rules may have a fault left.
	TArray<FString> Roots = { FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("StartPlaces")) };
	const FString Probe = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_PROBE_DIR"));
	if (!Probe.IsEmpty()) Roots.Add(Probe);
	if (OsdsStartTest::CountRecordedPlaces(Roots) == 0)
	{
		AddInfo(OsdsStartTest::NoRecordedPlacesMessage(Roots));
		return true;
	}
	TArray<FString> Only;
	FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_PLACES")).ParseIntoArray(Only, TEXT(","), true);
	constexpr int32 N = static_cast<int32>(EOsdsAuditRule::Count);
	FOsdsTileAuditResult All;
	TArray<double> Times;
	double BuildMs = 0.0;
	for (const FString& Root : Roots)
	{
		TArray<FString> Dirs;
		IFileManager::Get().FindFiles(Dirs, *FPaths::Combine(Root, TEXT("*")), false, true);
		Dirs.Sort();
		for (const FString& Dir : Dirs)
		{
			if (Only.Num() > 0 && !Only.Contains(Dir)) continue;
			FOsdsWorldFrame Frame;
			TMap<FIntPoint, TSharedRef<FOsdsTileBuild>> Built;
			FVector StartCm;
			if (!OsdsStartTest::BuildPlace(FPaths::Combine(Root, Dir), Frame, Built, StartCm)) continue;
			FOsdsTileAuditResult Sum;
			double Worst = 0.0;
			for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built)
			{
				FOsdsTileBuild& B = *Pair.Value;
				const FOsdsTileAuditResult First = B.Audit;
				Times.Add(First.Ms);
				BuildMs += B.BuildMs;
				Worst = FMath::Max(Worst, First.Ms);
				// The road surface counts, and a second look that must find nothing more to fix.
				OsdsTileAudit::Run(B, false, true);
				for (int32 i = 0; i < N; ++i)
				{
					const bool bRoad = i == static_cast<int32>(EOsdsAuditRule::RoadStep) || i == static_cast<int32>(EOsdsAuditRule::EdgeStep);
					Sum.Found[i] += bRoad ? B.Audit.Found[i] : First.Found[i];
					Sum.Checked[i] += First.Checked[i];
					Sum.Fixed[i] += First.Fixed[i];
					Sum.Removed[i] += First.Removed[i];
					Sum.Left[i] += B.Audit.Found[i];
				}
			}
			for (int32 i = 0; i < N; ++i) { All.Found[i] += Sum.Found[i]; All.Checked[i] += Sum.Checked[i]; All.Fixed[i] += Sum.Fixed[i]; All.Removed[i] += Sum.Removed[i]; All.Left[i] += Sum.Left[i]; }
			AddInfo(FString::Printf(TEXT("TILEAUDIT %s: %d tiles, worst %.1f ms: %s"), *Dir, Built.Num(), Worst, *OsdsTileAudit::Describe(Sum)));
		}
	}
	if (!TestTrue(TEXT("tiles were built"), Times.Num() > 0)) return false;
	double Total = 0.0;
	for (const double T : Times) Total += T;
	Times.Sort();
	AddInfo(FString::Printf(TEXT("TILEAUDIT ALL: %d tiles, fixes %s: %s"), Times.Num(), OsdsTileAudit::FixesOn() ? TEXT("on") : TEXT("off"), *OsdsTileAudit::Describe(All)));
	AddInfo(FString::Printf(TEXT("TILEAUDIT TIME: mean %.2f ms, median %.2f, worst %.2f a tile; %.3f %% of the tile build"), Total / Times.Num(), Times[Times.Num() / 2], Times.Last(), 100.0 * Total / FMath::Max(BuildMs, 1.0)));
	if (OsdsTileAudit::FixesOn())
	{
		for (const EOsdsAuditRule R : { EOsdsAuditRule::FloatingBuilding, EOsdsAuditRule::BuriedBuilding, EOsdsAuditRule::RoofGap, EOsdsAuditRule::ObjectInRoad })
		{
			TestEqual(FString::Printf(TEXT("left after the fixes: %s"), OsdsTileAudit::RuleName(R)), All.Left[static_cast<int32>(R)], 0);
		}
	}
	return true;
}

#endif
