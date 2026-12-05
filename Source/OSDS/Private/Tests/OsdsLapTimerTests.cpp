// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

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

#endif
