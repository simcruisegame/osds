// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

namespace OsdsTileDetail { struct FContext; }
struct FOsdsTileBuild;

/**
 * Where the people and animals of a tile may go when a car comes (World/OsdsBeingBrain.h): the free ground round each, kept as
 * its reach in 24 directions with the slope of the ground. Worker thread, while the ground plan is still there.
 */
namespace OsdsBeingRooms
{
	/** How far a person, a dog and a cow may go from its place (m; estimates: a car's width and room, a yard, a corner of a pasture). */
	constexpr double PersonM = 4.0, DogM = 7.0, CowM = 20.0;
	/** After everything that stands has its place. */
	void Bake(const OsdsTileDetail::FContext& X);
	/** What is put on the tile after that: stop signs and parked cars. */
	void CutLate(FOsdsTileBuild& B);
	/**
	 * After the Seam Web: feet back on the ground, at every point of a walker's way too. The web raises the ground behind a
	 * sidewalk to the walk's edge (about 20 cm), after the people's places were planned on the ground from before that.
	 */
	void Settle(FOsdsTileBuild& B);
}
