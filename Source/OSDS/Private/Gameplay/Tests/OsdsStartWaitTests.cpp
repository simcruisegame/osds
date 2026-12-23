// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsStartWait.h"

namespace OsdsStartWaitTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

// A long loading screen says which part held it, and for how long alone.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStartWaitTest, "OSDS.Gameplay.StartWait", OsdsStartWaitTest::Flags)
bool FOsdsStartWaitTest::RunTest(const FString&)
{
	using EGate = FOsdsStartWait::EGate;
	FOsdsStartWait W;
	const double Clock = 16777216.0 + 50.0;
	double AloneS = -1.0;
	W.Begin(Clock);
	TestTrue(TEXT("nothing ready yet"), W.Last(AloneS) == EGate::Count && AloneS == 0.0);
	W.Step(EGate::Tiles, false, Clock + 1.0);
	W.Step(EGate::CarModel, true, Clock + 4.0);
	W.Step(EGate::CarModel, true, Clock + 5.0);
	TestEqual(TEXT("the first time it was ready counts"), W.ReadyS(EGate::CarModel), 4.0, 1e-6);
	W.Step(EGate::TrafficModels, true, Clock + 12.0);
	W.Step(EGate::Tiles, true, Clock + 22.0);
	TestTrue(TEXT("the tiles were last"), W.Last(AloneS) == EGate::Tiles);
	TestEqual(TEXT("10 s alone"), AloneS, 10.0, 1e-6);
	AddInfo(W.Text());
	TestTrue(TEXT("the text says it"), W.Text().EndsWith(TEXT("LAST: start tiles, 10.0 s alone")));
	TestFalse(TEXT("a part this start does not have is not named"), W.Text().Contains(TEXT("track tiles")));
	// The start moved on (no road there): the tiles count again.
	W.Step(EGate::Tiles, false, Clock + 23.0);
	TestEqual(TEXT("not ready any more"), W.ReadyS(EGate::Tiles), -1.0, 1e-6);
	W.Begin(Clock + 100.0);
	TestEqual(TEXT("a new start forgets"), W.ReadyS(EGate::CarModel), -1.0, 1e-6);
	return true;
}

// The bar: full only when the car can be placed, and never by tiles the start does not wait for.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStartBarTest, "OSDS.Gameplay.StartBar", OsdsStartWaitTest::Flags)
bool FOsdsStartBarTest::RunTest(const FString&)
{
	FOsdsStartParts P;
	TestEqual(TEXT("nothing known yet"), P.Fraction(), 0.f);
	P.TilesTotal = 9;
	P.ModelsTotal = 5;
	float Last = 0.f;
	bool bGrows = true;
	for (int32 I = 1; I <= 5; ++I) { P.Models = I; bGrows &= P.Fraction() > Last; Last = P.Fraction(); }
	for (int32 I = 1; I <= 9; ++I)
	{
		TestTrue(TEXT("not full before the last tile"), P.Fraction() < 1.f);
		P.Tiles = I;
		bGrows &= P.Fraction() > Last;
		Last = P.Fraction();
	}
	TestTrue(TEXT("every part moves it"), bGrows);
	TestEqual(TEXT("full with the last part"), P.Fraction(), 1.f);

	P.Tiles = 8;
	TestTrue(TEXT("the words count the tiles waited for"), OsdsStartCover::Doing(P, 9).Contains(TEXT("8 of 9 tiles")));
	P.Tiles = P.TilesTotal = 27;
	P.Models = 3;
	TestTrue(TEXT("then the cars"), OsdsStartCover::Doing(P, 9).Contains(TEXT("cars")) && OsdsStartCover::Doing(P, 9).Contains(TEXT("3 of 5")));

	// A film shot never opens on a half-built world, unless that is the shot.
	TestTrue(TEXT("the loading picture lies over a film shot"), OsdsStartCover::InFilm(true, false));
	TestFalse(TEXT("not over the world being built"), OsdsStartCover::InFilm(true, true));
	TestFalse(TEXT("nor with the switch off"), OsdsStartCover::InFilm(false, false));
	return true;
}

// The screen offers the drive exactly while the start holds for the photographs, at every place of a session (4.4: first the
// words came too early at a second place, then they never came again).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPhotoWaitTest, "OSDS.Gameplay.StartWait.Photos", OsdsStartWaitTest::Flags)
bool FOsdsPhotoWaitTest::RunTest(const FString&)
{
	using namespace OsdsPhotoWait;
	constexpr double CapS = 60.0;
	auto Offers = [&](bool bRoads, int32 Waiting, double SharpenedS, bool bDriveNow = false)
	{
		return OffersDrive(true, Holds(bRoads, Waiting, SharpenedS, CapS, bDriveNow), SharpenedS > 0.0);
	};
	TestFalse(TEXT("first place: the roads are still to come"), Offers(false, 40, 0.0));
	TestTrue(TEXT("first place: the roads are there, 40 photographs are not"), Offers(true, 40, 5.0));
	TestFalse(TEXT("the player drives"), Offers(true, 40, 5.0, true));
	TestFalse(TEXT("nothing left to sharpen"), Offers(true, 0, 5.0));
	// The clock runs on from the first sharpening of the session.
	TestFalse(TEXT("second place: its roads are still to come"), Offers(false, 12, 20.0));
	TestTrue(TEXT("second place within the cap: the start holds again, so the screen says so"), Offers(true, 12, 30.0));
	TestFalse(TEXT("after the cap the start does not hold"), Offers(true, 12, 61.0));
	// A road hunt step: new tiles first, then the same wait.
	TestFalse(TEXT("a hunt step waits for its tiles"), Offers(false, 12, 40.0));
	TestTrue(TEXT("then the drive is offered again"), Offers(true, 12, 45.0));
	TestTrue(TEXT("osds.Start.HonestBar 0: offered before the roads of the second place"), OffersDrive(false, false, true));
	return true;
}

#endif
