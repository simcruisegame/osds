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
	/** From this width a median is planted, narrower ones are concrete (estimate). */
	inline constexpr double PlantedM = 2.5;
	/** The top over the paved edge: a 6 in face from a gutter 35 mm down (OsdsRoadSection). */
	inline constexpr double TopM = 0.115;
	/** The ground under the median's own surface. */
	inline constexpr double GroundUnderM = 0.12;

	OSDS_API bool IsOn();

	/** Fills FOsdsRibbonSide::MedianM, MedianFarH and MedianRibbon of a built network. Returns the metres of side marked. */
	OSDS_API double Find(FOsdsRoadNetwork& Roads, const FOsdsTileData& Data, double SideM, TFunctionRef<bool(const FVector2d&)> IsWet);

	/**
	 * With the Seam Web, which has no raised medians yet: the strips Find marked get their cover in the ground mask, mown
	 * grass from PlantedM and paving below that, or paving where the photograph's own paving (OsdsGroundLots) has most of
	 * the strip. Then the marks are taken off again, so that nothing builds on them. Mapped lawns, paving and water stay.
	 * Returns the metres of side covered.
	 */
	OSDS_API double Cover(FOsdsRoadNetwork& Roads, TArray<FColor>& Mask, int32 Size, double SideM);

	/** Height over the paved edge line: Off metres out from an edge at OwnH, GapM from one at FarH, before the profile's own rise. */
	inline double LineAt(double OwnH, double FarH, double GapM, double Off)
	{
		return OwnH + (FarH - OwnH) * FMath::Clamp(Off / FMath::Max(GapM, 0.01), 0.0, 0.5);
	}
}
