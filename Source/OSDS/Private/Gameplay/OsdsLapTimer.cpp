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
	SetSplits(Gate.Splits);
	if (!Gate.IsRoad()) return;
	for (const FVector2d& LL : Gate.Course)
	{
		const FVector2d P = ToLocal(LL.X, LL.Y);
		CourseCumM.Add(CourseM.Num() > 0 ? CourseCumM.Last() + FVector2d::Distance(CourseM.Last(), P) : 0.0);
		CourseM.Add(P);
	}
	const double End = FMath::DegreesToRadians(Gate.Finish.BearingDeg);
	FinishM = ToLocal(Gate.Finish.Lon, Gate.Finish.Lat);
	FinishDir = FVector2d(FMath::Sin(End), FMath::Cos(End));
}

void FOsdsLapTimer::SetSplits(const TArray<FOsdsLapSplit>& InSplits)
{
	SplitP.Reset();
	SplitF.Reset();
	Gate.Splits.Reset();
	if (InSplits.Num() == 2)
	{
		Gate.Splits = InSplits;
		for (const FOsdsLapSplit& S : InSplits)
		{
			const double B = FMath::DegreesToRadians(S.BearingDeg);
			SplitP.Add(ToLocal(S.Lon, S.Lat));
			SplitF.Add(FVector2d(FMath::Sin(B), FMath::Cos(B)));
		}
	}
	ComputeReferenceSplits();
}

void FOsdsLapTimer::SetReference(const FOsdsLapReference& InRef)
{
	Ref = InRef.IsValid() ? InRef : FOsdsLapReference();
	BestS = FMath::Max(InRef.LapS, 0.0);  // a best with no path (the start line has moved since) is still the time to beat
	RefSeg = 0;
	bHasDelta = false;
	ComputeReferenceSplits();
}

void FOsdsLapTimer::SetBestSectors(const double InBest[3])
{
	for (int32 i = 0; i < 3; ++i) BestSector[i] = FMath::Max(InBest[i], 0.0);
}

double FOsdsLapTimer::CrossSplit(int32 Index, const FVector2d& A, const FVector2d& B) const
{
	return SplitP.IsValidIndex(Index) ? CrossLine(SplitP[Index], SplitF[Index], A, B) : -1.0;
}

double FOsdsLapTimer::CrossLine(const FVector2d& LineM, const FVector2d& LineDir, const FVector2d& A, const FVector2d& B) const
{
	const double DA = FVector2d::DotProduct(A - LineM, LineDir);
	const double DB = FVector2d::DotProduct(B - LineM, LineDir);
	if (!(DA < 0.0 && DB >= 0.0)) return -1.0;
	const double F = DA / (DA - DB);
	const FVector2d At = A + (B - A) * F;
	const FVector2d Side(LineDir.Y, -LineDir.X);
	return FMath::Abs(FVector2d::DotProduct(At - LineM, Side)) <= Gate.HalfWidthM + LineMarginM ? F : -1.0;
}

void FOsdsLapTimer::ComputeReferenceSplits()
{
	RefSplit[0] = RefSplit[1] = 0.0;
	if (!Ref.IsValid() || !HasSplits()) return;
	int32 Seg = 0;
	for (int32 i = 0; i < 2; ++i)
	{
		for (; Seg + 1 < Ref.Trace.Num(); ++Seg)
		{
			const FVector3d& A = Ref.Trace[Seg];
			const FVector3d& B = Ref.Trace[Seg + 1];
			const double F = CrossSplit(i, FVector2d(A.X, A.Y), FVector2d(B.X, B.Y));
			if (F >= 0.0)
			{
				RefSplit[i] = A.Z + (B.Z - A.Z) * F;
				break;
			}
		}
		if (RefSplit[i] <= 0.0)
		{
			RefSplit[0] = RefSplit[1] = 0.0;  // the reference missed a split: no sector comparison
			return;
		}
	}
}

void FOsdsLapTimer::MakeSplitsFrom(const TArray<FVector3d>& Path)
{
	// The split lines at a third and two thirds of the lap's length along the driven path, square to
	// its direction there (read over 20 m, so one wobble does not tilt the line).
	TArray<double> Along;
	Along.Add(0.0);
	for (int32 i = 1; i < Path.Num(); ++i)
	{
		Along.Add(Along.Last() + FVector2d::Distance(FVector2d(Path[i - 1].X, Path[i - 1].Y), FVector2d(Path[i].X, Path[i].Y)));
	}
	const double Total = Along.Num() > 0 ? Along.Last() : 0.0;
	if (Total < 100.0) return;
	auto PointAt = [&](double D)
	{
		D = FMath::Clamp(D, 0.0, Total);
		int32 i = 1;
		while (i < Along.Num() - 1 && Along[i] < D) ++i;
		const double Seg = FMath::Max(Along[i] - Along[i - 1], 1.0e-9);
		const double U = FMath::Clamp((D - Along[i - 1]) / Seg, 0.0, 1.0);
		return FMath::Lerp(FVector2d(Path[i - 1].X, Path[i - 1].Y), FVector2d(Path[i].X, Path[i].Y), U);
	};
	TArray<FOsdsLapSplit> Made;
	for (int32 k = 1; k <= 2; ++k)
	{
		const double D = Total * k / 3.0;
		const FVector2d P = PointAt(D);
		const FVector2d Dir = (PointAt(D + 10.0) - PointAt(D - 10.0)).GetSafeNormal();
		if (Dir.IsNearlyZero()) return;
		FOsdsLapSplit S;
		S.Lon = Gate.OriginLon + P.X / MetresPerDegLon;
		S.Lat = Gate.OriginLat + P.Y / MetresPerDegLat;
		S.BearingDeg = FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Dir.X, Dir.Y)) + 360.0, 360.0);
		Made.Add(S);
	}
	SetSplits(Made);
	bMadeSplits = true;
}

void FOsdsLapTimer::FinishSector(int32 Index, double SectorTimeS)
{
	RunSector[Index] = SectorTimeS;
	double RefSector = 0.0;
	if (RefSplit[0] > 0.0 && RefSplit[1] > RefSplit[0])
	{
		RefSector = Index == 0 ? RefSplit[0] : Index == 1 ? RefSplit[1] - RefSplit[0] : Ref.LapS - RefSplit[1];
	}
	if (InvalidReason.IsEmpty() && !bRaceLap && (BestSector[Index] <= 0.0 || SectorTimeS < BestSector[Index]))
	{
		BestSector[Index] = SectorTimeS;
		RunMark[Index] = EOsdsSectorMark::Best;
	}
	else if (RefSector > 0.0)
	{
		RunMark[Index] = SectorTimeS < RefSector ? EOsdsSectorMark::Faster : EOsdsSectorMark::Slower;
	}
	else
	{
		RunMark[Index] = EOsdsSectorMark::None;
	}
}

void FOsdsLapTimer::UpdateDelta(const FVector2d& P)
{
	bHasDelta = false;
	if (!bTiming || !Ref.IsValid()) return;
	// The nearest point of the reference's path a little behind to well ahead of the last match:
	// never a part of the lap far away that passes close (a hairpin, a road course on an oval).
	const int32 Last = Ref.Trace.Num() - 2;
	double BestD = TNumericLimits<double>::Max(), BestT = 0.0;
	int32 BestSeg = RefSeg;
	for (int32 j = FMath::Max(RefSeg - 3, 0); j <= FMath::Min(RefSeg + 80, Last); ++j)
	{
		const FVector2d A(Ref.Trace[j].X, Ref.Trace[j].Y), B(Ref.Trace[j + 1].X, Ref.Trace[j + 1].Y);
		const FVector2d AB = B - A;
		const double U = FMath::Clamp(FVector2d::DotProduct(P - A, AB) / FMath::Max(AB.SizeSquared(), 1.0e-12), 0.0, 1.0);
		const double D = FVector2d::DistSquared(P, A + AB * U);
		if (D < BestD)
		{
			BestD = D;
			BestSeg = j;
			BestT = Ref.Trace[j].Z + (Ref.Trace[j + 1].Z - Ref.Trace[j].Z) * U;
		}
	}
	if (BestD <= DeltaReachM * DeltaReachM)
	{
		RefSeg = BestSeg;
		DeltaS = (LastTimeS - LapStartS) - BestT;
		bHasDelta = true;
	}
}

void FOsdsLapTimer::Clear()
{
	*this = FOsdsLapTimer();
}

FVector2d FOsdsLapTimer::ToLonLat(const FVector2d& LocalM) const
{
	if (!(MetresPerDegLon > 0.0) || !(MetresPerDegLat > 0.0)) return FVector2d(Gate.OriginLon, Gate.OriginLat);
	return FVector2d(Gate.OriginLon + LocalM.X / MetresPerDegLon, Gate.OriginLat + LocalM.Y / MetresPerDegLat);
}

bool FOsdsLapTimer::ReferenceAt(double LapTimeS, FVector2d& OutM, FVector2d& OutDir) const
{
	const TArray<FVector3d>& T = Ref.Trace;
	if (!Ref.IsValid() || T.Num() < 2 || LapTimeS < T[0].Z || LapTimeS > T.Last().Z) return false;
	// The cursor moves forward with the lap's time; back to the start when the time is behind it (a new lap).
	if (!T.IsValidIndex(GhostSeg + 1) || T[GhostSeg].Z > LapTimeS) GhostSeg = 0;
	while (GhostSeg + 2 < T.Num() && T[GhostSeg + 1].Z < LapTimeS) ++GhostSeg;
	const FVector3d& A = T[GhostSeg];
	const FVector3d& B = T[GhostSeg + 1];
	const double F = B.Z > A.Z ? FMath::Clamp((LapTimeS - A.Z) / (B.Z - A.Z), 0.0, 1.0) : 0.0;
	OutM = FMath::Lerp(FVector2d(A.X, A.Y), FVector2d(B.X, B.Y), F);
	// The heading over about 10 m of path either side, so a 2 m step's noise does not shake it.
	const int32 I0 = FMath::Max(GhostSeg - 4, 0), I1 = FMath::Min(GhostSeg + 5, T.Num() - 1);
	OutDir = FVector2d(T[I1].X - T[I0].X, T[I1].Y - T[I0].Y).GetSafeNormal();
	if (OutDir.IsNearlyZero()) OutDir = FVector2d(B.X - A.X, B.Y - A.Y).GetSafeNormal();
	return !OutDir.IsNearlyZero();
}

FVector2d FOsdsLapTimer::ToLocal(double Lon, double Lat) const
{
	return FVector2d((Lon - Gate.OriginLon) * MetresPerDegLon, (Lat - Gate.OriginLat) * MetresPerDegLat);
}

void FOsdsLapTimer::StartLap(double TimeS, const FVector2d& AtM)
{
	bTiming = true;
	LapStartS = TimeS;
	DistanceM = 0.0;
	OffTrackS = 0.0;
	ReverseS = 0.0;
	bRaceLap = false;
	InvalidReason.Reset();
	RunSectorsDone = 0;
	for (int32 i = 0; i < 3; ++i)
	{
		RunSector[i] = 0.0;
		RunMark[i] = EOsdsSectorMark::None;
	}
	RunSplitAtS[0] = RunSplitAtS[1] = 0.0;
	Trace.Reset();
	Trace.Add(FVector3d(AtM.X, AtM.Y, 0.0));
	TraceDistM = 0.0;
	CourseSeg = 0;
	FurthestM = 0.0;
	RefSeg = 0;
	bHasDelta = false;
}

void FOsdsLapTimer::AbandonLap()
{
	bTiming = false;
	InvalidReason.Reset();
	bHasDelta = false;
	// No crossing from where the car was.
	bHavePrev = false;
	bStandingArmed = false;
}

void FOsdsLapTimer::Invalidate(const TCHAR* Reason)
{
	if (bTiming && InvalidReason.IsEmpty())
	{
		InvalidReason = Reason;
	}
}

void FOsdsLapTimer::FinishLap(double CrossS, const FVector2d& AtM, double LappedM)
{
	const double LapS = CrossS - LapStartS;
	if (Gate.LapLengthM > 0.0 && LappedM < MinDistanceFraction * Gate.LapLengthM) Invalidate(TEXT("short cut"));  // rule 3
	if (Gate.LapLengthM > 0.0 && LapS < Gate.LapLengthM / MaxAverageSpeedMps) Invalidate(TEXT("too fast"));     // rule 4
	LastS = LapS;
	bLastValid = InvalidReason.IsEmpty();
	LastReason = InvalidReason;
	bLastRace = bRaceLap;
	++Laps;
	LastLapTrace = MoveTemp(Trace);
	LastLapTrace.Add(FVector3d(AtM.X, AtM.Y, LapS));
	if (RunSectorsDone == 2) FinishSector(2, LapS - RunSplitAtS[1]);
	if (bLastValid && !HasSplits() && !Gate.IsRoad())
	{
		// The first valid lap here: its path makes the track's split lines, and its own sectors.
		MakeSplitsFrom(LastLapTrace);
		if (HasSplits())
		{
			int32 Seg = 0;
			double AtSplit[2] = {0.0, 0.0};
			for (int32 i = 0; i < 2; ++i)
			{
				for (; Seg + 1 < LastLapTrace.Num() && AtSplit[i] <= 0.0; ++Seg)
				{
					const FVector3d& A = LastLapTrace[Seg];
					const FVector3d& B = LastLapTrace[Seg + 1];
					const double F2 = CrossSplit(i, FVector2d(A.X, A.Y), FVector2d(B.X, B.Y));
					if (F2 >= 0.0) AtSplit[i] = A.Z + (B.Z - A.Z) * F2;
				}
			}
			if (AtSplit[0] > 0.0 && AtSplit[1] > AtSplit[0])
			{
				RunSplitAtS[0] = AtSplit[0];
				RunSplitAtS[1] = AtSplit[1];
				FinishSector(0, AtSplit[0]);
				FinishSector(1, AtSplit[1] - AtSplit[0]);
				FinishSector(2, LapS - AtSplit[1]);
				RunSectorsDone = 2;
			}
		}
	}
	for (int32 i = 0; i < 3; ++i)
	{
		LastSector[i] = RunSectorsDone == 2 ? RunSector[i] : 0.0;
		LastMark[i] = RunSectorsDone == 2 ? RunMark[i] : EOsdsSectorMark::None;
	}
	if (bLastValid && !bRaceLap && (BestS <= 0.0 || LapS < BestS))
	{
		// A new best: the lap to race against from now on.
		FOsdsLapReference NewRef;
		NewRef.LapS = LapS;
		NewRef.Trace = LastLapTrace;
		SetReference(NewRef);
	}
}

double FOsdsLapTimer::NearestOnCourse(const FVector2d& P, int32 First, int32 Last, int32& OutSeg, double& OutAlongM) const
{
	double Best = TNumericLimits<double>::Max();
	for (int32 i = FMath::Max(First, 0); i <= FMath::Min(Last, CourseM.Num() - 2); ++i)
	{
		const FVector2d AB = CourseM[i + 1] - CourseM[i];
		const double U = FMath::Clamp(FVector2d::DotProduct(P - CourseM[i], AB) / FMath::Max(AB.SizeSquared(), 1.0e-12), 0.0, 1.0);
		const double D = FVector2d::DistSquared(P, CourseM[i] + AB * U);
		if (D < Best)
		{
			Best = D;
			OutSeg = i;
			OutAlongM = FMath::Lerp(CourseCumM[i], CourseCumM[i + 1], U);
		}
	}
	return Best;
}

double FOsdsLapTimer::RoadDistanceM(double Lon, double Lat) const
{
	int32 Seg = 0;
	double AlongM = 0.0;
	return FMath::Sqrt(NearestOnCourse(ToLocal(Lon, Lat), 0, CourseM.Num() - 2, Seg, AlongM));
}

void FOsdsLapTimer::FollowRoad(const FVector2d& P)
{
	// Only the road near the car's last place on it: never another part that passes close (a switchback).
	constexpr double ReachM = 200.0;
	int32 First = CourseSeg, Last = CourseSeg;
	while (First > 0 && CourseCumM[CourseSeg] - CourseCumM[First] < ReachM) --First;
	while (Last < CourseM.Num() - 2 && CourseCumM[Last] - CourseCumM[CourseSeg] < ReachM) ++Last;
	int32 Seg = CourseSeg;
	double AlongM = 0.0;
	if (NearestOnCourse(P, First, Last, Seg, AlongM) > OffRoadM * OffRoadM)
	{
		Invalidate(TEXT("you left the road"));                             // rule 10
		return;
	}
	CourseSeg = Seg;
	FurthestM = FMath::Max(FurthestM, AlongM);
	if (FurthestM - AlongM > WrongWayM) Invalidate(TEXT("wrong way"));   // rule 9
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
	if (Sample.bRace) bRaceLap = true;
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
	if (bTiming)
	{
		// A split line crossed forward, in order: that sector's time.
		if (RunSectorsDone < 2 && HasSplits())
		{
			const double F = CrossSplit(RunSectorsDone, PrevM, P);
			if (F >= 0.0)
			{
				const double AtS = PrevTimeS + Dt * F - LapStartS;
				RunSplitAtS[RunSectorsDone] = AtS;
				FinishSector(RunSectorsDone, RunSectorsDone == 0 ? AtS : AtS - RunSplitAtS[0]);
				++RunSectorsDone;
			}
		}
		TraceDistM += FVector2d::Distance(PrevM, P);
		if (TraceDistM >= TraceStepM || (TraceDistM >= TraceMoveM && Sample.TimeS - LapStartS - Trace.Last().Z >= TraceStepS))
		{
			Trace.Add(FVector3d(P.X, P.Y, Sample.TimeS - LapStartS));
			TraceDistM = 0.0;
		}
	}

	EOsdsLapEvent Event = EOsdsLapEvent::None;
	if (Gate.IsRoad() && bTiming)
	{
		FollowRoad(P);
		const double F = CrossLine(FinishM, FinishDir, PrevM, P);
		// The finish: the line, near the road's end (the road may pass it before).
		if (F >= 0.0 && (CourseCumM.Last() - CourseCumM[CourseSeg + 1] < 100.0 || !InvalidReason.IsEmpty()))
		{
			const FVector2d At = PrevM + (P - PrevM) * F;
			FinishLap(PrevTimeS + Dt * F, At, DistanceM - FVector2d::Distance(At, P));
			// The run is over: the next one starts on the start line.
			AbandonLap();
			bHavePrev = true;
			Event = EOsdsLapEvent::Completed;
		}
	}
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
			if (bTiming && !Gate.IsRoad())
			{
				// The part of this step before the line belongs to the lap just ended.
				FinishLap(CrossS, At, DistanceM - FVector2d::Distance(At, P));
				Event = EOsdsLapEvent::Completed;
			}
			else
			{
				Event = EOsdsLapEvent::Started;
			}
			StartLap(CrossS, At);
			DistanceM = FVector2d::Distance(At, P);
			TraceDistM = DistanceM;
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
			StartLap(StartS, StandingM);
			DistanceM = FVector2d::Distance(StandingM, P);
			TraceDistM = DistanceM;
			LastTimeS = Sample.TimeS;
			PrevM = P;
			PrevTimeS = Sample.TimeS;
			UpdateDelta(P);
			return EOsdsLapEvent::Started;
		}
	}
	if (Event != EOsdsLapEvent::None) bStandingArmed = false;
	PrevM = P;
	PrevTimeS = Sample.TimeS;
	LastTimeS = Sample.TimeS;
	UpdateDelta(P);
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
