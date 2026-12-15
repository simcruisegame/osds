// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Async/TaskGraphInterfaces.h"
#include "Gameplay/OsdsLapBook.h"
#include "Gameplay/OsdsLogbook.h"
#include "Gameplay/OsdsMedals.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/CarDefinitionLoader.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"
#include "World/OsdsTracks.h"

namespace OsdsMedalsLogbookTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMedalsRoundTripTest, "OSDS.Gameplay.Medals.RoundTrip", OsdsMedalsLogbookTest::Flags)
bool FOsdsMedalsRoundTripTest::RunTest(const FString&)
{
	TestTrue(TEXT("at gold's time: gold"), OsdsMedals::Of(108.0, 100.0) == EOsdsMedal::Gold);
	TestTrue(TEXT("just past it: silver"), OsdsMedals::Of(108.01, 100.0) == EOsdsMedal::Silver);
	TestTrue(TEXT("just past silver: bronze"), OsdsMedals::Of(118.01, 100.0) == EOsdsMedal::Bronze);
	TestTrue(TEXT("past bronze: none"), OsdsMedals::Of(135.01, 100.0) == EOsdsMedal::None);
	TestTrue(TEXT("no lap: none"), OsdsMedals::Of(0.0, 100.0) == EOsdsMedal::None);
	TestTrue(TEXT("no planned time: none"), OsdsMedals::Of(50.0, 0.0) == EOsdsMedal::None);
	TestTrue(TEXT("no planned time: nothing to say"), OsdsMedals::TargetsText(0.0).IsEmpty());

	// A track the line can plan: a lap there goes through the lap book's file and gives the same medal.
	const FOsdsCarDefinition Car;
	const FOsdsTrack* Track = OsdsTracks::All().FindByPredicate([&](const FOsdsTrack& T) { return OsdsMedals::PlanLineTimeS(T, Car) > 0.0; });
	if (!TestNotNull(TEXT("a track with a planned lap"), Track)) return false;
	const double LineS = OsdsMedals::PlanLineTimeS(*Track, Car);
	AddInfo(FString::Printf(TEXT("%s: %s"), *Track->Id, *OsdsMedals::TargetsText(LineS)));
	for (const TPair<double, EOsdsMedal>& Case : { TPair<double, EOsdsMedal>(1.05, EOsdsMedal::Gold), TPair<double, EOsdsMedal>(1.12, EOsdsMedal::Silver),
		TPair<double, EOsdsMedal>(1.30, EOsdsMedal::Bronze), TPair<double, EOsdsMedal>(1.50, EOsdsMedal::None) })
	{
		FOsdsLapRecord Lap;
		Lap.TrackId = Track->Id;
		Lap.CarId = TEXT("car");
		Lap.LapS = LineS * Case.Key;
		FOsdsLapBook Book, Again;
		Book.Keep(Lap);
		const FString Json = Book.ToJson();
		TestFalse(TEXT("the medal itself is not stored"), Json.Contains(TEXT("medal")));
		if (!TestTrue(TEXT("the lap book reads back"), Again.FromJson(Json) && Again.Records().Num() == 1)) return false;
		TestTrue(FString::Printf(TEXT("%.2f times the line: the same medal after a save"), Case.Key), OsdsMedals::Of(Again.Records()[0].LapS, LineS) == Case.Value);
	}

	FOsdsTrack NoCourse = *Track;
	NoCourse.CourseLonLat.Reset();
	TestEqual(TEXT("a track with no course has no planned time"), OsdsMedals::PlanLineTimeS(NoCourse, Car), 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLogbookTotalsTest, "OSDS.Gameplay.Logbook.Totals", OsdsMedalsLogbookTest::Flags)
bool FOsdsLogbookTotalsTest::RunTest(const FString&)
{
	// The odometer's rules.
	FOsdsOdometer Odo;
	constexpr double StepS = 1.0 / 360.0;
	for (int32 i = 0; i < 360 * 60; ++i) Odo.Step(4, 25.0, StepS);
	TestNearlyEqual(TEXT("a minute at 25 m/s is 1500 m"), Odo.DistanceM, 1500.0, 1.0);
	TestNearlyEqual(TEXT("and 60 s"), Odo.TimeS, 60.0, 0.01);
	const double Before = Odo.DistanceM;
	for (int32 i = 0; i < 360; ++i) { Odo.Step(0, 25.0, StepS); Odo.Step(1, 25.0, StepS); Odo.Step(4, 0.05, StepS); }
	TestEqual(TEXT("in the air, on one wheel or standing: nothing"), Odo.DistanceM, Before);

	// The book: cars, states, trips, through its file.
	FOsdsLogbook Book;
	Book.AddDriving(TEXT("a"), TEXT("Car A"), 1200.0, 60.0);
	Book.AddDriving(TEXT("b"), TEXT("Car B"), 800.0, 30.0);
	Book.AddDriving(TEXT("a"), TEXT("Car A"), 300.0, 10.0);
	Book.AddDriving(TEXT("a"), TEXT("Car A"), -50.0, 10.0);
	TestTrue(TEXT("a new state"), Book.AddState(TEXT("fl")));
	TestFalse(TEXT("the same state once"), Book.AddState(TEXT("FL")));
	TestFalse(TEXT("not a state"), Book.AddState(TEXT("Florida")));
	Book.AddTrip({ TEXT("Here"), TEXT("There"), 20000.0, 1500.0, TEXT("2026-12-15T00:00:00Z") });
	FOsdsLogbook Again;
	TestTrue(TEXT("reads back"), Again.FromJson(Book.ToJson()));
	TestNearlyEqual(TEXT("total distance"), Again.TotalDistanceM(), 2300.0, 1.0);
	TestNearlyEqual(TEXT("total time"), Again.TotalTimeS(), 100.0, 0.2);
	TestTrue(TEXT("per car"), Again.Cars().Num() == 2 && Again.Cars()[0].CarName == TEXT("Car A") && FMath::IsNearlyEqual(Again.Cars()[0].DistanceM, 1500.0, 0.2));
	TestTrue(TEXT("states"), Again.States().Num() == 1 && Again.States()[0] == TEXT("FL"));
	TestTrue(TEXT("trips"), Again.TripCount() == 1 && Again.Trips().Num() == 1 && Again.Trips()[0].To == TEXT("There"));
	TestFalse(TEXT("nothing to save after reading"), Again.IsSaveDue(1.0e6));
	TestTrue(TEXT("something to save after driving"), Book.IsSaveDue(1.0e6));

	// The real car on the bench: pull away, coast; the odometer against the path its body took.
	{
		FOsdsCarDefinition Car;
		FString Error;
		if (!TestTrue(TEXT("bench car data"), FOsdsCarDefinitionLoader::LoadById(TEXT("nb2001"), Car, Error))) return false;
		constexpr double EndS = 8.0;
		bool bDone = false, bHave = false;
		FVector3d Last = FVector3d::ZeroVector;
		double PathM = 0.0;
		FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0);
		AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.03), [&](FOsdsVehicleDriverContext& C)
		{
			C.Controls = FOsdsVehicleControls();
			C.Controls.Throttle = C.SimTimeS > 0.5 && C.SimTimeS < 5.0 ? 0.6 : 0.0;
			if (bDone) return;
			if (bHave) PathM += FVector2d(C.Body.PositionM.X - Last.X, C.Body.PositionM.Y - Last.Y).Size();
			Last = C.Body.PositionM;
			bHave = true;
			if (C.SimTimeS >= EndS) bDone = true;
		});
		if (!TestNotNull(TEXT("bench car"), Vehicle)) return false;
		UOsdsVehicleMovementComponent* Movement = Vehicle->GetVehicleMovement();
		Bench.RunUntil([&]() { FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread); return bDone; }, EndS * 3.0, 1.0 / 60.0);
		const FOsdsOdometer Driven = Movement->TakeDriven();
		TestTrue(FString::Printf(TEXT("the car drove (%.1f m)"), PathM), PathM > 30.0);
		TestTrue(FString::Printf(TEXT("odometer %.2f m against a path of %.2f m: within 1 %%"), Driven.DistanceM, PathM), FMath::Abs(Driven.DistanceM - PathM) <= 0.01 * PathM);
		// A reset far away is not driving.
		Movement->ResetVehicle(FTransform(FVector(50000.0, 0.0, 10.0)));
		const double Until = Movement->GetTelemetry().SimTimeS + 0.5;
		Bench.RunUntil([&]() { FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread); return Movement->GetTelemetry().SimTimeS >= Until; }, 3.0, 1.0 / 60.0);
		TestTrue(TEXT("a reset 500 m away adds no distance"), Movement->TakeDriven().DistanceM < 1.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLogbookBrokenFileTest, "OSDS.Gameplay.Logbook.BrokenFile", OsdsMedalsLogbookTest::Flags)
bool FOsdsLogbookBrokenFileTest::RunTest(const FString&)
{
	for (const TCHAR* Text : { TEXT(""), TEXT("not json"), TEXT("{\"version\":1,\"cars\":["), TEXT("[]"), TEXT("{}"), TEXT("{\"version\":0}"), TEXT("{\"version\":99,\"cars\":[]}") })
	{
		FOsdsLogbook Book;
		Book.AddDriving(TEXT("a"), TEXT("A"), 10.0, 1.0);
		TestFalse(FString::Printf(TEXT("not read: %s"), Text), Book.FromJson(Text));
		TestTrue(TEXT("and empty"), Book.Cars().Num() == 0 && Book.States().Num() == 0 && Book.TripCount() == 0 && Book.TotalDistanceM() == 0.0);
	}
	// Wrong kinds inside a good file are passed over.
	FOsdsLogbook Book;
	TestTrue(TEXT("reads the good parts"), Book.FromJson(TEXT("{\"version\":1,\"cars\":[5,{\"car\":\"a\",\"distance_m\":-3},{\"car\":\"b\",\"distance_m\":100,\"time_s\":10}],\"states\":[1,\"TX\",\"nope\"],\"trips\":[null,{\"to\":\"X\"}]}")));
	TestTrue(TEXT("one car, one state, one trip"), Book.Cars().Num() == 1 && Book.States().Num() == 1 && Book.TripCount() == 1);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
