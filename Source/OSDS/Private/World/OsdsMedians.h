// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class FOsdsRoadNetwork;
struct FOsdsTileData;

/**
 * The raised median of a divided town street (osds.World.Medians). The map draws two one-way roads and nothing between
 * them, so each inner side fell to the flush town edge and the strip was bare terrain: folded, sunk by a cell beside the
 * lower road, with a black skirt where the two roads differ in height (Michigan Avenue, Chicago, 2026-12-21).
 *
 * Find marks the facing sides: two one-way carriageways (or one and a one-way service ramp) that run side by side in a
 * town, with nothing built, wet or bridged between them. Each side then builds its own half: a kerb, and one surface that
 * runs straight from its kerb top to the middle, where the other half meets it. The terrain is held just under that.
 */
namespace OsdsMedians
{
	/** The strip between the two paved edges, m. Wider ground is a park's, narrower keeps the two flush edges (estimates). */
	inline constexpr double MinGapM = 0.6, MaxGapM = 15.0;
	/** ... beside a service ramp: past this it is a yard or a verge, not a median (estimate). */
	inline constexpr double MaxServiceGapM = 6.0;
	/** Shorter runs are a gap in the data, not a median (estimate). */
	inline constexpr double MinLengthM = 15.0;
	/** From this width a median can be planted, narrower ones are concrete (estimate). */
	inline constexpr double PlantedM = 2.5;
	/** The top over the paved edge: a 6 in face from a gutter 35 mm down (OsdsRoadSection). */
	inline constexpr double TopM = 0.115;
	/** The ground under the median's own surface. */
	inline constexpr double GroundUnderM = 0.12;
	/** With the Seam Web, a bed's ground under the kerb's top (estimate). */
	inline constexpr double BedUnderM = 0.02;

	/** Less green than this over a strip is a passing leaf, not a bed (estimate). */
	inline constexpr double BedShare = 0.05;
	/** Where a bed begins and ends: this much paved nose, then the bed widens over BedTaperM (estimates). */
	inline constexpr double NoseM = 1.5, BedTaperM = 3.0;

	OSDS_API bool IsOn();

	/** Fills FOsdsRibbonSide::MedianM, MedianFarH and MedianRibbon of a built network. Returns the metres of side marked. */
	OSDS_API double Find(FOsdsRoadNetwork& Roads, const FOsdsTileData& Data, double SideM, TFunctionRef<bool(const FVector2d&)> IsWet);

	/**
	 * What lies on each strip Find marked, into FOsdsRibbonSide::MedianBed: planted where the map has a lawn or the photograph
	 * shows leaves (Green, OsdsGroundLots::Greens; may be empty), in a bed as wide as they are; paved from kerb to kerb without
	 * such evidence, and under PlantedM. Reads the ground mask, changes nothing in it. Returns the metres of side with a bed.
	 */
	OSDS_API double Dress(FOsdsRoadNetwork& Roads, const TArray<FColor>& Mask, int32 Size, double SideM, const TArray<uint8>& Green);

	/**
	 * A flush town edge had a 1.5 m strip of gravel and soil past it wherever it was: in front of shops, beside a paved lot and
	 * along a paved median (Michigan Avenue, 2026-12-23). Marks FOsdsRibbonSide::PavedVerge where the ground there is paving in
	 * the mask, and where it lies between two carriageways, one of them one-way, or between the road and a walk that a photograph
	 * shows no green before, with no lawn or leaves on it; the mask gets paving over such a strip, but not where the photograph
	 * is green. Country edges, motorways, trunk roads, unpaved roads, race tracks and roads on an oval are left alone.
	 * After Find. Returns the metres of side marked.
	 */
	OSDS_API double PaveVerges(FOsdsRoadNetwork& Roads, TArray<FColor>& Mask, int32 Size, double SideM, const TArray<uint8>& Green);

	/** Height over the paved edge line: Off metres out from an edge at OwnH, GapM from one at FarH, before the profile's own rise. */
	inline double LineAt(double OwnH, double FarH, double GapM, double Off)
	{
		return OwnH + (FarH - OwnH) * FMath::Clamp(Off / FMath::Max(GapM, 0.01), 0.0, 0.5);
	}
}
