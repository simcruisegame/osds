// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * What the walls of a place are built of, and the colours they are painted (osds.World.WallMix).
 *
 * The shares are counted, not guessed: homes from the EIA Residential Energy Consumption Survey 2020 by state and age,
 * other buildings from the EIA Commercial Buildings Energy Consumption Survey 2018 by census division, use and age
 * (lab/wall-mix/make_wall_mix.py). California is split where its building does: the marine coast in wood and stucco,
 * the rest in stucco. The colours are (estimate): no open survey of house paint was found.
 */
namespace OsdsWallMix
{
	/** osds.World.WallMix, and off in the tests that check the older rules. */
	OSDS_API bool IsOn();
	OSDS_API extern bool bEnabled;

	enum class EUse : uint8 { House, Flats, Mobile, Office, Shop, Warehouse, Lodging, Other };

	struct FPlace
	{
		double LatDeg = 0.0, LonDeg = 0.0;
		bool bArid = false;      // the place graph's climate:arid
	};

	struct FBuilding
	{
		EUse Use = EUse::Other;
		int32 YearBuilt = 0;     // 0: not known
		bool bBefore1945 = false, bAfter1975 = false; // the place graph's era where there is no year
		double HeightM = 0.0;
		/** USACE NSI construction class (wood, masonry, steel, concrete), or empty. */
		FString Construction;
		/** The aerial photograph shows a clay-red roof. */
		bool bTileRoofSeen = false;
	};

	/** The two-letter state at a place; "C1" the marine coast of California, "C2" the rest of it. */
	OSDS_API FString AreaAt(double LatDeg, double LonDeg);

	/** The chance of each wall material (OsdsWallMaterial order: render, brick, siding, block, stone, concrete, metal), summing to 1. */
	struct FShares
	{
		float P[7] = {};
		/** Of the siding walls, how many are wood (the rest vinyl, fibre cement or aluminium). */
		float WoodOfSiding = 0.5f;
	};
	OSDS_API FShares SharesFor(const FPlace& Place, const FBuilding& Building);

	/** The paint of a wall of Material (linear). Roof: the roof's colour from the aerial photograph, or null. Near: the walls close by,
	 *  which it tries not to repeat. bWood: siding of painted wood. */
	OSDS_API FLinearColor ColourFor(const FPlace& Place, const FBuilding& Building, int32 Material, bool bWood, uint32 Hash,
		const FLinearColor* Roof = nullptr, TConstArrayView<FLinearColor> Near = {});

	/** How far apart two paints look: the distance in sRGB, 0..1.7. */
	OSDS_API float PaintDistance(const FLinearColor& A, const FLinearColor& B);

	/** True for a colour (linear) brick is made or painted in: clay red, brown, buff, grey, white. False for blue, green, pink or bright yellow. */
	OSDS_API bool IsBrickColour(const FLinearColor& Colour);

	/** True for a place graph palette that only a climate rule chose: the mix knows the place better. */
	OSDS_API bool IsClimateGuess(FName Palette);
}
