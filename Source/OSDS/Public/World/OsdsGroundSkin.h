// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The ground skin (4.0): each map tile's ground is drawn with the USDA's own source photograph (NAIP, 0.3 to 0.6 m a
 * pixel, US public domain), 2048 px over a zoom-16 tile, where the basemap photograph the game drew before is the same
 * picture blurred to about 1.5 m. Parking lines, kerbs, wheel tracks and mowing stripes are in it.
 *
 * - Begin asks for a tile's photograph when its build starts; it is kept in the map cache for good.
 * - Finish waits a moment at the end of the build; a later answer fades in over the first photograph.
 * - The photograph is pulled a third of the way to the colours of the basemap one it replaces, over 15 m cells,
 *   so two flights of different years meet more softly.
 * - Pack stores a picture in BC1 blocks (an eighth of the video memory).
 */
namespace OsdsGroundSkin
{
	struct FJob;

	/** Null when off (osds.World.GroundSkin 0) or outside the country the photographs cover. Any thread. */
	OSDS_API TSharedPtr<FJob, ESPMode::ThreadSafe> Begin(const FIntPoint& Tile, const FString& CacheDir);
	/** True when the photograph is here within Seconds: Pixels (the basemap photograph of the tile) becomes it. */
	OSDS_API bool Finish(FJob& Job, double Seconds, TArray<FColor>& Pixels, int32& Width, int32& Height);
	/** The service has answered, with a photograph or without. */
	OSDS_API bool IsDone(const FJob& Job);
	/** After a Finish that came too early: the photograph is handed over as soon as it is here (Key: the texture's). */
	OSDS_API void WhenHere(const TSharedPtr<FJob, ESPMode::ThreadSafe>& Job, const FString& Key, const TArray<FColor>& Base, int32 BaseSize);

	/** Share (0 to 1) of the way to the colours of Base (its size) over cells of a 32nd of the picture, the detail of Skin. Pure. */
	OSDS_API void MatchColours(TArray<FColor>& Skin, int32 Size, const TArray<FColor>& Base, int32 BaseSize, float Share = 1.0f);
	/** True when the picture is a photograph and not an empty frame (no flight there). Pure. */
	OSDS_API bool IsPhotograph(const TArray<FColor>& Pixels);

	/** A mip chain in place as BC1 blocks, two FColor of memory a 4 x 4 block (CreateTextureFromMips knows it by its size). */
	OSDS_API void Pack(TArray<TArray<FColor>>& Mips, int32 Width, int32 Height);
	inline int64 PackedColours(int32 Width, int32 Height) { return static_cast<int64>(FMath::Max(1, (Width + 3) / 4)) * FMath::Max(1, (Height + 3) / 4) * 2; }
	/** One 4 x 4 block (row by row) into 8 bytes, and back (for the tests). */
	OSDS_API void PackBlock(const FColor In[16], uint8 Out[8]);
	OSDS_API void UnpackBlock(const uint8 In[8], FColor Out[16]);
}
