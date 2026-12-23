// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Framework/Application/SlateApplication.h"
#include "Gameplay/OsdsRaceMenu.h"
#include "Gameplay/OsdsRaceRules.h"
#include "Gameplay/OsdsRaceSeries.h"
#include "Gameplay/OsdsStartScreen.h"
#include "World/OsdsTracks.h"

namespace OsdsRaceMenuTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

// #288: from the start screen to the grid in three presses or fewer, with a pad and with the keyboard.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceMenuPressesTest, "OSDS.UI.RaceMenu.ThreePressesToTheGrid", OsdsRaceMenuTest::Flags)
bool FOsdsRaceMenuPressesTest::RunTest(const FString&)
{
	if (!FSlateApplication::IsInitialized())
	{
		AddWarning(TEXT("No Slate application: the menu test needs one"));
		return true;
	}
	for (const bool bPad : { true, false })
	{
		const FKey Down = bPad ? EKeys::Gamepad_DPad_Down : EKeys::Down, Accept = bPad ? EKeys::Gamepad_FaceButton_Bottom : EKeys::Enter;
		int32 Presses = 0;
		auto Press = [&Presses](SWidget& Widget, const FKey& Key)
		{
			++Presses;
			Widget.OnKeyDown(FGeometry(), FKeyEvent(Key, FModifierKeysState(), 0, false, 0, 0));
		};
		const TArray<OsdsStartScreen::FRow> Rows = OsdsStartScreen::Rows(TEXT("Ocean Drive"), TEXT("Car"));
		bool bSetup = false;
		const TSharedRef<SOsdsListMenu> Start = OsdsStartScreen::Build(Rows, EOsdsStartRow::Continue, bPad, [&bSetup](EOsdsStartRow R) { bSetup = R == EOsdsStartRow::Race; }, []() {});
		while (Rows[Start->GetSelected()].Row != EOsdsStartRow::Race && Presses < 20) Press(*Start, Down);
		Press(*Start, Accept);
		if (!TestTrue(TEXT("the race set-up opens"), bSetup)) return false;
		bool bRace = false;
		const TSharedRef<SOsdsListMenu> Setup = SNew(SOsdsListMenu).Title(TEXT("Race")).Items(OsdsRaceMenu::SetupItems(OsdsRaceMenu::FSetup())).bPad(bPad)
			.OnChoose_Lambda([&bRace](int32 i) { bRace = OsdsRaceMenu::SetupRows(true)[i] == OsdsRaceMenu::ESetupRow::Start; });
		Press(*Setup, Accept);
		TestTrue(FString::Printf(TEXT("the race starts after %d presses"), Presses), bRace && Presses <= 3);
	}
	for (const bool bLapsFirst : { true, false })
	{
		OsdsRaceMenu::FSetup Setup;
		Setup.bLapsFirst = bLapsFirst;
		TestEqual(TEXT("every set-up row has its item"), OsdsRaceMenu::SetupItems(Setup).Num(), OsdsRaceMenu::SetupRows(bLapsFirst).Num());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceMenuTrackTest, "OSDS.UI.RaceMenu.TrackOffered", OsdsRaceMenuTest::Flags)
bool FOsdsRaceMenuTrackTest::RunTest(const FString&)
{
	int32 Can = 0;
	for (const FOsdsTrack& T : OsdsTracks::All())
	{
		if (!OsdsRaceMenu::CanRaceAt(T)) continue;
		++Can;
		// The nearest to any track's own line, with nothing chosen: a track with that line (an oval and its road course can share one).
		const FOsdsTrack* Near = OsdsRaceMenu::TrackToOffer(FString(), FString(), T.StartLon, T.StartLat);
		TestTrue(FString::Printf(TEXT("at %s: a track right there"), *T.Id), Near && FMath::Abs(Near->StartLon - T.StartLon) < 0.02 && FMath::Abs(Near->StartLat - T.StartLat) < 0.02);
		const FOsdsTrack* Chosen = OsdsRaceMenu::TrackToOffer(T.Id, TEXT("no-such-track"), 0.0, 0.0);
		TestTrue(TEXT("the chosen track wins"), Chosen && Chosen->Id == T.Id);
		const FOsdsTrack* Last = OsdsRaceMenu::TrackToOffer(TEXT("no-such-track"), T.Id, 0.0, 0.0);
		TestTrue(TEXT("then the one raced last"), Last && Last->Id == T.Id);
	}
	TestTrue(FString::Printf(TEXT("races can start at many tracks (%d)"), Can), Can > 10);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceMenuResultsTest, "OSDS.UI.RaceMenu.Results", OsdsRaceMenuTest::Flags)
bool FOsdsRaceMenuResultsTest::RunTest(const FString&)
{
	using namespace OsdsRaceMenu;
	const TArray<SOsdsListMenu::FItem> Items = ResultItems(TEXT("Track"), TEXT("1.  You"));
	TestEqual(TEXT("three choices"), Items.Num(), static_cast<int32>(EResultRow::Count));
	TestEqual(TEXT("again first"), Items[0].Title, FString(TEXT("Race again")));
	TestEqual(TEXT("then change"), Items[1].Title, FString(TEXT("Change race")));
	TestEqual(TEXT("then free drive"), Items[2].Title, FString(TEXT("Free drive")));

	FResult R;
	R.Place = 3; R.Cars = 12; R.GridPlace = 12; R.BestLapS = 92.418; R.FastestLapS = 92.0;
	TestEqual(TEXT("places gained"), PlacesGained(R), 9);
	TestTrue(FString::Printf(TEXT("place, best lap and places in '%s'"), *Headline(R)), Headline(R).StartsWith(TEXT("P3 of 12 · best lap ")) && Headline(R).EndsWith(TEXT("9 places gained")));
	R.GridPlace = 2;
	TestTrue(TEXT("one place lost"), Headline(R).EndsWith(TEXT("1 place lost")));
	R.GridPlace = 3;
	TestFalse(TEXT("none: not said"), Headline(R).Contains(TEXT("place")));

	// The tip names what cost the most.
	TestTrue(TEXT("on pace"), Tip(R).Contains(TEXT("your pace is there")));
	R.BestLapS = 95.0;
	TestTrue(TEXT("slow"), Tip(R).Contains(TEXT("3.0 s off")));
	R.LapsDown = 1;
	TestTrue(TEXT("a lap down"), Tip(R).Contains(TEXT("easier drivers")));
	R.PenaltyS = 5.0;
	TestTrue(TEXT("a jump start"), Tip(R).Contains(TEXT("until the green")));
	// A jump start and one cut corner: the cut was a warning, so all the time came from the start.
	FOsdsTrackLimits Limits;
	auto Cut = [&Limits]() { Limits.Update(60.0, 20.0, true); Limits.Update(1.0, 1.0, false); };
	Cut();
	TestEqual(TEXT("one offence"), Limits.GetStrikes(), 1);
	R.LimitsS = Limits.GetPenaltyS();
	TestTrue(TEXT("a warning is not blamed for the time"), Tip(R).Contains(TEXT("until the green")));
	for (int32 i = 0; i < 4; ++i) Cut();
	TestEqual(TEXT("the fourth and the fifth cost time"), Limits.GetPenaltyS(), 10.0);
	R.LimitsS = Limits.GetPenaltyS();
	R.PenaltyS = 5.0 + R.LimitsS;
	TestTrue(TEXT("track limits, the larger share"), Tip(R).Contains(TEXT("two wheels on the track")));
	R.PenaltyS = 15.0 + R.LimitsS;
	TestTrue(TEXT("race control, the larger share"), Tip(R).Contains(TEXT("until the green")));
	FResult Won;
	Won.Place = 1; Won.Cars = 6; Won.Level = 3;
	TestTrue(TEXT("won"), Tip(Won).Contains(TEXT("better drivers")));

	// Tab at the flag at 130 mph pauses; only a car that has stopped is held on its brakes with the world running.
	TestTrue(TEXT("paused at speed"), PausesAt(58.0) && PausesAt(5.0));
	TestFalse(TEXT("not once stopped (the results open by themselves under 0.5 m/s)"), PausesAt(0.5) || PausesAt(0.0));
	TestTrue(TEXT("the hints name the device's button"), ChoicesHint(true).Contains(TEXT("Menu")) && ChoicesHint(false).Contains(TEXT("Tab"))
		&& ClosedHint(true).Contains(TEXT("Menu, then Race")) && ClosedHint(false).Contains(TEXT("Tab, then Race")));

	FOsdsRaceLength L;
	L.Laps = 20;
	TestEqual(TEXT("laps and minutes"), LengthText(L, 48.0), FString(TEXT("20 laps · about 16 min")));
	TestEqual(TEXT("no planned lap: laps only"), LengthText(L, 0.0), FString(TEXT("20 laps")));
	L.TimeLimitS = 2700.0;
	TestEqual(TEXT("a race to a time"), LengthText(L, 48.0), FString(TEXT("45 min")));
	return true;
}

#endif
