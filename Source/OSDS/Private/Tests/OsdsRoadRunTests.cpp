// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Algo/BinarySearch.h"
#include "CollisionQueryParams.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "Gameplay/OsdsDriveHud.h"
#include "Gameplay/OsdsFamousRoads.h"
#include "Gameplay/OsdsLapBook.h"
#include "Gameplay/OsdsLapTimer.h"
#include "Tests/VehicleBenches.h"
#include "Tests/VehicleBenchWorld.h"
#include "World/OsdsTraffic.h"

namespace OsdsRoadRunTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	constexpr double StepS = 1.0 / 120.0;

	/** A made-up mountain road, about 3.6 km: it winds 60 m to each side every 400 m on its way north. */
	struct FRoad
	{
		FOsdsFamousRoad Famous;
		TArray<FVector2d> Path;   // metres east and north of the road's start, about every metre
		TArray<double> Cum;
		double Kx = 0.0, Ky = 110574.0;

		FRoad()
		{
			Famous.Id = TEXT("road:test");
			Famous.Title = TEXT("Test road");
			Famous.Start = FOsdsPlace::Make(-83.92, 35.47, TEXT("Start"));
			Kx = 111320.0 * FMath::Cos(FMath::DegreesToRadians(35.47));
			for (double Y = -30.0; Y <= 3000.0; Y += 0.8)
			{
				const FVector2d P(60.0 * FMath::Sin(2.0 * UE_DOUBLE_PI * Y / 400.0), Y);
				Cum.Add(Path.Num() > 0 ? Cum.Last() + FVector2d::Distance(Path.Last(), P) : 0.0);
				Path.Add(P);
			}
		}

		double LengthM() const { return Cum.Last(); }
		FVector2d At(double S) const
		{
			const int32 i = FMath::Clamp(Algo::LowerBound(Cum, S) - 1, 0, Path.Num() - 2);
			return FMath::Lerp(Path[i], Path[i + 1], FMath::Clamp((S - Cum[i]) / (Cum[i + 1] - Cum[i]), 0.0, 1.0));
		}
		FVector2d LonLat(const FVector2d& P) const { return FVector2d(Famous.Start.Lon + P.X / Kx, Famous.Start.Lat + P.Y / Ky); }
		/** The route as the map helper gives it: a point about every 12 m. */
		TArray<FVector2D> Route(double FromM = 0.0, double AsideM = 0.0) const
		{
			TArray<FVector2D> Out;
			for (double S = FromM; S < LengthM(); S += 12.0) Out.Add(LonLat(At(S) + FVector2d(AsideM, 0.0)));
			Out.Add(LonLat(Path.Last() + FVector2d(AsideM, 0.0)));
			return Out;
		}
	};

	struct FDrive
	{
		const FRoad& Road;
		FOsdsLapTimer Timer;
		double T = 0.0;
		/** Where the car was at each step of the running run: its time and place (the timer's metres). */
		TArray<FVector3d> Truth;
		TArray<EOsdsLapEvent> Events;

		FDrive(const FRoad& InRoad, const FOsdsLapGate& Gate) : Road(InRoad) { Timer.SetGate(Gate); }

		void Step(const FVector2d& P, double SpeedMps, bool bReset = false)
		{
			T += StepS;
			const FVector2d LL = Road.LonLat(P);
			FOsdsLapSample S;
			S.TimeS = T;
			S.Lon = LL.X;
			S.Lat = LL.Y;
			S.ForwardSpeedMps = SpeedMps;
			S.bReset = bReset;
			const EOsdsLapEvent E = Timer.Update(S);
			if (E != EOsdsLapEvent::None) Events.Add(E);
			if (E == EOsdsLapEvent::Started) Truth.Reset();
			if (Timer.IsTiming())
			{
				const FVector2d M = Timer.ToLocal(LL.X, LL.Y);
				Truth.Add(FVector3d(M.X, M.Y, Timer.CurrentLapS()));
			}
		}
		/** Along the road from S0 to S1 (backward when S1 is less), at a steady speed, to one side of its middle. */
		void Along(double S0, double S1, double SpeedMps, double AsideM = 0.0)
		{
			const int32 N = FMath::CeilToInt32(FMath::Abs(S1 - S0) / (SpeedMps * StepS));
			for (int32 i = 1; i <= N; ++i) Step(Road.At(FMath::Lerp(S0, S1, double(i) / N)) + FVector2d(AsideM, 0.0), SpeedMps);
		}
		void Stand(double S, double Seconds) { for (double E = T + Seconds; T < E;) Step(Road.At(S), 0.0); }
		int32 Count(EOsdsLapEvent E) const { int32 N = 0; for (const EOsdsLapEvent X : Events) N += X == E ? 1 : 0; return N; }
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadRunGhostTest, "OSDS.Gameplay.RoadRun.Ghost", OsdsRoadRunTest::Flags)
bool FOsdsRoadRunGhostTest::RunTest(const FString&)
{
	using namespace OsdsRoadRunTest;
	const FRoad Road;
	FOsdsLapGate Gate;
	if (!TestTrue(TEXT("the route makes a gate"), OsdsFamousRoads::MakeGate(Road.Famous, Road.Route(), {}, Gate))) return false;
	const double L = Road.LengthM();

	// A drive with stops: each comes a little further past a kept point of the path, with a crawl before it.
	FDrive Drive(Road, Gate);
	double S = 0.0;
	for (int32 k = 1; k <= 12; ++k)
	{
		const double To = 250.0 * k + 0.17 * k;
		Drive.Along(S, To, 22.0, 1.5);
		Drive.Along(To, To + 1.0 + 0.07 * k, 1.0, 1.5);
		S = To + 1.0 + 0.07 * k;
		const FVector2d Here = Road.At(S) + FVector2d(1.5, 0.0);
		for (int32 i = 0; i < 8 * 120; ++i) Drive.Step(Here, 0.0);
	}
	Drive.Along(S, L, 22.0, 1.5);
	TestTrue(TEXT("one start, one finish"), Drive.Events.Num() == 2 && Drive.Events[0] == EOsdsLapEvent::Started && Drive.Events[1] == EOsdsLapEvent::Completed);
	if (!TestTrue(FString::Printf(TEXT("the run counts (%s)"), *Drive.Timer.LastInvalidReason()), Drive.Timer.IsLastValid())) return false;
	TestFalse(TEXT("the finish does not start another run"), Drive.Timer.IsTiming());

	// Through the lap book's file, then the ghost against where the car really was at each step.
	FOsdsLapRecord Rec;
	Rec.TrackId = Gate.TrackId;
	Rec.CarId = TEXT("car");
	Rec.LapS = Drive.Timer.LastLapS();
	Rec.Trace = Drive.Timer.LastTrace();
	FOsdsLapBook Book, Again;
	Book.Keep(Rec);
	if (!TestTrue(TEXT("the book reads back"), Again.FromJson(Book.ToJson()) && Again.Find(Gate.TrackId, TEXT("car")))) return false;
	FOsdsLapTimer Ghost;
	Ghost.SetGate(Gate);
	Ghost.SetReference(Again.Find(Gate.TrackId, TEXT("car"))->ToReference());
	double Worst = 0.0, WorstAtS = 0.0;
	int32 Looked = 0;
	for (const FVector3d& P : Drive.Truth)
	{
		FVector2d M, Dir;
		if (P.Z > Rec.LapS || !Ghost.ReferenceAt(P.Z, M, Dir)) continue;
		++Looked;
		const double D = FVector2d::Distance(M, FVector2d(P.X, P.Y));
		if (D > Worst) { Worst = D; WorstAtS = P.Z; }
	}
	AddInfo(FString::Printf(TEXT("ROADRUN %.0f m in %.1f s, %d path points; ghost at most %.2f m off (at %.1f s, %d looks)"), Gate.LapLengthM, Rec.LapS, Rec.Trace.Num(), Worst, WorstAtS, Looked));
	TestTrue(TEXT("looked at the whole run"), Looked > Drive.Truth.Num() * 95 / 100);
	TestTrue(FString::Printf(TEXT("the ghost stays within 1 m of the drive (%.2f m)"), Worst), Worst < 1.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadRunRulesTest, "OSDS.Gameplay.RoadRun.Rules", OsdsRoadRunTest::Flags)
bool FOsdsRoadRunRulesTest::RunTest(const FString&)
{
	using namespace OsdsRoadRunTest;
	const FRoad Road;
	FOsdsLapGate Gate;
	if (!TestTrue(TEXT("the route makes a gate"), OsdsFamousRoads::MakeGate(Road.Famous, Road.Route(), {}, Gate))) return false;
	const double L = Road.LengthM();
	{
		FDrive D(Road, Gate);
		D.Along(L, 0.0, 25.0);
		TestTrue(TEXT("the whole road the wrong way: no clock, no time"), D.Events.Num() == 0 && !D.Timer.IsTiming() && D.Timer.CompletedLaps() == 0);
	}
	{
		FDrive D(Road, Gate);
		D.Along(0.0, 1500.0, 25.0);
		D.Along(1500.0, 1430.0, 10.0);
		D.Along(1430.0, L, 25.0);
		TestTrue(FString::Printf(TEXT("70 m back the way it came: not counted (%s)"), *D.Timer.LastInvalidReason()),
			D.Timer.CompletedLaps() == 1 && !D.Timer.IsLastValid() && D.Timer.LastInvalidReason() == TEXT("wrong way"));
		TestEqual(TEXT("and no best time"), D.Timer.BestLapS(), 0.0);
	}
	{
		FDrive D(Road, Gate);
		D.Along(0.0, 1500.0, 25.0);
		D.Along(1500.0, 1480.0, 5.0);
		D.Along(1480.0, L, 25.0);
		TestTrue(TEXT("20 m back to turn round after a spin still counts"), D.Timer.IsLastValid());
	}
	{
		// Put back on the road by the game, on the spot: the run does not count. From the start again: it does.
		FDrive D(Road, Gate);
		D.Along(0.0, 1500.0, 25.0);
		D.Step(Road.At(1500.0), 0.0, true);
		D.Along(1500.0, L, 25.0);
		TestTrue(FString::Printf(TEXT("a reset: not counted (%s)"), *D.Timer.LastInvalidReason()),
			D.Timer.CompletedLaps() == 1 && !D.Timer.IsLastValid() && D.Timer.LastInvalidReason() == TEXT("reset"));
		D.Step(Road.At(0.0), 0.0, true);
		D.Along(0.0, L, 25.0);
		TestTrue(TEXT("a new run from the start counts"), D.Timer.CompletedLaps() == 2 && D.Timer.IsLastValid());
		TestEqual(TEXT("and is timed from line to line"), D.Timer.LastLapS(), Gate.LapLengthM / 25.0, 0.5);
	}
	{
		// Restarted half way: back over the start line, the clock starts again.
		FDrive D(Road, Gate);
		D.Along(0.0, 900.0, 25.0);
		D.Step(Road.At(0.0), 0.0, true);
		D.Along(0.0, L, 25.0);
		TestTrue(TEXT("a restart: two starts, one run, and it counts"), D.Count(EOsdsLapEvent::Started) == 2 && D.Timer.CompletedLaps() == 1 && D.Timer.IsLastValid());
	}
	{
		// Straight across from one bend to the next, 60 m and more from the road.
		FDrive D(Road, Gate);
		D.Along(0.0, 1500.0, 25.0);
		const FVector2d From = Road.At(1500.0), Out = From + FVector2d(-90.0, 0.0);
		for (int32 i = 1; i <= 600; ++i) D.Step(FMath::Lerp(From, Out, i / 600.0), 18.0);
		for (int32 i = 1; i <= 600; ++i) D.Step(FMath::Lerp(Out, From, i / 600.0), 18.0);
		D.Along(1500.0, L, 25.0);
		TestTrue(FString::Printf(TEXT("away from the road: not counted (%s)"), *D.Timer.LastInvalidReason()), D.Timer.CompletedLaps() == 1 && !D.Timer.IsLastValid());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadRunLinesTest, "OSDS.Gameplay.RoadRun.Lines", OsdsRoadRunTest::Flags)
bool FOsdsRoadRunLinesTest::RunTest(const FString&)
{
	using namespace OsdsRoadRunTest;
	const FRoad Road;
	FOsdsLapGate First, Again;
	if (!TestTrue(TEXT("the route makes a gate"), OsdsFamousRoads::MakeGate(Road.Famous, Road.Route(), {}, First))) return false;
	FOsdsLapSplit Start;
	Start.Lon = First.OriginLon;
	Start.Lat = First.OriginLat;
	Start.BearingDeg = First.BearingDeg;
	// The next day the car stood 20 m further on: the same two lines, so the same run.
	TestTrue(TEXT("the kept lines are on the next route"), OsdsFamousRoads::MakeGate(Road.Famous, Road.Route(20.0), { Start, First.Finish }, Again));
	TestTrue(TEXT("the start line has not moved"), Again.OriginLon == First.OriginLon && Again.OriginLat == First.OriginLat && Again.BearingDeg == First.BearingDeg);
	TestEqual(TEXT("nor the run's length"), Again.LapLengthM, First.LapLengthM, 2.0);
	TestFalse(TEXT("a road 100 m away is not this one"), OsdsFamousRoads::MakeGate(Road.Famous, Road.Route(0.0, 100.0), { Start, First.Finish }, Again));

	// The four roads: each has its own key, and only its own route is taken for it.
	TSet<FString> Ids;
	for (const FOsdsFamousRoad& R : OsdsFamousRoads::All())
	{
		TestTrue(FString::Printf(TEXT("%s has a key of its own"), *R.Title), R.Id.StartsWith(TEXT("road:")) && !Ids.Contains(R.Id));
		Ids.Add(R.Id);
		FOsdsRouteStop From;
		From.Lon = R.Start.Lon;
		From.Lat = R.Start.Lat;
		TArray<FOsdsRouteStop> Stops = { From };
		Stops.Append(R.Stops);
		TestTrue(TEXT("its route is known"), OsdsFamousRoads::OfRoute(Stops) == &R);
		Stops[0].Lat += 0.05;  // 5.5 km off: a route from somewhere on the way
		TestNull(TEXT("a route from half way is not"), OsdsFamousRoads::OfRoute(Stops));
	}
	TestEqual(TEXT("four roads"), Ids.Num(), 4);
	return true;
}

/** Traffic stays on the famous roads: a ghost that meets a car stays on the road under it, not on its roof. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadRunTrafficTest, "OSDS.Gameplay.RoadRun.GhostUnderTraffic", OsdsRoadRunTest::Flags)
bool FOsdsRoadRunTrafficTest::RunTest(const FString&)
{
	FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 100.0);
	if (!TestTrue(TEXT("bench world"), Bench.IsValid())) return false;
	// The pad's top is at 0. Two cars one over the other, each with its solid box.
	for (const double Z : { 100.0, 250.0 })
	{
		if (!TestNotNull(TEXT("traffic car"), Bench.GetWorld()->SpawnActor<AOsdsTrafficCar>(FVector(1000.0, 0.0, Z), FRotator::ZeroRotator))) return false;
	}
	int32 Frames = 0;
	Bench.RunUntil([&]() { return Frames++ >= 3; }, 1.0);
	const FVector From(1000.0, 0.0, 400.0);
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(OsdsRoadRunTraffic), false);
	FHitResult Hit;
	TestTrue(TEXT("a plain look down stops at a roof"),
		Bench.GetWorld()->LineTraceSingleByChannel(Hit, From, From - FVector(0.0, 0.0, 8000.0), ECC_Visibility, Query) && Hit.ImpactPoint.Z > 50.0);
	TestTrue(TEXT("the ghost's ground is found"), FOsdsDriveHud::GhostGround(*Bench.GetWorld(), From, Query, Hit));
	TestTrue(FString::Printf(TEXT("and it is the road (%.1f cm)"), Hit.ImpactPoint.Z), FMath::Abs(Hit.ImpactPoint.Z) < 1.0);
	return true;
}

#endif
