// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsTyreMarks.h"
#include "Vehicle/OsdsSurfaceKind.h"
#include "Vehicle/OsdsVehicleTelemetry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTyreMarksDarknessTest, "OSDS.Gameplay.TyreMarks.Darkness",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsTyreMarksDarknessTest::RunTest(const FString&)
{
	FOsdsWheelTelemetry Wheel;
	Wheel.bContact = true;
	Wheel.LoadN = 3500.0;
	Wheel.PeakSlipRatio = 0.1;
	Wheel.SurfaceKind = static_cast<uint8>(EOsdsSurfaceKind::Asphalt);
	auto Dark = [&](double Ratio, double Angle, double Speed = 20.0)
	{
		Wheel.SlipRatio = Ratio;
		Wheel.SlipAngleDeg = Angle;
		return UOsdsTyreMarks::Darkness(Wheel, Speed);
	};
	TestEqual(TEXT("a rolling tyre leaves nothing"), Dark(0.01, 0.5), 0.0);
	TestEqual(TEXT("hard driving at the grip peak leaves nothing"), Dark(0.09, 2.0), 0.0);
	TestTrue(TEXT("a locked wheel leaves a dark mark"), Dark(-1.0, 0.0) > 0.8);
	TestTrue(TEXT("a wheel spinning on the spot leaves a dark mark"), Dark(3.0, 0.0, 0.2) > 0.8);
	TestTrue(TEXT("a sideways slide leaves a mark"), Dark(0.0, 20.0) > 0.4);
	TestTrue(TEXT("more slide, darker"), Dark(0.0, 20.0) > Dark(0.0, 13.0));
	TestEqual(TEXT("a parked car leaves nothing"), Dark(0.3, 12.0, 0.0), 0.0);
	Wheel.SurfaceKind = static_cast<uint8>(EOsdsSurfaceKind::Grass);
	TestEqual(TEXT("no rubber on grass"), Dark(-1.0, 0.0), 0.0);
	Wheel.SurfaceKind = static_cast<uint8>(EOsdsSurfaceKind::Asphalt);
	Wheel.bContact = false;
	TestEqual(TEXT("no rubber from a wheel in the air"), Dark(-1.0, 0.0), 0.0);
	return true;
}

#endif
