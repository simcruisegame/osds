// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsMedals.h"

#include "Gameplay/OsdsLapTimer.h"
#include "Gameplay/OsdsRacingLine.h"
#include "Vehicle/CarDefinition.h"
#include "World/OsdsTracks.h"

namespace OsdsMedals
{
	double TargetS(EOsdsMedal Medal, double LineS)
	{
		if (!(LineS > 0.0) || !FMath::IsFinite(LineS)) return 0.0;
		switch (Medal)
		{
		case EOsdsMedal::Gold: return LineS * GoldFactor;
		case EOsdsMedal::Silver: return LineS * SilverFactor;
		case EOsdsMedal::Bronze: return LineS * BronzeFactor;
		default: return 0.0;
		}
	}

	EOsdsMedal Of(double LapS, double LineS)
	{
		if (!(LapS > 0.0) || !(LineS > 0.0)) return EOsdsMedal::None;
		for (const EOsdsMedal M : { EOsdsMedal::Gold, EOsdsMedal::Silver, EOsdsMedal::Bronze }) if (LapS <= TargetS(M, LineS)) return M;
		return EOsdsMedal::None;
	}

	FString Name(EOsdsMedal Medal)
	{
		switch (Medal)
		{
		case EOsdsMedal::Gold: return TEXT("Gold");
		case EOsdsMedal::Silver: return TEXT("Silver");
		case EOsdsMedal::Bronze: return TEXT("Bronze");
		default: return FString();
		}
	}

	FString TargetsText(double LineS)
	{
		if (!(LineS > 0.0)) return FString();
		return FString::Printf(TEXT("Gold %s · Silver %s · Bronze %s"), *FOsdsLapTimer::Format(TargetS(EOsdsMedal::Gold, LineS)),
			*FOsdsLapTimer::Format(TargetS(EOsdsMedal::Silver, LineS)), *FOsdsLapTimer::Format(TargetS(EOsdsMedal::Bronze, LineS)));
	}

	double PlanLineTimeS(const FOsdsTrack& Track, const FOsdsCarDefinition& StockCar)
	{
		if (Track.CourseLonLat.Num() < 8 || !Track.bHasBearing) return 0.0;
		// Metres east and north of the start line's point, as the lap timer measures them.
		const double Kx = 111320.0 * FMath::Cos(FMath::DegreesToRadians(Track.StartLat)), Ky = 110574.0;
		TArray<FVector2d> Loop;
		Loop.Reserve(Track.CourseLonLat.Num());
		for (const FVector2d& LL : Track.CourseLonLat) Loop.Add(FVector2d((LL.X - Track.StartLon) * Kx, (LL.Y - Track.StartLat) * Ky));
		const double B = FMath::DegreesToRadians(Track.BearingDeg);
		FOsdsLineSurface Road;
		const bool bRoad = FOsdsLineSurface::ForTrack(Track, Road);
		FOsdsRacingLine Line;
		if (!Line.Build(Loop, Track.WidthM, FVector2d::ZeroVector, FVector2d(FMath::Sin(B), FMath::Cos(B)), FOsdsLineCar::FromCar(StockCar), bRoad ? &Road : nullptr)
			|| !Line.IsValid()) return 0.0;
		const double S = Line.LapTimeS();
		return FMath::IsFinite(S) && S > 0.0 ? S : 0.0;
	}

	double LineTimeS(const FString& TrackId, const FOsdsCarDefinition* StockCar)
	{
		static TMap<FString, double> Known;
		if (!StockCar || TrackId.IsEmpty()) return 0.0;
		const FString Key = TrackId + TEXT("|") + StockCar->Id;
		if (const double* S = Known.Find(Key)) return *S;
		const FOsdsTrack* Track = OsdsTracks::Find(TrackId);
		return Known.Add(Key, Track ? PlanLineTimeS(*Track, *StockCar) : 0.0);
	}
}
