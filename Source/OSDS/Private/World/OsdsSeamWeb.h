// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "World/OsdsTileBuilder.h"

/** One worker-local description of the surfaces emitted by a Tile's builders. No UObject access. */
namespace OsdsSeamWeb
{
	enum class EKind : uint8 { Ribbon, Junction, Side, Grade, Driveway, Parking, Path, Paint, Skirt, Terrain };

	/** Half-open index range in a layer. Only declared ranges participate, so e.g. a concrete wall
	 * and a driveway's mailbox cannot be mistaken for pavement. Strip rows are optional. */
	struct FSpan
	{
		EOsdsTileLayer Layer;
		int32 Begin, End;
		EKind Kind;
		int32 Ribbon = INDEX_NONE;
		int32 Rank = 0;
		int32 FirstVertex = INDEX_NONE;
		int32 Columns = 0;
		int32 Rows = 0;
		/** Paint only: its height over the surface it lies on (cm); the builders' MarkLiftM. */
		double LiftCm = 0.6;
		/** A resolved paved region's faces (made by the pass itself, OsdsPaveRegion). */
		bool bRegion = false;
		/** Never drawn: the ground an oval's lap (or its apron) takes in the next Tile. It cuts what lies there. */
		bool bBeyond = false;
		/** With bBeyond: the ground's own floor under that lap and beside it. It takes only ground, which lies at its faces' height. */
		bool bFloor = false;
		TBitArray<> DeckRows{};
		TBitArray<> GradedRows{};
	};

	struct FInputs
	{
		TArray<FSpan> Spans;
		TArray<uint8> LotCoverage; // optional supersampled parking and plaza coverage, downsampled to Mask size
		bool bHasPaths = false;
		void Add(FSpan Span)
		{
			if (Span.End > Span.Begin) Spans.Add(MoveTemp(Span));
		}
	};

	/** Replacement triangles indexed by original terrain cell. All samples in metres. */
	struct FGround
	{
		struct FTriangle { FVector3f A, B, C; };
		TMultiMap<int32, FTriangle> Cells;
		/**
		 * A point on no face takes the height of the nearest one within this far (m). The corners are 32-bit numbers, up to
		 * 0.03 mm off at 550 m, so some points on the very border of a cut cell lay on no face and got the ground from before
		 * the cut. 0: as in 4.3.
		 */
		double NearM = 0.001;
		bool Height(int32 Cell, FVector2d P, double& OutM) const;
	};

	/**
	 * The joins of a built Tile, counted on the faces that are drawn and driven (the pass on or off).
	 * Two surfaces count as one level when they are less than 1.5 m apart, so a bridge over a road is no fault.
	 */
	struct FAudit
	{
		double OverlapM2 = 0.0;   // road faces lying over each other on one level
		int32 Samples = 0;        // points looked at: every carriageway, every 1 m, five across
		int32 Holes = 0;          // ... of them with no road face on the carriageway's level
		int32 Steps = 0;          // jolts over 2 cm on a wheel line (OsdsRoadCheck::FindSteps)
		double WorstStepCm = 0.0;
		double PaintOffM2 = 0.0;  // markings with no pavement within 10 cm under them
		int32 Regions = 0, Failed = 0;
		FString OverlapAt, HoleAt, StepAt, PaintAt; // the worst (holes: the first): latitude, longitude, roads
		FString ToString() const;
	};
	FAudit Audit(const FOsdsTileBuild& Build);
	/** With osds.World.SeamWeb.Audit 1: one log line of a finished Tile's counters. */
	void LogAudit(const FOsdsTileBuild& Build);
	/** A place in words for a log line: latitude, longitude and the roads there. P is Tile-local cm. */
	FString Place(const FOsdsTileBuild& Build, const FVector2d& P);

	/**
	 * Takes the wheel paths off every face whose corners cannot lie on one carriageway (their UV2, metres across and half
	 * width, change faster than the face is long): a road's face stitched to a crossing's bent the paths into contour
	 * lines all over it (Michigan Avenue, 2026-12-22). Returns how many faces.
	 */
	OSDS_API int32 PlainWhereMixed(FOsdsMeshData& Mesh);
	/** Sample once per Tile, before recording any ranges. */
	bool Enabled();
	/** ... and whether it also resolves race tracks: an oval, its pit road, links, apron and streets as one ground
	 *  (osds.World.SeamWeb.Tracks; needs the Pave and Ground parts, which cut what yields and the ground under it). */
	bool TracksOn();
	/** Resolve the recorded pavement, ground and markings before render and collision consume them. */
	void Apply(FOsdsTileBuild& Build, FInputs& Inputs);
}
