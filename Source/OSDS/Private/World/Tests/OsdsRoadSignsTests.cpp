// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsRoadSigns.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsRoadSignsTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	constexpr double Side = 550.0;

	/** A flat 550 m tile with the given road rows and building rows (JSON array bodies). */
	bool Tile(FAutomationTestBase& Test, const FString& Roads, const FString& Buildings, FOsdsTileData& Data)
	{
		const int32 Grid = 16;
		FString H;
		for (int32 k = 0; k < (Grid + 1) * (Grid + 1); ++k) H += k ? TEXT(",50") : TEXT("50");
		const FString Json = FString::Printf(TEXT("{\"id\":[310,610],\"grid\":%d,\"h\":[%s],\"roads\":[%s],\"buildings\":[%s]}"), Grid, *H, *Roads, *Buildings);
		FString Error;
		return Test.TestTrue(FString::Printf(TEXT("synthetic tile parses (%s)"), *Error), OsdsTileData::Parse(Json, Data, Error));
	}

	/** How many of the points (tile cm) stand in a carriageway. */
	int32 InRoad(const FOsdsTileBuild& B, const TArray<FVector>& PointsCm)
	{
		int32 Count = 0;
		for (const FVector& P : PointsCm)
		{
			FOsdsRoadHit Hit;
			if (B.Roads.FindCarriageway(FVector2d(P.X, P.Y) / 100.0, Hit)) ++Count;
		}
		return Count;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadSignRulesTest, "OSDS.World.RoadSigns.Rules", OsdsRoadSignsTest::Flags)
bool FOsdsRoadSignRulesTest::RunTest(const FString& Parameters)
{
	using namespace OsdsRoadSigns;
	// Advisory speeds: a 30 m bend is a 20 mph bend, a 300 m curve a 60 mph one.
	TestEqual(TEXT("30 m radius"), AdvisoryMph(30.0, 0.02), 20);
	TestEqual(TEXT("300 m radius, 4 % banked"), AdvisoryMph(300.0, 0.04), 60);
	TestEqual(TEXT("never under 10"), AdvisoryMph(3.0, 0.0), 10);
	// MUTCD Table 2C-3, Condition B (feet): 55 to 30 is 200, 65 to 30 is 350, 40 to 10 is 100.
	TestNearlyEqual(TEXT("55 to 30 mph"), AdvanceM(55, 30), 200.0 * 0.3048, 0.01);
	TestNearlyEqual(TEXT("65 to 30 mph"), AdvanceM(65, 30), 350.0 * 0.3048, 0.01);
	TestNearlyEqual(TEXT("40 to 10 mph"), AdvanceM(40, 10), 100.0 * 0.3048, 0.01);
	// MUTCD Table 2C-5 (feet): 40, 80, 120, 160, 200.
	TestNearlyEqual(TEXT("chevrons at 15 mph"), ChevronSpacingM(15), 40.0 * 0.3048, 0.01);
	TestNearlyEqual(TEXT("chevrons at 30 mph"), ChevronSpacingM(30), 80.0 * 0.3048, 0.01);
	TestNearlyEqual(TEXT("chevrons at 65 mph"), ChevronSpacingM(65), 200.0 * 0.3048, 0.01);
	// Table 2C-4: a sign and plaque from 10 mph under the limit, chevrons from 20.
	const FCurveDevices Sharp = DevicesFor(TEXT("secondary"), false, 55, 30);
	TestTrue(TEXT("25 mph under: sign, plaque, chevrons, a Turn sign"), Sharp.bSign && Sharp.bPlaque && Sharp.bChevrons && Sharp.bTurn);
	const FCurveDevices Mild = DevicesFor(TEXT("secondary"), false, 55, 45);
	TestTrue(TEXT("10 mph under: a Curve sign and plaque, no chevrons"), Mild.bSign && Mild.bPlaque && !Mild.bChevrons && !Mild.bTurn);
	TestFalse(TEXT("5 mph under: no sign"), DevicesFor(TEXT("secondary"), false, 55, 50).bSign);
	TestFalse(TEXT("a 20 mph limit: no sign"), DevicesFor(TEXT("tertiary"), false, 20, 10).bSign);
	TestFalse(TEXT("a built-up local street: no sign"), DevicesFor(TEXT("residential"), true, 25, 10).bSign);
	// Limits: the map first.
	TestEqual(TEXT("maxspeed 30 mph mapped (48 km/h)"), LimitMph(48, TEXT("primary"), false), 30);
	TestEqual(TEXT("residential default"), LimitMph(0, TEXT("residential"), true), 25);
	TestEqual(TEXT("rural secondary default"), LimitMph(0, TEXT("secondary"), false), 55);
	// Blades.
	TestEqual(TEXT("highway"), BladeText(TEXT("Calderwood Highway")), FString(TEXT("CALDERWOOD HWY")));
	TestEqual(TEXT("direction and suffix"), BladeText(TEXT("North Main Street")), FString(TEXT("N MAIN ST")));
	TestEqual(TEXT("a street named for a direction keeps it"), BladeText(TEXT("North Street")), FString(TEXT("NORTH ST")));
	TestTrue(TEXT("at most 16 characters"), BladeText(TEXT("Martin Luther King Junior Boulevard")).Len() <= 16);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetLightRulesTest, "OSDS.World.StreetLights.Rules", OsdsRoadSignsTest::Flags)
bool FOsdsStreetLightRulesTest::RunTest(const FString& Parameters)
{
	using namespace OsdsTileDetail;
	auto Plan = [](const TCHAR* Class, bool bBuiltUp, int32 Lit /* -1 unmapped, 0 no, 1 yes */, int32 Lamps = 0, double Width = 9.0)
	{
		FStreetLightInput In;
		In.Class = Class;
		In.bBuiltUp = bBuiltUp;
		In.bLitMapped = Lit >= 0;
		In.bLit = Lit == 1;
		In.MappedLamps = Lamps;
		In.LengthM = 400.0;
		In.WidthM = Width;
		return StreetLightPlan(In);
	};
	TestTrue(TEXT("a rural road has no street lights"), Plan(TEXT("secondary"), false, -1).Pattern == EStreetLightPattern::None);
	TestTrue(TEXT("a rural local road has none"), Plan(TEXT("unclassified"), false, -1).Pattern == EStreetLightPattern::None);
	TestTrue(TEXT("lit=no wins in town"), Plan(TEXT("primary"), true, 0).Pattern == EStreetLightPattern::None);
	TestTrue(TEXT("lit=yes lights a rural road"), Plan(TEXT("secondary"), false, 1).Pattern == EStreetLightPattern::OneSide);
	TestTrue(TEXT("a freeway is dark unless mapped lit"), Plan(TEXT("motorway"), true, -1).Pattern == EStreetLightPattern::None);
	TestTrue(TEXT("a town collector: one side"), Plan(TEXT("tertiary"), true, -1).Pattern == EStreetLightPattern::OneSide);
	TestTrue(TEXT("a wide town arterial: both sides, staggered"), Plan(TEXT("primary"), true, -1, 0, 18.0).Pattern == EStreetLightPattern::Staggered);
	const FStreetLightPlan Local = Plan(TEXT("minor"), true, -1);
	TestTrue(TEXT("a town local street: junctions and mid-block"), Local.Pattern == EStreetLightPattern::Junctions && Local.SpacingM >= 91.0 && Local.SpacingM <= 183.0);
	TestTrue(TEXT("a road with its lamps mapped gets no others"), Plan(TEXT("minor"), true, -1, 6).Pattern == EStreetLightPattern::MappedOnly);
	TestTrue(TEXT("one stray mapped lamp does not switch the rule off"), Plan(TEXT("minor"), true, -1, 1).Pattern == EStreetLightPattern::Junctions);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRuralSignsTest, "OSDS.World.RoadSigns.RuralBends", OsdsRoadSignsTest::Flags)
bool FOsdsRuralSignsTest::RunTest(const FString& Parameters)
{
	// A rural secondary road with two sharp bends and no buildings: curve warnings for both directions,
	// chevrons round the bends, a speed limit sign, and not one street light.
	FOsdsTileData Data;
	if (!OsdsRoadSignsTest::Tile(*this, TEXT("[\"secondary\",0,\"Valley Road\",[[0.04,0.55],[0.38,0.55],[0.5,0.32],[0.96,0.32]],7]"), TEXT(""), Data)) return false;
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, OsdsRoadSignsTest::Side);
	TArray<OsdsRoadSigns::FCurve> Curves;
	if (TestTrue(TEXT("the road is built"), B->Roads.Ribbons.Num() > 0)) OsdsRoadSigns::FindCurves(B->Roads.Ribbons[0], Curves);
	for (const OsdsRoadSigns::FCurve& C : Curves)
	{
		AddInfo(FString::Printf(TEXT("curve %.0f-%.0f m: radius %.0f m, turns %.0f deg, advisory %d mph"), C.S0, C.S1, C.RadiusM, FMath::RadiansToDegrees(C.TurnRad), C.AdvisoryMph));
	}
	AddInfo(FString::Printf(TEXT("%d warnings, %d chevrons, %d speed limits, %d street lights"), B->WarningSigns, B->ChevronSigns, B->SpeedLimitSigns, B->StreetLights));
	TestEqual(TEXT("two bends"), Curves.Num(), 2);
	TestTrue(TEXT("opposite ways"), Curves.Num() == 2 && Curves[0].TurnRad * Curves[1].TurnRad < 0.0);
	TestEqual(TEXT("one warning for each direction"), B->WarningSigns, 2);
	TestTrue(TEXT("chevrons round the bends"), B->ChevronSigns >= 6);
	TestEqual(TEXT("no street lights in open country"), B->StreetLights, 0);
	TestEqual(TEXT("no sign stands in a carriageway"), OsdsRoadSignsTest::InRoad(*B, B->SignPointsCm), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTownSignsTest, "OSDS.World.RoadSigns.TownGrid", OsdsRoadSignsTest::Flags)
bool FOsdsTownSignsTest::RunTest(const FString& Parameters)
{
	// A town: Main Street (a collector) and two local streets among houses every 30 m.
	const double Side = OsdsRoadSignsTest::Side;
	FString Houses;
	for (double Y = 20.0; Y < Side - 20.0; Y += 30.0)
	for (double X = 20.0; X < Side - 20.0; X += 30.0)
	{
		if (FMath::Abs(Y - 0.5 * Side) < 16.0 || FMath::Abs(X - 0.5 * Side) < 16.0 || FMath::Abs(Y - 0.25 * Side) < 18.0) continue;
		const double X0 = (X - 4.0) / Side, X1 = (X + 4.0) / Side, Y0 = (Y - 4.0) / Side, Y1 = (Y + 4.0) / Side;
		if (!Houses.IsEmpty()) Houses += TEXT(",");
		Houses += FString::Printf(TEXT("[[[%.5f,%.5f],[%.5f,%.5f],[%.5f,%.5f],[%.5f,%.5f]],0,6]"), X0, Y0, X1, Y0, X1, Y1, X0, Y1);
	}
	FOsdsTileData Data;
	const FString Roads = TEXT("[\"secondary\",0,\"Main Street\",[[0.04,0.25],[0.96,0.25]],11],")
		TEXT("[\"minor\",0,\"Elm Street\",[[0.04,0.5],[0.96,0.5]],8],")
		TEXT("[\"minor\",0,\"Oak Avenue\",[[0.5,0.04],[0.5,0.96]],8]");
	if (!OsdsRoadSignsTest::Tile(*this, Roads, Houses, Data)) return false;
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, Side);
	AddInfo(FString::Printf(TEXT("parsed roads %d, buildings %d"), Data.Roads.Num(), Data.Buildings.Num()));
	double Length = 0.0;
	for (const FOsdsRibbon& R : B->Roads.Ribbons)
	{
		Length += R.Length();
		AddInfo(FString::Printf(TEXT("ribbon %s (%s): %d stations, %.0f m, service %d track %d"), *R.Name, *R.Class, R.St.Num(), R.Length(), R.bService ? 1 : 0, R.bTrack ? 1 : 0));
	}
	const int32 Before = FMath::RoundToInt(2.0 * Length / 33.0); // the rule this replaces: every 33 m on both sides
	AddInfo(FString::Printf(TEXT("%.0f m of street: %d street lights (the old rule: about %d), %d stop signs, %d with street names, %d speed limits"),
		Length, B->StreetLights, Before, B->StopSigns, B->NameBlades, B->SpeedLimitSigns));
	TestTrue(TEXT("the town is lit"), B->StreetLights >= 6);
	TestTrue(TEXT("with under half the old rule's poles"), B->StreetLights * 2 < Before);
	TestEqual(TEXT("a lamp for every pole"), B->LampPointsCm.Num(), B->LampBasesCm.Num());
	TestTrue(TEXT("stop signs at the junctions"), B->StopSigns >= 2);
	TestTrue(TEXT("street names on some of them"), B->NameBlades >= 1);
	TestTrue(TEXT("a speed limit on Main Street"), B->SpeedLimitSigns >= 1);
	TestEqual(TEXT("no pole stands in a carriageway"), OsdsRoadSignsTest::InRoad(*B, B->LampBasesCm), 0);
	TestEqual(TEXT("no sign stands in a carriageway"), OsdsRoadSignsTest::InRoad(*B, B->SignPointsCm), 0);
	return true;
}

#endif
