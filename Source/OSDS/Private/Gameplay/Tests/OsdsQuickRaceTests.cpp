// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Framework/Application/SlateApplication.h"
#include "Gameplay/OsdsAtlasUI.h"
#include "Gameplay/OsdsQuickRace.h"
#include "Gameplay/OsdsRaceMenu.h"
#include "Gameplay/OsdsRaceSeries.h"
#include "Gameplay/OsdsRaceStart.h"
#include "Gameplay/OsdsStartScreen.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/CarDefinitionLoader.h"
#include "World/OsdsTracks.h"

namespace OsdsQuickRaceTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

/** The race in the data is the one asked for: 12 stock cars, 32 laps at Bristol, no stages. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsQuickRaceDataTest, "OSDS.Gameplay.QuickRace.Bristol", OsdsQuickRaceTest::Flags)
bool FOsdsQuickRaceDataTest::RunTest(const FString&)
{
	const FOsdsQuickRace* Quick = OsdsQuickRace::Find(TEXT("bristol-ten"));
	if (!TestNotNull(TEXT("the race is in data/racing/quick.json"), Quick)) return false;
	TestEqual(TEXT("cars with the player"), Quick->Cars + 1, 12);
	TestEqual(TEXT("laps"), Quick->Laps, 32);
	TestTrue(TEXT("a stock car"), OsdsRaceStart::ClassOf(Quick->CarId) == EOsdsRaceCarClass::StockCar);
	FOsdsCarDefinition Car;
	FString Error;
	TestTrue(TEXT("its car loads"), FOsdsCarDefinitionLoader::LoadById(Quick->CarId, Car, Error));
	const FOsdsTrack* Track = OsdsTracks::Find(Quick->TrackId);
	if (!TestNotNull(TEXT("its track is known"), Track)) return false;
	TestTrue(TEXT("a race can start there"), OsdsRaceMenu::CanRaceAt(*Track));
	TestTrue(TEXT("the row says what it is"), Quick->Note(Track->Name).StartsWith(TEXT("12 stock cars, 32 laps at Bristol")));

	// The same laps as the player's own length do have stages here: the quick race has none, and no clock.
	FOsdsRaceLength Length = OsdsRaceSeries::Length(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::StockCar), OsdsRaceSeries::EventsAt(Track->Id),
		OsdsRaceSeries::ReferenceOrder(), true, Track->LengthMi * 1.609344, 0, 32);
	TestTrue(TEXT("32 laps of one's own have stages"), Length.StageEnds.Num() > 0);
	Quick->ApplyTo(Length);
	TestEqual(TEXT("no stages"), Length.StageEnds.Num(), 0);
	TestEqual(TEXT("32 laps"), Length.Laps, 32);
	TestFalse(TEXT("no time limit"), Length.IsTimed());

	// Whatever length the player last chose: a tenth of an endurance race.
	Length = FOsdsRaceLength();
	Length.TimeLimitS = 3600.0;
	Quick->ApplyTo(Length);
	TestTrue(TEXT("a timed length becomes 32 laps"), !Length.IsTimed() && Length.Laps == 32);
	TestNull(TEXT("no id is no quick race"), OsdsQuickRace::Find(FString()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsQuickRaceParseTest, "OSDS.Gameplay.QuickRace.BadData", OsdsQuickRaceTest::Flags)
bool FOsdsQuickRaceParseTest::RunTest(const FString&)
{
	const FString Good = TEXT("{\"races\":[{\"id\":\"a\",\"title\":\"A\",\"track\":\"bristol\",\"car\":\"stockcar\",\"cars_name\":\"cars\",\"cars\":11,\"laps\":32}]}");
	TArray<FOsdsQuickRace> Out;
	TestTrue(TEXT("a good race reads"), OsdsQuickRace::Parse(Good, Out) && Out.Num() == 1);
	for (const FString& Bad : { Good.Replace(TEXT("\"cars\":11"), TEXT("\"cars\":12")), Good.Replace(TEXT("\"laps\":32"), TEXT("\"laps\":0")), Good.Replace(TEXT("\"track\":\"bristol\","), TEXT("")),
		FString(TEXT("{\"races\":[7]}")), FString(TEXT("{}")), FString(TEXT("{")) })
	{
		FString Why;
		TestTrue(FString::Printf(TEXT("refused, and says why: %s"), *Bad), !OsdsQuickRace::Parse(Bad, Out, &Why) && !Why.IsEmpty() && Out.IsEmpty());
	}
	return true;
}

/** From the start screen: one choice, and nothing to set up. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsQuickRacePressTest, "OSDS.Gameplay.QuickRace.OneChoice", OsdsQuickRaceTest::Flags)
bool FOsdsQuickRacePressTest::RunTest(const FString&)
{
	if (!FSlateApplication::IsInitialized())
	{
		AddWarning(TEXT("No Slate application: the menu test needs one"));
		return true;
	}
	const TArray<OsdsStartScreen::FRow> Rows = OsdsStartScreen::Rows(TEXT("Ocean Drive"), TEXT("Car"));
	for (const bool bPad : { true, false })
	{
		auto Press = [](SWidget& Widget, const FKey& Key) { Widget.OnKeyDown(FGeometry(), FKeyEvent(Key, FModifierKeysState(), 0, false, 0, 0)); };
		TArray<EOsdsStartRow> Chosen;
		const TSharedRef<SOsdsListMenu> Start = OsdsStartScreen::Build(Rows, EOsdsStartRow::Continue, bPad, [&Chosen](EOsdsStartRow R) { Chosen.Add(R); }, []() {});
		int32 Downs = 0;
		while (Rows[Start->GetSelected()].Row != EOsdsStartRow::QuickRace && Downs < 20)
		{
			Press(*Start, bPad ? EKeys::Gamepad_DPad_Down : EKeys::Down);
			++Downs;
		}
		TestTrue(FString::Printf(TEXT("the row is near the top (%d down)"), Downs), Downs <= 2);
		Press(*Start, bPad ? EKeys::Gamepad_FaceButton_Bottom : EKeys::Enter);
		TestTrue(TEXT("one choice asks for the race"), Chosen.Num() == 1 && Chosen[0] == EOsdsStartRow::QuickRace);
	}
	return true;
}

/** The robot's line is what scripts/race-robot.ps1 reads (Test-Helpers.ps1 holds the same words). */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceRobotLineTest, "OSDS.Gameplay.QuickRace.RobotLine", OsdsQuickRaceTest::Flags)
bool FOsdsRaceRobotLineTest::RunTest(const FString&)
{
	FOsdsRaceRobotResult R;
	R.Cars = 12; R.Finishers = 11; R.Stuck = 1; R.Off = 2; R.Laps = 32; R.GridToFlagS = 576.6; R.GreenToFlagS = 522.0; R.End = TEXT("flag");
	TestEqual(TEXT("the line"), R.Line(2, 5, 28.14), FString(TEXT("RACEROBOT race 2 of 5: end=flag minutes=9.61 green=8.70 cars=12 finishers=11 stuck=1 off=2 laps=32 p95ms=28.1")));
	TArray<float> Frames;
	for (int32 i = 100; i > 0; --i) Frames.Add(float(i));
	TestEqual(TEXT("95 of 100 frames take 95 ms or less"), FOsdsRaceRobotResult::P95(Frames), 95.0);
	TestEqual(TEXT("no frames"), FOsdsRaceRobotResult::P95({}), 0.0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
