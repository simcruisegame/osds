// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsLandPolygon;
struct FOsdsTileData;

/**
 * Why a land polygon is or is not drawn as water. The map's water layer keeps every source tag
 * (helper/atlas.mjs); the game shows the safe look, dry ground, where the data says the water is
 * there only part of the year or runs under the ground.
 */
enum class EOsdsWaterReason : uint8
{
	/** Not on the water layer. */
	NotWater,
	/** A lake, pond, river or dock with water all year: drawn. */
	Open,
	/** Ocean, sea or bay: drawn, with the sea's look. */
	Sea,
	/** A swimming pool: wet ground under it, no sheet of water here. */
	Pool,
	/** Dry most of the year (OpenMapTiles intermittent=1: a seasonal pond, a playa, a wash): ground. */
	Intermittent,
	/** In a culvert or tunnel (brunnel=tunnel): ground. */
	Culvert,
	Count
};

namespace OsdsWater
{
	OSDS_API EOsdsWaterReason ReasonFor(const FOsdsLandPolygon& Land);
	/** A sheet of water is drawn (Open, Sea). */
	OSDS_API bool IsDrawn(EOsdsWaterReason Reason);
	/** The ground is wet there (drawn water, or a pool). */
	OSDS_API bool IsWet(EOsdsWaterReason Reason);
	/** A short code for logs and the view legend ("open", "intermittent", ...). */
	OSDS_API const TCHAR* Code(EOsdsWaterReason Reason);
	OSDS_API FColor ViewColour(EOsdsWaterReason Reason);

	/** One line per tile: how many water polygons for each reason ("open 2, intermittent 1"). Empty with no water. */
	OSDS_API FString Describe(const FOsdsTileData& Data);

	/**
	 * -OsdsScanView: the water polygons coloured by reason, Saved/Scan/view/<x>_<y>-water.png
	 * (Size x Size, north up). False when the tile has no water layer polygon.
	 */
	OSDS_API bool WriteReasonView(const FOsdsTileData& Data, int32 Size = 256, FString* OutPath = nullptr);
}
