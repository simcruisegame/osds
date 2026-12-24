// Copyright OSDS contributors. All Rights Reserved.

#include "Atlas/OsdsAtlasClient.h"
#include "Gameplay/OsdsPlaces.h"
#include "Dom/JsonValue.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonSerializer.h"
#include "Dom/JsonObject.h"
#include "Misc/Paths.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsStartPick.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileManager.h"
#include "World/OsdsTracks.h"
#include "World/OsdsTransitions.h"
#include "World/OsdsWorldStreamer.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsTrackTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

/** A test that needs the map helper: without one it is reported as skipped, with the reason, not as passed. */
class FOsdsMapHelperTestBase : public FAutomationTestBase
{
public:
	FOsdsMapHelperTestBase(const FString& InName, const bool bInComplexTask) : FAutomationTestBase(InName, bInComplexTask) {}
	virtual bool CanRunInEnvironment(const FString& TestParams, FString* OutReason, bool* OutWarn) const override
	{
		if (!FOsdsAtlasConfig::ResolveDefault().Executable.IsEmpty()) return true;
		if (OutReason) *OutReason = TEXT("no map helper (tools/atlas.exe, or Bun with helper/atlas.mjs): the tracks are not checked");
		if (OutWarn) *OutWarn = true;
		return false;
	}
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackDataTest, "OSDS.World.Tracks.Data", OsdsTrackTest::Flags)
bool FOsdsTrackDataTest::RunTest(const FString& Parameters)
{
	const TArray<FOsdsTrack>& All = OsdsTracks::All();
	TestTrue(TEXT("every NASCAR Cup track, Richmond and the road courses (34 and a street circuit)"), All.Num() >= 35);
	TSet<FString> Ids;
	int32 Ovals = 0, Roads = 0;
	for (const FOsdsTrack& T : All)
	{
		TestFalse(FString::Printf(TEXT("%s: one entry per id"), *T.Id), Ids.Contains(T.Id));
		Ids.Add(T.Id);
		// No series branding in the names the menu shows.
		TestFalse(FString::Printf(TEXT("%s: no series name"), *T.Name), T.Name.Contains(TEXT("NASCAR")) || T.Name.Contains(TEXT("IndyCar")) || T.Name.Contains(TEXT("Formula")));
		TestTrue(FString::Printf(TEXT("%s: a source"), *T.Id), T.Sources.Num() >= 1);
		TestTrue(FString::Printf(TEXT("%s: a published length"), *T.Id), T.LengthMi > 0.4 && T.LengthMi < 4.5);
		if (T.Kind == EOsdsTrackKind::Oval)
		{
			++Ovals;
			TestTrue(FString::Printf(TEXT("%s: an oval has its loop and banking"), *T.Id), T.bBanked && T.BankTurnDeg > 0.0 && T.BankTurnDeg <= 35.0);
			// The loop on the map is the track: within 6 % of the published length.
			TestTrue(FString::Printf(TEXT("%s: mapped %.3f mi against %.3f published"), *T.Id, T.MappedMi, T.LengthMi), FMath::Abs(T.MappedMi / T.LengthMi - 1.0) < 0.06);
			TestTrue(FString::Printf(TEXT("%s: an oval runs one way"), *T.Id), T.bHasBearing);
		}
		else if (T.Kind == EOsdsTrackKind::Road) ++Roads;

		// The course the turn helpers and the race cars follow: every oval and road course, as long as the
		// published lap. The Roval, Indianapolis's road course and Sonoma are routed (scripts/tracks/curate.py ROUTES).
		if (T.IsRaceway())
		{
			double M = 0.0;
			for (int32 i = 0; i < T.CourseLonLat.Num(); ++i)
			{
				const FVector2d& A = T.CourseLonLat[i];
				const FVector2d& B = T.CourseLonLat[(i + 1) % T.CourseLonLat.Num()];
				M += FVector2d((B.X - A.X) * 111320.0 * FMath::Cos(FMath::DegreesToRadians(A.Y)), (B.Y - A.Y) * 110574.0).Size();
			}
			const double Mi = M / 1609.344;
			const double Off = Mi / T.LengthMi - 1.0;
			TestTrue(FString::Printf(TEXT("%s: a course of %d points"), *T.Id, T.CourseLonLat.Num()), T.CourseLonLat.Num() >= 20);
			// An oval's published length is measured on a line away from the centre, which its loop on
			// the map follows (Darlington maps 4.5 % short): 5 % there (estimate).
			TestTrue(FString::Printf(TEXT("%s: course %.3f mi against %.3f published (%+.1f %%)"), *T.Id, Mi, T.LengthMi, Off * 100.0),
				FMath::Abs(Off) <= (T.Kind == EOsdsTrackKind::Oval ? 0.05 : T.Id == TEXT("birmingham") ? 0.035 : 0.03));  // Barber: the map's one closed course; 2.38 mi and 2.3 mi are both published (bugs.md T2)
		}
	}
	TestTrue(TEXT("22 ovals"), Ovals >= 22);
	TestTrue(TEXT("12 road courses"), Roads >= 12);
	for (const TCHAR* Must : { TEXT("richmond"), TEXT("daytona"), TEXT("talladega"), TEXT("bristol"), TEXT("watkinsglen"), TEXT("monterey"), TEXT("austin"), TEXT("concordroad") })
	{
		TestTrue(FString::Printf(TEXT("%s is in the list"), Must), Ids.Contains(Must));
	}
	// A road course on an oval is its own course, not the oval it starts on.
	for (const TCHAR* Id : { TEXT("concordroad"), TEXT("indianapolisrc") })
	{
		const FOsdsTrack* T = All.FindByPredicate([Id](const FOsdsTrack& R) { return R.Id == Id; });
		if (!TestNotNull(Id, T)) continue;
		TestTrue(FString::Printf(TEXT("%s: banked where it runs on the oval"), Id), T->bBanked);
		TestNotEqual(FString::Printf(TEXT("%s: not the oval's line"), Id), T->CourseLonLat.Num(), T->LoopLonLat.Num());
	}
	const FOsdsTrack* Daytona = All.FindByPredicate([](const FOsdsTrack& T) { return T.Id == TEXT("daytona"); });
	if (Daytona)
	{
		TestEqual(TEXT("Daytona's turns: 31 deg (published)"), Daytona->BankTurnDeg, 31.0);
		const FOsdsPlace Place = OsdsTracks::ToPlace(*Daytona);
		TestEqual(TEXT("a track's place starts on the raceway"), Place.Street, FString(OsdsTracks::RacewayStreet));
		TestTrue(TEXT("facing the racing direction"), Place.bHasBearing);
		TestEqual(TEXT("found by its place"), OsdsTracks::Near(Daytona->StartLon, Daytona->StartLat), Daytona);
	}
	TestNull(TEXT("no track in central Kansas City"), OsdsTracks::Near(-94.5786, 39.0997));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackBankingTest, "OSDS.World.Tracks.Banking", OsdsTrackTest::Flags)
bool FOsdsTrackBankingTest::RunTest(const FString& Parameters)
{
	// A stadium oval 1200 m by 500 m (two 350 m straights, 250 m turn radius) at Daytona's latitude.
	FOsdsTrack T;
	T.Id = TEXT("test");
	T.Kind = EOsdsTrackKind::Oval;
	T.bBanked = true;
	T.BankTurnDeg = 31.0; T.BankFrontDeg = 18.0; T.BankBackDeg = 3.0;
	const double Lat0 = 29.18, Lon0 = -81.07;
	const double Kx = 111320.0 * FMath::Cos(FMath::DegreesToRadians(Lat0)), Ky = 110540.0;
	auto LonLat = [&](double E, double N) { return FVector2d(Lon0 + E / Kx, Lat0 + N / Ky); };
	const double Half = 350.0, Radius = 250.0;
	// Counter-clockwise on the map (east, north), as curate.py writes it; the front straight is the south one.
	for (int32 k = 0; k <= 35; ++k) T.LoopLonLat.Add(LonLat(-Half + 2.0 * Half * k / 35.0, -Radius));
	for (int32 k = 1; k < 40; ++k) { const double A = -UE_DOUBLE_PI / 2 + UE_DOUBLE_PI * k / 40.0; T.LoopLonLat.Add(LonLat(Half + Radius * FMath::Cos(A), Radius * FMath::Sin(A))); }
	for (int32 k = 0; k <= 35; ++k) T.LoopLonLat.Add(LonLat(Half - 2.0 * Half * k / 35.0, Radius));
	for (int32 k = 1; k < 40; ++k) { const double A = UE_DOUBLE_PI / 2 + UE_DOUBLE_PI * k / 40.0; T.LoopLonLat.Add(LonLat(-Half + Radius * FMath::Cos(A), Radius * FMath::Sin(A))); }
	const FVector2d Start = LonLat(0.0, -Radius);
	T.StartLon = Start.X; T.StartLat = Start.Y;
	const FVector2d Centre = LonLat(0.0, 0.0);
	T.CentreLon = Centre.X; T.CentreLat = Centre.Y;
	const FVector2d TileF = OsdsGeo::LonLatToTile(Centre.X, Centre.Y);
	const FIntPoint Tile(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
	const double Side = OsdsGeo::TileSizeMetres(Lat0);
	FOsdsTrackFrame Frame;
	if (!TestTrue(TEXT("a frame"), OsdsTracks::MakeFrame(T, Tile, Side, Frame))) return false;
	auto Local = [&](double E, double N) { return (OsdsGeo::LonLatToTile(LonLat(E, N).X, LonLat(E, N).Y) - FVector2d(Tile.X, Tile.Y)) * Side; };
	auto Check = [&](const TCHAR* What, double E, double N, double OutE, double OutN, double WantDeg)
	{
		const FVector2d P = Local(E, N);
		// The station's right normal pointing outward (east, north to the tile frame's +X, -Y).
		const FVector2d R = FVector2d(OutE, -OutN).GetSafeNormal();
		double Slope = 0.0, W = 0.0, Sign = 0.0;
		TestTrue(FString::Printf(TEXT("%s: on the loop"), What), OsdsTracks::BankAt(Frame, P, R, 8.0, Slope, W, Sign));
		TestEqual(FString::Printf(TEXT("%s: %.1f deg"), What, WantDeg), FMath::RadiansToDegrees(FMath::Atan(Slope)), WantDeg, 1.5);
		TestEqual(FString::Printf(TEXT("%s: full weight"), What), W, 1.0, 0.02);
		TestEqual(FString::Printf(TEXT("%s: the right side is the outside"), What), Sign, 1.0);
		double S2 = 0.0, W2 = 0.0, Sign2 = 0.0;
		OsdsTracks::BankAt(Frame, P, -R, 8.0, S2, W2, Sign2);
		TestEqual(FString::Printf(TEXT("%s: driven the other way the left side is"), What), Sign2, -1.0);
	};
	Check(TEXT("the front straight"), 0.0, -Radius, 0.0, -1.0, 18.0);
	Check(TEXT("the back straight"), 0.0, Radius, 0.0, 1.0, 3.0);
	Check(TEXT("the east turn's apex"), Half + Radius, 0.0, 1.0, 0.0, 31.0);
	Check(TEXT("the west turn's apex"), -Half - Radius, 0.0, -1.0, 0.0, 31.0);
	// A road course in the infield, 120 m inside the loop: no banking.
	double Slope = 0.0, W = 0.0, Sign = 0.0;
	TestFalse(TEXT("the infield is flat"), OsdsTracks::BankAt(Frame, Local(0.0, -Radius + 120.0), FVector2d(0.0, 1.0), 6.0, Slope, W, Sign));
	// The line on the other straight (Phoenix since 2018) leaves the banking where "bank_at" says, and so the bundled heights' key.
	const FString Key = OsdsTracks::SurfaceKey(T);
	T.BankFrontLonLat = Start;
	const FVector2d Other = LonLat(0.0, Radius);
	T.StartLon = Other.X; T.StartLat = Other.Y;
	Frame = FOsdsTrackFrame();
	if (!TestTrue(TEXT("a frame with the line moved"), OsdsTracks::MakeFrame(T, Tile, Side, Frame))) return false;
	Check(TEXT("the line moved: the front straight"), 0.0, -Radius, 0.0, -1.0, 18.0);
	Check(TEXT("the line moved: the back straight"), 0.0, Radius, 0.0, 1.0, 3.0);
	TestEqual(TEXT("the line moved: the same key"), OsdsTracks::SurfaceKey(T), Key);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackRoundTurnTest, "OSDS.World.Tracks.RoundTurn", OsdsTrackTest::Flags)
bool FOsdsTrackRoundTurnTest::RunTest(const FString&)
{
	// A round lap of 75 m radius (Bristol's turns) with a vertex every 5 m: a line at one distance from the middle is at one
	// distance from the bottom edge and at one height. Measured from the straight pieces it was 4 cm out between two vertices.
	FOsdsTrack Track;
	Track.WidthM = 15.0;
	constexpr double Radius = 75.0;
	constexpr int32 N = 94;
	FOsdsTrackFrame Frame;
	Frame.Track = &Track;
	FOsdsTrackSurface Surface;
	for (int32 K = 0; K <= N; ++K)
	{
		const double A = UE_DOUBLE_TWO_PI * (K % N) / N;
		const FVector2d Out(FMath::Cos(A), FMath::Sin(A));
		Frame.Loop.Add(Out * Radius);
		Frame.Bounds += Out * Radius;
		if (K == N) break;
		Frame.Out.Add(Out);
		Frame.BankDegrees.Add(26.0);
		Frame.BankSpreadDeg.Add(4.0);
		Frame.MappedOut.Add(0.0);
		Surface.CentreZ.Add(100.0);
	}
	for (const double Off : { -9.0, -7.0, 0.0, 7.0 })
	{
		double InLow = TNumericLimits<double>::Max(), InHigh = TNumericLimits<double>::Lowest(), ZLow = InLow, ZHigh = InHigh;
		for (int32 I = 0; I < 40 * N; ++I)
		{
			const double A = UE_DOUBLE_TWO_PI * I / (40 * N);
			const FVector2d P = FVector2d(FMath::Cos(A), FMath::Sin(A)) * (Radius + Off);
			const double In = OsdsTracks::InFromBottomEdge(Frame, P);
			double Z = 0.0, W = 0.0;
			if (!TestTrue(TEXT("on the oval's surface"), OsdsTracks::SurfaceAt(Frame, Surface, P, Z, W))) return false;
			InLow = FMath::Min(InLow, In); InHigh = FMath::Max(InHigh, In);
			ZLow = FMath::Min(ZLow, Z); ZHigh = FMath::Max(ZHigh, Z);
		}
		AddInfo(FString::Printf(TEXT("%.0f m out: %.2f to %.2f m in from the bottom edge, a wave of %.2f cm in height"), Off, InLow, InHigh, 100.0 * (ZHigh - ZLow)));
		TestTrue(FString::Printf(TEXT("%.0f m out: one distance to the bottom edge (%.2f cm)"), Off, 100.0 * (InHigh - InLow)), InHigh - InLow <= 0.005 && FMath::Abs(InLow + 7.5 + Off) <= 0.005);
		TestTrue(FString::Printf(TEXT("%.0f m out: one height (%.2f cm)"), Off, 100.0 * (ZHigh - ZLow)), ZHigh - ZLow <= 0.0025);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackBankTransitionsTest, "OSDS.World.Tracks.BankTransitions", OsdsTrackTest::Flags)
bool FOsdsTrackBankTransitionsTest::RunTest(const FString&)
{
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		if (!Track.bBanked) continue;
		const FVector2d TileF = OsdsGeo::LonLatToTile(Track.StartLon, Track.StartLat);
		const FIntPoint Tile(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
		const double Side = OsdsGeo::TileSizeMetres(Track.StartLat);
		FOsdsTrackFrame Frame;
		if (!TestTrue(Track.Id + TEXT(": has a frame"), OsdsTracks::MakeFrame(Track, Tile, Side, Frame))) continue;

		TArray<double> Angles;
		for (int32 I = 0; I < Frame.Out.Num(); ++I)
		{
			double Slope = 0.0, Weight = 0.0, Outside = 0.0;
			if (!OsdsTracks::BankAt(Frame, Frame.Loop[I], Frame.Out[I], Track.WidthM * 0.5, Slope, Weight, Outside))
			{
				AddError(Track.Id + TEXT(": banking is missing on the centerline"));
				break;
			}
			Angles.Add(FMath::RadiansToDegrees(FMath::Atan(Slope)));
		}
		if (Angles.Num() != Frame.Out.Num()) continue;

		double MaxChange = 0.0, Peak = 0.0;
		for (int32 I = 0; I < Angles.Num(); ++I)
		{
			MaxChange = FMath::Max(MaxChange, FMath::Abs(Angles[(I + 1) % Angles.Num()] - Angles[I]));
			Peak = FMath::Max(Peak, Angles[I]);
		}
		const FString Profile = FString::Printf(TEXT("%s: worst adjacent bank change %.2f deg per ~5 m, peak %.2f deg"), *Track.Id, MaxChange, Peak);
		AddInfo(Profile);
		TestTrue(Profile, MaxChange <= 4.0);
		TestEqual(Track.Id + TEXT(": retains published peak bank"), Peak,
			FMath::Max3(Track.BankTurnDeg, Track.BankFrontDeg, Track.BankBackDeg), 0.25);
	}
	return true;
}

// A road course's measured camber (cross_profile, USGS 3DEP lidar via scripts/tracks/bank_profile.py) reads
// whole: a figure every spacing round its surveyed lap, none past a road course's camber.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackCourseCamberTest, "OSDS.World.Tracks.CourseCamber", OsdsTrackTest::Flags)
bool FOsdsTrackCourseCamberTest::RunTest(const FString&)
{
	int32 Courses = 0;
	for (const FOsdsTrack& T : OsdsTracks::All())
	{
		if (T.CourseRiseRightDeg.IsEmpty()) continue;
		++Courses;
		TestTrue(FString::Printf(TEXT("%s: a road course"), *T.Id), T.Kind != EOsdsTrackKind::Oval);
		TestTrue(FString::Printf(TEXT("%s: surveyed length"), *T.Id), T.CourseProfileLengthM > 500.0);
		TestEqual(FString::Printf(TEXT("%s: a figure every %.0f m"), *T.Id, T.CourseProfileStepM),
			T.CourseRiseRightDeg.Num(), FMath::RoundToInt(T.CourseProfileLengthM / T.CourseProfileStepM));
		double Max = 0.0;
		for (const double D : T.CourseRiseRightDeg) Max = FMath::Max(Max, FMath::Abs(D));
		TestTrue(FString::Printf(TEXT("%s: camber %.1f deg at most"), *T.Id, Max), Max <= 12.0);
	}
	AddInfo(FString::Printf(TEXT("%d road courses with a measured camber"), Courses));
	TestTrue(TEXT("road courses with a measured camber"), Courses >= 8);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackBankAcrossTest, "OSDS.World.Tracks.BankAcross", OsdsTrackTest::Flags)
bool FOsdsTrackBankAcrossTest::RunTest(const FString&)
{
	// The one surface's cross-section in each turn of every banked oval, across the racing surface on the
	// mapped line (where the ribbons are): the bank angle over the bottom metre, the middle metre and the
	// top metre. The Owner found Bristol's turns flat at the top: the surface was clamped to the smoothed
	// loop's half width, which cuts a turn's inside by 3 m there.
	struct FWant { const TCHAR* Id; double Low, Mid, Top; };
	const FWant Wants[] = {
		// Wikipedia, Bristol Motor Speedway, citing Jayski (2024-03-13): turns 24 deg at the bottom to 28 at the top.
		{ TEXT("bristol"), 24.0, 26.0, 28.0 },
		// Wikipedia, Daytona International Speedway: turns 31 deg.
		{ TEXT("daytona"), 31.0, 31.0, 31.0 },
	};
	int32 Checked = 0;
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		if (!Track.bBanked) continue;
		const FWant* Want = nullptr;
		for (const FWant& W : Wants) if (Track.Id == W.Id) Want = &W;
		const FVector2d TileF = OsdsGeo::LonLatToTile(Track.StartLon, Track.StartLat);
		const FIntPoint Tile(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
		const double Side = OsdsGeo::TileSizeMetres(Track.StartLat);
		FOsdsTrackFrame Frame;
		if (!TestTrue(Track.Id + TEXT(": a frame"), OsdsTracks::MakeFrame(Track, Tile, Side, Frame))) continue;
		const int32 N = Frame.Loop.Num() - 1;
		FOsdsTrackSurface Flat;
		Flat.CentreZ.Init(0.0, N);
		// The two turns: the steepest vertex, then the steepest a quarter lap or more from it.
		int32 Turn[2] = { 0, INDEX_NONE };
		for (int32 k = 0; k < N; ++k) if (Frame.BankDegrees[k] > Frame.BankDegrees[Turn[0]]) Turn[0] = k;
		for (int32 k = 0; k < N; ++k)
		{
			const int32 Apart = FMath::Abs(k - Turn[0]);
			if (FMath::Min(Apart, N - Apart) < N / 4) continue;
			if (Turn[1] == INDEX_NONE || Frame.BankDegrees[k] > Frame.BankDegrees[Turn[1]]) Turn[1] = k;
		}
		const double Half = 0.5 * Track.WidthM;
		for (const int32 K : Turn)
		{
			if (K == INDEX_NONE) continue;
			// Across from the mapped line as the surface places it (OsdsTracks::SurfaceAt: the curated line's
			// offset from the loop, smoothed round the lap).
			const FVector2d On = Frame.Loop[K] + Frame.Out[K] * (Frame.MappedOut.IsValidIndex(K) ? Frame.MappedOut[K] : 0.0);
			auto Z = [&](double X)
			{
				double H = 0.0, W = 0.0;
				TestTrue(FString::Printf(TEXT("%s: on the surface %.1f m out"), *Track.Id, X), OsdsTracks::SurfaceAt(Frame, Flat, On + Frame.Out[K] * X, H, W));
				return H;
			};
			auto Angle = [&](double A, double B) { return FMath::RadiansToDegrees(FMath::Atan((Z(B) - Z(A)) / (B - A))); };
			// Just inside the edges (SurfaceAt rounds off below the bottom edge and holds level past the top).
			const double Low = Angle(-Half + 0.1, -Half + 1.1), Mid = Angle(-0.5, 0.5), Top = Angle(Half - 1.1, Half - 0.1);
			const FString Line = FString::Printf(TEXT("BANK ACROSS %s vertex %d (mapped line %.1f m out of the loop): bottom %.1f, middle %.1f, top %.1f deg"),
				*Track.Id, K, FVector2d::DotProduct(On - Frame.Loop[K], Frame.Out[K]), Low, Mid, Top);
			AddInfo(Line);
			if (Want)
			{
				TestEqual(Line + TEXT(": bottom"), Low, Want->Low, 1.5);
				TestEqual(Line + TEXT(": middle"), Mid, Want->Mid, 1.5);
				TestEqual(Line + TEXT(": top"), Top, Want->Top, 1.5);
			}
			// Every oval: no flat top, and progressive tracks steeper at the top than at the bottom.
			const double Mean = Frame.BankDegrees[K], Spread = Frame.BankSpreadDeg[K];
			TestEqual(Line + TEXT(": top as published"), Top, Mean + 0.5 * Spread, 1.5);
			TestEqual(Line + TEXT(": bottom as published"), Low, Mean - 0.5 * Spread, 1.5);
			++Checked;
		}
	}
	TestTrue(TEXT("the banked ovals' turns were checked"), Checked >= 40);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackShelfTest, "OSDS.World.Tracks.OutsideShelf", OsdsTrackTest::Flags)
bool FOsdsTrackShelfTest::RunTest(const FString&)
{
	// Outside every banked oval's steepest point: level with the top edge to 7 m, then down to ground that lies at the
	// bottom edge's height (the worst case) at about 1:2 or less, with no fold; and nothing on the racing surface itself.
	int32 Checked = 0;
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		if (!Track.bBanked) continue;
		const FVector2d TileF = OsdsGeo::LonLatToTile(Track.StartLon, Track.StartLat);
		const FIntPoint Tile(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
		FOsdsTrackFrame Frame;
		if (!TestTrue(Track.Id + TEXT(": a frame"), OsdsTracks::MakeFrame(Track, Tile, OsdsGeo::TileSizeMetres(Track.StartLat), Frame))) continue;
		const int32 N = Frame.Loop.Num() - 1;
		FOsdsTrackSurface Flat;
		Flat.CentreZ.Init(0.0, N);
		int32 K = 0;
		for (int32 k = 0; k < N; ++k) if (Frame.BankDegrees[k] > Frame.BankDegrees[K]) K = k;
		const double Half = 0.5 * Track.WidthM;
		const FVector2d Top = Frame.Loop[K] + Frame.Out[K] * ((Frame.MappedOut.IsValidIndex(K) ? Frame.MappedOut[K] : 0.0) + Half);
		double Z = 0.0, W = 0.0, EdgeZ = 0.0, LowZ = 0.0;
		TestFalse(Track.Id + TEXT(": not on the racing surface"), OsdsTracks::ShelfAt(Frame, Flat, Top - Frame.Out[K] * 0.5, Z, W));
		TestTrue(Track.Id + TEXT(": the edges"), OsdsTracks::SurfaceAt(Frame, Flat, Top - Frame.Out[K] * 0.05, EdgeZ, W)
			&& OsdsTracks::SurfaceAt(Frame, Flat, Top - Frame.Out[K] * (2.0 * Half - 0.05), LowZ, W));
		double Prev = EdgeZ, Steepest = 0.0, LevelOff = 0.0;
		for (double Past = 0.5; Past <= 38.0; Past += 0.5)
		{
			Z = 0.0; W = 0.0;
			OsdsTracks::ShelfAt(Frame, Flat, Top + Frame.Out[K] * Past, Z, W);
			const double Ground = FMath::Lerp(LowZ, Z, W);
			if (Past <= 6.5) LevelOff = FMath::Max(LevelOff, FMath::Abs(Ground - EdgeZ));
			Steepest = FMath::Max(Steepest, FMath::Abs(Ground - Prev) / 0.5);
			Prev = Ground;
		}
		const FString Line = FString::Printf(TEXT("SHELF %s: %.1f m bank, %.2f m off level to 6.5 m, steepest %.2f"), *Track.Id, EdgeZ - LowZ, LevelOff, Steepest);
		AddInfo(Line);
		TestTrue(Line + TEXT(": level to the stands"), LevelOff < 0.1);
		TestTrue(Line + TEXT(": 1:2 or less"), Steepest <= 0.55);
		TestTrue(Line + TEXT(": down to the ground there"), FMath::Abs(Prev - LowZ) < 0.01);
		++Checked;
	}
	TestTrue(TEXT("the banked ovals were checked"), Checked >= 20);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDaytonaMeasuredBankTest, "OSDS.World.Tracks.DaytonaMeasuredBank", OsdsTrackTest::Flags)
bool FOsdsDaytonaMeasuredBankTest::RunTest(const FString&)
{
	const FOsdsTrack* Track = OsdsTracks::All().FindByPredicate([](const FOsdsTrack& T) { return T.Id == TEXT("daytona"); });
	if (!TestNotNull(TEXT("Daytona entry"), Track)) return false;
	const FVector2d TileF = OsdsGeo::LonLatToTile(Track->StartLon, Track->StartLat);
	const FIntPoint Tile(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
	const double Side = OsdsGeo::TileSizeMetres(Track->StartLat);
	FOsdsTrackFrame Frame;
	if (!TestTrue(TEXT("Daytona frame"), OsdsTracks::MakeFrame(*Track, Tile, Side, Frame))) return false;
	TestEqual(TEXT("racing surface is 40 feet, apron excluded"), Track->WidthM, 12.192, 0.001);

	auto CheckSurvey = [&](const TCHAR* Label, double Lat, double Lon, double Expected)
	{
		const FVector2d Position = (OsdsGeo::LonLatToTile(Lon, Lat) - FVector2d(Tile.X, Tile.Y)) * Side;
		double Bank = 0.0, Distance = 0.0;
		FVector2d Outside;
		if (TestTrue(Label, Frame.Nearest(Position, Distance, Outside, &Bank))) TestEqual(Label, Bank, Expected, 2.0);
	};
	CheckSurvey(TEXT("start/finish crossfall"), 29.187873, -81.072634, 18.0);
	CheckSurvey(TEXT("crossfall 500 m from the grid"), 29.183697, -81.074399, 3.0);
	CheckSurvey(TEXT("crossfall in the turn"), 29.179463, -81.074015, 30.4);
	return true;
}

IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FOsdsTrackStartTest, FOsdsMapHelperTestBase, "OSDS.Network.Tracks.StartResolves", OsdsTrackTest::Flags)
bool FOsdsTrackStartTest::RunTest(const FString& Parameters)
{
	// Each track's start, on the tiles the map helper builds today: the start pick finds the
	// racing surface (a raceway ribbon, not the pit lane) within 60 m of the curated point, facing
	// the racing direction. Needs the helper and the network.
	const FOsdsAtlasConfig Config = FOsdsAtlasConfig::ResolveDefault();
	int32 Checked = 0;
	for (const FOsdsTrack& T : OsdsTracks::All())
	{
		if (!T.IsRaceway()) continue;
		if (!Parameters.IsEmpty() && !Parameters.Contains(T.Id)) continue;
		const FOsdsWorldFrame Frame = FOsdsWorldFrame::ForPlace(T.StartLon, T.StartLat);
		const FVector StartCm = Frame.LonLatToWorldCm(T.StartLon, T.StartLat);
		const FVector2d TileF = OsdsGeo::LonLatToTile(T.StartLon, T.StartLat);
		const FIntPoint Home(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
		// The start's tile and the neighbours within 80 m of the start (its ribbon may run on across a seam).
		TArray<FIntPoint> Ids = { Home };
		const FVector2d In = (TileF - FVector2d(Home.X, Home.Y)) * Frame.TileSizeM;
		for (int32 dy = -1; dy <= 1; ++dy)
		for (int32 dx = -1; dx <= 1; ++dx)
		{
			if (dx == 0 && dy == 0) continue;
			const bool bX = dx == 0 || (dx < 0 ? In.X < 80.0 : In.X > Frame.TileSizeM - 80.0);
			const bool bY = dy == 0 || (dy < 0 ? In.Y < 80.0 : In.Y > Frame.TileSizeM - 80.0);
			if (bX && bY) Ids.Add(Home + FIntPoint(dx, dy));
		}
		TMap<FIntPoint, TSharedRef<FOsdsTileBuild>> Built;
		bool bFetched = true;
		for (const FIntPoint& Id : Ids)
		{
			FOsdsAtlasRequest Request;
			Request.Command = TEXT("tile");
			Request.Args = { FString::FromInt(Id.X), FString::FromInt(Id.Y), TEXT("--without-lane-counts") };
			Request.TimeoutSeconds = 120.0;
			const FOsdsAtlasResult Result = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
			FOsdsTileData Data;
			FString Error;
			if (!Result.IsOk() || Result.Json->Type != EJson::Object || !OsdsTileData::ParseObject(Result.Json->AsObject(), Data, Error))
			{
				AddError(FString::Printf(TEXT("%s: tile %d_%d not fetched (%s%s)"), *T.Id, Id.X, Id.Y, *Result.Describe(), *Error));
				bFetched = false;
				break;
			}
			const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(Id, Frame.TileSizeM, [&Built](const FIntPoint& P) -> const FOsdsTileBuild* { const TSharedRef<FOsdsTileBuild>* F = Built.Find(P); return F ? &F->Get() : nullptr; });
			Built.Add(Id, OsdsTileBuilder::Build(Data, Frame.TileSizeM, Contracts));
		}
		if (!bFetched) continue;
		TArray<FOsdsStartTile> Tiles;
		for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built) Tiles.Add({ Frame.TileOriginCm(Pair.Key), &Pair.Value.Get() });
		const double Yaw = T.bHasBearing ? OsdsPlaces::BearingToYawDeg(T.BearingDeg) : 1e10;
		FString Why;
		const TArray<FOsdsStartPose> Picks = OsdsStartPick::Candidates(Tiles, OsdsTracks::RacewayStreet, StartCm, 300.0, Yaw, 4, &Why);
		++Checked;
		if (!TestTrue(FString::Printf(TEXT("%s: a start on the track (%s)"), *T.Id, *Why), Picks.Num() > 0)) continue;
		const FOsdsStartPose& P = Picks[0];
		const FOsdsRibbon& R = Tiles[P.Tile].Build->Roads.Ribbons[P.Ribbon];
		TestTrue(FString::Printf(TEXT("%s: on the racing surface (%s, '%s')"), *T.Id, *R.Class, *R.Name), R.bTrack && !R.bPit);
		TestTrue(FString::Printf(TEXT("%s: %.0f m from the start/finish point"), *T.Id, P.DistanceM), P.DistanceM < 60.0);
		if (T.bHasBearing)
		{
			const double Off = FMath::Abs(FMath::FindDeltaAngleDegrees(P.Rotation.Yaw, Yaw));
			TestTrue(FString::Printf(TEXT("%s: facing the racing direction (%.0f deg off)"), *T.Id, Off), Off < 45.0);
		}
		AddInfo(FString::Printf(TEXT("TRACK START %s: %.0f m from the line, %.0f m of track ahead, half width %.1f m, bank %.1f deg"),
			*T.Id, P.DistanceM, P.AheadM, R.St[P.Station].HalfW, FMath::RadiansToDegrees(FMath::Atan(FMath::Abs(R.St[P.Station].E)))));
	}
	TestTrue(TEXT("tracks checked"), Checked > 0 || !Parameters.IsEmpty());
	return true;
}

IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FOsdsTrackSmoothTest, FOsdsMapHelperTestBase, "OSDS.Network.Tracks.SmoothFromStart", OsdsTrackTest::Flags)
bool FOsdsTrackSmoothTest::RunTest(const FString&)
{
	// The driving line from the start, over the 3x3 tiles round it built one after another as the game
	// builds them (each taking its built neighbours' seam contracts): no sharp vertical kink. A kink of
	// curvature k felt at speed v is v^2 k of vertical acceleration. Needs the helper and the network.
	const FOsdsAtlasConfig Config = FOsdsAtlasConfig::ResolveDefault();
	// 1/m over a 4 m span: 0.01 is about 9 m/s^2 at 30 m/s (estimate of what a banked track should stay under).
	constexpr double MaxCurvature = 0.01;
	constexpr double LengthM = 800.0;
	const TSet<FString> Ids = { TEXT("daytona"), TEXT("talladega"), TEXT("bristol"), TEXT("martinsville"), TEXT("elkhartlake"), TEXT("austin") };
	for (const FOsdsTrack& T : OsdsTracks::All())
	{
		// OSDS_ALL_TRACKS=1 checks every track in data/tracks (about 30 s each), not only the six;
		// OSDS_ALL_TRACKS=indianapolis,phoenix checks those.
		const FString Pick = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_ALL_TRACKS"));
		TArray<FString> Picked;
		Pick.ParseIntoArray(Picked, TEXT(","));
		if (Pick == TEXT("1") ? false : Picked.Num() > 0 ? !Picked.Contains(T.Id) : !Ids.Contains(T.Id)) continue;
		const FOsdsWorldFrame Frame = FOsdsWorldFrame::ForPlace(T.StartLon, T.StartLat);
		const FVector StartCm = Frame.LonLatToWorldCm(T.StartLon, T.StartLat);
		const FVector2d TileF = OsdsGeo::LonLatToTile(T.StartLon, T.StartLat);
		const FIntPoint Home(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
		TArray<FIntPoint> Order = { Home };
		for (int32 dy = -1; dy <= 1; ++dy)
		for (int32 dx = -1; dx <= 1; ++dx)
		{
			if (dx != 0 || dy != 0) Order.Add(Home + FIntPoint(dx, dy));
		}
		TMap<FIntPoint, TSharedRef<FOsdsTileBuild>> Built;
		for (const FIntPoint& Id : Order)
		{
			FOsdsAtlasRequest Request;
			Request.Command = TEXT("tile");
			Request.Args = { FString::FromInt(Id.X), FString::FromInt(Id.Y), TEXT("--without-lane-counts") };
			Request.TimeoutSeconds = 120.0;
			const FOsdsAtlasResult Result = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
			FOsdsTileData Data;
			FString Error;
			if (!Result.IsOk() || Result.Json->Type != EJson::Object || !OsdsTileData::ParseObject(Result.Json->AsObject(), Data, Error))
			{
				AddError(FString::Printf(TEXT("%s: tile %d_%d not fetched"), *T.Id, Id.X, Id.Y));
				continue;
			}
			// OSDS_NO_CONTRACTS=1 builds every tile without its neighbours' seam contracts, as tiles the
			// game builds at the same time are (the jolts at Kansas and Texas came at Seams).
			const bool bNoContracts = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_NO_CONTRACTS")) == TEXT("1");
			const TArray<FOsdsSeamEnd> Contracts = bNoContracts ? TArray<FOsdsSeamEnd>() : OsdsTileBuilder::NeighbourContracts(Id, Frame.TileSizeM, [&Built](const FIntPoint& P) -> const FOsdsTileBuild*
			{
				const TSharedRef<FOsdsTileBuild>* Found = Built.Find(P);
				return Found ? &Found->Get() : nullptr;
			});
			Built.Add(Id, OsdsTileBuilder::Build(Data, Frame.TileSizeM, Contracts));
		}
		TArray<FOsdsStartTile> Tiles;
		TArray<FIntPoint> TileIds;
		for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built)
		{
			Tiles.Add({ Frame.TileOriginCm(Pair.Key), &Pair.Value.Get() });
			TileIds.Add(Pair.Key);
		}
		const double Yaw = T.bHasBearing ? OsdsPlaces::BearingToYawDeg(T.BearingDeg) : 1e10;
		FString Why;
		const TArray<FOsdsStartPose> Picks = OsdsStartPick::Candidates(Tiles, T.IsRaceway() ? FString(OsdsTracks::RacewayStreet) : T.Street, StartCm, 300.0, Yaw, 1, &Why);
		if (Picks.Num() == 0)
		{
			// The streets near the start point, by name, for a start that names the wrong one.
			TSet<FString> Names;
			for (const FOsdsStartTile& Tile : Tiles)
				for (const FOsdsRibbon& Rb : Tile.Build->Roads.Ribbons)
					for (const FOsdsRibbonStation& St : Rb.St)
						if (FVector::Dist2D(Tile.OriginCm + FVector(St.C.X * 100.0, St.C.Y * 100.0, 0.0), StartCm) < 30000.0) { Names.Add(Rb.Name + TEXT(" [") + Rb.Class + TEXT("]")); break; }
			AddInfo(FString::Printf(TEXT("%s: streets within 300 m: %s"), *T.Id, *FString::Join(Names.Array(), TEXT("; "))));
		}
		// Nothing solid stands on a racing surface: no wall, barrier or kerb of any tile rises more than
		// 0.4 m above a track's carriageway inside its edges (Kansas: a road course's wall stood on the
		// oval where the two part, and the test car hit its end at 45 mph).
		{
			int32 Blocked = 0;
			FString First;
			for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built)
			{
				// Every tile's walls against every tile's carriageways: a wall reaches past its Seam.
				const FVector Origin = Frame.TileOriginCm(Pair.Key);
				const FOsdsMeshData& Concrete = Pair.Value->Layer(EOsdsTileLayer::Concrete);
				for (const FVector& Pcm : Concrete.Positions)
				{
					const FVector World = Origin + Pcm;
					for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Under : Built)
					{
						const FOsdsTileBuild& B = Under.Value.Get();
						const FVector P = (World - Frame.TileOriginCm(Under.Key)) / 100.0;
						FOsdsRoadHit Hit;
						if (!B.Roads.FindCarriageway(FVector2d(P.X, P.Y), Hit, INDEX_NONE, -0.3, MIN_int32, P.Z - 1.25, 1.25, 1.25)) continue;
						if (!B.Roads.Ribbons.IsValidIndex(Hit.Ribbon) || !B.Roads.Ribbons[Hit.Ribbon].bTrack || P.Z - Hit.Height < 0.4) continue;
						if (Blocked++ == 0)
						{
							First = FString::Printf(TEXT("tile %s's wall at (%.1f, %.1f) m of tile %s, %.2f m over '%s' %.1f m from its centre"), *OsdsTileName(Pair.Key), P.X, P.Y,
								*OsdsTileName(Under.Key), P.Z - Hit.Height, *B.Roads.Ribbons[Hit.Ribbon].Name, Hit.Lateral);
						}
						break;
					}
				}
			}
			// Past its own edge a tile has no carriageway to test against: how far its solid detail reaches out.
			for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built)
			{
				const double Side = Frame.TileSizeM;
				double Out = 0.0;
				FVector Where = FVector::ZeroVector;
				for (const EOsdsTileLayer L : { EOsdsTileLayer::Concrete, EOsdsTileLayer::Props, EOsdsTileLayer::Asphalt })
				{
					for (const FVector& Pcm : Pair.Value->Layer(L).Positions)
					{
						const FVector P = Pcm / 100.0;
						const double O = FMath::Max(FMath::Max(-P.X, P.X - Side), FMath::Max(-P.Y, P.Y - Side));
						if (O > Out) { Out = O; Where = P; }
					}
				}
				if (Out > 0.5) AddInfo(FString::Printf(TEXT("TRACK OUTSIDE %s: tile %s reaches %.1f m past its edge at (%.1f, %.1f, %.2f)"), *T.Id, *OsdsTileName(Pair.Key), Out, Where.X, Where.Y, Where.Z));
			}
			const FString Line = FString::Printf(TEXT("TRACK CLEAR %s: %d wall points on a racing surface%s%s"), *T.Id, Blocked, Blocked ? TEXT(", first ") : TEXT(""), *First);
			AddInfo(Line);
			TestEqual(Line, Blocked, 0);
		}
		// No building on a racing surface or its edge: no Building-layer point of any tile lies over a
		// track carriageway widened by 2 m, at any height up to 6 m above it (the Owner saw
		// Martinsville's pit and infield buildings at the track's edge; OsdsTileDetail::TrackClearM).
		{
			int32 OnTrack = 0;
			FString First;
			for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built)
			{
				const FVector Origin = Frame.TileOriginCm(Pair.Key);
				for (const FVector& Pcm : Pair.Value->Layer(EOsdsTileLayer::Building).Positions)
				{
					const FVector World = Origin + Pcm;
					for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Under : Built)
					{
						const FOsdsTileBuild& B = Under.Value.Get();
						const FVector P = (World - Frame.TileOriginCm(Under.Key)) / 100.0;
						FOsdsRoadHit Hit;
						if (!B.Roads.FindCarriageway(FVector2d(P.X, P.Y), Hit, INDEX_NONE, 2.0)) continue;
						if (!B.Roads.Ribbons.IsValidIndex(Hit.Ribbon) || !B.Roads.Ribbons[Hit.Ribbon].bTrack) continue;
						if (P.Z < Hit.Height - 1.0 || P.Z > Hit.Height + 6.0) continue;
						if (OnTrack++ == 0)
						{
							First = FString::Printf(TEXT("tile %s's building at (%.1f, %.1f) m of tile %s, %.2f m over '%s'"), *OsdsTileName(Pair.Key), P.X, P.Y,
								*OsdsTileName(Under.Key), P.Z - Hit.Height, *B.Roads.Ribbons[Hit.Ribbon].Name);
						}
						break;
					}
				}
			}
			const FString Line = FString::Printf(TEXT("TRACK BUILDINGS %s: %d building points on or at a racing surface%s%s"), *T.Id, OnTrack, OnTrack ? TEXT(", first ") : TEXT(""), *First);
			AddInfo(Line);
			TestEqual(Line, OnTrack, 0);
		}
		// OSDS_SURFACE_AT=lat,lon,radius prints the top of every colliding layer of every tile on a 1 m
		// grid round that point (a drive's jolt or crash: which tile and layer is where).
		{
			TArray<FString> At;
			FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_SURFACE_AT")).ParseIntoArray(At, TEXT(","));
			if (At.Num() == 3)
			{
				const FVector Centre = Frame.LonLatToWorldCm(FCString::Atod(*At[1]), FCString::Atod(*At[0]));
				const int32 Rad = FCString::Atoi(*At[2]);
				for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built)
				{
					const FVector O = Frame.TileOriginCm(Pair.Key);
					const FVector2d P((Centre.X - O.X) / 100.0, (Centre.Y - O.Y) / 100.0);
					for (const FOsdsRibbon& Rb : Pair.Value->Roads.Ribbons)
					{
						for (int32 k = 0; k < Rb.St.Num(); ++k)
						{
							const FOsdsRibbonStation& St = Rb.St[k];
							if (FVector2d::Distance(St.C, P) > Rad + St.HalfW) continue;
							AddInfo(FString::Printf(TEXT("SURFACE RIBBON %s tile %s '%s' track %d pit %d st %d/%d C (%.1f, %.1f) off (%.1f, %.1f) hw %.1f z %.2f cols %.2f %.2f %.2f %.2f %.2f e %.3f R (%.2f, %.2f) rank %d"),
								*T.Id, *OsdsTileName(Pair.Key), *Rb.Name, Rb.bTrack ? 1 : 0, Rb.bPit ? 1 : 0, k, Rb.St.Num(), St.C.X, St.C.Y, St.C.X - P.X, St.C.Y - P.Y, St.HalfW, St.Z,
								St.Column(0), St.Column(1), St.Column(2), St.Column(3), St.Column(4), St.E, St.R.X, St.R.Y, Rb.Rank));
						}
					}
				}
				for (int32 dy = -Rad; dy <= Rad; ++dy)
				{
					FString Row;
					for (int32 dx = -Rad; dx <= Rad; ++dx)
					{
						const FVector2d Pw(Centre.X + dx * 100.0, Centre.Y + dy * 100.0);
						double Top = -1e9;
						FString Who = TEXT("-");
						for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built)
						{
							const FVector O = Frame.TileOriginCm(Pair.Key);
							const FVector2d P(Pw.X - O.X, Pw.Y - O.Y);
							for (const EOsdsTileLayer L : { EOsdsTileLayer::Terrain, EOsdsTileLayer::Asphalt, EOsdsTileLayer::Concrete, EOsdsTileLayer::Building, EOsdsTileLayer::Props })
							{
								const FOsdsMeshData& M = Pair.Value->Layer(L);
								for (int32 i = 0; i + 2 < M.Indices.Num(); i += 3)
								{
									const FVector& A = M.Positions[M.Indices[i]]; const FVector& B = M.Positions[M.Indices[i + 1]]; const FVector& C = M.Positions[M.Indices[i + 2]];
									const double Den = (B.Y - C.Y) * (A.X - C.X) + (C.X - B.X) * (A.Y - C.Y);
									if (FMath::Abs(Den) < 1e-6) continue;
									const double W0 = ((B.Y - C.Y) * (P.X - C.X) + (C.X - B.X) * (P.Y - C.Y)) / Den;
									const double W1 = ((C.Y - A.Y) * (P.X - C.X) + (A.X - C.X) * (P.Y - C.Y)) / Den;
									const double W2 = 1.0 - W0 - W1;
									if (W0 < 0.0 || W1 < 0.0 || W2 < 0.0) continue;
									const double Z = (W0 * A.Z + W1 * B.Z + W2 * C.Z) / 100.0;
									if (Z > Top) { Top = Z; Who = FString::Printf(TEXT("%d_%d/%d"), Pair.Key.X % 10, Pair.Key.Y % 10, static_cast<int32>(L)); }
								}
							}
						}
						Row += FString::Printf(TEXT(" %7.2f:%s"), Top, *Who);
					}
					AddInfo(FString::Printf(TEXT("SURFACE %s dy %+d m:%s"), *T.Id, dy, *Row));
					// Every carriageway over the middle column, with its height there.
					FString Under;
					for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built)
					{
						const FVector O = Frame.TileOriginCm(Pair.Key);
						const FVector2d P((Centre.X - O.X) / 100.0, (Centre.Y + dy * 100.0 - O.Y) / 100.0);
						const FOsdsRoadNetwork& Roads = Pair.Value->Roads;
						TArray<TPair<int32, int32>> Segs;
						Roads.GatherSegments(P, 1.0, Segs);
						TSet<int32> Seen;
						for (const TPair<int32, int32>& Sg : Segs)
						{
							const FOsdsRoadHit Hit = Roads.Project(Sg.Key, Sg.Value, P);
							if (FMath::Abs(Hit.Along) > 0.01 || FMath::Abs(Hit.Lateral) > Hit.HalfW || Seen.Contains(Sg.Key)) continue;
							Seen.Add(Sg.Key);
							const FOsdsRibbon& Rb = Roads.Ribbons[Sg.Key];
							const double H = FMath::Lerp(Rb.CarriagewayHeight(Hit.Station, Hit.Lateral), Rb.CarriagewayHeight(Hit.Station + 1, Hit.Lateral), Hit.T);
							Under += FString::Printf(TEXT(" [%d_%d '%s' lat %.1f h %.2f]"), Pair.Key.X % 10, Pair.Key.Y % 10, *Rb.Name, Hit.Lateral, H);
						}
					}
					AddInfo(FString::Printf(TEXT("SURFACE UNDER %s dy %+d m:%s"), *T.Id, dy, *Under));
				}
			}
		}
		if (!TestTrue(FString::Printf(TEXT("%s: a start (%s)"), *T.Id, *Why), Picks.Num() > 0)) continue;
		const TArray<OsdsStartPick::FRouteSample> Route = OsdsStartPick::RouteSamples(Tiles, Picks[0], LengthM, 1.0);
		double Worst = 0.0;
		int32 WorstAt = 0, Kinks = 0;
		for (int32 i = 2; i + 2 < Route.Num(); ++i)
		{
			// From the slopes over the real ground distances: the samples are not evenly spaced where
			// the line passes from one ribbon to the next.
			const double D1 = FVector::Dist2D(Route[i - 2].LaneCm, Route[i].LaneCm) / 100.0;
			const double D2 = FVector::Dist2D(Route[i].LaneCm, Route[i + 2].LaneCm) / 100.0;
			if (D1 < 0.5 || D2 < 0.5) continue;
			const double Slope1 = (Route[i].LaneCm.Z - Route[i - 2].LaneCm.Z) / 100.0 / D1;
			const double Slope2 = (Route[i + 2].LaneCm.Z - Route[i].LaneCm.Z) / 100.0 / D2;
			const double Curvature = FMath::Abs(Slope2 - Slope1) / (0.5 * (D1 + D2));
			if (Curvature > MaxCurvature) ++Kinks;
			if (Curvature > Worst) { Worst = Curvature; WorstAt = i; }
		}
		// The track goes all the way round: the route can be followed as far as asked.
		TestTrue(FString::Printf(TEXT("%s: the track line runs on for %.0f m (%d m)"), *T.Id, LengthM, Route.Num()), Route.Num() >= LengthM - 5.0);
		const bool bAtSeam = Route.IsValidIndex(WorstAt) &&(Route[FMath::Max(WorstAt - 8, 0)].Tile != Route[FMath::Min(WorstAt + 8, Route.Num() - 1)].Tile);
		const FString Line = FString::Printf(TEXT("TRACK SMOOTH %s: %d m walked, %d samples over the limit, worst %.4f 1/m at %d m%s, tile %s"),
			*T.Id, Route.Num(), Kinks, Worst, WorstAt, bAtSeam ? TEXT(" (at a Seam)") : TEXT(""),
			TileIds.IsValidIndex(Route.IsValidIndex(WorstAt) ? Route[WorstAt].Tile : -1) ? *OsdsTileName(TileIds[Route[WorstAt].Tile]) : TEXT("?"));
		AddInfo(Line);
		TestTrue(Line, Worst <= MaxCurvature);
		// OSDS_KINK_RANGE=30,110 prints that stretch of the route (metres) whatever its curvature.
		int32 DumpFrom = FMath::Max(WorstAt - 8, 0), DumpTo = FMath::Min(WorstAt + 8, Route.Num() - 1);
		{
			TArray<FString> Range;
			FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_KINK_RANGE")).ParseIntoArray(Range, TEXT(","));
			if (Range.Num() == 2) { DumpFrom = FMath::Clamp(FCString::Atoi(*Range[0]), 0, Route.Num() - 1); DumpTo = FMath::Clamp(FCString::Atoi(*Range[1]), 0, Route.Num() - 1); }
		}
		if (Worst > MaxCurvature || !FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_KINK_RANGE")).IsEmpty())
		{
			// The profile round the worst kink: the track's centre height and bank, and the ground under its edges.
			for (int32 i = DumpFrom; i <= DumpTo; ++i)
			{
				const FOsdsStartTile& Tile = Tiles[Route[i].Tile];
				const FVector Local = (Route[i].LaneCm - Tile.OriginCm) / 100.0;
				TArray<TPair<int32, int32>> Segs;
				Tile.Build->Roads.GatherSegments(FVector2d(Local.X, Local.Y), 2.0, Segs);
				FString At;
				for (const TPair<int32, int32>& Sg : Segs)
				{
					const FOsdsRibbon& Rb = Tile.Build->Roads.Ribbons[Sg.Key];
					const FOsdsRoadHit Hit = Tile.Build->Roads.Project(Sg.Key, Sg.Value, FVector2d(Local.X, Local.Y));
					if (!Rb.bTrack || FMath::Abs(Hit.Along) > 0.01 || FMath::Abs(Hit.Lateral) > Hit.HalfW) continue;
					const FOsdsRibbonStation& St = Rb.St[Sg.Value];
					const int32 N = Tile.Build->TerrainN;
					auto Natural = [&](double L)
					{
						const FVector2d P = St.C + St.R * L;
						const double Cell = Frame.TileSizeM / N;
						const int32 X = FMath::Clamp(FMath::RoundToInt(P.X / Cell), 0, N), Y = FMath::Clamp(FMath::RoundToInt(P.Y / Cell), 0, N);
						return static_cast<double>(Tile.Build->NaturalHeights[Y * (N + 1) + X]);
					};
					At = FString::Printf(TEXT(" rib %d seg %d s %.1f of %.1f%s%s bridge %d centre %.2f e %.3f halfw %.1f ground L %.2f C %.2f R %.2f road L %.2f R %.2f"), Sg.Key, Sg.Value, St.S, Rb.St.Last().S, Rb.bStartOnBoundary ? TEXT(" startB") : TEXT(""), Rb.bEndOnBoundary ? TEXT(" endB") : TEXT(""), St.bBridge ? 1 : 0, St.Z, St.E, St.HalfW,
						Natural(-St.HalfW), Natural(0.0), Natural(St.HalfW), St.HL, St.HR);
					break;
				}
				AddInfo(FString::Printf(TEXT("TRACK KINK %s %d: lane %.3f tile %d%s"), *T.Id, i, Route[i].LaneCm.Z / 100.0, Route[i].Tile, *At));
			}
		}
		// Waves: the track's centre and both edges against a local quadratic fit over 120 m. The line
		// the robot drives can pass while the banking's top edge rolls (Talladega, seen from the seat).
		{
			double WorstWave = 0.0;
			FString WaveAt;
			int32 WaveTile = INDEX_NONE, WaveRibbon = INDEX_NONE, WaveK = INDEX_NONE;
			for (int32 t = 0; t < Tiles.Num(); ++t)
			{
				const FOsdsRoadNetwork& Roads = Tiles[t].Build->Roads;
				for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
				{
					const FOsdsRibbon& Rb = Roads.Ribbons[r];
					if (!Rb.bTrack || Rb.bPit || Rb.St.Num() < 10) continue;
					for (int32 EdgeLine = 0; EdgeLine < 3; ++EdgeLine)
					{
						auto H = [&](int32 k) { const FOsdsRibbonStation& St = Rb.St[k]; return EdgeLine == 0 ? St.HL : EdgeLine == 1 ? St.HC : St.HR; };
						int32 Lo = 0, Hi = 0;
						for (int32 k = 0; k < Rb.St.Num(); ++k)
						{
							const double S = Rb.St[k].S;
							if (S - Rb.St[0].S < 60.0 || Rb.St.Last().S - S < 60.0) continue;
							while (Rb.St[Lo].S < S - 60.0) ++Lo;
							while (Hi + 1 < Rb.St.Num() && Rb.St[Hi + 1].S <= S + 60.0) ++Hi;
							// A local quadratic over 120 m: a bank's ease-in and a grade's curve stay in the fit,
							// a wave shorter than about 120 m (the roll seen from the seat) does not.
							double M[3][4] = { { 0 } };
							for (int32 j = Lo; j <= Hi; ++j)
							{
								const double X = (Rb.St[j].S - S) / 60.0, Y = H(j);
								const double B3[3] = { 1.0, X, X * X };
								for (int32 a = 0; a < 3; ++a) { for (int32 b = 0; b < 3; ++b) M[a][b] += B3[a] * B3[b]; M[a][3] += B3[a] * Y; }
							}
							bool bOk = true;
							for (int32 c = 0; c < 3 && bOk; ++c)
							{
								int32 Piv = c;
								for (int32 rr = c + 1; rr < 3; ++rr) if (FMath::Abs(M[rr][c]) > FMath::Abs(M[Piv][c])) Piv = rr;
								if (FMath::Abs(M[Piv][c]) < 1e-9) { bOk = false; break; }
								for (int32 q = 0; q < 4; ++q) Swap(M[c][q], M[Piv][q]);
								for (int32 rr = 0; rr < 3; ++rr)
								{
									if (rr == c) continue;
									const double F = M[rr][c] / M[c][c];
									for (int32 q = 0; q < 4; ++q) M[rr][q] -= F * M[c][q];
								}
							}
							if (!bOk) continue;
							const double Fit = M[0][3] / M[0][0]; // the quadratic's value at X = 0
														const double Wave = FMath::Abs(H(k) - Fit);
							if (Wave > WorstWave)
							{
								WorstWave = Wave;
								WaveTile = t; WaveRibbon = r; WaveK = k;
								WaveAt = FString::Printf(TEXT("'%s' %s at %.0f m, tile %s"), *Rb.Name, EdgeLine == 0 ? TEXT("left edge") : EdgeLine == 1 ? TEXT("centre") : TEXT("right edge"), S, *OsdsTileName(TileIds[t]));
							}
						}
					}
				}
			}
			AddInfo(FString::Printf(TEXT("TRACK WAVE %s: worst %.3f m off a 120 m quadratic fit, %s"), *T.Id, WorstWave, *WaveAt));
			if (WaveTile != INDEX_NONE && !FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_WAVE_DUMP")).IsEmpty())
			{
				// The ribbon round the worst wave, every 4 m: its heights, bank, and the ground under its edges.
				const FOsdsRibbon& Rb = Tiles[WaveTile].Build->Roads.Ribbons[WaveRibbon];
				const FOsdsTileBuild& B = *Tiles[WaveTile].Build;
				double NextS = -1e9;
				for (int32 k = 0; k < Rb.St.Num(); ++k)
				{
					const FOsdsRibbonStation& St = Rb.St[k];
					if (FMath::Abs(St.S - Rb.St[WaveK].S) > 100.0 || St.S < NextS) continue;
					NextS = St.S + 4.0;
					AddInfo(FString::Printf(TEXT("TRACK WAVEDUMP %s s %.0f z %.2f e %.3f hw %.1f HL %.2f HC %.2f HR %.2f groundL %.2f groundR %.2f"), *T.Id, St.S, St.Z, St.E, St.HalfW, St.HL, St.HC, St.HR,
						B.TerrainHeightAt(St.C - St.R * St.HalfW), B.TerrainHeightAt(St.C + St.R * St.HalfW)));
				}
			}
		}

		// The track can be reached by road: from the start's ribbon, through ribbons that meet (a
		// station within 2 m and 1.5 m in height of another's), to a public road (not a raceway, not
		// a service lane, path or track). Reported, not judged (3.0: "you can drive onto the tracks").
		{
			struct FNode { int32 Tile; int32 Ribbon; };
			TArray<FNode> Nodes;
			TMultiMap<FIntPoint, TPair<int32, FVector>> Grid; // 2 m cells: node, station (world m)
			for (int32 t = 0; t < Tiles.Num(); ++t)
			{
				const FOsdsRoadNetwork& Roads = Tiles[t].Build->Roads;
				for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
				{
					const int32 Node = Nodes.Add({ t, r });
					for (const FOsdsRibbonStation& St : Roads.Ribbons[r].St)
					{
						const FVector W = Tiles[t].OriginCm / 100.0 + FVector(St.C.X, St.C.Y, St.HC);
						Grid.Add(FIntPoint(FMath::FloorToInt(W.X / 2.0), FMath::FloorToInt(W.Y / 2.0)), TPair<int32, FVector>(Node, W));
					}
				}
			}
			auto IsPublic = [](const FOsdsRibbon& R)
			{
				return !R.bTrack && !R.bService && R.Class != TEXT("footway") && R.Class != TEXT("path") && R.Class != TEXT("track")
					&& R.Class != TEXT("cycleway") && R.Class != TEXT("pedestrian") && R.Class != TEXT("steps");
			};
			const int32 StartNode = Nodes.IndexOfByPredicate([&](const FNode& N) { return N.Tile == Picks[0].Tile && N.Ribbon == Picks[0].Ribbon; });
			TArray<int32> From; From.Init(INDEX_NONE, Nodes.Num());
			TArray<int32> Queue = { StartNode };
			From[StartNode] = StartNode;
			int32 Found = INDEX_NONE;
			for (int32 q = 0; q < Queue.Num() && Found == INDEX_NONE; ++q)
			{
				const FNode& N = Nodes[Queue[q]];
				const FOsdsRibbon& R = Tiles[N.Tile].Build->Roads.Ribbons[N.Ribbon];
				if (IsPublic(R)) { Found = Queue[q]; break; }
				for (int32 k = 0; k < R.St.Num(); ++k)
				{
					const FOsdsRibbonStation& St = R.St[k];
					const FVector W = Tiles[N.Tile].OriginCm / 100.0 + FVector(St.C.X, St.C.Y, St.HC);
					const FIntPoint Cell(FMath::FloorToInt(W.X / 2.0), FMath::FloorToInt(W.Y / 2.0));
					// A ribbon's end reaches across a junction's pad (the ribbons stop short of it).
					const bool bEnd = k == 0 || k + 1 == R.St.Num();
					const double Reach = bEnd ? 15.0 : 2.0;
					const int32 Cells = bEnd ? 8 : 1;
					for (int32 dy = -Cells; dy <= Cells; ++dy)
					for (int32 dx = -Cells; dx <= Cells; ++dx)
					{
						TArray<TPair<int32, FVector>> Near;
						Grid.MultiFind(Cell + FIntPoint(dx, dy), Near);
						for (const TPair<int32, FVector>& E : Near)
						{
							if (From[E.Key] != INDEX_NONE || FVector::Dist2D(E.Value, W) > Reach || FMath::Abs(E.Value.Z - W.Z) > 1.5) continue;
							From[E.Key] = Queue[q];
							Queue.Add(E.Key);
						}
					}
				}
			}
			FString Path;
			for (int32 n = Found; n != INDEX_NONE; n = From[n] == n ? INDEX_NONE : From[n])
			{
				const FOsdsRibbon& R = Tiles[Nodes[n].Tile].Build->Roads.Ribbons[Nodes[n].Ribbon];
				Path = FString::Printf(TEXT("'%s' [%s]%s%s"), *R.Name, *R.Class, Path.IsEmpty() ? TEXT("") : TEXT(" > "), *Path);
			}
			AddInfo(FString::Printf(TEXT("TRACK ACCESS %s: %s (%d pieces searched)"), *T.Id, Found != INDEX_NONE ? *(TEXT("by road: ") + Path) : TEXT("NO public road reaches the track"), Queue.Num()));
		}

		// The ground never covers the driving line.
		int32 Covered = 0;
		double MaxOver = 0.0;
		for (const OsdsStartPick::FRouteSample& Sample : Route)
		{
			const FVector Local = (Sample.LaneCm - Tiles[Sample.Tile].OriginCm) / 100.0;
			const double Over = Tiles[Sample.Tile].Build->TerrainHeightAt(FVector2d(Local.X, Local.Y)) - Local.Z;
			if (Over > -0.01) ++Covered;
			MaxOver = FMath::Max(MaxOver, Over);
		}
		const FString CoverLine = FString::Printf(TEXT("TRACK SMOOTH %s: ground over the line at %d of %d samples, up to %.2f m above it"), *T.Id, Covered, Route.Num(), MaxOver);
		AddInfo(CoverLine);
		TestTrue(CoverLine, Covered == 0);

		// The surface on top across the driving line, from the built meshes themselves: what a ray
		// from above meets within 3 m over and 8 m under the line (as the preflight judges off-road).
		const int32 NumLayers = static_cast<int32>(EOsdsTileLayer::Count);
		TArray<int32> TopCounts;
		TopCounts.Init(0, NumLayers + 1); // the last: nothing there
		FString Examples;
		int32 Bad = 0;
		for (int32 i = 0; i + 1 < Route.Num(); i += 2)
		{
			const FVector Dir = (Route[i + 1].LaneCm - Route[i].LaneCm).GetSafeNormal2D();
			for (const double OffM : { -3.0, 0.0, 3.0 })
			{
				const FVector At = Route[i].LaneCm + FVector(-Dir.Y, Dir.X, 0.0) * OffM * 100.0;
				int32 Top = NumLayers;
				double TopZ = -1e18;
				for (const FOsdsStartTile& Tile : Tiles)
				{
					const FVector Q = At - Tile.OriginCm;
					for (int32 L = 0; L < NumLayers; ++L)
					{
						const FOsdsMeshData& M = Tile.Build->Layer(static_cast<EOsdsTileLayer>(L));
						for (int32 t = 0; t + 2 < M.Indices.Num(); t += 3)
						{
							const FVector& A = M.Positions[M.Indices[t]];
							const FVector& B = M.Positions[M.Indices[t + 1]];
							const FVector& C = M.Positions[M.Indices[t + 2]];
							if (Q.X < FMath::Min3(A.X, B.X, C.X) || Q.X > FMath::Max3(A.X, B.X, C.X) || Q.Y < FMath::Min3(A.Y, B.Y, C.Y) || Q.Y > FMath::Max3(A.Y, B.Y, C.Y)) continue;
							const double Den = (B.Y - C.Y) * (A.X - C.X) + (C.X - B.X) * (A.Y - C.Y);
							if (FMath::Abs(Den) < 1.0) continue; // a wall
							const double Wa = ((B.Y - C.Y) * (Q.X - C.X) + (C.X - B.X) * (Q.Y - C.Y)) / Den;
							const double Wb = ((C.Y - A.Y) * (Q.X - C.X) + (A.X - C.X) * (Q.Y - C.Y)) / Den;
							if (Wa < 0.0 || Wb < 0.0 || Wa + Wb > 1.0) continue;
							const double Z = Wa * A.Z + Wb * B.Z + (1.0 - Wa - Wb) * C.Z + Tile.OriginCm.Z;
							if (Z > At.Z + 300.0 || Z < At.Z - 800.0 || Z <= TopZ) continue;
							TopZ = Z;
							Top = L;
						}
					}
				}
				++TopCounts[Top];
				if (Top != static_cast<int32>(EOsdsTileLayer::Asphalt) && Top != static_cast<int32>(EOsdsTileLayer::Concrete) && Top != static_cast<int32>(EOsdsTileLayer::Paint) && OffM == 0.0)
				{
					if (++Bad <= 12) Examples += FString::Printf(TEXT(" [%d m: layer %d at %+.2f m]"), i, Top, Top == NumLayers ? 0.0 : (TopZ - At.Z) / 100.0);
				}
			}
		}
		FString Counts;
		for (int32 L = 0; L <= NumLayers; ++L) Counts += FString::Printf(TEXT(" %d:%d"), L, TopCounts[L]);
		// Nothing but the track on top of the driving line (Bristol's stadium roof lay over it).
		TestTrue(FString::Printf(TEXT("TRACK SURFACE %s: top layer counts%s; %d centre samples not road%s"), *T.Id, *Counts, Bad, *Examples), Bad == 0);
	}
	return true;
}

IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FOsdsTrackLapContinuousTest, FOsdsMapHelperTestBase, "OSDS.Network.Tracks.LapContinuous", OsdsTrackTest::Flags)
bool FOsdsTrackLapContinuousTest::RunTest(const FString& Parameters)
{
	// The racing surface has no dead end inside a tile: every end of a raceway ribbon (not a pit
	// lane) away from the tile's edge meets another raceway ribbon within 3 m, at its end or its
	// side. Sebring's lap stopped at 2.9 km, where Collier Curve's ribbon ended and the next way
	// was missing. Default: the Sebring tiles around that point; a parameter names a lon,lat.
	double Lon = -81.3500, Lat = 27.4566;
	if (!Parameters.IsEmpty())
	{
		FString A, B;
		if (Parameters.Split(TEXT(","), &A, &B)) { Lon = FCString::Atod(*A); Lat = FCString::Atod(*B); }
	}
	const FOsdsAtlasConfig Config = FOsdsAtlasConfig::ResolveDefault();
	const FOsdsWorldFrame Frame = FOsdsWorldFrame::ForPlace(Lon, Lat);
	const FVector2d TileF = OsdsGeo::LonLatToTile(Lon, Lat);
	const FIntPoint Home(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
	TMap<FIntPoint, TSharedRef<FOsdsTileBuild>> Built;
	for (int32 dy = -1; dy <= 1; ++dy)
	for (int32 dx = -1; dx <= 1; ++dx)
	{
		const FIntPoint Id = Home + FIntPoint(dx, dy);
		FOsdsAtlasRequest Request;
		Request.Command = TEXT("tile");
		Request.Args = { FString::FromInt(Id.X), FString::FromInt(Id.Y), TEXT("--without-lane-counts") };
		Request.TimeoutSeconds = 120.0;
		const FOsdsAtlasResult Result = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
		FOsdsTileData Data;
		FString Error;
		if (!Result.IsOk() || Result.Json->Type != EJson::Object || !OsdsTileData::ParseObject(Result.Json->AsObject(), Data, Error))
		{
			AddError(FString::Printf(TEXT("tile %d_%d not fetched (%s%s)"), Id.X, Id.Y, *Result.Describe(), *Error));
			return true;
		}
		const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(Id, Frame.TileSizeM, [&Built](const FIntPoint& P) -> const FOsdsTileBuild* { const TSharedRef<FOsdsTileBuild>* F = Built.Find(P); return F ? &F->Get() : nullptr; });
		Built.Add(Id, OsdsTileBuilder::Build(Data, Frame.TileSizeM, Contracts));
	}
	struct FLine { FIntPoint Tile; const FOsdsRibbon* R; TArray<FVector2d> P; };
	TArray<FLine> Lines;
	for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built)
	{
		const FVector2d Origin = FVector2d(Pair.Key.X - Home.X, Pair.Key.Y - Home.Y) * Frame.TileSizeM;
		for (const FOsdsRibbon& R : Pair.Value->Roads.Ribbons)
		{
			if (!R.bTrack || R.bPit || R.St.Num() < 2) continue;
			FLine& L = Lines.AddDefaulted_GetRef();
			L.Tile = Pair.Key;
			L.R = &R;
			for (const FOsdsRibbonStation& S : R.St) L.P.Add(Origin + S.C);
		}
	}
	auto ToLonLat = [&](const FVector2d& P) { double X = 0.0, Y = 0.0; OsdsGeo::TileToLonLat(FVector2d(Home.X, Home.Y) + P / Frame.TileSizeM, X, Y); return FVector2d(X, Y); };
	int32 Ends = 0, Dead = 0;
	for (int32 i = 0; i < Lines.Num(); ++i)
	{
		if (Lines[i].Tile != Home) continue;
		AddInfo(FString::Printf(TEXT("LAPCONT ribbon '%s' %d stations, %.0f m"), *Lines[i].R->Name, Lines[i].P.Num(), Lines[i].R->St.Last().S - Lines[i].R->St[0].S));
		for (const FVector2d& E : { Lines[i].P[0], Lines[i].P.Last() })
		{
			const double Side = Frame.TileSizeM;
			if (E.X < 1.0 || E.Y < 1.0 || E.X > Side - 1.0 || E.Y > Side - 1.0) continue;  // clipped: goes on in the neighbour
			++Ends;
			double Best = TNumericLimits<double>::Max();
			for (int32 j = 0; j < Lines.Num(); ++j)
			{
				if (j == i) continue;
				const TArray<FVector2d>& Q = Lines[j].P;
				for (int32 k = 0; k + 1 < Q.Num(); ++k)
				{
					const FVector2d AB = Q[k + 1] - Q[k];
					const double T = FMath::Clamp(FVector2d::DotProduct(E - Q[k], AB) / FMath::Max(AB.SizeSquared(), 1e-9), 0.0, 1.0);
					Best = FMath::Min(Best, FVector2d::Distance(E, Q[k] + AB * T));
				}
			}
			if (Best > 3.0)
			{
				++Dead;
				const FVector2d LL = ToLonLat(E);
				AddError(FString::Printf(TEXT("dead end of raceway '%s' at %.6f,%.6f: the nearest other raceway is %.1f m away"), *Lines[i].R->Name, LL.Y, LL.X, Best));
			}
		}
	}
	AddInfo(FString::Printf(TEXT("LAPCONT tile %d_%d: %d raceway ribbons around, %d inner ends, %d dead"), Home.X, Home.Y, Lines.Num(), Ends, Dead));
	return true;
}

namespace OsdsTrackTest
{
	/** The top of a tile's driven layers at a point: a 2 m bucket grid over its triangles (tile metres). */
	struct FTopIndex
	{
		static constexpr double CellM = 2.0;
		const FOsdsTileBuild* Build = nullptr;
		double Side = 0.0;
		int32 Cells = 0;
		struct FTri { int32 Layer, First; };
		TArray<TArray<FTri>> Buckets;

		void Make(const FOsdsTileBuild& B, double InSide)
		{
			Build = &B; Side = InSide;
			Cells = FMath::CeilToInt((Side + 40.0) / CellM);
			Buckets.SetNum(Cells * Cells);
			for (const EOsdsTileLayer L : { EOsdsTileLayer::Terrain, EOsdsTileLayer::Asphalt, EOsdsTileLayer::Concrete })
			{
				const FOsdsMeshData& M = B.Layer(L);
				for (int32 i = 0; i + 2 < M.Indices.Num(); i += 3)
				{
					FBox2d Box(ForceInit);
					for (int32 j = 0; j < 3; ++j) { const FVector& P = M.Positions[M.Indices[i + j]]; Box += FVector2d(P.X, P.Y) / 100.0; }
					const int32 X0 = Index(Box.Min.X), X1 = Index(Box.Max.X), Y0 = Index(Box.Min.Y), Y1 = Index(Box.Max.Y);
					if (X0 < 0 || Y0 < 0 || X1 < 0 || Y1 < 0) continue;
					for (int32 y = Y0; y <= Y1; ++y) for (int32 x = X0; x <= X1; ++x) Buckets[y * Cells + x].Add({ static_cast<int32>(L), i });
				}
			}
		}
		int32 Index(double V) const { const int32 C = FMath::FloorToInt((V + 20.0) / CellM); return C >= 0 && C < Cells ? C : -1; }
		/** The highest driven surface at P (m), and its layer; false over a hole. Concrete counts only on a carriageway (not a wall). */
		bool Top(const FVector2d& P, double& OutZ, int32& OutLayer) const
		{
			OutZ = TNumericLimits<double>::Lowest(); OutLayer = -1;
			const int32 X = Index(P.X), Y = Index(P.Y);
			if (X < 0 || Y < 0) return false;
			FOsdsRoadHit Hit;
			const bool bOnRoad = Build->Roads.FindCarriageway(P, Hit, INDEX_NONE, 0.05);
			for (const FTri& T : Buckets[Y * Cells + X])
			{
				if (T.Layer == static_cast<int32>(EOsdsTileLayer::Concrete) && !bOnRoad) continue;
				const FOsdsMeshData& M = Build->Layer(static_cast<EOsdsTileLayer>(T.Layer));
				const FVector A = M.Positions[M.Indices[T.First]] / 100.0, B = M.Positions[M.Indices[T.First + 1]] / 100.0, C = M.Positions[M.Indices[T.First + 2]] / 100.0;
				const double Den = (B.Y - C.Y) * (A.X - C.X) + (C.X - B.X) * (A.Y - C.Y);
				if (FMath::Abs(Den) < 1e-9) continue;
				const double W0 = ((B.Y - C.Y) * (P.X - C.X) + (C.X - B.X) * (P.Y - C.Y)) / Den;
				const double W1 = ((C.Y - A.Y) * (P.X - C.X) + (A.X - C.X) * (P.Y - C.Y)) / Den;
				const double W2 = 1.0 - W0 - W1;
				if (W0 < -1e-6 || W1 < -1e-6 || W2 < -1e-6) continue;
				// A face more than 60 deg from level is a wall's or a kerb's side, not a surface.
				const FVector Nrm = FVector::CrossProduct(B - A, C - A).GetSafeNormal();
				if (FMath::Abs(Nrm.Z) < 0.5) continue;
				const double Z = W0 * A.Z + W1 * B.Z + W2 * C.Z;
				if (Z > OutZ) { OutZ = Z; OutLayer = T.Layer; }
			}
			return OutLayer >= 0;
		}
	};
}

IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FOsdsTrackAcrossStepsTest, FOsdsMapHelperTestBase, "OSDS.Network.Tracks.AcrossSteps", OsdsTrackTest::Flags)
bool FOsdsTrackAcrossStepsTest::RunTest(const FString&)
{
	// Across the track, from the infield apron to the foot of the wall, every 10 m round the part of the
	// lap on the 3x3 tiles round the start: the top of the driven layers (terrain, asphalt, a carriageway's
	// concrete) every 0.25 m. A step is a 0.25 m interval that differs from its neighbours' trend by more
	// than 2 cm; a hole is a point with no surface. The Owner saw a raised shelf with a gap on the inside
	// of Bristol's turns ("one part of the road to the other causes bumps").
	// A crease sharper than MaxCreaseDeg is felt as a blow (estimate; a 24 deg banking meeting a flat apron is real).
	// The limits are the paved-join rule's (data/knowledge/transitions.json, paved_joins; docs/transitions.md).
	const FOsdsPavedJoins& Joins = OsdsTransitions::PavedJoins();
	const double MaxCreaseDeg = Joins.MaxCreaseDeg, MaxApronStepM = Joins.MaxApronStepM, MaxStepM = Joins.MaxStepM;
	// OSDS_OVAL_RULES=1 (or 0) measures with the oval yield rules (osds.World.OvalRules) on (or off).
	IConsoleVariable* OvalRules = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.OvalRules"));
	const int32 OvalRulesWas = OvalRules ? OvalRules->GetInt() : 0;
	const FString OvalEnv = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_OVAL_RULES"));
	if (OvalRules && !OvalEnv.IsEmpty()) OvalRules->Set(FCString::Atoi(*OvalEnv), ECVF_SetByCode);
	ON_SCOPE_EXIT { if (OvalRules) OvalRules->Set(OvalRulesWas, ECVF_SetByCode); };
	AddInfo(FString::Printf(TEXT("ACROSS oval rules %d"), OvalRules ? OvalRules->GetInt() : -1));
	// OSDS_SEAM_WEB=1 (or 0) measures with the Seam Web and its ground (osds.World.SeamWeb, .Ground) on (or off).
	TArray<TPair<IConsoleVariable*, int32>> WebWas;
	const FString WebEnv = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_SEAM_WEB"));
	for (const TCHAR* Name : { TEXT("osds.World.SeamWeb"), TEXT("osds.World.SeamWeb.Ground") })
	{
		IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
		if (!Var) continue;
		WebWas.Emplace(Var, Var->GetInt());
		if (!WebEnv.IsEmpty()) Var->Set(FCString::Atoi(*WebEnv), ECVF_SetByCode);
		AddInfo(FString::Printf(TEXT("ACROSS %s %d"), Name, Var->GetInt()));
	}
	ON_SCOPE_EXIT { for (const auto& Was : WebWas) Was.Key->Set(Was.Value, ECVF_SetByCode); };
	// Asked to measure with the web on, it also builds every tile without it: all that the web adds to a tile's build counts,
	// also what it does outside its own pass (the oval's second look at the ribbons, the shoulders on the oval's ground).
	IConsoleVariable* WebSwitch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.SeamWeb"));
	const int32 WebOn = FCString::Atoi(*WebEnv);
	const bool bWebCost = WebSwitch && WebOn != 0;
	constexpr double MaxWebShare = 0.10, MaxWebTileShare = 0.15; // #281: a track's tiles together, and any one tile
	constexpr double StepM = 0.25, SiteEveryM = 10.0, InfieldM = 15.0, WallClearM = 0.4;
	const FOsdsAtlasConfig Config = FOsdsAtlasConfig::ResolveDefault();
	const TSet<FString> Ids = { TEXT("bristol"), TEXT("martinsville"), TEXT("richmond"), TEXT("daytona"), TEXT("kansas"), TEXT("elkhartlake"), TEXT("watkinsglen") };
	const FString Pick = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_ALL_TRACKS"));
	TArray<FString> Picked;
	Pick.ParseIntoArray(Picked, TEXT(","));
	for (const FOsdsTrack& T : OsdsTracks::All())
	{
		if (!T.IsRaceway()) continue;
		if (Pick == TEXT("1") ? false : Picked.Num() > 0 ? !Picked.Contains(T.Id) : !Ids.Contains(T.Id)) continue;
		const FOsdsWorldFrame Frame = FOsdsWorldFrame::ForPlace(T.StartLon, T.StartLat);
		const FVector2d TileF = OsdsGeo::LonLatToTile(T.StartLon, T.StartLat);
		const FIntPoint Home(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
		TArray<FIntPoint> Order = { Home };
		for (int32 dy = -1; dy <= 1; ++dy) for (int32 dx = -1; dx <= 1; ++dx) if (dx || dy) Order.Add(Home + FIntPoint(dx, dy));
		TMap<FIntPoint, TSharedRef<FOsdsTileBuild>> Built;
		double CostOnMs = 0.0, CostOffMs = 0.0, CostWorst = 0.0;
		FIntPoint CostWorstTile = Home;
		for (const FIntPoint& Id : Order)
		{
			FOsdsAtlasRequest Request;
			Request.Command = TEXT("tile");
			Request.Args = { FString::FromInt(Id.X), FString::FromInt(Id.Y), TEXT("--without-lane-counts") };
			Request.TimeoutSeconds = 120.0;
			const FOsdsAtlasResult Result = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
			FOsdsTileData Data;
			FString Error;
			if (!Result.IsOk() || Result.Json->Type != EJson::Object || !OsdsTileData::ParseObject(Result.Json->AsObject(), Data, Error))
			{
				AddError(FString::Printf(TEXT("%s: tile %d_%d not fetched"), *T.Id, Id.X, Id.Y));
				continue;
			}
			const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(Id, Frame.TileSizeM, [&Built](const FIntPoint& P) -> const FOsdsTileBuild*
			{
				const TSharedRef<FOsdsTileBuild>* Found = Built.Find(P);
				return Found ? &Found->Get() : nullptr;
			});
			const TSharedRef<FOsdsTileBuild> Tile = OsdsTileBuilder::Build(Data, Frame.TileSizeM, Contracts);
			Built.Add(Id, Tile);
			if (!bWebCost) continue;
			auto BuildMs = [&](int32 Web)
			{
				WebSwitch->Set(Web, ECVF_SetByCode);
				const double Ms = OsdsTileBuilder::Build(Data, Frame.TileSizeM, Contracts)->BuildMs;
				WebSwitch->Set(WebOn, ECVF_SetByCode);
				return Ms;
			};
			// The first build may also fill caches and any build can be disturbed: one that looks too slow is timed again,
			// and the quickest of each counts.
			double OnMs = Tile->BuildMs, OffMs = BuildMs(0);
			for (int32 Again = 0; Again < 2 && OnMs > OffMs * (1.0 + MaxWebShare); ++Again)
			{
				OnMs = FMath::Min(OnMs, BuildMs(WebOn));
				OffMs = FMath::Min(OffMs, BuildMs(0));
			}
			CostOnMs += OnMs; CostOffMs += OffMs;
			const double Share = OnMs / FMath::Max(OffMs, 1.0) - 1.0;
			if (Share > CostWorst) { CostWorst = Share; CostWorstTile = Id; }
		}
		if (bWebCost && CostOffMs > 0.0)
		{
			const double Share = CostOnMs / CostOffMs - 1.0;
			const FString Cost = FString::Printf(TEXT("ACROSS %s seam web cost: %.0f ms with it, %.0f ms without, %d tiles (%.1f %% more; worst tile %s, %.1f %%)"),
				*T.Id, CostOnMs, CostOffMs, Built.Num(), 100.0 * Share, *OsdsTileName(CostWorstTile), 100.0 * CostWorst);
			AddInfo(Cost);
			TestTrue(FString::Printf(TEXT("%s: %.0f %% or less on a track's tiles"), *Cost, 100.0 * MaxWebShare), Share <= MaxWebShare);
			TestTrue(FString::Printf(TEXT("%s: never over %.0f %% on a tile"), *Cost, 100.0 * MaxWebTileShare), CostWorst <= MaxWebTileShare);
		}
		{
			// The web's own pass in a tile's build on the worker (its whole cost, with limits: "seam web cost" above).
			double WebMs = 0.0, AllMs = 0.0, WorstShare = 0.0;
			for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built)
			{
				WebMs += Pair.Value->SeamWebMs; AllMs += Pair.Value->BuildMs;
				WorstShare = FMath::Max(WorstShare, Pair.Value->SeamWebMs / FMath::Max(Pair.Value->BuildMs - Pair.Value->SeamWebMs, 1.0));
			}
			AddInfo(FString::Printf(TEXT("ACROSS %s seam web: %.0f ms on top of %.0f ms for %d tiles (%.1f %%, worst tile %.1f %%)"),
				*T.Id, WebMs, AllMs - WebMs, Built.Num(), 100.0 * WebMs / FMath::Max(AllMs - WebMs, 1.0), 100.0 * WorstShare));
		}
		TMap<FIntPoint, OsdsTrackTest::FTopIndex> Index;
		for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built) Index.Add(Pair.Key).Make(Pair.Value.Get(), Frame.TileSizeM);
		// The line round the track, in the home tile's metres, and its outward side; an oval's from its
		// frame (with the mapped line's offset), a road course's from its course (both sides: no outside).
		FOsdsTrackFrame TrackFrame;
		const bool bOval = OsdsTracks::MakeFrame(T, Home, Frame.TileSizeM, TrackFrame);
		TArray<FVector2d> Line, OutN;
		TArray<double> Mapped;
		if (bOval)
		{
			for (int32 k = 0; k + 1 < TrackFrame.Loop.Num(); ++k) { Line.Add(TrackFrame.Loop[k]); OutN.Add(TrackFrame.Out[k]); Mapped.Add(TrackFrame.MappedOut.IsValidIndex(k) ? TrackFrame.MappedOut[k] : 0.0); }
		}
		else
		{
			TArray<FVector2d> Raw;
			for (const FVector2d& LL : T.CourseLonLat) Raw.Add((OsdsGeo::LonLatToTile(LL.X, LL.Y) - FVector2d(Home.X, Home.Y)) * Frame.TileSizeM);
			for (int32 i = 0; i + 1 < Raw.Num(); ++i)
			{
				const double L = FVector2d::Distance(Raw[i], Raw[i + 1]);
				const FVector2d D = (Raw[i + 1] - Raw[i]).GetSafeNormal();
				for (double s = 0.0; s < L; s += 5.0) { Line.Add(Raw[i] + D * s); OutN.Add(FVector2d(D.Y, -D.X)); Mapped.Add(0.0); }
			}
		}
		const double Half = 0.5 * T.WidthM;
		auto TopAt = [&](const FVector2d& Home2, double& Z, int32& Layer, FIntPoint& OnTile)
		{
			// The highest surface of any built tile (a ribbon reaches a few metres past its Seam, and the
			// car meets both tiles' meshes); OnTile is the tile whose square holds the point.
			const FVector2d TileXY = FVector2d(Home.X, Home.Y) + Home2 / Frame.TileSizeM;
			OnTile = FIntPoint(FMath::FloorToInt(TileXY.X), FMath::FloorToInt(TileXY.Y));
			bool bAny = false;
			Z = TNumericLimits<double>::Lowest();
			for (int32 dy = -1; dy <= 1; ++dy) for (int32 dx = -1; dx <= 1; ++dx)
			{
				const FIntPoint Id = OnTile + FIntPoint(dx, dy);
				const OsdsTrackTest::FTopIndex* Idx = Index.Find(Id);
				double H = 0.0; int32 L = -1;
				if (Idx && Idx->Top(Home2 - FVector2d(Id - Home) * Frame.TileSizeM, H, L) && H > Z) { Z = H; Layer = L + 10 * (Id == OnTile ? 0 : 1); bAny = true; }
			}
			return bAny;
		};
		// The carriageways at a point (home tile metres), highest first: a step's report names the pieces that meet there.
		auto RibbonsAt = [&](const FVector2d& P)
		{
			struct FAt { double Z; FString Text; };
			TArray<FAt> At;
			for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built)
			{
				const FVector2d Q = P - FVector2d(Pair.Key - Home) * Frame.TileSizeM;
				const TArray<FOsdsRibbon>& Ribbons = Pair.Value->Roads.Ribbons;
				for (int32 r = 0; r < Ribbons.Num(); ++r)
				{
					const FOsdsRibbon& R = Ribbons[r];
					double Best = TNumericLimits<double>::Max(), Lateral = 0.0;
					int32 Near = INDEX_NONE;
					for (int32 i = 0; i < R.St.Num(); ++i)
					{
						const FVector2d D = Q - R.St[i].C;
						const double Ahead = FMath::Abs(FVector2d::DotProduct(D, R.St[i].T)), Side = FVector2d::DotProduct(D, R.St[i].R);
						if (Ahead > OsdsRoadSection::StationStepM || FMath::Abs(Side) > R.St[i].HalfW + 0.5 || Ahead >= Best) continue;
						Best = Ahead; Near = i; Lateral = Side;
					}
					if (Near == INDEX_NONE) continue;
					const double Z = R.St[Near].Height(FMath::Clamp(Lateral, -R.St[Near].HalfW, R.St[Near].HalfW));
					At.Add({ Z, FString::Printf(TEXT("%s#%d %s \"%s\"%s%s %.1f of %.1f m, %.3f m"), *OsdsTileName(Pair.Key), r, *R.Class, *R.Name,
						R.bPit ? TEXT(" pit") : TEXT(""), R.bYieldsToOval ? TEXT(" yields") : TEXT(""), Lateral, R.St[Near].HalfW, Z) });
				}
			}
			At.Sort([](const FAt& L, const FAt& R) { return L.Z > R.Z; });
			FString Text;
			for (const FAt& A : At) Text += (Text.IsEmpty() ? TEXT("") : TEXT("; ")) + A.Text;
			return Text;
		};
		int32 Sites = 0, Steps = 0, Holes = 0, Creases = 0;
		int32 StepsAsBefore = 0; // by the limits this test had before the paved-join rule, to compare with older runs
		double Worst = 0.0, WorstCrease = 0.0;
		FString WorstAt;
		FVector2d WorstP = FVector2d::ZeroVector;
		double Along = SiteEveryM;
		for (int32 k = 0; k < Line.Num(); ++k)
		{
			if (k > 0) Along += FVector2d::Distance(Line[k - 1], Line[k]);
			if (Along < SiteEveryM) continue;
			Along = 0.0;
			const double Lo = bOval ? Mapped[k] - Half - InfieldM : -Half + WallClearM;
			const double Hi = Mapped[k] + Half - WallClearM;
			TArray<double> Z;
			TArray<int32> Layer;
			TArray<FIntPoint> OnTile;
			bool bInside = true;
			for (double X = Lo; X <= Hi + 1e-6 && bInside; X += StepM)
			{
				double H = 0.0; int32 L = -1; FIntPoint Tl;
				const bool bHit = TopAt(Line[k] + OutN[k] * X, H, L, Tl);
				if (!Index.Contains(Tl)) { bInside = false; break; }
				if (!bHit) ++Holes;
				Z.Add(bHit ? H : TNumericLimits<double>::Lowest()); Layer.Add(L); OnTile.Add(Tl);
			}
			if (!bInside || Z.Num() < 8) continue;
			++Sites;
			FString Profile;
			bool bBad = false;
			for (int32 i = 2; i + 2 < Z.Num(); ++i)
			{
				if (Z[i - 2] < -1e8 || Z[i - 1] < -1e8 || Z[i] < -1e8 || Z[i + 1] < -1e8 || Z[i + 2] < -1e8) continue;
				const double D = Z[i] - Z[i - 1];
				const double Trend = 0.5 * ((Z[i - 1] - Z[i - 2]) + (Z[i + 2] - Z[i + 1]));
				const double Off = FMath::Abs(D - Trend);
				// A crease (the apron meeting the banking) changes the slope for good; a step comes back to it.
				const double SlopeIn = (Z[i - 1] - Z[i - 2]) / StepM, SlopeOut = (Z[i + 2] - Z[i + 1]) / StepM;
				const double Crease = FMath::Abs(FMath::RadiansToDegrees(FMath::Atan(SlopeOut) - FMath::Atan(SlopeIn)));
				if (Layer[i - 2] % 10 && Layer[i - 1] % 10 && Layer[i] % 10 && Layer[i + 1] % 10 && Layer[i + 2] % 10) WorstCrease = FMath::Max(WorstCrease, Crease);
				// A crease counts where paved pieces meet (the paved-join rule); open ground (layer 0) may fold.
				bool bPaved = true;
				for (int32 j = i - 2; j <= i + 2; ++j) bPaved &= Layer[j] % 10 != 0;
				if (bPaved && Crease > MaxCreaseDeg) { ++Creases; bBad = true; }
				// On the racing surface 2 cm; beside it (apron, pit lane, infield) a road's shoulder drop is built
				// on purpose (OsdsRoadSection::RuralShoulderDropM, 5 cm, and the seam clearance): 10 cm (estimate).
				const double X = Lo + i * StepM;
				// Between two paved pieces (a pit entry, a connector, the apron) the car drives the join: 2 cm there too.
				const bool bPavedJoin = Layer[i - 1] % 10 != 0 && Layer[i] % 10 != 0;
				const double Allowed = (!bOval || bPavedJoin || X >= Mapped[k] - Half + 1.5) ? MaxStepM : MaxApronStepM;
				const double AllowedBefore = (!bOval || X >= Mapped[k] - Half + 1.5) ? 0.02 : 0.10;
				if (Off > AllowedBefore && FMath::Abs(SlopeOut - SlopeIn) * StepM <= 0.5 * Off) ++StepsAsBefore;
				if (Off <= Allowed || FMath::Abs(SlopeOut - SlopeIn) * StepM > 0.5 * Off) continue;
				++Steps; bBad = true;
				if (Off > Worst)
				{
					Worst = Off;
					WorstP = Line[k] + OutN[k] * X;
					WorstAt = FString::Printf(TEXT("site %d (%.0f, %.0f) %.2f m out of the loop: %.3f m step, layers %d->%d, tiles %s->%s"), k, Line[k].X, Line[k].Y,
						Lo + i * StepM, D - Trend, Layer[i - 1], Layer[i], *OsdsTileName(OnTile[i - 1]), *OsdsTileName(OnTile[i]));
				}
			}
			if (bBad || !FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_ACROSS_DUMP")).IsEmpty())
			{
				for (int32 i = 0; i < Z.Num(); i += 2) Profile += FString::Printf(TEXT(" %.1f:%.2f/%d"), Lo + i * StepM, Z[i], Layer[i]);
				AddInfo(FString::Printf(TEXT("ACROSS PROFILE %s site %d:%s"), *T.Id, k, *Profile));
			}
		}
		// Spots a drive felt a bump at: a 40 x 40 m square round each, sampled every 0.25 m along both
		// axes, so a step along the lap shows as well as one across it. Every paved join there must meet
		// the 2 cm rule (no apron allowance: the car drove it). OSDS_STEP_SPOTS adds "id:lat,lon;...".
		// Bristol: a 7.5 cm step with 16 jolts in a visible race (2026-12-21), 36.514318, -82.256243.
		TArray<FVector2d> SpotLL;   // lon, lat
		{
			FString Spots = TEXT("bristol:36.514318,-82.256243;") + FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_STEP_SPOTS"));
			TArray<FString> Items;
			Spots.ParseIntoArray(Items, TEXT(";"));
			for (const FString& Item : Items)
			{
				FString SpotId, LatLon, LatS, LonS;
				if (!Item.Split(TEXT(":"), &SpotId, &LatLon) || SpotId != T.Id || !LatLon.Split(TEXT(","), &LatS, &LonS)) continue;
				SpotLL.Add(FVector2d(FCString::Atod(*LonS), FCString::Atod(*LatS)));
			}
		}
		int32 SpotSteps = 0;
		for (const FVector2d& LL : SpotLL)
		{
			const FVector2d C = (OsdsGeo::LonLatToTile(LL.X, LL.Y) - FVector2d(Home.X, Home.Y)) * Frame.TileSizeM;
			constexpr int32 N = 160;
			TArray<double> G;
			G.SetNumUninitialized(N * N);
			for (int32 j = 0; j < N; ++j) for (int32 i = 0; i < N; ++i)
			{
				double H = 0.0; int32 L = -1; FIntPoint Tl;
				// Paved samples on the venue side of the wall only (the wall's top and the stands are not joins).
				const FVector2d Q = C + FVector2d(i - N / 2, j - N / 2) * StepM;
				const bool bHit = TopAt(Q, H, L, Tl) && L % 10 != 0 && (!bOval || OsdsTracks::InFromBottomEdge(TrackFrame, Q) > -2.0 * Half + WallClearM);
				G[j * N + i] = bHit ? H : TNumericLimits<double>::Lowest();
			}
			double SpotWorst = 0.0;
			FString SpotAt;
			FVector2d SpotP = C;
			int32 Count = 0;
			for (int32 Axis = 0; Axis < 2; ++Axis) for (int32 a = 0; a < N; ++a) for (int32 b = 2; b + 2 < N; ++b)
			{
				auto ZAt = [&](int32 c) { return Axis == 0 ? G[a * N + c] : G[c * N + a]; };
				const double Z0 = ZAt(b - 2), Z1 = ZAt(b - 1), Z2 = ZAt(b), Z3 = ZAt(b + 1), Z4 = ZAt(b + 2);
				if (Z0 < -1e8 || Z1 < -1e8 || Z2 < -1e8 || Z3 < -1e8 || Z4 < -1e8) continue;
				const double Jump = (Z2 - Z1) - 0.5 * ((Z1 - Z0) + (Z4 - Z3));
				if (FMath::Abs(Jump) <= MaxStepM || FMath::Abs((Z4 - Z3) - (Z1 - Z0)) > 0.5 * FMath::Abs(Jump)) continue;
				++Count;
				if (FMath::Abs(Jump) > SpotWorst)
				{
					SpotWorst = FMath::Abs(Jump);
					const FVector2d At = C + (Axis == 0 ? FVector2d(b - N / 2, a - N / 2) : FVector2d(a - N / 2, b - N / 2)) * StepM;
					SpotP = At;
					double Lon = 0.0, Lat = 0.0;
					OsdsGeo::TileToLonLat(FVector2d(Home.X, Home.Y) + At / Frame.TileSizeM, Lon, Lat);
					SpotAt = FString::Printf(TEXT(" worst %.3f m at %.6f, %.6f (%s)"), Jump, Lat, Lon, Axis == 0 ? TEXT("east-west") : TEXT("north-south"));
				}
			}
			SpotSteps += Count;
			AddInfo(FString::Printf(TEXT("SPOT %s %.6f, %.6f: %d steps over %.0f cm in 40 m%s"), *T.Id, LL.Y, LL.X, Count, MaxStepM * 100.0, *SpotAt));
			if (Count > 0) AddInfo(FString::Printf(TEXT("SPOT %s worst step, carriageways there: %s"), *T.Id, *RibbonsAt(SpotP)));
		}
		// Counted apart: the ring's own steps compare with older runs, the spots and the streets are newer checks.
		const int32 RingSteps = Steps;
		if (RingSteps > 0) AddInfo(FString::Printf(TEXT("ACROSS %s worst step, carriageways there: %s"), *T.Id, *RibbonsAt(WorstP)));
		Steps += SpotSteps;
		// Inside the venue the track surface owns the ground: no street, service or access ribbon on an
		// oval's racing surface (the Owner's screenshot: a dark street draped over the banking).
		int32 Draped = 0;
		FString DrapedAt;
		if (bOval)
		{
			for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built)
			{
				const FVector2d Shift = FVector2d(Pair.Key - Home) * Frame.TileSizeM;
				if (Pair.Value->Roads.bOneGround)
				{
					// The web cuts a street at the lap's edge, so its ribbon runs on under the lap: what counts is the finished
					// mesh. A race track's own faces have vertex alpha 0.5 or 0.25, a street's 0.85 or 1 (OsdsTileBuilder).
					// The lap that is drawn can end 0.8 m up from the curated edge (Daytona), and a street fills that: 1.5 m (estimate).
					const FOsdsMeshData& M = Pair.Value->Layer(EOsdsTileLayer::Asphalt);
					double DrapedM2 = 0.0;
					int32 Faces = 0;
					FString First;
					for (int32 i = 0; i + 2 < M.Indices.Num(); i += 3)
					{
						const int32 V0 = M.Indices[i], V1 = M.Indices[i + 1], V2 = M.Indices[i + 2];
						if (FMath::Min3(M.Colors[V0].A, M.Colors[V1].A, M.Colors[V2].A) < 0.7f) continue;
						const FVector A = M.Positions[V0] / 100.0, B = M.Positions[V1] / 100.0, C = M.Positions[V2] / 100.0;
						const double M2 = 0.5 * ((C.X - A.X) * (B.Y - A.Y) - (C.Y - A.Y) * (B.X - A.X)); // over 0: it looks up
						if (M2 < 1e-4) continue;
						const FVector2d P((A.X + B.X + C.X) / 3.0, (A.Y + B.Y + C.Y) / 3.0);
						if (FMath::Min(P.X, P.Y) < 0.0 || FMath::Max(P.X, P.Y) > Frame.TileSizeM) continue;
						const double In = OsdsTracks::InFromBottomEdge(TrackFrame, P + Shift);
						if (In >= -1.5 || In <= -2.0 * Half + 0.5) continue;
						bool bDeck = false; // a bridge over the track keeps its deck
						for (const FOsdsRibbon& R : Pair.Value->Roads.Ribbons)
						{
							for (const FOsdsRibbonStation& St : R.St) if (St.bBridge && FVector2d::Distance(St.C, P) < St.HalfW + 4.0) { bDeck = true; break; }
							if (bDeck) break;
						}
						if (bDeck) continue;
						if (Faces++ == 0) First = FString::Printf(TEXT(", first: %.1f m up the surface at %.1f, %.1f m in %s"), -In, P.X, P.Y, *OsdsTileName(Pair.Key));
						DrapedM2 += M2;
					}
					if (DrapedM2 <= 0.05) continue; // slivers of the cuts (estimate)
					if (Draped == 0) DrapedAt = First;
					Draped += Faces;
					continue;
				}
				for (const FOsdsRibbon& R : Pair.Value->Roads.Ribbons)
				{
					if (R.bTrack) continue;
					for (const FOsdsRibbonStation& St : R.St)
					{
						if (St.bBridge) continue;
						const double In = OsdsTracks::InFromBottomEdge(TrackFrame, St.C + Shift);
						if (In >= -0.5 || In <= -2.0 * Half + 0.5) continue;
						if (Draped++ == 0) DrapedAt = FString::Printf(TEXT(", first: a %s \"%s\" %.1f m up the surface in %s"), *R.Class, *R.Name, -In, *OsdsTileName(Pair.Key));
					}
				}
			}
			AddInfo(FString::Printf(TEXT("VENUE %s: %d street stations (with the Seam Web's tracks: faces) on the racing surface%s"), *T.Id, Draped, *DrapedAt));
		}
		Steps += Draped;
		const FString Line2 = FString::Printf(TEXT("ACROSS %s: %d sites, %d steps over %.0f cm, %d holes, %d creases over %.0f deg (sharpest %.1f)%s%s"), *T.Id, Sites, Steps, MaxStepM * 100.0, Holes,
			Creases, MaxCreaseDeg, WorstCrease, Steps ? TEXT(", worst step ") : TEXT(""), *WorstAt);
		AddInfo(Line2);
		AddInfo(FString::Printf(TEXT("ACROSS %s steps: %d round the lap (%d by the limits before 4.3), %d at drive spots, %d street stations on the racing surface"),
			*T.Id, RingSteps, StepsAsBefore, SpotSteps, Draped));
		TestTrue(Line2 + TEXT(": sites checked"), Sites > 0);
		TestEqual(Line2, Steps + Holes + Creases, 0);
	}
	return true;
}

IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST(FOsdsTrackBuiltBankTest, FOsdsMapHelperTestBase, "OSDS.Network.Tracks.BuiltBank", OsdsTrackTest::Flags)
bool FOsdsTrackBuiltBankTest::RunTest(const FString&)
{
	// The cross-slope the game builds at the lidar survey's sites (scripts/tracks/bank_survey.py writes
	// Saved/BankSurvey/<id>.csv): the top of the driven layers at -4..+4 m across the line, fitted as the
	// survey fits the ground. Prints one BUILT BANK line per site for scripts/tracks/bank_compare.py.
	// Builds every tile of the course: OSDS_ALL_TRACKS picks the tracks (default bristol).
	const FOsdsAtlasConfig Config = FOsdsAtlasConfig::ResolveDefault();
	FString Pick = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_ALL_TRACKS"));
	if (Pick.IsEmpty()) Pick = TEXT("bristol");
	TArray<FString> Picked;
	Pick.ParseIntoArray(Picked, TEXT(","));
	for (const FOsdsTrack& T : OsdsTracks::All())
	{
		if (Pick != TEXT("1") && !Picked.Contains(T.Id)) continue;
		FString Csv;
		if (!FFileHelper::LoadFileToString(Csv, *FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("Saved"), TEXT("BankSurvey"), T.Id + TEXT(".csv")))) { AddInfo(T.Id + TEXT(": no survey")); continue; }
		TArray<FString> Lines;
		Csv.ParseIntoArrayLines(Lines);
		TArray<FVector2d> SiteLL;   // lon, lat
		TArray<double> SiteS;
		for (int32 i = 1; i < Lines.Num(); ++i)
		{
			TArray<FString> F;
			Lines[i].ParseIntoArray(F, TEXT(","), false);
			if (F.Num() < 3) continue;
			SiteS.Add(FCString::Atod(*F[0])); SiteLL.Add(FVector2d(FCString::Atod(*F[2]), FCString::Atod(*F[1])));
		}
		if (SiteLL.Num() < 3) continue;
		const FOsdsWorldFrame Frame = FOsdsWorldFrame::ForPlace(T.StartLon, T.StartLat);
		TSet<FIntPoint> Need;
		for (const FVector2d& LL : SiteLL) { const FVector2d Tf = OsdsGeo::LonLatToTile(LL.X, LL.Y); Need.Add(FIntPoint(FMath::FloorToInt(Tf.X), FMath::FloorToInt(Tf.Y))); }
		TSet<FIntPoint> WithRing = Need;
		for (const FIntPoint& Id : Need) for (int32 dy = -1; dy <= 1; ++dy) for (int32 dx = -1; dx <= 1; ++dx) WithRing.Add(Id + FIntPoint(dx, dy));
		TArray<FIntPoint> Order = WithRing.Array();
		Order.Sort([](const FIntPoint& A, const FIntPoint& B) { return A.Y != B.Y ? A.Y < B.Y : A.X < B.X; });
		TMap<FIntPoint, TSharedRef<FOsdsTileBuild>> Built;
		for (const FIntPoint& Id : Order)
		{
			FOsdsAtlasRequest Request;
			Request.Command = TEXT("tile");
			Request.Args = { FString::FromInt(Id.X), FString::FromInt(Id.Y), TEXT("--without-lane-counts") };
			Request.TimeoutSeconds = 120.0;
			const FOsdsAtlasResult Result = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
			FOsdsTileData Data;
			FString Error;
			if (!Result.IsOk() || Result.Json->Type != EJson::Object || !OsdsTileData::ParseObject(Result.Json->AsObject(), Data, Error)) continue;
			const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(Id, Frame.TileSizeM, [&Built](const FIntPoint& P) -> const FOsdsTileBuild*
			{
				const TSharedRef<FOsdsTileBuild>* Found = Built.Find(P);
				return Found ? &Found->Get() : nullptr;
			});
			Built.Add(Id, OsdsTileBuilder::Build(Data, Frame.TileSizeM, Contracts));
		}
		TMap<FIntPoint, OsdsTrackTest::FTopIndex> Index;
		for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built) Index.Add(Pair.Key).Make(Pair.Value.Get(), Frame.TileSizeM);
		const double Side = Frame.TileSizeM;
		auto TileM = [&](const FVector2d& LL) { return OsdsGeo::LonLatToTile(LL.X, LL.Y) * Side; }; // global tile-metres
		auto TopAt = [&](const FVector2d& G, double& Z)
		{
			const FIntPoint OnTile(FMath::FloorToInt(G.X / Side), FMath::FloorToInt(G.Y / Side));
			bool bAny = false;
			Z = TNumericLimits<double>::Lowest();
			for (int32 dy = -1; dy <= 1; ++dy) for (int32 dx = -1; dx <= 1; ++dx)
			{
				const FIntPoint Id = OnTile + FIntPoint(dx, dy);
				const OsdsTrackTest::FTopIndex* Idx = Index.Find(Id);
				double H = 0.0; int32 L = -1;
				if (Idx && Idx->Top(G - FVector2d(Id) * Side, H, L) && H > Z) { Z = H; bAny = true; }
			}
			return bAny;
		};
		int32 Printed = 0;
		for (int32 i = 0; i < SiteLL.Num(); ++i)
		{
			const FVector2d P = TileM(SiteLL[i]);
			const FVector2d A = TileM(SiteLL[FMath::Max(i - 1, 0)]), B = TileM(SiteLL[FMath::Min(i + 1, SiteLL.Num() - 1)]);
			const FVector2d D = (B - A).GetSafeNormal();
			// Tile frame: +X east, +Y south; the right of the direction (D.X, D.Y) there is (-D.Y, D.X).
			const FVector2d Right(-D.Y, D.X);
			double Sxz = 0.0, Sxx = 0.0, Sz = 0.0;
			int32 Got = 0;
			for (int32 o = -4; o <= 4; ++o)
			{
				double Z = 0.0;
				if (!TopAt(P + Right * o, Z)) break;
				Sxz += o * Z; Sxx += o * o; Sz += Z; ++Got;
			}
			if (Got != 9) continue;
			AddInfo(FString::Printf(TEXT("BUILT BANK %s %.1f %.7f %.7f %.2f"), *T.Id, SiteS[i], SiteLL[i].Y, SiteLL[i].X, FMath::RadiansToDegrees(FMath::Atan(Sxz / Sxx))));
			++Printed;
		}
		AddInfo(FString::Printf(TEXT("BUILT BANK DONE %s: %d of %d sites, %d tiles"), *T.Id, Printed, SiteLL.Num(), Built.Num()));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackHeldGroundTest, "OSDS.World.Tracks.HeldGround", OsdsTrackTest::Flags)
bool FOsdsTrackHeldGroundTest::RunTest(const FString& Parameters)
{
	// Every track: once its start is ready, a car doing 320 km/h for two laps always has its tile and the one
	// 100 m on under it, with two load slots and 8 s loads (the Owner ran off the ground at Daytona, 2026-12-15).
	int32 Tested = 0, Most = 0;
	FString MostId;
	OsdsTracks::ForEachRaceTrack([&](const FOsdsTrack& T)
	{
		if (!T.IsRaceway() || T.CourseLonLat.Num() < 3) return;
		const TSet<FIntPoint> Course = OsdsTracks::CourseTiles(T);
		if (Course.Num() > Most) { Most = Course.Num(); MostId = T.Id; }
		FOsdsTileManager M;
		M.Reset();
		M.SetHeld(Course);
		const double TileM = OsdsGeo::TileSizeMetres(T.StartLat);
		TArray<FVector2d> Line;
		for (const FVector2d& C : T.CourseLonLat) Line.Add(OsdsGeo::LonLatToTile(C.X, C.Y) * TileM);
		Line.Add(FVector2d(Line[0]));
		double Lap = 0.0;
		for (int32 i = 0; i + 1 < Line.Num(); ++i) Lap += FVector2d::Distance(Line[i], Line[i + 1]);
		auto At = [&](double S)
		{
			S = FMath::Fmod(S, Lap);
			for (int32 i = 0; i + 1 < Line.Num(); ++i)
			{
				const double L = FVector2d::Distance(Line[i], Line[i + 1]);
				if (S <= L) return FMath::Lerp(Line[i], Line[i + 1], L > 0.0 ? S / L : 0.0);
				S -= L;
			}
			return Line.Last();
		};
		TArray<TPair<double, FOsdsTileJobTicket>> Jobs;
		double S = 0.0;
		bool bGo = false;
		int32 Holes = 0;
		for (double Time = 0.0; Time < 900.0 && S < 2.0 * Lap; Time += 0.25)
		{
			const FVector2d P = At(S);
			M.SetFocus(P / TileM, (bGo ? At(S + 88.9 * 0.5) * 2.0 - P : P) / TileM);
			M.TakeEvictions();
			for (const FOsdsTileJobTicket& Tk : M.TakeRequests(Time)) Jobs.Add(TPair<double, FOsdsTileJobTicket>(Time + 8.0, Tk));
			for (int32 j = Jobs.Num() - 1; j >= 0; --j)
			{
				if (Jobs[j].Key > Time) continue;
				M.Complete(Jobs[j].Value, true, Time);
				Jobs.RemoveAt(j);
			}
			auto Stands = [&](const FVector2d& Q) { return M.IsResident(FIntPoint(FMath::FloorToInt(Q.X / TileM), FMath::FloorToInt(Q.Y / TileM))); };
			if (!bGo)
			{
				bGo = true;
				for (const FIntPoint& C : Course) bGo &= M.IsResident(C);
				continue;
			}
			Holes += Stands(P) && Stands(At(S + 100.0)) ? 0 : 1;
			S += 88.9 * 0.25;
		}
		if (!bGo || Holes > 0) AddError(FString::Printf(TEXT("%s: %s, %d moments with no ground"), *T.Id, bGo ? TEXT("started") : TEXT("never ready"), Holes));
		++Tested;
	});
	AddInfo(FString::Printf(TEXT("%d tracks; the longest course holds %d tiles (%s)"), Tested, Most, *MostId));
	TestTrue(TEXT("tracks tested"), Tested >= 30);
	TestTrue(TEXT("no course holds more than 24 tiles"), Most <= 24);

	// Leaving the track lets its tiles go.
	FOsdsTileManager M;
	M.Reset();
	M.SetHeld({ FIntPoint(10, 10), FIntPoint(11, 10) });
	M.SetFocus(FVector2d(10.5, 10.5), FVector2d(10.5, 10.5));
	TestEqual(TEXT("held at the track"), M.GetHeld().Num(), 2);
	M.SetFocus(FVector2d(30.5, 10.5), FVector2d(30.5, 10.5));
	TestEqual(TEXT("let go far from it"), M.GetHeld().Num(), 0);
	return true;
}

/** The owner's rule (2026-12-22): a track is called by its city and state everywhere; its old names only find it. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackCityNamesTest, "OSDS.World.Tracks.CityAndStateNames", OsdsTrackTest::Flags)
bool FOsdsTrackCityNamesTest::RunTest(const FString& Parameters)
{
	const TArray<FOsdsTrack>& All = OsdsTracks::All();
	TestEqual(TEXT("the curated tracks"), All.Num(), 36);
	// The data has hashes of the old names, not the names: the hash of a made-up name, in Python (curate.py, name_hash) and here.
	TestEqual(TEXT("FNV-1a's published value for 'a'"), OsdsTracks::NameHash(TEXT("a")), 0xaf63dc4c8601ec8cull);
	TestEqual(TEXT("words alone count"), OsdsTracks::NameHash(TEXT("Otto's  Speed-Way, 2")), OsdsTracks::NameHash(TEXT("otto s speed way 2")));

	// No old name, and no word of one, in anything shown. The town of Speedway, Indiana is a real place.
	auto Clean = [this](const FString& Id, const FString& Text)
	{
		if (OsdsTracks::Named(Text)) AddError(FString::Printf(TEXT("%s: '%s' shows an old name"), *Id, *Text));
		const FString Rest = Text.Replace(TEXT("Speedway, Indiana"), TEXT("Indiana"));
		for (const TCHAR* Word : { TEXT("Speedway"), TEXT("Raceway"), TEXT("International"), TEXT("Motor"), TEXT("Circuit"), TEXT("Roval"), TEXT("Park") })
		{
			if (Rest.Contains(Word)) AddError(FString::Printf(TEXT("%s: '%s' shows %s"), *Id, *Text, Word));
		}
	};
	TSet<FString> Names, Titles;
	for (const FOsdsTrack& T : All)
	{
		bool bNameTwice = false, bTitleTwice = false;
		const FOsdsPlace Place = OsdsTracks::ToPlace(T);
		Names.Add(T.Name, &bNameTwice);
		Titles.Add(Place.Title, &bTitleTwice);
		TestFalse(FString::Printf(TEXT("%s: '%s' is its name alone"), *T.Id, *T.Name), bNameTwice || bTitleTwice);
		const bool bShared = All.ContainsByPredicate([&T](const FOsdsTrack& Other) { return Other.Id != T.Id && Other.Place == T.Place; });
		TestEqual(FString::Printf(TEXT("%s: the city and state"), *T.Id), T.Name,
			bShared ? T.Place + (T.Kind == EOsdsTrackKind::Oval ? TEXT(" (oval)") : TEXT(" (road course)")) : T.Place);
		TestEqual(FString::Printf(TEXT("%s: its place knows the track"), *T.Id), Place.TrackId, T.Id);
		Clean(T.Id, T.Name);
		Clean(T.Id, Place.Title);
		Clean(T.Id, OsdsTracks::Detail(T));

		// Every old name finds it first, in the search box too, and the map's use of the name shows the city.
		TestTrue(FString::Printf(TEXT("%s: has an old name"), *T.Id), T.OldNames.Num() > 0);
		for (const uint64 Hash : T.OldNames) TestEqual(FString::Printf(TEXT("%s: an old name is one track's"), *T.Id), All.FilterByPredicate([Hash](const FOsdsTrack& X) { return X.OldNames.Contains(Hash); }).Num(), 1);
	}
	const TPair<const TCHAR*, const TCHAR*> Known[] = { { TEXT("Bristol Motor Speedway"), TEXT("bristol") }, { TEXT("Pocono Raceway"), TEXT("longpond") },
		{ TEXT("Indianapolis Motor Speedway"), TEXT("indianapolis") }, { TEXT("World Wide Technology Raceway"), TEXT("madison") } };
	for (const TPair<const TCHAR*, const TCHAR*>& Pair : Known)
	{
		const FString Old = Pair.Key;
		const FOsdsTrack* Track = OsdsTracks::Find(Pair.Value);
		if (!TestNotNull(Pair.Value, Track)) continue;
		const FOsdsTrack& T = *Track;
		const TArray<const FOsdsTrack*> Hits = OsdsTracks::Search(Old.ToLower());
		TestTrue(FString::Printf(TEXT("'%s' finds %s"), *Old, *T.Id), Hits.Num() > 0 && Hits[0]->Id == T.Id);
		const OsdsPlaces::FQueryAnswer Answer = OsdsPlaces::ParseQuery(Old);
		TestTrue(FString::Printf(TEXT("'%s' in the search box"), *Old), Answer.Places.Num() > 0 && Answer.Places[0].TrackId == T.Id && Answer.bTracksFirst);
		for (const FOsdsPlace& P : Answer.Places) Clean(P.TrackId, P.Title);
		TestEqual(FString::Printf(TEXT("'%s' on the map"), *Old), OsdsTracks::Shown(Old), T.Place);
		TestEqual(FString::Printf(TEXT("'%s' in a text"), *Old), OsdsTracks::WithCity(TEXT("The ") + Old + TEXT(" shop")), TEXT("The ") + T.Place + TEXT(" shop"));
		TestEqual(FString::Printf(TEXT("'%s' in an older save"), *Old), OsdsTracks::ShownTitle(Old + TEXT(" · ") + T.Place), T.Name);
	}
	// An id of 4.5 in a save, a command line or a script gives the track of today; every other id stays itself.
	const TPair<const TCHAR*, const TCHAR*> Ids[] = { { TEXT("cota"), TEXT("austin") }, { TEXT("vir"), TEXT("alton") }, { TEXT("pocono"), TEXT("longpond") }, { TEXT("gateway"), TEXT("madison") } };
	for (const TPair<const TCHAR*, const TCHAR*>& Pair : Ids)
	{
		TestEqual(FString::Printf(TEXT("the old id %s"), Pair.Key), OsdsTracks::IdNow(Pair.Key), FString(Pair.Value));
		const FOsdsTrack* Track = OsdsTracks::Find(Pair.Key);
		TestTrue(FString::Printf(TEXT("%s is found"), Pair.Key), Track && Track->Id == Pair.Value);
	}
	for (const TCHAR* Same : { TEXT("bristol"), TEXT("osm79367315"), TEXT("a-road"), TEXT("") }) TestEqual(TEXT("an id that has not changed"), OsdsTracks::IdNow(Same), FString(Same));
	const TArray<const FOsdsTrack*> Talladega = OsdsTracks::Search(TEXT("Talladega"));
	TestTrue(TEXT("Talladega"), Talladega.Num() == 1 && Talladega[0]->Name == TEXT("Lincoln, Alabama"));
	TestEqual(TEXT("Charlotte finds both"), OsdsTracks::Search(TEXT("Charlotte")).Num(), 2);
	TestEqual(TEXT("an ordinary place finds none"), OsdsTracks::Search(TEXT("Main Street, Bangor")).Num(), 0);
	// Names of their own stay: a town, a street, a small track of the map.
	for (const TCHAR* Own : { TEXT("Speedway"), TEXT("Talladega"), TEXT("Pit Road"), TEXT("Pocono Raceway Drive"), TEXT("Talladega Grand Prix Raceway"), TEXT("") })
	{
		TestEqual(FString::Printf(TEXT("'%s' stays"), Own), OsdsTracks::Shown(Own), FString(Own));
	}
	// The map helper's answer for a venue becomes the track, once.
	TArray<TSharedPtr<FJsonValue>> Rows;
	for (int32 i = 0; i < 2; ++i)
	{
		const TSharedRef<FJsonObject> Row = MakeShared<FJsonObject>();
		Row->SetStringField(TEXT("title"), TEXT("Bristol Motor Speedway, Bristol, Sullivan, Tennessee"));
		Row->SetNumberField(TEXT("lon"), -82.257);
		Row->SetNumberField(TEXT("lat"), 36.5157);
		Rows.Add(MakeShared<FJsonValueObject>(Row));
	}
	const TArray<FOsdsPlace> Found = OsdsPlaces::ParseSearchResults(MakeShared<FJsonValueArray>(Rows));
	TestTrue(TEXT("a venue in the helper's answer"), Found.Num() == 1 && Found[0].TrackId == TEXT("bristol") && Found[0].Title == TEXT("Bristol, Tennessee · Oval"));
	// A place of its own at the venue stays that place, without the old name; "St." after a comma is a town, not a street.
	const auto FromHelper = [](const TCHAR* Title)
	{
		const TSharedRef<FJsonObject> Row = MakeShared<FJsonObject>();
		Row->SetStringField(TEXT("title"), Title);
		Row->SetNumberField(TEXT("lon"), -86.23);
		Row->SetNumberField(TEXT("lat"), 39.79);
		return OsdsPlaces::ParseSearchResults(MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{ MakeShared<FJsonValueObject>(Row) }));
	};
	const TArray<FOsdsPlace> Museum = FromHelper(TEXT("Indianapolis Motor Speedway Museum, Marion, Indiana"));
	TestTrue(TEXT("a museum is not the track"), Museum.Num() == 1 && Museum[0].TrackId.IsEmpty() && Museum[0].Title == TEXT("Speedway, Indiana Museum, Marion, Indiana"));
	const TArray<FOsdsPlace> Gateway = FromHelper(TEXT("World Wide Technology Raceway, St. Clair, Illinois"));
	TestTrue(TEXT("a town after the comma"), Gateway.Num() == 1 && Gateway[0].TrackId == TEXT("madison"));

	// A city's name asks for the city: the helper's answers come first, then the track. An old name asks for the track.
	const TArray<FOsdsPlace> City = { FOsdsPlace::Make(-86.78, 36.16, TEXT("The city")) };
	for (const TCHAR* Typed : { TEXT("Nashville"), TEXT("Las Vegas, Nevada"), TEXT("Phoenix"), TEXT("Austin, Texas") })
	{
		const TArray<FOsdsPlace> List = OsdsPlaces::JoinResults(OsdsPlaces::ParseQuery(Typed), City);
		TestTrue(FString::Printf(TEXT("'%s': the city, then the track"), Typed), List.Num() == 2 && List[0].TrackId.IsEmpty() && !List[1].TrackId.IsEmpty());
	}
	const TArray<FOsdsPlace> Old = OsdsPlaces::JoinResults(OsdsPlaces::ParseQuery(TEXT("Talladega")), City);
	TestTrue(TEXT("Talladega: the track, then the town"), Old.Num() == 2 && Old[0].TrackId == TEXT("talladega"));
	TestEqual(TEXT("a track is listed once"), OsdsPlaces::JoinResults(OsdsPlaces::ParseQuery(TEXT("Bristol")), Found).Num(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMappedTrackDataTest, "OSDS.World.Tracks.MappedData", OsdsTrackTest::Flags)
bool FOsdsMappedTrackDataTest::RunTest(const FString& Parameters)
{
	// Every race track the map has beyond the curated list: what a lap gate, a start box and the beacon need.
	const TArray<FOsdsTrack>& Mapped = OsdsTracks::Mapped();
	if (!FPaths::FileExists(OsdsTracks::MappedDataPath()))
	{
		AddWarning(TEXT("data/tracks/raceways.json is not there: no mapped race tracks"));
		return true;
	}
	TestTrue(TEXT("the map has race tracks beyond the curated ones"), Mapped.Num() > 0);
	TSet<FString> Ids;
	int32 Bad = 0;
	for (const FOsdsTrack& T : Mapped)
	{
		bool bTwice = false;
		Ids.Add(T.Id, &bTwice);
		const bool bOk = T.bMapped && !bTwice && T.IsRaceway() && T.bHasBearing && T.CourseLonLat.Num() >= 8 && T.WidthM >= 6.0
			&& !T.bBanked && FMath::Abs(T.StartLat) <= 90.0 && T.MappedMi * 1609.344 >= 400.0
			&& !OsdsTracks::All().ContainsByPredicate([&T](const FOsdsTrack& C) { return C.Id == T.Id; });
		if (!bOk && ++Bad <= 5) AddError(FString::Printf(TEXT("mapped track %s (%s): incomplete"), *T.Id, *T.Name));
	}
	TestEqual(TEXT("every mapped track complete"), Bad, 0);
	TestNotNull(TEXT("found by id"), Mapped.Num() > 0 ? OsdsTracks::Find(Mapped[0].Id) : OsdsTracks::Find(TEXT("daytona")));
	return true;
}

#endif
