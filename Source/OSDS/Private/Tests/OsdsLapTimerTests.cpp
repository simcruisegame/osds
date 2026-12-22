// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsLapBook.h"
#include "Gameplay/OsdsLapTimer.h"

namespace
{
	constexpr EAutomationTestFlags LapTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/** A circular test track: the line at the circle's southmost point, racing east (counter-clockwise seen from above). */
	struct FCircle
	{
		FOsdsLapTimer Timer;
		double RadiusM = 300.0;
		double DegPerMLon = 0.0, DegPerMLat = 0.0;
		FOsdsLapGate Gate;

		explicit FCircle(double InRadius = 300.0) : RadiusM(InRadius)
		{
			Gate.TrackId = TEXT("circle");
			Gate.OriginLon = -81.07;
			Gate.OriginLat = 29.19;
			Gate.BearingDeg = 90.0;
			Gate.HalfWidthM = 7.0;
			Gate.LapLengthM = 2.0 * UE_DOUBLE_PI * RadiusM;
			Timer.SetGate(Gate);
			DegPerMLon = 1.0e-3 / Timer.ToLocal(Gate.OriginLon + 1.0e-3, Gate.OriginLat).X;
			DegPerMLat = 1.0e-3 / Timer.ToLocal(Gate.OriginLon, Gate.OriginLat + 1.0e-3).Y;
		}

		/** The sample at distance S (m) round the circle from the line, offset Out metres outward. */
		FOsdsLapSample At(double TimeS, double S, double SpeedMps, double OutM = 0.0)
		{
			const double A = S / RadiusM - 0.5 * UE_DOUBLE_PI;  // 0 m: the bottom of the circle
			const double R = RadiusM + OutM;
			const FVector2d P(R * FMath::Cos(A), RadiusM + R * FMath::Sin(A));
			FOsdsLapSample Out;
			Out.TimeS = TimeS;
			Out.Lon = Gate.OriginLon + P.X * DegPerMLon;
			Out.Lat = Gate.OriginLat + P.Y * DegPerMLat;
			Out.ForwardSpeedMps = SpeedMps;
			return Out;
		}

		/** Drive from S0 to S1 at a steady speed, sampling every Step seconds starting at T0; returns the end time. */
		double Drive(double T0, double S0, double S1, double SpeedMps, double Step, TArray<EOsdsLapEvent>* Events = nullptr,
			TFunctionRef<void(FOsdsLapSample&)> Edit = [](FOsdsLapSample&) {})
		{
			double T = T0;
			for (double S = S0; S <= S1; S += SpeedMps * Step, T += Step)
			{
				FOsdsLapSample Sample = At(T, S, SpeedMps);
				Edit(Sample);
				const EOsdsLapEvent E = Timer.Update(Sample);
				if (Events && E != EOsdsLapEvent::None) Events->Add(E);
			}
			return T;
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLapTimerCrossingTest, "OSDS.Gameplay.LapTimer.Crossing", LapTestFlags)
bool FOsdsLapTimerCrossingTest::RunTest(const FString& Parameters)
{
	// A lap at 40 m/s sampled at 60 Hz and at 360 Hz, the line at every phase of a sample step:
	// the interpolated time is within 0.5 ms of the true lap (circumference / speed).
	double Worst = 0.0;
	for (const double Step : { 1.0 / 60.0, 1.0 / 360.0 })
	{
		for (int32 Phase = 0; Phase < 7; ++Phase)
		{
			FCircle C;
			const double V = 40.0;
			const double Start = -30.0 - Phase * V * Step / 7.0;
			TArray<EOsdsLapEvent> Events;
			C.Drive(0.0, Start, 2.0 * C.Gate.LapLengthM + 30.0, V, Step, &Events);
			TestEqual(TEXT("start, lap, lap"), Events.Num(), 3);
			TestEqual(TEXT("two laps"), C.Timer.CompletedLaps(), 2);
			TestTrue(TEXT("valid"), C.Timer.IsLastValid());
			Worst = FMath::Max(Worst, FMath::Abs(C.Timer.LastLapS() - C.Gate.LapLengthM / V));
			TestEqual(TEXT("best is the lap (two laps alike)"), C.Timer.BestLapS(), C.Timer.LastLapS(), 0.0005);
		}
	}
	AddInfo(FString::Printf(TEXT("LAPTIMER worst crossing error %.3f ms"), Worst * 1000.0));
	TestTrue(TEXT("crossing error under 0.5 ms"), Worst < 0.0005);

	TestEqual(TEXT("format over a minute"), FOsdsLapTimer::Format(83.4567), FString(TEXT("1:23.457")));
	TestEqual(TEXT("format under a minute"), FOsdsLapTimer::Format(47.1), FString(TEXT("47.100")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLapTimerRulesTest, "OSDS.Gameplay.LapTimer.Rules", LapTestFlags)
bool FOsdsLapTimerRulesTest::RunTest(const FString& Parameters)
{
	const double V = 40.0, Step = 1.0 / 60.0;
	{
		// Rule 1: crossing the line's extension 40 m inside the track (the pit lane, the infield) does not time.
		FCircle C;
		TArray<EOsdsLapEvent> Events;
		C.Drive(0.0, -30.0, 30.0, V, Step, &Events, [&](FOsdsLapSample& S) { const FOsdsLapSample In = C.At(S.TimeS, S.TimeS * V - 30.0, V, -40.0); S.Lon = In.Lon; S.Lat = In.Lat; });
		TestEqual(TEXT("rule 1: no start off the line"), Events.Num(), 0);
	}
	{
		// Rule 2: a backward crossing drops the lap.
		FCircle C;
		TArray<EOsdsLapEvent> Events;
		double T = C.Drive(0.0, -30.0, 60.0, V, Step, &Events);
		T = C.Drive(T, 0.0, 90.0, V, Step, &Events, [&](FOsdsLapSample& S) { const FOsdsLapSample In = C.At(S.TimeS, 60.0 - (S.TimeS - 2.25) * V, -V); S.Lon = In.Lon; S.Lat = In.Lat; S.ForwardSpeedMps = -V; });
		TestTrue(TEXT("rule 2: started then cancelled"), Events.Num() >= 2 && Events[1] == EOsdsLapEvent::Cancelled);
		TestFalse(TEXT("rule 2: not timing"), C.Timer.IsTiming());
	}
	{
		// Rule 3: across the infield (a quarter of the lap driven) is a short cut.
		FCircle C;
		double T = C.Drive(0.0, -30.0, 30.0, V, Step);
		T = C.Drive(T, C.Gate.LapLengthM * 0.75, C.Gate.LapLengthM + 30.0, V, Step);
		TestEqual(TEXT("rule 3: a lap ended"), C.Timer.CompletedLaps(), 1);
		TestFalse(TEXT("rule 3: short cut is not valid"), C.Timer.IsLastValid());
		TestEqual(TEXT("rule 3: reason"), C.Timer.LastInvalidReason(), FString(TEXT("short cut")));
	}
	{
		// Rule 5: the game moved the car mid-lap.
		FCircle C;
		int32 N = 0;
		C.Drive(0.0, -30.0, C.Gate.LapLengthM + 30.0, V, Step, nullptr, [&](FOsdsLapSample& S) { S.bReset = (++N == 900); });
		TestFalse(TEXT("rule 5: a reset lap is not valid"), C.Timer.IsLastValid());
		TestEqual(TEXT("rule 5: reason"), C.Timer.LastInvalidReason(), FString(TEXT("reset")));
	}
	{
		// On a race's grid the running lap is abandoned: no time, no reason, and the next crossing starts a lap that counts.
		FCircle C;
		double T = C.Drive(0.0, -30.0, 200.0, V, Step);
		TestTrue(TEXT("grid: a lap was running"), C.Timer.IsTiming());
		C.Timer.AbandonLap();
		TestFalse(TEXT("grid: the lap is over"), C.Timer.IsTiming());
		TestTrue(TEXT("grid: no reason shown"), C.Timer.RunningInvalidReason().IsEmpty());
		TestEqual(TEXT("grid: no lap counted"), C.Timer.CompletedLaps(), 0);
		C.Drive(T + 10.0, -60.0, C.Gate.LapLengthM + 30.0, V, Step);
		TestEqual(TEXT("grid: the lap from the grid counted"), C.Timer.CompletedLaps(), 1);
		TestTrue(TEXT("grid: and it is valid"), C.Timer.IsLastValid());
	}
	{
		// Rule 6: 3 s off the surface.
		FCircle C;
		C.Drive(0.0, -30.0, C.Gate.LapLengthM + 30.0, V, Step, nullptr, [&](FOsdsLapSample& S) { S.bOnTrack = !(S.TimeS > 10.0 && S.TimeS < 13.0); });
		TestFalse(TEXT("rule 6: off track"), C.Timer.IsLastValid());
		TestEqual(TEXT("rule 6: reason"), C.Timer.LastInvalidReason(), FString(TEXT("off track")));
	}
	{
		// Rule 6: a one-second wheel-drop is fine.
		FCircle C;
		C.Drive(0.0, -30.0, C.Gate.LapLengthM + 30.0, V, Step, nullptr, [&](FOsdsLapSample& S) { S.bOnTrack = !(S.TimeS > 10.0 && S.TimeS < 11.0); });
		TestTrue(TEXT("rule 6: a short drop counts"), C.Timer.IsLastValid());
	}
	{
		// Rule 7: backing up for 3 s (reported speed only; the car still goes round).
		FCircle C;
		C.Drive(0.0, -30.0, C.Gate.LapLengthM + 30.0, V, Step, nullptr, [&](FOsdsLapSample& S) { if (S.TimeS > 10.0 && S.TimeS < 13.0) S.ForwardSpeedMps = -3.0; });
		TestFalse(TEXT("rule 7: reversed"), C.Timer.IsLastValid());
	}
	{
		// Rule 4: a lap at 150 m/s is not believed.
		FCircle C;
		C.Drive(0.0, -30.0, C.Gate.LapLengthM + 60.0, 150.0, Step);
		TestFalse(TEXT("rule 4: too fast"), C.Timer.IsLastValid());
		TestEqual(TEXT("rule 4: reason"), C.Timer.LastInvalidReason(), FString(TEXT("too fast")));
		TestEqual(TEXT("rule 4: no best"), C.Timer.BestLapS(), 0.0);
	}
	{
		// Rule 8: one sample second missing (a hitch).
		FCircle C;
		int32 N = 0;
		C.Drive(0.0, -30.0, C.Gate.LapLengthM + 30.0, V, Step, nullptr, [&](FOsdsLapSample& S) { ++N; if (N > 600 && N < 660) S.TimeS = -1.0; });
		TestFalse(TEXT("rule 8: a gap"), C.Timer.IsLastValid());
	}
	{
		// Standing start: placed 2 m past the line, parked for 3 s, then a lap at 40 m/s from the
		// moment it moves. The lap counts and runs from the pull-away, not from the placing.
		FCircle C;
		TArray<EOsdsLapEvent> Events;
		for (double T = 0.0; T < 3.0; T += Step)
		{
			FOsdsLapSample Parked = C.At(T, 2.0, 0.0);
			const EOsdsLapEvent E = C.Timer.Update(Parked);
			if (E != EOsdsLapEvent::None) Events.Add(E);
		}
		TestEqual(TEXT("standing: no clock while parked"), Events.Num(), 0);
		C.Drive(3.0, 2.0, C.Gate.LapLengthM + 30.0, V, Step, &Events);
		TestTrue(TEXT("standing: started, then a lap"), Events.Num() == 2 && Events[0] == EOsdsLapEvent::Started && Events[1] == EOsdsLapEvent::Completed);
		TestTrue(TEXT("standing: the lap counts"), C.Timer.IsLastValid());
		// The car moves off at 3.0 s (its last look standing still); the line comes (L - 2 m) / V later.
		TestEqual(TEXT("standing: timed from the pull-away"), C.Timer.LastLapS(), (C.Gate.LapLengthM - 2.0) / V, 0.001);
	}
	{
		// Best keeps the faster valid lap; an invalid faster lap does not replace it.
		FCircle C;
		double T = C.Drive(0.0, -30.0, C.Gate.LapLengthM + 10.0, 40.0, Step);
		const double First = C.Timer.LastLapS();
		T = C.Drive(T, C.Gate.LapLengthM + 10.0 - C.Gate.LapLengthM, C.Gate.LapLengthM + 10.0, 45.0, Step, nullptr,
			[&](FOsdsLapSample& S) { S.bOnTrack = !(S.TimeS > T + 5.0 && S.TimeS < T + 8.0); });
		TestFalse(TEXT("second lap off track"), C.Timer.IsLastValid());
		TestEqual(TEXT("best is the valid first lap"), C.Timer.BestLapS(), First, 1.0e-9);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLapTimerDeltaTest, "OSDS.Gameplay.LapTimer.Delta", LapTestFlags)
bool FOsdsLapTimerDeltaTest::RunTest(const FString& Parameters)
{
	// Three flying laps in 40, 42 and 38 s on the circle, sampled at 60 Hz (plus a sample exactly
	// mid-lap): the first lap makes the split lines and becomes the reference; mid-way round the
	// 42 s lap the delta reads +1.000 s, round the 38 s lap -1.000 s; each lap's sectors add up
	// to the lap; the slow lap's sectors are amber, the fast lap's purple.
	FCircle C;
	const double L = C.Gate.LapLengthM;
	const double LapTimes[3] = { 40.0, 42.0, 38.0 };
	const double V0 = L / LapTimes[0];
	const double T0 = 30.0 / V0;  // the run-up from 30 m before the line
	TArray<double> LapStart = { T0 };
	for (const double Lap : LapTimes) LapStart.Add(LapStart.Last() + Lap);
	auto SAt = [&](double T, double& OutV)
	{
		if (T <= T0) { OutV = V0; return -30.0 + V0 * T; }
		for (int32 k = 0; k < 3; ++k)
		{
			if (T <= LapStart[k + 1]) { OutV = L / LapTimes[k]; return k * L + L * (T - LapStart[k]) / LapTimes[k]; }
		}
		OutV = L / LapTimes[2];
		return 3.0 * L + OutV * (T - LapStart[3]);
	};
	TArray<double> Times;
	for (double T = 0.0; T < LapStart[3] + 2.0; T += 1.0 / 60.0) Times.Add(T);
	const double Mid1 = LapStart[1] + 0.5 * LapTimes[1], Mid2 = LapStart[2] + 0.5 * LapTimes[2];
	Times.Append({ LapStart[0], LapStart[1], LapStart[2], LapStart[3], Mid1, Mid2 });
	Times.Sort();

	double DeltaMid1 = 0.0, DeltaMid2 = 0.0;
	bool bDelta1 = false, bDelta2 = false;
	TArray<double> Laps, SectorSums;
	TArray<TArray<EOsdsSectorMark>> Marks;
	TArray<TArray<double>> Sectors;
	double Prev = -1.0;
	for (const double T : Times)
	{
		if (T <= Prev + 1.0e-9) continue;
		Prev = T;
		double V = 0.0;
		const double S = SAt(T, V);
		if (C.Timer.Update(C.At(T, S, V)) == EOsdsLapEvent::Completed)
		{
			Laps.Add(C.Timer.LastLapS());
			SectorSums.Add(C.Timer.LastSectorS(0) + C.Timer.LastSectorS(1) + C.Timer.LastSectorS(2));
			Marks.Add({ C.Timer.LastSectorMark(0), C.Timer.LastSectorMark(1), C.Timer.LastSectorMark(2) });
			Sectors.Add({ C.Timer.LastSectorS(0), C.Timer.LastSectorS(1), C.Timer.LastSectorS(2) });
		}
		if (FMath::IsNearlyEqual(T, Mid1, 1.0e-9)) bDelta1 = C.Timer.GetDeltaS(DeltaMid1);
		if (FMath::IsNearlyEqual(T, Mid2, 1.0e-9)) bDelta2 = C.Timer.GetDeltaS(DeltaMid2);
	}
	AddInfo(FString::Printf(TEXT("LAPTIMER delta mid-lap: 42 s lap %+.4f s, 38 s lap %+.4f s"), DeltaMid1, DeltaMid2));
	if (!TestEqual(TEXT("three laps"), Laps.Num(), 3)) return false;
	for (int32 k = 0; k < 3; ++k)
	{
		AddInfo(FString::Printf(TEXT("LAPTIMER lap %d %.4f s, sectors %.4f %.4f %.4f"), k + 1, Laps[k], Sectors[k][0], Sectors[k][1], Sectors[k][2]));
		TestEqual(FString::Printf(TEXT("lap %d time"), k + 1), Laps[k], LapTimes[k], 0.001);
		TestEqual(FString::Printf(TEXT("lap %d: the sectors add up to the lap within 1 ms"), k + 1), SectorSums[k], Laps[k], 0.001);
		for (int32 i = 0; i < 3; ++i)
		{
			TestEqual(FString::Printf(TEXT("lap %d sector %d is about a third"), k + 1, i + 1), Sectors[k][i], LapTimes[k] / 3.0, 0.1);
		}
	}
	TestTrue(TEXT("the first lap made the split lines"), C.Timer.HasSplits() && C.Timer.GetGate().Splits.Num() == 2);
	TestTrue(TEXT("a delta mid-way round the second lap"), bDelta1);
	TestEqual(TEXT("40 s best, 42 s lap: +1.000 s mid-lap"), DeltaMid1, 1.0, 0.001);
	TestTrue(TEXT("a delta mid-way round the third lap"), bDelta2);
	TestEqual(TEXT("40 s best, 38 s lap: -1.000 s mid-lap"), DeltaMid2, -1.0, 0.001);
	for (int32 i = 0; i < 3; ++i)
	{
		TestTrue(TEXT("the first lap's sectors are the best yet (purple)"), Marks[0][i] == EOsdsSectorMark::Best);
		TestTrue(TEXT("the slower lap's sectors are slower than the best lap's (amber)"), Marks[1][i] == EOsdsSectorMark::Slower);
		TestTrue(TEXT("the faster lap's sectors are new bests (purple)"), Marks[2][i] == EOsdsSectorMark::Best);
	}
	TestEqual(TEXT("the best lap is the 38 s lap"), C.Timer.BestLapS(), 38.0, 0.001);
	TestEqual(TEXT("and it is the reference now"), C.Timer.GetReference().LapS, C.Timer.BestLapS(), 1.0e-9);

	// Against the 38 s lap as the reference (12.667 s sectors), with sector bests out of reach (no
	// purple): two thirds at a 36 s pace and the last third at a 45 s pace read green, green, amber.
	{
		FCircle D;
		FOsdsLapReference Ref = C.Timer.GetReference();
		D.Timer.SetGate(C.Timer.GetGate());
		D.Timer.SetReference(Ref);
		const double Fast[3] = { 10.0, 10.0, 10.0 };
		D.Timer.SetBestSectors(Fast);  // best sectors out of reach: no purple
		TestEqual(TEXT("the reference sets the best lap"), D.Timer.BestLapS(), Ref.LapS, 1.0e-9);
		const double Va = L / 36.0, Vb = L / 45.0;
		const double Ta = 30.0 / Va;
		TArray<EOsdsLapEvent> Events;
		for (double T = 0.0; T < Ta + (2.0 * L / 3.0) / Va + (L / 3.0) / Vb + 1.0; T += 1.0 / 60.0)
		{
			const double Sx = T <= Ta + (2.0 * L / 3.0) / Va ? -30.0 + Va * T : 2.0 * L / 3.0 + Vb * (T - Ta - (2.0 * L / 3.0) / Va);
			const EOsdsLapEvent E = D.Timer.Update(D.At(T, Sx, T <= Ta + (2.0 * L / 3.0) / Va ? Va : Vb));
			if (E != EOsdsLapEvent::None) Events.Add(E);
		}
		TestEqual(TEXT("mixed lap: completed"), D.Timer.CompletedLaps(), 1);
		TestTrue(TEXT("mixed lap: S1 green"), D.Timer.LastSectorMark(0) == EOsdsSectorMark::Faster);
		TestTrue(TEXT("mixed lap: S2 green"), D.Timer.LastSectorMark(1) == EOsdsSectorMark::Faster);
		TestTrue(TEXT("mixed lap: S3 amber"), D.Timer.LastSectorMark(2) == EOsdsSectorMark::Slower);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLapBookTest, "OSDS.Gameplay.LapTimer.Book", LapTestFlags)
bool FOsdsLapBookTest::RunTest(const FString& Parameters)
{
	FOsdsLapBook Book;
	FOsdsLapRecord A;
	A.TrackId = TEXT("daytona");
	A.CarId = TEXT("nb2001_lowered");
	A.LapS = 61.25;
	A.SectorS[0] = 20.0; A.SectorS[1] = 21.0; A.SectorS[2] = 20.25;
	for (int32 i = 0; i < 3; ++i) A.BestSectorS[i] = A.SectorS[i];
	A.Trace = { FVector3d(0.0, 0.0, 0.0), FVector3d(2.0, 0.5, 0.1), FVector3d(4.0, 1.0, 0.2) };
	TestTrue(TEXT("the first lap is the best"), Book.Keep(A));
	FOsdsLapRecord B = A;
	B.CarId = TEXT("meridian_z");
	B.LapS = 48.5;
	TestTrue(TEXT("another car keeps its own best"), Book.Keep(B));
	FOsdsLapRecord Slow = A;
	Slow.LapS = 63.0;
	Slow.SectorS[0] = 19.5; Slow.SectorS[1] = 22.0; Slow.SectorS[2] = 21.5;
	for (int32 i = 0; i < 3; ++i) Slow.BestSectorS[i] = 0.0;
	TestFalse(TEXT("a slower lap is not the best"), Book.Keep(Slow));
	TArray<FOsdsLapSplit> Splits;
	Splits.SetNum(2);
	Splits[0].Lat = 29.1852; Splits[0].Lon = -81.0705; Splits[0].BearingDeg = 12.5;
	Splits[1].Lat = 29.1900; Splits[1].Lon = -81.0650; Splits[1].BearingDeg = 190.0;
	Book.SetSplits(TEXT("daytona"), Splits);

	FOsdsLapBook Read;
	TestTrue(TEXT("the book reads back"), Read.FromJson(Book.ToJson()));
	const FOsdsLapRecord* RA = Read.Find(TEXT("daytona"), TEXT("nb2001_lowered"));
	const FOsdsLapRecord* RB = Read.Find(TEXT("daytona"), TEXT("meridian_z"));
	if (!TestTrue(TEXT("both cars' records"), RA && RB)) return false;
	TestEqual(TEXT("best kept, keyed by car"), RA->LapS, 61.25, 1.0e-6);
	TestEqual(TEXT("the other car's best"), RB->LapS, 48.5, 1.0e-6);
	TestEqual(TEXT("a sector best from a slower lap is kept"), RA->BestSectorS[0], 19.5, 1.0e-6);
	TestEqual(TEXT("the best lap's own sector stays"), RA->SectorS[0], 20.0, 1.0e-6);
	TestEqual(TEXT("the path reads back"), RA->Trace.Num(), 3);
	TestEqual(TEXT("path point"), RA->Trace[1].Y, 0.5, 0.01);
	TArray<FOsdsLapSplit> ReadSplits;
	TestTrue(TEXT("the split lines read back"), Read.FindSplits(TEXT("daytona"), ReadSplits));
	TestEqual(TEXT("split bearing"), ReadSplits.Num() == 2 ? ReadSplits[1].BearingDeg : 0.0, 190.0, 0.01);
	TestNull(TEXT("no record for another track"), Read.Find(TEXT("bristol"), TEXT("nb2001_lowered")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLapBookPhysicsTest, "OSDS.Gameplay.LapTimer.PhysicsVersion", LapTestFlags)
bool FOsdsLapBookPhysicsTest::RunTest(const FString& Parameters)
{
	// A file as 4.2 wrote it: one lap for each car, no word of the car physics.
	const FString Old = TEXT("{\"version\":1,\"tracks\":{\"bristol\":{\"cars\":{\"nb2001\":{\"lap_s\":21.5,\"sectors_s\":[7,7,7.5],\"best_sectors_s\":[6.9,7,7.5],\"date\":\"2026-12-15T00:00:00Z\",\"car_name\":\"Roadster\",\"path\":[0,0,0,2,0,0.1]}}}}}");
	FOsdsLapBook Book;
	if (!TestTrue(TEXT("an old file loads"), Book.FromJson(Old) && Book.Records().Num() == 1)) return false;
	TestTrue(TEXT("its lap is marked older"), Book.Records()[0].IsOlder());
	TestEqual(TEXT("and keeps its time"), Book.Records()[0].LapS, 21.5, 1.0e-6);
	TestNull(TEXT("it is not the lap to race against"), Book.Find(TEXT("bristol"), TEXT("nb2001")));
	TestNotNull(TEXT("it can be shown as the older best"), Book.FindOlder(TEXT("bristol"), TEXT("nb2001")));

	// The first lap on the new physics is the best, slower or not, and the old one stays.
	FOsdsLapRecord Lap;
	Lap.TrackId = TEXT("bristol");
	Lap.CarId = TEXT("nb2001");
	Lap.LapS = 22.0;
	TestTrue(TEXT("a new lap is not measured against the older one"), Book.Keep(Lap));
	FOsdsLapBook Again;
	if (!TestTrue(TEXT("both read back"), Again.FromJson(Book.ToJson()) && Again.Records().Num() == 2)) return false;
	const FOsdsLapRecord* Now = Again.Find(TEXT("bristol"), TEXT("nb2001"));
	const FOsdsLapRecord* Before = Again.FindOlder(TEXT("bristol"), TEXT("nb2001"));
	if (!TestTrue(TEXT("one of each"), Now && Before)) return false;
	TestEqual(TEXT("the new lap"), Now->LapS, 22.0, 1.0e-6);
	TestEqual(TEXT("carries this game's physics"), Now->Physics, FString(OsdsCarPhysics::Version));
	TestEqual(TEXT("the older lap"), Before->LapS, 21.5, 1.0e-6);
	TestEqual(TEXT("with its path"), Before->Trace.Num(), 2);

	// A race lap is refused, however fast.
	FOsdsLapRecord Raced = Lap;
	Raced.LapS = 15.0;
	Raced.bRace = true;
	TestFalse(TEXT("a race lap is not kept"), Again.Keep(Raced));
	TestEqual(TEXT("the hot lap stands"), Again.Find(TEXT("bristol"), TEXT("nb2001"))->LapS, 22.0, 1.0e-6);

	// A file from a newer game is not read (the game keeps it as laps.json.old), and the book is untouched.
	TestFalse(TEXT("a newer file is refused"), Again.FromJson(TEXT("{\"version\":99,\"tracks\":{}}")));
	TestEqual(TEXT("the book is as it was"), Again.Records().Num(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLapTimerRaceLapTest, "OSDS.Gameplay.LapTimer.RaceLap", LapTestFlags)
bool FOsdsLapTimerRaceLapTest::RunTest(const FString& Parameters)
{
	// A clean lap at 40 m/s, a race lap at 45 (the race ends halfway round it), then a clean lap at 42.
	FCircle C;
	const double L = C.Gate.LapLengthM, Step = 1.0 / 60.0;
	double T = C.Drive(0.0, -30.0, L + 10.0, 40.0, Step);
	TestEqual(TEXT("the clean lap is the best"), C.Timer.BestLapS(), L / 40.0, 0.01);
	const double Sector = C.Timer.BestSectorS(0);
	const double RaceFrom = T;
	T = C.Drive(T, 10.0, L + 10.0, 45.0, Step, nullptr, [&](FOsdsLapSample& S) { S.bRace = S.TimeS > RaceFrom + 1.0 && S.TimeS < RaceFrom + 20.0; });
	TestEqual(TEXT("the race lap is timed"), C.Timer.LastLapS(), L / 45.0, 0.1);
	TestTrue(TEXT("and known as one"), C.Timer.IsLastRace());
	TestEqual(TEXT("it is not the best"), C.Timer.BestLapS(), L / 40.0, 0.01);
	TestEqual(TEXT("nor the ghost"), C.Timer.GetReference().LapS, L / 40.0, 0.01);
	TestEqual(TEXT("nor a best sector"), C.Timer.BestSectorS(0), Sector, 1.0e-9);
	C.Drive(T, 10.0, L + 10.0, 42.0, Step);
	TestFalse(TEXT("the next lap is clean"), C.Timer.IsLastRace());
	TestEqual(TEXT("and is the best"), C.Timer.BestLapS(), L / 42.0, 0.1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLapBookStartLineTest, "OSDS.Gameplay.LapTimer.StartLineMoved", LapTestFlags)
bool FOsdsLapBookStartLineTest::RunTest(const FString& Parameters)
{
	// Bristol as 4.2 saved it: sector lines and a path from the old line, and no word of which line.
	const FString Old = TEXT("{\"version\":1,\"tracks\":{\"bristol\":{\"splits\":[[36.516,-82.2561,330],[36.5165,-82.2577,200]],\"cars\":{\"nb2001\":{\"lap_s\":21.5,\"sectors_s\":[7,7,7.5],\"best_sectors_s\":[6.9,7,7.5],\"path\":[0,0,0,2,0,0.1]}}}}}");
	FOsdsLapGate OldGate, NewGate;
	OldGate.TrackId = NewGate.TrackId = TEXT("bristol");
	OldGate.OriginLat = 36.514264; OldGate.OriginLon = -82.256725; OldGate.BearingDeg = 101.1;
	NewGate.OriginLat = 36.516022; NewGate.OriginLon = -82.256202; NewGate.BearingDeg = 329.1;
	TArray<FOsdsLapSplit> Splits;
	auto Check = [&](FOsdsLapBook& Book, const TCHAR* What)
	{
		TestTrue(FString::Printf(TEXT("%s: seen as another line"), What), Book.SetStartLine(NewGate));
		TestFalse(FString::Printf(TEXT("%s: no sector lines"), What), Book.FindSplits(TEXT("bristol"), Splits));
		if (!TestEqual(FString::Printf(TEXT("%s: the lap is still there"), What), Book.Records().Num(), 1)) return;
		const FOsdsLapRecord& R = Book.Records()[0];
		TestFalse(FString::Printf(TEXT("%s: no lap to race against"), What), R.ToReference().IsValid());
		TestEqual(FString::Printf(TEXT("%s: no best sector"), What), R.BestSectorS[0], 0.0);
		TestEqual(FString::Printf(TEXT("%s: the time stays"), What), R.LapS, 21.5, 1.0e-6);
		FOsdsLapTimer Timer;
		Timer.SetGate(NewGate);
		Timer.SetReference(R.ToReference());
		TestEqual(FString::Printf(TEXT("%s: and is the time to beat"), What), Timer.BestLapS(), 21.5, 1.0e-6);
	};
	FOsdsLapBook Unmarked;
	if (!TestTrue(TEXT("the old file loads"), Unmarked.FromJson(Old))) return false;
	Check(Unmarked, TEXT("a book with no line"));

	// A book that knows its line: kept while the line stands, dropped once it moves.
	FOsdsLapBook Book;
	Book.SetStartLine(OldGate);
	FOsdsLapRecord Lap;
	Lap.TrackId = TEXT("bristol");
	Lap.CarId = TEXT("nb2001");
	Lap.LapS = 21.5;
	for (int32 i = 0; i < 3; ++i) Lap.SectorS[i] = Lap.BestSectorS[i] = 7.0;
	Lap.Trace = { FVector3d(0.0, 0.0, 0.0), FVector3d(2.0, 0.0, 0.1) };
	Book.Keep(Lap);
	Splits.SetNum(2);
	Book.SetSplits(TEXT("bristol"), Splits);
	FOsdsLapBook Again;
	if (!TestTrue(TEXT("reads back"), Again.FromJson(Book.ToJson()))) return false;
	OldGate.OriginLat += 1.0 / 110574.0;
	TestFalse(TEXT("a metre is the same line"), Again.SetStartLine(OldGate));
	TestTrue(TEXT("its sector lines stay"), Again.FindSplits(TEXT("bristol"), Splits));
	TestTrue(TEXT("its path stays"), Again.Records()[0].ToReference().IsValid());
	Check(Again, TEXT("a book with the old line"));
	TestFalse(TEXT("the second look drops nothing"), Again.SetStartLine(NewGate));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLapTimerGhostTest, "OSDS.Gameplay.LapTimer.Ghost", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsLapTimerGhostTest::RunTest(const FString& Parameters)
{
	FOsdsLapGate Gate;
	Gate.TrackId = TEXT("ghost");
	Gate.OriginLon = -81.35; Gate.OriginLat = 27.45; Gate.BearingDeg = 0.0; Gate.HalfWidthM = 6.0;
	FOsdsLapTimer Timer;
	Timer.SetGate(Gate);
	TestTrue(TEXT("no reference, no ghost"), [&] { FVector2d M, D; return !Timer.ReferenceAt(1.0, M, D); }());
	// A straight 100 m lap north at 10 m/s, a point every 2 m.
	FOsdsLapReference Ref;
	Ref.LapS = 10.0;
	for (int32 i = 0; i <= 50; ++i) Ref.Trace.Add(FVector3d(0.0, i * 2.0, i * 0.2));
	Timer.SetReference(Ref);
	FVector2d M, D;
	TestTrue(TEXT("a ghost mid-lap"), Timer.ReferenceAt(4.3, M, D));
	TestEqual(TEXT("where the reference was at 4.3 s"), M.Y, 43.0, 1.0e-6);
	TestEqual(TEXT("heading north"), D.Y, 1.0, 1.0e-6);
	TestTrue(TEXT("a new lap starts the ghost again"), Timer.ReferenceAt(0.5, M, D) && FMath::IsNearlyEqual(M.Y, 5.0, 1.0e-6));
	TestFalse(TEXT("none after the reference finished"), Timer.ReferenceAt(10.5, M, D));
	const FVector2d LL = Timer.ToLonLat(Timer.ToLocal(-81.349, 27.451));
	TestEqual(TEXT("ToLonLat inverts ToLocal (lon)"), LL.X, -81.349, 1.0e-9);
	TestEqual(TEXT("ToLonLat inverts ToLocal (lat)"), LL.Y, 27.451, 1.0e-9);
	return true;
}

#endif
