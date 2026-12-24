// Copyright OSDS contributors. All Rights Reserved.

#include "Algo/AnyOf.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/ScopeExit.h"
#include "Misc/AutomationTest.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsStreetProps.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTrackCard.h"
#include "World/OsdsTrackDetail.h"
#include "World/OsdsTracks.h"
#include "World/OsdsTileDetail.h"
#include "World/OsdsTrackVenue.h"
#include "World/OsdsVenueMeshes.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsTrackVenueTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	/** A line (lon, lat) as raceway rows: the parts of it inside the tile. */
	void AddRaceway(FOsdsTileData& Data, const TArray<FVector2d>& LonLat, const FString& Name, double WidthM, const FString& Class = OsdsTracks::RacewayClass)
	{
		const FVector2d Origin(Data.Id.X, Data.Id.Y);
		FOsdsRoadRow Row;
		Row.Class = Class;
		Row.Name = Name;
		Row.WidthM = WidthM;
		auto Flush = [&]() { if (Row.Points.Num() >= 2) Data.Roads.Add(Row); Row.Points.Reset(); };
		for (int32 i = 0; i + 1 < LonLat.Num(); ++i)
		{
			const FVector2d A = OsdsGeo::LonLatToTile(LonLat[i].X, LonLat[i].Y) - Origin;
			const FVector2d B = OsdsGeo::LonLatToTile(LonLat[i + 1].X, LonLat[i + 1].Y) - Origin;
			double T0 = 0.0, T1 = 1.0;
			if (!OsdsTrackDetail::ClipToSquare(A, B, 1.0, T0, T1)) { Flush(); continue; }
			if (T0 > 0.0 || Row.Points.IsEmpty()) { Flush(); Row.Points.Add(FMath::Lerp(A, B, T0)); }
			Row.Points.Add(FMath::Lerp(A, B, T1));
			if (T1 < 1.0) Flush();
		}
		Flush();
	}

	/** A flat tile at a track with its course as a raceway and the card's stands and buildings as building rows. */
	FOsdsTileData TileAt(const FOsdsTrack& Track, const FIntPoint& Id)
	{
		FOsdsTileData Data;
		Data.Id = Id;
		Data.Grid = 32;
		Data.Heights.Init(30.f, (Data.Grid + 1) * (Data.Grid + 1));
		const FVector2d Origin(Id.X, Id.Y);
		AddRaceway(Data, Track.CourseLonLat, FString(), Track.WidthM);
		if (const TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> Card = OsdsTrackCards::Find(Track.Id))
		{
			for (const TCHAR* Kind : { TEXT("grandstands"), TEXT("buildings") })
			{
				for (const FOsdsCardFeature& F : Card->Of(Kind))
				{
					if (F.Shape != FOsdsCardFeature::EShape::Area) continue;
					FOsdsBuildingRow B;
					FVector2d Mid = FVector2d::ZeroVector;
					for (const FVector2d& LL : F.LonLat) { B.Ring.Add(OsdsGeo::LonLatToTile(LL.X, LL.Y) - Origin); Mid += B.Ring.Last() / F.LonLat.Num(); }
					if (Mid.X < 0.0 || Mid.Y < 0.0 || Mid.X > 1.0 || Mid.Y > 1.0) continue;
					B.HeightM = F.HeightM > 0.0 ? F.HeightM : 6.0;
					Data.Buildings.Add(B);
				}
			}
		}
		return Data;
	}

	FIntPoint TileOf(double Lon, double Lat)
	{
		const FVector2d T = OsdsGeo::LonLatToTile(Lon, Lat);
		return FIntPoint(FMath::FloorToInt(T.X), FMath::FloorToInt(T.Y));
	}

	/** With bRoads also what the card maps on and through the oval: its other layouts, its pit lane and its paddock's roads, and
	 *  a service road to each tunnel's mouth near the outside wall (the tunnel itself is not in the tiles). The ground is level
	 *  with the lap, so a street meets the wall at its own height. */
	FOsdsTileData DataAt(const FOsdsTrack& Track, const FIntPoint& Id, bool bRoads)
	{
		FOsdsTileData Data = TileAt(Track, Id);
		const TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> Card = OsdsTrackCards::Find(Track.Id);
		if (bRoads && Card.IsValid())
		{
			for (const FOsdsCardFeature& F : Card->Of(TEXT("layouts"))) if (F.Shape == FOsdsCardFeature::EShape::Line) AddRaceway(Data, F.LonLat, FString(), Track.WidthM);
			for (const FOsdsCardFeature& F : Card->Of(TEXT("pit_lane"))) if (F.Shape == FOsdsCardFeature::EShape::Line) AddRaceway(Data, F.LonLat, TEXT("Pit Lane"), OsdsTracks::PitWidthM);
			for (const FOsdsCardFeature& F : Card->Of(TEXT("paddock_roads"))) if (F.Shape == FOsdsCardFeature::EShape::Line) AddRaceway(Data, F.LonLat, FString(), 5.0, TEXT("service"));
			const double SideM = OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Id.Y));
			FOsdsTrackFrame Frame;
			if (OsdsTracks::MakeFrame(Track, Id, SideM, Frame))
			{
				if (const TSharedPtr<const FOsdsTrackSurface> Surface = OsdsTracks::SurfaceFor(Frame); Surface.IsValid() && Surface->IsValid())
				{
					double Sum = 0.0;
					for (const double Z : Surface->CentreZ) Sum += Z;
					Data.Heights.Init(static_cast<float>(Sum / Surface->CentreZ.Num()), (Data.Grid + 1) * (Data.Grid + 1));
				}
				for (const FOsdsCardFeature& F : Card->Of(TEXT("tunnels")))
				{
					if (F.Shape != FOsdsCardFeature::EShape::Line || F.LonLat.Num() < 2) continue;
					for (int32 End = 0; End < 2; ++End)
					{
						const FVector2d Mouth = End == 0 ? F.LonLat[0] : F.LonLat.Last(), Before = End == 0 ? F.LonLat[1] : F.LonLat.Last(1);
						const FVector2d M = OsdsGeo::LonLatToTile(Mouth.X, Mouth.Y), Way = (M - OsdsGeo::LonLatToTile(Before.X, Before.Y)).GetSafeNormal();
						const double Past = -OsdsTracks::InFromBottomEdge(Frame, (M - FVector2d(Id.X, Id.Y)) * SideM) - Track.WidthM;
						if (Past < 0.0 || Past > 6.0) continue;
						FVector2d Far;
						OsdsGeo::TileToLonLat(M + Way * (40.0 / SideM), Far.X, Far.Y);
						AddRaceway(Data, { Mouth, Far }, FString(), 4.6, TEXT("service"));
					}
				}
			}
		}
		return Data;
	}

	TSharedRef<FOsdsTileBuild> BuildAt(const FOsdsTrack& Track, const FIntPoint& Id, bool bRoads = false)
	{
		return OsdsTileBuilder::Build(DataAt(Track, Id, bRoads), OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Id.Y)));
	}

	bool IsSeat(const FOsdsVenueInstance& I) { return I.Kind <= EOsdsVenueMesh::SeatsFullC; }
	/** The swept stands' raked seating (osds.Track.Stands 1): its vertices. */
	int32 CrowdPoints(const FOsdsTileBuild& B) { return B.Layer(EOsdsTileLayer::Crowd).Positions.Num(); }
	bool IsVehicle(const FOsdsVenueInstance& I) { return I.Kind >= EOsdsVenueMesh::CarWhite && I.Kind != EOsdsVenueMesh::Canopy; }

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
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVenueCardsTest, "OSDS.World.Tracks.VenueCards", OsdsTrackVenueTest::Flags)
bool FOsdsVenueCardsTest::RunTest(const FString&)
{
	int32 Cards = 0, Stands = 0;
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		const TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> Card = OsdsTrackCards::Find(Track.Id);
		if (!TestTrue(Track.Id + TEXT(": has a card"), Card.IsValid())) continue;
		++Cards;
		Stands += Card->Of(TEXT("grandstands")).Num();
		for (const auto& Kind : Card->Features) for (const FOsdsCardFeature& F : Kind.Value)
		{
			if (F.LonLat.IsEmpty() || FMath::Abs(F.LonLat[0].X - Track.CentreLon) > 0.1 || FMath::Abs(F.LonLat[0].Y - Track.CentreLat) > 0.1)
			{
				AddError(FString::Printf(TEXT("%s: %s is not at the track"), *Track.Id, *F.Id));
				break;
			}
		}
	}
	TestTrue(TEXT("a card for each track"), Cards >= 36);
	TestTrue(FString::Printf(TEXT("about 200 mapped stands (%d)"), Stands), Stands > 150);
	TestFalse(TEXT("bad text is refused"), OsdsTrackCards::Parse(TEXT("{ nothing")).IsValid());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVenueStandPlanTest, "OSDS.World.Tracks.VenueStandPlan", OsdsTrackVenueTest::Flags)
bool FOsdsVenueStandPlanTest::RunTest(const FString&)
{
	using namespace OsdsTrackVenue;
	const double Pitch = OsdsVenueMeshes::BlockWideM;
	// A plain stand 100 x 20 m, north of a track that runs along y = 100.
	TArray<FVector2d> Track;
	for (double X = 0.0; X <= 300.0; X += 5.0) Track.Add(FVector2d(X, 100.0));
	const TArray<FVector2d> Plain = { FVector2d(100, 50), FVector2d(200, 50), FVector2d(200, 70), FVector2d(100, 70) };
	const TArray<FStandColumn> A = PlanStand(Plain, Track, false, 7.0, Pitch);
	TestEqual(TEXT("as many columns as fit"), A.Num(), static_cast<int32>(FMath::FloorToInt(100.0 / Pitch + 0.15)));
	for (const FStandColumn& C : A)
	{
		TestTrue(TEXT("faces the track"), C.Away.Equals(FVector2d(0.0, -1.0), 1e-6) && FMath::IsNearlyEqual(C.Front.Y, 70.0, 1e-6));
		TestTrue(TEXT("its depth"), FMath::IsNearlyEqual(C.DepthM, 20.0, 1e-6));
	}
	if (A.Num()) TestTrue(TEXT("two open ends"), A[0].bFirst && A.Last().bLast && !A[0].bLast);

	// One outline round a whole oval (Bristol): seats all round, none on the track or inside it.
	TArray<FVector2d> Oval, Bowl;
	for (int32 k = 0; k < 314; ++k) { const double T = UE_DOUBLE_TWO_PI * k / 314; Oval.Add(FVector2d(130.0 * FMath::Cos(T), 100.0 * FMath::Sin(T))); }
	for (int32 k = 0; k < 72; ++k) { const double T = UE_DOUBLE_TWO_PI * k / 72; Bowl.Add(FVector2d(190.0 * FMath::Cos(T), 160.0 * FMath::Sin(T))); }
	const TArray<FStandColumn> B = PlanStand(Bowl, Oval, true, 8.0, Pitch);
	TestTrue(FString::Printf(TEXT("a full bowl (%d columns)"), B.Num()), B.Num() > 90);
	for (const FStandColumn& C : B)
	{
		const double R = FMath::Sqrt(FMath::Square(C.Front.X / 130.0) + FMath::Square(C.Front.Y / 100.0));
		if (R < 1.05 || FVector2d::DotProduct(C.Away, C.Front) <= 0.0) { AddError(TEXT("a column inside the bowl or facing out")); break; }
	}
	// The swept runs: one straight run along the plain stand, a closed one right round the bowl, stations evenly apart.
	const TArray<FStandRun> RA = PlanStandRuns(Plain, Track, false, 7.0, 6.0);
	if (TestEqual(TEXT("one straight run"), RA.Num(), 1))
	{
		TestTrue(FString::Printf(TEXT("its length (%.1f m)"), RA[0].LengthM()), FMath::Abs(RA[0].LengthM() - 99.4) < 0.5);
		for (const FStandStation& St : RA[0].Stations) if (!St.Away.Equals(FVector2d(0.0, -1.0), 1e-6) || !FMath::IsNearlyEqual(St.DepthM, 20.0, 1e-6)) { AddError(TEXT("a station off the plain stand")); break; }
	}
	const TArray<FStandRun> RB = PlanStandRuns(Bowl, Oval, true, 8.0, 6.0);
	if (TestEqual(TEXT("one run round the bowl"), RB.Num(), 1))
	{
		TestTrue(TEXT("closed"), RB[0].bClosed);
		const TArray<FStandStation>& St = RB[0].Stations;
		double Least = 1e9, Most = 0.0;
		for (int32 i = 0; i < St.Num(); ++i)
		{
			const double D = FVector2d::Distance(St[i].Front, St[(i + 1) % St.Num()].Front);
			Least = FMath::Min(Least, D); Most = FMath::Max(Most, D);
			const double R = FMath::Sqrt(FMath::Square(St[i].Front.X / 130.0) + FMath::Square(St[i].Front.Y / 100.0));
			if (R < 1.05 || FVector2d::DotProduct(St[i].Away, St[i].Front) <= 0.0) { AddError(TEXT("a station inside the bowl or facing out")); break; }
		}
		TestTrue(FString::Printf(TEXT("no gaps: stations %.2f to %.2f m apart"), Least, Most), Most < 6.5 && Least > 5.5);
	}
	// Rows in a lot stay inside it.
	const TArray<FVector2d> Lot = { FVector2d(0, 0), FVector2d(80, 10), FVector2d(70, 60), FVector2d(-10, 50) };
	const TArray<FPlace> Rows = FillRows(Lot, { 2.8, 8.3 }, 18.3, 2.7, 1.5, 7u);
	TestTrue(FString::Printf(TEXT("a lot fills (%d)"), Rows.Num()), Rows.Num() > 60 && Rows.Num() < 260);
	const FBox2d Box(Lot);
	for (const FPlace& P : Rows) if (!Box.IsInside(P.P)) { AddError(TEXT("a place outside the lot")); break; }
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVenueMeshesTest, "OSDS.World.Tracks.VenueMeshes", OsdsTrackVenueTest::Flags)
bool FOsdsVenueMeshesTest::RunTest(const FString&)
{
	for (int32 k = 0; k < static_cast<int32>(EOsdsVenueMesh::Count); ++k)
	{
		const EOsdsVenueMesh Kind = static_cast<EOsdsVenueMesh>(k);
		const OsdsVenueMeshes::FInfo Info = OsdsVenueMeshes::Info(Kind);
		int32 Before = MAX_int32;
		for (int32 L = 0; L < Info.Lods; ++L)
		{
			FOsdsMeshData M;
			OsdsVenueMeshes::Build(Kind, L, M);
			const int32 Tris = M.Indices.Num() / 3;
			TestTrue(FString::Printf(TEXT("mesh %d level %d has fewer triangles than the one before (%d)"), k, L, Tris), Tris > 0 && Tris < Before);
			TestTrue(FString::Printf(TEXT("mesh %d level %d is light (%d)"), k, L, Tris), Tris < 4500);
			TestTrue(TEXT("every vertex has its coordinates"), M.UV0.Num() == M.Positions.Num() && M.UV1.Num() == M.Positions.Num() && M.UV2.Num() == M.Positions.Num());
			const FBox Box(M.Positions);
			TestTrue(FString::Printf(TEXT("mesh %d is 1 to 21 m"), k), Box.GetSize().GetMax() > 100.0 && Box.GetSize().GetMax() < 2100.0);
			Before = Tris;
		}
		if (Info.Lods > 2) TestTrue(TEXT("the levels follow in distance"), Info.LodAtM[0] < Info.LodAtM[1] && Info.LodAtM[1] < Info.CullM);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVenueLineTest, "OSDS.World.Tracks.VenueLine", OsdsTrackVenueTest::Flags)
bool FOsdsVenueLineTest::RunTest(const FString&)
{
	for (const TCHAR* Id : { TEXT("daytona"), TEXT("monterey"), TEXT("austin") })
	{
		const FOsdsTrack* Track = OsdsTracks::Find(Id);
		if (!TestNotNull(Id, Track)) continue;
		const double T0 = FPlatformTime::Seconds();
		const TSharedPtr<const FOsdsTrackLine, ESPMode::ThreadSafe> Line = OsdsTrackVenue::LineFor(*Track);
		AddInfo(FString::Printf(TEXT("%s: line in %.0f ms"), Id, (FPlatformTime::Seconds() - T0) * 1000.0));
		if (!TestTrue(FString(Id) + TEXT(": has a line"), Line.IsValid())) continue;
		int32 Found = 0, Braking = 0, Bad = 0;
		const int32 N = Line->Line.Centre.Num();
		for (int32 i = 0; i < N; ++i)
		{
			const FVector2d C(Line->Line.Centre[i].X, -Line->Line.Centre[i].Y), L(Line->Line.Left[i].X, -Line->Line.Left[i].Y);
			const FVector2d Right = -L, Along(Right.Y, -Right.X);
			FOsdsTrackLine::FHit Hit;
			if (!Line->At(Line->StartTile + C / Line->SideM, Along, Right, 0.5 * Track->WidthM, Hit)) continue;
			++Found;
			Braking += Hit.Brake > 0.2;
			// The line sits Offset to the left of the middle.
			Bad += FMath::Abs(Hit.OffsetM + Line->Line.Offset[i]) > 1.6;
		}
		TestTrue(FString::Printf(TEXT("%s: the line is found all round (%d of %d)"), Id, Found, N), Found > 0.97 * N);
		TestTrue(FString::Printf(TEXT("%s: at its own offset (%d off)"), Id, Bad), Bad < 0.05 * N);
		if (Track->Kind == EOsdsTrackKind::Road) TestTrue(FString::Printf(TEXT("%s: cars brake on some of it (%d of %d)"), Id, Braking, N), Braking > 0.03 * N && Braking < 0.4 * N);
	}
	return true;
}

/** The oval fence tests share this: the course alone (bRoads false, every oval), or with the card's other roads on and through it. */
class FOsdsOvalFenceBase : public FAutomationTestBase
{
public:
	FOsdsOvalFenceBase(const FString& InName, const bool bInComplexTask) : FAutomationTestBase(InName, bInComplexTask) {}

protected:
	bool CheckFences(bool bRoads);
};

bool FOsdsOvalFenceBase::CheckFences(bool bRoads)
{
	// A real oval's catch fence runs on top of its outside wall all the way round, broken only at gates. Built
	// tile by tile from the course alone (no pit road, so no gate: every gap is a fault), every tile the loop
	// crosses: walk the loop every half metre, look straight out from it for a fence panel at the wall line, and
	// measure each gap along the wall. Owner bug 2026-12-21, "part of the fencing on the track is missing".
	constexpr double MaxGapM = 2.0;
	using namespace OsdsTrackVenueTest;
	int32 Ovals = 0;
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		if (!Track.bBanked || Track.Kind != EOsdsTrackKind::Oval || Track.LoopLonLat.Num() < 8) continue;
		// With roads: a road course that forks off the lap (Kansas), a mapped gate (Bristol, Gateway), a pit road beside it (Daytona),
		// a road course that goes out through the wall (Michigan, at a tile's corner; New Hampshire), and tunnels whose mouths
		// are at the wall's foot (Darlington, Indianapolis).
		const TCHAR* WithRoads[] = { TEXT("kansas"), TEXT("bristol"), TEXT("madison"), TEXT("daytona"), TEXT("michigan"), TEXT("newhampshire"), TEXT("darlington"), TEXT("indianapolis") };
		if (bRoads && !Algo::AnyOf(WithRoads, [&](const TCHAR* Id) { return Track.Id == Id; })) continue;
		TArray<FVector2d> Loop; // tile units
		for (const FVector2d& LL : Track.LoopLonLat) Loop.Add(OsdsGeo::LonLatToTile(LL.X, LL.Y));
		const FIntPoint Start = TileOf(Track.StartLon, Track.StartLat);
		const double Side = OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Start.Y));
		TSet<FIntPoint> Tiles;
		for (int32 i = 0; i < Loop.Num(); ++i)
		{
			const FVector2d A = Loop[i], B = Loop[(i + 1) % Loop.Num()];
			const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector2d::Distance(A, B) * Side / 20.0));
			for (int32 k = 0; k <= Steps; ++k)
			{
				const FVector2d P = FMath::Lerp(A, B, static_cast<double>(k) / Steps);
				for (const FVector2d& O : { FVector2d(0, 0), FVector2d(40, 0), FVector2d(-40, 0), FVector2d(0, 40), FVector2d(0, -40) })
				{
					const FVector2d Q = P + O / Side;
					Tiles.Add(FIntPoint(FMath::FloorToInt(Q.X), FMath::FloorToInt(Q.Y)));
				}
			}
		}
		// The panels, as segments in tile units.
		TArray<TPair<FVector2d, FVector2d>> Panels;
		for (const FIntPoint& Id : Tiles)
		{
			const TSharedRef<FOsdsTileBuild> B = BuildAt(Track, Id, bRoads);
			const double S = B->TileSizeM;
			for (const FOsdsVenueInstance& I : B->VenueInstances)
			{
				if (I.Kind != EOsdsVenueMesh::CatchFence) continue;
				const double Yaw = FMath::DegreesToRadians(I.YawDeg), Half = 0.5 * I.Scale.X * OsdsVenueMeshes::FencePanelM;
				const FVector2d C(I.LocationCm.X / 100.0, I.LocationCm.Y / 100.0), D(FMath::Cos(Yaw), FMath::Sin(Yaw));
				Panels.Emplace(FVector2d(Id.X, Id.Y) + (C - D * Half) / S, FVector2d(Id.X, Id.Y) + (C + D * Half) / S);
			}
		}
		// What the loop's pieces look like in each tile (to find why a fence stops; printed with -OsdsFenceDiag).
		if (FParse::Param(FCommandLine::Get(), TEXT("OsdsFenceDiag")))
		{
			for (const FIntPoint& Id : Tiles)
			{
				const TSharedRef<FOsdsTileBuild> B = BuildAt(Track, Id, bRoads);
				FOsdsTrackFrame Frame;
				if (!OsdsTracks::MakeFrame(Track, Id, B->TileSizeM, Frame)) continue;
				for (int32 r = 0; r < B->Roads.Ribbons.Num(); ++r)
				{
					const FOsdsRibbon& R = B->Roads.Ribbons[r];
					if (!R.bTrack || R.St.Num() < 2) continue;
					FString Line = FString::Printf(TEXT("%s tile %d,%d ribbon %d: %d stations, %.0f m, ends %s/%s at (%.1f,%.1f) (%.1f,%.1f):"), *Track.Id, Id.X, Id.Y, r, R.St.Num(), R.Length(),
						R.bStartOnBoundary ? TEXT("seam") : TEXT("open"), R.bEndOnBoundary ? TEXT("seam") : TEXT("open"), R.St[0].C.X, R.St[0].C.Y, R.St.Last().C.X, R.St.Last().C.Y);
					for (const int32 k : { 0, 1, 2, R.St.Num() - 3, R.St.Num() - 2, R.St.Num() - 1 })
					{
						if (!R.St.IsValidIndex(k)) continue;
						double Slope = 0.0, W = 0.0, Sign = 0.0;
						OsdsTracks::BankAt(Frame, R.St[k].C, R.St[k].R, R.St[k].HalfW, Slope, W, Sign);
						const int32 Out = Sign > 0.0 ? 1 : 0;
						Line += FString::Printf(TEXT(" [%d s%.0f w%.2f o%+.0f cut%d]"), k, R.St[k].S, W, Sign, R.Sides[Out].Cut.IsValidIndex(k) ? R.Sides[Out].Cut[k] : -1);
					}
					AddInfo(Line);
				}
			}
		}
		if (Loop[0].Equals(Loop.Last(), 1e-9)) Loop.Pop();
		const int32 N = Loop.Num();
		double Twice = 0.0;
		for (int32 i = 0; i < N; ++i) Twice += Loop[i].X * Loop[(i + 1) % N].Y - Loop[(i + 1) % N].X * Loop[i].Y;
		// The way out at each mapped point (halfway between its two sides'), turned evenly from one to the next.
		TArray<FVector2d> OutAt;
		for (int32 i = 0; i < N; ++i)
		{
			const FVector2d Way = ((Loop[i] - Loop[(i + N - 1) % N]).GetSafeNormal() + (Loop[(i + 1) % N] - Loop[i]).GetSafeNormal()).GetSafeNormal();
			OutAt.Add(Twice > 0.0 ? FVector2d(Way.Y, -Way.X) : FVector2d(-Way.Y, Way.X));
		}
		// The fence stands on the paved edge plus the SAFER barrier and half the wall (0.8 m); the loop is the
		// map's line, not the smoothed ribbon, so a panel may stand 6 m nearer or further out.
		const double WallM = 0.5 * Track.WidthM + 0.8;
		// The mapped gates (tile units): where a paddock road of the card crosses the wall's line.
		TArray<FVector2d> Gates;
		// The middle lines of the card's other tracks where they go out through the wall, every metre at most (tile units).
		TArray<FVector2d> Crossing;
		const TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> Card = OsdsTrackCards::Find(Track.Id);
		if (Card.IsValid()) // the wall opens for the card's other tracks with or without the mapped roads
		{
			auto PastWall = [&](const FVector2d& P)
			{
				bool bIn = false;
				double Dist = 1e9;
				for (int32 i = 0; i < N; ++i)
				{
					const FVector2d A = Loop[i], B = Loop[(i + 1) % N];
					Dist = FMath::Min(Dist, FVector2d::Distance(P, FMath::ClosestPointOnSegment2D(P, A, B)) * Side);
					if ((A.Y > P.Y) != (B.Y > P.Y) && P.X < (B.X - A.X) * (P.Y - A.Y) / (B.Y - A.Y) + A.X) bIn = !bIn;
				}
				return (bIn ? -Dist : Dist) - WallM;
			};
			for (const FOsdsCardFeature& F : Card->Of(TEXT("paddock_roads")))
			{
				if (!bRoads) break;
				for (int32 i = 0; i + 1 < F.LonLat.Num() && F.Shape == FOsdsCardFeature::EShape::Line; ++i)
				{
					const FVector2d A = OsdsGeo::LonLatToTile(F.LonLat[i].X, F.LonLat[i].Y), B = OsdsGeo::LonLatToTile(F.LonLat[i + 1].X, F.LonLat[i + 1].Y);
					const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector2d::Distance(A, B) * Side));
					for (int32 k = 0; k < Steps; ++k)
					{
						const FVector2d P = FMath::Lerp(A, B, static_cast<double>(k) / Steps), Q = FMath::Lerp(A, B, (k + 1.0) / Steps);
						if (PastWall(P) * PastWall(Q) <= 0.0) Gates.Add(P);
					}
				}
			}
			for (const FOsdsCardFeature& F : Card->Of(TEXT("layouts")))
			{
				TArray<FVector2d> At;
				TArray<double> Past;
				for (int32 i = 0; i + 1 < F.LonLat.Num() && F.Shape == FOsdsCardFeature::EShape::Line; ++i)
				{
					const FVector2d A = OsdsGeo::LonLatToTile(F.LonLat[i].X, F.LonLat[i].Y), B = OsdsGeo::LonLatToTile(F.LonLat[i + 1].X, F.LonLat[i + 1].Y);
					const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector2d::Distance(A, B) * Side));
					for (int32 k = 0; k < Steps; ++k) { At.Add(FMath::Lerp(A, B, static_cast<double>(k) / Steps)); Past.Add(PastWall(At.Last())); }
				}
				for (int32 i = 0; i + 1 < At.Num(); ++i)
				{
					if ((Past[i] <= 0.0) == (Past[i + 1] <= 0.0)) continue;
					for (int32 j = i; j >= 0 && FMath::Abs(Past[j]) <= 0.5 * Track.WidthM; --j) Crossing.Add(At[j]);
					for (int32 j = i + 1; j < At.Num() && FMath::Abs(Past[j]) <= 0.5 * Track.WidthM; ++j) Crossing.Add(At[j]);
				}
			}
		}
		// On the carriageway of a track that crosses the wall, or within MoreM of it.
		auto OnCrossing = [&](const FVector2d& P, double MoreM) { return Crossing.ContainsByPredicate([&](const FVector2d& C) { return FVector2d::Distance(C, P) * Side < 0.5 * Track.WidthM + MoreM; }); };
		if (bRoads && (Track.Id == TEXT("michigan") || Track.Id == TEXT("newhampshire"))) TestTrue(Track.Id + TEXT(": its road course goes out through the wall"), Crossing.Num() > 0);
		// No fence stands across a road course or a mapped gate.
		{
			int32 OnTrack = 0, OnGate = 0;
			for (const TPair<FVector2d, FVector2d>& Pn : Panels)
			{
				const FVector2d Mid = 0.5 * (Pn.Key + Pn.Value);
				OnTrack += OnCrossing(Mid, -0.5);
				OnGate += Gates.ContainsByPredicate([&](const FVector2d& G) { return FVector2d::Distance(G, FMath::ClosestPointOnSegment2D(G, Pn.Key, Pn.Value)) * Side < 1.0; });
			}
			TestEqual(Track.Id + TEXT(": fence panels across a road course"), OnTrack, 0);
			TestEqual(Track.Id + TEXT(": fence panels across a mapped gate"), OnGate, 0);
		}
		// A wall's end beside a gate; beside a crossing track, a slant puts it up to 4 m off the edge (estimate).
		auto AtGate = [&](const FVector2d& P) { return OnCrossing(P, 4.0) || Gates.ContainsByPredicate([&](const FVector2d& G) { return FVector2d::Distance(G, P) * Side < 15.0; }); };
		// One line of fence: every panel's end is the next one's start (a step or a notch leaves it alone), and no two panels
		// lie on each other (two pieces of the lap that both built the wall).
		{
			int32 Loose = 0, Doubled = 0;
			FString Where;
			for (int32 i = 0; i < Panels.Num(); ++i)
			{
				const TPair<FVector2d, FVector2d>& Pn = Panels[i];
				const FVector2d Mid = 0.5 * (Pn.Key + Pn.Value);
				const double Long = FVector2d::Distance(Pn.Key, Pn.Value) * Side;
				bool bMet[2] = { false, false }, bOver = false;
				for (int32 j = 0; j < Panels.Num(); ++j)
				{
					if (j == i || FVector2d::DistSquared(Panels[j].Key, Mid) * Side * Side > 400.0) continue;
					for (const FVector2d& E : { Panels[j].Key, Panels[j].Value })
					{
						bMet[0] |= FVector2d::Distance(E, Pn.Key) * Side < 0.4;
						bMet[1] |= FVector2d::Distance(E, Pn.Value) * Side < 0.4;
					}
					const FVector2d On = FMath::ClosestPointOnSegment2D(Mid, Panels[j].Key, Panels[j].Value);
					bOver |= Long > 0.6 && FVector2d::Distance(On, Mid) * Side < 1.5 && FVector2d::Distance(On, Panels[j].Key) * Side > 0.05 && FVector2d::Distance(On, Panels[j].Value) * Side > 0.05;
				}
				const bool bLoose = (!bMet[0] && !AtGate(Pn.Key)) || (!bMet[1] && !AtGate(Pn.Value));
				Loose += bLoose;
				Doubled += bOver;
				if ((bLoose || bOver) && Where.IsEmpty())
				{
					double Lon = 0.0, Lat = 0.0;
					OsdsGeo::TileToLonLat(Mid, Lon, Lat);
					Where = FString::Printf(TEXT(", first at %.6f,%.6f"), Lat, Lon);
				}
			}
			// Open faults of 4.3.0, listed in docs/release/bugs.md (measured 2026-12-22, with the mapped roads in): panels loose, panels
			// doubled. They may only shrink; every other oval must have none.
			static const TMap<FString, FIntPoint> OpenFaults = { { TEXT("daytona"), FIntPoint(18, 2) }, { TEXT("indianapolis"), FIntPoint(54, 14) }, { TEXT("kansas"), FIntPoint(5, 0) },
				{ TEXT("michigan"), FIntPoint(2, 0) }, { TEXT("newhampshire"), FIntPoint(8, 0) }, { TEXT("madison"), FIntPoint(2, 0) } };
			const FIntPoint* Known = bRoads ? OpenFaults.Find(Track.Id) : nullptr;
			const FIntPoint Open = Known ? *Known : FIntPoint(0, 0);
			if (Loose + Doubled > 0) AddInfo(FString::Printf(TEXT("%s: OPEN FAULT, %d loose and %d doubled fence panels%s"), *Track.Id, Loose, Doubled, *Where));
			TestTrue(FString::Printf(TEXT("%s: %d fence panels do not meet the next one, %d known%s"), *Track.Id, Loose, Open.X, *Where), Loose <= Open.X);
			TestTrue(FString::Printf(TEXT("%s: %d fence panels lie on another, %d known%s"), *Track.Id, Doubled, Open.Y, *Where), Doubled <= Open.Y);
		}
		struct FAt { FVector2d Loop, Wall; bool bFence = false; };
		TArray<FAt> Walk;
		int32 Covered = 0;
		for (int32 i = 0; i < N; ++i)
		{
			const FVector2d A = Loop[i], B = Loop[(i + 1) % N];
			const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector2d::Distance(A, B) * Side / 0.5));
			for (int32 k = 0; k < Steps; ++k)
			{
				const double T = static_cast<double>(k) / Steps;
				const FVector2d Way = FMath::Lerp(OutAt[i], OutAt[(i + 1) % N], T).GetSafeNormal();
				FAt& At = Walk.AddDefaulted_GetRef();
				At.Loop = FMath::Lerp(A, B, T);
				At.Wall = At.Loop + Way * (WallM / Side);
				for (const TPair<FVector2d, FVector2d>& Pn : Panels)
				{
					const FVector2d P0 = (Pn.Key - At.Loop) * Side, P1 = (Pn.Value - At.Loop) * Side;
					if (P0.SizeSquared() > 1600.0) continue;
					const double S0 = FVector2d::CrossProduct(Way, P0), S1 = FVector2d::CrossProduct(Way, P1);
					if (S0 * S1 > 0.0 || S0 == S1) continue; // not straight out from here
					if (FMath::Abs(FVector2d::DotProduct(FMath::Lerp(P0, P1, S0 / (S0 - S1)), Way) - WallM) <= 6.0) { At.bFence = true; break; }
				}
				Covered += At.bFence;
			}
		}
		++Ovals;
		const int32 First = Walk.IndexOfByPredicate([](const FAt& At) { return At.bFence; });
		if (First == INDEX_NONE) { AddError(FString::Printf(TEXT("%s: no catch fence at all"), *Track.Id)); continue; }
		// Round the lap from the first fenced point back to it: the distance along the wall between fenced points.
		double Longest = 0.0, Run = 0.0;
		int32 GatesOpen = 0;
		FVector2d Worst = FVector2d::ZeroVector;
		for (int32 q = 1; q <= Walk.Num(); ++q)
		{
			const FAt &Before = Walk[(First + q - 1) % Walk.Num()], &At = Walk[(First + q) % Walk.Num()];
			if (!OnCrossing(At.Wall, 4.0)) Run += FVector2d::Distance(Before.Wall, At.Wall) * Side; // open where a track crosses
			if (!At.bFence) continue;
			if (Run > MaxGapM)
			{
				double Lon = 0.0, Lat = 0.0;
				OsdsGeo::TileToLonLat(Before.Loop, Lon, Lat);
				const FIntPoint In(FMath::FloorToInt(Before.Loop.X), FMath::FloorToInt(Before.Loop.Y));
				AddInfo(FString::Printf(TEXT("%s: a gap of %.1f m ends at %.6f,%.6f (%.0f m, %.0f m into tile %d,%d)"), *Track.Id, Run, Lat, Lon,
					(Before.Loop.X - In.X) * Side, (Before.Loop.Y - In.Y) * Side, In.X, In.Y));
			}
			// A gate may stand open: its road's width on a slant and a wall's end each side (25 m at most, estimate).
			if (Run > MaxGapM && Run < 25.0 && AtGate(FMath::Lerp(Before.Wall, At.Wall, 0.5))) { ++GatesOpen; Run = 0.0; continue; }
			if (Run > Longest) { Longest = Run; OsdsGeo::TileToLonLat(Before.Loop, Worst.X, Worst.Y); }
			Run = 0.0;
		}
		AddInfo(FString::Printf(TEXT("%s: %d tiles, %d fence panels, %.1f%% of the lap fenced, longest gap %.1f m at %.6f,%.6f"),
			*Track.Id, Tiles.Num(), Panels.Num(), 100.0 * Covered / Walk.Num(), Longest, Worst.Y, Worst.X));
		TestTrue(FString::Printf(TEXT("%s: the catch fence has no gap over %.0f m (longest %.1f m at %.6f,%.6f)"), *Track.Id, MaxGapM, Longest, Worst.Y, Worst.X), Longest <= MaxGapM);
		if (bRoads && Track.Id == TEXT("bristol")) TestTrue(TEXT("bristol: the mapped road through the wall keeps its gate"), GatesOpen > 0);
	}
	TestTrue(FString::Printf(TEXT("banked ovals checked (%d)"), Ovals), Ovals >= (bRoads ? 8 : 10));
	return true;
}

IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FOsdsOvalCatchFenceTest, FOsdsOvalFenceBase, "OSDS.World.Tracks.OvalCatchFence", OsdsTrackVenueTest::Flags)
bool FOsdsOvalCatchFenceTest::RunTest(const FString&) { return CheckFences(false); }

// Kansas' road course starts on the lap at an angle: its corner over the outside edge took the wall, the fence and the white
// line away in turn 1 (2026-12-22). Only a mapped road through the wall may open it, and one does: the wall stood across Michigan's
// road course where the lap's tile did not hold the road outside. A road into a tunnel under the lap is no gate.
IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FOsdsOvalFenceRoadsTest, FOsdsOvalFenceBase, "OSDS.World.Tracks.OvalCatchFenceRoads", OsdsTrackVenueTest::Flags)
bool FOsdsOvalFenceRoadsTest::RunTest(const FString&) { return CheckFences(true); }

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWallPiecesTest, "OSDS.World.Tracks.WallPieces", OsdsTrackVenueTest::Flags)
bool FOsdsWallPiecesTest::RunTest(const FString&)
{
	// The fence's posts: two stretches that meet keep one even spacing.
	const TArray<double> One = OsdsTrackDetail::FencePostsAlong(100.0), Two = OsdsTrackDetail::FencePostsAlong(61.0);
	if (!TestTrue(TEXT("posts"), One.Num() > 20 && Two.Num() > 10)) return false;
	const double Pitch = One[1] - One[0], Joint = (100.0 - One.Last()) + Two[0];
	TestTrue(FString::Printf(TEXT("about 12 ft apart (%.2f m)"), Pitch), Pitch > 3.4 && Pitch < 4.0);
	TestTrue(FString::Printf(TEXT("and as far where two stretches meet (%.2f m)"), Joint), FMath::Abs(Joint - Pitch) < 0.2);
	// Remnants: a 4 m piece alone goes, one that goes on in the next tile stays, and so does a long run of short pieces.
	TArray<TPair<FVector2d, FVector2d>> Pieces;
	Pieces.Emplace(FVector2d(10, 50), FVector2d(14, 50));
	Pieces.Emplace(FVector2d(0, 60), FVector2d(4, 60));
	for (int32 i = 0; i < 10; ++i) Pieces.Emplace(FVector2d(50 + 2 * i, 50), FVector2d(52 + 2 * i, 50));
	const TArray<bool> Keep = OsdsTrackDetail::KeepLongRuns(Pieces, 15.0, [](const FVector2d& P) { return P.X < 0.5; });
	TestFalse(TEXT("a loose stub goes"), Keep[0]);
	TestTrue(TEXT("one on the seam stays"), Keep[1]);
	for (int32 i = 2; i < Keep.Num(); ++i) TestTrue(TEXT("a run of short pieces stays"), Keep[i]);
	// The foot over a dip 2 m deep between the ends.
	auto Dip = [](const FVector2d& P) { return 30.0 - 2.0 * FMath::Max(0.0, 1.0 - FMath::Abs(P.X - 5.0) / 3.0); };
	TestEqual(TEXT("the foot follows the dip"), OsdsTrackDetail::FootDropM(FVector2d(0, 0), FVector2d(10, 0), 30.0, 30.0, 0.3, Dip), 2.0, 0.01);
	TestEqual(TEXT("level ground: as before"), OsdsTrackDetail::FootDropM(FVector2d(0, 0), FVector2d(10, 0), 30.0, 30.0, 0.3, [](const FVector2d&) { return 30.0; }), 0.0, 1e-9);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWallStubRuleTest, "OSDS.World.Tracks.WallStubRule", OsdsTrackVenueTest::Flags)
bool FOsdsWallStubRuleTest::RunTest(const FString&)
{
	// A made-up round lap, 200 m radius and 15 m wide, and another layout that leaves it on the inside at a small angle. For a step
	// or two the layout's middle is off the lap (over 7.5 m from its line) but still "on the loop" (weight 0.95, up to 7.6 m): the wall
	// built there stood in the middle of the racing surface (Newton, Iowa; owner bug 2026-12-24).
	FOsdsTrack Track;
	Track.WidthM = 15.0;
	constexpr double Radius = 200.0, Half = 7.5;
	constexpr int32 N = 250;
	FOsdsTrackFrame Frame;
	Frame.Track = &Track;
	for (int32 K = 0; K <= N; ++K)
	{
		const double A = UE_DOUBLE_TWO_PI * (K % N) / N;
		const FVector2d Way(FMath::Cos(A), FMath::Sin(A));
		Frame.Loop.Add(Way * Radius);
		Frame.Bounds += Way * Radius;
		if (K == N) break;
		Frame.Out.Add(Way);
		Frame.BankDegrees.Add(13.0);
		Frame.BankSpreadDeg.Add(2.0);
		Frame.MappedOut.Add(0.0);
	}
	auto Past = [&](const FVector2d& P) { return -OsdsTracks::InFromBottomEdge(Frame, P) - Track.WidthM; };
	int32 Stubs = 0, Kept[2] = { 0, 0 }, LapLost = 0;
	double Deepest = 0.0;
	for (const double InPerM : { 0.01, 0.02, 0.03, 0.04 }) // how fast it leaves
	{
		auto At = [&](double S) { const double A = S / Radius; return FVector2d(FMath::Cos(A), FMath::Sin(A)) * (Radius - InPerM * S); };
		for (double S = 0.0; S * InPerM < 20.0; S += 2.0)
		{
			const FVector2d P[2] = { At(S), At(S + 2.0) }, T = (P[1] - P[0]).GetSafeNormal(), R(-T.Y, T.X);
			bool bOnLoop = true, bStands[2] = { true, true };
			for (const FVector2d& Q : P)
			{
				double Slope = 0.0, W = 0.0, Sign = 0.0;
				bOnLoop &= OsdsTracks::BankAt(Frame, Q, R, Half, Slope, W, Sign) && W >= 0.95;
				const double Foot = Past(Q + R * (Sign * Half));
				for (int32 y = 0; y < 2; ++y) bStands[y] &= OsdsTrackDetail::WallFootStands(Foot, y == 1);
				if (bOnLoop) Deepest = FMath::Min(Deepest, Foot);
			}
			if (!bOnLoop || Radius - (0.5 * (P[0] + P[1])).Size() <= Half) continue; // its middle is on the lap: the lap's wall
			++Stubs;
			for (int32 y = 0; y < 2; ++y) Kept[y] += bStands[y];
		}
	}
	for (int32 K = 0; K < 1000; ++K)
	{
		// The lap's own edge, as far off the list's line as the map draws it.
		const double A = UE_DOUBLE_TWO_PI * K / 1000, Off = 3.8 * FMath::Sin(17.0 * A);
		LapLost += !OsdsTrackDetail::WallFootStands(Past(FVector2d(FMath::Cos(A), FMath::Sin(A)) * (Radius + Half + Off)), false);
	}
	TestTrue(FString::Printf(TEXT("the case is there: %d steps would have got a wall, %.1f m in from the lap's edge"), Stubs, -Deepest), Stubs > 0 && Deepest < -6.0);
	TestEqual(TEXT("walls kept on the racing surface, a layout that yields to the lap"), Kept[1], 0);
	TestEqual(TEXT("... and one taken for the lap"), Kept[0], 0);
	TestEqual(TEXT("steps of the lap that lose their wall"), LapLost, 0);

	// A short piece between two gates goes; the same piece where the wall goes on past one end stays.
	TArray<TPair<FVector2d, FVector2d>> Pieces;
	Pieces.Emplace(FVector2d(10, 50), FVector2d(12, 50));
	TestFalse(TEXT("2 m between two openings goes"), OsdsTrackDetail::KeepLongRuns(Pieces, 8.0, [](const FVector2d&) { return false; })[0]);
	TestTrue(TEXT("2 m that the next ribbon carries on stays"), OsdsTrackDetail::KeepLongRuns(Pieces, 8.0, [](const FVector2d& P) { return P.X > 11.0; })[0]);
	return true;
}

/** The two audits share this: every track of the list, built tile by tile with all that its card maps, and what stands on its surface. */
class FOsdsTrackClearBase : public FAutomationTestBase
{
public:
	FOsdsTrackClearBase(const FString& InName, const bool bInComplexTask) : FAutomationTestBase(InName, bInComplexTask) {}

protected:
	/** One track. ExtraLonLat: more raceways to lay (made-up layouts). */
	void CheckTrack(const FOsdsTrack& Track, const TArray<TArray<FVector2d>>& ExtraLonLat = {});
};

void FOsdsTrackClearBase::CheckTrack(const FOsdsTrack& Track, const TArray<TArray<FVector2d>>& ExtraLonLat)
{
	using namespace OsdsTrackVenueTest;
	const TSet<FIntPoint> Tiles = OsdsTracks::CourseTiles(Track, 60.0);
	const double Side = OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(TileOf(Track.StartLon, Track.StartLat).Y));
	auto DataOf = [&](const FIntPoint& Id)
	{
		FOsdsTileData Data = DataAt(Track, Id, true);
		for (const TArray<FVector2d>& Line : ExtraLonLat) AddRaceway(Data, Line, FString(), Track.WidthM);
		return Data;
	};
	// The roads of every tile first: a thing is checked against the surface as the tile it lies on builds it, and as the next one does.
	TMap<FIntPoint, FOsdsRoadNetwork> Roads;
	for (const FIntPoint& Id : Tiles) Roads.Add(Id).Build(DataOf(Id), OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Id.Y)));

	enum EWhat { Wall, Post, VenueThing, Model, Pole, What };
	static const TCHAR* const Names[What] = { TEXT("concrete (walls)"), TEXT("props layer (posts, rails, fences)"), TEXT("venue instances"), TEXT("prop models"), TEXT("poles, lamps, signs, trees") };
	int32 On[What] = {};
	FString First[What];
	// 0.5 m in from the paved edge. Heights: the surface from Up to Down under the point (m).
	auto OnTrack = [&](const FIntPoint& Id, const FVector& P, double MarginM, double Up, double Down)
	{
		for (int32 dx = -1; dx <= 1; ++dx) for (int32 dy = -1; dy <= 1; ++dy)
		{
			const FVector2d Q(P.X - dx * Side, P.Y - dy * Side);
			if (Q.X < -20.0 || Q.Y < -20.0 || Q.X > Side + 20.0 || Q.Y > Side + 20.0) continue;
			const FOsdsRoadNetwork* R = Roads.Find(Id + FIntPoint(dx, dy));
			if (R && R->OnRacingSurface(Q, MarginM, P.Z - 0.5 * (Up + Down), 0.5 * (Down - Up))) return true;
		}
		return false;
	};
	auto Note = [&](EWhat Kind, const FIntPoint& Id, const FVector& P)
	{
		if (++On[Kind] > 1) return;
		double Lon = 0.0, Lat = 0.0;
		OsdsGeo::TileToLonLat(FVector2d(Id.X, Id.Y) + FVector2d(P.X, P.Y) / Side, Lon, Lat);
		First[Kind] = FString::Printf(TEXT(", first at %.6f,%.6f (%.1f, %.1f m in tile %d,%d)"), Lat, Lon, P.X, P.Y, Id.X, Id.Y);
	};
	TArray<TPair<FVector2d, FVector2d>> Panels; // the outside wall's fence, m from the first tile's corner
	const FIntPoint Origin = Tiles.IsEmpty() ? FIntPoint::ZeroValue : *Tiles.CreateConstIterator();
	int32 Points = 0;
	for (const FIntPoint& Id : Tiles)
	{
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(DataOf(Id), OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Id.Y)));
		for (const EWhat Kind : { Wall, Post })
		{
			const FOsdsMeshData& M = B->Layer(Kind == Wall ? EOsdsTileLayer::Concrete : EOsdsTileLayer::Props);
			for (int32 t = 0; t + 2 < M.Indices.Num(); t += 3)
			{
				const FVector A = M.Positions[M.Indices[t]] / 100.0, C = M.Positions[M.Indices[t + 1]] / 100.0, D = M.Positions[M.Indices[t + 2]] / 100.0, Mid = (A + C + D) / 3.0;
				const double Reach = FMath::Max3(FVector::Dist2D(A, Mid), FVector::Dist2D(C, Mid), FVector::Dist2D(D, Mid));
				if (!OnTrack(Id, Mid, Reach, -100.0, 100.0)) continue;
				// Points over the triangle, at most 0.5 m apart: a face reaches from under the ground to its top.
				const int32 Steps = FMath::Clamp(FMath::CeilToInt32(FMath::Max3(FVector::Dist(A, C), FVector::Dist(C, D), FVector::Dist(D, A)) / 0.5), 1, 60);
				bool bOn = false;
				for (int32 i = 0; i <= Steps && !bOn; ++i) for (int32 j = 0; i + j <= Steps && !bOn; ++j)
				{
					const FVector P = A + (C - A) * (static_cast<double>(i) / Steps) + (D - A) * (static_cast<double>(j) / Steps);
					++Points;
					bOn = OnTrack(Id, P, -0.5, 0.4, 2.5); // over a kerb and under a gantry
					if (bOn) Note(Kind, Id, P);
				}
			}
		}
		for (const FOsdsVenueInstance& I : B->VenueInstances)
		{
			if (OnTrack(Id, I.LocationCm / 100.0, -0.5, -1.0, 2.5)) Note(VenueThing, Id, I.LocationCm / 100.0);
			if (I.Kind != EOsdsVenueMesh::CatchFence) continue;
			const double Yaw = FMath::DegreesToRadians(I.YawDeg), Half = 0.5 * I.Scale.X * OsdsVenueMeshes::FencePanelM;
			const FVector2d C = FVector2d(I.LocationCm.X / 100.0, I.LocationCm.Y / 100.0) + FVector2d(Id.X - Origin.X, Id.Y - Origin.Y) * Side, D(FMath::Cos(Yaw), FMath::Sin(Yaw));
			Panels.Emplace(C - D * Half, C + D * Half);
		}
		for (const FOsdsPropInstance& I : B->PropInstances) if (OnTrack(Id, I.LocationCm / 100.0, -0.5, -1.0, 2.5)) Note(Model, Id, I.LocationCm / 100.0);
		TArray<FVector2d> Feet = B->PolesM;
		for (const FVector& P : B->LampBasesCm) Feet.Emplace(P.X / 100.0, P.Y / 100.0);
		for (const FVector& P : B->SignPointsCm) Feet.Emplace(P.X / 100.0, P.Y / 100.0);
		for (const FOsdsStreetTree& T : B->StreetTrees) Feet.Add(T.P);
		for (const FVector2d& P : Feet)
		{
			const FVector At(P.X, P.Y, B->TerrainHeightAt(FVector2d(FMath::Clamp(P.X, 0.0, Side), FMath::Clamp(P.Y, 0.0, Side))));
			if (OnTrack(Id, At, 0.0, -3.0, 3.0)) Note(Pole, Id, At);
		}
	}
	for (int32 k = 0; k < What; ++k) TestEqual(FString::Printf(TEXT("%s: %s on a racing surface or pit road%s"), *Track.Id, Names[k], *First[k]), On[k], 0);

	// No piece of the outside wall stands alone: panels whose ends lie within 2 m (a step in the wall) are one stretch, 8 m or more of it.
	TArray<int32> Group;
	Group.Init(INDEX_NONE, Panels.Num());
	int32 Alone = 0;
	FString Where;
	for (int32 i = 0; i < Panels.Num(); ++i)
	{
		if (Group[i] != INDEX_NONE) continue;
		TArray<int32> Open = { i };
		Group[i] = i;
		double Length = 0.0;
		while (!Open.IsEmpty())
		{
			const int32 k = Open.Pop();
			Length += FVector2d::Distance(Panels[k].Key, Panels[k].Value);
			for (int32 j = 0; j < Panels.Num(); ++j)
			{
				if (Group[j] != INDEX_NONE || FVector2d::DistSquared(Panels[j].Key, Panels[k].Key) > 400.0) continue;
				double Near = TNumericLimits<double>::Max();
				for (const FVector2d& P : { Panels[k].Key, Panels[k].Value }) for (const FVector2d& Q : { Panels[j].Key, Panels[j].Value }) Near = FMath::Min(Near, FVector2d::Distance(P, Q));
				if (Near < 2.0) { Group[j] = i; Open.Add(j); }
			}
		}
		if (Length >= 7.9) continue;
		if (++Alone > 1) continue;
		double Lon = 0.0, Lat = 0.0;
		OsdsGeo::TileToLonLat(FVector2d(Origin.X, Origin.Y) + Panels[i].Key / Side, Lon, Lat);
		Where = FString::Printf(TEXT(", first %.1f m long at %.6f,%.6f"), Length, Lat, Lon);
	}
	TestEqual(FString::Printf(TEXT("%s: short pieces of the outside wall that stand alone%s"), *Track.Id, *Where), Alone, 0);
	AddInfo(FString::Printf(TEXT("%s: %d tiles, %d points near the track checked, %d fence panels"), *Track.Id, Tiles.Num(), Points, Panels.Num()));
}

// The owner's bug itself, then the same lap with made-up layouts that leave it at several small angles.
IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FOsdsOvalWallStubTest, FOsdsTrackClearBase, "OSDS.World.Tracks.OvalWallStub", OsdsTrackVenueTest::Flags)
bool FOsdsOvalWallStubTest::RunTest(const FString&)
{
	const FOsdsTrack* Track = OsdsTracks::Find(TEXT("iowa"));
	if (!TestNotNull(TEXT("the oval at Newton, Iowa"), Track)) return false;
	CheckTrack(*Track);
	// From the middle of the lap's longest side, turned in toward the lap's middle.
	const TArray<FVector2d>& Loop = Track->LoopLonLat;
	int32 Long = 0;
	auto Metres = [&](const FVector2d& LL) { return FVector2d((LL.X - Track->CentreLon) * 111320.0 * FMath::Cos(FMath::DegreesToRadians(Track->CentreLat)), (LL.Y - Track->CentreLat) * 110540.0); };
	auto Back = [&](const FVector2d& M) { return FVector2d(Track->CentreLon + M.X / (111320.0 * FMath::Cos(FMath::DegreesToRadians(Track->CentreLat))), Track->CentreLat + M.Y / 110540.0); };
	for (int32 i = 0; i + 1 < Loop.Num(); ++i) if (FVector2d::Distance(Metres(Loop[i]), Metres(Loop[i + 1])) > FVector2d::Distance(Metres(Loop[Long]), Metres(Loop[Long + 1]))) Long = i;
	const FVector2d A = Metres(Loop[Long]), B = Metres(Loop[Long + 1]), T = (B - A).GetSafeNormal();
	FVector2d In(-T.Y, T.X);
	if (FVector2d::DotProduct(In, -A) < 0.0) In = -In; // the lap's middle is at 0, 0
	for (const double Deg : { 1.5, 3.0, 6.0 })
	{
		const double Turn = FMath::DegreesToRadians(Deg);
		const FVector2d Way = T * FMath::Cos(Turn) + In * FMath::Sin(Turn);
		TArray<FVector2d> Line;
		for (double S = 0.0; S <= FMath::Min(30.0 / FMath::Sin(Turn), 0.9 * FVector2d::Distance(A, B)); S += 10.0) Line.Add(Back(A + Way * S));
		AddInfo(FString::Printf(TEXT("a made-up layout that leaves at %.1f degrees"), Deg));
		CheckTrack(*Track, { Line });
	}
	return true;
}

// Every track with a card: nothing solid on a racing surface or a pit road. -OsdsTrack=<id> checks one.
IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FOsdsClearOvalsTest, FOsdsTrackClearBase, "OSDS.World.Tracks.NothingOnTrackOvals", OsdsTrackVenueTest::Flags)
bool FOsdsClearOvalsTest::RunTest(const FString&)
{
	FString Only;
	FParse::Value(FCommandLine::Get(), TEXT("OsdsTrack="), Only);
	int32 Checked = 0;
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		if (Track.Kind != EOsdsTrackKind::Oval || (!Only.IsEmpty() && Track.Id != Only)) continue;
		CheckTrack(Track);
		++Checked;
	}
	TestTrue(FString::Printf(TEXT("ovals checked (%d)"), Checked), !Only.IsEmpty() || Checked >= 22);
	return true;
}

IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FOsdsClearCoursesTest, FOsdsTrackClearBase, "OSDS.World.Tracks.NothingOnTrackCourses", OsdsTrackVenueTest::Flags)
bool FOsdsClearCoursesTest::RunTest(const FString&)
{
	FString Only;
	FParse::Value(FCommandLine::Get(), TEXT("OsdsTrack="), Only);
	int32 Checked = 0;
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		if (Track.Kind == EOsdsTrackKind::Oval || (!Only.IsEmpty() && Track.Id != Only)) continue;
		if (Track.CourseLonLat.Num() < 8) { AddInfo(Track.Id + TEXT(": no course in the list (public streets): not checked here")); continue; }
		CheckTrack(Track);
		++Checked;
	}
	TestTrue(FString::Printf(TEXT("road courses checked (%d)"), Checked), !Only.IsEmpty() || Checked >= 13);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStandWrapTest, "OSDS.World.Tracks.StandWrapsRound", OsdsTrackVenueTest::Flags)
bool FOsdsStandWrapTest::RunTest(const FString&)
{
	// A stand swept round a track in one piece: every face must look out of the stand. Wound by one direction for the
	// whole piece, the far side's walls and bands were culled and Bristol's upper deck hung in the air (2026-12-22).
	const double Side = 480.0, RadiusM = 90.0, DepthM = 45.0, HighM = 32.0;
	const FVector2d Centre(240.0, 240.0);
	for (const int32 Degrees : { 60, 180, 300, 360 })
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(17793, 25618);
		Data.Grid = 32;
		Data.Heights.Init(30.f, (Data.Grid + 1) * (Data.Grid + 1));
		FOsdsTileBuild Build;
		Build.TileSizeM = Side;
		const OsdsTileDetail::FContext X{ Data, Build, Side, 36.5, -82.25, {}, {}, {} };
		OsdsTrackVenue::FStandRun Run;
		Run.bCourse = true;
		Run.bClosed = Degrees == 360;
		constexpr int32 StepDeg = 4;
		for (int32 A = 0; Run.bClosed ? A < 360 : A <= Degrees; A += StepDeg)
		{
			const double Rad = FMath::DegreesToRadians(static_cast<double>(A));
			OsdsTrackVenue::FStandStation S;
			S.Away = FVector2d(FMath::Cos(Rad), FMath::Sin(Rad));
			S.Front = Centre + S.Away * RadiusM;
			S.DepthM = DepthM;
			Run.Stations.Add(S);
		}
		const OsdsTrackVenue::FCounts Counts = OsdsTrackVenue::BuildStandRun(X, Run, HighM);
		if (!TestEqual(FString::Printf(TEXT("%d deg: one stand"), Degrees), Counts.StandRuns, 1)) continue;
		// Per span: square metres of back wall seen from behind, of upright bands and front seen from the track, and of raked deck seen from above.
		const int32 Spans = Degrees / StepDeg;
		TArray<double> Back, Band, Deck;
		Back.Init(0.0, Spans); Band.Init(0.0, Spans); Deck.Init(0.0, Spans);
		int32 Wrong = 0;
		for (const EOsdsTileLayer L : { EOsdsTileLayer::Props, EOsdsTileLayer::Scenery, EOsdsTileLayer::Crowd })
		{
			const FOsdsMeshData& M = Build.Layer(L);
			for (int32 t = 0; t + 2 < M.Indices.Num(); t += 3)
			{
				const int32 I0 = M.Indices[t], I1 = M.Indices[t + 1], I2 = M.Indices[t + 2];
				const FVector A = M.Positions[I0] / 100.0, B = M.Positions[I1] / 100.0, C = M.Positions[I2] / 100.0;
				const FVector Front = FVector::CrossProduct(C - A, B - A); // Unreal's front face
				const double Area = 0.5 * Front.Size();
				if (Area < 0.01) continue;
				const FVector N = Front.GetSafeNormal();
				Wrong += FVector::DotProduct(N, FVector(M.Normals[I0]) + FVector(M.Normals[I1]) + FVector(M.Normals[I2])) <= 0.0;
				const FVector Mid = (A + B + C) / 3.0;
				const FVector2d Way = FVector2d(Mid.X, Mid.Y) - Centre;
				double Deg = FMath::RadiansToDegrees(FMath::Atan2(Way.Y, Way.X));
				if (Deg < 0.0) Deg += 360.0;
				const int32 Span = FMath::FloorToInt(Deg / StepDeg);
				if (Span < 0 || Span >= Spans) continue;
				const double Out = FVector2d::DotProduct(FVector2d(N.X, N.Y), Way.GetSafeNormal());
				if (L == EOsdsTileLayer::Crowd) Deck[Span] += N.Z > 0.5 ? Area : 0.0;
				else if (Out > 0.9 && Way.Size() > RadiusM + 0.8 * DepthM) Back[Span] += Area;
				else if (Out < -0.9) Band[Span] += Area;
			}
		}
		TestEqual(FString::Printf(TEXT("%d deg: faces wound against their own normals"), Degrees), Wrong, 0);
		int32 Bare = 0;
		for (int32 s = 0; s < Spans; ++s) Bare += Back[s] < 0.5 * Back[Spans / 2] || Band[s] < 0.5 * Band[Spans / 2] || Deck[s] < 0.5 * Deck[Spans / 2] || Back[s] < 50.0 || Band[s] < 20.0 || Deck[s] < 50.0;
		TestEqual(FString::Printf(TEXT("%d deg: stations without a back wall, bands or a deck (of %d)"), Degrees, Spans), Bare, 0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsOvalShelfBuiltTest, "OSDS.World.Tracks.ShelfBuiltTiles", OsdsTrackVenueTest::Flags)
bool FOsdsOvalShelfBuiltTest::RunTest(const FString&)
{
	// The ground outside Dover's wall in built tiles, as shipped (#289): flat ground 3 m under the lowest of the loop, with
	// a service road round the outside, its middle 19 m past the top edge. The shelf (OsdsTracks::ShelfAt) must be there
	// on the tiles' edges too, the same from both, with the road on it and the stands on it. Before, the shelf was off, and
	// with it on a tile's edge kept the flat ground (a notch of the bank's height) and the road stood in a pit.
	using namespace OsdsTrackVenueTest;
	constexpr double RoadM = 19.0;
	const FOsdsTrack* Track = OsdsTracks::Find(TEXT("dover"));
	if (!TestNotNull(TEXT("Dover"), Track)) return false;
	struct FMeasure
	{
		double Edge = 0.0, Inner = 0.0, Apart = 0.0, Road = 0.0, StandApart = 0.0, StandOff = 0.0, Most = 0.0;
		int32 Edges = 0, Inners = 0, Shared = 0, Roads = 0, StandShared = 0;
	};
	auto Measure = [&]()
	{
		FMeasure M;
		TMap<FIntPoint, double> GroundAt, BaseAt; // on the tiles' edges, by place in fine cells and in thousandths of a tile
		for (const FIntPoint& Id : OsdsTracks::CourseTiles(*Track, 0.0))
		{
			const double Side = OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Id.Y));
			FOsdsTrackFrame Frame;
			if (!OsdsTracks::MakeFrame(*Track, Id, Side, Frame)) { AddError(TEXT("no frame")); return M; }
			const TSharedPtr<const FOsdsTrackSurface> Surface = OsdsTracks::SurfaceFor(Frame);
			if (!Surface.IsValid()) { AddError(TEXT("no bundled surface")); return M; }
			FOsdsTileData Data = TileAt(*Track, Id);
			double Lowest = Surface->CentreZ[0];
			for (const double Z : Surface->CentreZ) Lowest = FMath::Min(Lowest, Z);
			const double Flat = Lowest - 3.0;
			Data.Heights.Init(static_cast<float>(Flat), (Data.Grid + 1) * (Data.Grid + 1));
			TArray<FVector2d> Way;
			const int32 N = Frame.Loop.Num() - 1;
			for (int32 k = 0; k <= N; ++k)
			{
				const int32 At = k % N;
				const double Mapped = Frame.MappedOut.IsValidIndex(At) ? Frame.MappedOut[At] : 0.0;
				const FVector2d P = Frame.Loop[At] + Frame.Out[At] * (Mapped + 0.5 * Track->WidthM + RoadM);
				FVector2d LonLat;
				OsdsGeo::TileToLonLat(FVector2d(Id.X, Id.Y) + P / Side, LonLat.X, LonLat.Y);
				Way.Add(LonLat);
			}
			const int32 FirstRow = Data.Roads.Num();
			AddRaceway(Data, Way, FString(), 4.6);
			for (int32 r = FirstRow; r < Data.Roads.Num(); ++r) Data.Roads[r].Class = TEXT("service");
			const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, Side);
			// The shelf's own rule: the top edge's height, 3 cm under it, eased down to the flat ground.
			auto Shelf = [&](const FVector2d& P, double& OutPast)
			{
				double Z = 0.0, W = 0.0;
				OutPast = -OsdsTracks::InFromBottomEdge(Frame, P) - Track->WidthM;
				return OsdsTracks::ShelfAt(Frame, *Surface, P, Z, W) ? FMath::Lerp(Flat, Z - 0.03, W) : Flat;
			};
			const int32 G = B->TerrainN, Stride = G + 1;
			const double Cell = Side / G;
			for (int32 j = 0; j <= G; ++j)
			for (int32 i = 0; i <= G; ++i)
			{
				double Past = 0.0;
				const double Want = Shelf(FVector2d(i * Cell, j * Cell), Past);
				if (Past < 0.5 || Past > 34.0) continue;
				const double H = B->TerrainHeights[j * Stride + i];
				M.Most = FMath::Max(M.Most, H - Flat);
				if (i == 0 || i == G || j == 0 || j == G)
				{
					M.Edge = FMath::Max(M.Edge, FMath::Abs(H - Want));
					++M.Edges;
					const FIntPoint Key(Id.X * G + i, Id.Y * G + j);
					if (const double* Other = GroundAt.Find(Key)) { M.Apart = FMath::Max(M.Apart, FMath::Abs(*Other - H)); ++M.Shared; }
					else GroundAt.Add(Key, H);
				}
				// Past the track's shoulder and clear of the service road's own ground.
				else if (Past >= 5.0 && Past <= 9.0) { M.Inner = FMath::Max(M.Inner, FMath::Abs(H - Want)); ++M.Inners; }
			}
			for (const FOsdsRibbon& R : B->Roads.Ribbons)
			{
				if (!R.bService) continue;
				for (const FOsdsRibbonStation& St : R.St)
				{
					double Past = 0.0;
					const double Want = Shelf(St.C, Past);
					if (FMath::Abs(Past - RoadM) > 3.0) continue;
					M.Road = FMath::Max(M.Road, Want - St.Z); // how deep the road lies in the shelf
					++M.Roads;
				}
			}
			// A stand's front (7 to 8 m past the top edge) on the tile's edges.
			for (int32 e = 0; e < 4; ++e)
			for (int32 k = 1; k < 1000; ++k)
			{
				const FIntPoint U = e == 0 ? FIntPoint(0, k) : e == 1 ? FIntPoint(1000, k) : e == 2 ? FIntPoint(k, 0) : FIntPoint(k, 1000);
				const FVector2d P = FVector2d(U.X, U.Y) * (Side / 1000.0);
				double Past = 0.0;
				const double Want = Shelf(P, Past);
				if (Past < 7.0 || Past > 8.0) continue;
				const double Base = OsdsTrackVenue::StandBaseM(*B, P);
				M.StandOff = FMath::Max(M.StandOff, FMath::Abs(Base - Want));
				const FIntPoint Key(Id.X * 1000 + U.X, Id.Y * 1000 + U.Y);
				if (const double* Other = BaseAt.Find(Key)) { M.StandApart = FMath::Max(M.StandApart, FMath::Abs(*Other - Base)); ++M.StandShared; }
				else BaseAt.Add(Key, Base);
			}
		}
		return M;
	};
	auto Line = [](const TCHAR* Name, const FMeasure& M)
	{
		return FString::Printf(TEXT("%s: ground %.1f m up at most; off the shelf by %.2f m on a tile's edge (%d points) and %.2f m inside, 5-9 m past (%d); two tiles %.4f m apart on their edge (%d); the road %.2f m deep in it (%d); a stand's front %.2f m off it, its two tiles %.3f m apart (%d)"),
			Name, M.Most, M.Edge, M.Edges, M.Inner, M.Inners, M.Apart, M.Shared, M.Road, M.Roads, M.StandOff, M.StandApart, M.StandShared);
	};
	const FMeasure On = Measure();
	AddInfo(Line(TEXT("as shipped"), On));
	TestTrue(TEXT("points on tile edges, inside, on the road and at the stands' front"), On.Edges > 10 && On.Inners > 100 && On.Shared > 5 && On.Roads > 50 && On.StandShared > 0);
	TestTrue(FString::Printf(TEXT("the bank stands well over the ground here (%.2f m)"), On.Most), On.Most > 3.0);
	TestTrue(FString::Printf(TEXT("the shelf reaches the tiles' edges, no notch (%.3f m)"), On.Edge), On.Edge < 0.05);
	TestTrue(FString::Printf(TEXT("and lies as high inside (%.3f m)"), On.Inner), On.Inner < 0.3);
	TestTrue(FString::Printf(TEXT("two tiles give their edge one height (%.4f m)"), On.Apart), On.Apart < 0.002);
	TestTrue(FString::Printf(TEXT("the road beside the wall is in no pit (%.2f m)"), On.Road), On.Road < 1.5);
	TestTrue(FString::Printf(TEXT("a stand's front is on the shelf (%.3f m) and at one height in both tiles (%.3f m)"), On.StandOff, On.StandApart), On.StandOff < 0.1 && On.StandApart < 0.1);
	{
		const FSwitch Off(TEXT("osds.World.OvalShelf"), TEXT("0"));
		const FMeasure Without = Measure();
		AddInfo(Line(TEXT("osds.World.OvalShelf 0"), Without));
		TestTrue(FString::Printf(TEXT("without it the tiles' edges are far below the shelf, so the limits above mean something (%.2f m)"), Without.Edge), Without.Edge > 1.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVenueWallPitLaneTest, "OSDS.World.Tracks.VenueWallPitLane", OsdsTrackVenueTest::Flags)
bool FOsdsVenueWallPitLaneTest::RunTest(const FString&)
{
	// COTA's mapped pit wall crosses a Seam beside the pit lane, which crosses it at a slant. The west tile's
	// pit lane ends square at the border, so the last metres of the wall there looked free, but they stand on the pit
	// lane as the east tile draws it (OSDS.Network.Tracks.SmoothFromStart: 8 points, 0.98 m up, 4.5 m from its middle).
	using namespace OsdsTrackVenueTest;
	const FOsdsTrack* Cota = OsdsTracks::Find(TEXT("austin"));
	const TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> Card = OsdsTrackCards::Find(TEXT("austin"));
	if (!TestNotNull(TEXT("COTA"), Cota) || !TestTrue(TEXT("its card"), Card.IsValid())) return false;
	const FIntPoint Ids[2] = { FIntPoint(14992, 27010), FIntPoint(14993, 27010) };
	const double Side = OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Ids[0].Y));
	TArray<TSharedRef<FOsdsTileBuild>> Built;
	for (const FIntPoint& Id : Ids)
	{
		FOsdsTileData Data = TileAt(*Cota, Id);
		for (const FOsdsCardFeature& F : Card->Of(TEXT("pit_lane"))) AddRaceway(Data, F.LonLat, TEXT("Pit Lane"), OsdsTracks::PitWidthM);
		Built.Add(OsdsTileBuilder::Build(Data, Side));
	}
	// The spot itself: on the east tile's pit lane, at the border.
	FOsdsRoadHit Spot;
	TestTrue(TEXT("the pit lane covers the spot"), Built[1]->Roads.FindCarriageway(FVector2d(0.1, 317.3), Spot) && Built[1]->Roads.Ribbons.IsValidIndex(Spot.Ribbon) && Built[1]->Roads.Ribbons[Spot.Ribbon].bPit);
	int32 Tall = 0, OnTrack = 0;
	FString Where;
	for (int32 t = 0; t < 2; ++t)
	{
		for (const FVector& Pcm : Built[t]->Layer(EOsdsTileLayer::Concrete).Positions)
		{
			bool bOn = false, bTall = true;
			for (int32 u = 0; u < 2; ++u)
			{
				const FVector P = Pcm / 100.0 + FVector((Ids[t].X - Ids[u].X) * Side, 0.0, 0.0);
				if (u == t) bTall = P.Z - Built[u]->TerrainHeightAt(FVector2d(P.X, P.Y)) > 0.4;
				FOsdsRoadHit Hit;
				if (!Built[u]->Roads.FindCarriageway(FVector2d(P.X, P.Y), Hit, INDEX_NONE, -0.3, MIN_int32, P.Z - 1.25, 1.25, 1.25)) continue;
				if (!Built[u]->Roads.Ribbons.IsValidIndex(Hit.Ribbon) || !Built[u]->Roads.Ribbons[Hit.Ribbon].bTrack || P.Z - Hit.Height < 0.4) continue;
				bOn = true;
				if (Where.IsEmpty()) Where = FString::Printf(TEXT(", first (%.1f, %.1f) m of tile %d,%d, %.2f m over it, %.1f m from its middle"), P.X, P.Y, Ids[u].X, Ids[u].Y, P.Z - Hit.Height, Hit.Lateral);
			}
			Tall += bTall;
			OnTrack += bOn;
		}
	}
	TestTrue(FString::Printf(TEXT("COTA still has walls here (%d points)"), Tall), Tall > 20);
	TestEqual(FString::Printf(TEXT("wall points on the track or the pit lane%s"), *Where), OnTrack, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsOvalInsideLineTest, "OSDS.World.Tracks.OvalInsideLine", OsdsTrackVenueTest::Flags)
bool FOsdsOvalInsideLineTest::RunTest(const FString&)
{
	// The double yellow line only where the real track has one: Bristol's inside edge is not a street's middle line.
	using namespace OsdsTrackVenueTest;
	for (const TCHAR* Id : { TEXT("daytona"), TEXT("talladega"), TEXT("bristol"), TEXT("atlanta") })
	{
		const FOsdsTrack* Track = OsdsTracks::Find(Id);
		if (!TestNotNull(Id, Track)) continue;
		const TSharedRef<FOsdsTileBuild> B = BuildAt(*Track, TileOf(Track->StartLon, Track->StartLat));
		int32 Yellow = 0, White = 0;
		for (const FLinearColor& C : B->Layer(EOsdsTileLayer::Paint).Colors)
		{
			if (C.R > 0.5f) ++(C.B < 0.2f ? Yellow : White);
		}
		const bool bYellow = FCString::Strcmp(Id, TEXT("daytona")) == 0 || FCString::Strcmp(Id, TEXT("talladega")) == 0;
		TestEqual(FString::Printf(TEXT("%s: the line's colour in the track data"), Id), Track->bYellowInsideLine, bYellow);
		TestTrue(FString::Printf(TEXT("%s: edge lines (%d white points)"), Id, White), White > 100);
		TestTrue(FString::Printf(TEXT("%s: %s double yellow line (%d yellow points)"), Id, bYellow ? TEXT("a") : TEXT("no"), Yellow), bYellow ? Yellow > 100 : Yellow == 0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVenueTilesTest, "OSDS.World.Tracks.VenueTiles", OsdsTrackVenueTest::Flags)
bool FOsdsVenueTilesTest::RunTest(const FString&)
{
	using namespace OsdsTrackVenueTest;
	int32 Seats = 0, Vehicles = 0, WithStands = 0, Haulers = 0, Barriers = 0;
	OsdsStreetProps::Warm(); // the CARLA props stand only once their models are checked
	ON_SCOPE_EXIT { OsdsStreetProps::ResetForTests(); };
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		if (!Track.IsRaceway()) continue;
		const FIntPoint Id = TileOf(Track.StartLon, Track.StartLat);
		const double T0 = FPlatformTime::Seconds();
		const TSharedRef<FOsdsTileBuild> B = BuildAt(Track, Id);
		const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
		if (!TestTrue(Track.Id + TEXT(": a venue"), B->Venue.IsValid())) continue;
		int32 S = 0, Cars = 0, NearSeat = 0, NearCar = 0, OnRoad = 0;
		for (const FOsdsVenueInstance& I : B->VenueInstances)
		{
			const FVector2d P(I.LocationCm.X / 100.0, I.LocationCm.Y / 100.0);
			const double Edge = OsdsTrackVenue::RacingEdgeM(B->Roads, P, 40.0);
			FOsdsRoadHit Hit;
			Haulers += I.Kind == EOsdsVenueMesh::HaulerWhite || I.Kind == EOsdsVenueMesh::HaulerBlue || I.Kind == EOsdsVenueMesh::HaulerDark || I.Kind == EOsdsVenueMesh::HaulerRed;
			if (IsVehicle(I)) { ++Cars; NearCar += Edge < OsdsTrackVenue::SolidClearM; OnRoad += B->Roads.FindCarriageway(P, Hit, INDEX_NONE); }
		}
		// The barriers, tyres, tables and toilets behind the trucks (4.4) keep the same distance.
		int32 NearProp = 0;
		for (const FOsdsPropInstance& I : B->PropInstances)
		{
			const FString& Kind = OsdsCarlaCatalog::Entries()[I.Entry].Kind;
			if (Kind != TEXT("venue_crowd_barrier") && Kind != TEXT("yard_tire") && Kind != TEXT("venue_toilet")) continue;
			const FVector2d P(I.LocationCm.X / 100.0, I.LocationCm.Y / 100.0);
			Barriers += Kind == TEXT("venue_crowd_barrier");
			NearProp += OsdsTrackVenue::RacingEdgeM(B->Roads, P, 40.0) < OsdsTrackVenue::SolidClearM;
		}
		TestEqual(Track.Id + TEXT(": paddock things too near the racing"), NearProp, 0);
		const FOsdsMeshData& Crowd = B->Layer(EOsdsTileLayer::Crowd);
		for (const FVector& V : Crowd.Positions)
		{
			const FVector2d P(V.X / 100.0, V.Y / 100.0);
			if (P.X < 0.0 || P.Y < 0.0 || P.X > B->TileSizeM || P.Y > B->TileSizeM) continue;
			NearSeat += OsdsTrackVenue::RacingEdgeM(B->Roads, P, 40.0) < 6.0;
		}
		S = Crowd.Positions.Num();
		TestEqual(Track.Id + TEXT(": seats too near the racing"), NearSeat, 0);
		TestEqual(Track.Id + TEXT(": vehicles too near the racing"), NearCar, 0);
		TestEqual(Track.Id + TEXT(": things on a road"), OnRoad, 0);
		TestTrue(FString::Printf(TEXT("%s: a bounded tile (%d things)"), *Track.Id, B->VenueInstances.Num()), B->VenueInstances.Num() < 12000);
		AddInfo(FString::Printf(TEXT("%s: %d crowd vertices, %d vehicles, %d things, %.0f ms"), *Track.Id, S, Cars, B->VenueInstances.Num(), Ms));
		Seats += S; Vehicles += Cars; WithStands += S > 0;
	}
	TestTrue(FString::Printf(TEXT("stands by the start at most tracks (%d)"), WithStands), WithStands >= 20);
	TestTrue(FString::Printf(TEXT("seats (%d) and vehicles (%d)"), Seats, Vehicles), Seats > 2000 && Vehicles > 500);
	const IConsoleVariable* More = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.AssetDressing.More"));
	if (More && More->GetInt() != 0 && Haulers >= 10 && OsdsStreetProps::EntryFor(TEXT("venue_crowd_barrier"), 0u) != INDEX_NONE)
	{
		TestTrue(FString::Printf(TEXT("crowd barriers (%d) behind the %d team trucks"), Barriers, Haulers), Barriers > 0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVenueEveryStandTest, "OSDS.World.Tracks.VenueEveryStand", OsdsTrackVenueTest::Flags)
bool FOsdsVenueEveryStandTest::RunTest(const FString&)
{
	using namespace OsdsTrackVenueTest;
	// Every mapped stand of a useful size gets rows of seats, whatever its outline's shape.
	int32 All = 0, Empty = 0;
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		const TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> Card = OsdsTrackCards::Find(Track.Id);
		if (!Card.IsValid() || !Track.IsRaceway()) continue;
		for (const FOsdsCardFeature& F : Card->Of(TEXT("grandstands")))
		{
			if (F.Shape != FOsdsCardFeature::EShape::Area) continue;
			const FIntPoint Id = TileOf(F.Box.GetCenter().X, F.Box.GetCenter().Y);
			const FOsdsTileData Data = TileAt(Track, Id);
			const double Side = OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Id.Y));
			const TSharedPtr<const FOsdsVenueTile, ESPMode::ThreadSafe> V = OsdsTrackVenue::Prepare(Data, Side);
			const FOsdsVenueShape* S = V.IsValid() ? V->Stands.FindByPredicate([&](const FOsdsVenueShape& A) { return A.Feature->Id == F.Id; }) : nullptr;
			if (!S) { AddError(FString::Printf(TEXT("%s: stand %s is not in its own tile"), *Track.Id, *F.Id)); continue; }
			FVector2d M, U, H;
			OsdsTrackVenue::FitRectangle(S->P, M, U, H);
			if (H.X < 7.0 || H.Y < 3.5) continue;
			++All;
			const int32 N = OsdsTrackVenue::PlanStandRuns(S->P, V->Course, true, V->HalfWidthM, 6.0).Num();
			if (N == 0) { ++Empty; AddInfo(FString::Printf(TEXT("%s: no seats planned in %s (%.0f x %.0f m)"), *Track.Id, *F.Id, 2.0 * H.X, 2.0 * H.Y)); }
		}
	}
	TestTrue(FString::Printf(TEXT("nearly every stand has seats (%d of %d without)"), Empty, All), All > 130 && Empty < 0.05 * All);
	// One outline close along a bent oval: it was left out where it reached a little too near the track.
	const FOsdsTrack* Track = OsdsTracks::Find(TEXT("joliet"));
	if (!TestNotNull(TEXT("Chicagoland"), Track)) return false;
	int32 Seats = 0;
	for (const FIntPoint& Id : OsdsTracks::CourseTiles(*Track, 120.0)) Seats += CrowdPoints(*BuildAt(*Track, Id));
	TestTrue(FString::Printf(TEXT("seats at Chicagoland (%d crowd vertices)"), Seats), Seats > 200);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVenueSwitchesTest, "OSDS.World.Tracks.VenueSwitches", OsdsTrackVenueTest::Flags)
bool FOsdsVenueSwitchesTest::RunTest(const FString&)
{
	using namespace OsdsTrackVenueTest;
	const FOsdsTrack* Daytona = OsdsTracks::Find(TEXT("daytona"));
	if (!TestNotNull(TEXT("Daytona"), Daytona)) return false;
	const FIntPoint Id = TileOf(Daytona->StartLon, Daytona->StartLat);
	auto Count = [](const FOsdsTileBuild& B, TFunctionRef<bool(const FOsdsVenueInstance&)> Want)
	{
		int32 N = 0;
		for (const FOsdsVenueInstance& I : B.VenueInstances) N += Want(I);
		return N;
	};
	auto Fence = [](const FOsdsVenueInstance& I) { return I.Kind == EOsdsVenueMesh::CatchFence; };
	auto UsesRubberMap = [](const FLinearColor& Color) { return Color.A < 0.75f && Color.G > 0.004f; };
	{
		const FSwitch Line(TEXT("osds.Track.RubberLook"), TEXT("1"));
		const TSharedRef<FOsdsTileBuild> B = BuildAt(*Daytona, Id), Again = BuildAt(*Daytona, Id);
		TestTrue(TEXT("people in the stands"), CrowdPoints(*B) > 100 && B->Layer(EOsdsTileLayer::Crowd).UV1[0].Y > 0.5);
		TestTrue(TEXT("mesh in the fence"), Count(*B, Fence) > 20);
		TestEqual(TEXT("the same tile twice"), B->VenueInstances.Num(), Again->VenueInstances.Num());
		// The rubber map stores the offset from the racing line in the green channel of track pavement.
		const FOsdsMeshData& A = B->Layer(EOsdsTileLayer::Asphalt);
		int32 Lined = 0;
		for (const FLinearColor& Color : A.Colors) Lined += UsesRubberMap(Color);
		TestTrue(FString::Printf(TEXT("lined vertices (%d)"), Lined), Lined > 100);
	}
	{
		const FSwitch Crowd(TEXT("osds.Track.Crowd"), TEXT("0")), Mesh(TEXT("osds.Track.FenceMesh"), TEXT("0")), Line(TEXT("osds.Track.RubberLook"), TEXT("0"));
		const TSharedRef<FOsdsTileBuild> B = BuildAt(*Daytona, Id);
		TestTrue(TEXT("but still stands"), CrowdPoints(*B) > 100);
		for (const FVector2D& UV : B->Layer(EOsdsTileLayer::Crowd).UV1) if (UV.Y > 0.0) { AddError(TEXT("people with the crowd at 0")); break; }
		TestEqual(TEXT("no mesh"), Count(*B, Fence), 0);
		TestFalse(TEXT("no mapped groove with the switch off"), B->Layer(EOsdsTileLayer::Asphalt).Colors.ContainsByPredicate(UsesRubberMap));
	}
	{
		const FSwitch A(TEXT("osds.Track.Stands"), TEXT("0")), B(TEXT("osds.Track.Garages"), TEXT("0")), C(TEXT("osds.Track.Walls"), TEXT("0")), D(TEXT("osds.Track.Fences"), TEXT("0")),
			E(TEXT("osds.Track.Parking"), TEXT("0")), F(TEXT("osds.Track.Camping"), TEXT("0")), G(TEXT("osds.Track.Paddock"), TEXT("0")), H(TEXT("osds.Track.FenceMesh"), TEXT("0"));
		const TSharedRef<FOsdsTileBuild> Off = BuildAt(*Daytona, Id);
		TestEqual(TEXT("everything off places nothing"), Off->VenueInstances.Num(), 0);
		TestEqual(TEXT("and no stand"), CrowdPoints(*Off), 0);
		TestTrue(TEXT("and takes no building"), Off->Venue.IsValid() && Off->Venue->Taken.IsEmpty());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVenueGroundTest, "OSDS.World.Tracks.VenueGround", OsdsTrackVenueTest::Flags)
bool FOsdsVenueGroundTest::RunTest(const FString&)
{
	using namespace OsdsTrackVenueTest;
	// Mapped gravel is gravel in the ground mask.
	const FOsdsTrack* Cota = OsdsTracks::Find(TEXT("austin"));
	if (!TestNotNull(TEXT("COTA"), Cota)) return false;
	const TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> Card = OsdsTrackCards::Find(TEXT("austin"));
	if (!TestTrue(TEXT("its card"), Card.IsValid())) return false;
	TestTrue(TEXT("COTA's mapped gravel"), Card->Of(TEXT("gravel")).Num() >= 15);
	const FOsdsCardFeature* Bed = Card->Of(TEXT("gravel")).FindByPredicate([](const FOsdsCardFeature& F) { return F.Shape == FOsdsCardFeature::EShape::Area; });
	if (TestNotNull(TEXT("a bed"), Bed))
	{
		const FIntPoint Id = TileOf(Bed->Box.GetCenter().X, Bed->Box.GetCenter().Y);
		const TSharedRef<FOsdsTileBuild> On = BuildAt(*Cota, Id);
		const FSwitch Off(TEXT("osds.Track.RunOff"), TEXT("0"));
		const TSharedRef<FOsdsTileBuild> Without = BuildAt(*Cota, Id);
		int32 A = 0, B = 0;
		for (const FColor& M : On->Mask) A += M.G > 200;
		for (const FColor& M : Without->Mask) B += M.G > 200;
		TestTrue(FString::Printf(TEXT("gravel on the ground (%d cells against %d)"), A, B), A > B + 200);
	}

	// A raceway no list holds: a tight S in open country. It gets a run-off by rule, rails, and a light groove.
	FOsdsTileData Data;
	Data.Id = TileOf(-99.5, 41.5);
	Data.Grid = 32;
	Data.Heights.Init(600.f, (Data.Grid + 1) * (Data.Grid + 1));
	FOsdsRoadRow Row;
	Row.Class = OsdsTracks::RacewayClass;
	Row.WidthM = 10.0;
	const double Side = OsdsGeo::TileSizeMetres(41.5);
	for (int32 k = 0; k <= 60; ++k) { const double T = k / 60.0; Row.Points.Add(FVector2d(0.1 + 0.8 * T, 0.5 + 70.0 / Side * FMath::Sin(T * 2.0 * UE_DOUBLE_TWO_PI))); }
	Data.Roads.Add(Row);
	const TSharedRef<FOsdsTileBuild> Wild = OsdsTileBuilder::Build(Data, Side);
	TestTrue(TEXT("an unlisted raceway is a venue"), Wild->Venue.IsValid() && !Wild->Venue->Track);
	const TArray<OsdsTrackVenue::FRunOff> Rule = OsdsTrackVenue::RuleRunOff(Wild->Roads, Wild->Venue.Get());
	TestTrue(FString::Printf(TEXT("run-off by rule (%d)"), Rule.Num()), Rule.Num() > 3);
	for (const OsdsTrackVenue::FRunOff& R : Rule)
	{
		if (OsdsTrackVenue::RacingEdgeM(Wild->Roads, 0.5 * (R.Quad[0] + R.Quad[1]), 30.0) < 4.0) { AddError(TEXT("a gravel bed on the track")); break; }
	}
	// Away from any raceway there is no venue at all.
	Data.Roads[0].Class = TEXT("primary");
	TestFalse(TEXT("a road is no venue"), OsdsTileBuilder::Build(Data, Side)->Venue.IsValid());
	return true;
}

#endif
