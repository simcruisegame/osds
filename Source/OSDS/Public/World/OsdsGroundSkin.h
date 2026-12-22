// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The ground skin (4.0): each map tile's ground is drawn with the USDA's own source photograph (NAIP, 0.3 to 0.6 m a
 * pixel, US public domain), 1024 then 2048 px over a zoom-16 tile, where the basemap photograph the game drew before is the same
 * picture blurred to about 1.5 m. Parking lines, kerbs, wheel tracks and mowing stripes are in it.
 *
 * - Want asks for the tiles round and ahead of the car before they are built, nearest first: the small picture,
 *   then the sharp one. Begin hands a build its tile's job. The pictures are kept in the map cache for good.
 * - Finish waits a moment at the end of the build; a later or sharper answer fades in over what was drawn.
 * - The photograph is pulled a third of the way to the colours of the basemap one it replaces, over 15 m cells,
 *   so two flights of different years meet more softly.
 * - Pack stores a picture in BC1 blocks (an eighth of the video memory).
 */
namespace OsdsGroundSkin
{
	struct FJob;

	/** Null when off (osds.World.GroundSkin 0) or outside the country the photographs cover. Any thread. */
	OSDS_API TSharedPtr<FJob, ESPMode::ThreadSafe> Begin(const FIntPoint& Tile, const FString& CacheDir);
	/** The tiles whose photographs are worth asking for now, best first (tile coordinates, fractional). Pure. */
	OSDS_API TArray<FIntPoint> Around(const FVector2d& Focus, const FVector2d& Ahead);
	/** Ask for these tiles in this order; the others are asked for no more. */
	OSDS_API void Want(const TArray<FIntPoint>& Tiles, const FString& CacheDir);
	/** Waits Seconds at most for a picture: Pixels (the basemap photograph of the tile) becomes it. 0: none; 1: the small one; 2: the sharp one. */
	OSDS_API int32 Finish(FJob& Job, double Seconds, TArray<FColor>& Pixels, int32& Width, int32& Height);
	/** The file of the Level (1 or 2) picture, here or not. */
	OSDS_API FString FileOf(const FJob& Job, int32 Level);
	/** The tile draws the picture made sharper from these (OsdsGroundUpscale): a late one must not replace it. */
	OSDS_API void Upscaled(FJob& Job);
	/** What the tile draws: 1 and 2 as Finish, 3 made sharper, 4 a state's own 2048 px photograph (OsdsStatePhotos), 5 its 4096 px one, or the 2048 px one made sharper. */
	OSDS_API int32 DrawnRank(const FJob& Job);
	OSDS_API void SetDrawnRank(FJob& Job, int32 Rank);
	/** The photograph on disk as it is drawn over Base (the small one is enough: its colours count). Any thread. */
	OSDS_API bool ReadDrawn(const FJob& Job, const TArray<FColor>& Base, int32 BaseSize, TArray<FColor>& Pixels, int32& Size);
	/** The photograph as it was taken, if it is on disk now; never waits. The small one first: 0.45 m is enough for a roof. Any thread. */
	OSDS_API bool ReadNow(const FJob& Job, TArray<FColor>& Pixels, int32& Size);
	/** No sharper picture will come (for now: one that gave up is tried again later). */
	OSDS_API bool IsDone(const FJob& Job);
	OSDS_API bool HasPicture(const FJob& Job);
	/** A picture can still come soon, so a build may wait a moment for it. False: done, or both services asked us to wait (OsdsHostPause). */
	OSDS_API bool CanCome(const FJob& Job);
	/** No picture here and none can come soon (given up, or both services wait): the build makes the best of the basemap photograph. */
	OSDS_API bool GoesWithout(const FJob& Job);
	/** The address of service 0 or 1. */
	OSDS_API const TCHAR* ServiceUrl(int32 Service);
	/** Give(level) on a worker for each picture better than Drawn: at once if it is here already, else when it comes. */
	OSDS_API void Await(const TSharedPtr<FJob, ESPMode::ThreadSafe>& Job, int32 Drawn, TFunction<void(int32)> Give);
	/** A service's answer for the Level (1 or 2) picture. bRefused: the service is busy, which says nothing about the tile. */
	OSDS_API void Answered(const TSharedPtr<FJob, ESPMode::ThreadSafe>& Job, int32 Level, bool bOk, bool bRefused = false);
	/** For the tests: send nothing, and move the retry clock on. */
	OSDS_API void HoldRequests(bool bHold);
	OSDS_API void SkipSeconds(double Seconds);
	/** After a Finish that gave less than 2: a better picture is handed over when it is here (Key: the texture's). Touch may change its pixels first (on a worker). */
	OSDS_API void WhenHere(const TSharedPtr<FJob, ESPMode::ThreadSafe>& Job, const FString& Key, const TArray<FColor>& Base, int32 BaseSize, int32 Drawn,
		TFunction<void(TArray<FColor>& Pixels, int32 Size)> Touch = nullptr);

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
