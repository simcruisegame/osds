// Copyright OSDS contributors. All Rights Reserved.

#include "OsdsMedians.h"

#include "HAL/IConsoleManager.h"
#include "OsdsStreetFronts.h"
#include "Templates/UniquePtr.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileData.h"

namespace
{
	TAutoConsoleVariable<int32> CVarMedians(TEXT("osds.World.Medians"), 1,
		TEXT("A raised, kerbed median between the two halves of a divided town street. 1: on; 0: two flush edges and the ground between. Not with osds.World.SeamWeb. Tiles built after the change."));

	bool Takes(const FOsdsRibbon& R)
	{
		return !R.bTrack && !R.bPit && !R.bUnpaved && !R.Class.StartsWith(TEXT("motorway")) && !R.Class.StartsWith(TEXT("trunk"));
	}
}

bool OsdsMedians::IsOn()
{
	return CVarMedians.GetValueOnAnyThread() != 0;
}

double OsdsMedians::Find(FOsdsRoadNetwork& Roads, const FOsdsTileData& Data, double SideM, TFunctionRef<bool(const FVector2d&)> IsWet)
{
	constexpr double StepM = 1.0;        // no road is narrower than two steps
	constexpr double Parallel = 0.94;    // the cosine of 20 degrees (estimate)
	TUniquePtr<FOsdsStreetFronts> Built; // only where two carriageways face each other
	double Marked = 0.0;
	for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
	{
		FOsdsRibbon& Rb = Roads.Ribbons[r];
		const int32 N = Rb.St.Num();
		if (N < 2 || !Takes(Rb)) continue;
		for (int32 s = 0; s < 2; ++s)
		{
			FOsdsRibbonSide& RS = Rb.Sides[s];
			TArray<float> Gap, Far;
			TArray<int32> With;
			Gap.Init(0.f, N); Far.Init(0.f, N); With.Init(INDEX_NONE, N);
			bool bAny = false;
			for (int32 i = 0; i < N; ++i)
			{
				const FOsdsRibbonStation& St = Rb.St[i];
				if (St.Travel == 0 || St.bBridge || RS.Cut[i] || RS.Edge[i] != EOsdsRoadEdge::Town) continue;
				const FVector2d Out = St.R * (s == 0 ? -1.0 : 1.0), E = St.C + Out * St.HalfW;
				FOsdsRoadHit Hit;
				double Hi = 0.0;
				for (double L = StepM; L <= MaxGapM + StepM; L += StepM)
				{
					if (Roads.FindCarriageway(E + Out * L, Hit, r)) { Hi = L; break; }
				}
				if (Hi <= 0.0) continue;
				double Lo = Hi - StepM;
				for (int32 It = 0; It < 7; ++It)
				{
					const double M = 0.5 * (Lo + Hi);
					FOsdsRoadHit At;
					if (Roads.FindCarriageway(E + Out * M, At, r)) { Hi = M; Hit = At; } else Lo = M;
				}
				if (!Roads.Ribbons.IsValidIndex(Hit.Ribbon)) continue; // a turnaround's disc
				const FOsdsRibbon& Other = Roads.Ribbons[Hit.Ribbon];
				const int32 K = FMath::Clamp(Hit.Station + (Hit.T > 0.5 ? 1 : 0), 0, Other.St.Num() - 1);
				const FOsdsRibbonStation& So = Other.St[K];
				if (!Takes(Other) || So.Travel == 0 || So.bBridge || (Rb.bService && Other.bService)) continue;
				if (FMath::Abs(FVector2d::DotProduct(St.T, So.T)) < Parallel) continue;
				if (Hi < MinGapM || Hi > (Rb.bService || Other.bService ? MaxServiceGapM : MaxGapM)) continue;
				const FOsdsRibbonSide& Facing = Other.Sides[FVector2d::DotProduct(Out, So.R) > 0.0 ? 0 : 1];
				if (Facing.Edge[K] != EOsdsRoadEdge::Town || Facing.Cut[K]) continue;
				const double Own = St.Height(s == 0 ? -St.HalfW : St.HalfW);
				if (FMath::Abs(Hit.Height - Own) > FMath::Max(0.3, Hi / 3.0)) continue; // a wall's or a slope's place (estimate)
				if (!Built) Built = MakeUnique<FOsdsStreetFronts>(Data, SideM);
				if (Built->WallM(E, Out, Hi) >= 0.0 || IsWet(E + Out * (0.5 * Hi))) continue;
				Gap[i] = static_cast<float>(Hi); Far[i] = static_cast<float>(Hit.Height); With[i] = Hit.Ribbon;
				bAny = true;
			}
			if (!bAny) continue;
			for (int32 i = 0; i < N;)
			{
				if (Gap[i] <= 0.f) { ++i; continue; }
				int32 j = i;
				while (j + 1 < N && Gap[j + 1] > 0.f) ++j;
				const double Length = Rb.St[j].S - Rb.St[i].S;
				if (Length < MinLengthM) for (int32 k = i; k <= j; ++k) { Gap[k] = 0.f; With[k] = INDEX_NONE; }
				else Marked += Length;
				i = j + 1;
			}
			RS.MedianM = MoveTemp(Gap);
			RS.MedianFarH = MoveTemp(Far);
			RS.MedianRibbon = MoveTemp(With);
		}
	}
	return Marked;
}
