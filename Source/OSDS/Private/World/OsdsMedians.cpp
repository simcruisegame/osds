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
		TEXT("A raised, kerbed median between the two halves of a divided town street. 1: on; 0: two flush edges and the ground between. Planted where the map or the photograph shows green, else paved. Tiles built after the change."));

	TAutoConsoleVariable<int32> CVarPavedVerges(TEXT("osds.World.PavedVerges"), 1,
		TEXT("1: past a flush street edge that meets paving, and between two carriageways of a town, the ground is paving. 0: a strip of gravel and soil everywhere, as in 4.3. Tiles built after the change."));

	bool Takes(const FOsdsRibbon& R)
	{
		return !R.bTrack && !R.bPit && !R.bOnOval && !R.bUnpaved && !R.Class.StartsWith(TEXT("motorway")) && !R.Class.StartsWith(TEXT("trunk"));
	}

	/** The ground mask's pixels over a strip beside a road. */
	struct FRaster
	{
		int32 Size;
		double PxM;
		FRaster(int32 InSize, double SideM) : Size(InSize), PxM(SideM / FMath::Max(InSize, 1)) {}
		/** Every pixel (some twice) from From to To metres past the paved edge, between two stations. */
		void Each(const FOsdsRibbonStation& A, const FOsdsRibbonStation& B, int32 Side, double From, double To, TFunctionRef<void(int32)> Do) const
		{
			const double Sign = Side == 0 ? -1.0 : 1.0;
			const int32 Along = FMath::Max(1, FMath::CeilToInt(2.0 * (B.S - A.S) / PxM)), Across = FMath::Max(1, FMath::CeilToInt(2.0 * (To - From) / PxM));
			for (int32 a = 0; a <= Along; ++a) for (int32 c = 0; c <= Across; ++c)
			{
				const double T = static_cast<double>(a) / Along, Off = FMath::Lerp(From, To, static_cast<double>(c) / Across);
				const FVector2d P = (FMath::Lerp(A.C, B.C, T) + FMath::Lerp(A.R, B.R, T).GetSafeNormal() * (Sign * (FMath::Lerp(A.HalfW, B.HalfW, T) + Off))) / PxM;
				const int32 X = FMath::FloorToInt(P.X), Y = FMath::FloorToInt(P.Y);
				if (X >= 0 && Y >= 0 && X < Size && Y < Size) Do(Y * Size + X);
			}
		}
	};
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

double OsdsMedians::Dress(FOsdsRoadNetwork& Roads, const TArray<FColor>& Mask, int32 Size, double SideM, const TArray<uint8>& Green)
{
	constexpr double WindowM = 15.0; // a stretch is judged over this much each way, so the cover does not change every few metres (estimate)
	const FRaster Px(Size, SideM);
	const bool bMask = Size > 0 && Mask.Num() == Size * Size, bGreen = Size > 0 && Green.Num() == Size * Size;
	double BedM = 0.0;
	for (FOsdsRibbon& Rb : Roads.Ribbons) for (int32 s = 0; s < 2; ++s)
	{
		FOsdsRibbonSide& RS = Rb.Sides[s];
		const int32 N = Rb.St.Num();
		if (RS.MedianM.Num() != N || N < 2) continue;
		RS.MedianBed.Init(0.f, N);
		TArray<int32> Planted, All;
		Planted.Init(0, N); All.Init(0, N);
		for (int32 i = 0; i + 1 < N; ++i)
		{
			if (RS.MedianM[i] <= 0.f || RS.MedianM[i + 1] <= 0.f) continue;
			// The whole strip, so that both halves judge the same ground.
			const double Gap = 0.5 * (RS.MedianM[i] + RS.MedianM[i + 1]);
			Px.Each(Rb.St[i], Rb.St[i + 1], s, 0.1 * Gap, 0.9 * Gap, [&](int32 K)
			{
				++All[i];
				Planted[i] += (bMask && Mask[K].R > 127) || (bGreen && Green[K]);
			});
		}
		for (int32 i = 0; i < N; ++i)
		{
			if (RS.MedianM[i] < PlantedM) continue;
			int32 Sum = 0, Of = 0;
			auto Take = [&](int32 k)
			{
				if (k < 0 || k >= N || RS.MedianM[k] <= 0.f || FMath::Abs(Rb.St[k].S - Rb.St[i].S) > WindowM) return false;
				Sum += Planted[k]; Of += All[k];
				return true;
			};
			for (int32 k = i; Take(k); --k) {}
			for (int32 k = i + 1; Take(k); ++k) {}
			const double Share = Of > 0 ? static_cast<double>(Sum) / Of : 0.0;
			if (Share < BedShare) continue;
			// Lawn all over reaches the kerbs. A row of small trees shows less green than its bed is wide (estimates).
			RS.MedianBed[i] = Share >= 0.5 ? 1.f : static_cast<float>(FMath::Clamp(1.5 * Share, 0.25, 1.0));
			if (i > 0) BedM += Rb.St[i].S - Rb.St[i - 1].S;
		}
	}
	return BedM;
}

double OsdsMedians::PaveVerges(FOsdsRoadNetwork& Roads, TArray<FColor>& Mask, int32 Size, double SideM, const TArray<uint8>& Green)
{
	if (CVarPavedVerges.GetValueOnAnyThread() == 0 || Size <= 0 || Mask.Num() != Size * Size) return 0.0;
	constexpr double VergeM = 2.0;    // the flush edge and the strip past it (OsdsTileBuilder: 0.5 m and 1.5 m)
	constexpr double WindowM = 6.0;   // judged over this much each way (estimate)
	constexpr double ShortM = 4.0;    // a shorter piece of paved verge is a speck in the mask (estimate)
	constexpr double GreenShare = 0.35; // from here the strip between two roads is planted (estimate)
	constexpr double WalkM = 5.0;     // how far from the edge a street's walk lies (estimate)
	constexpr double LevelM = 2.5;    // a road further up or down than this is not the other side of a strip (estimate)
	const FRaster Px(Size, SideM);
	const bool bGreen = Green.Num() == Size * Size;
	auto OneWay = [](const FOsdsRibbon& R) { return R.St.ContainsByPredicate([](const FOsdsRibbonStation& St) { return St.Travel != 0; }); };
	const bool bAnyOneWay = Roads.Ribbons.ContainsByPredicate(OneWay);
	struct FFill { int32 Ribbon, Side, Station; double Gap; };
	TArray<FFill> Fills; // painted once every side is judged: one road's paving is not the other's evidence
	double Marked = 0.0;
	for (int32 r = 0; r < Roads.Ribbons.Num(); ++r)
	{
		FOsdsRibbon& Rb = Roads.Ribbons[r];
		const int32 N = Rb.St.Num();
		if (N < 2 || !Takes(Rb)) continue;
		for (int32 s = 0; s < 2; ++s)
		{
			FOsdsRibbonSide& RS = Rb.Sides[s];
			RS.PavedVerge.Reset();
			TArray<int32> Paved, Grown, All;
			TArray<float> Between; // metres to the other carriageway or the walk; 0: none
			Paved.Init(0, N); Grown.Init(0, N); All.Init(0, N); Between.Init(0.f, N);
			auto Flush = [&](int32 i) { return RS.Edge[i] == EOsdsRoadEdge::Town && !RS.Cut[i] && !Rb.St[i].bBridge && RS.MedianAt(i) <= 0.0; };
			double AskedS = -1e9;
			float Last = 0.f;
			bool bAny = false;
			for (int32 i = 0; i + 1 < N; ++i)
			{
				if (!Flush(i) || !Flush(i + 1)) { AskedS = -1e9; continue; }
				const FOsdsRibbonStation& St = Rb.St[i];
				Px.Each(St, Rb.St[i + 1], s, 0.3, VergeM, [&](int32 K)
				{
					++All[i];
					Paved[i] += Mask[K].B > 127;
					Grown[i] += Mask[K].R > 127 || (bGreen && Green[K]);
				});
				if ((bAnyOneWay || bGreen) && St.S - AskedS >= 2.0)
				{
					AskedS = St.S;
					Last = 0.f;
					const FVector2d Out = St.R * (s == 0 ? -1.0 : 1.0), E = St.C + Out * St.HalfW;
					for (double L = 0.5; L <= MaxGapM && bAnyOneWay; L += 1.0)
					{
						FOsdsRoadHit Hit;
						if (!Roads.FindCarriageway(E + Out * L, Hit, r)) continue;
						if (!Roads.Ribbons.IsValidIndex(Hit.Ribbon) || !Roads.Ribbons[Hit.Ribbon].St.IsValidIndex(Hit.Station)) break;
						const FOsdsRibbon& Other = Roads.Ribbons[Hit.Ribbon];
						const FOsdsRibbonStation& So = Other.St[Hit.Station];
						// A lone two-way drive or alley is no second carriageway: there the strip is a yard.
						if (Takes(Other) && !So.bBridge && (St.Travel != 0 || So.Travel != 0) && !(Other.bService && So.Travel == 0) && !(Rb.bService && St.Travel == 0)
							&& FMath::Abs(FVector2d::DotProduct(St.T, So.T)) > 0.7 // a side street crosses, it does not run beside (45 degrees: estimate)
							&& FMath::Abs(Hit.Height - St.Height(s == 0 ? -St.HalfW : St.HalfW)) < LevelM) Last = static_cast<float>(L);
						break;
					}
					// A walk or paving a little further out, and a photograph that shows no green before it: paved up to there.
					for (double L = VergeM + 0.5; L <= WalkM && bGreen && Last <= 0.f; L += 0.5)
					{
						const FVector2d P = (E + Out * L) / Px.PxM;
						const int32 X = FMath::FloorToInt(P.X), Y = FMath::FloorToInt(P.Y);
						if (X >= 0 && Y >= 0 && X < Size && Y < Size && Mask[Y * Size + X].B > 127) Last = static_cast<float>(L);
					}
				}
				Between[i] = Last;
				bAny |= Paved[i] > 0 || Last > 0.f;
			}
			if (!bAny) continue;
			TArray<uint8> On;
			On.Init(0, N);
			for (int32 i = 0; i + 1 < N; ++i)
			{
				if (All[i] == 0) continue;
				int32 P = 0, G = 0, Of = 0;
				auto Take = [&](int32 k)
				{
					if (k < 0 || k >= N || All[k] == 0 || FMath::Abs(Rb.St[k].S - Rb.St[i].S) > WindowM) return false;
					P += Paved[k]; G += Grown[k]; Of += All[k];
					return true;
				};
				for (int32 k = i; Take(k); --k) {}
				for (int32 k = i + 1; Take(k); ++k) {}
				On[i] = 2 * P > Of || (Between[i] > 0.f && G < GreenShare * Of);
			}
			for (int32 i = 0; i < N;)
			{
				if (!On[i]) { ++i; continue; }
				int32 j = i;
				while (j + 1 < N && On[j]) ++j; // j: the station the last stretch ends at
				const double Length = Rb.St[j].S - Rb.St[i].S;
				if (Length >= ShortM)
				{
					if (RS.PavedVerge.IsEmpty()) RS.PavedVerge.Init(0, N);
					for (int32 k = i; k <= j; ++k) RS.PavedVerge[k] = 1;
					for (int32 k = i; k < j; ++k) if (Between[k] > 0.f) Fills.Add({ r, s, k, Between[k] });
					Marked += Length;
				}
				i = j + 1;
			}
		}
	}
	for (const FFill& F : Fills)
	{
		const FOsdsRibbon& Rb = Roads.Ribbons[F.Ribbon];
		Px.Each(Rb.St[F.Station], Rb.St[F.Station + 1], F.Side, 0.0, F.Gap, [&](int32 K)
		{
			FColor& C = Mask[K];
			if (C.A > 127 || C.B > 127 || C.R > 127 || (bGreen && Green[K])) return; // water, paving, lawns and leaves that are known stay
			C = FColor(0, 0, 255, C.A);
		});
	}
	return Marked;
}
