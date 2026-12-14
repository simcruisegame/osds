// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsLoadingRally.h"

namespace OsdsLoadingRallyTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	using FRally = FOsdsLoadingRally;

	/** A scripted player who meets every tyre with the end of the car that sends it away from the other car. */
	double PerfectAxis(const FRally& R)
	{
		double Target = 0.0;
		if (R.IsInPlay() && R.BallVelocity().X < 0.0)
		{
			const double Away = R.AiY() > 0.0 ? -1.0 : 1.0;
			Target = R.Ball().Y - Away * 0.85 * (FRally::BatHalfLengthM + FRally::BallRadiusM);
		}
		const double D = Target - R.PlayerY();
		// Never inside the dead zone: this player is at the controls all the time.
		return (D >= 0.0 ? 1.0 : -1.0) * FMath::Clamp(FMath::Abs(D) * 8.0, 0.25, 1.0);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLoadingRallyBounceTest, "OSDS.Gameplay.LoadingRally.BouncesAndPoints", OsdsLoadingRallyTest::Flags)
bool FOsdsLoadingRallyBounceTest::RunTest(const FString& Parameters)
{
	using namespace OsdsLoadingRallyTest;
	// Five minutes of the two self-driving cars: the tyre stays on the court, bounces off the
	// kerbs and the cars, keeps its speed inside the limits, and points and matches are counted.
	FRally R;
	R.Reset(4u);
	int32 KerbBounces = 0, CarHits = 0, LastHits = 0;
	double MinSpeed = 1e9, MaxSpeed = 0.0, MaxOut = 0.0, MaxBatOut = 0.0;
	double LastVy = 0.0;
	bool bScoresInRange = true;
	for (int32 i = 0; i < 120 * 300; ++i)
	{
		R.Advance(FRally::StepS, 0.0);
		if (R.IsInPlay())
		{
			const double Vy = R.BallVelocity().Y;
			if (R.RallyHits() > LastHits) ++CarHits;
			else if (Vy * LastVy < 0.0) ++KerbBounces;
			LastVy = Vy;
			MinSpeed = FMath::Min(MinSpeed, R.BallSpeed());
			MaxSpeed = FMath::Max(MaxSpeed, R.BallSpeed());
			MaxOut = FMath::Max(MaxOut, FMath::Abs(R.Ball().Y) - (FRally::HalfWidthM - FRally::BallRadiusM));
		}
		else
		{
			LastVy = 0.0;
		}
		LastHits = R.RallyHits();
		MaxBatOut = FMath::Max3(MaxBatOut, FMath::Abs(R.PlayerY()) - (FRally::HalfWidthM - FRally::BatHalfLengthM), FMath::Abs(R.AiY()) - (FRally::HalfWidthM - FRally::BatHalfLengthM));
		bScoresInRange &= R.PlayerScore() <= FRally::WinScore && R.AiScore() <= FRally::WinScore && !(R.PlayerScore() == FRally::WinScore && R.AiScore() == FRally::WinScore);
	}
	AddInfo(FString::Printf(TEXT("5 min: %d points (%d to the left car), %d matches, %d car hits, %d kerb bounces, speed %.2f to %.2f"),
		R.PointsPlayed(), R.PlayerPoints(), R.MatchesPlayed(), CarHits, KerbBounces, MinSpeed, MaxSpeed));
	TestTrue(TEXT("the tyre bounces off the kerbs"), KerbBounces > 20);
	TestTrue(TEXT("the tyre bounces off the cars"), CarHits > 20);
	TestTrue(TEXT("the tyre never passes a kerb"), MaxOut <= 1e-9);
	TestTrue(TEXT("the cars stay on the court"), MaxBatOut <= 1e-9);
	TestTrue(TEXT("speed never under the serve speed"), MinSpeed >= FRally::ServeSpeedMps - 1e-6);
	TestTrue(TEXT("speed never over the limit"), MaxSpeed <= FRally::MaxSpeedMps + 1e-6);
	TestTrue(TEXT("points are scored when the tyre leaves an end"), R.PointsPlayed() >= 10);
	TestTrue(TEXT("both self-driving cars score"), R.PlayerPoints() >= 3 && R.PointsPlayed() - R.PlayerPoints() >= 3);
	TestTrue(TEXT("a match ends at 5 and a new one starts"), R.MatchesPlayed() >= 1 && bScoresInRange);
	// A rally is short enough for a loading screen: under 40 s a point on average (estimate of what feels alive).
	TestTrue(TEXT("a point takes under 40 s on average"), 300.0 / FMath::Max(R.PointsPlayed(), 1) < 40.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLoadingRallyFrameRateTest, "OSDS.Gameplay.LoadingRally.SameAtAnyFrameRate", OsdsLoadingRallyTest::Flags)
bool FOsdsLoadingRallyFrameRateTest::RunTest(const FString& Parameters)
{
	using namespace OsdsLoadingRallyTest;
	// The same 20 s of stick at 30, 60 and 120 frames a second: the same steps and the same state.
	FRally A, B, C;
	A.Reset(9u); B.Reset(9u); C.Reset(9u);
	auto Stick = [](int32 Frame30) { return FMath::Sin(Frame30 / 30.0 * 2.0); };
	for (int32 i = 0; i < 30 * 20; ++i) A.Advance(1.0 / 30.0, Stick(i));
	for (int32 i = 0; i < 60 * 20; ++i) B.Advance(1.0 / 60.0, Stick(i / 2));
	for (int32 i = 0; i < 120 * 20; ++i) C.Advance(1.0 / 120.0, Stick(i / 4));
	TestEqual(TEXT("steps at 30 and 120 fps"), A.StepsRun(), C.StepsRun());
	TestEqual(TEXT("steps at 60 and 120 fps"), B.StepsRun(), C.StepsRun());
	TestEqual(TEXT("steps in 20 s"), C.StepsRun(), static_cast<int64>(2400));
	TestTrue(TEXT("same tyre at 30 and 120 fps"), A.Ball().Equals(C.Ball(), 0.0) && A.BallVelocity().Equals(C.BallVelocity(), 0.0));
	TestTrue(TEXT("same tyre at 60 and 120 fps"), B.Ball().Equals(C.Ball(), 0.0));
	TestEqual(TEXT("same player car"), A.PlayerY(), C.PlayerY());
	TestEqual(TEXT("same score"), A.PlayerScore() * 10 + A.AiScore(), C.PlayerScore() * 10 + C.AiScore());
	// A long frame is cut to 0.1 s (12 steps): a hitch never becomes a burst of work.
	FRally D;
	TestEqual(TEXT("a 2 s frame runs 12 steps"), D.Advance(2.0, 0.0), 12);
	TestEqual(TEXT("and leaves no debt"), D.Advance(FRally::StepS, 0.0), 1);
	TestEqual(TEXT("a zero frame runs nothing"), D.Advance(0.0, 0.0), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLoadingRallyAiTest, "OSDS.Gameplay.LoadingRally.AiBeatableNotTrivial", OsdsLoadingRallyTest::Flags)
bool FOsdsLoadingRallyAiTest::RunTest(const FString& Parameters)
{
	using namespace OsdsLoadingRallyTest;
	for (const uint32 Seed : { 1u, 2u, 3u, 7u, 99u })
	{
		// Beatable: the scripted perfect player takes at least 8 of the first 10 points, inside 4 minutes.
		FRally R;
		R.Reset(Seed);
		int32 Frames = 0;
		while (R.PointsPlayed() < 10 && Frames < 120 * 240) { R.Advance(FRally::StepS, PerfectAxis(R)); ++Frames; }
		AddInfo(FString::Printf(TEXT("seed %u: perfect player %d of %d points in %.0f s"), Seed, R.PlayerPoints(), R.PointsPlayed(), Frames / 120.0));
		TestEqual(FString::Printf(TEXT("seed %u: 10 points inside 4 min"), Seed), R.PointsPlayed(), 10);
		TestTrue(FString::Printf(TEXT("seed %u: the perfect player wins"), Seed), R.PlayerPoints() >= 8);
		TestFalse(FString::Printf(TEXT("seed %u: a player at the controls is not in attract mode"), Seed), R.IsAttract());

		// Not trivial: a player who only holds "up" loses two matches without many points.
		FRally Lazy;
		Lazy.Reset(Seed);
		Frames = 0;
		while (Lazy.MatchesPlayed() < 2 && Frames < 120 * 300) { Lazy.Advance(FRally::StepS, 1.0); ++Frames; }
		TestEqual(FString::Printf(TEXT("seed %u: two matches inside 5 min against a stuck stick"), Seed), Lazy.MatchesPlayed(), 2);
		TestTrue(FString::Printf(TEXT("seed %u: holding up loses"), Seed), Lazy.LastMatchWinner() == -1 && Lazy.PlayerPoints() <= 3);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLoadingRallyAttractTest, "OSDS.Gameplay.LoadingRally.AttractAfterIdle", OsdsLoadingRallyTest::Flags)
bool FOsdsLoadingRallyAttractTest::RunTest(const FString& Parameters)
{
	using namespace OsdsLoadingRallyTest;
	FRally R;
	TestTrue(TEXT("nobody has played yet: the left car drives itself"), R.IsAttract());
	// One push of the stick takes the car over at once and moves it up.
	const double Before = R.PlayerY();
	R.Advance(0.05, 1.0);
	TestFalse(TEXT("input ends attract mode"), R.IsAttract());
	TestTrue(TEXT("the stick moves the car up"), R.PlayerY() > Before + 0.3);
	// Inside the dead zone the car stands still, and after 2 s it drives itself again.
	const double Held = R.PlayerY();
	int32 Frames = 0;
	while (!R.IsAttract() && Frames < 600) { R.Advance(1.0 / 60.0, 0.1); ++Frames; if (!R.IsAttract()) TestEqual(TEXT("no input: the car stands"), R.PlayerY(), Held); }
	TestEqual(TEXT("attract mode after 2 s without input"), Frames / 60.0, FRally::AttractAfterS, 0.05);
	// Down is down.
	R.Advance(0.05, -1.0);
	TestTrue(TEXT("the stick moves the car down"), R.PlayerY() < Held - 0.3);
	// Reset starts a new match.
	for (int32 i = 0; i < 120 * 60; ++i) R.Advance(FRally::StepS, 0.0);
	R.Reset(3u);
	TestTrue(TEXT("reset: 0-0, no points, waiting to serve"), R.PlayerScore() == 0 && R.AiScore() == 0 && R.PointsPlayed() == 0 && !R.IsInPlay() && R.StepsRun() == 0);
	return true;
}

#endif
