// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The one rule for two roads that cross in plan: over, under or join, never two of them at once.
 *
 *  1. The map's level decides (OpenStreetMap layer; a bridge without one is 1, the ground 0, below it under 0). A plain
 *     road that measures WrongTagM or more over the "higher" one is believed instead: that tag is wrong.
 *  2. On one level the heights decide: ApartM apart (ApartDecksM for two bridges) is over and under.
 *  3. With no tag and no height to go by, a motorway's main lanes are never crossed at grade: the other road goes over
 *     (estimate: the usual US layout), or the motorway where it measures higher.
 *  4. Everything else is one level and joins, as a junction does. A road that ends at the crossing always joins.
 *
 * The road that goes over keeps ClearM from its surface to the surface below: where it measures lower it is raised,
 * eased in along the road at no more than MaxGrade, never moving a Tile's edge, a junction or the road below. Where one
 * road has several crossings the highest climb counts at each place, not their sum. Where there is no room to reach
 * KeepApartM it joins at grade, as in 4.3, and the log says so; what stands with less than TruckM of air is counted too.
 * osds.World.Crossings 0 turns it off.
 */
enum class EOsdsCross : uint8 { Join, Over, Under };
enum class EOsdsCrossWhy : uint8 { OneLevel, Tags, WrongTags, Heights, Freeway, NoRoom };

struct FOsdsCrossing
{
	/** The ribbons in FOsdsRoadNetwork::Ribbons. With bJoin, Over and Under are only the two roads. */
	int32 Over = INDEX_NONE, Under = INDEX_NONE;
	double OverS = 0.0, UnderS = 0.0;         // where along each (FOsdsRibbonStation::S)
	double OverReachM = 0.0, UnderReachM = 0.0; // half the length of each that lies over or under the other
	FVector2d P = FVector2d::ZeroVector;      // Tile metres
	double GapM = 0.0;                        // surface to surface, as built
	double RaisedM = 0.0;                     // how far the upper road was raised here
	bool bJoin = false;
	bool bLow = false;                        // over and under, but a truck would hit the deck (TruckM)
	EOsdsCrossWhy Why = EOsdsCrossWhy::OneLevel;
};

namespace OsdsCrossings
{
	/** Surface to surface: 14 ft of headroom (AASHTO Green Book, the least on local roads and collectors; freeways 16 ft)
	 *  = 4.27 m and OsdsBridges' 1.2 m deck. The helper's decks over race tracks keep the same (road-grade.mjs). */
	inline constexpr double ClearM = 5.5;
	inline constexpr double DeckM = 1.2;       // OsdsBridges' deck, under the upper road's surface
	inline constexpr double TruckM = 4.11;     // 13 ft 6 in: the lowest truck height limit of the states (FHWA; there is no federal one)
	/** Less than this is not a bridge a car can pass under: 1.2 m of deck and 2 m of air (estimate; a little over the 3 m that joins look across). */
	inline constexpr double KeepApartM = 3.2;
	inline constexpr double ApartM = 3.0;      // two plain roads: as far as the joins reach (JoinLevelM)
	inline constexpr double ApartDecksM = 1.5; // two bridges on one layer: the Seam Web's own level (estimate)
	inline constexpr double WrongTagM = 4.5;   // (estimate)
	inline constexpr double MaxGrade = 0.08;   // the steepest slope the rise adds to the road's own (estimate)
	inline constexpr double EasyGrade = 0.05;  // ... and what it adds where there is room, as an approach's climb

	struct FSide
	{
		int32 Level = 0;
		double HeightM = 0.0;
		bool bFreeway = false;
	};
	/** What A is to B. The same pair the other way round gives the opposite. */
	OSDS_API EOsdsCross Decide(const FSide& A, const FSide& B, EOsdsCrossWhy* OutWhy = nullptr);
	/** osds.World.Crossings: read once for each Tile that is built. */
	OSDS_API bool Enabled();
}
