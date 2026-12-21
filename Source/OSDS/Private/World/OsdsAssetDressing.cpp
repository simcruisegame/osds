// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsAssetDressing.h"

#include "OsdsTrackVenue.h"

#include "Knowledge/OsdsPlaceGraph.h"
#include "Knowledge/OsdsRoadsideData.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"
#include "World/OsdsTrackDetail.h"
#include "HAL/IConsoleManager.h"

namespace
{
	TAutoConsoleVariable<int32> CVarDressing(TEXT("osds.World.AssetDressing"), 1,
		TEXT("CARLA models placed by the asset knowledge map (data/knowledge/assets/carla.json) on tiles built after the change. 1: on; 0: off."));
	TAutoConsoleVariable<int32> CVarWorkZones(TEXT("osds.World.AssetDressing.WorkZones"), 0,
		TEXT("Place experimental, inferred shoulder work zones. 0: off; 1: on."));
	TAutoConsoleVariable<float> CVarDressingScale(TEXT("osds.World.AssetDressingScale"), 1.0f,
		TEXT("Density of the asset map's dressing (0.25-2): a quality knob, 1 the map's own numbers."));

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
		FString Band;
		FString Season;
		FOsdsFactSet Facts;
		double Scale = 1.0;
		uint32 TileSeed = 0;
		FTaken Taken;
		/** Per kind: the models this tile draws (at most VariantsPerTile, picked by the tile's seed). */
		TMap<FString, TArray<int32>> Variants;
		/** Last group of each kind per ribbon side: the spacing rule. */
		TMap<FString, FVector2d> LastOfKind;
		OsdsAssetDressing::FCounts Counts;
		TSet<int32> Used;
		/** The place graph calls this tile a dense core (a mapped downtown). */
		bool bDenseCore = false;

		explicit FBuilder(const OsdsTileDetail::FContext& InX) : X(InX) {}

		bool Room() const { return X.B.PropInstances.Num() < 60000 && Counts.Pieces < MaxPiecesPerTile; }

		const TArray<int32>& PoolOf(const FString& Kind, const TArray<int32>& Candidates)
		{
			if (const TArray<int32>* Have = Variants.Find(Kind)) return *Have;
			TArray<int32> All;
			for (const int32 I : Candidates) if (OsdsCarlaCatalog::Entries()[I].Kind == Kind) All.Add(I);
			// Shuffle by the tile's seed, keep a few: variety across the country, a bounded cost per tile.
			for (int32 i = All.Num() - 1; i > 0; --i) All.Swap(i, Mix(TileSeed, GetTypeHash(Kind) + i) % (i + 1));
			if (All.Num() > VariantsPerTile) All.SetNum(VariantsPerTile);
			return Variants.Add(Kind, MoveTemp(All));
		}

		bool Clear(const FVector2d& P, double R) const
		{
			if (P.X < R || P.Y < R || P.X > X.Side - R || P.Y > X.Side - R) return false;
			if (!X.B.Roads.CanStandAt(P, FMath::Max(R, 0.3))) return false;
			const double TrackClearM = OsdsTrackVenue::SolidClearM + R;
			if (X.B.Venue.IsValid() && OsdsTrackVenue::RacingEdgeM(X.B.Roads, P, TrackClearM + 1.0) < TrackClearM) return false;
			FOsdsRoadHit Hit;
			if (X.B.Roads.FindCarriageway(P, Hit, INDEX_NONE, R + 0.3)) return false; // never in the roadway
			if (X.IsWater && X.IsWater(P)) return false;
			if (OsdsTileDetail::IsInsideBuilding(X.Data, X.Side, P)) return false;
			for (int32 k = 0; k < 4; ++k)
			{
				const double A = UE_DOUBLE_HALF_PI * k;
				if (OsdsTileDetail::IsInsideBuilding(X.Data, X.Side, P + FVector2d(FMath::Cos(A), FMath::Sin(A)) * R)) return false;
			}
			return Taken.Free(P, R);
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

		/** One group of a kind round a spot: ClusterMin..Max pieces within ClusterRM, each checked. */
		int32 Group(const TArray<int32>& Pool, const FVector2d& Spot, const FVector2d& ToRoad, const FVector2d& Along, double ZNear, bool bWalk, uint32 H)
		{
			if (Pool.IsEmpty()) return 0;
			const FOsdsCarlaEntry& Lead = OsdsCarlaCatalog::Entries()[Pool[0]];
			const int32 Pieces = Lead.ClusterMin + static_cast<int32>(Mix(H, 3u) % static_cast<uint32>(FMath::Max(1, Lead.ClusterMax - Lead.ClusterMin + 1)));
			int32 Stood = 0;
			for (int32 p = 0; p < Pieces && Room(); ++p)
			{
				const uint32 Hp = Mix(H, 100u + p);
				const int32 Entry = Pool[Hp % Pool.Num()];
				const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[Entry];
				FVector2d P = Spot;
				if (p > 0 && Lead.ClusterRM > 0.0)
				{
					// Spread along the road more than across it (a row of bags at the kerb, a pile of bales).
					P += Along * (Lead.ClusterRM * (2.0 * Unit(Mix(Hp, 1u)) - 1.0)) + ToRoad * (0.35 * Lead.ClusterRM * (2.0 * Unit(Mix(Hp, 2u)) - 1.0));
				}
				if (!Clear(P, E.RadiusM)) continue;
				const double Z = bWalk ? X.B.StandingHeightAt(P, ZNear) : (X.B.TerrainN > 0 ? X.B.TerrainHeightAt(P) : ZNear);
				if (bWalk && FMath::Abs(Z - ZNear) > 0.6) continue;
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
						if (bWalkSpot && (!bKerb || WalkM < 1.5f)) continue;
						if ((W == TEXT("verge") || W == TEXT("roadside")) && !bRural) continue;
						const TArray<int32> Candidates = OsdsCarlaCatalog::FindWhere(W, Place, Band);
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
						if (P.X < 1.0 || P.Y < 1.0 || P.X > X.Side - 1.0 || P.Y > X.Side - 1.0 || !Taken.Free(P, E.RadiusM)) continue;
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

		/** Follow the mapped fence geometry. Track cards place fences at race venues. */
		void FenceLines()
		{
			if (!X.Cells || X.B.Venue.IsValid()) return;
			FOsdsRoadside Roadside;
			if (!OsdsRoadsideData::ForTile(X.Data.Id, Roadside)) return;

			const FOsdsRoadNetwork& Roads = X.B.Roads;
			const FVector2d TileOrigin(X.Data.Id.X, X.Data.Id.Y);
			for (const FOsdsRoadsideWay& Way : Roadside.Barriers)
			{
				if (Way.Kind != TEXT("fence")) continue;
				for (int32 i = 1; i < Way.LonLat.Num(); ++i)
				{
					if (!Room() || Counts.FenceSegments >= MaxFenceSegmentsPerTile) return;
					const FVector2d A = OsdsGeo::LonLatToTile(Way.LonLat[i - 1].X, Way.LonLat[i - 1].Y) - TileOrigin;
					const FVector2d B = OsdsGeo::LonLatToTile(Way.LonLat[i].X, Way.LonLat[i].Y) - TileOrigin;
					double Start = 0.0, End = 1.0;
					if (!OsdsTrackDetail::ClipToSquare(A, B, 1.0, Start, End)) continue;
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
					const TArray<int32> Candidates = OsdsCarlaCatalog::FindWhere(TEXT("fence_line"), Place, Band);
					if (Candidates.IsEmpty()) continue;
					const int32 Entry = Candidates[GetTypeHash(Way.Id) % Candidates.Num()];
					const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[Entry];
					if (E.LengthM < 0.5) continue;
					const FVector2d Direction = (To - From) / Length;
					const double Yaw = FMath::RadiansToDegrees(FMath::Atan2(Direction.Y, Direction.X));
					for (double At = 0.0; At + E.LengthM <= Length && Room() && Counts.FenceSegments < MaxFenceSegmentsPerTile; At += E.LengthM)
					{
						const FVector2d P0 = From + Direction * At;
						const FVector2d P1 = P0 + Direction * E.LengthM;
						const FVector2d Mid = (P0 + P1) * 0.5;
						const double Clearance = bKerb ? Walk + GutterM + 0.4 : 0.4;
						if (!Clear(P0, Clearance) || !Clear(Mid, Clearance) || !Clear(P1, Clearance)) continue;
						const double Z = FMath::Min(X.B.TerrainHeightAt(P0), X.B.TerrainHeightAt(P1));
						FOsdsPropInstance& Instance = X.B.PropInstances.AddDefaulted_GetRef();
						Instance.Entry = Entry;
						Instance.LocationCm = FVector(Mid.X * 100.0, Mid.Y * 100.0, Z * 100.0 - 5.0);
						Instance.YawDeg = static_cast<float>(Yaw + E.YawDeg);
						Instance.Scale = 1.0f;
						Used.Add(Entry);
						++Counts.Pieces;
						++Counts.FenceSegments;
						Counts.ByWhere.FindOrAdd(TEXT("fence_line"))++;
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
						if (P.X < 1.0 || P.Y < 1.0 || P.X > X.Side - 1.0 || P.Y > X.Side - 1.0 || !Taken.Free(P, E.RadiusM)) continue;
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
	const bool bRuralEdge = !bKerb && Cell && Cell->Sides[FMath::Clamp(Side, 0, 1)].Edge == static_cast<uint8>(EOsdsRoadEdge::Rural);
	if (Use == TEXT("commercial") || Use == TEXT("built"))
	{
		if (bKerb) return Rb.bMajor ? TEXT("downtown") : TEXT("main_street");
		return TEXT("strip");
	}
	if (Use == TEXT("green")) return bKerb ? TEXT("park") : TEXT("rural");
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

OsdsAssetDressing::FCounts OsdsAssetDressing::Build(const OsdsTileDetail::FContext& X)
{
	FCounts Out;
	if (CVarDressing.GetValueOnAnyThread() == 0 || OsdsCarlaCatalog::MapEntries() == 0) return Out;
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
	for (const FOsdsPropInstance& I : X.B.PropInstances)
	{
		if (All.IsValidIndex(I.Entry) && (All[I.Entry].bFurniture || !All[I.Entry].Where.IsEmpty())) B.Taken.Add(FVector2d(I.LocationCm.X, I.LocationCm.Y) * 0.01, 0.6);
	}
	if (CVarWorkZones.GetValueOnAnyThread() != 0) B.WorkZones();
	B.RoadSides();
	B.Gutters();
	B.FenceLines();
	Out = B.Counts;
	Out.Entries = B.Used.Num();
	if (Out.Pieces > 0)
	{
		UE_LOG(LogTemp, Display, TEXT("OSDS tile %d,%d: asset map dressing: %d pieces in %d groups, %d models, %d work zones, %d fence segments"),
			X.Data.Id.X, X.Data.Id.Y, Out.Pieces, Out.Groups, Out.Entries, Out.WorkZones, Out.FenceSegments);
	}
	return Out;
}
