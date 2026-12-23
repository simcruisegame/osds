// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "OsdsBeingScenes.h"

IMPLEMENT_COMPLEX_AUTOMATION_TEST(FOsdsBeingBrainTest, "OSDS.World.Beings", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
	EAutomationTestFlags::EngineFilter)

void FOsdsBeingBrainTest::GetTests(TArray<FString>& OutBeautifiedNames, TArray<FString>& OutTestCommands) const
{
	for (const OsdsBeingScenes::FScene& Scene : OsdsBeingScenes::Scenes())
	{
		OutBeautifiedNames.Add(ANSI_TO_TCHAR(Scene.Name));
		OutTestCommands.Add(ANSI_TO_TCHAR(Scene.Name));
	}
}

bool FOsdsBeingBrainTest::RunTest(const FString& Parameters)
{
	for (const OsdsBeingScenes::FScene& Scene : OsdsBeingScenes::Scenes())
	{
		if (Parameters != ANSI_TO_TCHAR(Scene.Name)) continue;
		for (const OsdsBeingScenes::FCheck& Check : Scene.Run())
		{
			const FString What = ANSI_TO_TCHAR(Check.What.c_str());
			AddInfo(What);
			TestTrue(What, Check.bOk);
		}
		return true;
	}
	AddError(FString::Printf(TEXT("no scene %s"), *Parameters));
	return false;
}

#endif // WITH_DEV_AUTOMATION_TESTS
