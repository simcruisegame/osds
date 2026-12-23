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

/** What lies on top at a sample of the edge check. */
enum class EOsdsEdgeOn : uint8
{
	Ground,   // the terrain, cut or not
	Verge,    // a road's graded strip down to the ground
	Shoulder, // other asphalt off every carriageway: a flush edge, a gravel shoulder
	Road      // a carriageway
};

/**
 * The edge-step check: where a road's built edge meets the ground, the surface seen from the
 * side (the higher of the road meshes and the terrain) must not drop or rise in a wall. Across
 * every station's outer edge (shoulder or verge, not a kerb, a bridge or a side cut by another
 * carriageway), from 0.5 m inside it to 3 m past it, every 5 cm: a change from one sample to the
 * next above the threshold is a step (a skirt standing in view, ground over the shoulder).
 * Where a sidewalk or another concrete piece lies on the ground (less than 1 m over it) the ground is not
 * seen and not measured; under a bridge it is. The rise onto that sidewalk is its curb, not a step of the ground (IsKerbFace).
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
	EOsdsEdgeOn Before = EOsdsEdgeOn::Ground, After = EOsdsEdgeOn::Ground; // the two sides of the step, going outward
	bool bBesideWalk = false;    // concrete (a sidewalk, a curb, a median) within 0.6 m
	bool bBesideRoad = false;    // another road's flush edge within 0.6 m
	bool bAtBorder = false;      // within 5 m of the tile's edge
};

namespace OsdsRoadCheck
{
	inline constexpr double DefaultEdgeThresholdCm = 5.0;

	/**
	 * Is the rise from one sample to the next the curb of a sidewalk? The surface has come up to within the check's own threshold
	 * of the walk's top at that place, and by no more than a curb: the gutter's fall and the face (18.5 cm), and 2.5 cm for a
	 * walk that lies a little higher than this road (estimate). Never a fall, and never a surface that ends short of the walk's top.
	 * FindEdgeSteps asks only where asphalt is on top: the terrain's own rise beside a walk is always a step.
	 */
	inline bool IsKerbFace(double BeforeM, double AfterM, double WalkTopM)
	{
		return AfterM > BeforeM && AfterM - BeforeM <= 0.21 && FMath::Abs(WalkTopM - AfterM) * 100.0 <= DefaultEdgeThresholdCm;
	}

	/**
	 * Edge steps above ThresholdCm, largest first, one per 3 m. OutCovered: samples not measured, concrete lies on them.
	 * OutKerbs: rises above ThresholdCm left out as a sidewalk's curb.
	 */
	OSDS_API TArray<FOsdsEdgeStep> FindEdgeSteps(const FOsdsTileBuild& Build, double ThresholdCm = DefaultEdgeThresholdCm, int32* OutCovered = nullptr, int32* OutKerbs = nullptr);

	/** The step's kind in words: what made each side of it, and what lies beside it. The same words for the same kind, to count by. */
	OSDS_API FString EdgeStepKind(const FOsdsEdgeStep& Step);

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
