// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsTileData;

/**
 * Paved lots and yards (4.3). The map's ground mask knew sidewalks only: parking lots, yards and forecourts were
 * "unmapped ground", which the ground material turns into wild grass, so a store stood in lumpy whitish turf with the
 * photograph's parked cars in it as dark blobs (Newark, Ohio, 2026-12-20).
 *
 * - Find reads pavement from the tile's sharp photograph: ground with the hue of the tile's own mapped roads, smooth,
 *   near buildings, not a roof and not green. The lots the map does have (Overture, OpenStreetMap amenity=parking) are
 *   added whole, less what is green in them.
 * - Paint writes them into the ground mask (OsdsGroundMask: G and B both full = a lot).
 * - FadeCars takes parked cars and their shadows out of the photograph, only where a car-sized thing stands on
 *   pavement seen all round it.
 * - DrawBays paints faint bay lines, only in lots the map calls parking: detail, not a measured layout.
 *
 * Sizes and shares are estimates, tuned on photographs of Ohio, San Francisco and New York. osds.Ground.Lots 0: off.
 */
namespace OsdsGroundLots
{
	inline constexpr int32 Size = 1024; // the ground mask's, and the small source photograph's

	/** What the map knows of a tile, as Size x Size rasters (0 or 1). */
	struct FPlace
	{
		double PxM = 0.5;
		TArray<uint8> Roof;   // building outlines
		TArray<uint8> Near;   // within 45 m of one, or in a mapped lot
		TArray<uint8> Road;   // paved carriageways (their hue is the pavement's in this photograph)
		TArray<uint8> Mapped; // mapped parking
		TArray<TArray<FVector2d>> Bays; // the mapped lots' outer rings, tile units
	};

	OSDS_API bool IsOn();
	OSDS_API FPlace MakePlace(const FOsdsTileData& Data, double TileSizeM);
	/** Photo: Size x Size, or twice that; empty: the mapped lots alone. Lot: Size x Size, 0 or 1. Returns its share of the tile. Pure. */
	OSDS_API double Find(const TArray<FColor>& Photo, int32 PhotoSize, const FPlace& Place, TArray<uint8>& OutLot);
	/** Where the photograph shows leaves or grass, Size x Size, 0 or 1; empty without a sharp photograph. Pure. */
	OSDS_API void Greens(const TArray<FColor>& Photo, int32 PhotoSize, TArray<uint8>& OutGreen);
	/** Into the ground mask; mapped lawns, sidewalks and water stay, mapped parking wins over a lawn. Pure. */
	OSDS_API void Paint(const TArray<uint8>& Lot, const FPlace& Place, TArray<FColor>& Mask);
	/** The lots of a painted ground mask. */
	OSDS_API void FromMask(const TArray<FColor>& Mask, TArray<uint8>& OutLot);
	/** Photo (PhotoSize square, a multiple of Size) loses the cars on the lots; returns how many groups were faded. Pure. */
	OSDS_API int32 FadeCars(TArray<FColor>& Photo, int32 PhotoSize, const TArray<uint8>& Lot, double PxM);
	/** Bay lines into a photograph of PxM metres a pixel. */
	OSDS_API void DrawBays(TArray<FColor>& Photo, int32 PhotoSize, double TileSizeM, const TArray<TArray<FVector2d>>& Rings, const TArray<uint8>& Lot);
}
