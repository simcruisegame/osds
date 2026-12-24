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
 * No real series' or event's name is in the race data or reaches the player (the menu, the HUD, a race message): the races have
 * our own names ("Flapjack 200"), the rules are called by the kind of car, and a source says which kind of racing it is from.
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

	/** Our own names of the races, from the race data. */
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
	TestTrue(TEXT("the races have names"), EventNames.Num() > 40);
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		TSet<FString> Here;
		for (const FOsdsRaceEvent& E : OsdsRaceSeries::EventsAt(Track.Id))
		{
			bool bTwice = false;
			Here.Add(E.Name, &bTwice);
			TestTrue(FString::Printf(TEXT("%s: '%s' is a name of its own"), *Track.Id, *E.Name), !E.Name.IsEmpty() && !bTwice);
			TestTrue(FString::Printf(TEXT("%s: '%s' says what its numbers come from"), *Track.Id, *E.Name), !E.Source.IsEmpty() && !E.Source.Contains(TEXT("http")));
			for (const FString& Text : { E.Name, E.Source, E.StageSource }) TestTrue(FString::Printf(TEXT("no series word in '%s'"), *Text), SeriesWordIn(Text).IsEmpty());
		}
	}

	auto Check = [&](const FString& Text)
	{
		const FString Word = SeriesWordIn(Text);
		if (!Word.IsEmpty()) AddError(FString::Printf(TEXT("'%s' shows the series name %s"), *Text, *Word));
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
		for (const TPair<FString, FString>& Cite : Rules.Cite) Check(Cite.Value);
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
	TestEqual(TEXT("whole seconds"), FOsdsRaceControl::SecondsText(5.0), FString(TEXT("5")));
	TestEqual(TEXT("part of a second is not rounded away"), FOsdsRaceControl::SecondsText(13.5), FString(TEXT("13.5")));
	TestEqual(TEXT("rounds to the next whole second"), FOsdsRaceControl::SecondsText(29.98), FString(TEXT("30")));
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
	FOsdsSeriesRules Rules;
	Rules.Short = TEXT("Stock car");
	FOsdsRaceLength Own;
	Own.Share = 0.1;
	Own.Laps = 20;
	Own.FullLaps = 200;
	Own.EventName = TEXT("Flapjack 200");
	TestEqual(TEXT("another race's name is not said"), OsdsRaceSeries::MenuNote(Rules, Own), FString(TEXT("Stock car rules. 10% of the full 200 laps. Choose it to change it.")));
	Own.bOwnEvent = true;
	TestEqual(TEXT("this race's is"), OsdsRaceSeries::MenuNote(Rules, Own), FString(TEXT("Stock car rules. Flapjack 200: 10% of the full 200 laps. Choose it to change it.")));
	TestEqual(TEXT("hours and minutes"), OsdsRaceSeries::ShownLength(H), FString(TEXT("25% of the full 2 hours 40 minutes")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceNamesSourceTest, "OSDS.Gameplay.RaceNames.NoSeriesNameInTheRaceCodesTexts", NamesTestFlags)
bool FOsdsRaceNamesSourceTest::RunTest(const FString& Parameters)
{
	if (!TestTrue(TEXT("data/racing loads"), OsdsRaceSeries::EnsureLoaded())) return false;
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
			for (int32 At = Line.Find(Open, ESearchCase::CaseSensitive); At != INDEX_NONE; At = Line.Find(Open, ESearchCase::CaseSensitive, ESearchDir::FromStart, At + 1))
			{
				const int32 From = At + Open.Len();
				const int32 To = Line.Find(TEXT("\")"), ESearchCase::CaseSensitive, ESearchDir::FromStart, From);
				const FString Text = Line.Mid(From, To == INDEX_NONE ? MAX_int32 : To - From);
				const FString Word = SeriesWordIn(Text);
				if (!Word.IsEmpty()) AddError(FString::Printf(TEXT("%s:%d: '%s' has the series name %s"), *File, n + 1, *Text, *Word));
			}
		}
	}
	return true;
}

#endif
