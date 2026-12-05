// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRacingLine.h"

#include "Algo/Reverse.h"
#include "Vehicle/CarDefinition.h"

namespace
{
	constexpr double G = 9.80665;
	constexpr double AirDensity = 1.2;      // kg/m^3 at about 20 C
	constexpr double RollingCoeff = 0.015;  // street tyre on asphalt (estimate)
	/** A car's half width plus room to the edge (m): the line stays this far inside each edge. */
	constexpr double EdgeMarginM = 1.4;

	double PolylineLength(const TArray<FVector2d>& P)
	{
		double L = 0.0;
		for (int32 i = 0; i < P.Num(); ++i) L += FVector2d::Distance(P[i], P[(i + 1) % P.Num()]);
		return L;
	}

	/**
	 * The loop through its points as a smooth curve (centripetal Catmull-Rom, no loops or cusps): a mapped
	 * line's vertices are often 50-90 m apart round an oval's turns, and the polygon's kinks read as tight
	 * corners. Pieces of about a metre.
	 */
	TArray<FVector2d> Smooth(const TArray<FVector2d>& Loop)
	{
		const int32 N = Loop.Num();
		TArray<FVector2d> Out;
		for (int32 i = 0; i < N; ++i)
		{
			const FVector2d P0 = Loop[(i + N - 1) % N], P1 = Loop[i], P2 = Loop[(i + 1) % N], P3 = Loop[(i + 2) % N];
			auto Knot = [](const FVector2d& A, const FVector2d& B) { return FMath::Max(FMath::Sqrt(FVector2d::Distance(A, B)), 1e-3); };
			const double T0 = 0.0, T1 = T0 + Knot(P0, P1), T2 = T1 + Knot(P1, P2), T3 = T2 + Knot(P2, P3);
			const int32 Pieces = FMath::Clamp(FMath::CeilToInt(FVector2d::Distance(P1, P2)), 1, 200);
			for (int32 k = 0; k < Pieces; ++k)
			{
				// Barry and Goldman's pyramid for the point at t in [T1, T2].
				const double T = FMath::Lerp(T1, T2, double(k) / Pieces);
				const FVector2d A1 = (T1 - T) / (T1 - T0) * P0 + (T - T0) / (T1 - T0) * P1;
				const FVector2d A2 = (T2 - T) / (T2 - T1) * P1 + (T - T1) / (T2 - T1) * P2;
				const FVector2d A3 = (T3 - T) / (T3 - T2) * P2 + (T - T2) / (T3 - T2) * P3;
				const FVector2d B1 = (T2 - T) / (T2 - T0) * A1 + (T - T0) / (T2 - T0) * A2;
				const FVector2d B2 = (T3 - T) / (T3 - T1) * A2 + (T - T1) / (T3 - T1) * A3;
				Out.Add((T2 - T) / (T2 - T1) * B1 + (T - T1) / (T2 - T1) * B2);
			}
		}
		return Out;
	}

	/** Even points every Step round a closed loop (not repeated at the end). */
	TArray<FVector2d> Resample(const TArray<FVector2d>& Loop, double& InOutStep)
	{
		TArray<FVector2d> Out;
		const double L = PolylineLength(Loop);
		const int32 N = FMath::Max(8, FMath::RoundToInt(L / InOutStep));
		InOutStep = L / N;
		int32 Seg = 0;
		double SegStart = 0.0;
		for (int32 k = 0; k < N; ++k)
		{
			const double At = k * InOutStep;
			double SegLen = FVector2d::Distance(Loop[Seg], Loop[(Seg + 1) % Loop.Num()]);
			while (At > SegStart + SegLen && Seg < Loop.Num() - 1)
			{
				SegStart += SegLen;
				++Seg;
				SegLen = FVector2d::Distance(Loop[Seg], Loop[(Seg + 1) % Loop.Num()]);
			}
			const double T = SegLen > 1e-9 ? FMath::Clamp((At - SegStart) / SegLen, 0.0, 1.0) : 0.0;
			Out.Add(FMath::Lerp(Loop[Seg], Loop[(Seg + 1) % Loop.Num()], T));
		}
		return Out;
	}
}

FOsdsLineCar FOsdsLineCar::FromCar(const FOsdsCarDefinition& Car)
{
	FOsdsLineCar Out;
	Out.MassKg = FMath::Max(Car.MassKg, 300.0);
	Out.DragAreaM2 = FMath::Max(Car.DragAreaM2, 0.2);
	double PeakW = Car.ElectricMotorPeakPowerW;
	for (const FOsdsTorqueCurvePoint& P : Car.EngineTorqueCurve)
	{
		PeakW = FMath::Max(PeakW, P.EngineSpeedRpm * UE_DOUBLE_TWO_PI / 60.0 * P.EngineTorqueNm * Car.EngineTorqueScale);
	}
	Out.WheelPowerW = FMath::Max(PeakW * 0.85, 20000.0); // 15 % driveline loss (estimate)
	// The tyre data's peak friction against the 2001 Miata's (1.16), whose skidpad is 0.90 g (CarTrack bench).
	Out.GripG = FMath::Clamp(0.90 * Car.MaximumFrictionCoefficient / 1.16, 0.6, 1.4);
	Out.BrakeG = Out.GripG + 0.05;
	// Top speed where the wheel power meets drag and rolling resistance.
	double V = 30.0;
	for (int32 i = 0; i < 40; ++i)
	{
		const double Need = (0.5 * AirDensity * Out.DragAreaM2 * V * V + RollingCoeff * Out.MassKg * G) * V;
		V *= FMath::Pow(Out.WheelPowerW / FMath::Max(Need, 1.0), 1.0 / 3.0);
	}
	Out.TopSpeedMps = FMath::Clamp(V, 20.0, 95.0);
	return Out;
}

bool FOsdsRacingLine::Build(const TArray<FVector2d>& LoopIn, double WidthM, const FVector2d& StartM, const FVector2d& StartDir, const FOsdsLineCar& Car)
{
	*this = FOsdsRacingLine();
	TArray<FVector2d> Loop = LoopIn;
	if (Loop.Num() >= 2 && FVector2d::Distance(Loop[0], Loop.Last()) < 0.5) Loop.Pop();
	if (Loop.Num() < 4) return false;

	double Step = StepM;
	TArray<FVector2d> C = Resample(Smooth(Loop), Step);
	const int32 N = C.Num();

	// Start at the point nearest the line, running the racing way.
	int32 Start = 0;
	double BestD = TNumericLimits<double>::Max();
	for (int32 i = 0; i < N; ++i)
	{
		const double D = FVector2d::DistSquared(C[i], StartM);
		if (D < BestD) { BestD = D; Start = i; }
	}
	if (FVector2d::DotProduct(C[(Start + 1) % N] - C[(Start + N - 1) % N], StartDir) < 0.0)
	{
		Algo::Reverse(C);
		Start = N - 1 - Start;
	}
	Centre.SetNum(N);
	for (int32 i = 0; i < N; ++i) Centre[i] = C[(Start + i) % N];

	Left.SetNum(N);
	for (int32 i = 0; i < N; ++i)
	{
		const FVector2d T = (Centre[(i + 1) % N] - Centre[(i + N - 1) % N]).GetSafeNormal();
		Left[i] = FVector2d(-T.Y, T.X);
	}

	// The smoothest path inside the edges: a few hundred relaxations toward the neighbours' midpoint
	// (shortest path), then the discrete minimum-curvature condition, each point clamped to the corridor.
	const double Half = FMath::Max(0.5 * WidthM - EdgeMarginM, 0.3);
	Offset.Init(0.0, N);
	auto P = [&](int32 i) { const int32 k = Wrap(i); return Centre[k] + Left[k] * Offset[k]; };
	Line.SetNum(N); // Wrap() reads Line.Num()
	for (int32 Iter = 0; Iter < 2000; ++Iter)
	{
		const bool bSmooth = Iter >= 300;
		for (int32 i = 0; i < N; ++i)
		{
			const FVector2d Target = bSmooth
				? (4.0 * (P(i - 1) + P(i + 1)) - (P(i - 2) + P(i + 2))) / 6.0
				: 0.5 * (P(i - 1) + P(i + 1));
			const double Want = FVector2d::DotProduct(Target - Centre[i], Left[i]);
			Offset[i] = FMath::Clamp(FMath::Lerp(Offset[i], Want, bSmooth ? 0.5 : 1.0), -Half, Half);
		}
	}
	for (int32 i = 0; i < N; ++i) Line[i] = P(i);

	S.SetNum(N);
	LengthM = 0.0;
	for (int32 i = 0; i < N; ++i)
	{
		S[i] = LengthM;
		LengthM += FVector2d::Distance(Line[i], Line[(i + 1) % N]);
	}

	// Signed curvature over a two-point baseline each side, then a light five-point average.
	TArray<double> Raw;
	Raw.SetNum(N);
	for (int32 i = 0; i < N; ++i)
	{
		const FVector2d A = Line[Wrap(i - 2)], B = Line[i], Cc = Line[Wrap(i + 2)];
		const double Ab = FVector2d::Distance(A, B), Bc = FVector2d::Distance(B, Cc), Ac = FVector2d::Distance(A, Cc);
		const double Cross = (B - A) ^ (Cc - A);
		Raw[i] = Ab * Bc * Ac > 1e-9 ? 2.0 * Cross / (Ab * Bc * Ac) : 0.0;
	}
	Kappa.SetNum(N);
	for (int32 i = 0; i < N; ++i)
	{
		Kappa[i] = (Raw[Wrap(i - 2)] + Raw[Wrap(i - 1)] + Raw[i] + Raw[Wrap(i + 1)] + Raw[Wrap(i + 2)]) / 5.0;
	}

	PlanSpeed(Car, Speed);

	// Corners: the slowest point of each stretch the car must slow for (at least 3 m/s), in racing order.
	const int32 Window = FMath::Max(1, FMath::RoundToInt(40.0 / Step));
	for (int32 i = 0; i < N; ++i)
	{
		bool bMin = Speed[i] < Car.TopSpeedMps - 1.0;
		for (int32 k = -Window; k <= Window && bMin; ++k)
		{
			if (k != 0 && (Speed[Wrap(i + k)] < Speed[i] || (Speed[Wrap(i + k)] == Speed[i] && k < 0))) bMin = false;
		}
		if (!bMin) continue;
		// Back through the corner's own arc (its speed wavers with the mapped line), then up the braking zone.
		int32 j = i;
		int32 Guard = 0;
		while (FMath::Abs(Kappa[Wrap(j - 1)]) > 0.5 * FMath::Abs(Kappa[i]) && Kappa[Wrap(j - 1)] * Kappa[i] > 0.0 && Guard++ < N) --j;
		while (Speed[Wrap(j - 1)] > Speed[Wrap(j)] + 1e-6 && Guard++ < N) --j;
		const double Entry = Speed[Wrap(j)];
		if (Entry - Speed[i] < 3.0) continue;
		FOsdsLineCorner Corner;
		Corner.ApexS = S[i];
		Corner.BrakeS = S[Wrap(j)];
		Corner.EntrySpeedMps = Entry;
		Corner.ApexSpeedMps = Speed[i];
		Corner.Direction = Kappa[i] >= 0.0 ? 1 : -1;
		// Turn-in: where the line starts to bend toward the apex (a fifth of the apex curvature).
		int32 t = i;
		Guard = 0;
		while (FMath::Abs(Kappa[Wrap(t - 1)]) > 0.2 * FMath::Abs(Kappa[i]) && Guard++ < Window * 4) --t;
		Corner.TurnInS = S[Wrap(t)];
		// How far the car turns: the heading change from turn-in to where the bend eases off past the apex.
		int32 e = i;
		Guard = 0;
		while (FMath::Abs(Kappa[Wrap(e + 1)]) > 0.2 * FMath::Abs(Kappa[i]) && Guard++ < Window * 4) ++e;
		double Turned = 0.0;
		for (int32 k = t; k <= e; ++k) Turned += Kappa[Wrap(k)] * (S[Wrap(k + 1)] > S[Wrap(k)] ? S[Wrap(k + 1)] - S[Wrap(k)] : LengthM - S[Wrap(k)]);
		Corner.AngleDeg = FMath::Abs(FMath::RadiansToDegrees(Turned));
		Corners.Add(Corner);
	}
	Corners.Sort([](const FOsdsLineCorner& A, const FOsdsLineCorner& B) { return A.ApexS < B.ApexS; });
	// One bend with two apexes (a hairpin's double apex: the line runs wide between them) is one corner: two
	// slow points turning the same way with the line never straightening between them. The first braking,
	// the slower apex.
	auto IndexAt = [this](double At) { return Wrap(FMath::RoundToInt(At / LengthM * Line.Num())); };
	for (int32 c = 0; Corners.Num() > 1 && c < Corners.Num(); )
	{
		const int32 d = (c + 1) % Corners.Num();
		FOsdsLineCorner& A = Corners[c];
		const FOsdsLineCorner& B = Corners[d];
		bool bOneBend = A.Direction == B.Direction;
		const int32 Ia = IndexAt(A.ApexS), Ib = IndexAt(B.ApexS);
		const double Floor = 0.25 * FMath::Min(FMath::Abs(Kappa[Ia]), FMath::Abs(Kappa[Ib]));
		for (int32 k = Ia; bOneBend && Wrap(k) != Ib; ++k)
		{
			if (Kappa[Wrap(k)] * A.Direction < Floor) bOneBend = false;
		}
		if (!bOneBend || d == c)
		{
			++c;
			continue;
		}
		if (B.ApexSpeedMps < A.ApexSpeedMps)
		{
			A.ApexS = B.ApexS;
			A.ApexSpeedMps = B.ApexSpeedMps;
		}
		A.AngleDeg = FMath::Max(A.AngleDeg, B.AngleDeg);
		Corners.RemoveAt(d);
		if (d < c) --c;  // the lap's last corner took in the first
	}
	Corners.Sort([](const FOsdsLineCorner& A, const FOsdsLineCorner& B) { return A.ApexS < B.ApexS; });
	for (int32 i = 0; i < Corners.Num(); ++i) Corners[i].Number = i + 1;
	return true;
}

void FOsdsRacingLine::PlanSpeed(const FOsdsLineCar& Car, TArray<double>& Out) const
{
	const int32 N = Line.Num();
	Out.SetNum(N);
	if (N == 0) return;
	const double Lat = FMath::Max(Car.GripG, 0.1) * G;
	TArray<double> Limit;
	Limit.SetNum(N);
	for (int32 i = 0; i < N; ++i)
	{
		Limit[i] = FMath::Min(FMath::Sqrt(Lat / FMath::Max(FMath::Abs(Kappa[i]), 1e-5)), Car.TopSpeedMps);
		Out[i] = Limit[i];
	}
	auto Used = [&](double V, int32 i) { return FMath::Clamp(V * V * FMath::Abs(Kappa[i]) / Lat, 0.0, 1.0); };
	auto Drag = [&](double V) { return 0.5 * AirDensity * Car.DragAreaM2 * V * V / Car.MassKg; };
	for (int32 Round = 0; Round < 2; ++Round)
	{
		// Forward: power (traction-limited at low speed), less drag and rolling, inside the friction circle.
		for (int32 k = 0; k < N; ++k)
		{
			const int32 i = k, j = Wrap(k + 1);
			const double V = FMath::Max(Out[i], 1.0);
			const double Ds = FVector2d::Distance(Line[i], Line[j]);
			const double Push = FMath::Min(Car.WheelPowerW / (Car.MassKg * V), Lat) * FMath::Sqrt(1.0 - FMath::Square(Used(V, i)));
			const double A = Push - Drag(V) - RollingCoeff * G;
			Out[j] = FMath::Min(Out[j], FMath::Sqrt(FMath::Max(V * V + 2.0 * A * Ds, 1.0)));
		}
		// Backward: brakes and drag, inside the friction circle.
		for (int32 k = N - 1; k >= 0; --k)
		{
			const int32 i = Wrap(k), j = Wrap(k + 1);
			const double V = FMath::Max(Out[j], 1.0);
			const double Ds = FVector2d::Distance(Line[i], Line[j]);
			const double A = FMath::Max(Car.BrakeG, 0.1) * G * FMath::Sqrt(1.0 - FMath::Square(Used(V, j))) + Drag(V) + RollingCoeff * G;
			Out[i] = FMath::Min(Out[i], FMath::Sqrt(V * V + 2.0 * A * Ds));
		}
	}
}

int32 FOsdsRacingLine::Nearest(const FVector2d& P, int32 Hint) const
{
	const int32 N = Line.Num();
	if (N == 0) return INDEX_NONE;
	int32 Best = 0;
	double BestD = TNumericLimits<double>::Max();
	if (Hint >= 0 && Hint < N)
	{
		for (int32 k = -40; k <= 40; ++k)
		{
			const int32 i = Wrap(Hint + k);
			const double D = FVector2d::DistSquared(Line[i], P);
			if (D < BestD) { BestD = D; Best = i; }
		}
		if (BestD < FMath::Square(30.0)) return Best;
	}
	for (int32 i = 0; i < N; ++i)
	{
		const double D = FVector2d::DistSquared(Line[i], P);
		if (D < BestD) { BestD = D; Best = i; }
	}
	return Best;
}

double FOsdsRacingLine::Ahead(double FromS, double ToS) const
{
	if (LengthM <= 0.0) return 0.0;
	return FMath::Fmod(FMath::Fmod(ToS - FromS, LengthM) + LengthM, LengthM);
}

const FOsdsLineCorner* FOsdsRacingLine::NextCorner(double FromS) const
{
	const FOsdsLineCorner* Best = nullptr;
	double BestAhead = TNumericLimits<double>::Max();
	for (const FOsdsLineCorner& C : Corners)
	{
		const double A = Ahead(FromS, C.ApexS);
		if (A < BestAhead) { BestAhead = A; Best = &C; }
	}
	return Best;
}

double FOsdsRacingLine::LapTimeS() const
{
	const int32 N = Line.Num();
	if (N < 2 || Speed.Num() != N) return 0.0;
	double T = 0.0;
	for (int32 i = 0; i < N; ++i)
	{
		const int32 j = (i + 1) % N;
		T += FVector2d::Distance(Line[i], Line[j]) / FMath::Max(0.5 * (Speed[i] + Speed[j]), 0.5);
	}
	return T;
}

double FOsdsRacingLine::ProjectS(const FVector2d& P, int32 Index) const
{
	if (!IsValid()) return 0.0;
	const int32 i = Wrap(Index);
	// Onto the segment ahead or the one behind, whichever the point lies along.
	const FVector2d A = Line[i], B = Line[Wrap(i + 1)], Z = Line[Wrap(i - 1)];
	const double Fwd = FVector2d::DotProduct(P - A, B - A) / FMath::Max((B - A).SizeSquared(), 1e-9);
	if (Fwd >= 0.0) return FMath::Fmod(S[i] + FMath::Min(Fwd, 1.0) * FVector2d::Distance(A, B), LengthM);
	const double Back = FVector2d::DotProduct(P - A, Z - A) / FMath::Max((Z - A).SizeSquared(), 1e-9);
	return FMath::Fmod(S[i] - FMath::Clamp(Back, 0.0, 1.0) * FVector2d::Distance(A, Z) + LengthM, LengthM);
}
