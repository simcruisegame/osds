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
		bool Height(int32 Cell, FVector2d P, double& OutM) const;
	};

	/** Sample once per Tile, before recording any ranges. */
	bool Enabled();
	/** Resolve the recorded pavement, ground and markings before render and collision consume them. */
	void Apply(FOsdsTileBuild& Build, FInputs& Inputs);
}
