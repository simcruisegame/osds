#pragma once

#include "CoreMinimal.h"
#include "World/OsdsRoadNetwork.h"

/**
 * Transitions (ADR 0008, docs/transitions.md): where a road meets the ground, a rule with a width,
 * a shape and spill, by setting. The data is data/knowledge/transitions.json; this is its reader.
 * One row gives the ground's shape and the material blend, so the two always agree.
 */
enum class EOsdsTransition : uint8
{
	CityKerbGutter = 0,
	SuburbanEdge,
	RuralShoulderDitch,
	HighwayShoulder,
	GravelRoad,
	Driveway,
	WallBase,
	TrackRunoff,
	Count
};

struct FOsdsTransitionSpill
{
	FString Material;      // a Material knowledge id
	double Weight = 0.0;   // the weights of a row sum to 1
	double ReachM = 0.0;   // how far past the paved edge this material reaches
};

struct OSDS_API FOsdsTransition
{
	FName Id;
	FString RoadMaterial;
	TArray<FString> GroundMaterials;
	// Ground shape beyond the paved edge (metres; runs are horizontal metres per metre of height).
	double EdgeWidthM = 0.0, EdgeDropM = 0.0, KerbRevealM = 0.0;
	double ForeslopeRun = 0.0, DitchDepthM = 0.0, DitchBottomM = 0.0, BackslopeRun = 0.0, FillSlopeRun = 0.0, ReachM = 0.0;
	// Material blend.
	double BlendWidthM = 0.0, RaggednessM = 0.0, FadeM = 0.0;
	TArray<FOsdsTransitionSpill> Spill;

	/** Spill weights by material family (gravel, soil, turf and grass) as the terrain shader reads them. */
	FLinearColor SpillRgb() const;
	/** The furthest any spill reaches. */
	double SpillReachM() const;
	/** True when a width the realism lint (ADR 0008) forbids to be zero is zero. */
	bool HasZeroWidth() const;
};

/** The one rule where two paved pieces meet (transitions.json paved_joins, with the sources; docs/transitions.md, Paved
 *  joins). The numbers here are used only when the file cannot be read; OSDS.World.PavedJoins fails when they differ. */
struct OSDS_API FOsdsPavedJoins
{
	double MaxStepM = 0.02, MaxApronStepM = 0.1, MaxRolloverPct = 4.0, MaxCreaseDeg = 30.0;
	/** The piece that yields lies this far under the other. */
	double YieldUnderM = 0.02;
	/** Below an oval's bottom edge the banking rounds off to level over this; the apron and the pit lane hold it fully this far in. */
	double ApronRoundM = 4.0, ApronHoldM = 15.0;
	/** A street whose edge comes this close to an oval's racing surface is cut there. */
	double VenueClearM = 0.5;
};

namespace OsdsTransitions
{
	/** Reads paved_joins from a transitions.json text; false (and OutError) when a number is missing or not above zero. */
	OSDS_API bool ParsePavedJoins(const FString& Json, FOsdsPavedJoins& Out, FString& OutError);
	/** The paved-join numbers (data/knowledge/transitions.json), read once. */
	OSDS_API const FOsdsPavedJoins& PavedJoins();
	/** Parses a transitions.json text; false (and OutError) when it does not parse or a row is missing. */
	OSDS_API bool Parse(const FString& Json, TArray<FOsdsTransition>& Out, FString& OutError);
	/** The table (data/knowledge/transitions.json), read once. Logs an error and falls back to the built-in rural row when it cannot be read. */
	OSDS_API const FOsdsTransition& Get(EOsdsTransition Setting);
	/** The row id as the JSON names it ("rural_shoulder_ditch"). */
	OSDS_API const TCHAR* IdOf(EOsdsTransition Setting);
	/**
	 * The row for one side of a ribbon: a function of the road's tags only, so both Tiles of a Seam pick
	 * the same row (kerb, no-kerb town edge, rural paved, motorway or trunk, unpaved, service).
	 */
	OSDS_API EOsdsTransition For(EOsdsRoadEdge Edge, const FOsdsRibbon& Ribbon);
	/** A row from a Parse, for tests. */
	OSDS_API const FOsdsTransition* Find(const TArray<FOsdsTransition>& Rows, EOsdsTransition Setting);
}
