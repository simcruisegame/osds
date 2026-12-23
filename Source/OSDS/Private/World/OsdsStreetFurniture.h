// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

namespace OsdsTileDetail { struct FContext; }
struct FOsdsFactSet;

/**
 * Street furniture on a tile (Props layer), at real size: what OpenStreetMap maps where it
 * maps it (benches, litter bins, bicycle racks, USPS collection boxes, fire hydrants,
 * bollards, bus stop flags and shelters, picnic tables; OsdsFurniture data), moved
 * behind the kerb when mapped in the road, and fire hydrants by rule where the map has
 * none (every 300 ft along curbed streets). Colours follow the place knowledge graph
 * (hydrant:*, bench:*, bin:*, bollard:*, street_metal:* facts of the region), or an
 * object's own OSM colour.
 */
namespace OsdsStreetFurniture
{
	struct FStats
	{
		int32 Mapped = 0;
		int32 Inferred = 0;
	};

	/** Lays out the homes' driveways (FOsdsTileBuild::Drives), once the buildings stand; Build draws the same ones. */
	void PlanDrives(const OsdsTileDetail::FContext& Context);
	void Build(const OsdsTileDetail::FContext& Context, FStats* OutStats = nullptr);
	/**
	 * One piece by rule at a spot the caller has checked (OsdsAssetDressing): bicycle_parking, post_box or street_cabinet, at
	 * P (tile m) on height Z, its front toward ToRoad. False when this build cannot draw the kind (a cabinet needs its model).
	 */
	bool StandByRule(const OsdsTileDetail::FContext& Context, const FOsdsFactSet& Facts, FName Kind, const FVector2d& P, const FVector2d& ToRoad, double Z, uint32 Hash);
	/** One model of a kind (OsdsStreetProps) in its own colours at P (tile m) on height Z, its front toward Front; the caller has checked the spot. False: no usable model. */
	bool StandModel(const OsdsTileDetail::FContext& Context, const FString& Kind, const FVector2d& P, const FVector2d& Front, double Z, uint32 Hash);
}
