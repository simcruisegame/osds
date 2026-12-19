// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsTileAudit.h"

#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadCheck.h"

namespace
{
	using ERule = EOsdsAuditRule;
	constexpr int32 NumRules = static_cast<int32>(ERule::Count);

	bool InTile(const FOsdsTileBuild& B, const FVector2d& P, double Inset)
	{
		return P.X >= Inset && P.Y >= Inset && P.X <= B.TileSizeM - Inset && P.Y <= B.TileSizeM - Inset;
	}

	/** Visit a ring's outline every metre, corners included (points inside the tile only: the ground beyond it is the neighbour's). */
	template <typename FVisit>
	void AlongRing(const FOsdsTileBuild& B, const TArray<FVector2d>& Ring, FVisit&& Visit)
	{
		for (int32 i = 0; i < Ring.Num(); ++i)
		{
			const FVector2d A = Ring[i], C = Ring[(i + 1) % Ring.Num()];
			const int32 N = FMath::Max(1, FMath::CeilToInt(FVector2d::Distance(A, C)));
			for (int32 k = 0; k < N; ++k)
			{
				const FVector2d P = FMath::Lerp(A, C, static_cast<double>(k) / N);
				if (InTile(B, P, 0.0)) Visit(P);
			}
		}
	}

	/** One building measured on the finished mesh and the ground. */
	struct FBuildingState
	{
		bool bValid = false;
		double FootM = 0.0;       // the lowest vertex
		double LowGroundM = 0.0;  // lowest and highest ground along the outline
		double HighGroundM = 0.0;
		double RoofGapM = 0.0;    // the roof's lowest edge over the lowest wall corner
		double RoofLowM = 0.0;
		double BuriedM = 0.0;     // ground over the floor beyond what a wall may carry
		bool bOnRoad = false;
	};

	int32 SurfaceKind(const FOsdsMeshData& M, int32 V) { return FMath::FloorToInt(M.UV1[V].X + 0.01); }

	bool IsWallKind(int32 K)
	{
		return K == static_cast<int32>(OsdsSurfaceKind::Wall) || K == static_cast<int32>(OsdsSurfaceKind::Storefront) || K == static_cast<int32>(OsdsSurfaceKind::WallFront)
			|| K == static_cast<int32>(OsdsSurfaceKind::DecoFront) || K == static_cast<int32>(OsdsSurfaceKind::DecoUpper);
	}

	FBuildingState Measure(const FOsdsTileBuild& B, const FOsdsBuildingSpan& S)
	{
		FBuildingState Out;
		const FOsdsMeshData& M = B.Layer(EOsdsTileLayer::Building);
		if (S.V1 <= S.V0 || S.V1 > M.Positions.Num() || S.Footprint < 0 || S.Footprint >= B.NumBuildingFootprints()) return Out;
		const TArray<FVector2d>& Ring = B.BuildingRing(S.Footprint);
		Out.FootM = TNumericLimits<double>::Max();
		for (int32 v = S.V0; v < S.V1; ++v) Out.FootM = FMath::Min(Out.FootM, M.Positions[v].Z * 0.01);
		Out.LowGroundM = TNumericLimits<double>::Max();
		Out.HighGroundM = -TNumericLimits<double>::Max();
		int32 Inside = 0;
		AlongRing(B, Ring, [&](const FVector2d& P)
		{
			const double G = B.TerrainHeightAt(P);
			Out.LowGroundM = FMath::Min(Out.LowGroundM, G);
			Out.HighGroundM = FMath::Max(Out.HighGroundM, G);
			FOsdsRoadHit Hit;
			if (!Out.bOnRoad && B.Roads.FindCarriageway(P, Hit, INDEX_NONE, -0.5, MIN_int32, G, 1.0, 1.0)
				&& (!B.Roads.Ribbons.IsValidIndex(Hit.Ribbon) || !B.Roads.Ribbons[Hit.Ribbon].bService)) Out.bOnRoad = true;
			++Inside;
		});
		if (Inside == 0) return Out;
		Out.bValid = true;
		Out.BuriedM = Out.HighGroundM - S.GroundM - FMath::Min(OsdsTileAudit::StoreyM, 0.5 * (S.TopM - S.GroundM));

		if (M.UV1.Num() == M.Positions.Num())
		{
			// The top of the wall at each corner of the outline (a gable's peak is not at a corner), and the roof's lowest edge.
			TArray<double, TInlineAllocator<32>> Top;
			Top.Init(-TNumericLimits<double>::Max(), Ring.Num());
			double RoofLow = TNumericLimits<double>::Max();
			for (int32 v = S.V0; v < S.V1; ++v)
			{
				const int32 K = SurfaceKind(M, v);
				const FVector& P = M.Positions[v];
				if (K == static_cast<int32>(OsdsSurfaceKind::Roof)) { RoofLow = FMath::Min(RoofLow, P.Z * 0.01); continue; }
				if (!IsWallKind(K)) continue;
				for (int32 i = 0; i < Ring.Num(); ++i)
				{
					if (FVector2d::DistSquared(Ring[i], FVector2d(P.X, P.Y) * 0.01) < 0.15 * 0.15) Top[i] = FMath::Max(Top[i], P.Z * 0.01);
				}
			}
			double Eave = TNumericLimits<double>::Max();
			for (const double T : Top) if (T > -1e8) Eave = FMath::Min(Eave, T);
			if (RoofLow < 1e8 && Eave < 1e8) { Out.RoofGapM = RoofLow - Eave; Out.RoofLowM = RoofLow; }
		}
		return Out;
	}

	/** Whether a foot at P on ZM stands in a carriageway at its own level (a race track is its own builder's). */
	bool InRoad(const FOsdsTileBuild& B, const FVector2d& P, double ZM, FOsdsRoadHit& Hit)
	{
		if (!InTile(B, P, 0.0) || !B.Roads.FindCarriageway(P, Hit, INDEX_NONE, -OsdsTileAudit::InsideM, MIN_int32, ZM, 1.0, 1.0)) return false;
		return !(B.Roads.Ribbons.IsValidIndex(Hit.Ribbon) && B.Roads.Ribbons[Hit.Ribbon].bTrack);
	}

	/** The nearest place beside the road where an object may stand; false: none within MaxMoveM. */
	bool FindPlace(const FOsdsTileBuild& B, const FVector2d& P, double ZM, const FOsdsRoadHit& Hit, FVector2d& Out)
	{
		FVector2d Away;
		double Lateral = Hit.Lateral;
		if (B.Roads.Ribbons.IsValidIndex(Hit.Ribbon))
		{
			const TArray<FOsdsRibbonStation>& St = B.Roads.Ribbons[Hit.Ribbon].St;
			if (!St.IsValidIndex(Hit.Station) || !St.IsValidIndex(Hit.Station + 1)) return false;
			Away = FMath::Lerp(St[Hit.Station].R, St[Hit.Station + 1].R, FMath::Clamp(Hit.T, 0.0, 1.0)).GetSafeNormal() * (Lateral < 0.0 ? -1.0 : 1.0);
		}
		else
		{
			const int32 Pad = -2 - Hit.Ribbon;
			if (!B.Roads.Pads.IsValidIndex(Pad)) return false;
			Away = (P - B.Roads.Pads[Pad].Centre).GetSafeNormal();
		}
		if (Away.IsNearlyZero()) return false;
		Lateral = FMath::Abs(Lateral);
		// Just past this road's edge on the nearer side, then 0.5 m steps on (another road's mouth may lie there), then the far side.
		const double First = Hit.HalfW + OsdsTileAudit::ClearM + 0.01;
		for (const double Sign : { 1.0, -1.0 })
		{
			for (double D = First - Sign * Lateral; D <= OsdsTileAudit::MaxMoveM; D += 0.5)
			{
				const FVector2d Q = P + Away * (Sign * D);
				FOsdsRoadHit Other;
				if (!InTile(B, Q, 1.2)) break;
				if (B.Roads.FindCarriageway(Q, Other, INDEX_NONE, OsdsTileAudit::ClearM, MIN_int32, ZM, 1.5, 1.5)) continue;
				if (B.IntersectsBuilding(Q, 0.2, ZM, ZM + 2.0)) continue;
				Out = Q;
				return true;
			}
		}
		return false;
	}

	/** The surface an object stands on at P: the ground, or the walk or verge built over it, within 1 m of NearZ. */
	double StandingHeight(const FOsdsTileBuild& B, const FVector2d& P, double NearZ)
	{
		double Best = B.TerrainHeightAt(P);
		for (const EOsdsTileLayer L : { EOsdsTileLayer::Concrete, EOsdsTileLayer::Asphalt })
		{
			const FOsdsMeshData& M = B.Layer(L);
			const FVector2d Q = P * 100.0;
			for (int32 i = 0; i + 2 < M.Indices.Num(); i += 3)
			{
				const FVector& A = M.Positions[M.Indices[i]];
				const FVector& C = M.Positions[M.Indices[i + 1]];
				const FVector& D = M.Positions[M.Indices[i + 2]];
				if (Q.X < FMath::Min3(A.X, C.X, D.X) || Q.X > FMath::Max3(A.X, C.X, D.X) || Q.Y < FMath::Min3(A.Y, C.Y, D.Y) || Q.Y > FMath::Max3(A.Y, C.Y, D.Y)) continue;
				const double Den = (C.Y - D.Y) * (A.X - D.X) + (D.X - C.X) * (A.Y - D.Y);
				if (FMath::Abs(Den) < 1e-6) continue;
				const double U = ((C.Y - D.Y) * (Q.X - D.X) + (D.X - C.X) * (Q.Y - D.Y)) / Den;
				const double V = ((D.Y - A.Y) * (Q.X - D.X) + (A.X - D.X) * (Q.Y - D.Y)) / Den;
				if (U < 0.0 || V < 0.0 || U + V > 1.0) continue;
				const double Z = (U * A.Z + V * C.Z + (1.0 - U - V) * D.Z) * 0.01;
				if (FMath::Abs(Z - NearZ) <= 1.0) Best = FMath::Max(Best, Z);
			}
		}
		return Best;
	}

	/** Take an object out of its layer: its triangles, its lamp and its record. Later records move up. */
	void RemoveObject(FOsdsTileBuild& B, int32 Index)
	{
		const FOsdsPlacedObject O = B.PlacedObjects[Index];
		const int32 Count = O.I1 - O.I0;
		B.Layer(O.Layer).Indices.RemoveAt(O.I0, Count);
		if (O.Lamp != INDEX_NONE) { B.LampPointsCm.RemoveAt(O.Lamp); --B.StreetLights; }
		if (O.Kind == EOsdsObjectKind::StopSign) --B.StopSigns;
		B.PlacedObjects.RemoveAt(Index);
		for (FOsdsPlacedObject& Other : B.PlacedObjects)
		{
			if (Other.Layer == O.Layer && Other.I0 >= O.I1) { Other.I0 -= Count; Other.I1 -= Count; }
			if (O.Lamp != INDEX_NONE && Other.Lamp > O.Lamp) --Other.Lamp;
		}
	}

	struct FCheck
	{
		int32 Count[NumRules] = {};
		int32 Checked[NumRules] = {};
		TArray<FBuildingState> Buildings; // one per span
		TArray<int32> Objects, Props, Palms; // indices in a road

		int32& operator[](ERule R) { return Count[static_cast<int32>(R)]; }
		int32 Fixable() const
		{
			return Count[static_cast<int32>(ERule::FloatingBuilding)] + Count[static_cast<int32>(ERule::BuriedBuilding)]
				+ Count[static_cast<int32>(ERule::RoofGap)] + Count[static_cast<int32>(ERule::ObjectInRoad)];
		}
	};

	bool Floats(const FBuildingState& S) { return S.bValid && S.FootM - S.LowGroundM > OsdsTileAudit::FootGapM; }
	bool Buried(const FBuildingState& S) { return S.bValid && S.BuriedM > 0.01; }
	bool RoofOff(const FBuildingState& S) { return S.bValid && S.RoofGapM > OsdsTileAudit::RoofGapM; }

	FCheck Check(const FOsdsTileBuild& B)
	{
		FCheck Out;
		if (B.TerrainN > 0)
		{
			Out.Buildings.Reserve(B.BuildingSpans.Num());
			for (const FOsdsBuildingSpan& Span : B.BuildingSpans)
			{
				const FBuildingState& S = Out.Buildings.Add_GetRef(Measure(B, Span));
				Out[ERule::FloatingBuilding] += Floats(S) ? 1 : 0;
				Out[ERule::BuriedBuilding] += Buried(S) ? 1 : 0;
				Out[ERule::RoofGap] += RoofOff(S) ? 1 : 0;
				Out[ERule::BuildingOnRoad] += S.bOnRoad ? 1 : 0;
			}
		}
		FOsdsRoadHit Hit;
		for (int32 i = 0; i < B.PlacedObjects.Num(); ++i)
		{
			if (InRoad(B, B.PlacedObjects[i].FootM, B.PlacedObjects[i].FootZM, Hit)) Out.Objects.Add(i);
		}
		for (int32 i = 0; i < B.PropInstances.Num(); ++i)
		{
			const FVector P = B.PropInstances[i].LocationCm * 0.01;
			if (InRoad(B, FVector2d(P.X, P.Y), P.Z, Hit)) Out.Props.Add(i);
		}
		for (int32 i = 0; i < B.PalmInstances.Num(); ++i)
		{
			const FVector P = B.PalmInstances[i].LocationCm * 0.01;
			if (InRoad(B, FVector2d(P.X, P.Y), P.Z, Hit)) Out.Palms.Add(i);
		}
		Out[ERule::ObjectInRoad] = Out.Objects.Num() + Out.Props.Num() + Out.Palms.Num();
		for (const ERule R : { ERule::FloatingBuilding, ERule::BuriedBuilding, ERule::RoofGap, ERule::BuildingOnRoad }) Out.Checked[static_cast<int32>(R)] = B.BuildingSpans.Num();
		Out.Checked[static_cast<int32>(ERule::ObjectInRoad)] = B.PlacedObjects.Num() + B.PropInstances.Num() + B.PalmInstances.Num();
		return Out;
	}

	void FixBuilding(FOsdsTileBuild& B, FOsdsBuildingSpan& Span, const FBuildingState& S)
	{
		FOsdsMeshData& M = B.Layer(EOsdsTileLayer::Building);
		const bool bUV = M.UV0.Num() == M.Positions.Num() && M.UV1.Num() == M.Positions.Num();
		const double OldFoot = S.FootM;
		const double NewFoot = Floats(S) ? S.LowGroundM - OsdsTileAudit::FootingM : OldFoot;
		const double Lift = Buried(S) ? S.BuriedM : 0.0;
		const double Drop = RoofOff(S) ? S.RoofGapM : 0.0;
		for (int32 v = Span.V0; v < Span.V1; ++v)
		{
			double Z = M.Positions[v].Z * 0.01;
			if (Z <= OldFoot + 0.01)
			{
				// The foot goes down to the ground; what is above it keeps its place (and the wall its window rows).
				Z = NewFoot + (Z - OldFoot);
				if (bUV && SurfaceKind(M, v) != static_cast<int32>(OsdsSurfaceKind::Roof)) M.UV0[v].Y += NewFoot - OldFoot - Lift;
			}
			else
			{
				// The roof, and what stands on it, down onto the walls; the whole building up out of a hillside.
				if (Drop > 0.0 && Z >= S.RoofLowM - 0.001) Z -= Drop;
				Z += Lift;
			}
			M.Positions[v].Z = Z * 100.0;
		}
		if (Lift > 0.0)
		{
			// The letters on its walls go up with it.
			const TArray<FVector2d>& Ring = B.BuildingRing(Span.Footprint);
			const FBox2d Box = FBox2d(Ring).ExpandBy(0.6);
			for (FOsdsSign& Sign : B.Signs)
			{
				const FVector2d P = FVector2d(Sign.LocationCm.X, Sign.LocationCm.Y) * 0.01;
				if (!Box.IsInside(P)) continue;
				for (int32 i = 0; i < Ring.Num(); ++i)
				{
					if (FVector2d::DistSquared(P, FMath::ClosestPointOnSegment2D(P, Ring[i], Ring[(i + 1) % Ring.Num()])) > 0.6 * 0.6) continue;
					Sign.LocationCm.Z += Lift * 100.0;
					break;
				}
			}
			Span.GroundM += Lift;
			Span.TopM += Lift;
		}
		double Low = TNumericLimits<double>::Max(), High = -TNumericLimits<double>::Max();
		for (int32 v = Span.V0; v < Span.V1; ++v)
		{
			Low = FMath::Min(Low, M.Positions[v].Z * 0.01);
			High = FMath::Max(High, M.Positions[v].Z * 0.01);
		}
		B.SetBuildingExtent(Span.Footprint, Low, High);
	}

	/** One round of fixes. Returns how many objects were taken out. */
	int32 Fix(FOsdsTileBuild& B, const FCheck& C)
	{
		for (int32 i = 0; i < C.Buildings.Num(); ++i)
		{
			const FBuildingState& S = C.Buildings[i];
			if (Floats(S) || Buried(S) || RoofOff(S)) FixBuilding(B, B.BuildingSpans[i], S);
		}

		int32 Moves = 0, Removed = 0;
		// Where an object at P on Z goes: true with its new place, false to take it out.
		auto Place = [&](const FVector2d& P, double ZM, FVector2d& OutP, double& OutZ)
		{
			FOsdsRoadHit Hit;
			if (Moves >= OsdsTileAudit::MaxMoves || !InRoad(B, P, ZM, Hit) || !FindPlace(B, P, ZM, Hit, OutP)) return false;
			++Moves;
			OutZ = StandingHeight(B, OutP, ZM);
			return true;
		};
		FVector2d P;
		double Z = 0.0;
		for (int32 k = C.Objects.Num() - 1; k >= 0; --k)
		{
			FOsdsPlacedObject& O = B.PlacedObjects[C.Objects[k]];
			if (!Place(O.FootM, O.FootZM, P, Z)) { RemoveObject(B, C.Objects[k]); ++Removed; continue; }
			const FVector Delta((P.X - O.FootM.X) * 100.0, (P.Y - O.FootM.Y) * 100.0, (Z - O.FootZM) * 100.0);
			FOsdsMeshData& M = B.Layer(O.Layer);
			for (int32 v = O.V0; v < O.V1; ++v) M.Positions[v] += Delta;
			if (B.LampPointsCm.IsValidIndex(O.Lamp)) B.LampPointsCm[O.Lamp] += Delta;
			O.FootM = P;
			O.FootZM = Z;
		}
		const TArray<FOsdsCarlaEntry>& Entries = OsdsCarlaCatalog::Entries();
		for (int32 k = C.Props.Num() - 1; k >= 0; --k)
		{
			FOsdsPropInstance& I = B.PropInstances[C.Props[k]];
			const FVector2d From(I.LocationCm.X * 0.01, I.LocationCm.Y * 0.01);
			// Grass and bushes in a road are simply not there; street furniture moves beside it.
			const bool bPlant = !Entries.IsValidIndex(I.Entry) || !Entries[I.Entry].bFurniture;
			if (bPlant || !Place(From, I.LocationCm.Z * 0.01, P, Z)) { B.PropInstances.RemoveAt(C.Props[k]); ++Removed; continue; }
			I.LocationCm += FVector((P.X - From.X) * 100.0, (P.Y - From.Y) * 100.0, Z * 100.0 - I.LocationCm.Z);
		}
		for (int32 k = C.Palms.Num() - 1; k >= 0; --k)
		{
			FOsdsPalmInstance& I = B.PalmInstances[C.Palms[k]];
			const FVector2d From(I.LocationCm.X * 0.01, I.LocationCm.Y * 0.01);
			if (!Place(From, I.LocationCm.Z * 0.01, P, Z)) { B.PalmInstances.RemoveAt(C.Palms[k]); --B.Palms; ++Removed; continue; }
			I.LocationCm = FVector(P.X * 100.0, P.Y * 100.0, Z * 100.0);
		}
		return Removed;
	}
}

namespace OsdsTileAudit
{
	bool FixesOn()
	{
		static const bool bOn = !FParse::Param(FCommandLine::Get(), TEXT("OsdsNoTileAudit")) && FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_NO_TILE_AUDIT")) != TEXT("1");
		return bOn;
	}

	const TCHAR* RuleName(EOsdsAuditRule Rule)
	{
		switch (Rule)
		{
		case ERule::FloatingBuilding: return TEXT("floating building");
		case ERule::BuriedBuilding: return TEXT("buried building");
		case ERule::RoofGap: return TEXT("roof off its walls");
		case ERule::ObjectInRoad: return TEXT("object in a road");
		case ERule::BuildingOnRoad: return TEXT("building on a road");
		case ERule::RoadStep: return TEXT("road step");
		case ERule::EdgeStep: return TEXT("road edge step");
		default: return TEXT("?");
		}
	}

	void Run(FOsdsTileBuild& B, bool bFix, bool bRoadSurface)
	{
		const double Started = FPlatformTime::Seconds();
		FOsdsTileAuditResult R;
		R.bRan = true;
		const int32 ObjectRule = static_cast<int32>(ERule::ObjectInRoad);
		FCheck C = Check(B);
		R.CheckMs = (FPlatformTime::Seconds() - Started) * 1000.0;
		for (int32 i = 0; i < NumRules; ++i) { R.Found[i] = C.Count[i]; R.Checked[i] = C.Checked[i]; }
		while (bFix && R.Passes < MaxRounds && C.Fixable() > 0)
		{
			R.Removed[ObjectRule] += Fix(B, C);
			++R.Passes;
			C = Check(B);
		}
		for (int32 i = 0; i < NumRules; ++i)
		{
			R.Left[i] = C.Count[i];
			R.Fixed[i] = FMath::Max(0, R.Found[i] - R.Removed[i] - R.Left[i]);
		}
		R.Ms = (FPlatformTime::Seconds() - Started) * 1000.0;
		R.bOverBudget = R.Ms > BudgetMs;
		if (bRoadSurface)
		{
			const int32 Steps = OsdsRoadCheck::FindSteps(B).Num(), Edges = OsdsRoadCheck::FindEdgeSteps(B).Num();
			R.Found[static_cast<int32>(ERule::RoadStep)] = R.Left[static_cast<int32>(ERule::RoadStep)] = Steps;
			R.Found[static_cast<int32>(ERule::EdgeStep)] = R.Left[static_cast<int32>(ERule::EdgeStep)] = Edges;
		}
		B.Audit = R;
		UE_LOG(LogTemp, Display, TEXT("OSDS tile %s: audit %.1f ms%s, %d rounds%s: %s"), *OsdsTileName(B.Tile), R.Ms, R.bOverBudget ? TEXT(" (OVER BUDGET)") : TEXT(""),
			R.Passes, bFix ? TEXT("") : TEXT(" (fixes off)"), *Describe(R));
	}

	FString Describe(const FOsdsTileAuditResult& R)
	{
		FString Text;
		for (int32 i = 0; i < NumRules; ++i)
		{
			if (R.Found[i] == 0 && R.Left[i] == 0) continue;
			Text += FString::Printf(TEXT("%s%s %d of %d (fixed %d, taken out %d, left %d)"), Text.IsEmpty() ? TEXT("") : TEXT("; "),
				RuleName(static_cast<ERule>(i)), R.Found[i], R.Checked[i], R.Fixed[i], R.Removed[i], R.Left[i]);
		}
		return Text.IsEmpty() ? FString(TEXT("no faults")) : Text;
	}
}
