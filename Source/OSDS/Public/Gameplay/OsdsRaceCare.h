// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsRaceDriver.h"

/** A car that is spun, stopped or crawling on the track, as the driver of another sees it. */
struct OSDS_API FOsdsTroubleCar
{
	/** Metres ahead along the line, and metres left of the track's centre. */
	double AlongM = 0.0, CentreM = 0.0;
	/** Half the width it takes up across the track (FOsdsRaceCare::HalfAcrossM). */
	double HalfM = 1.0;
	/** Where this driver's own car would be at that place if it went on as it does (the racing line swings across the track). */
	double PlannedM = 0.0;
};

/**
 * How a race car keeps out of trouble: it sees a spun car from as far as it needs to stop, goes round it, looks behind
 * before it joins the others again, and knows when two cars hang on each other. Pure C++ (no world). The numbers are
 * estimates unless a source is named. All "Centre" values are metres left of the track's centre, not of the racing line.
 */
struct OSDS_API FOsdsRaceCare
{
	/** Half a car's width and a hand of air (m). */
	static constexpr double MyHalfM = 1.15;
	/** How fast a car moves across the track to miss a wreck (m/s): 3.5 m in a second is about 0.4 to 0.7 g for a moment. */
	static constexpr double DodgeMps = 3.5;
	/** Across the track while it holds a lane in a formation or comes back on the road (m/s). */
	static constexpr double HoldMps = 1.5;

	/** How far ahead a driver must see a stopped car (m): the road to stop at half a g, and 40 m; 80 to 500 m. */
	static double SightM(double SpeedMps);
	/** It starts to move over this far before a wreck (m): four seconds of road, at least 60 m. */
	static double DodgeFromM(double SpeedMps) { return FMath::Max(60.0, 4.0 * SpeedMps); }
	/** Half the width a car takes up across the track (m) when its nose is this far off the track's way (cosine, 1 straight along it). */
	static double HalfAcrossM(double FacingCos, double LengthM, double WidthM);
	/** Is this car one to go round: turned over 45 degrees off the way, or far under the speed the place asks (RefMps: its plan or its speed limit there)? */
	static bool IsTrouble(double FacingCos, double SpeedMps, double RefMps);
	/** Is it far under the speed the place asks? The slow half of IsTrouble. */
	static bool IsSlow(double SpeedMps, double RefMps) { return RefMps >= 1.0 && SpeedMps < FMath::Max(4.0, 0.25 * RefMps); }

	/** Behind the pace car a slow car is a wreck only after this long (s, estimate): the line bunches up and stops for a moment. */
	static constexpr double LineSlowS = 3.0;
	/** This much longer when an order held it (the red flag): it must pull away first (s, estimate). */
	static constexpr double PullAwayS = 3.0;
	/** One frame of a car's slow time (SlowS, kept by the caller). bHeld: an order holds it still. bQueues: it waits behind another
	 *  slow car that is no wreck, so its time stands still (in line, or just let go; when racing it runs on). */
	static void StepSlow(double& SlowS, bool bSlow, bool bHeld, bool bQueues, bool bInLine, double Dt)
	{
		if (bHeld) SlowS = -PullAwayS;
		else if (!bSlow) SlowS = 0.0;
		else if (!bQueues || (!bInLine && SlowS >= 0.0)) SlowS += Dt;
	}
	/** Has it been slow for so long that it counts as a wreck? bInLine: behind the pace car. */
	static bool SlowCounts(double SlowS, bool bInLine) { return SlowS > (bInLine ? LineSlowS : 0.0); }

	/** Does a car behind (AlongM < 0) get here within 3.5 s at the present speeds, or is one right alongside? */
	static bool ComesUp(double AlongM, double MyMps, double TheirMps, double LengthM);
	/** Do two cars hang on each other? UpM, AlongM, AcrossM: where the other one is along this one's own upward, forward and side axes;
	 *  NoseCos: the cosine between their noses. Side by side where a flat apron meets a banking, one is higher too, but not over the other. */
	static bool IsTangled(double UpM, double AlongM, double AcrossM, double NoseCos, double LengthM, double WidthM)
	{
		return FMath::Abs(UpM) > 0.35 && FMath::Abs(UpM) < 3.0 && FMath::Sqrt(AlongM * AlongM + AcrossM * AcrossM) < 0.75 * LengthM
			&& (FMath::Abs(NoseCos) < 0.8 || FMath::Abs(AcrossM) < 0.8 * WidthM);
	}
	/** A race car that has lain on another for this long is put back on the track (s). */
	static constexpr double LiesS = 2.0;

	/**
	 * Where across the track to go round the cars in trouble ahead: the place nearest to NowM that is free of all of them
	 * within 40 m of the first, inside RightM..LeftM (the car's own share of the track). Not set: nothing in the way within
	 * DodgeFromM, or no way round (the driver then stops behind it, by Blocks).
	 */
	static TOptional<double> WayRound(const TArray<FOsdsTroubleCar>& Troubles, double NowM, double RightM, double LeftM, double SpeedMps);
	/** Must the driver still brake for it: it is in the way of where the car will be, or the car cannot be clear of it across the track before it gets there. */
	static bool Blocks(const FOsdsTroubleCar& Car, double NowM, double ThenM, double SpeedMps);

	/** A path at a fixed place across the track, whatever the racing line does: the driver steers along it and slows for its own bends.
	 *  ShiftEdgeM: FOsdsLanePath's (a lane of the formation gives the track's edge there; 0 holds the place to the metre). */
	static FOsdsLanePath CentreLane(double CentreM, double LineOffsetM, double LateralM, double ShiftEdgeM = 0.0);

	/** One lap to a two by two restart: does the line stay single file for now? While a car drops back, until the restart is near:
	 *  0.3 of a lap and at least 600 m, but never more than 0.6 of a lap (estimates). */
	static bool StaysSingle(bool bSomeoneDropsBack, double ToLineM, double LapM)
	{
		return bSomeoneDropsBack && ToLineM > FMath::Min(FMath::Max(600.0, 0.3 * LapM), 0.6 * LapM);
	}
	/** A new caution with the last one's pace car this far ahead of the leader: does that one lead again (20 to 400 m, estimate)? */
	static bool LeadsAgain(double AheadM) { return AheadM > 20.0 && AheadM < 400.0; }
};

/** What a race car does after its flag: it slows down, drives one lap at the inside edge, then leaves out of sight. Estimates. */
struct OSDS_API FOsdsCoolDown
{
	/** How hard it slows (m/s2: a lift and the air, no brakes for the car behind to run into). */
	static constexpr double SlowMps2 = 1.5;
	/** It drives straight on for this long before it moves across (s). */
	static constexpr double StraightS = 3.0;
	/** Nearer than this and in the picture, it is seen (m). */
	static constexpr double SeenM = 500.0;
	/** It waits this long to be out of sight, then goes all the same (s). */
	static constexpr double MaxWaitS = 120.0;

	/** The speed of the lap: 0.6 of its planned lap's average, 18 to 40 m/s (40 to 90 mph). */
	static double SteadyMps(double PlanMeanMps) { return FMath::Clamp(0.6 * PlanMeanMps, 18.0, 40.0); }
	static double CapMps(double SinceS, double FromMps, double LapMps) { return FMath::Max(LapMps, FromMps - SlowMps2 * SinceS); }
	/** Is it done: a lap driven since its finish, or no way to drive one (four times the time a lap takes)? A car that never took
	 *  the flag: the same time since the flag came out, at least 2 minutes. */
	static bool WantsHome(bool bFinished, double DrivenM, double SinceS, double LapM, double LapMps)
	{
		return (bFinished && DrivenM >= LapM) || SinceS > FMath::Max(4.0 * LapM / FMath::Max(LapMps, 1.0), 120.0);
	}
	/** Does a car come up from behind (AlongM < 0) too fast to be crossed now? One right alongside is LaneM's business. */
	static bool WaitsFor(double AlongM, double MyMps, double TheirMps, double LengthM)
	{
		return AlongM < -LengthM - 2.0 && FOsdsRaceCare::ComesUp(AlongM, MyMps, TheirMps, LengthM);
	}
	static bool GoesHome(bool bSeen, double WaitedS) { return !bSeen || WaitedS > MaxWaitS; }
	/** Where across the track it holds now: WantM, or where it is (NowM) while a car beside it is in the way there.
	 *  Beside: each other car's metres ahead (X) and metres left of the centre (Y). */
	static double LaneM(double NowM, double WantM, double LengthM, const TArray<FVector2d>& Beside)
	{
		const double Way = WantM - NowM, Side = Way >= 0.0 ? 1.0 : -1.0;
		for (const FVector2d& O : Beside)
		{
			const double Over = Side * (O.Y - NowM);
			if (FMath::Abs(O.X) < LengthM + 6.0 && Over > 0.5 && Over < FMath::Abs(Way) + 2.5) return NowM;
		}
		return WantM;
	}
};

/** A race car's fuel: the game has no pit stops, so a tank under a tenth is filled as the car drives. Estimates. */
struct OSDS_API FOsdsRaceFuel
{
	static constexpr double KgPerS = 2.0;
	static constexpr double LowShare = 0.1;
	/** Is it filled now? Share: what the tank holds of its start fuel, < 0 for a car without fuel in its file. */
	static bool Fills(bool bFilling, double Share) { return Share >= 0.0 && (bFilling ? Share < 0.999 : Share < LowShare); }
};

/** Watches the pace lap of a rolling start: a car that lies or stands there brings the yellow and one more lap. Estimates. */
struct OSDS_API FOsdsStartWatch
{
	/** The first seconds, while the rows still form (s); a wreck counts after this long (s); the most extra laps. */
	static constexpr double FormingS = 6.0;
	static constexpr double WreckForS = 2.0;
	static constexpr int32 MaxTimes = 2;

	double WreckS = 0.0;
	/** How often this start has been waved off. */
	int32 Times = 0;

	/** One frame: true when the start is waved off now. bMayCall: the leader is on the lap that ends in the green, and the pace
	 *  car's lights are still on. A wreck calls once: the next call needs a track that was clear for WreckForS in between. */
	bool Step(bool bWreck, bool bMayCall, double Dt)
	{
		WreckS = bWreck ? WreckS + Dt : 0.0;
		ClearS = bWreck ? 0.0 : ClearS + Dt;
		if (ClearS >= WreckForS) bSameWreck = false;
		if (!bMayCall || bSameWreck || WreckS < WreckForS || Times >= MaxTimes) return false;
		++Times;
		WreckS = 0.0;
		bSameWreck = true;
		return true;
	}

	struct FRow
	{
		int32 Id = 0;
		/** Metres behind the pace car. */
		double BehindM = 0.0;
		bool bWreck = false;
	};
	/** The rows again: as the cars run behind the pace car, the crashed ones at the back. */
	static TArray<int32> NewOrder(TArray<FRow> Rows);
	/** The laps a car has at the green: behind the leader on the road, whatever the pace laps counted (up to 100 m ahead: beside it). */
	static int32 LapsAtGreen(double S, double LeaderS, int32 LeaderLaps, double LapM);

private:
	double ClearS = 0.0;
	bool bSameWreck = false;
};
