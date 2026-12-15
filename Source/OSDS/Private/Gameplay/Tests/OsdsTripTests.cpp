// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsLogbook.h"
#include "Gameplay/OsdsTrip.h"

namespace OsdsTripTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTripFinishTest, "OSDS.Gameplay.Trip.Finish", OsdsTripTest::Flags)
bool FOsdsTripFinishTest::RunTest(const FString&)
{
	// A made-up route, 20 km straight north at 40 degrees, as the helper would answer it. No network.
	const FOsdsRouteStop From = { TEXT("Start"), -96.0, 40.0 }, To = { TEXT("Far Town"), -96.0, 40.0 + 20000.0 / 110574.0 };
	const FString Answer = FString::Printf(TEXT("{\"status\":\"ok\",\"length_m\":20000,\"duration_s\":900,\"legs\":[{\"length_m\":20000,\"duration_s\":900,\"points\":[[%.7f,%.7f],[%.7f,%.7f]],")
		TEXT("\"names\":[[0,\"Main Street\"]],\"steps\":[{\"index\":0,\"at_m\":0,\"kind\":\"depart\",\"angle\":0,\"name\":\"Main Street\"},{\"index\":1,\"at_m\":20000,\"kind\":\"arrive\",\"angle\":0,\"name\":\"\"}]}]}"),
		From.Lon, From.Lat, To.Lon, To.Lat);
	FOsdsRoute Route;
	FString Error;
	if (!TestTrue(FString::Printf(TEXT("the route parses (%s)"), *Error), Route.ParseHelperString(Answer, { From, To }, &Error))) return false;
	TestTrue(TEXT("a surprise trip may be this long"), FOsdsTrip::IsSurpriseLength(Route.TotalLengthM()));
	TestFalse(TEXT("14 km is too short"), FOsdsTrip::IsSurpriseLength(14000.0));
	TestFalse(TEXT("61 km is too long"), FOsdsTrip::IsSurpriseLength(61000.0));
	Route.Project(FOsdsLonLatToM::CreateLambda([&](double Lon, double Lat) { return FVector2D((Lon - From.Lon) * 85394.0, -(Lat - From.Lat) * 110574.0); }));

	FOsdsTrip Trip;
	TestFalse(TEXT("no trip, no finish"), Trip.Update(To.Lon, To.Lat, 1.0, 1.0));
	Trip.Begin(From, Route.GetStops().Last());
	// Drive it at 25 m/s, 10 frames a second, until it says it is done.
	constexpr double Dt = 0.1, Mps = 25.0;
	double AlongM = 0.0;
	int32 Finishes = 0;
	while (AlongM < 20100.0 && Finishes == 0)
	{
		AlongM += Mps * Dt;
		if (Trip.Update(From.Lon, From.Lat + AlongM / 110574.0, Mps * Dt, Dt)) ++Finishes;
	}
	TestEqual(TEXT("finished"), Finishes, 1);
	TestTrue(FString::Printf(TEXT("within 60 m of the stop, not before (%.1f m short)"), 20000.0 - AlongM), 20000.0 - AlongM <= 60.0 && 20000.0 - AlongM > 60.0 - Mps * Dt - 0.5);
	TestNearlyEqual(TEXT("distance"), Trip.GetDistanceM(), AlongM, 0.1);
	TestNearlyEqual(TEXT("time"), Trip.GetTimeS(), AlongM / Mps, 0.1);
	TestNearlyEqual(TEXT("average speed"), Trip.GetAverageMps(), Mps, 0.01);
	TestFalse(TEXT("it finishes once"), Trip.Update(To.Lon, To.Lat, 1.0, 1.0));

	// Again, then cancelled: nothing at the stop.
	Trip.Begin(From, To);
	TestEqual(TEXT("again starts from nothing"), Trip.GetDistanceM(), 0.0);
	Trip.Cancel();
	TestFalse(TEXT("a cancelled trip does not finish"), Trip.Update(To.Lon, To.Lat, 1.0, 1.0));

	// Into the logbook.
	FOsdsLogbook Book, Read;
	Book.AddTrip({ From.Title, To.Title, 19940.0, 797.6, TEXT("2026-12-15T12:00:00Z") });
	TestTrue(TEXT("in the logbook"), Read.FromJson(Book.ToJson()) && Read.TripCount() == 1 && Read.Trips()[0].To == TEXT("Far Town"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTripSurpriseTest, "OSDS.Gameplay.Trip.Surprise", OsdsTripTest::Flags)
bool FOsdsTripSurpriseTest::RunTest(const FString&)
{
	const TArray<FOsdsRouteStop> Towns = FOsdsTrip::ParseTowns(TEXT("[{\"title\":\"Near\",\"lon\":-96.02,\"lat\":40.0},{\"title\":\"Good\",\"lon\":-96.0,\"lat\":40.15},{\"title\":\"Also\",\"lon\":-95.83,\"lat\":40.0},{\"title\":\"Far\",\"lon\":-96.0,\"lat\":40.5},{\"lon\":1,\"lat\":2},5]"));
	TestEqual(TEXT("four towns read"), Towns.Num(), 4);
	FRandomStream Rng(7);
	const TArray<FOsdsRouteStop> Picks = FOsdsTrip::Shortlist(Towns, -96.0, 40.0, Rng);
	TestEqual(TEXT("not the near one, not the far one"), Picks.Num(), 2);
	for (const FOsdsRouteStop& P : Picks) TestTrue(TEXT("a good one"), P.Title == TEXT("Good") || P.Title == TEXT("Also"));
	TestEqual(TEXT("no more than asked"), FOsdsTrip::Shortlist(Towns, -96.0, 40.0, Rng, 1).Num(), 1);
	TestEqual(TEXT("a broken answer has no towns"), FOsdsTrip::ParseTowns(TEXT("No network")).Num(), 0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
