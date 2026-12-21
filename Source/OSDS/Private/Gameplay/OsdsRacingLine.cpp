// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRacingLine.h"

#include "Algo/Reverse.h"
#include <limits>
#include "Vehicle/CarDefinition.h"
#include "World/OsdsGeo.h"
#include "World/OsdsTracks.h"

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
	TArray<FVector2d> Smooth(const TArray<FVector2d>& Mapped)
	{
		// The road and its walls are drawn on the mapped line, so the curve must stay on it. Through a long
		// straight with a bend at each end the spline swings out (Daytona 4.8 m, Road Atlanta 14 m): a long
		// piece gets a point near each end, and no piece leaves its chord by more than MaxOffM (estimates).
		constexpr double LongM = 60.0, EndM = 20.0, MaxOffM = 1.0;
		TArray<FVector2d> Loop;
		for (int32 i = 0; i < Mapped.Num(); ++i)
		{
			const FVector2d A = Mapped[i], B = Mapped[(i + 1) % Mapped.Num()];
			const double D = FVector2d::Distance(A, B);
			Loop.Add(A);
			if (D <= LongM) continue;
			Loop.Add(FMath::Lerp(A, B, EndM / D));
			Loop.Add(FMath::Lerp(A, B, 1.0 - EndM / D));
		}
		const int32 N = Loop.Num();
		TArray<FVector2d> Out;
		for (int32 i = 0; i < N; ++i)
		{
			const FVector2d P0 = Loop[(i + N - 1) % N], P1 = Loop[i], P2 = Loop[(i + 1) % N], P3 = Loop[(i + 2) % N];
			auto Knot = [](const FVector2d& A, const FVector2d& B) { return FMath::Max(FMath::Sqrt(FVector2d::Distance(A, B)), 1e-3); };
			const double T0 = 0.0, T1 = T0 + Knot(P0, P1), T2 = T1 + Knot(P1, P2), T3 = T2 + Knot(P2, P3);
			const int32 Pieces = FMath::Clamp(FMath::CeilToInt(FVector2d::Distance(P1, P2)), 1, 200);
			const int32 First = Out.Num();
			double OffM = 0.0;
			for (int32 k = 0; k < Pieces; ++k)
			{
				// Barry and Goldman's pyramid for the point at t in [T1, T2].
				const double T = FMath::Lerp(T1, T2, double(k) / Pieces);
				const FVector2d A1 = (T1 - T) / (T1 - T0) * P0 + (T - T0) / (T1 - T0) * P1;
				const FVector2d A2 = (T2 - T) / (T2 - T1) * P1 + (T - T1) / (T2 - T1) * P2;
				const FVector2d A3 = (T3 - T) / (T3 - T2) * P2 + (T - T2) / (T3 - T2) * P3;
				const FVector2d B1 = (T2 - T) / (T2 - T0) * A1 + (T - T0) / (T2 - T0) * A2;
				const FVector2d B2 = (T3 - T) / (T3 - T1) * A2 + (T - T1) / (T3 - T1) * A3;
				const FVector2d P = (T2 - T) / (T2 - T1) * B1 + (T - T1) / (T2 - T1) * B2;
				Out.Add(P);
				OffM = FMath::Max(OffM, FVector2d::Distance(P, FMath::ClosestPointOnSegment2D(P, P1, P2)));
			}
			if (OffM <= MaxOffM) continue;
			for (int32 k = First; k < Out.Num(); ++k)
			{
				const FVector2d On = FMath::ClosestPointOnSegment2D(Out[k], P1, P2);
				Out[k] = On + (Out[k] - On) * (MaxOffM / OffM);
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
	// In a steep banking the tyres carry over twice the car's weight and hold less of it: half as much again
	// as the tyre data's fraction, for the load that moves to the outside tyres (estimate).
	Out.LoadSensitivity = FMath::Clamp(1.5 * Car.TireLoadSensitivityFraction, 0.0, 0.25);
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

bool FOsdsLineSurface::ForTrack(const FOsdsTrack& Track, FOsdsLineSurface& Out)
{
	Out = FOsdsLineSurface();
	if (!Track.bBanked) return false;
	// The track's loop with its banking, as the tiles lay it (OsdsTracks::MakeFrame), in the metres of the
	// tile the start is in: +X east, +Y south.
	const FVector2d StartTile = OsdsGeo::LonLatToTile(Track.StartLon, Track.StartLat);
	const FIntPoint TileId(FMath::FloorToInt32(StartTile.X), FMath::FloorToInt32(StartTile.Y));
	const TSharedRef<FOsdsTrackFrame> Frame = MakeShared<FOsdsTrackFrame>();
	if (!OsdsTracks::MakeFrame(Track, TileId, OsdsGeo::TileSizeMetres(Track.StartLat), *Frame) || Frame->Loop.Num() < 4) return false;
	const TSharedPtr<const FOsdsTrackSurface> Heights = OsdsTracks::SurfaceFor(*Frame);
	// A road course on an oval (the Roval, Indianapolis's) is banked where it runs on the oval and flat in the
	// infield, as its ribbons are (OsdsTracks::BankAt); its heights off the oval are not in the track data.
	const bool bLeavesOval = Track.Kind != EOsdsTrackKind::Oval;
	const double HalfWidthM = 0.5 * Track.WidthM;
	Out.At = [Frame, Heights, bLeavesOval, HalfWidthM](const FVector2d& PointM, const FVector2d& LeftDir, double& OutBankRad, double& OutHeightM)
	{
		const FVector2d Q(Frame->StartM.X + PointM.X, Frame->StartM.Y - PointM.Y);
		const FVector2d Left(LeftDir.X, -LeftDir.Y);
		if (bLeavesOval)
		{
			double BankSlope = 0.0, Weight = 0.0, OutsideSign = 0.0;
			OutHeightM = std::numeric_limits<double>::quiet_NaN();
			OutBankRad = OsdsTracks::BankAt(*Frame, Q, -Left, HalfWidthM, BankSlope, Weight, OutsideSign) ? OutsideSign * FMath::Atan(BankSlope * Weight) : 0.0;
			return true;
		}
		double Dist = 0.0, Deg = 0.0, T = 0.0;
		FVector2d Outward;
		int32 K = 0;
		if (!Frame->Nearest(Q, Dist, Outward, &Deg, &K, &T)) return false;
		const double Slope = FMath::Min(FMath::Tan(FMath::DegreesToRadians(FMath::Max(Deg, 0.0))), OsdsTracks::MaxBankSlope);
		// The road falls toward the inside of the oval: to the line's left where its left is the inside.
		OutBankRad = -FMath::Atan(Slope) * FVector2d::DotProduct(Left, Outward);
		OutHeightM = std::numeric_limits<double>::quiet_NaN();
		const int32 N = Frame->Loop.Num() - 1;
		if (Heights.IsValid() && Heights->CentreZ.Num() == N)
		{
			const FVector2d On = FMath::Lerp(Frame->Loop[K], Frame->Loop[K + 1], T);
			OutHeightM = FMath::Lerp(Heights->CentreZ[K], Heights->CentreZ[(K + 1) % N], T) + Slope * FVector2d::DotProduct(Q - On, Outward);
		}
		return true;
	};
	return true;
}

double FOsdsRacingLine::NormalAccel(int32 I, double V) const
{
	const double B = BankRad.IsValidIndex(I) ? BankRad[I] : 0.0, Gr = GradeRad.IsValidIndex(I) ? GradeRad[I] : 0.0;
	return FMath::Max(G * FMath::Cos(Gr) * FMath::Cos(B) + V * V * Kappa[I] * FMath::Sin(B), 0.0);
}

double FOsdsRacingLine::GripUse(double GripG, int32 I, double V) const
{
	const double B = BankRad.IsValidIndex(I) ? BankRad[I] : 0.0, Gr = GradeRad.IsValidIndex(I) ? GradeRad[I] : 0.0;
	// Sideways along the road, what the turn asks less what the banking gives.
	const double Side = V * V * Kappa[I] * FMath::Cos(B) - G * FMath::Cos(Gr) * FMath::Sin(B);
	const double Normal = NormalAccel(I, V);
	return Normal > 1e-6 ? FMath::Clamp(FMath::Abs(Side) / (FMath::Max(GripG, 0.1) * Normal), 0.0, 1.0) : 1.0;
}

double FOsdsRacingLine::GripLimitSpeed(double GripG, int32 I) const
{
	const double Mu = FMath::Max(GripG, 0.1);
	const double K = FMath::Max(FMath::Abs(Kappa[I]), 1e-5);
	// The bank as the turn sees it: + toward its inside.
	const double B = (BankRad.IsValidIndex(I) ? BankRad[I] : 0.0) * (Kappa[I] >= 0.0 ? 1.0 : -1.0);
	const double Gn = G * FMath::Cos(GradeRad.IsValidIndex(I) ? GradeRad[I] : 0.0);
	const double Num = Gn * (FMath::Sin(B) + Mu * FMath::Cos(B));
	const double Den = K * (FMath::Cos(B) - Mu * FMath::Sin(B));
	if (Den <= 1e-9) return 1000.0;   // the banking holds the car at any speed
	if (Num <= 0.0) return 1.0;       // banked the wrong way, steeper than the tyres hold
	return FMath::Sqrt(Num / Den);
}

bool FOsdsRacingLine::Build(const TArray<FVector2d>& LoopIn, double WidthM, const FVector2d& StartM, const FVector2d& StartDir, const FOsdsLineCar& Car,
	const FOsdsLineSurface* Surface)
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

	// The road under the line: its bank at each point, and its slope from the heights two points each way.
	if (Surface && Surface->At)
	{
		TArray<double> Z;
		Z.SetNum(N);
		BankRad.SetNum(N);
		bool bRoad = true, bHeights = true;
		for (int32 i = 0; i < N && bRoad; ++i)
		{
			const FVector2d T = (Line[Wrap(i + 1)] - Line[Wrap(i - 1)]).GetSafeNormal();
			bRoad = Surface->At(Line[i], FVector2d(-T.Y, T.X), BankRad[i], Z[i]);
			bHeights &= !FMath::IsNaN(Z[i]);
		}
		if (!bRoad)
		{
			BankRad.Reset();
		}
		else
		{
			GradeRad.Init(0.0, N);
			for (int32 i = 0; i < N && bHeights; ++i)
			{
				const int32 a = Wrap(i - 2), b = Wrap(i + 2);
				GradeRad[i] = FMath::Atan2(Z[b] - Z[a], FMath::Max(Ahead(S[a], S[b]), 1.0));
			}
		}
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
	const double Mu = FMath::Max(Car.GripG, 0.1);
	TArray<double> Limit;
	Limit.SetNum(N);
	// The grip under the load the banking presses on the tyres at speed V.
	auto MuAt = [&](int32 i, double V) { return Mu * FMath::Max(1.0 - Car.LoadSensitivity * FMath::Clamp(NormalAccel(i, V) / G - 1.0, 0.0, 3.0), 0.4); };
	for (int32 i = 0; i < N; ++i)
	{
		double V = FMath::Min(GripLimitSpeed(Mu, i), Car.TopSpeedMps);
		if (Car.LoadSensitivity > 0.0) for (int32 Round = 0; Round < 6; ++Round) V = 0.5 * (V + FMath::Min(GripLimitSpeed(MuAt(i, V), i), Car.TopSpeedMps));
		Limit[i] = V;
	}
	// Where a steep banking runs out, the car is still leaning on it: no faster than the corner allows 30 m
	// before and after (estimate; cars left Daytona's track at both turn exits, 2026-12-15).
	const int32 Near = Car.LoadSensitivity > 0.0 && BankRad.Num() == N ? FMath::Min(FMath::CeilToInt(30.0 / StepM), N / 4) : 0;
	for (int32 i = 0; i < N; ++i)
	{
		Out[i] = Limit[i];
		if (Near == 0) continue;
		double Most = 0.0, Least = Limit[i];
		for (int32 k = -Near; k <= Near; ++k) { const int32 j = Wrap(i + k); Most = FMath::Max(Most, FMath::Abs(BankRad[j])); Least = FMath::Min(Least, Limit[j]); }
		if (Most > 0.2) Out[i] = Least;
	}
	Limit = Out;
	auto Used = [&](double V, int32 i) { return GripUse(MuAt(i, V), i, V); };
	auto Drag = [&](double V) { return 0.5 * AirDensity * Car.DragAreaM2 * V * V / Car.MassKg; };
	// Along the road, gravity: against the car uphill.
	auto Slope = [&](int32 i) { return GradeRad.IsValidIndex(i) ? G * FMath::Sin(GradeRad[i]) : 0.0; };
	for (int32 Round = 0; Round < 2; ++Round)
	{
		// Forward: power (traction-limited at low speed), less drag, rolling and the slope, inside the friction circle.
		for (int32 k = 0; k < N; ++k)
		{
			const int32 i = k, j = Wrap(k + 1);
			const double V = FMath::Max(Out[i], 1.0);
			const double Ds = FVector2d::Distance(Line[i], Line[j]);
			const double Push = FMath::Min(Car.WheelPowerW / (Car.MassKg * V), Mu * NormalAccel(i, V)) * FMath::Sqrt(1.0 - FMath::Square(Used(V, i)));
			const double A = Push - Drag(V) - RollingCoeff * G - Slope(i);
			Out[j] = FMath::Min(Out[j], FMath::Sqrt(FMath::Max(V * V + 2.0 * A * Ds, 1.0)));
		}
		// Backward: brakes, drag and the slope, inside the friction circle.
		for (int32 k = N - 1; k >= 0; --k)
		{
			const int32 i = Wrap(k), j = Wrap(k + 1);
			const double V = FMath::Max(Out[j], 1.0);
			const double Ds = FVector2d::Distance(Line[i], Line[j]);
			const double A = FMath::Max(Car.BrakeG, 0.1) * NormalAccel(j, V) * FMath::Sqrt(1.0 - FMath::Square(Used(V, j))) + Drag(V) + RollingCoeff * G + Slope(j);
			Out[i] = FMath::Min(Out[i], FMath::Sqrt(FMath::Max(V * V + 2.0 * A * Ds, 1.0)));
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
