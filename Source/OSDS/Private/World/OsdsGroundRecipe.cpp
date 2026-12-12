// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsGroundRecipe.h"

#include "World/OsdsTileBuilder.h"
#include "World/OsdsRoadNetwork.h"
#include "Async/ParallelFor.h"

namespace
{
	constexpr float Far = 1.0e6f;

	/** A cell's value noise in [0, 1], about Period cells across, from integer hashes (stable per tile and seed). */
	float ValueNoise(float X, float Y, float Period, uint32 Seed)
	{
		auto Hash = [Seed](int32 IX, int32 IY)
		{
			uint32 H = static_cast<uint32>(IX) * 0x8da6b343u ^ static_cast<uint32>(IY) * 0xd8163841u ^ Seed * 0xcb1ab31fu;
			H ^= H >> 13; H *= 0x5bd1e995u; H ^= H >> 15;
			return (H & 0xffffu) / 65535.0f;
		};
		const float FX = X / Period, FY = Y / Period;
		const int32 IX = FMath::FloorToInt(FX), IY = FMath::FloorToInt(FY);
		const float TX = FMath::SmoothStep(0.f, 1.f, FX - IX), TY = FMath::SmoothStep(0.f, 1.f, FY - IY);
		const float A = FMath::Lerp(Hash(IX, IY), Hash(IX + 1, IY), TX);
		const float B = FMath::Lerp(Hash(IX, IY + 1), Hash(IX + 1, IY + 1), TX);
		return FMath::Lerp(A, B, TY);
	}

	/** Even-odd fill of one ring (tile metres) into a cell grid of N cells over Side metres. */
	void FillRing(const TArray<FVector2d>& RingM, double Side, int32 N, TArray<uint8>& Grid)
	{
		if (RingM.Num() < 3) return;
		const double Scale = N / Side;
		double MinY = TNumericLimits<double>::Max(), MaxY = TNumericLimits<double>::Lowest();
		for (const FVector2d& P : RingM) { MinY = FMath::Min(MinY, P.Y * Scale); MaxY = FMath::Max(MaxY, P.Y * Scale); }
		const int32 Y0 = FMath::Max(0, FMath::FloorToInt(MinY)), Y1 = FMath::Min(N - 1, FMath::CeilToInt(MaxY));
		TArray<double> Xs;
		for (int32 Y = Y0; Y <= Y1; ++Y)
		{
			const double Yc = Y + 0.5;
			Xs.Reset();
			for (int32 I = 0; I < RingM.Num(); ++I)
			{
				const FVector2d A = RingM[I] * Scale, B = RingM[(I + 1) % RingM.Num()] * Scale;
				if ((Yc >= A.Y) != (Yc >= B.Y)) Xs.Add(A.X + (Yc - A.Y) / (B.Y - A.Y) * (B.X - A.X));
			}
			Xs.Sort();
			for (int32 K = 0; K + 1 < Xs.Num(); K += 2)
			{
				const int32 XA = FMath::Max(0, FMath::CeilToInt(Xs[K] - 0.5)), XB = FMath::Min(N - 1, FMath::FloorToInt(Xs[K + 1] - 0.5));
				for (int32 X = XA; X <= XB; ++X) Grid[Y * N + X] = 1;
			}
		}
	}

	/** Mark the cells of a thick segment (tile metres, half width HalfM). */
	void StrokeSegment(const FVector2d& A, const FVector2d& B, double HalfM, double Side, int32 N, TArray<uint8>& Grid)
	{
		const double Scale = N / Side;
		const FVector2d PA = A * Scale, PB = B * Scale;
		const double H = HalfM * Scale + 0.5;
		const int32 X0 = FMath::Max(0, FMath::FloorToInt(FMath::Min(PA.X, PB.X) - H)), X1 = FMath::Min(N - 1, FMath::CeilToInt(FMath::Max(PA.X, PB.X) + H));
		const int32 Y0 = FMath::Max(0, FMath::FloorToInt(FMath::Min(PA.Y, PB.Y) - H)), Y1 = FMath::Min(N - 1, FMath::CeilToInt(FMath::Max(PA.Y, PB.Y) + H));
		for (int32 Y = Y0; Y <= Y1; ++Y)
		for (int32 X = X0; X <= X1; ++X)
		{
			const FVector2d C(X + 0.5, Y + 0.5);
			if (FVector2d::DistSquared(C, FMath::ClosestPointOnSegment2D(C, PA, PB)) <= H * H) Grid[Y * N + X] = 1;
		}
	}
}

namespace OsdsGroundRecipe
{
	void Distance(const TArray<uint8>& Source, int32 N, TArray<float>& Out)
	{
		// Borgefors 3-4 chamfer: within about 8 % of the true distance, two passes.
		Out.SetNumUninitialized(N * N);
		for (int32 I = 0; I < N * N; ++I) Out[I] = Source[I] ? 0.f : Far;
		auto Relax = [&](int32 X, int32 Y, int32 DX, int32 DY, float W)
		{
			const int32 NX = X + DX, NY = Y + DY;
			if (NX < 0 || NY < 0 || NX >= N || NY >= N) return;
			Out[Y * N + X] = FMath::Min(Out[Y * N + X], Out[NY * N + NX] + W);
		};
		for (int32 Y = 0; Y < N; ++Y)
		for (int32 X = 0; X < N; ++X)
		{
			Relax(X, Y, -1, 0, 3.f); Relax(X, Y, 0, -1, 3.f); Relax(X, Y, -1, -1, 4.f); Relax(X, Y, 1, -1, 4.f);
		}
		for (int32 Y = N - 1; Y >= 0; --Y)
		for (int32 X = N - 1; X >= 0; --X)
		{
			Relax(X, Y, 1, 0, 3.f); Relax(X, Y, 0, 1, 3.f); Relax(X, Y, 1, 1, 4.f); Relax(X, Y, -1, 1, 4.f);
		}
		for (float& D : Out) D = D >= Far ? Far : D / 3.f;
	}

	void Build(const FOsdsTileBuild& B, TArray<FColor>& Out)
	{
		const int32 N = Size;
		const double Side = FMath::Max(B.TileSizeM, 1.0);
		const float CellM = static_cast<float>(Side / N);
		Out.Init(FColor(0, 0, 0, 0), N * N);
		if (B.Mask.Num() != N * N) return;
		const uint32 Seed = static_cast<uint32>(B.Tile.X) * 73856093u ^ static_cast<uint32>(B.Tile.Y) * 19349663u;

		TArray<uint8> Veg, NotVeg, Path, Wall, Road;
		Veg.Init(0, N * N); NotVeg.Init(0, N * N); Path.Init(0, N * N); Wall.Init(0, N * N); Road.Init(0, N * N);
		for (int32 I = 0; I < N * N; ++I)
		{
			const FColor& M = B.Mask[I];
			const bool bVeg = M.R > 127 && M.A < 128;
			Veg[I] = bVeg;
			NotVeg[I] = !bVeg;
			Path[I] = M.B > 127;
		}
		B.ForEachBuildingFootprint([&](const TArray<FVector2d>& RingM) { FillRing(RingM, Side, N, Wall); });
		for (const FOsdsRibbon& Ribbon : B.Roads.Ribbons)
		{
			for (int32 K = 0; K + 1 < Ribbon.St.Num(); ++K)
			{
				const FOsdsRibbonStation& S0 = Ribbon.St[K];
				const FOsdsRibbonStation& S1 = Ribbon.St[K + 1];
				StrokeSegment(S0.C, S1.C, 0.5 * (S0.HalfW + S1.HalfW), Side, N, Road);
			}
		}
		for (int32 I = 0; I < N * N; ++I)
		{
			// A road or a wall is not grass: the cover boundary runs along its edge too.
			if (Road[I] || Wall[I]) { Veg[I] = 0; NotVeg[I] = 1; }
		}

		TArray<float> DVeg, DNotVeg, DPath, DWall, DRoad;
		{
			// The five transforms are independent: one task each.
			const TArray<uint8>* Src[5] = { &Veg, &NotVeg, &Path, &Wall, &Road };
			TArray<float>* Dst[5] = { &DVeg, &DNotVeg, &DPath, &DWall, &DRoad };
			ParallelFor(5, [&](int32 K) { Distance(*Src[K], N, *Dst[K]); });
		}

		// Palms: the litter ring (fallen fronds, husks, the sand a mower cannot reach), about 2.5 m round the trunk.
		TArray<float> Litter;
		Litter.Init(0.f, N * N);
		for (const FOsdsPalmInstance& Palm : B.PalmInstances)
		{
			const float PX = static_cast<float>(Palm.LocationCm.X * 0.01 / Side * N), PY = static_cast<float>(Palm.LocationCm.Y * 0.01 / Side * N);
			const float R = 2.6f * FMath::Max(Palm.Scale, 0.5f) / CellM;
			const int32 X0 = FMath::Max(0, FMath::FloorToInt(PX - R)), X1 = FMath::Min(N - 1, FMath::CeilToInt(PX + R));
			const int32 Y0 = FMath::Max(0, FMath::FloorToInt(PY - R)), Y1 = FMath::Min(N - 1, FMath::CeilToInt(PY + R));
			for (int32 Y = Y0; Y <= Y1; ++Y)
			for (int32 X = X0; X <= X1; ++X)
			{
				const float D = FMath::Sqrt(FMath::Square(X + 0.5f - PX) + FMath::Square(Y + 0.5f - PY)) / R;
				Litter[Y * N + X] = FMath::Max(Litter[Y * N + X], 1.f - FMath::SmoothStep(0.45f, 1.f, D));
			}
		}

		// The widths and shares below are estimates, to be tuned against the owner's targets (Ocean Drive park:
		// worn grass beside the paths, sand rings under palms, dark splash at wall bases).
		ParallelFor(N, [&](int32 Y)
		{
		for (int32 X = 0; X < N; ++X)
		{
			const int32 I = Y * N + X;
			const float Xm = X * CellM, Ym = Y * CellM;
			const bool bVeg = Veg[I] != 0;
			// Wear: grass is trodden thin within about 2 m of a path and in wandering patches (desire lines).
			const float Beside = 1.f - FMath::SmoothStep(0.3f, 2.2f, DPath[I] * CellM);
			const float Patches = FMath::SmoothStep(0.62f, 0.82f, ValueNoise(Xm, Ym, 7.f, Seed) * 0.7f + ValueNoise(Xm, Ym, 2.3f, Seed + 1) * 0.3f);
			const float Wear = bVeg ? FMath::Clamp(Beside * 0.85f + Patches * 0.6f, 0.f, 1.f) : 0.f;
			// Grime: splash and dirt at wall bases (1.2 m) and along road edges and kerbs (0.8 m), patchy.
			const float WallBase = Wall[I] ? 0.f : 1.f - FMath::SmoothStep(0.f, 1.2f, DWall[I] * CellM);
			const float RoadEdge = Road[I] ? 0.f : 1.f - FMath::SmoothStep(0.f, 0.8f, DRoad[I] * CellM);
			const float Grime = FMath::Clamp((WallBase + 0.6f * RoadEdge) * (0.55f + 0.45f * ValueNoise(Xm, Ym, 1.6f, Seed + 2)), 0.f, 1.f);
			// Litter: under palms on grass or sand.
			const float Lit = Road[I] || Wall[I] ? 0.f : Litter[I];
			// Edge: within 1.5 m of a cover boundary.
			const float Boundary = bVeg ? DNotVeg[I] : DVeg[I];
			const float Edge = 1.f - FMath::SmoothStep(0.f, 1.5f, Boundary * CellM);
			Out[I] = FColor(FMath::RoundToInt(Wear * 255.f), FMath::RoundToInt(Grime * 255.f), FMath::RoundToInt(Lit * 255.f), FMath::RoundToInt(Edge * 255.f));
		}
		});
	}
}
