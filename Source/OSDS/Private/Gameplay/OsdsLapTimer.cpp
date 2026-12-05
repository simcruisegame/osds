// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsLapTimer.h"

void FOsdsLapTimer::SetGate(const FOsdsLapGate& InGate)
{
	Clear();
	Gate = InGate;
	bHasGate = true;
	const double Bearing = FMath::DegreesToRadians(Gate.BearingDeg);
	Forward = FVector2d(FMath::Sin(Bearing), FMath::Cos(Bearing));
	// Local equirectangular metres about the line: over a 5 km track the error is under a
	// millimetre per metre (WGS 84 degree lengths at the gate's latitude).
	const double Phi = FMath::DegreesToRadians(Gate.OriginLat);
	MetresPerDegLat = 111132.92 - 559.82 * FMath::Cos(2.0 * Phi) + 1.175 * FMath::Cos(4.0 * Phi);
	MetresPerDegLon = 111412.84 * FMath::Cos(Phi) - 93.5 * FMath::Cos(3.0 * Phi);
}

void FOsdsLapTimer::Clear()
{
	*this = FOsdsLapTimer();
}

FVector2d FOsdsLapTimer::ToLocal(double Lon, double Lat) const
{
	return FVector2d((Lon - Gate.OriginLon) * MetresPerDegLon, (Lat - Gate.OriginLat) * MetresPerDegLat);
}

void FOsdsLapTimer::StartLap(double TimeS)
{
	bTiming = true;
	LapStartS = TimeS;
	DistanceM = 0.0;
	OffTrackS = 0.0;
	ReverseS = 0.0;
	InvalidReason.Reset();
}

void FOsdsLapTimer::Invalidate(const TCHAR* Reason)
{
	if (bTiming && InvalidReason.IsEmpty())
	{
		InvalidReason = Reason;
	}
}

EOsdsLapEvent FOsdsLapTimer::Update(const FOsdsLapSample& Sample)
{
	if (!bHasGate)
	{
		return EOsdsLapEvent::None;
	}
	const FVector2d P = ToLocal(Sample.Lon, Sample.Lat);
	if (!bHavePrev || Sample.bReset)
	{
		// A moved car: no crossing from where it was, and the running lap cannot count (rule 5).
		if (bHavePrev) Invalidate(TEXT("reset"));
		// Placed on the line or just past it (the track start, a restart): the lap starts when the
		// car pulls away. Just behind the line, the ordinary crossing starts it.
		const double Along = FVector2d::DotProduct(P, Forward);
		const double Across = FVector2d::DotProduct(P, FVector2d(Forward.Y, -Forward.X));
		bStandingArmed = Along >= 0.0 && Along <= StandingStartM && FMath::Abs(Across) <= Gate.HalfWidthM + LineMarginM;
		StandingM = P;
		bHavePrev = true;
		PrevM = P;
		PrevTimeS = Sample.TimeS;
		LastTimeS = Sample.TimeS;
		return EOsdsLapEvent::None;
	}
	const double Dt = Sample.TimeS - PrevTimeS;
	if (Dt <= 0.0)
	{
		return EOsdsLapEvent::None;
	}
	if (Dt > MaxSampleGapS) Invalidate(TEXT("timing gap"));            // rule 8
	if (!Sample.bOnTrack)
	{
		OffTrackS += Dt;
		if (OffTrackS > MaxOffTrackS) Invalidate(TEXT("off track"));    // rule 6
	}
	if (Sample.ForwardSpeedMps < -1.0)
	{
		ReverseS += Dt;
		if (ReverseS > MaxReverseS) Invalidate(TEXT("reversed"));       // rule 7
	}
	DistanceM += FVector2d::Distance(PrevM, P);

	EOsdsLapEvent Event = EOsdsLapEvent::None;
	// Signed distance past the line, along the racing direction.
	const double D0 = FVector2d::DotProduct(PrevM, Forward);
	const double D1 = FVector2d::DotProduct(P, Forward);
	if ((D0 < 0.0) != (D1 < 0.0) && D0 != D1)
	{
		const double F = D0 / (D0 - D1);
		const FVector2d At = PrevM + (P - PrevM) * F;
		const FVector2d Side(Forward.Y, -Forward.X);
		const bool bOnLine = FMath::Abs(FVector2d::DotProduct(At, Side)) <= Gate.HalfWidthM + LineMarginM;  // rule 1
		const double CrossS = PrevTimeS + Dt * F;
		if (bOnLine && D1 > D0)
		{
			if (bTiming)
			{
				const double LapS = CrossS - LapStartS;
				// The part of this step before the line belongs to the lap just ended.
				const double Lapped = DistanceM - FVector2d::Distance(At, P);
				if (Gate.LapLengthM > 0.0 && Lapped < MinDistanceFraction * Gate.LapLengthM) Invalidate(TEXT("short cut"));  // rule 3
				if (Gate.LapLengthM > 0.0 && LapS < Gate.LapLengthM / MaxAverageSpeedMps) Invalidate(TEXT("too fast"));     // rule 4
				LastS = LapS;
				bLastValid = InvalidReason.IsEmpty();
				LastReason = InvalidReason;
				++Laps;
				if (bLastValid && (BestS <= 0.0 || LapS < BestS))
				{
					BestS = LapS;
				}
				Event = EOsdsLapEvent::Completed;
			}
			else
			{
				Event = EOsdsLapEvent::Started;
			}
			StartLap(CrossS);
			DistanceM = FVector2d::Distance(At, P);
		}
		else if (bOnLine && D1 < D0 && bTiming && !bStandingArmed)
		{
			// Rule 2: a backward crossing drops the lap; the next forward crossing starts one.
			bTiming = false;
			InvalidReason.Reset();
			Event = EOsdsLapEvent::Cancelled;
		}
	}
	if (bStandingArmed && Event == EOsdsLapEvent::None && FVector2d::Distance(P, StandingM) > 0.3)
	{
		// Pulled away from the line: the clock starts from the last look at the car standing.
		bStandingArmed = false;
		if (D1 >= 0.0)
		{
			const double StartS = PrevTimeS;
			StartLap(StartS);
			DistanceM = FVector2d::Distance(StandingM, P);
			LastTimeS = Sample.TimeS;
			PrevM = P;
			PrevTimeS = Sample.TimeS;
			return EOsdsLapEvent::Started;
		}
	}
	if (Event != EOsdsLapEvent::None) bStandingArmed = false;
	PrevM = P;
	PrevTimeS = Sample.TimeS;
	LastTimeS = Sample.TimeS;
	return Event;
}

FString FOsdsLapTimer::Format(double Seconds)
{
	const int64 Ms = FMath::RoundToInt64(FMath::Max(Seconds, 0.0) * 1000.0);
	const int64 Minutes = Ms / 60000;
	const int64 Rest = Ms % 60000;
	return Minutes > 0
		? FString::Printf(TEXT("%lld:%02lld.%03lld"), Minutes, Rest / 1000, Rest % 1000)
		: FString::Printf(TEXT("%lld.%03lld"), Rest / 1000, Rest % 1000);
}
