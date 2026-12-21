// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsRaceStart.h"

namespace
{
	constexpr EAutomationTestFlags StartTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/** A 2.5 mile oval's plan for stock cars. */
	FOsdsStartPlan OvalPlan()
	{
		return OsdsRaceStart::Plan(EOsdsTrackKind::Oval, EOsdsRaceCarClass::StockCar, EOsdsStartChoice::Series, 4023.0, 2.5, TEXT("daytona"));
	}

	/** Drives the leader toward the line at a speed for a distance, 60 steps a second; the first fault met. */
	EOsdsRollFault Drive(FOsdsRollingStart& Roll, double& ToLineM, double Mps, double UntilToLineM)
	{
		const double Dt = 1.0 / 60.0;
		EOsdsRollFault First = EOsdsRollFault::None;
		while (ToLineM > UntilToLineM && !Roll.IsGreen())
		{
			ToLineM -= Mps * Dt;
			const EOsdsRollFault F = Roll.Update(ToLineM, Mps, Dt);
			if (First == EOsdsRollFault::None) First = F;
		}
		return First;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceStartSeriesTest, "OSDS.Gameplay.RaceStart.StartByTrackAndCar", StartTestFlags)
bool FOsdsRaceStartSeriesTest::RunTest(const FString& Parameters)
{
	using namespace OsdsRaceStart;
	const EOsdsRaceCarClass All[] = { EOsdsRaceCarClass::Road, EOsdsRaceCarClass::StockCar, EOsdsRaceCarClass::OvalOpenWheel, EOsdsRaceCarClass::Formula, EOsdsRaceCarClass::SportsCar };
	for (const EOsdsRaceCarClass C : All)
	{
		TestTrue(TEXT("every car rolls on an oval"), SeriesStart(EOsdsTrackKind::Oval, C) == EOsdsStartType::Rolling);
		// The driver cannot ask for a standing start on an oval.
		TestTrue(TEXT("an oval rolls whatever is chosen"), Plan(EOsdsTrackKind::Oval, C, EOsdsStartChoice::Standing, 1600.0, 1.0, TEXT("dover")).Type == EOsdsStartType::Rolling);
	}
	TestTrue(TEXT("a formula car stands on a road course"), SeriesStart(EOsdsTrackKind::Road, EOsdsRaceCarClass::Formula) == EOsdsStartType::Standing);
	TestTrue(TEXT("a road car rolls on a road course (SCCA GCR 6.5.3 A)"), SeriesStart(EOsdsTrackKind::Road, EOsdsRaceCarClass::Road) == EOsdsStartType::Rolling);
	TestTrue(TEXT("an INDYCAR rolls on a road course (INDYCAR 7.6)"), SeriesStart(EOsdsTrackKind::Road, EOsdsRaceCarClass::OvalOpenWheel) == EOsdsStartType::Rolling);
	TestTrue(TEXT("a stock car rolls on a road course"), SeriesStart(EOsdsTrackKind::Road, EOsdsRaceCarClass::StockCar) == EOsdsStartType::Rolling);
	TestTrue(TEXT("a sports car rolls on a road course"), SeriesStart(EOsdsTrackKind::Road, EOsdsRaceCarClass::SportsCar) == EOsdsStartType::Rolling);
	TestTrue(TEXT("a formula car stands on a street course"), SeriesStart(EOsdsTrackKind::Street, EOsdsRaceCarClass::Formula) == EOsdsStartType::Standing);
	TestTrue(TEXT("the driver may ask for a rolling start on a road course"),
		Plan(EOsdsTrackKind::Road, EOsdsRaceCarClass::Formula, EOsdsStartChoice::Rolling, 3600.0, 2.238, TEXT("lagunaseca")).Type == EOsdsStartType::Rolling);
	TestTrue(TEXT("and for a standing one in a sports car"),
		Plan(EOsdsTrackKind::Road, EOsdsRaceCarClass::SportsCar, EOsdsStartChoice::Standing, 3600.0, 2.238, TEXT("lagunaseca")).Type == EOsdsStartType::Standing);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceStartPlanTest, "OSDS.Gameplay.RaceStart.PlanPaceAndZone", StartTestFlags)
bool FOsdsRaceStartPlanTest::RunTest(const FString& Parameters)
{
	using namespace OsdsRaceStart;
	const FOsdsStartPlan Big = OvalPlan();
	TestEqual(TEXT("55 mph on a big oval"), Big.PaceMps, 55.0 * MphToMps, 1.0e-6);
	TestEqual(TEXT("half of a lap over 3 km"), Big.PaceDistanceM, 0.5 * 4023.0, 1.0e-6);
	TestEqual(TEXT("two abreast"), Big.Abreast, 2);
	TestTrue(TEXT("passing from the green on an oval"), Big.bPassAtGreen);
	const FOsdsStartPlan Short = Plan(EOsdsTrackKind::Oval, EOsdsRaceCarClass::StockCar, EOsdsStartChoice::Series, 858.0, 0.533, TEXT("bristol"));
	TestEqual(TEXT("45 mph on a short oval"), Short.PaceMps, 45.0 * MphToMps, 1.0e-6);
	TestEqual(TEXT("a whole lap of a short one"), Short.PaceDistanceM, 858.0, 1.0e-6);
	// A short lap: the lights go off and the zone lies inside the pace distance, in order.
	TestTrue(TEXT("lights off inside the pace lap"), Short.LightsOffM < Short.PaceDistanceM);
	TestTrue(TEXT("the zone after the lights"), Short.ZoneFromM < Short.LightsOffM && Short.ZoneToM < Short.ZoneFromM && Short.ZoneToM > 0.0);
	const FOsdsStartPlan Road = Plan(EOsdsTrackKind::Road, EOsdsRaceCarClass::SportsCar, EOsdsStartChoice::Series, 3600.0, 2.238, TEXT("lagunaseca"));
	TestEqual(TEXT("50 mph on a road course"), Road.PaceMps, 50.0 * MphToMps, 1.0e-6);
	TestFalse(TEXT("passing only past the line on a road course"), Road.bPassAtGreen);
	TestEqual(TEXT("three abreast at Indianapolis in oval open-wheel cars"),
		Plan(EOsdsTrackKind::Oval, EOsdsRaceCarClass::OvalOpenWheel, EOsdsStartChoice::Series, 4023.0, 2.5, TEXT("indianapolis")).Abreast, 3);
	TestEqual(TEXT("two abreast there in stock cars"),
		Plan(EOsdsTrackKind::Oval, EOsdsRaceCarClass::StockCar, EOsdsStartChoice::Series, 4023.0, 2.5, TEXT("indianapolis")).Abreast, 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceStartFormationTest, "OSDS.Gameplay.RaceStart.FormationRows", StartTestFlags)
bool FOsdsRaceStartFormationTest::RunTest(const FString& Parameters)
{
	double Behind = -1.0;
	int32 Lane = -1;
	OsdsRaceStart::FormationSlot(0, 2, Behind, Lane);
	TestTrue(TEXT("the pole: the front row, inside"), Behind == 0.0 && Lane == 0);
	OsdsRaceStart::FormationSlot(1, 2, Behind, Lane);
	TestTrue(TEXT("second: the front row, outside"), Behind == 0.0 && Lane == 1);
	OsdsRaceStart::FormationSlot(5, 2, Behind, Lane);
	TestTrue(TEXT("sixth: the third row, outside"), Behind == 2.0 * OsdsRaceStart::RowGapM && Lane == 1);
	OsdsRaceStart::FormationSlot(5, 3, Behind, Lane);
	TestTrue(TEXT("sixth of rows of three: the second row, outside"), Behind == OsdsRaceStart::RowGapM && Lane == 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceStartRollTest, "OSDS.Gameplay.RaceStart.GreenInTheZone", StartTestFlags)
bool FOsdsRaceStartRollTest::RunTest(const FString& Parameters)
{
	const FOsdsStartPlan P = OvalPlan();
	// A clean start: pace speed to the zone, then the leader goes.
	{
		FOsdsRollingStart Roll;
		Roll.Reset(P);
		double ToLine = P.PaceDistanceM;
		TestTrue(TEXT("no fault on the pace lap"), Drive(Roll, ToLine, P.PaceMps, P.LightsOffM + 1.0) == EOsdsRollFault::None);
		TestTrue(TEXT("the pace car's lights are on"), Roll.ArePaceLightsOn());
		TestFalse(TEXT("no passing behind the pace car"), Roll.MayPass(false));
		Drive(Roll, ToLine, P.PaceMps, P.ZoneFromM + 1.0);
		TestTrue(TEXT("the lights go off before the zone"), Roll.GetPhase() == EOsdsRollPhase::LightsOff);
		Drive(Roll, ToLine, P.PaceMps, P.ZoneFromM - 5.0);
		TestTrue(TEXT("in the zone at pace speed: not yet green"), Roll.GetPhase() == EOsdsRollPhase::Zone);
		const EOsdsRollFault F = Roll.Update(ToLine - 1.0, P.PaceMps * 1.3, 1.0 / 60.0);
		TestTrue(TEXT("the leader's move in the zone is the green, and no fault"), Roll.IsGreen() && F == EOsdsRollFault::None);
		TestTrue(TEXT("passing from the green on an oval"), Roll.MayPass(false));
	}
	// The leader never goes: the green is declared at the end of the zone.
	{
		FOsdsRollingStart Roll;
		Roll.Reset(P);
		double ToLine = P.PaceDistanceM;
		Drive(Roll, ToLine, P.PaceMps, P.ZoneToM + 2.0);
		TestFalse(TEXT("still waiting inside the zone"), Roll.IsGreen());
		Drive(Roll, ToLine, P.PaceMps, P.ZoneToM - 2.0);
		TestTrue(TEXT("green at the end of the zone"), Roll.IsGreen());
	}
	// The leader goes before the zone: a fault, once.
	{
		FOsdsRollingStart Roll;
		Roll.Reset(P);
		double ToLine = P.PaceDistanceM;
		Drive(Roll, ToLine, P.PaceMps, P.LightsOffM - 10.0);
		TestTrue(TEXT("going before the zone is a fault"), Roll.Update(ToLine, P.PaceMps * 1.4, 1.0 / 60.0) == EOsdsRollFault::WentEarly);
		TestTrue(TEXT("told once"), Roll.Update(ToLine, P.PaceMps * 1.4, 1.0 / 60.0) == EOsdsRollFault::None);
		TestFalse(TEXT("and it is not the green"), Roll.IsGreen());
	}
	// The leader slows the field after the pace car has left: a fault after a second, not for a lift.
	{
		FOsdsRollingStart Roll;
		Roll.Reset(P);
		double ToLine = P.PaceDistanceM;
		Drive(Roll, ToLine, P.PaceMps, P.LightsOffM - 10.0);
		const double Slow = 0.5 * P.PaceMps;
		TestTrue(TEXT("half a second slow is a lift"), Drive(Roll, ToLine, Slow, ToLine - Slow * 0.5) == EOsdsRollFault::None);
		TestTrue(TEXT("over a second slow is a fault"), Drive(Roll, ToLine, Slow, ToLine - Slow * 0.8) == EOsdsRollFault::TooSlow);
	}
	// A road course: after the green a car may pass only once it is past the line.
	{
		FOsdsRollingStart Roll;
		Roll.Reset(OsdsRaceStart::Plan(EOsdsTrackKind::Road, EOsdsRaceCarClass::SportsCar, EOsdsStartChoice::Series, 3600.0, 2.238, TEXT("lagunaseca")));
		double ToLine = 1800.0;
		Drive(Roll, ToLine, 22.0, 0.0);
		TestTrue(TEXT("green"), Roll.IsGreen());
		TestFalse(TEXT("no passing before the line"), Roll.MayPass(false));
		TestTrue(TEXT("passing past the line"), Roll.MayPass(true));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceStartCautionTest, "OSDS.Gameplay.RaceStart.CautionLaps",
	StartTestFlags)

bool FOsdsRaceStartCautionTest::RunTest(const FString& Parameters)
{
	FOsdsCaution C;
	C.Reset(3, true);
	TestFalse(TEXT("a 3-lap race has no cautions"), C.MayCall(0));
	C.Reset(10, false);
	TestFalse(TEXT("no full-course caution on a road course"), C.MayCall(2));
	C.Reset(10, true);
	TestFalse(TEXT("none before the race is on"), C.MayCall(-1));
	TestFalse(TEXT("none on the last lap"), C.MayCall(9));
	TestTrue(TEXT("one on lap 3 of 10"), C.MayCall(2));
	C.Call(2);
	TestTrue(TEXT("out"), C.IsOut());
	TestTrue(TEXT("yellow first"), C.GetPhase() == EOsdsCautionPhase::Yellow);
	TestFalse(TEXT("no second caution while one is out"), C.MayCall(2));
	TestFalse(TEXT("still yellow at the first crossing"), C.OnLeaderLap(3));
	TestTrue(TEXT("one to go after the yellow laps"), C.OnLeaderLap(3 + FOsdsCaution::YellowLaps));
	TestTrue(TEXT("one to go"), C.GetPhase() == EOsdsCautionPhase::OneToGo);
	C.End();
	TestFalse(TEXT("green again"), C.IsOut());
	TestEqual(TEXT("one caution counted"), C.GetCount(), 1);

	FOsdsStartPlan Start = OsdsRaceStart::Plan(EOsdsTrackKind::Oval, EOsdsRaceCarClass::Road, EOsdsStartChoice::Series, 850.0, 0.526, TEXT("martinsville"));
	const FOsdsStartPlan Re = OsdsRaceStart::RestartPlan(Start, EOsdsRaceCarClass::StockCar, 850.0);
	TestEqual(TEXT("stock cars restart double file"), Re.Abreast, 2);
	TestEqual(TEXT("oval open-wheel cars restart single file"), OsdsRaceStart::RestartPlan(Start, EOsdsRaceCarClass::OvalOpenWheel, 850.0).Abreast, 1);
	TestEqual(TEXT("same pace as the start"), Re.PaceMps, Start.PaceMps);
	FOsdsRollingStart Roll;
	Roll.Reset(Re);
	Roll.Update(840.0, Re.PaceMps, 0.1);
	TestFalse(TEXT("the pace car's lights go off at the one-to-go crossing"), Roll.ArePaceLightsOn());
	return true;
}

#endif
