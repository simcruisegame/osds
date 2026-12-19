// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileData.h"

/**
 * Where real buildings stand close to a street: the side of a shop street has a kerb, a sidewalk and pavement to the
 * walls even where the map draws none. Houses do not count, so front lawns stay. Every number is an estimate.
 */
class FOsdsStreetFronts
{
public:
	static constexpr double ReachM = 11.0;   // from the paved edge to the wall
	static constexpr double WindowM = 35.0;  // a side is judged over this much street each way
	static constexpr double Share = 0.5;     // of that stretch must have a wall

	FOsdsStreetFronts(const FOsdsTileData& Data, double InSide) : Side(InSide)
	{
		Bits.Init(0, Size * Size);
		TArray<double> Xs;
		for (const FOsdsBuildingRow& Row : Data.Buildings)
		{
			const int32 N = Row.Ring.Num();
			if (Row.MinHeightM > 2.0 || N < 3) continue;
			double Twice = 0.0, Y0 = TNumericLimits<double>::Max(), Y1 = TNumericLimits<double>::Lowest();
			for (int32 k = 0; k < N; ++k)
			{
				Twice += FVector2d::CrossProduct(Row.Ring[k], Row.Ring[(k + 1) % N]);
				Y0 = FMath::Min(Y0, Row.Ring[k].Y);
				Y1 = FMath::Max(Y1, Row.Ring[k].Y);
			}
			// A house: one or two storeys on under 220 m2.
			if (0.5 * FMath::Abs(Twice) * Side * Side < 220.0 && Row.HeightM < 8.0) continue;
			for (int32 y = FMath::Max(0, FMath::FloorToInt(Y0 * Size)); y <= FMath::Min(Size - 1, FMath::CeilToInt(Y1 * Size)); ++y)
			{
				const double Yc = (y + 0.5) / Size;
				Xs.Reset();
				for (int32 k = 0; k < N; ++k)
				{
					const FVector2d& A = Row.Ring[k];
					const FVector2d& B = Row.Ring[(k + 1) % N];
					if ((Yc >= A.Y) != (Yc >= B.Y)) Xs.Add((A.X + (Yc - A.Y) / (B.Y - A.Y) * (B.X - A.X)) * Size);
				}
				Xs.Sort();
				for (int32 k = 0; k + 1 < Xs.Num(); k += 2)
				{
					for (int32 x = FMath::Max(0, FMath::CeilToInt(Xs[k] - 0.5)); x <= FMath::Min(Size - 1, FMath::FloorToInt(Xs[k + 1] - 0.5)); ++x) Bits[y * Size + x] = 1;
				}
			}
		}
	}

	/** Metres from P along Out to the first wall, -1 when none is within Reach. */
	double WallM(const FVector2d& P, const FVector2d& Out, double Reach = ReachM) const
	{
		for (double W = 0.0; W <= Reach; W += 0.3)
		{
			const FVector2d Q = (P + Out * W) / Side * Size;
			const int32 X = FMath::FloorToInt(Q.X), Y = FMath::FloorToInt(Q.Y);
			if (X >= 0 && Y >= 0 && X < Size && Y < Size && Bits[Y * Size + X]) return W;
		}
		return -1.0;
	}

	/** Whether station K's side is a street front: Wall holds each station's WallM. */
	static bool IsFront(const TArray<FOsdsRibbonStation>& St, const TArray<double>& Wall, int32 K)
	{
		int32 All = 0, With = 0;
		for (int32 m = 0; m < Wall.Num(); ++m)
		{
			if (FMath::Abs(St[m].S - St[K].S) > WindowM) continue;
			++All;
			With += Wall[m] >= 0.0 ? 1 : 0;
		}
		return With > 0 && With >= Share * All;
	}

	/**
	 * A front's pavement runs on to the next kerb or the street's end, not to the last shop's wall: gaps of up to GapM
	 * beside a front are front too. At holds each entry's distance along the street.
	 */
	static void CloseGaps(TArray<uint8>& Front, const TArray<uint8>& Kerb, const TArray<double>& At)
	{
		const int32 N = Front.Num();
		for (int32 i = 0; i < N;)
		{
			if (Front[i] || Kerb[i]) { ++i; continue; }
			int32 j = i;
			while (j < N && !Front[j] && !Kerb[j]) ++j;
			const bool bBeside = (i > 0 && Front[i - 1]) || (j < N && Front[j]);
			if (bBeside && At[FMath::Min(j, N - 1)] - At[FMath::Max(i - 1, 0)] <= GapM) for (int32 k = i; k < j; ++k) Front[k] = 1;
			i = j;
		}
	}

private:
	static constexpr double GapM = 30.0;
	static constexpr int32 Size = 2048;
	double Side = 1.0;
	TArray<uint8> Bits;
};
