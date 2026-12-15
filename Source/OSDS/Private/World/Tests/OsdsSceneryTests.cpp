// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "World/OsdsScenery.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags SceneryTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext
		| EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSceneryPolesTest, "OSDS.World.TileScenery.Poles", SceneryTestFlags)
bool FOsdsSceneryPolesTest::RunTest(const FString&)
{
	auto Spacing = [](const TCHAR* Class, bool bBuiltUp, double Width, double Roll, bool bCore = false)
	{
		OsdsScenery::FLineInput In;
		In.Class = Class; In.bBuiltUp = bBuiltUp; In.WidthM = Width; In.Roll = Roll; In.bUrbanCore = bCore;
		return OsdsScenery::PoleSpacingM(In);
	};
	TestEqual(TEXT("no line along a motorway"), Spacing(TEXT("motorway"), false, 12.0, 0.0), 0.0);
	TestEqual(TEXT("none on a ramp"), Spacing(TEXT("primary_link"), false, 6.0, 0.0), 0.0);
	TestEqual(TEXT("none among tall blocks"), Spacing(TEXT("minor"), true, 8.0, 0.0, true), 0.0);
	TestTrue(TEXT("a street's poles stand closer than a country road's"), Spacing(TEXT("minor"), true, 8.0, 0.1) < Spacing(TEXT("minor"), false, 7.0, 0.1));
	TestTrue(TEXT("a street has a line"), Spacing(TEXT("minor"), true, 8.0, 0.1) > 30.0);
	TestEqual(TEXT("some streets have none"), Spacing(TEXT("minor"), true, 8.0, 0.95), 0.0);
	TestEqual(TEXT("a wire meets its poles"), OsdsScenery::SagM(60.0, 0.0) + OsdsScenery::SagM(60.0, 1.0), 0.0);
	TestTrue(TEXT("and hangs lowest in the middle, under 2 % of the span"), OsdsScenery::SagM(60.0, 0.5) > OsdsScenery::SagM(60.0, 0.3) && OsdsScenery::SagM(60.0, 0.5) < 1.2);
	return true;
}

#endif
