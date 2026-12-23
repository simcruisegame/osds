// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsSolarPosition.h"
#include "Environment/OsdsTimeOfDay.h"
#include "Gameplay/OsdsPauseMenu.h"
#include "HAL/IConsoleManager.h"
#include "Misc/ScopeExit.h"
#include "World/OsdsCellContext.h"

namespace OsdsTimeOfDayTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter;

	FString Text(const FDateTime& T) { return T.ToString(TEXT("%Y-%m-%d %H:%M")); }
	double HeightDeg(double Lat, double Lon, const FDateTime& Utc) { return FOsdsSolarPosition::Sun(Lat, Lon, Utc).ApparentElevationDeg; }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTimeStartTest, "OSDS.Environment.TimeOfDay.Start", OsdsTimeOfDayTest::Flags)
bool FOsdsTimeStartTest::RunTest(const FString&)
{
	using namespace OsdsTimeOfDay;
	// A player's launches.
	for (const TCHAR* Cmd : { TEXT(""), TEXT("-windowed -ResX=1600 -ResY=900"), TEXT("OSDS.uproject -game -OsdsWorld -log"),
		TEXT("-OsdsCar=mustang65 -OsdsGraphics=low -OsdsStart=36.1,-112.1"), TEXT("-OsdsTime=sunset") })
	{
		TestFalse(FString::Printf(TEXT("a player's launch: '%s'"), Cmd), IsFixedCommandLine(Cmd));
	}
	// Scripts, films and robots: those that pass no -OsdsUtc today, and one nobody has written yet.
	for (const TCHAR* Cmd : { TEXT("-game -OsdsWorld -OsdsQuickRace=bristol-ten -OsdsRaceBot -OsdsRaceRepeat=3"), TEXT("-game -OsdsWorld -OsdsBundledStart -OsdsReplayInput=a.csv"),
		TEXT("-game -OsdsWorld -OsdsDriveTest"), TEXT("-game -OsdsWorld -OsdsViewCheck"), TEXT("-game -OsdsWorld -OsdsPreflight -OsdsReview"), TEXT("-game \"-OsdsFilm=C:/a film/x.json\""),
		TEXT("-game -unattended"), TEXT("-nullrhi"), TEXT("-game \"-ExecCmds=osds.Traffic.Cars 0\""), TEXT("-game -ExecCmds=\"stat fps\""), TEXT("-OsdsSomethingNew"),
		TEXT("-OsdsUtc=2026-11-12T17:00:00Z"), TEXT("-OsdsRealTime"), TEXT("-osdspreflight") })
	{
		TestTrue(FString::Printf(TEXT("a fixed start: '%s'"), Cmd), IsFixedCommandLine(Cmd));
	}
	TestTrue(TEXT("this test run is a fixed start"), IsFixedStart());

	TestEqual(TEXT("no launch time"), LaunchChoice(TEXT("-OsdsPreflight")), static_cast<int32>(INDEX_NONE));
	TestEqual(TEXT("a launch time"), LaunchChoice(TEXT("-OsdsPreflight -OsdsTime=21")), FirstHour + 21);
	TestFalse(TEXT("Settings moves a player's clock"), IsLockedByLaunch(TEXT("-OsdsWorld -OsdsCar=mustang65"), false));
	TestFalse(TEXT("also after a word -OsdsTime does not know"), IsLockedByLaunch(TEXT("-OsdsTime=teatime"), false));
	for (const TCHAR* Cmd : { TEXT("-OsdsTime=sunset"), TEXT("-OsdsRealTime"), TEXT("-OsdsUtc=2026-11-12T17:00:00Z") })
	{
		TestTrue(FString::Printf(TEXT("a launch option holds the time: '%s'"), Cmd), IsLockedByLaunch(Cmd, false));
	}
	TestTrue(TEXT("so does a robot"), IsLockedByLaunch(TEXT(""), true));
	TestEqual(TEXT("a new player has today's season"), OsdsSeason::First(false), static_cast<int32>(OsdsSeason::Today));
	TestEqual(TEXT("a robot has the green summer"), OsdsSeason::First(true), static_cast<int32>(OsdsSeason::Summer));

	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Time.MyClock"));
	if (TestNotNull(TEXT("osds.Time.MyClock"), Switch))
	{
		const int32 Before = Switch->GetInt();
		Switch->Set(0, ECVF_SetByCode);
		TestEqual(TEXT("switched off: the summer of 4.3"), OsdsSeason::First(false), static_cast<int32>(OsdsSeason::Summer));
		Switch->Set(Before, ECVF_SetByCode);
	}

	TestEqual(TEXT("a word"), Parse(TEXT("Night")), static_cast<int32>(Night));
	TestEqual(TEXT("midnight"), Parse(TEXT("0")), static_cast<int32>(FirstHour));
	TestEqual(TEXT("no such hour"), Parse(TEXT("24")), static_cast<int32>(INDEX_NONE));
	TestEqual(TEXT("not a year"), Parse(TEXT("2026-11-12T17:00:00Z")), static_cast<int32>(INDEX_NONE));
	TestEqual(TEXT("midnight's name"), Name(FirstHour), FString(TEXT("12 AM")));
	TestEqual(TEXT("three in the afternoon"), Name(FirstHour + 15), FString(TEXT("3 PM")));
	TestTrue(TEXT("a dark drive on the player's clock says where daylight is"), NightHint(MyClock, -20.0).Contains(TEXT("Time of day")));
	TestTrue(TEXT("not by day"), NightHint(MyClock, 20.0).IsEmpty());
	TestTrue(TEXT("nor to one who chose night"), NightHint(Night, -40.0).IsEmpty());
	TestTrue(TEXT("nor with the 10:00 start or a fixed time"), NightHint(INDEX_NONE, -40.0).IsEmpty());
	TestTrue(TEXT("Settings has the row"), SOsdsPauseMenu::Rows(3).ContainsByPredicate([](const SOsdsPauseMenu::FRowInfo& R) { return R.Row == EOsdsMenuRow::TimeOfDay; }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTimeZonesTest, "OSDS.Environment.TimeOfDay.Zones", OsdsTimeOfDayTest::Flags)
bool FOsdsTimeZonesTest::RunTest(const FString&)
{
	using namespace OsdsTimeOfDay;
	using OsdsTimeOfDayTest::Text;
	struct FCase { const TCHAR* Name; double Lat, Lon; int32 Hours; bool bDst; };
	const FCase Cases[] = {
		{ TEXT("Miami Beach"), 25.78, -80.13, -5, true }, { TEXT("Indianapolis"), 39.79, -86.23, -5, true }, { TEXT("Louisville"), 38.25, -85.76, -5, true },
		{ TEXT("Gary, Indiana"), 41.6, -87.34, -6, true }, { TEXT("Chicago"), 41.88, -87.63, -6, true }, { TEXT("Talladega"), 33.56, -86.07, -6, true },
		{ TEXT("Pensacola"), 30.4, -87.2, -6, true }, { TEXT("Lubbock"), 33.58, -101.86, -6, true }, { TEXT("El Paso"), 31.76, -106.49, -7, true },
		{ TEXT("Denver"), 39.7, -105.0, -7, true }, { TEXT("Boise"), 43.6, -116.2, -7, true }, { TEXT("Phoenix"), 33.45, -112.07, -7, false },
		{ TEXT("Las Vegas"), 36.17, -115.14, -8, true }, { TEXT("Sonoma"), 38.16, -122.46, -8, true }, { TEXT("Fairbanks"), 64.8, -147.7, -9, true },
		{ TEXT("Honolulu"), 21.31, -157.86, -10, false }, { TEXT("San Juan"), 18.46, -66.1, -4, false },
	};
	for (const FCase& C : Cases)
	{
		const FZone Zone = ZoneAt(C.Lat, C.Lon);
		TestEqual(FString::Printf(TEXT("%s: hours from UTC"), C.Name), Zone.StandardSeconds / 3600, C.Hours);
		TestEqual(FString::Printf(TEXT("%s: daylight saving"), C.Name), Zone.bDaylightSaving, C.bDst);
	}

	const FZone East = ZoneAt(25.78, -80.13), Arizona = ZoneAt(33.45, -112.07);
	// 2026: from 8 March 07:00 UTC to 1 November 06:00 UTC in the Eastern zone.
	TestEqual(TEXT("the last minute of winter time"), Text(ToLocal(FDateTime(2026, 3, 8, 6, 59), East)), FString(TEXT("2026-03-08 01:59")));
	TestEqual(TEXT("the first of summer time"), Text(ToLocal(FDateTime(2026, 3, 8, 7, 0), East)), FString(TEXT("2026-03-08 03:00")));
	TestEqual(TEXT("the last of summer time"), Text(ToLocal(FDateTime(2026, 11, 1, 5, 59), East)), FString(TEXT("2026-11-01 01:59")));
	TestEqual(TEXT("and back"), Text(ToLocal(FDateTime(2026, 11, 1, 6, 0), East)), FString(TEXT("2026-11-01 01:00")));
	TestEqual(TEXT("Arizona has none"), Text(ToLocal(FDateTime(2026, 7, 1, 19, 0), Arizona)), FString(TEXT("2026-07-01 12:00")));
	// The new year comes at the place's midnight, not at UTC's.
	TestEqual(TEXT("New Year's Eve"), Text(ToUtc(FDateTime(2026, 12, 31, 20, 15), East)), FString(TEXT("2027-01-01 01:15")));
	// There and back, every 7 hours for a year, but for the hour that comes twice.
	int32 Wrong = 0;
	for (FDateTime T(2026, 1, 1, 0, 30); T < FDateTime(2027, 1, 1); T += FTimespan::FromHours(7.0))
	{
		if (ToUtc(ToLocal(T, East), East) != T && !(T >= FDateTime(2026, 11, 1, 6, 0) && T < FDateTime(2026, 11, 1, 7, 0))) ++Wrong;
	}
	TestEqual(TEXT("local and back to UTC"), Wrong, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTimeSetTest, "OSDS.Environment.TimeOfDay.SetTimes", OsdsTimeOfDayTest::Flags)
bool FOsdsTimeSetTest::RunTest(const FString&)
{
	using namespace OsdsTimeOfDay;
	using namespace OsdsTimeOfDayTest;
	const FDateTime December(2026, 12, 22, 20, 15), June(2026, 6, 21, 9, 0);
	struct FPlace { const TCHAR* Name; double Lat, Lon; };
	for (const FPlace& P : { FPlace{ TEXT("Miami Beach"), 25.78, -80.13 }, FPlace{ TEXT("Sonoma"), 38.16, -122.46 }, FPlace{ TEXT("Seattle"), 47.6, -122.3 } })
	{
		const FZone Zone = ZoneAt(P.Lat, P.Lon);
		for (const FDateTime& Date : { December, June })
		{
			auto Sun = [&](int32 Choice) { return HeightDeg(P.Lat, P.Lon, StartUtc(Choice, P.Lat, P.Lon, Zone, Date)); };
			const FString At = FString::Printf(TEXT("%s, %s"), P.Name, *Date.ToString(TEXT("%Y-%m-%d")));
			TestTrue(FString::Printf(TEXT("%s: morning is light (%.1f deg)"), *At, Sun(Morning)), Sun(Morning) > 10.0);
			TestTrue(FString::Printf(TEXT("%s: the sun is just up at sunset (%.1f deg)"), *At, Sun(Sunset)), FMath::Abs(Sun(Sunset) - 3.0) < 0.5);
			TestTrue(FString::Printf(TEXT("%s: night is dark (%.1f deg)"), *At, Sun(Night)), Sun(Night) < -8.0);
			TestEqual(At + TEXT(": 3 PM reads 3 PM there"), Text(ToLocal(StartUtc(FirstHour + 15, P.Lat, P.Lon, Zone, Date), Zone)), Date.ToString(TEXT("%Y-%m-%d 15:00")));
			TestEqual(At + TEXT(": noon reads 12"), ToLocal(StartUtc(Noon, P.Lat, P.Lon, Zone, Date), Zone).GetHour(), 12);
		}
	}
	// The north coast of Alaska: no sun in December, no night in June. Each choice is the nearest the place has.
	const double Lat = 71.29, Lon = -156.79;
	const FZone Alaska = ZoneAt(Lat, Lon);
	const double Highest = HeightDeg(Lat, Lon, FOsdsSolarPosition::SolarNoonUtc(Lon, December));
	const double Dusk = HeightDeg(Lat, Lon, StartUtc(Sunset, Lat, Lon, Alaska, December));
	TestTrue(FString::Printf(TEXT("polar night: sunset is its brightest hour (%.2f of %.2f deg)"), Dusk, Highest), Highest < 0.0 && Dusk > Highest - 0.1);
	const double White = HeightDeg(Lat, Lon, StartUtc(Night, Lat, Lon, Alaska, June));
	TestTrue(FString::Printf(TEXT("midnight sun: night is its lowest (%.2f deg)"), White), White > 0.0 && White < 6.0);

	// A season keeps the hour. The last evening of a month is not the next month's 15th.
	TestEqual(TEXT("summer in December"), Text(InSeason(December, 6)), FString(TEXT("2026-06-15 20:15")));
	TestEqual(TEXT("today is today"), Text(InSeason(FDateTime(2026, 11, 30, 23, 59), 0)), FString(TEXT("2026-11-30 23:59")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTimeSkyTest, "OSDS.Environment.TimeOfDay.Sky", OsdsTimeOfDayTest::Flags)
bool FOsdsTimeSkyTest::RunTest(const FString&)
{
	using namespace OsdsTimeOfDay;
	using namespace OsdsTimeOfDayTest;
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsTimeOfDayTest"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	const int32 SeasonBefore = OsdsSeason::Get(), TimeBefore = Get();
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Time.MyClock"));
	const int32 SwitchBefore = Switch ? Switch->GetInt() : 1;
	OsdsSeason::Set(OsdsSeason::Today);
	ON_SCOPE_EXIT
	{
		OsdsSeason::Set(SeasonBefore);
		Set(TimeBefore);
		if (Switch) Switch->Set(SwitchBefore, ECVF_SetByCode);
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	};
	AOsdsEnvironment* Sky = World->SpawnActor<AOsdsEnvironment>();
	if (!TestNotNull(TEXT("environment"), Sky)) return false;
	auto SameAsPc = [this, Sky](const TCHAR* Where)
	{
		const double Off = FMath::Abs((Sky->GetLocalTime() - FDateTime::Now()).GetTotalSeconds());
		TestTrue(FString::Printf(TEXT("%s: the drive's clock is the PC's (%.1f s off)"), Where, Off), Off < 5.0);
		// The sun is the one of that hour there, unless this hour is one the place skips or has twice.
		const FZone Zone = ZoneAt(Sky->LatitudeDeg, Sky->LongitudeDeg);
		const double Late = FMath::Abs((Sky->GetUtcTime() - ToUtc(FDateTime::Now(), Zone)).GetTotalSeconds());
		TestTrue(FString::Printf(TEXT("%s: the sun is that hour's (%.1f s off)"), Where, Late), Late < 5.0);
	};

	Sky->SetTimeChoice(MyClock);
	SameAsPc(TEXT("Miami Beach"));
	Sky->SetPlace(38.16, -122.46);
	SameAsPc(TEXT("Sonoma"));
	Sky->SetPlace(64.8, -147.7);
	SameAsPc(TEXT("Fairbanks"));
	Sky->SetPlace(33.45, -112.07);
	SameAsPc(TEXT("Phoenix"));

	// The live weather knows the zone better: the clock stays the PC's, the sun moves, once.
	const FDateTime Winter(2026, 1, 15, 12, 0);
	const FDateTime Before = Sky->GetUtcTime();
	Sky->SetLiveUtcOffset(-6 * 3600, Winter, 33.45, -112.07);
	const double Moved = (Sky->GetUtcTime() - Before).GetTotalMinutes();
	TestTrue(FString::Printf(TEXT("the sun follows the real zone (%.1f min)"), Moved), FMath::Abs(Moved + 60.0) < 0.2);
	TestTrue(TEXT("the clock does not"), FMath::Abs((Sky->GetLocalTime() - FDateTime::Now()).GetTotalSeconds()) < 5.0);
	Sky->SetLiveUtcOffset(-7 * 3600, Winter, 33.45, -112.07);
	TestTrue(TEXT("a second zone on the way does not move the sun"), FMath::Abs((Sky->GetUtcTime() - Before).GetTotalMinutes() + 60.0) < 0.2);
	Sky->SetPlace(25.78, -80.13);
	Sky->SetLiveUtcOffset(-8 * 3600, Winter, 25.78, -80.13);
	SameAsPc(TEXT("an offset three hours from the map's is not taken"));
	// Miami's slow answer, in Chicago: only an hour off, so only the place it was asked for tells.
	Sky->SetPlace(41.88, -87.63);
	Sky->SetLiveUtcOffset(-5 * 3600, Winter, 25.78, -80.13);
	SameAsPc(TEXT("the last place's answer from the next zone is not taken"));
	const FDateTime InChicago = Sky->GetUtcTime();
	Sky->SetLiveUtcOffset(-7 * 3600, Winter, 41.9, -87.6);
	TestTrue(TEXT("and does not shut out the place's own"), FMath::Abs((Sky->GetUtcTime() - InChicago).GetTotalMinutes() - 60.0) < 0.2);

	// A set hour is that hour at each new place, also when the zone is corrected.
	Sky->SetTimeChoice(FirstHour + 15);
	TestEqual(TEXT("3 PM"), Sky->GetLocalTime().GetHour(), 15);
	Sky->SetPlace(33.45, -112.07);
	Sky->SetLiveUtcOffset(-6 * 3600, Winter, 33.45, -112.07);
	TestEqual(TEXT("3 PM at the next place"), Sky->GetLocalTime().GetHour(), 15);
	TestFalse(TEXT("it runs on from there"), Sky->bFollowSystemClock);

	Sky->SetTimeChoice(PlaceNow);
	TestTrue(TEXT("the place's time now is the real instant"), FMath::Abs((Sky->GetUtcTime() - FDateTime::UtcNow()).GetTotalSeconds()) < 5.0);

	// Settings, and osds.Time.MyClock while the game runs: it counts at the next place, both ways.
	// At a new place: the one before keeps the zone its live answer gave, an hour from the map's.
	Sky->SetPlace(41.88, -87.63);
	Set(MyClock);
	Sky->StartFromSettings();
	SameAsPc(TEXT("from Settings"));
	if (TestNotNull(TEXT("osds.Time.MyClock"), Switch))
	{
		Switch->Set(0, ECVF_SetByCode);
		Sky->SetPlace(25.78, -80.13);
		TestEqual(TEXT("switched off, the next place starts at 10:00"), Text(Sky->GetUtcTime()), Text(AOsdsEnvironment::MorningUtc(-80.13, FDateTime::UtcNow())));
		TestFalse(TEXT("and does not follow the PC"), Sky->bFollowSystemClock);
		Switch->Set(1, ECVF_SetByCode);
		Sky->SetPlace(38.16, -122.46);
		SameAsPc(TEXT("switched on again"));
		Sky->SetTimeChoice(FirstHour + 15);
		Switch->Set(0, ECVF_SetByCode);
		Sky->SetPlace(25.78, -80.13);
		TestEqual(TEXT("a launch option's 3 PM is not the switch's"), Sky->GetLocalTime().GetHour(), 15);
		Switch->Set(1, ECVF_SetByCode);
	}

	// The row in Settings: it saves the choice and moves the clock, or only saves it when a launch option set the time.
	MenuStep(1, Sky, false);
	TestEqual(TEXT("the next choice is saved"), Get(), static_cast<int32>(PlaceNow));
	TestEqual(TEXT("and runs"), Sky->GetTimeChoice(), static_cast<int32>(PlaceNow));
	MenuStep(-1, Sky, false);
	MenuStep(-1, Sky, false);
	TestEqual(TEXT("the one before the first is the last"), Get(), FirstHour + 23);
	TestEqual(TEXT("it is 11 PM there"), Sky->GetLocalTime().GetHour(), 23);
	MenuStep(1, Sky, true);
	TestEqual(TEXT("locked: saved"), Get(), static_cast<int32>(MyClock));
	TestEqual(TEXT("locked: the drive keeps its time"), Sky->GetTimeChoice(), FirstHour + 23);
	TestEqual(TEXT("locked: the row shows the drive's time"), RowText(Sky), FString(TEXT("11 PM")));

	// A season chosen here waits for the next place, for the sun as for the trees, also when the time is changed after it.
	TestEqual(TEXT("season Today has no month of its own"), OsdsCellContext::ChosenMonth(), 0);
	const int32 Other = FDateTime::Now().GetMonth() == 6 ? OsdsSeason::Winter : OsdsSeason::Summer;
	OsdsSeason::Set(Other);
	Sky->SetTimeChoice(Noon);
	TestEqual(TEXT("the sun of this place stays in its season"), Sky->GetLocalTime().GetMonth(), FDateTime::Now().GetMonth());
	Sky->SetPlace(38.16, -122.46);
	TestEqual(TEXT("the next place has the new one"), Sky->GetLocalTime().GetMonth(), OsdsSeason::MonthOf(Other));
	OsdsSeason::Set(OsdsSeason::Today);
	Sky->SetPlace(25.78, -80.13);

	// A launch option, a console command and a film win, and stay.
	const FDateTime Fixed(2026, 11, 12, 17, 0);
	Sky->SetTimeChoice(MyClock);
	Sky->SetUtcTime(Fixed);
	Sky->SetPlace(38.16, -122.46);
	TestEqual(TEXT("a fixed time stays at a new place"), Text(Sky->GetUtcTime()), Text(Fixed));
	TestEqual(TEXT("and no choice runs"), Sky->GetTimeChoice(), static_cast<int32>(INDEX_NONE));
	Sky->SetTimeChoice(MyClock);
	Sky->StartInDaylight();
	TestTrue(TEXT("the 10:00 start is daylight, whatever the PC says"), HeightDeg(38.16, -122.46, Sky->GetUtcTime()) > 10.0);

	// A PC whose clock was never set.
	const FDateTime Old = ToUtc(FDateTime(1980, 1, 1, 0, 0), ZoneAt(25.78, -80.13));
	Sky->SetUtcTime(Old);
	TestTrue(TEXT("a sky in 1980"), FMath::IsFinite(Sky->GetReferenceEV100()) && Sky->GetSunDirection().IsNormalized());
	return true;
}

#endif
