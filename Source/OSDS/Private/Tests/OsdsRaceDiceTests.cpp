// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsRaceDice.h"

namespace
{
	constexpr EAutomationTestFlags RaceDiceTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/** A start and three restarts, as a race throws them. */
	TArray<double> RaceDiceThrows(int32 AskedSeed, int32 NewSeed, bool bRolling)
	{
		FOsdsRaceDice Dice;
		Dice.Start(AskedSeed, NewSeed);
		const FOsdsStartPlan Plan;
		TArray<double> Out;
		Out.Add(bRolling ? Dice.ThrowLeaderGoAtM(Plan) : Dice.ThrowLightsOutAtS());
		for (int32 i = 0; i < 3; ++i) Out.Add(Dice.ThrowLeaderGoAtM(Plan));
		return Out;
	}
}

/** A seed gives its race again; another seed, another race. Seed 0 takes the new one, and that one can be asked for later. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceDiceSeedTest, "OSDS.Gameplay.RaceDice.Seed", RaceDiceTestFlags)
bool FOsdsRaceDiceSeedTest::RunTest(const FString& Parameters)
{
	for (const bool bRolling : { false, true })
	{
		const TArray<double> First = RaceDiceThrows(7, 1111, bRolling);
		// The game's other dice do not reach the race's.
		(void)FMath::Rand32();
		TestTrue(TEXT("the same seed gives the same throws, bit for bit"), First == RaceDiceThrows(7, 2222, bRolling));
		TestTrue(TEXT("another seed gives others"), First != RaceDiceThrows(8, 1111, bRolling));
		TestTrue(TEXT("a negative seed is a seed too"), RaceDiceThrows(-7, 1, bRolling) == RaceDiceThrows(-7, 2, bRolling));
		TestTrue(TEXT("seed 0: a new race each time"), RaceDiceThrows(0, 1111, bRolling) != RaceDiceThrows(0, 2222, bRolling));
		TestTrue(TEXT("the seed in the log gives the race again"), RaceDiceThrows(0, 1111, bRolling) == RaceDiceThrows(1111, 5, bRolling));
		TestTrue(TEXT("a restart is not the start again"), First[1] != First[2] && First[2] != First[3]);
	}
	FOsdsRaceDice Dice;
	Dice.Start(0, 0);
	TestNotEqual(TEXT("a race's seed is never 0, which would mean a new one"), Dice.GetSeed(), 0);
	return true;
}

/** The throws keep the bounds they had before the seed, and seeds that follow each other (1, 2, 3...) are spread over them. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceDiceSpreadTest, "OSDS.Gameplay.RaceDice.Spread", RaceDiceTestFlags)
bool FOsdsRaceDiceSpreadTest::RunTest(const FString& Parameters)
{
	constexpr int32 Seeds = 10000;
	const FOsdsStartPlan Plan;  // a zone from 150 to 50 m
	int32 Tenths[10] = {}, Outside = 0, Close = 0;
	double Before = -1.0;
	for (int32 Seed = 1; Seed <= Seeds; ++Seed)
	{
		FOsdsRaceDice Dice;
		Dice.Start(Seed, 0);
		const double Share = (Dice.ThrowLightsOutAtS() - 5.4) / 1.6;
		const double GoAtM = Dice.ThrowLeaderGoAtM(Plan);
		if (Share < -1.0e-9 || Share > 1.0 + 1.0e-9 || GoAtM < 70.0 || GoAtM > 145.0) ++Outside;
		++Tenths[FMath::Clamp(FMath::FloorToInt32(Share * 10.0), 0, 9)];
		if (FMath::Abs(Share - Before) < 0.05) ++Close;
		Before = Share;
	}
	TestEqual(TEXT("lights out 5.4 to 7 s, the leader goes 145 to 70 m before the line"), Outside, 0);
	for (int32 i = 0; i < 10; ++i)
	{
		TestTrue(FString::Printf(TEXT("tenth %d of the hold: %d of %d seeds"), i + 1, Tenths[i], Seeds), Tenths[i] > 850 && Tenths[i] < 1150);
	}
	// By chance about one pair in ten is that close; without the mixing nearly every pair was.
	TestTrue(FString::Printf(TEXT("neighbouring seeds differ (%d of %d pairs close)"), Close, Seeds), Close < Seeds / 7);
	// A zone shorter than the 5 m kept free at its start does not turn round.
	FOsdsStartPlan Short;
	Short.ZoneFromM = Short.ZoneToM = 60.0;
	FOsdsRaceDice Dice;
	Dice.Start(3, 0);
	TestEqual(TEXT("a zone of no length"), Dice.ThrowLeaderGoAtM(Short), 60.0, 1.0e-6);
	return true;
}

#endif
