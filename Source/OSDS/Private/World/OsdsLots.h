// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Knowledge/OsdsSenseCore.h"

namespace OsdsTileDetail { struct FContext; }
struct FOsdsTileBuild;
struct FOsdsFactSet;

/**
 * World Sense on a tile (docs/adr/0013-world-sense.md, osds.World.Sense bits 1 and 2): works out the homes' lots from the houses
 * and streets, then draws their side and back fences and stands what belongs beside and behind a home. All of it is guessed, so
 * what the map has, and what stands already, always wins. OsdsSenseCore decides; this file feeds it the tile and draws its answer.
 */
namespace OsdsLots
{
	struct FPlan
	{
		OsdsSenseCore::TileIn In;
		std::vector<OsdsSenseCore::Lot> Lots;
		int32 Bits = 0;
		double PlanMs = 0.0;
		/** The front yard's kinds that this step stands behind the house instead. */
		TSet<FString> BackKinds;
		TSet<int32> WithBackyard;

		/** What the front yard leaves out for a home (a FOsdsTileData::Buildings row); null: nothing. */
		const TSet<FString>* SkipInFront(int32 Building) const { return WithBackyard.Contains(Building) ? &BackKinds : nullptr; }
	};

	struct FStats
	{
		int32 Homes = 0, Lots = 0, Fenced = 0, Lost = 0, Pieces = 0, Bays = 0, Triangles = 0, Vertices = 0, Dropped = 0, Things = 0, Scenes = 0, Asked = 0;
		double Ms = 0.0;
	};

	/** The tile's lots, once its drives are planned. Null when the switch is off, and where no home has a lot: a race track, a dense core. */
	TUniquePtr<FPlan> Plan(const OsdsTileDetail::FContext& Context, const FOsdsFactSet& Place);
	/** Fences and things, last of the street furniture: everything mapped stands by then. InFront: things stood in front, by building. */
	void Build(const OsdsTileDetail::FContext& Context, FPlan& Plan, const TMap<int32, int32>& InFront, FStats* OutStats = nullptr);

	/** World Sense's things and fences on a tile, for the trees that are planted after them. */
	class FTrunkRoom
	{
	public:
		explicit FTrunkRoom(const FOsdsTileBuild& InBuild);
		/** A trunk with no room steps aside, 1.6 m at most (estimate). 0: it was clear, 1: moved, -1: no room. */
		int32 Clear(FVector2d& Trunk) const;
	private:
		struct FItem { FVector2d A, B; double RadiusM; };
		const FOsdsTileBuild& Build;
		TArray<FItem> Items;
		TMultiMap<FIntPoint, int32> Cells;
	};
}
