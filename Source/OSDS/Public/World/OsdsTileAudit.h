// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "World/OsdsTileBuilder.h"

/**
 * The tile audit: every tile is checked after it is built, its faults fixed, and checked again,
 * two rounds at most, on the tile build's worker thread (nothing on the game thread or the GPU).
 *
 * The rules are facts about the real world, asked of the finished mesh, the terrain and the road
 * surfaces, not of the numbers the placers worked with:
 *  - a building stands on the ground: no wall foot more than FootGapM over it, all round;
 *  - the ground covers one storey of a wall at most, and never half the building;
 *  - a roof bears on its walls;
 *  - no pole, post, bench or trunk has its foot in a carriageway.
 * A building over a carriageway and steps in the road surface are counted, not fixed.
 *
 * The same tile gives the same result every time: the work is limited by counts (rounds, moves),
 * never by the clock. A tile over BudgetMs is marked (bOverBudget) and logged.
 */
namespace OsdsTileAudit
{
	inline constexpr double FootGapM = 0.05;       // the largest gap under a wall
	inline constexpr double FootingM = 0.3;        // how far a repaired wall goes into the ground (the builder's own footing)
	inline constexpr double StoreyM = 3.0;         // the ground may cover this much of a wall (a walk-out basement; estimate)
	inline constexpr double RoofGapM = 0.05;
	inline constexpr double InsideM = 0.2;         // a foot this far inside a carriageway's edge stands in the road
	inline constexpr double ClearM = 0.5;          // a moved object's distance from every carriageway
	inline constexpr double MaxMoveM = 4.0;        // further than this it is another place: the object is left out
	inline constexpr int32 MaxRounds = 2;
	inline constexpr int32 MaxMoves = 64;          // objects moved per round and tile; past it they are left out
	inline constexpr double BudgetMs = 25.0;       // reported, never acted on

	/** Off (-OsdsNoTileAudit or OSDS_NO_TILE_AUDIT=1): the check alone, for before and after. */
	OSDS_API bool FixesOn();

	/** Check and fix one built tile; the counts go into B.Audit. With bRoadSurface also the road-step and edge-step counts (slow; a report). */
	OSDS_API void Run(FOsdsTileBuild& B, bool bFix = FixesOn(), bool bRoadSurface = false);

	OSDS_API const TCHAR* RuleName(EOsdsAuditRule Rule);
	/** "floating 3 found 3 fixed 0 left; ..." for the rules with a fault. */
	OSDS_API FString Describe(const FOsdsTileAuditResult& Result);
}
