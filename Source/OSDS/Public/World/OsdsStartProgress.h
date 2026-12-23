// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "Templates/SharedPointer.h"

struct FOsdsTileData;

/**
 * How far each map tile of a start is, told by the worker that builds it as it passes each part, and the roads of the
 * tiles whose map is read. The loading screen counts and draws these: nothing in it is a guess.
 *
 * One book per start (AOsdsWorldStreamer::StartAt). A worker writes in the book its job was started with, so a job of
 * the last place never counts for this one.
 */
namespace OsdsStartProgress
{
	/** In the order OsdsTileBuilder::Build does them. Roads: the asphalt, kerbs and sidewalks are made; their paint comes after the buildings. */
	enum class EStage : uint8 { None, Map, Ground, Roads, Buildings };

	/** One road of a tile, for the loading screen's map: points in tile units, few of them. */
	struct FRoad
	{
		TArray<FVector2f> Points;
		/** 0 a street, 1 a main road, 2 a race track. */
		uint8 Kind = 0;
	};
	using FRoads = TArray<FRoad>;

	class OSDS_API FBook
	{
	public:
		/** The tile has passed this stage. A stage never goes back. Any thread. */
		void Note(const FIntPoint& Tile, EStage Stage);
		/** The tile's map is read: keeps its roads, and notes EStage::Map. SideM: the tile's side in metres. Any thread. */
		void NoteMap(const FOsdsTileData& Data, double SideM);
		EStage StageOf(const FIntPoint& Tile) const;
		/** The roads of a tile, null until its map is read. They never change after that. */
		TSharedPtr<const FRoads, ESPMode::ThreadSafe> RoadsOf(const FIntPoint& Tile) const;

	private:
		mutable FCriticalSection Lock;
		TMap<FIntPoint, EStage> Stages;
		TMap<FIntPoint, TSharedPtr<const FRoads, ESPMode::ThreadSafe>> Roads;
	};
	using FBookPtr = TSharedPtr<FBook, ESPMode::ThreadSafe>;

	/** The most line pieces kept for a tile: main roads first (a city tile has thousands). */
	constexpr int32 MaxSegments = 500;
	/** The roads worth drawing on a map a few hundred pixels wide: no driveways, main roads first, points 10 m apart. */
	OSDS_API FRoads DrawnRoads(const FOsdsTileData& Data, double SideM);

	/** While it lives, Passed() on this thread writes in this book for this tile (a null book: nowhere). */
	class OSDS_API FScope
	{
	public:
		FScope(const FBookPtr& Book, const FIntPoint& Tile);
		~FScope();
		UE_NONCOPYABLE(FScope);

	private:
		FBook* WasBook;
		FIntPoint WasTile;
	};
	/** OsdsTileBuilder::Build calls it after each part. Costs nothing outside a scope. */
	OSDS_API void Passed(EStage Stage);

	/** How many of the tiles a start waits for have passed each stage; a tile that stands has passed them all. */
	struct FCount
	{
		int32 Total = 0;
		int32 Map = 0, Ground = 0, Roads = 0, Buildings = 0;
		/** Stands whole: collision, props, plants and signs too. */
		int32 Whole = 0;

		void Add(EStage Stage, bool bWhole)
		{
			++Total;
			Map += bWhole || Stage >= EStage::Map ? 1 : 0;
			Ground += bWhole || Stage >= EStage::Ground ? 1 : 0;
			Roads += bWhole || Stage >= EStage::Roads ? 1 : 0;
			Buildings += bWhole || Stage >= EStage::Buildings ? 1 : 0;
			Whole += bWhole ? 1 : 0;
		}
	};
}
