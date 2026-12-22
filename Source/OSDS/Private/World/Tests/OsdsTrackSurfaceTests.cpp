// Copyright OSDS contributors. All Rights Reserved.

#include "Atlas/OsdsAtlasClient.h"
#include "HAL/PlatformMisc.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTrackDetail.h"
#include "World/OsdsTracks.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsTrackSurfaceTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	/** A tile with gently sloping ground (the same function in every tile) and no roads. */
	FOsdsTileData Ground(const FIntPoint& Id)
	{
		FOsdsTileData Data;
		Data.Id = Id;
		Data.Grid = 32;
		for (int32 j = 0; j <= Data.Grid; ++j)
		for (int32 i = 0; i <= Data.Grid; ++i)
		{
			Data.Heights.Add(static_cast<float>(250.0 + 3.0 * (static_cast<double>(i) / Data.Grid + Id.X % 8) - 2.0 * (static_cast<double>(j) / Data.Grid + Id.Y % 8)));
		}
		return Data;
	}

	/** Adds a line (global tile units) to the tile's roads, clipped to the tile with points on its edges. */
	void AddRoad(FOsdsTileData& Data, const FString& Class, const FString& Name, double WidthM, const TArray<FVector2d>& Line)
	{
		const FVector2d Origin(Data.Id.X, Data.Id.Y);
		FOsdsRoadRow Row;
		Row.Class = Class;
		Row.Name = Name;
		Row.WidthM = WidthM;
		auto Flush = [&]()
		{
			if (Row.Points.Num() >= 2) Data.Roads.Add(Row);
			Row.Points.Reset();
		};
		for (int32 i = 0; i + 1 < Line.Num(); ++i)
		{
			const FVector2d A = Line[i] - Origin, B = Line[i + 1] - Origin;
			double T0 = 0.0, T1 = 1.0;
			if (!OsdsTrackDetail::ClipToSquare(A, B, 1.0, T0, T1)) { Flush(); continue; }
			if (T0 > 0.0 || Row.Points.IsEmpty()) { Flush(); Row.Points.Add(FMath::Lerp(A, B, T0)); }
			Row.Points.Add(FMath::Lerp(A, B, T1));
			if (T1 < 1.0) Flush();
		}
		Flush();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackBundledSurfacesTest, "OSDS.World.Tracks.BundledSurfaces", OsdsTrackSurfaceTest::Flags)
bool FOsdsTrackBundledSurfacesTest::RunTest(const FString&)
{
	// Every banked track's racing surface ships with the game: a tile build reads no ground and no network.
	// A curated loop, width or bank that changed since the heights were written fails here (rewrite them with
	// OSDS.Network.Tracks.BakeSurfaces).
	int32 Banked = 0;
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		if (!Track.bBanked) continue;
		++Banked;
		const FVector2d TileF = OsdsGeo::LonLatToTile(Track.StartLon, Track.StartLat);
		const FIntPoint Tile(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
		FOsdsTrackFrame Frame;
		if (!TestTrue(Track.Id + TEXT(": has a frame"), OsdsTracks::MakeFrame(Track, Tile, OsdsGeo::TileSizeMetres(Track.StartLat), Frame))) continue;
		const TSharedPtr<const FOsdsTrackSurface> Surface = OsdsTracks::SurfaceFor(Frame);
		if (!TestTrue(Track.Id + TEXT(": has a bundled surface matching its data"), Surface.IsValid())) continue;
		TestEqual(Track.Id + TEXT(": one height per loop vertex"), Surface->CentreZ.Num(), Frame.Loop.Num() - 1);
		double Worst = 0.0;
		for (int32 k = 0; k < Surface->CentreZ.Num(); ++k)
		{
			Worst = FMath::Max(Worst, FMath::Abs(Surface->CentreZ[(k + 1) % Surface->CentreZ.Num()] - Surface->CentreZ[k]));
		}
		// A step of the loop is about 5 m; a metre in it would be a 20 % grade (estimate of a broken fit).
		TestTrue(FString::Printf(TEXT("%s: no jump round the lap (worst %.2f m)"), *Track.Id, Worst), Worst < 1.0);
	}
	TestTrue(TEXT("22 banked tracks"), Banked >= 22);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackOneSurfaceTest, "OSDS.World.Tracks.OneSurfaceAcrossSeam", OsdsTrackSurfaceTest::Flags)
bool FOsdsTrackOneSurfaceTest::RunTest(const FString&)
{
	// lab/tracks/seam-overlap-design.md, "TRACK ONE SURFACE": two tiles either side of a Seam, each with the
	// oval and a road course that crosses it at a shallow angle. Every carriageway point on the oval lies on
	// the track's one surface, and the two tiles agree on the Seam, within 2 cm.
	using namespace OsdsTrackSurfaceTest;
	const FOsdsTrack* Track = OsdsTracks::All().FindByPredicate([](const FOsdsTrack& T) { return T.Id == TEXT("kansas"); });
	if (!TestNotNull(TEXT("Kansas"), Track)) return false;
	const double Side = OsdsGeo::TileSizeMetres(Track->StartLat);
	const FVector2d StartF = OsdsGeo::LonLatToTile(Track->StartLon, Track->StartLat);
	const FIntPoint Home(FMath::FloorToInt(StartF.X), FMath::FloorToInt(StartF.Y));
	FOsdsTrackFrame HomeFrame;
	if (!TestTrue(TEXT("a frame"), OsdsTracks::MakeFrame(*Track, Home, Side, HomeFrame))) return false;
	const int32 N = HomeFrame.Loop.Num() - 1;
	auto Global = [&](const FVector2d& Local) { return FVector2d(Home.X, Home.Y) + Local / Side; };
	auto TileOf = [](const FVector2d& G) { return FIntPoint(FMath::FloorToInt(G.X), FMath::FloorToInt(G.Y)); };
	// The first place the loop crosses from one tile into an edge neighbour.
	int32 Cross = INDEX_NONE;
	for (int32 k = 0; k < N && Cross == INDEX_NONE; ++k)
	{
		const FIntPoint D = TileOf(Global(HomeFrame.Loop[(k + 1) % N])) - TileOf(Global(HomeFrame.Loop[k]));
		if (FMath::Abs(D.X) + FMath::Abs(D.Y) == 1) Cross = k;
	}
	if (!TestTrue(TEXT("the loop crosses a Seam"), Cross != INDEX_NONE)) return false;
	const FIntPoint Ids[2] = { TileOf(Global(HomeFrame.Loop[Cross])), TileOf(Global(HomeFrame.Loop[(Cross + 1) % N])) };

	TArray<FVector2d> Oval, Course;
	for (int32 k = 0; k <= N; ++k) Oval.Add(Global(HomeFrame.Loop[k % N]));
	// The road course: from 5 m outside the oval's line to 5 m inside it over about 300 m round the Seam.
	for (int32 o = -30; o <= 30; ++o)
	{
		const int32 k = ((Cross + o) % N + N) % N;
		Course.Add(Global(HomeFrame.Loop[k] - HomeFrame.Out[k] * (o / 6.0)));
	}

	TMap<FIntPoint, TSharedRef<FOsdsTileBuild>> Built;
	for (const FIntPoint& Id : Ids)
	{
		FOsdsTileData Data = Ground(Id);
		AddRoad(Data, OsdsTracks::RacewayClass, TEXT("Oval"), Track->WidthM, Oval);
		AddRoad(Data, OsdsTracks::RacewayClass, TEXT("Road course"), Track->WidthM, Course);
		const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(Id, Side, [&Built](const FIntPoint& P) -> const FOsdsTileBuild*
		{
			const TSharedRef<FOsdsTileBuild>* Found = Built.Find(P);
			return Found ? &Found->Get() : nullptr;
		});
		Built.Add(Id, OsdsTileBuilder::Build(Data, Side, Contracts));
	}

	const double Half = 0.5 * Track->WidthM;
	FOsdsTrackFrame Frames[2];
	TSharedPtr<const FOsdsTrackSurface> Surfaces[2];
	for (int32 t = 0; t < 2; ++t)
	{
		if (!TestTrue(TEXT("tile frame"), OsdsTracks::MakeFrame(*Track, Ids[t], Side, Frames[t]))) return false;
		Surfaces[t] = OsdsTracks::SurfaceFor(Frames[t]);
		if (!TestTrue(TEXT("a bundled surface"), Surfaces[t].IsValid())) return false;
		int32 Checked = 0;
		double Worst = 0.0;
		for (const FOsdsRibbon& Ribbon : Built[Ids[t]]->Roads.Ribbons)
		{
			if (!Ribbon.bTrack || Ribbon.bPit) continue;
			TArray<FVector2d> Cols[5];
			FOsdsRoadNetwork::BuildRibbonColumns(Ribbon, Cols);
			for (int32 i = 0; i < Ribbon.St.Num(); ++i)
			{
				for (int32 c = 0; c < 5; ++c)
				{
					double Dist = 0.0, Z = 0.0, W = 0.0;
					FVector2d Outward;
					if (!Frames[t].Nearest(Cols[c][i], Dist, Outward) || Dist > Half - 0.5) continue;
					if (!OsdsTracks::SurfaceAt(Frames[t], *Surfaces[t], Cols[c][i], Z, W)) continue;
					++Checked;
					Worst = FMath::Max(Worst, FMath::Abs(Ribbon.St[i].Column(c) - Z));
				}
			}
		}
		const FString What = FString::Printf(TEXT("tile %d_%d: %d carriageway points on the oval, worst %.3f m off the one surface"), Ids[t].X, Ids[t].Y, Checked, Worst);
		AddInfo(What);
		TestTrue(What, Checked > 100 && Worst <= 0.02);
	}

	// Across the Seam: the same points of the shared edge, asked of both tiles' meshes.
	const FIntPoint Step = Ids[1] - Ids[0];
	int32 SeamPoints = 0;
	double SeamWorst = 0.0, SurfaceWorst = 0.0;
	for (double Along = 0.0; Along <= Side; Along += 0.5)
	{
		// In the first tile's metres; Inward points from the Seam into the first tile.
		const FVector2d OnSeam = Step.X != 0 ? FVector2d(Step.X > 0 ? Side : 0.0, Along) : FVector2d(Along, Step.Y > 0 ? Side : 0.0);
		const FVector2d Inward(-Step.X, -Step.Y);
		const FVector2d InSecond = OnSeam - FVector2d(Step.X, Step.Y) * Side;
		double Dist = 0.0;
		FVector2d Outward;
		if (!Frames[0].Nearest(OnSeam, Dist, Outward) || Dist > Half - 1.0) continue;
		FOsdsRoadHit A, B;
		if (!Built[Ids[0]]->Roads.FindCarriageway(OnSeam + Inward * 0.01, A) || !Built[Ids[1]]->Roads.FindCarriageway(InSecond - Inward * 0.01, B)) continue;
		++SeamPoints;
		SeamWorst = FMath::Max(SeamWorst, FMath::Abs(A.Height - B.Height));
		double Za = 0.0, Zb = 0.0, W = 0.0;
		OsdsTracks::SurfaceAt(Frames[0], *Surfaces[0], OnSeam, Za, W);
		OsdsTracks::SurfaceAt(Frames[1], *Surfaces[1], InSecond, Zb, W);
		SurfaceWorst = FMath::Max(SurfaceWorst, FMath::Abs(Za - Zb));
	}
	const FString What = FString::Printf(TEXT("Seam: %d points, tiles differ by up to %.3f m (surface %.4f m)"), SeamPoints, SeamWorst, SurfaceWorst);
	AddInfo(What);
	TestTrue(What, SeamPoints >= 8 && SeamWorst <= 0.02 && SurfaceWorst <= 0.001);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackSeamLiftTest, "OSDS.World.Tracks.LapAlongSeam", OsdsTrackSurfaceTest::Flags)
bool FOsdsTrackSeamLiftTest::RunTest(const FString&)
{
	// Every banked oval, with a pit road 5 to 13 m inside its bottom edge, in the tile where the most of the lap lies beside a
	// tile's edge and in the one where the most of the pit road does: both stay on the oval's one surface with the ground far
	// under them (the shelf outside the wall is then higher than the lap a cell further down the bank: Kansas was lifted
	// 0.43 m) and with the ground over them.
	using namespace OsdsTrackSurfaceTest;
	constexpr double PitWidthM = 8.0, PitInM = 9.0; // its near edge over 2 m from the lap: closer is a join, which is never lifted
	int32 Ovals = 0, PitOvals = 0;
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		if (!Track.bBanked) continue;
		// A road course on an oval has the oval's own centre (Charlotte, Indianapolis): the world lays the first of the two there,
		// so a tile has no surface of the second's to be held against.
		if (OsdsTracks::Near(Track.CentreLon, Track.CentreLat) != &Track) { AddInfo(Track.Id + TEXT(": its place is laid as another track's oval")); continue; }
		const FVector2d StartF = OsdsGeo::LonLatToTile(Track.StartLon, Track.StartLat);
		const FIntPoint Home(FMath::FloorToInt(StartF.X), FMath::FloorToInt(StartF.Y));
		const double Side = OsdsGeo::TileSizeMetres(Track.StartLat);
		FOsdsTrackFrame HomeFrame;
		if (!TestTrue(Track.Id + TEXT(": a frame"), OsdsTracks::MakeFrame(Track, Home, Side, HomeFrame))) continue;
		const int32 N = HomeFrame.Loop.Num() - 1;
		const double Half = 0.5 * FMath::Max(Track.WidthM, 1.0);
		// A line round the oval, metres out from the lap's middle, and the tile with the most of it beside an edge.
		struct FAround
		{
			TArray<FVector2d> Points;
			FIntPoint Id = FIntPoint::ZeroValue;
			int32 Most = 0;
		};
		auto Around = [&](double OutM, double HalfW)
		{
			FAround A;
			TMap<FIntPoint, int32> Beside;
			for (int32 k = 0; k <= N; ++k)
			{
				const int32 At = k % N;
				const FVector2d G = FVector2d(Home.X, Home.Y) + (HomeFrame.Loop[At] + HomeFrame.Out[At] * (HomeFrame.MappedOut[At] + OutM)) / Side;
				A.Points.Add(G);
				const FIntPoint Id(FMath::FloorToInt(G.X), FMath::FloorToInt(G.Y));
				const FVector2d In = (G - FVector2d(Id.X, Id.Y)) * Side;
				if (FMath::Min(FMath::Min(In.X, In.Y), FMath::Min(Side - In.X, Side - In.Y)) < HalfW + 4.0) ++Beside.FindOrAdd(Id);
			}
			for (const TPair<FIntPoint, int32>& Pair : Beside) if (Pair.Value > A.Most) { A.Id = Pair.Key; A.Most = Pair.Value; }
			return A;
		};
		const FAround Lap = Around(0.0, Half), Pit = Around(-Half - PitInM, 0.5 * PitWidthM);
		if (Lap.Most == 0) AddInfo(Track.Id + TEXT(": no lap beside a tile's edge"));
		if (Pit.Most == 0) AddInfo(Track.Id + TEXT(": no pit road beside a tile's edge"));
		TArray<FIntPoint> Ids;
		if (Lap.Most > 0) Ids.AddUnique(Lap.Id);
		if (Pit.Most > 0) Ids.AddUnique(Pit.Id);
		for (const FIntPoint& Id : Ids)
		{
			const bool bLapTile = Lap.Most > 0 && Id == Lap.Id, bPitTile = Pit.Most > 0 && Id == Pit.Id;
			FOsdsTrackFrame Frame;
			if (!TestTrue(Track.Id + TEXT(": a tile frame"), OsdsTracks::MakeFrame(Track, Id, Side, Frame))) continue;
			const TSharedPtr<const FOsdsTrackSurface> Surface = OsdsTracks::SurfaceFor(Frame);
			if (!TestTrue(Track.Id + TEXT(": a bundled surface"), Surface.IsValid())) continue;
			if (bLapTile) ++Ovals;
			if (bPitTile) ++PitOvals;
			double Low = Surface->CentreZ[0], High = Surface->CentreZ[0];
			for (const double Z : Surface->CentreZ) { Low = FMath::Min(Low, Z); High = FMath::Max(High, Z); }
			for (const bool bOver : { false, true })
			{
				if (!bOver && !bLapTile) continue; // ground under it never lifted a pit road this far from the wall
				FOsdsTileData Data = Ground(Id);
				for (float& H : Data.Heights) H = static_cast<float>(bOver ? High + 1.0 : Low - 6.0);
				AddRoad(Data, OsdsTracks::RacewayClass, TEXT("Oval"), Track.WidthM, Lap.Points);
				AddRoad(Data, OsdsTracks::RacewayClass, TEXT("Pit Road"), PitWidthM, Pit.Points);
				const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, Side);
				int32 Checked[2] = { 0, 0 }; // the lap, the pit road
				double Worst[2] = { 0.0, 0.0 };
				for (const FOsdsRibbon& Ribbon : B->Roads.Ribbons)
				{
					if (!Ribbon.bTrack) continue;
					const int32 Which = Ribbon.bPit ? 1 : 0;
					for (const FOsdsRibbonStation& St : Ribbon.St)
					for (int32 c = 0; c < 5; ++c)
					{
						double Z = 0.0, W = 0.0;
						if (!OsdsTracks::SurfaceAt(Frame, *Surface, St.C + St.R * (FOsdsRibbonStation::ColumnOffset(c) * St.HalfW), Z, W) || W < 0.999) continue;
						++Checked[Which];
						Worst[Which] = FMath::Max(Worst[Which], FMath::Abs(St.Column(c) - Z));
					}
				}
				const FString What = FString::Printf(TEXT("%s, tile %d_%d, ground %s them: %d lap points, worst %.3f m off the oval's surface; %d pit road points, worst %.3f m"),
					*Track.Id, Id.X, Id.Y, bOver ? TEXT("over") : TEXT("under"), Checked[0], Worst[0], Checked[1], Worst[1]);
				AddInfo(What);
				TestTrue(What, (!bLapTile || Checked[0] > 0) && (!bPitTile || Checked[1] > 0) && Worst[0] <= 0.02 && Worst[1] <= 0.02);
			}
		}
	}
	TestTrue(FString::Printf(TEXT("ovals with lap beside a tile's edge (%d)"), Ovals), Ovals >= 10);
	TestTrue(FString::Printf(TEXT("ovals with pit road beside a tile's edge (%d)"), PitOvals), PitOvals >= 10);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackWallCrossingTest, "OSDS.World.Tracks.WallMidSegmentCrossing", OsdsTrackSurfaceTest::Flags)
bool FOsdsTrackWallCrossingTest::RunTest(const FString&)
{
	// A road crosses the middle of a wall segment whose two ends are clear of it: the check along the
	// segment finds it, and the wall is trimmed to the two stretches either side, not dropped.
	using namespace OsdsTrackSurfaceTest;
	const FIntPoint Id(15504, 25019);
	const double Side = OsdsGeo::TileSizeMetres(39.1);
	FOsdsTileData Data = Ground(Id);
	const FVector2d Origin(Id.X, Id.Y);
	AddRoad(Data, TEXT("service"), TEXT("Crossing"), 5.0, { Origin + FVector2d(0.5, 0.3), Origin + FVector2d(0.5, 0.7) });
	FOsdsRoadNetwork Roads;
	Roads.Build(Data, Side, TArray<FOsdsSeamEnd>());
	const FVector2d Mid(0.5 * Side, 0.5 * Side);
	const FVector2d W0 = Mid - FVector2d(10.0, 0.0), W1 = Mid + FVector2d(10.0, 0.0);
	auto Blocked = [&](double T)
	{
		FOsdsRoadHit Hit;
		return Roads.FindCarriageway(FMath::Lerp(W0, W1, T), Hit);
	};
	TestFalse(TEXT("the segment's start is clear"), Blocked(0.0));
	TestFalse(TEXT("the segment's end is clear"), Blocked(1.0));
	TestTrue(TEXT("its middle is on the road"), Blocked(0.5));
	const TArray<FVector2d> Spans = OsdsTrackDetail::ClearSpans(0.0, 1.0, 20.0, Blocked);
	if (!TestEqual(TEXT("two clear stretches"), Spans.Num(), 2)) return false;
	TestEqual(TEXT("the first starts at the start"), Spans[0].X, 0.0, 1e-9);
	TestEqual(TEXT("the second ends at the end"), Spans[1].Y, 1.0, 1e-9);
	const double GapM = (Spans[1].X - Spans[0].Y) * 20.0;
	TestTrue(FString::Printf(TEXT("only the road's width is cut out (%.2f m)"), GapM), GapM > 4.0 && GapM < 6.5);
	for (const FVector2d& Span : Spans)
	{
		for (double T = Span.X; T <= Span.Y; T += 0.002)
		{
			if (Blocked(T)) { AddError(FString::Printf(TEXT("a kept stretch is on the road at %.3f"), T)); break; }
		}
	}
	TestEqual(TEXT("a segment on the road throughout keeps nothing"), OsdsTrackDetail::ClearSpans(0.45, 0.55, 20.0, Blocked).Num(), 0);

	double T0 = 0.0, T1 = 1.0;
	TestTrue(TEXT("a segment over the tile's edge is clipped"), OsdsTrackDetail::ClipToSquare(FVector2d(-10.0, 5.0), FVector2d(10.0, 5.0), Side, T0, T1));
	TestEqual(TEXT("at the edge"), T0, 0.5, 1e-9);
	TestFalse(TEXT("a segment outside is dropped"), OsdsTrackDetail::ClipToSquare(FVector2d(-10.0, 5.0), FVector2d(-1.0, 5.0), Side, T0, T1));
	return true;
}

/** Writes data/tracks/surfaces.json from the ground the map helper serves. Skipped unless asked. */
class FOsdsBakeSurfacesBase : public FAutomationTestBase
{
public:
	FOsdsBakeSurfacesBase(const FString& InName, const bool bInComplexTask) : FAutomationTestBase(InName, bInComplexTask) {}
	virtual bool CanRunInEnvironment(const FString& TestParams, FString* OutReason, bool* OutWarn) const override
	{
		if (!FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_BAKE_SURFACES")).IsEmpty()) return true;
		if (OutReason) *OutReason = TEXT("set OSDS_BAKE_SURFACES=1 (or track ids) to rewrite data/tracks/surfaces.json");
		if (OutWarn) *OutWarn = false;
		return false;
	}
};

IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FOsdsTrackBakeSurfacesTest, FOsdsBakeSurfacesBase, "OSDS.Network.Tracks.BakeSurfaces", OsdsTrackSurfaceTest::Flags)
bool FOsdsTrackBakeSurfacesTest::RunTest(const FString&)
{
	const FOsdsAtlasConfig Config = FOsdsAtlasConfig::ResolveDefault();
	if (!TestTrue(TEXT("a map helper"), Config.IsConfigured())) return false;
	const FString Pick = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_BAKE_SURFACES"));
	TArray<FString> Picked;
	Pick.ParseIntoArray(Picked, TEXT(","));
	// Rows of tracks not picked this time are kept as the file has them.
	TMap<FString, FString> Rows;
	TArray<FString> Lines;
	FFileHelper::LoadFileToStringArray(Lines, *OsdsTracks::SurfaceDataPath());
	for (const FString& Line : Lines)
	{
		FString Id, Rest;
		if (Line.StartsWith(TEXT("    \"")) && Line.RightChop(5).Split(TEXT("\": "), &Id, &Rest)) { Rest.RemoveFromEnd(TEXT(",")); Rows.Add(Id, Rest); }
	}
	int32 Written = 0;
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		if (!Track.bBanked || (Pick != TEXT("1") && !Picked.Contains(Track.Id))) continue;
		const FVector2d TileF = OsdsGeo::LonLatToTile(Track.StartLon, Track.StartLat);
		const FIntPoint Home(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
		const double Side = OsdsGeo::TileSizeMetres(Track.StartLat);
		FOsdsTrackFrame Frame;
		if (!TestTrue(Track.Id + TEXT(": has a frame"), OsdsTracks::MakeFrame(Track, Home, Side, Frame))) continue;
		TMap<FIntPoint, TSharedPtr<FOsdsTileData>> Tiles;
		TSet<FString> Sources;
		auto GroundAt = [&](const FVector2d& P, double& OutZ)
		{
			const FVector2d G = FVector2d(Home.X, Home.Y) + P / Side;
			const FIntPoint T(FMath::FloorToInt(G.X), FMath::FloorToInt(G.Y));
			TSharedPtr<FOsdsTileData>* Have = Tiles.Find(T);
			if (!Have)
			{
				TSharedPtr<FOsdsTileData> Data = MakeShared<FOsdsTileData>();
				FString Error;
				bool bOk = OsdsTileData::HasBundledTile(T) && OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(T), *Data, Error);
				if (!bOk)
				{
					FOsdsAtlasRequest Request;
					Request.Command = TEXT("tile");
					Request.Args = { FString::FromInt(T.X), FString::FromInt(T.Y) };
					Request.TimeoutSeconds = 180.0;
					const FOsdsAtlasResult Result = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
					bOk = Result.IsOk() && Result.Json.IsValid() && Result.Json->Type == EJson::Object && OsdsTileData::ParseObject(Result.Json->AsObject(), *Data, Error);
				}
				if (bOk) Sources.Add(Data->HeightSource);
				Have = &Tiles.Add(T, bOk ? Data : nullptr);
			}
			if (!Have->IsValid()) return false;
			OutZ = (*Have)->HeightAtUnit(G - FVector2d(T.X, T.Y));
			return true;
		};
		FOsdsTrackSurface Surface;
		if (!TestTrue(Track.Id + TEXT(": the loop's ground is readable"), OsdsTracks::FitSurface(Frame, GroundAt, Surface))) continue;
		TArray<FString> Z;
		for (const double V : Surface.CentreZ) Z.Add(FString::Printf(TEXT("%.3f"), V));
		TArray<FString> Sorted = Sources.Array();
		Sorted.Sort();
		Rows.Add(Track.Id, FString::Printf(TEXT("{\"key\": \"%s\", \"height_source\": \"%s\", \"centre_z_m\": [%s]}"),
			*OsdsTracks::SurfaceKey(Track), *FString::Join(Sorted, TEXT("; ")).ReplaceCharWithEscapedChar(), *FString::Join(Z, TEXT(","))));
		AddInfo(FString::Printf(TEXT("TRACK BAKE %s: %d heights from %d tiles (%s)"), *Track.Id, Surface.CentreZ.Num(), Tiles.Num(), *FString::Join(Sorted, TEXT("; "))));
		++Written;
	}
	Rows.KeySort([](const FString& A, const FString& B) { return A < B; });
	TArray<FString> Body;
	for (const TPair<FString, FString>& Row : Rows) Body.Add(FString::Printf(TEXT("    \"%s\": %s"), *Row.Key, *Row.Value));
	const FString Json = FString::Printf(TEXT("{\n  \"note\": \"Centre height (m) of each banked track's one racing surface at equal shares of its loop, fitted from the ground of the tiles the loop crosses. Written by OSDS.Network.Tracks.BakeSurfaces; do not edit.\",\n  \"tracks\": {\n%s\n  }\n}\n"),
		*FString::Join(Body, TEXT(",\n")));
	TestTrue(TEXT("written"), Written > 0 && FFileHelper::SaveStringToFile(Json, *OsdsTracks::SurfaceDataPath(), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));
	return true;
}

#endif
