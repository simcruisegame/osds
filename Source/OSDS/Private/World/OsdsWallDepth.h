// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * Walls with depth (osds.World.WallDepth): the panes stand back in the wall, shops have doors, no window drowns in a
 * slope, and a colour word from the map becomes a paint somebody sells.
 *
 * The depth is traced in the building shader (ADR 0006: the panes stay there): the view ray goes into the opening and meets
 * a side of it or the glass behind. It is the same sum at every distance, so nothing switches or pops, and it adds no triangle.
 */
namespace OsdsWallDepth
{
	/** 0 the 4.3 walls; 1 set-back windows, paints and slopes; 2 also shop doors, window types and brick heads. In OsdsWorldTile.cpp. */
	OSDS_API int32 Level();

	/** A shop front is cut into whole bays of about this, metres. */
	inline constexpr double ShopBayM = 3.6;
	/** A shop door's opening, metres: a 3 ft (0.91 m) leaf in its frame. */
	inline constexpr double ShopDoorM = 1.1;

	/**
	 * The door openings of a shop front LenM long, as (from, to) along it: every second bay has one, so a shop is about
	 * 7.2 m (24 ft) wide (estimate). The shader works out the same bays (OsdsWorldResources). None on a front of 3.6 m or less.
	 */
	OSDS_API void ShopDoors(double LenM, int32 SeedBin, TArray<FVector2d>& Out);

	/**
	 * A colour mapped on a building, as a paint, brick or stone could have it. Mappers often give a web colour word
	 * (#fafad2 "light goldenrod yellow", #ffff00, #ffa500), which on a wall is a toy's colour: its strength is held to what
	 * exterior paints reach at that hue, and lemon and green yellows go to ochre. A colour within those limits comes back unchanged.
	 */
	OSDS_API FLinearColor RealPaint(const FLinearColor& Mapped);

	/**
	 * How many of a wall's lowest window rows the ground hides at one bay: the sill (0.95 m over its floor) must stand
	 * clear of the ground by 0.2 m (estimate).
	 */
	OSDS_API int32 RowsUnderGround(double GroundM, double GradeM, double StoreyM);
}
