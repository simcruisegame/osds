// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "World/OsdsCrossings.h"

struct FOsdsTrackFrame;
struct FOsdsTrackSurface;

struct FOsdsTileData;

/**
 * The engineered road surface of one tile: what the tyres drive on and what
 * is drawn for every paved road. Ported from the Godot client's
 * RoadSurface.gd / Kerbs.gd (branch roads/edge-authority) and the helper's
 * road-grade.mjs chain profile, so the design and its reasons live there:
 *
 *  1. Road pieces of the tile are chained through junctions (the straightest
 *     pair joins, preferring the same name and class).
 *  2. The plan-view centreline is filleted: each mapped vertex is rounded by a
 *     circular arc tangent to both legs, so ribbons, edge lines and curbs
 *     follow curves instead of showing every chord corner. Chain ends keep
 *     their exact point and direction, so two tiles that share a road meet.
 *  3. Stations every ~2 m carry a robust Gaussian local-linear fit of the
 *     ground under the centreline (sigma 16 m, one Tukey pass), a 2 % crown,
 *     superelevation from the filleted curvature on high-speed classes, and
 *     the paved half width.
 *  4. A chain end on the tile boundary is pinned to the ground there (the
 *     tiles share their edge heights exactly), fading over 30 m, and its
 *     superelevation runs out to zero, so both tiles build the same section
 *     at the seam.
 *  5. Lower-ranked ribbons take the height of the ribbon they overlap at a
 *     junction (fading over 15 m), so there is no step under a tyre.
 *  6. Beyond the paved edge each side is a curb and gutter with a sidewalk
 *     where a mapped sidewalk runs alongside, else a paved (town) or gravel
 *     (rural) shoulder. Curbs and shoulders stop where another road's
 *     carriageway crosses them (junctions, driveways).
 *
 * Coordinates: tile metres, x east and y south from the tile's north-west
 * corner; heights in metres. R is the right-hand normal of the station
 * direction (x east / y south makes (-T.y, T.x) the driver's right).
 */

enum class EOsdsRoadEdge : uint8
{
	Rural = 0,   // gravel shoulder
	Town = 1,    // built-up street without a mapped sidewalk: a paved edge
	Kerb = 2,    // curb, gutter and sidewalk
};

struct FOsdsRibbonStation
{
	FVector2d C = FVector2d::ZeroVector;   // centreline point
	FVector2d T = FVector2d(1.0, 0.0);     // unit tangent (station direction)
	FVector2d R = FVector2d(0.0, 1.0);     // unit right normal
	double S = 0.0;                        // station along the chain, m
	double Z = 0.0;                        // profile height at the centre
	double E = 0.0;                        // superelevation (+ lowers the R side)
	double HalfW = 4.0;                    // paved half width
	double HL = 0.0, HC = 0.0, HR = 0.0;   // carriageway heights at -HalfW, 0, +HalfW
	double HQL = 0.0, HQR = 0.0;           // ... and at -HalfW/2, +HalfW/2 (junctions snap all five)
	int8 Travel = 0;                       // +1 one-way along S, -1 against, 0 two-way
	bool bBridge = false;                  // on a mapped bridge: the profile spans the gap, the ground is not raised
	int8 Level = 0;                        // the map's level here: 1 and more on a bridge, 0 the ground, under 0 below it (OsdsCrossings)
	bool bFreeway = false;                 // a motorway's main lanes (FOsdsRoadRow::bFreeway)
	double LiftM = 0.0;                    // how far OsdsCrossings raised the road here; the heights above have it in them
	int8 MapLanes = 0;                     // travel lanes the map gives here (FOsdsRoadRow::Lanes), 0 not known

	/** Height across the carriageway at signed lateral L (five-point piecewise linear). */
	double Height(double L) const
	{
		const double U = FMath::Clamp(L / FMath::Max(HalfW, 0.01), -1.0, 1.0) * 2.0;
		if (U < -1.0) return FMath::Lerp(HQL, HL, -U - 1.0);
		if (U < 0.0) return FMath::Lerp(HC, HQL, -U);
		if (U < 1.0) return FMath::Lerp(HC, HQR, U);
		return FMath::Lerp(HQR, HR, U - 1.0);
	}
	double Column(int32 Index) const { return Index == 0 ? HL : Index == 1 ? HQL : Index == 2 ? HC : Index == 3 ? HQR : HR; }
	double& Column(int32 Index) { return Index == 0 ? HL : Index == 1 ? HQL : Index == 2 ? HC : Index == 3 ? HQR : HR; }
	static double ColumnOffset(int32 Index) { return (Index - 2) * 0.5; } // times HalfW
};

/** One side of a ribbon beyond the paved edge, per station. */
struct FOsdsRibbonSide
{
	TArray<EOsdsRoadEdge> Edge;
	TArray<float> SidewalkM;               // sidewalk width behind the curb (kerb stations)
	TArray<uint8> Cut;                     // 1 where another carriageway crosses this side
	/** 1 where the other half of a divided road faces this side: the median's, where nobody parks. Empty where none does. */
	TArray<uint8> Divided;
	/** A raised median begins at this side (OsdsMedians::Find; all empty where none does), per station: metres to the
	 *  facing carriageway's paved edge (0: no median here), that edge's height and its ribbon. */
	TArray<float> MedianM;
	TArray<float> MedianFarH;
	TArray<int32> MedianRibbon;
	/** ... and the planted share of its half width, 0 (paved from kerb to kerb) to 1 (planted up to the kerb's top), per station
	 *  (OsdsMedians::Dress). Empty: by its width alone. */
	TArray<float> MedianBed;
	/** 1 where a flush town edge meets paving, not soil (OsdsMedians::PaveVerges): the strip past it is drawn as that paving. */
	TArray<uint8> PavedVerge;
	double MedianAt(int32 I) const { return MedianM.IsValidIndex(I) ? MedianM[I] : 0.0; }
	bool PavedVergeAt(int32 I) const { return PavedVerge.IsValidIndex(I) && PavedVerge[I] != 0; }
};

struct FOsdsRibbon
{
	FString Class;
	FString Name;
	/** The route number as map text ("I-95", "US 1"); empty when the road has none. */
	FString Ref;
	int32 Rank = 0;
	bool bMajor = false;
	bool bService = false;
	/** Mapped surface=unpaved (gravel, dirt): drawn in gravel, no paint. */
	bool bUnpaved = false;
	/** A race track's surface (OpenStreetMap highway=raceway): no traffic, no street furniture, no kerbs or
	 *  sidewalks, no stop lines; a curated track's width and banking (OsdsTracks). */
	bool bTrack = false;
	/** A track's pit lane or pit road, by its mapped name: flat, at most the pit width. */
	bool bPit = false;
	/** On a banked oval, a raceway ribbon that is not the lap (a pit lane, a pit connector, a road course): the
	 *  oval owns the racing surface, so this one lies just under it there. Only with osds.World.OvalRules. */
	bool bYieldsToOval = false;
	/** Some of it lies on a banked oval's ground (its racing surface or apron) and takes the oval's height there. */
	bool bOnOval = false;
	bool bStartOnBoundary = false;
	bool bEndOnBoundary = false;
	TArray<FOsdsRibbonStation> St;
	FOsdsRibbonSide Sides[2];        // 0: left (-R), 1: right (+R)

	/** Height of the carriageway at station i and signed lateral offset L (clamped to the paved width). */
	double CarriagewayHeight(int32 I, double L) const;
	double Length() const { return St.Num() ? St.Last().S - St[0].S : 0.0; }
};

/**
 * US default lane layout of a carriageway (MUTCD markings as LaneMarkings.gd):
 * the markings and the car's spawn pose share it, so a car placed "in the
 * right lane" sits between the lines that are drawn.
 */
namespace OsdsLanes
{
	/** Lane width (m) by road class. */
	OSDS_API double LaneWidthM(const FString& Class);
	/** Parallel parking lanes (m) on the station's left (-R) and right (+R) sides; 0 where there are none. */
	struct FParking
	{
		double Left = 0.0;
		double Right = 0.0;
		/** The travel lanes the map gives (both ways on a two-way road); 0 not known. */
		int32 MapLanes = 0;
	};
	/** Narrowest lanes a one-way road is given: this wide, with OneWaySpareM over (as the two-lane rule always was). */
	inline constexpr double NarrowLaneM = 2.75;
	inline constexpr double OneWaySpareM = 0.6;
	/** The other half of a divided road is looked for this far from the paved edge (as OsdsMedians::MaxGapM: wider ground
	 *  is a park's, and streets along a park do have parking on its side; estimate). */
	inline constexpr double DividedGapM = 15.0;

	/**
	 * Built-up streets (a curb or a town edge) with room keep a 2.4 m (8 ft)
	 * parallel parking lane at the edge (MUTCD 3B.19, NACTO): a two-way street on
	 * both sides when 10.8 m or wider, a one-way street on both sides from 7.8 m
	 * or on one side (the driver's right first) from 5.4 m. Arterials and above,
	 * and rural roads, have none. The kerb flags mean "built-up edge" where cars may stand.
	 * MapLanes (0: not known): where that many lanes of a one-way road would not fit beside the parked cars, there are
	 * fewer or none. A two-way road keeps its parking: its lanes are drawn and driven by the width alone.
	 */
	OSDS_API FParking Parking(const FString& Class, double HalfW, int32 Travel, bool bKerbLeft, bool bKerbRight, int32 MapLanes = 0);
	/**
	 * The parking at station I of a ribbon, HalfW its half width there. Paint, parked cars, traffic and wear all ask
	 * this one: a built-up edge, but never the median side of a divided road, and a one-way road's mapped lanes fit.
	 */
	OSDS_API FParking Parking(const FOsdsRibbon& Ribbon, int32 I, double HalfW);
	/** Lanes on a one-way carriageway with Travelled metres between its parked cars or edges: one or two, or the map's count where it is more and fits. */
	OSDS_API int32 OneWayLanes(double Travelled, int32 MapLanes);

	/**
	 * A stop line stands this far (m) before the crossing carriageway's edge: the
	 * crosswalk's 1 m setback and 10 ft depth, then 4 ft (MUTCD 3B.16: a stop line 4 ft
	 * in advance of a crosswalk).
	 */
	inline constexpr double StopLineSetbackM = 1.0 + 3.05 + 1.2;

	/**
	 * Whether an approach on a road of this rank stops where a road of CrossRank crosses,
	 * at a junction without signals: a stop sign on the minor road; between equal roads
	 * that are not major roads, an all-way stop.
	 */
	inline bool ApproachStops(int32 Rank, bool bMajor, int32 CrossRank) { return CrossRank > Rank || (CrossRank == Rank && !bMajor); }

	/** Signed lateral offset (m, + to the driver's right) of the rightmost travel lane's centre. */
	OSDS_API double RightLaneCentreM(const FString& Class, double HalfW, int32 Travel, const FParking& Parking = FParking());

	/**
	 * The travel lanes a driver has in one direction, as the markings draw them: how many
	 * and how wide (m). Travel and Parking as RightLaneCentreM; lane k from the right lies
	 * k widths to the driver's left of RightLaneCentreM.
	 */
	OSDS_API void TravelLanes(const FString& Class, double HalfW, int32 Travel, const FParking& Parking, int32& OutCount, double& OutWidthM);
}

/** Cross-section geometry beyond the paved edge (metres). */
namespace OsdsRoadSection
{
	inline constexpr double Crown = 0.02;            // normal crown, AASHTO 1.5-2 %
	inline constexpr double GutterM = 0.45;          // 18 in gutter pan
	inline constexpr double GutterDropM = 0.035;     // pan slopes to the curb face
	inline constexpr double CurbFaceM = 0.15;        // 6 in exposed face
	inline constexpr double CurbBatterM = 0.02;
	inline constexpr double CurbTopM = 0.15;
	inline constexpr double SidewalkSlope = 0.02;    // sidewalks drain to the street
	inline constexpr double DefaultSidewalkM = 1.8;
	inline constexpr double TownEdgeM = 0.5;
	inline constexpr double TownEdgeDropM = 0.03;
	inline constexpr double RuralShoulderM = 1.2;
	inline constexpr double RuralShoulderDropM = 0.05;
	/** From the carriageway's edge to the back of what is built beside it: the kerb's top, the paved edge or the gravel shoulder. */
	inline constexpr double EdgeWidthM(EOsdsRoadEdge Edge)
	{
		return Edge == EOsdsRoadEdge::Kerb ? GutterM + CurbBatterM + CurbTopM : Edge == EOsdsRoadEdge::Rural ? RuralShoulderM : TownEdgeM;
	}
	inline constexpr double SkirtM = 0.3;            // outer skirt that hides the ground edge
	inline constexpr double StationStepM = 2.0;

	/**
	 * Broken pavement edges (#129): how far the drawn edge may wander about the ribbon's edge (metres),
	 * by road class. Shading only (ADR 0006): the mesh, collision and Seams keep the true line.
	 * Better-built roads hold a truer edge: freeways have wide, machine-laid paved shoulders, local
	 * streets ravel and break. No standard gives these numbers; all are (estimate).
	 */
	inline double EdgeBreakM(const FString& Class)
	{
		if (Class.StartsWith(TEXT("motorway")) || Class.StartsWith(TEXT("trunk"))) return 0.09;   // (estimate)
		if (Class.StartsWith(TEXT("primary")) || Class.StartsWith(TEXT("secondary"))) return 0.15; // (estimate)
		if (Class == TEXT("service") || Class == TEXT("track")) return 0.28;                      // (estimate)
		return 0.22;                                                                              // (estimate)
	}
	/** UV0.x of a road-mesh vertex nowhere near a paved edge (asphalt: far inside; concrete: far out). */
	inline constexpr double EdgeFarInM = -100.0;
	inline constexpr double EdgeFarOutM = 100.0;
}

/**
 * A turnaround mapped as a small closed ring (a cul-de-sac bulb, a loop around
 * a tiny island): a constant-width ribbon cannot follow a 5 m radius, and the
 * real thing is a paved disc, so it is built as one. Outline: the ring's convex
 * hull pushed out by the road's half width.
 */
struct FOsdsRoadPad
{
	FVector2d Centre = FVector2d::ZeroVector;
	TArray<double> Radii;        // outline radius at uniform angles from +x
	double Height = 0.0;
	int32 Rank = 2;
	FString Name;

	double RadiusAt(const FVector2d& P) const;
	bool Contains(const FVector2d& P, double Margin = 0.0) const { return FVector2d::Distance(P, Centre) <= RadiusAt(P) + Margin; }
	FVector2d OutlinePoint(int32 K) const;
};

/** Query result for a point on a ribbon's carriageway. */
struct FOsdsRoadHit
{
	int32 Ribbon = INDEX_NONE;
	int32 Station = INDEX_NONE;   // segment start
	double T = 0.0;               // along the segment
	double Lateral = 0.0;         // signed, + toward R
	double HalfW = 0.0;
	double Height = 0.0;
	double Along = 0.0;           // residual along the road beyond a clamped segment end
};

/**
 * A road end on a tile edge as one tile built it: the seam contract. A tile
 * built later snaps its matching road ends to its resident neighbours'
 * contracts (point, direction, width and the three carriageway heights), so
 * both sides of a seam share one cross-section whichever tile came first.
 * Positions are in the receiving tile's metres when passed to Build().
 */
struct FOsdsSeamEnd
{
	FVector2d P = FVector2d::ZeroVector;
	FVector2d T = FVector2d(1.0, 0.0);
	double HalfW = 0.0;
	double HL = 0.0, HC = 0.0, HR = 0.0;
	bool bBridge = false; // the road ends on this seam as a bridge deck: the tile across continues the deck
	/** The centre line's grade at the seam, rising toward the seam (dZ per metre outward from the tile that built it). */
	double Grade = 0.0;
	bool bHasGrade = false;
	bool bTrack = false; // a race track's own road
};

/** How a tile's road ends meet the ends its neighbours have on the shared edges (FOsdsRoadNetwork::CheckSeams). */
struct FOsdsSeamCheck
{
	int32 Met = 0;                 // roads that meet
	TArray<FOsdsSeamEnd> AloneOwn, AloneNeighbour; // ends with no road across
	double WorstStepM = 0.0;       // the largest height difference at a middle or an edge
	double WorstWidthM = 0.0;      // the largest difference of width
	FVector2d WorstP = FVector2d::ZeroVector;
};

/** A piece of a mapped race track's middle line that lies past this tile's edge (OsdsTrackVenue::RacingNextDoor), in this tile's metres. */
struct FOsdsRacingStrip
{
	FVector2d A = FVector2d::ZeroVector;
	FVector2d B = FVector2d::ZeroVector;
	double HalfW = 6.0;
	bool bPit = false;

	/** Metres from P to the strip's paved edge; under 0 on it. */
	OSDS_API double EdgeM(const FVector2d& P) const;
};

class OSDS_API FOsdsRoadNetwork
{
public:
	/** Build every drivable ribbon of a tile. TileSizeM is the session's tile size. */
	void Build(const FOsdsTileData& Tile, double TileSizeM, const TArray<FOsdsSeamEnd>& NeighbourEnds = TArray<FOsdsSeamEnd>());

	/** This tile's road ends on its edges, in its own metres. */
	void CollectSeamEnds(TArray<FOsdsSeamEnd>& Out) const;
	/** Two tiles' ends on their shared edges, both in one tile's metres. */
	static FOsdsSeamCheck CheckSeams(const TArray<FOsdsSeamEnd>& Own, const TArray<FOsdsSeamEnd>& Neighbour);

	TArray<FOsdsRibbon> Ribbons;
	/** One line per bridge span the clearance rule lifted or de-decked in this build (also logged as "OSDS BRIDGE"). */
	TArray<FString> BridgeChanges;
	/** Every place two ribbons cross in plan, and which goes over (OsdsCrossings; empty with osds.World.Crossings 0). */
	TArray<FOsdsCrossing> Crossings;
	/** Whether ribbon A at station SA (m) and ribbon B at SB are the two roads of an over-and-under crossing: they never join there. */
	bool SeparatedAt(int32 A, double SA, int32 B, double SB) const;
	TArray<FOsdsRoadPad> Pads;
	double TileSizeM = 0.0;
	int32 NumContractedEnds = 0;
	int32 NumVenueCuts = 0;              // street spans cut off an oval's racing surface (the paved-join rule)
	bool bOvalRules = false;             // osds.World.OvalRules when this network was built, or bOneGround
	bool bOneGround = false;             // the Seam Web resolves this Tile's tracks (osds.World.SeamWeb.Tracks): what yields is cut at the lap's edge
	/** The race track in the tiles next door, within RacingNextDoorM of this one: its surface can reach over this tile's edge, and no
	 *  ribbon here knows it. The tile builder sets it after Build. */
	TArray<FOsdsRacingStrip> RacingNextDoor;
	static constexpr double RacingNextDoorM = 40.0; // more than SolidClearM (18 m) and a track's half width (8 m)

	/**
	 * The ribbon whose carriageway covers P (expanded by Margin), the highest
	 * where several do; ExcludeRibbon is skipped. Returns false off every carriageway.
	 */
	/** The highest carriageway (ribbon or junction pad) under P. With NearZ and MaxDz set, only a
	 *  surface within MaxDz of NearZ counts: a deck over the road, or the road under a deck, is not
	 *  the same road level; MaxDzToDeck is the limit when the surface found is a bridge deck. */
	bool FindCarriageway(const FVector2d& P, FOsdsRoadHit& OutHit, int32 ExcludeRibbon = INDEX_NONE, double Margin = 0.0, int32 MinRank = MIN_int32,
		double NearZ = TNumericLimits<double>::Max(), double MaxDz = TNumericLimits<double>::Max(), double MaxDzToDeck = TNumericLimits<double>::Max()) const;

	/**
	 * Whether a pole, mast, post, trunk or wall may stand at P: not on any carriageway (ribbon or
	 * junction pad, at any level) nor within MarginM of its edge. Its own road's half width is not
	 * enough: the spot may lie in a junction mouth, a side street, the other half of a divided road or
	 * a slip road (the "columns on roads" of the 2026-12-13 playtest). Every placer asks it.
	 * With bOffTileEdge, also not outside the tile nor within 1.2 m of its edge: the tile's map
	 * stops at the edge, so a road that runs along the seam in the next tile is not known here
	 * (street lights 4 m beyond the edge stood in the neighbour's road in the Bronx and Miami Beach).
	 * OSDS_NO_STAND_RULE=1 turns the rule off (always true), for before/after counts.
	 */
	bool CanStandAt(const FVector2d& P, double MarginM = 0.3, bool bOffTileEdge = true) const;
	/**
	 * Whether P lies on a race track's surface or pit road, or within MarginM of its edge: this tile's own, or one that reaches over
	 * from the next tile (RacingNextDoor). Nothing solid may stand there. CanStandAt asks the same with the streets; a builder that
	 * has its own rule for streets asks this. NearZ and MaxDz: only a surface that near in height.
	 */
	bool OnRacingSurface(const FVector2d& P, double MarginM = 0.0, double NearZ = 0.0, double MaxDz = TNumericLimits<double>::Max()) const;
	/** ... only the part from the next tile. */
	bool OnRacingNextDoor(const FVector2d& P, double MarginM = 0.0) const;
	static bool StandRuleOn();

	/** Nearest ribbon station segment to P within Reach (any lateral), for terrain conditioning and placement. */
	bool FindNearest(const FVector2d& P, double Reach, FOsdsRoadHit& OutHit, int32 ExcludeRibbon = INDEX_NONE) const;

	/** Every ribbon segment whose station centres pass within Reach of P (bins). */
	void GatherSegments(const FVector2d& P, double Reach, TArray<TPair<int32, int32>>& Out) const;
	/**
	 * Whether a bridge parapet stands along ribbon RibbonIndex's Edge (-1 left, +1 right) from
	 * station I to I + 1: not where that line runs inside another carriageway at the deck's level
	 * (the deck from 0.7 m under to 2.5 m over it: a merge gore, a crossing at grade), where it would be a
	 * wall across that road. OsdsBridges builds by it; World.RoadOverlaps checks by it.
	 */
	bool ParapetAt(int32 RibbonIndex, int32 I, int32 Edge) const;
	/** Whether the deck's slab (its underside) stands from station I to I + 1: not over a road within 2.5 m under it. */
	bool DeckUndersideAt(int32 RibbonIndex, int32 I) const;
	/** Neither ParapetAt nor DeckUndersideAt finds a road at the deck's level at lateral Frac x HalfW (+ OutM outward) . */
	bool DeckFaceClear(int32 RibbonIndex, int32 I, double Frac, double OutM) const;

	/** The bridge rule (parapets and slab left out over a road at the deck's level): off with OSDS_NO_BRIDGE_RULE=1, for before/after numbers. */
	static bool BridgeRuleOn();

	/** Project P onto segment (Ribbon, I..I+1). */
	FOsdsRoadHit Project(int32 RibbonIndex, int32 I, const FVector2d& P) const;
	/** Five carriageway columns, with folded offset points corrected before triangulation. */
	static void BuildRibbonColumns(const FOsdsRibbon& Ribbon, TArray<FVector2d> (&Columns)[5]);

	/** Outer lateral extent (from the centre) and height of a ribbon side's last surface point at station i. */
	void OuterEdge(int32 RibbonIndex, int32 I, int32 Side, double& OutLateral, double& OutHeight) const;

	/** Lowest surface height of a station's full cross-section. */
	double LowestSurface(int32 RibbonIndex, int32 I) const;

	/** Inside a banked oval's bottom edge (OsdsTracks::ApronAt): the height the ground takes there and how much. */
	bool OvalApronAt(const FVector2d& P, double& OutZ, double& OutWeight) const;
	/** Outside a banked oval's top edge (OsdsTracks::ShelfAt; only with osds.World.OvalShelf 1): the ground's height and how much. */
	bool OvalShelfAt(const FVector2d& P, double& OutZ, double& OutWeight) const;
	/** Outside a banked oval's top edge (OsdsTracks::TopEdgeAt): that edge's height, how far past it P lies, and the
	 *  racing surface's half width. The same in every tile. */
	bool OvalTopEdgeAt(const FVector2d& P, double& OutZ, double& OutPastM, double& OutHalfM) const;
	/** Where an oval owns the ground (the paved-join rule): -1 not near it, or osds.World.OvalRules is off; 0 its racing surface, 1 its apron
	 *  (inside the bottom edge, up to the apron hold). */
	int32 OvalGround(const FVector2d& P) const;
	/** The height a ribbon takes at P on or beside the oval (its racing surface, a yielding ribbon just under it,
	 *  or the apron's ground) and how fully; false where the oval does not reach. */
	bool OvalTakeAt(const FOsdsRibbon& Ribbon, const FVector2d& P, double& OutZ, double& OutWeight) const;

	/** Stats for logs and tests. */
	int32 NumStations() const;

	static int32 ClassRank(const FString& Class);
	static bool IsDrivableClass(const FString& Class);
	static bool IsMajorClass(const FString& Class);

	/** The banked oval this tile lies on, or null. Set wherever OvalApronAt answers true. */
	const FOsdsTrackFrame* GetOvalFrame() const { return OvalFrame.Get(); }

private:
	friend struct FOsdsTilePacker; // OsdsSavedTiles: every member is kept, or found again
	/** For a network read from the disk: the oval's frame and surface again, from the track lists. False where they are gone. */
	bool TakeOval(bool bThere, const FIntPoint& Tile);
	bool FindCarriagewayAtHeight(const FVector2d& P, FOsdsRoadHit& OutHit, int32 ExcludeRibbon, double Margin, int32 MinRank,
		double NearZ, double MaxDz, double MaxDzToDeck, TFunctionRef<TOptional<double>(const FOsdsRoadHit&)> HeightAt) const;
	static constexpr double BinM = 16.0;
	/** The join pass only: a race track's end on a Seam reaches on this far for FindCarriagewayAtHeight
	 *  (the track goes on in the next tile; a road course's end section leans across the seam over it). */
	double OpenEndReachM = 0.0;
	/** A banked oval in this tile: its frame and its one surface (OsdsTracks::SurfaceFor), for the ground. */
	TSharedPtr<const FOsdsTrackFrame> OvalFrame;
	TSharedPtr<const FOsdsTrackSurface> OvalSurface;
	TMap<FIntPoint, TArray<TPair<int32, int32>>> Bins; // (ribbon, segment start)
	void AddToBins(int32 RibbonIndex);
	/** Finds the crossings, decides over, under or join, and raises a deck that is too low over the road under it (OsdsCrossings.cpp). */
	void ResolveCrossings();
	TArray<TArray<int32>> CrossingsOf; // per ribbon: its over-and-under crossings
	/** Fills FOsdsRibbonSide::Divided. */
	void MarkDivided();
	/** After its joins, put a ribbon back on the oval's one surface where it lies on it (bOneGround only). */
	void TakeOvalAgain(FOsdsRibbon& Ribbon) const;
};
