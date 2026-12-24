// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "OsdsTrackCard.h"
#include "Gameplay/OsdsRacingLine.h"

struct FOsdsTileData;
struct FOsdsTileBuild;
struct FOsdsTrack;
struct FOsdsRibbon;
struct FOsdsRacingStrip;
class FOsdsRoadNetwork;
namespace OsdsTileDetail { struct FContext; }

/**
 * What stands and lies round a race track: grandstands with people, garages, walls and fences along
 * the mapped lines, mown grass, gravel, parked cars, camping and team trucks. From the track's card
 * (OsdsTrackCard) where it maps them, from the tile's own buildings and a rule elsewhere. Built with
 * the tile on its worker thread. What repeats is an instance (OsdsVenueMeshes), the rest goes into
 * the tile's layers. Every feature has its own switch (osds.Track.*), read when a tile is built.
 */

/** An area or line of the card that reaches this tile, in tile metres. */
struct FOsdsVenueShape
{
	const FOsdsCardFeature* Feature = nullptr;
	TArray<FVector2d> P;
	FBox2d Box = FBox2d(ForceInit);
};

/** The racing line of a track with the rubber and the braking along it, about its start. */
struct FOsdsTrackLine
{
	FVector2d StartTile = FVector2d::ZeroVector; // zoom-16 tile units
	double SideM = 1.0;                          // a tile's side at the start, m
	FOsdsRacingLine Line;
	TArray<double> Rubber, Brake;                // 0..1 per line point

	struct FHit { double OffsetM = 0.0, Rubber = 0.0, Brake = 0.0; };
	/** The line beside a point of a track's middle (global tile units): its offset along Right (a unit vector, tile axes). */
	OSDS_API bool At(const FVector2d& TileUnits, const FVector2d& Along, const FVector2d& Right, double HalfWidthM, FHit& Out) const;
};

struct FOsdsVenueTile
{
	const FOsdsTrack* Track = nullptr; // null at a raceway no list holds
	TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> Card;
	FIntPoint Tile = FIntPoint::ZeroValue;
	double SideM = 0.0;
	bool bOval = false;                // a banked loop: OsdsTrackDetail builds its outside wall
	double HalfWidthM = 6.0;
	TArray<FVector2d> Course;          // the closed course in tile metres, a point every 2 m; empty when unknown
	TArray<FOsdsVenueShape> Stands, Garages, Grass, Gravel, PavedRunoff, Parking, Camping, Walls, Fences;

	/** The tile's building rows this venue draws itself, with what it draws. */
	enum class ETake : uint8 { Stand, Garage };
	TMap<int32, ETake> Taken;

	/** Inside an oval's loop (its infield). */
	OSDS_API bool InInfield(const FVector2d& P) const;
	/** On a lawn the card maps. */
	OSDS_API bool OnLawn(const FVector2d& P) const;
};

namespace OsdsTrackVenue
{
	/** Nothing solid but a barrier stands nearer a racing surface's edge than this (estimate: the run-off a car needs to slow). */
	inline constexpr double SolidClearM = 18.0;
	/** A stand's own distance from the surface's edge (estimate: the wall, the fence and a walkway). */
	inline constexpr double StandClearM = 7.0;

	/** The venue of a tile, or null away from a race track. Any thread. */
	OSDS_API TSharedPtr<const FOsdsVenueTile, ESPMode::ThreadSafe> Prepare(const FOsdsTileData& Data, double SideM);

	/** The racing line of a track, worked out once (thread-safe); null without a course. */
	OSDS_API TSharedPtr<const FOsdsTrackLine, ESPMode::ThreadSafe> LineFor(const FOsdsTrack& Track);

	/** One strip of a grandstand from its front edge back. */
	struct FStandColumn
	{
		FVector2d Front = FVector2d::ZeroVector;
		FVector2d Away = FVector2d(0.0, 1.0); // unit, away from the track
		double DepthM = 0.0;
		bool bFirst = false, bLast = false;   // an open end of the stand
	};
	/**
	 * Splits a stand's outline into columns PitchM apart that face the track. A plain outline takes the long
	 * side nearest the track (TrackPoints); a bent one, or one that holds the track, follows the closed Course.
	 */
	OSDS_API TArray<FStandColumn> PlanStand(const TArray<FVector2d>& Ring, const TArray<FVector2d>& TrackPoints, bool bClosedCourse, double HalfTrackM, double PitchM);

	/** A point of a stand run's front edge, the way it faces (away from the track) and the outline's depth behind it. */
	struct FStandStation
	{
		FVector2d Front = FVector2d::ZeroVector;
		FVector2d Away = FVector2d(0.0, 1.0); // unit
		double DepthM = 0.0;
	};
	/** A stretch of one stand swept as one mesh: stations a few metres apart along its front, in order. */
	struct FStandRun
	{
		TArray<FStandStation> Stations;
		bool bClosed = false; // right round the lap: the last station joins the first
		bool bCourse = false; // follows the course (else a plain outline's long side)
		double LengthM() const;
	};
	/**
	 * Splits a stand's outline into runs that face the track, a station every StepM along the front (a plain
	 * outline: its long side nearest TrackPoints; a bent one, or one that holds the track: along the closed
	 * Course). The same outline and course give the same runs in every tile (tile metres differ by a shift).
	 */
	OSDS_API TArray<FStandRun> PlanStandRuns(const TArray<FVector2d>& Ring, const TArray<FVector2d>& TrackPoints, bool bClosedCourse, double HalfTrackM, double StepM);

	/** The smallest rectangle round a ring: its middle, its long direction and half sizes; returns the ring's share of it. */
	OSDS_API double FitRectangle(const TArray<FVector2d>& Ring, FVector2d& OutMiddle, FVector2d& OutAlong, FVector2d& OutHalf);

	/** Places in rows inside a ring, along its long side. RowsM: the rows' distances within a repeat of ModuleM. */
	struct FPlace { FVector2d P = FVector2d::ZeroVector; FVector2d Nose = FVector2d(1.0, 0.0); uint32 Hash = 0; };
	OSDS_API TArray<FPlace> FillRows(const TArray<FVector2d>& Ring, const TArray<double>& RowsM, double ModuleM, double PitchM, double EdgeM, uint32 Seed);

	/** The mapped race track (its course, its other layouts and its pit lanes) past the tile's edge, as far as FOsdsRoadNetwork::RacingNextDoorM. */
	OSDS_API TArray<FOsdsRacingStrip> RacingNextDoor(const FOsdsVenueTile& Venue);

	/** Metres from a point to the nearest racing surface's edge (pit lanes are not racing surfaces), up to ReachM. The track in the
	 *  next tile counts too (FOsdsRoadNetwork::RacingNextDoor). */
	OSDS_API double RacingEdgeM(const FOsdsRoadNetwork& Roads, const FVector2d& P, double ReachM = 60.0);

	/** The height a swept stand's section stands on at its front P (tile metres): the ground, but never under the oval's run-off. */
	OSDS_API double StandBaseM(const FOsdsTileBuild& B, const FVector2d& P);

	/** The stretches of a track ribbon where a run-off belongs beside it without map data: the outside of corners (estimate). */
	struct FRunOff { TArray<FVector2d> Quad; };
	OSDS_API TArray<FRunOff> RuleRunOff(const FOsdsRoadNetwork& Roads, const FOsdsVenueTile* Venue);

	/** Is this row of the tile's buildings drawn by the venue (a grandstand, a garage)? */
	OSDS_API bool Takes(const FOsdsTileBuild& B, int32 BuildingRow);
	/** Has the place mapped stands, so the rule's own stand along the start straight is not needed? */
	OSDS_API bool HasMappedStands(const FOsdsTileBuild& B);

	// Switches another file reads.
	OSDS_API bool GroundOn();
	/** 0 off, 1 mapped and by rule, 2 mapped only. */
	OSDS_API int32 RunOffMode();
	OSDS_API bool ClearOn();
	/** Only what is mapped at a venue (osds.Track.Mapped): nothing by rule that a map does not show. */
	OSDS_API bool MappedOnly();

	struct FCounts { int32 StandColumns = 0, SeatBlocks = 0, StandRuns = 0, Seats = 0, Garages = 0, Walls = 0, Fences = 0, Cars = 0, Campers = 0, Trucks = 0, Props = 0; };
	/** One run of a swept stand alone, HeightM tall, into the tile's layers (Build does this for every stand; the tests call it). */
	OSDS_API FCounts BuildStandRun(const OsdsTileDetail::FContext& X, const FStandRun& Run, double HeightM);
	OSDS_API FCounts Build(const OsdsTileDetail::FContext& X);
}
