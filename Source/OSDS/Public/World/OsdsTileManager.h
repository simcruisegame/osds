// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * Which tiles a drive needs, which jobs may run and which results may land.
 * Pure bookkeeping (no engine objects), so it is testable and the streamer
 * actor stays thin. Ported from godot-final:game/Drive.gd stream():
 *  - the ring of tiles around the car's tile is wanted, nearest first, with a
 *    look-ahead toward where the car will be in a few seconds; the tiles on the
 *    line to that point (the route) are wanted too, out to MaxRouteReach tiles
 *    from the car's tile (the streamer sets the point at speed x (2 x load time
 *    + 4 s), so the route grows with speed); route tiles go first, always keep
 *    one load slot while the car moves, and may use RouteExtraSlots more;
 *  - tiles beyond the ring plus one tile of hysteresis, and off the route by more
 *    than half a tile, are retired;
 *  - each job carries the generation of the place it was started for; a new
 *    place (search, Surprise me, a jump) bumps the generation, and a result
 *    of an older generation, or for a tile no longer wanted, is rejected;
 *  - a failed tile waits before it is tried again;
 *  - resident tiles and jobs in flight are bounded.
 */
struct FOsdsTileJobTicket
{
	FIntPoint Tile = FIntPoint::ZeroValue;
	uint32 Generation = 0;
	uint64 Serial = 0;
};

struct FOsdsTileBuild;

/**
 * Fallback ground: a tile in range whose load failed (or is still loading) must not leave
 * a hole the car falls through. The streamer lays a flat collision slab over it at this
 * height (m, the frame's datum): the mean terrain height along the edges it shares with
 * built neighbours (their fine grid), else DefaultM (the car's own height). The real
 * tile replaces it when its collision is ready.
 */
namespace OsdsFallbackGround
{
	OSDS_API double HeightM(const FIntPoint& Tile, TFunctionRef<const FOsdsTileBuild*(const FIntPoint&)> Find, double DefaultM, int32* OutNeighbours = nullptr);
}

class OSDS_API FOsdsTileManager
{
public:
	int32 RingRadius = 1;          // 3 x 3 tiles (Drive.gd)
	int32 MaxInFlight = 2;
	/** Finished tiles kept after the car leaves them, so a road driven again (a lap, a U-turn, round the block) is there at
	 *  once and is not built a second time: those out of range longest go first. 0 drops them once out of range. */
	int32 KeepTiles = 0;
	/** How far the route reaches from the car's tile (tiles, either axis). OSDS.World.TileManager.HighwayLookAhead:
	 *  with 3 and one extra route slot every tile is ready 2 s before the car at 320 km/h with 8 s loads (that test's
	 *  simulated figure; 8 s loads are an estimate). */
	int32 MaxRouteReach = 3;
	/** Minimum target distance at 6 m/s and above, subject to MaxRouteReach. A tile is about 430 m: at town speed
	 *  the 2 x load + 4 s line stayed inside the next tile, so trees and houses appeared one tile ahead, in plain sight. */
	static constexpr double BufferAheadM = 1000.0; // (estimate: trees draw to 600 m)
	/** Metres of line ahead of a car at SpeedMps when a tile takes LoadS to load. */
	static double LookAheadM(double SpeedMps, double LoadS, double MarginS)
	{
		const double Moving = FMath::Clamp((SpeedMps - 2.0) / 4.0, 0.0, 1.0); // none while it stands or creeps: no heading yet
		return FMath::Max(SpeedMps * FMath::Max(5.0, 2.0 * LoadS + MarginS), Moving * BufferAheadM);
	}
	/** Tiles this near the line (tiles) are built too, after the line and the ring: what stands beside the road far ahead. */
	static constexpr double RouteSide = 0.3;
	/** Route tiles may hold this many jobs more than MaxInFlight while the car moves, the road ahead first
	 *  (estimate: one more helper process). */
	int32 RouteExtraSlots = 1;
	/** The most jobs ever in flight at once (the helper's process limit). */
	int32 MaxJobs() const { return MaxInFlight + FMath::Max(RouteExtraSlots, 0); }
	double RetryDelaySeconds = 15.0;  // after a tile's first failure; it doubles with each failure in a row
	double RetryMaxSeconds = 900.0;   // ... up to 15 minutes (a host that is down is not asked again and again)

	/** The wait after a tile's n-th failure in a row. */
	double RetryDelay(int32 InFailures) const { return FMath::Min(RetryMaxSeconds, RetryDelaySeconds * FMath::Pow(2.0, FMath::Clamp(InFailures - 1, 0, 16))); }

	/** Forget everything and start a new place. Returns the new generation. */
	uint32 Reset();
	uint32 GetGeneration() const { return Generation; }

	/**
	 * Tiles held for the whole stay (a race track's course): wanted from the start, after the ring and the route,
	 * and never retired, so a lap never outruns its ground. Let go once the car is HeldLeaveTiles from all of them.
	 * Reset() forgets them.
	 */
	void SetHeld(const TSet<FIntPoint>& Tiles) { Held = Tiles; }
	const TSet<FIntPoint>& GetHeld() const { return Held; }
	int32 HeldLeaveTiles = 6;

	/** The car's tile and where it is heading (tile coordinates, fractional). */
	void SetFocus(const FVector2d& FocusTileCoord, const FVector2d& PredictedTileCoord);
	FIntPoint GetFocusTile() const { return FocusTile; }

	/**
	 * The road the car is on, from near the car the way it drives (tile coordinates), as far as it is built; empty when
	 * it is on none. A straight line from the car leaves every bend: the tile round the corner then waited for the ring,
	 * and the car met it before it was built. With a road, SetFocus() lays the route along it for as far as the straight
	 * line would have reached; past the road's known end it goes on the way the road went last. Set before SetFocus();
	 * Reset() forgets it.
	 */
	void SetRoad(TConstArrayView<FVector2d> RoadTileCoords) { Road.Reset(); Road.Append(RoadTileCoords.GetData(), RoadTileCoords.Num()); }
	/** A failed tile on the route is asked for again after RetryDelaySeconds each time, never the doubled wait: the car is about to meet the hole. */
	bool bRetryRouteSoon = false;

	/** Next tiles to start (marked in flight), best first. */
	TArray<FOsdsTileJobTicket> TakeRequests(double NowSeconds);

	/** Resident tiles that should be retired now (removed from the resident set). */
	TArray<FIntPoint> TakeEvictions();

	/** A finished job: true if its result should be installed (and the tile is now resident). */
	bool Complete(const FOsdsTileJobTicket& Ticket, bool bSucceeded, double NowSeconds);

	/** Whether a ticket's result would still be accepted (does not change state). */
	bool IsCurrent(const FOsdsTileJobTicket& Ticket) const;

	bool IsWanted(const FIntPoint& Tile, int32 Slack = 1) const;
	bool IsResident(const FIntPoint& Tile) const { return Resident.Contains(Tile); }
	bool IsInFlight(const FIntPoint& Tile) const { return InFlight.Contains(Tile); }
	int32 NumResident() const { return Resident.Num(); }
	int32 NumInFlight() const { return InFlight.Num(); }
	/** The ring plus its hysteresis, and a line of route tiles beyond it. */
	int32 MaxResident() const { return FMath::Square(2 * (RingRadius + 1) + 1) + 6 * FMath::Max(MaxRouteReach - RingRadius, 0) + Held.Num(); }
	/** Whether a tile is on the route now (the line from the car to where it will be). */
	bool IsOnRoute(const FIntPoint& Tile) const { return Route.Contains(Tile); }
	/** Within Margin (tiles) of the route line and of its reach: kept, so a far tile does not flicker as the heading wavers. */
	bool IsNearRoute(const FIntPoint& Tile, double Margin) const;

	/** Shift every tile key (not needed for rebasing: tiles keep absolute ids). */
	const TSet<FIntPoint>& GetResident() const { return Resident; }

private:
	uint32 Generation = 1;
	uint64 NextSerial = 1;
	bool bHasFocus = false;
	FIntPoint FocusTile = FIntPoint::ZeroValue;
	FVector2d Focus = FVector2d::ZeroVector;
	FVector2d Predicted = FVector2d::ZeroVector;
	TSet<FIntPoint> Route;
	TArray<FVector2d> Road;
	/** Points along the road, close together, and how far along it (tiles) each route tile is first met. Empty: the straight line. */
	TArray<FVector2d> RoadLine;
	TMap<FIntPoint, double> RoadArrival;
	bool LayRoadRoute(double LengthTiles, int32 Reach);
	TSet<FIntPoint> Held;
	TSet<FIntPoint> Resident;
	/** Resident tiles out of range now, the one that left first at the front. */
	TArray<FIntPoint> Kept;
	TMap<FIntPoint, uint64> InFlight;   // tile -> serial
	TMap<FIntPoint, double> RetryAt;
	TMap<FIntPoint, double> FailedAt;
	TMap<FIntPoint, int32> Failures;   // tile -> failures in a row
};
