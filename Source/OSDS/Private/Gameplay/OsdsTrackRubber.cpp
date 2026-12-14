// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsTrackRubber.h"

#include "Gameplay/OsdsRacingLine.h"

void OsdsTrackRubber::Along(const FOsdsRacingLine& Line, const TArray<double>& Plan, double GripG, TArray<double>& OutRubber)
{
	OutRubber.Reset();
	const int32 N = Line.Line.Num();
	if (!Line.IsValid() || Plan.Num() != N) return;
	constexpr double G = 9.81;
	const double Grip = FMath::Max(GripG, 0.3) * G;
	TArray<double> Work;
	Work.SetNumZeroed(N);
	for (int32 i = 0; i < N; ++i)
	{
		// Cornering: v^2 k; braking or driving: v dv/ds, from the plan to the next point. The friction circle.
		const double V = Plan[i];
		const double Lat = V * V * FMath::Abs(Line.Kappa.IsValidIndex(i) ? Line.Kappa[i] : 0.0);
		const double Lon = V * (Plan[Line.Wrap(i + 1)] - V) / FOsdsRacingLine::StepM;
		Work[i] = FMath::Clamp(FMath::Sqrt(Lat * Lat + Lon * Lon) / Grip, 0.0, 1.5);
	}
	// The field's spread along the track: a bell over AlongSpreadM.
	const int32 Half = FMath::Max(FMath::CeilToInt(2.0 * AlongSpreadM / FOsdsRacingLine::StepM), 1);
	OutRubber.SetNumZeroed(N);
	double Peak = 0.0;
	for (int32 i = 0; i < N; ++i)
	{
		double Sum = 0.0, Weight = 0.0;
		for (int32 d = -Half; d <= Half; ++d)
		{
			const double X = d * FOsdsRacingLine::StepM / AlongSpreadM;
			const double W = FMath::Exp(-0.5 * X * X);
			Sum += W * Work[Line.Wrap(i + d)];
			Weight += W;
		}
		OutRubber[i] = Sum / Weight;
		Peak = FMath::Max(Peak, OutRubber[i]);
	}
	if (Peak > 0.0) for (double& R : OutRubber) R /= Peak;
}

double OsdsTrackRubber::Across(double OffsetM)
{
	const double X = OffsetM / AcrossSigmaM;
	return FMath::Exp(-0.5 * X * X);
}

double OsdsTrackRubber::Marbles(const FOsdsRacingLine& Line, const TArray<double>& Rubber, int32 I, double OffsetM)
{
	if (!Line.IsValid() || Rubber.Num() != Line.Line.Num() || !Line.Kappa.IsValidIndex(I)) return 0.0;
	const double K = Line.Kappa[I];
	// A corner, not the line's swing across a straight: tighter than about 200 m (estimate).
	if (FMath::Abs(K) < 1.0 / 200.0) return 0.0;
	// Leaving the corner: the curve eases off ahead.
	const double KAhead = Line.Kappa[Line.Wrap(I + FMath::Max(FMath::RoundToInt(10.0 / FOsdsRacingLine::StepM), 1))];
	if (FMath::Abs(KAhead) >= FMath::Abs(K)) return 0.0;
	// The outside of the curve: right of the line in a left-hand curve (k > 0 left), left in a right-hand one.
	const double Outside = K > 0.0 ? -OffsetM : OffsetM;
	const double X = (Outside - MarbleOffsetM) / AcrossSigmaM;
	return Rubber[I] * FMath::Exp(-0.5 * X * X);
}
