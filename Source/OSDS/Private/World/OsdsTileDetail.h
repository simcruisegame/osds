// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/PlatformTime.h"
#include "World/OsdsTileBuilder.h"

struct FOsdsTileData;
struct FOsdsTileContext;
namespace OsdsSeamWeb { struct FInputs; }
namespace OsdsTileDetail { class FGroundPlan; }

/**
 * Detail built on top of a tile's terrain and roads: building recipes, palms
 * and street lights. Pure functions of the tile data, run on the tile build's
 * worker thread like the rest of OsdsTileBuilder.
 *
 * Everything here is light geometry whose look comes from the building
 * material (OsdsSurfaceKind in UV1): a facade is a handful of quads, the
 * windows, stucco and neon are drawn by the shader (docs/unreal-architecture.md,
 * "World detail").
 */
namespace OsdsTileDetail
{
	/** Regional character of the buildings at a place. */
	enum class EBuildingStyle : uint8
	{
		Generic,
		/** The Miami Beach Architectural District (National Register, 1979): 1930s-40s Art Deco and MiMo. */
		MiamiBeachDeco,
	};

	OSDS_API EBuildingStyle StyleForPlace(double LatDeg, double LonDeg);

	/** Where coconut palms (Cocos nucifera) grow outdoors in the US: South Florida's coasts and the Keys, Hawaii. */
	OSDS_API bool IsCoconutPalmRegion(double LatDeg, double LonDeg);

	struct FContext
	{
		const FOsdsTileData& Data;
		FOsdsTileBuild& B;
		double Side = 0.0;        // tile size, m
		double LatDeg = 0.0;      // tile centre
		double LonDeg = 0.0;
		/** Land cover at a point (tile metres). */
		TFunction<bool(const FVector2d&)> IsVegetation;
		TFunction<bool(const FVector2d&)> IsPavedPath;
		TFunction<bool(const FVector2d&)> IsWater;
		/** The tile's context record (climate, species, per-segment roadside); null in old callers. */
		const FOsdsTileContext* Cells = nullptr;
		/** The tile's aerial photograph (zoom 14, this tile one of its 4 x 4 cells); null: none. */
		const FOsdsAerialImage* Aerial = nullptr;
		/** This tile alone in its sharp source photograph (OsdsGroundSkin), for the roofs; null: none here yet. */
		const FOsdsAerialImage* RoofPhoto = nullptr;
		OsdsSeamWeb::FInputs* Web = nullptr;
		/** Who owns the ground (GroundPlan); set once the buildings stand. */
		TSharedPtr<const FGroundPlan> Plan;
	};

	/** Roof shapes with reliable mapped support in the procedural building mesh. */
	enum class EBuildingRoofForm : uint8 { Unspecified, Flat, Gabled, Hipped };
	OSDS_API EBuildingRoofForm BuildingRoofFormFromFact(FName RoofFact);

	/** A roof rectangle in a footprint's own frame (m): U0..U1 along the frame's U axis, V0..V1 along V. */
	struct FRoofWing
	{
		double U0 = 0.0, U1 = 0.0, V0 = 0.0, V1 = 0.0;
	};

	/**
	 * The wings of a footprint that does not fill its box (an L, a T, a house with a garage wing):
	 * the largest rectangle inside the outline first (the main roof), then the largest rectangles
	 * of what is left, each with a short side of MinSideM or more and at least a twelfth of the
	 * outline's area. Rectangles are axis-aligned in the frame (U, V), found on a grid of CellM.
	 * A later wing is lengthened into the ground already covered by half its own width at most:
	 * a gable of the same pitch meets the main roof's slope there, so the two roofs join in a valley.
	 * Empty when no rectangle qualifies.
	 */
	OSDS_API void RoofWings(const TArray<FVector2d>& RingM, const FVector2d& U, const FVector2d& V, TArray<FRoofWing>& OutWings,
		double CellM = 0.25, double MinSideM = 3.0, int32 MaxWings = 4);

	/**
	 * A roof's colour seen from above: the median of the photograph's pixels well inside the
	 * footprint (half a pixel in from its outline, so walls and shadows at the edge stay out),
	 * linear, clamped to the albedo range of roofs (luminance 0.04-0.60, saturation 0.45 at most).
	 * False when there is no photograph or under 6 pixels fall inside.
	 */
	OSDS_API bool RoofColourFromAerial(const FContext& Context, const TArray<FVector2d>& RingM, FLinearColor& OutColour);
// Measured aerial first, then a mapped hex or recognized name (named colours are approximations), then the supplied palette.
	OSDS_API FLinearColor ResolveRoofColour(const FContext& Context, const TArray<FVector2d>& RingM, const FString& Mapped, bool bAllowAerial, const FLinearColor& Fallback);

	/**
	 * Where a wall's window grid stops (m, absolute height): at the top of the last storey whose
	 * glass ends BandMinM or more under the wall's top (the shader draws glass from 0.95 m to
	 * Storey - 0.68 m above each storey's floor; a shop's ground storey to Storey - 0.45 m). The
	 * wall above it is a plain band: no window row is ever cut by the roof line. Never above WallTop.
	 */
	OSDS_API double FacadeGridTop(double GroundZ, double WallTop, double Storey, bool bShopFront, double BandMinM = 0.4);

	/** Off: the old facades (the grid to the wall top), for the tests' before/after counts. */
	OSDS_API extern bool bFitFacadeGrid;

	/** What a building's walls are built of (OsdsWallMaterial), from its data, else the rules. */
	struct FWallMaterialInput
	{
		double LatDeg = 0.0, LonDeg = 0.0;
		double HeightM = 0.0, AreaM2 = 0.0;
		FString Use;              // the footprint's class (Overture/OSM: house, commercial, industrial ...)
		FName MaterialFact;       // the strongest material:* fact (OSM building:material, Wikidata P186), or none
		FName Region, Climate;    // region:* and climate:* facts, or none
		bool bBefore1945 = false, bAfter1975 = false;
		/** USACE NSI construction class (wood, masonry, steel, manufactured, concrete; modeled per census block), or empty. */
		FString Construction;
		int32 YearBuilt = 0;       // 0: not known
		bool bTileRoofSeen = false; // the aerial photograph shows a clay-red roof
		bool bHouse = false, bMainStreet = false, bDowntown = false, bCurtain = false, bDeco = false, bTower = false;
		uint32 Hash = 0;
	};
	OSDS_API int32 WallMaterialFor(const FWallMaterialInput& In, bool* bOutFromData = nullptr);

	/** How a region builds (wall materials, foundation heights): from the region and climate facts, else latitude and longitude. */
	enum EBuildingBand : int32 { North, South, Dry, Tropic, Wet };
	OSDS_API int32 BuildingBand(const FWallMaterialInput& In);

	/** Off: every wall plain render (the look before wall materials), for an A/B and the tests. */
	OSDS_API extern bool bWallMaterials;

	/** Footprints extruded by the place's recipe into the Building layer. */
	OSDS_API void BuildBuildings(const FContext& Context);

	/** Coconut palms on the parks and lawns of the palm region, as instances (FOsdsTileBuild::PalmInstances). */
	OSDS_API void BuildPalms(const FContext& Context);

	/** Number of palm meshes the instances choose from. */
	inline constexpr int32 PalmVariants = 6;
	struct FPalmDimensions { double RadiusM; double HeightM; };
	/** The radius from the trunk and height of a scaled palm, including its lean and fronds. */
	FPalmDimensions PalmDimensions(int32 Variant, double Scale);

	/** One palm variant at the origin (cm), leaning toward +X: trunk (building material kinds) and fronds (foliage). */
	OSDS_API void BuildPalmVariant(int32 Variant, FOsdsMeshData& Trunk, FOsdsMeshData& Fronds);

	/**
	 * Where street lights stand along a street. The map decides where it can: mapped lamps
	 * (OpenStreetMap highway=street_lamp) stand where they are mapped and a road that has them
	 * gets no others; lit=no means none. Else by the road's class and whether the place is built
	 * up, after US city lighting standards (numbers and their sources in StreetLightPlan).
	 */
	enum class EStreetLightPattern : uint8
	{
		None,
		MappedOnly,   // the road's own mapped lamps and no others
		Junctions,    // one at each intersection, and a mid-block row on one side
		OneSide,      // a row on one side
		Staggered,    // a row on each side, half a spacing apart
	};
	struct FStreetLightPlan
	{
		EStreetLightPattern Pattern = EStreetLightPattern::None;
		double SpacingM = 0.0;   // between poles of one side
		double PoleM = 0.0;
		bool bPostTop = false;   // a lantern on the pole's top, not an arm over the road
	};
	struct FStreetLightInput
	{
		FString Class;
		bool bBuiltUp = false;   // either edge is a town edge or a curb
		bool bLitMapped = false; // the road has a lit=* tag
		bool bLit = false;       // ... and it is not "no"
		int32 MappedLamps = 0;   // street lamps mapped along this road in the tile
		double LengthM = 0.0;    // the road's length in the tile
		double WidthM = 0.0;     // paved width
		bool bDeco = false;      // the Miami Beach Architectural District
	};
	OSDS_API FStreetLightPlan StreetLightPlan(const FStreetLightInput& In);

	/** Street lights of the tile by StreetLightPlan (Props), with their lamp points for the night light pool. Never in a carriageway, a building or water. */
	OSDS_API void BuildStreetLights(const FContext& Context);
	/** Roadside grass and bushes from the CARLA catalogue: both sides of the public roads, on vegetated
	 *  ground (never a carriageway, water or paving), thicker in wet climates, sparse in dry ones. */
	OSDS_API void BuildCarlaVerges(const FContext& Context);
	/**
	 * The close-up ground scatter, drawn within 40 m of the camera: grass tufts (green where the
	 * aerial photograph is green, short dry grass where it is brown or the band is dry), pebbles on
	 * bare soil and sand, a few low shrubs, and rushes at the water's edge. Read from the ground mask
	 * and the photograph, so it works at any place. Returns the instances added.
	 */
	OSDS_API int32 BuildGroundScatter(const FContext& Context);

	/**
	 * Promenades: a low stone seawall where a mapped footway runs along sand (the beach
	 * side), and benches and lamp posts along footways 3 m and wider (Props; lamps join the
	 * night light pool).
	 */
	OSDS_API void BuildPromenades(const FContext& Context);

	/**
	 * A US stop sign (MUTCD R1-1): a 30 in red octagon with a white border and STOP, its
	 * bottom 7 ft above the ground (urban), on a galvanised square post at BaseM (tile
	 * metres, ground at GroundZM), the face toward Facing (the approaching drivers).
	 */
	OSDS_API void AddStopSign(FOsdsMeshData& Props, const FVector2d& BaseM, double GroundZM, const FVector2d& Facing);

	/** Albedo caps (luminance) for weathered exterior paint: walls, trim, concrete towers. */
	inline constexpr float MaxWallAlbedo = 0.75f;
	inline constexpr float MaxTrimAlbedo = 0.80f;
	inline constexpr float MaxTowerAlbedo = 0.55f;
	/** A colour scaled down (hue kept) so its luminance is at most Max. */
	OSDS_API FLinearColor WeatheredPaint(const FLinearColor& Colour, float Max = MaxWallAlbedo);

	/** How a named place signs its building: 0 none, 1 painted letters, 2 neon letters; a hotel ranks first on its building. */
	struct FSignStyle
	{
		int32 Rank = 0;       // 0: no sign; 3 hotel, 2 bar or club, 1 shop, restaurant, office
		bool bNeon = false;
		bool bHotel = false;
	};
	OSDS_API FSignStyle SignStyleFor(const FString& PoiKind);

	/**
	 * The words on a place's sign from its map name: the branch or location tail
	 * ("Cardozo Hotel South Beach" -> "CARDOZO", "Mercato Di Mare - Ocean Drive" ->
	 * "Mercato Di Mare"); hotels in capitals without "Hotel". Empty when nothing is left.
	 */
	OSDS_API FString SignText(const FString& Name, bool bHotel);

	/**
	 * Footprint corner rounding (Streamline Moderne): convex corners of street fronts become
	 * quarter arcs. Ring in metres, Sign the winding (+1/-1), Front per edge. Out: the new ring,
	 * per new edge its source edge (or INDEX_NONE on an arc).
	 */
	OSDS_API void RoundCorners(const TArray<FVector2d>& Ring, double Sign, const TArray<bool>& Front, const TArray<bool>& Keep,
		double MaxRadiusM, TArray<FVector2d>& OutRing, TArray<int32>& OutSource);

	/**
	 * Race track clearance for buildings. TrackEdgeDistance: metres from the paved edge of the
	 * nearest race track ribbon (FOsdsRibbon::bTrack, its stations off bridges) to a footprint
	 * (tile metres); negative when the surface reaches inside it; very large with no track.
	 * A footprint nearer than TrackClearM is not built (the run-off and walls are the track's own);
	 * one within RacewayGroundsM is a raceway building, drawn in plain cast concrete without
	 * office windows (grandstands, garages and suites read as brick offices otherwise).
	 */
	inline constexpr double TrackClearM = 6.0;      // estimate: apron and pit-wall clearance on US ovals
	inline constexpr double RacewayGroundsM = 120.0; // estimate: grandstands and garages within 120 m of the surface
	OSDS_API double TrackEdgeDistance(const FOsdsRoadNetwork& Roads, const TArray<FVector2d>& FootprintM);

	/**
	 * Pulls a footprint's corners and walls off public roads. Map outlines and road widths are each a metre or
	 * three out, so a house drawn at the kerb can stand in the lane (Hobart Street, Welch WV: the test car drove
	 * into its corner). Only small overlaps move, up to RoadPullMaxM; returns the furthest move in metres.
	 */
	inline constexpr double RoadPullMaxM = 4.0; // estimate
	OSDS_API double PullFootprintOffRoads(const FOsdsRoadNetwork& Roads, TArray<FVector2d>& FootprintM);

	/** True when a point (tile metres) lies inside any building footprint of the tile. */
	OSDS_API bool IsInsideBuilding(const FOsdsTileData& Data, double Side, const FVector2d& P);

	/**
	 * IsInsideBuilding for what really stands once BuildBuildings has run, by cell for many questions: the footprints without
	 * the rows in FOsdsTileBuild::OpenOutlines, and the shelters and stairs of those where they are drawn.
	 */
	class FStandingWalls
	{
	public:
		explicit FStandingWalls(const FContext& Context);
		bool Contains(const FVector2d& P) const;
		/** Contains for the walls that come down to the ground: not under a part that starts over OverheadM up, nor under a fuel station's canopy. */
		bool ContainsAtGround(const FVector2d& P) const;
		/** Room to stand under (m), as in FOsdsStreetFronts; a part that starts lower would cut into a bin or a rack. */
		static constexpr double OverheadM = 2.0;
	private:
		void Add(TArray<FVector2d>&& RingM, bool bOverhead);
		bool Find(const FVector2d& P, bool bAtGround) const;
		TArray<TArray<FVector2d>> Rings;
		TArray<FBox2d> Boxes;
		TArray<bool> Overhead; // the ring is a roof or an upper part with open ground under it
		TMap<FIntPoint, TArray<int32>> Cells;
	};

	/** What the ground at a point belongs to. The paved ones stand in the order of data/knowledge/seam-web.json: the higher wins. */
	enum class EGroundOwner : uint8 { Open, Path, Parking, Driveway, Street, Pit, Track, Water, Building };

	/**
	 * The one place that says who owns a point of a finished tile's ground and whether something may stand there (#289). It
	 * holds no map of its own: the road network's bins (FindCarriageway, CanStandAt, the oval's surface), the road faces as
	 * drawn (StandingHeightAt), the homes' driveways, the mapped car parks, FStandingWalls and the water cover.
	 * Valid from the end of BuildBuildings to the end of the build; built once a tile, asked by every generator after it.
	 */
	class FGroundPlan
	{
	public:
		explicit FGroundPlan(const FContext& Context);
		struct FAt
		{
			EGroundOwner Owner = EGroundOwner::Open;
			double HeightM = 0.0; // where a thing stands there (FOsdsTileBuild::StandingHeightAt)
		};
		/** NearZ: the level asked about (a bridge over it is another). */
		FAt At(const FVector2d& P, double NearZ) const;

		/** What a caller may stand on besides open ground; everything else is refused. */
		enum EAllow : uint8
		{
			None = 0,
			OnDrive = 1,    // a car in its drive; a thing the map puts there (a home's drive is our own guess, the map wins)
			OnParking = 2,  // a car park's own lamps
			AtTileEdge = 4, // small growth: no gap along a tile's edge
			OffPath = 8,    // not on a mapped path either
			NoWater = 16    // the caller has asked about water
		};
		/** Why a thing may not stand at P with MarginM round it; null when it may. */
		const TCHAR* WhyNot(const FVector2d& P, double MarginM = 0.3, uint8 Allow = None) const;
		bool MayStand(const FVector2d& P, double MarginM = 0.3, uint8 Allow = None) const { return WhyNot(P, MarginM, Allow) == nullptr; }

		const FStandingWalls& Walls() const { return Wall; }
		/** Standing things (street furniture, signs, lamps, palms) on ground a car drives on: how many, and what the first is. */
		int32 CountOnPaving(FString& OutFirst) const;
		/** One log line: what it cost and what it refused. */
		void Log() const;

	private:
		const TCHAR* Ask(const FVector2d& P, double MarginM, uint8 Allow) const;
		bool OnDriveAt(const FVector2d& P, double MarginM) const;
		bool OnParkingAt(const FVector2d& P) const;
		const double BornS = FPlatformTime::Seconds(); // first, so the walls' own setup is in SetupMs
		const FOsdsTileBuild& B;
		FStandingWalls Wall;
		TFunction<bool(const FVector2d&)> IsWater, IsPath;
		TMap<FIntPoint, TArray<int32>> DriveCells; // FOsdsTileBuild::Drives by 16 m cell
		TArray<TArray<FVector2d>> Parking;         // tile metres
		TArray<FBox2d> ParkingBoxes;
		double SetupMs = 0.0;
		mutable int32 Asked = 0;
		mutable uint64 AskCycles = 0;
		mutable TArray<TPair<const TCHAR*, int32>> Refused; // by reason
	};
	/** The context's plan, or one made here for a caller without (a test that runs one generator alone). */
	OSDS_API TSharedRef<const FGroundPlan> GroundPlan(const FContext& Context);
	/** Whether a named place's kind (FOsdsPoi::Kind) is a shop, a restaurant, a hotel: what makes a street a shopping street. */
	OSDS_API bool IsTradePlace(const FString& Kind);
}
