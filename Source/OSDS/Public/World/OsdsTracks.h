// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsPlaces.h"

/**
 * The race tracks of the pause menu (data/tracks/tracks.json, made by scripts/tracks/curate.py):
 * where each track is and how it is built beyond what the map gives.
 *
 * The racing surface itself is the map's: OpenStreetMap highway=raceway ways, the vector tiles'
 * class "raceway", drawn as ribbons like every road (FOsdsRoadNetwork). This adds, by track:
 * the published banking of an oval (turns, frontstretch, backstretch), found by where a ribbon
 * station lies on the oval's loop, so the two tiles of a seam always bank the same; a typical
 * width (OpenStreetMap rarely maps a raceway's width and the vector tiles drop it); the side of
 * the loop the outside wall stands on; and the start/finish line.
 */
enum class EOsdsTrackKind : uint8
{
	Oval,
	Road,
	/** Public streets used as a circuit on race weekends (Long Beach): a normal start on the street. */
	Street,
};

struct OSDS_API FOsdsTrack
{
	FString Id;
	/** What every screen calls the track: its city and state, "(oval)" or "(road course)" after it where two share a place. */
	FString Name;
	/** The city and state alone. */
	FString Place;
	/** Hashes (OsdsTracks::NameHash) of the names the venue has on the map, past and present: to put the city in their place and
	 *  for the search box. The names themselves are not in the game. */
	TArray<uint64> OldNames;
	/** Hashes of short words the search box takes for it, and of the first words of all these. */
	TArray<uint64> OldWords;
	TArray<uint64> OldStarts;
	/** Hashes of the ids it had up to 4.5, for saves. */
	TArray<uint64> OldIds;
	FString Note;
	/** A street circuit's start street (empty for raceways). */
	FString Street;
	EOsdsTrackKind Kind = EOsdsTrackKind::Road;
	double LengthMi = 0.0;
	/** The loop's length on the map (curate.py), beside the published one. */
	double MappedMi = 0.0;
	double StartLon = 0.0, StartLat = 0.0;
	bool bHasBearing = false;
	double BearingDeg = 0.0;
	double CentreLon = 0.0, CentreLat = 0.0;
	/** Paved width of the racing surface (m); pit lanes are at most PitWidthM. */
	double WidthM = 14.0;
	/** A concrete racing surface (Bristol, Dover) instead of asphalt. */
	bool bConcrete = false;
	/** "asphalt", "concrete" or "mixed" (tracks.json surface); a mixed track's concrete: its turns (Martinsville) and
	 *  the lines (lon, lat) of its concrete sections (Sebring's runway slabs), within ConcreteReachM of them. */
	FString Surface;
	bool bConcreteTurns = false;
	TArray<TArray<FVector2d>> ConcreteSectionsLonLat;
	static constexpr double ConcreteReachM = 12.0;
	/** A turn tighter than this radius is a turn (m; Martinsville's are about 180 ft, its straights 800 ft: estimate). */
	static constexpr double ConcreteTurnRadiusM = 150.0;
	/** The year the racing surface was last laid (tracks.json repave_year; 0 when not known). */
	int32 RepaveYear = 0;
	bool HasConcreteParts() const { return bConcreteTurns || ConcreteSectionsLonLat.Num() > 0; }
	/** Whether the racing surface at (lon, lat) is concrete, with the line's curvature there (1/m). */
	bool IsConcreteAt(double Lon, double Lat, double CurvaturePerM) const;
	/** Years since the surface was laid, at Year (negative when not known). */
	double SurfaceAgeYears(int32 Year) const { return RepaveYear > 0 ? FMath::Max(Year - RepaveYear, 0) + 0.5 : -1.0; }
	/** A double yellow line at the bottom of the banking ("out_of_bounds_line": "yellow"). NASCAR enforces the line at Daytona
	 * and Talladega, where it is yellow, and at Atlanta, where it is white ("white"); elsewhere the bottom edge is white. */
	bool bYellowInsideLine = false;
	/** Banked: the oval's loop (lon, lat; counter-clockwise on the map) and its published banking. */
	bool bBanked = false;
	double BankTurnDeg = 0.0, BankFrontDeg = 0.0, BankBackDeg = 0.0;
	/** The point (lon, lat) BankFrontDeg holds a quarter lap either side of ("bank_at"): the start/finish line unless the file names one. */
	TOptional<FVector2d> BankFrontLonLat;
	FVector2d BankFrontAt() const { return BankFrontLonLat.Get(FVector2d(StartLon, StartLat)); }
	/**
	 * Progressive banking: how much steeper the top of the racing surface is than its bottom (deg), in the
	 * turns and on the straights ("bank_turn_range_deg" / "bank_straight_range_deg": [bottom, top]). The
	 * figures above stay the mean (the middle of the surface); 0 is one angle across.
	 */
	double BankTurnSpreadDeg = 0.0, BankStraightSpreadDeg = 0.0;
	TArray<FVector2d> LoopLonLat;
	/** The line a driver follows round the track (lon, lat), closed: a road course's "course", an oval's loop. */
	TArray<FVector2d> CourseLonLat;
	/**
	 * A road course's measured cross-slope ("cross_profile", scripts/tracks/bank_profile.py from USGS 3DEP
	 * lidar): the rise of the right side, facing along the course, in degrees (+ right higher), every
	 * CourseProfileStepM along CourseLonLat from its first point. Empty: a plain crown.
	 */
	TArray<double> CourseRiseRightDeg;
	double CourseProfileStepM = 10.0;
	/** The course's length the profile was sampled over (closed lap, m): the built course is scaled to it. */
	double CourseProfileLengthM = 0.0;
	/** Optional measured bank at equal fractions around the loop, starting at the grid. */
	TArray<double> BankProfileDeg;
	TArray<FString> Sources;
	/** Found in the map (data/tracks/raceways.json), not curated: a lap gate, start box and beacon, not in the menu. */
	bool bMapped = false;

	bool IsRaceway() const { return Kind != EOsdsTrackKind::Street; }
};

/**
 * One track's loop in a tile's metres (the tile frame: +X east, +Y south), with what the
 * banking and the walls need per loop vertex.
 */
struct OSDS_API FOsdsTrackFrame
{
	const FOsdsTrack* Track = nullptr;
	TArray<FVector2d> Loop;          // closed: Loop.Last() == Loop[0]
	TArray<FVector2d> Out;           // unit outward normal per vertex
	TArray<double> BankDegrees;      // continuous bank profile, one value per vertex (the middle of the surface)
	TArray<double> BankSpreadDeg;    // top of the surface less its bottom, per vertex (progressive banking)
	/**
	 * How far the mapped line lies out from Loop, per vertex (m, + outward). Loop is smoothed round the
	 * lap and so cuts each turn's inside (3.2 m in Bristol's turns); the racing surface is on the mapped line.
	 */
	TArray<double> MappedOut;
	FVector2d StartM = FVector2d::ZeroVector;
	FVector2d CentreM = FVector2d::ZeroVector;
	/** Whether a tile-metre point lies within Reach of the loop's bounding box. */
	FBox2d Bounds = FBox2d(ForceInit);
	/** The loop's longest segment (m), so Nearest can step over stretches too far away to matter; 0: unknown, look at all. */
	double MaxSegmentM = 0.0;

	/** The nearest point of the loop: distance, outward normal and optional interpolated bank. */
	bool Nearest(const FVector2d& P, double& OutDist, FVector2d& OutOut, double* OutBankDegrees = nullptr, int32* OutVertex = nullptr, double* OutT = nullptr) const;
};

/**
 * One racing surface for a banked oval, the same in every tile: the centre height per loop vertex (the
 * frame's Loop), from the ground along the whole loop (all its tiles), fitted round the lap and raised
 * where the bank's inside edge must clear the ground. The surface at a point is that height plus the
 * published bank times the point's distance out from the loop line. The oval's ribbons, a road course,
 * an apron in any tile take it where they lie on the oval, so two tiles and two ribbons always agree there.
 */
struct OSDS_API FOsdsTrackSurface
{
	TArray<double> CentreZ;   // per loop vertex (Loop.Num() - 1)
	bool IsValid() const { return CentreZ.Num() > 0; }
};

namespace OsdsTracks
{
	/** The Street a track's place carries: start on the raceway (not a pit lane), not on a public road. */
	inline const TCHAR* RacewayStreet = TEXT("@raceway");
	/** The vector tiles' class of highway=raceway. */
	inline const TCHAR* RacewayClass = TEXT("raceway");
	inline constexpr double PitWidthM = 12.0;
	/** Within this of a track's centre, a raceway ribbon takes the track's width and banking (m). */
	inline constexpr double TrackReachM = 3500.0;
	/** Banking runs out over this distance from the loop (a road course leaving the oval, m past the half width). */
	inline constexpr double BankFadeM = 25.0;
	/** Steepest bank slope a ribbon may take (Talladega's 33 deg is 0.65). */
	inline constexpr double MaxBankSlope = 0.7;

	OSDS_API bool IsRacewayClass(const FString& Class);
	/** A pit lane, pit road, pit entry or exit by its mapped name. */
	OSDS_API bool IsPitName(const FString& Name);

	OSDS_API FString DataPath();
	OSDS_API TArray<FOsdsTrack> Parse(const FString& Json, FString* OutError = nullptr);
	/** Every track, loaded once from DataPath(). */
	OSDS_API const TArray<FOsdsTrack>& All();
	/** The race tracks OpenStreetMap maps beyond the curated ones (scripts/tracks/raceways.py), loaded once. */
	OSDS_API FString MappedDataPath();
	OSDS_API const TArray<FOsdsTrack>& Mapped();
	/** A curated or mapped track by its id (case ignored), or null. */
	OSDS_API const FOsdsTrack* Find(const FString& Id);
	/** Calls Fn on every curated track, then every mapped one. */
	template <typename F> void ForEachRaceTrack(F&& Fn)
	{
		for (const FOsdsTrack& T : All()) Fn(T);
		for (const FOsdsTrack& T : Mapped()) Fn(T);
	}

	/** The track whose centre is nearest (within TrackReachM), or null. */
	OSDS_API const FOsdsTrack* Near(double LonDeg, double LatDeg);

	/** The race track (curated or mapped, no street circuit) whose surface lies at a point: the chosen one, else the nearest course
	 *  there, else the oval whose infield it is (its road course). Null away from every track. */
	OSDS_API const FOsdsTrack* At(double LonDeg, double LatDeg);

	/** The zoom-16 tiles the track's course crosses, and those within MarginM of it (run-off, wall). Empty without a course. */
	OSDS_API TSet<FIntPoint> CourseTiles(const FOsdsTrack& Track, double MarginM = 40.0);

	/** FNV-1a (64 bit) over a name's words: lower case, one space between them (scripts/tracks/curate.py, name_hash). */
	OSDS_API uint64 NameHash(const FString& Name);
	/** A track id from a save or a command line as this version calls it: an id of 4.5 and before gives today's, any other itself. */
	OSDS_API FString IdNow(const FString& SavedId);
	/** The curated track whose old name stands in a text (whole words, any case; the longest name wins), or null. A street
	 *  named after a track ("<track> Drive") is a street. */
	OSDS_API const FOsdsTrack* Named(const FString& Text);
	/** The text with the city and state in place of the old name in it: "<track> Museum" is "Speedway, Indiana Museum". */
	OSDS_API FString WithCity(const FString& Text);
	/** The whole text is a curated track's old name or search word, and nothing more. */
	OSDS_API bool IsOldName(const FString& Text);
	/** A name from the map as a screen may show it: the city and state for a track's own name, else the text as it is. */
	OSDS_API FString Shown(const FString& MapName);
	/** A title kept by an older version ("<venue> · <city, state>"), as this version writes it. */
	OSDS_API FString ShownTitle(const FString& Title);
	/** The curated tracks a typed text asks for, the best match first: by city and state, id or old name. */
	OSDS_API TArray<const FOsdsTrack*> Search(const FString& Query);
	/** "Oval, banked 26° in the turns", "Road course" or "Street course": the second line under a track's name. */
	OSDS_API FString Detail(const FOsdsTrack& Track);

	/** The place a track's menu row travels to: its start/finish line, facing the racing direction. */
	OSDS_API FOsdsPlace ToPlace(const FOsdsTrack& Track);
	/**
	 * The track the driver chose last (the pause menu's Race tracks, -OsdsTrack), empty after any
	 * other place: where two tracks share a start line (an oval and its road course), the lap timer
	 * times the chosen one.
	 */
	OSDS_API const FString& Chosen();
	OSDS_API void SetChosen(const FString& TrackId);

	/** The track's loop in a zoom-16 tile's metres; false when the track has no loop. */
	OSDS_API bool MakeFrame(const FOsdsTrack& Track, const FIntPoint& TileId, double TileSizeM, FOsdsTrackFrame& Out);

	/**
	 * Banking at a point on the oval, as a slope (tan of the angle). Uses measured crossfall
	 * where available and eases between published figures on other tracks.
	 * Weight is 1 on the loop, easing to 0 by BankFadeM past HalfW.
	 * OutsideSign: +1 when the station's right (+R) side is the outside of the oval.
	 */
	OSDS_API bool BankAt(const FOsdsTrackFrame& Frame, const FVector2d& P, const FVector2d& R, double HalfW, double& OutSlope, double& OutWeight, double& OutOutsideSign);

	/**
	 * The track's one racing surface for this frame, from the bundled heights (data/tracks/surfaces.json):
	 * no ground is read and no network used, so every tile gets the same answer and a tile build never waits.
	 * Null for a track without bundled heights that match its curated data, or with OSDS_TRACK_SURFACE=0.
	 */
	OSDS_API TSharedPtr<const FOsdsTrackSurface> SurfaceFor(const FOsdsTrackFrame& Frame);

	/** Fits the surface from the ground (m) at tile-metre points of the frame; false when the loop's ground is
	 *  unreadable. Used to write the bundled heights (OSDS.Network.Tracks.BakeSurfaces). */
	OSDS_API bool FitSurface(const FOsdsTrackFrame& Frame, TFunctionRef<bool(const FVector2d&, double&)> GroundAt, FOsdsTrackSurface& Out);

	/** The bundled heights' file, and the key of the curated data a track's heights were made for. */
	OSDS_API FString SurfaceDataPath();
	OSDS_API FString SurfaceKey(const FOsdsTrack& Track);

	/**
	 * Height of a banked cross-section at X metres out from its middle (+ outward, toward the top),
	 * relative to the middle: the bank angle runs from MeanDeg - SpreadDeg/2 at the bottom edge (-Half)
	 * to MeanDeg + SpreadDeg/2 at the top (+Half), and keeps its edge value past either edge.
	 */
	OSDS_API double CrossRise(double MeanDeg, double SpreadDeg, double Half, double X);

	/** The one surface's height at a tile-metre point, and how much it holds there (1 on the oval's
	 *  carriageway and 15 m beyond it, easing to 0 over 45 m more). False off the oval. */
	OSDS_API bool SurfaceAt(const FOsdsTrackFrame& Frame, const FOsdsTrackSurface& Surface, const FVector2d& P, double& OutZ, double& OutWeight);

	/**
	 * On the oval's racing surface and inside its bottom edge (the apron and the pit lane beside it): the
	 * surface's height there and how much the ground takes it (1 up to ApronGroundM inside the edge, easing
	 * to 0 at apron_hold_m, paved_joins). The ground between an apron or pit ribbon and the racing ribbon, or in a gap
	 * between ribbons, meets them with no dip or step.
	 */
	OSDS_API bool ApronAt(const FOsdsTrackFrame& Frame, const FOsdsTrackSurface& Surface, const FVector2d& P, double& OutZ, double& OutWeight);

	/**
	 * The source ground at P with the shelf laid in it (ShelfAt), GroundZ where it is not: level with the top edge outside the wall,
	 * just under the banking for the last metres inside it, and nowhere over the track or as far in as a pit road holds its surface. False
	 * (OutZ = GroundZ) elsewhere. The same from every tile.
	 */
	OSDS_API bool ShelfGroundAt(const FOsdsTrackFrame& Frame, const FOsdsTrackSurface& Surface, const FVector2d& P, double GroundZ, double& OutZ);
	/** No point further than this from the loop line is on the shelf (m). */
	OSDS_API double ShelfReachM(const FOsdsTrackFrame& Frame);
	/** osds.World.OvalShelf: the ground outside an oval's top edge follows ShelfAt. */
	OSDS_API bool OvalShelfOn();
	/** Outside an oval's top edge: that edge's height straight in from P and how far past it P lies. From the bundled
	 *  heights alone, so every tile gets the same. False inside the top edge and over about 50 m past it. */
	OSDS_API bool TopEdgeAt(const FOsdsTrackFrame& Frame, const FOsdsTrackSurface& Surface, const FVector2d& P, double& OutZ, double& OutPastM);
	/** Outside an oval's top edge (its wall, the walkway, the stands' front): the top edge's height, held level and then
	 *  eased out (OutWeight 1 to 0). False inside the top edge and beyond the ease. */
	OSDS_API bool ShelfAt(const FOsdsTrackFrame& Frame, const FOsdsTrackSurface& Surface, const FVector2d& P, double& OutZ, double& OutWeight);

	/** osds.World.OvalRules (read once per Tile): the lap owns a banked oval's ground; pit links, road courses and streets yield. */
	OSDS_API bool OvalRulesOn();

	/** osds.World.OvalApron: how wide the paved apron inside a banked oval's bottom edge is built (m); 0: none, ground at the line. */
	OSDS_API double OvalApronM();

	/** Metres from the oval's bottom edge in toward the infield at P (negative: up the racing surface). */
	OSDS_API double InFromBottomEdge(const FOsdsTrackFrame& Frame, const FVector2d& P);

	/** The not-affiliated line of the menu and docs/tracks.md. */
	inline const TCHAR* Disclaimer = TEXT("OSDS is not affiliated with or endorsed by any track or racing series.");
}
