// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "World/OsdsWorldBuildView.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWorldBuildViewTest, "OSDS.World.BuildView.Layers", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsWorldBuildViewTest::RunTest(const FString& Parameters)
{
	using namespace OsdsWorldBuild;
	TestEqual(TEXT("loading: the whole place"), LayersAt(-30.0, 2.5), LayerCount);
	TestEqual(TEXT("just before the film: the ground alone"), LayersAt(-1.0, 2.5), 1);
	TestEqual(TEXT("first frame"), LayersAt(0.0, 2.5), 1);
	TestEqual(TEXT("one step on"), LayersAt(2.5, 2.5), 2);
	TestEqual(TEXT("the last layer"), LayersAt(15.0, 2.5), LayerCount);
	TestEqual(TEXT("and it stays"), LayersAt(500.0, 2.5), LayerCount);
	TestEqual(TEXT("no film step: everything"), LayersAt(3.0, 0.0), LayerCount);
	for (int32 i = 0; i < LayerCount; ++i)
	{
		TestTrue(TEXT("a title"), FCString::Strlen(Title(static_cast<EOsdsBuildLayer>(i))) > 0);
		TestTrue(TEXT("a source"), FCString::Strlen(Source(static_cast<EOsdsBuildLayer>(i))) > 0);
	}
	return true;
}

#endif
