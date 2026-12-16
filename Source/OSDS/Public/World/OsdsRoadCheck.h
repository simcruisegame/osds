// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsTileBuild;

/**
 * The road-step check: the surface a wheel rolls on must be continuous. Along every
 * ribbon's centre line and the middle of each half (where the wheels run), every 0.1 m,
 * the top of the tile's asphalt (the carriageway triangles the wheels meet) is sampled;
 * a change from one sample to the next that the slope just before it does not explain
 * (the pre-flight's own step measure) larger than the threshold is a step: another
 * carriageway's edge standing proud at a junction, a hole, a seam. A deck more than 1 m
 * above the ribbon's own profile is a bridge across and is skipped. Pure and worker-thread safe: it runs on
 * every tile build (logged) and in the tests.
 */
struct OSDS_API FOsdsRoadStep
{
	int32 Ribbon = INDEX_NONE;
	double S = 0.0;              // station along the ribbon (m)
	double Lateral = 0.0;        // the sampled line's offset from the centre (m)
	FVector2d PositionM = FVector2d::ZeroVector; // tile metres
	double JumpCm = 0.0;
	double HeightBeforeM = 0.0;
	double HeightAfterM = 0.0;
};

/**
 * The edge-step check: where a road's built edge meets the ground, the surface seen from the
 * side (the higher of the road meshes and the terrain) must not drop or rise in a wall. Across
 * every station's outer edge (shoulder or verge, not a kerb, a bridge or a side cut by another
 * carriageway), from 0.5 m inside it to 3 m past it, every 5 cm: a change from one sample to the
 * next above the threshold is a step (a skirt standing in view, ground over the shoulder).
 */
struct OSDS_API FOsdsEdgeStep
{
	int32 Ribbon = INDEX_NONE;
	int32 Side = 0;              // 0 left, 1 right
	double S = 0.0;              // station along the ribbon (m)
	double BeyondEdgeM = 0.0;    // where across the edge (m past the outer edge)
	FVector2d PositionM = FVector2d::ZeroVector; // tile metres
	double StepCm = 0.0;         // positive: the ground is lower than the edge
	bool bNearOtherRoad = false; // another carriageway within the sampled band
};

/** A step where a road crosses from one tile to the next (OsdsRoadCheck::FindSeamSteps). */
struct OSDS_API FOsdsSeamStep
{
	int32 Ribbon = INDEX_NONE;   // in the first tile
	double Lateral = 0.0;        // share of the half width
	FVector2d PositionM = FVector2d::ZeroVector; // first tile's metres
	double JumpCm = 0.0;         // 0 for a gap
	bool bGap = false;           // road before and after, none here
};

/** Ground above a carriageway (OsdsRoadCheck::FindGroundOverRoad). */
struct OSDS_API FOsdsGroundOver
{
	int32 Ribbon = INDEX_NONE;   // -2 - i: turnaround pad i
	int32 Station = 0;
	FVector2d PositionM = FVector2d::ZeroVector; // the road's tile metres
	double OverCm = 0.0;
	bool bNeighbourGround = false; // the other tile's ground, under this road's overhang
	bool bSeamCell = false;        // a ground triangle with a vertex on the seam
};

namespace OsdsRoadCheck
{
	/** The wheel-line steps (and gaps) within 4 m of where A's ribbons cross onto B, the tile at A + Step, over both tiles' road faces. */
	OSDS_API TArray<FOsdsSeamStep> FindSeamSteps(const FOsdsTileBuild& A, const FOsdsTileBuild& B, const FIntPoint& Step, double ThresholdCm, int32& OutCrossings);

	/**
	 * Where ground stands over a drawn carriageway face (exact: each road triangle clipped by each ground triangle), worst
	 * first, one per 3 m. GroundStep is the tile of Ground relative to Road: (0, 0) for the tile's own. Ground
	 * over a road that another carriageway covers within 1 m is not seen and not counted.
	 */
	OSDS_API TArray<FOsdsGroundOver> FindGroundOverRoad(const FOsdsTileBuild& Road, const FOsdsTileBuild& Ground, const FIntPoint& GroundStep, double ThresholdCm);

	/** The ribbon whose carriageway face lies at height H at P; -1: no carriageway (a shoulder, a corner fill); -2 - i: pad i. */
	OSDS_API void FaceOwners(const FOsdsTileBuild& Build, TArrayView<const FVector> PointsM, TArray<int32>& OutOwners);

	inline constexpr double DefaultEdgeThresholdCm = 5.0;

	/** Edge steps above ThresholdCm, largest first, one per 3 m. */
	OSDS_API TArray<FOsdsEdgeStep> FindEdgeSteps(const FOsdsTileBuild& Build, double ThresholdCm = DefaultEdgeThresholdCm);

	OSDS_API FString DescribeEdgeSteps(const FOsdsTileBuild& Build, const TArray<FOsdsEdgeStep>& Steps, int32 Max = 8);

	inline constexpr double DefaultThresholdCm = 2.0;
	inline constexpr double SpacingM = 0.1;

	/** Steps above ThresholdCm, largest first. */
	OSDS_API TArray<FOsdsRoadStep> FindSteps(const FOsdsTileBuild& Build, double ThresholdCm = DefaultThresholdCm);

	/** The top of the collision surfaces at P (tile metres); false when nothing covers P. */
	OSDS_API bool TopSurface(const FOsdsTileBuild& Build, const FVector2d& P, double& OutHeightM);

	/** TopSurface for many points: the asphalt (road-layer) triangles of one build, binned once. */
	struct OSDS_API FTopSurface
	{
		explicit FTopSurface(const FOsdsTileBuild& Build);
		/** The highest road-layer face at tile metres P (false: no road face there). */
		bool Top(const FVector2d& P, double& OutHeightM) const;
	private:
		// Floats (tile metres): a tile keeps this for its life (the start pick), about 36 bytes a face.
		TArray<FVector3f> A, B, C;
		TMap<FIntPoint, TArray<int32>> Cells;
	};

	OSDS_API FString Describe(const FOsdsTileBuild& Build, const TArray<FOsdsRoadStep>& Steps, int32 Max = 8);
}
