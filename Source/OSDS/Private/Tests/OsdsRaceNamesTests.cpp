// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsRaceControl.h"
#include "Gameplay/OsdsRaceSeries.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "World/OsdsTracks.h"

/*
 * No series' or event's name reaches the player (the menu, the HUD, a race message): the words shown are plain race styles
 * and shares of the full laps or hours. The rulebooks and the events stay in data/racing as sources.
 */
namespace
{
	constexpr EAutomationTestFlags NamesTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/** The first series word in a text (whole words, any case), or empty. */
	FString SeriesWordIn(const FString& Text)
	{
		static const TCHAR* Words[] = { TEXT("NASCAR"), TEXT("INDYCAR"), TEXT("IMSA"), TEXT("FIA"), TEXT("F1"), TEXT("SCCA"), TEXT("Formula One"),
			TEXT("Formula 1"), TEXT("WeatherTech"), TEXT("Cup Series"), TEXT("Grand Prix"), TEXT("Le Mans") };
		for (const TCHAR* W : Words)
		{
			const int32 Len = FCString::Strlen(W);
			for (int32 At = Text.Find(W, ESearchCase::IgnoreCase); At != INDEX_NONE; At = Text.Find(W, ESearchCase::IgnoreCase, ESearchDir::FromStart, At + 1))
			{
				const bool bStart = At == 0 || !FChar::IsAlnum(Text[At - 1]);
				const bool bEnd = At + Len >= Text.Len() || !FChar::IsAlnum(Text[At + Len]);
				if (bStart && bEnd) return W;
			}
		}
		return FString();
	}

	/** The real events' names, from the race data: "Daytona 500". */
	TArray<FString> EventNamesInTheData()
	{
		TArray<FString> Out;
		for (const FOsdsTrack& Track : OsdsTracks::All())
		{
			for (const FOsdsRaceEvent& E : OsdsRaceSeries::EventsAt(Track.Id)) if (!E.Name.IsEmpty()) Out.AddUnique(E.Name);
		}
		return Out;
	}

	/** Every message race control has for a race of these rules: green laps, cautions, the safety car, the VSC, the red flag, overtime, the finish. */
	TArray<FString> AllMessages(const FOsdsSeriesRules& Rules, bool bOval)
	{
		TArray<FString> Out;
		for (const int32 FirstLap : { 2, 16, 17, 19 })
		{
			for (const EOsdsNeutral Kind : { EOsdsNeutral::None, EOsdsNeutral::Caution, EOsdsNeutral::Vsc, EOsdsNeutral::Red })
			{
				FOsdsRaceLength Length;
				Length.Share = 1.0;
				Length.Laps = Length.FullLaps = 20;
				if (Rules.bStages) Length.StageEnds = Length.FullStageEnds = { 5, 18 };
				TArray<FOsdsRcCar> Cars;
				for (int32 i = 0; i < 4; ++i)
				{
					FOsdsRcCar C;
					C.Laps = i == 3 ? FirstLap - 1 : FirstLap;
					C.S = i == 3 ? 480.0 : 500.0 - 30.0 * i;
					C.SpeedMps = 40.0;
					C.PlanMps = 60.0;
					C.bPlayer = i == 3;
					C.Name = FString::Printf(TEXT("#%d"), i);
					Cars.Add(C);
				}
				FOsdsRaceControl Rc;
				Rc.Reset(Rules, Length, bOval, 1000.0, { 0, 1, 2, 3 }, 20.0);
				double Clock = 0.0;
				auto Step = [&](double Dt)
				{
					Clock += Dt;
					Rc.Update(Clock, Dt, Cars);
					for (const FOsdsRcEvent& E : Rc.TakeEvents()) if (!E.Text.IsEmpty()) Out.Add(E.Text);
				};
				Step(0.1);
				if (Kind != EOsdsNeutral::None) Rc.ForceNeutral(Kind, false, Cars, 2);
				for (const EOsdsPenalty P : { EOsdsPenalty::Time5, EOsdsPenalty::DriveThrough, EOsdsPenalty::StopGo, EOsdsPenalty::Tail, EOsdsPenalty::GiveBack }) Rc.PenaliseNow(3, P, TEXT("test"));
				if (Kind == EOsdsNeutral::Red) for (FOsdsRcCar& C : Cars) C.SpeedMps = 0.0;
				for (int32 i = 0; i < 40; ++i) Step(1.0);
				for (int32 L = 0; L < 5; ++L)
				{
					for (FOsdsRcCar& C : Cars) ++C.Laps;
					Step(1.0);
					if (Rc.IsLastLap()) Rc.Green(Clock);
				}
				// A car stopped beside the track: the local yellow and what follows it.
				Cars[1].bOff = true;
				Cars[1].SpeedMps = 0.0;
				for (int32 i = 0; i < 15; ++i) Step(1.0);
			}
		}
		return Out;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceNamesShownTest, "OSDS.Gameplay.RaceNames.NoSeriesOrEventNameIsShown", NamesTestFlags)
bool FOsdsRaceNamesShownTest::RunTest(const FString& Parameters)
{
	if (!TestTrue(TEXT("data/racing loads"), OsdsRaceSeries::EnsureLoaded())) return false;
	const TArray<FString> EventNames = EventNamesInTheData();
	TestTrue(TEXT("the events' names are still in the data, as sources"), EventNames.Num() > 40);

	auto Check = [&](const FString& Text)
	{
		const FString Word = SeriesWordIn(Text);
		if (!Word.IsEmpty()) AddError(FString::Printf(TEXT("'%s' shows the series name %s"), *Text, *Word));
		for (const FString& E : EventNames) if (Text.Contains(E)) AddError(FString::Printf(TEXT("'%s' shows the event name %s"), *Text, *E));
	};
	const EOsdsRaceCarClass Classes[] = { EOsdsRaceCarClass::StockCar, EOsdsRaceCarClass::OvalOpenWheel, EOsdsRaceCarClass::Formula, EOsdsRaceCarClass::SportsCar, EOsdsRaceCarClass::Road };
	const TCHAR* Expected[] = { TEXT("Stock car"), TEXT("Open-wheel"), TEXT("Formula"), TEXT("Sports car"), TEXT("Club") };
	int32 Messages = 0;
	for (int32 c = 0; c < UE_ARRAY_COUNT(Classes); ++c)
	{
		const FOsdsSeriesRules& Rules = OsdsRaceSeries::RulesFor(Classes[c]);
		TestEqual(TEXT("the race style's name"), Rules.Short, FString(Expected[c]));
		TestTrue(FString::Printf(TEXT("%s keeps its rulebook sources"), *Rules.Id), Rules.Cite.Num() > 0);
		Check(Rules.Name);
		Check(Rules.SafetyCarName);
		for (const FOsdsTrack& Track : OsdsTracks::All())
		{
			for (const int32 Percent : { 0, 5, 10, 25, 50, 100 })
			{
				for (const bool bOval : { true, false })
				{
					Check(OsdsRaceSeries::MenuNote(Rules, OsdsRaceSeries::Length(Rules, OsdsRaceSeries::EventsAt(Track.Id), OsdsRaceSeries::ReferenceOrder(), bOval, 4.0, Percent, 20)));
				}
			}
		}
		for (const bool bOval : { true, false }) for (const FString& Text : AllMessages(Rules, bOval)) { Check(Text); ++Messages; }
	}
	TestTrue(FString::Printf(TEXT("race control's messages were read (%d)"), Messages), Messages > 200);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceMessagesShortTest, "OSDS.Gameplay.RaceMessages.TextsAreShort", NamesTestFlags)
bool FOsdsRaceMessagesShortTest::RunTest(const FString& Parameters)
{
	if (!TestTrue(TEXT("data/racing loads"), OsdsRaceSeries::EnsureLoaded())) return false;
	TSet<FString> Texts;
	for (const EOsdsRaceCarClass Class : { EOsdsRaceCarClass::StockCar, EOsdsRaceCarClass::OvalOpenWheel, EOsdsRaceCarClass::Formula, EOsdsRaceCarClass::SportsCar, EOsdsRaceCarClass::Road })
	{
		for (const bool bOval : { true, false }) Texts.Append(AllMessages(OsdsRaceSeries::RulesFor(Class), bOval));
	}
	for (const FString& Text : Texts)
	{
		const FString Shown = Text.Replace(TEXT("{car}"), TEXT("the safety car"));
		AddInfo(Shown);
		TestTrue(FString::Printf(TEXT("'%s' is %d letters"), *Shown, Shown.Len()), Shown.Len() <= FOsdsRaceMessages::MaxLetters);
	}
	return Texts.Num() > 10;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceNamesLengthTest, "OSDS.Gameplay.RaceNames.LengthIsAShareOfTheFullRace", NamesTestFlags)
bool FOsdsRaceNamesLengthTest::RunTest(const FString& Parameters)
{
	FOsdsRaceLength L;
	L.Share = 0.1;
	L.Laps = 20;
	L.FullLaps = 200;
	TestEqual(TEXT("laps"), OsdsRaceSeries::ShownLength(L), FString(TEXT("10% of the full 200 laps")));
	L.Share = 1.0;
	TestEqual(TEXT("in full"), OsdsRaceSeries::ShownLength(L), FString(TEXT("The full 200 laps")));
	L.Share = 0.0;
	TestEqual(TEXT("one's own"), OsdsRaceSeries::ShownLength(L), FString(TEXT("Your own 20 laps")));
	FOsdsRaceLength H;
	H.Share = 0.25;
	H.FullHours = 12.0;
	H.TimeLimitS = 0.25 * 12.0 * 3600.0;
	TestEqual(TEXT("hours"), OsdsRaceSeries::ShownLength(H), FString(TEXT("25% of the full 12 hours")));
	H.FullHours = 2.667;
	TestEqual(TEXT("hours and minutes"), OsdsRaceSeries::ShownLength(H), FString(TEXT("25% of the full 2 hours 40 minutes")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceNamesSourceTest, "OSDS.Gameplay.RaceNames.NoSeriesNameInTheRaceCodesTexts", NamesTestFlags)
bool FOsdsRaceNamesSourceTest::RunTest(const FString& Parameters)
{
	if (!TestTrue(TEXT("data/racing loads"), OsdsRaceSeries::EnsureLoaded())) return false;
	const TArray<FString> EventNames = EventNamesInTheData();
	TestTrue(TEXT("the events' names are there to look for"), EventNames.Num() > 40);
	// Every text in the race, HUD and menu code, read from the source (a packaged game has none: nothing to check there).
	const FString Dir = FPaths::Combine(FPaths::GameSourceDir(), TEXT("OSDS/Private/Gameplay"));
	TArray<FString> Files;
	for (const TCHAR* Pattern : { TEXT("OsdsRace*.cpp"), TEXT("OsdsDriveHud*.cpp"), TEXT("OsdsHUD.cpp"), TEXT("OsdsPlayerController*.cpp"), TEXT("OsdsPauseMenu.cpp"), TEXT("OsdsStartScreen.cpp"),
		TEXT("OsdsMenuScene.cpp"), TEXT("OsdsUiPanel.cpp"), TEXT("OsdsAtlasUI.cpp"), TEXT("OsdsRoutePlanner.cpp"), TEXT("OsdsSeatUI.cpp"), TEXT("OsdsTuningUI.cpp") })
	{
		TArray<FString> Found;
		IFileManager::Get().FindFiles(Found, *FPaths::Combine(Dir, Pattern), true, false);
		Files.Append(Found);
	}
	if (Files.IsEmpty())
	{
		AddInfo(TEXT("no source here: not checked"));
		return true;
	}
	const FString Open = TEXT("TEXT(\"");
	for (const FString& File : Files)
	{
		TArray<FString> Lines;
		if (!FFileHelper::LoadFileToStringArray(Lines, *FPaths::Combine(Dir, File))) continue;
		for (int32 n = 0; n < Lines.Num(); ++n)
		{
			const FString& Line = Lines[n];
			// Ids in lower case ("nascar") are data keys. The log and the reason kept for it (FOsdsRaceLength::Why) may name a rulebook.
			if (Line.Contains(TEXT("UE_LOG")) || Line.Contains(TEXT("Out.Why ="))) continue;
			for (int32 At = Line.Find(Open, ESearchCase::CaseSensitive); At != INDEX_NONE; At = Line.Find(Open, ESearchCase::CaseSensitive, ESearchDir::FromStart, At + 1))
			{
				const int32 From = At + Open.Len();
				const int32 To = Line.Find(TEXT("\")"), ESearchCase::CaseSensitive, ESearchDir::FromStart, From);
				const FString Text = Line.Mid(From, To == INDEX_NONE ? MAX_int32 : To - From);
				const FString Word = SeriesWordIn(Text);
				if (!Word.IsEmpty() && !Text.Equals(Word.ToLower(), ESearchCase::CaseSensitive)) AddError(FString::Printf(TEXT("%s:%d: '%s' has the series name %s"), *File, n + 1, *Text, *Word));
				for (const FString& E : EventNames) if (Text.Contains(E)) AddError(FString::Printf(TEXT("%s:%d: '%s' has the event name %s"), *File, n + 1, *Text, *E));
			}
		}
	}
	return true;
}

#endif
