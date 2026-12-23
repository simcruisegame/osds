// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Framework/Application/SlateApplication.h"
#include "Gameplay/OsdsQuickRace.h"
#include "Gameplay/OsdsRaceLaps.h"
#include "Gameplay/OsdsRaceMenu.h"
#include "Gameplay/OsdsRaceSeries.h"
#include "Gameplay/OsdsRaceSubsystem.h"
#include "HAL/IConsoleManager.h"
#include "World/OsdsTracks.h"

namespace OsdsRaceLapsTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

/** 1 lap to the full distance, one way and the other. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceLapsChoicesTest, "OSDS.Gameplay.RaceLaps.OneToFull", OsdsRaceLapsTest::Flags)
bool FOsdsRaceLapsChoicesTest::RunTest(const FString&)
{
	for (const int32 Full : { 1, 2, 5, 11, 32, 55, 200, 500, 1000 })
	{
		const TArray<int32> All = OsdsRaceLaps::Choices(Full, 32);
		TestEqual(TEXT("from 1 lap"), All[0], 1);
		TestEqual(TEXT("to the full distance"), All.Last(), Full);
		for (int32 i = 1; i < All.Num(); ++i) TestTrue(TEXT("each more than the last"), All[i] > All[i - 1]);
		TestTrue(FString::Printf(TEXT("%d laps: few enough steps (%d)"), Full, All.Num()), All.Num() <= 50);
		if (Full > 32) TestTrue(TEXT("the race's own laps are offered"), All.Contains(32));
		int32 Now = 1, Steps = 0;
		while (Now < Full && Steps < 100) { Now = OsdsRaceLaps::Step(Now, Full, 32, 1, false); ++Steps; }
		TestEqual(TEXT("up to the full distance"), Now, Full);
		TestEqual(TEXT("held there"), OsdsRaceLaps::Step(Now, Full, 32, 1, false), Full);
		TestEqual(TEXT("or round to 1"), OsdsRaceLaps::Step(Now, Full, 32, 1, true), 1);
		while (Now > 1 && Steps < 200) { Now = OsdsRaceLaps::Step(Now, Full, 32, -1, false); ++Steps; }
		TestEqual(TEXT("and down to 1"), Now, 1);
	}
	TestEqual(TEXT("a number between two choices goes to the next"), OsdsRaceLaps::Step(33, 500, 32, 1, false), 35);
	TestEqual(TEXT("and to the one before"), OsdsRaceLaps::Step(33, 500, 32, -1, false), 32);

	TestEqual(TEXT("one lap"), OsdsRaceLaps::Text(1, 0.4), FString(TEXT("1 lap · about 1 min")));
	TestEqual(TEXT("minutes"), OsdsRaceLaps::Text(20, 16.2), FString(TEXT("20 laps · about 16 min")));
	TestEqual(TEXT("hours"), OsdsRaceLaps::Text(200, 165.0), FString(TEXT("200 laps · about 2 h 45 min")));
	TestEqual(TEXT("not known"), OsdsRaceLaps::Text(20, 0.0), FString(TEXT("20 laps")));
	TestEqual(TEXT("10 laps of 60 s, and a minute before"), OsdsRaceLaps::Minutes(10, 60.0, 60.0), 1.0 + 10.0 * OsdsRaceLaps::RaceLapFactor, 1.0e-6);
	return true;
}

/** Every kind of race takes the player's laps: a race in laps with stages, a quick race, and a race to a time. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceLapsApplyTest, "OSDS.Gameplay.RaceLaps.EveryRace", OsdsRaceLapsTest::Flags)
bool FOsdsRaceLapsApplyTest::RunTest(const FString&)
{
	if (!TestTrue(TEXT("data/racing loads"), OsdsRaceSeries::EnsureLoaded())) return false;
	const FOsdsSeriesRules& Stock = OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::StockCar);
	const FOsdsRaceLength Tenth = OsdsRaceSeries::Length(Stock, OsdsRaceSeries::EventsAt(TEXT("bristol")), OsdsRaceSeries::ReferenceOrder(), true, 0.533 * 1.609344, 10, 0);
	FOsdsRaceLength L = Tenth;
	OsdsRaceLaps::Apply(L, 0);
	TestTrue(TEXT("nothing chosen: as it was"), L.Laps == Tenth.Laps && L.Share == Tenth.Share && L.StageEnds == Tenth.StageEnds);
	OsdsRaceLaps::Apply(L, 100);
	TestTrue(TEXT("100 laps with stages"), L.Laps == 100 && !L.IsTimed() && L.StageEnds.Num() > 0 && L.StageEnds.Last() < 100);
	OsdsRaceLaps::Apply(L, 1);
	TestTrue(TEXT("1 lap has none"), L.Laps == 1 && L.StageEnds.IsEmpty());
	OsdsRaceLaps::Apply(L, 900);
	TestEqual(TEXT("the full distance is the most"), L.Laps, 500);

	if (const FOsdsQuickRace* Quick = OsdsQuickRace::Find(TEXT("bristol-ten")))
	{
		L = Tenth;
		OsdsRaceLaps::Apply(L, 0, Quick);
		TestEqual(TEXT("the quick race's own laps"), L.Laps, 32);
		L = Tenth;
		OsdsRaceLaps::Apply(L, 5, Quick);
		TestTrue(TEXT("or the player's, with no stages"), L.Laps == 5 && L.StageEnds.IsEmpty());
		TestTrue(TEXT("its row says so"), Quick->Note(TEXT("Bristol"), 5).Contains(TEXT("5 laps at")) && Quick->Note(TEXT("Bristol"), 1).Contains(TEXT("1 lap at")));
		TestNotEqual(TEXT("five laps are not called ten minutes"), Quick->TitleAt(5), Quick->Title);
		TestEqual(TEXT("32 are"), Quick->TitleAt(32), Quick->Title);
	}
	else AddError(TEXT("no quick race bristol-ten"));

	FOsdsRaceLength Hours;
	Hours.Share = 0.1;
	Hours.FullHours = 12.0;
	Hours.TimeLimitS = 4320.0;
	FOsdsRaceLength NoLap = Hours;
	OsdsRaceLaps::Apply(NoLap, 0);
	TestTrue(TEXT("with no lap time known it stays a race to a time"), NoLap.IsTimed());
	Hours.FullLaps = OsdsRaceLaps::FullLaps(Hours, 100.0);
	TestEqual(TEXT("12 hours in laps of 107 s"), Hours.FullLaps, 404);
	OsdsRaceLaps::Apply(Hours, 0);
	TestTrue(TEXT("a tenth of them"), !Hours.IsTimed() && Hours.Laps == 40);
	return true;
}

/** What the player chose is what the race gets, for each race its own; and the switch brings 4.3's fixed laps back. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceLapsRememberedTest, "OSDS.Gameplay.RaceLaps.RememberedForEachRace", OsdsRaceLapsTest::Flags)
bool FOsdsRaceLapsRememberedTest::RunTest(const FString&)
{
	const FOsdsTrack* Bristol = OsdsTracks::Find(TEXT("bristol"));
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Race.LapsFirst"));
	if (!TestNotNull(TEXT("the track"), Bristol) || !TestNotNull(TEXT("the switch"), Switch)) return false;
	const FString Car = TEXT("nextgenstock"), QuickId = TEXT("bristol-ten");
	const int32 LapsWas = UOsdsRaceSubsystem::GetChosenLaps(), LengthWas = UOsdsRaceSubsystem::GetChosenLength(), SwitchWas = Switch->GetInt();
	const int32 QuickWas = UOsdsRaceSubsystem::LengthFor(*Bristol, Car, QuickId, nullptr).Laps, OwnWas = UOsdsRaceSubsystem::LengthFor(*Bristol, Car, FString(), nullptr).Laps;
	Switch->SetWithCurrentPriority(1);
	UOsdsRaceSubsystem::SetLapsFor(Bristol->Id, QuickId, 5);
	UOsdsRaceSubsystem::SetLapsFor(Bristol->Id, FString(), 40);
	TestEqual(TEXT("the quick race"), UOsdsRaceSubsystem::LengthFor(*Bristol, Car, QuickId, nullptr).Laps, 5);
	TestEqual(TEXT("the player's own race there"), UOsdsRaceSubsystem::LengthFor(*Bristol, Car, FString(), nullptr).Laps, 40);
	Switch->SetWithCurrentPriority(0);
	TestEqual(TEXT("switched off: 32, as in 4.3"), UOsdsRaceSubsystem::LengthFor(*Bristol, Car, QuickId, nullptr).Laps, 32);
	Switch->SetWithCurrentPriority(SwitchWas);
	UOsdsRaceSubsystem::SetLapsFor(Bristol->Id, QuickId, QuickWas);
	UOsdsRaceSubsystem::SetLapsFor(Bristol->Id, FString(), OwnWas);
	UOsdsRaceSubsystem::SetChosenLaps(LapsWas);
	UOsdsRaceSubsystem::SetChosenLength(LengthWas);
	return true;
}

/** Laps chosen at one track are not the length of a race at another, nor of the menus of 4.3. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceLapsOneTrackTest, "OSDS.Gameplay.RaceLaps.OneTrackOnly", OsdsRaceLapsTest::Flags)
bool FOsdsRaceLapsOneTrackTest::RunTest(const FString&)
{
	const FOsdsTrack* Bristol = OsdsTracks::Find(TEXT("bristol"));
	const FOsdsTrack* Dover = OsdsTracks::Find(TEXT("dover"));
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Race.LapsFirst"));
	if (!TestNotNull(TEXT("Bristol"), Bristol) || !TestNotNull(TEXT("Dover"), Dover) || !TestNotNull(TEXT("the switch"), Switch)) return false;
	const FString Car = TEXT("nextgenstock");
	const int32 LapsWas = UOsdsRaceSubsystem::GetChosenLaps(), LengthWas = UOsdsRaceSubsystem::GetChosenLength(), SwitchWas = Switch->GetInt();
	Switch->SetWithCurrentPriority(1);
	const int32 BristolWas = UOsdsRaceSubsystem::LengthFor(*Bristol, Car, FString(), nullptr).Laps;
	UOsdsRaceSubsystem::SetChosenLaps(20);
	UOsdsRaceSubsystem::SetChosenLength(10);
	const FOsdsRaceLength Before = UOsdsRaceSubsystem::LengthFor(*Dover, Car, FString(), nullptr);
	const int32 Mine = Before.Laps == 7 ? 8 : 7;
	UOsdsRaceSubsystem::SetLapsFor(Bristol->Id, FString(), Mine);
	TestEqual(TEXT("the laps chosen at Bristol"), UOsdsRaceSubsystem::LengthFor(*Bristol, Car, FString(), nullptr).Laps, Mine);
	const FOsdsRaceLength After = UOsdsRaceSubsystem::LengthFor(*Dover, Car, FString(), nullptr);
	TestEqual(TEXT("Dover keeps its own"), After.Laps, Before.Laps);
	TestEqual(TEXT("and its stages"), After.StageEnds.Num(), Before.StageEnds.Num());
	TestEqual(TEXT("the share of the full race stays"), UOsdsRaceSubsystem::GetChosenLength(), 10);
	TestEqual(TEXT("so do the own laps of 4.3's menu"), UOsdsRaceSubsystem::GetChosenLaps(), 20);
	UOsdsRaceSubsystem::SetLapsFor(Bristol->Id, FString(), BristolWas);
	UOsdsRaceSubsystem::SetChosenLaps(LapsWas);
	UOsdsRaceSubsystem::SetChosenLength(LengthWas);
	Switch->SetWithCurrentPriority(SwitchWas);
	return true;
}

/** The laps come right after the start in every race's menu, and Left and Right change them with the menu still up. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceLapsMenuTest, "OSDS.UI.RaceMenu.LapsFirst", OsdsRaceLapsTest::Flags)
bool FOsdsRaceLapsMenuTest::RunTest(const FString&)
{
	OsdsRaceMenu::FSetup Setup;
	Setup.RaceValue = TEXT("20 laps · about 16 min");
	OsdsRaceMenu::FSeason Season;
	Season.RaceTitle = TEXT("Race 1 of 6");
	for (const TArray<SOsdsListMenu::FItem>& Items : { OsdsRaceMenu::SetupItems(Setup), OsdsRaceMenu::QuickItems(TEXT("cars"), 3, TEXT("note"), Setup.RaceValue), OsdsRaceMenu::SeasonItems(Season) })
	{
		TestTrue(TEXT("the laps are the first thing under the start"), Items.Num() > 1 && Items[1].Title == TEXT("How many laps"));
	}
	TestTrue(TEXT("the minutes are beside them"), OsdsRaceMenu::SetupItems(Setup)[1].Value.Contains(TEXT("16 min")));

	if (!FSlateApplication::IsInitialized())
	{
		AddWarning(TEXT("No Slate application: the presses need one"));
		return true;
	}
	for (const bool bPad : { true, false })
	{
		TArray<int32> Steps;
		const TSharedRef<SOsdsListMenu> List = SNew(SOsdsListMenu).Title(TEXT("Race")).Items(OsdsRaceMenu::SetupItems(Setup)).Row(1).bPad(bPad)
			.OnAdjust_Lambda([&Steps](int32 Row, int32 Dir) { if (Row == 1) Steps.Add(Dir); });
		auto Press = [&List](const FKey& Key) { List->OnKeyDown(FGeometry(), FKeyEvent(Key, FModifierKeysState(), 0, false, 0, 0)); };
		Press(bPad ? EKeys::Gamepad_DPad_Right : EKeys::Right);
		Press(bPad ? EKeys::Gamepad_DPad_Left : EKeys::Left);
		TestTrue(TEXT("right is more, left is fewer"), Steps == TArray<int32>({ 1, -1 }));
		TestEqual(TEXT("the row stays"), List->GetSelected(), 1);
		List->SetItem(1, TEXT("note"), TEXT("5 laps"));
		TestTrue(TEXT("the row shows the new laps"), List->GetItem(1) && List->GetItem(1)->Value == TEXT("5 laps"));
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
