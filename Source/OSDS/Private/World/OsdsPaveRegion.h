// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * One resolved paved mesh for a connected region where paved pieces meet (a junction, a merge,
 * a ramp's gore, a cul-de-sac): the footprints of the pieces are united, gaps narrower than the
 * gap distance are closed, the result is triangulated with its holes (constrained Delaunay) and
 * one height field is solved over it. The Seam Web (OsdsSeamWeb) gathers the pieces and puts the
 * result in the Tile's road layer. Pure geometry: no Tile, no UObject; safe on any thread.
 * All lengths are Tile-local centimetres.
 */
namespace OsdsPaveRegion
{
	/** A member face: a triangle of one paved piece, its owner (a ribbon, or INDEX_NONE) and its priority. */
	struct FTri
	{
		FVector P[3];
		int32 Owner = INDEX_NONE;
		int32 Score = 0;
	};

	struct FIn
	{
		/** The member faces, highest priority first (an equal score: the first wins). */
		TArray<FTri> Tris;
		/** The original vertices the result keeps where it meets them (a strip's row, a curb's line). */
		TArray<FVector> Points;
		/** Per point: its height is fixed (it is shared with a face outside the region). */
		TBitArray<> Hard;
		/** Pieces nearer than this are joined into one surface (a morphological closing). */
		double GapCm = 100.0;
		/** The Tile's side: a vertex on the Tile's edge keeps its height (the seam contract). */
		double SideCm = 0.0;
		/** How far a lower-priority surface bends to meet a higher one (the height solve's length). */
		double BlendCm = 200.0;
	};

	struct FOut
	{
		TArray<FVector> Verts;
		/** Per vertex: the FIn::Points index it is, or INDEX_NONE (a new vertex). */
		TArray<int32> Point;
		/** Per vertex: the member face its attributes come from (the one it lies in, else the nearest). */
		TArray<int32> From;
		/** Faces looking up (Unreal's winding: (C - A) x (B - A) points up). */
		TArray<FIntVector> Faces;
		/** Per face: the owner of the member face under its centre (else the nearest). */
		TArray<int32> FaceOwner;
		/** Outer rings and holes of the region. */
		TArray<TArray<FVector2d>> Rings;
		/** Area the closing added (cm^2): the gaps that were filled. */
		double ClosedCm2 = 0.0;
		/** The largest height change of any vertex (cm), and the solve's iterations. */
		double MaxMoveCm = 0.0;
		int32 Iterations = 0;
	};

	/** Build one region; false: the geometry failed (the caller keeps the original pieces). */
	bool Build(const FIn& In, FOut& Out);
}
