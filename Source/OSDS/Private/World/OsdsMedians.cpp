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
		TEXT("A raised, kerbed median between the two halves of a divided town street. 1: on; 0: two flush edges and the ground between. With osds.World.SeamWeb it is not raised: the strip is mown or paved ground by its width. Tiles built after the change."));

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

double OsdsMedians::Cover(FOsdsRoadNetwork& Roads, TArray<FColor>& Mask, int32 Size, double SideM)
{
	constexpr double WindowM = 15.0; // a stretch is judged over this much each way, so the cover does not change every few metres (estimate)
	const double PxM = SideM / FMath::Max(Size, 1);
	struct FStretch { int32 Ribbon, Side, Station; double S, Gap, Length; int32 Paved, All; };
	TArray<FStretch> Found;
	auto Each = [&](const FStretch& F, double From, double To, TFunctionRef<void(FColor&)> Do)
	{
		const FOsdsRibbonStation& A = Roads.Ribbons[F.Ribbon].St[F.Station];
		const FOsdsRibbonStation& B = Roads.Ribbons[F.Ribbon].St[F.Station + 1];
		const double Sign = F.Side == 0 ? -1.0 : 1.0;
		const int32 Along = FMath::Max(1, FMath::CeilToInt(2.0 * F.Length / PxM)), Across = FMath::Max(1, FMath::CeilToInt(2.0 * (To - From) / PxM));
		for (int32 a = 0; a <= Along; ++a) for (int32 c = 0; c <= Across; ++c)
		{
			const double T = static_cast<double>(a) / Along, Off = FMath::Lerp(From, To, static_cast<double>(c) / Across);
			const FVector2d P = (FMath::Lerp(A.C, B.C, T) + FMath::Lerp(A.R, B.R, T).GetSafeNormal() * (Sign * (FMath::Lerp(A.HalfW, B.HalfW, T) + Off))) / PxM;
			const int32 X = FMath::FloorToInt(P.X), Y = FMath::FloorToInt(P.Y);
			if (X >= 0 && Y >= 0 && X < Size && Y < Size) Do(Mask[Y * Size + X]);
		}
	};
	double Covered = 0.0;
	const bool bMask = Size > 0 && Mask.Num() == Size * Size;
	for (int32 r = 0; r < Roads.Ribbons.Num(); ++r) for (int32 s = 0; s < 2; ++s)
	{
		FOsdsRibbon& Rb = Roads.Ribbons[r];
		FOsdsRibbonSide& RS = Rb.Sides[s];
		for (int32 i = 0; bMask && i + 1 < Rb.St.Num() && i + 1 < RS.MedianM.Num(); ++i)
		{
			if (RS.MedianM[i] <= 0.f || RS.MedianM[i + 1] <= 0.f) continue;
			FStretch F{ r, s, i, 0.5 * (Rb.St[i].S + Rb.St[i + 1].S), 0.5 * (RS.MedianM[i] + RS.MedianM[i + 1]), Rb.St[i + 1].S - Rb.St[i].S, 0, 0 };
			// The whole strip, so that both halves judge the same ground.
			Each(F, 0.2 * F.Gap, 0.8 * F.Gap, [&F](FColor& C) { ++F.All; F.Paved += C.B > 127; });
			Covered += F.Length;
			Found.Add(F);
		}
		RS.MedianM.Reset(); RS.MedianFarH.Reset(); RS.MedianRibbon.Reset();
	}
	// Painted once all are read: one half's cover is not the other's evidence.
	for (int32 k = 0; k < Found.Num(); ++k)
	{
		const FStretch& F = Found[k];
		double Width = 0.0, Length = 0.0;
		int32 Paved = 0, All = 0;
		auto Take = [&](int32 j)
		{
			if (!Found.IsValidIndex(j)) return false;
			const FStretch& O = Found[j];
			if (O.Ribbon != F.Ribbon || O.Side != F.Side || FMath::Abs(O.S - F.S) > WindowM) return false;
			Width += O.Gap * O.Length; Length += O.Length; Paved += O.Paved; All += O.All;
			return true;
		};
		for (int32 j = k; Take(j); --j) {}
		for (int32 j = k + 1; Take(j); ++j) {}
		const bool bPaved = Width < PlantedM * Length || 2 * Paved > All;
		// Grass starts past the flush paved edge: none of it is drawn on the road's own lip.
		const double From = bPaved ? 0.0 : FMath::Min(OsdsRoadSection::TownEdgeM, 0.25 * F.Gap);
		Each(F, From, 0.5 * (F.Gap + PxM), [bPaved](FColor& C)
		{
			if (C.A > 127 || C.B > 127 || C.R > 127) return; // water, paving and lawns that are known stay
			C = bPaved ? FColor(0, 0, 255, C.A) : FColor(255, 0, 0, C.A);
		});
	}
	return Covered;
}
