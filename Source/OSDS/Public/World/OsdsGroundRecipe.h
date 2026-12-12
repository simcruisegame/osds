// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsTileBuild;

/**
 * The ground recipe (lab/look/tile-projector.md): what has happened to the ground, per ~0.54 m cell of a
 * tile, made once on the tile's worker from what the tile already knows (land cover, paths, roads,
 * buildings, palms). The ground shader expands it into detail from library textures at any distance, so
 * it costs texture memory and a few ALU per pixel, not a bake per view. Same tile UV as the ground mask
 * (OsdsGroundMask, north-west origin). Linear, one byte a channel:
 *   R wear: grass worn thin beside paths and in trodden patches (sand or soil shows),
 *   G grime: dirt and splash at wall bases and along road edges,
 *   B litter: leaf and frond litter and bare sand under palms,
 *   A edge: how much a cover boundary is broken up (0 far from any boundary).
 */
namespace OsdsGroundRecipe
{
	inline constexpr int32 Size = 1024; // as OsdsGroundMask::Size

	/** Fill Out (Size x Size) for a build whose Mask, Roads, BuildingFootprints and PalmInstances are made. */
	OSDS_API void Build(const FOsdsTileBuild& B, TArray<FColor>& Out);

	/**
	 * Chamfer distance (3-4 weights, in cells) from every cell to the nearest cell where Source is set;
	 * a large value where none is. Exposed for the test.
	 */
	OSDS_API void Distance(const TArray<uint8>& Source, int32 N, TArray<float>& Out);
}
