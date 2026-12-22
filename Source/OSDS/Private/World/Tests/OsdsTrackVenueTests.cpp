// Copyright OSDS contributors. All Rights Reserved.

#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/AutomationTest.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTrackCard.h"
#include "World/OsdsTrackDetail.h"
#include "World/OsdsTracks.h"
#include "World/OsdsTrackVenue.h"
#include "World/OsdsVenueMeshes.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsTrackVenueTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	/** A line (lon, lat) as raceway rows: the parts of it inside the tile. */
	void AddRaceway(FOsdsTileData& Data, const TArray<FVector2d>& LonLat, const FString& Name, double WidthM)
	{
		const FVector2d Origin(Data.Id.X, Data.Id.Y);
		FOsdsRoadRow Row;
		Row.Class = OsdsTracks::RacewayClass;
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

	TSharedRef<FOsdsTileBuild> BuildAt(const FOsdsTrack& Track, const FIntPoint& Id)
	{
		return OsdsTileBuilder::Build(TileAt(Track, Id), OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Id.Y)));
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
	for (const TCHAR* Id : { TEXT("daytona"), TEXT("lagunaseca"), TEXT("cota") })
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsOvalCatchFenceTest, "OSDS.World.Tracks.OvalCatchFence", OsdsTrackVenueTest::Flags)
bool FOsdsOvalCatchFenceTest::RunTest(const FString&)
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
			const TSharedRef<FOsdsTileBuild> B = BuildAt(Track, Id);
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
				const TSharedRef<FOsdsTileBuild> B = BuildAt(Track, Id);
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
		FVector2d Worst = FVector2d::ZeroVector;
		for (int32 q = 1; q <= Walk.Num(); ++q)
		{
			const FAt &Before = Walk[(First + q - 1) % Walk.Num()], &At = Walk[(First + q) % Walk.Num()];
			Run += FVector2d::Distance(Before.Wall, At.Wall) * Side;
			if (!At.bFence) continue;
			if (Run > MaxGapM)
			{
				double Lon = 0.0, Lat = 0.0;
				OsdsGeo::TileToLonLat(Before.Loop, Lon, Lat);
				const FIntPoint In(FMath::FloorToInt(Before.Loop.X), FMath::FloorToInt(Before.Loop.Y));
				AddInfo(FString::Printf(TEXT("%s: a gap of %.1f m ends at %.6f,%.6f (%.0f m, %.0f m into tile %d,%d)"), *Track.Id, Run, Lat, Lon,
					(Before.Loop.X - In.X) * Side, (Before.Loop.Y - In.Y) * Side, In.X, In.Y));
			}
			if (Run > Longest) { Longest = Run; OsdsGeo::TileToLonLat(Before.Loop, Worst.X, Worst.Y); }
			Run = 0.0;
		}
		AddInfo(FString::Printf(TEXT("%s: %d tiles, %d fence panels, %.1f%% of the lap fenced, longest gap %.1f m at %.6f,%.6f"),
			*Track.Id, Tiles.Num(), Panels.Num(), 100.0 * Covered / Walk.Num(), Longest, Worst.Y, Worst.X));
		TestTrue(FString::Printf(TEXT("%s: the catch fence has no gap over %.0f m (longest %.1f m at %.6f,%.6f)"), *Track.Id, MaxGapM, Longest, Worst.Y, Worst.X), Longest <= MaxGapM);
	}
	TestTrue(FString::Printf(TEXT("banked ovals checked (%d)"), Ovals), Ovals >= 10);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsOvalShelfBuiltTest, "OSDS.World.Tracks.ShelfBuiltTiles", OsdsTrackVenueTest::Flags)
bool FOsdsOvalShelfBuiltTest::RunTest(const FString&)
{
	// The ground outside Dover's wall in built tiles, on flat ground 3 m under the lowest of the loop, with a service
	// road round the outside, its middle 19 m past the top edge. As the game ships it: beyond the run-off's fill (14 to
	// 30 m past) no notch at a tile's edge, no bank beside the road, and 25 to 30 m out the ground is not lifted. No
	// building is looked at. Nearer, the ground does have a notch at a tile's edge (the fill stops there, as in 4.2):
	// it is reported at the stands' front, where the stands must cross it (OsdsTrackVenue::StandBaseM) without the
	// dive and at one height in both tiles. The same is measured with osds.World.OvalShelf 1, not finished (#289), and
	// only reported.
	using namespace OsdsTrackVenueTest;
	constexpr double RoadM = 19.0;
	const FOsdsTrack* Track = OsdsTracks::Find(TEXT("dover"));
	if (!TestNotNull(TEXT("Dover"), Track)) return false;
	struct FMeasure
	{
		double Notch = 0.0, Bank = 0.0, Lift = 0.0, FrontNotch = 0.0, StandStep = 0.0, StandApart = 0.0;
		int32 Seam = 0, Road = 0, Far = 0, Front = 0, Shared = 0;
	};
	auto Measure = [&](TArray<TArray<float>>& OutHeights)
	{
		FMeasure M;
		TMap<FIntPoint, double> BaseAt; // a stand's base on the tiles' edges, by place in thousandths of a tile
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
			Data.Heights.Init(static_cast<float>(Lowest - 3.0), (Data.Grid + 1) * (Data.Grid + 1));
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
			OutHeights.Add(B->TerrainHeights);
			const int32 G = B->TerrainN, Stride = G + 1;
			const double Cell = Side / G;
			for (int32 j = 0; j <= G; ++j)
			for (int32 i = 0; i <= G; ++i)
			{
				const int32 K = j * Stride + i;
				const double Past = -OsdsTracks::InFromBottomEdge(Frame, FVector2d(i * Cell, j * Cell)) - Track->WidthM;
				if (Past < 14.0 || Past > 30.0) continue; // nearer, the run-off's own fill
				const double H = B->TerrainHeights[K], Over = H - B->NaturalHeights[K];
				const bool bEdgeI = i == 0 || i == G, bEdgeJ = j == 0 || j == G;
				if (bEdgeI != bEdgeJ)
				{
					const int32 In = bEdgeI ? j * Stride + (i == 0 ? 1 : G - 1) : (j == 0 ? 1 : G - 1) * Stride + i;
					M.Notch = FMath::Max(M.Notch, FMath::Abs(B->TerrainHeights[In] - H));
					++M.Seam;
				}
				const double Beside = FMath::Abs(Past - RoadM);
				if (Beside >= 3.5 && Beside <= 5.0) { M.Bank = FMath::Max(M.Bank, FMath::Abs(Over)); ++M.Road; }
				if (Past >= 25.0) { M.Lift = FMath::Max(M.Lift, Over); ++M.Far; }
			}
			// A stand's front (7 to 8 m past the top edge) on the tile's edges, against the ground as far past the edge
			// a cell and a half in along the track.
			auto PastAt = [&](const FVector2d& P) { return -OsdsTracks::InFromBottomEdge(Frame, P) - Track->WidthM; };
			for (int32 e = 0; e < 4; ++e)
			for (int32 k = 1; k < 1000; ++k)
			{
				const FIntPoint U = e == 0 ? FIntPoint(0, k) : e == 1 ? FIntPoint(1000, k) : e == 2 ? FIntPoint(k, 0) : FIntPoint(k, 1000);
				const FVector2d P = FVector2d(U.X, U.Y) * (Side / 1000.0);
				const double Past = PastAt(P);
				if (Past < 7.0 || Past > 8.0) continue;
				const double Base = OsdsTrackVenue::StandBaseM(*B, P);
				const FIntPoint Key(Id.X * 1000 + U.X, Id.Y * 1000 + U.Y);
				if (const double* Other = BaseAt.Find(Key)) { M.StandApart = FMath::Max(M.StandApart, FMath::Abs(*Other - Base)); ++M.Shared; }
				else BaseAt.Add(Key, Base);
				const FVector2d Out = FVector2d(PastAt(P + FVector2d(0.5, 0.0)) - PastAt(P - FVector2d(0.5, 0.0)), PastAt(P + FVector2d(0.0, 0.5)) - PastAt(P - FVector2d(0.0, 0.5))).GetSafeNormal();
				const FVector2d Inward = e == 0 ? FVector2d(1, 0) : e == 1 ? FVector2d(-1, 0) : e == 2 ? FVector2d(0, 1) : FVector2d(0, -1);
				const FVector2d Along(-Out.Y, Out.X);
				const double Steep = FVector2d::DotProduct(Along, Inward);
				if (FMath::Abs(Steep) < 0.5) continue; // the track runs nearly along this edge
				const FVector2d Q = P + Along * (1.5 * Cell / Steep);
				if (FMath::Min(FMath::Min(Q.X, Side - Q.X), FMath::Min(Q.Y, Side - Q.Y)) < 1.2 * Cell) continue; // by a corner
				const double Inside = B->TerrainHeightAt(Q);
				M.FrontNotch = FMath::Max(M.FrontNotch, FMath::Abs(Inside - B->TerrainHeightAt(P)));
				M.StandStep = FMath::Max(M.StandStep, FMath::Abs(OsdsTrackVenue::StandBaseM(*B, Q) - Base)); // where the stand itself stands
				++M.Front;
			}
		}
		return M;
	};
	auto Line = [](const TCHAR* Name, const FMeasure& M)
	{
		return FString::Printf(TEXT("%s: notch at a tile's edge 14-30 m past %.2f m (%d points), bank beside the road %.2f m (%d), ground lift at 25-30 m %.2f m (%d); at the stands' front, 7-8 m past: ground notch %.2f m, a stand's step %.2f m (%d), its two tiles %.3f m apart (%d)"),
			Name, M.Notch, M.Seam, M.Bank, M.Road, M.Lift, M.Far, M.FrontNotch, M.StandStep, M.Front, M.StandApart, M.Shared);
	};
	TArray<TArray<float>> Shipped, On;
	const FMeasure Default = Measure(Shipped);
	AddInfo(Line(TEXT("as shipped"), Default));
	TestTrue(TEXT("points on tile edges, beside the road, further out and at the stands' front"), Default.Seam > 10 && Default.Road > 100 && Default.Far > 100 && Default.Front > 0 && Default.Shared > 0);
	TestTrue(FString::Printf(TEXT("no notch at a tile's edge beyond the run-off's fill, 14-30 m past (%.2f m)"), Default.Notch), Default.Notch < 0.5);
	TestTrue(FString::Printf(TEXT("no bank beside the road (%.2f m)"), Default.Bank), Default.Bank < 1.0);
	TestTrue(FString::Printf(TEXT("no ground lift at 25-30 m (%.2f m)"), Default.Lift), Default.Lift < 0.5);
	TestTrue(FString::Printf(TEXT("the ground has a notch at the stands' front here for a stand to cross (%.2f m)"), Default.FrontNotch), Default.FrontNotch > 1.0);
	TestTrue(FString::Printf(TEXT("a stand crosses it with less than half the dive (%.2f m of %.2f m)"), Default.StandStep, Default.FrontNotch), Default.StandStep < 0.5 * Default.FrontNotch);
	TestTrue(FString::Printf(TEXT("both tiles stand it at one height (%.3f m apart)"), Default.StandApart), Default.StandApart < 0.1);
	{
		const FSwitch Shelf(TEXT("osds.World.OvalShelf"), TEXT("1"));
		AddInfo(Line(TEXT("osds.World.OvalShelf 1"), Measure(On)));
	}
	// The switch does something here, so the limits above are not met by chance.
	double Most = 0.0;
	for (int32 t = 0; t < FMath::Min(Shipped.Num(), On.Num()); ++t)
	{
		for (int32 K = 0; K < FMath::Min(Shipped[t].Num(), On[t].Num()); ++K) Most = FMath::Max(Most, static_cast<double>(FMath::Abs(On[t][K] - Shipped[t][K])));
	}
	TestTrue(FString::Printf(TEXT("the shelf raises ground here when it is on (%.2f m)"), Most), Most > 1.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVenueWallPitLaneTest, "OSDS.World.Tracks.VenueWallPitLane", OsdsTrackVenueTest::Flags)
bool FOsdsVenueWallPitLaneTest::RunTest(const FString&)
{
	// COTA's mapped pit wall crosses a tile border beside the pit lane, which crosses it at a slant. The west tile's
	// pit lane ends square at the border, so the last metres of the wall there looked free, but they stand on the pit
	// lane as the east tile draws it (OSDS.Network.Tracks.SmoothFromStart: 8 points, 0.98 m up, 4.5 m from its middle).
	using namespace OsdsTrackVenueTest;
	const FOsdsTrack* Cota = OsdsTracks::Find(TEXT("cota"));
	const TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> Card = OsdsTrackCards::Find(TEXT("cota"));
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
	int32 Seats = 0, Vehicles = 0, WithStands = 0;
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
			if (IsVehicle(I)) { ++Cars; NearCar += Edge < OsdsTrackVenue::SolidClearM; OnRoad += B->Roads.FindCarriageway(P, Hit, INDEX_NONE); }
		}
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
	const FOsdsTrack* Track = OsdsTracks::Find(TEXT("chicagoland"));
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
	const FOsdsTrack* Cota = OsdsTracks::Find(TEXT("cota"));
	if (!TestNotNull(TEXT("COTA"), Cota)) return false;
	const TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> Card = OsdsTrackCards::Find(TEXT("cota"));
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
