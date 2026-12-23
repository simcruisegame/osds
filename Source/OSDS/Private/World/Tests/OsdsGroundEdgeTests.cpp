// Copyright OSDS contributors. All Rights Reserved.
//
// Ground, kerbs and walls where pieces meet (bugs filmed on 4.3): the ground's height on the border of a cut cell,
// a cross street's walk over a road's edge, a road course's kerb without gaps, walls that do not sink into a rise, and
// the ground beside a track where it goes from one Tile to the next.

#include "HAL/IConsoleManager.h"
#include "Math/RandomStream.h"
#include "Misc/AutomationTest.h"
#include "World/OsdsRoadCheck.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsSeamWeb.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTrackDetail.h"
#include "World/OsdsTracks.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsGroundEdgeTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	constexpr double TileM = 550.0;

	struct FSwitch
	{
		IConsoleVariable* Var;
		FString Old;
		FSwitch(const TCHAR* Name, const TCHAR* Value) : Var(IConsoleManager::Get().FindConsoleVariable(Name))
		{
			if (Var) { Old = Var->GetString(); Var->Set(Value, ECVF_SetByConsole); }
		}
		~FSwitch() { if (Var) Var->Set(*Old, ECVF_SetByConsole); }
	};

	/** A Tile whose ground rises RiseM from its v = 0 edge to its v = 1 edge, with one road through Points (Tile units). */
	FOsdsTileData OneRoad(const FIntPoint& Id, double RiseM, const FString& Class, double WidthM, const TArray<FVector2d>& Points)
	{
		FOsdsTileData Data;
		Data.Id = Id;
		Data.Grid = 32;
		for (int32 j = 0; j <= Data.Grid; ++j)
		for (int32 i = 0; i <= Data.Grid; ++i) Data.Heights.Add(static_cast<float>(100.0 + RiseM * j / Data.Grid));
		FOsdsRoadRow Row;
		Row.Class = Class;
		Row.Name = TEXT("Test Road");
		Row.WidthM = WidthM;
		Row.Points = Points;
		Data.Roads.Add(Row);
		return Data;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGroundLookupTest, "OSDS.World.SeamWeb.GroundLookup", OsdsGroundEdgeTest::Flags)
bool FOsdsGroundLookupTest::RunTest(const FString&)
{
	// Cut cells all over a Tile: every point on a cell's own border has a height. The corners are 32-bit numbers in Tile
	// metres, so a border can lie 0.03 mm inside the cell it belongs to; without the nearest-face rule about one such point in
	// nine is on no face (a Python copy: 449 of 4000).
	constexpr int32 Across = 250;
	constexpr double CellM = OsdsGroundEdgeTest::TileM / Across;
	int32 Missed[2] = { 0, 0 };
	for (int32 On = 0; On < 2; ++On)
	{
		OsdsSeamWeb::FGround Ground;
		if (!On) Ground.NearM = 0.0;
		FRandomStream Random(44);
		int32 Asked = 0, Wrong = 0;
		for (int32 n = 0; n < 4000; ++n)
		{
			const int32 X = Random.RandRange(1, Across - 2), Y = Random.RandRange(1, Across - 2), Cell = Y * Across + X;
			if (Ground.Cells.Contains(Cell)) continue;
			// The cell cut in two along a slanting line, 50 m up on a slope of 1 in 10.
			const FVector2d Corner = FVector2d(X, Y) * CellM;
			const FVector2d A(Random.FRandRange(0.1f, 0.9f) * CellM, 0.0), B(Random.FRandRange(0.1f, 0.9f) * CellM, CellM);
			auto Up = [&Corner](const FVector2d& P) { return FVector3f(FVector3d(Corner.X + P.X, Corner.Y + P.Y, 50.0 + 0.1 * P.X)); };
			Ground.Cells.Add(Cell, OsdsSeamWeb::FGround::FTriangle{ Up(FVector2d(0.0, 0.0)), Up(A), Up(B) });
			Ground.Cells.Add(Cell, OsdsSeamWeb::FGround::FTriangle{ Up(FVector2d(0.0, 0.0)), Up(B), Up(FVector2d(0.0, CellM)) });
			Ground.Cells.Add(Cell, OsdsSeamWeb::FGround::FTriangle{ Up(A), Up(FVector2d(CellM, 0.0)), Up(B) });
			Ground.Cells.Add(Cell, OsdsSeamWeb::FGround::FTriangle{ Up(FVector2d(CellM, 0.0)), Up(FVector2d(CellM, CellM)), Up(B) });
			const FVector2d P(0.0, CellM * Random.FRandRange(0.02f, 0.98f));
			double Z = 0.0;
			++Asked;
			if (!Ground.Height(Cell, Corner + P, Z)) ++Missed[On];
			else if (FMath::Abs(Z - (50.0 + 0.1 * P.X)) > 0.001) ++Wrong;
		}
		TestTrue(TEXT("points asked"), Asked > 3000);
		TestEqual(TEXT("points with a wrong height"), Wrong, 0);
	}
	TestTrue(FString::Printf(TEXT("before, some points on a cell border had no ground (%d)"), Missed[0]), Missed[0] > 20);
	TestEqual(TEXT("points on a cell border with no ground"), Missed[1], 0);
	// Half a millimetre outside both faces is their edge; 1 cm outside is a hole and stays one.
	OsdsSeamWeb::FGround Hole;
	Hole.Cells.Add(Across + 1, OsdsSeamWeb::FGround::FTriangle{ FVector3f(3.f, 3.f, 50.f), FVector3f(4.f, 3.f, 51.f), FVector3f(3.f, 4.f, 50.f) });
	double Z = 0.0;
	TestTrue(TEXT("0.5 mm past a face: its edge's height"), Hole.Height(Across + 1, FVector2d(3.5, 2.9995), Z) && FMath::IsNearlyEqual(Z, 50.5, 0.001));
	TestFalse(TEXT("1 cm past a face there is no ground"), Hole.Height(Across + 1, FVector2d(3.5, 2.99), Z));
	// And built with the switch: the Tile's own patch takes it over.
	for (const bool bOn : { false, true })
	{
		const OsdsGroundEdgeTest::FSwitch Near(TEXT("osds.World.SeamWeb.GroundNear"), bOn ? TEXT("1") : TEXT("0"));
		if (!TestNotNull(TEXT("the switch"), Near.Var)) return false;
		const TSharedRef<FOsdsTileBuild> Tile = OsdsTileBuilder::Build(OsdsGroundEdgeTest::OneRoad(FIntPoint(300, 600), 20.0, TEXT("secondary"), 7.0,
			{ FVector2d(0.02, 0.49), FVector2d(0.98, 0.52) }), OsdsGroundEdgeTest::TileM);
		if (Tile->WebGround) TestTrue(TEXT("the switch reaches the Tile"), (Tile->WebGround->NearM > 0.0) == bOn);
		else AddInfo(TEXT("no ground was cut (osds.World.SeamWeb is off): the switch is not checked"));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsEdgeStepsWalkTest, "OSDS.World.EdgeSteps.UnderWalk", OsdsGroundEdgeTest::Flags)
bool FOsdsEdgeStepsWalkTest::RunTest(const FString&)
{
	// The ground lies 0.4 m too low beside a road: the check finds it. With a sidewalk over it nobody sees or drives on
	// that ground: no step. With the walk on one side only, the other side's steps are still found.
	using namespace OsdsGroundEdgeTest;
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(OneRoad(FIntPoint(300, 600), 0.0, TEXT("secondary"), 7.0, { FVector2d(0.02, 0.49), FVector2d(0.98, 0.49) }), TileM);
	if (!TestEqual(TEXT("one road"), B->Roads.Ribbons.Num(), 1)) return false;
	B->WebGround.Reset();
	for (float& H : B->TerrainHeights) H = 99.6f;
	const int32 Bare = OsdsRoadCheck::FindEdgeSteps(*B).Num();
	// A straight road has few stations (steps are counted per station): some on each side, as many left as right.
	TestTrue(FString::Printf(TEXT("low ground in the open is found on both sides (%d steps)"), Bare), Bare >= 4 && Bare % 2 == 0);
	const FOsdsRibbon& Road = B->Roads.Ribbons[0];
	const FOsdsRibbonStation& Mid = Road.St[Road.St.Num() / 2];
	FOsdsMeshData& Concrete = B->Layer(EOsdsTileLayer::Concrete);
	// A slab along one side of the road, from inside the edge's own strip to past the check's reach.
	auto Slab = [&](int32 Side, double UpM)
	{
		double OuterM = 0.0, OuterZ = 0.0;
		B->Roads.OuterEdge(0, Road.St.Num() / 2, Side, OuterM, OuterZ);
		const FVector2d Out = Mid.R * (Side == 0 ? -1.0 : 1.0);
		int32 V[4];
		for (int32 k = 0; k < 4; ++k)
		{
			const FVector2d P = Mid.C + Mid.T * (k == 0 || k == 3 ? -TileM : TileM) + Out * (OuterM + (k < 2 ? -0.3 : 5.0));
			V[k] = Concrete.Add(FVector(P.X, P.Y, Mid.Z + UpM) * 100.0, FVector::UpVector);
		}
		Concrete.Quad(V[0], V[1], V[2], V[3], FVector::UpVector);
	};
	// A bridge's walk 5 m up hides nothing.
	int32 Covered = 0;
	for (const int32 Side : { 0, 1 }) Slab(Side, 5.0);
	TestEqual(TEXT("concrete 5 m up: every step is still found"), OsdsRoadCheck::FindEdgeSteps(*B, OsdsRoadCheck::DefaultEdgeThresholdCm, &Covered).Num(), Bare);
	TestEqual(TEXT("concrete 5 m up: every sample is measured"), Covered, 0);
	// On the ground it does, under that bridge too.
	int32 Left[2] = { 0, 0 };
	for (int32 Side = 0; Side < 2; ++Side)
	{
		Slab(Side, 0.15);
		Left[Side] = OsdsRoadCheck::FindEdgeSteps(*B, OsdsRoadCheck::DefaultEdgeThresholdCm, &Covered).Num();
	}
	TestTrue(FString::Printf(TEXT("a walk on one side: the other side's steps stay (%d)"), Left[0]), Left[0] == Bare / 2);
	TestEqual(TEXT("a walk on both sides: none"), Left[1], 0);
	TestTrue(TEXT("the samples left out are counted"), Covered > 0);
	// A curb and what is none, with heights the check found in Miami Beach (2026-12-22; m).
	using OsdsRoadCheck::IsKerbFace;
	TestTrue(TEXT("Lincoln Terrace, where its own kerb ends: gutter to curb top"), IsKerbFace(0.513, 0.663, 0.663));
	TestTrue(TEXT("a cross street's walk that begins in the next 5 cm"), IsKerbFace(0.843, 1.017, 1.038));
	TestFalse(TEXT("ground that rises and ends 10 cm short of a walk"), IsKerbFace(0.911, 1.088, 1.193));
	TestFalse(TEXT("a rise higher than a curb"), IsKerbFace(0.45, 0.89, 0.89));
	TestFalse(TEXT("a fall"), IsKerbFace(0.480, 0.302, 0.302));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWholeKerbsTest, "OSDS.World.Tracks.WholeKerbs", OsdsGroundEdgeTest::Flags)
bool FOsdsWholeKerbsTest::RunTest(const FString&)
{
	using namespace OsdsGroundEdgeTest;
	// Stations at any spacing, closer than a block too: the pieces cover the whole way, in turn red and white.
	double At = 0.0, Covered = 0.0;
	for (const double Step : { 2.0, 0.7, 0.3, 1.2, 3.1, 0.05, 2.0 })
	{
		double Reached = At;
		for (const OsdsTrackDetail::FKerbPiece& P : OsdsTrackDetail::KerbPieces(At, At + Step, 1.2))
		{
			TestEqual(TEXT("no gap"), P.From, Reached, 1e-5);
			TestTrue(TEXT("inside its own block"), P.From >= P.BlockIndex * 1.2 - 1e-6 && P.To <= (P.BlockIndex + 1) * 1.2 + 1e-6);
			Covered += P.To - P.From;
			Reached = P.To;
		}
		TestEqual(TEXT("to the station"), Reached, At + Step, 1e-5);
		At += Step;
	}
	TestEqual(TEXT("all of it"), Covered, At, 1e-4);

	// Built: a bend of 60 m radius. The red blocks' area with the switch on and off.
	TArray<FVector2d> Bend;
	for (int32 k = 0; k <= 36; ++k)
	{
		const double Angle = UE_DOUBLE_PI * k / 36.0;
		Bend.Add(FVector2d(0.5, 0.5) + FVector2d(FMath::Cos(Angle), FMath::Sin(Angle)) * (60.0 / TileM));
	}
	double Red[2] = { 0.0, 0.0 };
	for (int32 On = 0; On < 2; ++On)
	{
		const FSwitch Whole(TEXT("osds.Track.WholeKerbs"), On ? TEXT("1") : TEXT("0"));
		if (!TestNotNull(TEXT("the switch"), Whole.Var)) return false;
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(OneRoad(FIntPoint(300, 600), 0.0, OsdsTracks::RacewayClass, 12.0, Bend), TileM);
		const FOsdsMeshData& Paint = B->Layer(EOsdsTileLayer::Paint);
		for (int32 I = 0; I + 2 < Paint.Indices.Num(); I += 3)
		{
			const FLinearColor& C = Paint.Colors[Paint.Indices[I]];
			if (C.R < 0.3f || C.G > 0.1f || C.B > 0.1f) continue;
			const FVector A = Paint.Positions[Paint.Indices[I]];
			Red[On] += 0.5 * FVector::CrossProduct(Paint.Positions[Paint.Indices[I + 1]] - A, Paint.Positions[Paint.Indices[I + 2]] - A).Size() / 1.e4;
		}
	}
	TestTrue(FString::Printf(TEXT("red kerb: %.1f m^2 with whole blocks, %.1f m^2 before"), Red[1], Red[0]), Red[0] > 5.0 && Red[1] > 1.05 * Red[0]);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWallFeetTest, "OSDS.World.Tracks.WallFeet", OsdsGroundEdgeTest::Flags)
bool FOsdsWallFeetTest::RunTest(const FString&)
{
	// A wall 1.07 m high along ground that rises 1.5 m and falls again every 6 m. On the ground at its pieces' ends it sank out
	// of sight between them; on its own feet its top is never less than its height over the ground.
	constexpr double HighM = 1.07;
	auto Ground = [](const FVector2d& P) { return 20.0 + 1.5 * FMath::Abs(FMath::Sin(UE_DOUBLE_PI * P.X / 6.0)); };
	auto Lowest = [&](double Piece, bool bFeet)
	{
		TArray<TPair<FVector2d, FVector2d>> Pieces;
		for (double X = 0.0; X < 59.0; X += Piece) Pieces.Emplace(FVector2d(X, 5.0), FVector2d(X + Piece, 5.0));
		const TArray<FVector2d> Feet = OsdsTrackDetail::WallFeet(Pieces, Ground, [](const FVector2d&) { return false; });
		double Low = 1.e9;
		for (int32 i = 0; i < Pieces.Num(); ++i)
		{
			const double Za = bFeet ? Feet[i].X : Ground(Pieces[i].Key), Zb = bFeet ? Feet[i].Y : Ground(Pieces[i].Value);
			for (int32 k = 0; k <= 20; ++k)
			{
				const double T = k / 20.0;
				Low = FMath::Min(Low, FMath::Lerp(Za, Zb, T) + HighM - Ground(FMath::Lerp(Pieces[i].Key, Pieces[i].Value, T)));
			}
			if (bFeet && i > 0) TestEqual(TEXT("pieces meet at one height"), Feet[i].X, Feet[i - 1].Y, 1e-9);
		}
		return Low;
	};
	const double Before = Lowest(6.0, false), Now = Lowest(3.0, true);
	TestTrue(FString::Printf(TEXT("the old way sinks into the ground (%.2f m)"), Before), Before < 0.0);
	TestTrue(FString::Printf(TEXT("now it stands clear (%.2f m)"), Now), Now > HighM - 0.05);
	// An even slope of 3 in 10: on the ground, not up to one piece's rise (0.9 m) too high.
	auto Hill = [](const FVector2d& P) { return 0.3 * P.X; };
	TArray<TPair<FVector2d, FVector2d>> Slope;
	for (int32 k = 0; k < 6; ++k) Slope.Emplace(FVector2d(3.0 * k, 0.0), FVector2d(3.0 * (k + 1), 0.0));
	double High = 0.0;
	const TArray<FVector2d> OnHill = OsdsTrackDetail::WallFeet(Slope, Hill, [](const FVector2d&) { return false; });
	for (int32 i = 0; i < Slope.Num(); ++i) High = FMath::Max3(High, FMath::Abs(OnHill[i].X - Hill(Slope[i].Key)), FMath::Abs(OnHill[i].Y - Hill(Slope[i].Value)));
	TestTrue(FString::Printf(TEXT("on an even slope the foot is on the ground (%.3f m off)"), High), High < 1e-6);
	// Level ground: as before. In the next Tile's direction: the ground's own height.
	TArray<TPair<FVector2d, FVector2d>> One;
	One.Emplace(FVector2d(0.0, 0.0), FVector2d(3.0, 0.0));
	const TArray<FVector2d> Level = OsdsTrackDetail::WallFeet(One, [](const FVector2d&) { return 7.0; }, [](const FVector2d&) { return false; });
	TestTrue(TEXT("level ground"), Level.Num() == 1 && Level[0].Equals(FVector2d(7.0, 7.0), 1e-9));
	const TArray<FVector2d> Seam = OsdsTrackDetail::WallFeet(One, Ground, [](const FVector2d& P) { return P.X < 0.01; });
	TestTrue(TEXT("the Seam's end keeps the shared ground"), Seam.Num() == 1 && FMath::IsNearlyEqual(Seam[0].X, 20.0, 1e-9) && Seam[0].Y > 21.4);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSeamGroundTest, "OSDS.World.Tracks.SeamGround", OsdsGroundEdgeTest::Flags)
bool FOsdsSeamGroundTest::RunTest(const FString&)
{
	// A race track crosses from one Tile to the next on a hillside of 1 in 4, square to the line between them or at 45 degrees.
	// The ground on that line, up to a cell past the shoulder, does not stand over the shoulder; both Tiles have the same
	// ground there, whether the second knows the first or both were built at once; and far from the track it is the natural ground.
	using namespace OsdsGroundEdgeTest;
	constexpr double RiseM = 0.25 * TileM, WidthM = 12.0;
	const FIntPoint West(300, 600), East(301, 600);
	for (const bool bSlant : { false, true })
	for (const bool bTold : { false, true })
	for (const bool bOn : { false, true })
	{
		const FSwitch Ground(TEXT("osds.World.SeamGround"), bOn ? TEXT("1") : TEXT("0"));
		if (!TestNotNull(TEXT("the switch"), Ground.Var)) return false;
		const FVector2d From = bSlant ? FVector2d(0.6, 0.1) : FVector2d(0.3, 0.5), To = bSlant ? FVector2d(0.4, 0.9) : FVector2d(0.7, 0.5);
		const TSharedRef<FOsdsTileBuild> A = OsdsTileBuilder::Build(OneRoad(West, RiseM, OsdsTracks::RacewayClass, WidthM, { From, FVector2d(1.0, 0.5) }), TileM);
		TArray<FOsdsSeamEnd> Ends;
		if (bTold) Ends = OsdsTileBuilder::NeighbourContracts(East, TileM, [&A, West](const FIntPoint& T) -> const FOsdsTileBuild* { return T == West ? &A.Get() : nullptr; });
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(OneRoad(East, RiseM, OsdsTracks::RacewayClass, WidthM, { FVector2d(0.0, 0.5), To }), TileM, Ends);
		const FOsdsSeamEnd* End = A->SeamEnds.FindByPredicate([](const FOsdsSeamEnd& E) { return E.P.X > TileM - 1.0; });
		if (!TestNotNull(TEXT("the track ends on the Seam"), End) || !TestEqual(TEXT("one grid"), A->TerrainN, B->TerrainN)) return false;
		const int32 N = A->TerrainN, Stride = N + 1;
		const double Square = FMath::Abs(End->T.X), UpZ = FMath::Max(End->HL, End->HR), ShoulderM = (0.5 * WidthM + 1.2) / Square;
		TestTrue(TEXT("the crossing's angle"), bSlant ? FMath::IsNearlyEqual(Square, UE_DOUBLE_INV_SQRT_2, 0.05) : Square > 0.99);
		double Over = -1.e9, FarOff = 0.0;
		int32 Beside = 0;
		for (int32 j = 0; j <= N; ++j)
		{
			const double Up = j * TileM / N - End->P.Y, Za = A->TerrainHeights[j * Stride + N];
			if (Up > ShoulderM && Up < ShoulderM + 3.0) { ++Beside; Over = FMath::Max(Over, Za - UpZ); }
			if (FMath::Abs(Up) > ShoulderM + 30.0) FarOff = FMath::Max(FarOff, FMath::Abs(Za - A->NaturalHeights[j * Stride + N]));
		}
		const double Apart = OsdsTileBuilder::CheckBorder(*A, *B).WorstGroundM;
		const FString What = FString::Printf(TEXT("%s, %s, %s: %d points beside the shoulder, ground up to %.2f m over the track's edge; the Tiles differ by %.3f m; %.3f m off the natural ground far away"),
			bOn ? TEXT("on") : TEXT("off"), bSlant ? TEXT("45 degrees") : TEXT("square"), bTold ? TEXT("the second Tile knows the first") : TEXT("both at once"), Beside, Over, Apart, FarOff);
		AddInfo(What);
		TestTrue(What, Beside > 0 && Apart < 0.02 && FarOff < 0.001 && (bOn ? Over < 0.0 : Over > 0.2));
	}
	// The second Tile does not have the road at all: told of the first's end, it still has the same ground on the line.
	{
		const FSwitch Ground(TEXT("osds.World.SeamGround"), TEXT("1"));
		const TSharedRef<FOsdsTileBuild> A = OsdsTileBuilder::Build(OneRoad(West, RiseM, OsdsTracks::RacewayClass, WidthM, { FVector2d(0.3, 0.5), FVector2d(1.0, 0.5) }), TileM);
		const TArray<FOsdsSeamEnd> Ends = OsdsTileBuilder::NeighbourContracts(East, TileM, [&A, West](const FIntPoint& T) -> const FOsdsTileBuild* { return T == West ? &A.Get() : nullptr; });
		const FOsdsTileData Without = OneRoad(East, RiseM, TEXT("secondary"), 7.0, { FVector2d(0.3, 0.2), FVector2d(0.7, 0.2) });
		TestTrue(TEXT("told of a road it does not have: no crack"), OsdsTileBuilder::CheckBorder(*A, *OsdsTileBuilder::Build(Without, TileM, Ends)).WorstGroundM < 0.02);
		TestTrue(TEXT("not told: the crack is measured"), OsdsTileBuilder::CheckBorder(*A, *OsdsTileBuilder::Build(Without, TileM)).WorstGroundM > 0.2);
	}
	return true;
}

#endif
