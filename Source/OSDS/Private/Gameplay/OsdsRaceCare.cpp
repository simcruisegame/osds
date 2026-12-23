// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceCare.h"

double FOsdsRaceCare::SightM(double SpeedMps)
{
	// 80 m, the sight before 4.4, stops a car from about 35 m/s at a full g (v^2 / 2a); stock cars reach 80.
	return FMath::Clamp(SpeedMps * SpeedMps / (2.0 * 0.5 * 9.80665) + 40.0, 80.0, 500.0);
}

double FOsdsRaceCare::HalfAcrossM(double FacingCos, double LengthM, double WidthM)
{
	const double Cos = FMath::Clamp(FMath::Abs(FacingCos), 0.0, 1.0);
	return 0.5 * (WidthM * Cos + LengthM * FMath::Sqrt(1.0 - Cos * Cos));
}

bool FOsdsRaceCare::IsTrouble(double FacingCos, double SpeedMps, double RefMps)
{
	if (FacingCos < 0.7) return true;
	// Held still by an order (the red flag): it stands in line, not in trouble.
	return IsSlow(SpeedMps, RefMps);
}

bool FOsdsRaceCare::ComesUp(double AlongM, double MyMps, double TheirMps, double LengthM)
{
	if (FMath::Abs(AlongM) < LengthM + 2.0) return true;
	const double Closing = TheirMps - MyMps;
	return AlongM < 0.0 && Closing > 3.0 && -AlongM - LengthM < 3.5 * Closing;
}

TOptional<double> FOsdsRaceCare::WayRound(const TArray<FOsdsTroubleCar>& Troubles, double NowM, double RightM, double LeftM, double SpeedMps)
{
	const double From = DodgeFromM(SpeedMps);
	double FirstM = TNumericLimits<double>::Max();
	bool bInWay = false;
	for (const FOsdsTroubleCar& T : Troubles)
	{
		if (T.AlongM <= 0.0 || T.AlongM > From) continue;
		FirstM = FMath::Min(FirstM, T.AlongM);
		// In the way of the car as it goes now, or of where it means to be there.
		const double Need = T.HalfM + MyHalfM;
		bInWay |= FMath::Abs(NowM - T.CentreM) < Need || FMath::Abs(T.PlannedM - T.CentreM) < Need;
	}
	if (!bInWay || LeftM < RightM) return TOptional<double>();
	TOptional<double> Best;
	double Least = TNumericLimits<double>::Max();
	const int32 Steps = FMath::Clamp(FMath::CeilToInt32((LeftM - RightM) / 0.25), 1, 200);
	for (int32 k = 0; k <= Steps; ++k)
	{
		const double C = FMath::Lerp(RightM, LeftM, double(k) / Steps);
		bool bFree = true;
		for (const FOsdsTroubleCar& T : Troubles)
		{
			if (T.AlongM > 0.0 && T.AlongM < FirstM + 40.0 && FMath::Abs(C - T.CentreM) < T.HalfM + MyHalfM) { bFree = false; break; }
		}
		if (bFree && FMath::Abs(C - NowM) < Least)
		{
			Least = FMath::Abs(C - NowM);
			Best = C;
		}
	}
	return Best;
}

bool FOsdsRaceCare::Blocks(const FOsdsTroubleCar& Car, double NowM, double ThenM, double SpeedMps)
{
	// (A hair less than WayRound's own room, which puts the car exactly at the edge of it.)
	const double Need = Car.HalfM + MyHalfM - 0.05;
	if (FMath::Abs(ThenM - Car.CentreM) < Need) return true;
	const double Side = ThenM >= Car.CentreM ? 1.0 : -1.0;
	const double Move = Need - Side * (NowM - Car.CentreM); // still to go across
	return Move > 0.0 && Car.AlongM < 8.0 + SpeedMps * Move / DodgeMps;
}

FOsdsLanePath FOsdsRaceCare::CentreLane(double CentreM, double LineOffsetM, double LateralM, double ShiftEdgeM)
{
	FOsdsLanePath P;
	P.bOn = true;
	P.LaneM = P.WantM = CentreM - LineOffsetM;
	P.RightM = P.LeftM = CentreM;
	P.MissM = LateralM - P.LaneM;
	P.ShiftEdgeM = ShiftEdgeM;
	return P;
}

TArray<int32> FOsdsStartWatch::NewOrder(TArray<FRow> Rows)
{
	Rows.Sort([](const FRow& A, const FRow& B) { return A.bWreck != B.bWreck ? B.bWreck : A.BehindM < B.BehindM; });
	TArray<int32> Out;
	for (const FRow& R : Rows) Out.Add(R.Id);
	return Out;
}

int32 FOsdsStartWatch::LapsAtGreen(double S, double LeaderS, int32 LeaderLaps, double LapM)
{
	double Behind = FMath::Fmod(LeaderS - S + LapM, LapM);
	if (Behind > LapM - 100.0) Behind -= LapM;
	return LeaderLaps + FMath::RoundToInt32((LeaderS - Behind - S) / LapM);
}
