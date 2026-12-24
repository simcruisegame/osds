// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "World/OsdsTileBuilder.h"

struct FOsdsTilePlan;

/**
 * Finished tiles kept on the player's disk (ADR 0005, the World cache): a place is built once and read from then on.
 *
 * What is kept is what OsdsTileBuilder::Build makes: roads, ground, buildings, placements, the ground mask and the grass
 * map. Not kept: the graphics card's buffers and the road faces of the start pick (made again from the rest, by the same
 * code), the road's history and the Brush's marks (they come after the build and run on a read tile too), and nothing live.
 *
 * A file is named after its tile, the tile size and two stamps. The code stamp is this version of the game with its data
 * files: any other one is thrown away at the start. The look stamp is every switch that is not at its default, the month
 * and the models that can be used: another look has files of its own. The inside is checked against damage before use.
 *
 * Settings, "Space for places", "Keep places for" and the clear button cover these files too (OsdsSavedPlaces).
 */
namespace OsdsSavedTiles
{
	/** Raised when what a file holds changes. */
	inline constexpr uint32 FormatVersion = 2;
	/** The map helper keeps map data for 30 days and then asks if it changed: a finished tile is no older. */
	inline constexpr int32 FullDays = 30;
	/** A tile built while a provider did not answer is good for a day, so it is whole soon after (estimate). */
	inline constexpr int32 PartialDays = 1;

	/** What a tile was made from: asked before a saved one is used. */
	struct OSDS_API FMade
	{
		FString AerialKey;
		/** The zoom-14 photograph was here (roof colours), and the sharp one's side in pixels, 0 without. */
		bool bPhoto = false;
		int32 SharpPx = 0;
		/** Some provider did not answer: PartialDays. */
		bool bPartial = false;
		/** The local AI's reading of the area (OsdsPlaceAI), 0 without. */
		uint32 Area = 0;
		FDateTime Utc = FDateTime(0);
		/** The road ends its neighbours had when it was built. */
		TArray<FOsdsSeamEnd> Contracts;
	};

	/** osds.World.SaveTiles, and not a check or a capture (they must not depend on yesterday's files); -OsdsSavedTiles asks for it there too. */
	OSDS_API bool IsOn();
	OSDS_API FString Folder();

	/** Since the program started: tiles read, tiles there but built again (Fits), files written. Any thread. */
	struct FCounts
	{
		int32 Read = 0, Refused = 0, Written = 0;
	};
	OSDS_API FCounts Counts();
	/** Tests: on, in a folder of the test's own, while it lives; it waits for the files being written before it goes. */
	class OSDS_API FForTest
	{
	public:
		explicit FForTest(const FString& InFolder);
		~FForTest();
		UE_NONCOPYABLE(FForTest);
		void WaitForWrites() const;
	};
	/** Every switch away from its default, the month, the usable models. Game thread. */
	OSDS_API FString Look();
	/** This version of the game: program, project version and data files. Worked out once; any thread. */
	OSDS_API uint64 CodeStamp();
	/** The track the tile belongs to is in the name too: a place with several courses builds the chosen one. */
	OSDS_API FString FileOf(const FIntPoint& Tile, double SideM, const FString& Look);
	OSDS_API uint32 AreaStamp(const FIntPoint& Tile);

	/** The tile as bytes, before packing: the same for two equal tiles. OutParts: where each part ends, for the tests. */
	OSDS_API void ToBytes(const FOsdsTileBuild& Build, const FMade& Made, const FOsdsTilePlan* Plan, TArray<uint8>& Out, TArray<TPair<FString, int32>>* OutParts = nullptr);
	/** False when the bytes make no whole tile. */
	OSDS_API bool FromBytes(TConstArrayView<uint8> Bytes, FOsdsTileBuild& Build, FMade& Made, TSharedPtr<FOsdsTilePlan, ESPMode::ThreadSafe>& Plan);

	/** Packed and written beside, then moved into place: a file is whole or not there. */
	OSDS_API bool Write(const FString& File, TConstArrayView<uint8> Bytes);
	/** False with why: another version, or damaged. */
	OSDS_API bool Read(const FString& File, TArray<uint8>& Bytes, FString& OutWhy);

	/** Whether a tile made so can be used now. Contracts: the road ends of the neighbours that stand. OutWhy: why not. */
	OSDS_API bool Fits(const FOsdsTileBuild& Build, const FMade& Made, const TArray<FOsdsSeamEnd>& Contracts, bool bPhotoNow, bool bSharpNow, const FDateTime& NowUtc, FString& OutWhy);

	/** The saved tile, ready to install as a built one is, or null (OutWhy; empty: none saved). Any worker. A file that is no good is deleted. */
	OSDS_API TSharedPtr<FOsdsTileBuild> Load(const FString& File, const TArray<FOsdsSeamEnd>& Contracts, TFunctionRef<bool(const FString&)> PhotoHere, bool bSharpNow, FMade& OutMade, FString& OutWhy);
	/** Copies the tile on this worker, then packs and writes it on a background one. Call it before anything takes from the build. */
	OSDS_API void SaveLater(const FString& File, const FOsdsTileBuild& Build, const FMade& Made);
	/** On the game thread, before the first tile of a world and once the models are loaded (Look reads them here). When the game closes, the file being written is finished and no other is begun. */
	OSDS_API void Start();

	/** Removes files of other versions and half-written ones. Any worker; the number removed. */
	OSDS_API int32 RemoveOld(const FString& InFolder);
}
