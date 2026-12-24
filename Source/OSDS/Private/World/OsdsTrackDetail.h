// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "World/OsdsTileDetail.h"

class FOsdsRoadNetwork;

/**
 * What a race track has beyond its racing surface (the raceway ribbons of FOsdsRoadNetwork),
 * built by rule on every tile that holds raceway ribbons, from the track's data (OsdsTracks):
 *
 * - edge lines: white at both edges; where the track's data says "yellow" (Daytona, Talladega) the
 *   inside edge is the double yellow line that keeps cars off the apron;
 * - the start/finish line across the track at the curated start point;
 * - on an oval: the outside retaining wall with a SAFER barrier face (white steel tubes on foam,
 *   in front of the concrete) and a catch fence of posts and cables on top, wherever the
 *   station lies on the oval's loop, unbroken but for the mapped roads that go out through it; a pit
 *   wall on the track side of the pit road;
 * - on a road course: red and white kerbs on the inside of every corner tighter than
 *   KerbRadiusM, and on the outside at its exit.
 *
 * The walls and kerbs are simple geometry in the tile's own layers: the walls in Concrete (they
 * collide), the fence in Props (it collides), lines and kerbs in Paint. No logos, no lettering.
 */
namespace OsdsTrackDetail
{
	/** Retaining wall top above the track's outer edge (m): about 4 ft of concrete and barrier. */
	inline constexpr double WallTopM = 1.25;
	/** Catch fence top above the wall's foot (m): about 22 ft at the superspeedways. */
	inline constexpr double FenceTopM = 6.7;
	/** A corner tighter than this (radius, m) gets kerbs. */
	inline constexpr double KerbRadiusM = 140.0;

	struct FCounts
	{
		int32 LineQuads = 0;
		int32 WallSegments = 0;
		int32 FencePosts = 0;
		int32 KerbBlocks = 0;
		bool bStartLine = false;
	};

	/** The share [OutT0, OutT1] of the segment A-B (tile metres) inside the tile's square; false when none is. */
	OSDS_API bool ClipToSquare(const FVector2d& A, const FVector2d& B, double SideM, double& OutT0, double& OutT1);

	/** The stretches (from, to) of [T0, T1] of a wall segment LengthM long where Blocked is false: sampled every
	 *  0.25 m along it (estimate), each boundary halved down to the clear side. A wall is trimmed to them. */
	OSDS_API TArray<FVector2d> ClearSpans(double T0, double T1, double LengthM, TFunctionRef<bool(double)> Blocked);

	/** Where a catch fence's posts stand along an unbroken stretch (m from its start): evenly, about 3.7 m apart (12 ft),
	 *  the first and last half a space in, so stretches that meet keep the spacing and never double a post. */
	OSDS_API TArray<double> FencePostsAlong(double LengthM);

	/** Which of a wall's pieces to keep: pieces that touch end to end are one run, and a run shorter than LeastM goes,
	 *  unless it GoesOn past one of its ends (in the next tile). */
	OSDS_API TArray<bool> KeepLongRuns(const TArray<TPair<FVector2d, FVector2d>>& Pieces, double LeastM, TFunctionRef<bool(const FVector2d&)> GoesOn);

	/** The foot of an oval's outside wall may lie this far inside the lap's top edge, where the lap's own ribbon builds it (m): the
	 *  map's line and the list's differ by up to 3.8 m (measured on the 22 ovals' cards). */
	inline constexpr double WallInLapM = 4.0;
	/** ... and where another track does (a road course that shares the lap's edge; estimate). */
	inline constexpr double WallInYieldM = 1.0;
	/** Whether the outside wall may have its foot PastTopM out from the lap's top edge (under 0: on the racing surface).
	 *  bYields: the ribbon that would build it is not the lap. */
	OSDS_API bool WallFootStands(double PastTopM, bool bYields);

	/** How far the ground under a wall's piece (either face, HalfM off its middle) lies below the line from Za to Zb at
	 *  most, m (0 to 6): its foot goes that much deeper. */
	OSDS_API double FootDropM(const FVector2d& A, const FVector2d& B, double Za, double Zb, double HalfM, TFunctionRef<double(const FVector2d&)> GroundAt);

	/** A road course's kerb blocks between two stations S0 and S1 (m along the road): (from, to) of each, end to end with no
	 *  gap. A block that a station cuts goes on past it in the same colour (BlockIndex tells which one it is part of). */
	struct FKerbPiece { double From = 0.0, To = 0.0; int32 BlockIndex = 0; };
	OSDS_API TArray<FKerbPiece> KerbPieces(double S0, double S1, double BlockM);

	/** The height of a wall's foot at both ends of each piece, so that the ground along it never stands over that line: the
	 *  ground at the end, plus what the ground between the ends rises over the line from one to the other (at a joint the
	 *  larger of the two pieces' rises). On an even slope that is nothing. A height taken at the ends alone let the wall
	 *  dive into every rise between them. An end that GoesOn in the next tile keeps the ground's own height there, so a
	 *  rise on that last piece can still reach up the wall. */
	OSDS_API TArray<FVector2d> WallFeet(const TArray<TPair<FVector2d, FVector2d>>& Pieces, TFunctionRef<double(const FVector2d&)> GroundAt,
		TFunctionRef<bool(const FVector2d&)> GoesOn);

	/**
	 * A road's end on a Seam. The ribbon's last section is square to the road, so at a slant it leaves a wedge of this
	 * tile open that the same road covers from the next tile (its section leans back across the Seam): the tile's own
	 * network has no carriageway there, and a wall built on that wedge stands on the road (COTA's pit lane).
	 */
	struct FSeamOverhang
	{
		int32 Ribbon = INDEX_NONE;
		int32 Station = INDEX_NONE;                 // the end station
		FVector2d C = FVector2d::ZeroVector;
		FVector2d Onward = FVector2d(1.0, 0.0);     // unit, out of the tile
		FVector2d R = FVector2d(0.0, 1.0);
		double HalfW = 0.0;
		double SideM = 0.0;                         // the tile's side

		/** Whether P lies on the road carried on straight from this end, widened by MarginM; its signed lateral there. */
		OSDS_API bool Covers(const FVector2d& P, double MarginM, double& OutLateral) const;
	};
	OSDS_API TArray<FSeamOverhang> SeamOverhangs(const FOsdsRoadNetwork& Roads);

	/** Builds it all into the tile's layers; returns what it drew (for the log and the tests). */
	OSDS_API FCounts Build(const OsdsTileDetail::FContext& X);
}
