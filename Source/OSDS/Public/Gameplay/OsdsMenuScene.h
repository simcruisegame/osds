// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Templates/SharedPointer.h"

class SWidget;

/**
 * The picture behind the start screen: a drawn drive along a two-lane road from dusk through the night to dawn, with trees,
 * poles, road signs and a lit fuel station going by. Plain triangles in Slate: it needs no world, no map data and no
 * assets, so it moves from the first frame while the place loads behind it.
 */
namespace OsdsMenuScene
{
	/** Seconds each time of day lasts (dusk, night, dawn), then round again. */
	constexpr double PartS = 45.0;

	/** The moving picture; it fills what it is given and takes no input. */
	OSDS_API TSharedRef<SWidget> Make();

	/** 0 by day, 1 at full night, at a time of the loop. */
	OSDS_API double NightAt(double Seconds);
	/** The road's direction (radians from where it started) and height (m), S metres along it. */
	OSDS_API double HeadingAt(double S);
	OSDS_API double HeightAt(double S);
}
