// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Framework/Application/SlateApplication.h"
#include "Gameplay/OsdsAtlasUI.h"
#include "Gameplay/OsdsLogbook.h"
#include "Gameplay/OsdsStartScreen.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace OsdsStartScreenTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	void Press(SWidget& Widget, const FKey& Key)
	{
		Widget.OnKeyDown(FGeometry(), FKeyEvent(Key, FModifierKeysState(), 0, false, 0, 0));
	}

	/** A PowerShell script without its <# #> blocks and whole-line # comments: words about -game start nothing. */
	FString WithoutComments(const FString& Script)
	{
		TArray<FString> Lines;
		Script.ParseIntoArrayLines(Lines);
		FString Out;
		bool bBlock = false;
		for (const FString& Line : Lines)
		{
			const FString T = Line.TrimStart();
			if (T.StartsWith(TEXT("<#"))) bBlock = true;
			if (!bBlock && !T.StartsWith(TEXT("#"))) Out += Line + TEXT("\n");
			if (T.Contains(TEXT("#>"))) bBlock = false;
		}
		return Out;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStartScreenWhenTest, "OSDS.UI.StartScreen.WhenShown", OsdsStartScreenTest::Flags)
bool FOsdsStartScreenWhenTest::RunTest(const FString&)
{
	// A person's launches: the packaged game, and the project opened as a game.
	for (const TCHAR* Line : {
		TEXT(""),
		TEXT("OSDS"),
		TEXT("../../../OSDS/OSDS.uproject"),
		TEXT("\"C:/Games/my-osds-folder/OSDS/Binaries/Win64/OSDS.exe\""),
		TEXT("-windowed -ResX=1600 -ResY=900"),
		TEXT("\"D:/osds/OSDS.uproject\" /Engine/Maps/Entry -game -windowed -ResX=1600 -ResY=900 -log") })
	{
		TestTrue(FString::Printf(TEXT("shown for: %s"), Line), OsdsStartScreen::WantsFor(Line));
	}
	// The command lines the repository's scripts build (scripts/*.ps1 and docs/unreal-building.md).
	const TPair<const TCHAR*, const TCHAR*> Scripts[] = {
		{ TEXT("check"), TEXT("\"C:/w/OSDS.uproject\" \"-ExecCmds=Automation RunTests OSDS;Quit\" -unattended -nopause -nullrhi -nosound -nosplash \"-testexit=Automation Test Queue Empty\"") },
		{ TEXT("cockpit-review"), TEXT("\"C:/w/OSDS.uproject\" -game -OsdsWorld -OsdsBundledStart -OsdsNoLive -OsdsNoNeural -OsdsGraphics=ultra -OsdsCockpitTest -unattended -log -RenderOffScreen") },
		{ TEXT("drive-robot"), TEXT("\"C:/w/OSDS.uproject\" -game -OsdsWorld -OsdsBundledStart -OsdsCar=nb2001 -OsdsDriveTest -OsdsDriveTestPad -windowed") },
		{ TEXT("framecheck"), TEXT("\"C:/w/OSDS.uproject\" -game -OsdsWorld -OsdsPreflight -OsdsPreflightNoFrames -windowed -nosplash -unattended -OsdsTrack=lagunaseca") },
		{ TEXT("framecheck -Exe"), TEXT("-OsdsWorld -OsdsNoLive -OsdsPreflight -windowed -nosplash -unattended -OsdsWorld") },
		{ TEXT("hud-shots"), TEXT("\"C:/w/OSDS.uproject\" -game -OsdsWorld -OsdsBundledStart -OsdsHudShots=C:/out -unattended") },
		{ TEXT("map-shots"), TEXT("\"C:/w/OSDS.uproject\" -game -OsdsWorld -OsdsStart=25.7,-80.1 \"-OsdsStartRoad=Ocean Drive\" -OsdsMapShots=C:/out") },
		{ TEXT("latency-check"), TEXT("\"C:/w/OSDS.uproject\" -game -OsdsWorld -OsdsLatencyProbe -dpcvars=osds.FrameCap=60 -windowed") },
		{ TEXT("launch-review"), TEXT("\"C:/w/OSDS.uproject\" -game -OsdsWorld -log -OsdsPreflight -OsdsReview -Windowed -OsdsWindowRes=1920x1080") },
		{ TEXT("launch-review -GameExe"), TEXT("-OsdsWorld -OsdsNoLive -OsdsPreflight -nosplash -unattended") },
		{ TEXT("material-sheet"), TEXT("\"C:/w/OSDS.uproject\" -game -windowed -nosplash -unattended -OsdsStart=40.1,-96.2 -OsdsDriveCapture \"-ExecCmds=osds.Traffic.Cars 0\"") },
		{ TEXT("realism"), TEXT("\"C:/w/OSDS.uproject\" -game -windowed -nosplash -unattended -OsdsDriveCapture -OsdsRealismPose=a,1,2,3,4") },
		{ TEXT("pad-review"), TEXT("\"C:/w/OSDS.uproject\" -game -OsdsWorld \"-OsdsPadReview=C:/out\" -unattended") },
		{ TEXT("playtest"), TEXT("-RenderOffscreen -windowed -ResX=640 -ResY=360 -unattended -nopause -nosplash -OsdsShellSelfTest") },
		{ TEXT("release"), TEXT("-OsdsShellSelfTest -OsdsGraphics=ultra -RenderOffScreen -unattended") },
		{ TEXT("preflight"), TEXT("\"C:/w/OSDS.uproject\" -game -log -OsdsWorld -OsdsPreflight -OsdsViewCheck -OsdsReview -unattended") },
		{ TEXT("replay-compare"), TEXT("\"C:/w/OSDS.uproject\" -game -OsdsWorld -OsdsRealCar -OsdsReplayInput=a.json -OsdsReplayOut=b.csv -windowed") },
		{ TEXT("viewcheck"), TEXT("\"C:/w/OSDS.uproject\" -game -OsdsWorld -OsdsViewCheck -OsdsViewCheckQuit -unattended -log") },
		{ TEXT("carla-prop-sheets"), TEXT("\"C:/w/PropSheets.uproject\" -RenderOffScreen -unattended -nosplash -NoSound") },
		{ TEXT("package"), TEXT("\"C:/w/OSDS.uproject\" -run=OsdsBuildWorldMaterials -unattended -nop4") },
		{ TEXT("editor.ps1 -game"), TEXT("\"C:/w/OSDS.uproject\" -game -NoLiveCoding -unattended") },
		{ TEXT("dev start"), TEXT("\"C:/w/OSDS.uproject\" /Engine/Maps/Entry -game -windowed -OsdsWorld") },
		{ TEXT("turntable"), TEXT("\"C:/w/OSDS.uproject\" \"/Engine/Maps/Entry?game=/Script/OSDS.OsdsTurntableGameMode\" -game -windowed -OsdsTurntable=nb1999") },
		{ TEXT("lighting lab"), TEXT("\"C:/w/OSDS.uproject\" -game -OsdsLab -OsdsLat=25.7 -OsdsLon=-80.1") },
	};
	for (const TPair<const TCHAR*, const TCHAR*>& S : Scripts) TestFalse(FString::Printf(TEXT("not shown for %s"), S.Key), OsdsStartScreen::WantsFor(S.Value));
	// Each flag alone, as a person might type it.
	for (const TCHAR* One : { TEXT("-OsdsStart=25.7,-80.1"), TEXT("-OsdsWorld"), TEXT("-osdsworld"), TEXT("-OsdsTrack=daytona"), TEXT("-OsdsRace=3"), TEXT("-OsdsCar=mustang65"), TEXT("-OsdsRandomStart"),
		TEXT("-OsdsDriveTest"), TEXT("-OsdsUiShots=C:/out"), TEXT("-OsdsSportJet"), TEXT("-OsdsNoWorld"), TEXT("-unattended"), TEXT("-nullrhi"), TEXT("-RenderOffScreen"), TEXT("--OsdsWorld"), TEXT("\"-OsdsStartRoad=Ocean Drive\"") })
	{
		TestFalse(FString::Printf(TEXT("not shown for %s"), One), OsdsStartScreen::WantsFor(One));
		TestFalse(FString::Printf(TEXT("nor after the project for %s"), One), OsdsStartScreen::WantsFor(FString(TEXT("\"C:/w/OSDS.uproject\" -game ")) + One));
	}
	TestFalse(TEXT("not in this automation run"), OsdsStartScreen::WantsNow());
	return true;
}

/**
 * Every script in scripts/ that starts the game: the flags it passes hold at least one that hides the
 * screen, so a new script cannot be caught out.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStartScreenScriptsTest, "OSDS.UI.StartScreen.EveryScript", OsdsStartScreenTest::Flags)
bool FOsdsStartScreenScriptsTest::RunTest(const FString&)
{
	using namespace OsdsStartScreenTest;
	const FString Dir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("scripts"));
	TArray<FString> Names;
	IFileManager::Get().FindFiles(Names, *(Dir / TEXT("*.ps1")), true, false);
	int32 Launchers = 0;
	for (const FString& Name : Names)
	{
		// The helper tests only quote the other scripts.
		FString Text;
		if (Name == TEXT("Test-Helpers.ps1") || !FFileHelper::LoadFileToString(Text, *(Dir / Name))) continue;
		Text = WithoutComments(Text);
		if (!Text.Contains(TEXT("-game'")) && !Text.Contains(TEXT(" -game "))) continue;
		++Launchers;
		TestTrue(FString::Printf(TEXT("%s starts the game with a flag that hides the start screen"), *Name),
			Text.Contains(TEXT("-unattended")) || Text.Contains(TEXT("-OsdsWorld")) || Text.Contains(TEXT("editor.ps1")));
	}
	TestTrue(FString::Printf(TEXT("scripts that start the game found (%d)"), Launchers), Launchers >= 8);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStartScreenPadOnlyTest, "OSDS.UI.StartScreen.PadOnly", OsdsStartScreenTest::Flags)
bool FOsdsStartScreenPadOnlyTest::RunTest(const FString&)
{
	using namespace OsdsStartScreenTest;
	if (!FSlateApplication::IsInitialized())
	{
		AddWarning(TEXT("No Slate application: the pad test needs one"));
		return true;
	}
	const TArray<OsdsStartScreen::FRow> FirstRun = OsdsStartScreen::Rows(FString(), TEXT("Car"));
	const TArray<OsdsStartScreen::FRow> Rows = OsdsStartScreen::Rows(TEXT("Ocean Drive"), TEXT("Car"));
	TestEqual(TEXT("first run: the first row is Drive"), FirstRun[0].Item.Title, FString(TEXT("Drive")));
	TestEqual(TEXT("after a drive: Continue"), Rows[0].Item.Title, FString(TEXT("Continue")));
	TestTrue(TEXT("with the place and the car"), Rows[0].Item.Note.Contains(TEXT("Ocean Drive")) && Rows[0].Item.Note.Contains(TEXT("Car")));
	for (int32 i = 1; i < Rows.Num(); ++i) TestTrue(TEXT("the rows keep the order of the plan"), Rows[i].Row > Rows[i - 1].Row);

	// Pad alone, then keyboard alone: every row is reached and chosen, and the first needs one press.
	for (const bool bPad : { true, false })
	{
		const FKey Down = bPad ? EKeys::Gamepad_DPad_Down : EKeys::Down, Accept = bPad ? EKeys::Gamepad_FaceButton_Bottom : EKeys::Enter;
		TArray<EOsdsStartRow> Chosen;
		int32 Back = 0;
		const TSharedRef<SOsdsListMenu> Screen = OsdsStartScreen::Build(Rows, EOsdsStartRow::Continue, bPad, [&](EOsdsStartRow R) { Chosen.Add(R); }, [&]() { ++Back; });
		Press(*Screen, Accept);
		TestTrue(TEXT("one press starts the drive (Continue)"), Chosen.Num() == 1 && Chosen[0] == EOsdsStartRow::Continue);
		for (int32 i = 1; i < Rows.Num(); ++i)
		{
			Press(*Screen, Down);
			Press(*Screen, Accept);
			TestTrue(FString::Printf(TEXT("%s reaches %s"), bPad ? TEXT("the pad") : TEXT("the keyboard"), *Rows[i].Item.Title), Chosen.Num() == i + 1 && Chosen.Last() == Rows[i].Row);
		}
		Press(*Screen, Down);
		TestEqual(TEXT("Down from the last row comes round"), Screen->GetSelected(), 0);
		Press(*Screen, bPad ? EKeys::Gamepad_FaceButton_Right : EKeys::Escape);
		TestEqual(TEXT("B or Esc is heard"), Back, 1);
	}

	// Coming back from a screen: on the row that opened it.
	const TSharedRef<SOsdsListMenu> Again = OsdsStartScreen::Build(Rows, EOsdsStartRow::Settings, true, [](EOsdsStartRow) {}, []() {});
	TestTrue(TEXT("back on Settings"), Rows[Again->GetSelected()].Row == EOsdsStartRow::Settings);

	TestTrue(TEXT("Settings can turn the screen off"), SOsdsPauseMenu::Rows(3).ContainsByPredicate([](const SOsdsPauseMenu::FRowInfo& R) { return R.Row == EOsdsMenuRow::StartScreen; }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStartScreenLastPlaceTest, "OSDS.UI.StartScreen.LastPlace", OsdsStartScreenTest::Flags)
bool FOsdsStartScreenLastPlaceTest::RunTest(const FString&)
{
	FOsdsLogbook Book, Again;
	TestFalse(TEXT("no place on the first run"), Book.GetLastPlace().IsSet());
	Book.SetLastPlace({ TEXT("Ocean Drive, Miami Beach"), FString(), -80.1307, 25.7800, 12.0 });
	TestTrue(TEXT("a new place is saved"), Book.IsSaveDue(1.0e6));
	TestTrue(TEXT("reads back"), Again.FromJson(Book.ToJson()) && Again.GetLastPlace().IsSet());
	if (!Again.GetLastPlace().IsSet()) return false;
	TestEqual(TEXT("title"), Again.GetLastPlace()->Title, FString(TEXT("Ocean Drive, Miami Beach")));
	TestNearlyEqual(TEXT("longitude"), Again.GetLastPlace()->Lon, -80.1307, 1.0e-6);
	TestNearlyEqual(TEXT("latitude"), Again.GetLastPlace()->Lat, 25.7800, 1.0e-6);
	TestNearlyEqual(TEXT("heading"), Again.GetLastPlace()->BearingDeg, 12.0, 0.1);
	// Standing still does not write the file again.
	Again.SetLastPlace({ TEXT("Ocean Drive, Miami Beach"), FString(), -80.13071, 25.7800, 12.0 });
	TestFalse(TEXT("a metre is not a new place"), Again.IsSaveDue(1.0e6));
	for (const TCHAR* Bad : { TEXT("{\"version\":1,\"last_place\":{\"lat\":95,\"lon\":0}}"), TEXT("{\"version\":1,\"last_place\":{\"lat\":10}}"), TEXT("{\"version\":1,\"last_place\":7}") })
	{
		FOsdsLogbook B;
		TestTrue(TEXT("a bad place: no place, the rest is read"), B.FromJson(Bad) && !B.GetLastPlace().IsSet());
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
