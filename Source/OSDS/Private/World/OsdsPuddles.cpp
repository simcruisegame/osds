// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsPuddles.h"

#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<int32> CVarPuddles(TEXT("osds.Vehicle.Puddles"), 1,
	TEXT("1 (default): the tyres feel the puddles a soaked road shows: drag on that wheel, a splash, and aquaplaning by speed, depth and tread. 0: only the even film, as in 4.4."));

namespace
{
	/** The anchor's period (m), FSC::P. */
	constexpr double PeriodM = 1664.0;

	double Hash(double CX, double CY, float Salt, double N)
	{
		CX -= FMath::Floor(CX / N) * N;
		CY -= FMath::Floor(CY / N) * N;
		uint32 S;
		FMemory::Memcpy(&S, &Salt, sizeof(S));
		uint32 X = static_cast<uint32>(static_cast<int32>(CX)) + S, Y = static_cast<uint32>(static_cast<int32>(CY)) + S * 747796405u;
		X = X * 1664525u + 1013904223u;
		Y = Y * 1664525u + 1013904223u;
		X += Y * 1664525u; Y += X * 1664525u;
		X ^= X >> 16; Y ^= Y >> 16;
		X += Y * 1664525u; Y += X * 1664525u;
		X ^= X >> 16;
		return static_cast<double>(X >> 8) / 16777216.0;
	}
}

bool OsdsPuddles::IsOn() { return CVarPuddles.GetValueOnAnyThread() != 0; }

double OsdsPuddles::Noise(const FVector2d& M, double WaveM, float Salt)
{
	const double N = FMath::RoundToDouble(PeriodM / WaveM);
	const FVector2d Q = M * (N / PeriodM);
	const double IX = FMath::Floor(Q.X), IY = FMath::Floor(Q.Y);
	double FX = Q.X - IX, FY = Q.Y - IY;
	FX = FX * FX * (3.0 - 2.0 * FX);
	FY = FY * FY * (3.0 - 2.0 * FY);
	const double A = FMath::Lerp(Hash(IX, IY, Salt, N), Hash(IX + 1.0, IY, Salt, N), FX);
	const double B = FMath::Lerp(Hash(IX, IY + 1.0, Salt, N), Hash(IX + 1.0, IY + 1.0, Salt, N), FX);
	return FMath::Lerp(A, B, FY) - 0.5;
}

double OsdsPuddles::Low(const FVector2d& M)
{
	const double Soft = 1.0 + 0.9 * (Noise(M, 17.0, 81.f) + 0.5 * Noise(M, 5.3, 82.f));
	const double Soft2 = 1.0 + 1.1 * (Noise(M, 47.0, 83.f) + 0.4 * Noise(M, 13.0, 84.f));
	return Soft * FMath::Lerp(1.0, Soft2, 0.5);
}

double OsdsPuddles::Rut(double AcrossM, double HalfM)
{
	if (HalfM <= 1.5) return 0.0;
	const double Lane = HalfM / FMath::Max(1.0, FMath::RoundToDouble(HalfM / 3.65));
	const double In = (FMath::Frac(FMath::Abs(AcrossM) / Lane) - 0.5) * Lane;
	return FMath::Exp(-FMath::Square((FMath::Abs(In) - 0.85) / 0.36));
}

double OsdsPuddles::DepthM(const FVector2d& M, double RutShare, double Wetness, double SlopeXY)
{
	const double Soaked = FMath::Clamp((Wetness - 0.4) * 2.5, 0.0, 1.0);
	const double Stays = 1.0 - FMath::SmoothStep(0.035, 0.12, SlopeXY);
	if (Soaked <= 0.0 || Stays <= 0.0) return 0.0;
	const double Under = EdgeLow - (Low(M) - RutLow * RutShare);
	return Under > 0.0 ? 0.001 * Soaked * Stays * FMath::Min(MmPerLow * Under, DeepestMm) : 0.0;
}
