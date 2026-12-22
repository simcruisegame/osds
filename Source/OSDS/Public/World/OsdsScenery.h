// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

namespace OsdsTileDetail { struct FContext; }

/**
 * Scenery that is seen and never touched, built by rule with every tile into the Scenery layer
 * (the prop material, no collision):
 *
 * - utility poles with crossarms, wires, cables and transformers along one side of the streets and
 *   country roads that have overhead lines (the pole itself goes into Props, so a car can hit it);
 * - at a race track: grandstands with seats and a crowd along the start straight, and floodlight
 *   masts round an oval.
 *
 * - odd things that fit the place: hay bales, logs, rocks, wind pumps, cones, tyre stacks, race trailers.
 *
 * All from the road network, so it works at any place. No brands, no lettering.
 */
namespace OsdsScenery
{
	struct FLineInput
	{
		FString Class;            // road class of the vector tiles
		bool bBuiltUp = false;    // either edge is a town edge or a curb
		bool bUrbanCore = false;  // tall blocks: the lines are under the street
		bool bParkInTown = false; // a town all round, hardly a roof beside this stretch: a park's or a waterfront's road has no overhead line (estimate)
		double WidthM = 0.0;      // paved width
		/** 0..1, the same for a road in every tile (from its name). */
		double Roll = 0.0;
	};
	/** Distance between poles (m) on a road with overhead lines; 0 where the road has none. */
	OSDS_API double PoleSpacingM(const FLineInput& In);

	/** Height of a wire below the straight line between its ends at share T of a span (m): a parabola. */
	inline double SagM(double SpanM, double T) { return 4.0 * T * (1.0 - T) * 0.014 * SpanM; } // 1.4 % of the span (estimate)

	struct FCounts { int32 Poles = 0, Spans = 0, StandSegments = 0, People = 0, Masts = 0, Odd = 0; };

	/** Things people and the land leave beside a road; each place draws from its own set. */
	enum class EOddThing : uint8 { None, Bales, Logs, Rocks, WindPump, Cones, TyreStack, Hauler };
	struct FOddInput
	{
		bool bTrack = false, bPit = false, bRaceway = false; // a race track's own surface, its pit lane, a road in its grounds
		bool bTown = false, bDry = false, bGreen = false;    // a town edge; desert or steppe; woods or park beside the road
		double Roll = 0.0;                                   // 0..1
	};
	OSDS_API EOddThing PickOddThing(const FOddInput& In);

	/**
	 * What stands on a flat roof (air handlers, ducts, vents, hatches, dishes) and against a building's
	 * walls away from the street (condensers, bins, pallets). Ring: the footprint in tile metres;
	 * Street: per edge, whether it faces a street; Hash: the building's own.
	 */
	OSDS_API void BuildPlant(const OsdsTileDetail::FContext& X, const TArray<FVector2d>& Ring, const TArray<bool>& Street, double GroundM, double RoofM, uint32 Hash);

	OSDS_API FCounts Build(const OsdsTileDetail::FContext& X);
}
