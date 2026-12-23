// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsFeatures.h"
#include "HAL/IConsoleManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFeaturesPlanesTest, "OSDS.Gameplay.Features.PlaneCredit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsFeaturesPlanesTest::RunTest(const FString&)
{
	// The switch the plane feed reads (OsdsLiveWorldSubsystem.cpp). The credit read another name, which nothing made.
	IConsoleVariable* Planes = IConsoleManager::Get().FindConsoleVariable(TEXT("sc.Feature.Planes"));
	if (!TestNotNull(TEXT("the plane switch"), Planes)) return false;
	const int32 Was = Planes->GetInt();
	Planes->SetWithCurrentPriority(1);
	TestTrue(TEXT("planes on: their credit shows"), OsdsFeatures::IsAircraftEnabled());
	Planes->SetWithCurrentPriority(0);
	TestFalse(TEXT("planes off: no credit"), OsdsFeatures::IsAircraftEnabled());
	Planes->SetWithCurrentPriority(Was);
	return true;
}

#endif
