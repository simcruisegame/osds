// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Live/OsdsLiveSaved.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace OsdsLiveSavedTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;
}

// Issue #285: live answers are saved once, and a review drive replays them without asking the services.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLiveSavedModeTest, "OSDS.Live.Saved.Mode", OsdsLiveSavedTest::Flags)
bool FOsdsLiveSavedModeTest::RunTest(const FString& Parameters)
{
	using namespace OsdsLiveSaved;
	TestTrue(TEXT("a player's game does not use saved answers"), FromCommandLine(TEXT("-OsdsWorld")).Mode == EMode::Off);
	const FOptions Record = FromCommandLine(TEXT("-OsdsWorld -OsdsLiveRecord=\"C:/w/my answers\" -unattended"));
	TestTrue(TEXT("record"), Record.Mode == EMode::Record);
	TestEqual(TEXT("its folder"), Record.Folder, FString(TEXT("C:/w/my answers")));
	TestTrue(TEXT("replay"), FromCommandLine(TEXT("-OsdsLiveReplay=C:/w/answers")).Mode == EMode::Replay);
	TestTrue(TEXT("with both, nothing is asked"), FromCommandLine(TEXT("-OsdsLiveRecord=C:/a -OsdsLiveReplay=C:/a")).Mode == EMode::Replay);
	TestTrue(TEXT("-OsdsNoLive wins"), FromCommandLine(TEXT("-OsdsNoLive -OsdsLiveRecord=C:/a")).Mode == EMode::Off);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLiveSavedAnswersTest, "OSDS.Live.Saved.Answers", OsdsLiveSavedTest::Flags)
bool FOsdsLiveSavedAnswersTest::RunTest(const FString& Parameters)
{
	using namespace OsdsLiveSaved;
	const FString Folder = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Tests/LiveSaved")));
	IFileManager::Get().DeleteDirectory(*Folder, false, true);
	const FDateTime Old(2026, 12, 20, 12, 0, 0), New(2026, 12, 21, 12, 0, 0);
	TestTrue(TEXT("saved"), Save(Folder, FileName(TEXT("weather"), 25.78, -80.13, Old), TEXT("{\"a\":1}")));
	TestTrue(TEXT("a newer one"), Save(Folder, FileName(TEXT("weather"), 25.78, -80.13, New), TEXT("{\"a\":2}")));
	TestTrue(TEXT("the roads"), Save(Folder, FileName(TEXT("roads"), 25.78, -80.13, Old), TEXT("{}")));
	TestTrue(TEXT("the gauges"), Save(Folder, FileName(TEXT("tide-stations"), 25.78, -80.13, Old), TEXT("{}")));
	FFileHelper::SaveStringToFile(TEXT("{}"), *(Folder / TEXT("notes.json")));

	const TArray<FAnswer> All = List(Folder);
	TestEqual(TEXT("four answers, no half-written file and no other file"), All.Num(), 4);
	const FAnswer* Here = Nearest(All, TEXT("weather"), 25.781, -80.131);
	if (!TestNotNull(TEXT("weather for a start a few metres off"), Here)) return false;
	TestTrue(TEXT("the newer of the two"), Here->Utc == New);
	FString Body;
	TestTrue(TEXT("it reads back"), FFileHelper::LoadFileToString(Body, *(Folder / Here->File)) && Body == TEXT("{\"a\":2}"));

	// 0.01 deg of latitude is 1.1 km.
	TestNotNull(TEXT("weather holds 3 km on"), Nearest(All, TEXT("weather"), 25.81, -80.13));
	TestNull(TEXT("not 11 km on"), Nearest(All, TEXT("weather"), 25.88, -80.13));
	TestNull(TEXT("the traffic counts of 3 km back are another box"), Nearest(All, TEXT("roads"), 25.81, -80.13));
	TestNotNull(TEXT("the list of tide gauges is for the whole country"), Nearest(All, TEXT("tide-stations"), 47.6, -122.3));
	TestNull(TEXT("a feed that was never saved"), Nearest(All, TEXT("air"), 25.78, -80.13));

	TestTrue(TEXT("a read answer is kept"), IsWorthKeeping(TEXT("roads"), TEXT("{\"features\":[]}"), true));
	TestFalse(TEXT("an error of the road service is not"), IsWorthKeeping(TEXT("roads"), TEXT("{\"error\":{\"code\":500}}"), false));
	TestTrue(TEXT("no sea inland is an answer"), IsWorthKeeping(TEXT("sea"), TEXT("{\"current\":{\"wave_height\":null}}"), false));
	TestFalse(TEXT("an error page is not"), IsWorthKeeping(TEXT("sea"), TEXT("<html>busy</html>"), false));
	IFileManager::Get().DeleteDirectory(*Folder, false, true);
	return true;
}

#endif
