// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsMenuScene.h"
#include "Widgets/SWidget.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMenuSceneTest, "OSDS.UI.MenuScene",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsMenuSceneTest::RunTest(const FString& Parameters)
{
	const double Part = OsdsMenuScene::PartS;
	TestEqual(TEXT("it starts at dusk"), OsdsMenuScene::NightAt(0.0), 0.0);
	TestEqual(TEXT("then night"), OsdsMenuScene::NightAt(1.3 * Part), 1.0);
	TestEqual(TEXT("then dawn"), OsdsMenuScene::NightAt(2.3 * Part), 0.0);
	// No jumps: in the light, round the whole loop and over its end, and in the road.
	double WorstLight = 0.0, WorstTurn = 0.0, WorstRise = 0.0;
	for (double T = 0.0; T < 3.5 * Part; T += 1.0 / 60.0) WorstLight = FMath::Max(WorstLight, FMath::Abs(OsdsMenuScene::NightAt(T + 1.0 / 60.0) - OsdsMenuScene::NightAt(T)));
	for (double S = 0.0; S < 5000.0; S += 1.0)
	{
		WorstTurn = FMath::Max(WorstTurn, FMath::Abs(OsdsMenuScene::HeadingAt(S + 1.0) - OsdsMenuScene::HeadingAt(S)));
		WorstRise = FMath::Max(WorstRise, FMath::Abs(OsdsMenuScene::HeightAt(S + 1.0) - OsdsMenuScene::HeightAt(S)));
	}
	TestTrue(TEXT("the light never jumps"), WorstLight < 0.005);
	TestTrue(TEXT("the road bends no tighter than 200 m"), WorstTurn < 1.0 / 200.0);
	TestTrue(TEXT("and climbs no steeper than 5 %"), WorstRise < 0.05);
	const TSharedRef<SWidget> Scene = OsdsMenuScene::Make();
	TestTrue(TEXT("it takes no clicks from the menu"), Scene->GetVisibility() == EVisibility::HitTestInvisible);
	return true;
}

#endif
