// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsAssetDressing.h"

#include "OsdsTrackVenue.h"

#include "Knowledge/OsdsPlaceGraph.h"
#include "Knowledge/OsdsRoadsideData.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsGeo.h"
#include "World/OsdsPeople.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsStreetFurniture.h"
#include "World/OsdsStreetProps.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"
#include "World/OsdsTrackDetail.h"
#include "OsdsStreetFronts.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeExit.h"

namespace
{
	TAutoConsoleVariable<int32> CVarDressing(TEXT("osds.World.AssetDressing"), 1,
		TEXT("CARLA models placed by the asset knowledge map (data/knowledge/assets/carla.json) on tiles built after the change. 1: on; 0: off."));
	// Off in 4.4: the road work is guessed, not mapped, and the ROAD WORK sign has a blank face (its note in carla.json).
	TAutoConsoleVariable<int32> CVarWorkZones(TEXT("osds.World.AssetDressing.WorkZones"), 0,
		TEXT("Place experimental, inferred shoulder work zones. 0: off; 1: on."));
	TAutoConsoleVariable<float> CVarDressingScale(TEXT("osds.World.AssetDressingScale"), 1.0f,
		TEXT("Density of the asset map's dressing (0.25-2): a quality knob, 1 the map's own numbers."));

	TAutoConsoleVariable<int32> CVarStreets(TEXT("osds.World.AssetDressing.Streets"), 1,
		TEXT("Sidewalks dressed on the ground that is really open, from the kerb to the wall, with racks, post boxes and cabinets by rule where the map has none. 0: the drawn walk's width only, no such kinds. Tiles built after the change."));

	// On since 4.4. Their frame time is not measured yet: 0 is the way back if a downtown drive is slower.
	TAutoConsoleVariable<int32> CVarStreetTrees(TEXT("osds.World.StreetTrees"), 1,
		TEXT("Rows of street trees by rule on wide kerbed sidewalks, where the canopy map has no crown. 1 (default): on; 0: only the trees the canopy map has. Tiles built after the change."));

	/**
	 * Street trees by rule. The canopy map does not see the small trees between a kerb and a tower: beside Michigan Avenue in
	 * Chicago its cells over 3 m tall cover under 1 % of the walk, where the aerial photograph shows a row (2026-12-21). All estimates.
	 */
	constexpr double TreeSpacingM = 9.0, TreeSetbackM = 0.9, TreeWalkM = 2.5; // along the kerb, behind its face, the narrowest walk with a row
	constexpr double TreeCrownMinM = 2.5, TreeCrownMaxM = 5.0;                 // the crown takes the room the wall leaves
	constexpr double TreeGapShare = 0.15, TreeGapShareDry = 0.5;               // places in the row that stand empty; in a dry climate
	constexpr double TreeMedianM = 3.0;                                        // the narrowest raised median with a row
	constexpr double TreeClearOfCrossingM = 9.0;                               // the corner's sight lines
	constexpr int32 MaxStreetTreesPerTile = 120;                               // a bound on what a tile adds to draw

	using namespace OsdsRoadSection;

	uint32 Mix(uint32 A, uint32 B) { return MurmurFinalize32(A * 0x9E3779B9u + B + 0x7F4A7C15u); }
	double Unit(uint32 H) { return static_cast<double>(H & 0xFFFFFF) / static_cast<double>(0xFFFFFF); }

	/** Most models of one kind a tile draws (each model is one instanced component, so one more draw call per material). */
	constexpr int32 VariantsPerTile = 3;
	/** Most dressing pieces a tile adds (estimate: keeps the tile's instances near what the street furniture adds). */
	constexpr int32 MaxPiecesPerTile = 1800;
	/** A work zone per this many metres of major road, on average (estimate: one active zone per 5 miles of arterial). */
	constexpr double WorkZoneEveryM = 8000.0;
	/** Most fence segments a tile adds (estimate: about 1.5 km of fence; keeps a pasture tile's instances bounded). */
	constexpr int32 MaxFenceSegmentsPerTile = 300;
	/**
	 * Sidewalk furniture keeps this far from any other road's carriageway: corners, crossings and driveways stay clear
	 * (estimate; NACTO keeps the corner clear zone free of furniture, MUTCD 2009 section 4D.15 parking 20 ft from a crosswalk).
	 */
	constexpr double WalkClearOfCrossingM = 6.0;

	/** An alley or a driveway road is no crossing: its mouth and a step beside it (estimate). */
	constexpr double WalkClearOfAlleyM = 1.5;
	/** The way past the furniture that stays open: 1.2 m (4 ft), the pedestrian access route (PROWAG R302.3). */
	constexpr double AccessRouteM = 1.2;
	/** How far from the kerb face the open ground is looked for (NACTO's widest downtown walk is 20 ft, and a little more). */
	constexpr double WalkReachM = 8.0;
	/** Paving that ends this close to a wall reaches it: two pixels of the ground mask, 0.45 m each on a 460 m tile. */
	constexpr double WallGapM = 1.0;

	/**
	 * Kinds of the downtown sidewalk with no model of their own among the map's rows: drawn by OsdsStreetFurniture. By rule only
	 * where OpenStreetMap is silent about the kind on this tile. Densities and spacings are estimates (no survey was at hand).
	 * The setback is to the piece's middle: its near side stays 0.46 m (18 in) behind the kerb face (AASHTO Green Book, the
	 * lateral offset of anything beside a kerb).
	 */
	struct FBuiltKind
	{
		const TCHAR* Kind;
		const TCHAR* Places;
		double Per100m, SpacingM, SetbackM, LengthM, DepthM;
		bool bBehindWalk; // may stand just behind a walk too narrow for it (a cabinet on a suburban lawn's edge)
	};
	const FBuiltKind BuiltKinds[] = {
		{ TEXT("bicycle_parking"), TEXT("downtown main_street"), 0.6, 80.0, 0.80, 2.45, 0.64, false },
		{ TEXT("street_cabinet"), TEXT("downtown main_street strip suburb"), 0.35, 120.0, 0.75, 0.94, 0.54, true },
		{ TEXT("post_box"), TEXT("downtown main_street"), 0.15, 200.0, 0.72, 0.53, 0.48, false },
	};

	/** The mapped kind (FOsdsStreetPiece) a map row stands in for, or none. */
	FName MappedKindOf(const FString& Kind)
	{
		if (Kind == TEXT("sidewalk_bin")) return TEXT("waste_basket");
		if (Kind == TEXT("sidewalk_bench")) return TEXT("bench");
		if (Kind == TEXT("sidewalk_bollard")) return TEXT("bollard");
		return NAME_None;
	}

	/** A point of a ribbon at station S: centre, right normal, tangent, half width and the segment it lies on. */
	struct FAt
	{
		FVector2d C, R, T;
		double HalfW = 0.0;
		int32 K = 0;
		double Tt = 0.0;
	};

	bool StationAt(const FOsdsRibbon& Rb, double S, FAt& Out)
	{
		const int32 N = Rb.St.Num();
		if (N < 2 || S < Rb.St[0].S || S > Rb.St.Last().S) return false;
		int32 Lo = 0, Hi = N - 1;
		while (Hi - Lo > 1)
		{
			const int32 Mid = (Lo + Hi) / 2;
			(Rb.St[Mid].S <= S ? Lo : Hi) = Mid;
		}
		const FOsdsRibbonStation& A = Rb.St[Lo];
		const FOsdsRibbonStation& B = Rb.St[Lo + 1];
		const double Len = FMath::Max(B.S - A.S, 1e-6);
		Out.Tt = FMath::Clamp((S - A.S) / Len, 0.0, 1.0);
		Out.K = Lo;
		Out.C = FMath::Lerp(A.C, B.C, Out.Tt);
		Out.R = FMath::Lerp(A.R, B.R, Out.Tt).GetSafeNormal();
		Out.T = FMath::Lerp(A.T, B.T, Out.Tt).GetSafeNormal();
		Out.HalfW = FMath::Lerp(A.HalfW, B.HalfW, Out.Tt);
		return true;
	}

	/** Spatial hash of what already stands (pieces and the furniture), 4 m cells. */
	struct FTaken
	{
		TMultiMap<FIntPoint, TPair<FVector2d, double>> Cells;
		static FIntPoint Key(const FVector2d& P) { return FIntPoint(FMath::FloorToInt(P.X / 4.0), FMath::FloorToInt(P.Y / 4.0)); }
		void Add(const FVector2d& P, double R) { Cells.Add(Key(P), TPair<FVector2d, double>(P, R)); }
		bool Free(const FVector2d& P, double R) const
		{
			const FIntPoint K = Key(P);
			for (int32 dy = -2; dy <= 2; ++dy)
			for (int32 dx = -2; dx <= 2; ++dx)
			{
				TArray<TPair<FVector2d, double>, TInlineAllocator<8>> Near;
				Cells.MultiFind(FIntPoint(K.X + dx, K.Y + dy), Near);
				for (const TPair<FVector2d, double>& Q : Near) if (FVector2d::Distance(P, Q.Key) < R + Q.Value) return false;
			}
			return true;
		}
	};

	struct FBuilder
	{
		const OsdsTileDetail::FContext& X;
		/** What stands, without the outlines left out (#271): those are open ground. */
		const OsdsTileDetail::FStandingWalls Walls;
		FString Band;
		FString Season;
		FOsdsFactSet Facts;
		double Scale = 1.0;
		uint32 TileSeed = 0;
		FTaken Taken;
		/** What World Sense guessed: everything makes way for it but a mapped fence or wall, which was there first. */
		FTaken Guessed;
		bool bMappedLines = false;
		bool Open(const FVector2d& P, double R) const { return Taken.Free(P, R) && (bMappedLines || Guessed.Free(P, R)); }
		/** Per kind: the models this tile draws (at most VariantsPerTile, picked by the tile's seed). */
		TMap<FString, TArray<int32>> Variants;
		/** Last group of each kind per ribbon side: the spacing rule. */
		TMap<FString, FVector2d> LastOfKind;
		OsdsAssetDressing::FCounts Counts;
		TSet<int32> Used;
		/** The place graph calls this tile a dense core (a mapped downtown). */
		bool bDenseCore = false;

		/** Shops, restaurants and hotels of the tile, tile m. */
		TArray<FVector2d> Trade;

		explicit FBuilder(const OsdsTileDetail::FContext& InX) : X(InX), Walls(InX) {}

		bool Room() const { return X.B.PropInstances.Num() < 60000 && Counts.Pieces < MaxPiecesPerTile; }

		const TArray<int32>& PoolOf(const FString& Kind, const TArray<int32>& Candidates)
		{
			if (const TArray<int32>* Have = Variants.Find(Kind)) return *Have;
			TArray<int32> All;
			for (const int32 I : Candidates)
			{
				const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[I];
				if (E.Kind != Kind) continue;
				// A model of ours draws with the prop material: only once it is loaded and sound (OsdsStreetProps::Warm).
				if (E.bFurniture && (OsdsStreetProps::EntryFor(Kind, 0u) == INDEX_NONE || !OsdsStreetProps::Problem(I).IsEmpty())) continue;
				All.Add(I);
			}
			// Shuffle by the tile's seed, keep a few: variety across the country, a bounded cost per tile.
			for (int32 i = All.Num() - 1; i > 0; --i) All.Swap(i, Mix(TileSeed, GetTypeHash(Kind) + i) % (i + 1));
			if (All.Num() > VariantsPerTile) All.SetNum(VariantsPerTile);
			return Variants.Add(Kind, MoveTemp(All));
		}

		/** TileEdgeM: how far from the tile's edge, where that is not R (below 0: R). */
		bool Clear(const FVector2d& P, double R, double TileEdgeM = -1.0) const
		{
			const double In = TileEdgeM >= 0.0 ? TileEdgeM : R;
			if (P.X < In || P.Y < In || P.X > X.Side - In || P.Y > X.Side - In) return false;
			if (!X.B.Roads.CanStandAt(P, FMath::Max(R, 0.3))) return false; // 1.2 m from the tile's edge too
			const double TrackClearM = OsdsTrackVenue::SolidClearM + R;
			if (X.B.Venue.IsValid() && OsdsTrackVenue::RacingEdgeM(X.B.Roads, P, TrackClearM + 1.0) < TrackClearM) return false;
			FOsdsRoadHit Hit;
			if (X.B.Roads.FindCarriageway(P, Hit, INDEX_NONE, R + 0.3)) return false; // never in the roadway
			if (X.IsWater && X.IsWater(P)) return false;
			if (Walls.Contains(P)) return false;
			for (int32 k = 0; k < 4; ++k)
			{
				const double A = UE_DOUBLE_HALF_PI * k;
				if (Walls.Contains(P + FVector2d(FMath::Cos(A), FMath::Sin(A)) * R)) return false;
			}
			return Open(P, R);
		}

		void Stand(int32 Entry, const FVector2d& P, double Z, double YawDeg, double Scale01)
		{
			const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[Entry];
			FOsdsPropInstance I;
			I.Entry = Entry;
			I.LocationCm = FVector(P.X * 100.0, P.Y * 100.0, (Z + E.ZOffsetM) * 100.0 - 2.0);
			I.YawDeg = static_cast<float>(YawDeg + E.YawDeg);
			I.Scale = static_cast<float>(FMath::Lerp(E.MinScale, E.MaxScale, Scale01));
			X.B.PropInstances.Add(I);
			Taken.Add(P, E.RadiusM);
			Used.Add(Entry);
			++Counts.Pieces;
			Counts.ByWhere.FindOrAdd(E.Where)++;
			Counts.ByKind.FindOrAdd(E.Kind)++;
		}

		double Yaw(const FOsdsCarlaEntry& E, const FVector2d& ToRoad, const FVector2d& Along, uint32 H) const
		{
			FVector2d F = ToRoad;
			if (E.Facing == TEXT("along")) F = Along;
			else if (E.Facing == TEXT("away")) F = -ToRoad;
			double Deg = FMath::RadiansToDegrees(FMath::Atan2(F.Y, F.X));
			if (E.Facing == TEXT("random") || E.Facing.IsEmpty()) Deg = 360.0 * Unit(Mix(H, 77u));
			return Deg + E.YawJitterDeg * (2.0 * Unit(Mix(H, 78u)) - 1.0);
		}

		/** Clear for a piece LengthM along the street and DepthM across it: a bench is no circle. */
		bool ClearOnWalk(const FVector2d& P, const FVector2d& Along, double LengthM, double DepthM) const
		{
			const FVector2d Out(-Along.Y, Along.X);
			const double Half = 0.5 * LengthM, HalfDepth = 0.5 * DepthM;
			const double Edge = FMath::Max(Half, HalfDepth);
			if (P.X < Edge || P.Y < Edge || P.X > X.Side - Edge || P.Y > X.Side - Edge) return false;
			if (X.IsWater && X.IsWater(P)) return false;
			const double TrackClearM = OsdsTrackVenue::SolidClearM + Edge;
			if (X.B.Venue.IsValid() && OsdsTrackVenue::RacingEdgeM(X.B.Roads, P, TrackClearM + 1.0) < TrackClearM) return false;
			for (const FVector2d& Q : { P, P + Along * Half, P - Along * Half, P + Out * HalfDepth, P - Out * HalfDepth })
			{
				if (!X.B.Roads.CanStandAt(Q, 0.3) || Walls.Contains(Q)) return false;
			}
			return Open(P, Half);
		}

		/** Paved ground, as the tile draws it (the ground mask: mapped plazas and what PaveStreetFronts paves to the shops). bLots: a car park counts too. */
		bool IsPaved(const FVector2d& P, bool bLots = false) const
		{
			constexpr int32 Size = OsdsGroundMask::Size;
			if (X.B.Mask.Num() != Size * Size) return X.IsPavedPath && X.IsPavedPath(P);
			const int32 U = FMath::Clamp(FMath::FloorToInt(P.X / X.Side * Size), 0, Size - 1);
			const int32 V = FMath::Clamp(FMath::FloorToInt(P.Y / X.Side * Size), 0, Size - 1);
			const FColor& C = X.B.Mask[V * Size + U];
			return C.B > 200 && (bLots || C.G < 128); // green too: a car park (OsdsGroundLots)
		}

		/**
		 * The open ground beside a kerb, from its face out to a wall, another road or the end of the paving (m). The drawn walk is
		 * no measure of it: a kerb that reaches the tile's edge is drawn 1.8 m wide so two tiles meet (OsdsRoadNetwork), and a
		 * straight avenue reaches both edges, so the downtown walks were all "too narrow" for a bin.
		 * bOutWall: a building's wall ended it, not the reach, the paving, another road or the tile's edge.
		 */
		double OpenWidthM(int32 Ribbon, const FAt& At, double Sgn, double WalkM, double ReachM = WalkReachM, bool* bOutWall = nullptr) const
		{
			if (bOutWall) *bOutWall = false;
			const double Drawn = CurbTopM + WalkM, Face = At.HalfW + GutterM + CurbBatterM;
			double Open = 0.0;
			for (double L = 0.5; L <= FMath::Max(ReachM, Drawn); L += 0.25)
			{
				const FVector2d P = At.C + At.R * (Sgn * (Face + L));
				if (P.X < 0.0 || P.Y < 0.0 || P.X > X.Side || P.Y > X.Side) break;
				const bool bPaved = L <= Drawn || IsPaved(P);
				if (Walls.Contains(P) || (!bPaved && bOutWall && Walls.Contains(P + At.R * (Sgn * WallGapM))))
				{
					if (bOutWall) *bOutWall = true;
					break;
				}
				if (!bPaved) break;
				FOsdsRoadHit Hit;
				if (X.B.Roads.FindCarriageway(P, Hit, Ribbon, 0.3)) break;
				Open = L;
			}
			return Open;
		}

		/** The place type of a kerbed side, its shops counted from the tile's named places where no roadside file has them. */
		FString StreetPlace(const FOsdsRibbon& Rb, const FOsdsCellContext& Cell, int32 Side, float WalkM, const FVector2d& C, const FVector2d& Out) const
		{
			const FString Place = OsdsAssetDressing::PlaceType(Rb, &Cell, Side, true, WalkM, bDenseCore);
			if (Place != TEXT("suburb")) return Place;
			int32 Shops = 0; // two on this side within 45 m make a shopping street (estimate; OsdsCellContext reads 45 m too)
			for (const FVector2d& P : Trade) Shops += FVector2d::DistSquared(P, C) < 45.0 * 45.0 && FVector2d::DotProduct(P - C, Out) > 0.0;
			return Shops >= 2 ? (Rb.bMajor ? TEXT("downtown") : TEXT("main_street")) : Place;
		}

		/** One kind to stand on a walk: a row of the asset map, or a built kind. */
		struct FWalkRule
		{
			FString Kind;
			FName MapKind;
			bool bFrontage = false;
			bool bLawn = false; // behind the walk, on the open ground ("behind_walk")
			double NearTradeM = 0.0;
			const TArray<int32>* Candidates = nullptr;
			const FBuiltKind* Built = nullptr;
			double Per100m = 0.0, SpacingM = 0.0, SetbackM = 0.0, SpanM = 0.0, LengthM = 1.0, DepthM = 1.0;
			double SpreadM = 0.0; // how far a group's pieces stray across the walk (Group),
			double AlongM = 0.0;  // and along it
		};

		/** Whether a mapped piece of the kind stands within WithinM of P. */
		bool MappedNear(FName Kind, const FVector2d& P, double WithinM) const
		{
			if (Kind.IsNone()) return false;
			for (const FOsdsStreetPiece& Q : X.B.StreetPieces) if (Q.bMapped && Q.Kind == Kind && FVector2d::DistSquared(Q.P, P) < WithinM * WithinM) return true;
			return false;
		}

		/** On a home's driveway, or within RadiusM of it. */
		bool OnDrive(const FVector2d& P, double RadiusM) const
		{
			return X.B.Drives.ContainsByPredicate([&](const FOsdsOpenOutline& D) { return D.DistanceM(P) <= RadiusM; });
		}

		/**
		 * A piece for open ground (behind a walk, on a verge) would stand on a drive, a path, a plaza or a car park: at its middle, at
		 * either end or on the side away from the road. Not asked towards the road: its setback keeps it off the walk there.
		 */
		bool OnPaving(const FVector2d& P, const FVector2d& ToRoad, const FVector2d& Along, double LengthM, double DepthM) const
		{
			const double Half = 0.5 * LengthM;
			for (const FVector2d& Q : { P, P + Along * Half, P - Along * Half, P - ToRoad * (0.5 * DepthM) }) if (IsPaved(Q, true)) return true;
			return OnDrive(P, FMath::Max(Half, 0.5 * DepthM) + 0.3);
		}

		/** One group of a rule at a random spot of the cell: null when it stood, else why not. */
		const TCHAR* TryOnWalk(const FWalkRule& Rule, const FOsdsCellContext& Cell, int32 Side, uint32 H)
		{
			const FOsdsRoadNetwork& Roads = X.B.Roads;
			const FOsdsRibbon& Rb = Roads.Ribbons[Cell.Ribbon];
			const FOsdsRibbonSide& RS = Rb.Sides[Side];
			FAt At;
			if (!StationAt(Rb, FMath::Lerp(Cell.S0, Cell.S1, Unit(Mix(H, 1u))), At)) return TEXT("blocked");
			if (!RS.Edge.IsValidIndex(At.K + 1) || RS.Edge[At.K] != EOsdsRoadEdge::Kerb || RS.Edge[At.K + 1] != EOsdsRoadEdge::Kerb) return TEXT("blocked");
			if (Rb.St[At.K].bBridge || Rb.St[At.K + 1].bBridge) return TEXT("blocked");
			// Where another road or a drive cuts the kerb, people cross.
			if (RS.Cut.IsValidIndex(At.K + 1) && (RS.Cut[At.K] || RS.Cut[At.K + 1])) return TEXT("crossing");
			const double Sgn = Side == 1 ? 1.0 : -1.0;
			const double WalkM = RS.SidewalkM[At.K], Face = At.HalfW + GutterM + CurbBatterM;
			// Against the shops needs a shop: a walk wider than the reach left a planter out in the middle of it, 2 m clear of the wall.
			bool bWall = false;
			const double Open = Rule.bFrontage ? OpenWidthM(Cell.Ribbon, At, Sgn, WalkM, FOsdsStreetFronts::ReachM, &bWall) : OpenWidthM(Cell.Ribbon, At, Sgn, WalkM);
			if (Rule.bFrontage && !bWall) return TEXT("no wall");
			double L = Rule.bFrontage ? Open - Rule.SetbackM - 0.5 * Rule.DepthM : Rule.SetbackM + Rule.SpanM * Unit(Mix(H, 2u));
			const bool bFits = Rule.bFrontage ? L - 0.5 * Rule.DepthM - Rule.SpreadM >= AccessRouteM : L + 0.5 * Rule.DepthM + Rule.SpreadM + AccessRouteM <= Open;
			if (Rule.bLawn) L = Open + Rule.SetbackM + 0.5 * Rule.DepthM + Rule.SpanM * Unit(Mix(H, 2u));
			else if (!bFits)
			{
				if (!Rule.Built || !Rule.Built->bBehindWalk) return TEXT("narrow");
				L = Open + 0.3 + 0.5 * Rule.DepthM;
			}
			const FVector2d ToRoad = -At.R * Sgn, Along(-ToRoad.Y, ToRoad.X);
			const FVector2d P = At.C - ToRoad * (Face + L);
			// Behind the walk is grass or soil: a drive, a plaza or a car park there stays open (Group asks again for each piece).
			if (Rule.bLawn && OnPaving(P, ToRoad, Along, Rule.LengthM, Rule.DepthM)) return TEXT("paved behind the walk");
			if (Rule.NearTradeM > 0.0 && !Trade.ContainsByPredicate([&](const FVector2d& Q) { return FVector2d::DistSquared(P, Q) < FMath::Square(Rule.NearTradeM); })) return TEXT("no shop near");
			FOsdsRoadHit Cross;
			constexpr int32 StreetRank = 2; // FOsdsRoadNetwork::ClassRank: 1 is a service road, an alley, a driveway
			if (Roads.FindCarriageway(P, Cross, Cell.Ribbon, WalkClearOfCrossingM + Rule.AlongM, StreetRank) || Roads.FindCarriageway(P, Cross, Cell.Ribbon, WalkClearOfAlleyM + Rule.AlongM)) return TEXT("crossing");
			if (MappedNear(Rule.MapKind, P, Rule.SpacingM)) return TEXT("near a mapped one");
			const FString Key = FString::Printf(TEXT("%s/%d/%d"), *Rule.Kind, Cell.Ribbon, Side);
			if (const FVector2d* Last = LastOfKind.Find(Key); Last && Rule.SpacingM > 0.0 && FVector2d::Distance(*Last, P) < Rule.SpacingM) return TEXT("near its own kind");
			if (Rule.bFrontage)
			{
				// Never in front of a door: its width and a step either side (estimate).
				for (const FVector2d& Door : X.B.DoorsM) if (FVector2d::Distance(Door, P) < 0.5 * Rule.LengthM + Rule.AlongM + 1.2) return TEXT("door");
			}
			const FOsdsRibbonStation& A = Rb.St[At.K];
			const FOsdsRibbonStation& B = Rb.St[At.K + 1];
			const double Edge = FMath::Lerp(A.Height(At.HalfW * Sgn), B.Height(At.HalfW * Sgn), At.Tt);
			const double ZNear = Edge - GutterDropM + CurbFaceM + SidewalkSlope * L;
			if (Rule.Built)
			{
				if (!ClearOnWalk(P, Along, Rule.LengthM, Rule.DepthM)) return TEXT("blocked");
				const double Z = X.B.StandingHeightAt(P, ZNear);
				if (FMath::Abs(Z - ZNear) > 0.6 || !OsdsStreetFurniture::StandByRule(X, Facts, Rule.MapKind, P, ToRoad, Z, H)) return TEXT("blocked");
				Taken.Add(P, 0.5 * Rule.LengthM);
				++Counts.Pieces;
				++Counts.Groups;
				Counts.ByWhere.FindOrAdd(TEXT("sidewalk"))++;
				Counts.ByKind.FindOrAdd(Rule.Kind)++;
				++Counts.Upright;
			}
			else
			{
				const int32 Stood = Group(PoolOf(Rule.Kind, *Rule.Candidates), P, ToRoad, Along, ZNear, true, H, Rule.DepthM);
				if (Stood == 0) return TEXT("blocked");
				if (Rule.Kind != TEXT("litter") && Rule.Kind != TEXT("kerb_bags")) Counts.Upright += Stood;
			}
			LastOfKind.Add(Key, P);
			return nullptr;
		}

		/** The sidewalks and frontages of every kerbed street, on the ground that is really open (osds.World.AssetDressing.Streets). */
		void Walks()
		{
			if (!X.Cells) return;
			const double Started = FPlatformTime::Seconds();
			for (const FOsdsCellContext& Cell : X.Cells->Cells)
			{
				if (!X.B.Roads.Ribbons.IsValidIndex(Cell.Ribbon)) continue;
				const FOsdsRibbon& Rb = X.B.Roads.Ribbons[Cell.Ribbon];
				const double Len = Cell.S1 - Cell.S0;
				FAt Mid;
				if (Rb.bService || Rb.bTrack || Rb.bPit || Len < 2.0 || !StationAt(Rb, 0.5 * (Cell.S0 + Cell.S1), Mid)) continue;
				for (int32 Side = 0; Side < 2; ++Side)
				{
					const FOsdsRibbonSide& RS = Rb.Sides[Side];
					if (!RS.Edge.IsValidIndex(Mid.K) || RS.Edge[Mid.K] != EOsdsRoadEdge::Kerb || !RS.SidewalkM.IsValidIndex(Mid.K)) continue;
					const FName Use = Cell.Sides[Side].LandUse;
					if (Use == TEXT("water") || Use == TEXT("beach")) continue;
					const double Sgn = Side == 1 ? 1.0 : -1.0;
					const float WalkM = RS.SidewalkM[Mid.K];
					const FString Place = StreetPlace(Rb, Cell, Side, WalkM, Mid.C, Mid.R * Sgn);
					Counts.WalkWidths.Add(OpenWidthM(Cell.Ribbon, Mid, Sgn, WalkM));
					const TArray<int32> Kerbside = OsdsCarlaCatalog::FindWhere(TEXT("sidewalk"), Place, Band);
					const TArray<int32> Frontage = OsdsCarlaCatalog::FindWhere(TEXT("frontage"), Place, Band);
					const TArray<int32> Lawn = OsdsCarlaCatalog::FindWhere(TEXT("behind_walk"), Place, Band);
					TArray<FWalkRule> Rules;
					for (const TArray<int32>* Pool : { &Kerbside, &Frontage, &Lawn })
					{
						TMap<FString, int32> ByKind;
						Kinds(*Pool, ByKind);
						for (const TPair<FString, int32>& KV : ByKind)
						{
							const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[KV.Value];
							FWalkRule& R = Rules.AddDefaulted_GetRef();
							R.Kind = KV.Key; R.MapKind = MappedKindOf(KV.Key); R.bFrontage = Pool == &Frontage; R.Candidates = Pool;
							R.Per100m = E.Per100m * OsdsAssetDressing::FactFactor(E, Facts); R.SpacingM = E.SpacingM; R.SetbackM = E.SetbackM; R.SpanM = E.SetbackSpanM;
							R.LengthM = 2.0 * E.RadiusM; R.DepthM = E.DepthM > 0.0 ? E.DepthM : R.LengthM;
							R.SpreadM = E.ClusterMax > 1 && E.Facing == TEXT("random") ? 0.35 * E.ClusterRM : 0.0;
							R.AlongM = E.ClusterMax > 1 ? E.ClusterRM : 0.0;
							R.bLawn = Pool == &Lawn;
							R.NearTradeM = E.NearTradeM;
							// A row reaches half its length beyond its middle piece either way.
							if (E.RowGapM >= 0.0) R.AlongM = 0.5 * (E.ClusterMax - 1) * (2.0 * E.RadiusM + E.RowGapM);
						}
					}
					for (const FBuiltKind& K : BuiltKinds)
					{
						// The map knows this tile's racks, boxes or cabinets: then it is not for a rule to add more.
						const FName MapKind(K.Kind);
						TArray<FString> In;
						FString(K.Places).ParseIntoArray(In, TEXT(" "));
						if (!In.Contains(Place) || MappedNear(MapKind, FVector2d(0.5 * X.Side), 2.0 * X.Side)) continue;
						FWalkRule& R = Rules.AddDefaulted_GetRef();
						R.Kind = K.Kind; R.MapKind = MapKind; R.Built = &K;
						R.Per100m = K.Per100m; R.SpacingM = K.SpacingM; R.SetbackM = K.SetbackM; R.LengthM = K.LengthM; R.DepthM = K.DepthM;
					}
					for (const FWalkRule& Rule : Rules)
					{
						const uint32 H0 = Mix(Cell.Seed + static_cast<uint32>(Side) * 7919u, GetTypeHash(Rule.Kind));
						const double Want = Rule.Per100m * Len / 100.0 * Scale;
						int32 N = FMath::FloorToInt(Want);
						if (Unit(Mix(H0, 1u)) < Want - N) ++N;
						for (int32 g = 0; g < N && Room(); ++g)
						{
							// A spot that will not do is no reason to go without: three tries in the cell.
							const TCHAR* Why = TEXT("");
							for (int32 Try = 0; Why && Try < 3; ++Try) Why = TryOnWalk(Rule, Cell, Side, Mix(H0, 10u + g + 1000u * Try));
							if (Why) Counts.Refused.FindOrAdd(Why)++;
						}
					}
				}
			}
			Counts.WalkWidths.Sort();
			Counts.WalksMs = (FPlatformTime::Seconds() - Started) * 1000.0;
		}

		/** One tree down the middle of a planted median (OsdsMedians), from the side of the ribbon with the lower number only. */
		bool TryMedianTree(int32 Ribbon, int32 Side, double S, uint32 H)
		{
			const FOsdsRibbon& Rb = X.B.Roads.Ribbons[Ribbon];
			const FOsdsRibbonSide& RS = Rb.Sides[Side];
			FAt At, End;
			if (!StationAt(Rb, S, At)) return false;
			const double Gap = FMath::Min(RS.MedianAt(At.K), RS.MedianAt(At.K + 1));
			if (Gap < TreeMedianM || Ribbon > RS.MedianRibbon[At.K]) return false;
			if (RS.MedianBed.IsValidIndex(At.K) && RS.MedianBed[At.K] <= 0.f) return false; // paved: no bed for a tree
			// Where the median ends, at a crossing or a turn bay, the view stays open.
			for (const double Way : { -TreeClearOfCrossingM, TreeClearOfCrossingM }) if (!StationAt(Rb, S + Way, End) || RS.MedianAt(End.K) <= 0.0) return false;
			const FVector2d P = At.C + At.R * ((Side == 1 ? 1.0 : -1.0) * (At.HalfW + 0.5 * Gap));
			if (!X.B.Roads.CanStandAt(P, 1.0) || !Open(P, 1.0)) return false;
			X.B.StreetTrees.Add({ P, FMath::Lerp(6.0, 9.0, Unit(Mix(H, 3u))), FMath::Min(FMath::Lerp(4.0, TreeCrownMaxM, Unit(Mix(H, 2u))), Gap + 1.0) });
			Taken.Add(P, 1.0);
			return true;
		}

		/** One street tree at station S of a kerbed side; false where it may not stand. */
		bool TryTree(int32 Ribbon, int32 Side, double S, uint32 H)
		{
			const FOsdsRoadNetwork& Roads = X.B.Roads;
			const FOsdsRibbon& Rb = Roads.Ribbons[Ribbon];
			const FOsdsRibbonSide& RS = Rb.Sides[Side];
			FAt At;
			if (!StationAt(Rb, S, At)) return false;
			if (!RS.Edge.IsValidIndex(At.K + 1) || !RS.SidewalkM.IsValidIndex(At.K) || RS.Edge[At.K] != EOsdsRoadEdge::Kerb || RS.Edge[At.K + 1] != EOsdsRoadEdge::Kerb) return false;
			if (Rb.St[At.K].bBridge || Rb.St[At.K + 1].bBridge) return false;
			if (RS.Cut.IsValidIndex(At.K + 1) && (RS.Cut[At.K] || RS.Cut[At.K + 1])) return false;
			if (const FOsdsCellContext* Cell = X.Cells ? X.Cells->At(Ribbon, S) : nullptr)
			{
				const FName Use = Cell->Sides[Side].LandUse;
				if (Use == TEXT("water") || Use == TEXT("beach")) return false;
			}
			const double Sgn = Side == 1 ? 1.0 : -1.0;
			if (OpenWidthM(Ribbon, At, Sgn, RS.SidewalkM[At.K]) < TreeWalkM) return false;
			const FVector2d Out = At.R * Sgn, P = At.C + Out * (At.HalfW + GutterM + CurbBatterM + TreeSetbackM);
			FOsdsRoadHit Cross;
			constexpr int32 StreetRank = 2; // as TryOnWalk
			if (Roads.FindCarriageway(P, Cross, Ribbon, TreeClearOfCrossingM, StreetRank) || Roads.FindCarriageway(P, Cross, Ribbon, 2.0 * WalkClearOfAlleyM)) return false;
			if (!ClearOnWalk(P, At.T, 1.6, 0.6)) return false;
			const FOsdsRibbonStation& A = Rb.St[At.K];
			const FOsdsRibbonStation& B = Rb.St[At.K + 1];
			const double ZNear = FMath::Lerp(A.Height(At.HalfW * Sgn), B.Height(At.HalfW * Sgn), At.Tt) - GutterDropM + CurbFaceM + SidewalkSlope * TreeSetbackM;
			if (FMath::Abs(X.B.StandingHeightAt(P, ZNear) - ZNear) > 0.3) return false;
			// The leaves reach 0.65 of the crown's width from the trunk (AOsdsTrees::PlantTile); 0.3 m stays clear of the wall.
			constexpr double LeafReach = 0.65, WallClearM = 0.3;
			// Every way round, not only straight ahead: before the gap between two buildings the leaves met the side walls.
			auto Meets = [&](double R)
			{
				for (int32 a = 0; a < 16; ++a)
				{
					const double Turn = UE_DOUBLE_TWO_PI * a / 16.0;
					if (Walls.Contains(P + FVector2d(FMath::Cos(Turn), FMath::Sin(Turn)) * R)) return true;
				}
				return false;
			};
			double Room = 0.0;
			while (Room < LeafReach * TreeCrownMaxM + WallClearM && !Meets(Room + 0.25)) Room += 0.25;
			const double CrownM = FMath::Min(FMath::Lerp(4.0, TreeCrownMaxM, Unit(Mix(H, 2u))), (Room - WallClearM) / LeafReach);
			if (CrownM < TreeCrownMinM) return false;
			X.B.StreetTrees.Add({ P, FMath::Min(FMath::Lerp(6.0, 9.0, Unit(Mix(H, 3u))), 2.0 * CrownM), CrownM });
			Taken.Add(P, 1.0);
			return true;
		}

		/** Rows of trees behind the kerbs, the biggest streets first. */
		void StreetTrees()
		{
			const TArray<FOsdsRibbon>& Ribbons = X.B.Roads.Ribbons;
			TArray<int32> Order;
			for (int32 r = 0; r < Ribbons.Num(); ++r)
			{
				const FOsdsRibbon& Rb = Ribbons[r];
				if (Rb.St.Num() < 2 || Rb.bService || Rb.bTrack || Rb.bPit || Rb.bUnpaved || Rb.Class.StartsWith(TEXT("motorway")) || Rb.Class.StartsWith(TEXT("trunk"))) continue;
				Order.Add(r);
			}
			Order.StableSort([&Ribbons](int32 A, int32 B) { return Ribbons[A].Rank > Ribbons[B].Rank; });
			const uint8 Koppen = X.Cells ? X.Cells->Koppen : 0;
			const double Gap = Koppen >= 4 && Koppen <= 7 ? TreeGapShareDry : TreeGapShare; // Koppen's B classes: desert and steppe
			for (const int32 r : Order)
			for (int32 Side = 0; Side < 2; ++Side)
			{
				int32 k = 0;
				for (double S = Ribbons[r].St[0].S + 0.5 * TreeSpacingM; S < Ribbons[r].St.Last().S; S += TreeSpacingM, ++k)
				{
					if (X.B.StreetTrees.Num() >= MaxStreetTreesPerTile) return;
					const uint32 H = Mix(Mix(TileSeed + static_cast<uint32>(r) * 2u + static_cast<uint32>(Side), 9176u), static_cast<uint32>(k));
					if (Unit(Mix(H, 1u)) < Gap) continue;
					// A lamp or a bin in the way moves the tree along the row a little.
					for (const double Shift : { 0.0, 1.8, -1.8 }) if (TryTree(r, Side, S + Shift, H) || TryMedianTree(r, Side, S + Shift, H)) break;
				}
			}
		}

		/** A person's place at station S, L metres behind the kerb's face: on the walk, on the ground, clear of all that stands by RadiusM. */
		bool PersonAt(int32 Ribbon, int32 Side, double S, double L, double RadiusM, FVector& OutM, FVector2d& OutToRoad) const
		{
			const FOsdsRoadNetwork& Roads = X.B.Roads;
			const FOsdsRibbon& Rb = Roads.Ribbons[Ribbon];
			const FOsdsRibbonSide& RS = Rb.Sides[Side];
			FAt At;
			if (!StationAt(Rb, S, At) || !RS.Edge.IsValidIndex(At.K + 1) || !RS.SidewalkM.IsValidIndex(At.K)) return false;
			if (RS.Edge[At.K] != EOsdsRoadEdge::Kerb || RS.Edge[At.K + 1] != EOsdsRoadEdge::Kerb || Rb.St[At.K].bBridge || Rb.St[At.K + 1].bBridge) return false;
			if (RS.Cut.IsValidIndex(At.K + 1) && (RS.Cut[At.K] || RS.Cut[At.K + 1])) return false;
			const double Sgn = Side == 1 ? 1.0 : -1.0;
			OutToRoad = -At.R * Sgn;
			const FVector2d P = At.C - OutToRoad * (At.HalfW + GutterM + CurbBatterM + L);
			if (P.X < 1.5 || P.Y < 1.5 || P.X > X.Side - 1.5 || P.Y > X.Side - 1.5) return false;
			if (L > CurbTopM + RS.SidewalkM[At.K] && !IsPaved(P)) return false;
			if (X.IsWater && X.IsWater(P)) return false;
			if (X.B.Venue.IsValid() && OsdsTrackVenue::RacingEdgeM(Roads, P, OsdsTrackVenue::SolidClearM + 1.0) < OsdsTrackVenue::SolidClearM) return false;
			FOsdsRoadHit Hit;
			if (Roads.FindCarriageway(P, Hit, INDEX_NONE, 1.0) || Roads.FindCarriageway(P, Hit, Ribbon, WalkClearOfCrossingM, 2) || Roads.FindCarriageway(P, Hit, Ribbon, WalkClearOfAlleyM)) return false;
			if (OnDrive(P, 1.0) || !Open(P, RadiusM)) return false;
			if (!Roads.CanStandAt(P, 0.3) || Walls.Contains(P)) return false;
			for (int32 k = 0; k < 4; ++k)
			{
				const double A = UE_DOUBLE_HALF_PI * k;
				if (Walls.Contains(P + FVector2d(FMath::Cos(A), FMath::Sin(A)) * 0.6)) return false; // arms and a step from the wall
			}
			const FOsdsRibbonStation& A = Rb.St[At.K];
			const FOsdsRibbonStation& B = Rb.St[At.K + 1];
			const double ZNear = FMath::Lerp(A.Height(At.HalfW * Sgn), B.Height(At.HalfW * Sgn), At.Tt) - GutterDropM + CurbFaceM + SidewalkSlope * L;
			bool bRoad = false;
			const double Z = X.B.StandingHeightAt(P, ZNear, &bRoad);
			if (bRoad || FMath::Abs(Z - ZNear) > 0.35) return false;
			OutM = FVector(P.X, P.Y, Z);
			return true;
		}

		/**
		 * A round way along a walk from station S0: out on one line, back on another at least 0.7 m from it, each going round what
		 * stands in its way. The one who walks keeps to the right. Empty where the walk is too narrow or too short.
		 */
		TArray<FVector3f> RoundWay(int32 Ribbon, int32 Side, double S0, double S1, double Space, uint32 H, double& OutEndS) const
		{
			constexpr double ApartM = 0.7, ShiftM = 0.25;
			constexpr int32 Least = 14;
			TArray<FVector3f> Way;
			OutEndS = S0;
			const double Near0 = OsdsPeople::BehindKerbM, Far0 = Near0 + Space;
			if (Space < ApartM) return Way;
			double A = Near0 + 0.5 * FMath::Max(0.0, Space - 1.6) * Unit(Mix(H, 1u)), B = FMath::Min(Far0, A + ApartM + 0.6 * Unit(Mix(H, 2u)));
			TArray<FVector> Near, Far;
			FVector2d Unused;
			// A line shifts by at most half a metre a metre: a bend round a post, not a jump.
			auto Next = [&](double S, double& L, double Lo, double Hi, const TArray<FVector>& Line, FVector& P)
			{
				for (const double D : { 0.0, ShiftM, -ShiftM, 2.0 * ShiftM, -2.0 * ShiftM })
				{
					const double Try = L + D;
					if (Try < Lo - 1.0e-6 || Try > Hi + 1.0e-6 || !PersonAt(Ribbon, Side, S, Try, 0.4, P, Unused)) continue;
					if (Line.Num() > 0 && FMath::Abs(P.Z - Line.Last().Z) > 0.15) continue; // a step in the ground
					L = Try;
					return true;
				}
				return false;
			};
			for (double S = S0; S <= S1; S += 1.0)
			{
				FVector P, Q;
				double A1 = A, B1 = B;
				if (!Next(S, A1, Near0, Far0 - ApartM, Near, P) || !Next(S, B1, A1 + ApartM, Far0, Far, Q)) break;
				A = A1; B = B1;
				Near.Add(P);
				Far.Add(Q);
				OutEndS = S;
			}
			if (Near.Num() < Least) return Way;
			// Side 1 is the right of the stations' way: there the far line is the right one going on, on the other side the near one.
			const TArray<FVector>& Out = Side == 1 ? Far : Near;
			const TArray<FVector>& Home = Side == 1 ? Near : Far;
			TArray<FVector2d> Go, Back;
			for (const FVector& P : Out) Go.Emplace(P.X, P.Y);
			for (int32 i = Home.Num() - 1; i >= 0; --i) Back.Emplace(Home[i].X, Home[i].Y);
			double StepM = 1.0;
			for (const FVector2d& P : OsdsPeople::LoopWay(Go, Back, StepM))
			{
				// The height of the nearest point that was asked, then the ground there.
				double Best = 1.0e9, Z = 0.0;
				for (const TArray<FVector>* Line : { &Near, &Far }) for (const FVector& Q : *Line)
				{
					const double D = FMath::Square(Q.X - P.X) + FMath::Square(Q.Y - P.Y);
					if (D < Best) { Best = D; Z = Q.Z; }
				}
				Way.Emplace(static_cast<float>(P.X * 100.0), static_cast<float>(P.Y * 100.0), static_cast<float>(X.B.StandingHeightAt(P, Z) * 100.0));
			}
			if (Way.Num() > 1) Way.Last() = Way[0];
			return Way;
		}

		/**
		 * People on the walks of busy streets. Most walk: round ways, several on each. Some stand, alone or in twos. How many: a busy
		 * downtown walk has 6 who walk and 2.5 who stand on 100 m at noon (estimates; 6 at 1.18 m/s are 255 an hour past a point).
		 */
		void People()
		{
			if (!X.Cells) return;
			constexpr double WalkPer100M = 6.0, StandPer100M = 2.5;
			constexpr int32 LeastWalk = 14, MostWalk = 40; // m, to and fro on a narrow walk
			constexpr double MostRoundM = 90.0;
			TMap<int32, double> LastWalker; // the station up to which a ribbon side is done
			auto YawOf = [](const FVector2d& D) { return static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(D.Y, D.X))); };
			auto Put = [&](const FVector& P, float YawDeg, double Share, uint32 H)
			{
				FOsdsPersonSpot& Q = X.B.PeopleSpots.AddDefaulted_GetRef();
				Q.LocationCm = P * 100.0;
				Q.YawDeg = YawDeg;
				Q.Rank = static_cast<float>(0.999 * Unit(Mix(H, 40u)));
				Q.Share = static_cast<float>(Share);
				Q.Hash = H;
			};
			int32 Walking = 0, Standing = 0;
			// The walkers' ways first: who stands keeps out of them.
			for (const bool bWalkers : { true, false })
			for (const FOsdsCellContext& Cell : X.Cells->Cells)
			{
				if (!X.B.Roads.Ribbons.IsValidIndex(Cell.Ribbon)) continue;
				const FOsdsRibbon& Rb = X.B.Roads.Ribbons[Cell.Ribbon];
				const double Len = Cell.S1 - Cell.S0;
				FAt Mid;
				if (Rb.bService || Rb.bTrack || Rb.bPit || Len < 2.0 || !StationAt(Rb, 0.5 * (Cell.S0 + Cell.S1), Mid)) continue;
				for (int32 Side = 0; Side < 2; ++Side)
				{
					const FOsdsRibbonSide& RS = Rb.Sides[Side];
					if (!RS.Edge.IsValidIndex(Mid.K) || RS.Edge[Mid.K] != EOsdsRoadEdge::Kerb || !RS.SidewalkM.IsValidIndex(Mid.K)) continue;
					const double Sgn = Side == 1 ? 1.0 : -1.0;
					const float WalkM = RS.SidewalkM[Mid.K];
					const double Share = OsdsPeople::PlaceShare(StreetPlace(Rb, Cell, Side, WalkM, Mid.C, Mid.R * Sgn));
					if (Share <= 0.0) continue;
					const double Space = FMath::Min(OpenWidthM(Cell.Ribbon, Mid, Sgn, WalkM), 6.0) - 0.6 - OsdsPeople::BehindKerbM;
					if (Space < 0.1) continue;
					const uint32 H0 = Mix(Cell.Seed + static_cast<uint32>(Side) * 7919u, 0x5045u);
					FVector P;
					FVector2d ToRoad;
					if (bWalkers)
					{
						const int32 Key = Cell.Ribbon * 2 + Side;
						const double* Last = LastWalker.Find(Key);
						if (Walking >= OsdsPeople::MaxWalkSpots || (Last && Cell.S0 < *Last)) continue;
						// Who would never show, as the place's share is less than his rank, is not planned at all: most of a street of homes.
						TArray<uint32, TInlineAllocator<8>> Who;
						const int32 Most = FMath::FloorToInt32(WalkPer100M * MostRoundM / 100.0) + 1;
						for (int32 i = 0; i < Most; ++i) if (const uint32 H = Mix(H0, 100u + static_cast<uint32>(i)); 0.999 * Unit(Mix(H, 40u)) < Share) Who.Add(H);
						if (Who.IsEmpty()) { LastWalker.Add(Key, Cell.S0 + MostRoundM); continue; }
						double EndS = Cell.S0;
						const TArray<FVector3f> Round = RoundWay(Cell.Ribbon, Side, Cell.S0, Cell.S0 + MostRoundM, Space, H0, EndS);
						if (Round.Num() > 1)
						{
							LastWalker.Add(Key, EndS + 2.0);
							for (const FVector3f& Q : Round) Taken.Add(FVector2d(Q.X, Q.Y) * 0.01, 0.3);
							const double N = WalkPer100M * (EndS - Cell.S0) / 100.0;
							const int32 Many = FMath::FloorToInt32(N) + (Unit(Mix(H0, 7u)) < N - FMath::FloorToDouble(N) ? 1 : 0);
							for (int32 i = 0; i < Many && Walking < OsdsPeople::MaxWalkSpots; ++i)
							{
								const uint32 H = Mix(H0, 100u + static_cast<uint32>(i));
								if (0.999 * Unit(Mix(H, 40u)) >= Share) continue;
								// Spread over the way, each somewhere in its own part.
								const int32 At = FMath::Clamp(FMath::FloorToInt32((i + 0.8 * Unit(Mix(H, 8u))) / Many * (Round.Num() - 1)), 0, Round.Num() - 2);
								Put(FVector(Round[At]) * 0.01, 0.f, Share, H);
								X.B.PeopleSpots.Last().PathCm = Round;
								++Walking;
							}
							continue;
						}
						if (Unit(Mix(Mix(H0, 2u), 40u)) * 0.999 >= Share) { LastWalker.Add(Key, Cell.S0 + 20.0); continue; }
						const double L = OsdsPeople::BehindKerbM + 0.2 + FMath::Max(0.0, Space - 0.2) * Unit(Mix(H0, 1u));
						TArray<FVector3f> Path;
						TArray<FVector2d> Way;
						for (int32 m = 0; m <= MostWalk; ++m)
						{
							if (!PersonAt(Cell.Ribbon, Side, Cell.S0 + m, L, 0.5, P, ToRoad)) break;
							if (Path.Num() > 0 && FMath::Abs(P.Z * 100.0 - Path.Last().Z) > 15.0) break; // a step in the ground
							Path.Add(FVector3f(P * 100.0));
							Way.Emplace(P.X, P.Y);
						}
						if (Path.Num() <= LeastWalk) continue;
						for (const FVector2d& Q : Way) Taken.Add(Q, 0.35);
						LastWalker.Add(Key, Cell.S0 + 60.0);
						Put(FVector(Path[Path.Num() / 2]) * 0.01, 0.f, Share, Mix(H0, 2u));
						X.B.PeopleSpots.Last().PathCm = MoveTemp(Path);
						++Walking;
						continue;
					}
					const double Want = StandPer100M * Len / 100.0;
					int32 N = FMath::FloorToInt(Want);
					if (Unit(Mix(H0, 3u)) < Want - N) ++N;
					for (int32 i = 0; i < N && Standing < OsdsPeople::MaxStreetSpots; ++i)
					{
						const uint32 H = Mix(H0, 10u + static_cast<uint32>(i));
						if (0.999 * Unit(Mix(H, 40u)) >= Share) continue;
						const double S = FMath::Lerp(Cell.S0, Cell.S1, Unit(Mix(H, 1u))), L = OsdsPeople::BehindKerbM + Space * Unit(Mix(H, 2u));
						if (!PersonAt(Cell.Ribbon, Side, S, L, 0.4, P, ToRoad)) continue;
						const FVector2d Along(-ToRoad.Y, ToRoad.X);
						FVector Other;
						FVector2d Unused;
						// Two who talk stand 0.9 m apart and face each other.
						const bool bTwo = Unit(Mix(H, 3u)) < 0.4 && PersonAt(Cell.Ribbon, Side, S + 0.9, L, 0.4, Other, Unused);
						const double Dice = Unit(Mix(H, 4u));
						const FVector2d Face = bTwo ? FVector2d(Other.X - P.X, Other.Y - P.Y) : Dice < 0.4 ? ToRoad : Dice < 0.65 ? Along : Dice < 0.9 ? -Along : -ToRoad;
						const float Turn = static_cast<float>(24.0 * (Unit(Mix(H, 5u)) - 0.5));
						Put(P, YawOf(Face) + Turn, Share, H);
						Taken.Add(FVector2d(P.X, P.Y), 0.45);
						++Standing;
						if (!bTwo) continue;
						const float Rank = X.B.PeopleSpots.Last().Rank;
						Put(Other, YawOf(-Face) - Turn, Share, Mix(H, 6u));
						X.B.PeopleSpots.Last().Rank = Rank; // they come and go together
						Taken.Add(FVector2d(Other.X, Other.Y), 0.45);
						++Standing;
					}
				}
			}
			if (Walking + Standing > 0) UE_LOG(LogTemp, Display, TEXT("OSDS tile %d,%d: places for %d people who stand and %d who walk"), X.Data.Id.X, X.Data.Id.Y, Standing, Walking);
		}

		/** One group of a kind round a spot: ClusterMin..Max pieces within ClusterRM, each checked. */
		int32 Group(const TArray<int32>& Pool, const FVector2d& Spot, const FVector2d& ToRoad, const FVector2d& Along, double ZNear, bool bWalk, uint32 H, double DepthM = 0.0)
		{
			if (Pool.IsEmpty()) return 0;
			const FOsdsCarlaEntry& Lead = OsdsCarlaCatalog::Entries()[Pool[0]];
			const int32 Pieces = Lead.ClusterMin + static_cast<int32>(Mix(H, 3u) % static_cast<uint32>(FMath::Max(1, Lead.ClusterMax - Lead.ClusterMin + 1)));
			int32 Stood = 0;
			for (int32 p = 0; p < Pieces && Room(); ++p)
			{
				const uint32 Hp = Mix(H, 100u + p);
				const bool bRow = Lead.RowGapM >= 0.0;
				const int32 Entry = Pool[(bRow ? Mix(H, 4u) : Hp) % Pool.Num()]; // a row is of one model
				const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[Entry];
				FVector2d P = Spot;
				if (bRow) P += Along * ((p - 0.5 * (Pieces - 1)) * (2.0 * E.RadiusM + E.RowGapM + 0.01));
				else if (p > 0 && Lead.ClusterRM > 0.0)
				{
					// Spread along the road more than across it (a row of bags at the kerb, a pile of bales).
					// On a walk (DepthM set) a loose pile strays away from the kerb only, and a row of bollards or planters stays a row.
					const double Across = DepthM <= 0.0 ? 2.0 * Unit(Mix(Hp, 2u)) - 1.0 : Lead.Facing == TEXT("random") ? -Unit(Mix(Hp, 2u)) : 0.0;
					P += Along * (Lead.ClusterRM * (2.0 * Unit(Mix(Hp, 1u)) - 1.0)) + ToRoad * (0.35 * Lead.ClusterRM * Across);
				}
				if (DepthM > 0.0 ? !ClearOnWalk(P, Along, 2.0 * E.RadiusM, DepthM) : !Clear(P, E.RadiusM)) continue;
				if (E.bMore && (E.Where == TEXT("behind_walk") || E.Where == TEXT("verge")) && OnPaving(P, ToRoad, Along, 2.0 * E.RadiusM, DepthM > 0.0 ? DepthM : 2.0 * E.RadiusM)) continue;
				const bool bRock = E.bLate && !bWalk && E.ZOffsetM < 0.0;
				if (bRock && OnPaving(P, ToRoad, Along, 2.0 * E.RadiusM, 2.0 * E.RadiusM)) continue;
				double Z = bWalk ? X.B.StandingHeightAt(P, ZNear) : (X.B.TerrainN > 0 ? X.B.TerrainHeightAt(P) : ZNear);
				if (bWalk && FMath::Abs(Z - ZNear) > 0.6) continue;
				if (bRock && X.B.TerrainN > 0)
				{
					// On a slope the lowest side decides, so no edge of a boulder hangs in the air; a slope that would bury it gets none.
					const double Middle = Z, Reach = 0.8 * E.RadiusM;
					for (const FVector2d& D : { FVector2d(Reach, 0.0), FVector2d(-Reach, 0.0), FVector2d(0.0, Reach), FVector2d(0.0, -Reach) }) Z = FMath::Min(Z, X.B.TerrainHeightAt(P + D));
					if (Middle - Z > 0.35 * E.RadiusM) continue;
				}
				Stand(Entry, P, Z, Yaw(E, ToRoad, Along, Hp), Unit(Mix(Hp, 5u)));
				++Stood;
			}
			if (Stood > 0) ++Counts.Groups;
			return Stood;
		}

		/** The kinds among candidates, each with its lead entry (the density and rules are the kind's). */
		void Kinds(const TArray<int32>& Candidates, TMap<FString, int32>& Out) const
		{
			for (const int32 I : Candidates)
			{
				const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[I];
				if (!OsdsAssetDressing::InSeason(E, Season)) continue;
				if (!Out.Contains(E.Kind)) Out.Add(E.Kind, I);
			}
		}

		/** Sidewalks, frontages, verges and the far roadside of every road cell side. */
		void RoadSides()
		{
			if (!X.Cells) return;
			const FOsdsRoadNetwork& Roads = X.B.Roads;
			const bool bStreets = CVarStreets.GetValueOnAnyThread() != 0;
			static const TCHAR* Wheres[] = { TEXT("sidewalk"), TEXT("frontage"), TEXT("verge"), TEXT("roadside") };
			for (const FOsdsCellContext& Cell : X.Cells->Cells)
			{
				if (!Room()) return;
				if (!Roads.Ribbons.IsValidIndex(Cell.Ribbon)) continue;
				const FOsdsRibbon& Rb = Roads.Ribbons[Cell.Ribbon];
				if (Rb.bService || Rb.bTrack || Rb.bPit) continue;
				const double Len = Cell.S1 - Cell.S0;
				if (Len < 2.0) continue;
				for (int32 Side = 0; Side < 2; ++Side)
				{
					FAt Mid;
					if (!StationAt(Rb, 0.5 * (Cell.S0 + Cell.S1), Mid)) continue;
					const FOsdsRibbonSide& RS = Rb.Sides[Side];
					const bool bKerb = RS.Edge.IsValidIndex(Mid.K) && RS.Edge[Mid.K] == EOsdsRoadEdge::Kerb;
					const bool bRural = RS.Edge.IsValidIndex(Mid.K) && RS.Edge[Mid.K] == EOsdsRoadEdge::Rural;
					const float WalkM = bKerb && RS.SidewalkM.IsValidIndex(Mid.K) ? RS.SidewalkM[Mid.K] : 0.f;
					const FOsdsCellSide& CS = Cell.Sides[Side];
					if (CS.LandUse == TEXT("water") || CS.LandUse == TEXT("beach")) continue;
					const FString Place = OsdsAssetDressing::PlaceType(Rb, &Cell, Side, bKerb, WalkM, bDenseCore);
					const double Sgn = Side == 1 ? 1.0 : -1.0;
					for (const TCHAR* Where : Wheres)
					{
						const FString W(Where);
						const bool bWalkSpot = W == TEXT("sidewalk") || W == TEXT("frontage");
						if (bWalkSpot && (bStreets || !bKerb || WalkM < 1.5f)) continue; // bStreets: Walks() does them
						if ((W == TEXT("verge") || W == TEXT("roadside")) && !bRural) continue;
						TArray<int32> Candidates = OsdsCarlaCatalog::FindWhere(W, Place, Band);
						// What a row also puts beside country roads (field stones) is no sight on a city's unkerbed highway.
						if (Cell.bUrbanArea && !bWalkSpot) Candidates.RemoveAll([](int32 I) { return OsdsCarlaCatalog::Entries()[I].Places.Contains(TEXT("rural")); });
						if (Candidates.IsEmpty()) continue;
						TMap<FString, int32> ByKind;
						Kinds(Candidates, ByKind);
						for (const TPair<FString, int32>& KV : ByKind)
						{
							const FOsdsCarlaEntry& Lead = OsdsCarlaCatalog::Entries()[KV.Value];
							const uint32 H0 = Mix(Cell.Seed + static_cast<uint32>(Side) * 7919u, GetTypeHash(KV.Key));
							const double Want = Lead.Per100m * Len / 100.0 * OsdsAssetDressing::FactFactor(Lead, Facts) * Scale;
							int32 N = FMath::FloorToInt(Want);
							if (Unit(Mix(H0, 1u)) < Want - N) ++N;
							if (N <= 0) continue;
							const TArray<int32>& Pool = PoolOf(KV.Key, Candidates);
							for (int32 g = 0; g < N && Room(); ++g)
							{
								const uint32 H = Mix(H0, 10u + g);
								FAt At;
								if (!StationAt(Rb, FMath::Lerp(Cell.S0, Cell.S1, Unit(Mix(H, 1u))), At)) continue;
								const double Behind = At.HalfW + (bKerb ? GutterM + CurbBatterM : RuralShoulderM);
								double Lateral = Behind + Lead.SetbackM + Lead.SetbackSpanM * Unit(Mix(H, 2u));
								if (W == TEXT("sidewalk"))
								{
									// The furniture zone: by the kerb, leaving the 1.2 m (4 ft) pedestrian access route clear
									// (PROWAG R302.3; NACTO Urban Street Design Guide, sidewalk zones).
									if (Lead.SetbackM + 2.0 * Lead.RadiusM > WalkM - 1.2) continue;
								}
								else if (W == TEXT("frontage"))
								{
									// Against the buildings' side of the walk (the frontage zone).
									Lateral = Behind + CurbTopM + WalkM - Lead.SetbackM - Lead.RadiusM;
									if (WalkM < 2.0 * Lead.RadiusM + 1.2 + Lead.SetbackM) continue;
								}
								const FVector2d P = At.C + At.R * (Sgn * Lateral);
								if (bWalkSpot)
								{
									FOsdsRoadHit Cross;
									if (Roads.FindCarriageway(P, Cross, Cell.Ribbon, WalkClearOfCrossingM)) continue;
								}
								const FVector2d ToRoad = -At.R * Sgn;
								const FVector2d Along(-ToRoad.Y, ToRoad.X);
								if (Lead.SpacingM > 0.0)
								{
									const FString Key = FString::Printf(TEXT("%s/%d/%d"), *KV.Key, Cell.Ribbon, Side);
									if (const FVector2d* Last = LastOfKind.Find(Key); Last && FVector2d::Distance(*Last, P) < Lead.SpacingM) continue;
								}
								double ZNear = 0.0;
								if (bWalkSpot)
								{
									const FOsdsRibbonStation& A = Rb.St[At.K];
									const FOsdsRibbonStation& B = Rb.St[At.K + 1];
									const double Edge = FMath::Lerp(A.Height(At.HalfW * Sgn), B.Height(At.HalfW * Sgn), At.Tt);
									ZNear = Edge - GutterDropM + CurbFaceM + SidewalkSlope * (Lateral - Behind);
								}
								else
								{
									ZNear = X.B.TerrainN > 0 ? X.B.TerrainHeightAt(P) : 0.0;
								}
								if (Group(Pool, P, ToRoad, Along, ZNear, bWalkSpot, H) > 0 && Lead.SpacingM > 0.0)
								{
									LastOfKind.Add(FString::Printf(TEXT("%s/%d/%d"), *KV.Key, Cell.Ribbon, Side), P);
								}
							}
						}
					}
				}
			}
		}

		/**
		 * Storm-drain grates in the gutter pan of curbed streets, flush with it, near the ends of a block where the water
		 * runs (inlet spacing follows the allowed spread of water: FHWA HEC-22, Urban Drainage Design Manual, 3rd ed.,
		 * chapter 4; the map's per_100m is an estimate of the result).
		 */
		void Gutters()
		{
			if (!X.Cells) return;
			const TArray<int32> Candidates = OsdsCarlaCatalog::FindWhere(TEXT("gutter"), FString(), Band);
			if (Candidates.IsEmpty()) return;
			TMap<FString, int32> ByKind;
			Kinds(Candidates, ByKind);
			const FOsdsRoadNetwork& Roads = X.B.Roads;
			for (const FOsdsCellContext& Cell : X.Cells->Cells)
			{
				if (!Room() || !Roads.Ribbons.IsValidIndex(Cell.Ribbon)) continue;
				const FOsdsRibbon& Rb = Roads.Ribbons[Cell.Ribbon];
				if (Rb.bService || Rb.bTrack || Rb.bPit) continue;
				for (const TPair<FString, int32>& KV : ByKind)
				{
					const FOsdsCarlaEntry& Lead = OsdsCarlaCatalog::Entries()[KV.Value];
					for (int32 Side = 0; Side < 2; ++Side)
					{
						const uint32 H = Mix(Cell.Seed + 31u * Side, GetTypeHash(KV.Key));
						if (Unit(H) >= Lead.Per100m * (Cell.S1 - Cell.S0) / 100.0 * Scale) continue;
						FAt At;
						if (!StationAt(Rb, FMath::Lerp(Cell.S0, Cell.S1, Unit(Mix(H, 1u))), At)) continue;
						const FOsdsRibbonSide& RS = Rb.Sides[Side];
						if (!RS.Edge.IsValidIndex(At.K) || RS.Edge[At.K] != EOsdsRoadEdge::Kerb) continue;
						if (RS.Cut.IsValidIndex(At.K) && RS.Cut[At.K]) continue;
						const double Sgn = Side == 1 ? 1.0 : -1.0;
						const FVector2d P = At.C + At.R * (Sgn * (At.HalfW + 0.5 * GutterM));
						const TArray<int32>& Pool = PoolOf(KV.Key, Candidates);
						const int32 Entry = Pool[Mix(H, 2u) % Pool.Num()];
						const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[Entry];
						if (P.X < 1.0 || P.Y < 1.0 || P.X > X.Side - 1.0 || P.Y > X.Side - 1.0 || !Open(P, E.RadiusM)) continue;
						FOsdsRoadHit Hit;
						if (Roads.FindCarriageway(P, Hit, Cell.Ribbon, 0.3)) continue; // not in a crossing road
						const FOsdsRibbonStation& A = Rb.St[At.K];
						const FOsdsRibbonStation& B = Rb.St[At.K + 1];
						const double Edge = FMath::Lerp(A.Height(At.HalfW * Sgn), B.Height(At.HalfW * Sgn), At.Tt);
						const FVector2d ToRoad = -At.R * Sgn;
						Stand(Entry, P, X.B.StandingHeightAt(P, Edge - 0.5 * GutterDropM), FMath::RadiansToDegrees(FMath::Atan2(ToRoad.Y, ToRoad.X)), 0.5);
					}
				}
			}
		}

		/** Follow the mapped fences, or the mapped walls. Track cards place fences at race venues. */
		void FenceLines(bool bWall)
		{
			const int32 Before = Counts.FenceSegments; // the walls and the fences each have their own bound
			TArray<FVector2d> Stood; // the walls' panels: taken ground once the whole pass is done, so two of them may touch
			bMappedLines = true;
			ON_SCOPE_EXIT { for (const FVector2d& P : Stood) Taken.Add(P, 1.2); bMappedLines = false; };
			if (!X.Cells || X.B.Venue.IsValid()) return;
			FOsdsRoadside Roadside;
			if (!OsdsRoadsideData::ForTile(X.Data.Id, Roadside)) return;

			const FOsdsRoadNetwork& Roads = X.B.Roads;
			const FVector2d TileOrigin(X.Data.Id.X, X.Data.Id.Y);
			for (const FOsdsRoadsideWay& Way : Roadside.Barriers)
			{
				if (Way.Kind != FName(bWall ? TEXT("wall") : TEXT("fence"))) continue;
				for (int32 i = 1; i < Way.LonLat.Num(); ++i)
				{
					if (!Room() || Counts.FenceSegments - Before >= MaxFenceSegmentsPerTile) return;
					const FVector2d A = OsdsGeo::LonLatToTile(Way.LonLat[i - 1].X, Way.LonLat[i - 1].Y) - TileOrigin;
					const FVector2d B = OsdsGeo::LonLatToTile(Way.LonLat[i].X, Way.LonLat[i].Y) - TileOrigin;
					double Start = 0.0, End = 1.0;
					// A wall starts where a thing may stand (CanStandAt: 1.2 m from the tile's edge). Clipped at the edge itself, its whole first
					// panel was refused there, up to 6 m on both sides of a seam; now about 2.5 m stay open where a wall crosses straight.
					constexpr double WallEdgeM = 1.25;
					const double In = bWall ? WallEdgeM / X.Side : 0.0, Shrink = 1.0 - 2.0 * In;
					const FVector2d Corner(In, In);
					if (!OsdsTrackDetail::ClipToSquare((A - Corner) / Shrink, (B - Corner) / Shrink, 1.0, Start, End)) continue;
					const FVector2d From = FMath::Lerp(A, B, Start) * X.Side;
					const FVector2d To = FMath::Lerp(A, B, End) * X.Side;
					const double Length = FVector2d::Distance(From, To);
					FOsdsRoadHit Hit;
					if (Length < 0.5 || !Roads.FindNearest((From + To) * 0.5, 24.0, Hit)) continue;
					if (!Roads.Ribbons.IsValidIndex(Hit.Ribbon)) continue;
					const FOsdsRibbon& Road = Roads.Ribbons[Hit.Ribbon];
					if (Road.bTrack || Road.bPit) continue;
					const int32 Side = Hit.Lateral > 0.0 ? 1 : 0;
					const FOsdsRibbonSide& RoadSide = Road.Sides[Side];
					const bool bKerb = RoadSide.Edge.IsValidIndex(Hit.Station) && RoadSide.Edge[Hit.Station] == EOsdsRoadEdge::Kerb;
					const float Walk = bKerb && RoadSide.SidewalkM.IsValidIndex(Hit.Station) ? RoadSide.SidewalkM[Hit.Station] : 0.f;
					const double Station = FMath::Lerp(Road.St[Hit.Station].S, Road.St[Hit.Station + 1].S, Hit.T);
					const FString Place = OsdsAssetDressing::PlaceType(Road, X.Cells->At(Hit.Ribbon, Station), Side, bKerb, Walk, bDenseCore);
					if (Place == TEXT("downtown") || Place == TEXT("main_street")) continue;
					TArray<int32> Candidates = OsdsCarlaCatalog::FindWhere(bWall ? TEXT("wall_line") : TEXT("fence_line"), Place, Band);
					// A long panel leaves gaps along a line that bends often: the short ones follow it.
					if (bWall) Candidates.RemoveAll([Length](int32 I) { return OsdsCarlaCatalog::Entries()[I].LengthM > 3.0 && Length < 5.0 * OsdsCarlaCatalog::Entries()[I].LengthM; });
					if (Candidates.IsEmpty()) continue;
					const int32 Entry = Candidates[GetTypeHash(Way.Id) % Candidates.Num()];
					const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[Entry];
					if (E.LengthM < 0.5) continue;
					const FVector2d Direction = (To - From) / Length;
					const double Yaw = FMath::RadiansToDegrees(FMath::Atan2(Direction.Y, Direction.X));
					// A wall is closed from end to end: its panels take a tenth more or less each. A shorter stretch than that allows stays as it was, open.
					const int32 Panels = FMath::Max(1, FMath::RoundToInt(Length / E.LengthM));
					const double Fit = bWall ? Length / (Panels * E.LengthM) : 1.0;
					if (bWall && (Fit < 0.9 || Fit > 1.1)) continue;
					const double Step = E.LengthM * Fit;
					for (double At = 0.0; At + Step <= Length + 1e-3 && Room() && Counts.FenceSegments - Before < MaxFenceSegmentsPerTile; At += Step)
					{
						const FVector2d P0 = From + Direction * At;
						const FVector2d P1 = P0 + Direction * Step;
						const FVector2d Mid = (P0 + P1) * 0.5;
						const double Clearance = bKerb ? Walk + GutterM + 0.4 : 0.4;
						const double EdgeM = bWall ? 1.2 : -1.0;
						if (!Clear(P0, Clearance, EdgeM) || !Clear(Mid, Clearance, EdgeM) || !Clear(P1, Clearance, EdgeM)) continue;
						if (bWall && OnDrive(Mid, 0.5 * Step + 0.3)) continue; // the way in
						const double Z = FMath::Min(X.B.TerrainHeightAt(P0), X.B.TerrainHeightAt(P1));
						FOsdsPropInstance& Instance = X.B.PropInstances.AddDefaulted_GetRef();
						Instance.Entry = Entry;
						Instance.LocationCm = FVector(Mid.X * 100.0, Mid.Y * 100.0, Z * 100.0 - 5.0);
						Instance.YawDeg = static_cast<float>(Yaw + E.YawDeg);
						Instance.Scale = static_cast<float>(Fit);
						if (bWall)
						{
							const int32 Spots = FMath::CeilToInt(Step / 2.0);
							for (int32 k = 0; k < Spots; ++k) Stood.Add(FMath::Lerp(P0, P1, (k + 0.5) / Spots));
						}
						Used.Add(Entry);
						++Counts.Pieces;
						++Counts.FenceSegments;
						Counts.ByWhere.FindOrAdd(bWall ? TEXT("wall_line") : TEXT("fence_line"))++;
					}
				}
			}
		}

		/**
		 * Road work on major roads: channelizing devices on the shoulder along 120-360 m, never in a lane, a ROAD WORK sign
		 * stand ahead of it, and the crew's things beyond the shoulder. Device spacing in feet at most twice the speed limit
		 * in mph along the zone (MUTCD 2009, Section 6F.63, Channelizing Devices; Table 6C-4 for the taper).
		 */
		void WorkZones()
		{
			if (!X.Cells) return;
			const TArray<int32> Devices = OsdsCarlaCatalog::FindWhere(TEXT("work_zone"), FString(), Band);
			if (Devices.IsEmpty()) return;
			const FOsdsRoadNetwork& Roads = X.B.Roads;
			for (int32 r = 0; r < Roads.Ribbons.Num() && Room(); ++r)
			{
				const FOsdsRibbon& Rb = Roads.Ribbons[r];
				if (Rb.bService || Rb.bTrack || Rb.bPit || Rb.bUnpaved || Rb.St.Num() < 2) continue;
				const bool bMajorClass = Rb.bMajor || Rb.Class.StartsWith(TEXT("primary")) || Rb.Class.StartsWith(TEXT("secondary")) || Rb.Class.StartsWith(TEXT("trunk")) || Rb.Class.StartsWith(TEXT("motorway"));
				if (!bMajorClass) continue;
				const double Len = Rb.Length();
				if (Len < 160.0) continue;
				const uint32 H = Mix(TileSeed, 9001u + r);
				if (Unit(H) >= Len / WorkZoneEveryM * Scale) continue;
				const int32 Side = (H >> 4) & 1;
				const double Sgn = Side == 1 ? 1.0 : -1.0;
				const double ZoneLen = FMath::Min(Len - 40.0, 120.0 + 240.0 * Unit(Mix(H, 2u)));
				const double S0 = Rb.St[0].S + 20.0 + (Len - 40.0 - ZoneLen) * Unit(Mix(H, 3u));
				const FOsdsCellContext* Cell = X.Cells->At(r, S0);
				const double SpeedMph = Cell && Cell->MaxSpeedKph > 0 ? Cell->MaxSpeedKph / 1.609 : (Rb.Class.StartsWith(TEXT("motorway")) ? 65.0 : 45.0);
				const double StepM = FMath::Clamp(2.0 * SpeedMph * 0.3048, 9.0, 40.0);
				TMap<FString, int32> ByKind;
				Kinds(Devices, ByKind);
				int32 Stood = 0;
				// The devices: drums on fast roads, cones elsewhere (MUTCD 6F.63: cones only by day on low-speed work; estimate).
				const FString DeviceKind = SpeedMph >= 45.0 && ByKind.Contains(TEXT("drum")) ? TEXT("drum") : ByKind.Contains(TEXT("cone")) ? TEXT("cone") : FString();
				if (!DeviceKind.IsEmpty())
				{
					const TArray<int32>& Pool = PoolOf(DeviceKind, Devices);
					for (double S = S0; S <= S0 + ZoneLen && Room(); S += StepM)
					{
						FAt At;
						if (!StationAt(Rb, S, At)) break;
						const bool bKerb = Rb.Sides[Side].Edge.IsValidIndex(At.K) && Rb.Sides[Side].Edge[At.K] == EOsdsRoadEdge::Kerb;
						// On the shoulder just beyond the paved edge (a curbed street: in the gutter pan, by the kerb).
						const double Lateral = At.HalfW + (bKerb ? 0.25 : 0.6);
						const FVector2d P = At.C + At.R * (Sgn * Lateral);
						const int32 Entry = Pool[Mix(H, static_cast<uint32>(S)) % Pool.Num()];
						const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[Entry];
						if (P.X < 1.0 || P.Y < 1.0 || P.X > X.Side - 1.0 || P.Y > X.Side - 1.0 || !Open(P, E.RadiusM)) continue;
						FOsdsRoadHit Hit;
						// Clear of every other carriageway (a junction's crossing road), and of this one's lanes.
						if (Roads.FindCarriageway(P, Hit, INDEX_NONE, E.RadiusM * 0.5)) continue;
						const FOsdsRibbonStation& A = Rb.St[At.K];
						const FOsdsRibbonStation& B = Rb.St[At.K + 1];
						const double Z = X.B.StandingHeightAt(P, FMath::Lerp(A.Height(At.HalfW * Sgn), B.Height(At.HalfW * Sgn), At.Tt) - (bKerb ? GutterDropM : RuralShoulderDropM));
						Stand(Entry, P, Z, 360.0 * Unit(Mix(H, static_cast<uint32>(S) + 5u)), 0.5);
						++Stood;
					}
				}
				// The sign stand ahead of the zone, facing the coming traffic, and the crew's equipment beside it.
				auto Extra = [&](const TCHAR* Kind, double S, double Out, bool bFaceTraffic)
				{
					if (!ByKind.Contains(Kind) || !Room()) return;
					FAt At;
					if (!StationAt(Rb, S, At)) return;
					const TArray<int32>& Pool = PoolOf(Kind, Devices);
					const int32 Entry = Pool[Mix(H, GetTypeHash(FString(Kind))) % Pool.Num()];
					const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[Entry];
					const FVector2d P = At.C + At.R * (Sgn * (At.HalfW + Out));
					if (!Clear(P, E.RadiusM)) return;
					const FVector2d F = bFaceTraffic ? -At.T * (Side == 1 ? 1.0 : -1.0) : -At.R * Sgn;
					Stand(Entry, P, X.B.TerrainN > 0 ? X.B.TerrainHeightAt(P) : 0.0, FMath::RadiansToDegrees(FMath::Atan2(F.Y, F.X)), 0.5);
					++Stood;
				};
				Extra(TEXT("work_sign"), S0 - 90.0, RuralShoulderM + 1.0, true);
				Extra(TEXT("arrow_board"), S0 - 15.0, RuralShoulderM + 1.5, true);
				Extra(TEXT("light_tower"), S0 + ZoneLen * 0.5, RuralShoulderM + 4.0, false);
				Extra(TEXT("portable_toilet"), S0 + ZoneLen * 0.7, RuralShoulderM + 6.0, false);
				Extra(TEXT("roll_off"), S0 + ZoneLen * 0.3, RuralShoulderM + 6.0, false);
				if (Stood > 0) ++Counts.WorkZones;
			}
		}
	};
}

FString OsdsAssetDressing::PlaceType(const FOsdsRibbon& Rb, const FOsdsCellContext* Cell, int32 Side, bool bKerb, float WalkM, bool bDenseCore)
{
	const FString Base = PlaceTypeOf(Rb, Cell, Side, bKerb);
	// Downtown blocks often have towers but no mapped shop within 45 m, so the cell reads them as residential. A
	// curbed side with a wide sidewalk is a commercial street: residential sidewalks are 1.5-1.8 m (5-6 ft), downtown
	// ones 3.7-6 m (12-20 ft) (NACTO Urban Street Design Guide, Sidewalks); 3 m is the line (estimate). The place
	// graph's district:dense_core (a mapped downtown) says the same.
	if (bKerb && Base == TEXT("suburb") && (WalkM >= 3.0f || bDenseCore)) return Rb.bMajor ? TEXT("downtown") : TEXT("main_street");
	return Base;
}

FString OsdsAssetDressing::PlaceTypeOf(const FOsdsRibbon& Rb, const FOsdsCellContext* Cell, int32 Side, bool bKerb)
{
	if (Rb.bTrack || Rb.bPit) return TEXT("race_venue");
	const FString Class = Cell && !Cell->RoadClass.IsNone() ? Cell->RoadClass.ToString() : Rb.Class;
	if (Class.StartsWith(TEXT("motorway")) || (Class.StartsWith(TEXT("trunk")) && !bKerb)) return TEXT("highway");
	const FName Use = Cell ? Cell->Sides[FMath::Clamp(Side, 0, 1)].LandUse : NAME_None;
	const bool bUrban = Cell && Cell->bUrbanArea;
	const bool bRuralEdge = !bKerb && Cell && !bUrban && Cell->Sides[FMath::Clamp(Side, 0, 1)].Edge == static_cast<uint8>(EOsdsRoadEdge::Rural);
	if (Use == TEXT("commercial") || Use == TEXT("built"))
	{
		if (bKerb) return Rb.bMajor ? TEXT("downtown") : TEXT("main_street");
		return TEXT("strip");
	}
	if (Use == TEXT("green")) return bKerb || bUrban ? TEXT("park") : TEXT("rural");
	if (Use == TEXT("residential")) return bRuralEdge ? TEXT("rural") : TEXT("suburb");
	if (bKerb) return TEXT("suburb");
	return bRuralEdge || !Cell ? TEXT("rural") : TEXT("suburb");
}

double OsdsAssetDressing::FactFactor(const FOsdsCarlaEntry& E, const FOsdsFactSet& Facts)
{
	double F = 1.0;
	for (const TPair<FName, double>& KV : E.Facts)
	{
		F *= FMath::Lerp(1.0, KV.Value, static_cast<double>(FMath::Clamp(Facts.Get(KV.Key), 0.f, 1.f)));
	}
	return FMath::Clamp(F, 0.0, 4.0);
}

bool OsdsAssetDressing::InSeason(const FOsdsCarlaEntry& E, const FString& Season)
{
	if (E.Seasons.IsEmpty() || Season.IsEmpty()) return true;
	FString S = Season;
	S.RemoveFromStart(TEXT("season:"));
	return E.Seasons.Contains(S);
}

bool OsdsAssetDressing::PlaceKind(const OsdsTileDetail::FContext& X, const FString& Kind, const FVector2d& P, const FVector2d& Front, double Z, uint32 Hash)
{
	if (CVarDressing.GetValueOnAnyThread() == 0) return false;
	const TArray<int32> Pool = OsdsCarlaCatalog::Find(Kind, OsdsCarlaCatalog::BandAt(X.LatDeg, X.LonDeg));
	if (Pool.IsEmpty()) return false;
	// A few models per tile, as the dressing does.
	const uint32 TileSeed = X.Cells ? X.Cells->TileSeed : GetTypeHash(X.Data.Id);
	const int32 Pick = static_cast<int32>((Mix(TileSeed, GetTypeHash(Kind)) + (Hash % VariantsPerTile)) % static_cast<uint32>(Pool.Num()));
	const int32 Entry = Pool[Pick];
	const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[Entry];
	FOsdsPropInstance I;
	I.Entry = Entry;
	I.LocationCm = FVector(P.X * 100.0, P.Y * 100.0, Z * 100.0 - 2.0);
	I.YawDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(Front.Y, Front.X)) + E.YawDeg + E.YawJitterDeg * (2.0 * Unit(Hash) - 1.0));
	I.Scale = static_cast<float>(FMath::Lerp(E.MinScale, E.MaxScale, Unit(Mix(Hash, 5u))));
	X.B.PropInstances.Add(I);
	return true;
}

/** What stands on the tile, for things placed after it. */
static void MarkStanding(FBuilder& B, const OsdsTileDetail::FContext& X)
{
	const TArray<FOsdsCarlaEntry>& All = OsdsCarlaCatalog::Entries();
	for (const FOsdsPropInstance& I : X.B.PropInstances)
	{
		if (!All.IsValidIndex(I.Entry) || All[I.Entry].Kind == TEXT("litter")) continue;
		if (All[I.Entry].bFurniture || !All[I.Entry].Where.IsEmpty()) B.Taken.Add(FVector2d(I.LocationCm.X, I.LocationCm.Y) * 0.01, 0.6);
	}
	// Riders wait and board at a stop: its length of kerb stays open (estimate).
	for (const FOsdsStreetPiece& Q : X.B.StreetPieces) B.Taken.Add(Q.P, Q.Kind == TEXT("bus_stop") ? 5.0 : Q.RadiusM);
	for (const FVector& L : X.B.LampBasesCm) B.Taken.Add(FVector2d(L.X, L.Y) * 0.01, 2.0);
	for (const FVector& L : X.B.SignPointsCm) B.Taken.Add(FVector2d(L.X, L.Y) * 0.01, 1.0);
	for (const FVector2d& Q : X.B.PolesM) B.Taken.Add(Q, 0.9); // a tree's own 0.8 m more: trunks 1.7 m from a utility pole (estimate)
}

void OsdsAssetDressing::StreetTrees(const OsdsTileDetail::FContext& X)
{
	if (CVarStreetTrees.GetValueOnAnyThread() == 0) return;
	FBuilder B(X);
	B.TileSeed = X.Cells ? X.Cells->TileSeed : GetTypeHash(X.Data.Id);
	MarkStanding(B, X);
	B.StreetTrees();
	if (X.B.StreetTrees.Num() > 0) UE_LOG(LogTemp, Display, TEXT("OSDS tile %d,%d: %d street trees by rule"), X.Data.Id.X, X.Data.Id.Y, X.B.StreetTrees.Num());
}

void OsdsAssetDressing::People(const OsdsTileDetail::FContext& X)
{
	FBuilder B(X);
	B.TileSeed = X.Cells ? X.Cells->TileSeed : GetTypeHash(X.Data.Id);
	MarkStanding(B, X);
	// A place at the venue that something was put on later is nobody's.
	X.B.PeopleSpots.RemoveAll([&](const FOsdsPersonSpot& Q) { return !B.Taken.Free(FVector2d(Q.LocationCm.X, Q.LocationCm.Y) * 0.01, 0.4); });
	for (const FOsdsStreetTree& T : X.B.StreetTrees) B.Taken.Add(T.P, 0.6);
	for (const FVector2d& Door : X.B.DoorsM) B.Taken.Add(Door, 0.6);
	if (X.Cells) B.bDenseCore = X.Cells->TileFacts.Get(FName(TEXT("district:dense_core"))) >= 0.5f;
	for (const FOsdsPoi& Poi : X.Data.Pois) if (OsdsTileDetail::IsTradePlace(Poi.Kind)) B.Trade.Add(Poi.Unit * X.Side);
	B.People();
}

OsdsAssetDressing::FCounts OsdsAssetDressing::Build(const OsdsTileDetail::FContext& X)
{
	FCounts Out;
	const bool bStreets = CVarStreets.GetValueOnAnyThread() != 0;
	// A build without the CARLA art still has the racks and post boxes of the walks (built in code).
	if (CVarDressing.GetValueOnAnyThread() == 0 || (OsdsCarlaCatalog::MapEntries() == 0 && !bStreets)) return Out;
	FBuilder B(X);
	B.Band = OsdsCarlaCatalog::BandAt(X.LatDeg, X.LonDeg);
	B.Scale = FMath::Clamp(static_cast<double>(CVarDressingScale.GetValueOnAnyThread()), 0.25, 2.0);
	B.TileSeed = X.Cells ? X.Cells->TileSeed : GetTypeHash(X.Data.Id);
	if (X.Cells)
	{
		B.Facts = X.Cells->TileFacts;
		B.Season = X.Cells->Season.ToString();
	}
	else
	{
		const FOsdsPlaceRules& Rules = OsdsPlaceGraph::Rules();
		Rules.RegionFacts(X.LatDeg, X.LonDeg, B.Facts);
		Rules.Infer(B.Facts);
	}
	B.bDenseCore = B.Facts.Get(FName(TEXT("district:dense_core"))) >= 0.5f;
	// Keep clear of what already stands: the street furniture and the yard objects (furniture models) placed before.
	const TArray<FOsdsCarlaEntry>& All = OsdsCarlaCatalog::Entries();
	for (const FOsdsStreetPiece& Q : X.B.StreetPieces) (Q.bGuessed ? B.Guessed : B.Taken).Add(Q.P, Q.RadiusM);
	for (const FOsdsPropInstance& I : X.B.PropInstances)
	{
		if (!All.IsValidIndex(I.Entry) || !(All[I.Entry].bFurniture || !All[I.Entry].Where.IsEmpty())) continue;
		const FVector2d P = FVector2d(I.LocationCm.X, I.LocationCm.Y) * 0.01;
		(B.Guessed.Free(P, 0.0) ? B.Taken : B.Guessed).Add(P, 0.6); // a model of World Sense stands in its own piece
	}
	for (const FOsdsPoi& Poi : X.Data.Pois) if (OsdsTileDetail::IsTradePlace(Poi.Kind)) B.Trade.Add(Poi.Unit * X.Side);
	if (CVarWorkZones.GetValueOnAnyThread() != 0) B.WorkZones();
	// What the map knows comes before what a rule strews.
	if (OsdsCarlaCatalog::MoreOn()) B.FenceLines(true);
	if (bStreets) B.Walks();
	B.RoadSides();
	B.Gutters();
	B.FenceLines(false);
	Out = B.Counts;
	Out.Entries = B.Used.Num();
	if (Out.Pieces > 0)
	{
		UE_LOG(LogTemp, Display, TEXT("OSDS tile %d,%d: asset map dressing: %d pieces in %d groups, %d models, %d work zones, %d fence segments"),
			X.Data.Id.X, X.Data.Id.Y, Out.Pieces, Out.Groups, Out.Entries, Out.WorkZones, Out.FenceSegments);
	}
	// What the streets really got: a tile whose walks stay empty says so, and why.
	if (bStreets && Out.WalkWidths.Num() > 0)
	{
		auto List = [](const TMap<FString, int32>& Of)
		{
			FString Text;
			for (const TPair<FString, int32>& KV : Of) Text += FString::Printf(TEXT("%s%d %s"), Text.IsEmpty() ? TEXT("") : TEXT(", "), KV.Value, *KV.Key);
			return Text.IsEmpty() ? FString(TEXT("none")) : Text;
		};
		TMap<FString, int32> Before;
		for (const FOsdsStreetPiece& Q : X.B.StreetPieces) if (Q.bMapped || Q.Kind == TEXT("fire_hydrant")) Before.FindOrAdd(Q.Kind.ToString())++;
		UE_LOG(LogTemp, Display, TEXT("OSDS tile %d,%d: streets: %d upright pieces by rule; by kind: %s; from the map and hydrants: %s; open walk %.1f m in the middle, %.1f-%.1f m, %d cell sides; given up: %s; %.1f ms"),
			X.Data.Id.X, X.Data.Id.Y, Out.Upright, *List(Out.ByKind), *List(Before), Out.WalkWidths[Out.WalkWidths.Num() / 2], Out.WalkWidths[0], Out.WalkWidths.Last(), Out.WalkWidths.Num(), *List(Out.Refused), Out.WalksMs);
	}
	return Out;
}
