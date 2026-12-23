// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Knowledge/OsdsSenseCore.h"

struct FOsdsFactSet;
struct FOsdsTileData;

/**
 * World Sense in the game (docs/adr/0013-world-sense.md): what kind of thing an object is, what belongs with what, and what may
 * never be. The book is data/knowledge/sense/sense.pack.txt, read once; the arithmetic is OsdsSenseCore, which knows no Unreal.
 * Asked by the tile builders on their worker threads, never in the frame. A guess here is only ever a guess: what the map says
 * is asked first by every caller.
 */
namespace OsdsSense
{
	/** osds.World.Sense, a bit mask. */
	enum EBit : int32
	{
		Lots = 1,    // lots worked out from houses and streets, with side and back fences
		Things = 2,  // what stands beside and behind a home; needs Lots
		WallLaw = 4, // no guessed lap siding on a tall building
		Nets = 8     // the small nets: what an unnamed building is, how its roof is
	};

	/** The bits in force: the console variable's, or 0 when it is 0 or the book cannot be read (one warning). Any thread. */
	OSDS_API int32 Bits();
	/** osds.World.Sense.Why: say for one home of each tile why each of its things stands there. */
	OSDS_API bool WhyOn();
	/** The shipped book; null when it is missing or refused. Any thread. */
	OSDS_API const OsdsSenseCore::Pack* Book();
	OSDS_API FString BookPath();

	/** The facts the book asks about, with how sure the place is of each. */
	OSDS_API void FactsFrom(const FOsdsFactSet& Place, OsdsSenseCore::Facts& Out);
	/** The tile's buildings, one row for each of FOsdsTileData::Buildings, prepared (areas, middles, seeds). */
	OSDS_API void BuildingsFrom(const FOsdsTileData& Data, double SideM, OsdsSenseCore::TileIn& Out);

	/**
	 * The wall law: lap siding is for low buildings, so a taller one (over the law's height) draws again among brick, render and
	 * concrete, the same at every visit. Any other wall comes back as it was. WallMat: OsdsWallMaterial; RingUnit: the outline in tile units.
	 */
	OSDS_API int32 WallByLaw(const OsdsSenseCore::Pack& Pack, int32 WallMat, double HeightM, const FIntPoint& Tile, double SideM, const TArray<FVector2d>& RingUnit);
}
