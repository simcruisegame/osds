// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsFactSet;

/**
 * What stands around a home when no map says (data/knowledge/yard-objects.json): porch chairs, planters,
 * trash cans, a covered car on the drive. Each object has a base chance, and the facts of the place (region,
 * climate, season, district: the place knowledge graph) multiply it, so a porch in Georgia gets rocking chairs
 * and a yard in Arizona fewer planters. The same home always gets the same things. Pure data and arithmetic,
 * any thread; OsdsStreetFurniture stands them on the ground.
 */
namespace OsdsYardObjects
{
	enum class EWhere : uint8 { Porch, Wall, Side, Yard, Drive };

	struct FObject
	{
		FString Kind;
		EWhere Where = EWhere::Wall;
		double Chance = 0.0;
		/** The chance of a second one beside it. */
		double Pair = 0.0;
		TArray<TPair<FName, double>> Facts;

		double ChanceAt(const FOsdsFactSet& Place) const;
	};

	struct FTable
	{
		TArray<FObject> Objects;
		int32 MostPerHome = 4;
	};

	struct FPick
	{
		const FObject* Object = nullptr;
		int32 Count = 1;
		uint32 Hash = 0;
	};

	/** False (and Why) when the text is not a table. */
	OSDS_API bool Parse(const FString& Json, FTable& Out, FString& OutWhy);
	/** The shipped table, read once. Any thread. */
	OSDS_API const FTable& Table();
	/** The objects of one home: at most MostPerHome, one kind of seat at most, the same for the same seed and place. Skip: kinds that stand behind this home instead (OsdsLots); null: none. */
	OSDS_API void Choose(const FTable& Table, const FOsdsFactSet& Place, uint32 HomeSeed, TArray<FPick>& Out, const TSet<FString>* Skip = nullptr);
}
