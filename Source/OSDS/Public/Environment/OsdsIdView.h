// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "World/OsdsTileBuilder.h"

class AActor;
class UWorld;

/**
 * The surface-id view for the offline repaint (lab/look/baked-ai-detail.md): `osds.Look.IdView 1`
 * turns every world tile's base colour into its layer's id colour (the ground split into grass,
 * cured grass, bare soil, sand, paved and water), and marks cars, trees, barriers and the far
 * landscape in the custom stencil buffer. The BaseColor and CustomStencil buffer dumps
 * (r.BufferVisualizationDumpFrames) then give a per-pixel surface label; `osds.Look.IdView 0` turns
 * it off. The ids are listed in data/look/id-map.json; keep the two equal.
 */
namespace OsdsIdView
{
	/** Custom stencil values for what is not a tile layer. */
	enum EStencil : int32
	{
		PlayerCar = 10,
		TrafficCar = 11,
		Tree = 20,
		Barrier = 30,
		Bridge = 31,
		Signal = 32,
		FarLandscape = 40,
	};

	/** The base colour a tile layer shows in the id view (linear). */
	OSDS_API FLinearColor LayerColour(EOsdsTileLayer Layer);

	/** The stencil for an actor (0: none, a tile's id is its base colour). */
	OSDS_API int32 StencilFor(const AActor* Actor);

	/** Turns the id view on or off in a world. Returns the number of actors changed. */
	OSDS_API int32 Apply(UWorld* World, bool bOn);
}
