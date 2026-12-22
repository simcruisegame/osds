// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsMapLabels.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTracks.h"

namespace OsdsMapLabelsTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	constexpr double SideM = 600.0;

	/** The helper's tile document for a small town: five named streets, I-95 and US 1 with route numbers, three places. */
	FString TownJson()
	{
		auto Road = [](const TCHAR* Class, const TCHAR* Name, const TCHAR* Ref, const TCHAR* Points, double Width)
		{
			// [class, oneway, name, points, width, surface, bridge, ref]
			return FString::Printf(TEXT("[\"%s\",0,\"%s\",%s,%.1f,\"\",\"\",\"%s\"]"), Class, Name, Points, Width, Ref);
		};
		TArray<FString> Rows = {
			Road(TEXT("minor"), TEXT("Washington Street"), TEXT(""), TEXT("[[0.02,0.30],[0.98,0.30]]"), 8.0),
			Road(TEXT("minor"), TEXT("Lincoln Avenue"), TEXT(""), TEXT("[[0.02,0.46],[0.98,0.46]]"), 8.0),
			Road(TEXT("minor"), TEXT("Maple Drive"), TEXT(""), TEXT("[[0.02,0.62],[0.98,0.62]]"), 8.0),
			Road(TEXT("minor"), TEXT("North First Street"), TEXT(""), TEXT("[[0.30,0.02],[0.30,0.98]]"), 8.0),
			Road(TEXT("minor"), TEXT("Second Street"), TEXT(""), TEXT("[[0.70,0.02],[0.70,0.98]]"), 8.0),
			Road(TEXT("motorway"), TEXT(""), TEXT("I-95"), TEXT("[[0.02,0.80],[0.50,0.78],[0.98,0.80]]"), 14.0),
			Road(TEXT("primary"), TEXT("Ocean Parkway"), TEXT("US 1"), TEXT("[[0.02,0.12],[0.98,0.14]]"), 12.0) };
		return FString::Printf(TEXT("{\"id\":[1,2],\"grid\":2,\"h\":[0,0,0,0,0,0,0,0,0],\"roads\":[%s],")
			TEXT("\"places\":[[[0.5,0.54],\"Springfield\",\"town\",4],[[0.2,0.2],\"Old Mill\",\"neighbourhood\",12],[[0.8,0.9],\"Harbor Point\",\"suburb\",11],[[2.0,2.0],\"Out Of Tile\",\"town\",4]]}"),
			*FString::Join(Rows, TEXT(",")));
	}

	/** A font of 9 px a letter: the layout needs sizes, not glyphs. */
	FVector2D Measure(const FString& Text, OsdsMapLabels::EKind Kind)
	{
		const double Pad = Kind == OsdsMapLabels::EKind::Route ? 16.0 : 10.0;
		return FVector2D(Text.Len() * (Kind == OsdsMapLabels::EKind::Place ? 11.0 : 9.0) + Pad, Kind == OsdsMapLabels::EKind::Place ? 26.0 : 22.0);
	}

	OsdsMapLabels::FView ViewAt(const FVector2D& CarM, double YawDeg, int32 Zoom)
	{
		static const double PxPerM[] = { 1.2, 0.75, 0.45, 0.26, 0.14 };
		OsdsMapLabels::FView V;
		V.CarM = CarM;
		const double Yaw = FMath::DegreesToRadians(YawDeg);
		V.Forward = FVector2D(FMath::Cos(Yaw), FMath::Sin(Yaw));
		V.Right = FVector2D(-V.Forward.Y, V.Forward.X);
		V.Centre = FVector2D(200.0, 200.0);
		V.Radius = 160.0;
		V.CarAt = V.Centre + FVector2D(0.0, V.Radius * 0.22);
		V.PxPerM = PxPerM[Zoom];
		V.CarKeepClearPx = 24.0;
		return V;
	}
}

// The helper's road rows carry the route number (index 7) and its `places`; both reach the ribbons and the build.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMapLabelsParseTest, "OSDS.Gameplay.MapLabels.FromHelper", OsdsMapLabelsTest::Flags)
bool FOsdsMapLabelsParseTest::RunTest(const FString& Parameters)
{
	FOsdsTileData Data;
	FString Error;
	if (!TestTrue(*FString::Printf(TEXT("the tile parses (%s)"), *Error), OsdsTileData::Parse(OsdsMapLabelsTest::TownJson(), Data, Error))) return false;
	TestEqual(TEXT("seven roads"), Data.Roads.Num(), 7);
	TestEqual(TEXT("the motorway's route number"), Data.Roads[5].Ref, FString(TEXT("I-95")));
	TestEqual(TEXT("a street has none"), Data.Roads[0].Ref, FString());
	TestEqual(TEXT("a street's name"), Data.Roads[0].Name, FString(TEXT("Washington Street")));
	TestEqual(TEXT("the places"), Data.Places.Num(), 4);
	TestEqual(TEXT("a place's name"), Data.Places[0].Name, FString(TEXT("Springfield")));
	TestEqual(TEXT("a place's class"), Data.Places[0].Class, FString(TEXT("town")));

	// An old tile document (bundled data/tiles) has neither: it still parses, with no refs and no places.
	FOsdsTileData Old;
	TestTrue(TEXT("a tile without places or refs parses"), OsdsTileData::Parse(TEXT("{\"id\":[1,2],\"grid\":1,\"h\":[0,1,2,3],\"roads\":[[\"minor\",0,\"Elm Street\",[[0.1,0.5],[0.9,0.5]],8]]}"), Old, Error));
	TestEqual(TEXT("no ref"), Old.Roads[0].Ref, FString());
	TestEqual(TEXT("no places"), Old.Places.Num(), 0);

	FOsdsTileBuild Build;
	Build.TileSizeM = OsdsMapLabelsTest::SideM;
	Build.Roads.Build(Data, OsdsMapLabelsTest::SideM);
	Build.MapPlaces = Data.Places;
	bool bMotorwayRef = false, bUs1 = false;
	for (const FOsdsRibbon& Ribbon : Build.Roads.Ribbons)
	{
		bMotorwayRef |= Ribbon.Ref == TEXT("I-95") && Ribbon.Name.IsEmpty();
		bUs1 |= Ribbon.Ref == TEXT("US 1") && Ribbon.Name == TEXT("Ocean Parkway");
	}
	TestTrue(TEXT("a ribbon carries I-95"), bMotorwayRef);
	TestTrue(TEXT("a ribbon carries its name and US 1"), bUs1);

	TArray<OsdsMapLabels::FCandidate> Candidates;
	OsdsMapLabels::BuildTileCandidates(Build, FIntPoint(1, 2), Candidates);
	int32 Streets = 0, Routes = 0, Places = 0;
	for (const OsdsMapLabels::FCandidate& C : Candidates)
	{
		Streets += C.Kind == OsdsMapLabels::EKind::Street;
		Routes += C.Kind == OsdsMapLabels::EKind::Route;
		Places += C.Kind == OsdsMapLabels::EKind::Place;
	}
	TestTrue(TEXT("street anchors"), Streets >= 5);
	TestTrue(TEXT("route anchors"), Routes >= 2);
	TestEqual(TEXT("three places are inside the tile"), Places, 3);

	// A service road with a track's own name is labelled with the city and state.
	for (FOsdsRibbon& Ribbon : Build.Roads.Ribbons)
	{
		if (Ribbon.Name == TEXT("Washington Street")) Ribbon.Name = TEXT("Bristol Motor Speedway");
	}
	Candidates.Reset();
	OsdsMapLabels::BuildTileCandidates(Build, FIntPoint(1, 2), Candidates);
	TestTrue(TEXT("the city and state on a road"), Candidates.ContainsByPredicate([](const OsdsMapLabels::FCandidate& C) { return C.Text == TEXT("Bristol, Tennessee"); }));
	TestFalse(TEXT("no old track name on a road"), Candidates.ContainsByPredicate([](const OsdsMapLabels::FCandidate& C) { return C.Text.Contains(TEXT("Speedway")); }));
	return true;
}

// The labels placed on the map: they come through at every zoom step and heading, never touch, never leave the disc, never read upside down.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMapLabelsLayoutTest, "OSDS.Gameplay.MapLabels.Layout", OsdsMapLabelsTest::Flags)
bool FOsdsMapLabelsLayoutTest::RunTest(const FString& Parameters)
{
	using namespace OsdsMapLabels;
	FOsdsTileData Data;
	FString Error;
	if (!TestTrue(TEXT("the tile parses"), OsdsTileData::Parse(OsdsMapLabelsTest::TownJson(), Data, Error))) return false;
	FOsdsTileBuild Build;
	Build.TileSizeM = OsdsMapLabelsTest::SideM;
	Build.Roads.Build(Data, OsdsMapLabelsTest::SideM);
	Build.MapPlaces = Data.Places;
	TArray<FCandidate> Candidates;
	BuildTileCandidates(Build, FIntPoint(1, 2), Candidates);

	// Between Maple Drive and I-95, west of Springfield.
	const FVector2D Car(0.40 * OsdsMapLabelsTest::SideM, 0.70 * OsdsMapLabelsTest::SideM);
	int32 StreetsAtZoom[5] = {};
	for (const double Yaw : { 0.0, 33.0, 90.0, 137.0, 180.0, 271.0 })
	{
		FLayoutState State;
		for (int32 Zoom = 0; Zoom <= 4; ++Zoom)
		{
			const FView View = OsdsMapLabelsTest::ViewAt(Car, Yaw, Zoom);
			TArray<FPlaced> Placed;
			Layout(Candidates, View, Zoom, OsdsMapLabelsTest::Measure, State, Placed);
			const FZoomRule Rule = RuleForZoom(Zoom);
			int32 Streets = 0, Routes = 0, Places = 0;
			for (int32 i = 0; i < Placed.Num(); ++i)
			{
				const FPlaced& L = Placed[i];
				Streets += L.Kind == EKind::Street;
				Routes += L.Kind == EKind::Route;
				Places += L.Kind == EKind::Place;
				TestTrue(*FString::Printf(TEXT("yaw %.0f zoom %d: '%s' is inside the map"), Yaw, Zoom, *L.Text), InsideDisc(L, View.Centre, View.Radius));
				TestTrue(*FString::Printf(TEXT("yaw %.0f zoom %d: '%s' reads upright (%.1f deg)"), Yaw, Zoom, *L.Text, L.AngleDeg), L.AngleDeg > -90.01f && L.AngleDeg <= 90.01f);
				if (L.Kind == EKind::Route) TestEqual(TEXT("a route plate stays upright"), L.AngleDeg, 0.f);
				for (int32 j = i + 1; j < Placed.Num(); ++j)
				{
					TestFalse(*FString::Printf(TEXT("yaw %.0f zoom %d: '%s' and '%s' do not overlap"), Yaw, Zoom, *L.Text, *Placed[j].Text), Overlap(L, Placed[j]));
				}
				for (int32 j = 0; j < Placed.Num(); ++j)
				{
					if (j != i) TestNotEqual(TEXT("a name appears once"), L.Text, Placed[j].Text);
				}
			}
			TestTrue(FString::Printf(TEXT("yaw %.0f zoom %d: street budget (%d)"), Yaw, Zoom, Streets), Streets <= Rule.MaxStreets);
			TestTrue(TEXT("route budget"), Routes <= Rule.MaxRoutes);
			TestTrue(TEXT("place budget"), Places <= Rule.MaxPlaces);
			StreetsAtZoom[Zoom] = Streets;
			if (Zoom == 0)
			{
				TestTrue(FString::Printf(TEXT("yaw %.0f: the close map names streets (%d)"), Yaw, Streets), Streets >= 2);
				TestTrue(TEXT("the close map shows a route number"), Routes >= 1);
			}
			if (Zoom == 2)
			{
				TestTrue(FString::Printf(TEXT("yaw %.0f: a middle zoom still names the main road (%d labels)"), Yaw, Placed.Num()), Placed.Num() >= 1);
			}
		}
		TestTrue(TEXT("fewer street names at the widest zoom than the closest"), StreetsAtZoom[4] <= 1 && StreetsAtZoom[4] < StreetsAtZoom[0]);
	}

	// Moving a metre keeps the labels where they were: the same anchor, not the next one along the road
	// (one at the rim may hand over, when its anchor leaves the map).
	{
		FLayoutState State;
		const FView A = OsdsMapLabelsTest::ViewAt(Car, 90.0, 1);
		TArray<FPlaced> First, Second;
		Layout(Candidates, A, 1, OsdsMapLabelsTest::Measure, State, First);
		FView B = A;
		B.CarM += A.Forward * 1.0;
		Layout(Candidates, B, 1, OsdsMapLabelsTest::Measure, State, Second);
		int32 Kept = 0, Moved = 0;
		for (const FPlaced& L : First)
		{
			for (const FPlaced& M : Second)
			{
				if (M.Text != L.Text) continue;
				if (M.Id == L.Id) ++Kept; else ++Moved;
			}
		}
		TestTrue(FString::Printf(TEXT("labels keep their anchor while the car moves (%d kept, %d moved)"), Kept, Moved), Kept >= 2 && Moved <= 1);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMapLabelsRoadTest, "OSDS.Gameplay.MapLabels.CurrentRoad", OsdsMapLabelsTest::Flags)
bool FOsdsMapLabelsRoadTest::RunTest(const FString& Parameters)
{
	using namespace OsdsMapLabels;
	FOsdsTileData Data;
	FString Error;
	if (!TestTrue(TEXT("the tile parses"), OsdsTileData::Parse(OsdsMapLabelsTest::TownJson(), Data, Error))) return false;
	FOsdsRoadNetwork Net;
	Net.Build(Data, OsdsMapLabelsTest::SideM);
	const FVector2D Origin(1000.0, 2000.0);
	const TArray<FRoadSource> Sources = { { &Net, Origin } };
	const double S = OsdsMapLabelsTest::SideM;
	FRoadHere Here;

	TestTrue(TEXT("on a street"), FindRoadHere(Sources, Origin + FVector2D(0.5 * S, 0.62 * S + 1.0), FVector2D(1.0, 0.0), Here));
	TestEqual(TEXT("the street's name"), Here.Name, FString(TEXT("Maple Drive")));
	TestEqual(TEXT("no route number"), Here.Ref, FString());

	TestTrue(TEXT("on the motorway"), FindRoadHere(Sources, Origin + FVector2D(0.5 * S, 0.78 * S), FVector2D(1.0, 0.0), Here));
	TestEqual(TEXT("the motorway has a number and no name"), Here.Ref, FString(TEXT("I-95")));
	TestTrue(TEXT("no name"), Here.Name.IsEmpty());

	TestTrue(TEXT("on the primary road"), FindRoadHere(Sources, Origin + FVector2D(0.5 * S, 0.13 * S), FVector2D(-1.0, 0.0), Here));
	TestEqual(TEXT("it has both"), Here.Name + TEXT("|") + Here.Ref, FString(TEXT("Ocean Parkway|US 1")));

	// At the crossing of Lincoln Avenue and North First Street, the road the car points along is the one it is on.
	const FVector2D Crossing = Origin + FVector2D(0.30 * S, 0.46 * S);
	TestTrue(TEXT("at a crossing, heading east"), FindRoadHere(Sources, Crossing, FVector2D(1.0, 0.0), Here));
	TestEqual(TEXT("east is Lincoln Avenue"), Here.Name, FString(TEXT("Lincoln Avenue")));
	TestTrue(TEXT("at a crossing, heading south"), FindRoadHere(Sources, Crossing, FVector2D(0.0, 1.0), Here));
	TestEqual(TEXT("south is First Street"), Here.Name, FString(TEXT("North First Street")));

	TestFalse(TEXT("in a field there is no road"), FindRoadHere(Sources, Origin + FVector2D(0.5 * S, 0.95 * S), FVector2D(1.0, 0.0), Here));
	TestFalse(TEXT("no tiles, no road"), FindRoadHere(TArray<FRoadSource>(), Origin, FVector2D(1.0, 0.0), Here));
	return true;
}

// The ribbon under the car wins, and on a race track the HUD names the track, not the pit lane beside it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMapLabelsTrackNameTest, "OSDS.Gameplay.MapLabels.TrackName", OsdsMapLabelsTest::Flags)
bool FOsdsMapLabelsTrackNameTest::RunTest(const FString& Parameters)
{
	using namespace OsdsMapLabels;
	auto Touch = [](const TCHAR* Name, double OffM, bool bAlong, bool bTrack, bool bPit)
	{
		FRoadTouch T;
		T.Name = Name;
		T.OffM = OffM;
		T.bUnder = OffM <= 0.0;
		T.bAlong = bAlong;
		T.bTrack = bTrack;
		T.bPit = bPit;
		return T;
	};
	// Each pair in both orders: the answer is the rule's, not the tile's.
	auto Pick = [this](const TCHAR* What, const FRoadTouch& A, const FRoadTouch& B, FRoadHere& Out)
	{
		FRoadHere Other;
		const bool bFirst = PickRoadHere({ A, B }, Out), bSecond = PickRoadHere({ B, A }, Other);
		TestTrue(FString::Printf(TEXT("%s: the same in both orders"), What), bFirst == bSecond && Out.Name == Other.Name && Out.bOnTrack == Other.bOnTrack);
		return bFirst;
	};
	FRoadHere Here;
	const FRoadTouch Pit = Touch(TEXT("Pit Road"), 0.0, true, true, true);
	TestTrue(TEXT("unnamed track beside a pit lane"), Pick(TEXT("beside"), Touch(TEXT(""), 0.0, true, true, false), Touch(TEXT("Pit Road"), 1.5, true, true, true), Here));
	TestTrue(TEXT("is the track"), Here.bOnTrack && Here.Name.IsEmpty());
	TestTrue(TEXT("unnamed track over a pit lane"), Pick(TEXT("over"), Touch(TEXT(""), 0.0, true, true, false), Pit, Here));
	TestTrue(TEXT("is the track too"), Here.bOnTrack && Here.Name.IsEmpty());
	TestTrue(TEXT("named track over a pit lane, the car turned"), Pick(TEXT("turned"), Touch(TEXT("Speedway"), 0.0, false, true, false), Pit, Here));
	TestEqual(TEXT("is the track by name"), Here.Name, FString(TEXT("Speedway")));
	TestTrue(TEXT("in the pit lane"), Pick(TEXT("pit"), Pit, Touch(TEXT("Speedway"), 2.0, true, true, false), Here));
	TestTrue(TEXT("the pit lane keeps its name"), !Here.bOnTrack && Here.Name == TEXT("Pit Road"));
	TestTrue(TEXT("on a street beside another"), Pick(TEXT("street"), Touch(TEXT("Main Street"), 0.0, false, false, false), Touch(TEXT("Side Street"), 1.0, true, false, false), Here));
	TestEqual(TEXT("the street under the car"), Here.Name, FString(TEXT("Main Street")));
	TestFalse(TEXT("an unnamed road under the car takes no neighbour's name"), Pick(TEXT("unnamed"), Touch(TEXT(""), 0.0, true, false, false), Touch(TEXT("Side Street"), 1.0, true, false, false), Here));

	// Every curated raceway, all round its course: its own name, or that of the layout it shares the stretch with.
	const FString Before = OsdsTracks::Chosen();
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		if (!Track.IsRaceway() || Track.CourseLonLat.Num() < 3) continue;
		OsdsTracks::SetChosen(Track.Id);
		int32 Wrong = 0, Nameless = 0;
		for (int32 i = 0; i < Track.CourseLonLat.Num(); ++i)
		{
			const FVector2d P = (Track.CourseLonLat[i] + Track.CourseLonLat[(i + 1) % Track.CourseLonLat.Num()]) * 0.5;
			FRoadHere On;
			On.Name = TEXT("Speedway");
			On.bOnTrack = true;
			OsdsTracks::SetChosen(Track.Id);
			NameOnTrack(P.X, P.Y, On);
			Wrong += On.Name != Track.Name;
			OsdsTracks::SetChosen(FString());
			On.Name.Reset();
			NameOnTrack(P.X, P.Y, On);
			Nameless += On.Name.IsEmpty();
		}
		TestEqual(FString::Printf(TEXT("%s: its own name all round, chosen"), *Track.Name), Wrong, 0);
		TestEqual(FString::Printf(TEXT("%s: a name all round, not chosen"), *Track.Name), Nameless, 0);
	}
	OsdsTracks::SetChosen(FString());
	if (const FOsdsTrack* Daytona = OsdsTracks::Find(TEXT("daytona")))
	{
		FRoadHere On;
		On.bOnTrack = true;
		NameOnTrack(Daytona->StartLon, Daytona->StartLat, On);
		TestEqual(TEXT("Daytona's unnamed ribbons"), On.Name, FString(TEXT("Daytona Beach, Florida")));
		On.Name = TEXT("Pit Road");
		On.bOnTrack = false;
		NameOnTrack(Daytona->StartLon, Daytona->StartLat, On);
		TestEqual(TEXT("a pit lane keeps its name"), On.Name, FString(TEXT("Pit Road")));
		On.Name = TEXT("Daytona International Speedway Pit Road");
		NameOnTrack(Daytona->StartLon, Daytona->StartLat, On);
		TestEqual(TEXT("but not the venue's"), On.Name, FString(TEXT("Daytona Beach, Florida")));
	}
	OsdsTracks::SetChosen(Before);
	TestNull(TEXT("no track in the open sea"), OsdsTracks::At(-60.0, 30.0));
	return true;
}

// The same rule on built ribbons in a curve, where a point on the ribbon has a small residual along it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMapLabelsCurveTest, "OSDS.Gameplay.MapLabels.Curve", OsdsMapLabelsTest::Flags)
bool FOsdsMapLabelsCurveTest::RunTest(const FString& Parameters)
{
	using namespace OsdsMapLabels;
	const double S = OsdsMapLabelsTest::SideM;
	// One road in a flat tile of its own: the roads do not join each other, only FindRoadHere sees them together.
	auto BuildRoad = [this, S](FOsdsRoadNetwork& Net, const TCHAR* Class, const TCHAR* Name, double WidthM, const TArray<FVector2D>& LineM)
	{
		TArray<FString> Points;
		for (const FVector2D& P : LineM) Points.Add(FString::Printf(TEXT("[%.7f,%.7f]"), P.X / S, P.Y / S));
		const FString Json = FString::Printf(TEXT("{\"id\":[1,2],\"grid\":2,\"h\":[0,0,0,0,0,0,0,0,0],\"roads\":[[\"%s\",0,\"%s\",[%s],%.1f,\"\",\"\",\"\"]]}"),
			Class, Name, *FString::Join(Points, TEXT(",")), WidthM);
		FOsdsTileData Data;
		FString Error;
		if (!TestTrue(TEXT("the tile parses"), OsdsTileData::Parse(Json, Data, Error))) return false;
		Net.Build(Data, S);
		return TestTrue(TEXT("the road is built"), Net.Ribbons.Num() > 0);
	};
	// 120 degrees of a circle round the tile's middle.
	auto CurveLine = [S](double RadiusM)
	{
		TArray<FVector2D> Line;
		for (int32 Deg = -60; Deg <= 60; Deg += 3)
		{
			const double A = FMath::DegreesToRadians(static_cast<double>(Deg));
			Line.Add(FVector2D(0.5 * S + RadiusM * FMath::Cos(A), 0.5 * S + RadiusM * FMath::Sin(A)));
		}
		return Line;
	};
	// The smallest residual of the segments P is on; a large number when it is on none.
	auto Residual = [](const FOsdsRoadNetwork& Net, const FVector2D& P)
	{
		double Best = TNumericLimits<double>::Max();
		TArray<TPair<int32, int32>> Segments;
		Net.GatherSegments(P, 16.0, Segments);
		for (const TPair<int32, int32>& Seg : Segments)
		{
			const FOsdsRoadHit Hit = Net.Project(Seg.Key, Seg.Value, P);
			if (FMath::Abs(Hit.Lateral) <= Hit.HalfW) Best = FMath::Min(Best, FMath::Abs(Hit.Along));
		}
		return Best;
	};
	// Every place on a road's ribbons: along each segment, at several offsets, with the way the road goes.
	auto Walk = [](const FOsdsRoadNetwork& Net, TFunctionRef<void(const FVector2D&, const FVector2D&)> Visit)
	{
		for (const FOsdsRibbon& Ribbon : Net.Ribbons)
		{
			for (int32 i = 0; i + 1 < Ribbon.St.Num(); ++i)
			{
				const FOsdsRibbonStation& A = Ribbon.St[i];
				const FOsdsRibbonStation& B = Ribbon.St[i + 1];
				for (const double Along : { 0.1, 0.35, 0.6, 0.85 })
				{
					for (const double Across : { -0.85, -0.6, -0.3, 0.0, 0.3, 0.6, 0.85 })
					{
						const FVector2D R = FMath::Lerp(A.R, B.R, Along).GetSafeNormal();
						Visit(FMath::Lerp(A.C, B.C, Along) + R * (Across * FMath::Lerp(A.HalfW, B.HalfW, Along)), FVector2D(R.Y, -R.X));
					}
				}
			}
		}
	};

	// An unnamed racing surface 14 m wide in a 75 m turn, a named pit lane 0.3 m inside its inner edge.
	FOsdsRoadNetwork TrackNet, PitNet;
	if (!BuildRoad(TrackNet, TEXT("raceway"), TEXT(""), 14.0, CurveLine(75.0)) || !BuildRoad(PitNet, TEXT("raceway"), TEXT("Pit Road"), 8.0, CurveLine(63.7))) return false;
	const TArray<FRoadSource> Raceway = { { &TrackNet, FVector2D::ZeroVector }, { &PitNet, FVector2D::ZeroVector } };
	int32 Places = 0, Wrong = 0, Curved = 0;
	Walk(TrackNet, [&](const FVector2D& P, const FVector2D& Forward)
	{
		FRoadHere Here;
		const bool bFound = FindRoadHere(Raceway, P, Forward, Here);
		++Places;
		Wrong += !(bFound && Here.bOnTrack && Here.Name.IsEmpty());
		Curved += Residual(TrackNet, P) > 0.01;
	});
	TestTrue(TEXT("places on the turn"), Places > 100);
	TestTrue(TEXT("many have a residual along the ribbon (the case under test)"), Curved > Places / 10);
	TestEqual(TEXT("the racing surface all through the turn"), Wrong, 0);
	Wrong = 0;
	Walk(PitNet, [&](const FVector2D& P, const FVector2D& Forward)
	{
		FRoadHere Here;
		const bool bFound = FindRoadHere(Raceway, P, Forward, Here);
		Wrong += !(bFound && !Here.bOnTrack && Here.Name == TEXT("Pit Road"));
	});
	TestEqual(TEXT("the pit lane all through the turn"), Wrong, 0);

	// A street in a 60 m curve, a straight side street across it: along the curve the main road keeps its name.
	FOsdsRoadNetwork MainNet, SideNet;
	if (!BuildRoad(MainNet, TEXT("minor"), TEXT("Main Street"), 10.0, CurveLine(60.0))
		|| !BuildRoad(SideNet, TEXT("minor"), TEXT("Side Street"), 8.0, { FVector2D(0.5 * S + 20.0, 0.5 * S), FVector2D(0.5 * S + 120.0, 0.5 * S) })) return false;
	const TArray<FRoadSource> Streets = { { &MainNet, FVector2D::ZeroVector }, { &SideNet, FVector2D::ZeroVector } };
	Wrong = Curved = 0;
	Walk(MainNet, [&](const FVector2D& P, const FVector2D& Forward)
	{
		FRoadHere Here;
		const bool bFound = FindRoadHere(Streets, P, Forward, Here);
		Wrong += !(bFound && Here.Name == TEXT("Main Street"));
		Curved += Residual(MainNet, P) > 0.01 && Residual(SideNet, P) < 0.01;
	});
	TestTrue(TEXT("places on both streets with a residual along the main road"), Curved > 0);
	TestEqual(TEXT("the main road's name all along the curve"), Wrong, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMapLabelsAbbreviateTest, "OSDS.Gameplay.MapLabels.Abbreviate", OsdsMapLabelsTest::Flags)
bool FOsdsMapLabelsAbbreviateTest::RunTest(const FString& Parameters)
{
	using namespace OsdsMapLabels;
	TestEqual(TEXT("street"), Abbreviate(TEXT("Washington Street")), FString(TEXT("Washington St")));
	TestEqual(TEXT("direction and type"), Abbreviate(TEXT("North Main Street")), FString(TEXT("N Main St")));
	TestEqual(TEXT("a name that is a direction stays whole"), Abbreviate(TEXT("North Avenue")), FString(TEXT("North Ave")));
	TestEqual(TEXT("one word"), Abbreviate(TEXT("Broadway")), FString(TEXT("Broadway")));
	TestEqual(TEXT("no type word"), Abbreviate(TEXT("Ocean View")), FString(TEXT("Ocean View")));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
