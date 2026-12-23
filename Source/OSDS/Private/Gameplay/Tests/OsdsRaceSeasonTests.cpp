// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsRaceMenu.h"
#include "Gameplay/OsdsRaceSeason.h"
#include "Gameplay/OsdsStartScreen.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/CarDefinitionLoader.h"
#include "World/OsdsTracks.h"

namespace OsdsRaceSeasonTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	FOsdsSeasonResult Result(const FString& TrackId, const TArray<FString>& Order)
	{
		FOsdsSeasonResult R;
		R.TrackId = TrackId;
		R.Laps = 10;
		R.Order = Order;
		return R;
	}
}

/** Every race of every season in the data can be run, and is found by the id a race carries. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceSeasonDataTest, "OSDS.Gameplay.RaceSeason.Data", OsdsRaceSeasonTest::Flags)
bool FOsdsRaceSeasonDataTest::RunTest(const FString&)
{
	if (!TestTrue(TEXT("there are seasons in data/racing/seasons.json"), OsdsRaceSeason::All().Num() > 0)) return false;
	for (const FOsdsSeasonPlan& Plan : OsdsRaceSeason::All())
	{
		for (int32 i = 0; i < Plan.Races.Num(); ++i)
		{
			const FOsdsQuickRace& Race = Plan.Races[i];
			const FOsdsTrack* Track = OsdsTracks::Find(Race.TrackId);
			TestTrue(FString::Printf(TEXT("%s: a race can start at %s"), *Plan.Id, *Race.TrackId), Track && OsdsRaceMenu::CanRaceAt(*Track));
			int32 At = INDEX_NONE;
			TestTrue(TEXT("found by its id"), OsdsRaceSeason::PlanOf(Race.Id, At) == &Plan && At == i && OsdsQuickRace::Find(Race.Id) == &Race);
			TestTrue(TEXT("points for every place"), OsdsRaceSeason::Points().Num() >= Race.Cars + 1);
		}
		FOsdsCarDefinition Car;
		FString Error;
		TestTrue(FString::Printf(TEXT("its car loads (%s)"), *Error), FOsdsCarDefinitionLoader::LoadById(Plan.Races[0].CarId, Car, Error));
	}
	int32 At = 0;
	TestNull(TEXT("the ten-minute race is in no season"), OsdsRaceSeason::PlanOf(TEXT("bristol-ten"), At));
	TestTrue(TEXT("the start screen has the row"), OsdsStartScreen::Rows(FString(), FString()).ContainsByPredicate([](const OsdsStartScreen::FRow& R) { return R.Row == EOsdsStartRow::Season; }));

	TArray<FOsdsSeasonPlan> Plans;
	TArray<int32> Points;
	const FString Good = TEXT("{\"points\":[3,2,1],\"seasons\":[{\"id\":\"a\",\"title\":\"A\",\"car\":\"gt1\",\"cars_name\":\"cars\",\"cars\":2,\"races\":[{\"track\":\"bristol\",\"laps\":5},{\"track\":\"dover\",\"laps\":5}]}]}");
	TestTrue(TEXT("a good season reads"), OsdsRaceSeason::Parse(Good, Plans, Points) && Plans.Num() == 1 && Plans[0].Races.Num() == 2 && Points.Num() == 3);
	for (const FString& Bad : { Good.Replace(TEXT("[3,2,1]"), TEXT("[1,2,3]")), Good.Replace(TEXT("[3,2,1]"), TEXT("[]")), Good.Replace(TEXT("\"cars\":2"), TEXT("\"cars\":12")),
		Good.Replace(TEXT(",{\"track\":\"dover\",\"laps\":5}"), TEXT("")), Good.Replace(TEXT("\"id\":\"a\""), TEXT("\"id\":\"a/b\"")), FString(TEXT("{")) })
	{
		FString Why;
		TestTrue(FString::Printf(TEXT("refused, and says why: %s"), *Bad), !OsdsRaceSeason::Parse(Bad, Plans, Points, &Why) && !Why.IsEmpty() && Plans.IsEmpty() && Points.IsEmpty());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceSeasonTableTest, "OSDS.Gameplay.RaceSeason.Table", OsdsRaceSeasonTest::Flags)
bool FOsdsRaceSeasonTableTest::RunTest(const FString&)
{
	using OsdsRaceSeasonTest::Result;
	const TArray<int32> Points = { 5, 3, 1 };
	TestEqual(TEXT("no race: no place"), OsdsRaceSeason::PlayerPlace(OsdsRaceSeason::Table({}, Points)), 0);
	const TArray<FOsdsSeasonResult> Two = { Result(TEXT("a"), { TEXT("#7"), TEXT("You"), TEXT("#12"), TEXT("#23") }), Result(TEXT("b"), { TEXT("You"), TEXT("#12"), TEXT("#7") }) };
	const TArray<FOsdsSeasonRow> Table = OsdsRaceSeason::Table(Two, Points);
	TestEqual(TEXT("the table"), OsdsRaceSeason::TableText(Table), FString(TEXT("1.  You   8\n2.  #7   6\n3.  #12   4\n4.  #23   0")));
	TestEqual(TEXT("the player leads"), OsdsRaceSeason::PlayerPlace(Table), 1);
	// 6 points each: a win and a third beat two seconds.
	const TArray<FOsdsSeasonRow> Level = OsdsRaceSeason::Table({ Result(TEXT("a"), { TEXT("#9"), TEXT("You"), TEXT("#7") }), Result(TEXT("b"), { TEXT("#7"), TEXT("You"), TEXT("#9") }) }, Points);
	TestTrue(TEXT("level on points: the win counts"), Level.Num() == 3 && Level[2].IsPlayer() && Level[0].Points == 6 && Level[2].Points == 6);
	return true;
}

/** Only the next race counts, the order may settle while cars finish, and the file brings it all back. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceSeasonBookTest, "OSDS.Gameplay.RaceSeason.Book", OsdsRaceSeasonTest::Flags)
bool FOsdsRaceSeasonBookTest::RunTest(const FString&)
{
	using OsdsRaceSeasonTest::Result;
	FOsdsSeasonPlan Plan;
	Plan.Id = TEXT("test");
	for (const TCHAR* Track : { TEXT("a"), TEXT("b"), TEXT("c") })
	{
		FOsdsQuickRace Race;
		Race.TrackId = Track;
		Plan.Races.Add(Race);
	}
	FOsdsSeasonBook Book;
	TestEqual(TEXT("a new season starts at its first race"), Book.Next(Plan), 0);
	TestFalse(TEXT("not at its second"), Book.SetResult(Plan, 1, Result(TEXT("b"), { TEXT("You") })));
	TestFalse(TEXT("not at another track"), Book.SetResult(Plan, 0, Result(TEXT("b"), { TEXT("You") })));
	TestFalse(TEXT("not without the player"), Book.SetResult(Plan, 0, Result(TEXT("a"), { TEXT("#7") })));
	TestTrue(TEXT("the first race counts"), Book.SetResult(Plan, 0, Result(TEXT("a"), { TEXT("You"), TEXT("#7"), TEXT("#12") })));
	TestFalse(TEXT("the same order again changes nothing"), Book.SetResult(Plan, 0, Result(TEXT("a"), { TEXT("You"), TEXT("#7"), TEXT("#12") })));
	TestTrue(TEXT("a car that finishes later settles the order"), Book.SetResult(Plan, 0, Result(TEXT("a"), { TEXT("You"), TEXT("#12"), TEXT("#7") })));
	TestEqual(TEXT("still one race"), Book.Next(Plan), 1);
	TestTrue(TEXT("the second race"), Book.SetResult(Plan, 1, Result(TEXT("b"), { TEXT("#7"), TEXT("You") })));
	TestFalse(TEXT("the first is closed now"), Book.SetResult(Plan, 0, Result(TEXT("a"), { TEXT("You") })));

	FOsdsSeasonBook Again;
	TestTrue(TEXT("reads back"), Again.FromJson(Book.ToJson()));
	TestTrue(TEXT("the same season"), Again.GetCurrent() == TEXT("test") && Again.Next(Plan) == 2 && Again.Results(Plan)[0].Order == Book.Results(Plan)[0].Order && Again.Results(Plan)[1].Laps == 10);
	FOsdsSeasonPlan Changed = Plan;
	Changed.Races[1].TrackId = TEXT("z");
	TestEqual(TEXT("a season whose second race changed goes on from there"), Again.Next(Changed), 1);
	Again.Restart(TEXT("test"));
	TestEqual(TEXT("started over"), Again.Next(Plan), 0);
	TestFalse(TEXT("a damaged file is refused"), Again.FromJson(TEXT("{\"version\":")));
	TestFalse(TEXT("a newer game's file is refused"), Again.FromJson(TEXT("{\"version\":99}")));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
