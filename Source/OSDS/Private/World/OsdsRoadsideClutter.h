// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "World/OsdsCellContext.h"

namespace OsdsTileDetail { struct FContext; }

/**
 * The roadside and yard clutter of a tile: the CARLA models (OsdsCarlaCatalog) a street, a
 * suburb and a country road carry, placed by rule from data/carla/clutter.json. The setting of
 * each 32 m cell side comes from the tile's context record (OsdsCellContext: the road edge,
 * the land use); a rule gives per 100 m of that setting how many of a kind stand how far from
 * the paved edge, and where its numbers come from (a source, or "(estimate)"). Everything is
 * seeded from the cell's seed (OSM way and 32 m station), so a rebuilt tile is the same, and
 * every kind is drawn to its own distance (the catalogue's cull_m). Poles use the poles OSM
 * maps (man_made=utility_pole, power=pole) and fill in only where the tile maps none.
 *
 * Off with osds.World.Clutter 0; osds.World.Clutter 0.5 halves every density.
 */
namespace OsdsRoadsideClutter
{
	enum class ESetting : uint8 { City, Suburb, Rural, Any };

	/** One line of data/carla/clutter.json. */
	struct FRule
	{
		FString Id;
		ESetting Setting = ESetting::Any;
		FString Kind;
		/** A model's key must start with one of these (empty: any model of the kind). */
		TArray<FString> KeyPrefixes;
		/** Scatter: expected count per 100 m of one road side. Run: ignored. */
		double Per100M = 0.0;
		/** Distance from the paved edge (m), min and max. */
		double OffsetMin = 1.0;
		double OffsetMax = 2.0;
		/** along: the model's length lies along the road; across: faces the road; random. */
		FString Facing = TEXT("random");
		/** A run: the pieces stand end to end (spacing from the model's length, or SpacingM) on a share of the ways. */
		bool bRun = false;
		double RunShare = 0.0;
		double SpacingM = 0.0;
		/** Land uses this rule is limited to (commercial, residential, built, green, open ...); empty: any. */
		TArray<FString> LandUses;
		FString Source;
	};

	struct FStats
	{
		int32 Placed = 0;
		int32 Poles = 0;
		int32 MappedPoles = 0;
	};

	/** The rules (read once; empty when the file is missing or a line is malformed). */
	const TArray<FRule>& Rules();
	/** Parses clutter.json text; false with Error set for the first bad line (also the data test's entry). */
	bool ParseRules(const FString& Json, TArray<FRule>& Out, FString& Error);

	/** The setting of a cell side: Kerb edge on commercial or built land is City, a kerbed or town edge on residential land Suburb, a rural edge Rural. */
	ESetting SettingOf(const FOsdsCellSide& Side);
	/** Whole count for an expected count, from a unit random number (so the mean is kept). */
	int32 CountFor(double Expected, double Unit);

	void Build(const OsdsTileDetail::FContext& Context, FStats* OutStats = nullptr);
}
