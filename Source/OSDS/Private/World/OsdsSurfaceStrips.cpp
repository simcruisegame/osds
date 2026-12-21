// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsSurfaceStrips.h"

namespace
{
	FIntPoint CellOf(double X, double Y)
	{
		return FIntPoint(FMath::FloorToInt32(X / FOsdsPaintGrid::CellM), FMath::FloorToInt32(Y / FOsdsPaintGrid::CellM));
	}

	bool InTriangle(const FVector2d& P, const FVector2f& A, const FVector2f& B, const FVector2f& C)
	{
		auto Cross = [](const FVector2d& O, const FVector2d& U, const FVector2d& V) { return (U.X - O.X) * (V.Y - O.Y) - (U.Y - O.Y) * (V.X - O.X); };
		const FVector2d a(A), b(B), c(C);
		const double D1 = Cross(a, b, P), D2 = Cross(b, c, P), D3 = Cross(c, a, P);
		const bool bNeg = D1 < 0.0 || D2 < 0.0 || D3 < 0.0, bPos = D1 > 0.0 || D2 > 0.0 || D3 > 0.0;
		return !(bNeg && bPos);
	}

	// The shader's hash and value noise (OsdsWorldResources.cpp, SC_TH and SC_VN), in the same 32-bit arithmetic.
	double Th(double CX, double CY)
	{
		const uint32 X = static_cast<uint32>(static_cast<int32>(CX));
		const uint32 Y = static_cast<uint32>(static_cast<int32>(CY));
		const uint32 H = ((X * 73856093u) ^ (Y * 19349663u)) * 1274126177u;
		return static_cast<double>(H >> 8) / 16777216.0;
	}

	double Smooth(double T) { return T * T * (3.0 - 2.0 * T); }

	double Vn(const FVector2d& Q, const FVector2d& O)
	{
		const double FX = FMath::Floor(Q.X), FY = FMath::Floor(Q.Y);
		const double SX = Smooth(Q.X - FX), SY = Smooth(Q.Y - FY);
		const double A = FMath::Lerp(Th(FX + O.X, FY + O.Y), Th(FX + O.X + 1.0, FY + O.Y), SX);
		const double B = FMath::Lerp(Th(FX + O.X, FY + O.Y + 1.0), Th(FX + O.X + 1.0, FY + O.Y + 1.0), SX);
		return FMath::Lerp(A, B, SY);
	}
}

void FOsdsPaintGrid::Add(const FVector2f& A, const FVector2f& B, const FVector2f& C)
{
	const int32 Index = Tri.Num() / 3;
	Tri.Add(A); Tri.Add(B); Tri.Add(C);
	const FIntPoint Lo = CellOf(FMath::Min3(A.X, B.X, C.X), FMath::Min3(A.Y, B.Y, C.Y));
	const FIntPoint Hi = CellOf(FMath::Max3(A.X, B.X, C.X), FMath::Max3(A.Y, B.Y, C.Y));
	// A long thin quad (a lane line of a whole block) spans many cells; a degenerate huge one is skipped.
	if ((Hi.X - Lo.X + 1) * (Hi.Y - Lo.Y + 1) > 4096) return;
	for (int32 Y = Lo.Y; Y <= Hi.Y; ++Y)
	{
		for (int32 X = Lo.X; X <= Hi.X; ++X) Cells.FindOrAdd(FIntPoint(X, Y)).Add(Index);
	}
}

bool FOsdsPaintGrid::Contains(const FVector2d& P) const
{
	const TArray<int32>* In = Cells.Find(CellOf(P.X, P.Y));
	if (!In) return false;
	for (const int32 T : *In)
	{
		if (InTriangle(P, Tri[3 * T], Tri[3 * T + 1], Tri[3 * T + 2])) return true;
	}
	return false;
}

double FOsdsPaintGrid::Coverage(const FVector2d& P, double RadiusM) const
{
	if (IsEmpty()) return 0.0;
	int32 On = 0;
	const double R = FMath::Max(RadiusM, 0.0) * 0.7071;
	for (int32 Y = -1; Y <= 1; ++Y)
	{
		for (int32 X = -1; X <= 1; ++X) On += Contains(P + FVector2d(X * R, Y * R)) ? 1 : 0;
	}
	return On / 9.0;
}

double OsdsSurfaceStrips::CrackField(const FVector2d& M)
{
	const FVector2d Tq = M / 3.7;
	return 0.72 * Vn(Tq, FVector2d(0.0, 0.0)) + 0.28 * Vn(Tq * 2.6 + FVector2d(3.1, 7.7), FVector2d(11.0, 5.0));
}

double OsdsSurfaceStrips::CrackDistanceM(const FVector2d& M)
{
	constexpr double H = 0.01;
	const double F = CrackField(M);
	const FVector2d Grad((CrackField(M + FVector2d(H, 0.0)) - CrackField(M - FVector2d(H, 0.0))) / (2.0 * H),
		(CrackField(M + FVector2d(0.0, H)) - CrackField(M - FVector2d(0.0, H))) / (2.0 * H));
	return FMath::Abs(F - 0.5) / FMath::Max(Grad.Size(), 1.0e-4);
}

double OsdsSurfaceStrips::CrackShare(const FVector2d& M, double RadiusM, double Age)
{
	if (Age <= 0.0) return 0.0;
	// The band across the footprint: the part of the footprint's width the 5 cm strip covers.
	const double D = CrackDistanceM(M);
	const double R = FMath::Max(RadiusM, 0.01);
	if (D > R + CrackHalfWidthM) return 0.0;
	// The band [D - w, D + w] across the line through the footprint [-R, R].
	const double Covered = FMath::Max(0.0, FMath::Min(R, D + CrackHalfWidthM) - FMath::Max(-R, D - CrackHalfWidthM)) / (2.0 * R);
	return FMath::Clamp(Covered * FMath::Clamp(Age, 0.0, 1.0), 0.0, 1.0);
}
