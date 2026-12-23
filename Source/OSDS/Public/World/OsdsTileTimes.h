// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/PlatformTime.h"

/**
 * Where the time of one map tile went, from the moment it is asked for until a car can stand on it and it looks finished:
 * one line a tile in the log (scripts/tile-times.py makes a table of them).
 *
 * The parts follow each other and never overlap, so they are the tile's WAIT for each thing, not the length of that thing.
 * Work that runs beside the build (the road's history, the sharp photograph) shows only what the tile still waited for it.
 * One thread owns the times at once: the game thread at the start, then a worker, then the game thread again. No locks.
 */
enum class EOsdsTilePart : uint8
{
	Queue,      // waiting for a place: in the helper's queue (then with the reading of its answer as JSON), and for a worker
	Helper,     // the helper program's `tile` answer (0 for a bundled tile)
	Parse,      // its text read as JSON and made into tile data
	Facts,      // the helper's `buildings` answer
	PhotoWait,  // waiting before the build for the sharp photograph (3 s at most)
	Build,      // OsdsTileBuilder::Build, all of it
	A14,        // waiting for the zoom-14 photograph (own download, or a neighbour's)
	A16,        // waiting for the tile's own zoom-16 photograph
	Sharp,      // waiting for the sharp photograph after the build (3 s at most), and reading it
	History,    // waiting for the road's history (3 s at most), and drawing its map
	Wear,       // the Brush
	Inbox,      // finished, waiting for its turn on the game thread; its photographs' uploads are in here
	Install,    // first install step to the last, with the frames between them
	Collision,  // waiting for the collision after the last step
	Pictures,   // photographs unpacked, made ready and packed on the worker
	Count
};

/** The parts of OsdsTileBuilder::Build, in its order. */
enum class EOsdsBuildPart : uint8
{
	Mask,       // the ground mask, and the oval's shelf in the source ground
	Roads,      // the road network, medians and paved lots
	Terrain,    // ground heights, ground mesh and water
	Ribbons,    // asphalt, kerbs and sidewalks
	Buildings,  // buildings and all that stands beside a road
	Markings,   // paint, stop signs, and what the tyres stand on
	Web,        // the Seam Web
	Draw,       // the graphics card's data: mesh buffers, mask and recipe pictures
	Grass,      // tints, scan and grass map
	Tops,       // the road faces kept for the start pick (between Draw and Grass)
	Count
};

/** A clock that gives every stretch of time to one part, or to none. */
template <typename PartType>
struct TOsdsLaps
{
	static constexpr int32 Num = static_cast<int32>(PartType::Count);
	double StartedAt = 0.0;
	double LastAt = 0.0;
	double Ms[Num] = {};

	void Start(double Now = FPlatformTime::Seconds()) { *this = TOsdsLaps(); StartedAt = LastAt = Now; }
	/** The time since the last call was this part. */
	void Lap(PartType Part, double Now = FPlatformTime::Seconds()) { Of(Part) += (Now - LastAt) * 1000.0; LastAt = Now; }
	/** The time since the last call was none of the parts: it shows as `other`. */
	void Rest(double Now = FPlatformTime::Seconds()) { LastAt = Now; }
	/** Some of one part's time was really another's (never more than it has). */
	void Move(PartType From, PartType To, double MoveMs)
	{
		const double M = FMath::Clamp(MoveMs, 0.0, FMath::Max(Of(From), 0.0));
		Of(From) -= M;
		Of(To) += M;
	}
	double& Of(PartType Part) { return Ms[static_cast<int32>(Part)]; }
	double Of(PartType Part) const { return Ms[static_cast<int32>(Part)]; }
	double SumMs() const { double Sum = 0.0; for (const double M : Ms) Sum += M; return Sum; }
	double TotalMs() const { return (LastAt - StartedAt) * 1000.0; }
};

using FOsdsBuildTimes = TOsdsLaps<EOsdsBuildPart>;

struct FOsdsTileTimes : TOsdsLaps<EOsdsTilePart>
{
	/** The build's own parts, on its own clock. */
	FOsdsBuildTimes BuildParts;
	/** The game thread's work for the install, and its longest single step (ms). Both lie inside Install. */
	double WorkMs = 0.0;
	double WorstStepMs = 0.0;
	int32 Triangles = 0;
	/** The build had the zoom-14 photograph. */
	bool bPhoto = false;
	/** The zoom-14 or zoom-16 photograph was not on this PC yet. */
	bool bFirst = false;
	/** Read from a saved tile; its sharp photograph came after it. Neither exists yet. */
	bool bSaved = false;
	bool bLate = false;

	void NoteStep(double StepMs) { WorkMs += StepMs; WorstStepMs = FMath::Max(WorstStepMs, StepMs); }

	/** The log line. New parts go at the end only, so old logs and scripts/tile-times.py keep working together. */
	FString Line(const FString& TileName) const
	{
		using P = EOsdsTilePart;
		using S = EOsdsBuildPart;
		FString Out = FString::Printf(TEXT("OSDS TILE v1 16_%s total=%.0f queue=%.0f helper=%.0f parse=%.0f facts=%.0f photowait=%.0f build=%.0f"),
			*TileName, TotalMs(), Of(P::Queue), Of(P::Helper), Of(P::Parse), Of(P::Facts), Of(P::PhotoWait), Of(P::Build));
		Out += FString::Printf(TEXT(" [mask=%.0f roads=%.0f terrain=%.0f ribbons=%.0f buildings=%.0f markings=%.0f web=%.0f draw=%.0f grass=%.0f tops=%.0f]"),
			BuildParts.Of(S::Mask), BuildParts.Of(S::Roads), BuildParts.Of(S::Terrain), BuildParts.Of(S::Ribbons), BuildParts.Of(S::Buildings),
			BuildParts.Of(S::Markings), BuildParts.Of(S::Web), BuildParts.Of(S::Draw), BuildParts.Of(S::Grass), BuildParts.Of(S::Tops));
		Out += FString::Printf(TEXT(" photo=%d a14=%.0f a16=%.0f sharp=%.0f history=%.0f wear=%.0f inbox=%.0f install=%.0f worst=%.1f collision=%.0f other=%.0f"),
			bPhoto ? 1 : 0, Of(P::A14), Of(P::A16), Of(P::Sharp), Of(P::History), Of(P::Wear), Of(P::Inbox), Of(P::Install), WorstStepMs, Of(P::Collision), TotalMs() - SumMs());
		Out += FString::Printf(TEXT(" tris=%d first=%d saved=%d late=%d pictures=%.0f work=%.0f"),
			Triangles, bFirst ? 1 : 0, bSaved ? 1 : 0, bLate ? 1 : 0, Of(P::Pictures), WorkMs);
		return Out;
	}
};
