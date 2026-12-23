// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsFacade.h"

#include "HAL/IConsoleManager.h"
#include "World/OsdsTileBuilder.h"

namespace
{
	TAutoConsoleVariable<int32> CVarFacadeGrammar(TEXT("osds.World.FacadeGrammar"), 1,
		TEXT("1: big walls get a base, floors, piers and a cap, and side and back walls their windows; 0: the 4.2 street walls only. Tiles built after the change."));

	double Unit(uint32 H, uint32 Salt)
	{
		const uint32 V = HashCombine(H * 2654435761u, Salt + 0x9E3779B9u);
		return static_cast<double>((V >> 8) & 0xFFFFFF) / 16777216.0;
	}
}

namespace OsdsFacade
{
	bool IsOn() { return CVarFacadeGrammar.GetValueOnAnyThread() != 0; }

	int32 WindowShare(bool bStreet, bool bBack, bool bParty, double HeightM)
	{
		if (bParty) return 0;
		if (bStreet || HeightM > 20.0) return 9;
		return bBack ? 6 : 7;
	}

	void Plan(const FWall& W, TArray<FPart>& Out)
	{
		Out.Reset();
		if (W.LenM < 1.2 || W.RiseM < 2.6) return;
		int32 Quads = 0;
		auto Add = [&](EPart Part, double S0, double S1, double Z0, double Z1, double OutM, bool bSides, bool bTop, bool bUnder)
		{
			S0 = FMath::Max(S0, 0.0); S1 = FMath::Min(S1, W.LenM); Z1 = FMath::Min(Z1, W.RiseM);
			if (S1 - S0 < 0.04 || Z1 - Z0 < 0.03) return;
			const FPart P{ S0, S1, Z0, Z1, OutM, Part, bSides, bTop, bUnder };
			if (Quads + P.Quads() > W.MaxQuads) return;
			Quads += P.Quads();
			Out.Add(P);
		};
		const double CapZ = W.RiseM - 0.36; // a window row ends 0.4 m or more under the top (FacadeGridTop)
		const bool bOld = W.Era == 0;

		// The cap. Old masonry blocks end in a stepped cornice, later ones in a thin band.
		if (W.bParty) Add(EPart::Cap, 0.0, W.LenM, W.RiseM - 0.14, W.RiseM, 0.05, false, false, true);
		else if (W.bSignAtTop) Add(EPart::Cap, 0.0, W.LenM, W.RiseM - 0.08, W.RiseM, 0.07, false, true, true);
		else if (bOld && !W.bWorks && W.RiseM > 5.0)
		{
			// The back and sides of a block were built plainer than its front.
			const double Reach = W.bStreet ? 0.34 : 0.14;
			Add(EPart::Cap, 0.0, W.LenM, W.RiseM - 0.18, W.RiseM, Reach, false, true, true);
			Add(EPart::Cap, 0.0, W.LenM, CapZ, W.RiseM - 0.18, 0.45 * Reach, false, false, true);
		}
		else Add(EPart::Cap, 0.0, W.LenM, W.RiseM - 0.26, W.RiseM, 0.07, false, true, true);

		if (!W.bStreet && W.LenM > 5.0)
		{
			// Rainwater comes down the sides and the back, a 100 mm pipe near each end.
			for (const double S : { 0.35, W.LenM - 0.45 }) Add(EPart::Downspout, S, S + 0.1, 0.1, CapZ, 0.1, true, false, false);
		}
		if (W.bParty) return; // nobody sees the rest of a party wall

		if (W.bWorks)
		{
			TArray<FVector2d, TInlineAllocator<4>> Docks;
			// Dock doors on the sides away from the street: 8 x 10 ft leaves in a steel frame, up to four.
			if (!W.bStreet && W.LenM >= 14.0 && W.RiseM >= 4.6)
			{
				constexpr double DoorW = 2.44, DoorH = 3.05;
				const int32 Doors = FMath::Min(4, FMath::FloorToInt(W.LenM / 9.0));
				const double Pitch = FMath::Min(5.5, (W.LenM - 3.0) / Doors);
				const double First = FMath::Lerp(1.5, FMath::Max(1.5, W.LenM - 1.5 - Pitch * Doors), Unit(W.Hash, 401));
				for (int32 k = 0; k < Doors; ++k)
				{
					const double S = First + k * Pitch + 0.5 * (Pitch - DoorW);
					Docks.Add(FVector2d(S - 0.2, S + DoorW + 0.2));
					Add(EPart::DockDoor, S, S + DoorW, 0.0, DoorH, 0.035, false, false, false);
					Add(EPart::DockFrame, S - 0.12, S, 0.0, DoorH + 0.12, 0.09, true, false, false);
					Add(EPart::DockFrame, S + DoorW, S + DoorW + 0.12, 0.0, DoorH + 0.12, 0.09, true, false, false);
					Add(EPart::DockFrame, S, S + DoorW, DoorH, DoorH + 0.12, 0.09, false, true, true);
				}
			}
			if (W.bDepth && !W.bShopFront)
			{
				// A metal building stands on frames about 25 ft (7.6 m) apart, which show as a trim line every third bay, over a
				// masonry base about 3 ft high that takes the knocks (sizes and that every one has them: estimates).
				auto Blocked = [&W, &Docks](double S0, double S1)
				{
					if (W.Door1 > 0.0 && S1 > W.Door0 - 0.15 && S0 < W.Door1 + 0.15) return true;
					return Docks.ContainsByPredicate([S0, S1](const FVector2d& D) { return S1 > D.X && S0 < D.Y; });
				};
				if (Docks.IsEmpty())
				{
					const bool bDoor = W.Door1 > 0.0;
					Add(EPart::Belt, 0.0, bDoor ? W.Door0 - 0.1 : W.LenM, 0.0, 0.9, 0.05, bDoor, true, false);
					if (bDoor) Add(EPart::Belt, W.Door1 + 0.1, W.LenM, 0.0, 0.9, 0.05, true, true, false);
				}
				const int32 Lines = FMath::Min(24, FMath::CeilToInt(0.5 * W.LenM / W.BayM));
				for (int32 k = -Lines; k <= Lines; ++k)
				{
					if (((k % 3) + 3) % 3 != 0) continue;
					const double S = (k - 0.5) * W.BayM + 0.5 * W.LenM;
					if (S < 0.8 || S > W.LenM - 0.8 || Blocked(S - 0.1, S + 0.1)) continue;
					Add(EPart::Pier, S - 0.1, S + 0.1, Docks.IsEmpty() ? 0.9 : 0.0, CapZ, 0.05, true, false, false);
				}
			}
			return;
		}

		// The base: a belt course where the ground storey ends, so the foot of the building reads as its own part.
		if (W.Rows >= 2)
		{
			// Over shop glass it stops short of the letters, which start 0.07 m or more above the floor.
			const bool bHeavy = bOld || W.bMasonry;
			Add(EPart::Belt, 0.0, W.LenM, W.StoreyM - (bHeavy ? 0.28 : 0.18), W.StoreyM + (bHeavy && !W.bShopFront ? 0.12 : 0.04), bHeavy ? 0.11 : 0.06, false, true, true);
		}

		// The shaft. One building draws one way of dividing it: piers, or level courses, or neither.
		const double Draw = Unit(W.Hash, 402);
		const double PierShare = bOld ? 0.45 : (W.Era == 1 ? 0.3 : 0.5);
		// Bands over and under every row of windows made whole streets striped: fewer walls have them with depth on (estimate).
		const double CourseShare = bOld ? 0.25 : (W.Era == 1 ? (W.bDepth ? 0.2 : 0.5) : (W.bDepth ? 0.1 : 0.2));
		const bool bPiers = W.LenM >= 9.0 && !W.bShopFront && Draw < PierShare;
		const bool bCourses = !bPiers && W.Rows >= 1 && Draw < PierShare + CourseShare;
		auto HitsDoor = [&W](double S0, double S1) { return W.Door1 > 0.0 && S1 > W.Door0 - 0.15 && S0 < W.Door1 + 0.15; };
		const int32 First = W.bShopFront ? 1 : 0;
		if (bPiers)
		{
			// Between the bays, every second or third one, clear of every pane.
			const int32 Every = W.LenM > 45.0 ? 3 : 2;
			const double Half = FMath::Min(0.2, 0.5 * (W.BayM - W.WindowM) - 0.12);
			const int32 Lines = FMath::CeilToInt(0.5 * W.LenM / W.BayM);
			for (int32 k = -Lines; k <= Lines; ++k)
			{
				if (((k % Every) + Every) % Every != 0) continue;
				const double S = (k - 0.5) * W.BayM + 0.5 * W.LenM;
				if (S < Half + 0.1 || S > W.LenM - Half - 0.1 || HitsDoor(S - Half, S + Half)) continue;
				Add(EPart::Pier, S - Half, S + Half, 0.0, CapZ, 0.08, true, false, false);
			}
		}
		if (bCourses)
		{
			// Sills joined into one band a floor (and over the windows too on mid-century blocks).
			for (int32 Row = First; Row < FMath::Min(W.Rows, 12); ++Row)
			{
				const double Z = Row * W.StoreyM;
				if (Row > 0 || W.Door1 <= 0.0) Add(EPart::Course, 0.0, W.LenM, Z + 0.95 - 0.11, Z + 0.95, 0.06, false, true, true);
				if (W.Era == 1) Add(EPart::Course, 0.0, W.LenM, Z + W.StoreyM - 0.68, Z + W.StoreyM - 0.58, 0.06, false, true, true);
			}
			return;
		}
		// Else each window has its own head and sill: the lowest three rows, where a driver sees them.
		const int32 Bays = FMath::Min(40, FMath::CeilToInt(0.5 * W.LenM / W.BayM) + 1);
		for (int32 Row = First; Row < FMath::Min(W.Rows, 3); ++Row)
		{
			for (int32 Bay = -Bays; Bay <= Bays; ++Bay)
			{
				if (!OsdsWindowRole::HasWindow(Bay, W.SeedBin, W.Share, false) || Row < W.HiddenRows(Bay)) continue;
				const double S0 = Bay * W.BayM - 0.5 * W.WindowM + 0.5 * W.LenM, S1 = S0 + W.WindowM;
				if (S0 < 0.12 || S1 > W.LenM - 0.12 || (Row == 0 && HitsDoor(S0, S1))) continue;
				const double Z0 = Row * W.StoreyM + 0.95, Z1 = (Row + 1) * W.StoreyM - 0.68;
				Add(EPart::Sill, S0 - 0.1, S1 + 0.1, Z0 - 0.08, Z0, 0.085, true, true, false);
				// A stone or cast head stands out on old fronts; elsewhere brick on end or a steel angle carries the wall, which the shader draws.
				if (W.bDepth ? bOld && W.bStreet : W.bMasonry || bOld || W.bStreet) Add(EPart::Head, S0 - 0.1, S1 + 0.1, Z1, Z1 + 0.16, 0.05, true, false, true);
			}
		}
	}
}
